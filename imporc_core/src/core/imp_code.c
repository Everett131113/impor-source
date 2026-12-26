/* imp_code.c —— 字节码块、常量池、函数对象、反汇编 */
#include "imp_code.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imp_obj.h"

/* ---------------- 指令表 ---------------- */

static const int8_t g_op_size[OP_COUNT] = {
    0, 0, 4, 4, 0, 0, 0, 2, 2, 4, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 4, 4, 2, 2, 4, 4, 2, 4, 4, 4, 4, 2, 0, 0, 0, 0, 2, 0, 4,
    2, 2, 8, 4, 0, 0, 0,
    0, 0, 0, 0,
    15, 15, 11,
    13, 10, 16, 3, 11, 10
};

static const char *g_op_names[OP_COUNT] = {
    "NOP", "HALT", "CONST", "INT", "NIL", "TRUE", "FALSE", "LOAD_LOCAL", "STORE_LOCAL", "LOAD_GLOBAL", "STORE_GLOBAL", "POP", "DUP", "SWAP", "ADD", "SUB", "MUL", "DIV", "MOD", "FLOORDIV", "POW", "NEG", "NOT", "BAND", "BOR", "BXOR", "BNOT", "SHL", "SHR", "EQ", "NE", "LT", "LE", "GT", "GE", "JUMP", "JUMP_IF_FALSE", "JUMP_IF_FALSE_KEEP", "JUMP_IF_TRUE_KEEP", "BUILD_LIST", "BUILD_DICT", "BUILD_CLASS", "BUILD_CLASS_EXT", "NEW", "GET_ATTR", "SET_ATTR", "CALL_METHOD", "CALL_SUPER", "BUILD_SET", "SUBSCR", "STORE_SUBSCR", "IN", "LEN", "CALL", "RET", "BUILD_FUNC",
    "LOAD_UPVAL", "STORE_UPVAL", "CLOSURE", "TRY", "END_TRY", "THROW", "INSTANCE_OF",
    "WITH_ENTER", "WITH_EXIT", "SLICE", "ITERKEYS",
    "SUPER_INC_G", "SUPER_LT_JIF", "SUPER_INC_L",
    "SUPER_LCMP_JIF", "SUPER_CALLG_L1", "SUPER_CALLG_LS1", "SUPER_RET_L",
    "SUPER_LCMPL_JIF",
    "SUPER_LABIN_L"
};

int imp_op_operand_size(uint8_t op) { return op < OP_COUNT ? g_op_size[op] : 0; }
const char *imp_op_name(uint8_t op) { return op < OP_COUNT ? g_op_names[op] : "?"; }

/* ---------------- 常量池 / 代码段 ---------------- */

void imp_chunk_init(ImpChunk *c)
{
    memset(c, 0, sizeof(*c));
}

void imp_chunk_free(ImpChunk *c)
{
    free(c->code);
    free(c->lines);
    free(c->consts);
    memset(c, 0, sizeof(*c));
}

static int grow(ImpChunk *c, uint32_t need)
{
    if (c->len + need <= c->cap) return 0;
    {
        uint32_t cap = c->cap ? c->cap : 256;
        uint8_t *nc;
        uint32_t *nl;
        while (cap < c->len + need) cap *= 2;
        nc = (uint8_t *)realloc(c->code, cap);
        if (!nc) return -1;
        c->code = nc;
        nl = (uint32_t *)realloc(c->lines, cap * sizeof(uint32_t));
        if (!nl) return -1;
        c->lines = nl;
        c->cap = cap;
    }
    return 0;
}

uint32_t imp_chunk_add_const(ImpChunk *c, ImpV v)
{
    uint32_t i;
    /* 线性去重：常量池一般几十个，超过 64 个就放弃去重（免得编译期变 O(n²)） */
    if (c->nconst <= 64) {
        for (i = 0; i < c->nconst; i++) if (c->consts[i] == v) return i;
    }
    if (c->nconst == c->cconst) {
        uint32_t cap = c->cconst ? c->cconst * 2 : 32;
        ImpV *nc = (ImpV *)realloc(c->consts, cap * sizeof(ImpV));
        if (!nc) return 0;
        c->consts = nc;
        c->cconst = cap;
    }
    c->consts[c->nconst] = v;
    return c->nconst++;
}

