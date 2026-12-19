/* imp_cjson.c —— C 实现的 JSON 解析与序列化
 *
 * 为什么放在 C 里：脚本层 json.impor 用字符切片逐字节拼，1 MB 文档要几百万次
 * 方法调用；这里一次线性扫描建出对象图，速度差两个数量级。
 *
 * 约束：
 *   - 整数走 imp_int_from_str：能塞进立即数就塞，装不下升成大整数对象；
 *     以前这里是"超过 int32 退成 double"，2^53 以上的整数会被静默改值；
 *   - 容器全部由 GC 管理，函数中途不主动跑 GC（VM 一直开着 defer）；
 *   - 出错返回 nil，不抛异常 —— 调用方自己判空。
 */
#include "imp_obj.h"
#include "imp_int.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

/* 最近一次解析是否失败（0 = 成功）。定义在文件末尾 imp_cjson_parse 之后。 */
static int g_cjson_err = 0;

/* ---------------- 字符串缓冲 ---------------- */

typedef struct {
    char  *p;
    size_t n;
    size_t cap;
} SB;

static int sb_init(SB *b)
{
    b->cap = 128;
    b->n = 0;
    b->p = (char *)malloc(b->cap);
    return b->p != NULL;
}

static void sb_free(SB *b)
{
    free(b->p);
    b->p = NULL;
    b->n = 0;
    b->cap = 0;
}

static int sb_room(SB *b, size_t need)
{
    size_t cap;
    char *np;
    if (b->n + need <= b->cap) return 1;
    cap = b->cap;
    while (cap < b->n + need) cap *= 2;
    np = (char *)realloc(b->p, cap);
    if (!np) return 0;
    b->p = np;
    b->cap = cap;
    return 1;
}

static int sb_ch(SB *b, char c)
{
    if (!sb_room(b, 1)) return 0;
    b->p[b->n++] = c;
    return 1;
}

static int sb_mem(SB *b, const char *s, size_t n)
{
    if (!sb_room(b, n)) return 0;
    memcpy(b->p + b->n, s, n);
    b->n += n;
    return 1;
}

static int sb_cstr(SB *b, const char *s) { return sb_mem(b, s, strlen(s)); }

/* ---------------- UTF-8 ---------------- */

