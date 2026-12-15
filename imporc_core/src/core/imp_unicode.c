/* imp_unicode.c —— ImporC 核心 · Unicode 子系统实现
 *
 * 数据全部来自 src/ucd/ucd_tables.c（210360 条码位记录，Unicode 15.1.0），
 * 本文件只放算法，不放表。想更新 Unicode 版本，重跑 tools/gen_ucd.py 就行。
 */
#include "imp_unicode.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#if !defined(_WIN32)
#include <strings.h>
#endif

/* ============================================================
 * 0. 小工具
 * ============================================================ */

#define REC(i) (&imp_ucd_records[i])
#define REC_COUNT ((size_t)IMP_UCD_RECORDS)

#if defined(_WIN32)
#define imp_stricmp _stricmp
#else
#define imp_stricmp strcasecmp
#endif

/* 可增长码位缓冲 */
typedef struct {
    ImpRune *v;
    size_t   n;
    size_t   cap;
    int      oom;
} RuneBuf;

static void rb_init(RuneBuf *b) { b->v = NULL; b->n = 0; b->cap = 0; b->oom = 0; }

static void rb_free(RuneBuf *b) { free(b->v); rb_init(b); }

static int rb_push(RuneBuf *b, ImpRune r)
{
    if (b->oom) return 0;
    if (b->n == b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 32;
        ImpRune *nv = (ImpRune *)realloc(b->v, nc * sizeof(ImpRune));
        if (!nv) { b->oom = 1; return 0; }
        b->v = nv;
        b->cap = nc;
    }
    b->v[b->n++] = r;
    return 1;
}

static int is_surrogate_cp(ImpRune cp) { return cp >= 0xD800u && cp <= 0xDFFFu; }

/* ============================================================
 * 1. UTF-8
 * ============================================================ */

ImpRune imp_u8_decode(const char *s, size_t len, size_t *consumed)
{
    const unsigned char *p = (const unsigned char *)s;
    ImpRune cp;
    size_t need, i;

    if (len == 0 || !p) { if (consumed) *consumed = 0; return IMP_RUNE_ERROR; }

    if (p[0] < 0x80u) { if (consumed) *consumed = 1; return p[0]; }

    if ((p[0] & 0xE0u) == 0xC0u) { need = 1; cp = p[0] & 0x1Fu; }
    else if ((p[0] & 0xF0u) == 0xE0u) { need = 2; cp = p[0] & 0x0Fu; }
    else if ((p[0] & 0xF8u) == 0xF0u) { need = 3; cp = p[0] & 0x07u; }
    else { if (consumed) *consumed = 1; return IMP_RUNE_ERROR; }   /* 0x80 续字节或 0xF8+ */

    if (len < need + 1) { if (consumed) *consumed = 1; return IMP_RUNE_ERROR; }

    for (i = 1; i <= need; i++) {
        if ((p[i] & 0xC0u) != 0x80u) { if (consumed) *consumed = 1; return IMP_RUNE_ERROR; }
        cp = (cp << 6) | (p[i] & 0x3Fu);
    }

    /* 拒绝超长编码、代理码位、越界 —— 这三类都是“看起来合法”的非法输入 */
    if (need == 1 && cp < 0x80u) { if (consumed) *consumed = 1; return IMP_RUNE_ERROR; }
    if (need == 2 && cp < 0x800u) { if (consumed) *consumed = 1; return IMP_RUNE_ERROR; }
    if (need == 3 && cp < 0x10000u) { if (consumed) *consumed = 1; return IMP_RUNE_ERROR; }
    if (is_surrogate_cp(cp) || cp > 0x10FFFFu) { if (consumed) *consumed = 1; return IMP_RUNE_ERROR; }

    if (consumed) *consumed = need + 1;
    return cp;
}

