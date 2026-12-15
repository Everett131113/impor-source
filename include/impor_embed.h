/*
 * impor_embed.h —— 把 Impor 当"脚本插件层"嵌进 C / C++ / C# 宿主（v1.0）
 *
 * 适用场景
 *   存量桌面软件要加脚本扩展（规则配置、批处理、报表模板），
 *   而目标机上装不了 Python、也不想拖进一个 40 MB 的 JS 引擎。
 *
 * 设计取向：先能交付，再谈最快
 *   v1.0 用「子进程 + 管道」实现。优点一条就够：宿主用什么编译器都行，
 *   不需要匹配 CRT、不需要管 32/64 位、不存在 DLL 地狱。
 *   代价是每次调用约 25–40 ms（缓存命中时），不是微秒级。
 *
 *   **v2 进程内后端已经可用**，不再是"以后再说"：
 *     imporc_core/src/embed/imp_embed_inproc.h
 *   同一台机器实测 1000 次调用 3.4–5.0 ms（约 3.5 µs/次），并且脚本能通过
 *   host_call("名字", "参数") 反向调宿主的 C 函数 —— 这是子进程模型做不到的。
 *   代价：单进程只能有一个 VM 实例、非线程安全、脚本崩会带走宿主。
 *   选型对照见 docs/嵌入指南.md 第二篇。
 *
 * 编译
 *   把 impor_embed.c 直接加进宿主的工程一起编，不要做成预编译 DLL：
 *      cl /c impor_embed.c
 *      gcc -c impor_embed.c
 *      tcc -c impor_embed.c
 *   依赖：Windows 自带 kernel32，无第三方库。
 *
 * 用法（最小例子）
 *      impor_vm *vm = impor_vm_new(L"C:\\Impor\\impor_native.exe",
 *                                  L"plugin.impor", NULL);
 *      impor_vm_set_budget_ms(vm, 2000);
 *      impor_result r;
 *      const wchar_t *argv[] = { L"--mode", L"fast" };
 *      if (impor_vm_run(vm, argv, 2, &r) == IMPOR_OK) {
 *          printf("%s", r.stdout_text);
 *      } else if (r.timed_out) {
 *          printf("脚本超预算，已被终止\n");
 *      }
 *      impor_result_free(&r);
 *      impor_vm_free(vm);
 *
 * 字符集
 *   接口一律用 wchar_t（UTF-16）。原因很实际：Windows 上带中文的路径
 *   走 ANSI API 会失败（LoadLibraryA 返回 126 那个坑），脚本路径里带中文
 *   是常态，不是边界情况。
 */

#ifndef IMPOR_EMBED_H
#define IMPOR_EMBED_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 返回码。0 成功，负数是宿主侧错误，正数是脚本退出码透传。 */
#define IMPOR_OK              0
#define IMPOR_ERR_ARG        -1   /* 参数为空或非法 */
#define IMPOR_ERR_LAUNCH     -2   /* 起不了子进程（exe 路径错 / 权限） */
#define IMPOR_ERR_PIPE       -3   /* 管道创建失败 */
#define IMPOR_ERR_NOMEM      -4   /* 内存不足 */
#define IMPOR_ERR_TIMEOUT    -5   /* 超预算，进程已终止 */
#define IMPOR_ERR_OUTPUT_CAP -6   /* 输出超过上限，已截断（结果仍可用） */

typedef struct impor_vm impor_vm;

typedef struct {
    int    exit_code;      /* 脚本退出码；超时或被终止时为 -1 */
    int    timed_out;      /* 1 = 执行预算耗尽 */
    int    truncated;      /* 1 = 输出被截断 */
    long   elapsed_ms;     /* 墙钟耗时 */
    char  *stdout_text;    /* UTF-8，可能为 NULL */
    char  *stderr_text;    /* UTF-8，可能为 NULL */
} impor_result;

/*
 * 创建上下文。不启动任何进程，只记住路径。
 *   impor_exe   : impor_native.exe 的完整路径（必需）
 *   script_path : 要运行的 .impor 脚本（必需）
 *   work_dir    : 子进程工作目录；NULL 表示脚本所在目录
 * 返回 NULL 表示参数非法或内存不足。
 */
impor_vm *impor_vm_new(const wchar_t *impor_exe,
                       const wchar_t *script_path,
                       const wchar_t *work_dir);

/*
 * 单次执行的墙钟预算（毫秒）。0 表示不限（不建议，等于没有沙箱）。
 * 超时后子进程被 TerminateProcess，宿主不会挂住。
 */
int impor_vm_set_budget_ms(impor_vm *vm, int ms);

/*
 * 输出上限（字节），默认 1 MB。超限截断并置 result.truncated。
 * 这是防「脚本 print 死循环把宿主内存吃光」的唯一一道闸。
 */
int impor_vm_set_output_cap(impor_vm *vm, size_t bytes);

/*
 * 运行一次。argv 是传给脚本的参数（对应 impor 的 `-- 参数`），可为 NULL。
 * out 必须由调用方提供；成功后需用 impor_result_free 释放内部字符串。
 *
 * 线程安全：同一个 vm 不要并发调用；不同 vm 之间互不影响。
 */
int impor_vm_run(impor_vm *vm, const wchar_t *const *argv, int argc,
                 impor_result *out);

/*
 * 热重载。v1.0 的语义很朴素：因为每次 run 都是新进程，改了脚本文件
 * 下一次 run 自动就是新逻辑——这个函数只是清掉内部的"已就绪"标记，
 * 并校验脚本是否仍然存在。保留它，是为了 v2 换成常驻进程时接口不用改。
 */
int impor_vm_reload(impor_vm *vm);

/* 释放 result 内部的字符串（幂等，可重复调用）。 */
void impor_result_free(impor_result *r);

/* 释放上下文。 */
void impor_vm_free(impor_vm *vm);

/* 版本串，形如 "impor-embed 1.0"。用于宿主日志里留痕。 */
const char *impor_embed_version(void);

#ifdef __cplusplus
}
#endif

#endif /* IMPOR_EMBED_H */
