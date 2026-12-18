/* imp_embed_inproc.c —— 进程内 Impor VM 的实现
 *
 * 做的事很少，但每一行都是踩过的点：
 *   1. 编译/执行复用 imp_compile + imp_vm_run，不另写一套解释器；
 *   2. 输出走 imp_vm 的 out 钩子，不重定向 stdout（重定向会和宿主自己的 printf 打架）；
 *   3. 预算换算成指令条数，在 VM 的指令边界上扣，死循环也停得下来；
 *   4. host_call 通过 VM 的宿主钩子转出去，宿主看到的只是一对字符串。
 */
#include "imp_embed_inproc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imp_alloc.h"
#include "imp_code.h"
#include "imp_gc.h"
#include "imp_int.h"
#include "imp_obj.h"
#include "imp_parse.h"
#include "imp_set.h"
#include "imp_value.h"
#include "imp_vm.h"

#define EMB_VERSION "2.0"

/* imp_ctime.c 提供；imp_vm.h 没暴露时间接口，这里自己声明一下 */
long long imp_now_us(void);/* 1 ms 折算多少条指令。本机实测（while 里 1 次加法 + 2 次存取）约 2.4e7 条/秒，
 * 取 24000 条/ms 与实测齐平；复杂脚本身每条指令更贵，会提前停 —— 这是刻意选的
 * 方向：宁可报"超时"，不要停不住。 */
#define INSTR_PER_MS 24000LL
#define DEF_OUT_CAP  (256u * 1024u)

typedef struct {
    char  *p;
    size_t len, cap;
    int    truncated;
} Buf;

struct ImporInproc {
    ImpFunc     *fn;          /* 当前版本编译出来的顶层函数 */
    Buf          out;
    char         err[512];
    long long    budget;      /* 0 = 不限 */
    int          budget_ms;   /* 墙钟预算（毫秒）；0 = 不限 */
    size_t       out_cap;
    ImporInprocHostFn host_fn;
    void        *host_ud;
    size_t       last_instr;   /* 本次 run/call 花掉的指令数（差值，不是累计） */
    size_t       base_instr;   /* begin 时的累计值，用来算差值 */
    char         src_name[260];
};

static int g_live = 0;        /* 进程内只允许一个：VM 的栈/帧/全局都是静态量 */

/* ---------------- 小工具 ---------------- */

static void buf_reset(Buf *b)
{
    b->len = 0;
    b->truncated = 0;
    if (b->p) b->p[0] = 0;
}

static void buf_append(Buf *b, const char *d, size_t n, size_t cap)
{
    if (!b->p || n == 0) return;
    if (b->len + n + 1 > cap) {
        size_t room = (cap > b->len + 1) ? (cap - b->len - 1) : 0;
        if (room > 0) {
            memcpy(b->p + b->len, d, room);
            b->len += room;
            b->p[b->len] = 0;
        }
        b->truncated = 1;
        return;
    }
    if (b->len + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap : 1024;
        char *np;
        while (nc < b->len + n + 1) nc *= 2;
        if (nc > cap) nc = cap;
        np = (char *)realloc(b->p, nc);
        if (!np) { b->truncated = 1; return; }
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->len, d, n);
    b->len += n;
    b->p[b->len] = 0;
}

static int on_out(const char *d, size_t n, void *ud)
{
    ImporInproc *vm = (ImporInproc *)ud;
    buf_append(&vm->out, d, n, vm->out_cap);
    return (int)n;
}

static void on_err(const char *msg, void *ud)
{
    ImporInproc *vm = (ImporInproc *)ud;
    snprintf(vm->err, sizeof(vm->err), "%s", msg ? msg : "");
}

static const char *on_host_call(void *ud, const char *name, const char *args)
{
    ImporInproc *vm = (ImporInproc *)ud;
    if (!vm->host_fn) return NULL;
    return vm->host_fn(name, args, vm->host_ud);
}

static char *slurp(const char *path, size_t *out_len)
{
    FILE *fp = fopen(path, "rb");
    char *buf;
    long n;
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (n < 0) { fclose(fp); return NULL; }
    buf = (char *)malloc((size_t)n + 1);
    if (!buf) { fclose(fp); return NULL; }
    if (n > 0 && fread(buf, 1, (size_t)n, fp) != (size_t)n) { free(buf); fclose(fp); return NULL; }
    buf[n] = 0;
    fclose(fp);
    *out_len = (size_t)n;
    return buf;
}

