/* front_core.h —— Impor 原生前端内核（词法 + 语法），impor_front 与 impor_lsp 共用。
 * 由 tools/impor_front.c 的前 1341 行切出，编译命令见 docs/原生前端-20261214.md。 */
#ifndef IMPOR_FRONT_CORE_H
#define IMPOR_FRONT_CORE_H
/* tools/impor_front.c — Impor 原生前端（词法 + 语法，输出 JSON）
 *
 * 为什么用 C：
 *   1) imporc 展开 import 是 O(n^2)，50KB 以上的源在 expansions 阶段就 OOM(E1013)；
 *      而这套前端连同输出层约 40KB，做成 .impor 会卡在同一个坑里。
 *   2) fmt / lint / 高亮 / LSP 都需要"每个 token 的确切位置"，C 直接操作字节最稳。
 *   3) tcc 编译，无外部依赖，产出单文件 exe，可被 import 成子进程调用。
 *
 * 与 selfhost/n64_front/n64_lexer.impor 的差别：
 *   - 保留注释（fmt 必须），保留原始 span（重建空白用）
 *   - 不把缩进合成为 { }，另出 INDENT/DEDENT，语法层自己消费
 *
 * 用法：
 *   impor_front --tokens <file>   输出 {"file":..,"tokens":[..]}
 *   impor_front --ast    <file>   输出 {"file":..,"ast":{..},"diagnostics":[..]}
 *
 * 编译：
 *   impor\tcc\win32\x86_64-win32-tcc.exe -o tools\impor_front.exe tools\impor_front.c
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <io.h>
#include <fcntl.h>

/* ---------------- 动态缓冲 ---------------- */

typedef struct {
    char *p;
    int len;
    int cap;
} Buf;

static void buf_init(Buf *b)
{
    b->cap = 256;
    b->len = 0;
    b->p = (char *)malloc(b->cap);
    b->p[0] = 0;
}

static void buf_need(Buf *b, int extra)
{
    if (b->len + extra + 1 > b->cap) {
        int nc = b->cap * 2;
        while (nc < b->len + extra + 1) nc *= 2;
        b->p = (char *)realloc(b->p, nc);
        b->cap = nc;
    }
}

static void buf_put(Buf *b, const char *s, int n)
{
    buf_need(b, n);
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

static void buf_puts(Buf *b, const char *s)
{
    buf_put(b, s, (int)strlen(s));
}

static void buf_putc(Buf *b, char c)
{
    buf_put(b, &c, 1);
}

static void buf_puti(Buf *b, int v)
{
    char t[32];
    sprintf(t, "%d", v);
    buf_puts(b, t);
}

/* JSON 字符串（UTF-8 直出，仅转义必需字符） */
static void buf_json(Buf *b, const char *s, int n)
{
    int i;
    buf_putc(b, '"');
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"') buf_puts(b, "\\\"");
        else if (c == '\\') buf_puts(b, "\\\\");
        else if (c == '\n') buf_puts(b, "\\n");
        else if (c == '\r') buf_puts(b, "\\r");
        else if (c == '\t') buf_puts(b, "\\t");
        else if (c < 0x20) {
            char t[8];
            sprintf(t, "\\u%04x", c);
            buf_puts(b, t);
        } else buf_putc(b, (char)c);
    }
    buf_putc(b, '"');
}

/* ---------------- token ---------------- */

enum {
    T_IDENT = 1,
    T_KEYWORD,
    T_NUMBER,
    T_STRING,
    T_OP,
    T_NEWLINE,
    T_INDENT,
    T_DEDENT,
    T_COMMENT,
    T_EOF
};

typedef struct {
    int type;
    char *text;     /* 原始片段 */
    int tlen;
    char *val;      /* 规范值：字符串为反转义后，其余同 text */
    int vlen;
    int line;
    int col;
    int start;
    int end;
} Tok;

typedef struct {
    Tok *a;
    int n;
    int cap;
} Toks;

static Toks g_toks;

static void toks_push(int type, const char *text, int tlen,
                      const char *val, int vlen,
                      int line, int col, int start, int end)
{
    Tok *t;
    if (g_toks.n >= g_toks.cap) {
        g_toks.cap = g_toks.cap ? g_toks.cap * 2 : 512;
        g_toks.a = (Tok *)realloc(g_toks.a, sizeof(Tok) * g_toks.cap);
    }
    t = &g_toks.a[g_toks.n++];
    t->type = type;
    t->text = (char *)malloc(tlen + 1);
    memcpy(t->text, text, tlen);
    t->text[tlen] = 0;
    t->tlen = tlen;
    t->val = (char *)malloc(vlen + 1);
    if (vlen > 0) memcpy(t->val, val, vlen);
    t->val[vlen] = 0;
    t->vlen = vlen;
    t->line = line;
    t->col = col;
    t->start = start;
    t->end = end;
}

static const char *tok_type_name(int t)
{
    switch (t) {
    case T_IDENT:   return "ident";
    case T_KEYWORD: return "keyword";
    case T_NUMBER:  return "number";
    case T_STRING:  return "string";
    case T_OP:      return "op";
    case T_NEWLINE: return "newline";
    case T_INDENT:  return "indent";
    case T_DEDENT:  return "dedent";
    case T_COMMENT: return "comment";
    case T_EOF:     return "eof";
    }
    return "?";
}

/* ---------------- 关键字表 ---------------- */

static const char *g_kw[] = {
    "if", "else", "elseif", "elif", "while", "for", "until", "in",
    "def", "var", "set", "const", "return", "break", "continue",
    "true", "false", "nil", "null", "none",
    "and", "or", "not", "have",
    "import", "export", "as", "from", "use",
    "try", "catch", "finally", "raise", "exception", "assert",
    "class", "new", "super", "struct", "enum", "match", "case", "default", "switch",
    "nonlocal", "global", "exit", "cls",
    "interface", "implements", "abstract", "override", "sealed",
    "public", "private", "protected", "namespace", "with", "yield",
    "static", "readonly", "this", "defer", "async", "await", "final",
    "print", "asm",
    0
};

static int is_keyword(const char *s, int n)
{
    int i;
    for (i = 0; g_kw[i]; i++) {
        if ((int)strlen(g_kw[i]) == n && memcmp(g_kw[i], s, n) == 0) return 1;
    }
    return 0;
}

/* ---------------- 字符分类 ---------------- */

static int is_digit(int c) { return c >= '0' && c <= '9'; }