static int u8_put(SB *b, uint32_t cp)
{
    if (cp < 0x80) return sb_ch(b, (char)cp);
    if (cp < 0x800) {
        if (!sb_room(b, 2)) return 0;
        b->p[b->n++] = (char)(0xC0 | (cp >> 6));
        b->p[b->n++] = (char)(0x80 | (cp & 0x3F));
        return 1;
    }
    if (cp < 0x10000) {
        if (!sb_room(b, 3)) return 0;
        b->p[b->n++] = (char)(0xE0 | (cp >> 12));
        b->p[b->n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        b->p[b->n++] = (char)(0x80 | (cp & 0x3F));
        return 1;
    }
    if (!sb_room(b, 4)) return 0;
    b->p[b->n++] = (char)(0xF0 | (cp >> 18));
    b->p[b->n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
    b->p[b->n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
    b->p[b->n++] = (char)(0x80 | (cp & 0x3F));
    return 1;
}

/* ---------------- 解析器 ---------------- */

typedef struct {
    const char *s;
    size_t      n;
    size_t      i;
    int         err;
    int         depth;
} JP;

static void j_ws(JP *p)
{
    while (p->i < p->n) {
        char c = p->s[p->i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') p->i++;
        else break;
    }
}

static int j_hex4(JP *p, uint32_t *out)
{
    uint32_t v = 0;
    int k;
    if (p->i + 4 > p->n) return 0;
    for (k = 0; k < 4; k++) {
        char c = p->s[p->i + k];
        uint32_t d;
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
        else return 0;
        v = v * 16 + d;
    }
    p->i += 4;
    *out = v;
    return 1;
}

/* 读一个 JSON 字符串（p->i 指向引号），结果入 out */
static int j_string(JP *p, SB *out)
{
    if (p->i >= p->n || p->s[p->i] != '"') return 0;
    p->i++;
    while (p->i < p->n) {
        unsigned char c = (unsigned char)p->s[p->i++];
        if (c == '"') return 1;
        if (c != '\\') { if (!sb_ch(out, (char)c)) return 0; continue; }
        if (p->i >= p->n) return 0;
        c = (unsigned char)p->s[p->i++];
        switch (c) {
        case '"':  if (!sb_ch(out, '"'))  return 0; break;
        case '\\': if (!sb_ch(out, '\\')) return 0; break;
        case '/':  if (!sb_ch(out, '/'))  return 0; break;
        case 'b':  if (!sb_ch(out, '\b')) return 0; break;
        case 'f':  if (!sb_ch(out, '\f')) return 0; break;
        case 'n':  if (!sb_ch(out, '\n')) return 0; break;
        case 'r':  if (!sb_ch(out, '\r')) return 0; break;
        case 't':  if (!sb_ch(out, '\t')) return 0; break;
        case 'u': {
            uint32_t cp, lo;
            if (!j_hex4(p, &cp)) return 0;
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                /* 代理对：后面必须跟一个低代理 */
                if (p->i + 1 < p->n && p->s[p->i] == '\\' && p->s[p->i + 1] == 'u') {
                    size_t save = p->i;
                    p->i += 2;
                    if (j_hex4(p, &lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else {
                        p->i = save;
                        cp = 0xFFFD;
                    }
                } else {
                    cp = 0xFFFD;
                }
            }
            if (!u8_put(out, cp)) return 0;
            break;
        }
        default:
            return 0;
        }
    }
    return 0;
}

static ImpV j_value(JP *p);

static ImpV j_array(JP *p)
{
    ImpV lst = imp_list_obj_new(4);
    p->i++;   /* [ */
    j_ws(p);
    if (p->i < p->n && p->s[p->i] == ']') { p->i++; return lst; }
    for (;;) {
        ImpV v = j_value(p);
        if (p->err) return imp_v_nil();
        imp_list_obj_push(lst, v);
        j_ws(p);
        if (p->i < p->n && p->s[p->i] == ',') { p->i++; j_ws(p); continue; }
        if (p->i < p->n && p->s[p->i] == ']') { p->i++; return lst; }
        p->err = 1;
        return imp_v_nil();
    }
}

static ImpV j_object(JP *p)
{
    ImpV d = imp_dict_obj_new();
    p->i++;   /* { */
    j_ws(p);
    if (p->i < p->n && p->s[p->i] == '}') { p->i++; return d; }
    for (;;) {
        SB key;
        ImpV v;
        if (!sb_init(&key)) { p->err = 1; return imp_v_nil(); }
        if (!j_string(p, &key)) { sb_free(&key); p->err = 1; return imp_v_nil(); }
        j_ws(p);
        if (p->i >= p->n || p->s[p->i] != ':') { sb_free(&key); p->err = 1; return imp_v_nil(); }
        p->i++;
        j_ws(p);
        v = j_value(p);
        if (p->err) { sb_free(&key); return imp_v_nil(); }
        imp_dict_obj_set(d, key.p ? key.p : "", key.n, v);
        sb_free(&key);
        j_ws(p);
        if (p->i < p->n && p->s[p->i] == ',') { p->i++; j_ws(p); continue; }
        if (p->i < p->n && p->s[p->i] == '}') { p->i++; return d; }
        p->err = 1;
        return imp_v_nil();
    }
}

static int j_digit(char c) { return c >= '0' && c <= '9'; }

/* JSON 数字文法（RFC 8259）： -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?
 *
 * 老实现把 [0-9-+.eE] 一路扫进 buf 就交给 strtod，于是 "1-2"、"01"、"-"、"1e"
 * 都能捞出一个"看着成功"的值：strtod 只认前缀，剩下的字符被丢掉且不报错。
 * 这里先按文法走一遍，走不通就是解析失败，不再让 strtod 替我们猜。
 *
 * 整数也不经过 double。以前是"超过 int32 就退成 double"，实测
 * json_parse("9007199254740993") 给出 9007199254740992.0，最后一位没了；
 * 现在直接 imp_int_from_str，任意精度，2^53 以上也一位不差。 */
static ImpV j_number(JP *p)
{
    size_t start = p->i;
    size_t i = p->i;
    int is_int = 1;
    size_t len;
    char *tmp;
    ImpV out;

    if (i < p->n && p->s[i] == '-') i++;
    if (i >= p->n) { p->err = 1; return imp_v_nil(); }
    if (p->s[i] == '0') {
        i++;
        if (i < p->n && j_digit(p->s[i])) { p->err = 1; return imp_v_nil(); }  /* 01 不是 JSON */
    } else if (j_digit(p->s[i])) {
        while (i < p->n && j_digit(p->s[i])) i++;
    } else {
        p->err = 1; return imp_v_nil();
    }
    if (i < p->n && p->s[i] == '.') {
        is_int = 0;
        i++;
        if (i >= p->n || !j_digit(p->s[i])) { p->err = 1; return imp_v_nil(); }
        while (i < p->n && j_digit(p->s[i])) i++;
    }
    if (i < p->n && (p->s[i] == 'e' || p->s[i] == 'E')) {
        is_int = 0;
        i++;
        if (i < p->n && (p->s[i] == '+' || p->s[i] == '-')) i++;
        if (i >= p->n || !j_digit(p->s[i])) { p->err = 1; return imp_v_nil(); }
        while (i < p->n && j_digit(p->s[i])) i++;
    }
    len = i - start;
    p->i = i;

    if (is_int) {
        out = imp_int_from_str(p->s + start, len, 10);
        if (imp_v_is_nil(out)) { p->err = 1; return imp_v_nil(); }
        return out;
    }

    tmp = (char *)malloc(len + 1);
    if (!tmp) { p->err = 1; return imp_v_nil(); }
    memcpy(tmp, p->s + start, len);
    tmp[len] = 0;
    out = imp_v_double(strtod(tmp, NULL));
    free(tmp);
    return out;
}

static ImpV j_value(JP *p)
{
    j_ws(p);
    if (p->i >= p->n || p->depth > 200) { p->err = 1; return imp_v_nil(); }
    switch (p->s[p->i]) {
    case '{': {
        ImpV v;
        p->depth++;
        v = j_object(p);
        p->depth--;
        return v;
    }
    case '[': {
        ImpV v;
        p->depth++;
        v = j_array(p);
        p->depth--;
        return v;
    }
    case '"': {
        SB b;
        ImpV v;
        if (!sb_init(&b)) { p->err = 1; return imp_v_nil(); }
        if (!j_string(p, &b)) { sb_free(&b); p->err = 1; return imp_v_nil(); }
        v = imp_str_new(b.p, b.n);
        sb_free(&b);
        return v;
    }
    case 't':
        if (p->i + 4 <= p->n && memcmp(p->s + p->i, "true", 4) == 0) {
            p->i += 4;
            return imp_v_bool(1);
        }
        p->err = 1;
        return imp_v_nil();
    case 'f':
        if (p->i + 5 <= p->n && memcmp(p->s + p->i, "false", 5) == 0) {
            p->i += 5;
            return imp_v_bool(0);
        }
        p->err = 1;
        return imp_v_nil();
    case 'n':
        if (p->i + 4 <= p->n && memcmp(p->s + p->i, "null", 4) == 0) {
            p->i += 4;
            return imp_v_nil();
        }
        p->err = 1;
        return imp_v_nil();
    default:
        return j_number(p);
    }
}

ImpV imp_cjson_parse(const char *s, size_t n)
{
    JP p;
    ImpV v;
    int dsave;
    if (!s) return imp_v_nil();
    p.s = s;
    p.n = n;
    p.i = 0;
    p.err = 0;
    p.depth = 0;
    dsave = imp_gc_defer_save();
    v = j_value(&p);
    imp_gc_defer_restore(dsave);
    if (!p.err) {
        /* 整份文档必须合法：尾随空白允许，别的一律算失败。
         * 以前不查这一段，"{\"a\":1} x" 和 "1 2" 都能解析成功，返回前半截，
         * 剩下的字符静默丢掉 —— 数据被截断的地方不会有人发现。 */
        j_ws(&p);
        if (p.i < p.n) p.err = 1;
    }
    g_cjson_err = p.err;   /* 合法 JSON "null" 也返回 nil，只能靠这个标志区分 */
    if (p.err) return imp_v_nil();
    return v;
}

/* 上一次 imp_cjson_parse 是否失败。
 * 存在的理由：解析失败与合法 "null" 都返回 nil，调用方无法区分 —— VM 的
 * json_decode 因此对坏输入静默给 nil，而 Python 后端的 json.loads 直接抛错，
 * 同一行代码在两端一个崩一个静默。 */
int imp_cjson_last_error(void)
{
    return g_cjson_err;
}

/* ---------------- 序列化 ---------------- */

static void dump_str(SB *b, const char *s, size_t n)
{
    size_t i;
    sb_ch(b, '"');
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case '"':  sb_cstr(b, "\\\""); break;
        case '\\': sb_cstr(b, "\\\\"); break;
        case '\n': sb_cstr(b, "\\n"); break;
        case '\r': sb_cstr(b, "\\r"); break;
        case '\t': sb_cstr(b, "\\t"); break;
        case '\b': sb_cstr(b, "\\b"); break;
        case '\f': sb_cstr(b, "\\f"); break;
        default:
            if (c < 0x20) {
                char tmp[8];
                snprintf(tmp, sizeof(tmp), "\\u%04x", (unsigned)c);
                sb_cstr(b, tmp);
            } else {
                sb_ch(b, (char)c);
            }
        }
    }
    sb_ch(b, '"');
}

static int dump_val(SB *b, ImpV v, int depth);

static int dump_dict(SB *b, ImpV v, int depth)
{
    ImpObj *o = imp_obj_of(imp_v_as_ptr(v));
    ImpDictO *d = (ImpDictO *)imp_obj_payload(o);
    size_t cur = 0;
    int first = 1;
    const char *k;
    size_t klen;
    int64_t raw;
    sb_ch(b, '{');
    while (imp_dict_iter(&d->d, &cur, &k, &klen, &raw)) {
        if (!first) sb_ch(b, ',');
        first = 0;
        dump_str(b, k, klen);
        sb_ch(b, ':');
        if (!dump_val(b, (ImpV)raw, depth + 1)) return 0;
    }
    sb_ch(b, '}');
    return 1;
}

static int dump_list(SB *b, ImpV v, int depth)
{
    ImpListO *l = (ImpListO *)imp_obj_payload(imp_obj_of(imp_v_as_ptr(v)));
    size_t i;
    sb_ch(b, '[');
    for (i = 0; i < l->len; i++) {
        if (i) sb_ch(b, ',');
        if (!dump_val(b, l->items[i], depth + 1)) return 0;
    }
    sb_ch(b, ']');
    return 1;
}

static int dump_val(SB *b, ImpV v, int depth)
{
    if (depth > 200) return 0;
    if (imp_v_is_exact_int(v)) {
        /* 整数直接写，不走 double：2^53 以上的值在 double 里低位已经丢了 */
        char tmp[48];
        size_t n = imp_int_to_str(v, tmp, sizeof(tmp));
        if (n > 0 && n < sizeof(tmp)) return sb_mem(b, tmp, n);
        {
            char *s = imp_int_strdup(v);
            int okw;
            if (!s) return 0;
            okw = sb_cstr(b, s);
            free(s);
            return okw;
        }
    }
    if (imp_v_is_number(v)) {
        double d = imp_v_as_double(v);
        /* 最短往返：先用 15 位试，strtod 能还原就收工 —— 17 位会把 5.17
         * 打成 5.1699999999999999，JSON 里没人想看到这个 */
        char tmp[40];
        int prec;
        for (prec = 15; prec < 17; prec++) {
            snprintf(tmp, sizeof(tmp), "%.*g", prec, d);
            if (strtod(tmp, NULL) == d) break;
        }
        if (prec == 17) snprintf(tmp, sizeof(tmp), "%.17g", d);
        return sb_cstr(b, tmp);
    }
    if (imp_v_is_ptr(v)) {
        int t = imp_obj_type(v);
        /* dump_str 返回 void：以前这里写成 `dump_str(...) ? 1 : 0`，
           tcc 不查，静默把「序列化一个字符串」判成失败（返回 0）；clang 直接报错
           "used type 'void' where arithmetic or pointer type is required"（64 位构建时暴露）。 */
        if (t == IMP_OT_STR) { dump_str(b, imp_str_data(v), imp_str_bytes(v)); return b->p != NULL; }
        if (t == IMP_OT_DICT) return dump_dict(b, v, depth);
        if (t == IMP_OT_LIST) return dump_list(b, v, depth);
        return sb_cstr(b, "null");
    }
    if (v == imp_v_bool(1)) return sb_cstr(b, "true");
    if (v == imp_v_bool(0)) return sb_cstr(b, "false");
    return sb_cstr(b, "null");
}

ImpV imp_cjson_dump(ImpV v)
{
    SB b;
    ImpV out;
    int dsave;
    if (!sb_init(&b)) return imp_v_nil();
    dsave = imp_gc_defer_save();
    if (!dump_val(&b, v, 0)) {
        imp_gc_defer_restore(dsave);
        sb_free(&b);
        return imp_v_nil();
    }
    out = imp_str_new(b.p, b.n);
    imp_gc_defer_restore(dsave);
    sb_free(&b);
    return out;
}