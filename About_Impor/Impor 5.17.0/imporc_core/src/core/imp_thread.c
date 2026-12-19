/* imp_thread.c —— VM 侧并发原语实现（2026-12-19）
 *
 * 设计要点（每条都有实跑依据，见 docs\VM线程化-第一阶段-20261219.md）：
 *
 * 1. g_vm_exec 是「VM 执行锁」，一次只放一个线程进 VM。
 *    原因不是性能，是 GC 正确性：GC 扫根依赖 g_heap.range_lo/hi 这一对
 *    全局量（imp_gc_set_range），两个线程同时执行会让区间互相覆盖，
 *    扫错栈就会误收活对象 —— 这是「运行时不报错、偶发崩」的典型来源。
 *    串行化保证语义正确；真正的并发 GC 是独立课题。
 *
 * 2. 每个工作线程有自己的 ImpVm（imp_vm_thread_state_new），
 *    与主线程的 g_main_vm 隔离。g_globals / g_bi 是共享的（语言语义）。
 *
 * 3. tcc 0.9.27 win64 不支持 __declspec(thread) 和 __thread
 *    （前者退化成普通全局，后者编译报错），所以 TLS 全走 TlsAlloc。
 *
 * 4. cond 没有 InitializeConditionVariable，用世代号 gen 轮询：
 *    wait = 放锁 → while (gen 不变) Sleep(1) → 重新加锁。
 *    notify = gen++。这样不会丢唤醒。
 */
#include "imp_thread.h"
#include "imp_vm.h"
#include "imp_gc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#endif

#define RT_MAX_THREADS 256
#define RT_MAX_MUTEXES 64
#define RT_MAX_CONDS   64
#define RT_MAX_ATOMS  128

static CRITICAL_SECTION g_vm_exec;    /* VM 执行锁（串行化 VM 指令流） */
static CRITICAL_SECTION g_table_lock; /* 保护三张句柄表 */
static CRITICAL_SECTION g_atom_lock;  /* 保护 atomic 槽 */
static int g_rt_inited = 0;

void imp_thread_init(void)
{
    if (g_rt_inited) return;
    InitializeCriticalSection(&g_vm_exec);
    InitializeCriticalSection(&g_table_lock);
    InitializeCriticalSection(&g_atom_lock);
    g_rt_inited = 1;
}

/* ================= 线程 ================= */

typedef struct {
    HANDLE        handle;
    ImpV          fn;
    ImpV          result;
    volatile int  alive;
    DWORD         tid;
    int           failed;      /* 子线程里出过错 */
    char          err[1024];   /* 子线程的错误全文，join 时抛回主线程 */
} RtThread;

static RtThread *g_threads[RT_MAX_THREADS];

/* 线程入口：建自己的执行状态 → 绑 TLS → 拿执行锁跑闭包 → 存结果 → 释放 */
static DWORD WINAPI thread_entry(LPVOID p)
{
    RtThread *t = (RtThread *)p;
    void *state = imp_vm_thread_state_new();
    ImpV r;
    const char *e;
    if (!state) {
        t->failed = 1;
        snprintf(t->err, sizeof(t->err), "线程启动失败：无法分配 8 MB 值栈");
        t->alive = 0;
        return 1;
    }
    imp_vm_thread_state_bind(state);
    EnterCriticalSection(&g_vm_exec);
    r = imp_vm_call_value(t->fn, NULL, 0);
    /* 关键：把 GC 扫根区间让出来。worker 的 vm_done/vm_error 会把它设成
     * 这个 worker 的栈，而栈马上要被 free —— 不让出去，主线程下一次 GC
     * 就会扫已释放内存。置空后由主线程的 join 恢复。 */
    imp_gc_set_range(NULL, NULL);
    LeaveCriticalSection(&g_vm_exec);
    /* 子线程的异常不能就这么丢掉：把错误全文抄到槽位，join 时由主线程重新抛 */
    e = imp_vm_last_error();
    EnterCriticalSection(&g_table_lock);
    if (e && e[0]) {
        snprintf(t->err, sizeof(t->err), "%s", e);
        t->failed = 1;
        t->result = imp_v_nil();
    } else {
        t->result = r;
    }
    t->alive = 0;
    LeaveCriticalSection(&g_table_lock);
    imp_vm_clear_error();
    imp_gc_range_detach();   /* 让出扫根区间槽，别让 GC 扫这块待释放的栈 */
    imp_vm_thread_state_free(state);
    return 0;
}