static int is_callable(ImpV v)
{
    return imp_v_is_ptr(v) && imp_obj_type(v) == IMP_OT_FUNC;
}

/* ---------------- 生命周期 ---------------- */

ImporInproc *impor_inproc_new(void)
{
    ImporInproc *vm;
    if (g_live) return NULL;                 /* 单例：见头文件里的硬约束 */

    imp_alloc_init();
    imp_gc_init(8u * 1024u * 1024u);
    imp_obj_init();
    imp_int_init();
    imp_set_init();
    imp_vm_init();

    vm = (ImporInproc *)calloc(1, sizeof(ImporInproc));
    if (!vm) return NULL;
    vm->out_cap = DEF_OUT_CAP;
    vm->out.cap = 1024;
    vm->out.p = (char *)malloc(vm->out.cap);
    if (vm->out.p) vm->out.p[0] = 0;

    imp_vm_set_out_hook(on_out, vm);
    imp_vm_set_err_hook(on_err, vm);
    imp_vm_set_host_hook(on_host_call, vm);
    g_live = 1;
    return vm;
}

void impor_inproc_free(ImporInproc *vm)
{
    if (!vm) return;
    imp_vm_set_out_hook(NULL, NULL);
    imp_vm_set_err_hook(NULL, NULL);
    imp_vm_set_host_hook(NULL, NULL);
    imp_vm_set_budget(0);
    imp_vm_clear_break();
    free(vm->out.p);
    free(vm);
    imp_vm_shutdown();
    g_live = 0;
}

/* ---------------- 编译 ---------------- */

int impor_inproc_load_src(ImporInproc *vm, const char *src, size_t len, const char *name)
{
    char cerr[512];
    ImpFunc *f;
    if (!vm || !src) return IMP_EMB_ERR_ARG;
    cerr[0] = 0;
    imp_vm_clear_error();
    f = imp_compile(src, len, cerr, sizeof(cerr));
    if (!f) {
        snprintf(vm->err, sizeof(vm->err), "%s", cerr[0] ? cerr : "compile failed");
        return IMP_EMB_ERR_COMPILE;
    }
    vm->fn = f;
    snprintf(vm->src_name, sizeof(vm->src_name), "%s", name ? name : "<src>");
    vm->err[0] = 0;
    return IMP_EMB_OK;
}

int impor_inproc_load(ImporInproc *vm, const char *path)
{
    char *src;
    size_t len = 0;
    int rc;
    if (!vm || !path) return IMP_EMB_ERR_ARG;
    src = slurp(path, &len);
    if (!src) {
        snprintf(vm->err, sizeof(vm->err), "cannot read %s", path);
        return IMP_EMB_ERR_IO;
    }
    rc = impor_inproc_load_src(vm, src, len, path);
    free(src);
    return rc;
}

/* ---------------- 执行 ---------------- */

static int finish(ImporInproc *vm)
{
    int br = imp_vm_break_reason();
    const char *e = imp_vm_last_error();
    ImpVmStats st;
    /* 以前这里一律写 0，于是 impor_inproc_instructions() 永远返回 0 —— 接口在、
     * 数字假。宿主拿它做计费/限流会静默失效，所以改成真差值：
     * 本次花掉多少 = 累计值 - begin 时记下的累计值。错误路径同样能拿到。 */
    imp_vm_stats(&st);
    vm->last_instr = st.instructions >= vm->base_instr
                   ? st.instructions - vm->base_instr : 0;
    if (br == 1) {
        if (!vm->err[0]) snprintf(vm->err, sizeof(vm->err), "instruction budget exhausted");
        return IMP_EMB_ERR_TIMEOUT;
    }
    if (br == 2) {
        if (!vm->err[0]) snprintf(vm->err, sizeof(vm->err), "aborted by host");
        return IMP_EMB_ERR_ABORT;
    }
    if (e && e[0]) {
        if (!vm->err[0]) snprintf(vm->err, sizeof(vm->err), "%s", e);
        return IMP_EMB_ERR_RUNTIME;
    }
    return IMP_EMB_OK;
}

