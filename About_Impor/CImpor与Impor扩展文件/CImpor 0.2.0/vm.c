/* =============================================================================
 * cimpor 虚拟机 —— Impor 字节码执行器（C 实现，v1）
 * -----------------------------------------------------------------------------
 * 定位：Impor 的第三个执行引擎。语义以 Impor 解释器为唯一标准，
 *      本文件只负责“按字节码正确、且快”地执行，不做语义发明。
 *
 * 三条不可退让的规则：
 *   1. 不支持的字节码/指令 → 直接报错退出，绝不猜、绝不静默降级。
 *   2. 与解释器可能分叉的地方（整数溢出）→ 显式报 runtime error，
 *      不做静默回绕，因为静默回绕会让“两个引擎说同样的话、答案不一样”。
 *   3. 调用深度必须先检查再写栈，不留“只有爆栈才能触发”的崩溃路径。
 *
 * 值表示：tagged union（v1）。下一步是 NaN-boxing，见 README。
 * =============================================================================
 *
 * 字节码文件格式（文本，逐行）：
 *   IMPORC 1                        ← 第一行必须是 magic + 版本，否则拒绝执行
 *   ; ...                           ← 分号行是注释，执行器忽略
 *   S <idx> <text>                  ← 字符串常量表
 *   F <idx> <nargs> <nslots> <entry> ← 函数表：参数个数 / 局部槽数 / 入口指令地址
 *   <OP> <a> <b>                    ← 指令
 *
 * 指令集总表（emit.py 中的操作码字符串必须逐字一致）：
 *   压栈  PUSH n | PUSHS str | PUSHT | PUSHF | PUSHN | POP
 *   变量  LOAD slot | STORE slot | GLOAD slot | GSTORE slot
 *   算术  ADD | SUB | MUL | DIV | MOD | NEG
 *   内建  LEN | TYPE | TOSTR | IDIV | STRCUT | IDX
 *   比较  LT | LE | GT | GE | EQ | NE
 *   逻辑  NOT
 *   控制  JMP target | JZ target | CALL fnidx nargs | RET | HALT
 *   输出  PRINT nargs
 *   超指令 INC slot | ADDLL dst src            ← 融合 LOAD+PUSH1+ADD+STORE 与 LOAD+LOAD+ADD+STORE
 *
 * 栈布局：stk[0, MAX_LOCAL) 是主程序局部槽；表达式栈从 MAX_LOCAL 起。
 *         调用时 fp 指向被调函数的槽底，函数帧的 nslots 个槽紧邻其后。
 * ========================================================================== */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>          /* signbit */

typedef int64_t i64;

/* ---------- 值 ---------- */
/* T_FLOAT 的 double 位模式存在 i 字段里（memcpy 存取），避免把 Val 撑到 32 字节 */
enum { T_INT = 0, T_BOOL = 1, T_NULL = 2, T_STR = 3, T_FLOAT = 4 };

typedef struct {
    int          t;     /* 类型标签 */
    i64          i;     /* 整数 / 布尔载荷，或 float 的位模式 */
    const char  *s;     /* 字符串载荷（指向常量表，不拥有内存） */
} Val;

/* ---------- 指令 ---------- */
enum {
    I_PUSH = 0, I_PUSHS, I_PUSHT, I_PUSHF, I_PUSHN,
    I_LOAD, I_STORE, I_GLOAD, I_GSTORE,
    I_ADD, I_SUB, I_MUL, I_DIV, I_MOD,
    I_LT, I_LE, I_GT, I_GE, I_EQ, I_NE,
    I_NEG, I_NOT, I_JMP, I_JZ,
    I_CALL, I_RET, I_PRINT, I_POP, I_HALT,
    I_INC, I_ADD_LL,
    I_PUSHD,                                  /* 压入浮点常量 */
    I_LEN, I_TYPE, I_TOSTR, I_IDIV, I_STRCUT, I_IDX
};

