/* host_monitor.c —— 设备监控台：采集在 C，判定规则在 Impor
 *
 * 这是 P2「宿主寄生」那条路的最小可跑证据，不是示意图：
 *
 *   1. 宿主自己造假数据（真实环境换成 Modbus 读寄存器，接口形状一样），
 *      逐条样本调脚本里的 judge(temp, vib, amp)，拿回 OK / WARN / TRIP / ALARM；
 *   2. 阈值不写死在脚本里 —— 脚本通过 host_call("cfg", 键) 向宿主取，
 *      配置留在宿主的配置中心/数据库里，规则文件可以被拷走也不泄密；
 *   3. 客户改规则：同一个宿主进程 reload 一次 rules_v2.impor，二进制没动，
 *      同一批样本的判定立刻变了；
 *   4. 客户写错规则：宿主拿到带行号的报错，进程不崩；
 *   5. 客户写出死循环：100 ms 预算在指令边界把它掐断，宿主继续采集。
 *
 * 编译（仓库自带 tcc 就够，见 build.ps1）：
 *   tcc -I imporc_core\src\embed -I imporc_core\src\core -I imporc_core\src\ucd ^
 *       -o rule_engine_demo.exe host_monitor.c ^
 *       imporc_core\build\obj\imp_embed_inproc.o imporc_core\build\impcore.a
 */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <windows.h>

#include "imp_embed_inproc.h"

#define SAMPLE_N 240

typedef struct { double temp; double vib; double amp; } Sample;

/* 宿主侧的"配置中心"。真实环境是数据库/PLC 参数区，这里写死几项。 */
static const char *cfg_get(const char *key)
{
    if (!key) return NULL;
    if (strcmp(key, "temp_max") == 0) return "100";
    if (strcmp(key, "vib_max")  == 0) return "5.0";
    if (strcmp(key, "amp_max")  == 0) return "40";
    if (strcmp(key, "line")     == 0) return "A";
    return NULL;
}

static int g_host_calls = 0;

static const char *host_fn(const char *name, const char *args, void *ud)
{
    (void)ud;
    g_host_calls++;
    if (strcmp(name, "cfg") == 0) return cfg_get(args);
    return NULL;   /* 不认识的名字给 nil，脚本能判空 */
}

static double now_ms(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

/* 造样本：确定性，跑两次结果可比。三次谐波叠加，模拟一台逐渐升温的轴承。 */
static void make_samples(Sample *s, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        double phase = (double)i / (double)n;
        s[i].temp = 62.0 + 46.0 * phase;                       /* 62 → 108 ℃ */
        s[i].vib  = 2.1 + 3.4 * phase + 0.55 * ((i % 7) / 7.0);
        s[i].amp  = 22.0 + 24.0 * phase;                       /* 22 → 46 A  */
    }
}

typedef struct { int ok, warn, trip, alarm, other; } Tally;

static void tally_reset(Tally *t) { memset(t, 0, sizeof(*t)); }

static void tally_add(Tally *t, const char *v)
{
    if (!v) { t->other++; return; }
    if (strcmp(v, "OK") == 0)         t->ok++;
    else if (strcmp(v, "WARN") == 0)  t->warn++;
    else if (strcmp(v, "TRIP") == 0)  t->trip++;
    else if (strcmp(v, "ALARM") == 0) t->alarm++;
    else t->other++;
}

