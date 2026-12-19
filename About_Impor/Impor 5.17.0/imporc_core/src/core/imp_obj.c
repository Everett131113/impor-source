/* imp_obj.c —— ImporC 核心 · 三种对象的实现与 GC 回调 */
#include "imp_obj.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imp_alloc.h"
#include "imp_hash.h"
#include "imp_unicode.h"

#define STR_HEADER ((size_t)offsetof(ImpStr, data))

/* ================= 字符串 ================= */

static void str_trace(ImpObj *o, void (*mark)(ImpV)) { (void)o; (void)mark; }

/* 码位表是额外申请的一块内存，对象死的时候要跟着放掉 */
static void str_release(ImpObj *o)
{
    ImpStr *p = (ImpStr *)imp_obj_payload(o);
    if (p->cps) imp_free(p->cps);
    p->cps = NULL;
}

ImpV imp_str_new(const char *s, size_t len)
{
    ImpStr *p = (ImpStr *)imp_obj_new(IMP_OT_STR, STR_HEADER + len + 1);
    size_t i;
    int ascii = 1;
    if (!p) return imp_v_nil();
    p->len = (uint32_t)len;
    p->hash = 0;
    p->cps = NULL;
    p->flags = 0;
    p->ncp = 0;
    if (len && s) memcpy(p->data, s, len);
    p->data[len] = '\0';
    /* 建的时候顺手扫一遍：ASCII 串占绝大多数，扫一次比每次用的时候都猜要快 */
    for (i = 0; i < len; i++) {
        if ((unsigned char)p->data[i] >= 0x80) { ascii = 0; break; }
    }
    if (ascii) {
        p->flags = IMP_STR_ASCII | IMP_STR_CPOK;
        p->ncp = (uint32_t)len;
    }
    return imp_v_ptr(p);
}

ImpV imp_str_new_cstr(const char *s)
{
    return imp_str_new(s, s ? strlen(s) : 0);
}

static ImpStr *as_str(ImpV v)
{
    ImpStr *p;
    if (!imp_v_is_ptr(v)) return NULL;
    p = (ImpStr *)imp_v_as_ptr(v);
    if (imp_obj_of(p)->type != IMP_OT_STR) return NULL;
    return p;
}

/* 惰性建码位表。返回 0 成功，非 ASCII 串才需要调用 */
static int str_build_cps(ImpStr *p)
{
    size_t len = p->len;
    size_t i = 0;
    uint32_t n = 0;
    uint32_t *tab;
    if (p->flags & IMP_STR_CPOK) return 0;
    tab = (uint32_t *)imp_alloc((len ? len : 1) * sizeof(uint32_t));
    if (!tab) return -1;
    while (i < len) {
        size_t used = 0;
        ImpRune cp = imp_u8_decode(p->data + i, len - i, &used);
        if (!used) { used = 1; cp = 0xFFFD; }   /* 非法字节按 U+FFFD 处理，不崩 */
        i += used;
        tab[n++] = cp;
    }
    p->cps = tab;
    p->ncp = n;
    p->flags |= IMP_STR_CPOK;
    return 0;
}

size_t imp_str_bytes(ImpV v)
{
    ImpStr *p = as_str(v);
    return p ? p->len : 0;
}

const char *imp_str_data(ImpV v)
{
    ImpStr *p = as_str(v);
    return p ? p->data : "";
}

uint32_t imp_str_hash(ImpV v)
{
    ImpStr *p = as_str(v);
    uint32_t h;
    if (!p) return 0;
    if (p->hash) return p->hash;
    /* FNV-1a 32 位的一半就够了；这里折成非零值，0 留给「未计算」 */
    h = (uint32_t)imp_hash_str(p->data, p->len);
    if (h == 0) h = 0x9E3779B9u;
    p->hash = h;
    return h;
}

int imp_str_equal(ImpV a, ImpV b)
{
    ImpStr *x = as_str(a), *y = as_str(b);
    if (a == b) return 1;
    if (!x || !y) return 0;
    if (x->len != y->len) return 0;
    if (imp_str_hash(a) != imp_str_hash(b)) return 0;
    return memcmp(x->data, y->data, x->len) == 0;
}

/* ---------------- 码位视图 ---------------- */

size_t imp_str_len_cp(ImpV v)
{
    ImpStr *p = as_str(v);
    if (!p) return 0;
    if (p->flags & IMP_STR_CPOK) return p->ncp;
    if (str_build_cps(p) != 0) return p->len;
    return p->ncp;
}

