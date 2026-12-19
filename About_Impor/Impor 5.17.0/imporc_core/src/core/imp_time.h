/* imp_time.h —— 高精度计时（Windows 用 QPC，其它平台用 clock_gettime）
 *
 * 别用 clock()：Windows 上它的精度只有 1 ms，测微秒级停顿等于白测。
 */
#ifndef IMP_TIME_H
#define IMP_TIME_H

#if defined(_WIN32)
#include <windows.h>

static double imp_time_ms(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}
#else
#include <time.h>

static double imp_time_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1.0e6;
}
#endif

static double imp_time_us(void) { return imp_time_ms() * 1000.0; }

#endif /* IMP_TIME_H */