/* 操作数一律用 i64：Windows 上 long 是 32 位，装不下 Impor 的整数立即数 */
typedef struct { int op; i64 a, b; } Ins;
typedef struct { i64 entry, nargs, nslots; } Fn;

/* ---------- 容量 ---------- */
#define MAX_INS   (1 << 20)
#define MAX_STR   4096
#define MAX_FN    512
#define MAX_G     1024
#define MAX_LOCAL 512
#define MAX_DEPTH 4096          /* 与 Impor 解释器的递归上限对齐；留 8 帧余量再判 */
#define STK_SIZE  (1 << 16)

static Ins   code[MAX_INS];
static long  nins = 0;
static char *strs[MAX_STR];
static long  nstrs = 0;
static double dbls[MAX_STR];
static long  ndbls = 0;
static Fn    fns[MAX_FN];
static long  nfns = 0;

static Val   g[MAX_G];
static Val   stk[STK_SIZE];
static long  retpc[MAX_DEPTH], retfp[MAX_DEPTH];
static int   depth = 0;

static void die(const char *m) {
    fprintf(stderr, "cimpor: %s\n", m);
    exit(2);
}

static char *xstrdup_n(const char *s, size_t n) {
    char *p = (char *)malloc(n + 1);
    if (!p) die("out of memory");
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}