ImpV imp_thread_spawn(ImpV fn)
{
    int i, slot = -1;
    RtThread *t;
    if (!g_rt_inited) imp_thread_init();
    EnterCriticalSection(&g_table_lock);
    for (i = 0; i < RT_MAX_THREADS; i++) if (!g_threads[i]) { slot = i; break; }
    if (slot < 0) { LeaveCriticalSection(&g_table_lock); return imp_v_int(0); }
    t = (RtThread *)calloc(1, sizeof(RtThread));
    if (!t) { LeaveCriticalSection(&g_table_lock); return imp_v_int(0); }
    t->fn = fn;
    t->alive = 1;
    /* fn / result 是 GC 根：线程活着时闭包不能被回收 */
    imp_gc_add_root(&t->fn);
    imp_gc_add_root(&t->result);
    t->handle = CreateThread(NULL, 0, thread_entry, t, 0, &t->tid);
    if (!t->handle) {
        imp_gc_remove_root(&t->fn);
        imp_gc_remove_root(&t->result);
        free(t);
        LeaveCriticalSection(&g_table_lock);
        return imp_v_int(0);
    }
    g_threads[slot] = t;
    LeaveCriticalSection(&g_table_lock);
    return imp_v_int(slot + 1);
}

ImpV imp_thread_join(ImpV h)
{
    int32_t idx;
    RtThread *t;
    ImpV r;
    if (!imp_v_is_int(h)) return imp_v_int(0);
    idx = imp_v_as_int(h);
    if (idx < 1 || idx > RT_MAX_THREADS) return imp_v_int(0);
    EnterCriticalSection(&g_table_lock);
    t = g_threads[idx - 1];
    LeaveCriticalSection(&g_table_lock);
    if (!t) return imp_v_int(0);
    WaitForSingleObject(t->handle, INFINITE);
    /* worker 已经把扫根区间置空，这里恢复成主线程自己的栈 */
    imp_vm_refresh_range();
    EnterCriticalSection(&g_table_lock);
    r = t->result;
    if (t->failed) {
        /* 把子线程的错搬回主线程：主线程的下一条 CALL 检查会看到
         * g_vm.err 非空，正常走 vm_error —— 调用方的 try/catch 也能接住。 */
        imp_vm_set_error(t->err);
        r = imp_v_nil();
    }
    imp_gc_remove_root(&t->fn);
    imp_gc_remove_root(&t->result);
    CloseHandle(t->handle);
    g_threads[idx - 1] = NULL;
    LeaveCriticalSection(&g_table_lock);
    free(t);
    return r;
}

ImpV imp_thread_alive(ImpV h)
{
    int32_t idx;
    RtThread *t;
    int a;
    if (!imp_v_is_int(h)) return imp_v_bool(0);
    idx = imp_v_as_int(h);
    if (idx < 1 || idx > RT_MAX_THREADS) return imp_v_bool(0);
    EnterCriticalSection(&g_table_lock);
    t = g_threads[idx - 1];
    a = t ? t->alive : 0;
    LeaveCriticalSection(&g_table_lock);
    return imp_v_bool(a);
}

ImpV imp_thread_id(void)
{
    return imp_v_int((int32_t)GetCurrentThreadId());
}

/* ================= mutex ================= */

typedef struct {
    CRITICAL_SECTION cs;
    int              locked;
} RtMutex;

static RtMutex *g_mutexes[RT_MAX_MUTEXES];

ImpV imp_mutex_new(void)
{
    int i;
    RtMutex *m;
    if (!g_rt_inited) imp_thread_init();
    EnterCriticalSection(&g_table_lock);
    for (i = 0; i < RT_MAX_MUTEXES; i++) if (!g_mutexes[i]) break;
    if (i >= RT_MAX_MUTEXES) { LeaveCriticalSection(&g_table_lock); return imp_v_int(0); }
    m = (RtMutex *)calloc(1, sizeof(RtMutex));
    if (!m) { LeaveCriticalSection(&g_table_lock); return imp_v_int(0); }
    InitializeCriticalSection(&m->cs);
    g_mutexes[i] = m;
    LeaveCriticalSection(&g_table_lock);
    return imp_v_int(i + 1);
}

