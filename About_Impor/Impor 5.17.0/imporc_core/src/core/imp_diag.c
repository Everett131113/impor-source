/* imp_diag.c —— 结构化诊断的实现（声明见 imp_diag.h） */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imp_diag.h"
#include "imp_parse.h"

void imp_diag_set_clear(ImpDiagSet *s)
{
    if (!s) return;
    memset(s, 0, sizeof(*s));
}

int imp_diag_set_has(const ImpDiagSet *s, int line, const char *code)
{
    int i;
    if (!s) return 0;
    for (i = 0; i < s->n; i++) {
        if (s->it[i].line == line && strcmp(s->it[i].code, code ? code : "") == 0) return 1;
    }
    return 0;
}

const char *imp_diag_render(const ImpDiag *d, char *buf, size_t cap)
{
    const char *why, *fix, *doc;

    if (!buf || cap == 0) return "";
    if (!d) { buf[0] = 0; return buf; }

    /* 空字段不留一个空的「为什么：」——那种行只会让模型以为是它读错了 */
    why = (d->why[0]) ? d->why : "这一行在语法上不成立，编译器无法继续为它生成代码。";
    fix = (d->fix[0]) ? d->fix : "按上面的位置改这一行的写法；同类错误的改法可以查该错误码的文档条目。";
    doc = (d->doc[0]) ? d->doc : "";

    if (d->col > 0) {
        snprintf(buf, cap, "第%d行第%d列: %s: %s [%s]\n  为什么： %s\n  修复： %s%s%s",
                 d->line, d->col, d->exc[0] ? d->exc : "Error", d->what,
                 d->code[0] ? d->code : "E2099", why, fix,
                 doc[0] ? "\n  文档： " : "", doc[0] ? doc : "");
    } else {
        snprintf(buf, cap, "第%d行: %s: %s [%s]\n  为什么： %s\n  修复： %s%s%s",
                 d->line, d->exc[0] ? d->exc : "Error", d->what,
                 d->code[0] ? d->code : "E2099", why, fix,
                 doc[0] ? "\n  文档： " : "", doc[0] ? doc : "");
    }
    return buf;
}

const char *imp_diag_render_line(const ImpDiag *d, char *buf, size_t cap)
{
    if (!buf || cap == 0) return "";
    if (!d) { buf[0] = 0; return buf; }
    if (d->col > 0) {
        snprintf(buf, cap, "第%d行第%d列: %s: %s [%s]",
                 d->line, d->col, d->exc[0] ? d->exc : "Error",
                 d->what, d->code[0] ? d->code : "E2099");
    } else {
        snprintf(buf, cap, "第%d行: %s: %s [%s]",
                 d->line, d->exc[0] ? d->exc : "Error",
                 d->what, d->code[0] ? d->code : "E2099");
    }
    return buf;
}

/* ---------------- JSON ---------------- */

/* 输出汇：既能写文件，也能写内存。这样「CLI 打出来的 JSON」和「嵌入 API
 * 拿到的 JSON」是同一段代码生成的，不可能一处改了另一处没改。
 * 写法遵循 snprintf：cap 不够只截断、不越界，need 永远是完整长度。 */
typedef struct {
    char  *p;
    size_t len, cap, need;
} Sink;

static void sk_raw(Sink *k, const char *d, size_t n)
{
    if (k->p && k->len + n < k->cap) {
        memcpy(k->p + k->len, d, n);
        k->len += n;
        k->p[k->len] = 0;
    }
    k->need += n;
}

static void sk_puts(Sink *k, const char *s)
{
    sk_raw(k, s, strlen(s ? s : ""));
}

static void sk_fmt(Sink *k, const char *fmt, ...)
{
    char tmp[256];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof(tmp)) sk_raw(k, tmp, (size_t)n);
    else k->need += (size_t)n;      /* 数字字段不会这么长，保险起见只记长度 */
}

