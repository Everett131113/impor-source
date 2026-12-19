/* imp_parse.c —— 词法分析 + 递归下降 + 直接发射字节码
 *
 * 没有 AST：解析的同时就把指令发出去，跳转靠回填。
 *
 * 顶层语句的值：main 的槽位 0 是「脚本结果」。每条顶层语句把算出来的值存进槽位 0
 * （语句本身没有值就存 nil），最后 RET 把槽位 0 交出去。
 * 于是 `1 + 2` 这种脚本直接得到 3，测试和以后的 REPL 都不用额外包一层。
 */
#include "imp_parse.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imp_obj.h"
#include "imp_int.h"   /* imp_int_from_i64：大整数字面量要在常量池里精确保存 */
#include "imp_diag.h"  /* ImpDiag：错误先成结构，文本由结构渲染 */
#include "imp_catalog.h" /* 码表：消息 → 码/类别/为什么/怎么改 */

/* ================= 记号 ================= */

enum {
    TK_EOF = 0, TK_INT, TK_FLOAT, TK_STR, TK_ID, TK_KW,
    TK_ADD, TK_SUB, TK_MUL, TK_DIV, TK_MOD, TK_FLOORDIV, TK_POW,
    TK_ASSIGN, TK_EQ, TK_NE, TK_LT, TK_LE, TK_GT, TK_GE,
    TK_BAND, TK_BOR, TK_BXOR, TK_BNOT, TK_SHL, TK_SHR,
    TK_LP, TK_RP, TK_LB, TK_RB, TK_LBRACE, TK_RBRACE,
    TK_COMMA, TK_COLON, TK_SEMI, TK_DOT,
    TK_NEWLINE, TK_INDENT, TK_DEDENT,  /* 缩进块：行尾换行 + 行首缩进增减 */
    TK_ARROW,                          /* -> 返回类型注解 */
    TK_ADD_ASSIGN, TK_SUB_ASSIGN, TK_MUL_ASSIGN, TK_DIV_ASSIGN, TK_MOD_ASSIGN, TK_POW_ASSIGN
};

typedef struct {
    int         kind;
    const char *start;
    size_t      len;
    int32_t     ival;
    double      fval;
    uint32_t    line;
    /* 超过 int32 但仍在 int64 里的整数字面量：以前这里直接转成 double，
     * 于是 9223372036854775807 在源头就已经不是精确值了，后面再怎么算都对不回来。
     * i64big=1 时用 i64val 建大整数常量，ival 不用。 */
    int64_t     i64val;
    int         i64big;
} Token;

typedef struct {
    const char *src;
    size_t      len, pos;
    uint32_t    line;
    Token       tok;
    char        err[256];
    char        msg[192];      /* 纯消息（不带「第 N 行：」前缀），给 ImpDiag.what 用 */
    int         failed;
    /* 缩进块用的状态。拷贝整个 Lexer 就能一起回退（解析器里有几处前瞻就是这么干的） */
    int         indent_stack[64];
    int         indent_n;
    int         pending_dedent;
    int         paren_depth;
    int         paren_line[64];   /* 每个未闭合括号是在第几行开的，见 fail() 的行号回指 */
    int         at_bol;
} Lexer;

enum { KW_NONE = 0, KW_VAR, KW_CONST, KW_DEF, KW_IF, KW_ELSE, KW_WHILE, KW_FOR, KW_IN,
       KW_RETURN, KW_BREAK, KW_CONTINUE, KW_TRUE, KW_FALSE, KW_NIL, KW_AND, KW_OR, KW_NOT,
       KW_ELIF, KW_SET, KW_CLASS, KW_NEW, KW_SUPER, KW_ENUM, KW_MATCH, KW_CASE, KW_DEFAULT,
  KW_INTERFACE, KW_ABSTRACT, KW_IMPLEMENTS, KW_LAMBDA,
  KW_TRY, KW_CATCH, KW_FINALLY, KW_RAISE, KW_EXCEPTION, KW_WITH, KW_AS,
  KW_IMPORT, KW_FROM, KW_GLOBAL, KW_NONLOCAL };

static const struct { const char *name; int kw; } g_kws[] = {
    { "var", KW_VAR }, { "const", KW_CONST }, { "readonly", KW_CONST }, { "static", KW_CONST },
      { "def", KW_DEF }, { "if", KW_IF }, { "else", KW_ELSE },
    { "while", KW_WHILE }, { "for", KW_FOR }, { "in", KW_IN }, { "return", KW_RETURN },
    { "break", KW_BREAK }, { "continue", KW_CONTINUE }, { "true", KW_TRUE },
    { "false", KW_FALSE }, { "nil", KW_NIL }, { "null", KW_NIL },
    { "and", KW_AND }, { "or", KW_OR }, { "not", KW_NOT },
    { "elif", KW_ELIF }, { "elseif", KW_ELIF },     /* elseif 是 v3 的旧写法，收敛到 elif */
    { "set", KW_SET },
    { "class", KW_CLASS }, { "new", KW_NEW }, { "super", KW_SUPER },
    { "struct", KW_CLASS },                           /* struct 就是「只有字段的 class」 */
    { "enum", KW_ENUM }, { "switch", KW_MATCH }, { "match", KW_MATCH },
    { "case", KW_CASE }, { "default", KW_DEFAULT },
    { "interface", KW_INTERFACE }, { "abstract", KW_ABSTRACT }, { "implements", KW_IMPLEMENTS },
    { "import", KW_IMPORT }, { "from", KW_FROM },
    { "global", KW_GLOBAL }, { "nonlocal", KW_NONLOCAL },
    { "lambda", KW_LAMBDA },
    { "try", KW_TRY }, { "catch", KW_CATCH }, { "finally", KW_FINALLY },
    { "raise", KW_RAISE }, { "exception", KW_EXCEPTION }, { "with", KW_WITH }, { "as", KW_AS }
};

static void lex_error(Lexer *lx, const char *msg)
{
    if (!lx->failed) {
        snprintf(lx->msg, sizeof(lx->msg), "%s", msg);
        snprintf(lx->err, sizeof(lx->err), "第 %u 行：%s", lx->line, msg);
        lx->failed = 1;
    }
}

static int is_id_start(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c >= 0x80;
}
static int is_id_char(unsigned char c)
{
    return is_id_start(c) || (c >= '0' && c <= '9');
}
static int is_digit(unsigned char c) { return c >= '0' && c <= '9'; }

static int kw_of(const char *s, size_t n)
{
    size_t i;
    for (i = 0; i < sizeof(g_kws) / sizeof(g_kws[0]); i++) {
        if (strlen(g_kws[i].name) == n && memcmp(g_kws[i].name, s, n) == 0) return g_kws[i].kw;
    }
    return KW_NONE;
}

/* 缩进块的行首处理：Impor 的主写法是
 *     def f(x)
 *         return x
 * 行尾补 NEWLINE，行首缩进变深发 INDENT、变浅发 DEDENT（可一次补多个）。
 * 括号/方块/花括号里的换行一律不算缩进，否则多行实参会被误判成块。 */
static int lex_indent_at_bol(Lexer *lx)
{
    const char *s = lx->src;
    size_t n = lx->len;
    Token *t = &lx->tok;
    size_t p;
    int col = 0;

    for (;;) {
        if (!lx->at_bol || lx->paren_depth > 0) return 0;
        p = lx->pos;
        col = 0;
        while (p < n && (s[p] == ' ' || s[p] == '\t')) { col += (s[p] == '\t') ? 4 : 1; p++; }
        if (p >= n) { lx->pos = n; return 0; }
        if (s[p] == '\r' || s[p] == '\n') {              /* 空行：整行吃掉，不参与缩进判定 */
            if (s[p] == '\r' && p + 1 < n && s[p + 1] == '\n') p++;
            lx->pos = p + 1;
            lx->line++;
            continue;
        }
        if (s[p] == '#') {                                /* 只有注释的行同样不影响缩进 */
            while (p < n && s[p] != '\n') p++;
            lx->pos = p;
            continue;
        }
        if (p + 11 < n && memcmp(s + p, "important<<", 11) == 0) {
            /* 文件头标记行：important<<DAY<<english("English"): 整行跳过，
             * 参考实现（impor\ccomp.c）也是这么处理的，它带的是编辑器/链接器元信息。 */
            while (p < n && s[p] != '\n') p++;
            lx->pos = p;
            continue;
        }
        if (p + 1 < n && s[p] == '/' && s[p + 1] == '/') {
            while (p < n && s[p] != '\n') p++;
            lx->pos = p;
            continue;
        }
        if (p + 1 < n && s[p] == '/' && s[p + 1] == '*') {
            p += 2;
            while (p + 1 < n && !(s[p] == '*' && s[p + 1] == '/')) { if (s[p] == '\n') lx->line++; p++; }
            lx->pos = (p + 1 < n) ? p + 2 : n;
            continue;
        }
        lx->pos = p;
        lx->at_bol = 0;
        if (col > lx->indent_stack[lx->indent_n - 1]) {
            if (lx->indent_n < (int)(sizeof(lx->indent_stack) / sizeof(lx->indent_stack[0])))
                lx->indent_stack[lx->indent_n++] = col;
            t->kind = TK_INDENT;
        } else if (col < lx->indent_stack[lx->indent_n - 1]) {
            int emit = 0;
            while (lx->indent_n > 1 && col < lx->indent_stack[lx->indent_n - 1]) { lx->indent_n--; emit++; }
            if (!emit) return 0;                          /* 退到不存在的层级：按同级处理，报错交给语法层 */
            lx->pending_dedent = emit - 1;
            t->kind = TK_DEDENT;
        } else {
            return 0;                                     /* 同级：直接扫这一行的 token */
        }
        t->start = s + lx->pos;
        t->len = 0;
        t->ival = 0;
        t->fval = 0.0;
        t->line = lx->line;
        return 1;
    }
}

static void lex_next(Lexer *lx)
{
    const char *s = lx->src;
    size_t n = lx->len;
    Token *t = &lx->tok;

    if (lx->pending_dedent > 0) {                         /* 一次只补一个 DEDENT */
        lx->pending_dedent--;
        t->kind = TK_DEDENT;
        t->start = s + lx->pos;
        t->len = 0;
        t->ival = 0;
        t->fval = 0.0;
        t->line = lx->line;
        return;
    }

    for (;;) {
        if (lex_indent_at_bol(lx)) return;
        while (lx->pos < n && (s[lx->pos] == ' ' || s[lx->pos] == '\t' || s[lx->pos] == '\r')) lx->pos++;
        if (lx->pos + 1 < n && s[lx->pos] == '/' && s[lx->pos + 1] == '/') {
            while (lx->pos < n && s[lx->pos] != '\n') lx->pos++;
            continue;
        }
        if (lx->pos + 1 < n && s[lx->pos] == '/' && s[lx->pos + 1] == '*') {
            lx->pos += 2;
            while (lx->pos + 1 < n && !(s[lx->pos] == '*' && s[lx->pos + 1] == '/')) {
                if (s[lx->pos] == '\n') lx->line++;
                lx->pos++;
            }
            if (lx->pos + 1 < n) lx->pos += 2;
            else { lx->pos = n; lex_error(lx, "多行注释 /* 没有匹配的 */"); }
            continue;
        }
        if (lx->pos < n && s[lx->pos] == '#') {
            while (lx->pos < n && s[lx->pos] != '\n') lx->pos++;
            continue;
        }
        if (lx->pos < n && s[lx->pos] == '\n') {
            lx->pos++;
            lx->line++;
            if (lx->paren_depth > 0) continue;            /* 括号里换行只是排版 */
            lx->at_bol = 1;
            t->kind = TK_NEWLINE;
            t->start = s + lx->pos;
            t->len = 0;
            t->ival = 0;
            t->fval = 0.0;
            t->line = lx->line;
            return;
        }
        break;
    }

    t->line = lx->line;
    t->start = s + lx->pos;
    t->ival = 0;
    t->fval = 0.0;
    t->i64val = 0;
    t->i64big = 0;
    t->len = 0;

    if (lx->pos >= n) {
        if (lx->indent_n > 1) {                            /* 收尾：把没闭合的缩进逐层退出 */
            lx->indent_n--;
            t->kind = TK_DEDENT;
            t->start = s + lx->pos;
            t->len = 0;
            t->ival = 0;
            t->fval = 0.0;
            t->line = lx->line;
            return;
        }
        t->kind = TK_EOF;
        return;
    }

    /* ---- 数字 ---- */
    if (is_digit((unsigned char)s[lx->pos])) {
        size_t st = lx->pos;
        int isfloat = 0;
        if (s[lx->pos] == '0' && lx->pos + 1 < n && (s[lx->pos + 1] == 'x' || s[lx->pos + 1] == 'X')) {
            int64_t v = 0;
            int overflow = 0;
            lx->pos += 2;
            while (lx->pos < n) {
                unsigned char c = (unsigned char)s[lx->pos];
                int d;
                if (c >= '0' && c <= '9') d = c - '0';
                else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
                else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
                else break;
                if (v > (int64_t)0x07FFFFFFFFFFFFFFLL) overflow = 1;
                v = v * 16 + d;
                lx->pos++;
            }
            t->len = lx->pos - st;
            if (overflow) { t->kind = TK_FLOAT; t->fval = strtod(s + st, NULL); return; }
            if (v <= 2147483647LL) { t->kind = TK_INT; t->ival = (int32_t)v; }
            else { t->kind = TK_INT; t->i64big = 1; t->i64val = v; }
            return;
        }
        while (lx->pos < n && is_digit((unsigned char)s[lx->pos])) lx->pos++;
        if (lx->pos + 1 < n && s[lx->pos] == '.' && is_digit((unsigned char)s[lx->pos + 1])) {
            isfloat = 1;
            lx->pos++;
            while (lx->pos < n && is_digit((unsigned char)s[lx->pos])) lx->pos++;
        }
        if (lx->pos < n && (s[lx->pos] == 'e' || s[lx->pos] == 'E')) {
            size_t save = lx->pos;
            lx->pos++;
            if (lx->pos < n && (s[lx->pos] == '+' || s[lx->pos] == '-')) lx->pos++;
            if (lx->pos < n && is_digit((unsigned char)s[lx->pos])) {
                isfloat = 1;
                while (lx->pos < n && is_digit((unsigned char)s[lx->pos])) lx->pos++;
            } else lx->pos = save;
        }
        t->len = lx->pos - st;
        if (isfloat) {
            t->kind = TK_FLOAT;
            t->fval = strtod(s + st, NULL);
        } else {
            /* 整数按十进制逐位攒进 int64：只要还在 64 位里就保持精确，
             * 超出 int32 的存成「大整数常量」而不是 double。
             * 以前 v > 2147483647 就整段转 strtod，2147483648 这种常用边界值
             * 在源码里就已经是 2147483648.0 了，比较和整除全跟着漂。 */
            int64_t v = 0;
            size_t q;
            int overflow = 0;
            for (q = st; q < lx->pos; q++) {
                if (v > (int64_t)922337203685477580LL) { overflow = 1; break; }
                v = v * 10 + (s[q] - '0');
            }
            if (overflow) { t->kind = TK_FLOAT; t->fval = strtod(s + st, NULL); }
            else if (v <= 2147483647LL) { t->kind = TK_INT; t->ival = (int32_t)v; }
            else { t->kind = TK_INT; t->i64big = 1; t->i64val = v; }
        }
        return;
    }

    /* ---- 标识符 / 关键字 ---- */
    if (is_id_start((unsigned char)s[lx->pos])) {
        size_t st = lx->pos;
        while (lx->pos < n && is_id_char((unsigned char)s[lx->pos])) lx->pos++;
        t->len = lx->pos - st;
        {
            int kw = kw_of(s + st, t->len);
            t->kind = kw ? TK_KW : TK_ID;
            t->ival = kw;
            /* this 是软关键字：语言里和 self 完全等价。在词法这层直接改指到 "self"，
             * 后面所有地方（属性读写、方法调用、方法第一个形参）就自动通了，不用各写一遍。 */
            if (t->kind == TK_ID && t->len == 4 && memcmp(s + st, "this", 4) == 0) {
                t->start = "self";
                t->len = 4;
            }
        }
        return;
    }

    /* ---- 字符串 ---- */
    if (s[lx->pos] == '"' || s[lx->pos] == '\'') {
        char q = s[lx->pos++];
        size_t cstart = lx->pos;           /* 内容区从这里开始 */
        while (lx->pos < n && s[lx->pos] != q) {
            if (s[lx->pos] == '\\' && lx->pos + 1 < n) {
                if (s[lx->pos + 1] == '\n') lx->line++;
                lx->pos += 2;
                continue;
            }
            if (s[lx->pos] == '\n') lx->line++;
            lx->pos++;
        }
        if (lx->pos >= n) { lex_error(lx, "字符串没有结束引号"); t->kind = TK_EOF; return; }
        t->kind = TK_STR;
        t->start = s + cstart;
        t->len = lx->pos - cstart;
        lx->pos++;                          /* 跳过右引号 */
        return;
    }

    /* ---- 运算符 ---- */
    {
        unsigned char c = (unsigned char)s[lx->pos++];
        unsigned char d = (lx->pos < n) ? (unsigned char)s[lx->pos] : 0;
        switch (c) {
        case '+':
            if (d == '=') { lx->pos++; t->kind = TK_ADD_ASSIGN; } else t->kind = TK_ADD;
            break;
        case '-':
            if (d == '>') { lx->pos++; t->kind = TK_ARROW; }
            else if (d == '=') { lx->pos++; t->kind = TK_SUB_ASSIGN; }
            else t->kind = TK_SUB;
            break;
        case '*':
            if (d == '*') {
                lx->pos++;
                if (lx->pos < n && s[lx->pos] == '=') { lx->pos++; t->kind = TK_POW_ASSIGN; }
                else t->kind = TK_POW;
            } else if (d == '=') { lx->pos++; t->kind = TK_MUL_ASSIGN; }
            else t->kind = TK_MUL;
            break;
        case '/':
            /* 语言里 // 是注释、/* 是多行注释，都已经在上面吃掉了，所以这里只可能是除法 */
            if (d == '=') { lx->pos++; t->kind = TK_DIV_ASSIGN; }
            else t->kind = TK_DIV;
            break;
        case '%':
            if (d == '=') { lx->pos++; t->kind = TK_MOD_ASSIGN; } else t->kind = TK_MOD;
            break;
        case '=':
            if (d == '=') { lx->pos++; t->kind = TK_EQ; } else t->kind = TK_ASSIGN;
            break;
        case '!':
            if (d == '=') { lx->pos++; t->kind = TK_NE; }
            /* 自举侧一直把 '!' 当取反（impor/std/image、socket 里都在用），原生前端以前直接
               报「取反请写 not」——同一份 std 源码两边一个能编译一个不能。这里折成 not 关键字，
               语义完全一样，语法糖不再分叉。 */
            else { t->kind = TK_KW; t->ival = KW_NOT; }
            break;
        case '<':
            if (d == '=') { lx->pos++; t->kind = TK_LE; }
            else if (d == '<') { lx->pos++; t->kind = TK_SHL; }
            else t->kind = TK_LT;
            break;
        case '>':
            if (d == '=') { lx->pos++; t->kind = TK_GE; }
            else if (d == '>') { lx->pos++; t->kind = TK_SHR; }
            else t->kind = TK_GT;
            break;
        case '&': t->kind = TK_BAND; break;
        case '|': t->kind = TK_BOR; break;
        case '^': t->kind = TK_BXOR; break;
        case '~': t->kind = TK_BNOT; break;
        case '(': if (lx->paren_depth < 64) lx->paren_line[lx->paren_depth] = (int)lx->line; lx->paren_depth++; t->kind = TK_LP; break;
        case ')': if (lx->paren_depth > 0) lx->paren_depth--; t->kind = TK_RP; break;
        case '[': if (lx->paren_depth < 64) lx->paren_line[lx->paren_depth] = (int)lx->line; lx->paren_depth++; t->kind = TK_LB; break;
        case ']': if (lx->paren_depth > 0) lx->paren_depth--; t->kind = TK_RB; break;
        case '{': if (lx->paren_depth < 64) lx->paren_line[lx->paren_depth] = (int)lx->line; lx->paren_depth++; t->kind = TK_LBRACE; break;
        case '}': if (lx->paren_depth > 0) lx->paren_depth--; t->kind = TK_RBRACE; break;
        case ',': t->kind = TK_COMMA; break;
        case ':': t->kind = TK_COLON; break;
        case '.': t->kind = TK_DOT; break;
        case ';': t->kind = TK_SEMI; break;
        default: lex_error(lx, "无法识别的字符"); t->kind = TK_EOF; break;
        }
    }
}

