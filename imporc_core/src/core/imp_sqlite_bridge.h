/* imp_sqlite_bridge.h —— 原生 VM 的 sqlite3 专用窄桥
 *
 * 为什么是「窄」的：通用 FFI 要给每个 ABI 写绑定描述（结构体、回调、可变参数），
 * 那是几个月的事。而 std/db 只用到 14 个 sqlite3_* 函数、参数不是整数就是字符串，
 * 于是这里只认白名单里的名字，参数全按整数寄存器传（x64 Windows 只有一种调用约定）。
 * 不认识的函数名一律报错，不做"尽力而为"的尝试。
 *
 * 明确不覆盖：结构体参数、回调（sqlite3_exec 的回调位只接受 0）、可变参数、
 * double 实参（db.impor 不用）。要扩展就改白名单，不许绕过。
 */
#ifndef IMP_SQLITE_BRIDGE_H
#define IMP_SQLITE_BRIDGE_H

#include <stdint.h>

/* 参数种类：0 = 整数/地址（可能是 slot 索引），1 = C 字符串，2 = double */
typedef struct {
    int kind;
    int64_t i;
    double d;
    const char *s;
} ImpBrArg;

/* 返回种类：0 = int，1 = int64，2 = cstr，3 = double */
#define IMP_BR_INT    0
#define IMP_BR_I64    1
#define IMP_BR_CSTR   2
#define IMP_BR_DOUBLE 3

/* 返回值：1 = 成功；0 = 失败（err 里是给人看的原因） */
int imp_bridge_call(const char *fn, ImpBrArg *args, int argc, int ret_kind,
                    int64_t *ri, double *rd, const char **rs,
                    char *err, int errlen);

/* 登记一块缓冲区，返回 1..128 的槽号；0 = 没有空槽或内存不足。
 * 与自举侧 ffi_alloc 同口径：每进程最多 128 块，不释放（Db 实例全程只用 1 块）。 */
long long imp_bridge_alloc(long long bytes);

/* 读槽里的前 8 字节（当作 int64）；1 = 成功 */
int imp_bridge_read_i64(long long slot, long long *out);

/* 库是否已加载（只用于诊断输出） */
int imp_bridge_ready(void);

#endif /* IMP_SQLITE_BRIDGE_H */