ImpV imp_chunk_const(ImpChunk *c, uint32_t k)
{
    return k < c->nconst ? c->consts[k] : imp_v_nil();
}

static void raw_byte(ImpChunk *c, uint8_t b, uint32_t line)
{
    if (grow(c, 1) != 0) return;
    c->code[c->len] = b;
    c->lines[c->len] = line;
    c->len++;
}

void imp_emit(ImpChunk *c, uint8_t op, uint32_t line) { raw_byte(c, op, line); }
void imp_emit_u8(ImpChunk *c, uint8_t x, uint32_t line) { raw_byte(c, x, line); }

void imp_emit_u16(ImpChunk *c, uint16_t x, uint32_t line)
{
    raw_byte(c, (uint8_t)(x & 0xFF), line);
    raw_byte(c, (uint8_t)((x >> 8) & 0xFF), line);
}

void imp_emit_u32(ImpChunk *c, uint32_t x, uint32_t line)
{
    raw_byte(c, (uint8_t)(x & 0xFF), line);
    raw_byte(c, (uint8_t)((x >> 8) & 0xFF), line);
    raw_byte(c, (uint8_t)((x >> 16) & 0xFF), line);
    raw_byte(c, (uint8_t)((x >> 24) & 0xFF), line);
}

void imp_emit_i32(ImpChunk *c, int32_t x, uint32_t line) { imp_emit_u32(c, (uint32_t)x, line); }

uint32_t imp_emit_jump(ImpChunk *c, uint8_t op, uint32_t line)
{
    uint32_t at;
    imp_emit(c, op, line);
    at = c->len;
    imp_emit_i32(c, 0, line);
    return at;
}

static void write_i32(ImpChunk *c, uint32_t at, int32_t x)
{
    if (at + 4 > c->len) return;
    c->code[at + 0] = (uint8_t)((uint32_t)x & 0xFF);
    c->code[at + 1] = (uint8_t)(((uint32_t)x >> 8) & 0xFF);
    c->code[at + 2] = (uint8_t)(((uint32_t)x >> 16) & 0xFF);
    c->code[at + 3] = (uint8_t)(((uint32_t)x >> 24) & 0xFF);
}

void imp_patch_jump(ImpChunk *c, uint32_t at) { imp_patch_jump_to(c, at, c->len); }

void imp_patch_jump_to(ImpChunk *c, uint32_t at, uint32_t target)
{
    /* 偏移量相对「操作数末尾」 */
    write_i32(c, at, (int32_t)((int64_t)target - (int64_t)(at + 4)));
}

/* ---------------- 函数对象 ---------------- */

static void func_trace(ImpObj *o, void (*mark)(ImpV))
{
    ImpFunc *f = (ImpFunc *)imp_obj_payload(o);
    uint32_t i;
    int dbg = getenv("IMP_DBG_GC2") ? 1 : 0;
    if (dbg)
        fprintf(stderr, "[dbg] func_trace o=%p func=%p nconst=%u nupvals=%u consts=%p upvals=%p\n",
                (void *)o, (void *)f, (unsigned)f->chunk.nconst, (unsigned)f->nupvals,
                (void *)f->chunk.consts, (void *)f->upvals);
    for (i = 0; i < f->chunk.nconst; i++) {
        /* getenv 必须提到循环外：以前每次 GC 的每个常量都 getenv 一次，
         * 正式运行时白付几十万次字符串查找。 */
        if (dbg) { fprintf(stderr, "[dbg]   const[%u] tag=%d\n", i, imp_v_tag(f->chunk.consts[i])); fflush(stderr); }
        mark(f->chunk.consts[i]);
    }
    /* 编译期「函数原型」只有 nupvals 计数、没有 upvals 数组：imp_func_new 出来是
     * upvals=NULL，imp_parse 之后才把 nupvals 写成捕获个数（imp_parse.c:778/1477），
     * 真正的数组由运行时 OP_CLOSURE 在实例上分配。原型对象照样会被 GC 扫到，
     * 这里不判空就是空指针加偏移（实测：任何带捕获的函数一 import 就 0xC0000005，
     * 崩在这一行）。 */
    if (f->upvals)
        for (i = 0; i < f->nupvals; i++) mark(f->upvals[i]);   /* 捕获值也是引用 */
    /* 5.19 修（P0）：模块字典也必须标。顶层 var 全存在 fn->mod 这张 dict 里，
     * 以前这里漏了它 —— 函数对象是唯一能到达模块字典的路径，mark 链条到这里就断了，
     * 于是第一次整堆回收会把模块字典连同里面所有顶层变量一起收掉。
     * 表现为：循环跑到一万多次（第一次 GC）后 a 从 list 变成 int 0 / nil，退出码还是 0。 */
    mark(f->mod);
}

