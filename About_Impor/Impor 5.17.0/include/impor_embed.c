/*
 * impor_embed.c —— impor_embed.h 的 Windows 实现（v1.0，子进程 + 管道）
 *
 * 为什么是子进程而不是进程内 VM：
 *   1) 宿主不用匹配 CRT / 位宽 / 运行库版本——这是存量桌面软件最怕的事；
 *   2) 沙箱天然成立：超时就 TerminateProcess，脚本崩了也炸不到宿主；
 *   3) 热重载天然成立：每次 run 都是新进程。
 *   代价写在文档里：单次约 25–40 ms（构建缓存命中时）。
 *
 * 已知边界（不藏）：
 *   - 只捕获 stdout/stderr，不解析结构化结果。要结构化，脚本自己 print JSON。
 *   - 不做"脚本反向调用宿主函数"。v1.0 没有这条；需要时走文件或命名管道，
 *     或者等 v2 的进程内 VM。别对着这份头文件想象不存在的功能。
 *   - 输出按字节透传，不做代码页转换。Impor 写的是 UTF-8，宿主按 UTF-8 解释。
 */

#include "impor_embed.h"

#include <windows.h>
#include <wchar.h>
#include <stdlib.h>
#include <string.h>

#ifndef CREATE_NO_WINDOW
#define CREATE_NO_WINDOW 0x08000000
#endif

struct impor_vm {
    wchar_t *exe;
    wchar_t *script;
    wchar_t *workdir;
    int      budget_ms;
    size_t   output_cap;
};

const char *impor_embed_version(void)
{
    return "impor-embed 1.0";
}

static wchar_t *wdup(const wchar_t *s)
{
    size_t n;
    wchar_t *p;
    if (s == NULL) return NULL;
    n = wcslen(s) + 1;
    p = (wchar_t *)malloc(n * sizeof(wchar_t));
    if (p == NULL) return NULL;
    memcpy(p, s, n * sizeof(wchar_t));
    return p;
}

impor_vm *impor_vm_new(const wchar_t *impor_exe,
                       const wchar_t *script_path,
                       const wchar_t *work_dir)
{
    impor_vm *vm;
    if (impor_exe == NULL || script_path == NULL) return NULL;
    vm = (impor_vm *)calloc(1, sizeof(impor_vm));
    if (vm == NULL) return NULL;
    vm->exe = wdup(impor_exe);
    vm->script = wdup(script_path);
    vm->workdir = wdup(work_dir);
    vm->budget_ms = 0;
    vm->output_cap = 1024 * 1024;
    if (vm->exe == NULL || vm->script == NULL) {
        impor_vm_free(vm);
        return NULL;
    }
    return vm;
}

int impor_vm_set_budget_ms(impor_vm *vm, int ms)
{
    if (vm == NULL) return IMPOR_ERR_ARG;
    vm->budget_ms = ms < 0 ? 0 : ms;
    return IMPOR_OK;
}

int impor_vm_set_output_cap(impor_vm *vm, size_t bytes)
{
    if (vm == NULL) return IMPOR_ERR_ARG;
    vm->output_cap = bytes < 4096 ? 4096 : bytes;
    return IMPOR_OK;
}

int impor_vm_reload(impor_vm *vm)
{
    DWORD attr;
    if (vm == NULL || vm->script == NULL) return IMPOR_ERR_ARG;
    attr = GetFileAttributesW(vm->script);
    if (attr == INVALID_FILE_ATTRIBUTES) return IMPOR_ERR_ARG;
    return IMPOR_OK;
}

/* 拼命令行：exe run "script" -- "a1" "a2" ...
 * 不引 CRT 的格式化函数（tcc 下 swprintf 行为不一致），纯手动拼。 */
static wchar_t *build_cmdline(const impor_vm *vm,
                             const wchar_t *const *argv, int argc)
{
    size_t need, i;
    wchar_t *cmd, *p;

    need = wcslen(vm->exe) + wcslen(vm->script) + 64;
    for (i = 0; i < (size_t)argc; i++) {
        if (argv[i] != NULL) need += wcslen(argv[i]) + 4;
    }
    cmd = (wchar_t *)malloc(need * sizeof(wchar_t));
    if (cmd == NULL) return NULL;

    p = cmd;
    *p++ = L'"';
    wcscpy(p, vm->exe);
    p += wcslen(vm->exe);
    *p++ = L'"';
    *p++ = L' ';

    wcscpy(p, L"run ");
    p += 4;
    *p++ = L'"';
    wcscpy(p, vm->script);
    p += wcslen(vm->script);
    *p++ = L'"';
    /* --quiet 必须放在脚本之后：CLI 的 run 分支把 gargs[1] 当脚本路径，
     * 写成 `run --quiet "x.impor"` 会让它去找一个叫 --quiet 的文件。 */
    wcscpy(p, L" --quiet");
    p += 8;

    if (argc > 0) {
        wcscpy(p, L" --");
        p += 3;
        for (i = 0; i < (size_t)argc; i++) {
            if (argv[i] == NULL) continue;
            *p++ = L' ';
            *p++ = L'"';
            wcscpy(p, argv[i]);
            p += wcslen(argv[i]);
            *p++ = L'"';
        }
    }
    *p = L'\0';
    return cmd;
}

