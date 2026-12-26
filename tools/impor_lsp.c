/* tools/impor_lsp.c — Impor 原生语言服务器（LSP over stdio，JSON-RPC 2.0）
 *
 * 为什么用 C：VS Code 扩展原先 spawn `python -m impor lsp`，是整条生态里最后
 * 一块 Python 依赖。本文件复用 front_core.h 的词法/语法内核，产出单文件 exe，
 * 零运行时依赖。
 *
 * 编译：
 *   impor\tcc\win32\x86_64-win32-tcc.exe -o tools\impor_lsp.exe tools\impor_lsp.c
 *
 * 支持的方法：
 *   initialize / initialized / shutdown / exit
 *   textDocument/didOpen / didChange / didClose      —— 解析并推送诊断
 *   textDocument/definition                          —— 同文件内跳转声明
 *   textDocument/references                          —— 全部引用
 *   textDocument/documentHighlight                   —— 同屏高亮
 *   textDocument/hover                               —— 符号说明
 *   textDocument/documentSymbol                      —— 大纲
 *   textDocument/completion                          —— 补全
 *   textDocument/prepareRename / rename              —— 安全改名
 *   textDocument/formatting                          —— 行尾空白 + Tab 规范化
 *   textDocument/semanticTokens/full                 —— 语义高亮
 *   textDocument/foldingRange                        —— 折叠区间
 *
 * 注意：解码出的行列是 UTF-16 偏移（LSP 规范），内核给的是 UTF-8 字节列，
 *       b2u16/u162b 负责换算——中文行不会错位。
 */

#include "front_core.h"

/* 2026-12-19：把真实编译器的诊断接进编辑器。
 * 以前这里只有 front_core.h 那套「容错解析」自己写的几句话
 * （"未闭合的 {"、"冒号之后应为缩进块"），跟 imp.exe 说的不是一套话：
 * 没有错误码、没有为什么/修复，而且同一个文件在两处报的位置都可能不同。
 * 现在语法错一律以 imp_compile_set 为准（同一条码、同一个行号、同一段修复），
 * 容错解析只留它擅长的：未使用变量这类 lint 提示。 */
#include "../imporc_core/src/core/imp_diag.h"
#include "../imporc_core/src/core/imp_catalog.h"
#include "../imporc_core/src/core/imp_alloc.h"
#include "../imporc_core/src/core/imp_gc.h"
#include "../imporc_core/src/core/imp_obj.h"
#include "../imporc_core/src/core/imp_int.h"
#include "../imporc_core/src/core/imp_set.h"
#include "../imporc_core/src/core/imp_vm.h"

#include <string.h>

/* ================= 最小 JSON（读参数用） ================= */

typedef struct JV JV;
struct JV {
    int t;          /* 0 null 1 false 2 true 3 num 4 str 5 arr 6 obj */
    double num;
    char *s;
    int slen;
    JV **it;
    int nit;
    char **k;
    int *kl;
};

static const char *jp;
static const char *jend;

static void jskip(void)
{
    while (jp < jend && (*jp == ' ' || *jp == '\t' || *jp == '\n' || *jp == '\r')) jp++;
}

static JV *jnew(int t)
{
    JV *v = (JV *)calloc(1, sizeof(JV));
    v->t = t;
    return v;
}