static void func_release(ImpObj *o)
{
    ImpFunc *f = (ImpFunc *)imp_obj_payload(o);
    imp_chunk_free(&f->chunk);
    free(f->upvals);
    f->upvals = NULL;
    f->nupvals = 0;
    f->mod = 0;              /* 0 位型：tag 0 = PTR 且载荷 0，按 nil 处理 */
    f->mod = imp_v_nil();
    free(f->name);
    f->name = NULL;
}

void imp_func_register(void)
{
    imp_gc_register_type(IMP_OT_FUNC, func_trace, func_release);
}

ImpFunc *imp_func_new(const char *name, int arity)
{
    size_t n = name ? strlen(name) : 0;
    ImpFunc *f = (ImpFunc *)imp_obj_new(IMP_OT_FUNC, sizeof(ImpFunc));
    if (!f) return NULL;
    imp_chunk_init(&f->chunk);
    f->arity = (uint16_t)(arity < 0 ? 0 : arity);
    f->nlocals = f->arity;
    f->bi = -1;
    f->upvals = NULL;
    f->nupvals = 0;
    f->name = (char *)malloc(n + 1);
    if (f->name) {
        if (n) memcpy(f->name, name, n);
        f->name[n] = 0;
    }
    return f;
}

ImpV imp_func_value(ImpFunc *f) { return imp_v_ptr(f); }

ImpFunc *imp_v_as_func(ImpV v)
{
    ImpObj *o;
    if (!imp_v_is_ptr(v)) return NULL;
    o = imp_obj_of(imp_v_as_ptr(v));
    if (o->type != IMP_OT_FUNC) return NULL;
    return (ImpFunc *)imp_v_as_ptr(v);
}

/* ---------------- 超指令融合 ---------------- */

static uint16_t so_u16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t so_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void so_w32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* 只改写操作码字节（以及 SUB 的立即数取反），指令总长一个字节都不动。
 * 这样所有相对跳转、TRY 的绝对位置、反汇编偏移全部仍然成立。 */