static void sk_json_str(Sink *k, const char *s)
{
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    char esc[8];
    sk_raw(k, "\"", 1);
    for (; *p; p++) {
        switch (*p) {
        case '"':  sk_raw(k, "\\\"", 2); break;
        case '\\': sk_raw(k, "\\\\", 2); break;
        case '\n': sk_raw(k, "\\n", 2); break;
        case '\r': sk_raw(k, "\\r", 2); break;
        case '\t': sk_raw(k, "\\t", 2); break;
        case '\b': sk_raw(k, "\\b", 2); break;
        case '\f': sk_raw(k, "\\f", 2); break;
        default:
            if (*p < 0x20) {
                snprintf(esc, sizeof(esc), "\\u%04x", (unsigned)*p);
                sk_raw(k, esc, 6);
            } else {
                sk_raw(k, (const char *)p, 1);   /* UTF-8 原样输出 */
            }
        }
    }
    sk_raw(k, "\"", 1);
}

static void json_body(const ImpDiagSet *s, Sink *k)
{
    int i;
    sk_fmt(k, "{\"schema\":\"impor.diagnostics/1\",\"count\":%d,\"truncated\":%s,\"items\":[",
           s ? s->n : 0, (s && s->truncated) ? "true" : "false");
    for (i = 0; i < (s ? s->n : 0); i++) {
        const ImpDiag *d = &s->it[i];
        if (i) sk_raw(k, ",", 1);
        sk_puts(k, "{\"code\":");
        sk_json_str(k, d->code[0] ? d->code : "E2099");
        sk_fmt(k, ",\"line\":%d,\"col\":%d,\"end_line\":%d,\"end_col\":%d,\"exc\":",
               d->line, d->col, d->end_line ? d->end_line : d->line,
               d->end_col ? d->end_col : d->col);
        sk_json_str(k, d->exc[0] ? d->exc : "Error");
        sk_puts(k, ",\"what\":");
        sk_json_str(k, d->what);
        sk_puts(k, ",\"why\":");
        sk_json_str(k, d->why[0] ? d->why : "这一行在语法上不成立，编译器无法继续为它生成代码。");
        sk_puts(k, ",\"fix\":");
        sk_json_str(k, d->fix[0] ? d->fix : "按位置改这一行的写法。");
        sk_puts(k, ",\"doc\":");
        sk_json_str(k, d->doc);
        sk_raw(k, "}", 1);
    }
    sk_puts(k, "]}\n");
}

size_t imp_diag_json_buf(const ImpDiagSet *s, char *buf, size_t cap)
{
    Sink k;
    k.p = (cap > 0) ? buf : NULL;
    k.len = 0;
    k.cap = cap;
    k.need = 0;
    if (k.p) k.p[0] = 0;
    json_body(s, &k);
    return k.need;
}

void imp_diag_json(const ImpDiagSet *s, FILE *fp)
{
    size_t need;
    char *buf;
    if (!fp) return;
    need = imp_diag_json_buf(s, NULL, 0);
    buf = (char *)malloc(need + 1);
    if (!buf) return;
    imp_diag_json_buf(s, buf, need + 1);
    fwrite(buf, 1, need, fp);
    free(buf);
}

/* ---------------- 多错收集 ---------------- */

int imp_diag_collect(const char *src, size_t len, ImpDiagSet *set)
{
    ImpFunc *f;

    if (!set) return 0;
    imp_diag_set_clear(set);
    if (!src) return 0;

    /* 一次编译就够：多错靠解析器顶层的 panic 恢复拿到（见 imp_parse.c 的
     * 顶层循环与 recover_next_line），不再对源码做「抹行重编译」。
     *
     * 早先真的试过抹行重编译：把出错那一行替换成空格再编一遍，攒出「一串首错」。
     * 实测一遇到括号没闭合就崩——词法器把后面的换行全吞掉，报出来的行号
     * 一路漂，同一个「缺少 ')'」被记成第 6 到第 12 行七条。那七条里六条是假的，
     * 模型会照着去改六行本来正确的代码。多报假错比少报错更坏，所以这条路作废。 */
    f = imp_compile_set(src, len, NULL, 0, set);
    if (f) return 0;
    return (set->n > 0) ? 1 : 0;
}