/* ================= 编译器状态 ================= */

typedef struct {
    char *name;
    int   slot;
} Local;

typedef struct FnStateTag {
    ImpFunc *fn;
    Local   *locals;
    int      nlocals, clocals;
    int      maxlocals;
    int      is_top;
    struct FnStateTag *parent;          /* 外层函数：闭包捕获顺着这条链往回找 */
    struct {
        char *name;
        int   outer;                    /* < 0x1000：父帧的物理局部槽；>= 0x1000：父的第 k 个捕获 */
    } caps[32];
    int      ncaps;
} FnState;

typedef struct {
    Lexer   lx;
    FnState fs;
    /* 2026-12-19：256 → 1024。256 字节只装得下约 85 个汉字，六段式契约的
     * 「修复：」实测被截成「补齐这」，模型拿到的就是半句话。文本一律由
     * C->d 渲染出来（见 dcommit），屏幕上和 JSON 里不可能不一致。 */
    char    err[1024];
    ImpDiag d;                 /* 第一处错误的完整结构 */
    ImpDiagSet *out;           /* 收集模式：非 NULL 时逐条追加，而不是只留第一条 */
    int     stop;              /* 恢复时发现「同一个错反复出现」，放弃继续 */
    int     failed;
    /* 上一个被吃掉的记号的行号。换行符这个记号记的是**下一行**的行号，
     * 所以「表达式不完整」这种报在当前记号上的错，实际缺陷在上一行。
     * 没有这个字段时，`var b =` 会被报成第 3 行（真正的缺陷在第 2 行），
     * 行号一错，AI 就会照着正确的那一行改错东西。 */
    uint32_t prev_line;
    int     loop_depth;
    int     in_class;          /* 在类体里：def 变成方法，var 变成字段默认值 */
    char   *consts[256];       /* const 声明的名字：赋值时编译期拒绝（E1009） */
    int     nconsts;
    uint16_t class_slot;       /* 类体成员字典所在的临时槽位 */
    /* 契约层（E1014）：interface 方法表、abstract 类名单、类方法表（含父类链）。
     * 这一层只做静态检查，不生成任何代码——所以表都放在编译期结构里。 */
    struct { char *name; char *methods; } ifs[32];
    int     nifs;
    struct { char *name; char *methods; char *parent; } cls[64];
    int     ncls;
    char   *cur_clsm;          /* 正在编译的类已声明的方法名（空格分隔） */
    int     cur_abs;           /* abstract class：接口方法允许只声明不实现 */    struct {
        uint32_t start;
        uint32_t cont;          /* continue 的落点：while 是条件处，for 是自增处 */
        int     *breaks; int nbreaks, cbreaks;
        int     *conts;  int nconts, cconts;
    } loops[16];
    /* 活跃的 with 上下文对象槽位：return 时倒序补一遍收尾，才不丢 close/__exit__ */
    uint16_t withs[16];
    int      nwiths;
    /* 顶层出现过的全局名（var/const/def/class/import 都落成 STORE_GLOBAL）。
     * 函数体里 `set x = v` 只允许改「已经存在」的绑定：局部 → 参数 → 全局。
     * 三者都没有就是写错了名字，要在编译期说清楚，不能静默造一个局部变量。 */
    char    *gnames[512];
    int      ngnames;
} Comp;

/* 一处错误落定：先填结构，再由结构渲染文本，一次成型。
 *
 * 以前这里是两套写法：fail() 拼一句「第 N 行：xxx」，fail6_at() 自己拼六段式。
 * 于是「屏幕上写的」和「结构里的」是两份东西，迟早对不上——事实上就已经对不上：
 * E1014 的文本被 256 字节缓冲区截断，而结构本来能完整表达。
 * 现在只有一条路：dcommit 拿 ImpDiag，文本由 imp_diag_render 出。
 *
 * failed 之后不再记第二处：这是「一次编译报几条」的上限。多条由
 * imp_diag_collect() 的逐轮消错负责（见 imp_diag.c），不在这里硬撑。 */
static void dcommit(Comp *C, ImpDiag *d)
{
    if (C->failed) return;
    C->failed = 1;

    if (C->out) {
        if (C->out->n > 0) {
            const ImpDiag *p = &C->out->it[C->out->n - 1];
            /* 同一条错误在同一个行号上又来一次：说明上一轮的恢复没把状态带出去，
             * 再报就是重复行。宁可少一条，不要给模型同一条错的两份。 */
            if (p->line == d->line && strcmp(p->what, d->what) == 0) {
                C->stop = 1;
                C->d = *d;
                imp_diag_render(&C->d, C->err, sizeof(C->err));
                return;
            }
            /* 同一行上的第二种错，多半是上一条的连带（`var  = 1` 先报「要跟变量名」、
             * 再把 `= 1` 当成残句报「表达式不完整」）。一行只报第一条：
             * 模型改完这一行重编就会看到下一条，而两行互相矛盾的提示只会让它乱改。
             * 注意这里不设 stop —— 后面的行还要继续扫。 */
            if (p->line == d->line) {
                C->d = *d;
                imp_diag_render(&C->d, C->err, sizeof(C->err));
                return;
            }
        }
        if (C->out->n < IMP_DIAG_MAX) C->out->it[C->out->n++] = *d;
        else C->out->truncated = 1;
    }

    C->d = *d;
    imp_diag_render(&C->d, C->err, sizeof(C->err));
}

static void fail(Comp *C, const char *msg)
{
    ImpDiag d;
    int line;
    if (C->failed) return;
    memset(&d, 0, sizeof(d));
    /* 报在「行尾/文件尾」上的错，真实缺陷在上一行：见 prev_line 的说明 */
    line = (int)C->lx.tok.line;
    if ((C->lx.tok.kind == TK_NEWLINE || C->lx.tok.kind == TK_SEMI ||
         C->lx.tok.kind == TK_EOF) && C->prev_line > 0) {
        line = (int)C->prev_line;
    }
    /* 「缺少 ')' / ']' / '}'」的缺陷在开括号那一行，不在发现它的那一行。
     * 括号没闭合时词法器把后面的换行全吞了，tok.line 会一路走到文件尾：
     * 实测 `print(add(1, 2)` 报成第 2 行、多行实参报成第 3 行，模型照着
     * 行号去改，改的是根本没问题的下一行。取**最外层**那个还没闭合的括号
     * 所在行：它就是这个语句/表达式开始的地方。取最内层不行——`catch (` 后面
     * 跟 `print(2)` 时，最内层是 print 的括号（第 4 行），而那对括号本身会闭合。 */
    if (C->lx.paren_depth > 0 && strstr(msg, "缺少 '") != NULL &&
        C->lx.paren_line[0] > 0) {
        line = C->lx.paren_line[0];
    }
    d.line = line;
    d.end_line = d.line;
    snprintf(d.code, sizeof(d.code), "%s", "E2099");
    snprintf(d.exc, sizeof(d.exc), "%s", "SyntaxError");
    snprintf(d.what, sizeof(d.what), "%s", msg ? msg : "语法错误");
    /* 消息 → 码表。命中就带上「为什么/怎么改/文档锚点」；没命中落 E2099，
     * 并留着空的 why/fix 让渲染层给兜底说明——不假装自己知道原因。 */
    if (!imp_catalog_lookup(msg, &d)) {
        snprintf(d.code, sizeof(d.code), "%s", "E2099");
        snprintf(d.doc, sizeof(d.doc), "docs/errors.md#%s", "E2099");
    }
    dcommit(C, &d);
}

/* 5.19：六段式编译期错误（行号/异常名/原因/码/为什么/修复/文档）。
 * 与自举侧 mi_err_code、运行期 set_rt_error 同形态，前缀是「编译错误」。 */
static void fail6_at(Comp *C, uint32_t line, const char *code, const char *exc, const char *what,
                     const char *why, const char *fix)
{
    ImpDiag d;
    if (C->failed) return;
    memset(&d, 0, sizeof(d));
    d.line = (int)line;
    d.end_line = d.line;
    snprintf(d.code, sizeof(d.code), "%s", code ? code : "E2099");
    snprintf(d.exc, sizeof(d.exc), "%s", exc ? exc : "Error");
    snprintf(d.what, sizeof(d.what), "%s", what ? what : "");
    snprintf(d.why, sizeof(d.why), "%s", why ? why : "");
    snprintf(d.fix, sizeof(d.fix), "%s", fix ? fix : "");
    snprintf(d.doc, sizeof(d.doc), "docs/errors.md#%s", d.code);
    dcommit(C, &d);
}
static void fail6(Comp *C, const char *code, const char *exc, const char *what,
                  const char *why, const char *fix)
{
    /* 忘了传行号的地方都走这里：取当前 token 的行。
     * 契约校验（implements 缺方法）发生在类体扫完之后，当前 token 已经跑到下一个语句，
     * 那种场合必须用 fail6_at 把 class 声明行带进来，不然行号会报到类后面几行。 */
    fail6_at(C, C->lx.tok.line, code, exc, what, why, fix);
}

/* 契约层辅助的前置声明：方法体解析（def）比这些函数的定义出现得早，
 * 类体里每遇到一个 def 就要往名单里追加名字，所以先把签名放这里。 */
static void cstr_app(char **acc, const char *s, size_t n);
static int  cstr_has(const char *list, const char *s, size_t n);
static int  find_if_idx(Comp *C, const char *n, size_t len);

static int is_const_name(Comp *C, const char *nm, size_t l)
{
    int i;
    for (i = 0; i < C->nconsts; i++) {
        const char *s = C->consts[i];
        if (strlen(s) == l && memcmp(s, nm, l) == 0) return 1;
    }
    return 0;
}

static void add_const_name(Comp *C, const char *nm, size_t l)
{
    char *s;
    if (C->nconsts >= (int)(sizeof(C->consts) / sizeof(C->consts[0]))) return;
    s = (char *)malloc(l + 1);
    if (!s) return;
    memcpy(s, nm, l);
    s[l] = 0;
    C->consts[C->nconsts++] = s;
}

static void next(Comp *C)
{
    C->prev_line = C->lx.tok.line;
    lex_next(&C->lx);
    /* 用 msg 而不是 err：err 已经带了「第 N 行：」前缀，再进 ImpDiag 会变成
     * 「第2行: SyntaxError: 第 2 行：非法字符」这种自家话重复一遍的句子。 */
    if (C->lx.failed) fail(C, C->lx.msg[0] ? C->lx.msg : C->lx.err);
}

static int accept(Comp *C, int kind) { if (C->lx.tok.kind == kind) { next(C); return 1; } return 0; }

static void expect(Comp *C, int kind, const char *what)
{
    if (C->lx.tok.kind != kind) { fail(C, what); return; }
    next(C);
}

static ImpChunk *chunk_of(Comp *C) { return &C->fs.fn->chunk; }

static uint32_t add_const(Comp *C, ImpV v) { return imp_chunk_add_const(chunk_of(C), v); }

/* 名字 → 常量对象（带缓存：同一个名字反复出现在字节码里不该反复造 str） */
#define NAME_CACHE 256
typedef struct { char *name; size_t len; ImpV v; } NameEnt;

static ImpV name_const(Comp *C, const char *name, size_t len)
{
    static NameEnt cache[NAME_CACHE];
    static int ncache = 0;
    int i;
    for (i = 0; i < ncache; i++) {
        if (cache[i].len == len && memcmp(cache[i].name, name, len) == 0) return cache[i].v;
    }
    {
        ImpV v = imp_str_new(name, len);
        if (ncache < NAME_CACHE) {
            char *cp = (char *)malloc(len + 1);
            if (cp) {
                memcpy(cp, name, len);
                cp[len] = 0;
                cache[ncache].name = cp;
                cache[ncache].len = len;
                cache[ncache].v = v;
                ncache++;
                imp_gc_add_root(&cache[ncache - 1].v);
            }
        }
        return v;
    }
}

/* ---------------- 局部变量 ---------------- */

static int local_find(Comp *C, const char *name, size_t len)
{
    int i;
    for (i = 0; i < C->fs.nlocals; i++) {
        if (strlen(C->fs.locals[i].name) == len && memcmp(C->fs.locals[i].name, name, len) == 0)
            return C->fs.locals[i].slot;
    }
    return -1;
}

static int local_declare(Comp *C, const char *name, size_t len)
{
    int slot = local_find(C, name, len);
    if (slot >= 0) return slot;
    if (C->fs.nlocals == C->fs.clocals) {
        int cap = C->fs.clocals ? C->fs.clocals * 2 : 16;
        Local *nl = (Local *)realloc(C->fs.locals, (size_t)cap * sizeof(Local));
        if (!nl) { fail(C, "内存不足"); return 0; }
        C->fs.locals = nl;
        C->fs.clocals = cap;
    }
    slot = C->fs.maxlocals++;
    C->fs.locals[C->fs.nlocals].slot = slot;
    C->fs.locals[C->fs.nlocals].name = (char *)malloc(len + 1);
    if (!C->fs.locals[C->fs.nlocals].name) { fail(C, "内存不足"); return 0; }
    memcpy(C->fs.locals[C->fs.nlocals].name, name, len);
    C->fs.locals[C->fs.nlocals].name[len] = 0;
    C->fs.nlocals++;
    return slot;
}

/* ---------------- 表达式 ---------------- */

static void compile_expr(Comp *C);
static void compile_lambda(Comp *C);
static int  capture_get(FnState *self, const char *name, size_t len);

static void load_name(Comp *C, const char *name, size_t len)
{
    int slot = local_find(C, name, len);
    uint32_t line = C->lx.tok.line;
    if (slot >= 0) {
        imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
        imp_emit_u16(chunk_of(C), (uint16_t)slot, line);
    } else if (!C->fs.is_top && capture_get(&C->fs, name, len) >= 0) {
        imp_emit(chunk_of(C), OP_LOAD_UPVAL, line);
        imp_emit_u16(chunk_of(C), (uint16_t)capture_get(&C->fs, name, len), line);
    } else {
        uint32_t k = add_const(C, name_const(C, name, len));
        imp_emit(chunk_of(C), OP_LOAD_GLOBAL, line);
        imp_emit_u32(chunk_of(C), k, line);
    }
}

/* ---------------- 闭包捕获 ---------------- */

static int local_find_in(FnState *fs, const char *name, size_t len)
{
    int i;
    for (i = 0; i < fs->nlocals; i++) {
        if (strlen(fs->locals[i].name) == len && memcmp(fs->locals[i].name, name, len) == 0)
            return fs->locals[i].slot;
    }
    return -1;
}

static int capture_add(FnState *fs, const char *name, size_t len, int outer)
{
    int k;
    if (fs->ncaps >= 32) return -1;
    k = fs->ncaps++;
    fs->caps[k].name = (char *)malloc(len + 1);
    if (!fs->caps[k].name) { fs->ncaps--; return -1; }
    memcpy(fs->caps[k].name, name, len);
    fs->caps[k].name[len] = 0;
    fs->caps[k].outer = outer;
    return k;
}

/* 在 self 里怎么拿到 name：>= 0 是捕获号，-1 说明它是全局。
 * 顺带把父链上缺的捕获一层层补齐，三层 lambda 也能一路接到最外层 */
static int capture_get(FnState *self, const char *name, size_t len)
{
    FnState *p;
    int i, slot, k;
    for (i = 0; i < self->ncaps; i++)
        if (strlen(self->caps[i].name) == len && memcmp(self->caps[i].name, name, len) == 0)
            return i;
    if (!self->parent || self->is_top) return -1;
    p = self->parent;
    slot = local_find_in(p, name, len);
    if (slot >= 0) return capture_add(self, name, len, slot);
    k = capture_get(p, name, len);
    if (k < 0) return -1;
    return capture_add(self, name, len, 0x1000 + k);
}

static int local_declare(Comp *C, const char *name, size_t len);

/* 赋值落点。语义对齐原版 interpreter.py 的 visit_Assign：普通赋值是 set_local。
 * 也就是说函数体里 x = 1 建的是局部，绝不悄悄改全局——以前这里「局部找不到就写全局」，
 * 结果方法里一个临时变量名正好和用户的全局变量同名，就把用户的变量覆盖了。
 * 主动写全局只能靠 OP_STORE_GLOBAL（类定义、import 之类显式路径）。 */
