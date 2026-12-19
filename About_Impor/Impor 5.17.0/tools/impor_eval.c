/* impor_eval.c — Impor 原生解释器（C 实现，不依赖 Python）
 *
 * 目标：覆盖 Impor 完整语义，可直接运行 .impor 脚本，并为原生 DAP 提供运行时。
 * 复用 tools/front_core.h 的词法与语法内核（455 文件解析零诊断）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include "front_core.h"

#ifdef _WIN32
/* 只声明用到的 Win32 入口，避免依赖 windows.h 的完整头文件链 */
__declspec(dllimport) void *__stdcall LoadLibraryA(const char *name);
__declspec(dllimport) void *__stdcall GetProcAddress(void *mod, const char *name);
__declspec(dllimport) int __stdcall FreeLibrary(void *mod);
#endif

/* ================= 内存工具 ================= */

static void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) { fprintf(stderr, "impor: 内存不足\n"); exit(70); }
    return p;
}

static void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) { fprintf(stderr, "impor: 内存不足\n"); exit(70); }
    return q;
}

static char *xstrdup(const char *s)
{
    size_t n;
    char *p;
    if (!s) return 0;
    n = strlen(s);
    p = (char *)xmalloc(n + 1);
    memcpy(p, s, n + 1);
    return p;
}

static char *xstrndup(const char *s, int n)
{
    char *p;
    if (n < 0) n = 0;
    p = (char *)xmalloc((size_t)n + 1);
    if (n) memcpy(p, s, (size_t)n);
    p[n] = 0;
    return p;
}

/* ================= UTF-8 ================= */

