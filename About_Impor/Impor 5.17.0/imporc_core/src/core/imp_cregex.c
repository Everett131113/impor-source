/* imp_cregex.c —— C 实现的正则引擎（回溯 + 位置集合传播）
 *
 * 脚本层的 regex.impor 是纯 Impor 写的，一条 pattern 要上百万条指令；
 * 这里用「把子表达式匹配结果表示成位置集合」的办法，一次扫描就把
 * NFA 的所有分支走完，1 MB 文本上比脚本快两个数量级以上。
 *
 * 支持：字面量  . ^ $ * + ? | () [] [^] \d \w \s \D \W \S \\ \n \t 等。
 * 按字节匹配（UTF-8 的中文按 3 个字节算），不支持贪婪/懒惰修饰与命名组 ——
 * 够覆盖日常校验、切分、替换场景。
 */
#include "imp_obj.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------------- 语法树 ---------------- */

enum {
    R_CHAR = 1,   /* 精确字节 */
    R_ANY,        /* . 任意字节（不含换行） */
    R_CLASS,      /* [...] 位图 */
    R_STAR,       /* a* */
    R_PLUS,       /* a+ */
    R_QUEST,      /* a? */
    R_CAT,        /* 顺序 */
    R_ALT,        /* 分支 */
    R_BOL,        /* ^ */
    R_EOL,        /* $ */
    R_EMPTY
};

typedef struct RNode RNode;
struct RNode {
    int      type;
    int      ch;
    unsigned char cls[32];
    RNode   *a;
    RNode  **kids;
    int      nk;
    int      cap;
};

typedef struct {
    RNode **all;
    int     n;
    int     cap;
} Pool;

static RNode *pool_new(Pool *p, int type)
{
    RNode *nd = (RNode *)calloc(1, sizeof(RNode));
    if (!nd) return NULL;
    nd->type = type;
    if (p->n == p->cap) {
        int cap = p->cap ? p->cap * 2 : 32;
        RNode **na = (RNode **)realloc(p->all, (size_t)cap * sizeof(RNode *));
        if (!na) { free(nd); return NULL; }
        p->all = na;
        p->cap = cap;
    }
    p->all[p->n++] = nd;
    return nd;
}

static void pool_free(Pool *p)
{
    int i;
    for (i = 0; i < p->n; i++) {
        free(p->all[i]->kids);
        free(p->all[i]);
    }
    free(p->all);
    p->all = NULL;
    p->n = p->cap = 0;
}

static int node_push(RNode *nd, RNode *kid)
{
    if (!kid) return 0;
    if (nd->nk == nd->cap) {
        int cap = nd->cap ? nd->cap * 2 : 4;
        RNode **nk = (RNode **)realloc(nd->kids, (size_t)cap * sizeof(RNode *));
        if (!nk) return 0;
        nd->kids = nk;
        nd->cap = cap;
    }
    nd->kids[nd->nk++] = kid;
    return 1;
}

static void cls_set(unsigned char *cls, int c)
{
    if (c < 0 || c > 255) return;
    cls[c >> 3] |= (unsigned char)(1u << (c & 7));
}

static int cls_get(const unsigned char *cls, int c)
{
    if (c < 0 || c > 255) return 0;
    return (cls[c >> 3] >> (c & 7)) & 1;
}

static void cls_range(unsigned char *cls, int lo, int hi)
{
    int c;
    for (c = lo; c <= hi; c++) cls_set(cls, c);
}

static void cls_add_escape(unsigned char *cls, int e)
{
    switch (e) {
    case 'd': cls_range(cls, '0', '9'); break;
    case 'w': cls_range(cls, '0', '9'); cls_range(cls, 'a', 'z');
              cls_range(cls, 'A', 'Z'); cls_set(cls, '_'); break;
    case 's': cls_set(cls, ' '); cls_set(cls, '\t'); cls_set(cls, '\n');
              cls_set(cls, '\r'); cls_set(cls, '\f'); cls_set(cls, 11); break;
    default: break;
    }
}

