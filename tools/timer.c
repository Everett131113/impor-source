/* timer.c — 冷启动计时器（tcc 编译，无 PowerShell 开销）
   用法: timer.exe <run次数> <可执行文件> [参数...]
   输出: runs=N min=X.XXms mean=X.XXms
   口径: QueryPerformanceCounter 包住 CreateProcess → WaitForSingleObject → 取句柄。
         不含 PowerShell/.NET 起进程的开销，也不含 stdout 重定向。 */
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    int runs, i;
    double best = 1e18, sum = 0.0;
    LARGE_INTEGER f;
    char cmd[2048];

    if (argc < 3) {
        fprintf(stderr, "usage: timer.exe <runs> <exe> [args...]\n");
        return 2;
    }
    runs = atoi(argv[1]);
    if (runs < 1) runs = 1;
    if (runs > 200) runs = 200;

    cmd[0] = '\0';
    for (i = 2; i < argc; i++) {
        if (i > 2) strncat(cmd, " ", sizeof(cmd) - strlen(cmd) - 1);
        strncat(cmd, "\"", sizeof(cmd) - strlen(cmd) - 1);
        strncat(cmd, argv[i], sizeof(cmd) - strlen(cmd) - 1);
        strncat(cmd, "\"", sizeof(cmd) - strlen(cmd) - 1);
    }

    QueryPerformanceFrequency(&f);

    for (i = 0; i < runs; i++) {
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        LARGE_INTEGER t0, t1;
        double ms;
        char buf[2048];

        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        memset(&pi, 0, sizeof(pi));
        strcpy(buf, cmd);

        QueryPerformanceCounter(&t0);
        if (!CreateProcessA(NULL, buf, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                            NULL, NULL, &si, &pi)) {
            fprintf(stderr, "spawn failed: %lu\n", (unsigned long)GetLastError());
            return 1;
        }
        WaitForSingleObject(pi.hProcess, INFINITE);
        QueryPerformanceCounter(&t1);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);

        ms = (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart;
        sum += ms;
        if (ms < best) best = ms;
    }

    printf("runs=%d min=%.2fms mean=%.2fms\n", runs, best, sum / (double)runs);
    return 0;
}
