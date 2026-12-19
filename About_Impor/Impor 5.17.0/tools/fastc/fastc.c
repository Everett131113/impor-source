/* fastc.c —— Impor 快速前端（纯 C，直接生成 C 代码）
 *
 * 目标：大文件秒级编译，且覆盖常用写法（含中文标识符、字符串、列表）。
 *
 * 关键设计：
 *   1. 值统一为带类型标签的 V*（int / str / list），表达式生成对运行时函数的调用。
 *   2. 表达式由 char* expr() 返回字符串，语句负责拼接 —— 这样二元运算能自然地把
 *      子表达式包进 op_add(...) 里，不需要回退缓冲。
 *   3. 标识符一律重编号（v0/v1/f0/f1），中文变量名不必依赖 C 编译器支持 UTF-8 标识符。
 *   4. 词法/语法/生成全程线性，输出缓冲按 2 倍增长，没有平方项。
 *
 * 超出支持范围时打印 文件:行号 并以退出码 3 结束，调用方据此回退标准后端。
 * 用法：fastc <输入.impor> <输出.c>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <time.h>

/* ---------------- 可增长缓冲 ---------------- */
typedef struct { char *p; size_t n, cap; } Buf;

static void bgrow(Buf *b, size_t need) {
    if (b->n + need + 1 <= b->cap) return;
    size_t c = b->cap ? b->cap : 4096;
    while (c < b->n + need + 1) c <<= 1;
    char *q = (char *)realloc(b->p, c);
    if (!q) { fprintf(stderr, "fastc: 内存不足\n"); exit(2); }
    b->p = q; b->cap = c;
}
static void bputn(Buf *b, const char *s, size_t k) {
    bgrow(b, k);
    memcpy(b->p + b->n, s, k);
    b->n += k;
    b->p[b->n] = 0;
}
static void bputs(Buf *b, const char *s) { bputn(b, s, strlen(s)); }
static void bprintf(Buf *b, const char *fmt, ...) {
    char tmp[2048];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (k > 0) bputn(b, tmp, (size_t)k < sizeof tmp ? (size_t)k : sizeof tmp - 1);
}

/* ---------------- 诊断 ---------------- */
static const char *g_src_name = "?";
static int g_line = 1;

static void unsupported(const char *what) {
    fprintf(stderr, "fastc: %s:%d: 超出快速子集：%s\n", g_src_name, g_line, what);
    exit(3);
}
static void oom(void) { fprintf(stderr, "fastc: 内存不足\n"); exit(2); }

/* ---------------- 标识符重编号 ---------------- */
#define MAXNAME 65536
typedef struct { char name[96]; int len; int id; } Name;
static Name g_name[MAXNAME];
static int g_nname;

/* 标识符查表：开放寻址哈希，避免每次 O(n) 线性扫描（大文件上是主要的生成开销） */
#define NHASH (1 << 17)
static int g_htab[NHASH]; /* 存 id+1，0 表示空位 */

static int name_id(const char *s, int len) {
    if (len > 95) len = 95;
    unsigned h = 2166136261u;
    for (int i = 0; i < len; i++) { h ^= (unsigned char)s[i]; h *= 16777619u; }
    unsigned k = h & (NHASH - 1);
    while (g_htab[k]) {
        Name *n = &g_name[g_htab[k] - 1];
        if (n->len == len && memcmp(n->name, s, (size_t)len) == 0) return n->id;
        k = (k + 1) & (NHASH - 1);
    }
    if (g_nname >= MAXNAME) unsupported("标识符过多");
    int id = g_nname++;
    memcpy(g_name[id].name, s, (size_t)len);
    g_name[id].name[len] = 0;
    g_name[id].len = len;
    g_name[id].id = id;
    g_htab[k] = id + 1;
    return id;
}

/* ---------------- 词法 ---------------- */
enum { TK_EOF = 0, TK_NL, TK_IND, TK_DED, TK_ID, TK_NUM, TK_STR, TK_OP, TK_FLT };

typedef struct { int t; int line; long long v; double d; const char *s; int len; } Tok;

static Tok *g_tok;
static int g_ntok, g_captok;

/* 带 token 文本的报错，便于定位缺口 */
static void unsupported_tok(const char *what, const Tok *t) {
    char buf[160];
    snprintf(buf, sizeof buf, "%s（'%.*s'）", what, t->len, t->s ? t->s : "");
    unsupported(buf);
}

static void push_tok(int t, const char *s, int len, long long v, int line) {
    if (g_ntok == g_captok) {
        g_captok = g_captok ? g_captok * 2 : 8192;
        g_tok = (Tok *)realloc(g_tok, (size_t)g_captok * sizeof(Tok));
        if (!g_tok) oom();
    }
    Tok *k = &g_tok[g_ntok++];
    k->t = t; k->line = line; k->v = v; k->d = 0; k->s = s; k->len = len;
}

static int id_start(unsigned char c) { return isalpha(c) || c == '_' || c >= 0x80; }
static int id_char(unsigned char c) { return isalnum(c) || c == '_' || c >= 0x80; }

/* Impor 的可选文件头标记（v2.3 起只是版本标记，语义上可整段忽略） */
static const char *HDR_MARK = "important<<DAY<<english(\"English\"):";

static void lex(const char *src, size_t n) {
    int indstack[512];
    int sp = 0;
    indstack[0] = 0;
    size_t i = 0;
    int line = 1;
    int at_start = 1;

    /* 可选文件头标记：与 impor/interpreter.py 的 strip_header 保持一致，
       整段剥掉再词法分析。标记内容固定，不含换行，所以只需前移游标。
       76 个一致性用例（conformance/cases/*_ext.impor）就以它开头，
       不剥掉的话第一句会被当成「标识符 important 开头的语句」而整体回退。 */
    {
        size_t j = 0, hl = strlen(HDR_MARK);
        while (j < n && (src[j] == ' ' || src[j] == '\t' ||
                         src[j] == '\r' || src[j] == '\n')) {
            if (src[j] == '\n') line++;
            j++;
        }
        if (j + hl <= n && memcmp(src + j, HDR_MARK, hl) == 0) {
            i = j + hl;
            at_start = 0;
        }
    }

    while (i < n) {
        if (at_start) {
            int ind = 0;
            size_t j = i;
            while (j < n && (src[j] == ' ' || src[j] == '\t')) {
                ind += (src[j] == '\t') ? 4 : 1;
                j++;
            }
            if (j >= n) break;
            if (src[j] == '\r' || src[j] == '\n') {
                if (src[j] == '\r' && j + 1 < n && src[j + 1] == '\n') j++;
                i = j + 1; line++; continue;
            }
            if (src[j] == '#') {
                while (j < n && src[j] != '\n') j++;
                i = (j < n) ? j + 1 : n; line++; continue;
            }
            if (ind > indstack[sp]) {
                if (sp + 1 >= 512) unsupported("缩进层数过深");
                indstack[++sp] = ind;
                push_tok(TK_IND, "", 0, 0, line);
            } else if (ind < indstack[sp]) {
                while (sp > 0 && ind < indstack[sp]) { sp--; push_tok(TK_DED, "", 0, 0, line); }
                if (ind != indstack[sp]) unsupported("缩进不规整");
            }
            i = j;
            at_start = 0;
            continue;
        }

        char c = src[i];
        if (c == ' ' || c == '\t' || c == '\r') { i++; continue; }
        if (c == '\n') { push_tok(TK_NL, "", 0, 0, line); line++; i++; at_start = 1; continue; }
        if (c == '#') { while (i < n && src[i] != '\n') i++; continue; }
        if (c == '/' && i + 1 < n && src[i + 1] == '/') { while (i < n && src[i] != '\n') i++; continue; }

        if (isdigit((unsigned char)c)) {
            long long v = 0;
            size_t st = i;
            while (i < n && isdigit((unsigned char)src[i])) { v = v * 10 + (src[i] - '0'); i++; }
            if (i < n && (src[i] == 'x' || src[i] == 'X')) unsupported("十六进制字面量");
            if (i < n && src[i] == '.' && i + 1 < n && isdigit((unsigned char)src[i + 1])) {
                i++;
                while (i < n && isdigit((unsigned char)src[i])) i++;
                char tmp[64];
                int k = (int)(i - st);
                if (k > 63) k = 63;
                memcpy(tmp, src + st, (size_t)k);
                tmp[k] = 0;
                push_tok(TK_FLT, src + st, (int)(i - st), 0, line);
                g_tok[g_ntok - 1].d = strtod(tmp, NULL);
                continue;
            }
            push_tok(TK_NUM, src + st, (int)(i - st), v, line);
            continue;
        }
        if (id_start((unsigned char)c)) {
            size_t st = i;
            while (i < n && id_char((unsigned char)src[i])) i++;
            push_tok(TK_ID, src + st, (int)(i - st), 0, line);
            continue;
        }
        if (c == '"' || c == '\'') {
            char q = c;
            size_t st = ++i;
            while (i < n && src[i] != q) {
                if (src[i] == '\\' && i + 1 < n) i++;
                i++;
            }
            if (i >= n) unsupported("字符串未闭合");
            push_tok(TK_STR, src + st, (int)(i - st), 0, line);
            i++;
            continue;
        }
        if (i + 1 < n) {
            char a = src[i], b2 = src[i + 1];
            if ((a == '=' && b2 == '=') || (a == '!' && b2 == '=') ||
                (a == '<' && b2 == '=') || (a == '>' && b2 == '=')) {
                push_tok(TK_OP, src + i, 2, 0, line);
                i += 2;
                continue;
            }
        }
        if (strchr("()[]{},:+-*/%<>=.!", c)) {
            push_tok(TK_OP, src + i, 1, 0, line);
            i++;
            continue;
        }
        unsupported("无法识别的字符");
    }
    while (sp > 0) { sp--; push_tok(TK_DED, "", 0, 0, line); }
    push_tok(TK_NL, "", 0, 0, line);
    push_tok(TK_EOF, "", 0, 0, line);
}