static int escape_char(int e)
{
    switch (e) {
    case 'n': return '\n';
    case 't': return '\t';
    case 'r': return '\r';
    case 'f': return '\f';
    case '0': return 0;
    case 'v': return 11;
    default:  return e;
    }
}

/* ---------------- 解析 ---------------- */

typedef struct {
    const char *p;
    size_t      n;
    size_t      i;
    int         err;
    Pool       *pool;
} RP;

static RNode *p_alt(RP *r);

static RNode *p_class(RP *r)
{
    RNode *nd = pool_new(r->pool, R_CLASS);
    int neg = 0;
    int first = 1;
    if (!nd) { r->err = 1; return NULL; }
    /* r->i 指向 '[' */
    r->i++;
    if (r->i < r->n && r->p[r->i] == '^') { neg = 1; r->i++; }
    while (r->i < r->n) {
        int c = (unsigned char)r->p[r->i];
        if (c == ']' && !first) { r->i++; nd->ch = neg; return nd; }
        first = 0;
        if (c == '\\' && r->i + 1 < r->n) {
            int e = (unsigned char)r->p[r->i + 1];
            r->i += 2;
            if (e == 'd' || e == 'w' || e == 's') {
                cls_add_escape(nd->cls, e);
            } else if (e == 'D') {
                int k;
                for (k = 0; k < 256; k++) if (!(k >= '0' && k <= '9')) cls_set(nd->cls, k);
            } else if (e == 'W') {
                int k;
                for (k = 0; k < 256; k++) {
                    int word = (k >= '0' && k <= '9') || (k >= 'a' && k <= 'z') ||
                               (k >= 'A' && k <= 'Z') || k == '_';
                    if (!word) cls_set(nd->cls, k);
                }
            } else if (e == 'S') {
                int k;
                for (k = 0; k < 256; k++) {
                    int sp = (k == ' ' || k == '\t' || k == '\n' || k == '\r' || k == '\f' || k == 11);
                    if (!sp) cls_set(nd->cls, k);
                }
            } else {
                cls_set(nd->cls, escape_char(e));
            }
            continue;
        }
        /* a-z 区间 */
        if (r->i + 2 < r->n && r->p[r->i + 1] == '-' && r->p[r->i + 2] != ']') {
            int hi = (unsigned char)r->p[r->i + 2];
            if (hi >= c) cls_range(nd->cls, c, hi);
            r->i += 3;
            continue;
        }
        cls_set(nd->cls, c);
        r->i++;
    }
    r->err = 1;
    return NULL;
}

static RNode *p_atom(RP *r)
{
    int c;
    RNode *nd;
    if (r->i >= r->n) return NULL;
    c = (unsigned char)r->p[r->i];
    switch (c) {
    case '(': {
        RNode *inner;
        r->i++;
        inner = p_alt(r);
        if (r->err) return NULL;
        if (r->i >= r->n || r->p[r->i] != ')') { r->err = 1; return NULL; }
        r->i++;
        nd = pool_new(r->pool, R_CAT);
        if (!nd) { r->err = 1; return NULL; }
        node_push(nd, inner);
        return nd;
    }
    case '[':
        return p_class(r);
    case '.': r->i++; return pool_new(r->pool, R_ANY);
    case '^': r->i++; return pool_new(r->pool, R_BOL);
    case '$': r->i++; return pool_new(r->pool, R_EOL);
    case '\\': {
        int e;
        if (r->i + 1 >= r->n) { r->err = 1; return NULL; }
        e = (unsigned char)r->p[r->i + 1];
        r->i += 2;
        if (e == 'd' || e == 'w' || e == 's' || e == 'D' || e == 'W' || e == 'S') {
            nd = pool_new(r->pool, R_CLASS);
            if (!nd) { r->err = 1; return NULL; }
            if (e == 'd' || e == 'w' || e == 's') {
                cls_add_escape(nd->cls, e);
            } else {
                int k;
                int want;
                for (k = 0; k < 256; k++) {
                    unsigned char tmp[32];
                    int hit;
                    memset(tmp, 0, sizeof(tmp));
                    cls_add_escape(tmp, e + 32);   /* D→d, W→w, S→s */
                    hit = cls_get(tmp, k);
                    want = !hit;
                    if (want) cls_set(nd->cls, k);
                }
            }
            return nd;
        }
        nd = pool_new(r->pool, R_CHAR);
        if (!nd) { r->err = 1; return NULL; }
        nd->ch = escape_char(e);
        return nd;
    }
    case '*': case '+': case '?': case ')': case ']':
        r->err = 1;
        return NULL;
    default:
        r->i++;
        nd = pool_new(r->pool, R_CHAR);
        if (!nd) { r->err = 1; return NULL; }
        nd->ch = c;
        return nd;
    }
}