static int is_alpha(int c)
{
    if (c >= 'a' && c <= 'z') return 1;
    if (c >= 'A' && c <= 'Z') return 1;
    if (c == '_') return 1;
    if (c >= 0x80) return 1;    /* 允许中文等 UTF-8 标识符 */
    return 0;
}

static int is_id_cont(int c) { return is_alpha(c) || is_digit(c); }

/* ---------------- 词法 ---------------- */

static const char *g_src;
static int g_len;
static int g_pos;
static int g_line;
static int g_col;

static int cur(void) { return g_pos < g_len ? (unsigned char)g_src[g_pos] : -1; }
static int peek(int k) { return g_pos + k < g_len ? (unsigned char)g_src[g_pos + k] : -1; }

static void adv(void)
{
    if (g_pos < g_len) {
        if (g_src[g_pos] == '\n') {
            g_line++;
            g_col = 1;
        } else {
            g_col++;
        }
        g_pos++;
    }
}

static void adv_n(int n)
{
    while (n-- > 0) adv();
}

/* 双字符运算符 */
static const char *g_op2[] = {
    "==", "!=", ">=", "<=", "+=", "-=", "*=", "/=", "%=",
    "|>", "..", "->", "++", "--", "&&", "||", "<>", ":=", "//",
    0
};

/* 单字符运算符 */
static const char *g_op1 = "+-*/%<>()=:,[]{}!?.;&|~^@";

static int match_op2(void)
{
    int i;
    for (i = 0; g_op2[i]; i++) {
        if (memcmp(g_src + g_pos, g_op2[i], 2) == 0) return i;
    }
    return -1;
}

/* 缩进栈 */
#define MAXIND 64
static int g_inds[MAXIND];
static int g_nind;

static void push_indent(int amount)
{
    if (g_nind >= MAXIND) return;
    g_inds[g_nind++] = amount;
}

static void apply_indent(int amount, int line, int col, int pos)
{
    if (g_nind == 0) {
        push_indent(amount);
        return;
    }
    if (amount > g_inds[g_nind - 1]) {
        push_indent(amount);
        toks_push(T_INDENT, "", 0, "", 0, line, col, pos, pos);
        return;
    }
    while (g_nind > 0 && amount < g_inds[g_nind - 1]) {
        g_nind--;
        toks_push(T_DEDENT, "", 0, "", 0, line, col, pos, pos);
    }
    if (g_nind == 0) push_indent(amount);
    else if (amount > g_inds[g_nind - 1]) push_indent(amount);
}

/* 字符串转义还原 */
static int unescape(const char *s, int n, char *out, int cap)
{
    int i = 0, o = 0;
    while (i < n && o < cap - 1) {
        if (s[i] == '\\' && i + 1 < n) {
            char c = s[i + 1];
            if (c == 'n') out[o++] = '\n';
            else if (c == 't') out[o++] = '\t';
            else if (c == 'r') out[o++] = '\r';
            else if (c == '\\') out[o++] = '\\';
            else if (c == '"') out[o++] = '"';
            else if (c == '\'') out[o++] = '\'';
            else if (c == '{') out[o++] = '{';
            else if (c == '}') out[o++] = '}';
            else out[o++] = c;
            i += 2;
        } else {
            out[o++] = s[i++];
        }
    }
    out[o] = 0;
    return o;
}

static void lex_all(void)
{
    int at_bol = 1;

    /* 跳过 UTF-8 BOM */
    if (g_len >= 3 && (unsigned char)g_src[0] == 0xEF
        && (unsigned char)g_src[1] == 0xBB && (unsigned char)g_src[2] == 0xBF) {
        g_pos = 3;
    }

    g_line = 1;
    g_col = 1;
    g_nind = 0;
    push_indent(0);

    while (g_pos < g_len) {
        int c = cur();

        if (at_bol) {
            int ind = 0;
            int sp_start = g_pos;
            int sp_line = g_line;
            int sp_col = g_col;

            while (c == ' ' || c == '\t') {
                if (c == '\t') ind += 4;
                else ind += 1;
                adv();
                c = cur();
            }
            if (g_pos >= g_len) break;

            if (c == '\n') {
                toks_push(T_NEWLINE, "\n", 1, "\n", 1, g_line, g_col, g_pos, g_pos + 1);
                adv();
                continue;
            }
            if (c == '\r') { adv(); continue; }

            /* 注释行：# 或 // */
            if (c == '#' || (c == '/' && peek(1) == '/')) {
                int s = g_pos;
                int ln = g_line, cc = g_col;
                while (g_pos < g_len && cur() != '\n') adv();
                toks_push(T_COMMENT, g_src + s, g_pos - s, g_src + s, g_pos - s,
                          ln, cc, s, g_pos);
                if (cur() == '\n') {
                    toks_push(T_NEWLINE, "\n", 1, "\n", 1, g_line, g_col, g_pos, g_pos + 1);
                    adv();
                }
                continue;
            }

            /* 头部 pragma：important<<... 整行忽略 */
            if (c == 'i' && g_pos + 9 <= g_len && memcmp(g_src + g_pos, "important", 9) == 0) {
                int q = g_pos + 9;
                while (q < g_len && (g_src[q] == ' ' || g_src[q] == '\t')) q++;
                if (q + 1 < g_len && g_src[q] == '<' && g_src[q + 1] == '<') {
                    while (g_pos < g_len && cur() != '\n') adv();
                    continue;
                }
            }

            (void)sp_start; (void)sp_line; (void)sp_col;
            apply_indent(ind, g_line, g_col, g_pos);
            at_bol = 0;
            continue;
        }

        if (c == ' ' || c == '\t' || c == '\r') { adv(); continue; }

        if (c == '\n') {
            toks_push(T_NEWLINE, "\n", 1, "\n", 1, g_line, g_col, g_pos, g_pos + 1);
            adv();
            at_bol = 1;
            continue;
        }

        /* 行内注释 */
        if (c == '#' || (c == '/' && peek(1) == '/')) {
            int s = g_pos;
            int ln = g_line, cc = g_col;
            while (g_pos < g_len && cur() != '\n') adv();
            toks_push(T_COMMENT, g_src + s, g_pos - s, g_src + s, g_pos - s,
                      ln, cc, s, g_pos);
            continue;
        }

        /* 字符串（双引号或单引号；单引号内可直接写双引号） */
        if (c == '"' || c == '\'') {
            int q = c;
            int s = g_pos;
            int ln = g_line, cc = g_col;
            char tmp[65536];
            int tn = 0;
            adv();
            while (g_pos < g_len) {
                int k = cur();
                if (k == q) { adv(); break; }
                if (k == '\\' && g_pos + 1 < g_len) {
                    if (tn < (int)sizeof(tmp) - 2) {
                        tmp[tn++] = '\\';
                        tmp[tn++] = (char)peek(1);
                    }
                    adv_n(2);
                    continue;
                }
                if (k == '\n') break;
                if (tn < (int)sizeof(tmp) - 1) tmp[tn++] = (char)k;
                adv();
            }
            {
                char out[65536];
                int on = unescape(tmp, tn, out, (int)sizeof(out));
                toks_push(T_STRING, g_src + s, g_pos - s, out, on, ln, cc, s, g_pos);
            }
            continue;
        }

        /* 数字 */
        if (is_digit(c)) {
            int s = g_pos;
            int ln = g_line, cc = g_col;
            while (g_pos < g_len && is_digit(cur())) adv();
            if (cur() == '.' && is_digit(peek(1))) {
                adv();
                while (g_pos < g_len && is_digit(cur())) adv();
            }
            toks_push(T_NUMBER, g_src + s, g_pos - s, g_src + s, g_pos - s,
                      ln, cc, s, g_pos);
            continue;
        }

        /* 标识符 / 关键字 */
        if (is_alpha(c)) {
            int s = g_pos;
            int ln = g_line, cc = g_col;
            while (g_pos < g_len && is_id_cont(cur())) adv();
            {
                int n = g_pos - s;
                int t = is_keyword(g_src + s, n) ? T_KEYWORD : T_IDENT;
                toks_push(t, g_src + s, n, g_src + s, n, ln, cc, s, g_pos);
            }
            continue;
        }

        /* 操作符 */
        {
            int s = g_pos;
            int ln = g_line, cc = g_col;
            int k2 = match_op2();
            if (k2 >= 0) {
                adv_n(2);
                toks_push(T_OP, g_src + s, 2, g_src + s, 2, ln, cc, s, g_pos);
            } else if (strchr(g_op1, (char)c) != 0) {
                adv();
                toks_push(T_OP, g_src + s, 1, g_src + s, 1, ln, cc, s, g_pos);
            } else {
                /* 未知字符：当作单字符 op，保证前进 */
                adv();
                toks_push(T_OP, g_src + s, 1, g_src + s, 1, ln, cc, s, g_pos);
            }
            continue;
        }
    }

    /* 收尾：闭合全部缩进 */
    while (g_nind > 1) {
        g_nind--;
        toks_push(T_DEDENT, "", 0, "", 0, g_line, g_col, g_pos, g_pos);
    }
    toks_push(T_EOF, "", 0, "", 0, g_line, g_col, g_pos, g_pos);
}