void imp_chunk_superopt(ImpChunk *c)
{
    uint32_t ip = 0;
    int changed = 0;
    if (!c || !c->code || !c->len) return;
    while (ip < c->len) {
        uint8_t op = c->code[ip];
        uint8_t *p = c->code + ip;

        /* A：global[name] += imm —— [LOAD_GLOBAL n4][INT imm4][ADD|SUB][STORE_GLOBAL n4]，16 字节 */
        if (op == OP_LOAD_GLOBAL && ip + 16 <= c->len
            && p[5] == OP_INT && (p[10] == OP_ADD || p[10] == OP_SUB)
            && p[11] == OP_STORE_GLOBAL
            && so_u32(p + 1) == so_u32(p + 12)) {
            int32_t imm = (int32_t)so_u32(p + 6);
            if (p[10] == OP_SUB) {
                if (imm == (-2147483647 - 1)) { ip += 16; continue; }   /* -INT32_MIN 溢出，别动 */
                imm = -imm;
                so_w32(p + 6, (uint32_t)imm);
            }
            p[0] = OP_SUPER_INC_G;
            changed = 1;
            ip += 16;
            continue;
        }

        /* B：if !(global[name] < imm) 跳 —— [LOAD_GLOBAL n4][INT imm4][LT][JUMP_IF_FALSE r4]，16 字节 */
        if (op == OP_LOAD_GLOBAL && ip + 16 <= c->len
            && p[5] == OP_INT && p[10] == OP_LT && p[11] == OP_JUMP_IF_FALSE) {
            p[0] = OP_SUPER_LT_JIF;
            changed = 1;
            ip += 16;
            continue;
        }

        /* C：base[slot] += imm —— [LOAD_LOCAL s2][INT imm4][ADD|SUB][STORE_LOCAL s2]，12 字节 */
        if (op == OP_LOAD_LOCAL && ip + 12 <= c->len
            && p[3] == OP_INT && (p[8] == OP_ADD || p[8] == OP_SUB)
            && p[9] == OP_STORE_LOCAL
            && so_u16(p + 1) == so_u16(p + 10)) {
            int32_t imm = (int32_t)so_u32(p + 4);
            if (p[8] == OP_SUB) {
                if (imm == (-2147483647 - 1)) { ip += 12; continue; }
                imm = -imm;
                so_w32(p + 4, (uint32_t)imm);
            }
            p[0] = OP_SUPER_INC_L;
            changed = 1;
            ip += 12;
            continue;
        }

        /* H：base[dst] = base[dst] ADD|SUB base[src] ——
         * [LOAD_LOCAL d2][LOAD_LOCAL s2][ADD|SUB][STORE_LOCAL d2]，10 字节。
         * `total = total + x` 这种累加器写法：热循环每轮省 3 次派发。 */
        if (op == OP_LOAD_LOCAL && ip + 10 <= c->len
            && p[3] == OP_LOAD_LOCAL && (p[6] == OP_ADD || p[6] == OP_SUB)
            && p[7] == OP_STORE_LOCAL
            && so_u16(p + 1) == so_u16(p + 8)) {
            p[0] = OP_SUPER_LABIN_L;
            changed = 1;
            ip += 10;
            continue;
        }

        /* D：if !(base[slot] CMP imm) 跳 —— [LOAD_LOCAL s2][INT imm4][LT|LE|GT|GE][JUMP_IF_FALSE r4]，14 字节。
         * 递归的第一句 `if n < 2` 就是这条。 */
        if (op == OP_LOAD_LOCAL && ip + 14 <= c->len
            && p[3] == OP_INT
            && (p[8] == OP_LT || p[8] == OP_LE || p[8] == OP_GT || p[8] == OP_GE)
            && p[9] == OP_JUMP_IF_FALSE) {
            p[0] = OP_SUPER_LCMP_JIF;
            changed = 1;
            ip += 14;
            continue;
        }

        /* E：f(base[slot] - imm) —— [LOAD_GLOBAL f4][LOAD_LOCAL s2][INT imm4][SUB][CALL 1]，17 字节。
         * `return fib(n - 1)` 里的调用点。实参个数固定 1，其它个数不融合。 */
        if (op == OP_LOAD_GLOBAL && ip + 17 <= c->len
            && p[5] == OP_LOAD_LOCAL && p[8] == OP_INT && p[13] == OP_SUB
            && p[14] == OP_CALL && so_u16(p + 15) == 1) {
            p[0] = OP_SUPER_CALLG_LS1;
            changed = 1;
            ip += 17;
            continue;
        }

        /* F：f(base[slot]) —— [LOAD_GLOBAL f4][LOAD_LOCAL s2][CALL 1]，11 字节 */
        if (op == OP_LOAD_GLOBAL && ip + 11 <= c->len
            && p[5] == OP_LOAD_LOCAL && p[8] == OP_CALL && so_u16(p + 9) == 1) {
            p[0] = OP_SUPER_CALLG_L1;
            changed = 1;
            ip += 11;
            continue;
        }

        /* D2：if !(base[a] CMP base[b]) 跳 —— [LOAD_LOCAL][s2][LOAD_LOCAL][t2][CMP][JIF][rel4]，12 字节。
         * `while i < n` 这种「局部变量互相比较」的循环头。 */
        if (op == OP_LOAD_LOCAL && ip + 12 <= c->len
            && p[3] == OP_LOAD_LOCAL
            && (p[6] == OP_LT || p[6] == OP_LE || p[6] == OP_GT || p[6] == OP_GE)
            && p[7] == OP_JUMP_IF_FALSE) {
            p[0] = OP_SUPER_LCMPL_JIF;
            changed = 1;
            ip += 12;
            continue;
        }

        /* G：return base[slot] —— [LOAD_LOCAL s2][RET]，4 字节 */
        if (op == OP_LOAD_LOCAL && ip + 4 <= c->len && p[3] == OP_RET) {
            p[0] = OP_SUPER_RET_L;
            changed = 1;
            ip += 4;
            continue;
        }

        ip += 1 + (uint32_t)imp_op_operand_size(op);
    }
    (void)changed;
}

