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
    0, 0, 0
};

static const char *g_op_names[OP_COUNT] = {
    "NOP", "HALT", "CONST", "INT", "NIL", "TRUE", "FALSE", "LOAD_LOCAL", "STORE_LOCAL", "LOAD_GLOBAL", "STORE_GLOBAL", "POP", "DUP", "SWAP", "ADD", "SUB", "MUL", "DIV", "MOD", "FLOORDIV", "POW", "NEG", "NOT", "BAND", "BOR", "BXOR", "BNOT", "SHL", "SHR", "EQ", "NE", "LT", "LE", "GT", "GE", "JUMP", "JUMP_IF_FALSE", "JUMP_IF_FALSE_KEEP", "JUMP_IF_TRUE_KEEP", "BUILD_LIST", "BUILD_DICT", "BUILD_CLASS", "BUILD_CLASS_EXT", "NEW", "GET_ATTR", "SET_ATTR", "CALL_METHOD", "CALL_SUPER", "BUILD_SET", "SUBSCR", "STORE_SUBSCR", "IN", "LEN", "CALL", "RET", "BUILD_FUNC",
    "LOAD_UPVAL", "STORE_UPVAL", "CLOSURE", "TRY", "END_TRY", "THROW", "INSTANCE_OF",
    "WITH_ENTER", "WITH_EXIT", "SLICE"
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