static RtMutex *mutex_at(ImpV h)
{
    int32_t idx;
    RtMutex *m;
    if (!imp_v_is_int(h)) return NULL;
    idx = imp_v_as_int(h);
    if (idx < 1 || idx > RT_MAX_MUTEXES) return NULL;
    EnterCriticalSection(&g_table_lock);
    m = g_mutexes[idx - 1];
    LeaveCriticalSection(&g_table_lock);
    return m;
}

ImpV imp_mutex_lock(ImpV h)
{
    RtMutex *m = mutex_at(h);
    if (!m) return imp_v_bool(0);
    EnterCriticalSection(&m->cs);
    m->locked = 1;
    return imp_v_bool(1);
}

ImpV imp_mutex_unlock(ImpV h)
{
    RtMutex *m = mutex_at(h);
    if (!m) return imp_v_bool(0);
    m->locked = 0;
    LeaveCriticalSection(&m->cs);
    return imp_v_bool(1);
}

ImpV imp_mutex_trylock(ImpV h)
{
    RtMutex *m = mutex_at(h);
    if (!m) return imp_v_bool(0);
    if (TryEnterCriticalSection(&m->cs)) { m->locked = 1; return imp_v_bool(1); }
    return imp_v_bool(0);
}

/* ================= cond =================
 * 没有 InitializeConditionVariable（tcc 的 win32 头里没有），
 * 用世代号轮询。副作用：wait 是 Sleep(1) 粒度的，最坏多睡 1 ms。
 * 换来的是「不需要 Vista+ 的 API、tcc 也能编、不会丢唤醒」。 */

typedef struct {
    volatile int gen;
} RtCond;

static RtCond *g_conds[RT_MAX_CONDS];

ImpV imp_cond_new(void)
{
    int i;
    RtCond *c;
    if (!g_rt_inited) imp_thread_init();
    EnterCriticalSection(&g_table_lock);
    for (i = 0; i < RT_MAX_CONDS; i++) if (!g_conds[i]) break;
    if (i >= RT_MAX_CONDS) { LeaveCriticalSection(&g_table_lock); return imp_v_int(0); }
    c = (RtCond *)calloc(1, sizeof(RtCond));
    if (!c) { LeaveCriticalSection(&g_table_lock); return imp_v_int(0); }
    c->gen = 0;
    g_conds[i] = c;
    LeaveCriticalSection(&g_table_lock);
    return imp_v_int(i + 1);
}

static RtCond *cond_at(ImpV h)
{
    int32_t idx;
    RtCond *c;
    if (!imp_v_is_int(h)) return NULL;
    idx = imp_v_as_int(h);
    if (idx < 1 || idx > RT_MAX_CONDS) return NULL;
    EnterCriticalSection(&g_table_lock);
    c = g_conds[idx - 1];
    LeaveCriticalSection(&g_table_lock);
    return c;
}

/* 内部：放锁 → 等 gen 变化（最多 timeout_ms，<0 表示无限） → 重新加锁 */
static int cond_wait_impl(RtCond *c, RtMutex *m, int timeout_ms)
{
    int g0, waited = 0;
    if (!c || !m) return 0;
    g0 = c->gen;
    m->locked = 0;
    LeaveCriticalSection(&m->cs);
    while (c->gen == g0) {
        Sleep(1);
        if (timeout_ms >= 0) {
            waited++;
            if (waited >= timeout_ms) break;
        }
    }
    EnterCriticalSection(&m->cs);
    m->locked = 1;
    return (c->gen != g0);
}

ImpV imp_cond_wait(ImpV ch, ImpV mh)
{
    RtCond *c = cond_at(ch);
    RtMutex *m = mutex_at(mh);
    return imp_v_bool(cond_wait_impl(c, m, -1));
}

ImpV imp_cond_wait_ms(ImpV ch, ImpV mh, ImpV ms)
{
    RtCond *c = cond_at(ch);
    RtMutex *m = mutex_at(mh);
    int t = -1;
    if (imp_v_is_int(ms)) t = imp_v_as_int(ms);
    else if (imp_v_is_number(ms)) t = (int)imp_v_as_double(ms);
    return imp_v_bool(cond_wait_impl(c, m, t));
}

ImpV imp_cond_notify(ImpV ch)
{
    RtCond *c = cond_at(ch);
    if (!c) return imp_v_bool(0);
    c->gen = c->gen + 1;
    return imp_v_bool(1);
}

ImpV imp_cond_notify_all(ImpV ch)
{
    RtCond *c = cond_at(ch);
    if (!c) return imp_v_bool(0);
    c->gen = c->gen + 1;
    return imp_v_bool(1);
}