/* ---------- 装载 ---------- */
static void load(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) die("cannot open bytecode file");
    static char line[8192];
    int saw_magic = 0;

    while (fgets(line, sizeof line, f)) {
        size_t n = strlen(line);
        while (n && (line[n-1] == '\n' || line[n-1] == '\r')) line[--n] = 0;
        if (n == 0 || line[0] == ';') continue;      /* 空行 / 注释 */
        if (line[0] == '#') continue;                /* 兼容旧的空注释行 */

        if (!saw_magic) {                            /* 头部校验：magic + 版本 */
            if (strcmp(line, "IMPORC 1") != 0)
                die("bad bytecode header: expected 'IMPORC 1'");
            saw_magic = 1;
            continue;
        }

        if (line[0] == 'S' && line[1] == ' ') {      /* S <idx> <text> */
            /* 不能用 scanf 的 "%lld %[^\n]"：格式串里的空格会吃掉“分隔空格 + 字符串自身的开头空格”，
             * 常量 " " 会被读成 ""。这里手动跳过唯一的分隔空格，剩下的原样保留。 */
            char *p = line + 2;
            char *end = 0;
            long long idx = strtoll(p, &end, 10);
            if (end != p && idx >= 0 && idx < MAX_STR) {
                if (*end == ' ') end++;             /* 只跳过一个分隔空格 */
                strs[idx] = xstrdup_n(end, strlen(end));
                if (idx + 1 > nstrs) nstrs = idx + 1;
            }
            continue;
        }
        if (line[0] == 'D' && line[1] == ' ') {      /* D <idx> <十进制浮点> */
            i64 idx; char buf[256];
            if (sscanf(line + 2, "%lld %255s", (long long *)&idx, buf) == 2) {
                if (idx >= 0 && idx < MAX_STR) dbls[idx] = strtod(buf, 0);
                if (idx + 1 > ndbls) ndbls = idx + 1;
            }
            continue;
        }
        if (line[0] == 'F' && line[1] == ' ') {      /* F <idx> <nargs> <nslots> <entry> */
            i64 idx, na, ns, en;
            if (sscanf(line + 2, "%lld %lld %lld %lld",
                       (long long *)&idx, (long long *)&na,
                       (long long *)&ns, (long long *)&en) == 4) {
                if (idx >= 0 && idx < MAX_FN) {
                    fns[idx].entry = en; fns[idx].nargs = na; fns[idx].nslots = ns;
                }
                if (idx + 1 > nfns) nfns = idx + 1;
            }
            continue;
        }

        /* 指令：OP [a] [b] */
        char  op[24] = {0};
        i64   a = 0, b = 0;
        int   cnt = sscanf(line, "%23s %lld %lld", op, (long long *)&a, (long long *)&b);
        if (cnt < 1) continue;

        int o = -1;
        if      (!strcmp(op, "PUSH"))   o = I_PUSH;
        else if (!strcmp(op, "PUSHS"))  o = I_PUSHS;
        else if (!strcmp(op, "PUSHT"))  o = I_PUSHT;
        else if (!strcmp(op, "PUSHF"))  o = I_PUSHF;
        else if (!strcmp(op, "PUSHN"))  o = I_PUSHN;
        else if (!strcmp(op, "LOAD"))   o = I_LOAD;
        else if (!strcmp(op, "STORE"))  o = I_STORE;
        else if (!strcmp(op, "GLOAD"))  o = I_GLOAD;
        else if (!strcmp(op, "GSTORE")) o = I_GSTORE;
        else if (!strcmp(op, "ADD"))    o = I_ADD;
        else if (!strcmp(op, "SUB"))    o = I_SUB;
        else if (!strcmp(op, "MUL"))    o = I_MUL;
        else if (!strcmp(op, "DIV"))    o = I_DIV;
        else if (!strcmp(op, "MOD"))    o = I_MOD;
        else if (!strcmp(op, "LT"))     o = I_LT;
        else if (!strcmp(op, "LE"))     o = I_LE;
        else if (!strcmp(op, "GT"))     o = I_GT;
        else if (!strcmp(op, "GE"))     o = I_GE;
        else if (!strcmp(op, "EQ"))     o = I_EQ;
        else if (!strcmp(op, "NE"))     o = I_NE;
        else if (!strcmp(op, "NEG"))    o = I_NEG;
        else if (!strcmp(op, "NOT"))    o = I_NOT;
        else if (!strcmp(op, "JMP"))    o = I_JMP;
        else if (!strcmp(op, "JZ"))     o = I_JZ;
        else if (!strcmp(op, "CALL"))   o = I_CALL;
        else if (!strcmp(op, "RET"))    o = I_RET;
        else if (!strcmp(op, "PRINT"))  o = I_PRINT;
        else if (!strcmp(op, "POP"))    o = I_POP;
        else if (!strcmp(op, "HALT"))   o = I_HALT;
        else if (!strcmp(op, "INC"))    o = I_INC;
        else if (!strcmp(op, "ADDLL"))  o = I_ADD_LL;
        else if (!strcmp(op, "PUSHD"))  o = I_PUSHD;
        else if (!strcmp(op, "LEN"))    o = I_LEN;
        else if (!strcmp(op, "TYPE"))   o = I_TYPE;
        else if (!strcmp(op, "TOSTR"))  o = I_TOSTR;
        else if (!strcmp(op, "IDIV"))   o = I_IDIV;
        else if (!strcmp(op, "STRCUT")) o = I_STRCUT;
        else if (!strcmp(op, "IDX"))    o = I_IDX;
        else die("unknown opcode in bytecode file");

        code[nins].op = o; code[nins].a = a; code[nins].b = b;
        if (++nins >= MAX_INS) die("bytecode too large");
    }
    fclose(f);

    if (!saw_magic) die("bad bytecode header: missing 'IMPORC 1'");
}

/* =============================================================================
 * 算术：带溢出检测
 * -----------------------------------------------------------------------------
 * Impor 解释器跑在 Python 上，整数是任意精度；CImpor 只有 int64。
 * 这两个引擎在“溢出”这一点上必然不同，所以做法是：
 *   一旦越过 int64 边界就报 runtime error 退出（exit 2），
 *   让差异变成一条看得见的报错，而不是静默回绕后悄悄算出另一个答案。
 * 这样差分测试里凡是溢出用例都会“显式失败”，不会被误判成一致。
 * ========================================================================== */
#define MSG_OVF "integer overflow: cimpor is int64 while impor uses arbitrary precision (explicit limit, not silent wraparound)"