/* ---------------- AST ---------------- */

typedef struct Node Node;

struct Node {
    const char *kind;
    char *name;
    char *op;
    char *value;
    int line;
    int col;
    Node **kid;
    int nk;
    int cap;
};

static Node *node_new(const char *kind, int line, int col)
{
    Node *n = (Node *)calloc(1, sizeof(Node));
    n->kind = kind;
    n->line = line;
    n->col = col;
    return n;
}

static void node_add(Node *p, Node *k)
{
    if (!k) return;
    if (p->nk >= p->cap) {
        p->cap = p->cap ? p->cap * 2 : 4;
        p->kid = (Node **)realloc(p->kid, sizeof(Node *) * p->cap);
    }
    p->kid[p->nk++] = k;
}

static Node *node_name(const char *kind, const char *s, int len, int line, int col)
{
    Node *n = node_new(kind, line, col);
    n->name = (char *)malloc(len + 1);
    memcpy(n->name, s, len);
    n->name[len] = 0;
    return n;
}

/* 诊断 */
typedef struct {
    char *msg;
    int line;
    int col;
    int sev;   /* 1 error 2 warning 3 info 4 hint */
} Diag;

static Diag *g_diags;
static int g_ndiag, g_capdiag;

static void diag_sev(const char *msg, int line, int col, int sev)
{
    if (g_ndiag >= g_capdiag) {
        g_capdiag = g_capdiag ? g_capdiag * 2 : 16;
        g_diags = (Diag *)realloc(g_diags, sizeof(Diag) * g_capdiag);
    }
    g_diags[g_ndiag].msg = (char *)malloc((int)strlen(msg) + 1);
    strcpy(g_diags[g_ndiag].msg, msg);
    g_diags[g_ndiag].line = line;
    g_diags[g_ndiag].col = col;
    g_diags[g_ndiag].sev = sev;
    g_ndiag++;
}

static void diag(const char *msg, int line, int col)
{
    diag_sev(msg, line, col, 1);
}

/* ---------------- 语法 ---------------- */

static int g_tp;

static Tok *tk(void) { return &g_toks.a[g_tp < g_toks.n ? g_tp : g_toks.n - 1]; }
static int ttype(void) { return tk()->type; }

static int at_op(const char *s)
{
    Tok *t = tk();
    return t->type == T_OP && t->tlen == (int)strlen(s) && memcmp(t->text, s, t->tlen) == 0;
}

static int at_kw(const char *s)
{
    Tok *t = tk();
    return t->type == T_KEYWORD && t->tlen == (int)strlen(s) && memcmp(t->text, s, t->tlen) == 0;
}

static int at_ident_kw(const char *s)
{
    Tok *t = tk();
    if (t->tlen != (int)strlen(s)) return 0;
    if (t->type != T_KEYWORD && t->type != T_IDENT) return 0;
    return memcmp(t->text, s, t->tlen) == 0;
}

static void next(void) { if (g_tp < g_toks.n - 1) g_tp++; }

static int accept_op(const char *s)
{
    if (at_op(s)) { next(); return 1; }
    return 0;
}

static int accept_kw(const char *s)
{
    if (at_kw(s)) { next(); return 1; }
    return 0;
}

static void skip_nl(void)
{
    while (ttype() == T_NEWLINE || ttype() == T_COMMENT || ttype() == T_INDENT) next();
}

static void skip_soft(void)
{
    while (ttype() == T_NEWLINE || ttype() == T_COMMENT) next();
}

static Node *parse_expr(void);
static Node *parse_block(void);
static Node *parse_stmt(void);
static Node *parse_params(void);