static int is_global_name(Comp *C, const char *name, size_t len)
{
    int i;
    for (i = 0; i < C->ngnames; i++)
        if (strlen(C->gnames[i]) == len && memcmp(C->gnames[i], name, len) == 0) return 1;
    return 0;
}

static void reg_global(Comp *C, const char *name, size_t len)
{
    char *s;
    if (is_global_name(C, name, len)) return;
    if (C->ngnames >= (int)(sizeof(C->gnames) / sizeof(C->gnames[0]))) return;
    s = (char *)malloc(len + 1);
    if (!s) return;
    memcpy(s, name, len);
    s[len] = 0;
    C->gnames[C->ngnames++] = s;
}

static void store_name(Comp *C, const char *name, size_t len)
{
    int slot = local_find(C, name, len);
    uint32_t line = C->lx.tok.line;
    if (slot >= 0) {
        imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
        imp_emit_u16(chunk_of(C), (uint16_t)slot, line);
    } else {
        /* 函数体里 set 一个还没有的名字：写在全局（模块顶层就是模块字典）里，
         * 与自举侧一致 —— 它同样把这种名字建在模块/全局作用域。
         * 千万别在这里 local_declare：那会造出一个只在函数内活着的临时量，
         * 外面的同名变量永远是旧值，而且没有任何报错（std/image 的 __lib 就栽在这）。 */
        reg_global(C, name, len);
        {
            uint32_t k = add_const(C, name_const(C, name, len));
            imp_emit(chunk_of(C), OP_STORE_GLOBAL, line);
            imp_emit_u32(chunk_of(C), k, line);
        }
    }
}

/* 5.19：`global set x = ...` 专用。store_name 遇到同名局部会写局部，那是普通
 * set 的正确语义；`global` 存在的意义恰恰是「即使本层有同名局部，也去改模块
 * 作用域那个」。注意只作用于「写」—— 参考实现 interpreter.py 的 Env.get 是沿
 * 作用域链局部优先，global set 也只改最外层 store，所以 `global set g = g + 1`
 * 右边那个 g 读的是同名局部。VM / 自举 / 参考实现三者就按这个口径对齐。 */
static void store_global_forced(Comp *C, const char *name, size_t len, uint32_t line)
{
    uint32_t k;
    reg_global(C, name, len);
    k = add_const(C, name_const(C, name, len));
    imp_emit(chunk_of(C), OP_STORE_GLOBAL, line);
    imp_emit_u32(chunk_of(C), k, line);
}

/* `global set g += 1` 的读端：读的是模块作用域那个，与写端同侧 */
static void load_global_forced(Comp *C, const char *name, size_t len, uint32_t line)
{
    uint32_t k = add_const(C, name_const(C, name, len));
    imp_emit(chunk_of(C), OP_LOAD_GLOBAL, line);
    imp_emit_u32(chunk_of(C), k, line);
}

/* lambda x : 表达式 / lambda(a, b): 表达式 —— 编成一个「模板函数 + 捕获表」，
 * 运行期 OP_CLOSURE 把它连同一批按值拷贝的外层变量变成真正的闭包值 */
static void compile_lambda(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    ImpFunc *child;
    ImpV childv;
    FnState saved;
    char capbuf[96];
    size_t caplen = 0;
    uint32_t fk, ck;
    int i;

    next(C);                                  /* 吃 lambda */
    child = imp_func_new("lambda", 0);
    if (!child) { fail(C, "内存不足"); return; }
    childv = imp_func_value(child);
    imp_gc_push_temp(childv);

    saved = C->fs;
    C->fs.fn = child;
    C->fs.locals = NULL;
    C->fs.nlocals = C->fs.clocals = 0;
    C->fs.maxlocals = 0;
    C->fs.is_top = 0;
    C->fs.parent = &saved;
    C->fs.ncaps = 0;

    if (C->lx.tok.kind == TK_LP) next(C);     /* lambda(a, b) 的括号可有可无 */
    while (!C->failed && C->lx.tok.kind == TK_ID) {
        local_declare(C, C->lx.tok.start, C->lx.tok.len);
        child->arity = (uint16_t)(child->arity + 1);
        next(C);
        if (!accept(C, TK_COMMA)) break;
    }
    if (C->lx.tok.kind == TK_RP) next(C);
    if (C->lx.tok.kind == TK_COLON) next(C);
    compile_expr(C);                          /* 体是一个表达式，不是语句块 */
    if (!C->failed) imp_emit(chunk_of(C), OP_RET, line);
    child->nlocals = (uint16_t)C->fs.maxlocals;
    child->nupvals = (uint16_t)C->fs.ncaps;

    for (i = 0; i < C->fs.ncaps && caplen + 2 <= sizeof(capbuf); i++) {
        int outer = C->fs.caps[i].outer;
        capbuf[caplen++] = (char)(outer & 0xFF);
        capbuf[caplen++] = (char)((outer >> 8) & 0xFF);
    }
    for (i = 0; i < C->fs.nlocals; i++) free(C->fs.locals[i].name);
    free(C->fs.locals);
    for (i = 0; i < C->fs.ncaps; i++) free(C->fs.caps[i].name);
    C->fs = saved;
    imp_gc_pop_temps(1);
    if (C->failed) return;

    fk = add_const(C, childv);
    ck = add_const(C, imp_str_new(capbuf, caplen));
    imp_emit(chunk_of(C), OP_CLOSURE, line);
    imp_emit_u32(chunk_of(C), fk, line);
    imp_emit_u32(chunk_of(C), ck, line);
}

/* 关键字当成员名时用它的原文：d.set / d.get / o.new。
 * 关键字的 tok.start/len 在有些词法路径上不带原文，所以统一走名字表反查。 */
static const char *kw_text(int kw)
{
    size_t i;
    for (i = 0; i < sizeof(g_kws) / sizeof(g_kws[0]); i++)
        if (g_kws[i].kw == kw) return g_kws[i].name;
    return "";
}

static void compile_postfix(Comp *C)
{
    for (;;) {
        uint32_t line = C->lx.tok.line;
        if (C->lx.tok.kind == TK_LP) {
            uint16_t argc = 0;
            next(C);
            if (C->lx.tok.kind != TK_RP) {
                for (;;) {
                    compile_expr(C);
                    argc++;
                    if (accept(C, TK_COMMA)) continue;
                    break;
                }
            }
            expect(C, TK_RP, "缺少 ')'");
            imp_emit(chunk_of(C), OP_CALL, line);
            imp_emit_u16(chunk_of(C), argc, line);
            continue;
        }
        if (C->lx.tok.kind == TK_LB) {
            next(C);
            /* s[a:b] / s[:b] / s[a:] / s[:] / s[a:b:c]：冒号一出现就走切片。
             * 以前这里只有单下标，同一份源码在 VM 上是"缺少 ']'"，在自举后端却能跑。 */
            if (C->lx.tok.kind == TK_COLON) {
                imp_emit(chunk_of(C), OP_NIL, line);        /* 起点缺省 */
            } else {
                compile_expr(C);
                if (C->lx.tok.kind != TK_COLON) {           /* 普通下标 s[i] */
                    expect(C, TK_RB, "缺少 ']'");
                    imp_emit(chunk_of(C), OP_SUBSCR, line);
                    continue;
                }
            }
            next(C);                                        /* 吃掉第一个冒号 */
            if (C->lx.tok.kind == TK_COLON || C->lx.tok.kind == TK_RB) {
                imp_emit(chunk_of(C), OP_NIL, line);        /* 终点缺省 */
            } else {
                compile_expr(C);
            }
            if (C->lx.tok.kind == TK_COLON) {               /* 第二段冒号 = 步长 */
                next(C);
                if (C->lx.tok.kind == TK_RB) imp_emit(chunk_of(C), OP_NIL, line);
                else compile_expr(C);
            } else {
                imp_emit(chunk_of(C), OP_NIL, line);        /* 步长缺省 */
            }
            expect(C, TK_RB, "缺少 ']'");
            imp_emit(chunk_of(C), OP_SLICE, line);
            continue;
        }
        if (C->lx.tok.kind == TK_DOT) {          /* obj.attr / obj.method(...) */
            char abuf[128];
            size_t alen;
            uint32_t ci;
            next(C);
            /* 关键字也可以当成员名：d.set / d.get / o.new ... */
            if (C->lx.tok.kind != TK_ID && C->lx.tok.kind != TK_KW) { fail(C, "'.' 后面要跟属性名"); return; }
            if (C->lx.tok.kind == TK_KW) {
                const char *kt = kw_text(C->lx.tok.ival);
                alen = strlen(kt);
                if (alen >= sizeof(abuf)) alen = sizeof(abuf) - 1;
                memcpy(abuf, kt, alen);
            } else {
                alen = C->lx.tok.len < sizeof(abuf) - 1 ? C->lx.tok.len : sizeof(abuf) - 1;
                memcpy(abuf, C->lx.tok.start, alen);
            }
            abuf[alen] = 0;
            next(C);
            ci = add_const(C, name_const(C, abuf, alen));
            if (C->lx.tok.kind == TK_LP) {
                uint16_t argc = 0;
                next(C);
                if (C->lx.tok.kind != TK_RP) {
                    for (;;) {
                        compile_expr(C);
                        argc++;
                        if (accept(C, TK_COMMA)) continue;
                        break;
                    }
                }
                expect(C, TK_RP, "缺少 ')'");
                imp_emit(chunk_of(C), OP_CALL_METHOD, line);
                imp_emit_u16(chunk_of(C), (uint16_t)ci, line);
                imp_emit_u16(chunk_of(C), argc, line);
            } else {
                imp_emit(chunk_of(C), OP_GET_ATTR, line);
                imp_emit_u32(chunk_of(C), ci, line);
            }
            continue;
        }
        break;
    }
}

static void compile_primary(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    switch (C->lx.tok.kind) {
    case TK_INT:
        if (C->lx.tok.i64big) {
            /* 超出 int32 的整数字面量：走常量池，建精确的大整数 */
            imp_emit(chunk_of(C), OP_CONST, line);
            imp_emit_u32(chunk_of(C), add_const(C, imp_int_from_i64(C->lx.tok.i64val)), line);
            next(C);
            return;
        }
        imp_emit(chunk_of(C), OP_INT, line);
        imp_emit_i32(chunk_of(C), C->lx.tok.ival, line);
        next(C);
        return;
    case TK_FLOAT:
        imp_emit(chunk_of(C), OP_CONST, line);
        imp_emit_u32(chunk_of(C), add_const(C, imp_v_double(C->lx.tok.fval)), line);
        next(C);
        return;
    case TK_STR: {
        const char *s = C->lx.tok.start;
        size_t n = C->lx.tok.len;
        char *buf = (char *)malloc(n + 1);
        size_t i = 0, o = 0;
        if (!buf) { fail(C, "内存不足"); return; }
        while (i < n) {
            if (s[i] == '\\' && i + 1 < n) {
                i++;
                switch (s[i]) {
                case 'n': buf[o++] = '\n'; break;
                case 't': buf[o++] = '\t'; break;
                case 'r': buf[o++] = '\r'; break;
                case '0': buf[o++] = '\0'; break;
                case '\\': buf[o++] = '\\'; break;
                case '"': buf[o++] = '"'; break;
                case '\'': buf[o++] = '\''; break;
                default: buf[o++] = s[i]; break;
                }
                i++;
            } else buf[o++] = s[i++];
        }
        imp_emit(chunk_of(C), OP_CONST, line);
        imp_emit_u32(chunk_of(C), add_const(C, imp_str_new(buf, o)), line);
        free(buf);
        next(C);
        return;
    }
    case TK_ID:
        load_name(C, C->lx.tok.start, C->lx.tok.len);
        next(C);
        return;
    case TK_KW:
        if (C->lx.tok.ival == KW_TRUE) { imp_emit(chunk_of(C), OP_TRUE, line); next(C); return; }
        if (C->lx.tok.ival == KW_FALSE) { imp_emit(chunk_of(C), OP_FALSE, line); next(C); return; }
        if (C->lx.tok.ival == KW_NIL) { imp_emit(chunk_of(C), OP_NIL, line); next(C); return; }
        if (C->lx.tok.ival == KW_LAMBDA) { compile_lambda(C); return; }
        if (C->lx.tok.ival == KW_NEW) {
            /* new 类名(实参...) 或 new 类名（无括号）：栈上 [类, 实参...]，
             * OP_NEW 把实例插进去同时铺好 self，紧接着的 CALL 由 new 之后一次性发完 */
            uint16_t argc = 0;
            next(C);
            if (C->lx.tok.kind != TK_ID) { fail(C, "new 后面要跟类名"); return; }
            load_name(C, C->lx.tok.start, C->lx.tok.len);
            next(C);
            while (C->lx.tok.kind == TK_DOT) {      /* new mod.Cls(...)：模块里的类也要能造 */
                char nb[128];
                size_t nl;
                uint32_t nci;
                next(C);
                if (C->lx.tok.kind != TK_ID && C->lx.tok.kind != TK_KW) { fail(C, "'.' 后面要跟类名"); return; }
                if (C->lx.tok.kind == TK_KW) {
                    const char *kt = kw_text(C->lx.tok.ival);
                    nl = strlen(kt);
                    if (nl >= sizeof(nb)) nl = sizeof(nb) - 1;
                    memcpy(nb, kt, nl);
                } else {
                    nl = C->lx.tok.len < sizeof(nb) - 1 ? C->lx.tok.len : sizeof(nb) - 1;
                    memcpy(nb, C->lx.tok.start, nl);
                }
                nb[nl] = 0;
                next(C);
                nci = add_const(C, name_const(C, nb, nl));
                imp_emit(chunk_of(C), OP_GET_ATTR, line);
                imp_emit_u32(chunk_of(C), nci, line);
            }
            if (C->lx.tok.kind == TK_LP) {
                next(C);
                if (C->lx.tok.kind != TK_RP) {
                    for (;;) {
                        compile_expr(C);
                        argc++;
                        if (accept(C, TK_COMMA)) continue;
                        break;
                    }
                }
                expect(C, TK_RP, "缺少 ')'");
            }
            imp_emit(chunk_of(C), OP_NEW, line);
            imp_emit_u16(chunk_of(C), argc, line);
            imp_emit(chunk_of(C), OP_CALL, line);          /* 调 __init__，self 已在第 0 位 */
            imp_emit_u16(chunk_of(C), (uint16_t)(argc + 1), line);
            imp_emit(chunk_of(C), OP_POP, line);           /* 丢掉 __init__ 的返回值，留下实例 */
            return;
        }
        if (C->lx.tok.ival == KW_SUPER) {
            char abuf[128];
            size_t alen;
            next(C);
            load_name(C, "self", 4);
            if (C->lx.tok.kind != TK_DOT) { fail(C, "super 后面要跟 .方法名()"); return; }
            next(C);
            if (C->lx.tok.kind != TK_ID) { fail(C, "super. 后面要跟方法名"); return; }
            alen = C->lx.tok.len < sizeof(abuf) - 1 ? C->lx.tok.len : sizeof(abuf) - 1;
            memcpy(abuf, C->lx.tok.start, alen);
            abuf[alen] = 0;
            next(C);
            if (C->lx.tok.kind != TK_LP) { fail(C, "super.方法 后面要跟 '('"); return; }
            {
                uint16_t argc = 0;
                next(C);
                if (C->lx.tok.kind != TK_RP) {
                    for (;;) {
                        compile_expr(C);
                        argc++;
                        if (accept(C, TK_COMMA)) continue;
                        break;
                    }
                }
                expect(C, TK_RP, "缺少 ')'");
                imp_emit(chunk_of(C), OP_CALL_SUPER, line);
                imp_emit_u16(chunk_of(C), (uint16_t)add_const(C, name_const(C, abuf, alen)), line);
                imp_emit_u16(chunk_of(C), argc, line);
            }
            return;
        }
        fail(C, "这里不能出现这个关键字");
        return;
    case TK_LP:
        next(C);
        compile_expr(C);
        expect(C, TK_RP, "缺少 ')'");
        return;
    case TK_LBRACE: {
        /* 表达式位置的 { } 是字典/集合字面量：{"a": 1} 是字典，{1, 2} 是集合。
         * 语句位置的 { } 才是块，那在 compile_block 里处理，不会走到这。 */
        int n = 0;
        int is_dict = 0;
        next(C);
        if (C->lx.tok.kind != TK_RBRACE) {
            for (;;) {
                compile_expr(C);
                n++;
                if (accept(C, TK_COLON)) {          /* 见冒号就是字典，后面的元素都按键值对走 */
                    is_dict = 1;
                    compile_expr(C);
                } else if (is_dict) {
                    fail(C, "字典字面量缺少 ':'");
                    return;
                }
                if (accept(C, TK_COMMA)) continue;
                break;
            }
        }
        expect(C, TK_RBRACE, "缺少 '}'");
        /* 空的 {} 按字典算：Python 和 Impor 原版都是这个约定，集合空表要写 set() */
        imp_emit(chunk_of(C), (is_dict || n == 0) ? OP_BUILD_DICT : OP_BUILD_SET, line);
        imp_emit_u16(chunk_of(C), (uint16_t)n, line);
        return;
    }
    case TK_LB: {
        int n = 0;
        next(C);
        if (C->lx.tok.kind != TK_RB) {
            for (;;) {
                compile_expr(C);
                n++;
                if (accept(C, TK_COMMA)) continue;
                break;
            }
        }
        expect(C, TK_RB, "缺少 ']'");
        imp_emit(chunk_of(C), OP_BUILD_LIST, line);
        imp_emit_u16(chunk_of(C), (uint16_t)n, line);
        return;
    }
    default:
        fail(C, "表达式不完整");
        return;
    }
}

static void compile_unary(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    if (C->lx.tok.kind == TK_SUB) {
        next(C);
        compile_unary(C);
        imp_emit(chunk_of(C), OP_NEG, line);
        return;
    }
    if (C->lx.tok.kind == TK_BNOT) {
        next(C);
        compile_unary(C);
        imp_emit(chunk_of(C), OP_BNOT, line);
        return;
    }
    if (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_NOT) {
        next(C);
        compile_unary(C);
        imp_emit(chunk_of(C), OP_NOT, line);
        return;
    }
    compile_primary(C);
    compile_postfix(C);   /* 字面量也带后缀："abc"[1] / [1,2][0] / f(1)(2) */
}