size_t imp_u8_encode(ImpRune cp, char *out)
{
    if (!out || cp > 0x10FFFFu || is_surrogate_cp(cp)) return 0;
    if (cp < 0x80u) { out[0] = (char)cp; return 1; }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

size_t imp_u8_len(const char *s, size_t len)
{
    size_t i = 0, n = 0;
    while (i < len) {
        size_t used = 0;
        ImpRune cp = imp_u8_decode(s + i, len - i, &used);
        if (used == 0) used = 1;              /* 0 长度只可能是空串，兜底防死循环 */
        (void)cp;
        i += used;
        n++;
    }
    return n;
}

int imp_u8_valid(const char *s, size_t len)
{
    size_t i = 0;
    while (i < len) {
        size_t used = 0;
        if (imp_u8_decode(s + i, len - i, &used) == IMP_RUNE_ERROR) return 0;
        i += used;
    }
    return 1;
}

/* ============================================================
 * 2. 属性查表
 * ============================================================ */

const ImpUcdRec *imp_ucd_find(ImpRune cp)
{
    size_t lo = 0, hi = REC_COUNT;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t v = imp_ucd_records[mid].cp;
        if (v < cp) lo = mid + 1;
        else if (v > cp) hi = mid;
        else return &imp_ucd_records[mid];
    }
    return NULL;
}

unsigned imp_uc_category(ImpRune cp)
{
    const ImpUcdRec *r;
    if (imp_uc_is_private(cp)) return C_CO;
    if (is_surrogate_cp(cp)) return C_CS;
    r = imp_ucd_find(cp);
    return r ? r->cat : C_CN;
}

int imp_uc_is_private(ImpRune cp)
{
    return (cp >= 0xE000u && cp <= 0xF8FFu) || cp >= 0xF0000u;
}

int imp_uc_is_surrogate(ImpRune cp) { return is_surrogate_cp(cp); }

static const char *const CAT_SHORT[] = {
    "Cn", "Lu", "Ll", "Lt", "Lm", "Lo", "Mn", "Mc", "Me", "Nd", "Nl", "No",
    "Pc", "Pd", "Ps", "Pe", "Pi", "Pf", "Po", "Sm", "Sc", "Sk", "So", "Zs",
    "Zl", "Zp", "Cc", "Cf", "Cs", "Co"
};

static const char *const CAT_LONG[] = {
    "Unassigned", "Uppercase_Letter", "Lowercase_Letter", "Titlecase_Letter",
    "Modifier_Letter", "Other_Letter", "Nonspacing_Mark", "Spacing_Mark",
    "Enclosing_Mark", "Decimal_Number", "Letter_Number", "Other_Number",
    "Connector_Punctuation", "Dash_Punctuation", "Open_Punctuation",
    "Close_Punctuation", "Initial_Punctuation", "Final_Punctuation",
    "Other_Punctuation", "Math_Symbol", "Currency_Symbol", "Modifier_Symbol",
    "Other_Symbol", "Space_Separator", "Line_Separator", "Paragraph_Separator",
    "Control", "Format", "Surrogate", "Private_Use"
};

const char *imp_uc_category_name(unsigned cat)
{
    return cat < sizeof(CAT_SHORT) / sizeof(CAT_SHORT[0]) ? CAT_SHORT[cat] : "??";
}

const char *imp_uc_category_long(unsigned cat)
{
    return cat < sizeof(CAT_LONG) / sizeof(CAT_LONG[0]) ? CAT_LONG[cat] : "Unknown";
}

int imp_uc_ccc(ImpRune cp)
{
    const ImpUcdRec *r = imp_ucd_find(cp);
    return r ? (int)r->ccc : 0;
}

int imp_uc_bidi(ImpRune cp)
{
    const ImpUcdRec *r = imp_ucd_find(cp);
    return r ? (int)r->bidi : (int)B_L;   /* 未分配默认按 L 处理 */
}

int imp_uc_width(ImpRune cp)
{
    const ImpUcdRec *r = imp_ucd_find(cp);
    return r ? (int)r->width : (int)W_N;
}

int imp_uc_is_mirrored(ImpRune cp)
{
    const ImpUcdRec *r = imp_ucd_find(cp);
    return r ? ((r->flags & IMP_UC_F_MIRRORED) ? 1 : 0) : 0;
}