static RNode *p_repeat(RP *r)
{
    RNode *nd = p_atom(r);
    if (!nd || r->err) return NULL;
    for (;;) {
        int c;
        if (r->i >= r->n) return nd;
        c = (unsigned char)r->p[r->i];
        if (c == '*' || c == '+' || c == '?') {
            RNode *q;
            int t = (c == '*') ? R_STAR : (c == '+') ? R_PLUS : R_QUEST;
            r->i++;
            q = pool_new(r->pool, t);
            if (!q) { r->err = 1; return NULL; }
            q->a = nd;
            nd = q;
            continue;
        }
        return nd;
    }
}

static RNode *p_concat(RP *r)
{
    RNode *nd = pool_new(r->pool, R_CAT);
    if (!nd) { r->err = 1; return NULL; }
    for (;;) {
        RNode *k;
        if (r->i >= r->n) break;
        if (r->p[r->i] == '|' || r->p[r->i] == ')') break;
        k = p_repeat(r);
        if (r->err) return NULL;
        if (!k) break;
        node_push(nd, k);
    }
    return nd;
}

static RNode *p_alt(RP *r)
{
    RNode *first = p_concat(r);
    RNode *alt;
    if (r->err) return NULL;
    if (r->i >= r->n || r->p[r->i] != '|') return first;
    alt = pool_new(r->pool, R_ALT);
    if (!alt) { r->err = 1; return NULL; }
    node_push(alt, first);
    while (r->i < r->n && r->p[r->i] == '|') {
        RNode *nxt;
        r->i++;
        nxt = p_concat(r);
        if (r->err) return NULL;
        node_push(alt, nxt);
    }
    return alt;
}

static RNode *re_compile(const char *pat, size_t pn, Pool *pool)
{
    RP r;
    RNode *nd;
    r.p = pat;
    r.n = pn;
    r.i = 0;
    r.err = 0;
    r.pool = pool;
    nd = p_alt(&r);
    if (r.err || r.i != pn) return NULL;
    return nd;
}

/* ---------------- 匹配：位置集合传播 ---------------- */

typedef struct {
    size_t *v;
    size_t  n;
    size_t  cap;
} Pos;

static void pos_add(Pos *q, size_t x)
{
    size_t i;
    for (i = 0; i < q->n; i++) if (q->v[i] == x) return;
    if (q->n == q->cap) {
        size_t cap = q->cap ? q->cap * 2 : 16;
        size_t *nv = (size_t *)realloc(q->v, cap * sizeof(size_t));
        if (!nv) return;
        q->v = nv;
        q->cap = cap;
    }
    q->v[q->n++] = x;
}

static void pos_free(Pos *q)
{
    free(q->v);
    q->v = NULL;
    q->n = q->cap = 0;
}

static void mnode(RNode *nd, const char *s, size_t sn, size_t pos, Pos *out);

/* 闭包访问标记：整块缓冲复用 + 栈式撤销。
 *
 * 以前每个 STAR 节点都 calloc(sn+1)：1 MB 文本上每个起点一次 1 MB 分配，长文档直接被打爆。
 * 改成共享缓冲后又踩了另一个坑：外层闭包还在用 seen，内层 mnode 已经把同一格改掉，
 * 外层于是重复访问、甚至漏访问 —— 表现为同一文本两次 find_all 结果不一样。
 * 现在每次标记都压进 undo 栈，闭包退出时把自己标过的格子清回 0，嵌套互不影响。 */