static void jput_utf8(Buf *b, unsigned cp)
{
    if (cp < 0x80) {
        buf_putc(b, (char)cp);
    } else if (cp < 0x800) {
        buf_putc(b, (char)(0xC0 | (cp >> 6)));
        buf_putc(b, (char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        buf_putc(b, (char)(0xE0 | (cp >> 12)));
        buf_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
        buf_putc(b, (char)(0x80 | (cp & 0x3F)));
    } else {
        buf_putc(b, (char)(0xF0 | (cp >> 18)));
        buf_putc(b, (char)(0x80 | ((cp >> 12) & 0x3F)));
        buf_putc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
        buf_putc(b, (char)(0x80 | (cp & 0x3F)));
    }
}

static int jhex4(void)
{
    int i, v = 0;
    for (i = 0; i < 4 && jp < jend; i++) {
        char c = *jp++;
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
    }
    return v;
}

static JV *jstring(void)
{
    Buf b;
    JV *v;
    buf_init(&b);
    jp++; /* 开引号 */
    while (jp < jend && *jp != '"') {
        char c = *jp++;
        if (c == '\\' && jp < jend) {
            char e = *jp++;
            if (e == 'n') buf_putc(&b, '\n');
            else if (e == 'r') buf_putc(&b, '\r');
            else if (e == 't') buf_putc(&b, '\t');
            else if (e == 'b') buf_putc(&b, '\b');
            else if (e == 'f') buf_putc(&b, '\f');
            else if (e == 'u') {
                unsigned cp = (unsigned)jhex4();
                /* 代理对 */
                if (cp >= 0xD800 && cp <= 0xDBFF && jp + 1 < jend && jp[0] == '\\' && jp[1] == 'u') {
                    unsigned lo;
                    jp += 2;
                    lo = (unsigned)jhex4();
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                jput_utf8(&b, cp);
            } else buf_putc(&b, e);
        } else buf_putc(&b, c);
    }
    if (jp < jend) jp++;
    v = jnew(4);
    v->s = b.p;
    v->slen = b.len;
    return v;
}

static JV *jvalue(void);

static JV *jarray(void)
{
    JV *v = jnew(5);
    int cap = 0;
    jp++;
    jskip();
    if (jp < jend && *jp == ']') { jp++; return v; }
    for (;;) {
        JV *e = jvalue();
        if (v->nit >= cap) {
            cap = cap ? cap * 2 : 4;
            v->it = (JV **)realloc(v->it, sizeof(JV *) * cap);
        }
        v->it[v->nit++] = e;
        jskip();
        if (jp < jend && *jp == ',') { jp++; jskip(); continue; }
        if (jp < jend && *jp == ']') { jp++; }
        break;
    }
    return v;
}

static JV *jobject(void)
{
    JV *v = jnew(6);
    int cap = 0;
    jp++;
    jskip();
    if (jp < jend && *jp == '}') { jp++; return v; }
    for (;;) {
        JV *kv, *val;
        jskip();
        if (jp >= jend || *jp != '"') break;
        kv = jstring();
        jskip();
        if (jp < jend && *jp == ':') jp++;
        val = jvalue();
        if (v->nit >= cap) {
            cap = cap ? cap * 2 : 4;
            v->it = (JV **)realloc(v->it, sizeof(JV *) * cap);
            v->k = (char **)realloc(v->k, sizeof(char *) * cap);
            v->kl = (int *)realloc(v->kl, sizeof(int) * cap);
        }
        v->k[v->nit] = kv->s;
        v->kl[v->nit] = kv->slen;
        v->it[v->nit] = val;
        v->nit++;
        jskip();
        if (jp < jend && *jp == ',') { jp++; continue; }
        if (jp < jend && *jp == '}') { jp++; }
        break;
    }
    return v;
}

static JV *jvalue(void)
{
    jskip();
    if (jp >= jend) return jnew(0);
    if (*jp == '"') return jstring();
    if (*jp == '[') return jarray();
    if (*jp == '{') return jobject();
    if (*jp == 't') { jp += 4; return jnew(2); }
    if (*jp == 'f') { jp += 5; return jnew(1); }
    if (*jp == 'n') { jp += 4; return jnew(0); }
    {
        char *ep = 0;
        double d = strtod(jp, &ep);
        JV *v = jnew(3);
        v->num = d;
        if (ep && ep > jp) jp = ep;
        else jp++;
        return v;
    }
}

static JV *jparse(const char *s, int n)
{
    jp = s;
    jend = s + n;
    return jvalue();
}

static JV *jget(JV *o, const char *key)
{
    int i, kl = (int)strlen(key);
    if (!o || o->t != 6) return 0;
    for (i = 0; i < o->nit; i++) {
        if (o->kl[i] == kl && memcmp(o->k[i], key, kl) == 0) return o->it[i];
    }
    return 0;
}

static int jint(JV *v, int def)
{
    return (v && v->t == 3) ? (int)v->num : def;
}

static const char *jstr(JV *v)
{
    return (v && v->t == 4) ? v->s : "";
}

/* ================= 帧读写 ================= */

static int ci_prefix(const char *s, const char *p)
{
    while (*p) {
        char a = *s++, b = *p++;
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) return 0;
    }
    return 1;
}

static int read_msg(Buf *body)
{
    char line[600];
    int len = 0;
    for (;;) {
        int n;
        if (!fgets(line, sizeof line, stdin)) return 0;
        n = (int)strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
        if (n == 0) break;
        if (ci_prefix(line, "Content-Length:")) len = atoi(line + 15);
    }
    if (len <= 0) return 0;
    if (len + 1 > body->cap) {
        body->cap = len + 4096;
        body->p = (char *)realloc(body->p, body->cap);
    }
    body->len = (int)fread(body->p, 1, len, stdin);
    body->p[body->len] = 0;
    return body->len > 0;
}

static void send_json(Buf *b)
{
    printf("Content-Length: %d\r\n\r\n", b->len);
    fwrite(b->p, 1, b->len, stdout);
    fflush(stdout);
}

static void emit_id(Buf *b, JV *id)
{
    char t[40];
    if (!id) {
        buf_puts(b, "null");
        return;
    }
    if (id->t == 3) {
        sprintf(t, "%.0f", id->num);
        buf_puts(b, t);
    } else {
        buf_json(b, id->s, id->slen);
    }
}

static void reply_raw(JV *id, const char *result)
{
    Buf b;
    buf_init(&b);
    buf_puts(&b, "{\"jsonrpc\":\"2.0\",\"id\":");
    emit_id(&b, id);
    buf_puts(&b, ",\"result\":");
    buf_puts(&b, result);
    buf_puts(&b, "}");
    send_json(&b);
    free(b.p);
}

static void notify(const char *method, const char *params_json)
{
    Buf b;
    buf_init(&b);
    buf_puts(&b, "{\"jsonrpc\":\"2.0\",\"method\":");
    buf_json(&b, method, (int)strlen(method));
    buf_puts(&b, ",\"params\":");
    buf_puts(&b, params_json);
    buf_puts(&b, "}");
    send_json(&b);
    free(b.p);
}

/* ================= 文档 ================= */

#define MAXDOC 16

typedef struct {
    char *uri;
    char *text;
    int len;
    int used;
    int dirty;
    Node *ast;
} Doc;

static Doc g_docs[MAXDOC];

static Doc *doc_find(const char *uri)
{
    int i;
    for (i = 0; i < MAXDOC; i++) {
        if (g_docs[i].used && strcmp(g_docs[i].uri, uri) == 0) return &g_docs[i];
    }
    return 0;
}

static Doc *doc_get(const char *uri)
{
    Doc *d = doc_find(uri);
    int i;
    if (d) return d;
    for (i = 0; i < MAXDOC; i++) {
        if (!g_docs[i].used) {
            d = &g_docs[i];
            d->used = 1;
            d->uri = (char *)malloc(strlen(uri) + 1);
            strcpy(d->uri, uri);
            d->text = (char *)malloc(1);
            d->text[0] = 0;
            d->len = 0;
            d->ast = 0;
            return d;
        }
    }
    return 0;
}

static void node_free(Node *n)
{
    int i;
    if (!n) return;
    for (i = 0; i < n->nk; i++) node_free(n->kid[i]);
    if (n->kid) free(n->kid);
    if (n->name) free(n->name);
    if (n->op) free(n->op);
    if (n->value) free(n->value);
    free(n);
}

static void build_lines(Doc *d);

/* 定义在后面（诊断推送那一节），doc_parse 先用到 */
static void core_diag_run(const char *src, int len);

/* 解析当前文档：重置所有前端全局状态 */
static void doc_parse(Doc *d)
{
    if (d->ast) {
        node_free(d->ast);
        d->ast = 0;
    }
    g_src = d->text;
    g_len = d->len;
    g_pos = 0;
    g_line = 1;
    g_col = 1;
    g_toks.n = 0;
    g_nind = 0;
    g_tp = 0;
    g_ndiag = 0;
    lex_all();
    g_tp = 0;
    d->ast = parse_program();
    build_lines(d);
    /* 容错解析之后跑一次真实编译器：拿它的码和行号，
     * 容错解析只负责 AST（补全/跳转/大纲要用），不再负责说「哪里错了」。 */
    core_diag_run(d->text, d->len);
}

static void doc_set_text(Doc *d, const char *text, int len)
{
    if (d->len < len + 1) {
        d->text = (char *)realloc(d->text, len + 1);
    }
    memcpy(d->text, text, len);
    d->text[len] = 0;
    d->len = len;
}

/* ================= 行与列换算 ================= */

/* 行起始偏移表：一次 O(n) 建好，之后 O(1) 查询。
 * 早先每次定位都从头扫全文，导致大文件上是 O(n^2)——247 KB 要 11.8 秒。 */
static int *g_loff;
static int g_lcap;
static int g_nline;

static void build_lines(Doc *d)
{
    int i;
    if (d->len + 2 > g_lcap) {
        g_lcap = d->len + 256;
        g_loff = (int *)realloc(g_loff, sizeof(int) * g_lcap);
    }
    g_nline = 0;
    g_loff[g_nline++] = 0;
    for (i = 0; i < d->len; i++) {
        if (d->text[i] == '\n' && g_nline < g_lcap) {
            g_loff[g_nline++] = i + 1;
        }
    }
}

static const char *line_start(Doc *d, int line1)
{
    if (line1 <= 1) return d->text;
    if (line1 - 1 < g_nline) return d->text + g_loff[line1 - 1];
    return d->text + d->len;
}

static int line_bytes(Doc *d, int line1)
{
    const char *s = line_start(d, line1);
    int n = 0;
    while (s + n < d->text + d->len && s[n] != '\n') n++;
    if (n > 0 && s[n - 1] == '\r') n--;
    return n;
}

/* UTF-8 字节数 → UTF-16 偏移 */
static int b2u16(const char *s, int nbytes)
{
    int i = 0, u = 0;
    while (i < nbytes) {
        unsigned char c = (unsigned char)s[i];
        int n = c < 0x80 ? 1 : ((c >> 5) == 6 ? 2 : ((c >> 4) == 14 ? 3 : 4));
        u += (n == 4) ? 2 : 1;
        i += n;
    }
    return u;
}

/* UTF-16 偏移 → UTF-8 字节数 */
static int u162b(const char *s, int maxbytes, int u16)
{
    int i = 0, u = 0;
    while (i < maxbytes && u < u16) {
        unsigned char c = (unsigned char)s[i];
        int n = c < 0x80 ? 1 : ((c >> 5) == 6 ? 2 : ((c >> 4) == 14 ? 3 : 4));
        u += (n == 4) ? 2 : 1;
        i += n;
    }
    return i;
}

static int tok_u16(Doc *d, Tok *t)
{
    return b2u16(line_start(d, t->line), t->col - 1);
}

/* ================= 符号表 ================= */

typedef struct {
    char *name;
    int namelen;
    int line, col;
    int kind;   /* 0 var 1 def 2 class 3 param 4 import 5 exception */
} Sym;

#define MAXSYM 8192
static Sym g_syms[MAXSYM];
static int g_nsym;

#define SYMHASH 8192
static int g_bucket[SYMHASH];
static int g_next[MAXSYM];

/* FNV-1a：符号名哈希，避免 O(n^2) 的线性查重/查找 */
static unsigned sym_hash(const char *s, int n)
{
    unsigned h = 2166136261u;
    int i;
    for (i = 0; i < n; i++) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    return h & (SYMHASH - 1);
}

/* 函数定义表：def 名 → 结点。signatureHelp 与 inlayHint 都要按名字反查函数，
   逐个调用点递归整棵 AST 是 O(调用点 × 节点数)，大文件上要 3 秒以上。 */
typedef struct {
    char *name;
    int len;
    Node *def;
} DefEnt;

#define MAXDEF 8192
static DefEnt g_defs[MAXDEF];
static int g_defb[SYMHASH];
static int g_defnext[MAXDEF];
static int g_ndef;

static void def_add(Node *n)
{
    unsigned h;
    int len;
    if (!n->name || g_ndef >= MAXDEF) return;
    len = (int)strlen(n->name);
    g_defs[g_ndef].name = n->name;
    g_defs[g_ndef].len = len;
    g_defs[g_ndef].def = n;
    h = sym_hash(n->name, len);
    g_defnext[g_ndef] = g_defb[h];
    g_defb[h] = g_ndef;
    g_ndef++;
}

static Node *def_of(const char *name, int nlen)
{
    unsigned h = sym_hash(name, nlen);
    int i = g_defb[h];
    while (i >= 0) {
        if (g_defs[i].len == nlen && memcmp(g_defs[i].name, name, nlen) == 0) {
            return g_defs[i].def;
        }
        i = g_defnext[i];
    }
    return 0;
}

static void sym_reset(void)
{
    int i;
    g_nsym = 0;
    g_ndef = 0;
    for (i = 0; i < SYMHASH; i++) {
        g_bucket[i] = -1;
        g_defb[i] = -1;
    }
}

static void add_sym(const char *name, int line, int col, int kind)
{
    unsigned h;
    int len;
    if (!name || !*name) return;
    if (g_nsym >= MAXSYM) return;
    len = (int)strlen(name);
    g_syms[g_nsym].name = (char *)malloc(len + 1);
    memcpy(g_syms[g_nsym].name, name, len + 1);
    g_syms[g_nsym].namelen = len;
    g_syms[g_nsym].line = line;
    g_syms[g_nsym].col = col;
    g_syms[g_nsym].kind = kind;
    h = sym_hash(name, len);
    g_next[g_nsym] = g_bucket[h];
    g_bucket[h] = g_nsym;
    g_nsym++;
}

static void collect(Node *n)
{
    int i;
    if (!n) return;
    if (strcmp(n->kind, "def") == 0) {
        add_sym(n->name, n->line, n->col, 1);
        def_add(n);
    }
    else if (strcmp(n->kind, "class") == 0) add_sym(n->name, n->line, n->col, 2);
    else if (strcmp(n->kind, "var") == 0) add_sym(n->name, n->line, n->col, 0);
    else if (strcmp(n->kind, "const") == 0) add_sym(n->name, n->line, n->col, 0);
    else if (strcmp(n->kind, "exception") == 0) add_sym(n->name, n->line, n->col, 5);
    else if (strcmp(n->kind, "param") == 0) add_sym(n->name, n->line, n->col, 3);
    else if (strcmp(n->kind, "import") == 0) {
        if (n->value) add_sym(n->value, n->line, n->col, 4);
        else if (n->name) add_sym(n->name, n->line, n->col, 4);
    } else if (strcmp(n->kind, "for") == 0) {
        if (n->nk > 0 && strcmp(n->kid[0]->kind, "id") == 0) {
            add_sym(n->kid[0]->name, n->kid[0]->line, n->kid[0]->col, 0);
        }
    } else if (strcmp(n->kind, "catch") == 0) {
        for (i = 0; i < n->nk; i++) {
            if (strcmp(n->kid[i]->kind, "id") == 0) {
                add_sym(n->kid[i]->name, n->kid[i]->line, n->kid[i]->col, 0);
            }
        }
    }
    for (i = 0; i < n->nk; i++) collect(n->kid[i]);
}

static Sym *sym_of(const char *name, int nlen)
{
    unsigned h = sym_hash(name, nlen);
    int i = g_bucket[h];
    while (i >= 0) {
        if (g_syms[i].namelen == nlen && memcmp(g_syms[i].name, name, nlen) == 0) {
            return &g_syms[i];
        }
        i = g_next[i];
    }
    return 0;
}

/* 当前已解析的文档：用于复用解析结果，避免每个请求都重解析一遍 */
static Doc *g_cur_doc;

/* 标识符出现次数表：一次 O(n) 建好，避免每个变量都扫全文 */
#define IDBUCKET 8192
static int g_idb[IDBUCKET];
static int *g_idnext, *g_idtok, g_idn, g_idcap;

static void build_ident_counts(void);

static void doc_refresh(Doc *d)
{
    doc_parse(d);
    d->dirty = 0;
    g_cur_doc = d;
    sym_reset();
    collect(d->ast);
    build_ident_counts();
}

static void doc_ensure(Doc *d)
{
    if (g_cur_doc != d || d->dirty) doc_refresh(d);
}

static void semantic_check(Doc *d);

/* ================= 真实编译器的诊断 ================= */

static ImpDiagSet g_cdiag;      /* 上一次 doc_parse 收到的编译诊断 */
static int        g_cdiag_n;    /* 其中真正有错几条（0 = 编译干净） */
static int        g_core_ready;

/* 核心的一次性初始化：与 imp.exe 的初始化顺序一致。
 * GC 给 8 MB，和命令行相同口径——LSP 是常驻进程，省这点内存没意义。 */
static void core_diag_init(void)
{
    if (g_core_ready) return;
    imp_alloc_init();
    imp_gc_init(8u * 1024u * 1024u);
    imp_obj_init();
    imp_int_init();
    imp_set_init();
    imp_vm_init();
    g_core_ready = 1;
}

static void core_diag_run(const char *src, int len)
{
    core_diag_init();
    g_cdiag_n = 0;
    if (len <= 0) return;
    /* 收集模式下产出的字节码是半截的，不能执行；这里只要诊断。 */
    imp_diag_collect(src, (size_t)len, &g_cdiag);
    g_cdiag_n = g_cdiag.n;
}

/* ================= 诊断推送 ================= */

/* 一条诊断写进 JSON 数组。行/列是 1 基字节位置（内核口径），
 * 出口处一律换算成 LSP 要求的 0 基 UTF-16 —— 中文行不会错位。 */
static void diag_emit(Buf *b, int *first, Doc *d, int line, int col,
                      int eline, int ecol, int sev, const char *code, const char *msg)
{
    int l0, c0, el0, ec0;
    if (line < 1) line = 1;
    if (col < 1) col = 1;
    if (eline < line) eline = line;
    if (eline == line && ecol <= col) ecol = col + 1;
    l0 = line - 1;
    el0 = eline - 1;
    c0 = b2u16(line_start(d, line), col - 1);
    if (c0 < 0) c0 = 0;
    ec0 = b2u16(line_start(d, eline), ecol - 1);
    if (ec0 < 0) ec0 = 0;
    if (el0 == l0 && ec0 <= c0) ec0 = c0 + 1;
    if (!*first) buf_putc(b, ',');
    *first = 0;
    buf_puts(b, "{\"range\":{\"start\":{\"line\":");
    buf_puti(b, l0);
    buf_puts(b, ",\"character\":");
    buf_puti(b, c0);
    buf_puts(b, "},\"end\":{\"line\":");
    buf_puti(b, el0);
    buf_puts(b, ",\"character\":");
    buf_puti(b, ec0);
    buf_puts(b, "}},\"severity\":");
    buf_puti(b, sev ? sev : 1);
    if (code && code[0]) {
        buf_puts(b, ",\"code\":");
        buf_json(b, code, (int)strlen(code));
    }
    buf_puts(b, ",\"source\":\"impor\",\"message\":");
    buf_json(b, msg, (int)strlen(msg));
    buf_putc(b, '}');
}

static void publish_diags(Doc *d)
{
    Buf b;
    int i, first = 1;
    buf_init(&b);
    buf_puts(&b, "{\"uri\":");
    buf_json(&b, d->uri, (int)strlen(d->uri));
    buf_puts(&b, ",\"diagnostics\":[");

    /* 有编译错误就以编译器为准：front_core 的容错解析这时只会重复报同一处，
     * 而且措辞不同，两条并排出现等于让用户猜哪条是真的。 */
    if (g_cdiag_n > 0) {
        for (i = 0; i < g_cdiag.n; i++) {
            const ImpDiag *g = &g_cdiag.it[i];
            char msg[640];
            snprintf(msg, sizeof msg, "[%s] %s\n为什么：%s\n修复：%s",
                     g->code, g->what, g->why, g->fix);
            diag_emit(&b, &first, d,
                      g->line, g->col,
                      g->end_line > 0 ? g->end_line : g->line,
                      g->end_col,
                      1, g->code, msg);
        }
    } else {
        for (i = 0; i < g_ndiag; i++) {
            const char *code = "";
            if (g_diags[i].sev == 4 && strstr(g_diags[i].msg, "未被使用")) code = "E3101";
            else {
                ImpDiag probe;
                memset(&probe, 0, sizeof probe);
                if (imp_catalog_lookup(g_diags[i].msg, &probe)) code = probe.code;
            }
            diag_emit(&b, &first, d, g_diags[i].line, g_diags[i].col,
                      0, 0, g_diags[i].sev ? g_diags[i].sev : 1,
                      code, g_diags[i].msg);
        }
    }
    buf_puts(&b, "]}");
    notify("textDocument/publishDiagnostics", b.p);
    free(b.p);
}

/* ================= 通用工具 ================= */

static Tok *tok_at(Doc *d, int line0, int ch)
{
    int i;
    for (i = 0; i < g_toks.n; i++) {
        Tok *t = &g_toks.a[i];
        int s, e;
        if (t->type != T_IDENT && t->type != T_KEYWORD) continue;
        if (t->line != line0 + 1) continue;
        s = tok_u16(d, t);
        e = s + b2u16(t->text, t->tlen);
        if (ch >= s && ch <= e) return t;
    }
    return 0;
}

/* 取光标之前（含光标处）的最后一个 token 下标，任意类型：
   signatureHelp 需要能落在 '(' 、',' 和数字上，tok_at 只认标识符不适用 */
static int tok_index_before(Doc *d, int line0, int ch)
{
    int i, best = -1;
    for (i = 0; i < g_toks.n; i++) {
        Tok *t = &g_toks.a[i];
        if (t->line != line0 + 1) continue;
        if (t->type == T_EOF || t->type == T_INDENT || t->type == T_DEDENT) continue;
        if (tok_u16(d, t) <= ch) best = i;
    }
    return best;
}

/* 把 token 位置写成 LSP Range 片段 */
static void put_range(Buf *b, Doc *d, int line1, int col1, int tlen)
{
    int l0 = line1 - 1;
    int c0 = b2u16(line_start(d, line1), col1 - 1);
    int c1 = c0 + b2u16(line_start(d, line1) + (col1 - 1), tlen);
    if (l0 < 0) l0 = 0;
    buf_puts(b, "{\"start\":{\"line\":");
    buf_puti(b, l0);
    buf_puts(b, ",\"character\":");
    buf_puti(b, c0);
    buf_puts(b, "},\"end\":{\"line\":");
    buf_puti(b, l0);
    buf_puts(b, ",\"character\":");
    buf_puti(b, c1);
    buf_puts(b, "}}");
}

/* 声明位置写成 Location */
static void put_location(Buf *b, Doc *d, int line1, int col1, int tlen)
{
    buf_puts(b, "{\"uri\":");
    buf_json(b, d->uri, (int)strlen(d->uri));
    buf_puts(b, ",\"range\":");
    put_range(b, d, line1, col1, tlen);
    buf_puts(b, "}");
}

/* 内建函数名（补全与 hover 用） */
static const char *g_builtins[] = {
    "print", "len", "range", "str", "int", "float", "bool", "type",
    "arrdup", "arrappend", "arrlen", "arrslice", "sort", "sorted",
    "strfind", "strcut", "strlen", "split", "join", "substr", "upper", "lower",
    "trim", "replace", "startswith", "endswith", "chr", "ord",
    "abs", "min", "max", "sum", "round", "floor", "ceil", "sqrt", "pow",
    "keys", "values", "has", "del", "copy", "deepcopy",
    "fileread", "filewrite", "fileexists", "filesize", "dirname", "basename",
    "listdir", "mkdir", "rmdir", "exedir", "home_dir", "cwd", "cd",
    "system", "exit", "input", "clock", "sleep", "random", "randint",
    "to_str", "to_num", "to_float", "to_bool", "json_parse", "json_dump",
    0
};

static const char *g_keywords[] = {
    "var", "const", "set", "def", "return", "if", "elif", "else", "while", "for",
    "in", "break", "continue", "import", "from", "as", "export", "class", "new",
    "try", "catch", "finally", "raise", "have", "is", "not", "and", "or",
    "match", "case", "switch", "struct", "enum", "interface", "namespace",
    "public", "private", "abstract", "static", "asm", "exception", "use",
    0
};

static int in_list(const char **list, const char *s, int n)
{
    int i;
    for (i = 0; list[i]; i++) {
        if ((int)strlen(list[i]) == n && memcmp(list[i], s, n) == 0) return 1;
    }
    return 0;
}

/* ================= 语义检查 ================= */

static void build_ident_counts(void)
{
    int i;
    g_idn = 0;
    for (i = 0; i < IDBUCKET; i++) g_idb[i] = -1;
    if (g_toks.n > g_idcap) {
        int nc = g_toks.n * 2 + 64;
        g_idnext = (int *)realloc(g_idnext, sizeof(int) * nc);
        g_idtok = (int *)realloc(g_idtok, sizeof(int) * nc);
        g_idcap = nc;
    }
    for (i = 0; i < g_toks.n; i++) {
        Tok *t = &g_toks.a[i];
        unsigned h;
        if (t->type != T_IDENT || t->tlen <= 0) continue;
        h = sym_hash(t->text, t->tlen);
        g_idnext[g_idn] = g_idb[h];
        g_idtok[g_idn] = i;
        g_idb[h] = g_idn;
        g_idn++;
    }
}

static int ident_count(const char *name, int nlen)
{
    unsigned h = sym_hash(name, nlen);
    int i = g_idb[h], c = 0;
    while (i >= 0) {
        Tok *t = &g_toks.a[g_idtok[i]];
        if (t->tlen == nlen && memcmp(t->text, name, nlen) == 0) c++;
        i = g_idnext[i];
    }
    return c;
}

static int kw_is(Tok *t, const char *s)
{
    int n = (int)strlen(s);
    return t->type == T_KEYWORD && t->tlen == n && memcmp(t->text, s, n) == 0;
}

/* 变量可能只在字符串插值里被用到（"${n}"），token 流里不算独立标识符 */
static int name_in_string(const char *name, int nlen)
{
    int i, j;
    if (nlen <= 0) return 0;
    for (i = 0; i < g_toks.n; i++) {
        Tok *t = &g_toks.a[i];
        if (t->type != T_STRING || t->tlen < nlen) continue;
        for (j = 0; j + nlen <= t->tlen; j++) {
            if (memcmp(t->text + j, name, nlen) == 0) return 1;
        }
    }
    return 0;
}

/* 未使用变量：同名 token 只出现一次（即只有声明本身）才提示，宁可漏报不误报 */
static void check_unused(Node *n)
{
    int i;
    if (!n) return;
    if (strcmp(n->kind, "var") == 0 && n->name && n->name[0] && n->name[0] != '_') {
        int nl = (int)strlen(n->name);
        /* 名字是关键字 → 说明该处解析错位，不是真变量 */
        if (!in_list(g_keywords, n->name, nl)
            && ident_count(n->name, nl) <= 1
            && !name_in_string(n->name, nl)) {
            char msg[192];
            snprintf(msg, sizeof msg, "变量 %.100s 声明后未被使用", n->name);
            diag_sev(msg, n->line, n->col, 4);
        }
    }
    for (i = 0; i < n->nk; i++) check_unused(n->kid[i]);
}

/* 含 import / asm / DSL 关键字的文件跳过未定义检查：名称可能来自标准库或宏展开 */
static int undef_check_allowed(void)
{
    int i;
    for (i = 0; i < g_toks.n; i++) {
        Tok *t = &g_toks.a[i];
        if (kw_is(t, "import") || kw_is(t, "asm") || kw_is(t, "important")) return 0;
    }
    return 1;
}

static void check_undefined(void)
{
    static const char *types[] = {
        "int", "str", "bool", "float", "any", "void", "list", "dict", "num",
        "char", "bytes", "u8", "u16", "u32", "u64", "i32", "i64", "f32", "f64",
        "null", "nil", "true", "false", "self", "this", 0
    };
    int i;
    if (!undef_check_allowed()) return;
    for (i = 0; i < g_toks.n; i++) {
        Tok *t = &g_toks.a[i];
        Tok *pv, *nx;
        char nm[136], msg[192];
        if (t->type != T_IDENT || t->tlen <= 0 || t->tlen >= (int)sizeof nm) continue;
        if (t->text[0] == '_' || t->text[0] == '@') continue;
        if (i > 0) {
            pv = &g_toks.a[i - 1];
            /* 成员访问 a.b、装饰器 @x、dict 键 {k: v} 都不做未定义判断 */
            if (pv->type == T_OP && pv->tlen == 1
                && (pv->text[0] == '.' || pv->text[0] == '@')) continue;
            if (kw_is(pv, "def") || kw_is(pv, "class") || kw_is(pv, "var")
             || kw_is(pv, "const") || kw_is(pv, "exception") || kw_is(pv, "catch")
             || kw_is(pv, "from") || kw_is(pv, "as") || kw_is(pv, "namespace")
             || kw_is(pv, "struct") || kw_is(pv, "enum") || kw_is(pv, "interface")) continue;
            /* catch Type err：错误变量名前面隔了类型名 */
            if (i > 1 && kw_is(&g_toks.a[i - 2], "catch")) continue;
        }
        nx = (i + 1 < g_toks.n) ? &g_toks.a[i + 1] : 0;
        if (nx && nx->type == T_OP && nx->tlen == 1 && nx->text[0] == ':') continue;
        if (sym_of(t->text, t->tlen)) continue;
        if (in_list(g_builtins, t->text, t->tlen)) continue;
        if (in_list(g_keywords, t->text, t->tlen)) continue;
        if (in_list(types, t->text, t->tlen)) continue;
        memcpy(nm, t->text, t->tlen);
        nm[t->tlen] = 0;
        snprintf(msg, sizeof msg, "未在本文件声明：%.120s", nm);
        diag_sev(msg, t->line, t->col, 2);
    }
}

static void semantic_check(Doc *d)
{
    if (!d || !d->ast) return;
    check_unused(d->ast);
    /* 未定义名称检查（check_undefined）暂不启用：
       Impor 前端不解析 import，也不认识标准库与 C 运行时原语，
       在 455 个正统文件上实测产生 4297 条误报（atomic_new、div、mutex_lock 等），
       要做对必须接入 imporc 的符号解析结果。 */
}

/* ================= 方法处理 ================= */

static void on_initialize(JV *id)
{
    static const char *caps =
        "{\"capabilities\":{"
        "\"textDocumentSync\":{\"openClose\":true,\"change\":1},"
        "\"definitionProvider\":true,"
        "\"referencesProvider\":true,"
        "\"hoverProvider\":true,"
        "\"documentSymbolProvider\":true,"
        "\"documentHighlightProvider\":true,"
        "\"completionProvider\":{\"triggerCharacters\":[\".\",\"(\"]},"
        "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\"]},"
        "\"workspaceSymbolProvider\":true,"
        "\"inlayHintProvider\":true,"
        "\"codeActionProvider\":{\"codeActionKinds\":[\"quickfix\"]},"
        "\"renameProvider\":{\"prepareProvider\":true},"
        "\"documentFormattingProvider\":true,"
        "\"foldingRangeProvider\":true,"
        "\"semanticTokensProvider\":{\"legend\":{\"tokenTypes\":["
        "\"keyword\",\"function\",\"variable\",\"parameter\",\"class\","
        "\"comment\",\"string\",\"number\",\"property\"],"
        "\"tokenModifiers\":[]},\"full\":true,\"range\":false}"
        "},\"serverInfo\":{\"name\":\"impor-lsp\",\"version\":\"5.18.0-beta\"}}";
    reply_raw(id, caps);
}

static void on_did_open(JV *params)
{
    JV *td = jget(params, "textDocument");
    const char *uri = jstr(jget(td, "uri"));
    const char *text = jstr(jget(td, "text"));
    JV *tv = jget(td, "text");
    Doc *d;
    if (!uri[0] || !tv) return;
    d = doc_get(uri);
    if (!d) return;
    doc_set_text(d, text, tv->slen);
    doc_refresh(d);
    semantic_check(d);
    publish_diags(d);
}

static void on_did_change(JV *params)
{
    JV *td = jget(params, "textDocument");
    JV *chs = jget(params, "contentChanges");
    const char *uri = jstr(jget(td, "uri"));
    Doc *d;
    if (!uri[0] || !chs || chs->nit == 0) return;
    d = doc_get(uri);
    if (!d) return;
    /* full sync：取最后一处变更的整篇文本 */
    {
        JV *c = chs->it[chs->nit - 1];
        JV *tv = jget(c, "text");
        if (tv) doc_set_text(d, tv->s, tv->slen);
    }
    doc_refresh(d);
    semantic_check(d);
    publish_diags(d);
}

static void on_did_close(JV *params)
{
    JV *td = jget(params, "textDocument");
    const char *uri = jstr(jget(td, "uri"));
    Doc *d = doc_find(uri);
    Buf b;
    if (!d) return;
    /* 关闭时清空该文件的诊断 */
    buf_init(&b);
    buf_puts(&b, "{\"uri\":");
    buf_json(&b, d->uri, (int)strlen(d->uri));
    buf_puts(&b, ",\"diagnostics\":[]}");
    notify("textDocument/publishDiagnostics", b.p);
    free(b.p);
    d->used = 0;
}

static void on_definition(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    JV *pos = jget(params, "position");
    int line = jint(jget(pos, "line"), 0);
    int ch = jint(jget(pos, "character"), 0);
    Doc *d = doc_find(uri);
    Tok *t;
    Sym *s;
    Buf b;
    if (!d) {
        reply_raw(id, "null");
        return;
    }
    doc_ensure(d);
    t = tok_at(d, line, ch);
    if (!t || t->type != T_IDENT) {
        reply_raw(id, "null");
        return;
    }
    s = sym_of(t->text, t->tlen);
    if (!s) {
        reply_raw(id, "null");
        return;
    }
    buf_init(&b);
    put_location(&b, d, s->line, s->col, (int)strlen(s->name));
    reply_raw(id, b.p);
    free(b.p);
}

static void on_hover(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    JV *pos = jget(params, "position");
    int line = jint(jget(pos, "line"), 0);
    int ch = jint(jget(pos, "character"), 0);
    Doc *d = doc_find(uri);
    Tok *t;
    Sym *s;
    Buf b;
    static const char *kname[] = { "变量", "函数", "类", "参数", "模块", "异常" };
    if (!d) {
        reply_raw(id, "null");
        return;
    }
    doc_ensure(d);
    t = tok_at(d, line, ch);
    if (!t) {
        reply_raw(id, "null");
        return;
    }
    s = (t->type == T_IDENT) ? sym_of(t->text, t->tlen) : 0;

    buf_init(&b);
    buf_puts(&b, "{\"contents\":{\"kind\":\"markdown\",\"value\":\"");
    {
        Buf txt;
        buf_init(&txt);
        if (s) {
            char tmp[64];
            buf_puts(&txt, "**");
            buf_put(&txt, t->text, t->tlen);
            buf_puts(&txt, "** · ");
            buf_puts(&txt, kname[s->kind]);
            sprintf(tmp, " · 第 %d 行定义", s->line);
            buf_puts(&txt, tmp);
        } else if (t->type == T_KEYWORD) {
            buf_puts(&txt, "**");
            buf_put(&txt, t->text, t->tlen);
            buf_puts(&txt, "** · 关键字");
        } else if (in_list(g_builtins, t->text, t->tlen)) {
            buf_puts(&txt, "**");
            buf_put(&txt, t->text, t->tlen);
            buf_puts(&txt, "** · 内建函数");
        } else {
            buf_puts(&txt, "**");
            buf_put(&txt, t->text, t->tlen);
            buf_puts(&txt, "** · 未在本文件声明");
        }
        /* 把 markdown 转成 JSON 字符串塞进去 */
        {
            Buf esc;
            buf_init(&esc);
            buf_json(&esc, txt.p, txt.len);
            buf_put(&b, esc.p + 1, esc.len - 2); /* 去掉两头引号 */
            free(esc.p);
        }
        free(txt.p);
    }
    buf_puts(&b, "\"}}");
    reply_raw(id, b.p);
    free(b.p);
}

static void on_document_symbol(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    Doc *d = doc_find(uri);
    Buf b;
    int i, first = 1;
    if (!d) {
        reply_raw(id, "[]");
        return;
    }
    doc_ensure(d);
    buf_init(&b);
    buf_putc(&b, '[');
    if (d->ast) {
        for (i = 0; i < d->ast->nk; i++) {
            Node *n = d->ast->kid[i];
            int kind = -1;
            int symkind = 0;
            if (strcmp(n->kind, "def") == 0) { kind = 12; symkind = 1; }
            else if (strcmp(n->kind, "class") == 0) { kind = 5; symkind = 2; }
            else if (strcmp(n->kind, "var") == 0) { kind = 13; symkind = 0; }
            else if (strcmp(n->kind, "const") == 0) { kind = 14; symkind = 0; }
            else if (strcmp(n->kind, "exception") == 0) { kind = 23; symkind = 5; }
            else if (strcmp(n->kind, "import") == 0) { kind = 9; symkind = 4; }
            if (kind < 0) continue;
            if (!first) buf_putc(&b, ',');
            first = 0;
            buf_puts(&b, "{\"name\":");
            if (n->name) buf_json(&b, n->name, (int)strlen(n->name));
            else buf_puts(&b, "\"(import)\"");
            buf_puts(&b, ",\"kind\":");
            buf_puti(&b, kind);
            buf_puts(&b, ",\"range\":");
            {
                int l0 = n->line - 1;
                if (l0 < 0) l0 = 0;
                buf_puts(&b, "{\"start\":{\"line\":");
                buf_puti(&b, l0);
                buf_puts(&b, ",\"character\":0},\"end\":{\"line\":");
                buf_puti(&b, l0);
                buf_puts(&b, ",\"character\":");
                buf_puti(&b, b2u16(line_start(d, n->line), line_bytes(d, n->line)));
                buf_puts(&b, "}}");
            }
            buf_puts(&b, ",\"selectionRange\":");
            put_range(&b, d, n->line, n->col, n->name ? (int)strlen(n->name) : 1);
            buf_puts(&b, "}");
            (void)symkind;
        }
    }
    buf_putc(&b, ']');
    reply_raw(id, b.p);
    free(b.p);
}

static void on_completion(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    Doc *d = doc_find(uri);
    Buf b;
    int i, first = 1;
    if (!d) {
        reply_raw(id, "{\"isIncomplete\":false,\"items\":[]}");
        return;
    }
    doc_ensure(d);
    buf_init(&b);
    buf_puts(&b, "{\"isIncomplete\":false,\"items\":[");
    for (i = 0; i < g_nsym; i++) {
        if (!first) buf_putc(&b, ',');
        first = 0;
        buf_puts(&b, "{\"label\":");
        buf_json(&b, g_syms[i].name, (int)strlen(g_syms[i].name));
        buf_puts(&b, ",\"kind\":");
        /* LSP CompletionItemKind：函数=3 变量=6 类=7 参数=6 模块=9 */
        buf_puti(&b, g_syms[i].kind == 1 ? 3 : (g_syms[i].kind == 2 ? 7
                          : (g_syms[i].kind == 4 ? 9 : 6)));
        buf_puts(&b, ",\"detail\":\"本文件符号\"}");
    }
    for (i = 0; g_builtins[i]; i++) {
        if (!first) buf_putc(&b, ',');
        first = 0;
        buf_puts(&b, "{\"label\":");
        buf_json(&b, g_builtins[i], (int)strlen(g_builtins[i]));
        buf_puts(&b, ",\"kind\":3,\"detail\":\"内建函数\"}");
    }
    for (i = 0; g_keywords[i]; i++) {
        if (!first) buf_putc(&b, ',');
        first = 0;
        buf_puts(&b, "{\"label\":");
        buf_json(&b, g_keywords[i], (int)strlen(g_keywords[i]));
        buf_puts(&b, ",\"kind\":14,\"detail\":\"关键字\"}");
    }
    buf_puts(&b, "]}");
    reply_raw(id, b.p);
    free(b.p);
}

/* references / documentHighlight 共用：找出同名的所有 ident */
static int same_name(Tok *t, const char *name, int nlen)
{
    return t->type == T_IDENT && t->tlen == nlen && memcmp(t->text, name, nlen) == 0;
}

/* 判断某个 ident 是否是"成员访问"（前一个 token 是 .） */
static int is_member_tok(int idx)
{
    int i;
    for (i = idx - 1; i >= 0; i--) {
        if (g_toks.a[i].type == T_NEWLINE || g_toks.a[i].type == T_INDENT
            || g_toks.a[i].type == T_DEDENT || g_toks.a[i].type == T_COMMENT) continue;
        return g_toks.a[i].type == T_OP && g_toks.a[i].tlen == 1 && g_toks.a[i].text[0] == '.';
    }
    return 0;
}

static void on_references(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    JV *pos = jget(params, "position");
    int line = jint(jget(pos, "line"), 0);
    int ch = jint(jget(pos, "character"), 0);
    Doc *d = doc_find(uri);
    Tok *t;
    Buf b;
    int i, first = 1;
    if (!d) {
        reply_raw(id, "[]");
        return;
    }
    doc_ensure(d);
    t = tok_at(d, line, ch);
    if (!t || t->type != T_IDENT) {
        reply_raw(id, "[]");
        return;
    }
    buf_init(&b);
    buf_putc(&b, '[');
    for (i = 0; i < g_toks.n; i++) {
        Tok *c = &g_toks.a[i];
        if (!same_name(c, t->text, t->tlen)) continue;
        if (is_member_tok(i)) continue;
        if (!first) buf_putc(&b, ',');
        first = 0;
        put_location(&b, d, c->line, c->col, c->tlen);
    }
    buf_putc(&b, ']');
    reply_raw(id, b.p);
    free(b.p);
}

static void on_document_highlight(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    JV *pos = jget(params, "position");
    int line = jint(jget(pos, "line"), 0);
    int ch = jint(jget(pos, "character"), 0);
    Doc *d = doc_find(uri);
    Tok *t;
    Buf b;
    int i, first = 1;
    if (!d) {
        reply_raw(id, "[]");
        return;
    }
    doc_ensure(d);
    t = tok_at(d, line, ch);
    if (!t || t->type != T_IDENT) {
        reply_raw(id, "[]");
        return;
    }
    buf_init(&b);
    buf_putc(&b, '[');
    for (i = 0; i < g_toks.n; i++) {
        Tok *c = &g_toks.a[i];
        if (!same_name(c, t->text, t->tlen)) continue;
        if (!first) buf_putc(&b, ',');
        first = 0;
        buf_puts(&b, "{\"range\":");
        put_range(&b, d, c->line, c->col, c->tlen);
        buf_puts(&b, ",\"kind\":1}");
    }
    buf_putc(&b, ']');
    reply_raw(id, b.p);
    free(b.p);
}

static void on_prepare_rename(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    JV *pos = jget(params, "position");
    int line = jint(jget(pos, "line"), 0);
    int ch = jint(jget(pos, "character"), 0);
    Doc *d = doc_find(uri);
    Tok *t;
    Buf b;
    if (!d) {
        reply_raw(id, "null");
        return;
    }
    doc_ensure(d);
    t = tok_at(d, line, ch);
    if (!t || t->type != T_IDENT) {
        reply_raw(id, "null");
        return;
    }
    buf_init(&b);
    buf_puts(&b, "{\"range\":");
    put_range(&b, d, t->line, t->col, t->tlen);
    buf_puts(&b, ",\"placeholder\":");
    buf_json(&b, t->text, t->tlen);
    buf_puts(&b, "}");
    reply_raw(id, b.p);
    free(b.p);
}

static void on_rename(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    JV *pos = jget(params, "position");
    int line = jint(jget(pos, "line"), 0);
    int ch = jint(jget(pos, "character"), 0);
    const char *newName = jstr(jget(params, "newName"));
    Doc *d = doc_find(uri);
    Tok *t;
    Buf b;
    int i, first = 1, count = 0;
    if (!d || !newName[0]) {
        reply_raw(id, "null");
        return;
    }
    doc_ensure(d);
    t = tok_at(d, line, ch);
    if (!t || t->type != T_IDENT) {
        reply_raw(id, "null");
        return;
    }
    buf_init(&b);
    buf_puts(&b, "{\"changes\":{");
    buf_json(&b, d->uri, (int)strlen(d->uri));
    buf_puts(&b, ":[");
    for (i = 0; i < g_toks.n; i++) {
        Tok *c = &g_toks.a[i];
        if (!same_name(c, t->text, t->tlen)) continue;
        if (is_member_tok(i)) continue;
        if (!first) buf_putc(&b, ',');
        first = 0;
        count++;
        buf_puts(&b, "{\"range\":");
        put_range(&b, d, c->line, c->col, c->tlen);
        buf_puts(&b, ",\"newText\":");
        buf_json(&b, newName, (int)strlen(newName));
        buf_puts(&b, "}");
    }
    buf_puts(&b, "]}}");
    reply_raw(id, b.p);
    free(b.p);
    (void)count;
}

/* 格式化：行尾空白清理 + Tab 展开（不重排语义，避免破坏用户代码） */
static void on_formatting(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    Doc *d = doc_find(uri);
    Buf out;
    int i;
    int changed = 0;
    if (!d) {
        reply_raw(id, "null");
        return;
    }
    doc_ensure(d);
    buf_init(&out);
    for (i = 0; i <= d->len; i++) {
        char c = (i < d->len) ? d->text[i] : '\n';
        if (c == '\n') {
            /* 去掉刚写入的行尾空白 */
            while (out.len > 0 && (out.p[out.len - 1] == ' ' || out.p[out.len - 1] == '\t')) {
                out.len--;
                out.p[out.len] = 0;
                changed = 1;
            }
            if (i < d->len) buf_putc(&out, '\n');
        } else if (c == '\t') {
            /* 只展开前导缩进里的 Tab */
            int at_lead = 1;
            int k = out.len;
            while (k > 0 && out.p[k - 1] != '\n') {
                if (out.p[k - 1] != ' ' && out.p[k - 1] != '\t') { at_lead = 0; break; }
                k--;
            }
            if (at_lead) {
                buf_puts(&out, "    ");
                changed = 1;
            } else {
                buf_putc(&out, '\t');
            }
        } else {
            buf_putc(&out, c);
        }
    }
    if (!changed) {
        free(out.p);
        reply_raw(id, "[]");
        return;
    }
    {
        Buf b;
        buf_init(&b);
        buf_putc(&b, '[');
        buf_puts(&b, "{\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":");
        buf_puti(&b, b2u16(d->text, d->len) >= 0 ? 0 : 0); /* 占位，下面重写 */
        b.len = 0;
        b.p[0] = 0;
        buf_putc(&b, '[');
        buf_puts(&b, "{\"range\":{\"start\":{\"line\":0,\"character\":0},\"end\":{\"line\":");
        {
            int lines = 0, lastlen = 0, k;
            for (k = 0; k < d->len; k++) if (d->text[k] == '\n') lines++;
            for (k = d->len - 1; k >= 0 && d->text[k] != '\n'; k--) lastlen++;
            buf_puti(&b, lines);
            buf_puts(&b, ",\"character\":");
            buf_puti(&b, b2u16(d->text + d->len - lastlen, lastlen));
            (void)lastlen;
        }
        buf_puts(&b, "}},\"newText\":");
        buf_json(&b, out.p, out.len);
        buf_puts(&b, "}]");
        reply_raw(id, b.p);
        free(b.p);
    }
    free(out.p);
}

/* 折叠区间：按前导空白深度 + 花括号配对 */
static void on_folding(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    Doc *d = doc_find(uri);
    Buf b;
    int i, line = 0, first = 1;
    int stack[256];
    int stackLine[256];
    int sp = 0;
    if (!d) {
        reply_raw(id, "[]");
        return;
    }
    doc_ensure(d);
    buf_init(&b);
    buf_putc(&b, '[');
    for (i = 0; i <= d->len; i++) {
        int is_end = (i == d->len) || (d->text[i] == '\n');
        if (is_end) {
            /* 处理完一行 */
            int indent = 0, k;
            const char *ls = line_start(d, line + 1);
            int n = 0;
            int blank = 1;
            while (ls + n < d->text + d->len && ls[n] != '\n') {
                if (ls[n] == ' ') {
                    if (blank) indent++;
                } else if (ls[n] == '\t') {
                    if (blank) indent += 4;
                } else if (ls[n] != '\r') {
                    blank = 0;
                }
                n++;
            }
            if (!blank) {
                while (sp > 0 && indent <= stack[sp - 1]) {
                    sp--;
                    if (line - stackLine[sp] >= 2) {
                        if (!first) buf_putc(&b, ',');
                        first = 0;
                        buf_puts(&b, "{\"startLine\":");
                        buf_puti(&b, stackLine[sp]);
                        buf_puts(&b, ",\"endLine\":");
                        buf_puti(&b, line - 1);
                        buf_puts(&b, "}");
                    }
                }
                if (sp < 256) {
                    stack[sp] = indent;
                    stackLine[sp] = line;
                    sp++;
                }
            }
            line++;
            if (i == d->len) break;
        }
    }
    /* 收尾：剩余区间 */
    while (sp > 0) {
        sp--;
        if (line - 1 - stackLine[sp] >= 2) {
            if (!first) buf_putc(&b, ',');
            first = 0;
            buf_puts(&b, "{\"startLine\":");
            buf_puti(&b, stackLine[sp]);
            buf_puts(&b, ",\"endLine\":");
            buf_puti(&b, line - 1);
            buf_puts(&b, "}");
        }
    }
    buf_putc(&b, ']');
    reply_raw(id, b.p);
    free(b.p);
}

/* 语义高亮：type 索引对应 initialize 里的 legend */
static void on_semantic_tokens(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    Doc *d = doc_find(uri);
    Buf b;
    int i, first = 1;
    int prevLine = 0, prevCh = 0;
    if (!d) {
        reply_raw(id, "{\"data\":[]}");
        return;
    }
    doc_ensure(d);
    buf_init(&b);
    buf_puts(&b, "{\"data\":[");
    for (i = 0; i < g_toks.n; i++) {
        Tok *t = &g_toks.a[i];
        int type = -1;
        int l0, c0, ln;
        if (t->type == T_NEWLINE || t->type == T_INDENT || t->type == T_DEDENT
            || t->type == T_EOF || t->tlen == 0) continue;
        if (t->type == T_KEYWORD) type = 0;
        else if (t->type == T_COMMENT) type = 5;
        else if (t->type == T_STRING) type = 6;
        else if (t->type == T_NUMBER) type = 7;
        else if (t->type == T_IDENT) {
            Sym *s;
            if (is_member_tok(i)) {
                type = 8; /* property */
            } else {
                s = sym_of(t->text, t->tlen);
                if (s) {
                    type = (s->kind == 1) ? 1 : (s->kind == 2 ? 4
                             : (s->kind == 3 ? 3 : 2));
                } else if (in_list(g_builtins, t->text, t->tlen)) {
                    type = 1;
                } else {
                    type = 2;
                }
            }
        }
        if (type < 0) continue;
        l0 = t->line - 1;
        if (l0 < 0) l0 = 0;
        c0 = tok_u16(d, t);
        ln = b2u16(t->text, t->tlen);
        if (ln <= 0) ln = 1;
        if (!first) buf_putc(&b, ',');
        first = 0;
        if (l0 == prevLine) {
            buf_puti(&b, 0);
            buf_putc(&b, ',');
            buf_puti(&b, c0 - prevCh);
        } else {
            buf_puti(&b, l0 - prevLine);
            buf_putc(&b, ',');
            buf_puti(&b, c0);
        }
        buf_putc(&b, ',');
        buf_puti(&b, ln);
        buf_putc(&b, ',');
        buf_puti(&b, type);
        buf_puts(&b, ",0");
        prevLine = l0;
        prevCh = c0;
    }
    buf_puts(&b, "]}");
    reply_raw(id, b.p);
    free(b.p);
}

/* ================= 主循环 ================= */

/* ================= workspaceSymbol / signatureHelp ================= */

static int node_lsp_kind(Node *n)
{
    if (strcmp(n->kind, "def") == 0) return 12;
    if (strcmp(n->kind, "class") == 0) return 5;
    if (strcmp(n->kind, "var") == 0) return 13;
    if (strcmp(n->kind, "const") == 0) return 14;
    if (strcmp(n->kind, "exception") == 0) return 23;
    if (strcmp(n->kind, "import") == 0) return 9;
    return -1;
}

static int name_has_query(const char *name, const char *q, int qlen)
{
    int nlen, i;
    if (qlen <= 0) return 1;
    if (!name) return 0;
    nlen = (int)strlen(name);
    if (qlen > nlen) return 0;
    for (i = 0; i + qlen <= nlen; i++) {
        if (memcmp(name + i, q, qlen) == 0) return 1;
    }
    return 0;
}

static void on_workspace_symbol(JV *id, JV *params)
{
    const char *q = jstr(jget(params, "query"));
    int qlen = q ? (int)strlen(q) : 0;
    Buf b;
    int di, first = 1;
    buf_init(&b);
    buf_putc(&b, '[');
    for (di = 0; di < MAXDOC; di++) {
        Doc *d = &g_docs[di];
        int i;
        if (!d->used) continue;
        doc_ensure(d);
        if (!d->ast) continue;
        for (i = 0; i < d->ast->nk; i++) {
            Node *n = d->ast->kid[i];
            int kind = node_lsp_kind(n);
            if (kind < 0 || !n->name) continue;
            if (!name_has_query(n->name, q, qlen)) continue;
            if (!first) buf_putc(&b, ',');
            first = 0;
            buf_puts(&b, "{\"name\":");
            buf_json(&b, n->name, (int)strlen(n->name));
            buf_puts(&b, ",\"kind\":");
            buf_puti(&b, kind);
            buf_puts(&b, ",\"location\":{\"uri\":");
            buf_json(&b, d->uri, (int)strlen(d->uri));
            buf_puts(&b, ",\"range\":");
            put_range(&b, d, n->line, n->col, (int)strlen(n->name));
            buf_puts(&b, "}}");
        }
    }
    buf_putc(&b, ']');
    reply_raw(id, b.p);
    free(b.p);
}

static Node *def_params(Node *def)
{
    int j;
    for (j = 0; j < def->nk; j++) {
        if (strcmp(def->kid[j]->kind, "params") == 0) return def->kid[j];
    }
    return 0;
}

static void on_signature_help(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    JV *pos = jget(params, "position");
    int line = jint(jget(pos, "line"), 0);
    int ch = jint(jget(pos, "character"), 0);
    Doc *d = doc_find(uri);
    Tok *t;
    int idx, k, i, depth = 0, nameIdx = -1, active = 0, dd = 0;
    Node *def, *p;
    Buf b, lb;
    if (!d) { reply_raw(id, "null"); return; }
    doc_ensure(d);
    idx = tok_index_before(d, line, ch);
    if (idx < 0) { reply_raw(id, "null"); return; }
    t = &g_toks.a[idx];
    (void)t;

    /* 从光标往回找未闭合的左括号 */
    for (k = idx; k >= 0; k--) {
        Tok *c = &g_toks.a[k];
        if (c->type != T_OP || c->tlen != 1) continue;
        if (c->text[0] == ')') depth++;
        else if (c->text[0] == '(') {
            if (depth == 0) break;
            depth--;
        }
    }
    if (k < 0) { reply_raw(id, "null"); return; }

    /* 左括号前的标识符即被调函数名 */
    for (i = k - 1; i >= 0; i--) {
        Tok *c = &g_toks.a[i];
        if (c->type == T_IDENT) { nameIdx = i; break; }
        if (c->type == T_NEWLINE) break;
        if (c->type == T_OP && c->tlen == 1
            && (c->text[0] == '=' || c->text[0] == ';' || c->text[0] == '}'
                || c->text[0] == '(')) break;
    }
    if (nameIdx < 0) { reply_raw(id, "null"); return; }
    def = def_of(g_toks.a[nameIdx].text, g_toks.a[nameIdx].tlen);
    if (!def) { reply_raw(id, "null"); return; }

    /* 当前参数序号：只数第一层的逗号 */
    for (i = k + 1; i < idx; i++) {
        Tok *c = &g_toks.a[i];
        if (c->type != T_OP || c->tlen != 1) continue;
        if (c->text[0] == '(' || c->text[0] == '[' || c->text[0] == '{') dd++;
        else if (c->text[0] == ')' || c->text[0] == ']' || c->text[0] == '}') dd--;
        else if (c->text[0] == ',' && dd == 0) active++;
    }

    p = def_params(def);
    buf_init(&b);
    buf_puts(&b, "{\"signatures\":[{\"label\":");
    buf_init(&lb);
    buf_put(&lb, g_toks.a[nameIdx].text, g_toks.a[nameIdx].tlen);
    buf_putc(&lb, '(');
    if (p) {
        int j, firstP = 1;
        for (j = 0; j < p->nk; j++) {
            Node *q = p->kid[j];
            if (strcmp(q->kind, "param") != 0 || !q->name) continue;
            if (!firstP) buf_puts(&lb, ", ");
            firstP = 0;
            buf_puts(&lb, q->name);
        }
    }
    buf_putc(&lb, ')');
    buf_json(&b, lb.p, lb.len);
    free(lb.p);
    buf_puts(&b, ",\"parameters\":[");
    if (p) {
        int j, firstP = 1;
        for (j = 0; j < p->nk; j++) {
            Node *q = p->kid[j];
            if (strcmp(q->kind, "param") != 0 || !q->name) continue;
            if (!firstP) buf_putc(&b, ',');
            firstP = 0;
            buf_puts(&b, "{\"label\":");
            buf_json(&b, q->name, (int)strlen(q->name));
            buf_putc(&b, '}');
        }
    }
    buf_puts(&b, "],\"activeParameter\":");
    buf_puti(&b, active);
    buf_puts(&b, "}],\"activeSignature\":0}");
    reply_raw(id, b.p);
    free(b.p);
}

/* 实参名内联提示：f(1, 2) 显示成 f(a: 1, b: 2) */
typedef struct {
    int l0, c0;
    char label[80];
} Hint;

static int hint_cmp(const void *a, const void *b)
{
    const Hint *x = (const Hint *)a;
    const Hint *y = (const Hint *)b;
    if (x->l0 != y->l0) return x->l0 - y->l0;
    return x->c0 - y->c0;
}

static void on_inlay_hint(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    Doc *d = doc_find(uri);
    Buf b;
    Hint *hs;
    int nh = 0, caph = 512, i;
    if (!d) { reply_raw(id, "[]"); return; }
    doc_ensure(d);
    hs = (Hint *)malloc(sizeof(Hint) * caph);
    for (i = 0; i + 1 < g_toks.n; i++) {
        Tok *t = &g_toks.a[i];
        Tok *nx = &g_toks.a[i + 1];
        Node *def, *p;
        int argToks[64], narg = 0, k, depth = 0, expectStart = 1, pi = 0, j;
        if (t->type != T_IDENT) continue;
        if (!(nx->type == T_OP && nx->tlen == 1 && nx->text[0] == '(')) continue;
        if (i > 0) {
            Tok *pv = &g_toks.a[i - 1];
            if (pv->type == T_OP && pv->tlen == 1
                && (pv->text[0] == '.' || pv->text[0] == '@')) continue;
            if (pv->type == T_KEYWORD && kw_is(pv, "def")) continue;
        }
        def = def_of(t->text, t->tlen);
        if (!def) continue;
        p = def_params(def);
        if (!p) continue;
        /* 收集第一层实参的起始 token */
        for (k = i + 2; k < g_toks.n && narg < 64; k++) {
            Tok *c = &g_toks.a[k];
            if (c->type == T_NEWLINE || c->type == T_COMMENT) continue;
            if (c->type == T_OP && c->tlen == 1) {
                char ch = c->text[0];
                if (ch == '(' || ch == '[' || ch == '{') {
                    if (depth == 0 && expectStart) { argToks[narg++] = k; expectStart = 0; }
                    depth++;
                    continue;
                }
                if (ch == ')' || ch == ']' || ch == '}') {
                    if (depth == 0) break;
                    depth--;
                    continue;
                }
                if (ch == ',' && depth == 0) { expectStart = 1; continue; }
            }
            if (depth == 0 && expectStart) { argToks[narg++] = k; expectStart = 0; }
        }
        for (j = 0; j < narg; j++) {
            Node *q = 0;
            int mm;
            for (mm = pi; mm < p->nk; mm++) {
                if (strcmp(p->kid[mm]->kind, "param") == 0 && p->kid[mm]->name) {
                    q = p->kid[mm];
                    pi = mm + 1;
                    break;
                }
            }
            if (!q) break;
            if (nh >= caph) {
                caph *= 2;
                hs = (Hint *)realloc(hs, sizeof(Hint) * caph);
            }
            {
                Tok *at = &g_toks.a[argToks[j]];
                int l0 = at->line - 1;
                int c0 = b2u16(line_start(d, at->line), at->col - 1);
                if (l0 < 0) l0 = 0;
                if (c0 < 0) c0 = 0;
                hs[nh].l0 = l0;
                hs[nh].c0 = c0;
                snprintf(hs[nh].label, sizeof hs[nh].label, "%.60s:", q->name);
                nh++;
            }
        }
    }
    qsort(hs, nh, sizeof(Hint), hint_cmp);
    buf_init(&b);
    buf_putc(&b, '[');
    for (i = 0; i < nh; i++) {
        if (i) buf_putc(&b, ',');
        buf_puts(&b, "{\"position\":{\"line\":");
        buf_puti(&b, hs[i].l0);
        buf_puts(&b, ",\"character\":");
        buf_puti(&b, hs[i].c0);
        buf_puts(&b, "},\"label\":");
        buf_json(&b, hs[i].label, (int)strlen(hs[i].label));
        buf_puts(&b, ",\"kind\":2,\"paddingRight\":true}");
    }
    buf_putc(&b, ']');
    reply_raw(id, b.p);
    free(b.p);
    free(hs);
}

/* 快速修复：把未使用变量重命名为 _name，表示有意保留 */
static void on_code_action(JV *id, JV *params)
{
    const char *uri = jstr(jget(jget(params, "textDocument"), "uri"));
    JV *ctx = jget(params, "context");
    JV *diags = jget(ctx, "diagnostics");
    Doc *d = doc_find(uri);
    Buf b;
    int i, first = 1;
    if (!d) { reply_raw(id, "[]"); return; }
    doc_ensure(d);
    buf_init(&b);
    buf_putc(&b, '[');
    if (diags && diags->t == 5) {
        for (i = 0; i < diags->nit; i++) {
            JV *dg = diags->it[i];
            const char *msg = jstr(jget(dg, "message"));
            JV *st = jget(jget(dg, "range"), "start");
            int line = jint(jget(st, "line"), 0);
            int ch = jint(jget(st, "character"), 0);
            Tok *t;
            if (!msg || !strstr(msg, "未被使用")) continue;
            t = tok_at(d, line, ch);
            if (!t || t->type != T_IDENT) continue;
            if (!first) buf_putc(&b, ',');
            first = 0;
            buf_puts(&b, "{\"title\":\"标记为有意保留（加下划线前缀）\",\"kind\":\"quickfix\",\"edit\":{\"changes\":{");
            buf_json(&b, uri, (int)strlen(uri));
            buf_puts(&b, ":[{\"range\":");
            put_range(&b, d, t->line, t->col, t->tlen);
            buf_puts(&b, ",\"newText\":\"_");
            buf_put(&b, t->text, t->tlen);
            buf_puts(&b, "\"}]}}}");
        }
    }
    buf_putc(&b, ']');
    reply_raw(id, b.p);
    free(b.p);
}

int main(void)
{
    Buf body;
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    buf_init(&body);

    for (;;) {
        JV *msg, *id, *method, *params;
        const char *m;
        if (!read_msg(&body)) break;
        if (body.len <= 0) break;
        msg = jparse(body.p, body.len);
        if (!msg) continue;
        id = jget(msg, "id");
        method = jget(msg, "method");
        params = jget(msg, "params");
        m = jstr(method);

        if (strcmp(m, "initialize") == 0) on_initialize(id);
        else if (strcmp(m, "initialized") == 0) { /* 无需处理 */ }
        else if (strcmp(m, "shutdown") == 0) reply_raw(id, "null");
        else if (strcmp(m, "exit") == 0) break;
        else if (strcmp(m, "textDocument/didOpen") == 0) on_did_open(params);
        else if (strcmp(m, "textDocument/didChange") == 0) on_did_change(params);
        else if (strcmp(m, "textDocument/didClose") == 0) on_did_close(params);
        else if (strcmp(m, "textDocument/definition") == 0) on_definition(id, params);
        else if (strcmp(m, "textDocument/references") == 0) on_references(id, params);
        else if (strcmp(m, "textDocument/documentHighlight") == 0) on_document_highlight(id, params);
        else if (strcmp(m, "textDocument/hover") == 0) on_hover(id, params);
        else if (strcmp(m, "textDocument/documentSymbol") == 0) on_document_symbol(id, params);
        else if (strcmp(m, "textDocument/completion") == 0) on_completion(id, params);
        else if (strcmp(m, "textDocument/prepareRename") == 0) on_prepare_rename(id, params);
        else if (strcmp(m, "textDocument/rename") == 0) on_rename(id, params);
        else if (strcmp(m, "textDocument/formatting") == 0) on_formatting(id, params);
        else if (strcmp(m, "textDocument/foldingRange") == 0) on_folding(id, params);
        else if (strcmp(m, "textDocument/semanticTokens/full") == 0) on_semantic_tokens(id, params);
        else if (strcmp(m, "textDocument/signatureHelp") == 0) on_signature_help(id, params);
        else if (strcmp(m, "workspace/symbol") == 0) on_workspace_symbol(id, params);
        else if (strcmp(m, "textDocument/inlayHint") == 0) on_inlay_hint(id, params);
        else if (strcmp(m, "textDocument/codeAction") == 0) on_code_action(id, params);
        else if (strcmp(m, "$/cancelRequest") == 0) { /* 忽略 */ }
        else if (id) reply_raw(id, "null"); /* 未知请求：回 null 而不是报错 */
    }
    return 0;
}