/* ---------------- 词法辅助 ---------------- */
static int g_p;
static int g_ptmp;  /* print 实参临时变量编号，保证每次生成的 _pN 不重名 */

static Tok *cur(void) { return &g_tok[g_p]; }
static int is_op(const char *s) {
    Tok *t = cur();
    return t->t == TK_OP && t->len == (int)strlen(s) && memcmp(t->s, s, (size_t)t->len) == 0;
}
static int id_is(const Tok *t, const char *s) {
    return t->t == TK_ID && t->len == (int)strlen(s) && memcmp(t->s, s, (size_t)t->len) == 0;
}
static int cur_id_is(const char *s) { return id_is(cur(), s); }
static void skip_nl(void) { while (cur()->t == TK_NL) g_p++; }
/* 方括号/圆括号内部：换行与缩进记号都无意义 */
static void skip_soft(void) { while (cur()->t == TK_NL || cur()->t == TK_IND || cur()->t == TK_DED) g_p++; }
static void expect_op(const char *s) {
    if (!is_op(s)) {
        Tok *t = cur();
        fprintf(stderr, "  [调试] 期望 '%s'，当前 token 类型=%d 文本='%.*s'\n",
                s, t->t, t->len, t->s ? t->s : "");
        unsupported("这里缺一个符号");
    }
    g_p++;
}

/* ---------------- 符号与函数表 ---------------- */
#define MAXSYM 8192
static int g_sym[MAXSYM];
static int g_nsym;
static int g_scope_base;

static int g_gsym[MAXSYM];
static int g_ngsym;
static int g_top = 1; /* 1 = 正在处理顶层语句 */

static unsigned char g_isglob[MAXNAME];
static int gs_find(int id) {
    return (id >= 0 && id < MAXNAME) ? (int)g_isglob[id] : 0;
}
static void gs_add(int id) {
    if (g_ngsym >= MAXSYM) unsupported("全局变量过多");
    g_gsym[g_ngsym++] = id;
    if (id >= 0 && id < MAXNAME) g_isglob[id] = 1;
}

static int sym_find(int id) {
    for (int i = g_nsym - 1; i >= g_scope_base; i--) if (g_sym[i] == id) return 1;
    return gs_find(id);
}
static void sym_add(int id) {
    if (g_nsym >= MAXSYM) unsupported("符号过多");
    g_sym[g_nsym++] = id;
}

#define MAXFN 8192
typedef struct { int id; int np; } Fn;
static Fn g_fn[MAXFN];
static int g_nfn;
static int g_fnp[MAXNAME]; /* 函数 id → 参数个数+1（0 表示未定义），O(1) 查表 */

static int fn_find(int id) {
    return (id >= 0 && id < MAXNAME) ? g_fnp[id] : 0;
}

/* ---------------- 输出缓冲 ---------------- */
static Buf g_defs, g_main, g_glb;
static int g_seq;