int imp_uc_digit(ImpRune cp)
{
    const ImpUcdRec *r = imp_ucd_find(cp);
    return r ? (int)r->digit : -1;
}

int imp_uc_numeric(ImpRune cp, double *out)
{
    size_t lo = 0, hi = sizeof(imp_ucd_numeric) / sizeof(imp_ucd_numeric[0]);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t v = imp_ucd_numeric[mid].cp;
        if (v < cp) lo = mid + 1;
        else if (v > cp) hi = mid;
        else { if (out) *out = (double)imp_ucd_numeric[mid].value; return 1; }
    }
    return 0;
}

/* ============================================================
 * 3. 类别谓词
 * ============================================================ */

#define CAT(cp) (imp_uc_category(cp))

int imp_uc_isalpha(ImpRune cp)
{
    unsigned c = CAT(cp);
    return c == C_LU || c == C_LL || c == C_LT || c == C_LM || c == C_LO;
}

int imp_uc_isdecimal(ImpRune cp) { return CAT(cp) == C_ND; }

int imp_uc_isdigit(ImpRune cp)
{
    unsigned c = CAT(cp);
    double v;
    if (c == C_ND) return 1;
    if (c == C_NO && imp_uc_numeric(cp, &v)) return v >= 0.0 && v == (double)(long long)v;
    return 0;
}

int imp_uc_isnumeric(ImpRune cp)
{
    unsigned c = CAT(cp);
    return c == C_ND || c == C_NL || c == C_NO;
}

int imp_uc_isspace(ImpRune cp)
{
    /* 对齐 CPython Py_UNICODE_ISSPACE：Zs/Zl/Zp + 制表换行 + 0x1C..0x1F + 0x85 */
    unsigned c = CAT(cp);
    if (c == C_ZS || c == C_ZL || c == C_ZP) return 1;
    if (cp >= 0x09u && cp <= 0x0Du) return 1;
    if (cp >= 0x1Cu && cp <= 0x1Fu) return 1;
    return cp == 0x85u;
}

int imp_uc_isupper(ImpRune cp)
{
    const ImpUcdRec *r = imp_ucd_find(cp);
    return CAT(cp) == C_LU || (r && r->lower != 0 && r->upper == 0);
}

int imp_uc_islower(ImpRune cp)
{
    const ImpUcdRec *r = imp_ucd_find(cp);
    return CAT(cp) == C_LL || (r && r->upper != 0 && r->lower == 0);
}

int imp_uc_istitle(ImpRune cp) { return CAT(cp) == C_LT; }

int imp_uc_isalnum(ImpRune cp) { return imp_uc_isalpha(cp) || imp_uc_isnumeric(cp); }

int imp_uc_isprintable(ImpRune cp)
{
    unsigned c = CAT(cp);
    if (cp == 0x20u) return 1;                  /* 空格是“可打印”的 */
    switch (c) {
    case C_CC: case C_CF: case C_CS: case C_CO: case C_CN:
    case C_ZL: case C_ZP:
        return 0;
    default:
        return 1;
    }
}

int imp_uc_is_ident_start(ImpRune cp)
{
    if (cp == '_') return 1;
    if (imp_uc_isalpha(cp)) return 1;
    return CAT(cp) == C_NL;                     /* 罗马数字 Ⅻ 之类 */
}

int imp_uc_is_ident_cont(ImpRune cp)
{
    unsigned c;
    if (imp_uc_is_ident_start(cp)) return 1;
    c = CAT(cp);
    return c == C_ND || c == C_MN || c == C_MC || c == C_PC || c == C_CF;
}

/* ============================================================
 * 4. 大小写
 * ============================================================ */

ImpRune imp_uc_toupper(ImpRune cp)
{
    const ImpUcdRec *r = imp_ucd_find(cp);
    return (r && r->upper) ? (ImpRune)r->upper : cp;
}

ImpRune imp_uc_tolower(ImpRune cp)
{
    const ImpUcdRec *r = imp_ucd_find(cp);
    return (r && r->lower) ? (ImpRune)r->lower : cp;
}