static int u8_clen(unsigned char c)
{
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

static int u8_len(const char *s, int n)
{
    int i = 0, k = 0;
    while (i < n) {
        int c = u8_clen((unsigned char)s[i]);
        if (c < 1) c = 1;
        i += c;
        k++;
    }
    return k;
}

/* 第 idx 个字符（0 起）的字节偏移；越界返回 -1 */
static int u8_off(const char *s, int n, int idx)
{
    int i = 0, k = 0;
    if (idx < 0) return -1;
    while (i < n) {
        if (k == idx) return i;
        i += u8_clen((unsigned char)s[i]);
        k++;
    }
    return (k == idx) ? i : -1;
}

static int u8_decode(const char *s, int n, int off, unsigned int *cp)
{
    unsigned char c;
    int len, i;
    unsigned int v;
    if (off >= n) { *cp = 0; return 0; }
    c = (unsigned char)s[off];
    len = u8_clen(c);
    if (off + len > n) len = 1;
    if (len == 1) { *cp = c; return 1; }
    v = c & (0xFF >> (len + 1));
    for (i = 1; i < len; i++)
        v = (v << 6) | ((unsigned char)s[off + i] & 0x3F);
    *cp = v;
    return len;
}

static int u8_encode(unsigned int cp, char *out)
{
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* ================= 值 ================= */

enum {
    V_NULL = 0, V_BOOL, V_INT, V_FLT, V_STR,
    V_LIST, V_DICT, V_FN, V_CLS, V_INST, V_BUILTIN, V_SUPER
};

typedef struct Val Val;
typedef struct Env Env;
typedef struct Cls Cls;

struct Cls {
    char *name;
    Val *base;
    Env *env;          /* 类体环境（方法、类字段） */
    Cls *next;         /* 所有类的链，便于类型名反查 */
};

struct Val {
    int t;
    long long i;       /* V_INT / V_BOOL */
    double f;          /* V_FLT */
    char *s;           /* V_STR */
    int slen;
    Val **a;           /* V_LIST 元素；V_DICT 键 */
    Val **b;           /* V_DICT 值 */
    int n, cap;
    Node *fn;          /* V_FN 定义结点 */
    Env *env;          /* V_FN 闭包环境 */
    Cls *cls;          /* V_CLS / V_INST 的类 */
    Val *self;         /* V_INST */
    const char *bi;    /* V_BUILTIN 名 */
};

static Val *v_new(int t)
{
    Val *v = (Val *)xmalloc(sizeof(Val));
    memset(v, 0, sizeof(Val));
    v->t = t;
    return v;
}

static Val *v_null(void)
{
    static Val *n = 0;
    if (!n) n = v_new(V_NULL);
    return n;
}

static Val *v_bool(int b)
{
    Val *v = v_new(V_BOOL);
    v->i = b ? 1 : 0;
    return v;
}

static Val *v_int(long long i)
{
    Val *v = v_new(V_INT);
    v->i = i;
    return v;
}

static Val *v_flt(double f)
{
    Val *v = v_new(V_FLT);
    v->f = f;
    return v;
}

static Val *v_strn(const char *s, int n)
{
    Val *v = v_new(V_STR);
    v->s = xstrndup(s, n);
    v->slen = n;
    return v;
}

static Val *v_str(const char *s)
{
    return v_strn(s, s ? (int)strlen(s) : 0);
}

static Val *v_list(void)
{
    Val *v = v_new(V_LIST);
    return v;
}

static Val *v_dict(void)
{
    Val *v = v_new(V_DICT);
    return v;
}

static void list_push(Val *l, Val *x)
{
    if (l->n >= l->cap) {
        l->cap = l->cap ? l->cap * 2 : 8;
        l->a = (Val **)xrealloc(l->a, sizeof(Val *) * (size_t)l->cap);
    }
    l->a[l->n++] = x;
}

/* ================= 环境 ================= */

struct Env {
    Env *outer;
    char **names;
    Val **vals;
    char *kinds;       /* 0 = var, 1 = const */
    char **annot;      /* 声明时的类型标注（float / int / str ...），无标注为 0 */
    int n, cap;
};

static const char *g_pending_annot = 0;
static char *val_str(Val *v);
static int truthy(Val *v);

static Val *coerce_to(const char *ty, Val *v)
{
    if (!ty || !v) return v;
    if (!strcmp(ty, "float") || !strcmp(ty, "double")) {
        if (v->t == V_INT) return v_flt((double)v->i);
        if (v->t == V_BOOL) return v_flt(v->i ? 1.0 : 0.0);
    } else if (!strcmp(ty, "int")) {
        if (v->t == V_FLT) return v_int((long long)v->f);
        if (v->t == V_BOOL) return v_int(v->i);
    } else if (!strcmp(ty, "str") || !strcmp(ty, "string")) {
        if (v->t != V_STR) return v_str(val_str(v));
    } else if (!strcmp(ty, "bool")) {
        return v_bool(truthy(v));
    }
    return v;
}

static Env *env_new(Env *outer)
{
    Env *e = (Env *)xmalloc(sizeof(Env));
    memset(e, 0, sizeof(Env));
    e->outer = outer;
    return e;
}

static int env_find(Env *e, const char *name)
{
    int i;
    for (i = 0; i < e->n; i++)
        if (strcmp(e->names[i], name) == 0) return i;
    return -1;
}

static void env_def(Env *e, const char *name, Val *v, int isconst)
{
    int i = env_find(e, name);
    if (i >= 0) {
        e->vals[i] = v;
        e->kinds[i] = (char)isconst;
        g_pending_annot = 0;
        return;
    }
    if (e->n >= e->cap) {
        e->cap = e->cap ? e->cap * 2 : 8;
        e->names = (char **)xrealloc(e->names, sizeof(char *) * (size_t)e->cap);
        e->vals = (Val **)xrealloc(e->vals, sizeof(Val *) * (size_t)e->cap);
        e->kinds = (char *)xrealloc(e->kinds, (size_t)e->cap);
        e->annot = (char **)xrealloc(e->annot, sizeof(char *) * (size_t)e->cap);
    }
    e->names[e->n] = xstrdup(name);
    e->vals[e->n] = v;
    e->kinds[e->n] = (char)isconst;
    e->annot[e->n] = g_pending_annot ? xstrdup(g_pending_annot) : 0;
    g_pending_annot = 0;
    e->n++;
}

static int env_lookup(Env *e, const char *name, Val **out)
{
    Env *c;
    for (c = e; c; c = c->outer) {
        int i = env_find(c, name);
        if (i >= 0) { *out = c->vals[i]; return 1; }
    }
    return 0;
}

/* 赋值：找到最近的定义处并更新 */
static int env_assign(Env *e, const char *name, Val *v, int *was_const)
{
    Env *c;
    for (c = e; c; c = c->outer) {
        int i = env_find(c, name);
        if (i >= 0) {
            if (c->kinds[i]) { *was_const = 1; return 1; }
            c->vals[i] = coerce_to(c->annot[i], v);
            *was_const = 0;
            return 1;
        }
    }
    return 0;
}

/* ================= 控制流与异常 ================= */

enum { C_NORMAL = 0, C_BREAK, C_CONTINUE, C_RETURN, C_THROW, C_EXIT };

static int g_thrown = 0;
static char *g_exc_name = 0;
static char *g_exc_msg = 0;
static int g_exc_line = 0;
static void (*g_dbg_exc_hook)(void) = 0;   /* 调试器：异常抛出点回调 */
static Val *g_retval = 0;
static Val *g_last_val = 0;   /* 隐式返回：函数体最后一条表达式语句的值 */
static int g_exit_code = 0;
static int g_had_error = 0;

static void throw_exc(const char *name, const char *msg, int line)
{
    g_thrown = 1;
    g_exc_name = xstrdup(name ? name : "RuntimeError");
    g_exc_msg = xstrdup(msg ? msg : "");
    g_exc_line = line;
    if (g_dbg_exc_hook) g_dbg_exc_hook();
}

static void throw_fmt(const char *name, int line, const char *fmt, ...);

#include <stdarg.h>

static void throw_fmt(const char *name, int line, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    throw_exc(name, buf, line);
}

static void clear_exc(void)
{
    g_thrown = 0;
    g_exc_name = 0;
    g_exc_msg = 0;
    g_exc_line = 0;
}

/* ================= 前向声明 ================= */

static Val *ev(Node *n, Env *e);
static int ex(Node *n, Env *e);
static Val *call_value(Val *fn, Val **args, int n, int line);
static char *val_str(Val *v);        /* 显示（str()） */
static char *val_repr(Val *v);       /* 带引号（repr()） */
static char *read_all(const char *path, int *out_len);
static char *str_trim(const char *s);
static char *str_upper(const char *s);

/* ================= 调试钩子（供原生 DAP 注入，普通运行时全为空） ================= */

typedef struct {
    const char *name;   /* 函数名；顶层脚本为 "<module>" */
    int line;           /* 当前正在执行的行 */
    Env *env;           /* 该帧的局部环境，供变量查看 */
} DbgFrame;

#define DBG_MAX_FRAMES 256

static DbgFrame g_frames[DBG_MAX_FRAMES];
static int g_ndepth = 0;
static void (*g_dbg_hook)(Node *n) = 0;

static int dbg_push(const char *name, int line)
{
    int saved = g_ndepth;
    if (g_ndepth < DBG_MAX_FRAMES) {
        g_frames[g_ndepth].name = name;
        g_frames[g_ndepth].line = line;
        g_frames[g_ndepth].env = 0;
        g_ndepth++;
    }
    return saved;
}

static void dbg_pop(int saved) { g_ndepth = saved; }

static void dbg_bind_env(Env *env)
{
    if (g_ndepth > 0) g_frames[g_ndepth - 1].env = env;
}
static char *str_lower(const char *s);

/* ================= 值转字符串 ================= */

static void sb_put(char **buf, int *len, int *cap, const char *s, int n)
{
    if (*len + n + 1 > *cap) {
        while (*len + n + 1 > *cap) *cap = *cap ? *cap * 2 : 64;
        *buf = (char *)xrealloc(*buf, (size_t)*cap);
    }
    if (n) memcpy(*buf + *len, s, (size_t)n);
    *len += n;
    (*buf)[*len] = 0;
}

static void sb_puts(char **buf, int *len, int *cap, const char *s)
{
    sb_put(buf, len, cap, s, (int)strlen(s));
}

/* 浮点转字符串：整数值输出 .0，其余尽量短 */
static char *fmt_double(double d)
{
    char buf[64];
    int i;
    if (d != d) return xstrdup("nan");
    if (d > 1e308 * 10) return xstrdup("inf");
    if (d < -1e308 * 10) return xstrdup("-inf");
    snprintf(buf, sizeof(buf), "%.17g", d);
    /* 缩短：找最短能往返的表示 */
    for (i = 1; i <= 16; i++) {
        char t[64];
        double back;
        snprintf(t, sizeof(t), "%.*g", i, d);
        back = strtod(t, 0);
        if (back == d) { snprintf(buf, sizeof(buf), "%s", t); break; }
    }
    if (!strpbrk(buf, ".eEn")) {
        size_t l = strlen(buf);
        if (l + 3 < sizeof(buf)) { buf[l] = '.'; buf[l + 1] = '0'; buf[l + 2] = 0; }
    }
    return xstrdup(buf);
}

static char *val_repr(Val *v)
{
    char *buf = 0;
    int len = 0, cap = 0;
    int i;

    if (!v) return xstrdup("null");
    switch (v->t) {
    case V_NULL: return xstrdup("None");
    case V_BOOL: return xstrdup(v->i ? "True" : "False");
    case V_INT: {
        char t[32];
        snprintf(t, sizeof(t), "%lld", v->i);
        return xstrdup(t);
    }
    case V_FLT: return fmt_double(v->f);
    case V_STR:
        sb_put(&buf, &len, &cap, "'", 1);
        sb_put(&buf, &len, &cap, v->s, v->slen);
        sb_put(&buf, &len, &cap, "'", 1);
        return buf ? buf : xstrdup("''");
    case V_LIST:
        sb_put(&buf, &len, &cap, "[", 1);
        for (i = 0; i < v->n; i++) {
            char *s;
            if (i) sb_put(&buf, &len, &cap, ", ", 2);
            s = val_repr(v->a[i]);
            sb_puts(&buf, &len, &cap, s);
        }
        sb_put(&buf, &len, &cap, "]", 1);
        return buf;
    case V_DICT:
        sb_put(&buf, &len, &cap, "{", 1);
        for (i = 0; i < v->n; i++) {
            char *s;
            if (i) sb_put(&buf, &len, &cap, ", ", 2);
            s = val_repr(v->a[i]);
            sb_puts(&buf, &len, &cap, s);
            sb_put(&buf, &len, &cap, ": ", 2);
            s = val_repr(v->b[i]);
            sb_puts(&buf, &len, &cap, s);
        }
        sb_put(&buf, &len, &cap, "}", 1);
        return buf;
    case V_FN:
        sb_puts(&buf, &len, &cap, "<函数 ");
        sb_puts(&buf, &len, &cap, v->fn && v->fn->name ? v->fn->name : "lambda");
        sb_put(&buf, &len, &cap, ">", 1);
        return buf;
    case V_CLS:
        sb_puts(&buf, &len, &cap, "<类 ");
        sb_puts(&buf, &len, &cap, v->cls && v->cls->name ? v->cls->name : "?");
        sb_put(&buf, &len, &cap, ">", 1);
        return buf;
    case V_INST: {
        sb_puts(&buf, &len, &cap, "<");
        sb_puts(&buf, &len, &cap, v->cls && v->cls->name ? v->cls->name : "实例");
        sb_put(&buf, &len, &cap, ">", 1);
        return buf;
    }
    case V_BUILTIN:
        sb_puts(&buf, &len, &cap, "<内建 ");
        sb_puts(&buf, &len, &cap, v->bi ? v->bi : "?");
        sb_puts(&buf, &len, &cap, ">");
        return buf;
    }
    return xstrdup("null");
}

static char *val_str(Val *v)
{
    if (!v) return xstrdup("null");
    if (v->t == V_STR) return xstrndup(v->s, v->slen);
    return val_repr(v);
}

/* ================= 语义工具 ================= */

static int truthy(Val *v)
{
    if (!v) return 0;
    switch (v->t) {
    case V_NULL: return 0;
    case V_BOOL: return v->i != 0;
    case V_INT: return v->i != 0;
    case V_FLT: return v->f != 0.0;
    case V_STR: return v->slen > 0;
    case V_LIST: return v->n > 0;
    case V_DICT: return v->n > 0;
    default: return 1;
    }
}

/* tcc 的 MSVCRT 没有 strtoll，这里自带一个 */
static long long to_i64(const char *s, int base)
{
    long long v = 0;
    int neg = 0, d;
    if (!s) return 0;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') { neg = 1; s++; }
    else if (*s == '+') s++;
    for (;;) {
        if (*s >= '0' && *s <= '9') d = *s - '0';
        else if (*s >= 'a' && *s <= 'z') d = *s - 'a' + 10;
        else if (*s >= 'A' && *s <= 'Z') d = *s - 'A' + 10;
        else break;
        if (d >= base) break;
        v = v * base + d;
        s++;
    }
    return neg ? -v : v;
}

static Val *num_from_text(const char *s)
{
    if (!s) return v_int(0);
    if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
        return v_int(to_i64(s + 2, 16));
    if (s[0] == '0' && (s[1] == 'b' || s[1] == 'B'))
        return v_int(to_i64(s + 2, 2));
    if (s[0] == '0' && (s[1] == 'o' || s[1] == 'O'))
        return v_int(to_i64(s + 2, 8));
    if (strpbrk(s, ".eE")) return v_flt(strtod(s, 0));
    return v_int(to_i64(s, 10));
}

static const char *tname(Val *v)
{
    if (!v) return "none";
    switch (v->t) {
    case V_NULL: return "none";
    case V_BOOL: return "bool";
    case V_INT: return "int";
    case V_FLT: return "float";
    case V_STR: return "str";
    case V_LIST: return "list";
    case V_DICT: return "dict";
    case V_FN: return "function";
    case V_CLS: return "class";
    case V_INST: return v->cls && v->cls->name ? v->cls->name : "instance";
    case V_BUILTIN: return "builtin";
    case V_SUPER: return "super";
    }
    return "?";
}

static Val *dict_get(Val *d, Val *k, int *found);

static int val_eq(Val *a, Val *b);

static int is_num(Val *v)
{
    return v && (v->t == V_INT || v->t == V_FLT || v->t == V_BOOL);
}

static double as_double(Val *v)
{
    if (!v) return 0.0;
    if (v->t == V_INT || v->t == V_BOOL) return (double)v->i;
    if (v->t == V_FLT) return v->f;
    return 0.0;
}

/* 数值比较，返回 -1/0/1；非数值 *ok=0 */
static int val_cmp(Val *a, Val *b, int *ok)
{
    *ok = 1;
    if (is_num(a) && is_num(b)) {
        if (a->t == V_FLT || b->t == V_FLT) {
            double x = as_double(a), y = as_double(b);
            return x < y ? -1 : (x > y ? 1 : 0);
        }
        return a->i < b->i ? -1 : (a->i > b->i ? 1 : 0);
    }
    if (a && b && a->t == V_STR && b->t == V_STR) {
        int n = a->slen < b->slen ? a->slen : b->slen;
        int c = memcmp(a->s, b->s, (size_t)n);
        if (c) return c < 0 ? -1 : 1;
        return a->slen < b->slen ? -1 : (a->slen > b->slen ? 1 : 0);
    }
    if (a && b && a->t == V_BOOL && b->t == V_BOOL)
        return a->i == b->i ? 0 : (a->i ? 1 : -1);
    *ok = 0;
    return 0;
}

static int val_eq(Val *a, Val *b)
{
    int i;
    if (a == b) return 1;
    if (!a || !b) return 0;
    if (is_num(a) && is_num(b)) {
        if (a->t == V_FLT || b->t == V_FLT) return as_double(a) == as_double(b);
        return a->i == b->i;
    }
    if (a->t != b->t) {
        /* bool 与数值已在上方处理 */
        return 0;
    }
    switch (a->t) {
    case V_NULL: return 1;
    case V_STR: return a->slen == b->slen && memcmp(a->s, b->s, (size_t)a->slen) == 0;
    case V_LIST:
        if (a->n != b->n) return 0;
        for (i = 0; i < a->n; i++)
            if (!val_eq(a->a[i], b->a[i])) return 0;
        return 1;
    case V_DICT:
        if (a->n != b->n) return 0;
        for (i = 0; i < a->n; i++) {
            int found = 0;
            Val *x = dict_get(b, a->a[i], &found);
            if (!found || !val_eq(a->b[i], x)) return 0;
        }
        return 1;
    default:
        return a == b;
    }
}

static int dict_find(Val *d, Val *k)
{
    int i;
    for (i = 0; i < d->n; i++)
        if (val_eq(d->a[i], k)) return i;
    return -1;
}

static Val *dict_get(Val *d, Val *k, int *found)
{
    int i = dict_find(d, k);
    *found = i >= 0;
    return i >= 0 ? d->b[i] : 0;
}

static void dict_set(Val *d, Val *k, Val *v)
{
    int i = dict_find(d, k);
    if (i >= 0) { d->b[i] = v; return; }
    if (d->n >= d->cap) {
        d->cap = d->cap ? d->cap * 2 : 8;
        d->a = (Val **)xrealloc(d->a, sizeof(Val *) * (size_t)d->cap);
        d->b = (Val **)xrealloc(d->b, sizeof(Val *) * (size_t)d->cap);
    }
    d->a[d->n] = k;
    d->b[d->n] = v;
    d->n++;
}

/* ================= 算术 ================= */

static Val *arith(const char *op, Val *a, Val *b, int line)
{
    /* 字符串重复："ab" * 3 */
    if (!strcmp(op, "*")) {
        Val *s = 0, *k = 0;
        if (a && a->t == V_STR && is_num(b)) { s = a; k = b; }
        else if (b && b->t == V_STR && is_num(a)) { s = b; k = a; }
        if (s && k) {
            long long cnt = (long long)as_double(k), i;
            Val *r;
            if (cnt <= 0) return v_str("");
            r = v_strn(0, 0);
            r->slen = s->slen * (int)cnt;
            r->s = (char *)xmalloc((size_t)r->slen + 1);
            for (i = 0; i < cnt; i++) memcpy(r->s + i * s->slen, s->s, (size_t)s->slen);
            r->s[r->slen] = 0;
            return r;
        }
    }

    if (!strcmp(op, "+")) {
        if (a && a->t == V_STR) {
            char *bs = val_str(b);
            Val *r = v_strn(0, 0);
            r->slen = a->slen + (int)strlen(bs);
            r->s = (char *)xmalloc((size_t)r->slen + 1);
            memcpy(r->s, a->s, (size_t)a->slen);
            memcpy(r->s + a->slen, bs, strlen(bs) + 1);
            free(bs);
            return r;
        }
        if (b && b->t == V_STR && is_num(a)) {
            char *as = val_str(a);
            Val *r = v_strn(0, 0);
            r->slen = (int)strlen(as) + b->slen;
            r->s = (char *)xmalloc((size_t)r->slen + 1);
            memcpy(r->s, as, strlen(as));
            memcpy(r->s + strlen(as), b->s, (size_t)b->slen);
            r->s[r->slen] = 0;
            free(as);
            return r;
        }
        if (a && b && a->t == V_LIST && b->t == V_LIST) {
            Val *r = v_list();
            int i;
            for (i = 0; i < a->n; i++) list_push(r, a->a[i]);
            for (i = 0; i < b->n; i++) list_push(r, b->a[i]);
            return r;
        }
        if (!is_num(a) || !is_num(b)) {
            throw_fmt("TypeError", line, "不支持的类型相加：%s + %s", tname(a), tname(b));
            return 0;
        }
    }
    if (!is_num(a) || !is_num(b)) {
        bool_err:
        throw_fmt("TypeError", line, "运算符 %s 不支持 %s 与 %s", op, tname(a), tname(b));
        return 0;
    }
    {
        int use_flt = (a->t == V_FLT || b->t == V_FLT);
        if (use_flt) {
            double x = as_double(a), y = as_double(b);
            if (!strcmp(op, "+")) return v_flt(x + y);
            if (!strcmp(op, "-")) return v_flt(x - y);
            if (!strcmp(op, "*")) return v_flt(x * y);
            if (!strcmp(op, "/")) {
                if (y == 0.0) { throw_exc("ZeroDivisionError", "除以零", line); return 0; }
                return v_flt(x / y);
            }
            if (!strcmp(op, "//")) {
                if (y == 0.0) { throw_exc("ZeroDivisionError", "除以零", line); return 0; }
                return v_flt(floor(x / y));
            }
            if (!strcmp(op, "%")) {
                if (y == 0.0) { throw_exc("ZeroDivisionError", "取模零", line); return 0; }
                return v_flt(x - floor(x / y) * y);
            }
            if (!strcmp(op, "**")) return v_flt(pow(x, y));
        } else {
            long long x = a->i, y = b->i;
            if (!strcmp(op, "+")) return v_int(x + y);
            if (!strcmp(op, "-")) return v_int(x - y);
            if (!strcmp(op, "*")) return v_int(x * y);
            if (!strcmp(op, "/")) {
                if (y == 0) { throw_exc("ZeroDivisionError", "除以零", line); return 0; }
                return v_flt((double)x / (double)y);
            }
            if (!strcmp(op, "//")) {
                long long q;
                if (y == 0) { throw_exc("ZeroDivisionError", "除以零", line); return 0; }
                q = x / y;
                if ((x % y != 0) && ((x < 0) != (y < 0))) q--;
                return v_int(q);
            }
            if (!strcmp(op, "%")) {
                long long m;
                if (y == 0) { throw_exc("ZeroDivisionError", "取模零", line); return 0; }
                m = x % y;
                if (m != 0 && ((m < 0) != (y < 0))) m += y;
                return v_int(m);
            }
            if (!strcmp(op, "**")) {
                long long r = 1, base = x, e = y;
                if (e < 0) return v_flt(pow((double)x, (double)y));
                while (e > 0) {
                    if (e & 1) r *= base;
                    base *= base;
                    e >>= 1;
                }
                return v_int(r);
            }
        }
    }
    goto bool_err;
}

/* ================= 成员与索引 ================= */

static Val *cls_find_method(Cls *c, const char *name)
{
    while (c) {
        int i = env_find(c->env, name);
        if (i >= 0) return c->env->vals[i];
        c = c->base ? c->base->cls : 0;
    }
    return 0;
}

static Cls *cls_find_owner(Cls *c, const char *name, Val **out)
{
    while (c) {
        int i = env_find(c->env, name);
        if (i >= 0) { *out = c->env->vals[i]; return c; }
        c = c->base ? c->base->cls : 0;
    }
    return 0;
}

static int str_find_sub(const char *h, int hn, const char *n, int nn, int from)
{
    int i;
    if (nn == 0) return from <= hn ? from : -1;
    for (i = from; i + nn <= hn; i++)
        if (memcmp(h + i, n, (size_t)nn) == 0) return i;
    return -1;
}

static Val *get_member(Val *obj, const char *name, int line)
{
    if (!obj) { throw_exc("TypeError", "对 null 取成员", line); return 0; }

    if (obj->t == V_INST) {
        int i = env_find(obj->env, name);
        if (i >= 0) return obj->env->vals[i];
        {
            Val *m = 0;
            Cls *owner = cls_find_owner(obj->cls, name, &m);
            if (m) {
                if (m->t == V_FN) {
                    Val *b = v_new(V_FN);
                    b->fn = m->fn;
                    b->env = m->env;
                    b->self = obj;
                    b->cls = owner;
                    return b;
                }
                return m;
            }
        }
        {
            /* 类字段默认值 */
            Cls *c = obj->cls;
            while (c) {
                int k = env_find(c->env, name);
                if (k >= 0) return c->env->vals[k];
                c = c->base ? c->base->cls : 0;
            }
        }
        throw_fmt("AttributeError", line, "%s 没有成员 %s",
                  obj->cls && obj->cls->name ? obj->cls->name : "实例", name);
        return 0;
    }
    if (obj->t == V_SUPER) {
        Val *m = 0;
        Cls *owner = cls_find_owner(obj->cls, name, &m);
        if (m) {
            if (m->t == V_FN) {
                Val *b = v_new(V_FN);
                b->fn = m->fn;
                b->env = m->env;
                b->self = obj->self;
                b->cls = owner;
                return b;
            }
            return m;
        }
        throw_fmt("AttributeError", line, "%s 没有成员 %s",
                  obj->cls && obj->cls->name ? obj->cls->name : "super", name);
        return 0;
    }
    if (obj->t == V_CLS) {
        Val *m = cls_find_method(obj->cls, name);
        if (m) return m;
        throw_fmt("AttributeError", line, "类 %s 没有成员 %s", obj->cls->name, name);
        return 0;
    }
    if (obj->t == V_STR) {
        if (!strcmp(name, "length") || !strcmp(name, "len")) return v_int(u8_len(obj->s, obj->slen));
        if (!strcmp(name, "upper")) return (Val *)0; /* 由方法调用处理 */
    }
    if (obj->t == V_DICT) {
        /* 字典的成员式访问：err.msg / d.name 等 */
        int found = 0;
        Val *r = dict_get(obj, v_str(name), &found);
        if (found) return r;
        if (!strcmp(name, "msg") || !strcmp(name, "message")) {
            r = dict_get(obj, v_str("message"), &found);
            if (found) return r;
        }
        throw_fmt("AttributeError", line, "字典没有键 %s", name);
        return 0;
    }
    if (obj->t == V_LIST && (!strcmp(name, "length") || !strcmp(name, "len")))
        return v_int(obj->n);
    if (obj->t == V_DICT && (!strcmp(name, "length") || !strcmp(name, "len")))
        return v_int(obj->n);

    throw_fmt("AttributeError", line, "%s 没有成员 %s", tname(obj), name);
    return 0;
}

static Val *list_slice(Val *l, long long from, long long to)
{
    Val *r = v_list();
    long long i;
    if (from < 0) from += l->n;
    if (to < 0) to += l->n;
    if (from < 0) from = 0;
    if (to > l->n) to = l->n;
    for (i = from; i < to; i++) list_push(r, l->a[i]);
    return r;
}

static Val *str_slice(Val *s, long long from, long long to)
{
    int clen = u8_len(s->s, s->slen);
    int b0, b1;
    if (from < 0) from += clen;
    if (to < 0) to += clen;
    if (from < 0) from = 0;
    if (to > clen) to = clen;
    if (to < from) to = from;
    b0 = u8_off(s->s, s->slen, (int)from);
    b1 = u8_off(s->s, s->slen, (int)to);
    if (b0 < 0) b0 = s->slen;
    if (b1 < 0) b1 = s->slen;
    return v_strn(s->s + b0, b1 - b0);
}

static Val *get_index(Val *obj, Val *idx, int line)
{
    if (!obj) { throw_exc("TypeError", "对 null 取下标", line); return 0; }
    if (obj->t == V_LIST) {
        long long i;
        if (!is_num(idx)) { throw_fmt("TypeError", line, "列表下标应为整数，得到 %s", tname(idx)); return 0; }
        i = (long long)as_double(idx);
        if (i < 0) i += obj->n;
        if (i < 0 || i >= obj->n) {
            throw_fmt("IndexError", line, "下标 %lld 越界（长度 %d）", i, obj->n);
            return 0;
        }
        return obj->a[i];
    }
    if (obj->t == V_STR) {
        int clen = u8_len(obj->s, obj->slen);
        long long i;
        int off, len;
        if (!is_num(idx)) { throw_fmt("TypeError", line, "字符串下标应为整数，得到 %s", tname(idx)); return 0; }
        i = (long long)as_double(idx);
        if (i < 0) i += clen;
        if (i < 0 || i >= clen) {
            throw_fmt("IndexError", line, "字符串下标 %lld 越界（长度 %d）", i, clen);
            return 0;
        }
        off = u8_off(obj->s, obj->slen, (int)i);
        len = u8_clen((unsigned char)obj->s[off]);
        return v_strn(obj->s + off, len);
    }
    if (obj->t == V_DICT) {
        int found = 0;
        Val *r = dict_get(obj, idx, &found);
        if (!found) {
            char *k = val_repr(idx);
            throw_fmt("KeyError", line, "字典中不存在键 %s", k);
            return 0;
        }
        return r;
    }
    if (obj->t == V_INST) {
        /* 支持重载 [] 的类：__getitem__ */
        Val *m = cls_find_method(obj->cls, "__getitem__");
        if (m) {
            Val *args[1];
            args[0] = idx;
            return call_value(m, args, 1, line);
        }
    }
    throw_fmt("TypeError", line, "%s 不支持下标访问", tname(obj));
    return 0;
}

/* ================= 表达式求值 ================= */

static Val *eval_bin(Node *n, Env *e)
{
    const char *op = n->op ? n->op : "+";
    Val *a, *b;
    int ok;

    if (n->nk < 2) return v_null();

    /* 短路 */
    if (!strcmp(op, "and") || !strcmp(op, "&&")) {
        a = ev(n->kid[0], e);
        if (g_thrown) return 0;
        if (!truthy(a)) return a;
        return ev(n->kid[1], e);
    }
    if (!strcmp(op, "or") || !strcmp(op, "||")) {
        a = ev(n->kid[0], e);
        if (g_thrown) return 0;
        if (truthy(a)) return a;
        return ev(n->kid[1], e);
    }

    a = ev(n->kid[0], e);
    if (g_thrown) return 0;
    b = ev(n->kid[1], e);
    if (g_thrown) return 0;

    if (!strcmp(op, "==")) return v_bool(val_eq(a, b));
    if (!strcmp(op, "!=")) return v_bool(!val_eq(a, b));
    if (!strcmp(op, "is")) return v_bool(a == b);
    if (!strcmp(op, "is not")) return v_bool(a != b);

    if (!strcmp(op, "<") || !strcmp(op, ">") || !strcmp(op, "<=") || !strcmp(op, ">=")) {
        int c = val_cmp(a, b, &ok);
        if (!ok) {
            throw_fmt("TypeError", n->line, "无法比较 %s 与 %s", tname(a), tname(b));
            return 0;
        }
        if (!strcmp(op, "<")) return v_bool(c < 0);
        if (!strcmp(op, ">")) return v_bool(c > 0);
        if (!strcmp(op, "<=")) return v_bool(c <= 0);
        return v_bool(c >= 0);
    }

    if (!strcmp(op, "in")) {
        if (b && b->t == V_LIST) {
            int i;
            for (i = 0; i < b->n; i++) if (val_eq(a, b->a[i])) return v_bool(1);
            return v_bool(0);
        }
        if (b && b->t == V_DICT) {
            int found = 0;
            dict_get(b, a, &found);
            return v_bool(found);
        }
        if (b && b->t == V_STR) {
            char *needle = val_str(a);
            return v_bool(str_find_sub(b->s, b->slen, needle, (int)strlen(needle), 0) >= 0);
        }
        return v_bool(0);
    }
    if (!strcmp(op, "not in")) {
        Val *r;
        if (b && b->t == V_LIST) {
            int i;
            for (i = 0; i < b->n; i++) if (val_eq(a, b->a[i])) return v_bool(0);
            r = v_bool(1);
            return r;
        }
        if (b && b->t == V_DICT) {
            int found = 0;
            dict_get(b, a, &found);
            return v_bool(!found);
        }
        if (b && b->t == V_STR) {
            char *needle = val_str(a);
            return v_bool(str_find_sub(b->s, b->slen, needle, (int)strlen(needle), 0) < 0);
        }
        return v_bool(1);
    }

    /* 位运算 */
    if (!strcmp(op, "&") || !strcmp(op, "|") || !strcmp(op, "^")
        || !strcmp(op, "<<") || !strcmp(op, ">>")) {
        long long x, y;
        if (!is_num(a) || !is_num(b)) {
            throw_fmt("TypeError", n->line, "位运算需要整数");
            return 0;
        }
        x = (long long)as_double(a);
        y = (long long)as_double(b);
        if (!strcmp(op, "&")) return v_int(x & y);
        if (!strcmp(op, "|")) return v_int(x | y);
        if (!strcmp(op, "^")) return v_int(x ^ y);
        if (!strcmp(op, "<<")) return v_int(x << y);
        return v_int(x >> y);
    }

    return arith(op, a, b, n->line);
}

static Val *eval_call(Node *n, Env *e)
{
    Val *fn;
    Val **args = 0;
    int na = 0, i;
    Node *an;

    fn = ev(n->kid[0], e);
    if (g_thrown) return 0;

    an = n->nk > 1 ? n->kid[1] : 0;
    if (an && an->nk > 0) {
        na = an->nk;
        args = (Val **)xmalloc(sizeof(Val *) * (size_t)na);
        for (i = 0; i < na; i++) {
            args[i] = ev(an->kid[i], e);
            if (g_thrown) return 0;
        }
    }

    /* 方法调用需要 self 绑定：fn 是 V_FN 且来自实例成员时由 get_member 记录 */
    return call_value(fn, args, na, n->line);
}

static Val *ev(Node *n, Env *e);
static Val *interp_str(const char *src, Env *e, int line);

/* 在独立词法/语法上下文里求值一个插值表达式；失败返回 0（调用方原样保留） */
static Val *eval_sub_expr(const char *sub, Env *e)
{
    Toks saved = g_toks;
    int an = g_toks.n;
    Tok *abuf = 0;
    Diag *sd = g_diags;
    int snd = g_ndiag, scd = g_capdiag;
    char *ss = g_src;
    int sl = g_len, sp = g_pos, stp = g_tp;
    Val *res = 0;

    if (an > 0) {
        abuf = (Tok *)malloc(sizeof(Tok) * (size_t)an);
        memcpy(abuf, saved.a, sizeof(Tok) * (size_t)an);
    }
    g_src = (char *)sub;
    g_len = (int)strlen(sub);
    g_pos = 0;
    g_toks.n = 0;
    g_diags = 0; g_ndiag = 0; g_capdiag = 0;
    lex_all();
    g_tp = 0;
    if (g_ndiag == 0) {
        Node *nd = parse_expr();
        if (g_ndiag == 0 && !g_thrown) {
            /* 整段必须被一个表达式吃干净，否则视为不是表达式（{Segoe UI} 这类） */
            while (ttype() == T_NEWLINE || ttype() == T_COMMENT) next();
            if (ttype() == T_EOF) res = ev(nd, e);
        }
    }
    g_src = ss; g_len = sl; g_pos = sp; g_tp = stp;
    if (abuf) {
        g_toks.n = an;
        memcpy(g_toks.a, abuf, sizeof(Tok) * (size_t)an);
        free(abuf);
    } else {
        g_toks.n = 0;
    }
    g_diags = sd; g_ndiag = snd; g_capdiag = scd;
    return res;
}

static Val *interp_str(const char *src, Env *e, int line)
{
    int len = (int)strlen(src), i = 0, on = 0, cap = len + 32;
    char *out;

    if (strstr(src, "{{") || strstr(src, "}}")) return v_str(src);
    out = (char *)malloc((size_t)cap);
    while (i < len) {
        if (src[i] == '{') {
            int j = i + 1, ok = 1;
            while (j < len) {
                if (src[j] == '{') { ok = 0; break; }
                if (src[j] == '}') break;
                j++;
            }
            if (ok && j < len && j > i + 1) {
                char *sub = (char *)malloc((size_t)(j - i));
                Val *v;
                memcpy(sub, src + i + 1, (size_t)(j - i - 1));
                sub[j - i - 1] = 0;
                v = eval_sub_expr(sub, e);
                free(sub);
                if (g_thrown) { free(out); return 0; }
                if (v) {
                    char *s = (v->t == V_NULL) ? "None" : val_str(v);
                    int s2 = (int)strlen(s);
                    if (on + s2 + 1 > cap) {
                        cap = (on + s2 + 1) * 2;
                        out = (char *)realloc(out, (size_t)cap);
                    }
                    memcpy(out + on, s, (size_t)s2);
                    on += s2;
                    i = j + 1;
                    continue;
                }
            }
        }
        if (on + 2 > cap) {
            cap = cap * 2;
            out = (char *)realloc(out, (size_t)cap);
        }
        out[on++] = src[i++];
    }
    out[on] = 0;
    return v_strn(out, on);
}

static Val *ev(Node *n, Env *e)
{
    if (!n) return v_null();

    if (!strcmp(n->kind, "num")) return num_from_text(n->value);
    if (!strcmp(n->kind, "str")) {
        const char *sv = n->value ? n->value : "";
        if (strchr(sv, '{')) return interp_str(sv, e, n->line);
        return v_str(sv);
    }
    if (!strcmp(n->kind, "lit")) {
        const char *v = n->value ? n->value : "null";
        if (!strcmp(v, "true")) return v_bool(1);
        if (!strcmp(v, "false")) return v_bool(0);
        return v_null();
    }
    if (!strcmp(n->kind, "id")) {
        Val *v = 0;
        if (env_lookup(e, n->name ? n->name : "", &v)) return v;
        if (n->name && !strcmp(n->name, "this") && env_lookup(e, "self", &v)) return v;
        throw_fmt("NameError", n->line, "未定义的名称 %s", n->name ? n->name : "?");
        return 0;
    }
    if (!strcmp(n->kind, "group")) return n->nk ? ev(n->kid[0], e) : v_null();
    if (!strcmp(n->kind, "list")) {
        Val *l = v_list();
        int i;
        for (i = 0; i < n->nk; i++) {
            Val *x = ev(n->kid[i], e);
            if (g_thrown) return 0;
            list_push(l, x);
        }
        return l;
    }
    if (!strcmp(n->kind, "dict")) {
        Val *d = v_dict();
        int i;
        for (i = 0; i + 1 < n->nk; i += 2) {
            Val *k = ev(n->kid[i], e);
            Val *v;
            if (g_thrown) return 0;
            v = ev(n->kid[i + 1], e);
            if (g_thrown) return 0;
            dict_set(d, k, v);
        }
        return d;
    }
    if (!strcmp(n->kind, "bin")) return eval_bin(n, e);
    if (!strcmp(n->kind, "un")) {
        Val *a = ev(n->nk ? n->kid[0] : 0, e);
        const char *op = n->op ? n->op : "-";
        if (g_thrown) return 0;
        if (!strcmp(op, "-")) {
            if (a->t == V_FLT) return v_flt(-a->f);
            if (is_num(a)) return v_int(-a->i);
            throw_fmt("TypeError", n->line, "无法对 %s 取负", tname(a));
            return 0;
        }
        if (!strcmp(op, "+")) return a;
        if (!strcmp(op, "!")) return v_bool(!truthy(a));
        if (!strcmp(op, "not")) return v_bool(!truthy(a));
        if (!strcmp(op, "~")) return v_int(~(long long)as_double(a));
        return a;
    }
    if (!strcmp(n->kind, "cond")) {
        Val *c = ev(n->kid[0], e);
        if (g_thrown) return 0;
        return truthy(c) ? ev(n->kid[1], e) : ev(n->kid[2], e);
    }
    if (!strcmp(n->kind, "lambda")) {
        Val *f = v_new(V_FN);
        f->fn = n;
        f->env = e;
        return f;
    }
    if (!strcmp(n->kind, "member")) {
        Val *o = ev(n->kid[0], e);
        Node *nm;
        if (g_thrown) return 0;
        nm = n->nk > 1 ? n->kid[1] : 0;
        return get_member(o, nm && nm->name ? nm->name : "", n->line);
    }
    if (!strcmp(n->kind, "index")) {
        Val *o = ev(n->kid[0], e);
        if (g_thrown) return 0;
        if (n->nk == 3) {
            Val *s = ev(n->kid[1], e);
            Val *t = ev(n->kid[2], e);
            if (g_thrown) return 0;
            if (o->t == V_LIST)
                return list_slice(o, (long long)as_double(s), (long long)as_double(t));
            if (o->t == V_STR)
                return str_slice(o, (long long)as_double(s), (long long)as_double(t));
            throw_fmt("TypeError", n->line, "%s 不支持切片", tname(o));
            return 0;
        }
        {
            Val *i = ev(n->nk > 1 ? n->kid[1] : 0, e);
            if (g_thrown) return 0;
            return get_index(o, i, n->line);
        }
    }
    if (!strcmp(n->kind, "call")) return eval_call(n, e);
    if (!strcmp(n->kind, "unknown")) {
        throw_fmt("SyntaxError", n->line, "无法求值的语法：%s", n->value ? n->value : "?");
        return 0;
    }
    if (!strcmp(n->kind, "post")) {
        throw_fmt("SyntaxError", n->line, "后缀自增/自减尚未支持");
        return 0;
    }
    throw_fmt("SyntaxError", n->line, "未知表达式结点 %s", n->kind);
    return 0;
}

/* ================= 内建函数（对齐 impor/builtins.py 的 builtins_map） ================= */

/* 输出出口：普通运行时直接写 stdout，DAP 调试时改道成 output 事件 */
static void (*g_out_sink)(const char *s) = 0;

static void out_emit(const char *s)
{
    if (g_out_sink) { g_out_sink(s); return; }
    fputs(s, stdout);
}

static Val *bi_print(Val **a, int n, int line)
{
    int i;
    for (i = 0; i < n; i++) {
        char *s = (a[i] && a[i]->t == V_NULL) ? "None" : val_str(a[i]);
        if (i) out_emit(" ");
        out_emit(s);
    }
    out_emit("\n");
    fflush(stdout);
    return v_null();
}

/* ================= JSON（口径与 C 后端 c_runtime.c 的 rt_json_* 一致） =================
   5.17.0-eval-json：解释器此前只有「把 val_repr 的单引号换成双引号」的土办法，
   布尔会写成 True/False、嵌套转义全错；json_decode 直接报「尚未实现」。
   C 后端一直是正确的（紧凑、true/null 小写、\" \\ \n 转义），这里按同一口径补齐。 */

typedef struct { char *p; int n, cap; } JBuf;

static void jbuf_add(JBuf *b, const char *s, int n)
{
    if (b->n + n + 1 > b->cap) {
        while (b->n + n + 1 > b->cap) b->cap = b->cap ? b->cap * 2 : 128;
        b->p = (char *)xrealloc(b->p, (size_t)b->cap);
    }
    memcpy(b->p + b->n, s, (size_t)n);
    b->n += n;
    b->p[b->n] = 0;
}

static void jbuf_c(JBuf *b, char c) { jbuf_add(b, &c, 1); }

static void json_enc(Val *v, JBuf *b)
{
    if (!v) { jbuf_add(b, "null", 4); return; }
    switch (v->t) {
    case V_NULL: jbuf_add(b, "null", 4); break;
    case V_BOOL: if (v->i) jbuf_add(b, "true", 4); else jbuf_add(b, "false", 5); break;
    case V_INT: { char t[32]; snprintf(t, sizeof t, "%lld", v->i); jbuf_add(b, t, (int)strlen(t)); break; }
    case V_FLT: { const char *t = fmt_double(v->f); jbuf_add(b, t, (int)strlen(t)); break; }
    case V_STR: {
        const char *s = v->s ? v->s : "";
        int i;
        jbuf_c(b, '"');
        for (i = 0; i < v->slen; i++) {
            unsigned char c = (unsigned char)s[i];
            if (c == '"') jbuf_add(b, "\\\"", 2);
            else if (c == '\\') jbuf_add(b, "\\\\", 2);
            else if (c == '\n') jbuf_add(b, "\\n", 2);
            else if (c == '\r') jbuf_add(b, "\\r", 2);
            else if (c == '\t') jbuf_add(b, "\\t", 2);
            else jbuf_c(b, (char)c);
        }
        jbuf_c(b, '"');
        break;
    }
    case V_LIST: {
        int i;
        jbuf_c(b, '[');
        for (i = 0; i < v->n; i++) { if (i) jbuf_c(b, ','); json_enc(v->a[i], b); }
        jbuf_c(b, ']');
        break;
    }
    case V_DICT: {
        int i;
        jbuf_c(b, '{');
        for (i = 0; i < v->n; i++) {
            if (i) jbuf_c(b, ',');
            json_enc(v->a[i], b);
            jbuf_c(b, ':');
            json_enc(v->b[i], b);
        }
        jbuf_c(b, '}');
        break;
    }
    default: jbuf_add(b, "null", 4); break;
    }
}

static void jskip(const char **p)
{
    while (**p == ' ' || **p == '\t' || **p == '\n' || **p == '\r') (*p)++;
}

static Val *jparse(const char **p, int line);

static Val *jparse_str(const char **p)
{
    JBuf b; b.p = 0; b.n = 0; b.cap = 0;
    (*p)++;
    while (**p && **p != '"') {
        char c = **p;
        if (c == '\\') {
            char e;
            (*p)++;
            e = **p;
            if (e == 'n') jbuf_c(&b, '\n');
            else if (e == 't') jbuf_c(&b, '\t');
            else if (e == 'r') jbuf_c(&b, '\r');
            else if (e == 'u') {
                unsigned code = 0;
                int k;
                for (k = 1; k <= 4; k++) {
                    char h = (*p)[k];
                    int d = 0;
                    if (h >= '0' && h <= '9') d = h - '0';
                    else if (h >= 'a' && h <= 'f') d = h - 'a' + 10;
                    else if (h >= 'A' && h <= 'F') d = h - 'A' + 10;
                    code = code * 16 + (unsigned)d;
                }
                (*p) += 4;
                if (code < 0x80) jbuf_c(&b, (char)code);
                else if (code < 0x800) {
                    jbuf_c(&b, (char)(0xC0 | (code >> 6)));
                    jbuf_c(&b, (char)(0x80 | (code & 0x3F)));
                } else {
                    jbuf_c(&b, (char)(0xE0 | (code >> 12)));
                    jbuf_c(&b, (char)(0x80 | ((code >> 6) & 0x3F)));
                    jbuf_c(&b, (char)(0x80 | (code & 0x3F)));
                }
            } else jbuf_c(&b, e);
            (*p)++;
        } else { jbuf_c(&b, c); (*p)++; }
    }
    if (**p == '"') (*p)++;
    {
        Val *v = v_strn(b.p ? b.p : "", b.n);
        free(b.p);
        return v;
    }
}

static Val *jparse(const char **p, int line)
{
    char c;
    jskip(p);
    c = **p;
    if (c == '"') return jparse_str(p);
    if (c == '{') {
        Val *d = v_dict();
        (*p)++;
        jskip(p);
        if (**p == '}') { (*p)++; return d; }
        for (;;) {
            Val *k, *v;
            jskip(p);
            if (**p != '"') { throw_fmt("ValueError", line, "JSON 解析失败：对象缺少键"); return 0; }
            k = jparse_str(p);
            jskip(p);
            if (**p == ':') (*p)++;
            v = jparse(p, line);
            if (g_thrown) return 0;
            dict_set(d, k, v);
            jskip(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == '}') { (*p)++; break; }
            throw_fmt("ValueError", line, "JSON 解析失败：对象未闭合"); return 0;
        }
        return d;
    }
    if (c == '[') {
        Val *l = v_list();
        (*p)++;
        jskip(p);
        if (**p == ']') { (*p)++; return l; }
        for (;;) {
            Val *v = jparse(p, line);
            if (g_thrown) return 0;
            list_push(l, v);
            jskip(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == ']') { (*p)++; break; }
            throw_fmt("ValueError", line, "JSON 解析失败：数组未闭合"); return 0;
        }
        return l;
    }
    if (!strncmp(*p, "true", 4)) { *p += 4; return v_bool(1); }
    if (!strncmp(*p, "false", 5)) { *p += 5; return v_bool(0); }
    if (!strncmp(*p, "null", 4)) { *p += 4; return v_null(); }
    if (c == '-' || (c >= '0' && c <= '9')) {
        const char *q = *p;
        char tmp[64];
        int len, isf = 0;
        while (*q && ((*q >= '0' && *q <= '9') || *q == '+' || *q == '-' || *q == '.' || *q == 'e' || *q == 'E')) {
            if (*q == '.' || *q == 'e' || *q == 'E') isf = 1;
            q++;
        }
        len = (int)(q - *p);
        if (len > 63) len = 63;
        memcpy(tmp, *p, (size_t)len);
        tmp[len] = 0;
        *p = q;
        if (isf) return v_flt(strtod(tmp, 0));
        return v_int((long long)strtod(tmp, 0));
    }
    throw_fmt("ValueError", line, "JSON 解析失败：不认识的开头 '%c'", c ? c : '?');
    return 0;
}

static Val *bi_len(Val **a, int n, int line)
{
    Val *v = n > 0 ? a[0] : 0;
    if (!v) { throw_exc("TypeError", "len 需要参数", line); return 0; }
    switch (v->t) {
    case V_STR: return v_int(u8_len(v->s, v->slen));
    case V_LIST: return v_int(v->n);
    case V_DICT: return v_int(v->n);
    default:
        throw_fmt("TypeError", line, "%s 没有长度", tname(v));
        return 0;
    }
}

static Val *bi_range(Val **a, int n, int line)
{
    long long from = 0, to = 0, step = 1, i;
    Val *r = v_list();
    if (n == 0) return r;
    if (n == 1) { to = (long long)as_double(a[0]); }
    else {
        from = (long long)as_double(a[0]);
        to = (long long)as_double(a[1]);
        if (n > 2) step = (long long)as_double(a[2]);
    }
    if (step == 0) { throw_exc("ValueError", "range 步长不能为 0", line); return 0; }
    if (step > 0) for (i = from; i < to; i += step) list_push(r, v_int(i));
    else for (i = from; i > to; i += step) list_push(r, v_int(i));
    return r;
}

static Val *bi_str(Val **a, int n, int line)
{
    if (n == 0) return v_str("");
    if (a[0] && a[0]->t == V_NULL) return v_str("None");
    return v_str(val_str(a[0]));
}

static Val *bi_int(Val **a, int n, int line)
{
    Val *v = n > 0 ? a[0] : 0;
    if (!v) return v_int(0);
    if (v->t == V_BOOL) return v_int(v->i);
    if (v->t == V_INT) return v_int(v->i);
    if (v->t == V_FLT) return v_int((long long)v->f);
    if (v->t == V_STR) return v_int(to_i64(v->s, 10));
    return v_int(0);
}

static Val *bi_to_num(Val **a, int n, int line)
{
    Val *v = n > 0 ? a[0] : 0;
    char *text;
    if (!v) return v_int(0);
    if (v->t == V_INT || v->t == V_FLT || v->t == V_BOOL) return v;
    text = str_trim(val_str(v));
    if (!text[0]) return v_int(0);
    if (strpbrk(text, ".eE")) return v_flt(strtod(text, 0));
    return v_int(to_i64(text, 10));
}

static Val *bi_abs(Val **a, int n, int line)
{
    Val *v = n > 0 ? a[0] : 0;
    if (!v) return v_int(0);
    if (v->t == V_FLT) return v_flt(fabs(v->f));
    if (is_num(v)) return v_int(v->i < 0 ? -v->i : v->i);
    throw_fmt("TypeError", line, "abs 需要数值，得到 %s", tname(v));
    return 0;
}

static Val *bi_min(Val **a, int n, int line)
{
    int i, best = -1;
    if (n == 1 && a[0]->t == V_LIST) {
        Val *l = a[0];
        if (l->n == 0) { throw_exc("ValueError", "min 空列表", line); return 0; }
        for (i = 0; i < l->n; i++) {
            int ok;
            if (best < 0 || val_cmp(l->a[i], l->a[best], &ok) < 0) best = i;
        }
        return l->a[best];
    }
    if (n == 0) { throw_exc("TypeError", "min 需要参数", line); return 0; }
    for (i = 0; i < n; i++) {
        int ok;
        if (best < 0 || val_cmp(a[i], a[best], &ok) < 0) best = i;
    }
    return a[best];
}

static Val *bi_max(Val **a, int n, int line)
{
    int i, best = -1;
    if (n == 1 && a[0]->t == V_LIST) {
        Val *l = a[0];
        if (l->n == 0) { throw_exc("ValueError", "max 空列表", line); return 0; }
        for (i = 0; i < l->n; i++) {
            int ok;
            if (best < 0 || val_cmp(l->a[i], l->a[best], &ok) > 0) best = i;
        }
        return l->a[best];
    }
    if (n == 0) { throw_exc("TypeError", "max 需要参数", line); return 0; }
    for (i = 0; i < n; i++) {
        int ok;
        if (best < 0 || val_cmp(a[i], a[best], &ok) > 0) best = i;
    }
    return a[best];
}

static char *str_upper(const char *s)
{
    char *r = xstrdup(s);
    int i;
    for (i = 0; r[i]; i++) if (r[i] >= 'a' && r[i] <= 'z') r[i] = (char)(r[i] - 32);
    return r;
}

static char *str_lower(const char *s)
{
    char *r = xstrdup(s);
    int i;
    for (i = 0; r[i]; i++) if (r[i] >= 'A' && r[i] <= 'Z') r[i] = (char)(r[i] + 32);
    return r;
}

static char *str_trim(const char *s)
{
    const char *p = s;
    const char *q;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    q = p + strlen(p);
    while (q > p && (q[-1] == ' ' || q[-1] == '\t' || q[-1] == '\n' || q[-1] == '\r')) q--;
    return xstrndup(p, (int)(q - p));
}

/* 列表转换 */
static Val *to_list(Val *v)
{
    Val *r = v_list();
    int i;
    if (!v) return r;
    if (v->t == V_LIST) return v;
    if (v->t == V_STR) {
        int off = 0;
        while (off < v->slen) {
            int cl = u8_clen((unsigned char)v->s[off]);
            list_push(r, v_strn(v->s + off, cl));
            off += cl;
        }
        return r;
    }
    if (v->t == V_DICT) {
        for (i = 0; i < v->n; i++) list_push(r, v->a[i]);
        return r;
    }
    list_push(r, v);
    return r;
}

static Val *bi_call(const char *name, Val **a, int n, int line)
{
    /* ---- 输出 / 基础 ---- */
    if (!strcmp(name, "print")) return bi_print(a, n, line);

#ifdef _WIN32
    if (!strcmp(name, "ffi_open")) {
        const char *dll = (n > 0 && a[0]) ? val_str(a[0]) : "";
        void *h = LoadLibraryA(dll);
        if (!h) { throw_fmt("FFIError", line, "无法加载动态库 %s", dll); return 0; }
        return v_int((long long)(size_t)h);
    }
    if (!strcmp(name, "ffi_call")) {
        void *h = (void *)(size_t)as_double(n > 0 ? a[0] : 0);
        const char *fnname = (n > 1 && a[1]) ? val_str(a[1]) : "";
        Val *argl = (n > 2 && a[2] && a[2]->t == V_LIST) ? a[2] : 0;
        const char *ret = (n > 3 && a[3]) ? val_str(a[3]) : "int";
        Val *tyl = (n > 4 && a[4] && a[4]->t == V_LIST) ? a[4] : 0;
        void *fp = h ? GetProcAddress(h, fnname) : 0;
        long long av[8];
        int i, cnt = argl ? argl->n : 0;
        long long (*f)(long long, long long, long long, long long, long long, long long);
        long long r;
        if (!fp) { throw_fmt("FFIError", line, "找不到符号 %s", fnname); return 0; }
        if (cnt > 6) cnt = 6;
        for (i = 0; i < cnt; i++) {
            const char *ty = (tyl && i < tyl->n) ? val_str(tyl->a[i]) : "int";
            Val *av2 = argl->a[i];
            av[i] = 0;
            if (!strcmp(ty, "cstr")) av[i] = (long long)(size_t)val_str(av2);
            else if (!strcmp(ty, "double") || !strcmp(ty, "float")) {
                double d = as_double(av2);
                memcpy(&av[i], &d, sizeof(double));
            } else av[i] = (long long)as_double(av2);
        }
        while (i < 6) av[i++] = 0;
        f = (long long (*)(long long, long long, long long, long long, long long, long long))fp;
        r = f(av[0], av[1], av[2], av[3], av[4], av[5]);
        if (!strcmp(ret, "double") || !strcmp(ret, "float")) {
            double d;
            memcpy(&d, &r, sizeof(double));
            return v_flt(d);
        }
        if (!strcmp(ret, "cstr")) return v_str(r ? (char *)(size_t)r : "");
        if (!strcmp(ret, "void")) return v_null();
        return v_int((int)r);
    }
#endif
    if (!strcmp(name, "len")) return bi_len(a, n, line);
    if (!strcmp(name, "range")) return bi_range(a, n, line);
    if (!strcmp(name, "str") || !strcmp(name, "to_str")) return bi_str(a, n, line);
    if (!strcmp(name, "int")) return bi_int(a, n, line);
    if (!strcmp(name, "to_num")) return bi_to_num(a, n, line);
    if (!strcmp(name, "type") || !strcmp(name, "type_of"))
        return v_str(tname(n > 0 ? a[0] : 0));
    if (!strcmp(name, "list")) {
        if (n == 0) return v_list();
        if (n > 1) {
            Val *r = v_list();
            int i;
            for (i = 0; i < n; i++) list_push(r, a[i]);
            return r;
        }
        if (a[0] && (a[0]->t == V_INT || a[0]->t == V_FLT || a[0]->t == V_BOOL)) {
            long long k = (long long)as_double(a[0]), i;
            Val *r = v_list();
            for (i = 0; i < k; i++) list_push(r, v_int(0));
            return r;
        }
        return to_list(a[0]);
    }

    /* ---- 数学 ---- */
    if (!strcmp(name, "abs")) return bi_abs(a, n, line);
    if (!strcmp(name, "min")) return bi_min(a, n, line);
    if (!strcmp(name, "max")) return bi_max(a, n, line);
    if (!strcmp(name, "div")) {
        long long x = (long long)as_double(a[0]), y = (long long)as_double(a[1]), q;
        if (y == 0) { throw_exc("ZeroDivisionError", "除以零", line); return 0; }
        q = x / y;
        if ((x % y != 0) && ((x < 0) != (y < 0))) q--;
        return v_int(q);
    }
    if (!strcmp(name, "clamp")) {
        double v = as_double(a[0]), lo = as_double(a[1]), hi = as_double(a[2]);
        if (v < lo) v = lo;
        if (v > hi) v = hi;
        return v_flt(v);
    }
    if (!strcmp(name, "lerp")) {
        double x = as_double(a[0]), y = as_double(a[1]), t = as_double(a[2]);
        return v_flt(x + (y - x) * t);
    }
    if (!strcmp(name, "remap")) {
        double v = as_double(a[0]), i0 = as_double(a[1]), i1 = as_double(a[2]);
        double o0 = as_double(a[3]), o1 = as_double(a[4]);
        if (i1 == i0) return v_flt(o0);
        return v_flt((v - i0) / (i1 - i0) * (o1 - o0) + o0);
    }
    if (!strcmp(name, "sign")) {
        double x = as_double(a[0]);
        return v_int(x < 0 ? -1 : (x > 0 ? 1 : 0));
    }
    if (!strcmp(name, "distance")) {
        double x1 = as_double(a[0]), y1 = as_double(a[1]), x2 = as_double(a[2]), y2 = as_double(a[3]);
        return v_flt(sqrt((x2 - x1) * (x2 - x1) + (y2 - y1) * (y2 - y1)));
    }
    if (!strcmp(name, "angle")) {
        double x1 = as_double(a[0]), y1 = as_double(a[1]), x2 = as_double(a[2]), y2 = as_double(a[3]);
        return v_flt(atan2(y2 - y1, x2 - x1));
    }
    if (!strcmp(name, "randi")) {
        long long lo = (long long)as_double(a[0]), hi = (long long)as_double(a[1]);
        if (hi < lo) { long long t = lo; lo = hi; hi = t; }
        return v_int(lo + (long long)(rand() % (int)(hi - lo + 1)));
    }
    if (!strcmp(name, "randstr")) {
        static const char *cs = "abcdefghijklmnopqrstuvwxyz0123456789";
        long long k = (long long)as_double(a[0]), i;
        char *buf = (char *)xmalloc((size_t)k + 1);
        for (i = 0; i < k; i++) buf[i] = cs[rand() % 36];
        buf[k] = 0;
        return v_strn(buf, (int)k);
    }
    if (!strcmp(name, "seed")) { srand((unsigned int)as_double(a[0])); return v_null(); }
    if (!strcmp(name, "round")) {
        double x = as_double(a[0]);
        if (n > 1 && a[1] && a[1]->t != V_NULL) {
            int nd = (int)as_double(a[1]);
            double m = 1.0, i;
            for (i = 0; i < nd; i++) m *= 10.0;
            for (i = 0; i > nd; i--) m /= 10.0;
            return v_flt(floor(x * m + 0.5) / m);
        }
        return v_int((long long)floor(x + 0.5));
    }
    if (!strcmp(name, "floor")) return v_int((long long)floor(as_double(a[0])));
    if (!strcmp(name, "ceil")) return v_int((long long)ceil(as_double(a[0])));

    /* ---- 字符串 ---- */
    if (!strcmp(name, "upper")) return v_str(str_upper(val_str(a[0])));
    if (!strcmp(name, "lower")) return v_str(str_lower(val_str(a[0])));
    if (!strcmp(name, "trim")) return v_str(str_trim(val_str(a[0])));
    if (!strcmp(name, "strpad")) {
        char *s = val_str(a[0]);
        int w = (int)as_double(a[1]);
        char *ch = n > 2 ? val_str(a[2]) : xstrdup(" ");
        char *buf = 0;
        int len = 0, cap = 0, cl = u8_len(s, (int)strlen(s));
        int cw = ch[0] ? u8_len(ch, (int)strlen(ch)) : 1;
        int pad = w - cl * (cw ? 1 : 1);
        int i;
        sb_puts(&buf, &len, &cap, s);
        for (i = 0; i < pad; i++) sb_puts(&buf, &len, &cap, ch[0] ? ch : " ");
        return v_str(buf ? buf : "");
    }
    if (!strcmp(name, "strcut")) {
        char *s = val_str(a[0]);
        int clen = u8_len(s, (int)strlen(s));
        int from = n > 1 ? (int)as_double(a[1]) : 0;
        int to = n > 2 ? (int)as_double(a[2]) : clen;
        int b0, b1;
        if (from < 0) from += clen;
        if (to < 0) to += clen;
        if (from < 0) from = 0;
        if (to > clen) to = clen;
        if (to < from) to = from;
        b0 = u8_off(s, (int)strlen(s), from);
        b1 = u8_off(s, (int)strlen(s), to);
        if (b0 < 0) b0 = (int)strlen(s);
        if (b1 < 0) b1 = (int)strlen(s);
        return v_strn(s + b0, b1 - b0);
    }
    if (!strcmp(name, "ord")) {
        unsigned int cp = 0;
        char *s = val_str(a[0]);
        u8_decode(s, (int)strlen(s), 0, &cp);
        return v_int((long long)cp);
    }
    if (!strcmp(name, "chr")) {
        char out[4];
        int len = u8_encode((unsigned int)as_double(a[0]), out);
        return v_strn(out, len);
    }
    if (!strcmp(name, "strfind")) {
        char *h = val_str(a[0]);
        char *nd = n > 1 ? val_str(a[1]) : xstrdup("");
        int start = n > 2 ? (int)as_double(a[2]) : 0;
        int hn = (int)strlen(h), nn = (int)strlen(nd);
        int bo;
        if (start < 0) start = 0;
        bo = u8_off(h, hn, start);
        if (bo < 0) return v_int(-1);
        {
            int pos = str_find_sub(h, hn, nd, nn, bo);
            return v_int(pos < 0 ? -1 : u8_len(h, pos));
        }
    }
    if (!strcmp(name, "strlines")) {
        char *s = val_str(a[0]);
        Val *r = v_list();
        int i = 0, st = 0, L = (int)strlen(s);
        while (i <= L) {
            if (i == L || s[i] == '\n') {
                list_push(r, v_strn(s + st, i - st));
                st = i + 1;
            }
            i++;
        }
        return r;
    }
    if (!strcmp(name, "strjoin")) {
        Val *l = a[0];
        char *sep = n > 1 ? val_str(a[1]) : xstrdup("");
        char *buf = 0;
        int len = 0, cap = 0, i;
        if (!l || l->t != V_LIST) { throw_exc("TypeError", "strjoin 需要列表", line); return 0; }
        for (i = 0; i < l->n; i++) {
            char *s = val_str(l->a[i]);
            if (i) sb_puts(&buf, &len, &cap, sep);
            sb_puts(&buf, &len, &cap, s);
        }
        return v_str(buf ? buf : "");
    }
    if (!strcmp(name, "strreplace")) {
        char *h = val_str(a[0]);
        char *nd = n > 1 ? val_str(a[1]) : xstrdup("");
        char *to = n > 2 ? val_str(a[2]) : xstrdup("");
        int hn = (int)strlen(h), nn = (int)strlen(nd), tn = (int)strlen(to), i = 0;
        char *buf = 0;
        int len = 0, cap = 0;
        if (nn == 0) return v_str(h);
        for (;;) {
            int p = str_find_sub(h, hn, nd, nn, i);
            if (p < 0) { sb_put(&buf, &len, &cap, h + i, hn - i); break; }
            sb_put(&buf, &len, &cap, h + i, p - i);
            sb_put(&buf, &len, &cap, to, tn);
            i = p + nn;
        }
        return v_str(buf ? buf : "");
    }
    if (!strcmp(name, "strsplit")) {
        char *h = val_str(a[0]);
        char *sep = (n > 1 && a[1] && a[1]->t != V_NULL) ? val_str(a[1]) : 0;
        int maxsplit = (n > 2 && a[2] && a[2]->t != V_NULL) ? (int)as_double(a[2]) : -1;
        int hn = (int)strlen(h);
        Val *r = v_list();
        int i = 0, done = 0;
        if (!sep || !sep[0]) {
            while (i < hn && !(maxsplit >= 0 && done >= maxsplit)) {
                int st;
                while (i < hn && (h[i] == ' ' || h[i] == '\t' || h[i] == '\n' || h[i] == '\r')) i++;
                st = i;
                while (i < hn && !(h[i] == ' ' || h[i] == '\t' || h[i] == '\n' || h[i] == '\r')) i++;
                if (i > st) { list_push(r, v_strn(h + st, i - st)); done++; }
            }
            return r;
        }
        {
            int nn = (int)strlen(sep);
            for (;;) {
                int p;
                if (maxsplit >= 0 && done >= maxsplit) { list_push(r, v_strn(h + i, hn - i)); break; }
                p = str_find_sub(h, hn, sep, nn, i);
                if (p < 0) { list_push(r, v_strn(h + i, hn - i)); break; }
                list_push(r, v_strn(h + i, p - i));
                done++;
                i = p + nn;
            }
        }
        return r;
    }
    if (!strcmp(name, "strcount")) {
        char *h = val_str(a[0]);
        char *nd = n > 1 ? val_str(a[1]) : xstrdup("");
        int hn = (int)strlen(h), nn = (int)strlen(nd), i = 0, c = 0;
        if (nn == 0) return v_int(0);
        while ((i = str_find_sub(h, hn, nd, nn, i)) >= 0) { c++; i += nn; }
        return v_int(c);
    }
    if (!strcmp(name, "strstart")) {
        char *h = val_str(a[0]);
        char *p = n > 1 ? val_str(a[1]) : xstrdup("");
        int hn = (int)strlen(h), pn = (int)strlen(p);
        return v_bool(pn <= hn && memcmp(h, p, (size_t)pn) == 0);
    }
    if (!strcmp(name, "strend")) {
        char *h = val_str(a[0]);
        char *p = n > 1 ? val_str(a[1]) : xstrdup("");
        int hn = (int)strlen(h), pn = (int)strlen(p);
        return v_bool(pn <= hn && memcmp(h + hn - pn, p, (size_t)pn) == 0);
    }
    if (!strcmp(name, "hash")) {
        char *s = val_str(a[0]);
        unsigned int h = 2166136261u;
        int i;
        for (i = 0; s[i]; i++) { h ^= (unsigned char)s[i]; h *= 16777619u; }
        return v_int((long long)(h & 0x7FFFFFFF));
    }

    /* ---- 数组 ---- */
    if (!strcmp(name, "arrappend")) {
        if (n >= 2 && a[0] && a[0]->t == V_LIST) list_push(a[0], a[1]);
        return v_null();
    }
    if (!strcmp(name, "arrpop")) {
        if (n >= 1 && a[0] && a[0]->t == V_LIST && a[0]->n > 0) return a[0]->a[--a[0]->n];
        return v_null();
    }
    if (!strcmp(name, "arrfind")) {
        int i;
        if (n >= 2 && a[0] && a[0]->t == V_LIST)
            for (i = 0; i < a[0]->n; i++) if (val_eq(a[0]->a[i], a[1])) return v_int(i);
        return v_int(-1);
    }
    if (!strcmp(name, "arrfill")) {
        long long sz = (long long)as_double(a[0]), i;
        Val *r = v_list();
        for (i = 0; i < sz; i++) list_push(r, n > 1 ? a[1] : v_int(0));
        return r;
    }
    if (!strcmp(name, "arrdup")) {
        Val *r = v_list();
        int i;
        if (a[0] && a[0]->t == V_LIST)
            for (i = 0; i < a[0]->n; i++) list_push(r, a[0]->a[i]);
        return r;
    }
    if (!strcmp(name, "arrrev")) {
        Val *r = v_list();
        int i;
        if (a[0] && a[0]->t == V_LIST)
            for (i = a[0]->n - 1; i >= 0; i--) list_push(r, a[0]->a[i]);
        return r;
    }
    if (!strcmp(name, "shuffle")) {
        int i;
        Val *l = a[0];
        if (!l || l->t != V_LIST) return l;
        for (i = l->n - 1; i > 0; i--) {
            int j = rand() % (i + 1);
            Val *t = l->a[i]; l->a[i] = l->a[j]; l->a[j] = t;
        }
        return l;
    }
    if (!strcmp(name, "max_arr")) return bi_max(a, 1, line);
    if (!strcmp(name, "min_arr")) return bi_min(a, 1, line);
    if (!strcmp(name, "sum_arr")) {
        Val *l = a[0];
        int i, isf = 0;
        long long si = 0;
        double sf = 0;
        if (!l || l->t != V_LIST) return v_int(0);
        for (i = 0; i < l->n; i++) if (l->a[i] && l->a[i]->t == V_FLT) isf = 1;
        for (i = 0; i < l->n; i++) {
            if (isf) sf += as_double(l->a[i]);
            else si += (long long)as_double(l->a[i]);
        }
        return isf ? v_flt(sf) : v_int(si);
    }
    if (!strcmp(name, "arrinsert")) {
        Val *l = a[0];
        int idx = (int)as_double(a[1]), i;
        if (!l || l->t != V_LIST) return v_null();
        if (idx < 0) idx += l->n;
        if (idx < 0) idx = 0;
        if (idx > l->n) idx = l->n;
        list_push(l, v_null());
        for (i = l->n - 1; i > idx; i--) l->a[i] = l->a[i - 1];
        l->a[idx] = a[2];
        return v_null();
    }
    if (!strcmp(name, "arrremove")) {
        Val *l = a[0];
        int i;
        if (!l || l->t != V_LIST) return v_null();
        for (i = 0; i < l->n; i++) {
            if (val_eq(l->a[i], a[1])) {
                int k;
                for (k = i; k + 1 < l->n; k++) l->a[k] = l->a[k + 1];
                l->n--;
                return v_null();
            }
        }
        return v_null();
    }
    if (!strcmp(name, "arrsort")) {
        Val *l = a[0];
        int i, j, rev = (n > 1 && truthy(a[1]));
        if (!l || l->t != V_LIST) return v_null();
        for (i = 1; i < l->n; i++) {
            Val *key = l->a[i];
            j = i - 1;
            while (j >= 0) {
                int ok, c = val_cmp(l->a[j], key, &ok);
                if (!ok || (rev ? c >= 0 : c <= 0)) break;
                l->a[j + 1] = l->a[j];
                j--;
            }
            l->a[j + 1] = key;
        }
        return v_null();
    }
    if (!strcmp(name, "arrcount")) {
        Val *l = a[0];
        int i, c = 0;
        if (!l || l->t != V_LIST) return v_int(0);
        for (i = 0; i < l->n; i++) if (val_eq(l->a[i], a[1])) c++;
        return v_int(c);
    }

    /* ---- 高阶 ---- */
    if (!strcmp(name, "any")) {
        Val *l = to_list(a[0]);
        int i;
        for (i = 0; i < l->n; i++) if (truthy(l->a[i])) return v_bool(1);
        return v_bool(0);
    }
    if (!strcmp(name, "all")) {
        Val *l = to_list(a[0]);
        int i;
        for (i = 0; i < l->n; i++) if (!truthy(l->a[i])) return v_bool(0);
        return v_bool(1);
    }
    if (!strcmp(name, "map")) {
        Val *fn = a[0], *l = to_list(a[1]);
        Val *r = v_list();
        int i;
        for (i = 0; i < l->n; i++) {
            Val *args[1];
            args[0] = l->a[i];
            list_push(r, call_value(fn, args, 1, line));
            if (g_thrown) return 0;
        }
        return r;
    }
    if (!strcmp(name, "filter")) {
        Val *fn = a[0], *l = to_list(a[1]);
        Val *r = v_list();
        int i;
        for (i = 0; i < l->n; i++) {
            Val *args[1];
            Val *keep;
            args[0] = l->a[i];
            keep = call_value(fn, args, 1, line);
            if (g_thrown) return 0;
            if (truthy(keep)) list_push(r, l->a[i]);
        }
        return r;
    }
    if (!strcmp(name, "enumerate")) {
        Val *l = to_list(a[0]);
        Val *r = v_list();
        int i;
        for (i = 0; i < l->n; i++) {
            Val *pair = v_list();
            list_push(pair, v_int(i));
            list_push(pair, l->a[i]);
            list_push(r, pair);
        }
        return r;
    }
    if (!strcmp(name, "zip")) {
        Val *r = v_list();
        int i, k, minlen = -1;
        for (i = 0; i < n; i++) {
            Val *l = to_list(a[i]);
            if (minlen < 0 || l->n < minlen) minlen = l->n;
        }
        if (minlen < 0) return r;
        for (k = 0; k < minlen; k++) {
            Val *pair = v_list();
            for (i = 0; i < n; i++) list_push(pair, to_list(a[i])->a[k]);
            list_push(r, pair);
        }
        return r;
    }

    /* ---- 时间 / 文件 ---- */
    if (!strcmp(name, "clock")) return v_flt((double)clock() / (double)CLOCKS_PER_SEC);
    if (!strcmp(name, "now")) {
        time_t t = time(0);
        struct tm *lt = localtime(&t);
        char buf[64];
        snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
                 lt->tm_year + 1900, lt->tm_mon + 1, lt->tm_mday,
                 lt->tm_hour, lt->tm_min, lt->tm_sec);
        return v_str(buf);
    }
    if (!strcmp(name, "sleep") || !strcmp(name, "wait")) {
        double sec = as_double(a[0]);
        clock_t end = clock() + (clock_t)(sec * CLOCKS_PER_SEC);
        while (clock() < end) { }
        return v_null();
    }
    if (!strcmp(name, "fileexists")) {
        char *p = val_str(a[0]);
        FILE *f = fopen(p, "rb");
        if (f) { fclose(f); return v_bool(1); }
        return v_bool(0);
    }
    if (!strcmp(name, "fileread") || !strcmp(name, "filecat")) {
        char *p = val_str(a[0]);
        int sl = 0;
        char *c = read_all(p, &sl);
        if (!c) { throw_fmt("IOError", line, "无法打开 %s", p); return 0; }
        return v_strn(c, sl);
    }
    if (!strcmp(name, "filewrite")) {
        char *p = val_str(a[0]);
        char *c = val_str(a[1]);
        FILE *f = fopen(p, "wb");
        if (!f) { throw_fmt("IOError", line, "无法写入 %s", p); return 0; }
        fwrite(c, 1, strlen(c), f);
        fclose(f);
        return v_null();
    }
    if (!strcmp(name, "filelines")) {
        Val *r = v_list();
        int sl = 0;
        char *c = read_all(val_str(a[0]), &sl);
        int i = 0, st = 0;
        if (!c) return r;
        while (i <= sl) {
            if (i == sl || c[i] == '\n') {
                list_push(r, v_strn(c + st, i - st));
                st = i + 1;
            }
            i++;
        }
        return r;
    }

    /* ---- JSON ---- */
    if (!strcmp(name, "json_encode")) {
        JBuf b; b.p = 0; b.n = 0; b.cap = 0;
        Val *r;
        json_enc(n > 0 ? a[0] : 0, &b);
        r = v_strn(b.p ? b.p : "", b.n);
        free(b.p);
        return r;
    }
    if (!strcmp(name, "json_decode")) {
        const char *p = (n > 0 && a[0]) ? val_str(a[0]) : "";
        Val *v = jparse(&p, line);
        if (g_thrown) return v_null();
        return v;
    }

    throw_fmt("NameError", line, "内建函数 %s 尚未在原生解释器中实现", name);
    return 0;
}

/* ================= 调用 ================= */

static int is_stmt_kind(const char *k)
{
    static const char *ks[] = {
        "var", "const", "set", "def", "while", "for", "if", "elif", "else",
        "return", "break", "continue", "import", "try", "catch", "finally",
        "class", "struct", "interface", "enum", "match", "with", "raise",
        "assign", "decl", "export", "asm", 0
    };
    int i;
    if (!k) return 1;
    for (i = 0; ks[i]; i++) if (!strcmp(k, ks[i])) return 1;
    return 0;
}

static Val *call_fn_inner(Val *fn, Val **args, int n, int line)
{
        Node *def = fn->fn;
        Node *params = 0;
        Node *body;
        Env *env;
        int i, np = 0;
        int is_lambda = 0;

        if (!def) { throw_exc("TypeError", "无效的函数对象", line); return 0; }
        if (!strcmp(def->kind, "lambda")) {
            is_lambda = 1;
            params = def->nk > 0 ? def->kid[0] : 0;
            body = def->nk > 1 ? def->kid[1] : 0;
        } else if (def->nk > 0 && def->kid[0] && !strcmp(def->kid[0]->kind, "params")) {
            params = def->kid[0];
            body = def->nk > 1 ? def->kid[1] : 0;
        } else {
            body = def->nk > 0 ? def->kid[0] : 0;
        }

        np = params ? params->nk : 0;
        env = env_new(fn->env);
        dbg_bind_env(env);
        if (fn->self) env_def(env, "self", fn->self, 0);
        if (fn->cls && fn->cls->base) {
            Val *sv = v_new(V_SUPER);
            sv->cls = fn->cls->base->cls;
            sv->self = fn->self;
            env_def(env, "super", sv, 0);
        }
        {
            int pi = 0, ai = 0;
            for (; pi < np; pi++) {
                Node *p = params->kid[pi];
                const char *pn = p->name ? p->name : "?";
                if (pi == 0 && (!strcmp(pn, "self") || !strcmp(pn, "this"))) {
                    /* 显式 self 形参：由绑定提供，不占实参位 */
                    if (fn->self) env_def(env, pn, fn->self, 0);
                    continue;
                }
                env_def(env, pn, ai < n ? args[ai] : v_null(), 0);
                ai++;
            }
        }
        if (is_lambda) {
            Val *r = ev(body, env);
            return g_thrown ? 0 : r;
        }
        {
            Val *saved_last = g_last_val;
            int r;
            Node *last = (body && body->nk) ? body->kid[body->nk - 1] : 0;
            int last_is_expr = last && !is_stmt_kind(last->kind);
            g_last_val = 0;
            r = ex(body, env);
            {
                Val *implicit = g_last_val;
                g_last_val = saved_last;
                if (r == C_RETURN) {
                    Val *rv = g_retval;
                    g_retval = 0;
                    return rv ? rv : v_null();
                }
                if (r == C_THROW) return 0;
                if (r == C_EXIT) return 0;
                return (last_is_expr && implicit) ? implicit : v_null();
            }
        }
}

static Val *call_value(Val *fn, Val **args, int n, int line)
{
    if (g_thrown) return 0;

    if (!fn) { throw_exc("TypeError", "调用了 null", line); return 0; }

    if (fn->t == V_BUILTIN) return bi_call(fn->bi, args, n, line);

    if (fn->t == V_FN) {
        Val *rv;
        Node *d0 = fn->fn;
        int dsave = dbg_push(d0 && d0->name ? d0->name : "<fn>", d0 ? d0->line : line);
        rv = call_fn_inner(fn, args, n, line);
        dbg_pop(dsave);
        return rv;
    }

    if (fn->t == V_CLS) {
        /* 实例化 */
        Val *inst = v_new(V_INST);
        inst->cls = fn->cls;
        inst->env = env_new(fn->cls->env);
        inst->self = inst;
        /* 类字段默认值 */
        {
            Cls *c = fn->cls;
            while (c) {
                int i;
                for (i = 0; i < c->env->n; i++) {
                    Val *val = c->env->vals[i];
                    if (val && (val->t == V_FN || val->t == V_CLS || val->t == V_BUILTIN)) continue;
                    env_def(inst->env, c->env->names[i], val, 0);
                }
                c = c->base ? c->base->cls : 0;
            }
        }
        {
            Val *init = cls_find_method(fn->cls, "init");
            if (!init) init = cls_find_method(fn->cls, "__init__");
            if (init) {
                Val *bound = v_new(V_FN);
                bound->fn = init->fn;
                bound->env = init->env;
                bound->self = inst;
                bound->cls = fn->cls;
                call_value(bound, args, n, line);
                if (g_thrown) return 0;
            } else if (n > 0) {
                /* struct / 无 init 的类：按字段声明顺序填充位置参数 */
                Cls *chain[16];
                int cn = 0, ci, k = 0;
                Cls *c = fn->cls;
                while (c && cn < 16) { chain[cn++] = c; c = c->base ? c->base->cls : 0; }
                for (ci = cn - 1; ci >= 0; ci--) {
                    Env *ce = chain[ci]->env;
                    int j;
                    for (j = 0; j < ce->n; j++) {
                        Val *fv = ce->vals[j];
                        if (fv && (fv->t == V_FN || fv->t == V_CLS || fv->t == V_BUILTIN)) continue;
                        if (k < n) env_def(inst->env, ce->names[j], args[k++], 0);
                    }
                }
            }
        }
        return inst;
    }

    throw_fmt("TypeError", line, "%s 不可调用", tname(fn));
    return 0;
}

/* ================= 赋值 ================= */

static void set_member(Val *obj, const char *name, Val *v, int line)
{
    if (!obj) { throw_exc("TypeError", "对 null 设置成员", line); return; }
    if (obj->t == V_INST) {
        env_def(obj->env, name, v, 0);
        return;
    }
    if (obj->t == V_CLS) {
        env_def(obj->cls->env, name, v, 0);
        return;
    }
    throw_fmt("TypeError", line, "%s 不能设置成员 %s", tname(obj), name);
}

static void set_index(Val *obj, Val *idx, Val *v, int line)
{
    if (obj && obj->t == V_LIST) {
        long long i = (long long)as_double(idx);
        if (i < 0) i += obj->n;
        if (i < 0 || i >= obj->n) {
            throw_fmt("IndexError", line, "列表下标 %lld 越界（长度 %d）", i, obj->n);
            return;
        }
        obj->a[i] = v;
        return;
    }
    if (obj && obj->t == V_DICT) { dict_set(obj, idx, v); return; }
    throw_fmt("TypeError", line, "%s 不支持下标赋值", tname(obj));
}

static int assign_to(Node *target, Val *v, Env *e, int line)
{
    if (!target) return C_NORMAL;

    if (!strcmp(target->kind, "id")) {
        int was_const = 0;
        if (!env_assign(e, target->name, v, &was_const)) {
            /* 未声明则视为本层定义（宽松处理） */
            env_def(e, target->name, v, 0);
            return C_NORMAL;
        }
        if (was_const) {
            throw_fmt("TypeError", line, "不能修改常量 %s", target->name);
            return C_THROW;
        }
        return C_NORMAL;
    }
    if (!strcmp(target->kind, "member")) {
        Val *obj = ev(target->kid[0], e);
        Node *nm = target->nk > 1 ? target->kid[1] : 0;
        if (g_thrown) return C_THROW;
        set_member(obj, nm && nm->name ? nm->name : "", v, line);
        return g_thrown ? C_THROW : C_NORMAL;
    }
    if (!strcmp(target->kind, "index")) {
        Val *obj = ev(target->kid[0], e);
        Val *idx;
        if (g_thrown) return C_THROW;
        idx = ev(target->nk > 1 ? target->kid[1] : 0, e);
        if (g_thrown) return C_THROW;
        set_index(obj, idx, v, line);
        return g_thrown ? C_THROW : C_NORMAL;
    }
    throw_fmt("SyntaxError", line, "无法赋值的目标");
    return C_THROW;
}

/* ================= 语句执行 ================= */

static Env *g_global = 0;
static const char *g_cur_file = "";

static Val *make_class(Node *n, Env *e)
{
    Cls *c = (Cls *)xmalloc(sizeof(Cls));
    Val *cv = v_new(V_CLS);
    Env *cenv = env_new(e);
    Node *base_node = 0;
    Node *body = 0;

    memset(c, 0, sizeof(Cls));
    c->name = xstrdup(n->name ? n->name : "?");
    c->env = cenv;

    if (n->nk >= 2) {
        base_node = n->kid[0];
        body = n->kid[1];
    } else if (n->nk == 1) {
        body = n->kid[0];
    }

    if (base_node && !strcmp(base_node->kind, "id")) {
        Val *b = 0;
        if (env_lookup(e, base_node->name, &b) && b && b->t == V_CLS)
            c->base = b;
    }

    cv->cls = c;
    /* 类名先进作用域，支持类内自引用 */
    if (n->name) env_def(e, n->name, cv, 0);

    if (body) {
        int r = ex(body, cenv);
        if (r != C_NORMAL && r != C_THROW) { /* return 类体内无意义 */ }
    }
    return cv;
}

static int ex_block(Node *n, Env *e);

static int ex(Node *n, Env *e)
{
    const char *k;
    if (!n) return C_NORMAL;
    k = n->kind;

    if (g_dbg_hook) {
        if (g_ndepth > 0) g_frames[g_ndepth - 1].line = n->line;
        g_dbg_hook(n);
    }

    if (!strcmp(k, "program")) return ex_block(n, e);
    if (!strcmp(k, "block")) return ex_block(n, e);

    if (!strcmp(k, "var") || !strcmp(k, "const")) {
        Val *v = v_null();
        if (n->nk > 0) {
            v = ev(n->kid[0], e);
            if (g_thrown) return C_THROW;
        }
        if (n->name) {
            g_pending_annot = n->op;
            env_def(e, n->name, coerce_to(n->op, v), !strcmp(k, "const"));
            g_pending_annot = 0;
        }
        return C_NORMAL;
    }

    if (!strcmp(k, "set") || !strcmp(k, "assign")) {
        Val *v;
        if (n->nk < 2) return C_NORMAL;
        v = ev(n->kid[1], e);
        if (g_thrown) return C_THROW;
        if (!strcmp(k, "assign") && n->op && strcmp(n->op, "=")) {
            /* 复合赋值：+= 等 */
            Val *cur = ev(n->kid[0], e);
            char op[4];
            int r;
            if (g_thrown) return C_THROW;
            op[0] = n->op[0];
            op[1] = 0;
            v = arith(op, cur, v, n->line);
            if (g_thrown) return C_THROW;
            r = assign_to(n->kid[0], v, e, n->line);
            return r;
        }
        return assign_to(n->kid[0], v, e, n->line);
    }

    if (!strcmp(k, "def")) {
        Val *f = v_new(V_FN);
        f->fn = n;
        f->env = e;
        if (n->name) env_def(e, n->name, f, 0);
        return C_NORMAL;
    }

    if (!strcmp(k, "class") || !strcmp(k, "struct") || !strcmp(k, "interface")) {
        make_class(n, e);
        return g_thrown ? C_THROW : C_NORMAL;
    }

    if (!strcmp(k, "if")) {
        /* kids: [cond, then块, elif/else...] */
        int i;
        Val *c;
        if (n->nk < 2) return C_NORMAL;
        c = ev(n->kid[0], e);
        if (g_thrown) return C_THROW;
        if (truthy(c)) return ex(n->kid[1], e);
        for (i = 2; i < n->nk; i++) {
            Node *br = n->kid[i];
            if (!strcmp(br->kind, "elif")) {
                Val *cc = ev(br->kid[0], e);
                if (g_thrown) return C_THROW;
                if (truthy(cc)) return ex(br->kid[1], e);
            } else if (!strcmp(br->kind, "else")) {
                return br->nk ? ex(br->kid[br->nk - 1], e) : C_NORMAL;
            }
        }
        return C_NORMAL;
    }

    if (!strcmp(k, "elif") || !strcmp(k, "else")) {
        if (!strcmp(k, "else")) {
            return n->nk ? ex(n->kid[n->nk - 1], e) : C_NORMAL;
        }
        /* elif 由 if 的 kids 内联处理 */
        return C_NORMAL;
    }

    if (!strcmp(k, "while")) {
        if (n->nk < 2) return C_NORMAL;
        for (;;) {
            Val *c = ev(n->kid[0], e);
            int r;
            if (g_thrown) return C_THROW;
            if (!truthy(c)) break;
            r = ex(n->kid[1], e);
            if (r == C_BREAK) break;
            if (r == C_CONTINUE) continue;
            if (r != C_NORMAL) return r;
        }
        return C_NORMAL;
    }

    if (!strcmp(k, "for")) {
        Node *var = n->nk > 0 ? n->kid[0] : 0;
        Val *it;
        Node *body;
        int i;
        if (n->nk < 3) return C_NORMAL;
        it = ev(n->kid[1], e);
        if (g_thrown) return C_THROW;
        body = n->kid[2];

        if (it->t == V_LIST) {
            for (i = 0; i < it->n; i++) {
                int r;
                if (var && var->name) env_def(e, var->name, it->a[i], 0);
                r = ex(body, e);
                if (r == C_BREAK) break;
                if (r == C_CONTINUE) continue;
                if (r != C_NORMAL) return r;
            }
            return C_NORMAL;
        }
        if (it->t == V_STR) {
            int off = 0;
            while (off < it->slen) {
                int cl = u8_clen((unsigned char)it->s[off]);
                int r;
                if (var && var->name) env_def(e, var->name, v_strn(it->s + off, cl), 0);
                off += cl;
                r = ex(body, e);
                if (r == C_BREAK) break;
                if (r == C_CONTINUE) continue;
                if (r != C_NORMAL) return r;
            }
            return C_NORMAL;
        }
        if (it->t == V_DICT) {
            for (i = 0; i < it->n; i++) {
                int r;
                if (var && var->name) env_def(e, var->name, it->a[i], 0);
                r = ex(body, e);
                if (r == C_BREAK) break;
                if (r == C_CONTINUE) continue;
                if (r != C_NORMAL) return r;
            }
            return C_NORMAL;
        }
        throw_fmt("TypeError", n->line, "%s 不可迭代", tname(it));
        return C_THROW;
    }

    if (!strcmp(k, "return")) {
        g_retval = n->nk ? ev(n->kid[0], e) : v_null();
        return g_thrown ? C_THROW : C_RETURN;
    }
    if (!strcmp(k, "break")) return C_BREAK;
    if (!strcmp(k, "continue")) return C_CONTINUE;

    if (!strcmp(k, "export")) {
        return n->nk ? ex(n->kid[0], e) : C_NORMAL;
    }

    if (!strcmp(k, "raise")) {
        Node *x = n->nk ? n->kid[0] : 0;
        if (x && !strcmp(x->kind, "call") && x->nk > 1) {
            Node *cal = x->kid[0];
            const char *ename = "Error";
            char *m = "";
            if (cal && !strcmp(cal->kind, "id") && cal->name) ename = cal->name;
            if (x->kid[1]->nk > 0) {
                Val *mv = ev(x->kid[1]->kid[0], e);
                if (g_thrown) return C_THROW;
                m = val_str(mv);
            }
            throw_exc(ename, m, n->line);
            return C_THROW;
        }
        if (x) {
            Val *v = ev(x, e);
            if (g_thrown) return C_THROW;
            throw_exc("Error", val_str(v), n->line);
            return C_THROW;
        }
        throw_exc("Error", "raise", n->line);
        return C_THROW;
    }

    if (!strcmp(k, "enum")) {
        Cls *ec = (Cls *)xmalloc(sizeof(Cls));
        Val *cv = v_new(V_CLS);
        Env *cenv = env_new(e);
        int i;
        long long cur = 0;
        memset(ec, 0, sizeof(Cls));
        ec->name = xstrdup(n->name ? n->name : "?");
        ec->env = cenv;
        cv->cls = ec;
        if (n->name) env_def(e, n->name, cv, 0);
        if (n->nk > 0) {
            Node *b = n->kid[n->nk - 1];
            for (i = 0; i < b->nk; i++) {
                Node *m = b->kid[i];
                const char *enumName = 0;
                if (!strcmp(m->kind, "var") || !strcmp(m->kind, "const") || !strcmp(m->kind, "id") || !strcmp(m->kind, "assign")) {
                    enumName = m->name;
                    if (!enumName && m->nk > 0 && !strcmp(m->kid[0]->kind, "id")) enumName = m->kid[0]->name;
                }
                if (!enumName) continue;
                if (m->nk > 0 && (m->name || strcmp(m->kind, "assign"))) {
                    Val *v = ev(m->kid[0], cenv);
                    if (g_thrown) return C_THROW;
                    cur = (long long)as_double(v);
                } else if (!strcmp(m->kind, "assign") && m->nk > 1) {
                    Val *v = ev(m->kid[1], cenv);
                    if (g_thrown) return C_THROW;
                    cur = (long long)as_double(v);
                }
                env_def(cenv, enumName, v_int(cur), 1);
                cur++;
            }
        }
        return C_NORMAL;
    }

    if (!strcmp(k, "match")) {
        Val *v;
        int i;
        if (n->nk < 1) return C_NORMAL;
        v = ev(n->kid[0], e);
        if (g_thrown) return C_THROW;
        for (i = 1; i < n->nk; i++) {
            Node *cs = n->kid[i];
            if (!strcmp(cs->kind, "case")) {
                Node *pn = cs->nk > 0 ? cs->kid[0] : 0;
                Val *pat;
                if (pn && !strcmp(pn->kind, "id") && pn->name) {
                    Val *probe = 0;
                    if (!env_lookup(e, pn->name, &probe)) {
                        /* case v：绑定量名变量 */
                        env_def(e, pn->name, v, 0);
                        return cs->nk > 1 ? ex(cs->kid[1], e) : C_NORMAL;
                    }
                }
                pat = ev(pn, e);
                if (g_thrown) return C_THROW;
                if (val_eq(v, pat)) return cs->nk > 1 ? ex(cs->kid[1], e) : C_NORMAL;
            } else if (!strcmp(cs->kind, "default")) {
                return cs->nk ? ex(cs->kid[0], e) : C_NORMAL;
            }
        }
        return C_NORMAL;
    }

    if (!strcmp(k, "with")) {
        Val *res, *bound_val;
        Node *body = n->nk ? n->kid[n->nk - 1] : 0;
        Node *vn = (n->nk >= 3) ? n->kid[1] : 0;
        int r;
        res = ev(n->kid[0], e);
        if (g_thrown) return C_THROW;
        bound_val = res;
        /* 进入协议：__enter__ 的返回值绑定到 as 变量 */
        if (res && res->t == V_INST) {
            Val *en = cls_find_method(res->cls, "__enter__");
            if (en) {
                Val *bf = v_new(V_FN);
                Val *rv;
                bf->fn = en->fn; bf->env = en->env; bf->self = res;
                rv = call_value(bf, 0, 0, n->line);
                if (g_thrown) return C_THROW;
                bound_val = rv;
            }
        }
        if (vn && vn->name) env_def(e, vn->name, bound_val, 0);
        r = body ? ex(body, e) : C_NORMAL;
        /* 退出协议：__exit__(type, msg, line) / exit() / close() */
        if (res && res->t == V_INST) {
            Val *exm = cls_find_method(res->cls, "__exit__");
            Val *cl = 0;
            if (!exm) { cl = cls_find_method(res->cls, "exit"); if (!cl) cl = cls_find_method(res->cls, "close"); }
            if (exm || cl) {
                int saved = g_thrown;
                char *sn = g_exc_name, *sm = g_exc_msg;
                int sl = g_exc_line;
                Val *bf = v_new(V_FN);
                Val *args[3];
                int na = 0;
                Val *rv;
                bf->fn = exm ? exm->fn : cl->fn;
                bf->env = exm ? exm->env : cl->env;
                bf->self = res;
                if (exm) {
                    args[0] = saved ? v_str(sn ? sn : "Error") : v_null();
                    args[1] = saved ? v_str(sm ? sm : "") : v_null();
                    args[2] = v_int(sl);
                    na = 3;
                }
                g_thrown = 0;
                rv = call_value(bf, args, na, n->line);
                if (saved) {
                    if (exm && truthy(rv) && !g_thrown) {
                        /* __exit__ 返回 true：异常被吞掉 */
                        r = C_NORMAL;
                    } else {
                        g_thrown = 1; g_exc_name = sn; g_exc_msg = sm; g_exc_line = sl;
                    }
                }
            }
        }
        return r;
    }

    if (!strcmp(k, "exception")) {
        /* 自定义异常类型：登记为类对象 */
        if (n->name) {
            Node fake;
            memset(&fake, 0, sizeof(fake));
            fake.kind = "class";
            fake.name = n->name;
            make_class(&fake, e);
        }
        return C_NORMAL;
    }

    if (!strcmp(k, "try")) {
        Node *body = n->nk > 0 ? n->kid[0] : 0;
        Node *fin = 0;
        int i, r;
        for (i = 1; i < n->nk; i++)
            if (!strcmp(n->kid[i]->kind, "finally")) fin = n->kid[i];
        r = ex(body, e);
        if (r == C_THROW) {
            /* 依次尝试每个 catch，类型不匹配则继续往外抛 */
            for (i = 1; i < n->nk; i++) {
                Node *cat = n->kid[i];
                Node *cv, *var = 0;
                const char *cn = 0;
                int hit = 1;
                Val *excobj;
                if (strcmp(cat->kind, "catch")) continue;
                cv = cat->nk > 0 ? cat->kid[cat->nk - 1] : 0;
                if (cat->nk >= 3) { cn = cat->kid[0]->name; var = cat->kid[1]; }
                else if (cat->nk == 2) { var = cat->kid[0]; }
                if (cn && g_exc_name && strcmp(cn, g_exc_name) != 0) hit = 0;
                if (!hit) continue;
                {
                    const char *en = g_exc_name ? g_exc_name : "RuntimeError";
                    const char *em = g_exc_msg ? g_exc_msg : "";
                    int el = g_exc_line;
                    excobj = v_dict();
                    dict_set(excobj, v_str("name"), v_str(en));
                    dict_set(excobj, v_str("message"), v_str(em));
                    dict_set(excobj, v_str("msg"), v_str(em));
                    dict_set(excobj, v_str("line"), v_int(el));
                    clear_exc();
                    if (var && var->name) env_def(e, var->name, excobj, 0);
                    r = ex(cv, e);
                }
                break;
            }
        }
        if (fin) {
            int fr = ex(fin->nk ? fin->kid[0] : 0, e);
            if (fr != C_NORMAL) return fr;
        }
        return r;
    }

    if (!strcmp(k, "import")) {
        return C_NORMAL;
    }

    if (!strcmp(k, "asm")) {
        throw_fmt("RuntimeError", n->line, "解释器不支持 asm 块");
        return C_THROW;
    }

    if (!strcmp(k, "decl")) {
        throw_fmt("RuntimeError", n->line, "解释器暂不支持 %s 声明", n->value ? n->value : "此");
        return C_THROW;
    }

    /* 表达式语句 */
    {
        Val *v = ev(n, e);
        if (g_thrown) return C_THROW;
        g_last_val = v;
    }
    return C_NORMAL;
}

static int ex_block(Node *n, Env *e)
{
    int i;
    if (!n) return C_NORMAL;
    for (i = 0; i < n->nk; i++) {
        int r = ex(n->kid[i], e);
        if (r != C_NORMAL) return r;
    }
    return C_NORMAL;
}

/* ================= 主程序 ================= */

static char *read_all(const char *path, int *out_len)
{
    FILE *f = fopen(path, "rb");
    long n;
    char *p;
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) { fclose(f); return 0; }
    p = (char *)xmalloc((size_t)n + 1);
    n = (long)fread(p, 1, (size_t)n, f);
    p[n] = 0;
    fclose(f);
    *out_len = (int)n;
    return p;
}