/* ---------------- 运行时前导（生成到 C 文件里） ---------------- */
static const char *RT[] = {
    "#include <stdio.h>\n",
    "#include <stdlib.h>\n",
    "#include <string.h>\n",
    "#include <math.h>\n",
    "typedef struct V { int t; long long i; double d; char *s; struct V **a; struct V **b; long long *h; long long hn; long long n; } V;\n",
    "static void pr(V*);\n",
    "static char* ts(V*);\n",
    "static char* ds(V*);\n",
    "static V* vpool=0;static long long vleft=0;static V* vnew(void){if(!vleft){vpool=(V*)malloc(sizeof(V)*65536);if(!vpool)exit(1);vleft=65536;}vleft--;return vpool++;}\n",
    "static V* g_ic[65536];\n",
    "static V* vi(long long x){if(x>=0&&x<65536){V*c=g_ic[x];if(c)return c;V*v=vnew();v->t=0;v->i=x;v->d=0;v->s=0;v->a=0;v->b=0;v->h=0;v->hn=0;v->n=0;g_ic[x]=v;return v;}V*v=vnew();v->t=0;v->i=x;v->d=0;v->s=0;v->a=0;v->b=0;v->h=0;v->hn=0;v->n=0;return v;}\n",
    "static V* vf(double x){V*v=vnew();v->t=3;v->i=0;v->d=x;v->s=0;v->a=0;v->b=0;v->h=0;v->hn=0;v->n=0;return v;}\n",
    "static V* g_vb0=0,*g_vb1=0;\n",
    "static V* vb(int x){V**p=x?&g_vb1:&g_vb0;if(*p)return *p;V*v=vnew();v->t=4;v->i=x?1:0;v->d=0;v->s=0;v->a=0;v->b=0;v->h=0;v->hn=0;v->n=0;*p=v;return v;}\n",
    "static V* vs(const char*x){V*v=vnew();v->t=1;v->i=0;v->d=0;v->s=(char*)malloc(strlen(x)+1);strcpy(v->s,x);v->a=0;v->b=0;v->h=0;v->hn=0;v->n=0;return v;}\n",
    "static V* vl(V**it,long long n){V*v=vnew();v->t=2;v->i=0;v->d=0;v->s=0;v->n=n;v->b=0;v->h=0;v->hn=0;v->a=(V**)malloc(sizeof(V*)*(n?n:1));for(long long k=0;k<n;k++)v->a[k]=it[k];return v;}\n",
    "static double td(V*v){if(v->t==3)return v->d;if(v->t==1)return atof(v->s?v->s:\"0\");if(v->t==2)return (double)v->n;return (double)v->i;}\n",
    "static long long ti(V*v){if(v->t==0||v->t==4)return v->i;if(v->t==3)return (long long)v->d;if(v->t==1)return atoll(v->s?v->s:\"0\");return v->n;}\n",
    "static char* fd(double x){char*b=(char*)malloc(64);int done=0;for(int pr=15;pr<=17&&!done;pr++){snprintf(b,64,\"%.*g\",pr,x);if(strtod(b,0)==x)done=1;}if(!done)snprintf(b,64,\"%.17g\",x);if(!strchr(b,'.')&&!strchr(b,'e')&&!strchr(b,'E')&&!strchr(b,'n')&&!strchr(b,'i'))strcat(b,\".0\");return b;}\n",
    "static char* ts(V*v){if(v->t==1)return v->s?v->s:(char*)\"\";if(v->t==3)return fd(v->d);if(v->t==4)return v->i?(char*)\"True\":(char*)\"False\";if(v->t==2){size_t cap=32,n=1;char*b=(char*)malloc(cap);b[0]='[';b[1]=0;for(long long k=0;k<v->n;k++){char*e=ts(v->a[k]);int q=(v->a[k]->t==1);size_t L=strlen(e)+2*(size_t)q+4;while(n+L+2>cap){cap+=L+32;b=(char*)realloc(b,cap);}if(k){b[n++]=',';b[n++]=' ';}if(q)b[n++]='\\'';memcpy(b+n,e,strlen(e));n+=strlen(e);if(q)b[n++]='\\'';b[n]=0;}b[n++]=']';b[n]=0;return b;}char*b=(char*)malloc(32);snprintf(b,32,\"%lld\",v->i);return b;}\n",
    "static void pr(V*v){if(v->t==1){fputs(v->s?v->s:\"\",stdout);return;}if(v->t==3){char*b=fd(v->d);fputs(b,stdout);return;}if(v->t==4){fputs(v->i?\"True\":\"False\",stdout);return;}if(v->t==2){fputc('[',stdout);for(long long k=0;k<v->n;k++){if(k)fputs(\", \",stdout);if(v->a[k]->t==1){fputc('\\'',stdout);fputs(v->a[k]->s?v->a[k]->s:\"\",stdout);fputc('\\'',stdout);}else pr(v->a[k]);}fputc(']',stdout);return;}char b[32];snprintf(b,32,\"%lld\",v->i);fputs(b,stdout);}\n",
    "static void sp(void){fputc(' ',stdout);}\n",
    "static void pnl(void){fputc(10,stdout);}\n",
    "static int rcond(long long c,long long e,long long s){return s>0?(c<e):(s<0?(c>e):0);}\n",
    "static V* op_add(V*a,V*b){if(a->t==1||b->t==1||a->t==2||b->t==2){char*x=ts(a),*y=ts(b);char*buf=(char*)malloc(strlen(x)+strlen(y)+1);strcpy(buf,x);strcat(buf,y);return vs(buf);}if(a->t==3||b->t==3)return vf(td(a)+td(b));return vi(ti(a)+ti(b));}\n",
    "static V* op_sub(V*a,V*b){if(a->t==3||b->t==3)return vf(td(a)-td(b));return vi(ti(a)-ti(b));}\n",
    "static V* op_mul(V*a,V*b){if(a->t==1){long long n=ti(b);if(n<0)n=0;const char*s=a->s?a->s:\"\";size_t L=strlen(s);char*buf=(char*)malloc(L*(size_t)n+1);for(long long k=0;k<n;k++)memcpy(buf+k*L,s,L);buf[L*(size_t)n]=0;return vs(buf);}if(b->t==1){long long n=ti(a);if(n<0)n=0;const char*s=b->s?b->s:\"\";size_t L=strlen(s);char*buf=(char*)malloc(L*(size_t)n+1);for(long long k=0;k<n;k++)memcpy(buf+k*L,s,L);buf[L*(size_t)n]=0;return vs(buf);}if(a->t==3||b->t==3)return vf(td(a)*td(b));return vi(ti(a)*ti(b));}\n",
    "static V* op_div(V*a,V*b){double d=td(b);if(d==0){fputs(\"runtime: div by zero\\n\",stderr);exit(1);}return vf(td(a)/d);}\n",
    "static V* op_mod(V*a,V*b){long long d=ti(b);if(d==0){fputs(\"runtime: mod by zero\\n\",stderr);exit(1);}return vi(ti(a)%d);}\n",
    "static V* op_neg(V*a){if(a->t==3)return vf(-a->d);return vi(-ti(a));}\n",
    "static int cmp2(V*a,V*b){if(a->t==1&&b->t==1)return strcmp(ts(a),ts(b));if(a->t==3||b->t==3){double x=td(a),y=td(b);return x<y?-1:(x>y?1:0);}if(a->t==1||b->t==1)return strcmp(ts(a),ts(b));long long x=ti(a),y=ti(b);return x<y?-1:(x>y?1:0);}\n",
    "static V* op_eq(V*a,V*b){return vb(cmp2(a,b)==0);}\n",
    "static V* op_ne(V*a,V*b){return vb(cmp2(a,b)!=0);}\n",
    "static V* op_lt(V*a,V*b){return vb(cmp2(a,b)<0);}\n",
    "static V* op_le(V*a,V*b){return vb(cmp2(a,b)<=0);}\n",
    "static V* op_gt(V*a,V*b){return vb(cmp2(a,b)>0);}\n",
    "static V* op_ge(V*a,V*b){return vb(cmp2(a,b)>=0);}\n",
    "static int truth(V*v){if(v->t==3)return v->d!=0.0;if(v->t==1)return v->s&&v->s[0];if(v->t==2||v->t==5)return v->n>0;return v->i!=0;}\n",
    "static long long u8len(const char*s){long long n=0;for(;*s;s++)if((((unsigned char)*s)&0xC0)!=0x80)n++;return n;}\n",
    "static long long u8off(const char*s,long long k){long long n=0;const char*p=s;while(*p){if(n==k)return (long long)(p-s);p++;while((((unsigned char)*p)&0xC0)==0x80)p++;n++;}return -1;}\n",
    "static V* len_of(V*v){if(v->t==1)return vi(u8len(v->s?v->s:\"\"));if(v->t==2||v->t==5)return vi(v->n);return vi(0);}\n",
    "static V* to_str(V*v){return vs(ts(v));}\n",
    "static V* to_int(V*v){return vi(ti(v));}\n",
    "static V* to_float(V*v){return vf(td(v));}\n",
    "static V* type_of(V*v){if(v->t==0)return vs(\"int\");if(v->t==1)return vs(\"str\");if(v->t==2)return vs(\"list\");if(v->t==3)return vs(\"float\");if(v->t==4)return vs(\"bool\");return vs(\"dict\");}\n",
    "static V* div_of(V*a,V*b){long long x=ti(a),y=ti(b);if(y==0){fputs(\"runtime: division by zero\\n\",stderr);exit(1);}long long q=x/y,r=x%y;if(r!=0&&((r<0)!=(y<0)))q--;return vi(q);}\n",
    "static V* str_trim(V*v){const char*s=ts(v);const char*e=s+strlen(s);while(*s&&(unsigned char)*s<=' ')s++;while(e>s&&(unsigned char)e[-1]<=' ')e--;size_t L=(size_t)(e-s);char*b=(char*)malloc(L+1);memcpy(b,s,L);b[L]=0;return vs(b);}\n",
    "static V* at_of(V*v,long long k){if(v->t==5){if(k<0||k>=v->n){fputs(\"runtime: index out of range\\n\",stderr);exit(1);}return v->a[k];}if(v->t==2){if(k<0||k>=v->n){fputs(\"runtime: index out of range\\n\",stderr);exit(1);}return v->a[k];}if(v->t==1){const char*s=v->s?v->s:\"\";long long off=u8off(s,k);if(off<0){fputs(\"runtime: index out of range\\n\",stderr);exit(1);}const char*p=s+off;long long L2=1;while((((unsigned char)p[L2])&0xC0)==0x80)L2++;char*b=(char*)malloc((size_t)L2+1);memcpy(b,p,(size_t)L2);b[L2]=0;return vs(b);}return vi(0);}\n",
    "static unsigned long long dhash(V*k){char*s=ts(k);unsigned long long h=1469598103934665603ULL;for(;*s;s++){h^=(unsigned char)*s;h*=1099511628211ULL;}return h;}\n",
    "static void drehash(V*d,long long cap){if(cap<8)cap=8;d->h=(long long*)calloc((size_t)cap,sizeof(long long));d->hn=cap;for(long long i=0;i<d->n;i++){unsigned long long k=dhash(d->a[i])&(unsigned long long)(cap-1);while(d->h[k])k=(k+1)&(unsigned long long)(cap-1);d->h[k]=i+1;}}\n",
    "static long long dkey(V*d,V*k){if(d->t!=5)return -1;if(!d->hn)return -1;unsigned long long cap=(unsigned long long)d->hn;unsigned long long hh=dhash(k)&(cap-1);while(d->h[hh]){long long i=d->h[hh]-1;if(cmp2(d->a[i],k)==0)return i;hh=(hh+1)&(cap-1);}return -1;}\n",
    "static V* dget(V*d,V*k){long long i=dkey(d,k);if(i<0)return vs(\"\");return d->b[i];}\n",
    "static V* dget2(V*d,V*k,V*def){long long i=dkey(d,k);if(i<0)return def;return d->b[i];}\n",
    "static V* dhas(V*d,V*k){return vb(dkey(d,k)>=0);}\n",
    "static V* dkeys(V*d){V*l=vl((V*[]){0},0);if(d->t!=5)return l;long long n=d->n?d->n:1;l->a=(V**)malloc(sizeof(V*)*(size_t)n);for(long long i=0;i<d->n;i++)l->a[i]=d->a[i];l->n=d->n;return l;}\n",
    "static V* dset(V*d,V*k,V*x){long long i=dkey(d,k);if(i>=0){d->b[i]=x;return x;}if(d->n==0||(d->n+1)*10>d->hn*7)drehash(d,d->hn?d->hn*2:16);d->a=(V**)realloc(d->a,sizeof(V*)*(size_t)(d->n+1));d->b=(V**)realloc(d->b,sizeof(V*)*(size_t)(d->n+1));d->a[d->n]=k;d->b[d->n]=x;long long ni=d->n++;unsigned long long cap=(unsigned long long)d->hn;unsigned long long hh=dhash(k)&(cap-1);while(d->h[hh])hh=(hh+1)&(cap-1);d->h[hh]=ni+1;return x;}\n",
    "static V* vd(V**kv,long long np){V*v=vnew();v->t=5;v->i=0;v->d=0;v->s=0;v->a=0;v->b=0;v->h=0;v->hn=0;v->n=np;v->a=(V**)malloc(sizeof(V*)*(size_t)(np?np:1));v->b=(V**)malloc(sizeof(V*)*(size_t)(np?np:1));for(long long k=0;k<np;k++){v->a[k]=kv[2*k];v->b[k]=kv[2*k+1];}if(np)drehash(v,np*2+8);return v;}\n",
    "static char* ds(V*v){size_t cap=32,n=1;char*b=(char*)malloc(cap);b[0]='{';b[1]=0;for(long long k=0;k<v->n;k++){char*e=ts(v->a[k]);char*g=ts(v->b[k]);size_t L=strlen(e)+strlen(g)+8;while(n+L+2>cap){cap+=L+32;b=(char*)realloc(b,cap);}if(k){b[n++]=',';b[n++]=' ';}b[n++]='\\'';memcpy(b+n,e,strlen(e));n+=strlen(e);b[n++]='\\'';b[n++]=':';b[n++]=' ';memcpy(b+n,g,strlen(g));n+=strlen(g);b[n]=0;}b[n++]='}';b[n]=0;return b;}\n",
    "static V* str_count(V*a,V*b){const char*x=ts(a),*y=ts(b);size_t dl=strlen(y);if(dl==0)return vi(0);long long c=0;const char*p=x;while((p=strstr(p,y))){c++;p+=dl;}return vi(c);}\n",
    "static V* idx(V*v,V*k){if(v->t==5)return dget(v,k);return at_of(v,ti(k));}\n",
    "static V* idx_set(V*v,V*k,V*x){if(v->t==5){return dset(v,k,x);}long long i=ti(k);if(v->t==2&&i>=0&&i<v->n)v->a[i]=x;return x;}\n",
    "static V* lst_push(V*l,V*x){if(l->t!=2){fputs(\"runtime: append on non-list\\n\",stderr);exit(1);}l->a=(V**)realloc(l->a,sizeof(V*)*(size_t)(l->n+1));l->a[l->n++]=x;return l;}\n",
    "static V* lst_pop(V*l){if(l->t!=2||l->n==0)return vi(0);return l->a[--l->n];}\n",
    "static V* max_arr(V*v){if(v->t!=2||v->n==0)return vi(0);V*b=v->a[0];for(long long k=1;k<v->n;k++)if(cmp2(v->a[k],b)>0)b=v->a[k];return b;}\n",
    "static V* min_arr(V*v){if(v->t!=2||v->n==0)return vi(0);V*b=v->a[0];for(long long k=1;k<v->n;k++)if(cmp2(v->a[k],b)<0)b=v->a[k];return b;}\n",
    /* 按“字符”切，不按字节：中文/emoji 每个字符占多个字节，
       字节切会把一个 UTF-8 序列劈成两半，输出变成乱码。 */
    "static V* str_cut(V*a,V*b,V*c){const char*x=ts(a);long long n=u8len(x);long long i=ti(b),j=ti(c);if(i<0)i=0;if(j<0)j=0;if(i>n)i=n;if(j>n)j=n;if(j<i)j=i;long long o1=u8off(x,i);if(o1<0)o1=(long long)strlen(x);long long o2=u8off(x,j);if(o2<0)o2=(long long)strlen(x);size_t L=(size_t)(o2-o1);char*o=(char*)malloc(L+1);memcpy(o,x+o1,L);o[L]=0;return vs(o);}\n",
    "static V* str_upper(V*v){const char*s=ts(v);char*b=(char*)malloc(strlen(s)+1);strcpy(b,s);for(char*p=b;*p;p++)if(*p>='a'&&*p<='z')*p=(char)(*p-32);return vs(b);}\n",
    "static V* str_lower(V*v){const char*s=ts(v);char*b=(char*)malloc(strlen(s)+1);strcpy(b,s);for(char*p=b;*p;p++)if(*p>='A'&&*p<='Z')*p=(char)(*p+32);return vs(b);}\n",
    "static V* str_find(V*a,V*b){const char*x=ts(a),*y=ts(b);const char*q=strstr(x,y);return vi(q?(long long)(q-x):-1);}\n",
    "static V* str_replace(V*a,V*b,V*c){const char*x=ts(a),*old=ts(b),*nw=ts(c);size_t ol=strlen(old);if(ol==0)return vs(x);size_t cap=strlen(x)+1,n=0;char*out=(char*)malloc(cap);const char*p=x;while(*p){const char*q=strstr(p,old);size_t seg=q?(size_t)(q-p):strlen(p);size_t need=n+seg+strlen(nw)+1;if(need>cap){cap=need*2;out=(char*)realloc(out,cap);}memcpy(out+n,p,seg);n+=seg;if(!q)break;memcpy(out+n,nw,strlen(nw));n+=strlen(nw);p=q+ol;}out[n]=0;return vs(out);}\n",
    "static V* str_repeat(V*a,V*k){const char*x=ts(a);long long c=ti(k);if(c<0)c=0;size_t L=strlen(x);char*out=(char*)malloc(L*(size_t)c+1);out[0]=0;for(long long i=0;i<c;i++)strcat(out,x);return vs(out);}\n",
    "static V* str_pad(V*a,V*k,V*c){const char*x=ts(a);long long w=ti(k);const char*t=ts(c);char ch=t&&t[0]?t[0]:' ';long long L=(long long)strlen(x);if(L>=w)return vs(x);char*out=(char*)malloc((size_t)w+1);long long d=w-L;for(long long i=0;i<d;i++)out[i]=ch;strcpy(out+d,x);return vs(out);}\n",
    "static V* str_split(V*a,V*b){const char*x=ts(a),*d=ts(b);size_t dl=strlen(d);V**it=0;long long n=0;if(dl==0){it=(V**)malloc(sizeof(V*));it[0]=vs(x);return vl(it,1);}const char*p=x;while(1){const char*q=strstr(p,d);it=(V**)realloc(it,sizeof(V*)*(size_t)(n+1));if(!q){it[n++]=vs(p);break;}size_t L=(size_t)(q-p);char*buf=(char*)malloc(L+1);memcpy(buf,p,L);buf[L]=0;it[n++]=vs(buf);p=q+dl;}return vl(it,n);}\n",
    "static V* str_join(V*l,V*sep){const char*d=ts(sep);if(l->t!=2)return vs(\"\");size_t cap=16,n=0;char*out=(char*)malloc(cap);out[0]=0;for(long long k=0;k<l->n;k++){char*e=ts(l->a[k]);size_t need=n+strlen(e)+strlen(d)+2;if(need>cap){cap=need*2;out=(char*)realloc(out,cap);}if(k){strcpy(out+n,d);n+=strlen(d);}strcpy(out+n,e);n+=strlen(e);}return vs(out);}\n",
    "static V* arr_rev(V*l){if(l->t!=2)return l;V**it=(V**)malloc(sizeof(V*)*(size_t)(l->n?l->n:1));for(long long k=0;k<l->n;k++)it[k]=l->a[l->n-1-k];return vl(it,l->n);}\n",
    "static V* arr_count(V*l,V*x){if(l->t!=2)return vi(0);long long c=0;for(long long k=0;k<l->n;k++)if(cmp2(l->a[k],x)==0)c++;return vi(c);}\n",
    "static V* arr_sum(V*l){if(l->t!=2)return vi(0);int isf=0;double s=0;for(long long k=0;k<l->n;k++){if(l->a[k]->t==3)isf=1;s+=td(l->a[k]);}return isf?vf(s):vi((long long)s);}\n",
    "static V* arr_sort(V*l){if(l->t!=2)return l;long long n=l->n;V**it=(V**)malloc(sizeof(V*)*(size_t)(n?n:1));for(long long k=0;k<n;k++)it[k]=l->a[k];for(long long i=1;i<n;i++){V*x=it[i];long long j=i-1;while(j>=0&&cmp2(it[j],x)>0){it[j+1]=it[j];j--;}it[j+1]=x;}return vl(it,n);}\n",
    "static V* ord_of(V*v){const char*s=ts(v);return vi(s&&s[0]?(long long)(unsigned char)s[0]:0);}\n",
    "static V* chr_of(V*v){char b[2];b[0]=(char)ti(v);b[1]=0;return vs(b);}\n",
    "static V* abs_of(V*v){if(v->t==3)return vf(v->d<0?-v->d:v->d);long long x=ti(v);return vi(x<0?-x:x);}\n",
    "static V* sqrt_of(V*v){return vf(sqrt(td(v)));}\n",
    "static V* pow_of(V*a,V*b){return vf(pow(td(a),td(b)));}\n",
    "static V* round_of(V*v){return vi((long long)floor(td(v)+0.5));}\n",
    "static V* floor_of(V*v){return vi((long long)floor(td(v)));}\n",
    "static V* seed_of(V*v){srand((unsigned)ti(v));return vi(0);}\n",
    "static V* rand_of(void){return vi((long long)rand());}\n",
    "static V* randint_of(V*a,V*b){long long lo=ti(a),hi=ti(b);if(hi<lo){long long t=lo;lo=hi;hi=t;}return vi(lo+(long long)(rand()%(hi-lo+1)));}\n",
    "static long long g_dummy_rt;\n",
    NULL
};