ImpRune imp_uc_totitle(ImpRune cp)
{
    const ImpUcdRec *r = imp_ucd_find(cp);
    if (!r) return cp;
    if (r->title) return (ImpRune)r->title;
    if (r->upper) return (ImpRune)r->upper;
    return cp;
}

size_t imp_uc_tofold(ImpRune cp, ImpRune out[3])
{
    size_t lo = 0, hi = sizeof(imp_ucd_fold) / sizeof(imp_ucd_fold[0]);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t v = imp_ucd_fold[mid].cp;
        if (v < cp) lo = mid + 1;
        else if (v > cp) hi = mid;
        else {
            const ImpFold *f = &imp_ucd_fold[mid];
            size_t n = 0;
            out[n++] = f->f0;
            if (f->f1) out[n++] = f->f1;
            if (f->f2) out[n++] = f->f2;
            return n;
        }
    }
    out[0] = imp_uc_tolower(cp);
    return 1;
}

/* ß → SS 这类“一变多”的大写映射，单码位函数表达不了，
   整串函数里补。表里只加真正会碰到的几个。 */
static int special_upper(ImpRune cp, ImpRune out[3])
{
    if (cp == 0x00DFu) { out[0] = 'S'; out[1] = 'S'; return 2; }   /* ß */
    if (cp == 0xFB00u) { out[0] = 'F'; out[1] = 'F'; return 2; }   /* ﬀ */
    if (cp == 0xFB01u) { out[0] = 'F'; out[1] = 'I'; return 2; }   /* ﬁ */
    if (cp == 0xFB02u) { out[0] = 'F'; out[1] = 'L'; return 2; }   /* ﬂ */
    if (cp == 0xFB03u) { out[0] = 'F'; out[1] = 'F'; out[2] = 'I'; return 3; }
    if (cp == 0xFB04u) { out[0] = 'F'; out[1] = 'F'; out[2] = 'L'; return 3; }
    return 0;
}

static char *map_string(const char *s, size_t len, int mode, size_t *out_len)
{
    size_t i = 0;
    RuneBuf out;
    char tmp[4];
    rb_init(&out);

    while (i < len) {
        size_t used = 0;
        ImpRune cp = imp_u8_decode(s + i, len - i, &used);
        if (used == 0) break;
        i += used;
        if (cp == IMP_RUNE_ERROR) { if (!rb_push(&out, 0xFFFDu)) break; continue; }

        if (mode == 2) {                        /* casefold */
            ImpRune f[3];
            size_t n = imp_uc_tofold(cp, f), k;
            for (k = 0; k < n; k++) if (!rb_push(&out, f[k])) break;
        } else if (mode == 0) {                 /* upper */
            ImpRune sp[3];
            int n = special_upper(cp, sp), k;
            if (n) { for (k = 0; k < n; k++) if (!rb_push(&out, sp[k])) break; }
            else if (!rb_push(&out, imp_uc_toupper(cp))) break;
        } else {                                /* lower */
            if (!rb_push(&out, imp_uc_tolower(cp))) break;
        }
    }

    if (out.oom) { rb_free(&out); return NULL; }

    {
        size_t bytes = 0, k, pos = 0;
        char *res;
        for (k = 0; k < out.n; k++) {
            imp_u8_encode(out.v[k], tmp);
            bytes += strlen(tmp);
        }
        res = (char *)malloc(bytes + 1);
        if (!res) { rb_free(&out); return NULL; }
        for (k = 0; k < out.n; k++) {
            size_t w = imp_u8_encode(out.v[k], tmp);
            memcpy(res + pos, tmp, w);
            pos += w;
        }
        res[pos] = '\0';
        if (out_len) *out_len = pos;
        rb_free(&out);
        return res;
    }
}

char *imp_u8_upper(const char *s, size_t len, size_t *out_len) { return map_string(s, len, 0, out_len); }
char *imp_u8_lower(const char *s, size_t len, size_t *out_len) { return map_string(s, len, 1, out_len); }
char *imp_u8_casefold(const char *s, size_t len, size_t *out_len) { return map_string(s, len, 2, out_len); }