/* 幂：右结合，比一元负号紧（-2**2 == -4，与 Python 一致） */
static void compile_power(Comp *C)
{
    compile_unary(C);
    if (C->lx.tok.kind == TK_POW) {
        uint32_t line = C->lx.tok.line;
        next(C);
        compile_power(C);
        imp_emit(chunk_of(C), OP_POW, line);
    }
}

static void compile_mul(Comp *C)
{
    compile_power(C);
    for (;;) {
        uint32_t line = C->lx.tok.line;
        int k = C->lx.tok.kind;
        uint8_t op;
        if (k == TK_MUL) op = OP_MUL;
        else if (k == TK_DIV) op = OP_DIV;
        else if (k == TK_MOD) op = OP_MOD;
        else if (k == TK_FLOORDIV) op = OP_FLOORDIV;
        else return;
        next(C);
        compile_power(C);
        imp_emit(chunk_of(C), op, line);
    }
}

static void compile_add(Comp *C)
{
    compile_mul(C);
    for (;;) {
        uint32_t line = C->lx.tok.line;
        int k = C->lx.tok.kind;
        uint8_t op;
        if (k == TK_ADD) op = OP_ADD;
        else if (k == TK_SUB) op = OP_SUB;
        else return;
        next(C);
        compile_mul(C);
        imp_emit(chunk_of(C), op, line);
    }
}

static void compile_shift(Comp *C)
{
    compile_add(C);
    for (;;) {
        uint32_t line = C->lx.tok.line;
        int k = C->lx.tok.kind;
        uint8_t op;
        if (k == TK_SHL) op = OP_SHL;
        else if (k == TK_SHR) op = OP_SHR;
        else return;
        next(C);
        compile_add(C);
        imp_emit(chunk_of(C), op, line);
    }
}

static void compile_band(Comp *C)
{
    compile_shift(C);
    while (C->lx.tok.kind == TK_BAND) {
        uint32_t line = C->lx.tok.line;
        next(C);
        compile_shift(C);
        imp_emit(chunk_of(C), OP_BAND, line);
    }
}

static void compile_bxor(Comp *C)
{
    compile_band(C);
    while (C->lx.tok.kind == TK_BXOR) {
        uint32_t line = C->lx.tok.line;
        next(C);
        compile_band(C);
        imp_emit(chunk_of(C), OP_BXOR, line);
    }
}

static void compile_bitor(Comp *C)
{
    compile_bxor(C);
    while (C->lx.tok.kind == TK_BOR) {
        uint32_t line = C->lx.tok.line;
        next(C);
        compile_bxor(C);
        imp_emit(chunk_of(C), OP_BOR, line);
    }
}

static void compile_cmp(Comp *C)
{
    compile_bitor(C);
    for (;;) {
        uint32_t line = C->lx.tok.line;
        int k = C->lx.tok.kind;
        uint8_t op;
        if (k == TK_EQ) op = OP_EQ;
        else if (k == TK_NE) op = OP_NE;
        else if (k == TK_LT) op = OP_LT;
        else if (k == TK_LE) op = OP_LE;
        else if (k == TK_GT) op = OP_GT;
        else if (k == TK_GE) op = OP_GE;
        else if (k == TK_KW && C->lx.tok.ival == KW_IN) op = OP_IN;   /* x in 列表/字符串/字典 */
        else if (k == TK_KW && C->lx.tok.ival == KW_NOT) {
            /* not in：NOT 后面必须紧跟 in，否则 not 是前缀运算符不该出现在这里 */
            Lexer save = C->lx;
            next(C);
            if (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_IN) {
                next(C);
                compile_bitor(C);
                imp_emit(chunk_of(C), OP_IN, line);
                imp_emit(chunk_of(C), OP_NOT, line);
                continue;
            }
            C->lx = save;
            return;
        }
        else return;
        next(C);
        compile_bitor(C);
        imp_emit(chunk_of(C), op, line);
    }
}

static void compile_and(Comp *C)
{
    compile_cmp(C);
    while (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_AND) {
        uint32_t line = C->lx.tok.line;
        uint32_t j = imp_emit_jump(chunk_of(C), OP_JUMP_IF_FALSE_KEEP, line);
        next(C);
        compile_cmp(C);
        imp_patch_jump(chunk_of(C), j);
    }
}

static void compile_or(Comp *C)
{
    compile_and(C);
    while (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_OR) {
        uint32_t line = C->lx.tok.line;
        uint32_t j = imp_emit_jump(chunk_of(C), OP_JUMP_IF_TRUE_KEEP, line);
        next(C);
        compile_and(C);
        imp_patch_jump(chunk_of(C), j);
    }
}

static void compile_expr(Comp *C) { compile_or(C); }

/* ---------------- 循环上下文 ---------------- */

static void loop_push(Comp *C, uint32_t start)
{
    if (C->loop_depth >= 16) { fail(C, "循环嵌套过深"); return; }
    C->loops[C->loop_depth].start = start;
    C->loops[C->loop_depth].cont = start;
    C->loops[C->loop_depth].breaks = NULL;
    C->loops[C->loop_depth].nbreaks = C->loops[C->loop_depth].cbreaks = 0;
    C->loops[C->loop_depth].conts = NULL;
    C->loops[C->loop_depth].nconts = C->loops[C->loop_depth].cconts = 0;
    C->loop_depth++;
}

static void loop_add(int **arr, int *n, int *cap, int val)
{
    if (*n == *cap) {
        int c = *cap ? *cap * 2 : 8;
        int *na = (int *)realloc(*arr, (size_t)c * sizeof(int));
        if (!na) return;
        *arr = na;
        *cap = c;
    }
    (*arr)[(*n)++] = val;
}

static void loop_pop(Comp *C, uint32_t end)
{
    int i;
    if (C->loop_depth <= 0) return;
    C->loop_depth--;
    for (i = 0; i < C->loops[C->loop_depth].nbreaks; i++)
        imp_patch_jump_to(chunk_of(C), (uint32_t)C->loops[C->loop_depth].breaks[i], end);
    for (i = 0; i < C->loops[C->loop_depth].nconts; i++)
        imp_patch_jump_to(chunk_of(C), (uint32_t)C->loops[C->loop_depth].conts[i],
                          C->loops[C->loop_depth].cont);
    free(C->loops[C->loop_depth].breaks);
    free(C->loops[C->loop_depth].conts);
    C->loops[C->loop_depth].breaks = NULL;
    C->loops[C->loop_depth].conts = NULL;
}

/* ---------------- 语句 ---------------- */

static void compile_block(Comp *C);
static int  compile_stmt(Comp *C);
static void skip_seps(Comp *C);
static int  at_block_end(Comp *C);
static void skip_type_ann(Comp *C);
static void compile_body(Comp *C);

/* 形参默认值：只落地"常量那一半"。
   自举侧的口径是「默认值按调用点求值，只能是常量表达式」。VM 以前把 `= 7` 整段
   跳过（注释写着"运行期再说"），缺参就补 nil —— 探针 `def f(a, b = 7)` 的 f(1)
   因此返回 1。现在把字面量存进函数的常量池，调用时缺参直接取它；非字面量给一条
   明确诊断，而不是静默变成 nil。 */
static int def_literal(Comp *C, ImpV *out)
{
    int neg = 0;
    if (C->lx.tok.kind == TK_SUB) { neg = 1; next(C); }
    switch (C->lx.tok.kind) {
    case TK_INT: {
        /* 小整数在 ival 里，只有超出 int32 的字面量才填 i64val——第一版直接读 i64val，
           于是 `= 700` 变成 0（实测 `def q(b = 700)` 的 q() 打印 0）。 */
        long long iv = C->lx.tok.i64big ? C->lx.tok.i64val : (long long)C->lx.tok.ival;
        *out = imp_int_from_i64(neg ? -iv : iv);
        break;
    }
    case TK_FLOAT:
        *out = imp_v_double(neg ? -C->lx.tok.fval : C->lx.tok.fval);
        break;
    case TK_STR: {
        const char *s = C->lx.tok.start;
        size_t n = C->lx.tok.len, i = 0, o = 0;
        char *buf = (char *)malloc(n + 1);
        if (!buf) { fail(C, "内存不足"); return 0; }
        while (i < n) {
            if (s[i] == '\\' && i + 1 < n) {
                i++;
                switch (s[i]) {
                case 'n': buf[o++] = '\n'; break;
                case 't': buf[o++] = '\t'; break;
                case 'r': buf[o++] = '\r'; break;
                case '0': buf[o++] = '\0'; break;
                case '\\': buf[o++] = '\\'; break;
                case '"': buf[o++] = '"'; break;
                case '\'': buf[o++] = '\''; break;
                default: buf[o++] = s[i]; break;
                }
                i++;
            } else buf[o++] = s[i++];
        }
        *out = imp_str_new(buf, o);
        free(buf);
        break;
    }
    case TK_KW:
        if (C->lx.tok.ival == KW_TRUE) { *out = imp_v_bool(1); break; }
        if (C->lx.tok.ival == KW_FALSE) { *out = imp_v_bool(0); break; }
        if (C->lx.tok.ival == KW_NIL) { *out = imp_v_nil(); break; }
        fail(C, "默认值只支持字面量（数字、字符串、true/false/nil）");
        return 0;
    default:
        fail(C, "默认值只支持字面量（数字、字符串、true/false/nil）");
        return 0;
    }
    next(C);
    return 1;
}
static void compile_fn_def(Comp *C)
{
    const char *name;
    size_t nlen;
    ImpFunc *child;
    FnState saved;
    ImpV childv;
    uint32_t line = C->lx.tok.line;
    char nbuf[128];
    char capbuf[96];
    size_t caplen = 0;
    int is_method = C->in_class;
    uint16_t cslot = C->class_slot;

    next(C);
    if (C->lx.tok.kind != TK_ID) { fail(C, "def 后面要跟函数名"); return; }
    name = C->lx.tok.start;
    nlen = C->lx.tok.len;
    {
        size_t cn = nlen < (sizeof(nbuf) - 1) ? nlen : (sizeof(nbuf) - 1);
        memcpy(nbuf, name, cn);
        nbuf[cn] = 0;
    }
    if (is_method) cstr_app(&C->cur_clsm, nbuf, strlen(nbuf));   /* 契约层：类体里每个 def 都记名字 */
    next(C);

    child = imp_func_new(nbuf, 0);
    if (!child) { fail(C, "内存不足"); return; }
    childv = imp_func_value(child);
    imp_gc_push_temp(childv);

    saved = C->fs;
    C->fs.fn = child;
    C->fs.locals = NULL;
    C->fs.nlocals = C->fs.clocals = 0;
    C->fs.maxlocals = 0;
    C->fs.is_top = 0;
    C->in_class = 0;                 /* 方法体里再写 def 就是普通局部函数 */
    /* 嵌套 def 要能捕获外层局部/形参（对齐全量后端：`def outer(base)` 里
       `def inner()` 读 base 必须拿到 7，而不是当全局名报 E1008）。
       方法不接父链：它的调用约定里没有 self 之外的捕获，接了反而会生成用不上的 upval。 */
    C->fs.parent = is_method ? NULL : &saved;
    C->fs.ncaps = 0;

    expect(C, TK_LP, "def 后面缺少 '('");
    if (is_method) {
        /* 方法一律把 self 当第 0 个形参：类体里的 def 首参不是 self 就补一个。
         * 这样 `def __init__(self, x)` 和 `def hi()` 在 VM 里是同一套调用约定 */
        if (!(C->lx.tok.kind == TK_ID && C->lx.tok.len == 4 &&
              memcmp(C->lx.tok.start, "self", 4) == 0)) {
            local_declare(C, "self", 4);
            child->arity = 1;
        }
    }
    if (C->lx.tok.kind != TK_RP) {
        int seen_def = 0;   /* 见过默认值之后，后面的形参必须也有（默认值只能在末尾） */
        for (;;) {
            if (C->lx.tok.kind != TK_ID) { fail(C, "参数名不合法"); break; }
            local_declare(C, C->lx.tok.start, C->lx.tok.len);
            child->arity = (uint16_t)(child->arity + 1);
            next(C);
            if (accept(C, TK_COLON)) skip_type_ann(C);   /* def f(x: int) 的注解 */
            if (accept(C, TK_ASSIGN)) {                  /* 默认值：字面量存进函数常量池 */
                ImpV dv;
                if (child->ndefs >= 8) { fail(C, "默认值最多 8 个"); break; }
                if (!def_literal(C, &dv)) break;
                /* 字面量后面只能跟 , 或 )：`def f(a = 1 + 2)` 要报"只支持字面量"，
                   不能把 1 收下再把 `+ 2` 留到 expect(RP) 那里变成"缺少 ')'"的误导信息 */
                if (C->lx.tok.kind != TK_COMMA && C->lx.tok.kind != TK_RP) {
                    fail(C, "默认值只支持字面量（数字、字符串、true/false/nil），不能写表达式");
                    break;
                }
                child->defc[child->ndefs++] = imp_chunk_add_const(&child->chunk, dv);
                seen_def = 1;
            } else if (seen_def) {
                fail(C, "带默认值的形参必须放在最后");
                break;
            }
            if (accept(C, TK_COMMA)) continue;
            break;
        }
    }
    expect(C, TK_RP, "缺少 ')'");
    if (!C->failed && C->lx.tok.kind == TK_ARROW) { next(C); skip_type_ann(C); }
    compile_body(C);
    if (!C->failed) {
        imp_emit(chunk_of(C), OP_NIL, line);
        imp_emit(chunk_of(C), OP_RET, line);
    }
    child->nlocals = (uint16_t)C->fs.maxlocals;
    child->nupvals = (uint16_t)C->fs.ncaps;

    {
        int i;
        for (i = 0; i < C->fs.ncaps && caplen + 2 <= sizeof(capbuf); i++) {
            int outer = C->fs.caps[i].outer;
            capbuf[caplen++] = (char)(outer & 0xFF);
            capbuf[caplen++] = (char)((outer >> 8) & 0xFF);
        }
        for (i = 0; i < C->fs.nlocals; i++) free(C->fs.locals[i].name);
        free(C->fs.locals);
        for (i = 0; i < C->fs.ncaps; i++) free(C->fs.caps[i].name);
        for (i = 0; i < C->nconsts; i++) free(C->consts[i]);
    }
    C->fs = saved;
    C->in_class = is_method;        /* 回到类体上下文，下一个 def 还是方法 */
    imp_gc_pop_temps(1);
    if (C->failed) return;

    if (!is_method && child->nupvals) {
        /* 有捕获就是用 OP_CLOSURE 现搭闭包；没有捕获仍走更便宜的 OP_BUILD_FUNC */
        imp_emit(chunk_of(C), OP_CLOSURE, line);
        imp_emit_u32(chunk_of(C), add_const(C, childv), line);
        imp_emit_u32(chunk_of(C), add_const(C, imp_str_new(capbuf, caplen)), line);
    } else {
        imp_emit(chunk_of(C), OP_BUILD_FUNC, line);
        imp_emit_u32(chunk_of(C), add_const(C, childv), line);
    }
    if (is_method) {
        /* 方法先落进一个临时槽，再写进类体的成员字典：名字 → 函数 */
        int slot = local_declare(C, name, nlen);
        uint32_t ci = add_const(C, name_const(C, name, nlen));
        imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
        imp_emit_u16(chunk_of(C), (uint16_t)slot, line);
        imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
        imp_emit_u16(chunk_of(C), cslot, line);
        imp_emit(chunk_of(C), OP_CONST, line);
        imp_emit_u32(chunk_of(C), ci, line);
        imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
        imp_emit_u16(chunk_of(C), (uint16_t)slot, line);
        imp_emit(chunk_of(C), OP_STORE_SUBSCR, line);
        return;
    }
    if (C->fs.is_top) {
        imp_emit(chunk_of(C), OP_STORE_GLOBAL, line);
        imp_emit_u32(chunk_of(C), add_const(C, name_const(C, name, nlen)), line);
    } else {
        int slot = local_declare(C, name, nlen);
        imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
        imp_emit_u16(chunk_of(C), (uint16_t)slot, line);
    }
}

static void compile_while(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    uint32_t start, jexit, jback;
    next(C);
    start = chunk_of(C)->len;
    loop_push(C, start);
    compile_expr(C);
    jexit = imp_emit_jump(chunk_of(C), OP_JUMP_IF_FALSE, line);
    compile_block(C);
    jback = imp_emit_jump(chunk_of(C), OP_JUMP, line);
    imp_patch_jump_to(chunk_of(C), jback, start);
    imp_patch_jump(chunk_of(C), jexit);
    loop_pop(C, chunk_of(C)->len);
}

static void compile_for(Comp *C)
{
    /* for v in seq { } → 两个隐藏槽位（序列、下标）+ 一个用户变量，退化成 while */
    uint32_t line = C->lx.tok.line;
    uint16_t seq_slot, idx_slot, var_slot;
    uint32_t start, jexit, jback, jto_cond;
    char *vname;
    size_t vlen;

    next(C);
    if (C->lx.tok.kind != TK_ID) { fail(C, "for 后面要跟变量名"); return; }
    vlen = C->lx.tok.len;
    vname = (char *)malloc(vlen + 1);
    if (!vname) { fail(C, "内存不足"); return; }
    memcpy(vname, C->lx.tok.start, vlen);
    vname[vlen] = 0;
    next(C);
    if (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_IN) next(C);
    else { fail(C, "for 语句缺少 in"); free(vname); return; }

    seq_slot = (uint16_t)C->fs.maxlocals++;
    idx_slot = (uint16_t)C->fs.maxlocals++;
    compile_expr(C);
    imp_emit(chunk_of(C), OP_ITERKEYS, line);   /* 字典转键列表，其余容器原样 */
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
    imp_emit_u16(chunk_of(C), seq_slot, line);
    imp_emit(chunk_of(C), OP_INT, line);
    imp_emit_i32(chunk_of(C), 0, line);
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
    imp_emit_u16(chunk_of(C), idx_slot, line);

    jto_cond = imp_emit_jump(chunk_of(C), OP_JUMP, line);   /* 先去判条件，条件在尾部 */
    start = chunk_of(C)->len;
    loop_push(C, start);

    var_slot = (uint16_t)local_declare(C, vname, vlen);
    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
    imp_emit_u16(chunk_of(C), seq_slot, line);
    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
    imp_emit_u16(chunk_of(C), idx_slot, line);
    imp_emit(chunk_of(C), OP_SUBSCR, line);
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
    imp_emit_u16(chunk_of(C), var_slot, line);

    compile_block(C);

    /* continue 落在这里：先把下标加一，再去判条件，绝不重复取同一个元素 */
    if (C->loop_depth > 0) C->loops[C->loop_depth - 1].cont = chunk_of(C)->len;
    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
    imp_emit_u16(chunk_of(C), idx_slot, line);
    imp_emit(chunk_of(C), OP_INT, line);
    imp_emit_i32(chunk_of(C), 1, line);
    imp_emit(chunk_of(C), OP_ADD, line);
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
    imp_emit_u16(chunk_of(C), idx_slot, line);

    imp_patch_jump_to(chunk_of(C), jto_cond, chunk_of(C)->len);   /* 条件区 */
    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
    imp_emit_u16(chunk_of(C), idx_slot, line);
    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
    imp_emit_u16(chunk_of(C), seq_slot, line);
    imp_emit(chunk_of(C), OP_LEN, line);
    imp_emit(chunk_of(C), OP_LT, line);
    jexit = imp_emit_jump(chunk_of(C), OP_JUMP_IF_FALSE, line);

    jback = imp_emit_jump(chunk_of(C), OP_JUMP, line);
    imp_patch_jump_to(chunk_of(C), jback, start);
    imp_patch_jump(chunk_of(C), jexit);
    loop_pop(C, chunk_of(C)->len);
    free(vname);
}