/* ---------------- 字符串小工具 ---------------- */
static char *xf(const char *fmt, ...) {
    char tmp[4096];
    va_list ap;
    va_start(ap, fmt);
    int k = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (k < 0) { oom(); }
    char *r = (char *)malloc((size_t)k + 1);
    if (!r) oom();
    memcpy(r, tmp, (size_t)k + 1);
    return r;
}
static char *xcat(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    char *r = (char *)malloc(la + lb + 1);
    if (!r) oom();
    memcpy(r, a, la);
    memcpy(r + la, b, lb + 1);
    return r;
}

/* ---------------- 表达式：返回 C 表达式字符串 ---------------- */
static char *ex_expr(void);

typedef struct { const char *imp; const char *c; } BI;
static const BI g_bis[] = {
    {"len", "len_of"}, {"str", "to_str"}, {"to_str", "to_str"}, {"int", "to_int"},
    {"to_int", "to_int"}, {"float", "to_float"}, {"to_float", "to_float"},
    {"type_of", "type_of"}, {"typeof", "type_of"}, {"type", "type_of"},
    {"div", "div_of"}, {"trim", "str_trim"}, {"strip", "str_trim"},
    {"get", "dget2"}, {"has", "dhas"}, {"keys", "dkeys"},
    {"max", "max_arr"}, {"min", "min_arr"}, {"max_arr", "max_arr"}, {"min_arr", "min_arr"},
    {"strcut", "str_cut"}, {"substr", "str_cut"}, {"slice", "str_cut"},
    {"strcount", "str_count"}, {"str_count", "str_count"},
    {"upper", "str_upper"}, {"lower", "str_lower"},
    {"strreplace", "str_replace"}, {"replace", "str_replace"},
    {"strfind", "str_find"}, {"find", "str_find"},
    {"strpad", "str_pad"}, {"pad", "str_pad"},
    {"strsplit", "str_split"}, {"split", "str_split"},
    {"strjoin", "str_join"}, {"join", "str_join"},
    {"strrepeat", "str_repeat"}, {"repeat", "str_repeat"},
    {"sum_arr", "arr_sum"}, {"sum", "arr_sum"},
    {"arrcount", "arr_count"}, {"count", "arr_count"},
    {"arrrev", "arr_rev"}, {"rev", "arr_rev"}, {"reverse", "arr_rev"},
    {"sort", "arr_sort"}, {"arrsort", "arr_sort"},
    {"append", "lst_push"}, {"push", "lst_push"}, {"add", "lst_push"},
    {"randi", "randint_of"},
    {"pop", "lst_pop"},
    {"ord", "ord_of"}, {"chr", "chr_of"},
    {"abs", "abs_of"}, {"sqrt", "sqrt_of"}, {"pow", "pow_of"},
    {"round", "round_of"}, {"floor", "floor_of"},
    {"seed", "seed_of"}, {"rand", "rand_of"}, {"randint", "randint_of"},
    {NULL, NULL}
};
static const char *bi_cname(const char *name, int len) {
    for (int i = 0; g_bis[i].imp; i++)
        if ((int)strlen(g_bis[i].imp) == len && memcmp(g_bis[i].imp, name, (size_t)len) == 0)
            return g_bis[i].c;
    return NULL;
}
static int is_builtin(const char *name, int len) { return bi_cname(name, len) != NULL; }
static const char *builtin_cname(const char *name, int len) { return bi_cname(name, len); }