/* ============================================================
 * 5. 显示宽度
 * ============================================================ */

int imp_uc_wcwidth(ImpRune cp)
{
    unsigned c;
    int w;
    if (cp == 0) return 0;
    c = CAT(cp);
    if (c == C_CC || c == C_CS || c == C_CN) return -1;
    if (c == C_MN || c == C_ME || c == C_CF) return 0;
    w = imp_uc_width(cp);
    if (w == W_W || w == W_F) return 2;
    return 1;
}

int imp_u8_display_width(const char *s, size_t len)
{
    size_t i = 0;
    int total = 0;
    while (i < len) {
        size_t used = 0;
        ImpRune cp = imp_u8_decode(s + i, len - i, &used);
        int w;
        if (used == 0) break;
        i += used;
        if (cp == IMP_RUNE_ERROR) { total += 1; continue; }
        w = imp_uc_wcwidth(cp);
        if (w > 0) total += w;
    }
    return total;
}

/* ============================================================
 * 6. 字符名
 * ============================================================ */

static const char *const HANGUL_L[] = {
    "G", "GG", "N", "D", "DD", "R", "M", "B", "BB", "S", "SS", "", "J", "JJ",
    "C", "K", "T", "P", "H"
};
static const char *const HANGUL_V[] = {
    "A", "AE", "YA", "YAE", "EO", "E", "YEO", "YE", "O", "WA", "WAE", "OE",
    "YO", "U", "WEO", "WE", "WI", "YU", "EU", "YI", "I"
};
static const char *const HANGUL_T[] = {
    "", "G", "GG", "GS", "N", "NJ", "NH", "D", "L", "LG", "LM", "LB", "LS",
    "LT", "LP", "LH", "M", "B", "BS", "S", "SS", "NG", "J", "C", "K", "T",
    "P", "H"
};

size_t imp_uc_name(ImpRune cp, char *buf, size_t cap)
{
    const ImpUcdRec *r;
    if (!buf || cap == 0) return 0;

    if (cp >= 0xAC00u && cp <= 0xD7A3u) {       /* 谚文音节，算法名 */
        unsigned s = cp - 0xAC00u;
        unsigned l = s / 588u, v = (s % 588u) / 28u, t = s % 28u;
        int n = snprintf(buf, cap, "HANGUL SYLLABLE %s%s%s",
                         HANGUL_L[l], HANGUL_V[v], HANGUL_T[t]);
        return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
    }
    if ((cp >= 0x3400u && cp <= 0x4DBFu) || (cp >= 0x4E00u && cp <= 0x9FFFu) ||
        (cp >= 0x20000u && cp <= 0x323AFu)) {   /* CJK 统一汉字 */
        int n = snprintf(buf, cap, "CJK UNIFIED IDEOGRAPH-%04X", (unsigned)cp);
        return (n > 0 && (size_t)n < cap) ? (size_t)n : 0;
    }

    r = imp_ucd_find(cp);
    if (r && r->name) {
        size_t n = strlen(r->name);
        if (n >= cap) n = cap - 1;
        memcpy(buf, r->name, n);
        buf[n] = '\0';
        return n;
    }
    return 0;
}

ImpRune imp_uc_lookup_name(const char *name)
{
    size_t i, n;
    if (!name) return IMP_RUNE_ERROR;
    while (*name == ' ') name++;

    /* U+XXXX 形式 */
    if ((name[0] == 'U' || name[0] == 'u') && name[1] == '+') {
        char *end = NULL;
        unsigned long v = strtoul(name + 2, &end, 16);
        if (end && *end == '\0' && v <= 0x10FFFFul) return (ImpRune)v;
        return IMP_RUNE_ERROR;
    }

    n = strlen(name);
    for (i = 0; i < REC_COUNT; i++) {
        const char *rn = imp_ucd_records[i].name;
        if (!rn) continue;
        if (strlen(rn) == n && imp_stricmp(rn, name) == 0)
            return imp_ucd_records[i].cp;
    }
    /* 算法名反查（只在 CJK/谚文区段里扫，避免全量） */
    for (i = 0xAC00u; i <= 0xD7A3u; i++) {
        char tmp[64];
        if (imp_uc_name((ImpRune)i, tmp, sizeof(tmp)) && imp_stricmp(tmp, name) == 0)
            return (ImpRune)i;
    }
    return IMP_RUNE_ERROR;
}