/* 递归到常量池里的每个函数对象，一个模块的字节码只扫一遍（带深度上限防环）。 */
static void superopt_deep(ImpFunc *f, int depth)
{
    uint32_t i;
    if (!f || depth > 64) return;
    imp_chunk_superopt(&f->chunk);
    for (i = 0; i < f->chunk.nconst; i++) {
        ImpFunc *g = imp_v_as_func(f->chunk.consts[i]);
        if (g && g != f) superopt_deep(g, depth + 1);
    }
}

void imp_chunk_superopt_deep(ImpFunc *f) { superopt_deep(f, 0); }

/* ---------------- 反汇编 ---------------- */

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

void imp_chunk_disasm(const ImpChunk *c, const char *title)
{
    uint32_t ip = 0;
    printf("=== %s（%u 字节，%u 个常量） ===\n", title ? title : "chunk", c->len, c->nconst);
    while (ip < c->len) {
        uint8_t op = c->code[ip];
        int sz = imp_op_operand_size(op);
        printf("  %04u  L%-4u %-22s", ip, c->lines[ip], imp_op_name(op));
        if (op == OP_CONST || op == OP_BUILD_FUNC) {
            uint32_t k = rd_u32(c->code + ip + 1);
            uint32_t t = (k < c->nconst) ? (uint32_t)imp_v_tag(c->consts[k]) : 99u;
            printf(" %u", k);
            if (t == IMP_TAG_PTR) {
                ImpObj *o = imp_obj_of(imp_v_as_ptr(c->consts[k]));
                if (o->type == IMP_OT_STR) {
                    ImpV s = c->consts[k];
                    printf("  ; str \"%s\"", imp_str_data(s));
                } else if (o->type == IMP_OT_FUNC) {
                    ImpFunc *f = (ImpFunc *)imp_v_as_ptr(c->consts[k]);
                    printf("  ; func %s/%u", f->name ? f->name : "?", f->arity);
                }
            } else if (t == IMP_TAG_INT) {
                printf("  ; %d", imp_v_as_int(c->consts[k]));
            } else if (t == -1) {
                printf("  ; %g", imp_v_as_double(c->consts[k]));
            }
        } else if (sz == 4) {
            int32_t x = (int32_t)rd_u32(c->code + ip + 1);
            if (op >= OP_JUMP && op <= OP_JUMP_IF_TRUE_KEEP) printf(" → %04lld", (long long)(ip + 5 + x));
            else if (op == OP_INT) printf(" %d", x);
            else printf(" %d", x);
        } else if (sz == 2) {
            printf(" %u", (unsigned)(c->code[ip + 1] | (c->code[ip + 2] << 8)));
        }
        printf("\n");
        ip += 1 + (uint32_t)sz;
    }
}