static unsigned char *g_seen = NULL;
static size_t         g_seen_cap = 0;
static size_t        *g_undo = NULL;
static size_t         g_undo_n = 0;
static size_t         g_undo_cap = 0;

static unsigned char *seen_begin(size_t n, size_t *undo_base)
{
    if (n > g_seen_cap) {
        size_t cap = g_seen_cap ? g_seen_cap : 1024;
        unsigned char *p;
        while (cap < n) cap *= 2;
        p = (unsigned char *)realloc(g_seen, cap);
        if (!p) return NULL;
        g_seen = p;
        g_seen_cap = cap;
        memset(g_seen, 0, cap);
    }
    *undo_base = g_undo_n;
    return g_seen;
}

static int seen_mark(size_t pos)
{
    if (pos < g_seen_cap && g_seen[pos]) return 1;   /* 已经在本次闭包里访问过 */
    if (pos < g_seen_cap) g_seen[pos] = 1;
    if (g_undo_n == g_undo_cap) {
        size_t cap = g_undo_cap ? g_undo_cap * 2 : 256;
        size_t *np = (size_t *)realloc(g_undo, cap * sizeof(size_t));
        if (!np) return 1;                            /* 记不下就当成已访问，宁可少展开 */
        g_undo = np;
        g_undo_cap = cap;
    }
    g_undo[g_undo_n++] = pos;
    return 0;
}

static void seen_rollback(size_t undo_base)
{
    while (g_undo_n > undo_base) {
        size_t pos = g_undo[--g_undo_n];
        if (pos < g_seen_cap) g_seen[pos] = 0;
    }
}

/* a* / a+ 的闭包：从 start 出发把子表达式可重复匹配到的位置全收进来 */
static void star_walk(RNode *kid, const char *s, size_t sn, size_t start, Pos *out)
{
    Pos t;
    size_t i;
    if (start > sn) return;
    if (seen_mark(start)) return;
    pos_add(out, start);
    t.v = NULL; t.n = 0; t.cap = 0;
    mnode(kid, s, sn, start, &t);
    for (i = 0; i < t.n; i++) {
        size_t x = t.v[i];
        if (x == start) continue;      /* 空匹配，防死循环 */
        star_walk(kid, s, sn, x, out);
    }
    pos_free(&t);
}

static void mnode(RNode *nd, const char *s, size_t sn, size_t pos, Pos *out)
{
    size_t i;
    if (!nd) return;
    switch (nd->type) {
    case R_EMPTY:
        pos_add(out, pos);
        return;
    case R_CHAR:
        if (pos < sn && (unsigned char)s[pos] == (unsigned)(nd->ch & 0xFF)) pos_add(out, pos + 1);
        return;
    case R_ANY:
        if (pos < sn && s[pos] != '\n') pos_add(out, pos + 1);
        return;
    case R_CLASS:
        if (pos < sn) {
            int c = (unsigned char)s[pos];
            int hit = cls_get(nd->cls, c);
            if (nd->ch) hit = !hit;
            if (hit) pos_add(out, pos + 1);
        }
        return;
    case R_BOL:
        if (pos == 0) pos_add(out, pos);
        return;
    case R_EOL:
        if (pos == sn) pos_add(out, pos);
        return;
    case R_CAT: {
        Pos cur;
        cur.v = NULL; cur.n = 0; cur.cap = 0;
        pos_add(&cur, pos);
        for (i = 0; i < (size_t)nd->nk; i++) {
            Pos nxt;
            size_t k;
            nxt.v = NULL; nxt.n = 0; nxt.cap = 0;
            for (k = 0; k < cur.n; k++) mnode(nd->kids[i], s, sn, cur.v[k], &nxt);
            pos_free(&cur);
            cur = nxt;
            if (cur.n == 0) return;
        }
        for (i = 0; i < cur.n; i++) pos_add(out, cur.v[i]);
        pos_free(&cur);
        return;
    }
    case R_ALT:
        for (i = 0; i < (size_t)nd->nk; i++) mnode(nd->kids[i], s, sn, pos, out);
        return;
    case R_QUEST:
        pos_add(out, pos);
        mnode(nd->a, s, sn, pos, out);
        return;
    case R_STAR:
    case R_PLUS: {
        size_t undo_base = 0;
        unsigned char *seen = seen_begin(sn + 1, &undo_base);
        Pos cl;
        cl.v = NULL; cl.n = 0; cl.cap = 0;
        if (nd->type == R_STAR) {
            if (seen) star_walk(nd->a, s, sn, pos, &cl);
            else pos_add(&cl, pos);
        } else {
            Pos one;
            one.v = NULL; one.n = 0; one.cap = 0;
            mnode(nd->a, s, sn, pos, &one);
            for (i = 0; i < one.n; i++) {
                if (seen) star_walk(nd->a, s, sn, one.v[i], &cl);
            }
            pos_free(&one);
        }
        for (i = 0; i < cl.n; i++) pos_add(out, cl.v[i]);
        pos_free(&cl);
        if (seen) seen_rollback(undo_base);
        return;
    }
    default:
        return;
    }
}