static void begin(ImporInproc *vm)
{
    ImpVmStats st;
    buf_reset(&vm->out);
    vm->err[0] = 0;
    imp_vm_clear_error();
    imp_vm_clear_break();
    imp_vm_stats(&st);
    vm->base_instr = st.instructions;
    imp_vm_set_budget(vm->budget);
    /* 指令预算单打不够：脚本如果在疯狂分配，同样 1e7 条指令可能花掉 5 秒。
     * 所以再压一条墙钟线，两个哪个先到算哪个。 */
    if (vm->budget_ms > 0)
        imp_vm_set_deadline_us(imp_now_us() + (long long)vm->budget_ms * 1000LL);
    else
        imp_vm_set_deadline_us(0);
}

int impor_inproc_run(ImporInproc *vm)
{
    if (!vm || !vm->fn) return IMP_EMB_ERR_NOFUNC;
    begin(vm);
    /* run 是幂等的：把上一次留下的全局符号清掉，顶层 var/def 重新写入。
     * 不清就会遇到"第二次跑还在用第一次的值"，嵌入式场景里这是最难查的错。 */
    imp_vm_reset_globals();
    imp_vm_run(vm->fn);
    return finish(vm);
}

int impor_inproc_call(ImporInproc *vm, const char *fn, const char **args, int nargs)
{
    ImpV fv;
    ImpV argv[16];
    ImpV r;
    int i;
    if (!vm || !fn) return IMP_EMB_ERR_ARG;
    if (nargs < 0 || nargs > 16) return IMP_EMB_ERR_ARG;
    fv = imp_vm_get_global(fn, strlen(fn));
    if (!is_callable(fv)) {
        snprintf(vm->err, sizeof(vm->err), "no such function: %s", fn);
        return IMP_EMB_ERR_NOFUNC;
    }
    for (i = 0; i < nargs; i++) {
        const char *a = args && args[i] ? args[i] : "";
        argv[i] = imp_str_new(a, strlen(a));
    }
    begin(vm);
    r = imp_vm_call_value(fv, argv, nargs);
    if (imp_vm_break_reason() == 0 && (imp_vm_last_error() == NULL || imp_vm_last_error()[0] == 0)) {
        /* 返回值统一转成字符串丢进输出缓冲：宿主只学一个取结果的方法。
         * 别只处理字符串——sum_to(100) 返回的是整数，那样会静默丢结果。 */
        if (!imp_v_is_nil(r)) {
            ImpV s = imp_vm_value_to_str(r);
            if (imp_v_is_ptr(s) && imp_obj_type(s) == IMP_OT_STR)
                buf_append(&vm->out, imp_str_data(s), imp_str_bytes(s), vm->out_cap);
        }
    }
    return finish(vm);
}

/* ---------------- 钩子与查询 ---------------- */

void impor_inproc_set_budget(ImporInproc *vm, long long instructions)
{
    if (!vm) return;
    vm->budget = instructions > 0 ? instructions : 0;
}

void impor_inproc_set_budget_ms(ImporInproc *vm, int ms)
{
    if (!vm) return;
    vm->budget_ms = ms > 0 ? ms : 0;
    /* 指令线留 1.6 倍余量：真正的护栏是墙钟线，指令线只防"时间读取被节流"的极端情况 */
    vm->budget = ms > 0 ? (long long)ms * INSTR_PER_MS * 16 / 10 : 0;
}

void impor_inproc_abort(ImporInproc *vm)
{
    (void)vm;
    imp_vm_request_break(2);
}

void impor_inproc_set_host_fn(ImporInproc *vm, ImporInprocHostFn fn, void *ud)
{
    if (!vm) return;
    vm->host_fn = fn;
    vm->host_ud = ud;
}

const char *impor_inproc_output(ImporInproc *vm, size_t *len)
{
    if (!vm) return "";
    if (len) *len = vm->out.len;
    return vm->out.p ? vm->out.p : "";
}

void impor_inproc_output_cap(ImporInproc *vm, size_t cap)
{
    if (!vm || cap == 0) return;
    vm->out_cap = cap;
}

int impor_inproc_output_truncated(ImporInproc *vm)
{
    return vm ? vm->out.truncated : 0;
}

const char *impor_inproc_error(ImporInproc *vm)
{
    return vm ? vm->err : "no vm";
}

const char *impor_inproc_version(void) { return EMB_VERSION; }

size_t impor_inproc_instructions(ImporInproc *vm)
{
    return vm ? vm->last_instr : 0;
}