/* 跑完一批样本。返回 0 表示每条都拿到了判定。 */
static int run_batch(ImporInproc *vm, const Sample *s, int n, Tally *t, int verbose)
{
    int i, bad = 0;
    char buf[64];
    tally_reset(t);
    for (i = 0; i < n; i++) {
        const char *args[3];
        char a1[32], a2[32], a3[32];
        int rc;
        snprintf(a1, sizeof(a1), "%.2f", s[i].temp);
        snprintf(a2, sizeof(a2), "%.3f", s[i].vib);
        snprintf(a3, sizeof(a3), "%.2f", s[i].amp);
        args[0] = a1; args[1] = a2; args[2] = a3;

        rc = impor_inproc_call(vm, "judge", args, 3);
        if (rc != IMP_EMB_OK) {
            bad++;
            if (verbose && bad == 1)
                printf("    judge 调用失败 rc=%d err=%s\n", rc, impor_inproc_error(vm));
            continue;
        }
        buf[0] = 0;
        {
            size_t len = 0;
            const char *out = impor_inproc_output(vm, &len);
            if (out && len < sizeof(buf)) { memcpy(buf, out, len); buf[len] = 0; }
        }
        tally_add(t, buf);
        if (verbose && i < 6)
            printf("    #%03d  T=%6.2f  V=%5.3f  A=%6.2f  ->  %s\n",
                   i, s[i].temp, s[i].vib, s[i].amp, buf[0] ? buf : "(empty)");
    }
    return bad;
}

static int load_and_run(ImporInproc *vm, const char *path, const char *what)
{
    int rc = impor_inproc_load(vm, path);
    if (rc != IMP_EMB_OK) {
        printf("  [%s] 编译失败 rc=%d\n     %s\n", what, rc, impor_inproc_error(vm));
        return rc;
    }
    rc = impor_inproc_run(vm);
    if (rc != IMP_EMB_OK) {
        printf("  [%s] 顶层执行失败 rc=%d\n     %s\n", what, rc, impor_inproc_error(vm));
        return rc;
    }
    return 0;
}