static int ovf_add(i64 a, i64 b, i64 *r) {
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b)) return 1;
    *r = a + b;
    return 0;
}

static int ovf_sub(i64 a, i64 b, i64 *r) {
    if ((b < 0 && a > INT64_MAX + b) || (b > 0 && a < INT64_MIN + b)) return 1;
    *r = a - b;
    return 0;
}

static int ovf_mul(i64 a, i64 b, i64 *r) {
    /* 便携路径：先取无符号绝对值再判乘积是否越界，避免有符号乘法溢出 UB。
     * 不用 __builtin_mul_overflow：GCC 5 才有，本机 GCC 4.8.1 与 tcc 都没有。 */
    int neg = (a < 0) != (b < 0);
    uint64_t ua = (a < 0) ? (uint64_t)(-(a + 1)) + 1 : (uint64_t)a;
    uint64_t ub = (b < 0) ? (uint64_t)(-(b + 1)) + 1 : (uint64_t)b;
    if (ua == 0 || ub == 0) { *r = 0; return 0; }
    if (ua > (neg ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX) / ub) return 1;
    uint64_t up = ua * ub;
    if (neg) {
        if (up > (uint64_t)INT64_MAX + 1) return 1;
        *r = (up == (uint64_t)INT64_MAX + 1) ? INT64_MIN : -(i64)up;
    } else {
        if (up > (uint64_t)INT64_MAX) return 1;
        *r = (i64)up;
    }
    return 0;
}

static Val num(i64 v) { Val r; r.t = T_INT; r.i = v; r.s = 0; return r; }
static Val boolean(int b) { Val r; r.t = T_BOOL; r.i = b ? 1 : 0; r.s = 0; return r; }
static Val flt(double v) { Val r; r.t = T_FLOAT; memcpy(&r.i, &v, sizeof v); r.s = 0; return r; }

/* 数值取值：int/bool/float 都能转成 double，用于混合运算 */
static inline double as_d(Val v) {
    if (v.t == T_FLOAT) { double d; memcpy(&d, &v.i, sizeof d); return d; }
    return (double)v.i;
}

static inline int truthy(Val v) {
    if (v.t == T_INT || v.t == T_BOOL) return v.i != 0;
    if (v.t == T_FLOAT) return as_d(v) != 0.0;
    if (v.t == T_STR) return v.s && v.s[0];
    return 0;                              /* T_NULL 恒假 */
}

/* ---------- UTF-8：len / 下标 / strcut 都按 Unicode 码点算 ---------- */
/* Impor 解释器是 Python，len("你好世界") == 4；C 字符串 strlen 是 12。
 * 这里按“非续接字节”数码点，下标也按码点定位，才能和解释器逐字节一致。 */
static int utf8_len(const char *s) {
    int n = 0;
    if (!s) return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++)
        if ((*p & 0xC0) != 0x80) n++;
    return n;
}

/* 第 idx 个码点对应的字节偏移；idx == 码点数 时返回 strlen，越界返回 -1 */
static int utf8_off(const char *s, int idx) {
    if (!s || idx < 0) return -1;
    int n = 0;
    const char *p = s;
    while (*p) {
        if (n == idx) return (int)(p - s);
        unsigned char c = (unsigned char)*p;
        if ((c & 0x80) == 0) p += 1;
        else if ((c & 0xE0) == 0xC0) p += 2;
        else if ((c & 0xF0) == 0xE0) p += 3;
        else p += 4;
        n++;
    }
    return (n == idx) ? (int)(p - s) : -1;
}