/* 逗号分隔的实参 → "(a, b, c)" */
static char *ex_args(void) {
    expect_op("(");            /* 先消耗真实的左括号，再写输出 */
    Buf b; memset(&b, 0, sizeof b);
    bputs(&b, "(");
    if (!is_op(")")) {
        char *e = ex_expr();
        bputs(&b, e);
        free(e);
        while (is_op(",")) {
            g_p++;
            bputs(&b, ", ");
            e = ex_expr();
            bputs(&b, e);
            free(e);
        }
    }
    expect_op(")");
    bputs(&b, ")");
    return b.p;
}

/* ---------- enum 成员表 ----------
   Impor 在解析期就把 `Color.RED` 脱糖成全局整型常量：枚举从 0 开始自增，
   显式 `= n` 打断自增。这里做同样的事：记下 (类型, 成员) → 值，
   表达式层遇到 `Type.MEMBER` 直接生成 `vi(值)`，运行期零开销。 */
typedef struct { int tid; int mid; long long v; } EnumC;
static EnumC g_enc[4096];
static int g_nenc;

static long long enum_val(int tid, int mid, int *ok) {
    for (int i = 0; i < g_nenc; i++)
        if (g_enc[i].tid == tid && g_enc[i].mid == mid) { *ok = 1; return g_enc[i].v; }
    *ok = 0;
    return 0;
}

/* ---------- struct 字段表 ----------
   实例直接落成字段字典：`new Point(3, 4)` → vd({"x":3, "y":4})，
   `p.x` → dget，`set p.x = v` → dset。复用已有的哈希字典运行时，
   字段读写 O(1)，也不必为字段另立一套值布局。 */
typedef struct { int sid; int nf; int fld[64]; } StructC;
static StructC g_stc[256];
static int g_nstc;

static StructC *struct_find(int sid) {
    for (int i = 0; i < g_nstc; i++) if (g_stc[i].sid == sid) return &g_stc[i];
    return NULL;
}

static char *ex_primary(void) {
    Tok *t = cur();
    if (t->t == TK_NUM) { g_p++; return xf("vi(%lld)", t->v); }
    if (t->t == TK_FLT) { g_p++; return xf("vf(%.17g)", t->d); }
    if (t->t == TK_STR) {
        char *s = xf("vs(\"%.*s\")", t->len, t->s);
        g_p++;
        return s;
    }
    if (t->t == TK_ID) {
        if (id_is(t, "true")) { g_p++; return xf("vb(1)"); }
        if (id_is(t, "false")) { g_p++; return xf("vb(0)"); }
        if (id_is(t, "nil")) { g_p++; return xf("vi(0)"); }
        /* new Point(3, 4)：结构体实例就是一张字段字典 */
        if (id_is(t, "new")) {
            g_p++;
            if (cur()->t != TK_ID) unsupported("new 后面要跟类型名");
            int sid = name_id(cur()->s, cur()->len);
            g_p++;
            StructC *sc = struct_find(sid);
            if (!sc) unsupported("new 了未声明的 struct（class 实例仍走 Python 后端）");
            expect_op("(");
            Buf b; memset(&b, 0, sizeof b);
            bputs(&b, "vd((V*[]){");
            int n = 0;
            skip_soft();
            while (!is_op(")") && cur()->t != TK_EOF) {
                char *e = ex_expr();
                if (n) bputs(&b, ", ");
                if (n < sc->nf) bprintf(&b, "vs(\"%s\"), %s", g_name[sc->fld[n]].name, e);
                free(e);
                n++;
                skip_soft();
                if (is_op(",")) { g_p++; skip_soft(); continue; }
                break;
            }
            expect_op(")");
            if (n != sc->nf) { free(b.p); unsupported("new 的实参个数与字段个数不一致"); }
            if (n == 0) bputs(&b, "0, 0");
            bprintf(&b, "}, %d)", n);
            return b.p;
        }
        /* 枚举成员 Type.MEMBER → 常量 */
        if (g_p + 2 < g_ntok && g_tok[g_p + 1].t == TK_OP && g_tok[g_p + 1].len == 1 &&
            g_tok[g_p + 1].s[0] == '.' && g_tok[g_p + 2].t == TK_ID) {
            int tid = name_id(t->s, t->len);
            int mid = name_id(g_tok[g_p + 2].s, g_tok[g_p + 2].len);
            int ok = 0;
            long long v = enum_val(tid, mid, &ok);
            if (ok) { g_p += 3; return xf("vi(%lld)", v); }
        }
        int id = name_id(t->s, t->len);
        int is_call = (g_p + 1 < g_ntok) && g_tok[g_p + 1].t == TK_OP &&
                      g_tok[g_p + 1].len == 1 && g_tok[g_p + 1].s[0] == '(';
        if (is_call) {
            g_line = t->line;
            g_p++;
            char *args = ex_args();
            /* 用户函数优先于内建：Impor 允许用 add / keys 这类名字定义自己的函数，
               此时不能落到内建映射上（否则 add(2,3) 会被当成 append 生成）。 */
            if (fn_find(id)) { char *r = xf("f%d%s", id, args); free(args); return r; }
            const char *bn = is_builtin(t->s, t->len) ? builtin_cname(t->s, t->len) : NULL;
            if (bn) { char *r = xf("%s%s", bn, args); free(args); return r; }
            free(args);
            unsupported_tok("调用了未定义的函数", t);
        }
        if (!sym_find(id)) { g_line = t->line; unsupported("引用了未声明的变量"); }
        g_p++;
        return xf("v%d", id);
    }
    if (is_op("(")) {
        g_p++;
        char *e = ex_expr();
        expect_op(")");
        char *r = xf("(%s)", e);
        free(e);
        return r;
    }
    if (is_op("[")) {
        g_p++;
        Buf b; memset(&b, 0, sizeof b);
        bputs(&b, "vl((V*[]){");
        int n = 0;
        skip_soft();
        while (!is_op("]") && cur()->t != TK_EOF) {
            char *e = ex_expr();
            if (n) bputs(&b, ", ");
            bputs(&b, e); free(e); n++;
            skip_soft();
            if (is_op(",")) { g_p++; skip_soft(); continue; }
            break;
        }
        expect_op("]");
        if (n == 0) bputs(&b, "0");
        bprintf(&b, "}, %d)", n);
        return b.p;
    }
    /* 字典字面量 {k: v, ...} */
    if (is_op("{")) {
        g_p++;
        Buf b; memset(&b, 0, sizeof b);
        bputs(&b, "vd((V*[]){");
        int np = 0;
        skip_soft();
        while (!is_op("}") && cur()->t != TK_EOF) {
            char *dk = ex_expr();
            skip_soft();
            expect_op(":");
            skip_soft();
            char *dv = ex_expr();
            if (np) bputs(&b, ", ");
            bprintf(&b, "%s, %s", dk, dv);
            free(dk); free(dv);
            np++;
            skip_soft();
            if (is_op(",")) { g_p++; skip_soft(); continue; }
            break;
        }
        expect_op("}");
        if (np == 0) bputs(&b, "0, 0");
        bprintf(&b, "}, %d)", np);
        return b.p;
    }
    g_line = t->line;
    unsupported_tok("表达式无法解析", t);
    return NULL;
}