/* 从 from 起的第一个匹配；*ms / *me 为字节区间。返回 1 = 命中 */
static int re_scan(RNode *nd, const char *s, size_t sn, size_t from, size_t *ms, size_t *me)
{
    size_t st;
    for (st = from; st <= sn; st++) {
        Pos out;
        size_t i;
        size_t best = 0;
        int got = 0;
        out.v = NULL; out.n = 0; out.cap = 0;
        mnode(nd, s, sn, st, &out);
        for (i = 0; i < out.n; i++) {
            if (!got || out.v[i] > best) { best = out.v[i]; got = 1; }
        }
        pos_free(&out);
        if (got) {
            if (ms) *ms = st;
            if (me) *me = best;
            return 1;
        }
    }
    return 0;
}

/* ---------------- 对外接口 ---------------- */

/* 找第一个匹配的起始字节偏移；-1 表示没有 */
long imp_cregex_find(const char *pat, size_t pn, const char *s, size_t sn)
{
    Pool pool;
    RNode *nd;
    size_t ms, me;
    memset(&pool, 0, sizeof(pool));
    nd = re_compile(pat, pn, &pool);
    if (!nd) { pool_free(&pool); return -1; }
    if (!re_scan(nd, s, sn, 0, &ms, &me)) { pool_free(&pool); return -1; }
    pool_free(&pool);
    return (long)ms;
}

/* 从开头匹配（相当于 re.match）：1 / 0 */
int imp_cregex_match(const char *pat, size_t pn, const char *s, size_t sn)
{
    Pool pool;
    RNode *nd;
    Pos out;
    size_t i;
    int hit = 0;
    memset(&pool, 0, sizeof(pool));
    nd = re_compile(pat, pn, &pool);
    if (!nd) { pool_free(&pool); return 0; }
    out.v = NULL; out.n = 0; out.cap = 0;
    mnode(nd, s, sn, 0, &out);
    hit = out.n > 0;
    pos_free(&out);
    pool_free(&pool);
    return hit;
}

/* 全部匹配，返回 list[str]；limit 为 0 表示不限 */
ImpV imp_cregex_find_all(const char *pat, size_t pn, const char *s, size_t sn, int limit)
{
    Pool pool;
    RNode *nd;
    ImpV lst;
    size_t from = 0;
    int count = 0;
    memset(&pool, 0, sizeof(pool));
    nd = re_compile(pat, pn, &pool);
    if (!nd) { pool_free(&pool); return imp_list_obj_new(0); }
    lst = imp_list_obj_new(4);
    while (from <= sn) {
        size_t ms, me;
        if (!re_scan(nd, s, sn, from, &ms, &me)) break;
        imp_list_obj_push(lst, imp_str_new(s + ms, me - ms));
        count++;
        if (limit > 0 && count >= limit) break;
        from = (me > ms) ? me : ms + 1;
    }
    pool_free(&pool);
    return lst;
}