static i64 int_arg(Val v, const char *who) {
    if (v.t == T_INT || v.t == T_BOOL) return v.i;
    if (v.t == T_FLOAT) return (i64)as_d(v);       /* Python int(float) 截断向零 */
    if (v.t == T_STR) {
        /* div/strcut 在 Impor 里走 int(x)，数字字符串是合法的；按 int() 的文本规则解析。 */
        const char *p = v.s;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        int neg = 0;
        if (*p == '+' || *p == '-') { neg = (*p == '-'); p++; }
        int digits = 0;
        i64 acc = 0;
        while (*p) {
            if (*p == '_') {                   /* Python 允许 1_000 */
                if (!digits) break;
                p++;
                continue;
            }
            if (*p < '0' || *p > '9') break;
            int d = *p - '0';
            if (acc > (INT64_MAX - d) / 10) die(MSG_OVF);
            acc = acc * 10 + d;
            digits++;
            p++;
        }
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (digits && *p == 0) return neg ? -acc : acc;
    }
    char msg[96];
    snprintf(msg, sizeof msg, "type error: %s expects an integer", who);
    die(msg);
    return 0;
}

/* 字符串下标比 int() 更严：Python 的 "abc"[1.0] / "abc"["1"] 都是 TypeError。 */
static i64 index_arg(Val v) {
    if (v.t == T_INT || v.t == T_BOOL) return v.i;
    die("type error: string indices must be integers");
    return 0;
}

/* s[i]：只支持字符串。负下标按 Python 语义从尾部算。 */
static Val str_index(Val s, Val idxv) {
    if (s.t != T_STR) die("type error: index only supports str");
    i64 idx = index_arg(idxv);
    int n = utf8_len(s.s);
    if (idx < 0) idx += n;
    if (idx < 0 || idx >= n) die("string index out of range");
    int b0 = utf8_off(s.s, (int)idx);
    int b1 = utf8_off(s.s, (int)idx + 1);
    char *p = xstrdup_n(s.s + b0, (size_t)(b1 - b0));
    Val r; r.t = T_STR; r.i = 0; r.s = p;
    return r;
}

/* strcut(s, st, ed) == str(s)[int(st):int(ed)]，按码点切片并做 Python 式夹取。 */
static Val strcut(Val sv, Val stv, Val edv) {
    if (sv.t != T_STR) die("type error: strcut only supports str");
    i64 st = int_arg(stv, "strcut");
    i64 ed = int_arg(edv, "strcut");
    int n = utf8_len(sv.s);
    if (st < 0) st += n;
    if (ed < 0) ed += n;
    if (st < 0) st = 0;
    if (ed < 0) ed = 0;
    if (st > n) st = n;
    if (ed > n) ed = n;
    if (ed <= st) {
        Val r; r.t = T_STR; r.i = 0; r.s = "";
        return r;
    }
    int b0 = utf8_off(sv.s, (int)st);
    int b1 = utf8_off(sv.s, (int)ed);
    char *p = xstrdup_n(sv.s + b0, (size_t)(b1 - b0));
    Val r; r.t = T_STR; r.i = 0; r.s = p;
    return r;
}

static const char *type_name(Val v) {
    if (v.t == T_BOOL)  return "bool";
    if (v.t == T_INT)   return "int";
    if (v.t == T_FLOAT) return "float";
    if (v.t == T_STR)   return "str";
    return "NoneType";
}

/* 浮点格式化：最短且能原样读回同一个 double，再补 .0。
 * 同时被 print 和 to_str 使用，保证两条路径输出完全一致。 */
static void format_float(double v, char *out, size_t cap) {
    if (v == 0.0) { snprintf(out, cap, "%s", signbit(v) ? "-0.0" : "0.0"); return; }
    int found = 0;
    for (int p = 1; p <= 17; p++) {
        snprintf(out, cap, "%.*g", p, v);
        if (strtod(out, 0) == v) { found = 1; break; }
    }
    if (!found) snprintf(out, cap, "%.17g", v);
    if (!strpbrk(out, ".eE")) {
        size_t n = strlen(out);
        if (n + 2 < cap) { out[n] = '.'; out[n+1] = '0'; out[n+2] = 0; }
    }
}