static char *ex_postfix(void) {
    char *e = ex_primary();
    while (1) {
        if (is_op("[")) {
            g_p++;
            char *i = ex_expr();
            expect_op("]");
            char *r = xf("idx(%s, %s)", e, i);
            free(e); free(i);
            e = r;
            continue;
        }
        /* 方法调用：x.append(y) / s.upper()；不是调用形态则是 struct 字段读取 p.x */
        if (is_op(".") && g_p + 1 < g_ntok && g_tok[g_p + 1].t == TK_ID) {
            Tok *m = &g_tok[g_p + 1];
            int is_call = (g_p + 2 < g_ntok) && g_tok[g_p + 2].t == TK_OP &&
                          g_tok[g_p + 2].len == 1 && g_tok[g_p + 2].s[0] == '(';
            if (!is_call) {
                g_p += 2;
                char *r = xf("dget(%s, vs(\"%.*s\"))", e, m->len, m->s);
                free(e);
                e = r;
                continue;
            }
            const char *cn = builtin_cname(m->s, m->len);
            if (!cn) unsupported_tok("不支持的方法", m);
            g_p += 2;
            char *args = ex_args();
            char *r;
            if (args[1] == ')') r = xf("%s(%s)", cn, e);        /* 无参方法 */
            else r = xf("%s(%s, %s", cn, e, args + 1);          /* 第一个实参 = 接收者 */
            free(e); free(args);
            e = r;
            continue;
        }
        break;
    }
    return e;
}

static char *ex_unary(void) {
    if (is_op("-")) { g_p++; char *e = ex_unary(); char *r = xf("op_neg(%s)", e); free(e); return r; }
    if (is_op("+")) { g_p++; return ex_unary(); }
    if (cur_id_is("not")) { g_p++; char *e = ex_unary(); char *r = xf("vb(!truth(%s))", e); free(e); return r; }
    return ex_postfix();
}

static char *ex_mul(void) {
    char *l = ex_unary();
    while (is_op("*") || is_op("/") || is_op("%")) {
        const char *fn = is_op("*") ? "op_mul" : (is_op("/") ? "op_div" : "op_mod");
        g_p++;
        char *r0 = ex_unary();
        char *r = xf("%s(%s, %s)", fn, l, r0);
        free(l); free(r0);
        l = r;
    }
    return l;
}

static char *ex_add(void) {
    char *l = ex_mul();
    while (is_op("+") || is_op("-")) {
        const char *fn = is_op("+") ? "op_add" : "op_sub";
        g_p++;
        char *r0 = ex_mul();
        char *r = xf("%s(%s, %s)", fn, l, r0);
        free(l); free(r0);
        l = r;
    }
    return l;
}

static char *ex_cmp(void) {
    char *l = ex_add();
    const char *fn = NULL;
    if (is_op("==")) fn = "op_eq";
    else if (is_op("!=")) fn = "op_ne";
    else if (is_op("<=")) fn = "op_le";
    else if (is_op(">=")) fn = "op_ge";
    else if (is_op("<")) fn = "op_lt";
    else if (is_op(">")) fn = "op_gt";
    if (fn) {
        g_p++;
        char *r0 = ex_add();
        char *r = xf("%s(%s, %s)", fn, l, r0);
        free(l); free(r0);
        l = r;
    }
    return l;
}

static char *ex_and(void) {
    char *l = ex_cmp();
    while (cur_id_is("and")) {
        g_p++;
        char *r0 = ex_cmp();
        char *r = xf("vb(truth(%s) && truth(%s))", l, r0);
        free(l); free(r0);
        l = r;
    }
    return l;
}

static char *ex_or(void) {
    char *l = ex_and();
    while (cur_id_is("or")) {
        g_p++;
        char *r0 = ex_and();
        char *r = xf("vb(truth(%s) || truth(%s))", l, r0);
        free(l); free(r0);
        l = r;
    }
    return l;
}

static char *ex_expr(void) { return ex_or(); }

/* ---------------- 语句 ---------------- */
static void block(Buf *out);

/* `a[i] = v` / `a[i][j] = v`：进入时游标停在第一个 '['。
   生成 idx_set(...) 语句并返回 1；不是赋值形态（没遇到 '='）返回 0，游标已前移。
   抽成函数是因为 `set a[i] = v` 和裸 `a[i] = v` 两种写法都要用它。 */
static int gen_index_set(Buf *out, int id) {
    if (!sym_find(id)) unsupported("引用了未声明的变量");
    char *base = xf("v%d", id);
    while (is_op("[")) {
        g_p++;
        char *i = ex_expr();
        expect_op("]");
        if (is_op("=")) {
            g_p++;
            char *e = ex_expr();
            bprintf(out, "	idx_set(%s, %s, %s);\n", base, i, e);
            free(base); free(i); free(e);
            return 1;
        }
        char *nb = xf("idx(%s, %s)", base, i);
        free(base); free(i);
        base = nb;
    }
    free(base);
    return 0;
}