/* 语句体统一入口：`{ }`、换行 + 缩进、或者同一行的一条语句（if a print(1) else print(2)） */
static void compile_body(Comp *C)
{
    if (C->failed) return;
    if (C->lx.tok.kind == TK_COLON) next(C);
    if (C->lx.tok.kind == TK_LBRACE || C->lx.tok.kind == TK_NEWLINE || C->lx.tok.kind == TK_INDENT) {
        compile_block(C);
        return;
    }
    compile_stmt(C);                                  /* 单行体：只吃一条语句，不碰换行 */
}

/* 当前记号已经指向条件表达式本身（if / elif / else if 后面的第一格） */
static void compile_if_cond(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    uint32_t jelse;
    compile_expr(C);
    jelse = imp_emit_jump(chunk_of(C), OP_JUMP_IF_FALSE, line);
    compile_body(C);
    skip_seps(C);
    if (C->lx.tok.kind == TK_KW && (C->lx.tok.ival == KW_ELSE || C->lx.tok.ival == KW_ELIF)) {
        int is_elif = (C->lx.tok.ival == KW_ELIF);
        uint32_t jend = imp_emit_jump(chunk_of(C), OP_JUMP, line);
        next(C);
        imp_patch_jump(chunk_of(C), jelse);
        if (is_elif) {
            compile_if_cond(C);                  /* elif 就是 else + if：条件已经在手上，直接接着编 */
        } else {
            skip_seps(C);
            if (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_IF) {
                next(C);
                compile_if_cond(C);
            } else {
                compile_body(C);
            }
        }
        imp_patch_jump(chunk_of(C), jend);
    } else {
        imp_patch_jump(chunk_of(C), jelse);
    }
}

/* 类型注解只做语法通过，不进字节码：核心是动态类型，注解是给静态检查用的。
 * 这里吞掉 `int` / `str` / `list` / `a.b` / `int | nil` 这类写法。 */
static void skip_type_ann(Comp *C)
{
    int guard = 0;
    while (!C->failed && guard++ < 64) {
        int k = C->lx.tok.kind;
        if (k == TK_ID) { next(C); continue; }
        if (k == TK_DOT || k == TK_BOR || k == TK_BAND) { next(C); continue; }
        if (k == TK_LB) {                       /* list[int] 之类 */
            int depth = 0;
            while (!C->failed && C->lx.tok.kind != TK_EOF) {
                if (C->lx.tok.kind == TK_LB) depth++;
                else if (C->lx.tok.kind == TK_RB) { depth--; if (depth <= 0) { next(C); break; } }
                next(C);
            }
            continue;
        }
        break;
    }
}

/* 分隔符（换行/分号）在语句流里没有意义，统一在这里吃掉 */
static void skip_seps(Comp *C)
{
    while (!C->failed && (C->lx.tok.kind == TK_NEWLINE || C->lx.tok.kind == TK_SEMI)) next(C);
}

static int at_block_end(Comp *C)
{
    int k = C->lx.tok.kind;
    return k == TK_RBRACE || k == TK_DEDENT || k == TK_EOF;
}

/* 两种块写法都支持：
 *   { 语句 }            —— v3 兼容层、以及一行写完的场景
 *   换行 + 缩进          —— Impor 主写法（没有冒号） */
static void compile_block(Comp *C)
{
    if (!C->failed && C->lx.tok.kind == TK_COLON) next(C);  /* 兼容 `def f():` 这类老写法 */
    skip_seps(C);
    if (C->lx.tok.kind == TK_LBRACE) {
        next(C);
        for (;;) {
            skip_seps(C);
            if (at_block_end(C) || C->failed) break;
            if (C->lx.tok.kind == TK_RBRACE) break;
            compile_stmt(C);
        }
        expect(C, TK_RBRACE, "缺少 '}'");
        return;
    }
    if (C->lx.tok.kind != TK_INDENT) { fail(C, "语句块要用 { } 或者换行 + 缩进"); return; }
    next(C);
    for (;;) {
        skip_seps(C);
        if (at_block_end(C) || C->failed) break;
        compile_stmt(C);
    }
    if (C->lx.tok.kind == TK_DEDENT && !C->failed) next(C);
}

/* `名字[...]` 后面跟的是不是 '='（用来区分下标赋值和下标取值） */
static int assign_follows_subscripts(Comp *C)
{
    Lexer save = C->lx;
    int saved_failed = C->failed;
    int depth = 0, res = 0;

    if (C->lx.tok.kind == TK_LB) {
        for (;;) {
            if (C->lx.tok.kind != TK_LB) break;
            depth = 0;
            do {
                if (C->lx.tok.kind == TK_LB) depth++;
                else if (C->lx.tok.kind == TK_RB) depth--;
                else if (C->lx.tok.kind == TK_EOF) break;
                next(C);
            } while (depth > 0 && C->lx.tok.kind != TK_EOF);
            if (C->lx.tok.kind != TK_LB) break;
        }
        res = (C->lx.tok.kind == TK_ASSIGN);
    }
    C->lx = save;
    C->failed = saved_failed;
    return res;
}

/* 复合赋值记号 → 对应的二元运算；不是复合赋值返回 -1 */
static int assign_op_of(int kind)
{
    switch (kind) {
    case TK_ADD_ASSIGN: return OP_ADD;
    case TK_SUB_ASSIGN: return OP_SUB;
    case TK_MUL_ASSIGN: return OP_MUL;
    case TK_DIV_ASSIGN: return OP_DIV;
    case TK_MOD_ASSIGN: return OP_MOD;
    case TK_POW_ASSIGN: return OP_POW;
    default: return -1;
    }
}

/* exception AppError / exception A(B)：就是一个带 msg 字段的类。
 * 字段顺序里 msg 排第一，正好让 struct 语义把 new A("xx") 的第一个实参填进去 */
static void compile_exception(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    char *cname, *pname = NULL;
    size_t clen, plen = 0;
    uint16_t mslot;
    int has_parent = 0;
    uint32_t nci, ci;

    next(C);
    if (C->lx.tok.kind != TK_ID) { fail(C, "exception 后面要跟名字"); return; }
    clen = C->lx.tok.len;
    cname = (char *)malloc(clen + 1);
    if (!cname) { fail(C, "内存不足"); return; }
    memcpy(cname, C->lx.tok.start, clen);
    cname[clen] = 0;
    next(C);
    if (C->lx.tok.kind == TK_LP) {
        next(C);
        if (C->lx.tok.kind == TK_ID) {
            plen = C->lx.tok.len;
            pname = (char *)malloc(plen + 1);
            if (!pname) { fail(C, "内存不足"); free(cname); return; }
            memcpy(pname, C->lx.tok.start, plen);
            pname[plen] = 0;
            has_parent = 1;
            next(C);
        }
        expect(C, TK_RP, "缺少 ')'");
    }
    if (C->lx.tok.kind == TK_COLON) next(C);

    mslot = (uint16_t)C->fs.maxlocals++;
    imp_emit(chunk_of(C), OP_BUILD_DICT, line);
    imp_emit_u16(chunk_of(C), 0, line);
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
    imp_emit_u16(chunk_of(C), mslot, line);
    /* members["msg"] = "" */
    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
    imp_emit_u16(chunk_of(C), mslot, line);
    ci = add_const(C, name_const(C, "msg", 3));
    imp_emit(chunk_of(C), OP_CONST, line);
    imp_emit_u32(chunk_of(C), ci, line);
    imp_emit(chunk_of(C), OP_CONST, line);
    imp_emit_u32(chunk_of(C), add_const(C, imp_str_new("", 0)), line);
    imp_emit(chunk_of(C), OP_STORE_SUBSCR, line);
    /* members["__exc__"] = true
     * 运行期靠这个标记把「异常实例」和普通实例分开：str(e) 要打成
     * 「类型: 消息」，普通实例仍然是 <obj>。自举侧 rt_err_obj 就是这个口径，
     * 以前 VM 只会打 <obj>，catch e 之后一 print 就对不上。 */
    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
    imp_emit_u16(chunk_of(C), mslot, line);
    imp_emit(chunk_of(C), OP_CONST, line);
    imp_emit_u32(chunk_of(C), add_const(C, name_const(C, "__exc__", 7)), line);
    imp_emit(chunk_of(C), OP_TRUE, line);
    imp_emit(chunk_of(C), OP_STORE_SUBSCR, line);

    if (has_parent) load_name(C, pname, plen);
    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
    imp_emit_u16(chunk_of(C), mslot, line);
    nci = add_const(C, name_const(C, cname, clen));
    imp_emit(chunk_of(C), has_parent ? OP_BUILD_CLASS_EXT : OP_BUILD_CLASS, line);
    imp_emit_u32(chunk_of(C), nci, line);
    imp_emit(chunk_of(C), OP_STORE_GLOBAL, line);
    imp_emit_u32(chunk_of(C), add_const(C, name_const(C, cname, clen)), line);
    free(cname);
    free(pname);
}

/* raise A("x") / raise 表达式：栈上最后只剩异常值，交给 OP_THROW */
static void compile_raise(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    next(C);
    if (!C->failed && C->lx.tok.kind == TK_ID) {
        char *nm;
        size_t l = C->lx.tok.len;
        nm = (char *)malloc(l + 1);
        if (!nm) { fail(C, "内存不足"); return; }
        memcpy(nm, C->lx.tok.start, l);
        nm[l] = 0;
        next(C);
        if (C->lx.tok.kind == TK_LP) {           /* 带实参：等价于 new A(...) */
            uint16_t argc = 0;
            next(C);
            load_name(C, nm, l);
            if (C->lx.tok.kind != TK_RP) {
                for (;;) {
                    compile_expr(C);
                    argc++;
                    if (!accept(C, TK_COMMA)) break;
                }
            }
            expect(C, TK_RP, "缺少 ')'");
            imp_emit(chunk_of(C), OP_NEW, line);
            imp_emit_u16(chunk_of(C), argc, line);
            imp_emit(chunk_of(C), OP_CALL, line);
            imp_emit_u16(chunk_of(C), (uint16_t)(argc + 1), line);
            /* CALL 之后栈顶是 __init__ 的返回值，它下面那格才是实例（NEW 的结果位） */
            imp_emit(chunk_of(C), OP_POP, line);
            free(nm);
        } else {                                 /* 裸名字：当成全局值直接抛 */
            load_name(C, nm, l);
            free(nm);
        }
    } else {
        compile_expr(C);
    }
    imp_emit(chunk_of(C), OP_THROW, line);
}

/* try / catch 类型 / catch 类型 / finally。
 * catch 链编成一串「DUP + 类名 + INSTANCE_OF + 不匹配就往下跳」，
 * 一个都不匹配就原样重抛；有 finally 时先把待抛的值存起来，等 finally 跑完再抛 */
static void compile_try(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    uint16_t pend = (uint16_t)C->fs.maxlocals++;
    uint32_t jtry;
    uint32_t jends[32];
    int nj = 0, i;
    int has_finally = 0;

    next(C);                                     /* 吃 try */
    imp_emit(chunk_of(C), OP_NIL, line);
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
    imp_emit_u16(chunk_of(C), pend, line);

    jtry = imp_emit_jump(chunk_of(C), OP_TRY, line);
    compile_block(C);
    if (!C->failed) {
        imp_emit(chunk_of(C), OP_END_TRY, line);
        if (nj < 32) jends[nj++] = imp_emit_jump(chunk_of(C), OP_JUMP, line);
    }
    imp_patch_jump(chunk_of(C), jtry);           /* 异常落点：栈顶就是异常值 */

    for (;;) {
        skip_seps(C);
        if (C->failed) break;
        if (!(C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_CATCH)) break;
        next(C);
        /* catch 的四种写法，逐条对齐自举侧（bootstrap\imporc.impor 的
         * 「catch [类型] 变量 块」）：
         *   catch (e) { }    → 通配，绑到 e
         *   catch { }        → 通配，不绑
         *   catch Type e     → 只接 Type，绑到 e
         *   catch e { }      → 通配，绑到 e
         * 最后一条以前被当成「按类型过滤」，于是 catch e 的块里一用 e 就
         * NameError：自举侧一直把单个标识符当变量名，两边对不上，这里改齐。 */
        if (C->lx.tok.kind == TK_LP) {
            int wslot = -1;
            next(C);
            if (C->lx.tok.kind == TK_ID) { wslot = local_declare(C, C->lx.tok.start, C->lx.tok.len); next(C); }
            expect(C, TK_RP, "catch 缺少 ')'");
            if (wslot >= 0) {
                imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
                imp_emit_u16(chunk_of(C), (uint16_t)wslot, line);
            } else {
                imp_emit(chunk_of(C), OP_POP, line);
            }
            compile_block(C);
            if (!C->failed && nj < 32) jends[nj++] = imp_emit_jump(chunk_of(C), OP_JUMP, line);
            break;
        }
        if (C->lx.tok.kind != TK_ID) {                 /* catch { }：通配，不绑 */
            imp_emit(chunk_of(C), OP_POP, line);
            compile_block(C);
            if (!C->failed && nj < 32) jends[nj++] = imp_emit_jump(chunk_of(C), OP_JUMP, line);
            break;
        }
        {
            char *cn;
            size_t cl = C->lx.tok.len;
            cn = (char *)malloc(cl + 1);
            if (!cn) { fail(C, "内存不足"); break; }
            memcpy(cn, C->lx.tok.start, cl);
            cn[cl] = 0;
            next(C);
            if (C->lx.tok.kind == TK_ID) {             /* catch Type e */
                int slot = local_declare(C, C->lx.tok.start, C->lx.tok.len);
                uint32_t jnomatch;
                next(C);
                imp_emit(chunk_of(C), OP_DUP, line);
                load_name(C, cn, cl);
                imp_emit(chunk_of(C), OP_INSTANCE_OF, line);
                jnomatch = imp_emit_jump(chunk_of(C), OP_JUMP_IF_FALSE, line);
                imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
                imp_emit_u16(chunk_of(C), (uint16_t)slot, line);
                free(cn);
                compile_block(C);
                if (!C->failed && nj < 32) jends[nj++] = imp_emit_jump(chunk_of(C), OP_JUMP, line);
                imp_patch_jump(chunk_of(C), jnomatch);
            } else {                                    /* catch e：通配，绑到 e */
                int wslot = local_declare(C, cn, cl);
                free(cn);
                imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
                imp_emit_u16(chunk_of(C), (uint16_t)wslot, line);
                compile_block(C);
                if (!C->failed && nj < 32) jends[nj++] = imp_emit_jump(chunk_of(C), OP_JUMP, line);
                break;                                  /* 通配之后不可能再匹配别的类型 */
            }
        }
    }

    /* 走到这里说明类型都不匹配：有 finally 先记账，否则直接抛 */
    skip_seps(C);
    has_finally = (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_FINALLY);
    if (has_finally) {
        imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
        imp_emit_u16(chunk_of(C), pend, line);
    } else {
        imp_emit(chunk_of(C), OP_THROW, line);
    }

    for (i = 0; i < nj; i++) imp_patch_jump(chunk_of(C), jends[i]);   /* 正常/已处理 → finally 起点 */
    if (has_finally) {
        uint32_t jend;
        next(C);                                  /* 吃 finally */
        compile_block(C);
        imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
        imp_emit_u16(chunk_of(C), pend, line);
        jend = imp_emit_jump(chunk_of(C), OP_JUMP_IF_FALSE, line);
        imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
        imp_emit_u16(chunk_of(C), pend, line);
        imp_emit(chunk_of(C), OP_THROW, line);
        imp_patch_jump(chunk_of(C), jend);
    }
}

/* import 名字 [as 别名]：把模块命名空间（一张字典）绑到全局名上 */
static void compile_import(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    char buf[256];
    size_t blen;

    next(C);                                     /* 吃 import */
    if (C->lx.tok.kind != TK_ID) { fail(C, "import 后面要跟模块名"); return; }
    blen = 0;
    for (;;) {                                   /* a.b.c → a/b/c */
        size_t need = C->lx.tok.len + 1;
        if (blen + need >= sizeof(buf)) { fail(C, "模块名太长"); return; }
        memcpy(buf + blen, C->lx.tok.start, C->lx.tok.len);
        blen += C->lx.tok.len;
        buf[blen] = 0;
        next(C);
        if (C->lx.tok.kind != TK_DOT) break;
        buf[blen++] = '/';
        buf[blen] = 0;
        next(C);
        if (C->lx.tok.kind != TK_ID) { fail(C, "点号后面要跟模块名"); return; }
    }

    load_name(C, "__import__", 10);              /* 先压 callee，CALL 的约定是 [callee, args...] */
    imp_emit(chunk_of(C), OP_CONST, line);
    imp_emit_u32(chunk_of(C), add_const(C, name_const(C, buf, blen)), line);
    imp_emit(chunk_of(C), OP_CALL, line);
    imp_emit_u16(chunk_of(C), 1, line);          /* __import__("<name>") */

    if (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_AS) {
        next(C);
        if (C->lx.tok.kind != TK_ID) { fail(C, "as 后面要跟名字"); return; }
        imp_emit(chunk_of(C), OP_STORE_GLOBAL, line);
        imp_emit_u32(chunk_of(C), add_const(C, name_const(C, C->lx.tok.start, C->lx.tok.len)), line);
        next(C);
        return;
    }
    {
        /* 绑到最末一段的名字上：import std.collections → 变量名 collections */
        const char *slash = strrchr(buf, '/');
        const char *bn = slash ? slash + 1 : buf;
        imp_emit(chunk_of(C), OP_STORE_GLOBAL, line);
        imp_emit_u32(chunk_of(C), add_const(C, name_const(C, bn, strlen(bn))), line);
    }
}