/* ============================================================
 * 7. 归一化
 * ============================================================ */

static void decompose_into(RuneBuf *out, ImpRune cp, int compat, int depth);

static int decomp_lookup(ImpRune cp, const ImpDecomp **rec)
{
    size_t lo = 0, hi = sizeof(imp_ucd_decomp) / sizeof(imp_ucd_decomp[0]);
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        uint32_t v = imp_ucd_decomp[mid].cp;
        if (v < cp) lo = mid + 1;
        else if (v > cp) hi = mid;
        else { *rec = &imp_ucd_decomp[mid]; return 1; }
    }
    return 0;
}

static void decompose_into(RuneBuf *out, ImpRune cp, int compat, int depth)
{
    const ImpDecomp *d = NULL;
    size_t k;

    if (depth > 16) { rb_push(out, cp); return; }

    /* 谚文：算法分解 */
    if (cp >= 0xAC00u && cp <= 0xD7A3u) {
        unsigned s = cp - 0xAC00u;
        unsigned l = 0x1100u + s / 588u;
        unsigned v = 0x1161u + (s % 588u) / 28u;
        unsigned t = s % 28u;
        rb_push(out, l);
        rb_push(out, v);
        if (t) rb_push(out, 0x11A7u + t);
        return;
    }

    if (decomp_lookup(cp, &d)) {
        int canonical = (d->kind == DK_CANON);
        if (canonical || compat) {
            for (k = 0; k < d->len; k++)
                decompose_into(out, imp_ucd_decomp_pool[d->off + k], compat, depth + 1);
            return;
        }
    }
    rb_push(out, cp);
}

size_t imp_uc_decompose(ImpRune cp, int compat, ImpRune *out, size_t cap)
{
    RuneBuf b;
    size_t n;
    rb_init(&b);
    decompose_into(&b, cp, compat, 0);
    if (b.oom) { rb_free(&b); return 0; }
    n = b.n < cap ? b.n : cap;
    memcpy(out, b.v, n * sizeof(ImpRune));
    rb_free(&b);
    return n;
}

/* UAX #15 规范排序：按 ccc 稳定排序（bubble，段都很短，够用且无额外内存） */
static void canonical_order(ImpRune *v, size_t n)
{
    size_t i;
    int swapped = 1;
    while (swapped) {
        swapped = 0;
        for (i = 1; i < n; i++) {
            int a = imp_uc_ccc(v[i - 1]);
            int b = imp_uc_ccc(v[i]);
            if (a > b && b != 0) {
                ImpRune t = v[i];
                v[i] = v[i - 1];
                v[i - 1] = t;
                swapped = 1;
            }
        }
    }
}

static int compose_pair(ImpRune a, ImpRune b, ImpRune *out)
{
    /* 谚文 LV / LVT */
    if (a >= 0x1100u && a <= 0x1112u && b >= 0x1161u && b <= 0x1175u) {
        *out = 0xAC00u + ((a - 0x1100u) * 21u + (b - 0x1161u)) * 28u;
        return 1;
    }
    if (a >= 0xAC00u && a <= 0xD7A3u && ((a - 0xAC00u) % 28u) == 0 &&
        b >= 0x11A8u && b <= 0x11C2u) {
        *out = a + (b - 0x11A7u);
        return 1;
    }
    {
        size_t lo = 0, hi = imp_ucd_comp_len;
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            const ImpComp *c = &imp_ucd_comp[mid];
            if (c->a < a || (c->a == a && c->b < b)) lo = mid + 1;
            else if (c->a > a || (c->a == a && c->b > b)) hi = mid;
            else { *out = c->c; return 1; }
        }
    }
    return 0;
}

