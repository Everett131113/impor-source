/* imp_buf.c —— ImporC 核心 · 字节缓冲与字符串构造实现 */
#include "imp_buf.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define IMP_BUF_MIN_CAP 32

void imp_buf_init(ImpBuf *b)
{
    if (!b) return;
    b->p = NULL;
    b->len = 0;
    b->cap = 0;
    b->oom = 0;
}

void imp_buf_free(ImpBuf *b)
{
    if (!b) return;
    free(b->p);
    imp_buf_init(b);
}

void imp_buf_clear(ImpBuf *b)
{
    if (!b) return;
    b->len = 0;
    b->oom = 0;
    if (b->p) b->p[0] = '\0';
}

int imp_buf_reserve(ImpBuf *b, size_t extra)
{
    size_t need, cap;
    char *np;

    if (!b || b->oom) return -1;
    need = b->len + extra + 1;                 /* +1 给结尾 NUL */
    if (need <= b->cap) return 0;

    cap = b->cap ? b->cap : IMP_BUF_MIN_CAP;
    while (cap < need) {
        if (cap > (size_t)-1 / 2) { b->oom = 1; return -1; }
        cap *= 2;
    }
    np = (char *)realloc(b->p, cap);
    if (!np) { b->oom = 1; return -1; }
    b->p = np;
    b->cap = cap;
    return 0;
}

int imp_buf_put(ImpBuf *b, const void *data, size_t n)
{
    if (!b || b->oom) return -1;
    if (n == 0) { imp_buf_cstr(b); return 0; }
    if (imp_buf_reserve(b, n) != 0) return -1;
    memcpy(b->p + b->len, data, n);
    b->len += n;
    b->p[b->len] = '\0';
    return 0;
}

int imp_buf_putc(ImpBuf *b, char c)
{
    if (!b || b->oom) return -1;
    if (imp_buf_reserve(b, 1) != 0) return -1;
    b->p[b->len++] = c;
    b->p[b->len] = '\0';
    return 0;
}

int imp_buf_puts(ImpBuf *b, const char *s)
{
    if (!s) return 0;
    return imp_buf_put(b, s, strlen(s));
}

int imp_buf_putrune(ImpBuf *b, ImpRune cp)
{
    char tmp[4];
    size_t n = imp_u8_encode(cp, tmp);
    if (n == 0) return -1;                     /* 非法码位：按 Python 的做法应报错 */
    return imp_buf_put(b, tmp, n);
}

int imp_buf_put_int(ImpBuf *b, long long v)
{
    char tmp[24];
    char *p = tmp + sizeof(tmp);
    unsigned long long u;
    int neg = v < 0;

    /* 取绝对值时避开 LLONG_MIN 溢出：先转无符号再取反 */
    u = neg ? (unsigned long long)(-(v + 1)) + 1ull : (unsigned long long)v;
    *--p = '\0';
    do {
        *--p = (char)('0' + (int)(u % 10ull));
        u /= 10ull;
    } while (u);
    if (neg) *--p = '-';
    return imp_buf_puts(b, p);
}

int imp_buf_printf(ImpBuf *b, const char *fmt, ...)
{
    va_list ap;
    const char *s;

    if (!b || !fmt || b->oom) return -1;
    va_start(ap, fmt);
    for (s = fmt; *s; s++) {
        if (*s != '%') {
            if (imp_buf_putc(b, *s) != 0) break;
            continue;
        }
        s++;
        switch (*s) {
        case '\0':
            if (imp_buf_putc(b, '%') != 0) { s--; }
            break;
        case '%':
            if (imp_buf_putc(b, '%') != 0) { va_end(ap); return -1; }
            break;
        case 'c':
            if (imp_buf_putc(b, (char)va_arg(ap, int)) != 0) { va_end(ap); return -1; }
            break;
        case 's': {
            const char *arg = va_arg(ap, const char *);
            if (imp_buf_puts(b, arg ? arg : "(null)") != 0) { va_end(ap); return -1; }
            break;
        }
        case 'd': case 'i':
            if (imp_buf_put_int(b, (long long)va_arg(ap, int)) != 0) { va_end(ap); return -1; }
            break;
        case 'l':
            if (s[1] == 'l' && s[2] == 'd') {
                s += 2;
                if (imp_buf_put_int(b, va_arg(ap, long long)) != 0) { va_end(ap); return -1; }
            } else if (s[1] == 'd') {
                s++;
                if (imp_buf_put_int(b, (long long)va_arg(ap, long)) != 0) { va_end(ap); return -1; }
            } else {
                if (imp_buf_putc(b, '%') != 0) { va_end(ap); return -1; }
            }
            break;
        case 'u': {
            unsigned u = va_arg(ap, unsigned);
            char tmp[16];
            int i = 15;
            tmp[i] = '\0';
            do { tmp[--i] = (char)('0' + (int)(u % 10u)); u /= 10u; } while (u);
            if (imp_buf_puts(b, tmp + i) != 0) { va_end(ap); return -1; }
            break;
        }
        case 'x': case 'X': {
            unsigned u = va_arg(ap, unsigned);
            const char *digits = (*s == 'x') ? "0123456789abcdef" : "0123456789ABCDEF";
            char tmp[16];
            int i = 15;
            tmp[i] = '\0';
            do { tmp[--i] = digits[u & 0xFu]; u >>= 4; } while (u);
            if (imp_buf_puts(b, tmp + i) != 0) { va_end(ap); return -1; }
            break;
        }
        case 'p': {
            size_t v = (size_t)va_arg(ap, void *);
            char tmp[24];
            int i = 23;
            tmp[i] = '\0';
            do { tmp[--i] = "0123456789abcdef"[v & 0xF]; v >>= 4; } while (v);
            if (imp_buf_puts(b, "0x") != 0) { va_end(ap); return -1; }
            if (imp_buf_puts(b, tmp + i) != 0) { va_end(ap); return -1; }
            break;
        }
        case 'f': {
            double d = va_arg(ap, double);
            char tmp[64];
            /* 只为调试输出，交给平台 snprintf 足够；正式格式化走 decimal 模块 */
            snprintf(tmp, sizeof(tmp), "%.6f", d);
            if (imp_buf_puts(b, tmp) != 0) { va_end(ap); return -1; }
            break;
        }
        default:
            if (imp_buf_putc(b, '%') != 0 || imp_buf_putc(b, *s) != 0) {
                va_end(ap);
                return -1;
            }
            break;
        }
    }
    va_end(ap);
    return b->oom ? -1 : 0;
}