/* from 模块 import a, b [as x]：模块字典按 key 取出来绑到全局名 */
static void compile_from(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    char buf[256];
    size_t blen;

    next(C);                                     /* 吃 from */
    if (C->lx.tok.kind != TK_ID) { fail(C, "from 后面要跟模块名"); return; }
    blen = 0;
    for (;;) {
        size_t need = C->lx.tok.len + 1;
        if (blen + need >= sizeof(buf)) { fail(C, "模块名太长"); return; }
        memcpy(buf + blen, C->lx.tok.start, C->lx.tok.len);
        blen += C->lx.tok.len;
        buf[blen] = 0;
        next(C);
        if (C->lx.tok.kind != TK_DOT) break;
        buf[blen++] = '/';
        buf[blen] = 0;
        next(C);
        if (C->lx.tok.kind != TK_ID) { fail(C, "点号后面要跟模块名"); return; }
    }
    if (!(C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_IMPORT)) { fail(C, "from ... import 缺少 import"); return; }
    next(C);

    load_name(C, "__import__", 10);
    imp_emit(chunk_of(C), OP_CONST, line);
    imp_emit_u32(chunk_of(C), add_const(C, name_const(C, buf, blen)), line);
    imp_emit(chunk_of(C), OP_CALL, line);
    imp_emit_u16(chunk_of(C), 1, line);          /* 栈：[模块字典] */

    for (;;) {
        char nm[256];
        size_t nl;
        if (C->lx.tok.kind != TK_ID) { fail(C, "import 后面要跟名字"); break; }
        if (C->lx.tok.len >= sizeof(nm)) { fail(C, "名字太长"); break; }
        memcpy(nm, C->lx.tok.start, C->lx.tok.len);
        nl = C->lx.tok.len;
        nm[nl] = 0;
        next(C);
        if (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_AS) {
            next(C);
            if (C->lx.tok.kind != TK_ID) { fail(C, "as 后面要跟名字"); break; }
            /* 别名：取完直接绑到别名上 */
            imp_emit(chunk_of(C), OP_DUP, line);
            imp_emit(chunk_of(C), OP_CONST, line);
            imp_emit_u32(chunk_of(C), add_const(C, name_const(C, nm, nl)), line);
            imp_emit(chunk_of(C), OP_SUBSCR, line);
            imp_emit(chunk_of(C), OP_STORE_GLOBAL, line);
            imp_emit_u32(chunk_of(C), add_const(C, name_const(C, C->lx.tok.start, C->lx.tok.len)), line);
            next(C);
        } else {
            imp_emit(chunk_of(C), OP_DUP, line);
            imp_emit(chunk_of(C), OP_CONST, line);
            imp_emit_u32(chunk_of(C), add_const(C, name_const(C, nm, nl)), line);
            imp_emit(chunk_of(C), OP_SUBSCR, line);
            imp_emit(chunk_of(C), OP_STORE_GLOBAL, line);
            imp_emit_u32(chunk_of(C), add_const(C, name_const(C, nm, nl)), line);
        }
        if (!accept(C, TK_COMMA)) break;
    }
    imp_emit(chunk_of(C), OP_POP, line);          /* 丢掉模块字典本身 */
}

/* 收尾调用交给 VM 的 WITH_EXIT：__exit__(nil,nil,nil) 优先，否则 close()，
 * 都没有就压个 nil。前端只负责压对象、调用、POP 掉返回值 */
static void emit_call_exit(Comp *C, uint32_t line)
{
    imp_emit(chunk_of(C), OP_WITH_EXIT, line);
}

/* with EXPR as NAME：__enter__ 有就用返回值，没有就直接用对象本身；
 * 收尾优先 __exit__（三参），否则 close()。异常路径也走一遍收尾再原样抛 */
static void compile_with(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    uint16_t obj_slot = (uint16_t)C->fs.maxlocals++;
    uint16_t pend = (uint16_t)C->fs.maxlocals++;
    uint16_t name_slot;
    uint32_t jtry, jends[8];
    int nj = 0, i;

    next(C);                                     /* 吃 with */
    compile_expr(C);
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
    imp_emit_u16(chunk_of(C), obj_slot, line);

    name_slot = 0;
    if (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_AS) {
        next(C);
        if (C->lx.tok.kind == TK_ID) {
            name_slot = (uint16_t)local_declare(C, C->lx.tok.start, C->lx.tok.len);
            next(C);
        } else { fail(C, "as 后面要跟名字"); return; }
    } else { fail(C, "with 后面要跟 as 名字"); return; }

    /* name = __enter__() 若有，否则 obj（整段交给 VM 的 WITH_ENTER） */
    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
    imp_emit_u16(chunk_of(C), obj_slot, line);
    imp_emit(chunk_of(C), OP_WITH_ENTER, line);
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
    imp_emit_u16(chunk_of(C), name_slot, line);

    imp_emit(chunk_of(C), OP_NIL, line);
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
    imp_emit_u16(chunk_of(C), pend, line);

    {   /* with 体执行期间登记对象槽位，return 时才能补收尾 */
        int wi = C->nwiths;
        if (wi < 16) C->withs[wi] = obj_slot;
        C->nwiths = wi + 1;
        jtry = imp_emit_jump(chunk_of(C), OP_TRY, line);
        compile_block(C);
        if (!C->failed) {
            imp_emit(chunk_of(C), OP_END_TRY, line);
            if (nj < 8) jends[nj++] = imp_emit_jump(chunk_of(C), OP_JUMP, line);
        }
        C->nwiths = wi;
    }
    {   /* 异常路径：记下异常，收尾后重抛 */
        uint32_t jok = imp_emit_jump(chunk_of(C), OP_JUMP, line);
        imp_patch_jump(chunk_of(C), jtry);
        imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
        imp_emit_u16(chunk_of(C), pend, line);
        imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
        imp_emit_u16(chunk_of(C), obj_slot, line);
        emit_call_exit(C, line);
        imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
        imp_emit_u16(chunk_of(C), pend, line);
        imp_emit(chunk_of(C), OP_THROW, line);
        imp_patch_jump(chunk_of(C), jok);
    }
    for (i = 0; i < nj; i++) imp_patch_jump(chunk_of(C), jends[i]);   /* 正常路径：收尾 */

    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
    imp_emit_u16(chunk_of(C), obj_slot, line);
    emit_call_exit(C, line);
    imp_emit(chunk_of(C), OP_POP, line);
}

/* 整块跳过（interface 里的方法声明体只是规范，不生成代码） */
static void skip_block(Comp *C)
{
    if (!C->failed && C->lx.tok.kind == TK_COLON) next(C);
    skip_seps(C);
    if (C->lx.tok.kind == TK_LBRACE) {
        int depth = 0;
        while (!C->failed && C->lx.tok.kind != TK_EOF) {
            if (C->lx.tok.kind == TK_LBRACE) depth++;
            else if (C->lx.tok.kind == TK_RBRACE) { depth--; if (depth <= 0) { next(C); return; } }
            next(C);
        }
        return;
    }
    if (C->lx.tok.kind == TK_INDENT) {
        int depth = 0;
        while (!C->failed && C->lx.tok.kind != TK_EOF) {
            if (C->lx.tok.kind == TK_INDENT) depth++;
            else if (C->lx.tok.kind == TK_DEDENT) { depth--; if (depth <= 0) { next(C); return; } }
            next(C);
        }
        return;
    }
    /* 单行声明：跳到行尾 */
    while (!C->failed && C->lx.tok.kind != TK_EOF &&
           C->lx.tok.kind != TK_NEWLINE && C->lx.tok.kind != TK_DEDENT &&
           C->lx.tok.kind != TK_RBRACE) next(C);
}

/* ---- 契约层辅助（E1014）----
 * 方法名单统一存成「名字 + 空格」的串：类体解析时就地追加，检查时线性扫一遍。
 * 名字都在几十个量级，不引入哈希表，省下的复杂度留给报错文本。 */
static void cstr_app(char **acc, const char *s, size_t n)
{
    size_t old = *acc ? strlen(*acc) : 0;
    char *q = (char *)realloc(*acc, old + n + 2);
    if (!q) return;
    memcpy(q + old, s, n);
    q[old + n] = ' ';
    q[old + n + 1] = 0;
    *acc = q;
}

static int cstr_has(const char *list, const char *s, size_t n)
{
    const char *p = list;
    if (!list) return 0;
    while (*p) {
        const char *q = p;
        while (*q && *q != ' ') q++;
        if ((size_t)(q - p) == n && memcmp(p, s, n) == 0) return 1;
        p = *q ? q + 1 : q;
    }
    return 0;
}

static int find_if_idx(Comp *C, const char *n, size_t len)
{
    int i;
    for (i = 0; i < C->nifs; i++)
        if (strlen(C->ifs[i].name) == len && memcmp(C->ifs[i].name, n, len) == 0) return i;
    return -1;
}

static int find_cls_idx(Comp *C, const char *n, size_t len)
{
    int i;
    for (i = 0; i < C->ncls; i++)
        if (strlen(C->cls[i].name) == len && memcmp(C->cls[i].name, n, len) == 0) return i;
    return -1;
}

/* 类或它的祖先链里有没有这个方法。父类方法算实现（自举侧同口径）。 */
static int cls_has_method(Comp *C, int ci, const char *n, size_t len)
{
    int guard = 0;
    while (ci >= 0 && guard++ < 64) {
        if (cstr_has(C->cls[ci].methods, n, len)) return 1;
        if (!C->cls[ci].parent) return 0;
        ci = find_cls_idx(C, C->cls[ci].parent, strlen(C->cls[ci].parent));
    }
    return 0;
}

/* 扫一个块体，只记 def 的名字（interface 的签名体不生成代码）。
 * 返回 1 = 扫完，0 = 不是块（语法错由调用方兜底）。 */
static int scan_defs(Comp *C, char **acc)
{
    int kind = C->lx.tok.kind;
    int depth = 0;
    /* 进 scan_defs 时扫描位置停在声明那一行的行尾（NEWLINE），
     * 块起点 INDENT 在它后面，必须先把行尾吃掉，否则会被当成「单行声明」
     * 直接返回，def 行就漏给语句解析器去报「表达式不完整」。 */
    while (!C->failed && kind == TK_NEWLINE) { next(C); kind = C->lx.tok.kind; }
    if (kind == TK_COLON) {
        next(C);
        while (!C->failed && C->lx.tok.kind == TK_NEWLINE) next(C);
        kind = C->lx.tok.kind;
    }
    if (kind == TK_LBRACE || kind == TK_INDENT) {
        int close = (kind == TK_LBRACE) ? TK_RBRACE : TK_DEDENT;
        int open = (kind == TK_LBRACE) ? TK_LBRACE : TK_INDENT;
        next(C);
        while (!C->failed && C->lx.tok.kind != TK_EOF) {
            int k = C->lx.tok.kind;
            if (k == open) { depth++; next(C); continue; }
            if (k == close) {
                if (depth == 0) { next(C); return 1; }
                depth--; next(C); continue;
            }
            if (depth == 0 && k == TK_KW && C->lx.tok.ival == KW_DEF) {
                next(C);
                if (C->lx.tok.kind == TK_ID) { cstr_app(acc, C->lx.tok.start, C->lx.tok.len); next(C); }
                continue;
            }
            next(C);
        }
        return 0;
    }
    while (!C->failed && C->lx.tok.kind != TK_EOF &&
           C->lx.tok.kind != TK_NEWLINE && C->lx.tok.kind != TK_DEDENT) next(C);
    return 1;
}
/* interface Shape / interface B(A)：纯契约，运行期只是个空类，
 * 所以编译成「成员表为空的类对象」，implements 时查都不查——静态检查的活交给别的阶段 */
static void compile_interface(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    char *iname, *pname = NULL;
    size_t ilen, plen = 0;
    int has_parent = 0;
    uint32_t nci;

    next(C);
    if (C->lx.tok.kind != TK_ID) { fail(C, "interface 后面要跟名字"); return; }
    ilen = C->lx.tok.len;
    iname = (char *)malloc(ilen + 1);
    if (!iname) { fail(C, "内存不足"); return; }
    memcpy(iname, C->lx.tok.start, ilen);
    iname[ilen] = 0;
    next(C);
    if (C->lx.tok.kind == TK_LP) {
        next(C);
        if (C->lx.tok.kind == TK_ID) {
            plen = C->lx.tok.len;
            pname = (char *)malloc(plen + 1);
            if (!pname) { fail(C, "内存不足"); free(iname); return; }
            memcpy(pname, C->lx.tok.start, plen);
            pname[plen] = 0;
            has_parent = 1;
            next(C);
            while (accept(C, TK_COMMA)) { if (C->lx.tok.kind == TK_ID) next(C); }
        }
        expect(C, TK_RP, "缺少 ')'");
    }
    {
        /* 以前直接 skip_block：签名体被整块扔掉，implements 时没有任何东西可查。
         * 现在扫一遍只记方法名，运行期照样是个空类（代码生成一字未动）。 */
        char *ims = NULL;
        scan_defs(C, &ims);
        if (!C->failed) {
            if (has_parent) {
                int pi = find_if_idx(C, pname, plen);
                if (pi >= 0 && C->ifs[pi].methods) {
                    const char *q = C->ifs[pi].methods;
                    while (*q) {
                        const char *e = q;
                        while (*e && *e != ' ') e++;
                        if (e > q) cstr_app(&ims, q, (size_t)(e - q));
                        q = *e ? e + 1 : e;
                    }
                }
            }
            if (C->nifs < (int)(sizeof(C->ifs) / sizeof(C->ifs[0]))) {
                char *nm = (char *)malloc(ilen + 1);
                if (nm) {
                    memcpy(nm, iname, ilen);
                    nm[ilen] = 0;
                    C->ifs[C->nifs].name = nm;
                    C->ifs[C->nifs].methods = ims;
                    C->nifs++;
                } else {
                    free(ims);
                }
            } else {
                free(ims);
            }
        }
    }
    if (C->failed) { free(iname); free(pname); return; }

    if (has_parent) load_name(C, pname, plen);
    imp_emit(chunk_of(C), OP_BUILD_DICT, line);
    imp_emit_u16(chunk_of(C), 0, line);
    nci = add_const(C, name_const(C, iname, ilen));
    imp_emit(chunk_of(C), has_parent ? OP_BUILD_CLASS_EXT : OP_BUILD_CLASS, line);
    imp_emit_u32(chunk_of(C), nci, line);
    imp_emit(chunk_of(C), OP_STORE_GLOBAL, line);
    imp_emit_u32(chunk_of(C), add_const(C, name_const(C, iname, ilen)), line);
    free(iname);
    free(pname);
}

/* enum Color { RED, GREEN, BLUE } / 缩进写法。
 * 枚举就是一个「成员全是整数」的类对象：这样 Color.RED 走的还是属性访问那条现成的路，
 * VM 和 GET_ATTR 一个字都不用改。没写 = 值的成员从上一次的 +1 接着排。 */
static void compile_enum(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    char *cname;
    size_t clen;
    uint16_t mslot;
    uint32_t nci;
    int n = 0, brace = 0;
    int32_t nextv = 0;

    next(C);
    if (C->lx.tok.kind != TK_ID) { fail(C, "enum 后面要跟名字"); return; }
    clen = C->lx.tok.len;
    cname = (char *)malloc(clen + 1);
    if (!cname) { fail(C, "内存不足"); return; }
    memcpy(cname, C->lx.tok.start, clen);
    cname[clen] = 0;
    next(C);

    mslot = (uint16_t)C->fs.maxlocals++;      /* 占一个槽位只为跟 class 保持同一套栈序 */

    skip_seps(C);
    if (C->lx.tok.kind == TK_LBRACE) { brace = 1; next(C); }
    else if (C->lx.tok.kind == TK_INDENT) next(C);
    else { fail(C, "enum 成员表要用 { } 或者换行 + 缩进"); free(cname); return; }

    for (;;) {
        skip_seps(C);
        if (C->failed) break;
        if (brace) {
            if (C->lx.tok.kind == TK_RBRACE || C->lx.tok.kind == TK_EOF) break;
        } else {
            if (C->lx.tok.kind == TK_DEDENT || C->lx.tok.kind == TK_EOF) break;
        }
        if (C->lx.tok.kind != TK_ID) { fail(C, "enum 成员名不合法"); break; }
        imp_emit(chunk_of(C), OP_CONST, line);
        imp_emit_u32(chunk_of(C), add_const(C, name_const(C, C->lx.tok.start, C->lx.tok.len)), line);
        next(C);
        if (accept(C, TK_ASSIGN)) {
            if (C->lx.tok.kind == TK_INT && !C->lx.tok.i64big) { nextv = C->lx.tok.ival; next(C); }
            else { fail(C, "enum 成员的值只支持整数字面量"); break; }
        }
        imp_emit(chunk_of(C), OP_INT, line);
        imp_emit_i32(chunk_of(C), nextv, line);
        nextv++;
        n++;
        if (accept(C, TK_COMMA)) continue;
    }
    if (brace) expect(C, TK_RBRACE, "缺少 '}'");
    else if (C->lx.tok.kind == TK_DEDENT && !C->failed) next(C);
    if (C->failed) { free(cname); return; }

    imp_emit(chunk_of(C), OP_BUILD_DICT, line);
    imp_emit_u16(chunk_of(C), (uint16_t)n, line);
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);      /* 成员表先进槽位，再当类成员表用 */
    imp_emit_u16(chunk_of(C), mslot, line);
    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
    imp_emit_u16(chunk_of(C), mslot, line);
    nci = add_const(C, name_const(C, cname, clen));
    imp_emit(chunk_of(C), OP_BUILD_CLASS, line);
    imp_emit_u32(chunk_of(C), nci, line);
    imp_emit(chunk_of(C), OP_STORE_GLOBAL, line);
    imp_emit_u32(chunk_of(C), add_const(C, name_const(C, cname, clen)), line);
    free(cname);
}