char *imp_u8_normalize(const char *s, size_t len, int form, size_t *out_len)
{
    RuneBuf src, dst;
    size_t i = 0, k, pos = 0, bytes = 0;
    char tmp[4];
    char *res;
    int compat = (form == IMP_NFKD || form == IMP_NFKC);
    int compose = (form == IMP_NFC || form == IMP_NFKC);

    rb_init(&src);
    rb_init(&dst);

    while (i < len) {
        size_t used = 0;
        ImpRune cp = imp_u8_decode(s + i, len - i, &used);
        if (used == 0) break;
        i += used;
        if (cp == IMP_RUNE_ERROR) { if (!rb_push(&src, 0xFFFDu)) break; continue; }
        decompose_into(&src, cp, compat, 0);
    }
    if (src.oom) { rb_free(&src); rb_free(&dst); return NULL; }

    canonical_order(src.v, src.n);

    if (!compose) {
        dst = src;
        rb_init(&src);
    } else {
        long last_starter = -1;
        size_t j;
        for (j = 0; j < src.n; j++) {
            ImpRune ch = src.v[j];
            int cc = imp_uc_ccc(ch);
            if (last_starter >= 0) {
                int prev_cc = (dst.n > 0) ? imp_uc_ccc(dst.v[dst.n - 1]) : -1;
                int allow = ((long)dst.n == last_starter + 1) ||
                            (cc != 0 && prev_cc != -1 && prev_cc < cc);
                if (allow) {
                    ImpRune merged;
                    if (compose_pair(dst.v[last_starter], ch, &merged)) {
                        dst.v[last_starter] = merged;
                        continue;
                    }
                }
            }
            rb_push(&dst, ch);
            if (cc == 0) last_starter = (long)dst.n - 1;
        }
    }
    if (dst.oom) { rb_free(&src); rb_free(&dst); return NULL; }

    for (k = 0; k < dst.n; k++) {
        imp_u8_encode(dst.v[k], tmp);
        bytes += strlen(tmp);
    }
    res = (char *)malloc(bytes + 1);
    if (!res) { rb_free(&src); rb_free(&dst); return NULL; }
    for (k = 0; k < dst.n; k++) {
        size_t w = imp_u8_encode(dst.v[k], tmp);
        memcpy(res + pos, tmp, w);
        pos += w;
    }
    res[pos] = '\0';
    if (out_len) *out_len = pos;
    rb_free(&src);
    rb_free(&dst);
    return res;
}

/* ============================================================
 * 8. 自检
 * ============================================================ */

static int fail(char *msg, size_t cap, const char *what, unsigned long a, unsigned long b)
{
    if (msg && cap)
        snprintf(msg, cap, "%s: 0x%lX vs 0x%lX", what, a, b);
    return 1;
}