static const char *g_builtin_names[] = {
    "print", "exit", "input", "inputstr", "range", "len", "list", "expect",
    "type", "type_of", "to_num", "to_str", "str", "int", "args",
    "clamp", "lerp", "remap", "sign", "abs", "min", "max", "div",
    "distance", "angle", "randi", "randstr", "seed",
    "trim", "upper", "lower", "strpad", "strcut", "strjoin", "strsplit",
    "strfind", "strlines", "strreplace", "strcount", "strstart", "strend",
    "ord", "chr", "hash",
    "arrappend", "arrpop", "arrfind", "arrfill", "arrdup", "arrrev", "shuffle",
    "max_arr", "min_arr", "sum_arr", "arrinsert", "arrremove", "arrsort", "arrcount",
    "round", "floor", "ceil", "any", "all", "map", "filter", "zip", "enumerate",
    "now", "clock", "sleep", "wait",
    "open", "readln", "writeln", "filemv", "filecat", "fileread", "filewrite",
    "filelines", "filelist", "filemkdir", "fileexists", "filesize", "exedir", "system",
    "json_encode", "json_decode",
    "ffi_open", "ffi_call", "ffi_close",
    0
};

static void register_builtins(Env *e)
{
    int i;
    for (i = 0; g_builtin_names[i]; i++) {
        Val *v = v_new(V_BUILTIN);
        v->bi = g_builtin_names[i];
        env_def(e, g_builtin_names[i], v, 1);
    }
}

