/* timer.c — 冷启动计时器（tcc 编译，无 PowerShell 开销）
   两用法：
     timer.exe <runs> <exe> [args...]
       输出 runs=N min=X.XXms mean=X.XXms
     timer.exe pair <runs> <exeA> [argsA...] -- <exeB> [argsB...]
       交替跑 A、B（A B A B ...），输出 A=..ms B=..ms —— 两边共享同一段机器状态，
       用于抵消「先测的那个正好赶上 Defender 扫盘 / CPU 降频」这类漂移。
       差值法（跑一次 vs 跑两次）就靠这个拿干净的数字。

   口径: QueryPerformanceCounter 包住 CreateProcess → WaitForSingleObject。
         不含 PowerShell/.NET 起进程的开销，也不含 stdout 重定向。 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static double run_once(const char *cmd, LARGE_INTEGER f) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    LARGE_INTEGER t0, t1;
    char buf[2048];

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));
    strncpy(buf, cmd, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    QueryPerformanceCounter(&t0);
    if (!CreateProcessA(NULL, buf, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                        NULL, NULL, &si, &pi)) {
        fprintf(stderr, "spawn failed: %lu (%s)\n", (unsigned long)GetLastError(), cmd);
        return -1.0;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    QueryPerformanceCounter(&t1);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
}

static void build_cmd(int argc, char **argv, int from, int to, char *cmd, size_t cap) {
    int i;
    cmd[0] = '\0';
    for (i = from; i < to; i++) {
        if (i > from) strncat(cmd, " ", cap - strlen(cmd) - 1);
        strncat(cmd, "\"", cap - strlen(cmd) - 1);
        strncat(cmd, argv[i], cap - strlen(cmd) - 1);
        strncat(cmd, "\"", cap - strlen(cmd) - 1);
    }
}

int main(int argc, char **argv) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);

    if (argc >= 5 && strcmp(argv[1], "pair") == 0) {
        int runs = atoi(argv[2]);
        int split = -1, i;
        double bestA = 1e18, bestB = 1e18, sumA = 0.0, sumB = 0.0;
        char cmdA[2048], cmdB[2048];
        if (runs < 1) runs = 1;
        if (runs > 200) runs = 200;
        for (i = 3; i < argc; i++) {
            if (strcmp(argv[i], "--") == 0) { split = i; break; }
        }
        if (split < 4 || split >= argc - 1) {
            fprintf(stderr, "usage: timer.exe pair <runs> <exeA> [argsA...] -- <exeB> [argsB...]\n");
            return 2;
        }
        build_cmd(argc, argv, 3, split, cmdA, sizeof(cmdA));
        build_cmd(argc, argv, split + 1, argc, cmdB, sizeof(cmdB));

        for (i = 0; i < runs; i++) {
            double a = run_once(cmdA, f);
            double b = run_once(cmdB, f);
            if (a < 0 || b < 0) return 1;
            sumA += a; sumB += b;
            if (a < bestA) bestA = a;
            if (b < bestB) bestB = b;
        }
        printf("pair runs=%d A=%.2fms B=%.2fms meanA=%.2fms meanB=%.2fms\n",
               runs, bestA, bestB, sumA / runs, sumB / runs);
        return 0;
    }

    if (argc < 3) {
        fprintf(stderr, "usage: timer.exe <runs> <exe> [args...]\n       timer.exe pair <runs> <exeA> [argsA...] -- <exeB> [argsB...]\n");
        return 2;
    }
    {
        int runs = atoi(argv[1]);
        int i;
        double best = 1e18, sum = 0.0;
        char cmd[2048];
        if (runs < 1) runs = 1;
        if (runs > 200) runs = 200;
        build_cmd(argc, argv, 2, argc, cmd, sizeof(cmd));
        for (i = 0; i < runs; i++) {
            double ms = run_once(cmd, f);
            if (ms < 0) return 1;
            sum += ms;
            if (ms < best) best = ms;
        }
        printf("runs=%d min=%.2fms mean=%.2fms\n", runs, best, sum / (double)runs);
        return 0;
    }
}