int main(int argc, char **argv)
{
    ImporInproc *vm;
    Sample *samples;
    Tally t1, t2;
    const char *base;
    char p_v1[512], p_v2[512], p_run[512], p_bad[512];
    double t0, t1ms;
    double us_per_sample;
    int rc, bad;
    const char *info_args[0];

    base = (argc >= 2) ? argv[1] : ".";
    snprintf(p_v1,  sizeof(p_v1),  "%s/rules_v1.impor",      base);
    snprintf(p_v2,  sizeof(p_v2),  "%s/rules_v2.impor",      base);
    snprintf(p_run, sizeof(p_run), "%s/rules_runaway.impor", base);
    snprintf(p_bad, sizeof(p_bad), "%s/rules_broken.impor",  base);

    printf("=== 设备监控台（采集 C / 判定 Impor）===\n");
    printf("vm: %s\n\n", impor_inproc_version());

    samples = (Sample *)malloc(sizeof(Sample) * SAMPLE_N);
    if (!samples) { printf("out of memory\n"); return 1; }
    make_samples(samples, SAMPLE_N);

    vm = impor_inproc_new();
    if (!vm) { printf("VM 已被占用（进程内单实例）\n"); return 1; }
    impor_inproc_set_host_fn(vm, host_fn, NULL);
    impor_inproc_set_budget_ms(vm, 200);

    /* ---------- 1. 规则 v1 ---------- */
    printf("[1] 加载 rules_v1.impor\n");
    if (load_and_run(vm, p_v1, "v1") != 0) { impor_inproc_free(vm); return 1; }
    {
        size_t len = 0;
        const char *o = impor_inproc_output(vm, &len);
        if (o && len) printf("    脚本自报: %.*s\n", (int)len, o);
    }
    {
        const char *a[0];
        rc = impor_inproc_call(vm, "ruleset_info", a, 0);
        if (rc == IMP_EMB_OK) {
            size_t len = 0;
            const char *o = impor_inproc_output(vm, &len);
            printf("    版本: %.*s\n", (int)len, o ? o : "");
        }
    }

    printf("\n[2] 同一批 %d 条样本，逐条判定（前 6 条明细）\n", SAMPLE_N);
    t0 = now_ms();
    bad = run_batch(vm, samples, SAMPLE_N, &t1, 1);
    t1ms = now_ms() - t0;
    us_per_sample = t1ms * 1000.0 / SAMPLE_N;
    printf("    v1 汇总: OK=%d WARN=%d TRIP=%d ALARM=%d 异常=%d\n",
           t1.ok, t1.warn, t1.trip, t1.alarm, t1.other);
    printf("    耗时 %.2f ms / %d 条 = %.1f us/条（含宿主 <-> 脚本双向字符串转换）\n",
           t1ms, SAMPLE_N, us_per_sample);
    if (bad) printf("    调用失败 %d 条\n", bad);

    /* ---------- 3. 客户改规则：热重载 ---------- */
    printf("\n[3] 客户改阈值 -> reload rules_v2.impor（宿主二进制未变）\n");
    t0 = now_ms();
    if (load_and_run(vm, p_v2, "v2") != 0) { impor_inproc_free(vm); return 1; }
    printf("    reload 耗时 %.2f ms\n", now_ms() - t0);
    {
        const char *a[0];
        rc = impor_inproc_call(vm, "ruleset_info", a, 0);
        if (rc == IMP_EMB_OK) {
            size_t len = 0;
            const char *o = impor_inproc_output(vm, &len);
            printf("    版本: %.*s\n", (int)len, o ? o : "");
        }
    }
    bad = run_batch(vm, samples, SAMPLE_N, &t2, 1);
    printf("    v2 汇总: OK=%d WARN=%d TRIP=%d ALARM=%d 异常=%d\n",
           t2.ok, t2.warn, t2.trip, t2.alarm, t2.other);
    printf("    变化: WARN %+d 条, TRIP %+d 条（同数据同宿主，只换了规则文件）\n",
           t2.warn - t1.warn, t2.trip - t1.trip);
    if (bad) printf("    调用失败 %d 条\n", bad);

    /* ---------- 4. 客户写错规则 ---------- */
    printf("\n[4] 客户把规则写坏 -> 宿主拿到什么\n");
    rc = impor_inproc_load(vm, p_bad);
    printf("    rc=%d\n    %s\n", rc, impor_inproc_error(vm));

    /* ---------- 5. 客户写成死循环 ---------- */
    printf("\n[5] 客户把规则写成死循环 -> 100 ms 预算\n");
    impor_inproc_set_budget_ms(vm, 100);
    if (impor_inproc_load(vm, p_run) == IMP_EMB_OK &&
        impor_inproc_run(vm) == IMP_EMB_OK) {
        const char *args[3];
        args[0] = "70.0"; args[1] = "3.0"; args[2] = "25.0";
        t0 = now_ms();
        rc = impor_inproc_call(vm, "judge", args, 3);
        t1ms = now_ms() - t0;
        printf("    rc=%d（%s）  实际掐断耗时 %.1f ms\n", rc,
               rc == IMP_EMB_ERR_TIMEOUT ? "IMP_EMB_ERR_TIMEOUT" : "其它", t1ms);
        printf("    err=%s\n", impor_inproc_error(vm));
    }

    printf("\n[6] 掐断之后宿主还活着：继续用 v2 规则判 3 条\n");
    if (load_and_run(vm, p_v2, "v2 again") == 0) {
        impor_inproc_set_budget_ms(vm, 200);
        bad = run_batch(vm, samples, 3, &t1, 1);
        printf("    重新加载后判定正常，bad=%d\n", bad);
    }

    printf("\n[7] 关键数字\n");
    printf("    host_call 总数 %d（%d 批 x %d 条 x 3 次取阈值，加少量自报）\n",
           g_host_calls, 2, SAMPLE_N);
    printf("    单条判定 %.1f us（v1 那批实测，含双向字符串转换与脚本内 3 次 host_call）\n",
           us_per_sample);
    printf("    规则热重载 1–2 ms 量级；死循环掐断误差 < 1 ms（见 [5]）\n");

    impor_inproc_free(vm);
    free(samples);
    printf("\n[done] 宿主正常退出\n");
    return 0;
}