static Node *parse_primary(void)
{
    Tok *t = tk();
    Node *n;

    /* lambda x : expr   /   lambda(a, b): expr（lambda 不是保留字，按标识符识别） */
    if ((ttype() == T_IDENT || ttype() == T_KEYWORD) && tk()->tlen == 6
        && memcmp(tk()->text, "lambda", 6) == 0) {
        Node *ln = node_new("lambda", t->line, t->col);
        next();
        skip_soft();
        if (at_op("(")) {
            next();
            node_add(ln, parse_params());
        } else {
            Node *ps = node_new("params", t->line, t->col);
            int guard = 0;
            while ((ttype() == T_IDENT || ttype() == T_KEYWORD) && guard++ < 32) {
                node_add(ps, node_name("param", tk()->text, tk()->tlen, tk()->line, tk()->col));
                next();
                skip_soft();
                if (!accept_op(",")) break;
                skip_soft();
            }
            node_add(ln, ps);
        }
        skip_soft();
        accept_op(":");
        node_add(ln, parse_expr());
        return ln;
    }

    /* new Name(...) —— 实例化标记，语法上等价于直接调用 */
    if ((ttype() == T_IDENT || ttype() == T_KEYWORD) && tk()->tlen == 3
        && memcmp(tk()->text, "new", 3) == 0) {
        int nx = g_tp + 1;
        if (nx < g_toks.n
            && (g_toks.a[nx].type == T_IDENT || g_toks.a[nx].type == T_KEYWORD)) {
            next();
            skip_soft();
            {
                Node *inner = parse_primary();
                if (at_op("(")) return inner;   /* 交给外层 postfix 处理实参 */
                {
                    Node *c = node_new("call", inner->line, inner->col);
                    node_add(c, inner);
                    node_add(c, node_new("args", inner->line, inner->col));
                    return c;
                }
            }
        }
    }

    if (t->type == T_NUMBER) {
        n = node_new("num", t->line, t->col);
        n->value = (char *)malloc(t->tlen + 1);
        memcpy(n->value, t->text, t->tlen);
        n->value[t->tlen] = 0;
        next();
        return n;
    }
    if (t->type == T_STRING) {
        n = node_new("str", t->line, t->col);
        n->value = (char *)malloc(t->vlen + 1);
        memcpy(n->value, t->val, t->vlen);
        n->value[t->vlen] = 0;
        next();
        return n;
    }
    if (t->type == T_IDENT || t->type == T_KEYWORD) {
        /* 字面量 */
        if (at_kw("true") || at_kw("false") || at_kw("nil")
            || at_kw("null") || at_kw("none")) {
            n = node_new("lit", t->line, t->col);
            n->value = (char *)malloc(t->tlen + 1);
            memcpy(n->value, t->text, t->tlen);
            n->value[t->tlen] = 0;
            next();
            return n;
        }
        n = node_name("id", t->text, t->tlen, t->line, t->col);
        next();
        return n;
    }
    if (accept_op("(")) {
        Node *in = parse_expr();
        Node *g = node_new("group", t->line, t->col);
        node_add(g, in);
        accept_op(")");
        return g;
    }
    if (accept_op("[")) {
        Node *l = node_new("list", t->line, t->col);
        skip_soft();
        while (!at_op("]") && ttype() != T_EOF) {
            while (ttype() == T_NEWLINE || ttype() == T_COMMENT || ttype() == T_INDENT || ttype() == T_DEDENT) next();
            if (at_op("]")) break;
            node_add(l, parse_expr());
            while (ttype() == T_NEWLINE || ttype() == T_COMMENT || ttype() == T_INDENT || ttype() == T_DEDENT) next();
            if (!accept_op(",")) break;
            skip_soft();
        }
        accept_op("]");
        return l;
    }
    if (accept_op("{")) {
        Node *d = node_new("dict", t->line, t->col);
        skip_soft();
        while (!at_op("}") && ttype() != T_EOF) {
            while (ttype() == T_NEWLINE || ttype() == T_COMMENT || ttype() == T_INDENT || ttype() == T_DEDENT) next();
            if (at_op("}")) break;
            node_add(d, parse_expr());
            if (accept_op(":")) node_add(d, parse_expr());
            while (ttype() == T_NEWLINE || ttype() == T_COMMENT || ttype() == T_INDENT || ttype() == T_DEDENT) next();
            if (!accept_op(",")) break;
            skip_soft();
        }
        accept_op("}");
        return d;
    }

    /* 无法识别：不前进会产生死循环，这里强制前进一个 token */
    n = node_new("unknown", t->line, t->col);
    if (t->tlen > 0) {
        n->value = (char *)malloc(t->tlen + 1);
        memcpy(n->value, t->text, t->tlen);
        n->value[t->tlen] = 0;
    }
    next();
    return n;
}

static Node *parse_args(void)
{
    Node *c = node_new("args", tk()->line, tk()->col);
    skip_soft();
    while (!at_op(")") && ttype() != T_EOF) {
        while (ttype() == T_NEWLINE || ttype() == T_COMMENT || ttype() == T_INDENT || ttype() == T_DEDENT) next();
        if (at_op(")")) break;
        node_add(c, parse_expr());
        while (ttype() == T_NEWLINE || ttype() == T_COMMENT || ttype() == T_INDENT || ttype() == T_DEDENT) next();
        if (!accept_op(",")) break;
        while (ttype() == T_NEWLINE || ttype() == T_COMMENT || ttype() == T_INDENT || ttype() == T_DEDENT) next();
    }
    accept_op(")");
    return c;
}

static Node *parse_postfix(void)
{
    Node *e = parse_primary();

    for (;;) {
        if (at_op("(")) {
            Tok *t = tk();
            Node *c = node_new("call", t->line, t->col);
            node_add(c, e);
            next();
            node_add(c, parse_args());
            e = c;
            continue;
        }
        if (at_op("[")) {
            Tok *t = tk();
            Node *ix = node_new("index", t->line, t->col);
            node_add(ix, e);
            next();
            /* 支持切片 a[i] / a[i:j] / a[i:j:k] / a[:j] */
            if (!at_op("]") && !at_op(":")) node_add(ix, parse_expr());
            if (accept_op(":")) {
                if (!at_op("]") && !at_op(":")) node_add(ix, parse_expr());
                if (accept_op(":")) {
                    if (!at_op("]")) node_add(ix, parse_expr());
                }
            }
            accept_op("]");
            e = ix;
            continue;
        }
        if (at_op(".")) {
            Tok *t = tk();
            Node *m = node_new("member", t->line, t->col);
            node_add(m, e);
            next();
            if (ttype() == T_IDENT || ttype() == T_KEYWORD) {
                node_add(m, node_name("id", tk()->text, tk()->tlen, tk()->line, tk()->col));
                next();
            }
            e = m;
            continue;
        }
        if (at_op("++") || at_op("--")) {
            Tok *t = tk();
            Node *u = node_new("post", t->line, t->col);
            u->op = (char *)malloc(t->tlen + 1);
            memcpy(u->op, t->text, t->tlen);
            u->op[t->tlen] = 0;
            node_add(u, e);
            next();
            e = u;
            continue;
        }
        break;
    }
    return e;
}