/* to_str == Python str()；布尔/None 的文案与 print 一致。 */
static Val to_str(Val v) {
    if (v.t == T_STR) return v;
    char buf[96];
    if (v.t == T_BOOL) snprintf(buf, sizeof buf, "%s", v.i ? "True" : "False");
    else if (v.t == T_NULL) snprintf(buf, sizeof buf, "None");
    else if (v.t == T_FLOAT) format_float(as_d(v), buf, sizeof buf);
    else snprintf(buf, sizeof buf, "%lld", (long long)v.i);
    Val r; r.t = T_STR; r.i = 0; r.s = xstrdup_n(buf, strlen(buf));
    return r;
}

/* div(a,b) == Python a // b：先截断成整数，再向下取整。 */
static Val idiv(Val x, Val y) {
    i64 a = int_arg(x, "div");
    i64 b = int_arg(y, "div");
    if (b == 0) die("division by zero");
    if (a == INT64_MIN && b == -1) die(MSG_OVF);
    i64 q = a / b;
    i64 r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) q--;
    return num(q);
}

/* 字符串重复："ab" * 3 / 3 * "ab" */
static Val repeat(const char *s, i64 n) {
    if (n <= 0 || !s) return (Val){ T_STR, 0, "" };
    size_t len = strlen(s);
    if ((size_t)n > (size_t)(1 << 24) / (len ? len : 1)) die("string repetition too large");
    char *p = (char *)malloc(len * (size_t)n + 1);
    if (!p) die("out of memory");
    for (i64 k = 0; k < n; k++) memcpy(p + k * len, s, len);
    p[len * (size_t)n] = 0;
    Val r; r.t = T_STR; r.i = 0; r.s = p;
    return r;
}

static Val arith(int op, Val x, Val y) {
    /* 1) 字符串：只支持 + 拼接、* 重复整数；其它组合明确报错，不做隐式转换 */
    if (x.t == T_STR || y.t == T_STR) {
        if (op == I_ADD && x.t == T_STR && y.t == T_STR) {
            size_t a = strlen(x.s), b = strlen(y.s);
            char *p = (char *)malloc(a + b + 1);
            if (!p) die("out of memory");
            memcpy(p, x.s, a);
            memcpy(p + a, y.s, b);
            p[a + b] = 0;
            Val r; r.t = T_STR; r.i = 0; r.s = p;
            return r;
        }
        if (op == I_MUL && x.t == T_STR && y.t <= T_BOOL) return repeat(x.s, y.i);
        if (op == I_MUL && y.t == T_STR && x.t <= T_BOOL) return repeat(y.s, x.i);
        die("type error: string only supports + (concat) and * (repeat)");
    }
    if (x.t == T_NULL || y.t == T_NULL) die("type error: null in arithmetic");

    /* 2) 浮点：任一操作数是 float 就整体走 double（与 Impor 的 Python float 一致） */
    if (x.t == T_FLOAT || y.t == T_FLOAT) {
        double a = as_d(x), b = as_d(y);
        switch (op) {
        case I_ADD: return flt(a + b);
        case I_SUB: return flt(a - b);
        case I_MUL: return flt(a * b);
        case I_DIV:
            if (b == 0.0) die("division by zero");
            return flt(a / b);
        case I_MOD: {
            if (b == 0.0) die("modulo by zero");
            double r = a - b * (double)((i64)(a / b));    /* 先按截断取整 */
            if (r != 0.0 && ((r < 0.0) != (b < 0.0))) r += b;  /* 改成 Python 的地板语义 */
            return flt(r);
        }
        default: die("bad float operator");
        }
    }

    /* 3) 整数：加减乘带溢出检测；除法是真除法（Impor 的 / 返回 float），取模按 Python 地板语义 */
    i64 a = x.i, b = y.i, r = 0;
    switch (op) {
    case I_ADD: if (ovf_add(a, b, &r)) die(MSG_OVF); return num(r);
    case I_SUB: if (ovf_sub(a, b, &r)) die(MSG_OVF); return num(r);
    case I_MUL: if (ovf_mul(a, b, &r)) die(MSG_OVF); return num(r);
    case I_NEG: if (a == INT64_MIN) die(MSG_OVF); return num(-a);
    case I_DIV: {
        if (b == 0) die("division by zero");
        /* 真除法：Impor 里 17 / 5 = 3.4，所以这里必须给 float 而不是整除 */
        return flt((double)a / (double)b);
    }
    default: {
        if (b == 0) die("modulo by zero");
        if (a == INT64_MIN && b == -1) return num(0);
        i64 m = a % b;
        if (m != 0 && ((m < 0) != (b < 0))) m += b;
        return num(m);
    }
    }
}