uint32_t imp_str_cp_at(ImpV v, size_t i)
{
    ImpStr *p = as_str(v);
    if (!p) return 0;
    if (p->flags & IMP_STR_ASCII) return i < p->len ? (uint32_t)(unsigned char)p->data[i] : 0;
    if (!(p->flags & IMP_STR_CPOK) && str_build_cps(p) != 0) return 0;
    return i < p->ncp ? p->cps[i] : 0;
}

const uint32_t *imp_str_cps(ImpV v, size_t *n)
{
    ImpStr *p = as_str(v);
    if (!p) { if (n) *n = 0; return NULL; }
    if (!(p->flags & IMP_STR_CPOK) && str_build_cps(p) != 0) { if (n) *n = 0; return NULL; }
    if (n) *n = p->ncp;
    return p->cps;    /* ASCII 串没有表，调用方要么用 cp_at，要么先看 flags */
}

size_t imp_str_byte_off(ImpV v, size_t cp_index)
{
    ImpStr *p = as_str(v);
    size_t i = 0, n = 0;
    if (!p) return 0;
    if (p->flags & IMP_STR_ASCII) return cp_index < p->len ? cp_index : p->len;
    while (i < p->len && n < cp_index) {
        size_t used = 0;
        imp_u8_decode(p->data + i, p->len - i, &used);
        i += used ? used : 1;
        n++;
    }
    return i;
}

ImpV imp_str_from_cps(const uint32_t *cps, size_t n)
{
    char *tmp;
    size_t need = 0, i, off = 0;
    ImpV out;
    if (!n) return imp_str_new("", 0);
    tmp = (char *)malloc(n * 4 + 1);
    if (!tmp) return imp_v_nil();
    for (i = 0; i < n; i++) need += imp_u8_encode(cps[i], tmp + need);
    out = imp_str_new(tmp, need);
    free(tmp);
    (void)off;
    return out;
}

/* 从码位下标切子串（负下标按 Python 语义） */
ImpV imp_str_slice_cp(ImpV v, long start, long end)
{
    ImpStr *p = as_str(v);
    long total;
    if (!p) return imp_v_nil();

    /* ASCII：码位下标就是字节下标，直接 memcpy，不碰解码器 */
    if (p->flags & IMP_STR_ASCII) {
        total = (long)p->len;
        if (start < 0) start += total;
        if (end < 0) end += total;
        if (start < 0) start = 0;
        if (end < 0) end = 0;
        if (end > total) end = total;
        if (end <= start) return imp_str_new("", 0);
        return imp_str_new(p->data + start, (size_t)(end - start));
    }

    total = (long)imp_str_len_cp(v);
    if (start < 0) start += total;
    if (end < 0) end += total;
    if (start < 0) start = 0;
    if (end < 0) end = 0;
    if (end > total) end = total;
    if (end <= start) return imp_str_new("", 0);
    /* 非 ASCII：拿已有码位表重新编码，比「再扫一遍字节找下标」快 */
    return imp_str_from_cps(p->cps + start, (size_t)(end - start));
}

/* ================= 列表 ================= */

static void list_trace(ImpObj *o, void (*mark)(ImpV))
{
    ImpListO *l = (ImpListO *)imp_obj_payload(o);
    size_t i;
    for (i = 0; i < l->len; i++) mark(l->items[i]);
}

static void list_release(ImpObj *o)
{
    ImpListO *l = (ImpListO *)imp_obj_payload(o);
    if (l->items) imp_free(l->items);
    l->items = NULL;
    l->len = l->cap = 0;
}

ImpV imp_list_obj_new(size_t cap)
{
    ImpListO *l = (ImpListO *)imp_obj_new(IMP_OT_LIST, sizeof(ImpListO));
    if (!l) {
        if (getenv("IMP_DBG_ALLOC")) {
            ImpAllocStats st;
            imp_alloc_stats(&st);
            fprintf(stderr, "[dbg] 列表对象头分配失败 cap=%zu 存活=%zu 峰值=%zu 块数=%zu 大对象=%zu\n",
                    cap, st.live_bytes, st.peak_live_bytes, st.live_blocks, st.large_allocs);
            fflush(stderr);
        }
        return imp_v_nil();
    }
    l->len = 0;
    l->cap = 0;
    l->items = NULL;
    if (cap) {
        l->items = (ImpV *)imp_alloc(cap * sizeof(ImpV));
        if (!l->items) {
            if (getenv("IMP_DBG_ALLOC")) {
                ImpAllocStats st;
                imp_alloc_stats(&st);
                fprintf(stderr, "[dbg] list items 分配失败 cap=%zu 需要=%zu 字节 存活=%zu 峰值=%zu 块数=%zu\n",
                        cap, cap * sizeof(ImpV), st.live_bytes, st.peak_live_bytes, st.live_blocks);
                fflush(stderr);
            }
            return imp_v_nil();
        }
        l->cap = cap;
    }
    return imp_v_ptr(l);
}