static Node *parse_unary(void)
{
    Tok *t = tk();
    if (at_op("-") || at_op("!") || at_op("+") || at_op("~")) {
        Node *u = node_new("un", t->line, t->col);
        u->op = (char *)malloc(t->tlen + 1);
        memcpy(u->op, t->text, t->tlen);
        u->op[t->tlen] = 0;
        next();
        node_add(u, parse_unary());
        return u;
    }
    if (at_kw("not")) {
        Node *u = node_new("un", t->line, t->col);
        u->op = (char *)malloc(4);
        strcpy(u->op, "not");
        next();
        node_add(u, parse_unary());
        return u;
    }
    return parse_postfix();
}

static Node *parse_mul(void)
{
    Node *l = parse_unary();
    for (;;) {
        if (at_op("*") || at_op("/") || at_op("%") || at_op("//")) {
            Tok *t = tk();
            Node *b = node_new("bin", t->line, t->col);
            b->op = (char *)malloc(t->tlen + 1);
            memcpy(b->op, t->text, t->tlen);
            b->op[t->tlen] = 0;
            node_add(b, l);
            next();
            node_add(b, parse_unary());
            l = b;
            continue;
        }
        break;
    }
    return l;
}

static Node *parse_add(void)
{
    Node *l = parse_mul();
    for (;;) {
        if (at_op("+") || at_op("-")) {
            Tok *t = tk();
            Node *b = node_new("bin", t->line, t->col);
            b->op = (char *)malloc(2);
            b->op[0] = t->text[0];
            b->op[1] = 0;
            node_add(b, l);
            next();
            node_add(b, parse_mul());
            l = b;
            continue;
        }
        break;
    }
    return l;
}

static Node *parse_cmp(void)
{
    Node *l = parse_add();
    for (;;) {
        /* not in */
        if (at_kw("not")) {
            Tok *nt = tk();
            int save = g_tp;
            next();
            if (at_kw("in")) {
                Node *b = node_new("bin", nt->line, nt->col);
                b->op = (char *)malloc(7);
                memcpy(b->op, "not in", 7);
                node_add(b, l);
                next();
                node_add(b, parse_add());
                l = b;
                continue;
            }
            g_tp = save;
        }
        if (at_op("==") || at_op("!=") || at_op("<") || at_op(">")
            || at_op("<=") || at_op(">=") || at_op("<>")
            || at_kw("have") || at_kw("in")) {
            Tok *t = tk();
            Node *b = node_new("bin", t->line, t->col);
            b->op = (char *)malloc(t->tlen + 1);
            memcpy(b->op, t->text, t->tlen);
            b->op[t->tlen] = 0;
            node_add(b, l);
            next();
            node_add(b, parse_add());
            l = b;
            continue;
        }
        break;
    }
    return l;
}

/* not 的优先级低于比较：not 1 == 2 解析为 not (1 == 2) */
static Node *parse_not(void)
{
    if (at_kw("not")) {
        Tok *t = tk();
        Node *u = node_new("un", t->line, t->col);
        u->op = (char *)malloc(4);
        memcpy(u->op, "not", 4);
        next();
        skip_soft();
        node_add(u, parse_not());
        return u;
    }
    return parse_cmp();
}

static Node *parse_and(void)
{
    Node *l = parse_not();
    while (at_kw("and") || at_op("&&")) {
        Tok *t = tk();
        Node *b = node_new("bin", t->line, t->col);
        b->op = (char *)malloc(t->tlen + 1);
        memcpy(b->op, t->text, t->tlen);
        b->op[t->tlen] = 0;
        node_add(b, l);
        next();
        node_add(b, parse_not());
        l = b;
    }
    return l;
}

static Node *parse_or(void)
{
    Node *l = parse_and();
    while (at_kw("or") || at_op("||")) {
        Tok *t = tk();
        Node *b = node_new("bin", t->line, t->col);
        b->op = (char *)malloc(t->tlen + 1);
        memcpy(b->op, t->text, t->tlen);
        b->op[t->tlen] = 0;
        node_add(b, l);
        next();
        node_add(b, parse_and());
        l = b;
    }
    return l;
}

static Node *parse_expr(void)
{
    Tok *t = tk();
    /* 三元 ? : 简化处理 */
    Node *c = parse_or();
    if (at_op("?")) {
        Node *q = node_new("cond", t->line, t->col);
        node_add(q, c);
        next();
        node_add(q, parse_expr());
        accept_op(":");
        node_add(q, parse_expr());
        return q;
    }
    return c;
}

/* 解析"目标"：id / member / index */
static Node *parse_target(void)
{
    return parse_postfix();
}

static Node *parse_block(void)
{
    Node *b = node_new("block", tk()->line, tk()->col);
    int nl_after_colon = 0, colon_line = tk()->line, colon_col = tk()->col;

    skip_soft();

    /* Python 风格：def f(): 之后跟缩进块 */
    if (at_op(":")) {
        /* 冒号后的行尾换行不属于语句体，必须先吃掉才能看到下一行的 INDENT */
        Tok *ct = tk();
        colon_line = ct->line;
        colon_col = ct->col;
        next();
        if (ttype() == T_NEWLINE) nl_after_colon = 1;
        skip_soft();
    }

    /* 无冒号的缩进块（Impor 支持 if cond 换行 + 缩进）：
       先试探性跳过行尾换行，只有后面确实是 INDENT 才成立，否则回退。 */
    if (ttype() == T_NEWLINE) {
        int save = g_tp;
        while (ttype() == T_NEWLINE || ttype() == T_COMMENT) next();
        if (ttype() != T_INDENT) g_tp = save;
    }

    /* C 风格：{ ... }（花括号块内部的缩进只是排版，不构成块边界） */
    if (at_op("{")) {
        Tok *op = tk();
        next();
        for (;;) {
            while (ttype() == T_NEWLINE || ttype() == T_COMMENT
                   || ttype() == T_INDENT || ttype() == T_DEDENT) next();
            if (at_op("}") || ttype() == T_EOF) break;
            {
                int before = g_tp;
                Node *s = parse_stmt();
                if (s) node_add(b, s);
                if (g_tp == before) next();
            }
            if (at_op(";")) next();
        }
        if (!at_op("}")) diag("未闭合的 {", op->line, op->col);
        accept_op("}");
        return b;
    }

    /* 缩进块 */
    if (ttype() != T_INDENT) {
        if (nl_after_colon) {
            diag("冒号之后应为缩进块", colon_line, colon_col);
        }
        /* 空体：def label()（接口声明中的签名） */
        if (ttype() == T_NEWLINE || ttype() == T_COMMENT || at_op("}")
            || at_op(";") || ttype() == T_DEDENT || ttype() == T_EOF) {
            return b;
        }
        /* 单行体：if a print(1) else print(2) */
        {
            Node *s = parse_stmt();
            if (s) node_add(b, s);
        }
        return b;
    }
    next();

    for (;;) {
        skip_nl();
        if (ttype() == T_DEDENT || ttype() == T_EOF) break;
        {
            int before = g_tp;
            Node *s = parse_stmt();
            if (s) node_add(b, s);
            if (g_tp == before) next();  /* 防死循环 */
        }
    }
    if (ttype() == T_DEDENT) next();
    return b;
}