const char *imp_buf_cstr(ImpBuf *b)
{
    if (!b) return "";
    if (!b->p) {
        static const char empty[1] = { 0 };
        if (imp_buf_reserve(b, 0) != 0) return empty;
        b->p[0] = '\0';
    }
    return b->p;
}

char *imp_buf_detach(ImpBuf *b)
{
    char *out;
    if (!b || b->oom) return NULL;
    imp_buf_cstr(b);
    out = b->p;
    if (!out) {
        out = (char *)malloc(1);
        if (out) out[0] = '\0';
        return out;
    }
    b->p = NULL;
    b->len = 0;
    b->cap = 0;
    return out;
}

/* ============================ 字符串查询 ============================ */

size_t imp_str_find(const char *hay, size_t hlen, const char *needle, size_t nlen)
{
    size_t i;
    if (!hay || !needle) return (size_t)-1;
    if (nlen == 0) return 0;
    if (nlen > hlen) return (size_t)-1;
    for (i = 0; i + nlen <= hlen; i++) {
        if (hay[i] == needle[0] && memcmp(hay + i, needle, nlen) == 0) return i;
    }
    return (size_t)-1;
}

int imp_str_startswith(const char *s, size_t len, const char *prefix)
{
    size_t n;
    if (!s || !prefix) return 0;
    n = strlen(prefix);
    return n <= len && memcmp(s, prefix, n) == 0;
}

int imp_str_endswith(const char *s, size_t len, const char *suffix)
{
    size_t n;
    if (!s || !suffix) return 0;
    n = strlen(suffix);
    return n <= len && memcmp(s + len - n, suffix, n) == 0;
}

/* 把「码位下标」换算成「字节偏移」。负下标按 Python 语义从尾部算。 */
static size_t cp_to_byte(const char *s, size_t len, long cp_index, long *cp_total)
{
    size_t i = 0;
    long n = 0;
    long total = 0;

    /* 先数总数（只有需要处理负下标时才真数，正下标走到位就行） */
    if (cp_index < 0) {
        i = 0;
        while (i < len) {
            size_t used = 0;
            imp_u8_decode(s + i, len - i, &used);
            i += used ? used : 1;
            total++;
        }
        if (cp_total) *cp_total = total;
        cp_index += total;
        if (cp_index < 0) cp_index = 0;
    } else if (cp_total) {
        *cp_total = -1;
    }

    i = 0;
    while (i < len && n < cp_index) {
        size_t used = 0;
        imp_u8_decode(s + i, len - i, &used);
        i += used ? used : 1;
        n++;
    }
    return i;
}

int imp_str_slice(ImpBuf *b, const char *s, size_t len, long start, long end)
{
    size_t bstart, bend;
    long total = 0;

    if (!b) return -1;
    imp_buf_clear(b);
    if (!s) return 0;

    if (start < 0 || end < 0) {
        size_t i = 0;
        while (i < len) {
            size_t used = 0;
            imp_u8_decode(s + i, len - i, &used);
            i += used ? used : 1;
            total++;
        }
        if (start < 0) start += total;
        if (end < 0) end += total;
    }
    if (start < 0) start = 0;
    if (end < 0) end = 0;
    if (end < start) end = start;

    bstart = cp_to_byte(s, len, start, NULL);
    bend = cp_to_byte(s, len, end, NULL);
    if (bend > len) bend = len;
    if (bstart > bend) bstart = bend;
    return imp_buf_put(b, s + bstart, bend - bstart);
}