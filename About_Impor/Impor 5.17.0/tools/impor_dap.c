/* impor_dap.c — Impor 原生 DAP 调试适配器（Debug Adapter Protocol）
 *
 * 特点：不依赖 Python，复用 impor_eval.c 的完整解释器（同一翻译单元），
 *       通过解释器里的 dbg_* 钩子观察语句级执行、栈帧与局部变量。
 *
 * 编译：impor\tcc\win32\x86_64-win32-tcc.exe -o tools\impor_dap.exe tools\impor_dap.c
 * 用法：由编辑器以 stdio 方式拉起（见 vscode-impor 的 launch 配置）
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#define main impor_eval_main
#include "impor_eval.c"
#undef main

#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#include <wchar.h>
__declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned cp, unsigned long flags,
                                                        const char *s, int cb, wchar_t *out, int cch);
FILE *_wfopen(const wchar_t *name, const wchar_t *mode);
__declspec(dllimport) int __stdcall PeekNamedPipe(void *h, void *buf, unsigned long n,
                                                  unsigned long *rd, unsigned long *avail,
                                                  unsigned long *left);
__declspec(dllimport) void *__stdcall GetStdHandle(unsigned long which);
char *_fullpath(char *abs, const char *rel, size_t len);
#define DAP_STDIN (-10)
#endif

static char *dap_read_file(const char *path, int *out_len);

/* ================= 动态字符串 ================= */

typedef struct {
    char *s;
    int n, cap;
} SB;

static void sb_init(SB *b)
{
    b->cap = 256;
    b->n = 0;
    b->s = (char *)xmalloc((size_t)b->cap);
    b->s[0] = 0;
}

static void sb_need(SB *b, int extra)
{
    if (b->n + extra + 1 <= b->cap) return;
    while (b->n + extra + 1 > b->cap) b->cap *= 2;
    b->s = (char *)xrealloc(b->s, (size_t)b->cap);
}

static void sb_addn(SB *b, const char *s, int n)
{
    if (n <= 0) return;
    sb_need(b, n);
    memcpy(b->s + b->n, s, (size_t)n);
    b->n += n;
    b->s[b->n] = 0;
}

static void sb_add(SB *b, const char *s)
{
    if (s) sb_addn(b, s, (int)strlen(s));
}

static void sb_printf(SB *b, const char *fmt, ...)
{
    char tmp[2048];
    va_list ap;
    int k;
    va_start(ap, fmt);
    k = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    if (k < 0) return;
    if (k >= (int)sizeof(tmp)) k = (int)sizeof(tmp) - 1;
    sb_addn(b, tmp, k);
}

/* JSON 字符串（含外层引号） */
static void sb_esc(SB *b, const char *s)
{
    sb_add(b, "\"");
    if (s) {
        while (*s) {
            unsigned char c = (unsigned char)*s++;
            switch (c) {
            case '"': sb_add(b, "\\\""); break;
            case '\\': sb_add(b, "\\\\"); break;
            case '\n': sb_add(b, "\\n"); break;
            case '\r': sb_add(b, "\\r"); break;
            case '\t': sb_add(b, "\\t"); break;
            default:
                if (c < 0x20) sb_printf(b, "\\u%04x", c);
                else sb_addn(b, (const char *)&c, 1);
            }
        }
    }
    sb_add(b, "\"");
}

/* ================= 最小 JSON 解析 ================= */

typedef struct JVal {
    int t; /* 0 null, 1 bool, 2 num, 3 str, 4 arr, 5 obj */
    double num;
    int b;
    char *s;
    struct JVal **items;
    char **keys;
    int n, cap;
} JVal;

static JVal *jnew(int t)
{
    JVal *v = (JVal *)xmalloc(sizeof(JVal));
    memset(v, 0, sizeof(JVal));
    v->t = t;
    return v;
}