/* 形参列表 */
static Node *parse_params(void)
{
    Node *p = node_new("params", tk()->line, tk()->col);
    skip_soft();
    while (!at_op(")") && ttype() != T_EOF) {
        if (ttype() == T_IDENT || ttype() == T_KEYWORD) {
            node_add(p, node_name("param", tk()->text, tk()->tlen, tk()->line, tk()->col));
            next();
            /* 形参类型标注：name: int / name: str */
            if (accept_op(":")) {
                while (ttype() == T_IDENT || ttype() == T_KEYWORD
                       || at_op(".") || at_op("[") || at_op("]")) next();
            }
            /* 默认值：name = expr */
            if (accept_op("=")) {
                node_add(p, parse_expr());
            }
        } else if (at_op(",")) {
            next();
            continue;
        } else {
            next();
            continue;
        }
        if (!accept_op(",")) break;
        skip_soft();
    }
    accept_op(")");

    /* 返回类型标注：-> bool */
    if (accept_op("->")) {
        while (ttype() == T_IDENT || ttype() == T_KEYWORD
               || at_op(".") || at_op("[") || at_op("]")) next();
    }
    return p;
}

static Node *parse_if(void)
{
    Tok *t = tk();
    Node *n = node_new("if", t->line, t->col);

    next(); /* if */
    node_add(n, parse_expr());
    node_add(n, parse_block());

    for (;;) {
        skip_nl();
        if (at_kw("elif") || at_kw("elseif")) {
            Node *br = node_new("elif", tk()->line, tk()->col);
            next();
            node_add(br, parse_expr());
            node_add(br, parse_block());
            node_add(n, br);
            continue;
        }
        break;
    }
    skip_nl();
    if (at_kw("else")) {
        Node *br = node_new("else", tk()->line, tk()->col);
        next();
        skip_soft();
        if (at_kw("if")) {
            /* } else if cond { ... } */
            node_add(br, parse_if());
        } else {
            node_add(br, parse_block());
        }
        node_add(n, br);
    }
    return n;
}