/* ================= atomic =================
 * 用一张全局锁保护朴素读改写。不是 Interlocked，但语义正确：
 * 同一时刻只有一个线程能读-改-写，不会丢更新。 */

typedef struct {
    ImpV v;
} RtAtomic;

static RtAtomic *g_atoms[RT_MAX_ATOMS];

ImpV imp_atomic_new(ImpV v)
{
    int i;
    RtAtomic *a;
    if (!g_rt_inited) imp_thread_init();
    EnterCriticalSection(&g_atom_lock);
    for (i = 0; i < RT_MAX_ATOMS; i++) if (!g_atoms[i]) break;
    if (i >= RT_MAX_ATOMS) { LeaveCriticalSection(&g_atom_lock); return imp_v_int(0); }
    a = (RtAtomic *)calloc(1, sizeof(RtAtomic));
    if (!a) { LeaveCriticalSection(&g_atom_lock); return imp_v_int(0); }
    a->v = v;
    g_atoms[i] = a;
    LeaveCriticalSection(&g_atom_lock);
    return imp_v_int(i + 1);
}

static RtAtomic *atom_at(ImpV h)
{
    int32_t idx;
    RtAtomic *a;
    if (!imp_v_is_int(h)) return NULL;
    idx = imp_v_as_int(h);
    if (idx < 1 || idx > RT_MAX_ATOMS) return NULL;
    EnterCriticalSection(&g_atom_lock);
    a = g_atoms[idx - 1];
    LeaveCriticalSection(&g_atom_lock);
    return a;
}

ImpV imp_atomic_load(ImpV h)
{
    RtAtomic *a = atom_at(h);
    ImpV r;
    if (!a) return imp_v_int(0);
    EnterCriticalSection(&g_atom_lock);
    r = a->v;
    LeaveCriticalSection(&g_atom_lock);
    return r;
}

ImpV imp_atomic_store(ImpV h, ImpV v)
{
    RtAtomic *a = atom_at(h);
    if (!a) return imp_v_bool(0);
    EnterCriticalSection(&g_atom_lock);
    a->v = v;
    LeaveCriticalSection(&g_atom_lock);
    return imp_v_bool(1);
}

static ImpV num_add(ImpV a, ImpV b, int neg)
{
    if (imp_v_is_int(a) && imp_v_is_int(b)) {
        long long r = (long long)imp_v_as_int(a) + (neg ? -(long long)imp_v_as_int(b) : (long long)imp_v_as_int(b));
        if (r >= -2147483648LL && r <= 2147483647LL) return imp_v_int((int32_t)r);
    }
    {
        double da = imp_v_is_number(a) ? imp_v_as_double(a) : 0.0;
        double db = imp_v_is_number(b) ? imp_v_as_double(b) : 0.0;
        return imp_v_double(neg ? da - db : da + db);
    }
}

ImpV imp_atomic_add(ImpV h, ImpV n)
{
    RtAtomic *a = atom_at(h);
    ImpV oldv, newv;
    if (!a) return imp_v_int(0);
    EnterCriticalSection(&g_atom_lock);
    oldv = a->v;
    newv = num_add(oldv, n, 0);
    a->v = newv;
    LeaveCriticalSection(&g_atom_lock);
    return oldv;
}

ImpV imp_atomic_sub(ImpV h, ImpV n)
{
    RtAtomic *a = atom_at(h);
    ImpV oldv, newv;
    if (!a) return imp_v_int(0);
    EnterCriticalSection(&g_atom_lock);
    oldv = a->v;
    newv = num_add(oldv, n, 1);
    a->v = newv;
    LeaveCriticalSection(&g_atom_lock);
    return oldv;
}

ImpV imp_atomic_exchange(ImpV h, ImpV v)
{
    RtAtomic *a = atom_at(h);
    ImpV oldv;
    if (!a) return imp_v_int(0);
    EnterCriticalSection(&g_atom_lock);
    oldv = a->v;
    a->v = v;
    LeaveCriticalSection(&g_atom_lock);
    return oldv;
}

ImpV imp_atomic_cas(ImpV h, ImpV expect, ImpV nv)
{
    RtAtomic *a = atom_at(h);
    int ok = 0;
    if (!a) return imp_v_bool(0);
    EnterCriticalSection(&g_atom_lock);
    if (a->v == expect) { a->v = nv; ok = 1; }
    LeaveCriticalSection(&g_atom_lock);
    return imp_v_bool(ok);
}