int imp_uc_selftest(char *msg, size_t cap)
{
    int bad = 0;
    size_t i, npool;

    /* 表有序且唯一 —— 二分查找的前提 */
    for (i = 1; i < REC_COUNT; i++) {
        if (imp_ucd_records[i].cp <= imp_ucd_records[i - 1].cp) {
            bad += fail(msg, cap, "记录表未升序", imp_ucd_records[i].cp,
                        imp_ucd_records[i - 1].cp);
            break;
        }
    }
    /* 类别码合法 */
    for (i = 0; i < REC_COUNT; i++) {
        if (imp_ucd_records[i].cat > C_CO) {
            bad += fail(msg, cap, "类别越界", imp_ucd_records[i].cp,
                        imp_ucd_records[i].cat);
            break;
        }
    }
    /* 分解池偏移在范围内 */
    npool = sizeof(imp_ucd_decomp_pool) / sizeof(imp_ucd_decomp_pool[0]);
    for (i = 0; i < sizeof(imp_ucd_decomp) / sizeof(imp_ucd_decomp[0]); i++) {
        if ((size_t)imp_ucd_decomp[i].off + imp_ucd_decomp[i].len > npool) {
            bad += fail(msg, cap, "分解池越界", imp_ucd_decomp[i].cp, 0);
            break;
        }
    }
    /* 组合表升序 */
    for (i = 1; i < imp_ucd_comp_len; i++) {
        const ImpComp *p = &imp_ucd_comp[i - 1], *q = &imp_ucd_comp[i];
        if (p->a > q->a || (p->a == q->a && p->b >= q->b)) {
            bad += fail(msg, cap, "组合表未升序", imp_ucd_comp[i].a, 0);
            break;
        }
    }

    /* 已知事实 */
    if (imp_uc_tolower('A') != 'a') bad += fail(msg, cap, "A→a", imp_uc_tolower('A'), 'a');
    if (imp_uc_toupper(0x00E9u) != 0x00C9u) bad += fail(msg, cap, "é→É", 0, 0);
    if (imp_uc_category('A') != C_LU) bad += fail(msg, cap, "'A' 类别", imp_uc_category('A'), C_LU);
    if (imp_uc_category('5') != C_ND) bad += fail(msg, cap, "'5' 类别", 0, 0);
    if (imp_uc_category(0x4E2Du) != C_LO) bad += fail(msg, cap, "'中' 类别", 0, 0);
    if (imp_uc_digit(0xFF15u) != 5) bad += fail(msg, cap, "全角５数字值", 0, 0);
    if (!imp_uc_isspace(0x3000u)) bad += fail(msg, cap, "全角空格", 0, 0);
    if (imp_uc_wcwidth(0x4E2Du) != 2) bad += fail(msg, cap, "'中' 宽度", 0, 0);
    if (imp_uc_wcwidth(0x0301u) != 0) bad += fail(msg, cap, "组合尖音符宽度", 0, 0);

    /* 归一化往返：é(U+00E9) ⇄ e + U+0301 */
    {
        size_t n1 = 0, n2 = 0;
        char *d = imp_u8_normalize("\xC3\xA9", 2, IMP_NFD, &n1);
        char *c;
        if (!d || n1 != 3 || memcmp(d, "e\xCC\x81", 3) != 0)
            bad += fail(msg, cap, "NFD(é)", d ? (unsigned long)n1 : 0, 3);
        c = d ? imp_u8_normalize(d, n1, IMP_NFC, &n2) : NULL;
        if (!c || n2 != 2 || memcmp(c, "\xC3\xA9", 2) != 0)
            bad += fail(msg, cap, "NFC(e+́)", c ? (unsigned long)n2 : 0, 2);
        free(d);
        free(c);
    }
    /* 谚文组合：가 = ᄀ + ᅡ */
    {
        size_t n1 = 0, n2 = 0;
        char *d = imp_u8_normalize("\xEA\xB0\x80", 3, IMP_NFD, &n1);
        char *c = d ? imp_u8_normalize(d, n1, IMP_NFC, &n2) : NULL;
        if (!d || n1 != 6) bad += fail(msg, cap, "NFD(가)", d ? (unsigned long)n1 : 0, 6);
        if (!c || n2 != 3 || memcmp(c, "\xEA\xB0\x80", 3) != 0)
            bad += fail(msg, cap, "NFC(ㄱㅏ)", 0, 0);
        free(d);
        free(c);
    }
    /* 名称 */
    {
        char nm[96];
        size_t n = imp_uc_name('A', nm, sizeof(nm));
        if (n == 0 || strcmp(nm, "LATIN CAPITAL LETTER A") != 0)
            bad += fail(msg, cap, "名称(A)", 0, 0);
        if (imp_uc_lookup_name("LATIN CAPITAL LETTER A") != 'A')
            bad += fail(msg, cap, "反查名称(A)", 0, 0);
        n = imp_uc_name(0x4E2Du, nm, sizeof(nm));
        if (n == 0 || strcmp(nm, "CJK UNIFIED IDEOGRAPH-4E2D") != 0)
            bad += fail(msg, cap, "算法名(中)", 0, 0);
    }

    return bad;
}