static int cmp(int op, Val x, Val y) {
    /* 字符串：逐字符比较（与 Impor 的字典序一致） */
    if (x.t == T_STR && y.t == T_STR) {
        int c = strcmp(x.s ? x.s : "", y.s ? y.s : "");
        switch (op) {
        case I_EQ: return c == 0;
        case I_NE: return c != 0;
        case I_LT: return c < 0;
        case I_LE: return c <= 0;
        case I_GT: return c > 0;
        default:   return c >= 0;
        }
    }
    /* 浮点参与比较时按 double 比；int/bool/float 之间允许混合比较 */
    if (x.t == T_FLOAT || y.t == T_FLOAT) {
        double a = as_d(x), b = as_d(y);
        switch (op) {
        case I_LT: return a < b;
        case I_LE: return a <= b;
        case I_GT: return a > b;
        case I_GE: return a >= b;
        case I_EQ: return a == b;
        default:   return a != b;
        }
    }
    i64 a = x.i, b = y.i;
    switch (op) {
    case I_LT: return a < b;
    case I_LE: return a <= b;
    case I_GT: return a > b;
    case I_GE: return a >= b;
    case I_EQ: return (a == b) && (x.t == y.t || (x.t <= T_BOOL && y.t <= T_BOOL));
    default:   return (a != b);
    }
}

/* 浮点打印：选最短的、能原样读回同一个 double 的十进制写法，再补 .0，
 * 这样 5.0 / 3.4 / 0.30000000000000004 的输出与 Impor（Python repr）一致。 */
static void print_float(double v) {
    char buf[64];
    format_float(v, buf, sizeof buf);
    fputs(buf, stdout);
}

static void print_val(Val v) {
    if (v.t == T_STR) fputs(v.s ? v.s : "", stdout);
    else if (v.t == T_NULL) fputs("None", stdout);
    else if (v.t == T_BOOL) fputs(v.i ? "True" : "False", stdout);
    else if (v.t == T_FLOAT) print_float(as_d(v));
    else printf("%lld", (long long)v.i);
}

/* =============================================================================
 * 主循环
 * -----------------------------------------------------------------------------
 * 两个热点优先走单态快速路径（整数加法、整数局部变量读取），命中就 continue，
 * 不进 switch。快速路径里同样保留溢出检测——不因为“快”而悄悄丢掉正确性。
 * ========================================================================== */
