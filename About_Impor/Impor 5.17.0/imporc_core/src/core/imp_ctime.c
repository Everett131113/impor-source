/* imp_ctime.c —— 高精度计时与系统时钟
 *
 * 基准测试没有可信的计时就什么都做不了：std/datetime 只做日历换算，
 * 之前测性能只能拿整个进程的墙钟时间凑合。这里用 QueryPerformanceCounter
 * 拿整数微秒，tcc 没有 windows.h 就手工声明导入符号（kernel32 默认已链接）。
 */
#include "imp_obj.h"
#include <time.h>

#ifdef _WIN32
__declspec(dllimport) int __stdcall QueryPerformanceCounter(long long *lpPerformanceCount);
__declspec(dllimport) int __stdcall QueryPerformanceFrequency(long long *lpFrequency);
#endif

static long long g_freq = 0;

static void ensure_freq(void)
{
    if (g_freq > 0) return;
#ifdef _WIN32
    if (QueryPerformanceFrequency(&g_freq) && g_freq > 0) return;
#endif
    g_freq = 1000;   /* 退路：clock() 的 CLOCKS_PER_SEC */
}

/* 自进程启动（或系统启动）以来的微秒数 */
long long imp_now_us(void)
{
    long long c = 0;
    ensure_freq();
#ifdef _WIN32
    if (g_freq != 1000) {
        if (!QueryPerformanceCounter(&c)) return 0;
        /* 5.19：c * 1e6 在开机十几小时后就会溢出 i64，表现为负时间——
           墙钟预算（--max-ms）会因此永远不触发。先除后乘，余数单独折算。 */
        return (c / g_freq) * 1000000LL + (c % g_freq) * 1000000LL / g_freq;
    }
#endif
    c = (long long)clock();
    return c * 1000000LL / (long long)CLOCKS_PER_SEC;
}

long long imp_now_ms(void) { return imp_now_us() / 1000LL; }

/* 单调秒数（double），做吞吐统计方便 */
double imp_now_seconds(void)
{
    ensure_freq();
    return (double)imp_now_us() / 1000000.0;
}

/* 挂钟秒数（Unix epoch），给日志打时间戳用 */
double imp_wall_seconds(void)
{
    return (double)time(NULL);
}

/* 后台忙等：脚本层测「纯计算」与「带 IO」的差异时会用到 */
void imp_sleep_ms(int ms)
{
    long long t0;
    if (ms <= 0) return;
    t0 = imp_now_us();
    while (imp_now_us() - t0 < (long long)ms * 1000LL) {
        /* 自旋：不依赖 Sleep，跨平台行为一致 */
    }
}

const char *imp_ctime_version(void) { return "ctime 1.0"; }