static void close_if(HANDLE h)
{
    if (h != NULL && h != INVALID_HANDLE_VALUE) CloseHandle(h);
}

int impor_vm_run(impor_vm *vm, const wchar_t *const *argv, int argc,
                 impor_result *out)
{
    SECURITY_ATTRIBUTES sa;
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    HANDLE rd = NULL, wr = NULL;
    wchar_t *cmd = NULL;
    char *buf = NULL;
    char drain[256];
    size_t used = 0;
    DWORD start, elapsed;
    int rc = IMPOR_OK;
    int child_alive = 1;

    if (vm == NULL || out == NULL) return IMPOR_ERR_ARG;
    if (vm->script == NULL) return IMPOR_ERR_ARG;
    if (argc < 0) return IMPOR_ERR_ARG;
    if (argc > 0 && argv == NULL) return IMPOR_ERR_ARG;

    memset(out, 0, sizeof(*out));
    out->exit_code = -1;

    cmd = build_cmdline(vm, argv, argc);
    if (cmd == NULL) return IMPOR_ERR_NOMEM;

    sa.nLength = sizeof(sa);
    sa.lpSecurityDescriptor = NULL;
    sa.bInheritHandle = TRUE;
    if (!CreatePipe(&rd, &wr, &sa, 0)) {
        free(cmd);
        return IMPOR_ERR_PIPE;
    }
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = INVALID_HANDLE_VALUE;

    memset(&pi, 0, sizeof(pi));
    if (!CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                        NULL, vm->workdir, &si, &pi)) {
        close_if(rd);
        close_if(wr);
        free(cmd);
        return IMPOR_ERR_LAUNCH;
    }
    close_if(wr);
    wr = NULL;
    free(cmd);

    buf = (char *)malloc(vm->output_cap + 1);
    if (buf == NULL) {
        TerminateProcess(pi.hProcess, 1);
        close_if(rd);
        close_if(pi.hThread);
        close_if(pi.hProcess);
        return IMPOR_ERR_NOMEM;
    }

    start = GetTickCount();
    for (;;) {
        DWORD avail = 0;
        DWORD got = 0;
        BOOL alive_now;

        if (PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL) && avail > 0) {
            DWORD want = avail;
            if (used + want > vm->output_cap) {
                want = (DWORD)(vm->output_cap - used);
                out->truncated = 1;
            }
            if (want > 0) {
                if (ReadFile(rd, buf + used, want, &got, NULL)) used += got;
            } else {
                /* 已到上限：继续排空，别让子进程卡在写管道上 */
                ReadFile(rd, drain, sizeof(drain), &got, NULL);
            }
            continue;
        }

        alive_now = (WaitForSingleObject(pi.hProcess, 0) != WAIT_OBJECT_0);
        if (!alive_now) {
            child_alive = 0;
            break;
        }
        elapsed = GetTickCount() - start;
        if (vm->budget_ms > 0 && (long)elapsed > (long)vm->budget_ms) {
            TerminateProcess(pi.hProcess, 1);
            out->timed_out = 1;
            rc = IMPOR_ERR_TIMEOUT;
            child_alive = 0;
            break;
        }
        Sleep(3);
    }

    /* 子进程已退出时，管道里可能还有尾巴，收干净 */
    if (!child_alive) {
        DWORD got = 0;
        for (;;) {
            DWORD avail = 0;
            if (!PeekNamedPipe(rd, NULL, 0, NULL, &avail, NULL) || avail == 0) break;
            if (used >= vm->output_cap) {
                if (!ReadFile(rd, drain, sizeof(drain), &got, NULL)) break;
                continue;
            }
            {
                DWORD want = avail;
                if (used + want > vm->output_cap) {
                    want = (DWORD)(vm->output_cap - used);
                    out->truncated = 1;
                }
                if (!ReadFile(rd, buf + used, want, &got, NULL)) break;
                used += got;
            }
        }
    }

    WaitForSingleObject(pi.hProcess, 5000);

    if (!out->timed_out) {
        DWORD code = 0;
        if (GetExitCodeProcess(pi.hProcess, &code)) {
            out->exit_code = (int)code;
            if (code != 0) rc = (int)code;
        }
    }

    buf[used] = '\0';
    out->stdout_text = buf;
    out->stderr_text = NULL;
    out->elapsed_ms = (long)(GetTickCount() - start);

    close_if(rd);
    close_if(pi.hThread);
    close_if(pi.hProcess);
    return rc;
}

void impor_result_free(impor_result *r)
{
    if (r == NULL) return;
    if (r->stdout_text != NULL) {
        free(r->stdout_text);
        r->stdout_text = NULL;
    }
    if (r->stderr_text != NULL) {
        free(r->stderr_text);
        r->stderr_text = NULL;
    }
}

void impor_vm_free(impor_vm *vm)
{
    if (vm == NULL) return;
    if (vm->exe != NULL) free(vm->exe);
    if (vm->script != NULL) free(vm->script);
    if (vm->workdir != NULL) free(vm->workdir);
    free(vm);
}