static void jpush(JVal *o, const char *key, JVal *v)
{
    if (o->n >= o->cap) {
        o->cap = o->cap ? o->cap * 2 : 8;
        o->items = (JVal **)xrealloc(o->items, sizeof(JVal *) * (size_t)o->cap);
        o->keys = (char **)xrealloc(o->keys, sizeof(char *) * (size_t)o->cap);
    }
    o->keys[o->n] = key ? xstrdup(key) : 0;
    o->items[o->n++] = v;
}

static const char *jws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static int jhex(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static char *jparse_str(const char **pp)
{
    const char *p = *pp;
    SB b;
    sb_init(&b);
    if (*p == '"') p++;
    while (*p && *p != '"') {
        if (*p == '\\') {
            p++;
            switch (*p) {
            case 'n': sb_add(&b, "\n"); p++; break;
            case 't': sb_add(&b, "\t"); p++; break;
            case 'r': sb_add(&b, "\r"); p++; break;
            case 'b': sb_add(&b, "\b"); p++; break;
            case 'f': sb_add(&b, "\f"); p++; break;
            case 'u': {
                int cp = 0, i, ok = 1;
                p++;
                for (i = 0; i < 4; i++) {
                    int h = jhex(p[i]);
                    if (h < 0) { ok = 0; break; }
                    cp = cp * 16 + h;
                }
                p += ok ? 4 : 0;
                if (!ok) break;
                if (cp < 0x80) {
                    char c = (char)cp;
                    sb_addn(&b, &c, 1);
                } else if (cp < 0x800) {
                    char t2[2];
                    t2[0] = (char)(0xC0 | (cp >> 6));
                    t2[1] = (char)(0x80 | (cp & 0x3F));
                    sb_addn(&b, t2, 2);
                } else {
                    char t3[3];
                    t3[0] = (char)(0xE0 | (cp >> 12));
                    t3[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                    t3[2] = (char)(0x80 | (cp & 0x3F));
                    sb_addn(&b, t3, 3);
                }
                break;
            }
            default: {
                char c = *p ? *p : 0;
                if (c) sb_addn(&b, &c, 1);
                p++;
            }
            }
        } else {
            sb_addn(&b, p, 1);
            p++;
        }
    }
    if (*p == '"') p++;
    *pp = p;
    return b.s;
}

static JVal *jparse_val(const char **pp)
{
    const char *p = jws(*pp);
    if (*p == '{') {
        JVal *o = jnew(5);
        p++;
        for (;;) {
            char *key;
            p = jws(p);
            if (*p == '}') { p++; break; }
            if (*p != '"') break;
            key = jparse_str(&p);
            p = jws(p);
            if (*p == ':') p++;
            jpush(o, key, jparse_val(&p));
            p = jws(p);
            if (*p == ',') { p++; continue; }
            if (*p == '}') { p++; break; }
            break;
        }
        *pp = p;
        return o;
    }
    if (*p == '[') {
        JVal *a = jnew(4);
        p++;
        for (;;) {
            p = jws(p);
            if (*p == ']') { p++; break; }
            jpush(a, 0, jparse_val(&p));
            p = jws(p);
            if (*p == ',') { p++; continue; }
            if (*p == ']') { p++; break; }
            break;
        }
        *pp = p;
        return a;
    }
    if (*p == '"') {
        JVal *v = jnew(3);
        v->s = jparse_str(&p);
        *pp = p;
        return v;
    }
    if (!strncmp(p, "true", 4)) { JVal *v = jnew(1); v->b = 1; *pp = p + 4; return v; }
    if (!strncmp(p, "false", 5)) { JVal *v = jnew(1); v->b = 0; *pp = p + 5; return v; }
    if (!strncmp(p, "null", 4)) { *pp = p + 4; return jnew(0); }
    {
        char *end = 0;
        double d = strtod(p, &end);
        JVal *v = jnew(2);
        v->num = d;
        *pp = end ? end : p + 1;
        return v;
    }
}

static JVal *jget(JVal *o, const char *key)
{
    int i;
    if (!o || o->t != 5) return 0;
    for (i = 0; i < o->n; i++)
        if (o->keys[i] && !strcmp(o->keys[i], key)) return o->items[i];
    return 0;
}

static const char *jstr(JVal *o, const char *key, const char *dflt)
{
    JVal *v = jget(o, key);
    if (v && v->t == 3 && v->s) return v->s;
    return dflt;
}

static int jint(JVal *o, const char *key, int dflt)
{
    JVal *v = jget(o, key);
    if (v && v->t == 2) return (int)v->num;
    return dflt;
}

/* ---------- 临时诊断日志（写入 %TEMP%\impor_dap_recv.log） ---------- */
static void dbg_log(const char *s)
{
    const char *t = getenv("TEMP");
    char path[1024];
    FILE *f;
    if (!t || !*t) t = ".";
    snprintf(path, sizeof(path), "%s\\impor_dap_recv.log", t);
    f = fopen(path, "ab");
    if (!f) return;
    fprintf(f, "%s\n", s);
    fclose(f);
}

/* ================= 协议收发 ================= */

static int g_out_seq = 1;

static void send_raw(const char *json)
{
    char lb[600];
    fprintf(stdout, "Content-Length: %d\r\n\r\n%s", (int)strlen(json), json);
    fflush(stdout);
    snprintf(lb, sizeof(lb), "SEND: %.400s", json);
    dbg_log(lb);
}

static void send_response_body(int req_seq, const char *cmd, int ok, const char *body,
                               const char *errmsg)
{
    SB b;
    sb_init(&b);
    sb_printf(&b, "{\"seq\":%d,\"type\":\"response\",\"request_seq\":%d,\"success\":%s,\"command\":",
              g_out_seq++, req_seq, ok ? "true" : "false");
    sb_esc(&b, cmd);
    if (!ok) {
        sb_add(&b, ",\"message\":");
        sb_esc(&b, errmsg ? errmsg : "失败");
    }
    if (body && *body) {
        sb_add(&b, ",\"body\":");
        sb_add(&b, body);
    }
    sb_add(&b, "}");
    send_raw(b.s);
    free(b.s);
}

static void send_response(int req_seq, const char *cmd, const char *body)
{
    send_response_body(req_seq, cmd, 1, body, 0);
}

static void send_event(const char *ev, const char *body)
{
    SB b;
    sb_init(&b);
    sb_printf(&b, "{\"seq\":%d,\"type\":\"event\",\"event\":", g_out_seq++);
    sb_esc(&b, ev);
    if (body && *body) {
        sb_add(&b, ",\"body\":");
        sb_add(&b, body);
    }
    sb_add(&b, "}");
    send_raw(b.s);
    free(b.s);
}

static void send_output(const char *category, const char *text)
{
    SB b;
    sb_init(&b);
    sb_add(&b, "{\"category\":");
    sb_esc(&b, category);
    sb_add(&b, ",\"output\":");
    sb_esc(&b, text);
    sb_add(&b, "}");
    send_event("output", b.s);
    free(b.s);
}

/* 把脚本的 print 接成 DAP 的 output 事件（stdout 通道已被协议占用） */
static void dap_sink(const char *s)
{
    send_output("stdout", s ? s : "");
}

static char *read_message(void)
{
    char line[512];
    int len = -1;

    for (;;) {
        int i = 0, c;
        for (;;) {
            c = fgetc(stdin);
            if (c == EOF) return 0;
            if (c == '\n') break;
            if (c == '\r') continue;
            if (i < (int)sizeof(line) - 1) line[i++] = (char)c;
        }
        line[i] = 0;
        if (i == 0) break;
        if (!strncmp(line, "Content-Length:", 15)) len = atoi(line + 15);
    }
    if (len <= 0) return 0;
    {
        char *body = (char *)xmalloc((size_t)len + 1);
        int got = 0;
        while (got < len) {
            int r = (int)fread(body + got, 1, (size_t)(len - got), stdin);
            if (r <= 0) break;
            got += r;
        }
        body[got] = 0;
        return body;
    }
}

/* ================= 调试会话状态 ================= */

enum { ST_IDLE = 0, ST_RUNNING, ST_PAUSED, ST_DONE };

static int g_state = ST_IDLE;
static char *g_program = 0;
static int g_bps[256];
static int g_nbp = 0;
static int g_step_mode = 0;   /* 0 无 / 1 over / 2 in / 3 out */
static int g_step_depth = 0;
static Node *g_stop_node = 0;
static int g_exc_break = 0;
static int g_configured = 0;
static int g_stop_on_entry = 0;

/* 变量引用表：把「环境」或「容器值」映射成 variablesReference */
enum { R_ENV = 0, R_LIST, R_DICT, R_INST };
typedef struct {
    int kind;
    void *p;
} RefSlot;

static RefSlot g_refs[1024];
static int g_nref = 0;

static void refs_reset(void) { g_nref = 0; }

static int ref_add(int kind, void *p)
{
    if (g_nref >= 1024) return 0;
    g_refs[g_nref].kind = kind;
    g_refs[g_nref].p = p;
    return 2000 + g_nref++;
}

static void free_jval(JVal *v);

static void free_jval(JVal *v)
{
    int i;
    if (!v) return;
    for (i = 0; i < v->n; i++) {
        free_jval(v->items[i]);
        if (v->keys && v->keys[i]) free(v->keys[i]);
    }
    if (v->s) free(v->s);
    if (v->items) free(v->items);
    if (v->keys) free(v->keys);
    free(v);
}

static int is_exec_stmt(Node *n)
{
    const char *k;
    if (!n || !n->kind) return 0;
    k = n->kind;
    if (!strcmp(k, "block") || !strcmp(k, "program") || !strcmp(k, "params")) return 0;
    if (!strcmp(k, "param") || !strcmp(k, "args") || !strcmp(k, "export")) return 0;
    return 1;
}

static int bp_hit(int line)
{
    int i;
    for (i = 0; i < g_nbp; i++)
        if (g_bps[i] == line) return 1;
    return 0;
}

static int stdin_ready(void)
{
#ifdef _WIN32
    void *h = GetStdHandle((unsigned long)DAP_STDIN);
    unsigned long avail = 0;
    if (!h) return 0;
    if (PeekNamedPipe(h, 0, 0, 0, &avail, 0)) return avail > 0;
#endif
    return 0;
}

static void handle_message(const char *json);
static void dap_pump(void);

static void dap_stop(Node *n, const char *reason)
{
    SB b;
    int is_exc = (reason && !strcmp(reason, "exception"));
    g_state = ST_PAUSED;
    g_stop_node = n;
    g_step_mode = 0;
    sb_init(&b);
    sb_add(&b, "{\"reason\":");
    sb_esc(&b, reason);
    sb_add(&b, ",\"description\":");
    if (is_exc) {
        sb_esc(&b, (g_exc_msg && *g_exc_msg) ? g_exc_msg : (g_exc_name ? g_exc_name : "Error"));
    } else {
        char buf[64];
        snprintf(buf, sizeof(buf), "第 %d 行", n ? n->line : 0);
        sb_esc(&b, buf);
    }
    if (is_exc) {
        sb_add(&b, ",\"text\":");
        sb_esc(&b, (g_exc_name ? g_exc_name : "Error"));
    }
    sb_add(&b, ",\"threadId\":1,\"allThreadsStopped\":true}");
    send_event("stopped", b.s);
    free(b.s);
    dap_pump();
}

/* 异常抛出时被解释器回调：开启了「未捕获异常」断点就停下 */
static void dap_on_exc(void)
{
    if (g_state != ST_RUNNING) return;
    if (!g_exc_break) return;
    dap_stop(g_stop_node, "exception");
}

static void dap_on_stmt(Node *n)
{
    int hit = 0;

    if (g_state != ST_RUNNING) return;
    if (!is_exec_stmt(n)) return;

    if (bp_hit(n->line)) hit = 1;
    else if (g_step_mode == 1 && g_ndepth <= g_step_depth) hit = 1;
    else if (g_step_mode == 2) hit = 1;
    else if (g_step_mode == 3 && g_ndepth < g_step_depth) hit = 1;

    if (hit) {
        dap_stop(n, g_step_mode ? "step" : "breakpoint");
        return;
    }
    if (stdin_ready()) {
        char *msg = read_message();
        if (msg) {
            handle_message(msg);
            free(msg);
        }
    }
}

static void dap_pump(void)
{
    while (g_state == ST_PAUSED) {
        char *msg = read_message();
        if (!msg) exit(0);
        handle_message(msg);
        free(msg);
    }
}

/* ================= 变量与栈帧 ================= */

static Env *frame_env(int idx)
{
    int real = g_ndepth - 1 - idx;
    if (real < 0 || real >= g_ndepth) return 0;
    return g_frames[real].env;
}

static int container_ref(Val *v)
{
    if (!v) return 0;
    if (v->t == V_LIST) return ref_add(R_LIST, v);
    if (v->t == V_DICT) return ref_add(R_DICT, v);
    if (v->t == V_INST) return ref_add(R_INST, v);
    return 0;
}

static void add_var(SB *b, const char *name, Val *v, int first)
{
    char *disp;
    if (!first) sb_add(b, ",");
    sb_add(b, "{\"name\":");
    sb_esc(b, name);
    sb_add(b, ",\"value\":");
    disp = (v && v->t == V_NULL) ? "None" : val_str(v);
    sb_esc(b, disp);
    sb_add(b, ",\"type\":");
    sb_esc(b, tname(v));
    sb_printf(b, ",\"variablesReference\":%d}", container_ref(v));
}

/* ================= 请求处理 ================= */

static void run_program(void);

static void handle_request(int seq, const char *cmd, JVal *args)
{
    if (!strcmp(cmd, "initialize")) {
        send_response(seq, cmd,
                      "{\"supportsConfigurationDoneRequest\":true,"
                      "\"supportsEvaluateForHovers\":true,"
                      "\"supportsExceptionInfoRequest\":true,"
                      "\"supportsTerminateRequest\":true,"
                      "\"supportsRestartRequest\":false,"
                      "\"supportsSetVariable\":false,"
                      "\"supportsConditionalBreakpoints\":false,"
                      "\"supportsHitConditionalBreakpoints\":false,"
                      "\"supportsLogPoints\":false,"
                      "\"exceptionBreakpointFilters\":[{\"filter\":\"uncaught\",\"label\":\"未捕获异常\",\"default\":true}]}");
        /* DAP 1.51+：客户端收到 initialized 事件后才会发 launch/attach，
           把它放在 launch 里会导致双方互相等待（死锁）。 */
        send_event("initialized", 0);
        return;
    }

    if (!strcmp(cmd, "launch") || !strcmp(cmd, "attach")) {
        const char *prog = jstr(args, "program", "");
        if (g_program) { free(g_program); g_program = 0; }
        if (prog && *prog) {
#ifdef _WIN32
            char full[2048];
            /* 已是绝对路径就原样保留：_fullpath 按 ANSI 处理会把 UTF-8 中文路径弄坏 */
            if (prog[0] == '/' || prog[0] == '\\' || (prog[0] && prog[1] == ':')) {
                g_program = xstrdup(prog);
            } else if (_fullpath(full, prog, (int)sizeof(full))) {
                g_program = xstrdup(full);
            } else {
                g_program = xstrdup(prog);
            }
#else
            g_program = xstrdup(prog);
#endif
        }
        g_configured = 0;
        g_state = ST_IDLE;
        {
            JVal *soe = jget(args, "stopOnEntry");
            g_stop_on_entry = (soe && soe->t == 1 && soe->b) ? 1 : 0;
        }
        send_response(seq, cmd, 0);
        return;
    }

    if (!strcmp(cmd, "setBreakpoints")) {
        JVal *bps = jget(args, "breakpoints");
        SB body;
        int i, first = 1;
        g_nbp = 0;
        sb_init(&body);
        sb_add(&body, "{\"breakpoints\":[");
        if (bps && bps->t == 4) {
            for (i = 0; i < bps->n; i++) {
                int line = jint(bps->items[i], "line", 0);
                if (line <= 0) continue;
                if (g_nbp < 256) g_bps[g_nbp++] = line;
                if (!first) sb_add(&body, ",");
                first = 0;
                sb_printf(&body, "{\"verified\":true,\"line\":%d}", line);
            }
        }
        sb_add(&body, "]}");
        send_response(seq, cmd, body.s);
        free(body.s);
        return;
    }

    if (!strcmp(cmd, "setExceptionBreakpoints")) {
        JVal *f = jget(args, "filters");
        g_exc_break = (f && f->t == 4 && f->n > 0);
        send_response(seq, cmd, "{\"breakpoints\":[]}");
        return;
    }

    if (!strcmp(cmd, "configurationDone")) {
        send_response(seq, cmd, 0);
        if (!g_configured) {
            g_configured = 1;
            run_program();
        }
        return;
    }

    if (!strcmp(cmd, "threads")) {
        send_response(seq, cmd, "{\"threads\":[{\"id\":1,\"name\":\"主线程\"}]}");
        return;
    }

    if (!strcmp(cmd, "stackTrace")) {
        SB b;
        int i, first = 1;
        sb_init(&b);
        sb_add(&b, "{\"stackFrames\":[");
        for (i = 0; i < g_ndepth; i++) {
            int real = g_ndepth - 1 - i;
            if (!first) sb_add(&b, ",");
            first = 0;
            sb_printf(&b, "{\"id\":%d,\"name\":", i);
            sb_esc(&b, g_frames[real].name ? g_frames[real].name : "<fn>");
            sb_printf(&b, ",\"line\":%d,\"column\":1,\"source\":{\"name\":", g_frames[real].line);
            {
                const char *base = g_program ? g_program : "";
                const char *p = base, *last = base;
                while (*p) { if (*p == '\\' || *p == '/') last = p + 1; p++; }
                sb_esc(&b, last);
            }
            sb_add(&b, ",\"path\":");
            sb_esc(&b, g_program ? g_program : "");
            sb_add(&b, "}}");
        }
        sb_printf(&b, "],\"totalFrames\":%d}", g_ndepth);
        send_response(seq, cmd, b.s);
        free(b.s);
        return;
    }

    if (!strcmp(cmd, "scopes")) {
        int fidx = jint(args, "frameId", 0);
        SB b;
        sb_init(&b);
        sb_printf(&b, "{\"scopes\":[{\"name\":\"局部变量\",\"variablesReference\":%d,\"expensive\":false},"
                      "{\"name\":\"全局变量\",\"variablesReference\":1,\"expensive\":false}]}",
                  1000 + fidx);
        send_response(seq, cmd, b.s);
        free(b.s);
        return;
    }

    if (!strcmp(cmd, "variables")) {
        int ref = jint(args, "variablesReference", 0);
        SB b;
        int i, first = 1;
        sb_init(&b);
        sb_add(&b, "{\"variables\":[");
        if (ref >= 2000 && ref - 2000 < g_nref) {
            RefSlot *rs = &g_refs[ref - 2000];
            Val *v = (Val *)rs->p;
            if (rs->kind == R_LIST && v) {
                for (i = 0; i < v->n; i++) {
                    char nm[32];
                    snprintf(nm, sizeof(nm), "[%d]", i);
                    add_var(&b, nm, v->a[i], first);
                    first = 0;
                }
            } else if (rs->kind == R_DICT && v) {
                for (i = 0; i < v->n; i++) {
                    char *nm = val_str(v->a[i]);
                    add_var(&b, nm, v->b[i], first);
                    first = 0;
                }
            } else if (rs->kind == R_INST && v) {
                Env *ie = v->env;
                if (ie) {
                    for (i = 0; i < ie->n; i++) {
                        if (ie->annot[i] && !strcmp(ie->annot[i], "function")) continue;
                        add_var(&b, ie->names[i], ie->vals[i], first);
                        first = 0;
                    }
                }
            }
        } else {
            Env *env = (ref == 1) ? g_global : frame_env(ref - 1000);
            if (env) {
                for (i = 0; i < env->n; i++) {
                    Val *v = env->vals[i];
                    if (v && v->t == V_BUILTIN) continue;
                    if (v && v->t == V_CLS) continue;
                    add_var(&b, env->names[i], v, first);
                    first = 0;
                }
            }
        }
        sb_add(&b, "]}");
        send_response(seq, cmd, b.s);
        free(b.s);
        return;
    }

    if (!strcmp(cmd, "evaluate")) {
        int fidx = jint(args, "frameId", 0);
        const char *expr = jstr(args, "expression", "");
        Env *env = frame_env(fidx);
        Val *v;
        SB b;
        if (!env) env = g_global;
        refs_reset();
        v = eval_sub_expr(expr, env);
        if (g_thrown) {
            char *m = g_exc_msg ? g_exc_msg : "求值失败";
            g_thrown = 0;
            g_exc_name = 0;
            g_exc_msg = 0;
            g_exc_line = 0;
            send_response_body(seq, cmd, 0, 0, m);
            return;
        }
        sb_init(&b);
        sb_add(&b, "{\"result\":");
        {
            char *s = (v && v->t == V_NULL) ? "None" : val_str(v);
            sb_esc(&b, s);
        }
        sb_add(&b, ",\"type\":");
        sb_esc(&b, tname(v));
        sb_printf(&b, ",\"variablesReference\":%d}", v ? container_ref(v) : 0);
        send_response(seq, cmd, b.s);
        free(b.s);
        return;
    }

    if (!strcmp(cmd, "continue")) {
        g_step_mode = 0;
        g_state = ST_RUNNING;
        send_response(seq, cmd, "{\"allThreadsContinued\":true}");
        send_event("continued", "{\"threadId\":1,\"allThreadsContinued\":true}");
        return;
    }

    if (!strcmp(cmd, "next") || !strcmp(cmd, "stepIn") || !strcmp(cmd, "stepOut")) {
        if (!strcmp(cmd, "next")) g_step_mode = 1;
        else if (!strcmp(cmd, "stepIn")) g_step_mode = 2;
        else g_step_mode = 3;
        g_step_depth = g_ndepth;
            g_state = ST_RUNNING;
        send_response(seq, cmd, 0);
        return;
    }

    if (!strcmp(cmd, "pause")) {
        send_response(seq, cmd, 0);
        if (g_state == ST_RUNNING) dap_stop(g_stop_node, "pause");
        return;
    }

    if (!strcmp(cmd, "disconnect") || !strcmp(cmd, "terminate")) {
        send_response(seq, cmd, 0);
        if (g_state == ST_DONE || g_state == ST_IDLE) {
            send_event("terminated", 0);
            fflush(stdout);
            exit(0);
        }
        g_state = ST_DONE;
        return;
    }

    if (!strcmp(cmd, "exceptionInfo")) {
        SB b;
        const char *nm = g_exc_name ? g_exc_name : "Error";
        const char *ms = g_exc_msg ? g_exc_msg : "";
        sb_init(&b);
        sb_add(&b, "{\"exceptionId\":");
        sb_esc(&b, nm);
        sb_add(&b, ",\"description\":");
        sb_esc(&b, ms);
        sb_add(&b, ",\"breakMode\":\"unhandled\",\"details\":{\"message\":");
        sb_esc(&b, ms);
        sb_add(&b, ",\"typeName\":");
        sb_esc(&b, nm);
        sb_add(&b, "}}");
        send_response(seq, cmd, b.s);
        free(b.s);
        return;
    }

    /* 未知请求一律回成功，避免客户端挂住 */
    send_response(seq, cmd, 0);
}

static void handle_message(const char *json)
{
    const char *p = json;
    JVal *msg = jparse_val(&p);
    if (!msg) return;
    if (msg->t == 5) {
        const char *type = jstr(msg, "type", "");
        if (!strcmp(type, "request")) {
            int seq = jint(msg, "seq", 0);
            const char *cmd = jstr(msg, "command", "");
            handle_request(seq, cmd, jget(msg, "arguments"));
        }
    }
    free_jval(msg);
}

/* ================= 跑脚本 ================= */

static void run_program(void)
{
    int slen = 0, i, nerr = 0;
    char *src;
    Node *root;

    if (!g_program) {
        send_output("stderr", "没有指定要调试的脚本（launch 的 program 参数为空）\n");
        send_event("terminated", 0);
        return;
    }
    src = dap_read_file(g_program, &slen);
    if (!src) {
        char buf[1024];
        snprintf(buf, sizeof(buf), "无法打开 %s\n", g_program);
        send_output("stderr", buf);
        send_event("terminated", 0);
        return;
    }

    g_cur_file = g_program;
    strip_header(src, slen);
    g_src = src;
    g_len = slen;
    g_pos = 0;
    lex_all();
    g_tp = 0;
    root = parse_program();

    for (i = 0; i < g_ndiag; i++) {
        if (g_diags[i].sev <= 1) {
            char buf[1024];
            snprintf(buf, sizeof(buf), "%s:%d:%d: 语法错误: %s\n",
                     g_program, g_diags[i].line, g_diags[i].col, g_diags[i].msg);
            send_output("stderr", buf);
            nerr++;
        }
    }
    if (nerr) {
        send_event("terminated", 0);
        return;
    }

    g_global = env_new(0);
    register_builtins(g_global);

    g_out_sink = dap_sink;
    g_dbg_hook = dap_on_stmt;
    g_dbg_exc_hook = dap_on_exc;
    g_state = ST_RUNNING;
    g_step_mode = g_stop_on_entry ? 2 : 0;
    g_step_depth = 0;

    dbg_push("<module>", 1);
    dbg_bind_env(g_global);
    ex_block(root, g_global);
    dbg_pop(0);

    g_dbg_hook = 0;
    g_dbg_exc_hook = 0;
    g_out_sink = 0;
    g_state = ST_DONE;

    if (g_thrown) {
        char buf[1024];
        snprintf(buf, sizeof(buf), "%s: %s（第 %d 行）\n",
                 g_exc_name ? g_exc_name : "Error", g_exc_msg ? g_exc_msg : "", g_exc_line);
        send_output("stderr", buf);
        send_event("exited", "{\"exitCode\":1}");
    } else {
        send_event("exited", "{\"exitCode\":0}");
    }
    send_event("terminated", 0);
}

/* ================= 文件读取（支持 UTF-8 路径） ================= */

/* VS Code 传进来的 program 是 UTF-8（本项目路径含中文），CRT 的 fopen 按 ANSI 解释会打不开。
   先转 UTF-16 用 _wfopen 打开，失败再退回 ANSI fopen。 */
static char *dap_read_file(const char *path, int *out_len)
{
    FILE *f = 0;
    long sz;
    char *buf;
    *out_len = 0;
#ifdef _WIN32
    {
        wchar_t wp[2048];
        int wn = MultiByteToWideChar(65001, 0, path, -1, wp, 2048);
        if (wn > 0) f = _wfopen(wp, L"rb");
    }
#endif
    if (!f) f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return 0; }
    buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return 0; }
    sz = (long)fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[sz] = 0;
    *out_len = (int)sz;
    return buf;
}

/* ================= 入口 ================= */

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
#ifdef _WIN32
    /* 关键：DAP 走 stdio 二进制通道。若留在文本模式，"\n" 会被 CRT 改成 "\r\n"，
       头部变成 "Content-Length: N\r\r\n\r\r\n"，客户端找不到空行结束标记，
       把 body 当头部读，协议立刻错乱并 disconnect。 */
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    setvbuf(stdout, 0, _IONBF, 0);
    dbg_log("=== adapter start ===");

    while (1) {
        char *msg = read_message();
        if (!msg) { dbg_log("=== stdin EOF ==="); break; }
        dbg_log(msg);
        handle_message(msg);
        free(msg);
    }
    return 0;
}