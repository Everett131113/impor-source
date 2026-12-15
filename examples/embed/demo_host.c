/*
 * demo_host.c —— 最小宿主：证明「C 程序能把 Impor 当插件层用」
 *
 * 编译（二选一）：
 *   tcc -I include -o demo_host.exe examples\embed\demo_host.c include\impor_embed.c
 *   gcc -I include -O2 -o demo_host.exe examples\embed\demo_host.c include\impor_embed.c
 *
 * 运行：
 *   demo_host.exe <impor_native.exe 路径> <脚本路径> [传给脚本的参数...]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include "impor_embed.h"

/* 随包 tcc 0.9.27 的 windows.h 里没有 MultiByteToWideChar 声明（实测：
 * 直接调用报 implicit declaration + CP_ACP undeclared）。这里补一条原型，
 * 调用约定必须与 WINAPI 一致（32 位下是 __stdcall），否则栈会错。 */
#if defined(__TINYC__)
#ifndef CP_ACP
#define CP_ACP 0
#endif
int __stdcall MultiByteToWideChar(unsigned int CodePage, unsigned long dwFlags,
                                  const char *lpMultiByteStr, int cbMultiByte,
                                  wchar_t *lpWideCharStr, int cchWideChar);
#endif

static wchar_t *ansi2wide(const char *s)
{
    int n;
    wchar_t *w;
    if (s == NULL) return NULL;
    n = MultiByteToWideChar(CP_ACP, 0, s, -1, NULL, 0);
    if (n <= 0) return NULL;
    w = (wchar_t *)malloc((size_t)n * sizeof(wchar_t));
    if (w == NULL) return NULL;
    MultiByteToWideChar(CP_ACP, 0, s, -1, w, n);
    return w;
}

int main(int argc, char **argv)
{
    impor_vm *vm;
    impor_result r;
    const wchar_t *pargv[32];
    wchar_t *wexe, *wscript;
    int i, nargs, rc;

    if (argc < 3) {
        printf("usage: demo_host.exe <impor_native.exe> <script.impor> [args...]\n");
        return 2;
    }

    wexe = ansi2wide(argv[1]);
    wscript = ansi2wide(argv[2]);
    if (wexe == NULL || wscript == NULL) {
        printf("path conversion failed\n");
        return 2;
    }

    vm = impor_vm_new(wexe, wscript, NULL);
    if (vm == NULL) {
        printf("impor_vm_new failed\n");
        return 2;
    }

    /* 2 秒预算：既是防挂死，也是"沙箱"唯一可量化的那一面 */
    impor_vm_set_budget_ms(vm, 2000);
    impor_vm_set_output_cap(vm, 256 * 1024);

    nargs = 0;
    for (i = 3; i < argc && nargs < 32; i++) {
        pargv[nargs++] = ansi2wide(argv[i]);
    }

    printf("impor-embed %s\n", impor_embed_version());
    rc = impor_vm_run(vm, pargv, nargs, &r);

    printf("rc=%d exit=%d timed_out=%d truncated=%d elapsed=%ldms\n",
           rc, r.exit_code, r.timed_out, r.truncated, r.elapsed_ms);
    if (r.stdout_text != NULL && r.stdout_text[0] != '\0') {
        printf("---- script output ----\n%s\n", r.stdout_text);
    }

    impor_result_free(&r);

    /* 热重载演示：改完脚本不用重启宿主，再 run 一次就是新逻辑 */
    if (impor_vm_reload(vm) == IMPOR_OK) {
        printf("[reload] ok, running again...\n");
        rc = impor_vm_run(vm, pargv, nargs, &r);
        printf("[reload] rc=%d elapsed=%ldms\n", rc, r.elapsed_ms);
        impor_result_free(&r);
    }

    for (i = 0; i < nargs; i++) free((void *)pargv[i]);
    impor_vm_free(vm);
    free(wexe);
    free(wscript);
    return rc == IMPOR_OK ? 0 : 1;
}
