/* imp_vm.h —— ImporC 核心 · 字节码虚拟机
 *
 * 设计要点（都是为了快）：
 *   * 值栈 + 局部变量区合成一块：形参就是栈上的前 argc 个格，调用不需要拷贝；
 *     返回时把栈指针一收，返回值压回去就完了 —— 一次调用零 malloc。
 *   * 派发用 computed goto（tcc/gcc/clang 都支持）；没有这个扩展时退回 switch 跳表，
 *     指令体只写一遍，两条路共用。
 *   * 整数加减乘除在 VM 里有一层内联快路径，不满足才进 imp_v_* 的慢路径。
 */
#ifndef IMP_VM_H
#define IMP_VM_H

#include <stddef.h>

#include "imp_code.h"
#include "imp_value.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    size_t instructions;   /* 累计执行的指令数 */
    size_t calls;          /* 函数调用次数 */
    size_t builtin_calls;
    size_t max_depth;      /* 达到过的最大调用深度 */
} ImpVmStats;

void imp_vm_init(void);
void imp_vm_shutdown(void);

/* 跑一个函数对象（顶层用 imp_compile 出来的 main 函数） */
ImpV imp_vm_run(ImpFunc *fn);

/* 从 C 里调一个可调用值（内置函数或字节码函数） */
ImpV imp_vm_call_value(ImpV fnv, ImpV *args, int argc);

/* 全局命名空间（一个 dict 对象，GC 有根） */
ImpV imp_vm_globals(void);
ImpV imp_vm_get_global(const char *name, size_t len);
int  imp_vm_set_global(const char *name, size_t len, ImpV v);

/* 内置函数表查询：名字命中返回函数值，否则 nil */
ImpV imp_builtin_lookup(const char *name, size_t len);

void imp_vm_stats(ImpVmStats *out);

/* 出错信息（VM 内部错误，比如栈溢出） */
const char *imp_vm_last_error(void);
void imp_vm_clear_error(void);
int  imp_vm_error_reported(void);   /* 这条错是否已经打印过（CLI/宿主收尾据此不重复刷） */

/* ---------------- 5.18 嵌入钩子 ----------------
 * 全部默认关闭；不注册时行为与原 CLI 逐字节一致。
 * 目的：让同一个 VM 能被宿主嵌进去 —— 输出不写 stdout、错误不 printf、
 * 死循环能被打断、脚本能反向调宿主的 C 函数。
 */
typedef int  (*ImpOutHook)(const char *data, size_t len, void *ud);
typedef void (*ImpErrHook)(const char *msg, void *ud);
/* 返回值指向宿主自己的字符串，VM 会立刻拷一份，调用方不必管生命周期 */
typedef const char *(*ImpHostCallHook)(void *ud, const char *name, const char *args_utf8);

void imp_vm_set_out_hook(ImpOutHook fn, void *ud);
void imp_vm_set_err_hook(ImpErrHook fn, void *ud);
void imp_vm_set_host_hook(ImpHostCallHook fn, void *ud);

/* 预算：还剩多少条指令；<=0 表示不限。用尽后 VM 在指令边界退出。 */
void imp_vm_set_budget(long long instructions);
/* 5.19：E1022/E1024/E1023 的预算开关（CLI --max-mem/--max-alloc/--max-out） */
void imp_vm_set_mem_limit(long long bytes);
void imp_vm_set_alloc_limit(long long bytes);
/* 主脚本路径：import 会先在这个目录里找模块（自举后端一直是这个口径） */
void imp_vm_set_script_path(const char *path);
void imp_vm_set_out_limit(long long bytes);
long long imp_vm_out_used(void);
long long imp_vm_budget_left(void);
/* 墙钟截止点（绝对微秒，imp_now_us 口径）。指令预算挡不住"每条指令都很贵"的
 * 脚本（大量分配 + GC），所以两个一起用：哪个先到算哪个。0 = 不限。 */
void imp_vm_set_deadline_us(long long abs_us);
/* 宿主线程随时可置的急停开关；下一次指令边界生效。 */
void imp_vm_request_break(int reason);

/* 脚本自己 exit(n) 结束（不是进程退出）：结束后 imp_vm_exited() 为真，
 * imp_vm_exit_code() 给退出码。是否把它当本进程退出码由宿主决定，CLI 会。
 * 每次 imp_vm_run 开头会重置，同一个 VM 里连跑多段脚本互不影响。 */
int imp_vm_exited(void);
int imp_vm_exit_code(void);int  imp_vm_break_reason(void);     /* 0=没被打断 1=预算用尽 2=宿主急停 */
void imp_vm_clear_break(void);

/* 清空全局命名空间（热重载/多次调用之间复用同一个 VM 时用） */
void imp_vm_reset_globals(void);

/* 脚本参数：CLI 在 run 之前把「脚本之后的 argv」交进来；args() 原样返回。 */
void imp_vm_set_args(int argc, char **argv);

/* 把任意值转成字符串（复用 VM 内部那套 repr，不再写第二份） */
ImpV imp_vm_value_to_str(ImpV v);

#ifdef __cplusplus
}
#endif
#endif /* IMP_VM_H */