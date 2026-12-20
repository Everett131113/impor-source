/* imp_thread.h —— VM 侧并发原语（2026-12-19）
 *
 * 20 个内建：thread_* 4 个 / mutex_* 4 个 / cond_* 5 个 / atomic_* 7 个。
 * 语义与自举侧 impor\c_runtime.c 完全一致：
 *   - 句柄是「槽位号 + 1」的整数，0 / 越界 → 返回 0 表示失败
 *   - 线程跑的是无参闭包，join 拿到闭包的返回值
 *   - cond 在 tcc 下没有 InitializeConditionVariable，用世代号轮询实现
 *   - atomic 用全局锁保护朴素读改写，不用 Interlocked
 */
#ifndef IMP_THREAD_H
#define IMP_THREAD_H

#include "imp_value.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 首次调用任何原语时自动初始化；外壳在 main 里调一次也可以 */
void imp_thread_init(void);

/* thread */
ImpV imp_thread_spawn(ImpV fn);
ImpV imp_thread_join(ImpV h);
ImpV imp_thread_alive(ImpV h);
ImpV imp_thread_id(void);

/* mutex */
ImpV imp_mutex_new(void);
ImpV imp_mutex_lock(ImpV h);
ImpV imp_mutex_unlock(ImpV h);
ImpV imp_mutex_trylock(ImpV h);

/* cond */
ImpV imp_cond_new(void);
ImpV imp_cond_wait(ImpV ch, ImpV mh);
ImpV imp_cond_wait_ms(ImpV ch, ImpV mh, ImpV ms);
ImpV imp_cond_notify(ImpV ch);
ImpV imp_cond_notify_all(ImpV ch);

/* atomic */
ImpV imp_atomic_new(ImpV v);
ImpV imp_atomic_load(ImpV a);
ImpV imp_atomic_store(ImpV a, ImpV v);
ImpV imp_atomic_add(ImpV a, ImpV n);
ImpV imp_atomic_sub(ImpV a, ImpV n);
ImpV imp_atomic_exchange(ImpV a, ImpV v);
ImpV imp_atomic_cas(ImpV a, ImpV expect, ImpV nv);

#ifdef __cplusplus
}
#endif
#endif /* IMP_THREAD_H */