int imp_list_obj_reserve(ImpV list, size_t want)
{
    ImpListO *l;
    ImpV *ni;
    size_t cap;

    if (!imp_v_is_ptr(list)) return -1;
    l = (ImpListO *)imp_v_as_ptr(list);
    if (imp_obj_of(l)->type != IMP_OT_LIST) return -1;
    if (want <= l->cap) return 0;

    cap = l->cap ? l->cap : 4;
    while (cap < want) cap *= 2;
    ni = (ImpV *)imp_realloc(l->items, l->cap * sizeof(ImpV), cap * sizeof(ImpV));
    if (!ni) return -1;
    l->items = ni;
    l->cap = cap;
    return 0;
}

int imp_list_obj_push(ImpV list, ImpV v)
{
    ImpListO *l;
    if (!imp_v_is_ptr(list)) return -1;
    l = (ImpListO *)imp_v_as_ptr(list);
    if (imp_obj_of(l)->type != IMP_OT_LIST) return -1;
    if (l->len == l->cap) {
        /* 注意：realloc 可能移动 items，但对象头本身不动，所以 ImpV 仍然有效 */
        if (imp_list_obj_reserve(list, l->len + 1) != 0) return -1;
    }
    l->items[l->len++] = v;
    /* 写屏障：老列表里存进年轻对象，必须让 GC 知道，否则下一代回收会漏扫 */
    imp_gc_barrier_val(list, v);
    return 0;
}

ImpV imp_list_obj_get(ImpV list, size_t i)
{
    ImpListO *l;
    if (!imp_v_is_ptr(list)) return imp_v_undef();
    l = (ImpListO *)imp_v_as_ptr(list);
    if (imp_obj_of(l)->type != IMP_OT_LIST) return imp_v_undef();
    if (i >= l->len) return imp_v_undef();
    return l->items[i];
}

int imp_list_obj_set(ImpV list, size_t i, ImpV v)
{
    ImpListO *l;
    if (!imp_v_is_ptr(list)) return -1;
    l = (ImpListO *)imp_v_as_ptr(list);
    if (imp_obj_of(l)->type != IMP_OT_LIST) return -1;
    if (i >= l->len) return -1;
    l->items[i] = v;
    imp_gc_barrier_val(list, v);
    return 0;
}

size_t imp_list_obj_len(ImpV list)
{
    ImpListO *l;
    if (!imp_v_is_ptr(list)) return 0;
    l = (ImpListO *)imp_v_as_ptr(list);
    if (imp_obj_of(l)->type != IMP_OT_LIST) return 0;
    return l->len;
}

/* ================= 字典 ================= */

static void dict_trace(ImpObj *o, void (*mark)(ImpV))
{
    ImpDictO *d = (ImpDictO *)imp_obj_payload(o);
    size_t cur = 0;
    const char *k;
    size_t klen;
    int64_t val;
    while (imp_dict_iter(&d->d, &cur, &k, &klen, &val)) {
        mark((ImpV)(uint64_t)val);
    }
}

static void dict_release(ImpObj *o)
{
    ImpDictO *d = (ImpDictO *)imp_obj_payload(o);
    /* 结构体是 GC 对象的一部分，只能放内部两张表，绝不能 free 结构体自己 */
    imp_dict_release(&d->d);
}

ImpV imp_dict_obj_new(void)
{
    ImpDictO *d = (ImpDictO *)imp_obj_new(IMP_OT_DICT, sizeof(ImpDictO));
    if (!d) return imp_v_nil();
    /* 字典的 items/index 由 imp_dict 自己用 malloc 管理，
       对象本身只管字典什么时候死：被回收时 release 回调里一起放掉 */
    if (imp_dict_init(&d->d, 4) != 0) return imp_v_nil();
    return imp_v_ptr(d);
}

int imp_dict_obj_set(ImpV dict, const char *key, size_t klen, ImpV val)
{
    ImpDictO *d;
    if (!imp_v_is_ptr(dict)) return -1;
    d = (ImpDictO *)imp_v_as_ptr(dict);
    if (imp_obj_of(d)->type != IMP_OT_DICT) return -1;
    {
        int rc = imp_dict_set(&d->d, key, klen, (int64_t)(uint64_t)val);
        /* 覆盖老 key 时同样可能把年轻对象塞进老字典，必须一律报给 GC */
        imp_gc_barrier_val(dict, val);
        return rc;
    }
}