/* match x / switch x：case 常量 → 比较后条件跳转；case 名字 → 绑定变量后无条件执行；
 * default → 无条件。整体编成一条 if/elif 链，没有新指令。 */
static void compile_match(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    uint16_t tv = (uint16_t)C->fs.maxlocals++;
    uint32_t jends[64];
    int nj = 0, brace = 0, i;
    uint32_t jnext = 0;
    int have_jnext = 0;

    next(C);                                   /* 吃 match */
    compile_expr(C);
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
    imp_emit_u16(chunk_of(C), tv, line);

    skip_seps(C);
    if (C->lx.tok.kind == TK_LBRACE) { brace = 1; next(C); }
    else if (C->lx.tok.kind == TK_INDENT) next(C);
    else { fail(C, "match 体要用 { } 或者换行 + 缩进"); return; }

    for (;;) {
        skip_seps(C);
        if (C->failed) break;
        if (brace) {
            if (C->lx.tok.kind == TK_RBRACE || C->lx.tok.kind == TK_EOF) break;
        } else {
            if (C->lx.tok.kind == TK_DEDENT || C->lx.tok.kind == TK_EOF) break;
        }
        if (C->lx.tok.kind != TK_KW ||
            (C->lx.tok.ival != KW_CASE && C->lx.tok.ival != KW_DEFAULT)) {
            fail(C, "match 体里只能写 case / default");
            break;
        }
        if (C->lx.tok.ival == KW_DEFAULT) {
            next(C);
            if (have_jnext) { imp_patch_jump(chunk_of(C), jnext); have_jnext = 0; }
            compile_block(C);
            break;                              /* default 之后不会再有 case */
        }
        next(C);                                /* 吃 case */
        if (have_jnext) { imp_patch_jump(chunk_of(C), jnext); have_jnext = 0; }
        {
            /* 整行只有一个名字 → 变量绑定；否则当常量表达式比相等 */
            Lexer save = C->lx;
            int is_bind = 0;
            if (C->lx.tok.kind == TK_ID) {
                next(C);
                if (C->lx.tok.kind == TK_NEWLINE || C->lx.tok.kind == TK_DEDENT ||
                    C->lx.tok.kind == TK_EOF || C->lx.tok.kind == TK_RBRACE) is_bind = 1;
            }
            C->lx = save;
            C->failed = 0;
            if (is_bind) {
                int slot = local_declare(C, C->lx.tok.start, C->lx.tok.len);
                next(C);
                imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
                imp_emit_u16(chunk_of(C), tv, line);
                imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
                imp_emit_u16(chunk_of(C), (uint16_t)slot, line);
            } else {
                uint32_t jf;
                imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
                imp_emit_u16(chunk_of(C), tv, line);
                compile_expr(C);
                imp_emit(chunk_of(C), OP_EQ, line);
                jf = imp_emit_jump(chunk_of(C), OP_JUMP_IF_FALSE, line);
                jnext = jf;
                have_jnext = 1;
            }
        }
        compile_block(C);
        if (nj < 64) jends[nj++] = imp_emit_jump(chunk_of(C), OP_JUMP, line);
    }
    if (brace) expect(C, TK_RBRACE, "缺少 '}'");
    else if (C->lx.tok.kind == TK_DEDENT && !C->failed) next(C);
    if (have_jnext) imp_patch_jump(chunk_of(C), jnext);
    for (i = 0; i < nj; i++) imp_patch_jump(chunk_of(C), jends[i]);
}

/* 类体扫完之后做三件事：登记本类（含父类名）、检查 implements 的接口存在、
 * 检查接口列出的方法在类或父链里都有实现。
 * 返回 1 表示失败（六段式错误已经写进 C->err）。 */
static int check_class_contract(Comp *C, const char *cname, size_t clen,
                                const char *pname, size_t plen, int has_parent,
                                const char *impls, uint32_t line, int is_abs)
{
    int ci = -1;

    if (!C->failed) {
        if (C->ncls < (int)(sizeof(C->cls) / sizeof(C->cls[0]))) {
            ci = C->ncls++;
            C->cls[ci].name = (char *)malloc(clen + 1);
            if (C->cls[ci].name) {
                memcpy(C->cls[ci].name, cname, clen);
                C->cls[ci].name[clen] = 0;
            }
            C->cls[ci].methods = C->cur_clsm;      /* 所有权交给登记表 */
            C->cur_clsm = NULL;
            C->cls[ci].parent = NULL;
            if (has_parent) {
                C->cls[ci].parent = (char *)malloc(plen + 1);
                if (C->cls[ci].parent) {
                    memcpy(C->cls[ci].parent, pname, plen);
                    C->cls[ci].parent[plen] = 0;
                }
            }
        } else {
            free(C->cur_clsm);
            C->cur_clsm = NULL;
        }
    }
    if (C->failed || !impls || ci < 0) return C->failed;

    {
        const char *q = impls;
        while (*q && !C->failed) {
            const char *tok = q;
            const char *e = q;
            size_t nlen;
            int ii;
            char what[512];
            while (*e && *e != ' ') e++;
            nlen = (size_t)(e - tok);
            q = *e ? e + 1 : e;
            if (nlen == 0) continue;
            ii = find_if_idx(C, tok, nlen);
            if (ii < 0) {
                snprintf(what, sizeof(what),
                         "%s implements %.*s，但 %.*s 不是本文件里声明过的 interface",
                         cname, (int)nlen, tok, (int)nlen, tok);
                fail6_at(C, line, "E1014", "ContractError", what,
                    "implements 后面只能写本文件里用 interface 声明过的名字；类也能 implements 另一个 interface。",
                    "检查接口名拼写，或先在本文件里补上对应 interface 的声明。");
                return 1;
            }
            {
                const char *m = C->ifs[ii].methods;
                while (m && *m && !C->failed) {
                    const char *me = m;
                    size_t mlen;
                    while (*me && *me != ' ') me++;
                    mlen = (size_t)(me - m);
                    if (mlen > 0 && !is_abs && !cls_has_method(C, ci, m, mlen)) {
                        char what2[512];
                        snprintf(what2, sizeof(what2),
                                 "%s 声明 implements %s，但没有实现 %.*s",
                                 cname, C->ifs[ii].name, (int)mlen, m);
                        fail6_at(C, line, "E1014", "ContractError", what2,
                            "接口里列出的每个方法都必须在类（含基类）里有一个真实实现；只声明不实现会把契约变成空话。",
                            "补齐这个方法的实现，或把接口从 implements 列表里去掉（实在要留空壳就写成 abstract class）。");
                        return 1;
                    }
                    m = *me ? me + 1 : me;
                }
            }
        }
    }
    return C->failed;
}
/* class 名 / class 名(父类) + 缩进类体：方法进成员表、var 变成字段默认值，
 * 最后 OP_BUILD_CLASS(_EXT) 把成员表包成类并写进全局 */
static void compile_class(Comp *C)
{
    uint32_t line = C->lx.tok.line;
    char *cname, *pname = NULL;
    size_t clen, plen = 0;
    uint16_t mslot, saved_slot = C->class_slot;
    int has_parent = 0, saved_in_class = C->in_class;
    uint32_t nci;
    char *impls = NULL;                    /* implements 名单：名字 + 空格 */
    char *saved_clsm = C->cur_clsm;
    int   is_abs = C->cur_abs;
    C->cur_clsm = NULL;                    /* 本类自己的方法名单从空开始 */
    C->cur_abs = 0;

    next(C);
    if (C->lx.tok.kind != TK_ID) { free(saved_clsm); free(impls); C->cur_clsm = NULL; fail(C, "class 后面要跟类名"); return; }
    clen = C->lx.tok.len;
    cname = (char *)malloc(clen + 1);
    if (!cname) { fail(C, "内存不足"); return; }
    memcpy(cname, C->lx.tok.start, clen);
    cname[clen] = 0;
    next(C);

    if (C->lx.tok.kind == TK_LP) {          /* class 子(父) */
        next(C);
        if (C->lx.tok.kind == TK_ID) {
            plen = C->lx.tok.len;
            pname = (char *)malloc(plen + 1);
            if (!pname) { fail(C, "内存不足"); free(cname); return; }
            memcpy(pname, C->lx.tok.start, plen);
            pname[plen] = 0;
            has_parent = 1;
            next(C);
            while (accept(C, TK_COMMA)) { next(C); }   /* 多继承暂不支持，语法上跳过 */
        }
        expect(C, TK_RP, "缺少 ')'");
    }
    if (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_IMPLEMENTS) {
        next(C);
        while (!C->failed) {
            int k = C->lx.tok.kind;
            if (k == TK_ID) { cstr_app(&impls, C->lx.tok.start, C->lx.tok.len); next(C); continue; }
            if (k == TK_DOT || k == TK_COMMA) { next(C); continue; }
            break;
        }
    }
    if (C->lx.tok.kind == TK_COLON) { next(C); }

    mslot = (uint16_t)C->fs.maxlocals++;
    imp_emit(chunk_of(C), OP_BUILD_DICT, line);
    imp_emit_u16(chunk_of(C), 0, line);
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
    imp_emit_u16(chunk_of(C), mslot, line);

    C->in_class = 1;
    C->class_slot = mslot;
    compile_block(C);
    C->in_class = saved_in_class;
    C->class_slot = saved_slot;
    /* 契约检查必须在生成类构造代码之前：不满足契约就一个字节都不要产出。 */
    if (!C->failed)
        check_class_contract(C, cname, clen, pname, plen, has_parent, impls, line, is_abs);
    free(impls);
    C->cur_clsm = saved_clsm;
    if (C->failed) { free(cname); free(pname); return; }

    nci = add_const(C, name_const(C, cname, clen));
    if (has_parent) load_name(C, pname, plen);     /* 栈序：[父类, 成员表] */
    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
    imp_emit_u16(chunk_of(C), mslot, line);
    imp_emit(chunk_of(C), has_parent ? OP_BUILD_CLASS_EXT : OP_BUILD_CLASS, line);
    imp_emit_u32(chunk_of(C), nci, line);
    imp_emit(chunk_of(C), OP_STORE_GLOBAL, line);  /* 类一定进全局：方法体里要能 new 到自己 */
    imp_emit_u32(chunk_of(C), add_const(C, name_const(C, cname, clen)), line);
    free(cname);
    free(pname);
}

/* 名字打头的语句：普通赋值 / 下标赋值 / 复合赋值 / 普通表达式 */
static int compile_ident_stmt(Comp *C)
{
    Lexer start = C->lx;
    const char *name = C->lx.tok.start;
    size_t nlen = C->lx.tok.len;
    uint32_t line = C->lx.tok.line;
    char *nm;

    nm = (char *)malloc(nlen + 1);
    if (!nm) { fail(C, "内存不足"); return 0; }
    memcpy(nm, name, nlen);
    nm[nlen] = 0;
    next(C);

    if (C->lx.tok.kind == TK_DOT) {          /* obj.attr = v / obj.attr op= v / obj.m() */
        size_t l2 = strlen(nm);
        load_name(C, nm, l2);
        for (;;) {
            char abuf[128];
            size_t alen;
            uint32_t ci;
            if (C->lx.tok.kind != TK_DOT) break;
            next(C);
            if (C->lx.tok.kind != TK_ID && C->lx.tok.kind != TK_KW) { fail(C, "'.' 后面要跟属性名"); free(nm); return 0; }
            if (C->lx.tok.kind == TK_KW) {
                const char *kt = kw_text(C->lx.tok.ival);
                alen = strlen(kt);
                if (alen >= sizeof(abuf)) alen = sizeof(abuf) - 1;
                memcpy(abuf, kt, alen);
            } else {
                alen = C->lx.tok.len < sizeof(abuf) - 1 ? C->lx.tok.len : sizeof(abuf) - 1;
                memcpy(abuf, C->lx.tok.start, alen);
            }
            abuf[alen] = 0;
            next(C);
            ci = add_const(C, name_const(C, abuf, alen));
            if (C->lx.tok.kind == TK_LP) {          /* 方法调用 */
                uint16_t argc = 0;
                next(C);
                if (C->lx.tok.kind != TK_RP) {
                    for (;;) {
                        compile_expr(C);
                        argc++;
                        if (accept(C, TK_COMMA)) continue;
                        break;
                    }
                }
                expect(C, TK_RP, "缺少 ')'");
                imp_emit(chunk_of(C), OP_CALL_METHOD, line);
                imp_emit_u16(chunk_of(C), (uint16_t)ci, line);
                imp_emit_u16(chunk_of(C), argc, line);
                continue;
            }
            {
                int aop = assign_op_of(C->lx.tok.kind);
                if (C->lx.tok.kind == TK_ASSIGN) {
                    next(C);
                    compile_expr(C);
                    imp_emit(chunk_of(C), OP_SET_ATTR, line);
                    imp_emit_u32(chunk_of(C), ci, line);
                    free(nm);
                    return 0;
                }
                if (aop >= 0) {                     /* obj.a += v → DUP 拿一次旧值 */
                    next(C);
                    imp_emit(chunk_of(C), OP_DUP, line);
                    imp_emit(chunk_of(C), OP_GET_ATTR, line);
                    imp_emit_u32(chunk_of(C), ci, line);
                    compile_expr(C);
                    imp_emit(chunk_of(C), (uint8_t)aop, line);
                    imp_emit(chunk_of(C), OP_SET_ATTR, line);
                    imp_emit_u32(chunk_of(C), ci, line);
                    free(nm);
                    return 0;
                }
                imp_emit(chunk_of(C), OP_GET_ATTR, line);
                imp_emit_u32(chunk_of(C), ci, line);
            }
        }
        free(nm);
        return 0;
    }

    if (!C->failed && (C->lx.tok.kind == TK_ASSIGN || assign_op_of(C->lx.tok.kind) >= 0)
        && is_const_name(C, nm, nlen)) {
        {
            char wbuf[192];
            snprintf(wbuf, sizeof(wbuf), "常量 %.*s 不可修改", (int)nlen, nm);
            fail6(C, "E1009", "ConstError", wbuf,
                  "const 声明后只能读；改值必须回到声明处。",
                  "把声明处的 const 改成 var，或删掉这行赋值。");
        }
        free(nm);
        return 0;
    }

    if (C->lx.tok.kind == TK_ASSIGN) {
        next(C);
        compile_expr(C);
        store_name(C, nm, nlen);
        free(nm);
        return 0;
    }

    {
        int aop = assign_op_of(C->lx.tok.kind);
        if (aop >= 0) {                       /* a += 1 就是 a = a + 1，读一次写一次 */
            next(C);
            load_name(C, nm, nlen);
            compile_expr(C);
            imp_emit(chunk_of(C), (uint8_t)aop, line);
            store_name(C, nm, nlen);
            free(nm);
            return 0;
        }
    }

    if (C->lx.tok.kind == TK_LB && assign_follows_subscripts(C)) {
        size_t l2 = strlen(nm);
        load_name(C, nm, l2);
        for (;;) {
            if (C->lx.tok.kind != TK_LB) break;
            next(C);
            compile_expr(C);
            expect(C, TK_RB, "缺少 ']'");
            if (C->lx.tok.kind == TK_LB) { imp_emit(chunk_of(C), OP_SUBSCR, line); continue; }
            break;
        }
        {
            int aop2 = assign_op_of(C->lx.tok.kind);
            if (aop2 >= 0) {
                /* x[i] op= v  →  x[i] = x[i] op v。此刻栈上是 [容器, 下标]，
                 * 两个临时槽位保证下标只算一遍（下标的副作用不能跑两次）。 */
                uint16_t ti = (uint16_t)C->fs.maxlocals++;
                uint16_t tv = (uint16_t)C->fs.maxlocals++;
                next(C);
                imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
                imp_emit_u16(chunk_of(C), ti, line);
                imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
                imp_emit_u16(chunk_of(C), ti, line);
                imp_emit(chunk_of(C), OP_SUBSCR, line);
                imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
                imp_emit_u16(chunk_of(C), tv, line);
                load_name(C, nm, nlen);
                imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
                imp_emit_u16(chunk_of(C), ti, line);
                imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
                imp_emit_u16(chunk_of(C), tv, line);
                compile_expr(C);
                imp_emit(chunk_of(C), (uint8_t)aop2, line);
                imp_emit(chunk_of(C), OP_STORE_SUBSCR, line);
                imp_emit(chunk_of(C), OP_NIL, line);
                free(nm);
                return 0;
            }
        }
        expect(C, TK_ASSIGN, "缺少 '='");
        compile_expr(C);
        imp_emit(chunk_of(C), OP_STORE_SUBSCR, line);
        imp_emit(chunk_of(C), OP_NIL, line);
        free(nm);
        return 0;
    }

    /* 普通表达式：词法位置退回名字处，走通用表达式解析 */
    C->lx = start;
    C->failed = 0;
    compile_expr(C);
    free(nm);
    return 1;
}