static void stmt(Buf *out) {
    Tok *t = cur();
    g_line = t->line;

    if (t->t == TK_IND) unsupported("多余的缩进");
    if (t->t == TK_DED || t->t == TK_EOF || t->t == TK_NL) return;

    /* var / set / const */
    if (id_is(t, "var") || id_is(t, "set") || id_is(t, "const")) {
        int is_decl = !id_is(t, "set");
        g_p++;
        if (cur()->t != TK_ID) unsupported("var/set 后面要跟变量名");
        int id = name_id(cur()->s, cur()->len);
        g_p++;
        /* `set a[i] = v`：set 后面直接跟下标，语义与裸 `a[i] = v` 完全相同 */
        if (!is_decl && is_op("[")) {
            if (!gen_index_set(out, id)) unsupported("这里只支持直接赋值");
            return;
        }
        /* `set p.x = v`：struct 字段赋值，实例是字典，直接 dset */
        if (!is_decl && is_op(".") && g_p + 1 < g_ntok && g_tok[g_p + 1].t == TK_ID) {
            g_p++;
            Tok *fld = cur();
            g_p++;
            if (!is_op("=")) unsupported("只支持 set 对象.字段 = 值");
            g_p++;
            char *e = ex_expr();
            bprintf(out, "	dset(v%d, vs(\"%.*s\"), %s);\n", id, fld->len, fld->s, e);
            free(e);
            return;
        }
        if (!is_op("=")) unsupported("这里只支持直接赋值");
        g_p++;
        char *e = ex_expr();
        if (is_decl) {
            if (g_top) {
                bprintf(&g_glb, "static V* v%d = 0;\n", id);
                gs_add(id);
                bprintf(out, "	v%d = %s;\n", id, e);
            } else {
                bprintf(out, "	V* v%d = %s;\n", id, e);
                sym_add(id);
            }
        } else {
            if (!sym_find(id)) { free(e); unsupported("给未声明的变量赋值"); }
            bprintf(out, "	v%d = %s;\n", id, e);
        }
        free(e);
        return;
    }

    /* 复合赋值 name += e */
    if (t->t == TK_ID && g_p + 2 < g_ntok && g_tok[g_p + 1].t == TK_OP &&
        g_tok[g_p + 1].len == 1 &&
        (g_tok[g_p + 1].s[0] == '+' || g_tok[g_p + 1].s[0] == '-' ||
         g_tok[g_p + 1].s[0] == '*' || g_tok[g_p + 1].s[0] == '/') &&
        g_tok[g_p + 2].t == TK_OP && g_tok[g_p + 2].len == 1 && g_tok[g_p + 2].s[0] == '=') {
        int id = name_id(t->s, t->len);
        if (!sym_find(id)) unsupported("给未声明的变量赋值");
        char c0 = g_tok[g_p + 1].s[0];
        const char *fn = (c0 == '+') ? "op_add" : (c0 == '-') ? "op_sub" : (c0 == '*') ? "op_mul" : "op_div";
        g_p += 3;
        char *e = ex_expr();
        bprintf(out, "	v%d = %s(v%d, %s);\n", id, fn, id, e);
        free(e);
        return;
    }

    /* 下标赋值 a[i] = v / m[i][j] = v */
    if (t->t == TK_ID && g_p + 1 < g_ntok && g_tok[g_p + 1].t == TK_OP &&
        g_tok[g_p + 1].len == 1 && g_tok[g_p + 1].s[0] == '[') {
        int id = name_id(t->s, t->len);
        g_p++;  /* 越过标识符，交给 gen_index_set 从 '[' 开始处理 */
        if (!gen_index_set(out, id)) unsupported("不支持下标的这种用法");
        return;
    }

    /* 纯赋值 name = e */
    if (t->t == TK_ID && g_p + 1 < g_ntok && g_tok[g_p + 1].t == TK_OP &&
        g_tok[g_p + 1].len == 1 && g_tok[g_p + 1].s[0] == '=') {
        int id = name_id(t->s, t->len);
        if (!sym_find(id)) unsupported("给未声明的变量赋值");
        g_p += 2;
        char *e = ex_expr();
        bprintf(out, "	v%d = %s;\n", id, e);
        free(e);
        return;
    }

    /* print(...) */
    if (id_is(t, "print")) {
        g_p++;
        expect_op("(");
        if (is_op(")")) {
            bputs(out, "	pnl();\n");
        } else {
            /* 先把全部实参求值到临时变量，再统一输出。
               解释器沿用 Python 语义：所有实参在 print 之前求值完，
               边求值边打印会把函数里的输出顺序打乱。 */
            char names[32][16];
            int n = 0;
            bputs(out, "	{\n");
            while (1) {
                char *e = ex_expr();
                if (n >= 32) { free(e); unsupported("print 的实参超过 32 个"); }
                snprintf(names[n], sizeof names[n], "_p%d", g_ptmp++);
                bprintf(out, "	V* %s = %s;\n", names[n], e);
                free(e);
                n++;
                if (is_op(",")) { g_p++; continue; }
                break;
            }
            for (int k = 0; k < n; k++) {
                if (k) bputs(out, "	sp();\n");
                bprintf(out, "	pr(%s);\n", names[k]);
            }
            bputs(out, "	pnl();\n	}\n");
        }
        expect_op(")");
        return;
    }

    /* return */
    if (id_is(t, "return")) {
        g_p++;
        if (cur()->t == TK_NL || cur()->t == TK_EOF || cur()->t == TK_DED || is_op("}")) {
            bputs(out, "	return vi(0);\n");
        } else {
            char *e = ex_expr();
            bprintf(out, "	return %s;\n", e);
            free(e);
        }
        return;
    }

    if (id_is(t, "break")) { g_p++; bputs(out, "	break;\n"); return; }
    if (id_is(t, "continue")) { g_p++; bputs(out, "	continue;\n"); return; }

    /* enum Name { A, B = 5, C } / enum Name 换行缩进 */
    if (id_is(t, "enum")) {
        g_p++;
        if (cur()->t != TK_ID) unsupported("enum 后面要跟类型名");
        int tid = name_id(cur()->s, cur()->len);
        g_p++;
        long long next = 0;
        int brace = 0;
        skip_nl();
        if (is_op("{")) { g_p++; brace = 1; }
        else if (cur()->t == TK_IND) { g_p++; }
        else unsupported("enum 后面要跟成员表");
        while (1) {
            skip_nl();
            if (!brace && cur()->t == TK_DED) { g_p++; break; }
            if (brace && is_op("}")) { g_p++; break; }
            if (cur()->t == TK_EOF) unsupported("enum 没有闭合");
            if (cur()->t != TK_ID) unsupported("enum 成员必须是名字");
            int mid = name_id(cur()->s, cur()->len);
            g_p++;
            if (is_op("=")) {
                g_p++;
                if (cur()->t != TK_NUM) unsupported("enum 显式值只支持整数字面量");
                next = cur()->v;
                g_p++;
            }
            if (g_nenc >= 4096) unsupported("enum 成员过多");
            g_enc[g_nenc].tid = tid;
            g_enc[g_nenc].mid = mid;
            g_enc[g_nenc].v = next;
            g_nenc++;
            next++;
            skip_nl();
            if (is_op(",")) g_p++;
        }
        return;
    }

    /* struct Name 换行 var f = 默认值 ... */
    if (id_is(t, "struct")) {
        g_p++;
        if (cur()->t != TK_ID) unsupported("struct 后面要跟类型名");
        int sid = name_id(cur()->s, cur()->len);
        g_p++;
        if (g_nstc >= 256) unsupported("struct 过多");
        StructC *sc = &g_stc[g_nstc++];
        sc->sid = sid;
        sc->nf = 0;
        int brace = 0;
        skip_nl();
        if (is_op("{")) { g_p++; brace = 1; }
        else if (cur()->t == TK_IND) { g_p++; }
        else unsupported("struct 后面要跟字段表");
        while (1) {
            skip_nl();
            if (!brace && cur()->t == TK_DED) { g_p++; break; }
            if (brace && is_op("}")) { g_p++; break; }
            if (cur()->t == TK_EOF) unsupported("struct 没有闭合");
            if (!cur_id_is("var")) unsupported("struct 体里只支持 var 字段");
            g_p++;
            if (cur()->t != TK_ID) unsupported("字段名缺失");
            if (sc->nf >= 64) unsupported("字段过多（快速子集上限 64）");
            sc->fld[sc->nf++] = name_id(cur()->s, cur()->len);
            g_p++;
            if (is_op("=")) {
                g_p++;
                /* 默认值先只做语法消费：new 的实参必须给齐（不齐就回退） */
                char *d = ex_expr();
                free(d);
            }
            skip_nl();
        }
        return;
    }

    /* match / switch：降成 if-else 链 */
    if (id_is(t, "match") || id_is(t, "switch")) {
        g_p++;
        char *sub = ex_expr();
        if (is_op(":")) g_p++;
        int s = ++g_seq;
        bprintf(out, "	{ V* _m%d = %s; int _d%d = 0;\n", s, sub, s);
        free(sub);
        int brace = 0;
        skip_nl();
        if (is_op("{")) { g_p++; brace = 1; }
        else if (cur()->t == TK_IND) { g_p++; }
        else unsupported("match 后面要跟块");
        while (1) {
            skip_nl();
            if (!brace && cur()->t == TK_DED) { g_p++; break; }
            if (brace && is_op("}")) { g_p++; break; }
            if (cur()->t == TK_EOF) unsupported("match 没有闭合");
            if (cur_id_is("case")) {
                g_p++;
                /* case v（裸名字且后面直接换行/冒号）= 绑定模式：任何值都命中并绑定 v */
                if (cur()->t == TK_ID && (g_p + 1 < g_ntok) &&
                    (g_tok[g_p + 1].t == TK_NL || g_tok[g_p + 1].t == TK_DED ||
                     (g_tok[g_p + 1].t == TK_OP && g_tok[g_p + 1].len == 1 &&
                      g_tok[g_p + 1].s[0] == ':'))) {
                    int vid = name_id(cur()->s, cur()->len);
                    g_p++;
                    if (is_op(":")) g_p++;
                    bprintf(out, "	if (!_d%d) { _d%d = 1;\n", s, s);
                    bprintf(out, "	V* v%d = _m%d;\n", vid, s);
                    sym_add(vid);
                    block(out);
                    bputs(out, "	}\n");
                    continue;
                }
                char *cv = ex_expr();
                if (is_op(":")) g_p++;
                bprintf(out, "	if (!_d%d && truth(op_eq(_m%d, %s))) { _d%d = 1;\n", s, s, cv, s);
                free(cv);
                block(out);
                bputs(out, "	}\n");
                continue;
            }
            if (cur_id_is("default") || cur_id_is("else")) {
                g_p++;
                if (is_op(":")) g_p++;
                bprintf(out, "	if (!_d%d) {\n", s);
                block(out);
                bputs(out, "	}\n");
                continue;
            }
            unsupported("match 体里只支持 case / default");
        }
        bputs(out, "	}\n");
        return;
    }

    /* import / use：模块由内建函数与 C 运行时提供，快速子集里当作声明消费掉。
       真的用 `mod.x` 访问模块成员时会落到「引用了未声明的变量」而回退。 */
    if (id_is(t, "import") || id_is(t, "use") || cur_id_is("from")) {
        while (cur()->t != TK_NL && cur()->t != TK_EOF && cur()->t != TK_DED) g_p++;
        return;
    }

    /* if / elif / else */
    if (id_is(t, "if")) {
        g_p++;
        char *e = ex_expr();
        if (is_op(":")) g_p++;
        bprintf(out, "	if (truth(%s)) {\n", e);
        free(e);
        block(out);
        bputs(out, "	}");
        skip_nl();
        while (cur_id_is("elif") || cur_id_is("elseif")) {
            g_p++;
            char *c = ex_expr();
            if (is_op(":")) g_p++;
            bprintf(out, " else if (truth(%s)) {\n", c);
            free(c);
            block(out);
            bputs(out, "	}");
            skip_nl();
        }
        if (cur_id_is("else")) {
            g_p++;
            skip_nl();
            if (cur_id_is("if")) {
                /* else if → 嵌套一层，语义等价 */
                bputs(out, " else {\n");
                stmt(out);
                bputs(out, "	}\n");
            } else {
                bputs(out, " else {\n");
                block(out);
                bputs(out, "	}\n");
            }
        } else {
            bputs(out, "\n");
        }
        return;
    }

    /* while */
    if (id_is(t, "while")) {
        g_p++;
        char *e = ex_expr();
        if (is_op(":")) g_p++;
        bprintf(out, "	while (truth(%s)) {\n", e);
        free(e);
        block(out);
        bputs(out, "	}\n");
        return;
    }

    /* for */
    if (id_is(t, "for")) {
        g_p++;
        if (cur()->t != TK_ID) unsupported("for 后面要跟循环变量");
        int id = name_id(cur()->s, cur()->len);
        g_p++;
        if (!cur_id_is("in")) unsupported("for 只支持 in");
        g_p++;
        int is_range = cur_id_is("range");
        if (is_range) {
            g_p++;
            expect_op("(");
            char *a1 = NULL, *a2 = NULL, *a3 = NULL;
            int argc = 0;
            if (!is_op(")")) {
                a1 = ex_expr(); argc = 1;
                if (is_op(",")) {
                    g_p++;
                    a2 = ex_expr(); argc = 2;
                    if (is_op(",")) { g_p++; a3 = ex_expr(); argc = 3; }
                }
            }
            expect_op(")");
            if (is_op(":")) g_p++;
            int s = ++g_seq;
            const char *from = (argc >= 2) ? a1 : "vi(0)";
            const char *to = (argc >= 2) ? a2 : a1;
            const char *step = (argc >= 3) ? a3 : "vi(1)";
            bprintf(out, "	{ long long b%d = ti(%s), e%d = ti(%s), w%d = ti(%s);\n",
                    s, from, s, to, s, step);
            bprintf(out, "		for (long long c%d = b%d; rcond(c%d, e%d, w%d); c%d += w%d) {\n",
                    s, s, s, s, s, s, s);
            bprintf(out, "		V* v%d = vi(c%d);\n", id, s);
            sym_add(id);
            block(out);
            bputs(out, "		}\n    }\n");
            return;
        }
        char *e = ex_expr();
        if (is_op(":")) g_p++;
        int s = ++g_seq;
        bprintf(out, "	{ V* L%d = %s; long long n%d = ti(len_of(L%d));\n", s, e, s, s);
        free(e);
        bprintf(out, "		for (long long c%d = 0; c%d < n%d; c%d++) {\n", s, s, s, s);
        bprintf(out, "		V* v%d = at_of(L%d, c%d);\n", id, s, s);
        sym_add(id);
        block(out);
        bputs(out, "		}\n    }\n");
        return;
    }

    /* 表达式语句：函数调用 / 方法调用 */
    if (t->t == TK_ID && g_p + 1 < g_ntok && g_tok[g_p + 1].t == TK_OP &&
        g_tok[g_p + 1].len == 1 && (g_tok[g_p + 1].s[0] == '(' || g_tok[g_p + 1].s[0] == '.')) {
        char *e = ex_expr();
        bprintf(out, "	(void)(%s);\n", e);
        free(e);
        return;
    }

    unsupported_tok("不支持的语句", t);
}

