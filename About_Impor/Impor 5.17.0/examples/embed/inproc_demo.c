/* inproc_demo.c —— 进程内 Impor VM 的最小宿主
 *
 * 验四件事：
 *   1. host_call 双向通（脚本 → 宿主 → 脚本）
 *   2. 带参数调脚本函数，拿回字符串
 *   3. 指令预算能把死循环停住，而且宿主不卡
 *   4. 热重载后同名函数换实现
 *
 * 编译（32 位，随包 tcc 就够）：
 *   tcc -I imporc_core\src\core -I imporc_core\src\ucd ^
 *       -o _lab\inproc_demo.exe examples\embed\inproc_demo.c ^
 *       imporc_core\src\embed\imp_embed_inproc.c <核心 .o 列表>
 */
#include <stdio.h>
#include <string.h>
#include <windows.h>

#include "imp_embed_inproc.h"

static int g_calls = 0;

/* 宿主自己的"C 函数"：脚本 host_call("get_config", "{}") 会走到这里 */
static const char *host_fn(const char *name, const char *args, void *ud)
{
    (void)args;
    (void)ud;
    g_calls++;
    if (strcmp(name, "get_config") == 0) return "{\"mode\":\"fast\",\"tenant\":\"demo\"}";
    if (strcmp(name, "upper") == 0) {
        static char up[128];
        int i;
        for (i = 0; args && args[i] && i < 127; i++) {
            char c = args[i];
            up[i] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
        }
        up[i] = 0;
        return up;
    }
    return NULL;   /* 不认识的名字 → nil，脚本那边能判空 */
}

static double now_ms(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

int main(int argc, char **argv)
{
    ImporInproc *vm;
    const char *base;
    char p1[512], p2[512], p3[512];
    int rc;
    double t0, t1;
    int i;

    if (argc < 2) {
        printf("usage: inproc_demo <repo-root>\n");
        return 2;
    }
    base = argv[1];
    snprintf(p1, sizeof(p1), "%s/examples/embed/inproc_plugin.impor", base);
    snprintf(p2, sizeof(p2), "%s/examples/embed/inproc_v2.impor", base);
    snprintf(p3, sizeof(p3), "%s/examples/embed/inproc_slow.impor", base);

    printf("impor inproc backend v%s (single instance, not thread safe)\n", impor_inproc_version());

    vm = impor_inproc_new();
    if (!vm) { printf("new failed: already one instance alive\n"); return 1; }
    impor_inproc_set_host_fn(vm, host_fn, NULL);
    impor_inproc_set_budget_ms(vm, 3000);

    /* ---------- 1. 编译 + 跑顶层 ---------- */
    rc = impor_inproc_load(vm, p1);
    if (rc != IMP_EMB_OK) { printf("load rc=%d err=%s\n", rc, impor_inproc_error(vm)); return 1; }
    rc = impor_inproc_run(vm);
    printf("[run]  rc=%d out=%s", rc, impor_inproc_output(vm, NULL));
    if (rc != IMP_EMB_OK) printf("      err=%s\n", impor_inproc_error(vm));

    /* ---------- 2. 带参数调脚本函数 ---------- */
    {
        const char *a[1];
        a[0] = "world";
        rc = impor_inproc_call(vm, "greet", a, 1);
        printf("[call greet] rc=%d ret=%s\n", rc, impor_inproc_output(vm, NULL));
        a[0] = "100";
        rc = impor_inproc_call(vm, "sum_to", a, 1);
        printf("[call sum_to 100] rc=%d ret=%s\n", rc, impor_inproc_output(vm, NULL));
        rc = impor_inproc_call(vm, "no_such_fn", NULL, 0);
        printf("[call missing] rc=%d err=%s\n", rc, impor_inproc_error(vm));
    }

    /* ---------- 3. 调用开销 ---------- */
    {
        const char *a[1];
        a[0] = "x";
        t0 = now_ms();
        for (i = 0; i < 1000; i++) impor_inproc_call(vm, "greet", a, 1);
        t1 = now_ms();
        printf("[perf] 1000 calls: %.2f ms  (%.1f us/call)\n", t1 - t0, (t1 - t0) * 1000.0 / 1000.0);
    }

    /* ---------- 4. 热重载 ---------- */
    rc = impor_inproc_load(vm, p2);
    printf("[reload] load rc=%d\n", rc);
    rc = impor_inproc_run(vm);
    printf("[reload] run  rc=%d out=%s", rc, impor_inproc_output(vm, NULL));
    {
        const char *a[1];
        a[0] = "world";
        rc = impor_inproc_call(vm, "greet", a, 1);
        printf("[reload] greet rc=%d ret=%s\n", rc, impor_inproc_output(vm, NULL));
    }

    /* ---------- 5. 预算：死循环必须停 ---------- */
    rc = impor_inproc_load(vm, p3);
    printf("[budget] load rc=%d\n", rc);
    t0 = now_ms();
    rc = impor_inproc_run(vm);
    t1 = now_ms();
    printf("[budget] rc=%d elapsed=%.1f ms err=%s\n", rc, t1 - t0, impor_inproc_error(vm));
    printf("[budget] host still alive, host_call count=%d\n", g_calls);

    impor_inproc_free(vm);
    printf("[done] freed, second new should work again\n");

    vm = impor_inproc_new();
    printf("[done] second new = %s\n", vm ? "ok" : "NULL");
    impor_inproc_free(vm);
    return 0;
}