/* 返回 1 表示该语句在栈上留下一个值 */
static int compile_stmt(Comp *C)
{
    uint32_t line = C->lx.tok.line;

    if (C->lx.tok.kind == TK_SEMI || C->lx.tok.kind == TK_NEWLINE) { next(C); return 0; }
    if (C->lx.tok.kind == TK_EOF || C->lx.tok.kind == TK_DEDENT || C->lx.tok.kind == TK_RBRACE) return 0;

    /* pass：空语句。类体、函数体想留空时必须有个东西站着——
       定义 `class MyErr(Exception)` 这种"只继承、不加东西"的类以前只能硬塞
       `var x = 0`。只有单独占一条语句时才算 pass，`pass = 1` 仍按普通名字走。 */
    if (C->lx.tok.kind == TK_ID && C->lx.tok.len == 4 && memcmp(C->lx.tok.start, "pass", 4) == 0) {
        Lexer save = C->lx;
        int   sf = C->failed;
        next(C);
        if (!C->failed && (C->lx.tok.kind == TK_NEWLINE || C->lx.tok.kind == TK_SEMI ||
                           C->lx.tok.kind == TK_DEDENT  || C->lx.tok.kind == TK_RBRACE ||
                           C->lx.tok.kind == TK_EOF)) return 0;
        C->lx = save;
        C->failed = sf;
    }

    /* export：模块导出修饰词 / 导出名单。自举侧一直认两种写法：
         `export def xxx`（修饰定义）与 `export xxx`（名单式导出）。
       原生前端以前把 export 当普通标识符 —— impor/std/*.impor 里每条 export
       都会在模块加载时抛 E1008「名字未定义：export」，于是整层标准库
       在原生 VM 上一行都跑不起来。导出语义按「模块顶层全都可见」实现
       （与 self-host 的可见性一致），所以这里只把 export 当修饰词吃掉。 */
    if (C->lx.tok.kind == TK_ID && C->lx.tok.len == 6 && memcmp(C->lx.tok.start, "export", 6) == 0) {
        Lexer save = C->lx;
        int   sf = C->failed;
        next(C);
        if (!C->failed && C->lx.tok.kind == TK_KW) return compile_stmt(C);
        if (!C->failed && C->lx.tok.kind == TK_ID &&
            ((C->lx.tok.len == 8 && memcmp(C->lx.tok.start, "readonly", 8) == 0) ||
             (C->lx.tok.len == 6 && memcmp(C->lx.tok.start, "static", 6) == 0)))
            return compile_stmt(C);
        if (!C->failed && C->lx.tok.kind == TK_ID) {
            /* `export 名字`：名单式导出，没有代码可生成，整行跳过 */
            next(C);
            if (!C->failed && (C->lx.tok.kind == TK_NEWLINE || C->lx.tok.kind == TK_SEMI ||
                               C->lx.tok.kind == TK_DEDENT  || C->lx.tok.kind == TK_RBRACE ||
                               C->lx.tok.kind == TK_EOF)) return 0;
        }
        C->lx = save;
        C->failed = sf;
    }

    if (C->lx.tok.kind == TK_KW) {
        switch (C->lx.tok.ival) {
        case KW_VAR:
        case KW_CONST: {
            char *nm;
            size_t l;
            int  isk = (C->lx.tok.ival == KW_CONST);
            next(C);
            if (C->lx.tok.kind != TK_ID) { fail(C, "var 后面要跟变量名"); return 0; }
            l = C->lx.tok.len;
            nm = (char *)malloc(l + 1);
            if (!nm) { fail(C, "内存不足"); return 0; }
            memcpy(nm, C->lx.tok.start, l);
            nm[l] = 0;
            next(C);
            if (!C->failed && C->lx.tok.kind == TK_COLON) { next(C); skip_type_ann(C); }
            if (accept(C, TK_ASSIGN)) compile_expr(C);
            else imp_emit(chunk_of(C), OP_NIL, line);
            if (isk) add_const_name(C, nm, l);
            if (C->in_class) {                 /* var x = 1 在类体里 = 字段默认值 */
                uint32_t ci = add_const(C, name_const(C, nm, l));
                uint16_t tv = (uint16_t)C->fs.maxlocals++;
                imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
                imp_emit_u16(chunk_of(C), tv, line);
                imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
                imp_emit_u16(chunk_of(C), C->class_slot, line);
                imp_emit(chunk_of(C), OP_CONST, line);
                imp_emit_u32(chunk_of(C), ci, line);
                imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
                imp_emit_u16(chunk_of(C), tv, line);
                imp_emit(chunk_of(C), OP_STORE_SUBSCR, line);
                free(nm);
                return 0;
            }
            if (C->fs.is_top) {
                imp_emit(chunk_of(C), OP_STORE_GLOBAL, line);
                imp_emit_u32(chunk_of(C), add_const(C, name_const(C, nm, l)), line);
            } else {
                int slot = local_declare(C, nm, l);
                imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
                imp_emit_u16(chunk_of(C), (uint16_t)slot, line);
            }
            free(nm);
            return 0;
        }
        case KW_DEF:
            compile_fn_def(C);
            return 0;
        case KW_IF:
            next(C);
            compile_if_cond(C);
            return 0;
        case KW_INTERFACE:
            compile_interface(C);
            return 0;
        case KW_TRY:
            compile_try(C);
            return 0;
        case KW_RAISE:
            compile_raise(C);
            return 0;
        case KW_EXCEPTION:
            compile_exception(C);
            return 0;
        case KW_WITH:
            compile_with(C);
            return 0;
        case KW_ABSTRACT:                  /* abstract class：允许接口方法只声明不实现 */
            next(C);
            if (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_CLASS) {
                C->cur_abs = 1;
                compile_class(C);
                C->cur_abs = 0;
            }
            else fail(C, "abstract 后面要跟 class");
            return 0;
        case KW_ENUM:
            compile_enum(C);
            return 0;
        case KW_MATCH:
            compile_match(C);
            return 0;
        case KW_CLASS:
            compile_class(C);
            return 0;
        case KW_SET:                       /* set a = 1 / set a += 1：和裸赋值等价 */
            next(C);
            if (C->failed) return 0;
            if (C->lx.tok.kind == TK_ID) return compile_ident_stmt(C);
            return 0;
        /* 5.19：global / nonlocal 是 5.17 的保留字，但 VM 的词法表里一直没有它们，
         * 于是 `global set total = 0` 被当成「名字 global」去 LOAD_GLOBAL，
         * 报错是 "名字未定义：global" —— 把人往拼写上引的假报错。
         * global 现在真正实现：无视同名局部，强制读写模块作用域。
         * nonlocal 见下面 case：VM 的捕获是按值拷贝，写不回外层，明确拒绝。 */
        case KW_GLOBAL: {
            uint32_t gline = C->lx.tok.line;
            const char *gp;
            size_t glen;
            char *gn;
            next(C);                                  /* 吃 global */
            if (C->lx.tok.kind == TK_KW && C->lx.tok.ival == KW_SET) next(C);
            if (C->lx.tok.kind != TK_ID) { fail(C, "global 后面要跟变量名，例如 global set total = 0"); return 0; }
            gp = C->lx.tok.start;
            glen = C->lx.tok.len;
            gn = (char *)malloc(glen + 1);
            if (!gn) { fail(C, "内存不足"); return 0; }
            memcpy(gn, gp, glen);
            gn[glen] = 0;
            next(C);
            if (C->lx.tok.kind == TK_ASSIGN) {
                next(C);
                compile_expr(C);
                store_global_forced(C, gn, glen, gline);
            } else {
                int aop = assign_op_of(C->lx.tok.kind);
                if (aop >= 0) {
                    next(C);
                    load_global_forced(C, gn, glen, gline);
                    compile_expr(C);
                    imp_emit(chunk_of(C), (uint8_t)aop, gline);
                    store_global_forced(C, gn, glen, gline);
                }
                /* 光声明 `global x` 不赋值：只登记，让它后面的裸 set x = 也知道是全局 */
                else reg_global(C, gn, glen);
            }
            free(gn);
            return 0;
        }
        case KW_NONLOCAL:
            /* 宁可编译期就拒绝，也不许「名字未定义：nonlocal」这种假报错，
             * 更不许把它当普通赋值悄悄写进本层局部（那才是真正的静默算错）。
             * 要做对，捕获必须从「按值拷贝」改成「引用（cell）」，
             * 那是 L_CLOSURE 那一整套的改动，不是补一个关键字的事。 */
            fail6_at(C, C->lx.tok.line, "E1016", "NotSupportedError",
                     "nonlocal 暂不支持在 VM 后端使用",
                     "VM 的闭包捕获是按值拷贝，写 upval 只改闭包自己的副本，回不到外层函数；"
                     "硬实现会让「改了外层变量」变成假象。",
                     "改用 list/dict 承载跨层状态（arr[1] = 新值 是引用语义，两后端都正确），"
                     "或用 impor build 把脚本编成原生产物（C 后端支持 nonlocal）。");
            return 0;
        case KW_IMPORT:
            compile_import(C);
            return 0;
        case KW_FROM:
            compile_from(C);
            return 0;
        case KW_WHILE:
            compile_while(C);
            return 0;
        case KW_FOR:
            compile_for(C);
            return 0;
        case KW_RETURN:
            next(C);
            if (at_block_end(C) || C->lx.tok.kind == TK_NEWLINE || C->lx.tok.kind == TK_SEMI)
                imp_emit(chunk_of(C), OP_NIL, line);
            else compile_expr(C);
            /* 返回值已经在栈顶，先把活跃的 with 倒序收尾（每次收尾都自平衡），再返回 */
            {
                int wi;
                for (wi = C->nwiths - 1; wi >= 0; wi--) {
                    imp_emit(chunk_of(C), OP_LOAD_LOCAL, line);
                    imp_emit_u16(chunk_of(C), C->withs[wi], line);
                    imp_emit(chunk_of(C), OP_WITH_EXIT, line);
                    imp_emit(chunk_of(C), OP_POP, line);
                }
            }
            imp_emit(chunk_of(C), OP_RET, line);
            return 0;
        case KW_BREAK:
            next(C);
            if (C->loop_depth > 0)
                loop_add(&C->loops[C->loop_depth - 1].breaks,
                         &C->loops[C->loop_depth - 1].nbreaks,
                         &C->loops[C->loop_depth - 1].cbreaks,
                         (int)imp_emit_jump(chunk_of(C), OP_JUMP, line));
            else fail(C, "break 不在循环里");
            return 0;
        case KW_CONTINUE:
            next(C);
            if (C->loop_depth > 0)
                loop_add(&C->loops[C->loop_depth - 1].conts,
                         &C->loops[C->loop_depth - 1].nconts,
                         &C->loops[C->loop_depth - 1].cconts,
                         (int)imp_emit_jump(chunk_of(C), OP_JUMP, line));
            else fail(C, "continue 不在循环里");
            return 0;
        default:
            compile_expr(C);
            return 1;
        }
    }

    if (C->lx.tok.kind == TK_ID) return compile_ident_stmt(C);

    if (C->lx.tok.kind == TK_LBRACE) { compile_block(C); return 0; }

    compile_expr(C);
    return 1;
}

/* ================= 入口 ================= */

/* 出错之后的恢复：把这条语句剩下的记号吃掉，停在下一行行首。
 * 返回 0 = 推不动了，调用方必须收尾（不是「没问题」）。 */
static int recover_next_line(Comp *C, uint32_t from_line)
{
    int guard = 0;

    /* 括号没闭合时，词法器把后面的换行全吞了（paren_depth 抑制 NEWLINE），
     * 于是「下一行」在记号流里根本不存在。这时候按行恢复会把整段代码
     * 都当成同一条语句的残骸，越恢复越乱、报出一串假的「缺少 ')'」。
     * 实测过：一个 `print(add(1, 2)` 能一路报 8 行。宁可只报这一条。 */
    if (C->lx.paren_depth > 0) return 0;

    while (C->lx.tok.kind != TK_EOF && C->lx.tok.line <= from_line) {
        next(C);
        if (C->lx.failed) return 0;      /* 词法器卡在这个字符上，位置推不动 */
        if (++guard > 200000) return 0;
    }
    while (C->lx.tok.kind == TK_NEWLINE || C->lx.tok.kind == TK_SEMI) {
        next(C);
        if (C->lx.failed) return 0;
        if (++guard > 200000) return 0;
    }
    return C->lx.tok.kind != TK_EOF;
}

ImpFunc *imp_compile_set(const char *src, size_t len, char *err, size_t errcap, ImpDiagSet *set)
{
    Comp *C = (Comp *)calloc(1, sizeof(Comp));
    ImpFunc *top;
    ImpV topv;

    if (set) imp_diag_set_clear(set);   /* 默认「没有诊断」 */

    if (!C) return NULL;
    C->out = set;                       /* 非 NULL = 收集模式，允许 panic 恢复 */
    C->lx.src = src;
    C->lx.len = len;
    C->lx.pos = 0;
    C->lx.line = 1;

    top = imp_func_new("<main>", 0);
    if (!top) { free(C); return NULL; }
    topv = imp_func_value(top);
    imp_gc_push_temp(topv);

    C->fs.fn = top;
    C->fs.is_top = 1;
    C->fs.maxlocals = 1;              /* 槽位 0 = 脚本结果 */

    C->lx.indent_stack[0] = 0;
    C->lx.indent_n = 1;
    C->lx.at_bol = 1;

    lex_next(&C->lx);
    while (C->lx.tok.kind != TK_EOF) {
        int pushed;
        uint32_t bad_line;
        size_t   mark_pos;
        int      mark_kind;

        mark_pos  = C->lx.pos;
        mark_kind = C->lx.tok.kind;

        /* 顶层不该有裸缩进记号。函数体里出错、恢复回来时，DEDENT/INDENT 会
         * 剩在流里：compile_stmt 不认识它，既不报错也不吃记号，于是外层
         * `while (kind != TK_EOF)` 原地空转 —— 实测 def 体内一条语法错能把这
         * 个循环挂死（`def f():\n    break\n` 跑到 65 万行日志还没退出）。
         * 这里的处理就是：缩进记号在顶层没有语义，直接吃掉。 */
        if (C->lx.tok.kind == TK_INDENT || C->lx.tok.kind == TK_DEDENT) { next(C); continue; }

        if (C->lx.tok.kind == TK_NEWLINE || C->lx.tok.kind == TK_SEMI) { next(C); continue; }

        bad_line = C->lx.tok.line;
        pushed = compile_stmt(C);

        /* 防空转兜底：这一轮记号没动、也没报错，说明 compile_stmt 没认这个记号；
         * 强制推一个，推不动就收尾。少了这道闸，任何一种「不认识的记号 + 不报错」
         * 都会把编译挂死（不是慢，是永远不返回）。 */
        if (!C->failed && C->lx.tok.kind == mark_kind && C->lx.pos == mark_pos) {
            next(C);
            if (C->lx.tok.kind == mark_kind && C->lx.pos == mark_pos) break;
            continue;
        }

        if (C->failed) {
            /* 非收集模式：老行为，第一条错就停。
             * 收集模式：panic 恢复，吃到下一个行首再继续，多报几条真实错误。
             * 关键在于只在这一层恢复——内层所有 `while (!C->failed)` 照旧解开，
             * 所以半截的回填跳转只是产出不可执行的字节码，不会把解析器搞死。 */
            if (!C->out || C->stop) break;
            C->failed = 0;
            if (!recover_next_line(C, bad_line)) break;
            continue;
        }
        if (!pushed) imp_emit(chunk_of(C), OP_NIL, C->lx.tok.line);
        imp_emit(chunk_of(C), OP_STORE_LOCAL, C->lx.tok.line);
        imp_emit_u16(chunk_of(C), 0, C->lx.tok.line);
    }
    imp_emit(&top->chunk, OP_LOAD_LOCAL, C->lx.line);
    imp_emit_u16(&top->chunk, 0, C->lx.line);
    imp_emit(&top->chunk, OP_RET, C->lx.line);
    top->nlocals = (uint16_t)C->fs.maxlocals;

    if (C->failed || C->lx.failed || (set && set->n > 0)) {
        if (err && errcap) snprintf(err, errcap, "%s", C->failed ? C->err : C->lx.err);
        /* 只有词法层失败、解析器一次 fail 都没调用时，C->d 是空的。
         * 补一条结构，让宿主拿到的仍然是「码 + 位置 + 类别」。
         * 码必须查表，不能钉死：以前这里写死 E2002，于是「无法识别的字符」
         * 被报成「var 后面要跟变量名」——码和文案对不上，宿主按码分流全错。 */
        if (set && set->n == 0 && C->lx.failed) {
            ImpDiag d;
            memset(&d, 0, sizeof(d));
            d.line = (int)C->lx.line;
            d.end_line = d.line;
            snprintf(d.what, sizeof(d.what), "%s", C->lx.msg[0] ? C->lx.msg : C->lx.err);
            if (!imp_catalog_lookup(d.what, &d)) {
                /* 表里没这条文案：落「未分类」，但码和位置仍然是真的 */
                snprintf(d.code, sizeof(d.code), "%s", "E2099");
                snprintf(d.exc, sizeof(d.exc), "%s", "SyntaxError");
                snprintf(d.doc, sizeof(d.doc), "docs/errors.md#E2099");
            }
            d.line = (int)C->lx.line;      /* 查表不改进位，行号以词法器为准 */
            d.end_line = d.line;
            set->it[set->n++] = d;
        }
        top = NULL;
    } else if (err && errcap) {
        err[0] = 0;
    }

    {
        int i;
        for (i = 0; i < C->fs.nlocals; i++) free(C->fs.locals[i].name);
        free(C->fs.locals);
        for (i = 0; i < C->nconsts; i++) free(C->consts[i]);
    }
    {
        int i;
        for (i = 0; i < C->nifs; i++) { free(C->ifs[i].name); free(C->ifs[i].methods); }
        for (i = 0; i < C->ncls; i++) { free(C->cls[i].name); free(C->cls[i].methods); free(C->cls[i].parent); }
        free(C->cur_clsm);
    }
    imp_gc_pop_temps(1);
    free(C);
    return top;
}

/* 老接口：只要文本。所有既有调用方（CLI、tests、embed）继续用它。
 * 注意走的是 set=NULL 分支：出错即停，**不**做 panic 恢复，行为与 5.19 完全一致。 */
ImpFunc *imp_compile(const char *src, size_t len, char *err, size_t errcap)
{
    return imp_compile_set(src, len, err, errcap, NULL);
}

/* 单条结构化诊断：给只想要「第一处错 + 它的码」的调用方（嵌入 API 等） */
ImpFunc *imp_compile_ex(const char *src, size_t len, char *err, size_t errcap, ImpDiag *out)
{
    ImpDiagSet s;
    ImpFunc *f = imp_compile_set(src, len, err, errcap, &s);
    if (out) {
        if (s.n > 0) *out = s.it[0];
        else memset(out, 0, sizeof(*out));
    }
    return f;
}

void imp_lex_dump(const char *src, size_t len)
{
    Lexer lx;
    memset(&lx, 0, sizeof(lx));
    lx.src = src;
    lx.len = len;
    lx.line = 1;
    for (;;) {
        lex_next(&lx);
        printf("  L%-3u kind=%-2d len=%zu", lx.tok.line, lx.tok.kind, lx.tok.len);
        if (lx.tok.kind == TK_INT) printf(" ival=%d", lx.tok.ival);
        if (lx.tok.kind == TK_FLOAT) printf(" fval=%g", lx.tok.fval);
        if (lx.tok.kind == TK_ID || lx.tok.kind == TK_STR)
            printf("  \"%.*s\"", (int)lx.tok.len, lx.tok.start);
        if (lx.tok.kind == TK_KW) printf(" kw=%d", lx.tok.ival);
        printf("\n");
        if (lx.tok.kind == TK_EOF || lx.failed) break;
    }
    if (lx.failed) printf("  词法错误：%s\n", lx.err);
}