static Node *parse_stmt(void)
{
    Tok *t = tk();
    int before = g_tp;

    if (ttype() == T_EOF || ttype() == T_DEDENT) return 0;

    /* abstract / sealed / open 前缀（abstract class / abstract def） */
    while ((ttype() == T_IDENT || ttype() == T_KEYWORD) && tk()->tlen >= 6) {
        int is_pfx = tk()->tlen == 8 && memcmp(tk()->text, "abstract", 8) == 0;
        if (!is_pfx) {
            if (tk()->tlen == 6 && memcmp(tk()->text, "sealed", 6) == 0) is_pfx = 1;
            else if (tk()->tlen == 4 && memcmp(tk()->text, "open", 4) == 0) is_pfx = 1;
        }
        if (!is_pfx) break;
        next();
        skip_soft();
        t = tk();
    }

    /* export 前缀 */
    if (at_kw("export")) {
        next();
        skip_soft();
        {
            Node *inner = parse_stmt();
            Node *ex = node_new("export", t->line, t->col);
            node_add(ex, inner);
            return ex;
        }
    }

    /* var / const */
    if (at_kw("var") || at_kw("const")) {
        int is_const = at_kw("const");
        Node *v;
        next();
        skip_soft();
        if (ttype() != T_IDENT && ttype() != T_KEYWORD) {
            diag("声明后应为标识符", tk()->line, tk()->col);
            return node_new(is_const ? "const" : "var", t->line, t->col);
        }
        v = node_name(is_const ? "const" : "var", tk()->text, tk()->tlen,
                      tk()->line, tk()->col);
        next();
        if (accept_op(":")) {
            /* 类型标注：首个名字记进 op，供运行期做标注语义；随后吃到行尾或 = */
            if ((ttype() == T_IDENT || ttype() == T_KEYWORD) && !v->op) {
                v->op = (char *)malloc(tk()->tlen + 1);
                memcpy(v->op, tk()->text, tk()->tlen);
                v->op[tk()->tlen] = 0;
            }
            while (ttype() != T_NEWLINE && ttype() != T_EOF && !at_op("=")) next();
        }
        if (accept_op("=")) {
            Tok *rt = tk();
            if (ttype() == T_NEWLINE || ttype() == T_EOF || ttype() == T_DEDENT
                || at_op("}") || at_op(";")) {
                diag("= 之后缺少表达式", rt->line, rt->col);
            } else {
                node_add(v, parse_expr());
            }
        }
        return v;
    }

    /* asm { ... } —— 汇编块：整块原样跳过，内部指令不按 Impor 语法解析 */
    if (at_kw("asm") || at_ident_kw("asm")) {
        Node *n = node_new("asm", t->line, t->col);
        next();
        skip_soft();
        if (at_op("{")) {
            int depth = 0;
            while (ttype() != T_EOF) {
                if (at_op("{")) depth++;
                else if (at_op("}")) { depth--; if (depth == 0) { next(); break; } }
                next();
            }
        } else if (ttype() == T_INDENT) {
            int depth = 1;
            next();
            while (ttype() != T_EOF && depth > 0) {
                if (ttype() == T_INDENT) depth++;
                else if (ttype() == T_DEDENT) { depth--; if (depth == 0) { next(); break; } }
                next();
            }
        }
        return n;
    }

    /* set */
    if (at_kw("set")) {
        Node *s = node_new("set", t->line, t->col);
        next();
        node_add(s, parse_target());
        if (accept_op("=")) {
            Tok *rt = tk();
            if (ttype() == T_NEWLINE || ttype() == T_EOF || ttype() == T_DEDENT
                || at_op("}") || at_op(";")) {
                diag("= 之后缺少表达式", rt->line, rt->col);
            } else {
                node_add(s, parse_expr());
            }
        } else {
            diag("set 之后应为 =", tk()->line, tk()->col);
        }
        return s;
    }

    /* def */
    if (at_kw("def")) {
        Node *d;
        next();
        skip_soft();
        if (ttype() != T_IDENT && ttype() != T_KEYWORD) {
            diag("def 之后应为函数名", tk()->line, tk()->col);
            return node_new("def", t->line, t->col);
        }
        d = node_name("def", tk()->text, tk()->tlen, tk()->line, tk()->col);
        next();
        /* 泛型参数：def max2<T>(...) */
        if (at_op("<")) {
            int gdepth = 0;
            while (ttype() != T_EOF) {
                if (at_op("<")) gdepth++;
                else if (at_op(">")) { gdepth--; if (gdepth == 0) { next(); break; } }
                next();
            }
        }
        if (accept_op("(")) node_add(d, parse_params());
        node_add(d, parse_block());
        return d;
    }

    if (at_kw("if")) return parse_if();

    if (at_kw("while")) {
        Node *n = node_new("while", t->line, t->col);
        next();
        node_add(n, parse_expr());
        node_add(n, parse_block());
        return n;
    }

    if (at_kw("for")) {
        Node *n = node_new("for", t->line, t->col);
        next();
        if (ttype() == T_IDENT) {
            node_add(n, node_name("id", tk()->text, tk()->tlen, tk()->line, tk()->col));
            next();
        }
        if (accept_kw("in")) {
            node_add(n, parse_expr());
        }
        node_add(n, parse_block());
        return n;
    }

    if (at_kw("return")) {
        Node *n = node_new("return", t->line, t->col);
        next();
        if (ttype() != T_NEWLINE && ttype() != T_EOF && ttype() != T_DEDENT) {
            node_add(n, parse_expr());
        }
        return n;
    }

    if (at_kw("break")) { next(); return node_new("break", t->line, t->col); }
    if (at_kw("continue")) { next(); return node_new("continue", t->line, t->col); }

    /* import a.b.c as x   /   import "./x" */
    if (at_kw("import")) {
        Node *n = node_new("import", t->line, t->col);
        next();
        if (ttype() == T_STRING) {
            node_add(n, node_new("str", tk()->line, tk()->col));
            n->kid[0]->value = (char *)malloc(tk()->vlen + 1);
            memcpy(n->kid[0]->value, tk()->val, tk()->vlen);
            n->kid[0]->value[tk()->vlen] = 0;
            next();
        } else {
            /* 模块路径 */
            Buf path;
            buf_init(&path);
            while (ttype() == T_IDENT || ttype() == T_KEYWORD || at_op(".")) {
                buf_put(&path, tk()->text, tk()->tlen);
                next();
            }
            n->name = path.p;
        }
        if (accept_kw("as")) {
            if (ttype() == T_IDENT || ttype() == T_KEYWORD) {
                n->value = (char *)malloc(tk()->tlen + 1);
                memcpy(n->value, tk()->text, tk()->tlen);
                n->value[tk()->tlen] = 0;
                next();
            }
        }
        return n;
    }

    if (at_kw("try")) {
        Node *n = node_new("try", t->line, t->col);
        next();
        node_add(n, parse_block());
        for (;;) {
            skip_nl();
            if (!at_kw("catch")) break;
            {
                Node *c = node_new("catch", tk()->line, tk()->col);
                next();
                skip_soft();
                if (at_op("(")) {
                    /* catch (err) / catch (Type err) */
                    next();
                    skip_soft();
                    if (ttype() == T_IDENT || ttype() == T_KEYWORD) {
                        node_add(c, node_name("id", tk()->text, tk()->tlen, tk()->line, tk()->col));
                        next();
                    }
                    skip_soft();
                    if (ttype() == T_IDENT) {
                        node_add(c, node_name("id", tk()->text, tk()->tlen, tk()->line, tk()->col));
                        next();
                    }
                    skip_soft();
                    accept_op(")");
                } else {
                    /* catch AgeError e（类型名 + 变量名）/ catch err */
                    if (ttype() == T_IDENT || ttype() == T_KEYWORD) {
                        node_add(c, node_name("id", tk()->text, tk()->tlen, tk()->line, tk()->col));
                        next();
                    }
                    skip_soft();
                    if (ttype() == T_IDENT) {
                        node_add(c, node_name("id", tk()->text, tk()->tlen, tk()->line, tk()->col));
                        next();
                    }
                }
                node_add(c, parse_block());
                node_add(n, c);
            }
        }
        skip_nl();
        if (at_kw("finally")) {
            Node *f = node_new("finally", tk()->line, tk()->col);
            next();
            node_add(f, parse_block());
            node_add(n, f);
        }
        return n;
    }

    /* exception Name —— 自定义异常声明 */
    if (at_kw("exception")) {
        Node *n = node_new("exception", t->line, t->col);
        next();
        if (ttype() == T_IDENT) {
            n->name = (char *)malloc(tk()->tlen + 1);
            memcpy(n->name, tk()->text, tk()->tlen);
            n->name[tk()->tlen] = 0;
            next();
        }
        return n;
    }

    if (at_kw("class")) {
        Node *n;
        next();
        skip_soft();
        if (ttype() != T_IDENT) return node_new("class", t->line, t->col);
        n = node_name("class", tk()->text, tk()->tlen, tk()->line, tk()->col);
        next();
        /* implements A, B —— 契约声明，运行期不参与实例化 */
        if ((ttype() == T_IDENT || ttype() == T_KEYWORD) && tk()->tlen == 10 && memcmp(tk()->text, "implements", 10) == 0) {
            while (ttype() != T_NEWLINE && ttype() != T_EOF && !at_op("{") && !at_op(":") && !at_op("}")) next();
            while (ttype() == T_NEWLINE) next();
        }
        if (accept_op("(")) {
            if (ttype() == T_IDENT) {
                node_add(n, node_name("id", tk()->text, tk()->tlen, tk()->line, tk()->col));
                next();
            }
            accept_op(")");
        }
        node_add(n, parse_block());
        return n;
    }

    /* raise expr */
    if (at_kw("raise")) {
        Node *n = node_new("raise", t->line, t->col);
        next();
        skip_soft();
        if (ttype() != T_NEWLINE && ttype() != T_EOF && ttype() != T_DEDENT
            && !at_op("}") && !at_op(";"))
            node_add(n, parse_expr());
        return n;
    }

    /* struct Name (base) block */
    if (at_kw("struct")) {
        Node *n;
        next();
        skip_soft();
        if (ttype() != T_IDENT) return node_new("struct", t->line, t->col);
        n = node_name("struct", tk()->text, tk()->tlen, tk()->line, tk()->col);
        next();
        if (accept_op("(")) {
            if (ttype() == T_IDENT) {
                node_add(n, node_name("id", tk()->text, tk()->tlen, tk()->line, tk()->col));
                next();
            }
            accept_op(")");
        }
        node_add(n, parse_block());
        return n;
    }

    /* interface Name block */
    if (at_kw("interface")) {
        Node *n;
        next();
        skip_soft();
        if (ttype() != T_IDENT) return node_new("interface", t->line, t->col);
        n = node_name("interface", tk()->text, tk()->tlen, tk()->line, tk()->col);
        next();
        if (accept_op("(")) {
            if (ttype() == T_IDENT) {
                node_add(n, node_name("id", tk()->text, tk()->tlen, tk()->line, tk()->col));
                next();
            }
            accept_op(")");
        }
        node_add(n, parse_block());
        return n;
    }

    /* enum Name { A, B = 5, C } 或 enum Name + 缩进块 */
    if (at_kw("enum")) {
        Node *n = node_new("enum", t->line, t->col);
        Node *b;
        next();
        skip_soft();
        if (ttype() == T_IDENT) {
            n->name = (char *)malloc(tk()->tlen + 1);
            memcpy(n->name, tk()->text, tk()->tlen);
            n->name[tk()->tlen] = 0;
            next();
        }
        b = node_new("block", t->line, t->col);
        /* 跳过类型标注/基类 */
        if (accept_op(":")) while (ttype() != T_NEWLINE && ttype() != T_EOF && !at_op("{")) next();
        skip_soft();
        if (at_op("{")) {
            next();
            for (;;) {
                while (ttype() == T_NEWLINE || ttype() == T_COMMENT || ttype() == T_INDENT || ttype() == T_DEDENT) next();
                if (at_op("}") || ttype() == T_EOF) break;
                if (ttype() == T_IDENT || ttype() == T_KEYWORD) {
                    Node *v = node_name("var", tk()->text, tk()->tlen, tk()->line, tk()->col);
                    next();
                    if (accept_op("=")) node_add(v, parse_expr());
                    node_add(b, v);
                } else next();
                while (ttype() == T_NEWLINE || ttype() == T_COMMENT || ttype() == T_INDENT || ttype() == T_DEDENT) next();
                accept_op(",");
            }
            accept_op("}");
        } else {
            Node *blk = parse_block();
            int i;
            for (i = 0; i < blk->nk; i++) node_add(b, blk->kid[i]);
        }
        node_add(n, b);
        return n;
    }

    /* match / switch expr —— case pattern / default */
    if (at_kw("match") || at_kw("switch")) {
        Node *n = node_new("match", t->line, t->col);
        next();
        skip_soft();
        node_add(n, parse_expr());
        skip_soft();
        if (at_op("{")) next();
        else {
            while (ttype() == T_NEWLINE || ttype() == T_COMMENT) next();
            if (ttype() == T_INDENT) next();
        }
        for (;;) {
            while (ttype() == T_NEWLINE || ttype() == T_COMMENT) next();
            if (at_op("}") || ttype() == T_DEDENT || ttype() == T_EOF) break;
            if (at_kw("case")) {
                Tok *ct = tk();
                Node *c = node_new("case", ct->line, ct->col);
                next();
                skip_soft();
                node_add(c, parse_expr());
                node_add(c, parse_block());
                node_add(n, c);
                continue;
            }
            if (at_kw("default") || at_kw("else")) {
                Tok *ct = tk();
                Node *c = node_new("default", ct->line, ct->col);
                next();
                node_add(c, parse_block());
                node_add(n, c);
                continue;
            }
            {
                int before = g_tp;
                next();
                if (g_tp == before) break;
            }
        }
        if (at_op("}")) next();
        else if (ttype() == T_DEDENT) next();
        return n;
    }

    /* with expr (as name) block */
    if (at_kw("with")) {
        Node *n = node_new("with", t->line, t->col);
        next();
        skip_soft();
        node_add(n, parse_expr());
        skip_soft();
        if (at_kw("as")) {
            next();
            skip_soft();
            if (ttype() == T_IDENT || ttype() == T_KEYWORD) {
                node_add(n, node_name("id", tk()->text, tk()->tlen, tk()->line, tk()->col));
                next();
            }
        }
        node_add(n, parse_block());
        return n;
    }

    /* 其他声明性关键字：降级为 unknown 结点，但吃到一个块结束，保持结构 */
    if (at_kw("namespace")) {
        const char *kind = ttype() == T_KEYWORD ? "decl" : "decl";
        Node *n = node_new(kind, t->line, t->col);
        n->value = (char *)malloc(t->tlen + 1);
        memcpy(n->value, t->text, t->tlen);
        n->value[t->tlen] = 0;
        next();
        if (ttype() == T_IDENT) {
            n->name = (char *)malloc(tk()->tlen + 1);
            memcpy(n->name, tk()->text, tk()->tlen);
            n->name[tk()->tlen] = 0;
            next();
        }
        node_add(n, parse_block());
        return n;
    }

    /* 表达式语句 */
    {
        Node *e = parse_expr();
        if (at_op("=") || at_op("+=") || at_op("-=") || at_op("*=")
            || at_op("/=") || at_op("%=")) {
            Tok *ot = tk();
            Node *a = node_new("assign", t->line, t->col);
            a->op = (char *)malloc(ot->tlen + 1);
            memcpy(a->op, ot->text, ot->tlen);
            a->op[ot->tlen] = 0;
            node_add(a, e);
            next();
            node_add(a, parse_expr());
            return a;
        }
        if (g_tp == before) next();
        return e;
    }
}

static Node *parse_program(void)
{
    Node *p = node_new("program", 1, 1);
    for (;;) {
        skip_nl();
        if (at_op(";")) { next(); continue; }
        if (ttype() == T_EOF) break;
        {
            int before = g_tp;
            Node *s = parse_stmt();
            if (s) node_add(p, s);
            if (g_tp == before) next();
        }
    }
    return p;
}


#endif /* IMPOR_FRONT_CORE_H */