/* 文件头 important<<DAY<<english("English"): 不是语句，按空格覆盖以保持行号 */
static void strip_header(char *src, int len)
{
    int i;
    if (len < 12) return;
    if (memcmp(src, "important<<", 11) != 0) return;
    for (i = 0; i < len; i++) {
        if (src[i] == ':' || src[i] == '\n') {
            int j;
            for (j = 0; j <= i; j++)
                if (src[j] != '\n') src[j] = ' ';
            return;
        }
    }
}

static void dump_ast(Node *n, int d)
{
    int i;
    if (!n) return;
    for (i = 0; i < d; i++) fputs("  ", stdout);
    printf("%s", n->kind ? n->kind : "?");
    if (n->name) printf(" name=%s", n->name);
    if (n->value) printf(" value=%s", n->value);
    printf(" [%d:%d]\n", n->line, n->col);
    for (i = 0; i < n->nk; i++) dump_ast(n->kid[i], d + 1);
}

int main(int argc, char **argv)
{
    char *src;
    int slen = 0;
    Node *root;
    int r;

    if (argc >= 3 && !strcmp(argv[1], "--ast")) {
        char *f = argv[2];
        int flen = 0;
        char *fsrc = read_all(f, &flen);
        if (!fsrc) { fprintf(stderr, "impor: cannot open %s\n", f); return 5; }
        strip_header(fsrc, flen);
        g_src = fsrc; g_len = flen; g_pos = 0;
        lex_all();
        g_tp = 0;
        dump_ast(parse_program(), 0);
        return 0;
    }

    if (argc < 2) {
        fprintf(stderr,
                "Impor 解释器（原生）\n"
                "  用法: impor_eval <file.impor> [参数...]\n");
        return 2;
    }

    src = read_all(argv[1], &slen);
    if (!src) {
        fprintf(stderr, "impor: 无法打开 %s\n", argv[1]);
        return 5;
    }

    g_cur_file = argv[1];
    strip_header(src, slen);
    g_src = src;
    g_len = slen;
    g_pos = 0;

    lex_all();
    g_tp = 0;
    root = parse_program();

    {
        int i, nerr = 0;
        for (i = 0; i < g_ndiag; i++) {
            if (g_diags[i].sev <= 1) {
                fprintf(stderr, "%s:%d:%d: 语法错误: %s\n",
                        argv[1], g_diags[i].line, g_diags[i].col, g_diags[i].msg);
                nerr++;
            }
        }
        if (nerr) return 1;
    }

    g_global = env_new(0);
    register_builtins(g_global);

    dbg_push("<module>", 1);
    dbg_bind_env(g_global);
    r = ex_block(root, g_global);
    dbg_pop(0);

    if (g_thrown) {
        fprintf(stderr, "Traceback (most recent call last):\n");
        fprintf(stderr, "  File \"%s\", line %d\n", argv[1], g_exc_line);
        fprintf(stderr, "%s: %s\n", g_exc_name ? g_exc_name : "Error",
                g_exc_msg ? g_exc_msg : "");
        return 1;
    }

    return g_exit_code;
}