static void block(Buf *out) {
    skip_nl();
    if (is_op("{")) {
        g_p++;
        while (1) {
            skip_nl();
            while (cur()->t == TK_IND || cur()->t == TK_DED) g_p++;
            skip_nl();
            if (cur()->t == TK_EOF) unsupported("花括号没有闭合");
            if (is_op("}")) { g_p++; break; }
            stmt(out);
        }
        return;
    }
    if (cur()->t != TK_IND) unsupported("这里应该是缩进块");
    g_p++;
    while (1) {
        skip_nl();
        if (cur()->t == TK_DED) { g_p++; break; }
        if (cur()->t == TK_EOF) break;
        stmt(out);
    }
}

static void toplevel(void) {
    while (1) {
        skip_nl();
        Tok *t = cur();
        if (t->t == TK_EOF) break;
        if (t->t == TK_DED) { g_p++; continue; }
        if (id_is(t, "def") || id_is(t, "func")) {
            g_p++;
            if (cur()->t != TK_ID) unsupported("def 后面要跟函数名");
            int id = name_id(cur()->s, cur()->len);
            g_p++;
            int np = 0;
            Buf fnb; memset(&fnb, 0, sizeof fnb);
            int save_nsym = g_nsym, save_base = g_scope_base, save_top = g_top;
            g_scope_base = g_nsym;
            g_top = 0;
            bprintf(&fnb, "static V* f%d(", id);
            expect_op("(");
            if (!is_op(")")) {
                while (1) {
                    if (cur()->t != TK_ID) unsupported("参数必须是名字");
                    int pid = name_id(cur()->s, cur()->len);
                    g_p++;
                    if (np) bputs(&fnb, ", ");
                    bprintf(&fnb, "V* v%d", pid);
                    sym_add(pid);
                    np++;
                    if (is_op(",")) { g_p++; continue; }
                    break;
                }
            }
            expect_op(")");
            if (is_op(":")) g_p++;
            bputs(&fnb, ") {\n");
            block(&fnb);
            bputs(&fnb, "}\n\n");
            bputs(&g_defs, fnb.p ? fnb.p : "");
            free(fnb.p);
            if (g_nfn >= MAXFN) unsupported("函数过多");
            g_fn[g_nfn].id = id;
            g_fn[g_nfn].np = np;
            g_nfn++;
            if (id >= 0 && id < MAXNAME) g_fnp[id] = np + 1;
            g_nsym = save_nsym;
            g_scope_base = save_base;
            g_top = save_top;
            continue;
        }
        stmt(&g_main);
    }
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "用法: fastc <输入.impor> <输出.c>\n");
        return 4;
    }
    const char *in = argv[1], *outpath = argv[2];
    FILE *f = fopen(in, "rb");
    if (!f) { fprintf(stderr, "fastc: 打不开 %s\n", in); return 4; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); fprintf(stderr, "fastc: 空文件\n"); return 4; }
    char *src = (char *)malloc((size_t)sz + 1);
    if (!src) oom();
    if (fread(src, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); return 4; }
    src[sz] = 0;
    fclose(f);
    g_src_name = in;

    clock_t t0 = clock();
    lex(src, (size_t)sz);
    clock_t t1 = clock();

    /* 预扫顶层 def 签名，支持前向调用 */
    {
        int depth = 0;
        for (int i = 0; i < g_ntok; i++) {
            Tok *t = &g_tok[i];
            if (t->t == TK_IND) depth++;
            else if (t->t == TK_DED) { if (depth > 0) depth--; }
            else if (depth == 0 && t->t == TK_ID && (id_is(t, "def") || id_is(t, "func"))) {
                if (i + 1 < g_ntok && g_tok[i + 1].t == TK_ID) {
                    int id = name_id(g_tok[i + 1].s, g_tok[i + 1].len);
                    int np = 0, k = i + 2;
                    if (k < g_ntok && g_tok[k].t == TK_OP && g_tok[k].len == 1 && g_tok[k].s[0] == '(') {
                        k++;
                        if (!(g_tok[k].t == TK_OP && g_tok[k].len == 1 && g_tok[k].s[0] == ')')) {
                            np = 1;
                            for (; k < g_ntok; k++) {
                                if (g_tok[k].t == TK_OP && g_tok[k].len == 1 && g_tok[k].s[0] == ',') np++;
                                if (g_tok[k].t == TK_OP && g_tok[k].len == 1 && g_tok[k].s[0] == ')') break;
                            }
                        }
                    }
                    if (!fn_find(id)) {
                        g_fn[g_nfn].id = id; g_fn[g_nfn].np = np; g_nfn++;
                        if (id >= 0 && id < MAXNAME) g_fnp[id] = np + 1;
                    }
                }
            }
        }
    }
    g_p = 0;
    toplevel();
    clock_t t2 = clock();

    Buf o; memset(&o, 0, sizeof o);
    bputs(&o, "/* 由 fastc 纯 C 前端生成，不要手改 */\n");
    for (int i = 0; RT[i]; i++) bputs(&o, RT[i]);
    bputs(&o, "\n");
    static unsigned char seen[MAXFN];
    memset(seen, 0, sizeof seen);
    for (int i = 0; i < g_nfn; i++) {
        int id = g_fn[i].id;
        if (id >= 0 && id < (int)sizeof seen) {
            if (seen[id]) continue;
            seen[id] = 1;
        } else {
            int dup = 0;
            for (int j = 0; j < i; j++) if (g_fn[j].id == id) { dup = 1; break; }
            if (dup) continue;
        }
        bprintf(&o, "static V* f%d(", g_fn[i].id);
        for (int j = 0; j < g_fn[i].np; j++) bputs(&o, j ? ", V*" : "V*");
        if (g_fn[i].np == 0) bputs(&o, "void");
        bputs(&o, ");\n");
    }
    bputs(&o, "\n");
    if (g_glb.n) { bputn(&o, g_glb.p, g_glb.n); bputs(&o, "\n"); }
    if (g_defs.n) bputn(&o, g_defs.p, g_defs.n);
    bputs(&o, "int main(void) {\n");
    if (g_main.n) bputn(&o, g_main.p, g_main.n);
    bputs(&o, "	return 0;\n}\n");

    FILE *w = fopen(outpath, "wb");
    if (!w) { fprintf(stderr, "fastc: 写不了 %s\n", outpath); return 4; }
    fwrite(o.p, 1, o.n, w);
    fclose(w);
    fprintf(stderr, "fastc: %s -> %s（%llu 字节 C，%d token，%d 函数）\n",
            in, outpath, (unsigned long long)o.n, g_ntok, g_nfn);
    if (getenv("FASTAT"))
        fprintf(stderr, "  [计时] 词法 %ld ms, 生成 %ld ms, 写出+末尾 %ld ms\n",
                (long)((t1 - t0) * 1000 / CLOCKS_PER_SEC),
                (long)((t2 - t1) * 1000 / CLOCKS_PER_SEC),
                (long)((clock() - t2) * 1000 / CLOCKS_PER_SEC));
    return 0;
}