int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: cimpor <file.imporc>\n");
        return 2;
    }
    load(argv[1]);

    i64 pc = 0, fp = 0;
    int sp = MAX_LOCAL;

    for (;;) {
        Ins  in = code[pc];
        int  op = in.op;
        i64  a = in.a, b = in.b;
        pc++;

        /* 热点 1：整数 + 整数 */
        if (op == I_ADD && sp >= 2 && stk[sp-1].t <= T_BOOL && stk[sp-2].t <= T_BOOL) {
            i64 r;
            if (ovf_add(stk[sp-2].i, stk[sp-1].i, &r)) die(MSG_OVF);
            stk[sp-2].i = r;
            sp--;
            continue;
        }
        /* 热点 2：读整数局部变量 */
        if (op == I_LOAD && stk[fp + a].t == T_INT) {
            stk[sp++] = stk[fp + a];
            continue;
        }

        switch (op) {
        case I_PUSH:   stk[sp++] = num(a); break;
        case I_PUSHD:  stk[sp++] = flt(dbls[a]); break;
        case I_PUSHS:  { Val v; v.t = T_STR; v.i = 0; v.s = strs[a]; stk[sp++] = v; break; }
        case I_PUSHT:  stk[sp++] = boolean(1); break;
        case I_PUSHF:  stk[sp++] = boolean(0); break;
        case I_PUSHN:  { Val v; v.t = T_NULL; v.i = 0; v.s = 0; stk[sp++] = v; break; }
        case I_LOAD:   stk[sp] = stk[fp + a]; sp++; break;
        case I_STORE:  stk[fp + a] = stk[--sp]; break;
        case I_GLOAD:  stk[sp++] = g[a]; break;
        case I_GSTORE: g[a] = stk[--sp]; break;

        case I_ADD: case I_SUB: case I_MUL: case I_DIV: case I_MOD:
            sp--;
            stk[sp-1] = arith(op, stk[sp-1], stk[sp]);
            break;

        case I_LT: case I_LE: case I_GT: case I_GE: case I_EQ: case I_NE:
            sp--;
            stk[sp-1] = boolean(cmp(op, stk[sp-1], stk[sp]));
            break;

        case I_NEG: stk[sp-1] = arith(I_NEG, stk[sp-1], num(0)); break;
        case I_NOT: stk[sp-1] = boolean(!truthy(stk[sp-1])); break;

        case I_LEN:
            if (stk[sp-1].t != T_STR) die("type error: len only supports str");
            stk[sp-1] = num(utf8_len(stk[sp-1].s));
            break;
        case I_TYPE: {
            Val v; v.t = T_STR; v.i = 0; v.s = (char *)type_name(stk[sp-1]);
            stk[sp-1] = v;
            break;
        }
        case I_TOSTR:
            stk[sp-1] = to_str(stk[sp-1]);
            break;
        case I_IDIV:
            sp--;
            stk[sp-1] = idiv(stk[sp-1], stk[sp]);
            break;
        case I_STRCUT:
            sp -= 2;                       /* [s, st, ed] -> 结果落回 s 的位置 */
            stk[sp-1] = strcut(stk[sp-1], stk[sp], stk[sp+1]);
            break;
        case I_IDX:
            sp--;
            stk[sp-1] = str_index(stk[sp-1], stk[sp]);
            break;

        case I_JMP: pc = a; break;
        case I_JZ:  if (!truthy(stk[--sp])) pc = a; break;

        case I_CALL: {
            /* 先判深度、再写返回栈：不留“爆栈才崩”的路径 */
            if (depth >= MAX_DEPTH - 8) die("call depth exceeded (max 4096 frames)");
            Fn f = fns[a];
            if (sp - f.nargs < 0) die("stack underflow on call");
            retpc[depth] = pc;
            retfp[depth] = fp;
            depth++;
            long nf = (long)(sp - f.nargs);
            sp = (int)(nf + f.nslots);
            fp = nf;
            pc = f.entry;
            break;
        }
        case I_RET: {
            Val r = stk[sp-1];
            sp = (int)fp;
            depth--;
            fp = retfp[depth];
            pc = retpc[depth];
            stk[sp++] = r;
            break;
        }

        case I_PRINT: {
            i64 n = a, base = (i64)sp - n;
            for (i64 k = 0; k < n; k++) {
                if (k) fputc(' ', stdout);
                print_val(stk[base + k]);
            }
            fputc('\n', stdout);
            sp = (int)base;
            break;
        }

        case I_POP: sp--; break;

        case I_INC: {
            i64 r;
            if (ovf_add(stk[fp + a].i, 1, &r)) die(MSG_OVF);
            stk[fp + a].i = r;
            break;
        }
        case I_ADD_LL: {
            i64 r;
            if (ovf_add(stk[fp + a].i, stk[fp + b].i, &r)) die(MSG_OVF);
            stk[fp + a].i = r;
            break;
        }

        case I_HALT: return 0;
        default: die("bad instruction");
        }
        (void)b;
    }
}