int imp_dict_obj_get(ImpV dict, const char *key, size_t klen, ImpV *out)
{
    ImpDictO *d;
    int64_t v = 0;
    if (!imp_v_is_ptr(dict)) return 0;
    d = (ImpDictO *)imp_v_as_ptr(dict);
    if (imp_obj_of(d)->type != IMP_OT_DICT) return 0;
    if (!imp_dict_get(&d->d, key, klen, &v)) return 0;
    if (out) *out = (ImpV)(uint64_t)v;
    return 1;
}

int imp_dict_obj_del(ImpV dict, const char *key, size_t klen)
{
    ImpDictO *d;
    if (!imp_v_is_ptr(dict)) return 0;
    d = (ImpDictO *)imp_v_as_ptr(dict);
    if (imp_obj_of(d)->type != IMP_OT_DICT) return 0;
    return imp_dict_del(&d->d, key, klen);
}

size_t imp_dict_obj_len(ImpV dict)
{
    ImpDictO *d;
    if (!imp_v_is_ptr(dict)) return 0;
    d = (ImpDictO *)imp_v_as_ptr(dict);
    if (imp_obj_of(d)->type != IMP_OT_DICT) return 0;
    return imp_dict_size(&d->d);
}

/* 按插入序遍历字典对象：给"字典相等"用。
 * 只暴露迭代，不暴露 ImpDictO —— 外面不需要知道 items/index 两层布局。 */
int imp_dict_obj_key_at(ImpV dict, size_t *cur,
                        const char **key, size_t *klen, ImpV *val)
{
    ImpDictO *d;
    int64_t v = 0;
    if (!imp_v_is_ptr(dict) || !cur) return 0;
    d = (ImpDictO *)imp_v_as_ptr(dict);
    if (imp_obj_of(d)->type != IMP_OT_DICT) return 0;
    if (!imp_dict_iter(&d->d, cur, key, klen, &v)) return 0;
    if (val) *val = (ImpV)(uint64_t)v;
    return 1;
}

/* ================= 类与实例 ================= */

static void class_trace(ImpObj *o, void (*mark)(ImpV))
{
    ImpClassO *c = (ImpClassO *)imp_obj_payload(o);
    mark(c->name);
    mark(c->members);
    mark(c->parent);
}

static void class_release(ImpObj *o)
{
    /* members 是独立的字典对象，GC 会自己 release 它。
     * 这里再 free 一次就是 double free，会把堆踩坏。 */
    (void)o;
}

static void inst_trace(ImpObj *o, void (*mark)(ImpV))
{
    ImpInstO *in = (ImpInstO *)imp_obj_payload(o);
    mark(in->cls);
    mark(in->fields);
}

static void inst_release(ImpObj *o)
{
    /* fields 同样由 GC 负责释放，绝不在这里二次 free */
    (void)o;
}

/* 建类。name 是字符串值，parent 是父类（nil 表示根）。 */
ImpV imp_class_obj_new(ImpV name, ImpV parent)
{
    ImpClassO *c = (ImpClassO *)imp_obj_new(IMP_OT_CLASS, sizeof(ImpClassO));
    ImpV members;
    if (!c) return imp_v_nil();
    members = imp_dict_obj_new();
    c->name = name;
    c->members = members;
    c->parent = parent;
    return imp_v_ptr(c);
}

/* 建实例。defaults 是类链上收集好的字段默认值表（可空），逐个拷进实例字段表。
 * 实例字段表和默认值表必须是两份：改实例不能污染类。 */
ImpV imp_inst_obj_new(ImpV cls, ImpV defaults)
{
    ImpInstO *in = (ImpInstO *)imp_obj_new(IMP_OT_INST, sizeof(ImpInstO));
    ImpV fields;
    if (!in) return imp_v_nil();
    fields = imp_dict_obj_new();
    in->cls = cls;
    in->fields = fields;
    if (imp_v_is_ptr(defaults) && imp_obj_type(defaults) == IMP_OT_DICT) {
        ImpDictO *d = (ImpDictO *)imp_v_as_ptr(defaults);
        size_t cur = 0, klen;
        const char *k;
        int64_t val;
        while (imp_dict_iter(&d->d, &cur, &k, &klen, &val))
            imp_dict_obj_set(fields, k, klen, (ImpV)(uint64_t)val);
    }
    return imp_v_ptr(in);
}

