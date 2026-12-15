/* imp_embed_inproc.h —— 进程内 Impor VM（v2 后端）
 *
 * 和 v1 的 include/impor_embed.h 的区别：
 *   v1 = 起子进程，靠管道通信，每次调用 25–65 ms；
 *   v2 = 同一个进程里直接跑字节码，调用开销是微秒级，且能反向调宿主的 C 函数。
 *
 * 硬约束（不打算用文档话术绕过去）：
 *   * **进程内只有一个 VM 实例**。imp_vm.c 的值栈、帧表、全局命名空间都是文件级
 *     静态量，第二个实例必然互相踩。第二次 impor_inproc_new 返回 NULL。
 *   * 不是线程安全的。一个实例归一个线程用；要并发就一个线程一个进程。
 *   * 脚本里的 __import__ 仍会读文件、仍能调 system()，沙箱只是"能被打断"，
 *     不是"跑不出去"。要真隔离，用 v1 的子进程后端。
 */
#ifndef IMP_EMBED_INPROC_H
#define IMP_EMBED_INPROC_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ImporInproc ImporInproc;

/* 错误码；0 成功，负数失败 */
enum {
    IMP_EMB_OK            =  0,
    IMP_EMB_ERR_BUSY      = -1,   /* 已有实例活着（VM 是进程单例） */
    IMP_EMB_ERR_IO        = -2,   /* 脚本读不到 */
    IMP_EMB_ERR_COMPILE   = -3,   /* 编译失败，看 impor_inproc_error */
    IMP_EMB_ERR_RUNTIME   = -4,   /* 运行时错误 */
    IMP_EMB_ERR_TIMEOUT   = -5,   /* 指令预算用尽 */
    IMP_EMB_ERR_ABORT     = -6,   /* 宿主主动急停 */
    IMP_EMB_ERR_NOFUNC    = -7,   /* 找不到要调的函数 */
    IMP_EMB_ERR_ARG       = -8    /* 参数不对（空指针、参数过多） */
};

/* 建/毁。new 失败（返回 NULL）只有一种原因：已经有一个实例。 */
ImporInproc *impor_inproc_new(void);
void         impor_inproc_free(ImporInproc *vm);

/* 编译磁盘上的脚本。可以反复调用来热重载（旧字节码随全局命名空间一起换掉）。 */
int impor_inproc_load(ImporInproc *vm, const char *path);
/* 直接给源码（不想落盘时用）。name 只用于错误信息。 */
int impor_inproc_load_src(ImporInproc *vm, const char *src, size_t len, const char *name);

/* 跑顶层代码。每次 run 前清空全局命名空间，所以 run 是幂等的。 */
int impor_inproc_run(ImporInproc *vm);

/* 调脚本里已经定义好的函数（顶层跑过之后才有）。
 * 参数按字符串传，返回值也是字符串（写进 out 缓冲，用 impor_inproc_output 取）。 */
int impor_inproc_call(ImporInproc *vm, const char *fn, const char **args, int nargs);

/* 指令预算：<=0 表示不限。用尽返回 IMP_EMB_ERR_TIMEOUT。
 * 换算参考：本机实测约 4,000 万条简单指令/秒，按 1 ms ≈ 40,000 条估。 */
void impor_inproc_set_budget(ImporInproc *vm, long long instructions);
void impor_inproc_set_budget_ms(ImporInproc *vm, int ms);
/* 急停：别的线程也能调，下一次指令边界生效。 */
void impor_inproc_abort(ImporInproc *vm);

/* 宿主回调：脚本里 host_call("名字", "参数") → 调到这里。
 * 返回值必须是以 0 结尾的 UTF-8；VM 立刻拷一份，返回后可以释放。返回 NULL 表示 nil。 */
typedef const char *(*ImporInprocHostFn)(const char *name, const char *args, void *ud);
void impor_inproc_set_host_fn(ImporInproc *vm, ImporInprocHostFn fn, void *ud);

/* 本次 run/call 的输出（UTF-8，已按 cap 截断）与错误信息 */
const char *impor_inproc_output(ImporInproc *vm, size_t *len);
void        impor_inproc_output_cap(ImporInproc *vm, size_t cap);
int         impor_inproc_output_truncated(ImporInproc *vm);
const char *impor_inproc_error(ImporInproc *vm);

/* 杂项 */
const char *impor_inproc_version(void);
size_t      impor_inproc_instructions(ImporInproc *vm);   /* 上一次执行消耗的指令数 */

#ifdef __cplusplus
}
#endif
#endif /* IMP_EMBED_INPROC_H */