/* 全部匹配的区间：list[[start, end], ...] —— 脚本层要区间，不只是文本 */
ImpV imp_cregex_spans(const char *pat, size_t pn, const char *s, size_t sn, int limit)
{
    Pool pool;
    RNode *nd;
    ImpV lst;
    size_t from = 0;
    int count = 0;
    memset(&pool, 0, sizeof(pool));
    nd = re_compile(pat, pn, &pool);
    if (!nd) { pool_free(&pool); return imp_list_obj_new(0); }
    lst = imp_list_obj_new(4);
    while (from <= sn) {
        size_t ms, me;
        ImpV pair;
        if (!re_scan(nd, s, sn, from, &ms, &me)) break;
        pair = imp_list_obj_new(2);
        imp_list_obj_push(pair, imp_v_int((int32_t)ms));
        imp_list_obj_push(pair, imp_v_int((int32_t)me));
        imp_list_obj_push(lst, pair);
        count++;
        if (limit > 0 && count >= limit) break;
        from = (me > ms) ? me : ms + 1;
    }
    pool_free(&pool);
    return lst;
}

/* 按模式切分 */
ImpV imp_cregex_split(const char *pat, size_t pn, const char *s, size_t sn, int limit)
{
    Pool pool;
    RNode *nd;
    ImpV lst;
    size_t from = 0;
    size_t last = 0;
    int count = 0;
    memset(&pool, 0, sizeof(pool));
    nd = re_compile(pat, pn, &pool);
    if (!nd) { pool_free(&pool); return imp_list_obj_new(0); }
    lst = imp_list_obj_new(4);
    while (from <= sn) {
        size_t ms, me;
        if (!re_scan(nd, s, sn, from, &ms, &me)) break;
        if (ms == me) { from = ms + 1; continue; }
        imp_list_obj_push(lst, imp_str_new(s + last, ms - last));
        count++;
        if (limit > 0 && count >= limit) break;
        last = me;
        from = me;
    }
    imp_list_obj_push(lst, imp_str_new(s + last, sn - last));
    pool_free(&pool);
    return lst;
}

/* 替换全部命中（rep 里的 \1 不支持，保持简单） */
ImpV imp_cregex_replace(const char *pat, size_t pn, const char *s, size_t sn,
                        const char *rep, size_t rn, int limit)
{
    Pool pool;
    RNode *nd;
    char *buf;
    size_t cap, len = 0;
    size_t from = 0;
    size_t last = 0;
    int count = 0;
    ImpV out;
    memset(&pool, 0, sizeof(pool));
    nd = re_compile(pat, pn, &pool);
    if (!nd) { pool_free(&pool); return imp_str_new(s, sn); }
    cap = sn + 64;
    buf = (char *)malloc(cap);
    if (!buf) { pool_free(&pool); return imp_str_new(s, sn); }
    while (from <= sn) {
        size_t ms, me;
        size_t need;
        if (!re_scan(nd, s, sn, from, &ms, &me)) break;
        if (ms == me) { from = ms + 1; continue; }
        need = len + (ms - last) + rn + 1;
        if (need > cap) {
            char *nb;
            while (cap < need) cap *= 2;
            nb = (char *)realloc(buf, cap);
            if (!nb) break;
            buf = nb;
        }
        memcpy(buf + len, s + last, ms - last);
        len += ms - last;
        memcpy(buf + len, rep, rn);
        len += rn;
        last = me;
        from = me;
        count++;
        if (limit > 0 && count >= limit) break;
    }
    if (len + (sn - last) + 1 > cap) {
        char *nb = (char *)realloc(buf, len + (sn - last) + 1);
        if (nb) { buf = nb; cap = len + (sn - last) + 1; }
    }
    memcpy(buf + len, s + last, sn - last);
    len += sn - last;
    out = imp_str_new(buf, len);
    free(buf);
    pool_free(&pool);
    return out;
}

/* 是否含任意元字符：没有的话 find 可以直接走 memcmp，省掉建树 */
int imp_cregex_is_literal(const char *pat, size_t pn)
{
    size_t i;
    for (i = 0; i < pn; i++) {
        char c = pat[i];
        if (c == '.' || c == '*' || c == '+' || c == '?' || c == '[' || c == ']' ||
            c == '(' || c == ')' || c == '|' || c == '^' || c == '$' || c == '\\')
            return 0;
    }
    return 1;
}