int imp_class_lookup(ImpV cls, const char *name, size_t len, ImpV *out)
{
    ImpV cur = cls;
    int guard = 0;
    while (imp_v_is_ptr(cur) && imp_obj_type(cur) == IMP_OT_CLASS && guard++ < 256) {
        ImpClassO *c = (ImpClassO *)imp_v_as_ptr(cur);
        if (imp_dict_obj_get(c->members, name, len, out)) return 1;
        cur = c->parent;
    }
    return 0;
}

int imp_class_set_member(ImpV cls, const char *name, size_t len, ImpV val)
{
    ImpClassO *c;
    if (!imp_v_is_ptr(cls) || imp_obj_type(cls) != IMP_OT_CLASS) return -1;
    c = (ImpClassO *)imp_v_as_ptr(cls);
    return imp_dict_obj_set(c->members, name, len, val);
}

/* ================= 通用 ================= */

uint32_t imp_v_hash(ImpV v)
{
    int t = imp_v_tag(v);
    if (t == -1 || t == (int)IMP_TAG_INT || t == (int)IMP_TAG_BIG) {
        if (imp_num_hooks.hash) return imp_num_hooks.hash(v);
        return (uint32_t)((v ^ (v >> 29)) & 0xFFFFFFFFu);
    }
    switch (t) {
    case (int)IMP_TAG_BOOL:  return (v & 1u) ? 1u : 0u;   /* True 与 1 同哈希 */
    case (int)IMP_TAG_NIL:
    case (int)IMP_TAG_UNDEF: return 0x9E3779B9u;
    case (int)IMP_TAG_PTR:
        if (imp_obj_type(v) == IMP_OT_STR) return imp_str_hash(v);
        return (uint32_t)((((uintptr_t)imp_v_as_ptr(v)) >> 4) * 2654435761u);
    default:                 return 0;
    }
}

int imp_v_equal(ImpV a, ImpV b)
{
    int ta, tb;
    if (a == b) return 1;
    ta = imp_v_tag(a);
    tb = imp_v_tag(b);

    /* 5.22：bool 是独立类型，不当整数看待。true == 1 必须是 False——
       这条以前写着 "bool 当整数看待：True == 1"，导致 == 说 False、
       count/index/in/字典键 说 True，VM 内部自相矛盾。 */

    if (imp_v_is_number(a) && imp_v_is_number(b)) return imp_v_num_eq(a, b);

    if (ta == (int)IMP_TAG_PTR && tb == (int)IMP_TAG_PTR) {
        int oa = imp_obj_type(a), ob = imp_obj_type(b);
        if (oa == IMP_OT_STR && ob == IMP_OT_STR) return imp_str_equal(a, b);
        return 0;                          /* 其余按身份，a==b 已在上面判过 */
    }
    return 0;
}

int imp_obj_type(ImpV v)
{
    if (imp_v_is_big(v)) return IMP_OT_INT;
    if (!imp_v_is_ptr(v)) return IMP_OT_NONE;
    return (int)imp_obj_of(imp_v_as_ptr(v))->type;
}

const char *imp_obj_type_name(ImpV v)
{
    switch (imp_obj_type(v)) {
    case IMP_OT_STR:  return "str";
    case IMP_OT_LIST: return "list";
    case IMP_OT_DICT: return "dict";
    case IMP_OT_INT:  return "int";
    case IMP_OT_SET:  return "set";
    case IMP_OT_FUNC: return "func";
    case IMP_OT_CLASS: return "class";
    case IMP_OT_INST: return "object";
    default:
        if (imp_v_is_double(v)) return "float";
        switch (imp_v_tag(v)) {
        case (int)IMP_TAG_INT:   return "int";
        case (int)IMP_TAG_BOOL:  return "bool";
        case (int)IMP_TAG_NIL:   return "nil";
        case (int)IMP_TAG_UNDEF: return "undefined";
        default:                 return "object";
        }
    }
}

size_t imp_obj_payload_size(ImpV v)
{
    if (imp_v_is_big(v) || imp_v_is_ptr(v)) return imp_obj_size(imp_obj_of(imp_v_as_ptr(v)));
    return 0;
}

void imp_obj_init(void)
{
    imp_gc_register_type(IMP_OT_STR, str_trace, str_release);
    imp_gc_register_type(IMP_OT_LIST, list_trace, list_release);
    imp_gc_register_type(IMP_OT_DICT, dict_trace, dict_release);
    imp_gc_register_type(IMP_OT_CLASS, class_trace, class_release);
    imp_gc_register_type(IMP_OT_INST, inst_trace, inst_release);
}