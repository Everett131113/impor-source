/* by imporc.impor (self-hosted) */

/* Impor C 运行库 —— 由 impor build 自动内嵌，勿手改 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include <time.h>
#include <stdarg.h>
#include <stdint.h>
#include <setjmp.h>
#include <limits.h>
#include <errno.h>
#include <sys/stat.h>

/* 平台归一（5.17.5）：精简/交叉工具链有时只定义 __WIN32__ / _WIN64 / __NT__，
   不定义 _WIN32。若不归一，头文件分支会挑 POSIX 版（去找 sys/mman.h），
   而下面 rt_asm_run 的实现分支也会跟着错到 mmap，两边一起炸。
   统一一次，之后本文件只认 _WIN32。 */
#if !defined(_WIN32) && (defined(_WIN64) || defined(__WIN32__) || defined(__NT__) \
                        || defined(WIN32) || defined(__MINGW32__))
#define _WIN32 1
#endif

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#include <wchar.h>
#ifndef CP_UTF8
#define CP_UTF8 65001
#endif
#ifndef CP_ACP
#define CP_ACP 0
#endif
int __stdcall MultiByteToWideChar(unsigned int CodePage, unsigned long dwFlags,
                                  const char *lpMultiByteStr, int cbMultiByte,
                                  wchar_t *lpWideCharStr, int cchWideChar);
int __stdcall WideCharToMultiByte(unsigned int CodePage, unsigned long dwFlags,
                                  const wchar_t *lpWideCharStr, int cchWideChar,
                                  char *lpMultiByteStr, int cbMultiByte,
                                  const char *lpDefaultChar, int *lpUsedDefaultChar);
#define IMPOR_STDCALL __stdcall
#else
#include <sys/mman.h>   /* asm 块的可执行内存（只在 POSIX 分支引入） */
#include <unistd.h>
#include <dirent.h>
#include <dlfcn.h>
#include <pthread.h>
#include <sys/wait.h>
#include <signal.h>
#define IMPOR_STDCALL
#endif

/* 5.17.6：GC 的第二个触发条件——字节水位。
   以前只数「分配次数」（rt_note_alloc 里 ++），但那条记账只覆盖字符串/数组的
   一部分路径，实测 5000 次迭代造了 2 万个字符串，计数器才走 5018 步，
   连 2 万的门槛都摸不到，GC 一次都没跑：峰值 181 MB 全是没人引用的死字符串。
   把记账挪到最底层的 malloc 上（所有对象/buffer 都过它），再按「上次回收以来
   分配了多少字节」触发，这样不管对象是大是小、走哪条构造路径，内存都有上界。 */
static long long g_rt_alloc_since = 0;

/* ===== v4.1 DLL 模式：绕开 CRT 堆，改用进程堆 =====
   背景：tcc 生成的 DLL 第一次走 CRT malloc 时，会往 msvcrt.dll 的共享退出表登记
   堆清理钩子；宿主 FreeLibrary 卸载 DLL 后，进程退出仍会调到已卸载代码，触发
   0xC0000005。改用 GetProcessHeap() 分配后，DLL 不再登记该钩子，
   “加载 → 调用 → 卸载 → 退出”全程退出码为 0（2026-11-21 实测）。 */
#if defined(IMPOR_BUILD_DLL) && defined(_WIN32)
static void *rtd_alloc(size_t n) {
    g_rt_alloc_since += (long long)(n ? n : 1);
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n ? n : (size_t)1);
}
static void *rtd_realloc(void *p, size_t n) {
    HANDLE hp = GetProcessHeap();
    if (!p) return HeapAlloc(hp, HEAP_ZERO_MEMORY, n ? n : (size_t)1);
    if (!n) { HeapFree(hp, 0, p); return NULL; }
    return HeapReAlloc(hp, HEAP_ZERO_MEMORY, p, n);
}
static void rtd_free(void *p) {
    if (p) HeapFree(GetProcessHeap(), 0, p);
}
static char *rtd_strdup(const char *s) {
    size_t n = strlen(s ? s : "") + 1;
    char *d = (char *)rtd_alloc(n);
    if (d) memcpy(d, s ? s : "", n);
    return d;
}
#define malloc(n) rtd_alloc((size_t)(n))
#define calloc(c, n) rtd_alloc((size_t)(c) * (size_t)(n))
#define realloc(p, n) rtd_realloc((void *)(p), (size_t)(n))
#define free(p) rtd_free((void *)(p))
#define strdup(s) rtd_strdup(s)
#else
/* 非 DLL 模式直接用 CRT 的 malloc，但也得记账——否则 GC 在普通 exe 里
   永远等不到字节水位。`(malloc)(n)` 加括号是为了避开这个宏自己，
   否则展开成递归调用。 */
static void *rt_counted_alloc(size_t n) {
    g_rt_alloc_since += (long long)(n ? n : 1);
    return (malloc)(n ? n : (size_t)1);
}
#define malloc(n) rt_counted_alloc((size_t)(n))
#endif

typedef enum { V_NULL, V_INT, V_FLOAT, V_STR, V_BOOL, V_ARR, V_OBJ, V_DICT, V_FUNC, V_MODULE } VType;
typedef struct Arr Arr;
typedef struct Obj Obj;
typedef struct Fn Fn;
/* v4.7.2：Val 收紧为 tagged union（56 字节 -> 16 字节）。
   6 个指针槽天然互斥（一个 Val 只有一个类型），合并成匿名 union 后语义等价：
   生产端（v_null/v_int/v_float/...）一律最后写目标字段，前面的清零不会污染 payload。 */
typedef struct { VType t; union { long long i; double f; char *s; Arr *a; Obj *o; Fn *fn; }; } Val;
/* 4.7.2 硬门禁：Val 必须是 16 字节（tag 4 + payload 8 + 对齐）。谁加字段谁编译失败。 */
typedef char val_size_must_be_16[(sizeof(Val) == 16) ? 1 : -1];
struct Arr { Val *items; long long n, cap; int mark; struct Arr *rp_prev, *rp_next; };
/* v4.2：一等函数 / 闭包。code 统一为 (env, args)，env 是捕获变量指针数组 */
typedef Val (*FnCode)(void *env, Val *args);
struct Fn { FnCode code; void *env; int ncap; int arity; const char *name;
            int gc_mark; struct Fn *gc_prev, *gc_next; };
/* v4.2：模块对象（导出名 -> 值），o 字段按指针复用 */
typedef struct Mod { const char *name; Val attrs;
                     int gc_mark; struct Mod *gc_prev, *gc_next; } Mod;

/* 对象系统类型定义（前向声明区；函数实现见文件后部） */
typedef struct { char *name; Val v; } Field;
struct Obj { int cls_id; int n; int cap; Field *fs;
             int gc_mark; struct Obj *gc_prev, *gc_next; };
typedef Val (*Mfn)(Obj *, Val *);
typedef struct { const char *name; Mfn fn; } Method;
typedef struct ClassInfo { const char *name; const char *disp; const char *base; const Method *methods; void (*init_fields)(Obj *); } ClassInfo;

/* 5.18：内置对象 Vec2 / Color 的钩子（实现见文件末尾） */
static int rt_obj_disp(Obj *o, char *buf, size_t n);
static int rt_obj_virtual(Obj *o, const char *name, Val *out);
static int rt_obj_eqv(Val a, Val b);
static int rt_obj_binop(Val a, Val b, const char *op, Val *out);
static Val rt_vec2(Val x, Val y);
static Val rt_rgb(Val r, Val g, Val b);
static ClassInfo *g_cls_tab[64];
static int g_cls_n = 0;
static void rt_bi_classes(void);
/* 5.17.5：宿主标准库扩展面（定义在文件末尾的 IMPOR_BUILTIN_DISPATCH 之后） */
static int rt_host_std(const char *name, Val *a, int n, Val *out);
static int rt_host_meth(const char *m, Val *a, int n, Val *out);
static void rt_host_init2(void);
/* 内置类的类号。放在这里而不是文件末尾：rt_len / rt_err_obj 这些早于注册点
   的实现要用它判断"是不是取值序列 / 异常对象"，初值必须是 -1（0 是合法类号）。 */
static int g_bi_gen = -1;
static int g_bi_err = -1;

/* v3.9：FFI 调用。ffi_open 返回库路径；ffi_call 由代码生成器按字面量
   argtypes 生成强类型包装（见 ctrans._gen_ffi_call），这里提供符号解析。 */
static Val rt_ffi_open(Val path);
static Val rt_ffi_call(Val lib, Val func, Val args, Val ret, Val argtypes);
static Val rt_ffi_alloc(Val size);
static Val rt_ffi_alloc_str(Val s);
static Val rt_ffi_buffer_size(Val tok);
static Val rt_ffi_write_i64(Val tok, Val val, Val offv);
static Val rt_ffi_write_f64(Val tok, Val val, Val offv);
static Val rt_ffi_write_str(Val tok, Val val, Val offv);
static Val rt_ffi_read_str(Val tok, Val offv);
static Val rt_ffi_buffers(void);
static Val rt_frame(void);
static Val rt_fps(void);
static Val rt_pause(void);
static Val rt_watch(Val *v, int n);
static Val rt_snapshot(void);
static Val rt_breakpoint(void);
static Val rt_ffi_read_i64(Val addr);
static Val rt_ffi_read_str_at(Val addr);
static Val rt_str_ndup(const char *p, size_t n);
static Val rt_mem_get8(Val addr);
static void *rt_ffi_sym(Val lib, Val func);
static int rt_val_eq(Val a, Val b);   /* 定义在后面，数组方法 index/remove/count 要用 */

/* 6.0：yield 取值序列 / with 收尾栈 / list(可迭代)（实现见文件末尾） */
static Val rt_iter_list(Val v);
static Val rt_list(Val v);
static int rt_gen_vals_len(Val v, long long *out);
static Val rt_gen_new(void *start, void *startm, void *env, Obj *self,
                      Val *args, int nargs, const char *name);
static Val rt_gen_yield(Val v);
static Val rt_with_open(Val obj);
static void rt_with_end(void);
static int rt_with_end_ex(int has_exc);
static void rt_with_unwind(int k);

static void rt_report_abort(const char *msg);
static void rt_abort(const char *msg) {
    rt_report_abort(msg);
    exit(1);
}

/* ================= v4.2 并发基础：自旋锁 + 线程局部状态 =================
   为什么要有这两样东西：
   1) 没有线程之前，驻留池 / 数组登记链表 / 统计计数器都是单线程独占的，
      多线程下 push 链表会互相踩指针 → 用一把进程级自旋锁包住临界区。
      刻意不用 CRITICAL_SECTION：它的初始化本身有竞态，而自旋锁靠
      InterlockedCompareExchange / __sync 的原子性，不需要初始化，
      也不用担心 DLL 首次调用 CRT 的坑（v4.1 已经踩过一次）。
   2) try/raise 用的是 setjmp 跳转栈，全局一份 → 两个线程各自 try 会乱跳。
      改成每线程一份（Win32 TLS / pthread_key），按需分配，进程内不回收
      （线程数有限，回收反而引入竞态）。 */

/* 锁与原子操作只用 32 位 CAS：32 位 tcc 下 64 位变量的对齐不保证 8 字节，
   Interlocked*64 会踩到对齐要求；64 位计数值统一用 stat 锁保护，
   先保证正确，再谈无锁（见末尾并发区注释）。 */
#if defined(_WIN32)
#define RT_CAS32(p, nv, ov) InterlockedCompareExchange((volatile LONG *)(p), (LONG)(nv), (LONG)(ov))
#define RT_XCHG32(p, nv) InterlockedExchange((volatile LONG *)(p), (LONG)(nv))
#else
#define RT_CAS32(p, nv, ov) __sync_val_compare_and_swap((int *)(p), (int)(ov), (int)(nv))
#define RT_XCHG32(p, nv) __sync_lock_test_and_set((int *)(p), (int)(nv))
#endif

static volatile int g_rt_lock_mem = 0;
static volatile int g_rt_lock_stat = 0;
static long long g_rt_tid_seq = 0;

static void rt_lock_mem(void) {
    while (RT_CAS32(&g_rt_lock_mem, 1, 0) != 0) {
#if defined(_WIN32)
        Sleep(0);
#endif
    }
}
static void rt_unlock_mem(void) { RT_XCHG32(&g_rt_lock_mem, 0); }
static void rt_lock_stat(void) {
    while (RT_CAS32(&g_rt_lock_stat, 1, 0) != 0) {
#if defined(_WIN32)
        Sleep(0);
#endif
    }
}
static void rt_unlock_stat(void) { RT_XCHG32(&g_rt_lock_stat, 0); }

/* 6.0：取值序列的收集帧 / with 的收尾帧。放进线程局部结构里——
   同一进程两个线程各自调生成器、各自开 with，互不干扰（解释器的
   _yield_sink 是解释器级、单线程的，这里比它更严一点）。
   6.1：生成器改成协程，收集帧没了，只留"当前跑在这条协程栈上的生成器"指针。 */
typedef struct { Obj *o; const char *meth; } WithEnt;

typedef struct RtTls {
    jmp_buf *jmp;           /* 6.1：改成指针——协程要能换一整套跳转栈 */
    int jmp_n;
    char err_type[128];
    char err_msg[512];
    const char *trace[128];
    int trace_line[128];
    int trace_n;
    int cur_line;
    long long tid;          /* 首次访问时分配，线程内稳定 */
    void *cur_gen;          /* 6.1：当前正在跑的生成器（Gen*），yield 用 */
    void *host_fib;         /* 6.1：本线程被 ConvertThreadToFiber 后的宿主 fiber */
    char *stack_anchor;     /* 5.17.6：本线程的栈基准（线程各有各的 C 栈，不能共用 main 的） */
    WithEnt *with_stk;      /* 6.0：with 收尾栈 */
    int with_n, with_cap;
} RtTls;

#if defined(_WIN32)
static DWORD g_rt_tls_idx = TLS_OUT_OF_INDEXES;
static RtTls *rt_tls(void) {
    RtTls *p;
    if (g_rt_tls_idx == TLS_OUT_OF_INDEXES) {
        DWORD idx = TlsAlloc();
        if (idx == TLS_OUT_OF_INDEXES) rt_abort("线程局部存储分配失败");
        if (RT_CAS32(&g_rt_tls_idx, (int)idx, (int)TLS_OUT_OF_INDEXES) != (int)TLS_OUT_OF_INDEXES) {
            TlsFree(idx);
        }
    }
    p = (RtTls *)TlsGetValue(g_rt_tls_idx);
    if (!p) {
        p = (RtTls *)calloc(1, sizeof(RtTls));
        if (!p) rt_abort("线程局部存储内存不足");
        p->jmp = (jmp_buf *)calloc(64, sizeof(jmp_buf));
        if (!p->jmp) rt_abort("线程局部存储内存不足");
        TlsSetValue(g_rt_tls_idx, p);
    }
    return p;
}
#else
static pthread_key_t g_rt_tls_key;
static int g_rt_tls_ready = 0;
static RtTls *rt_tls(void) {
    RtTls *p;
    if (!g_rt_tls_ready) {
        pthread_key_create(&g_rt_tls_key, NULL);
        g_rt_tls_ready = 1;
    }
    p = (RtTls *)pthread_getspecific(g_rt_tls_key);
    if (!p) {
        p = (RtTls *)calloc(1, sizeof(RtTls));
        if (!p) rt_abort("线程局部存储内存不足");
        p->jmp = (jmp_buf *)calloc(64, sizeof(jmp_buf));
        if (!p->jmp) rt_abort("线程局部存储内存不足");
        pthread_setspecific(g_rt_tls_key, p);
    }
    return p;
}
#endif

static long long rt_next_tid(void) {
    long long t;
    rt_lock_stat();
    t = ++g_rt_tid_seq;
    rt_unlock_stat();
    return t;
}

/* ================= v3.2 自动内存管理（C 侧） =================
   策略：所有堆数组登记到双链表，进程退出（atexit）统一释放；
   数值/字符串字面量走驻留池（相同常量复用同一块内存）；
   全程统计分配次数 / 字节 / 峰值，供 mem() 查询。
   安全约定：退出时只释放数组结构与 items，不释放字符串（可能被共享，
   进程结束由操作系统回收），因此不存在 double free。 */
static long long g_rt_allocs = 0;
static long long g_rt_bytes = 0;
static long long g_rt_peak = 0;
static long long g_rt_frees = 0;
static Arr *g_rt_arr_head = NULL;
static long long g_rt_arr_n = 0;
/* GC：运行时分配（非驻留字面量）的字符串登记表。驻留常量 v_str_lit 不入表、永久保留。 */
typedef struct RtGcStr { char *s; int mark; struct RtGcStr *prev, *next; } RtGcStr;
static RtGcStr *g_rt_str_head = NULL;
static long long g_rt_str_n = 0;
/* 5.18.7：字符串登记表的指针哈希索引。
   以前 rt_str_unreg 每次线性扫整张登记表，编译大文件时退化成 O(n²) 热点；
   这里补一张开放寻址表（键 = 字符串指针），摘链回到 O(1)。 */
#define SH_TOMB ((RtGcStr *)(void *)-1)
static RtGcStr **g_sh = NULL;
static size_t g_sh_cap = 0, g_sh_n = 0, g_sh_tomb = 0;
static size_t sh_hash_ptr(const char *p, size_t cap) {
    uintptr_t x = (uintptr_t)p;
    x ^= x >> 33; x *= (uintptr_t)0xff51afd7ed558ccdULL; x ^= x >> 29;
    return (size_t)(x & (uintptr_t)(cap - 1));
}
static void sh_rebuild(size_t cap) {
    RtGcStr **nw, *n;
    size_t i;
    if (cap < 64) cap = 64;
    nw = (RtGcStr **)calloc(cap, sizeof(RtGcStr *));
    if (!nw) return;
    if (g_sh) free(g_sh);
    g_sh = nw; g_sh_cap = cap; g_sh_n = 0; g_sh_tomb = 0;
    for (n = g_rt_str_head; n; n = n->next) {
        i = sh_hash_ptr(n->s, cap);
        while (g_sh[i]) i = (i + 1) & (cap - 1);
        g_sh[i] = n;
        g_sh_n++;
    }
}
static void sh_put(RtGcStr *n) {
    size_t i;
    if (!n) return;
    if (!g_sh_cap) { sh_rebuild(1024); if (!g_sh_cap) return; }
    else if ((g_sh_n + g_sh_tomb + 1) * 3 >= g_sh_cap * 2) sh_rebuild(g_sh_cap * 2);
    i = sh_hash_ptr(n->s, g_sh_cap);
    while (g_sh[i] && g_sh[i] != SH_TOMB) {
        if (g_sh[i]->s == n->s) { g_sh[i] = n; return; }
        i = (i + 1) & (g_sh_cap - 1);
    }
    if (g_sh[i] == SH_TOMB && g_sh_tomb) g_sh_tomb--;
    g_sh[i] = n;
    g_sh_n++;
}
static RtGcStr *sh_get(const char *s) {
    size_t i;
    if (!g_sh_cap || !s) return NULL;
    i = sh_hash_ptr(s, g_sh_cap);
    while (g_sh[i]) {
        if (g_sh[i] != SH_TOMB && g_sh[i]->s == s) return g_sh[i];
        i = (i + 1) & (g_sh_cap - 1);
    }
    return NULL;
}
static void sh_erase(const char *s) {
    size_t i;
    if (!g_sh_cap || !s) return;
    i = sh_hash_ptr(s, g_sh_cap);
    while (g_sh[i]) {
        if (g_sh[i] != SH_TOMB && g_sh[i]->s == s) {
            g_sh[i] = SH_TOMB;
            if (g_sh_n > 0) g_sh_n--;
            g_sh_tomb++;
            return;
        }
        i = (i + 1) & (g_sh_cap - 1);
    }
}
/* GC：对象 / 模块 / 堆闭包（静态 fob_* 不入表，由代码段长期持有）登记表 */
static Obj *g_rt_obj_head = NULL;
static long long g_rt_obj_n = 0;
static Mod *g_rt_mod_head = NULL;
static long long g_rt_mod_n = 0;
static Fn *g_rt_fn_head = NULL;
static long long g_rt_fn_n = 0;
/* v5.18：autogc()/memstats() 的真实计数器。
   auto 阈值只在程序里出现过 autogc 调用时才被检查（见 ctrans 的 _auto_gc），
   没用到这个内建的程序不会有任何额外分支。 */
static int g_rt_auto = 1;            /* 自动回收开关：v5.19 起默认开（autogc(0) 可关） */
static long long g_rt_auto_thr = 20000;    /* 触发阈值（分配次数），与解释器默认一致 */
static long long g_rt_auto_bytes = 8LL * 1024 * 1024;   /* 触发阈值（字节水位） */
static long long g_rt_since_gc = 0;        /* 上次回收后的分配次数 */
static long long g_rt_collections = 0;     /* 回收次数 */
static long long g_rt_last_freed = 0;      /* 最近一次回收的对象数 */
static long long g_rt_freed_total = 0;     /* 累计回收对象数 */
static long long g_rt_live_peak = 0;       /* 存活对象数峰值 */
/* GC 根表：由代码生成器在文件尾部按全局 static Val 变量发出（见 ctrans 全局变量段）。 */
static Val **g_rt_gc_roots;
static int g_rt_gc_roots_n;
/* v5.19：记录的栈顶（最高地址）。保守扫描用它当上界；每次分配顺手刷新一次，
   拿到的最大值就是最外层帧附近，够用且不依赖平台栈查询 API。 */
static char *g_gc_stack_top = NULL;
static int rt_threads_busy(void);   /* 定义在线程区，回收前用它判断能否安全扫栈 */
static void gc_note_stack(void) {
    char probe;
    if (!g_gc_stack_top || (uintptr_t)&probe > (uintptr_t)g_gc_stack_top)
        g_gc_stack_top = &probe;
}
/* 由生成的 main() 在第一条语句调用：它是"用户代码里最深不到"的一点，
   记下来的地址比任何函数帧都高，保守扫描才有正确的上界。
   （靠分配时随手记录不够：栈上局部都发生在很深的内层，记出来会在扫描
   区间之外，那一帧里的变量就被漏掉。） */
static void rt_gc_stack_init(void) {
    char probe;
    g_gc_stack_top = &probe;
}
static int g_rt_shutdown_ready = 0;
static void rt_shutdown(void);
static void rt_wait_all_threads(void);   /* v4.2：定义在本文件末尾的并发区 */
static void rt_note_alloc(long long bytes) {
    rt_lock_stat();
    gc_note_stack();
    g_rt_allocs++;
    g_rt_bytes += bytes;
    if (g_rt_bytes > g_rt_peak) g_rt_peak = g_rt_bytes;
    g_rt_since_gc++;
    {
        /* 存活对象数采样：只在分配的瞬间取一次，用来给 memstats 的 peak 用 */
        long long live = g_rt_arr_n + g_rt_str_n + g_rt_obj_n + g_rt_fn_n + g_rt_mod_n;
        if (live > g_rt_live_peak) g_rt_live_peak = live;
    }
    rt_unlock_stat();
#if defined(IMPOR_BUILD_DLL)
    /* 共享库模式不注册 atexit：tcc 的 DLL CRT 在 FreeLibrary/进程退出时会再次
       走退出钩子，导致 0xC0000005 崩溃（2026-11-21 实测）。宿主可显式调用
       impor_runtime_shutdown() 回收，或交给操作系统在卸载时收回。 */
    (void)0;
#else
    if (!g_rt_shutdown_ready) {
        g_rt_shutdown_ready = 1;
        atexit(rt_shutdown);
    }
#endif
}
static void rt_note_free(long long bytes) {
    rt_lock_stat();
    g_rt_frees++;
    g_rt_bytes -= bytes;
    if (g_rt_bytes < 0) g_rt_bytes = 0;
    rt_unlock_stat();
}
/* 4.5：内存差额检查（IMPOR_LEAK_CHECK=1 打印，=2 打印并在有差额时标记 rc=3。
   托管数组在进程退出时统一释放，所以这里统计的是「运行时记账的分配/释放次数差」，
   用来发现绕过托管路径的分配。CLI 侧见 `impor run --check-leaks`。 */
static long long g_rt_leak_live = 0;
static void rt_leak_report(void) {
    const char *mode = getenv("IMPOR_LEAK_CHECK");
    long long live;
    if (!mode || !*mode) return;
    live = g_rt_allocs - g_rt_frees;
    if (live < 0) live = 0;
    g_rt_leak_live = live;
    fprintf(stderr, "[leaks] 分配 %lld 次 / 释放 %lld 次 / 未释放 %lld 块\n",
            g_rt_allocs, g_rt_frees, live);
    fflush(stderr);
}
static void rt_arr_reg(Arr *a) {
    rt_lock_mem();
    a->rp_prev = NULL;
    a->rp_next = g_rt_arr_head;
    if (g_rt_arr_head) g_rt_arr_head->rp_prev = a;
    g_rt_arr_head = a;
    g_rt_arr_n++;
    rt_unlock_mem();
}
static void rt_arr_unreg(Arr *a) {
    if (!a) return;
    rt_lock_mem();
    if (a->rp_prev) a->rp_prev->rp_next = a->rp_next;
    else if (g_rt_arr_head == a) g_rt_arr_head = a->rp_next;
    if (a->rp_next) a->rp_next->rp_prev = a->rp_prev;
    a->rp_prev = NULL;
    a->rp_next = NULL;
    if (g_rt_arr_n > 0) g_rt_arr_n--;
    rt_unlock_mem();
}
static void rt_str_reg(char *s) {
    RtGcStr *n;
    if (!s) return;
    rt_lock_mem();
    n = (RtGcStr *)malloc(sizeof(RtGcStr));
    n->s = s; n->mark = 0;
    n->prev = NULL;
    n->next = g_rt_str_head;
    if (g_rt_str_head) g_rt_str_head->prev = n;
    g_rt_str_head = n;
    g_rt_str_n++;
    sh_put(n);
    rt_unlock_mem();
}
static void rt_str_unreg(const char *s) {
    RtGcStr *n;
    if (!s) return;
    rt_lock_mem();
    n = sh_get(s);
    if (!n) {   /* 索引没命中（驻留字面量等）就走老路，行为不变 */
        for (n = g_rt_str_head; n; n = n->next) if (n->s == s) break;
    }
    if (n) {
        sh_erase(s);
        if (n->prev) n->prev->next = n->next;
        else if (g_rt_str_head == n) g_rt_str_head = n->next;
        if (n->next) n->next->prev = n->prev;
        if (g_rt_str_n > 0) g_rt_str_n--;
        free(n);
    }
    rt_unlock_mem();
}
static void rt_obj_reg(Obj *o) {
    if (!o) return;
    rt_lock_mem();
    o->gc_mark = 0; o->gc_prev = NULL; o->gc_next = g_rt_obj_head;
    if (g_rt_obj_head) g_rt_obj_head->gc_prev = o;
    g_rt_obj_head = o; g_rt_obj_n++;
    rt_unlock_mem();
}
static void rt_mod_reg(Mod *m) {
    if (!m) return;
    rt_lock_mem();
    m->gc_mark = 0; m->gc_prev = NULL; m->gc_next = g_rt_mod_head;
    if (g_rt_mod_head) g_rt_mod_head->gc_prev = m;
    g_rt_mod_head = m; g_rt_mod_n++;
    rt_unlock_mem();
}
static void rt_fn_reg(Fn *f) {
    if (!f) return;
    rt_lock_mem();
    f->gc_mark = 0; f->gc_prev = NULL; f->gc_next = g_rt_fn_head;
    if (g_rt_fn_head) g_rt_fn_head->gc_prev = f;
    g_rt_fn_head = f; g_rt_fn_n++;
    rt_unlock_mem();
}
static void rt_shutdown(void) {
    Arr *p; RtGcStr *q;
    rt_wait_all_threads();   /* v4.2：先等线程收尾，再释放数组登记表 */
#if !defined(IMPOR_BUILD_DLL)
    /* 5.18.10：进程即将退出时不逐块 free。操作系统会整块回收，
       而这里逐个释放 250 万级字符串实测要 2.4 秒（自举编译约 1/3 的时间）。
       要真账本就设 IMPOR_LEAK_CHECK=1，走下面原来的逐块释放。 */
    if (!getenv("IMPOR_LEAK_CHECK")) { rt_leak_report(); return; }
#endif
    rt_lock_mem();
    p = g_rt_arr_head;
    while (p) {
        Arr *nx = p->rp_next;
        if (p->items) free(p->items);
        free(p);
        p = nx;
    }
    g_rt_arr_head = NULL;
    g_rt_arr_n = 0;
    q = g_rt_str_head;
    while (q) {
        RtGcStr *nx = q->next;
        free(q->s); free(q);
        q = nx;
    }
    g_rt_str_head = NULL;
    g_rt_str_n = 0;
    if (g_sh) { free(g_sh); g_sh = NULL; g_sh_cap = 0; g_sh_n = 0; g_sh_tomb = 0; }
    {
        Obj *o = g_rt_obj_head;
        while (o) { Obj *nx = o->gc_next;
            for (int k = 0; k < o->n; k++) free(o->fs[k].name);
            free(o->fs); free(o); o = nx; }
        g_rt_obj_head = NULL; g_rt_obj_n = 0;
        Mod *m = g_rt_mod_head;
        while (m) { Mod *nx = m->gc_next; free(m); m = nx; }
        g_rt_mod_head = NULL; g_rt_mod_n = 0;
        Fn *f = g_rt_fn_head;
        while (f) { Fn *nx = f->gc_next; free(f->env); free(f); f = nx; }
        g_rt_fn_head = NULL; g_rt_fn_n = 0;
    }
    rt_unlock_mem();
    rt_leak_report();   /* 4.5：IMPOR_LEAK_CHECK=1 时打印分配/释放差额，=2 时泄漏即退出码 3 */
}

/* ---- 字符串常量驻留池（仅字面量 v_str_lit 使用；普通 v_str 仍为独立分配） ---- */
#define RT_INTERN_BUCKETS 128
#define RT_INTERN_MAX 4096
#define RT_INTERN_MAXLEN 64
typedef struct RtStrNode { char *s; unsigned int h; struct RtStrNode *next; } RtStrNode;
static RtStrNode *g_rt_intern[RT_INTERN_BUCKETS];
static long long g_rt_intern_n = 0;
static char *rt_intern(const char *s) {
    unsigned int h = 2166136261u;
    const char *p;
    RtStrNode *node;
    size_t n;
    if (!s) s = "";
    n = strlen(s);
    for (p = s; *p; p++) h = (h ^ (unsigned int)(unsigned char)*p) * 16777619u;
    rt_lock_mem();
    if (n <= RT_INTERN_MAXLEN && g_rt_intern_n < RT_INTERN_MAX) {
        RtStrNode *b = g_rt_intern[h % RT_INTERN_BUCKETS];
        while (b) {
            if (b->h == h && strcmp(b->s, s) == 0) {
                rt_unlock_mem();
                return b->s;
            }
            b = b->next;
        }
        node = (RtStrNode *)malloc(sizeof(RtStrNode));
        if (node) {
            node->s = (char *)malloc(n + 1);
            if (node->s) {
                memcpy(node->s, s, n + 1);
                node->h = h;
                node->next = g_rt_intern[h % RT_INTERN_BUCKETS];
                g_rt_intern[h % RT_INTERN_BUCKETS] = node;
                g_rt_intern_n++;
                rt_note_alloc((long long)n + 1);
                rt_unlock_mem();
                return node->s;
            }
            free(node);
        }
    }
    rt_unlock_mem();
    {
        char *d = (char *)malloc(n + 1);
        if (!d) rt_abort("内存不足");
        memcpy(d, s, n + 1);
        rt_note_alloc((long long)n + 1);
        return d;
    }
}

/* ---- mem()/gc()：由 ctrans 内建映射调用（实现见 v_str 之后的函数区） ---- */


/* ---- 异常运行时（try / raise）：setjmp 跳转栈，由编译器生成的 try 语句使用 ----
   v4.2：这些状态全部改成线程局部（宏指向 rt_tls()），否则两个线程各自 try
   会共用同一份跳转栈，longjmp 到别的线程的帧上 → 直接崩。 */
#define g_jmp_stack (rt_tls()->jmp)
#define g_jmp_n (rt_tls()->jmp_n)
#define g_err_type (rt_tls()->err_type)
#define g_err_msg (rt_tls()->err_msg)

/* 4.6 收尾：mingw-w64 在 x64 上把 setjmp 定义成
       #define setjmp(BUF) _setjmp((BUF), __builtin_frame_address(0))
   第二个参数是「SEH 链锚点」，_setjmp 把它存进 jmp_buf，longjmp 时由它恢复栈链。
   -O2 没有帧指针，这个地址在某些栈布局下指向会被后续调用覆盖的区域；longjmp 之后
   链已失效，下一次异常展开直接死在 ntdll!RtlVirtualUnwind2 —— 实测同一份 C：
   -O0 20/20 通过，-O2 6/20 崩（0xC0000005），加 -fno-omit-frame-pointer 仍 16/40 崩。
   纯 C 跳转不需要 SEH：传 NULL 即「不安装 SEH 帧」（与 mingw 的 32 位分支
   _setjmp3(BUF, NULL) 同源），实测 -O2 40/40、-O0 40/40 全通过。
   tcc / msvc / Linux 的 setjmp 没有这个二参数形态，保持原样。 */
#if defined(_WIN64) && defined(__MINGW32__)
#  define IMPOR_SETJMP(BUF) _setjmp((BUF), NULL)
#else
#  define IMPOR_SETJMP(BUF) setjmp(BUF)
#endif

/* ================= v4.2：统一错误码 + 调用栈 ================= */
#define g_trace (rt_tls()->trace)
#define g_trace_line (rt_tls()->trace_line)
#define g_trace_n (rt_tls()->trace_n)

/* v4.3：独立 exe 也显示源码片段（g_src_lines 由代码生成器写入） */
#ifndef IMPOR_HAS_SRC
static const char *g_src_lines[] = { "" };
static int g_src_n = 0;
#else
extern const char *g_src_lines[];
extern int g_src_n;
#endif
#define g_cur_line (rt_tls()->cur_line)
static void rt_set_line(int n) { g_cur_line = n; }

/* 5.17.4：原生产物的栈守卫。
   此前无限递归的脚本编成 exe 后直接打穿 C 栈，进程被系统杀掉（0xC00000FD），
   stdout/stderr 全空——解释器那边有 E1011 的「递归过深」诊断，原生产物却没有。
   这里不做「层数计数」（计数要在每个 return / 异常出口都记得减，漏一处就会误报），
   而是记下 main 处的栈位置，每次进函数时量一下已经用了多少栈：
   帧退栈后指针自动回到原位，过早 return、异常穿透都不会留下假账。 */
#ifndef IMPOR_STACK_BUDGET
#define IMPOR_STACK_BUDGET (700 * 1024)   /* 默认 1 MB 栈，留 ~300 KB 给收尾与打印 */
#endif
static char *g_stack_anchor = NULL;
static void rt_print_snippet(void);

static void rt_stack_anchor(void) {
    char probe;
    g_stack_anchor = &probe;          /* 只在 main 用：主线程的兜底基准 */
    rt_tls()->stack_anchor = &probe;
}

static void rt_depth_enter(void) {
    char probe;
    RtTls *tls = rt_tls();
    char *anchor;
    long used;
    /* 每个线程各记各的基准：thread_spawn 出来的线程跑在自己的 C 栈上，
       与 main 的栈地址隔着几百 KB，共用一个基准会立刻误报「递归过深」。 */
    if (tls->stack_anchor == NULL) {
        tls->stack_anchor = &probe;
        if (g_stack_anchor == NULL) g_stack_anchor = &probe;
        return;
    }
    anchor = tls->stack_anchor;
    used = (long)(anchor - &probe);
    if (used < 0) used = -used;
    /* 生成器/协程跑在另一条栈上：地址差大得离谱就不是同一个栈，重新取基准 */
    if (used > (8L * 1024L * 1024L)) { tls->stack_anchor = &probe; return; }
    if (used > IMPOR_STACK_BUDGET) {
        fprintf(stderr,
                "impor: 运行错误: RecursionError: 递归过深：超出解释器栈上限"
                "（默认约 3200 层，可用 --max-depth 调整）。请改用循环/迭代实现，"
                "或减少递归深度 [E1011]\n");
        rt_print_snippet();
        fflush(stderr);
        exit(1);
    }
}

static void rt_depth_leave(void) { /* 预留：量栈方案不需要减计数 */ }
static void rt_print_snippet(void) {
    int ln = g_cur_line;
    if (ln < 1 || ln > g_src_n) return;
    fprintf(stderr, "  %d │ %s\n", ln, g_src_lines[ln - 1]);
    fprintf(stderr, "    │ ^\n");
}

static const char *rt_diag_why(const char *t) {
    if (strcmp(t, "ZeroDivisionError") == 0) return "除数是 0，数学上没有定义，运行无法继续。";
    if (strcmp(t, "TypeError") == 0) return "操作数的类型不匹配；Impor 不做隐式类型转换。";
    if (strcmp(t, "IndexError") == 0) return "下标超出了容器的有效范围（Impor 下标从 0 开始，不支持负数下标）。";
    if (strcmp(t, "KeyError") == 0) return "字典里没有这个键；读取前应先确认键存在。";
    if (strcmp(t, "ValueError") == 0) return "传入的值不符合该函数或操作的要求。";
    if (strcmp(t, "AttributeError") == 0) return "这个对象 / 类 / 实例上没有该属性。";
    if (strcmp(t, "AssertionError") == 0) return "assert 后面的条件求值为 false，说明代码假设不成立。";
    if (strcmp(t, "NameError") == 0) return "Impor 不做隐式全局：名字必须先用 var / const / func / import 声明，之后才能使用。";
    if (strcmp(t, "ConstError") == 0) return "const 声明的名字是只读的，再次赋值会破坏它的不变式。";
    if (strcmp(t, "ImportError") == 0) return "导入的名字在模块搜索路径里找不到对应的文件或包。";
    if (strcmp(t, "RecursionError") == 0) return "递归层数超过了上限，继续下去会耗尽调用栈。";
    if (strcmp(t, "OverflowError") == 0) return "交付层把整数固定为 int64（−9223372036854775808 ~ 9223372036854775807）。加减乘越界时报错中止，而不是像 C 那样静默回绕成一个错误的值。";
    if (strcmp(t, "MemoryError") == 0) return "内存分配失败，通常是请求的容器太大。";
    if (strcmp(t, "FFIArchError") == 0) return "解释器/产物与目标库的位数不一致：32 位进程装不进 64 位 DLL，64 位进程也装不进 32 位 DLL。";
    if (strcmp(t, "FFIAccessError") == 0) return "这个原生库不在编译期烘焙的 FFI 允许清单里；运行时不能临时扩清单。";
    if (strcmp(t, "FFIError") == 0) return "原生库或函数不可用，或 FFI 参数/返回类型与函数签名不匹配。";
    return "Impor 执行到这一步时遇到了未预期的情况。";
}

static const char *rt_diag_fix(const char *t) {
    if (strcmp(t, "ZeroDivisionError") == 0) return "在除法前判断除数（if b != 0 { ... }），或先检查数据来源是否可能为 0。";
    if (strcmp(t, "TypeError") == 0) return "用 str() / num() / int() / float() 显式转换后再运算，或修正其中一个操作数。";
    if (strcmp(t, "IndexError") == 0) return "先用 len(容器) 检查边界，或改用 for x in 容器 / range(len(容器)) 遍历。";
    if (strcmp(t, "KeyError") == 0) return "先用 if key in dict 判断，或改用 dict.get(key, 默认值)。";
    if (strcmp(t, "ValueError") == 0) return "检查输入内容与格式，必要时先打印原始值再解析。";
    if (strcmp(t, "AttributeError") == 0) return "检查属性名拼写；实例属性要在 __init__ 里先赋值，再去读取。";
    if (strcmp(t, "AssertionError") == 0) return "检查断言的前置条件，必要时在断言前打印相关变量，确认哪一步和预期不一致。";
    if (strcmp(t, "NameError") == 0) return "先用 var x = ... 声明，或用 import 引入；同时检查拼写与大小写是否一致。";
    if (strcmp(t, "ConstError") == 0) return "确实需要修改就把它声明成 var；否则把赋值改成对另一个变量的计算。";
    if (strcmp(t, "ImportError") == 0) return "确认文件名（含 .impor 后缀）与相对路径正确；可用 impor list-modules 查看当前可发现的模块。";
    if (strcmp(t, "RecursionError") == 0) return "检查递归的终止条件是否会到达；也可以把递归改写成循环。";
    if (strcmp(t, "OverflowError") == 0) return "缩小数值范围，或把大数拆成多步并检查边界；确实需要任意精度时用 `impor run 脚本.impor --big`（C 产物按 int64 编译，不提供大整数）。";
    if (strcmp(t, "MemoryError") == 0) return "减少一次申请的元素数量，或改用分批处理。";
    if (strcmp(t, "FFIArchError") == 0) return "32 位产物请加载 32 位库，64 位产物请加载 64 位库；64 位库用 --c-source 以 cl / gcc -m64 编译。";
    if (strcmp(t, "FFIAccessError") == 0) return "在源码同目录或上层的 .impor/ffi_allow.json 的 allow 数组登记库文件名，然后重新 build（清单会烘焙进产物）。";
    if (strcmp(t, "FFIError") == 0) return "确认库文件存在、函数名拼写正确，并让 argtypes 与原生函数签名逐项一致；C 后端只支持字面量 argtypes。";
    return "检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。";
}

static void rt_trace_push(const char *name, int line) {
    RtTls *_tt = rt_tls();
    if (_tt->trace_n < 128) {
        _tt->trace[_tt->trace_n] = name ? name : "?";
        _tt->trace_line[_tt->trace_n] = line;
        _tt->trace_n++;
    }
}
static void rt_trace_pop(void) {
    RtTls *_tt = rt_tls();
    if (_tt->trace_n > 0) _tt->trace_n--;
}
/* 5.18.2：调用点内联。原来 g_trace / g_trace_line / g_trace_n 三个宏各自展开成
   一次 rt_tls()，push 一趟要取 4 次、pop 取 2 次，1M 次函数调用光栈帧就 46ns/次。
   改成各取一次（内联到调用点，连函数调用也省掉），行为完全一样。 */
#define rt_trace_push(nm, ln) do { RtTls *_tt = rt_tls(); \
    if (_tt->trace_n < 128) { _tt->trace[_tt->trace_n] = (nm) ? (nm) : "?"; \
        _tt->trace_line[_tt->trace_n] = (ln); _tt->trace_n++; } } while (0)
#define rt_trace_pop() do { RtTls *_tt = rt_tls(); if (_tt->trace_n > 0) _tt->trace_n--; } while (0)
static void rt_trace_print(void) {
    int i;
    fprintf(stderr, "调用栈（自顶向下）:\n");
    if (g_trace_n == 0) { fprintf(stderr, "  <main>\n"); return; }
    for (i = g_trace_n - 1; i >= 0; i--) {
        if (g_trace_line[i] > 0)
            fprintf(stderr, "%s %s（第%d行）\n", i == g_trace_n - 1 ? " ->" : "   ",
                    g_trace[i], g_trace_line[i]);
        else
            fprintf(stderr, "%s %s\n", i == g_trace_n - 1 ? " ->" : "   ", g_trace[i]);
    }
    /* 栈底 main 帧：g_trace 只记函数帧，单独补一行，与解释器 `  <main>` 逐字一致 */
    fprintf(stderr, "  <main>\n");
}
static const char *rt_err_code(const char *t) {
    if (!t) return "E1099";
    if (strcmp(t, "ZeroDivisionError") == 0) return "E1001";
    if (strcmp(t, "TypeError") == 0) return "E1002";
    if (strcmp(t, "IndexError") == 0) return "E1003";
    if (strcmp(t, "KeyError") == 0) return "E1004";
    if (strcmp(t, "ValueError") == 0) return "E1005";
    if (strcmp(t, "AttributeError") == 0) return "E1006";
    if (strcmp(t, "AssertionError") == 0) return "E1007";
    if (strcmp(t, "NameError") == 0) return "E1008";
    if (strcmp(t, "ConstError") == 0) return "E1009";
    if (strcmp(t, "ImportError") == 0) return "E1010";
    if (strcmp(t, "RecursionError") == 0) return "E1011";
    if (strcmp(t, "OverflowError") == 0) return "E1012";
    if (strcmp(t, "MemoryError") == 0) return "E1013";
    return "E1099";
}
static void rt_report_error(void) {
    const char *t = g_err_type[0] ? g_err_type : "Error";
    const char *c = rt_err_code(g_err_type);
    if (g_cur_line < 1 && g_trace_n > 0) g_cur_line = g_trace_line[g_trace_n - 1];
    fprintf(stderr, "运行错误: 第%d行: %s: %s [%s]\n", g_cur_line, t, g_err_msg, c);
    rt_print_snippet();
    fprintf(stderr, "  为什么： %s\n", rt_diag_why(t));
    fprintf(stderr, "  修复： %s\n", rt_diag_fix(t));
    fprintf(stderr, "  文档： docs/errors.md#%s\n", c);
    rt_trace_print();
}
static const char *rt_abort_type(const char *m) {
    if (!m) return "Error";
    if (strstr(m, "除数为零") || strstr(m, "除数为 0") || strstr(m, "除数为0") || strstr(m, "by zero"))
        return "ZeroDivisionError";
    if (strstr(m, "越界") || strstr(m, "out of range")) return "IndexError";
    if (strstr(m, "溢出")) return "OverflowError";
    /* 5.17.5：抛出点写的是「X 的实例没有属性 Y」，这里过去只匹配「无属性」，
       于是属性缺失全被归成 RuntimeError → E1099 通用提示，读者拿不到
       AttributeError 的「为什么 / 修复」。两种写法都要认。 */
    if (strstr(m, "没有属性") || strstr(m, "无属性") || strstr(m, "无此方法") || strstr(m, "空对象"))
        return "AttributeError";
    if (strstr(m, "TypeError") || strstr(m, "需要数组") || strstr(m, "需要字符串") ||
        strstr(m, "必须是整数数组") || strstr(m, "不能为负"))
        return "TypeError";
    if (strstr(m, "内存不足")) return "MemoryError";
    return "RuntimeError";
}
static void rt_report_abort(const char *msg) {
    const char *t = rt_abort_type(msg);
    const char *c = rt_err_code(t);
    if (g_cur_line < 1 && g_trace_n > 0) g_cur_line = g_trace_line[g_trace_n - 1];
    fprintf(stderr, "运行错误: 第%d行: %s: %s [%s]\n", g_cur_line, t, msg ? msg : "", c);
    rt_print_snippet();
    fprintf(stderr, "  为什么： %s\n", rt_diag_why(t));
    fprintf(stderr, "  修复： %s\n", rt_diag_fix(t));
    fprintf(stderr, "  文档： docs/errors.md#%s\n", c);
    rt_trace_print();
}

static void rt_throw(const char *t, const char *m) {
    int i = 0;
    const char *tt = t ? t : "Error";
    const char *mm = m ? m : "";
    while (tt[i] && i < 127) { g_err_type[i] = tt[i]; i++; }
    g_err_type[i] = '\0';
    i = 0;
    while (mm[i] && i < 511) { g_err_msg[i] = mm[i]; i++; }
    g_err_msg[i] = '\0';
    if (g_jmp_n > 0)
        longjmp(g_jmp_stack[g_jmp_n - 1], 1);
    rt_report_error();
    exit(1);
}

static void rt_throw_again(void) {
    if (g_jmp_n > 0)
        longjmp(g_jmp_stack[g_jmp_n - 1], 1);
    rt_report_error();
    exit(1);
}

static Val v_null(void) { Val v; v.t = V_NULL; v.i = 0; return v; }
static Val v_int(long long x) { Val v; v.t = V_INT; v.i = x; return v; }
static Val v_float(double x) { Val v; v.t = V_FLOAT; v.f = x; return v; }
static Val v_bool(int b) { Val v; v.t = V_BOOL; v.i = b ? 1 : 0; return v; }
static Val v_str(const char *s) { Val v; v.t = V_STR; v.s = strdup(s ? s : ""); rt_str_reg(v.s); return v; }
/* 接管一块已 malloc 的字符串缓冲并纳入 GC 登记（拼接/切分等自建缓冲路径用） */
static Val rt_str_own(char *buf) { Val v; v.t = V_STR; v.s = buf; rt_str_reg(buf); return v; }
/* v3.2：字符串字面量走驻留池（相同常量复用同一块内存；该指针不会被 rt_val_free 释放） */
static Val v_str_lit(const char *s) { Val v; v.t = V_STR; v.s = rt_intern(s); return v; }

/* v3.2：mem() / gc() —— C 侧内存统计与托管状态（ctrans 内建映射）。
   GC 为保守标记-清扫：根集合 = 代码生成的全局变量表 + 线程槽结果/闭包；
   只回收托管数组（含字典）与运行时字符串，驻留字面量、对象、FFI 句柄不回收。 */
static void gc_mark_thread_roots(void);
static void gc_mark_val(Val v);
static RtGcStr *gc_str_lookup(const char *s);
static int g_gc_tab_active;
static void gc_mark_arr(Arr *a) {
    long long k;
    if (!a || a->mark) return;
    a->mark = 1;
    for (k = 0; k < a->n; k++) gc_mark_val(a->items[k]);
}
static void gc_mark_str(const char *s) {
    RtGcStr *n;
    if (!s) return;
    /* v5.19：先查指针索引（O(1)）。表建好时查不到就说明它不是托管字符串
       （驻留常量 / 栈上临时缓冲），直接当活的不动它 —— 以前是线性扫全表，
       字符串多的程序回收退化成 O(n²)。 */
    n = gc_str_lookup(s);
    if (n) { n->mark = 1; return; }
    if (g_gc_tab_active) return;
    for (n = g_rt_str_head; n; n = n->next) {
        if (n->s == s) { n->mark = 1; return; }
    }
}
static void gc_mark_obj(Obj *o) {
    long long k;
    if (!o || o->gc_mark) return;
    o->gc_mark = 1;
    for (k = 0; k < o->n; k++) gc_mark_val(o->fs[k].v);
}
static void gc_mark_mod(Mod *m) {
    if (!m || m->gc_mark) return;
    m->gc_mark = 1;
    gc_mark_val(m->attrs);
}
static void gc_mark_fn(Fn *f) {
    int i; Val **caps;
    if (!f || f->gc_mark) return;
    f->gc_mark = 1;
    caps = (Val **)f->env;
    for (i = 0; i < f->ncap; i++)
        if (caps && caps[i]) gc_mark_val(*caps[i]);
}
static void gc_mark_val(Val v) {
    switch (v.t) {
        case V_ARR: case V_DICT: gc_mark_arr(v.a); break;
        case V_STR: gc_mark_str(v.s); break;
        case V_OBJ: gc_mark_obj(v.o); break;
        case V_MODULE: gc_mark_mod((Mod *)v.o); break;
        case V_FUNC: gc_mark_fn(v.fn); break;
        default: break;
    }
}
static Val rt_mem(void) {
    char b[640];
    snprintf(b, sizeof(b),
             "C 运行时内存: 分配 %lld 次 / 累计 %lld 字节 / 峰值 %lld 字节 / 存活数组 %lld 个 / 存活字符串 %lld 条 / 对象 %lld 个 / 闭包 %lld 个 / 模块 %lld 个 / 驻留常量 %lld 条"
             "\n  说明: 这里的存活数按分配/释放记账，容器由引用计数即时释放；gc() 只回收循环引用与解释器缓存。",
             g_rt_allocs, g_rt_bytes, g_rt_peak, g_rt_arr_n, g_rt_str_n,
             g_rt_obj_n, g_rt_fn_n, g_rt_mod_n, g_rt_intern_n);
    printf("%s\n", b);
    return v_str(b);
}
/* 读原生内存地址处的 1 字节（0..255）。配合 mem.alloc 返回的页地址，
   让上层能按原始字节扫描接收缓冲（二进制上传 / 报文分帧），不必经过文本往返。 */
static Val rt_mem_get8(Val addr) {
    if (addr.t != V_INT || addr.i == 0)
        rt_throw("FFIError", "mem_get8 的地址必须是非零整数");
    return v_int((long long)(*(const unsigned char *)(intptr_t)addr.i));
}
/* ================= v5.19：保守栈扫描 + 指针索引 =================
   问题：生成的代码把 Impor 局部变量放在 C 栈上的 Val 里，GC 原来只认全局槽，
   于是函数内的活数组/对象会被当垃圾收掉（use-after-free），代码生成器也因此
   不敢在函数循环里插回收点。

   做法：每次回收先把"当前活对象基址"建成开放寻址哈希表（key=基址），再从当前
   栈指针向上逐字扫到记录的栈顶，命中就按类型标记。保守的含义是：误判只会多留
   一点垃圾，绝不会误放活对象。寄存器里的指针用 setjmp 落到 jmp_buf（就在本帧
   栈上），扫栈时一起覆盖。

   线程：别的线程的栈扫不到（要停世界才安全），所以有线程在跑时直接跳过回收——
   宁可多占内存，也不误放。 */
typedef struct { const void *key; void *node; unsigned char kind; } GcPtrSlot;
enum { GCK_NONE = 0, GCK_ARR, GCK_STR, GCK_OBJ, GCK_FN, GCK_MOD };
static GcPtrSlot *g_gc_tab;
static size_t g_gc_tab_cap;
static size_t g_gc_tab_n;

static size_t gc_hash(const void *p, size_t cap) {
    uintptr_t x = (uintptr_t)p >> 4;
    x *= 2654435761u;
    return (size_t)(x & (uintptr_t)(cap - 1));
}
static void gc_tab_put(const void *key, void *node, unsigned char kind) {
    size_t i;
    if (!key) return;
    if ((g_gc_tab_n + 1) * 10 >= g_gc_tab_cap * 7) {       /* 装载因子 0.7 扩容 */
        size_t ncap = g_gc_tab_cap ? g_gc_tab_cap * 2 : 1024;
        GcPtrSlot *old = g_gc_tab;
        size_t oldcap = g_gc_tab_cap, k;
        g_gc_tab = (GcPtrSlot *)malloc(sizeof(GcPtrSlot) * ncap);
        if (!g_gc_tab) rt_abort("内存不足");
        memset(g_gc_tab, 0, sizeof(GcPtrSlot) * ncap);
        g_gc_tab_cap = ncap;
        g_gc_tab_n = 0;
        for (k = 0; k < oldcap; k++)
            if (old[k].kind) gc_tab_put(old[k].key, old[k].node, old[k].kind);
        free(old);
    }
    i = gc_hash(key, g_gc_tab_cap);
    while (g_gc_tab[i].kind) {
        if (g_gc_tab[i].key == key) { g_gc_tab[i].node = node; g_gc_tab[i].kind = kind; return; }
        i = (i + 1) & (g_gc_tab_cap - 1);
    }
    g_gc_tab[i].key = key;
    g_gc_tab[i].node = node;
    g_gc_tab[i].kind = kind;
    g_gc_tab_n++;
}
static int gc_tab_find(const void *key, void **node) {
    size_t i;
    if (!g_gc_tab_cap || !key) return 0;
    i = gc_hash(key, g_gc_tab_cap);
    while (g_gc_tab[i].kind) {
        if (g_gc_tab[i].key == key) {
            if (node) *node = g_gc_tab[i].node;
            return g_gc_tab[i].kind;
        }
        i = (i + 1) & (g_gc_tab_cap - 1);
    }
    return 0;
}
static RtGcStr *gc_str_lookup(const char *s) {
    void *node = NULL;
    if (!s) return NULL;
    if (gc_tab_find(s, &node) == GCK_STR) return (RtGcStr *)node;
    return NULL;
}
static void gc_tab_build(void) {
    Arr *a; RtGcStr *n; Obj *o; Mod *m; Fn *f;
    if (g_gc_tab) {
        memset(g_gc_tab, 0, sizeof(GcPtrSlot) * g_gc_tab_cap);
        g_gc_tab_n = 0;
    }
    for (a = g_rt_arr_head; a; a = a->rp_next) gc_tab_put(a, a, GCK_ARR);
    for (n = g_rt_str_head; n; n = n->next) gc_tab_put(n->s, n, GCK_STR);
    for (o = g_rt_obj_head; o; o = o->gc_next) gc_tab_put(o, o, GCK_OBJ);
    for (m = g_rt_mod_head; m; m = m->gc_next) gc_tab_put(m, m, GCK_MOD);
    for (f = g_rt_fn_head; f; f = f->gc_next) gc_tab_put(f, f, GCK_FN);
    g_gc_tab_active = 1;
}
static void gc_scan_stack(void) {
    char probe;
    uintptr_t p, lo, hi;
    if (!g_gc_stack_top) return;
    lo = (uintptr_t)&probe;
    hi = (uintptr_t)g_gc_stack_top;
    if (hi <= lo) return;
    lo &= ~(uintptr_t)(sizeof(void *) - 1);
    for (p = lo; p + sizeof(void *) <= hi; p += sizeof(void *)) {
        void *cand = *(void **)p;
        void *node = NULL;
        int kind;
        if (!cand) continue;
        kind = gc_tab_find(cand, &node);
        if (!kind) continue;
        switch (kind) {
            case GCK_ARR: gc_mark_arr((Arr *)node); break;
            case GCK_STR: ((RtGcStr *)node)->mark = 1; break;
            case GCK_OBJ: gc_mark_obj((Obj *)node); break;
            case GCK_MOD: gc_mark_mod((Mod *)node); break;
            case GCK_FN:  gc_mark_fn((Fn *)node); break;
            default: break;
        }
    }
}

static Val rt_gc_impl(int verbose) {
    Arr *a; RtGcStr *n; Obj *o; Mod *m; Fn *f;
    long long freed_arr = 0, freed_str = 0, freed_obj = 0, freed_fn = 0, freed_mod = 0;
    int i;
    jmp_buf gc_jb;
    /* 有别的线程在跑：它们的 C 栈扫不到，收了一定会误放活对象。直接放弃这次回收。 */
    if (rt_threads_busy()) {
        g_rt_alloc_since = 0;   /* 别让检查点每轮都重试，攒够下一轮水位再来 */
        return v_int(0);
    }
    /* 把 callee-saved 寄存器落到本帧的 jmp_buf 上，扫栈时一并覆盖 */
    setjmp(gc_jb);
    gc_note_stack();
    rt_lock_mem();
    for (a = g_rt_arr_head; a; a = a->rp_next) a->mark = 0;
    for (n = g_rt_str_head; n; n = n->next) n->mark = 0;
    for (o = g_rt_obj_head; o; o = o->gc_next) o->gc_mark = 0;
    for (m = g_rt_mod_head; m; m = m->gc_next) m->gc_mark = 0;
    for (f = g_rt_fn_head; f; f = f->gc_next) f->gc_mark = 0;
    gc_tab_build();                 /* 先建索引：标记字符串从 O(n) 降到 O(1) */
    if (g_rt_gc_roots) {
        for (i = 0; i < g_rt_gc_roots_n; i++)
            if (g_rt_gc_roots[i]) gc_mark_val(*g_rt_gc_roots[i]);
    }
    gc_mark_thread_roots();
    gc_scan_stack();                /* 局部变量（含寄存器溢出）从这里进来 */
    rt_unlock_mem();

    rt_lock_mem();
    a = g_rt_arr_head;
    while (a) {
        Arr *nx = a->rp_next;
        if (!a->mark) {
            /* 已持有 rt_lock_mem：这里内联摘链，不调 rt_arr_unreg（它会重复加锁自死锁） */
            if (a->rp_prev) a->rp_prev->rp_next = a->rp_next;
            else if (g_rt_arr_head == a) g_rt_arr_head = a->rp_next;
            if (a->rp_next) a->rp_next->rp_prev = a->rp_prev;
            if (g_rt_arr_n > 0) g_rt_arr_n--;
            rt_note_free((long long)(sizeof(Arr) + sizeof(Val) * (size_t)a->cap));
            free(a->items); free(a);
            freed_arr++;
        }
        a = nx;
    }
    n = g_rt_str_head;
    while (n) {
        RtGcStr *nx = n->next;
        if (!n->mark) {
            sh_erase(n->s);
            free(n->s);
            if (n->prev) n->prev->next = n->next;
            else if (g_rt_str_head == n) g_rt_str_head = n->next;
            if (n->next) n->next->prev = n->prev;
            if (g_rt_str_n > 0) g_rt_str_n--;
            free(n);
            freed_str++;
        }
        n = nx;
    }
    o = g_rt_obj_head;
    while (o) {
        Obj *nx = o->gc_next;
        if (!o->gc_mark) {
            if (o->gc_prev) o->gc_prev->gc_next = o->gc_next;
            else if (g_rt_obj_head == o) g_rt_obj_head = o->gc_next;
            if (o->gc_next) o->gc_next->gc_prev = o->gc_prev;
            if (g_rt_obj_n > 0) g_rt_obj_n--;
            for (int k = 0; k < o->n; k++) free(o->fs[k].name);
            free(o->fs); free(o);
            freed_obj++;
        }
        o = nx;
    }
    m = g_rt_mod_head;
    while (m) {
        Mod *nx = m->gc_next;
        if (!m->gc_mark) {
            if (m->gc_prev) m->gc_prev->gc_next = m->gc_next;
            else if (g_rt_mod_head == m) g_rt_mod_head = m->gc_next;
            if (m->gc_next) m->gc_next->gc_prev = m->gc_prev;
            if (g_rt_mod_n > 0) g_rt_mod_n--;
            free(m);
            freed_mod++;
        }
        m = nx;
    }
    f = g_rt_fn_head;
    while (f) {
        Fn *nx = f->gc_next;
        if (!f->gc_mark) {
            if (f->gc_prev) f->gc_prev->gc_next = f->gc_next;
            else if (g_rt_fn_head == f) g_rt_fn_head = f->gc_next;
            if (f->gc_next) f->gc_next->gc_prev = f->gc_prev;
            if (g_rt_fn_n > 0) g_rt_fn_n--;
            free(f->env); free(f);
            freed_fn++;
        }
        f = nx;
    }
    rt_unlock_mem();
    g_gc_tab_active = 0;    /* 表里的地址已经失效（清扫过了），别留着急用 */
    {
        long long freed = freed_arr + freed_str + freed_obj + freed_fn + freed_mod;
        g_rt_since_gc = 0;
        g_rt_alloc_since = 0;
        g_rt_collections++;
        g_rt_last_freed = freed;
        g_rt_freed_total += freed;
        if (verbose) {
            printf("gc(): 回收数组 %lld / 字符串 %lld / 对象 %lld / 闭包 %lld / 模块 %lld，存活数组 %lld / 字符串 %lld / 对象 %lld / 闭包 %lld / 模块 %lld\n",
                   freed_arr, freed_str, freed_obj, freed_fn, freed_mod,
                   g_rt_arr_n, g_rt_str_n, g_rt_obj_n, g_rt_fn_n, g_rt_mod_n);
        }
        return v_int(freed);
    }
}

static Val rt_gc(void) { return rt_gc_impl(1); }

/* 自动回收的检查点：由代码生成器在循环体开头发出（仅当程序里出现过 autogc）。
   这里不打印，回收过程对脚本静默。 */
static void rt_gc_tick(void) {
    rt_gc_impl(0);
}
/* 循环体里的回收检查点：常态下只是两次比较，不进函数（-O0 也便宜）。
   5.17.6：除了分配次数，也看「上次回收以来分配了多少字节」——大字符串循环
   以前因为计数器只走了零头、永远到不了阈值，峰值能堆到几百 MB。 */
#define rt_gc_maybe() do { \
        if (g_rt_auto && (g_rt_since_gc >= g_rt_auto_thr \
                          || g_rt_alloc_since >= g_rt_auto_bytes)) rt_gc_tick(); \
    } while (0)
static Val v_arr(void) { Val v; v.t = V_ARR; v.a = NULL; return v; }
static Val v_obj(Obj *o) { Val v; v.t = V_OBJ; v.o = o; return v; }
/* v4.2：字典复用 Arr 存储，items 按 [key0, val0, key1, val1, ...] 成对排列 */
static Val v_dict(void) { Val v; v.t = V_DICT; v.a = NULL; return v; }
/* v4.2：一等函数值（闭包） */
static Val v_fn(Fn *f) { Val v; v.t = V_FUNC; v.fn = f; return v; }
/* 5.17.13：局部变量槽改从 bump 池切。盒子本来就不单独释放（与原 malloc 版同形泄露），
   省掉每次调用的 malloc 头开销；递归里一次调用 1 个盒子，fib(30) 约 270 万次。 */
#define RT_BOX_CHUNK 65536
static Val *g_box_pool = NULL;
static long g_box_left = 0;
static Val *rt_box_new(Val v) {
    if (g_box_left <= 0) {
        g_box_pool = (Val *)malloc(sizeof(Val) * (size_t)RT_BOX_CHUNK);
        if (!g_box_pool) rt_abort("内存不足");
        g_box_left = RT_BOX_CHUNK;
    }
    {
        Val *b = g_box_pool++;
        g_box_left--;
        *b = v;
        return b;
    }
}
/* 5.17.5：局部变量槽的懒装箱写入。函数序言只能把它们置 NULL，
   第一次真正赋值时才 malloc —— asm 块的 `set x, rax` 走这里。 */
static void rt_box_set(Val **slot, Val v) {
    if (!slot) return;
    if (!*slot) *slot = rt_box_new(v_null());
    **slot = v;
}
/* 5.17.5：asm 块的真机器码路径。
   编译器（imporc.impor 的 gen_asm）把每条指令编成 x64 字节，变量统一走 int64
   槽数组；这里的序言把 C 传进来的槽指针搬进 r10，之后 [r10+disp32] 就是变量。
   Windows x64 第一实参在 rcx，SysV 在 rdi。 */
static double rt_num(Val v);
static long long rt_asm_i64(Val v) {
    switch (v.t) {
        case V_INT: return v.i;
        case V_FLOAT: return (long long)v.f;
        case V_BOOL: return v.i ? 1 : 0;
        case V_NULL: return 0;
        default: return (long long)rt_num(v);
    }
}
static void rt_asm_run(const unsigned char *code, int n, long long *slots) {
    if (n <= 0) return;
    {
        static const unsigned char pro[6] =
#ifdef _WIN32
            { 0x49, 0x89, 0xCA, 0x53, 0x56, 0x57 };   /* mov r10, rcx; push rbx,rsi,rdi */
#else
            { 0x49, 0x89, 0xFA, 0x53, 0x56, 0x57 };   /* mov r10, rdi; push rbx,rsi,rdi */
#endif
        size_t total = (size_t)n + 6 + 64;
#ifdef _WIN32
        unsigned char *mem = (unsigned char *)VirtualAlloc(NULL, total, MEM_COMMIT | MEM_RESERVE,
                                                          PAGE_EXECUTE_READWRITE);
#else
        unsigned char *mem = (unsigned char *)mmap(NULL, total, PROT_READ | PROT_WRITE | PROT_EXEC,
                                                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mem == MAP_FAILED) mem = NULL;
#endif
        if (!mem) rt_abort("asm: 无法申请可执行内存");
        memcpy(mem, pro, 6);
        memcpy(mem + 6, code, (size_t)n);
#ifdef _WIN32
        FlushInstructionCache(GetCurrentProcess(), mem, total);
#endif
        ((void (*)(long long *))mem)(slots);
#ifdef _WIN32
        VirtualFree(mem, 0, MEM_RELEASE);
#else
        munmap(mem, total);
#endif
    }
}
static Fn *rt_fn_alloc(FnCode code, void *env, int ncap, const char *name, int arity) {
    Fn *f = (Fn *)malloc(sizeof(Fn));
    if (!f) rt_abort("内存不足");
    f->code = code; f->env = env; f->ncap = ncap;
    f->name = name ? name : "<函数>"; f->arity = arity;
    rt_fn_reg(f);
    return f;
}
static Val rt_fn_new(FnCode code, Val **caps, int ncap, const char *name, int arity) {
    Val **env = NULL;
    int i;
    if (ncap > 0) {
        env = (Val **)malloc(sizeof(Val *) * (size_t)ncap);
        if (!env) rt_abort("内存不足");
        for (i = 0; i < ncap; i++) env[i] = caps[i];
    }
    return v_fn(rt_fn_alloc(code, env, ncap, name, arity));
}
/* 5.17.6：匿名函数就地造闭包——表达式位置没法先摆数组，
   所以直接把被捕获的盒子（Val*）用变参递进来，由这里组 env。 */
static Val rt_fn_mk(FnCode code, int arity, const char *name, int ncap, ...) {
    Val **env = NULL;
    int i;
    if (ncap > 0) {
        va_list ap;
        env = (Val **)malloc(sizeof(Val *) * (size_t)ncap);
        if (!env) rt_abort("内存不足");
        va_start(ap, ncap);
        for (i = 0; i < ncap; i++) env[i] = va_arg(ap, Val *);
        va_end(ap);
    }
    return rt_fn_new(code, env, ncap, name, arity);
}
static Val rt_call(Val fv, Val *args, int n) {
    if (fv.t != V_FUNC || !fv.fn)
        rt_throw("TypeError", "这个值不是函数，不能调用");
    if (n != fv.fn->arity)
        rt_throw("TypeError", "函数参数个数不匹配");
    return fv.fn->code(fv.fn->env, args);
}

static int rt_truth(Val v) {
    switch (v.t) {
        case V_NULL: return 0;
        case V_INT: return v.i != 0;
        case V_FLOAT: return v.f != 0.0;
        case V_STR: return v.s != NULL && v.s[0] != '\0';
        case V_BOOL: return v.i != 0;
        case V_ARR: return v.a != NULL && v.a->n > 0;
        case V_OBJ: return v.o != NULL;
        case V_DICT: return v.a != NULL && v.a->n > 0;
        case V_FUNC: return v.fn != NULL;
        case V_MODULE: return v.o != NULL;
    }
    return 0;
}

static int rt_isnum(Val v) { return v.t == V_INT || v.t == V_FLOAT || v.t == V_BOOL; }
static double rt_num(Val v) {
    if (v.t == V_INT) return (double)v.i;
    if (v.t == V_FLOAT) return v.f;
    if (v.t == V_BOOL) return (double)v.i;
    if (v.t == V_STR && v.s) return atof(v.s);
    return 0;
}
/* 精确整数相等：V_INT / V_BOOL 直接比 64 位整数，绝不经过 double。
   以前这里一律 rt_num()（转 double），有两个后果：
     1. > 2^53 的两个不同整数会被舍入成同一个 double，判成相等（静默算错）；
     2. tcc 0.9.27 在 `(double)long long` 上会算错：同一个值跟自己比都不等。
        k10 的门描述符 35903452693987327 撞的就是这一条。
   Impor 的 int 是精确 int64，比较也必须精确。 */
static int rt_num_eq_exact(Val a, Val b) {
    if (a.t == V_INT && b.t == V_INT) return a.i == b.i;
    if ((a.t == V_INT || a.t == V_BOOL) && (b.t == V_INT || b.t == V_BOOL)) {
        long long x = (a.t == V_BOOL) ? (a.i ? 1 : 0) : a.i;
        long long y = (b.t == V_BOOL) ? (b.i ? 1 : 0) : b.i;
        return x == y;
    }
    return rt_num(a) == rt_num(b);
}
static long long rt_int(Val v) {
    if (v.t == V_INT) return v.i;
    if (v.t == V_FLOAT) return (long long)v.f;
    if (v.t == V_BOOL) return v.i;
    if (v.t == V_STR && v.s) return atoll(v.s);
    return 0;
}
static const char *rt_str_of(Val v) { return v.t == V_STR && v.s ? v.s : ""; }
/* patch8：Python 的浮点 % 结果符号跟随除数，C 的 fmod 跟随被除数，必须校正 */
static double rt_fmod_py(double a, double b) {
    double r = fmod(a, b);
    if (r != 0.0 && ((r < 0.0) != (b < 0.0))) r += b;
    return r;
}

/* ================= v3.3：UTF-8 字符语义 + int64 溢出检测 ================ */
/* 字符数：按 UTF-8 编码单元计数，与解释器 len("你好")==2 对齐 */
static long long rt_u8len(const char *s) {
    long long n = 0;
    const unsigned char *p;
    if (!s) return 0;
    /* 5.18.5：纯 ASCII 快路径。绝大多数字符串（标识符、路径、英文文本）全是 ASCII，
       此时字符数就等于字节数：先用 strlen 拿字节数（libc 是向量化的），再按 8 字节一组
       查最高位。发现任何高位字节就退回原来的逐字节数法，结果完全一致。 */
    {
        size_t nb = strlen(s);
        size_t i = 0;
        int ascii = 1;
        for (; i + 8 <= nb; i += 8) {
            unsigned long long w;
            memcpy(&w, s + i, 8);
            if (w & 0x8080808080808080ULL) { ascii = 0; break; }
        }
        if (ascii) {
            for (; i < nb; i++)
                if ((unsigned char)s[i] & 0x80) { ascii = 0; break; }
        }
        if (ascii) return (long long)nb;
    }
    for (p = (const unsigned char *)s; *p; p++) {
        if ((*p & 0xC0) != 0x80) n++;
    }
    return n;
}

/* 字符串前缀的字符数（find 返回字符下标而非字节偏移） */
static long long rt_u8len_prefix(const char *s, const char *end) {
    long long n = 0;
    const unsigned char *p;
    if (!s || !end || end < s) return 0;
    for (p = (const unsigned char *)s; p < (const unsigned char *)end; p++)
        if ((*p & 0xC0) != 0x80) n++;
    return n;
}

static const char *rt_u8_at(const char *s, long long idx, size_t *clen) {
    long long n = 0;
    const unsigned char *p;
    *clen = 0;
    if (!s || idx < 0) return NULL;
    p = (const unsigned char *)s;
    while (*p && n < idx) {
        /* 跳过本字符所有续字节 */
        unsigned char c = *p;
        long long w = 1;
        if (c >= 0xF0) w = 4; else if (c >= 0xE0) w = 3; else if (c >= 0xC0) w = 2;
        p += w;
        n++;
    }
    if (!*p) return NULL;
    {
        unsigned char c = *p;
        size_t w = 1;
        if (c >= 0xF0) w = 4; else if (c >= 0xE0) w = 3; else if (c >= 0xC0) w = 2;
        while (w > 1 && (p[w - 1] & 0xC0) != 0x80) w--;
        *clen = w;
    }
    return (const char *)p;
}

/* 顺序切片缓存：strcut(src, i, i+1) 在扫描器里按 i 递增调用，
   若每次都从头 rt_u8_at() 会把 86KB 自举种子变成 O(n^2)。
   这里缓存"同一字符串上一次的字符下标 → 字节偏移"，顺序访问退化为 O(1)。
   5.18.6：旧版只有 1 个槽位。编译器在 gsrc / 当前 token / 生成的 C 之间交替切片，
   每切一刀都要重置缓存（strlen + rt_u8len 两遍全串扫描）再加 O(i) 往前走，
   于是整份源码按字符切一遍就是 O(n²)——800 条语句就要 1 秒。
   现在开 8 个槽位（LRU 覆盖），槽位里顺便记下「纯 ASCII」标记：
   ASCII 串的字符下标就是字节偏移，直接返回，不再逐字节前进。 */
#define RT_U8C_SLOTS 16
#define RT_U8C_BIG 8
#define RT_U8C_BIGLEN 2048
typedef struct RtU8cSlot {
    const char *s;
    size_t blen;
    long long n;
    long long idx;
    size_t off;
    int ascii;
    unsigned char first, last;
    unsigned long tick;
} RtU8cSlot;
static RtU8cSlot rt_u8c_tab[RT_U8C_SLOTS];
static RtU8cSlot rt_u8c_big[RT_U8C_BIG];
static unsigned long rt_u8c_tick = 0;

static void rt_u8c_fill(RtU8cSlot *e, const char *s, size_t blen) {
    size_t i;
    e->s = s; e->idx = 0; e->off = 0; e->ascii = 1; e->n = 0;
    e->tick = ++rt_u8c_tick;
    e->blen = blen;
    if (!s) { e->first = 0; e->last = 0; return; }
    e->first = blen ? (unsigned char)s[0] : 0;
    e->last = blen ? (unsigned char)s[blen - 1] : 0;
    for (i = 0; i < blen; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((c & 0xC0) != 0x80) e->n++;
        if (c & 0x80) e->ascii = 0;
    }
}

/* 在给定分区里按（指针 + 首尾字节）找缓存；命中就刷新 LRU 时间戳 */
static RtU8cSlot *rt_u8c_hit(RtU8cSlot *tab, int cnt, const char *s) {
    int i;
    for (i = 0; i < cnt; i++) {
        RtU8cSlot *e = &tab[i];
        if (e->s == s && (e->blen == 0 ||
            ((unsigned char)s[0] == e->first && (unsigned char)s[e->blen - 1] == e->last))) {
            e->tick = ++rt_u8c_tick;
            return e;
        }
    }
    return NULL;
}

/* 5.18.8：大串（> 2KB）单独一个分区。
   以前只有一张 8 槽表，编译器在大源码、token、生成的 C 之间交替切片，
   每次大串被挤出去都要重扫一遍全串（strlen + 逐字节），实测 330KB 串
   交错切片是 70 秒 / 11 万次；分区后大串常驻，切片回到 O(1)。 */
static RtU8cSlot *rt_u8c_slot(const char *s) {
    RtU8cSlot *e;
    int i, lru;
    size_t bl;
    if (!s) { rt_u8c_fill(&rt_u8c_tab[0], s, 0); return &rt_u8c_tab[0]; }
    e = rt_u8c_hit(rt_u8c_big, RT_U8C_BIG, s);
    if (e) return e;
    e = rt_u8c_hit(rt_u8c_tab, RT_U8C_SLOTS, s);
    if (e) return e;
    bl = strlen(s);
    if (bl > RT_U8C_BIGLEN) {
        lru = 0;
        for (i = 0; i < RT_U8C_BIG; i++) if (rt_u8c_big[lru].tick > rt_u8c_big[i].tick) lru = i;
        rt_u8c_fill(&rt_u8c_big[lru], s, bl);
        return &rt_u8c_big[lru];
    }
    lru = 0;
    for (i = 0; i < RT_U8C_SLOTS; i++) if (rt_u8c_tab[lru].tick > rt_u8c_tab[i].tick) lru = i;
    rt_u8c_fill(&rt_u8c_tab[lru], s, bl);
    return &rt_u8c_tab[lru];
}

static size_t rt_u8c_at_slot(RtU8cSlot *e, long long idx) {
    if (idx <= 0) return 0;
    if (idx > e->n) idx = e->n;
    if (e->ascii) return (size_t)idx;          /* ASCII：下标就是字节偏移 */
    if (idx < e->idx) {
        /* 5.18.9：往回走用「跳回续字节」而不是从头重扫。
           旧版 idx 变小就 off=0/idx=0 重新逐字前进，于是扫描器每取一个 token
           （strcut(gsrc, st, gpos)，st 比游标小）都要从 0 走到 st——整份源码
           编译下来就是 O(n²)，7459 行要 170 秒。UTF-8 每个字符的起始字节一定
           不是 10xxxxxx，所以往后退一格再吃掉续字节就能精确落到字符边界。 */
        while (e->idx > idx && e->off > 0) {
            e->off--;
            while (e->off > 0 && (((unsigned char)e->s[e->off]) & 0xC0) == 0x80) e->off--;
            e->idx--;
        }
        return e->off;
    }
    while (e->idx < idx && e->off < e->blen) {
        unsigned char c = (unsigned char)e->s[e->off];
        size_t w = 1;
        if (c >= 0xF0) w = 4; else if (c >= 0xE0) w = 3; else if (c >= 0xC0) w = 2;
        e->off += w;
        e->idx++;
    }
    if (e->off > e->blen) e->off = e->blen;
    return e->off;
}

static size_t rt_u8c_at(const char *s, long long idx) {
    if (!s) return 0;
    return rt_u8c_at_slot(rt_u8c_slot(s), idx);
}

/* 64 位有符号整数溢出检测（与解释器 Python 任意整数不同：C 侧溢出时报错）
 * 4.7：加 inline 与 __builtin_expect —— 溢出是异常路径，正常路径必须能被
 * 内联进循环且分支高度可预测，否则 1e8 级循环会为“可能的溢出”多付 30%+。 */
static inline long long rt_ck_add(long long a, long long b) {
    if (__builtin_expect(b > 0 ? a > LLONG_MAX - b : a < LLONG_MIN - b, 0))
        rt_abort("整数溢出：超出 64 位有符号整数范围（加法）");
    return a + b;
}
static inline long long rt_ck_sub(long long a, long long b) {
    if (__builtin_expect(b < 0 ? a > LLONG_MAX + b : a < LLONG_MIN + b, 0))
        rt_abort("整数溢出：超出 64 位有符号整数范围（减法）");
    return a - b;
}
/* 5.18：取模的裸 int64 版本。语义与 rt_mod 的整数分支逐字一致：
 * 除零抛 ZeroDivisionError（同一句文案），负数按 Python 口径取正模。 */
static inline long long rt_ck_mod(long long a, long long d) {
    if (d == 0) rt_throw("ZeroDivisionError", "integer modulo by zero");
    long long r = a % d;
    if (r != 0 && ((r < 0) != (d < 0))) r += d;
    return r;
}
static inline long long rt_ck_mul(long long a, long long b) {
    if (a == 0 || b == 0) return 0;
    if (a == -1 && b == LLONG_MIN) rt_abort("整数溢出：超出 64 位有符号整数范围（乘法）");
    if (b == -1 && a == LLONG_MIN) rt_abort("整数溢出：超出 64 位有符号整数范围（乘法）");
    if (a > 0) {
        if (b > 0) { if (a > LLONG_MAX / b) rt_abort("整数溢出：超出 64 位有符号整数范围（乘法）"); }
        else { if (b < LLONG_MIN / a) rt_abort("整数溢出：超出 64 位有符号整数范围（乘法）"); }
    } else {
        if (b > 0) { if (a < LLONG_MIN / b) rt_abort("整数溢出：超出 64 位有符号整数范围（乘法）"); }
        else { if (b < LLONG_MAX / a) rt_abort("整数溢出：超出 64 位有符号整数范围（乘法）"); }
    }
    return a * b;
}

/*/* patch8：浮点打印按 Python repr 的口径（最短可往返 + 指数两位 + 整数补 .0）。
 * 旧实现是 snprintf("%.12g")：0.1+0.2 会打成 0.3（丢精度），1e16 打成 1e+016，
 * 与解释器不一致——对拍 c30_float_repr 就是这么挂的。
 * 三条坑（都实测过）：
 *  1) 不能用 %.*f 出定点结果：MSVCRT 的 %f 末位会错（-698301.6521509961 -> …962）；
 *  2) 不能用 powl：本机 MinGW 没有 powl 实现（隐式声明，调用得到垃圾值）；
 *  3) 不能用 %.0e 取数量级：它会先舍入到 1 位（952510.2 -> 1e+006，多一位）。
 * 所以：数量级取 %.17e 的指数；位数用 %.*e 的最短可往返，再对末位做 ±1 邻位微调，
 * 用 long double 手工乘 10 的幂挑出离真值最近的那个。 */
/*/* patch8：浮点打印按 Python repr 的口径（最短可往返 + 指数两位 + 整数补 .0）。
 * 旧实现是 snprintf("%.12g")：0.1+0.2 会打成 0.3（丢精度），1e16 打成 1e+016，
 * 与解释器不一致——对拍 c30_float_repr 就是这么挂的。
 * 实测踩过的坑（都别再用）：
 *  1) %.*f 的末位会错（MSVCRT）：-698301.6521509961 被打成 …962；
 *  2) powl 在本机 MinGW 没有实现（隐式声明，调用拿到垃圾值），long double 运算也不可靠；
 *  3) tcc 的 win32 运行库没有 strtoll；
 *  4) %.0e 会先舍入到 1 位（952510.2 直接变 1e+006，数量级多一位）。
 * 现在的做法：一次 "%.20e" 取 21 位（前 17 位是准的，后几位当保护位），
 * 自己在十进制串上做第 p 位的四舍五入，再用 strtod 校验能否还原同一个 double，
 * 第一个能还原的 p 就是 Python 的最短位数。全程只依赖 snprintf/strtod。 */
static void rt_fmt_double(double d, char *buf, size_t n) {
    char full[96];
    char digits[28];
    char cand[64];
    int p, exp10 = 0, neg = 0, dlen = 0;
    size_t dn = 0, k = 0, i;
    if (d != d) { snprintf(buf, n, "nan"); return; }
    if (d == 0.0) { snprintf(buf, n, (1.0 / d < 0) ? "-0.0" : "0.0"); return; }
    if (d > 1.7976931348623157e308) { snprintf(buf, n, "inf"); return; }
    if (d < -1.7976931348623157e308) { snprintf(buf, n, "-inf"); return; }
    if (d < 0) { neg = 1; d = -d; }
    snprintf(full, sizeof full, "%.20e", d);          /* 例如 9.52510211185840190e+005 */
    {
        char *e = strchr(full, 'e');
        exp10 = e ? (int)atoi(e + 1) : 0;             /* atoi 在 tcc 里可用 */
        if (e) *e = 0;
        for (const char *q = full; *q; q++) {
            if (*q == '-' || *q == '+') continue;
            if (*q == '.') continue;
            if (dlen + 2 < (int)sizeof digits) digits[dlen++] = *q;
        }
        digits[dlen] = 0;
    }
    for (p = 1; p <= 17; p++) {
        char tdig[28];
        int carry, j;
        memcpy(tdig, digits, (size_t)p);
        tdig[p] = 0;
        carry = (digits[p] >= '5');
        j = p - 1;
        while (carry && j >= 0) {
            if (tdig[j] == '9') { tdig[j] = '0'; j--; }
            else { tdig[j] = (char)(tdig[j] + 1); carry = 0; }
        }
        if (carry) {                                  /* 999… -> 1000…：数量级 +1 */
            tdig[0] = '1';
            for (j = 1; j < p; j++) tdig[j] = '0';
            exp10 += 1;
        }
        /* 组串校验往返 */
        {
            size_t m = 0;
            if (neg) cand[m++] = '-';
            cand[m++] = tdig[0];
            if (p > 1) {
                cand[m++] = '.';
                for (j = 1; j < p; j++) cand[m++] = tdig[j];
            }
            snprintf(cand + m, sizeof cand - m, "e%c%02d", exp10 < 0 ? '-' : '+',
                     exp10 < 0 ? -exp10 : exp10);
        }
        if (strtod(cand, NULL) == (neg ? -d : d)) {
            /* 去掉尾部多余的 0（最短表示不含它们）；全 0 时保留一位 */
            dn = (size_t)p;
            while (dn > 1 && tdig[dn - 1] == '0') dn--;
            memcpy(digits, tdig, dn);
            digits[dn] = 0;
            break;
        }
        if (carry) exp10 -= 1;                        /* 这次进位没成，还原指数 */
    }
    if (p > 17) { snprintf(buf, n, "%.17e", neg ? -d : d); return; }
    if (neg && k + 1 < n) buf[k++] = '-';
    if (exp10 < -4 || exp10 >= 16) {
        if (k + 1 < n) buf[k++] = digits[0];
        if (dn > 1) {
            if (k + 1 < n) buf[k++] = '.';
            for (i = 1; i < dn; i++) if (k + 1 < n) buf[k++] = digits[i];
        }
        if (k + 4 < n)
            k += snprintf(buf + k, n - k, "e%c%02d", exp10 < 0 ? '-' : '+',
                          exp10 < 0 ? -exp10 : exp10);
    } else if (exp10 >= 0) {
        size_t ip = (size_t)(exp10 + 1);
        for (i = 0; i < ip; i++) {
            if (k + 1 < n) buf[k++] = (i < dn) ? digits[i] : '0';
        }
        if (k + 1 < n) buf[k++] = '.';
        if (dn > ip) {
            for (i = ip; i < dn; i++) if (k + 1 < n) buf[k++] = digits[i];
        } else {
            if (k + 1 < n) buf[k++] = '0';
        }
    } else {
        if (k + 1 < n) buf[k++] = '0';
        if (k + 1 < n) buf[k++] = '.';
        for (i = 0; i < (size_t)(-exp10 - 1); i++) if (k + 1 < n) buf[k++] = '0';
        for (i = 0; i < dn; i++) if (k + 1 < n) buf[k++] = digits[i];
    }
    if (k >= n) k = n - 1;
    buf[k] = 0;
    if (!strchr(buf, 'e')) {
        char *dot = strchr(buf, '.');
        if (dot) {
            char *end = buf + strlen(buf) - 1;
            while (end > dot + 1 && *end == '0') *end-- = 0;
        } else {
            size_t m2 = strlen(buf);
            if (m2 + 2 < n) { buf[m2] = '.'; buf[m2 + 1] = '0'; buf[m2 + 2] = 0; }
        }
    }
}

/* 数值格式化（对齐 Impor str()：整数 float 显示 .0） */
static void rt_fmt_num(Val v, char *buf, size_t n) {
    if (v.t == V_FLOAT) {
        rt_fmt_double(v.f, buf, n);
    } else {
        snprintf(buf, n, "%lld", v.i);
    }
}

/* 嵌套容器里的字符串需要 repr（带引号），顶层 print 仍用 tostr */
static Val rt_repr(Val v);

static Val rt_tostr(Val v) {
    char buf[80];    switch (v.t) {
        case V_NULL: return v_str("None");
        case V_INT: snprintf(buf, sizeof(buf), "%lld", v.i); return v_str(buf);
        case V_FLOAT: rt_fmt_num(v, buf, sizeof(buf)); return v_str(buf);
        case V_STR: return v_str(v.s ? v.s : "");
        case V_BOOL: return v_str(v.i ? "True" : "False");
        case V_FUNC: return v_str(v.fn && v.fn->name ? v.fn->name : "<函数>");
        case V_MODULE: {
            Mod *m = (Mod *)v.o;
            char buf[160];
            snprintf(buf, sizeof(buf), "<Impor 模块 %s>", m && m->name ? m->name : "?");
            return v_str(buf);
        }
        case V_OBJ: {
            char cbuf[160];
            if (rt_obj_disp(v.o, cbuf, sizeof(cbuf))) return v_str(cbuf);
            if (v.o && v.o->cls_id >= 0 && v.o->cls_id < g_cls_n && g_cls_tab[v.o->cls_id]) {
                char buf[160];
                snprintf(buf, sizeof(buf), "<%s 实例>", g_cls_tab[v.o->cls_id]->name);
                return v_str(buf);
            }
            return v_str("<对象>");
        }
        case V_ARR: {
            size_t cap = (v.a ? (size_t)v.a->n : 0) * 8 + 16, n = 0;
            char *b = (char *)malloc(cap + 1);
            if (!b) rt_abort("内存不足");
            b[n++] = '[';
            if (v.a) {
                for (long long k = 0; k < v.a->n; k++) {
                    if (k) { b[n++] = ','; b[n++] = ' '; }
                    Val e = rt_repr(v.a->items[k]);
                    size_t el = strlen(e.s ? e.s : "");
                    if (n + el + 2 > cap) {
                        cap = (cap + el + 16) * 2;
                        b = (char *)realloc(b, cap + 1);
                        if (!b) rt_abort("内存不足");
                    }
                    memcpy(b + n, e.s ? e.s : "", el); n += el;
                    rt_str_unreg(e.s); free(e.s);
                }
            }
            b[n++] = ']';
            b[n] = '\0';
            Val r = v_str(b);
            free(b);
            return r;
        }
        case V_DICT: {
            size_t cap = (v.a ? (size_t)(v.a->n + 1) / 2 : 0) * 12 + 16, n = 0;
            char *b = (char *)malloc(cap + 1);
            if (!b) rt_abort("内存不足");
            b[n++] = '{';
            if (v.a) {
                for (long long k = 0; k + 1 < v.a->n; k += 2) {
                    Val ks = rt_repr(v.a->items[k]);
                    Val vs = rt_repr(v.a->items[k + 1]);
                    size_t kl = strlen(ks.s ? ks.s : ""), vl = strlen(vs.s ? vs.s : "");
                    if (n + kl + vl + 8 > cap) {
                        cap = (cap + kl + vl + 16) * 2;
                        b = (char *)realloc(b, cap + 1);
                        if (!b) rt_abort("内存不足");
                    }
                    if (k) { b[n++] = ','; b[n++] = ' '; }
                    memcpy(b + n, ks.s ? ks.s : "", kl); n += kl;
                    b[n++] = ':'; b[n++] = ' ';
                    memcpy(b + n, vs.s ? vs.s : "", vl); n += vl;
                    rt_str_unreg(ks.s); free(ks.s);
                    rt_str_unreg(vs.s); free(vs.s);
                }
            }
            b[n++] = '}';
            b[n] = '\0';
            Val r = v_str(b);
            free(b);
            return r;
        }
    }
    return v_str("");
}

static Arr *arr_new(long long cap);
static void arr_push(Arr *a, Val v);
static Val rt_str_share(const char *s);   /* 5.18.14：短串缓存要在 rt_add 里用，先声明 */


/* 5.18.14：短串缓存（词法 token 与小拼接的「免分配」快路径）。
   词法器每取一个 token 就切一次字符串（一次自举约 10 万次），生成的 C 里
   又有成千上万次小拼接（"if (" + cond + ")"），每次都要 malloc + 哈希登记 +
   加锁，代价远大于那几个字节的搬运。
   这里把「字节数 <= 24」的结果放进一张常驻缓存：命中直接返回共享串（不分配、
   不登记、不进 GC 链表）；未命中才分配，并且只分配一次——之后的相同内容都命中。
   缓存有上限（4 万条），超出后退化成原来的 malloc 路径，行为完全不受影响。
   语义不变：字符串不可变、按内容比较，共享同一个缓冲区对调用方不可见。 */
#define RT_SSC_MAXLEN 24
#define RT_SSC_SLOTS 32768
#define RT_SSC_CAP 40960
typedef struct { char *s; unsigned int h; unsigned short len; } RtSscEnt;
static RtSscEnt g_rt_ssc[RT_SSC_SLOTS];
static int g_rt_ssc_n = 0;
static const char *rt_ssc_get(const char *p, size_t n) {
    unsigned int h = 2166136261u, idx;
    size_t k, probe;
    if (!p || n == 0 || n > RT_SSC_MAXLEN) return NULL;
    for (k = 0; k < n; k++) { h ^= (unsigned char)p[k]; h *= 16777619u; }
    idx = h & (RT_SSC_SLOTS - 1);
    for (probe = 0; probe < 64; probe++) {
        RtSscEnt *e = &g_rt_ssc[(idx + probe) & (RT_SSC_SLOTS - 1)];
        if (!e->s) {
            char *nb;
            if (g_rt_ssc_n >= RT_SSC_CAP) return NULL;
            nb = (char *)malloc(n + 1);
            if (!nb) return NULL;
            memcpy(nb, p, n);
            nb[n] = '\0';
            e->s = nb;
            e->h = h;
            e->len = (unsigned short)n;
            g_rt_ssc_n++;
            return nb;
        }
        if (e->h == h && (size_t)e->len == n && memcmp(e->s, p, n) == 0) return e->s;
    }
    return NULL;
}

static Val rt_add(Val a, Val b) {
    /* 5.17.13：整数直判（最常见的加法），跳过对象/数组/字符串三组分支 */
    if (a.t == V_INT && b.t == V_INT) return v_int(rt_ck_add(a.i, b.i));
    if (a.t == V_OBJ || b.t == V_OBJ) {
        Val r;
        if (rt_obj_binop(a, b, "+", &r)) return r;
    }
    /* 数组 + 数组 = 拼接。解释器里 + 走 Python 原生 list.__add__，
       静态后端如果只发 rt_add 就会落到数值分支，把数组当 0 加，报 E1002。
       这里补上同样语义：两边都得是数组，否则沿用"字符串不与数字相加"的口径直接报错。 */
    if (a.t == V_ARR || b.t == V_ARR) {
        long long la, lb, i;
        Val r;
        if (a.t != V_ARR || b.t != V_ARR)
            rt_abort("TypeError: 数组只能与数组相加");
        la = a.a ? a.a->n : 0;
        lb = b.a ? b.a->n : 0;
        r = v_arr();
        r.a = arr_new(la + lb);
        for (i = 0; i < la; i++) arr_push(r.a, a.a->items[i]);
        for (i = 0; i < lb; i++) arr_push(r.a, b.a->items[i]);
        return r;
    }
    if (a.t == V_STR || b.t == V_STR) {
        Val sa, sb;
        size_t na, nb, n;
        char *buf;
        /* 对齐解释器：只有 字符串 + 字符串 合法；字符串与数字相加报 TypeError */
        if (a.t != V_STR || b.t != V_STR)
            rt_abort("TypeError: 不能将字符串与数字相加（请用 to_str() 显式转换）");
        /* 两个操作数都是字符串时直接引用原缓冲区：字符串不可变，这里只读，
           避免 rt_tostr() 对累积缓冲再各复制一份（自举编译 86KB 种子时这是主要开销）。 */
        sa = a; sb = b;
        na = strlen(sa.s ? sa.s : ""); nb = strlen(sb.s ? sb.s : "");
        if (na + nb <= RT_SSC_MAXLEN) {   /* 5.18.14：小拼接走短串缓存 */
            char tmp[RT_SSC_MAXLEN + 1];
            const char *ssc;
            memcpy(tmp, sa.s ? sa.s : "", na);
            memcpy(tmp + na, sb.s ? sb.s : "", nb);
            ssc = rt_ssc_get(tmp, na + nb);
            if (ssc) return rt_str_share(ssc);
        }
        n = na + nb + 1;
        buf = (char *)malloc(n);
        if (!buf) rt_abort("内存不足");
        memcpy(buf, sa.s ? sa.s : "", na);
        memcpy(buf + na, sb.s ? sb.s : "", nb + 1);
        return rt_str_own(buf);
    }
    if (a.t == V_FLOAT || b.t == V_FLOAT) return v_float(rt_num(a) + rt_num(b));
    return v_int(rt_ck_add(rt_int(a), rt_int(b)));
}

/* ================= 数组（v2.17） ================= */
static Val rt_dict_set(Val d, Val k, Val v);
static Arr *arr_new(long long cap) {
    Arr *a = (Arr *)malloc(sizeof(Arr));
    if (!a) rt_abort("内存不足");
    a->n = 0;
    a->cap = cap > 0 ? cap : 8;
    a->mark = 0;
    a->items = (Val *)malloc(sizeof(Val) * (size_t)a->cap);
    if (!a->items) rt_abort("内存不足");
    rt_arr_reg(a);
    rt_note_alloc((long long)(sizeof(Arr) + sizeof(Val) * (size_t)a->cap));
    return a;
}
static void arr_push(Arr *a, Val v) {
    if (a->n >= a->cap) {
        a->cap *= 2;
        a->items = (Val *)realloc(a->items, sizeof(Val) * (size_t)a->cap);
        if (!a->items) rt_abort("内存不足");
    }
    a->items[a->n++] = v;
}
static void rt_val_free(Val v) {
    if (v.t == V_STR && v.s) { rt_str_unreg(v.s); free(v.s); v.s = NULL; }
    else if ((v.t == V_ARR || v.t == V_DICT) && v.a) {
        for (long long k = 0; k < v.a->n; k++) rt_val_free(v.a->items[k]);
        rt_arr_unreg(v.a);
        rt_note_free((long long)(sizeof(Arr) + sizeof(Val) * (size_t)v.a->cap));
        free(v.a->items); free(v.a); v.a = NULL;
    }
    /* V_OBJ：对象生命周期由运行时持有，不在此释放（本轮无 GC，进程退出回收） */
}
static Val rt_val_dup(Val v) {
    if (v.t == V_STR && v.s) return v_str(v.s);
    if ((v.t == V_ARR || v.t == V_DICT) && v.a) {
        Val r = v.t == V_DICT ? v_dict() : v_arr();
        r.a = arr_new(v.a->n);
        for (long long k = 0; k < v.a->n; k++)
            arr_push(r.a, rt_val_dup(v.a->items[k]));
        return r;
    }
    if (v.t == V_OBJ) return v;  /* 对象引用语义 */
    return v;
}
static Val rt_arr_of(long long n, ...) {
    va_list ap; va_start(ap, n);
    Val r = v_arr();
    r.a = arr_new(n);
    for (long long k = 0; k < n; k++) arr_push(r.a, rt_val_dup(va_arg(ap, Val)));
    va_end(ap);
    return r;
}
static Val rt_range(Val n) {
    long long cnt = rt_int(n);
    Val r = v_arr();
    r.a = arr_new(cnt);
    for (long long k = 0; k < cnt; k++) arr_push(r.a, v_int(k));
    return r;
}
static Val rt_arr_get(Val a, Val b) {
    if (a.t != V_ARR || !a.a) rt_throw("TypeError", "下标访问需要数组");
    long long i = rt_int(b);
    /* v4.1：越界改为 rt_throw，让 try/catch 能捕获（与解释器一致） */
    if (i < 0 || i >= a.a->n) rt_throw("IndexError", "list index out of range");
    return a.a->items[i];
}
static Val rt_arr_set(Val a, Val b, Val c) {
    if (a.t == V_DICT) return rt_dict_set(a, b, c);
    if (a.t != V_ARR || !a.a) rt_throw("TypeError", "下标赋值需要数组");
    long long i = rt_int(b);
    if (i < 0 || i >= a.a->n) rt_throw("IndexError", "list index out of range");
    /* 先复制再释放：c 可能正是槽里那个值（如 a[0] = a[0]、
       d["k"] = arrappend(d["k"], x)——arrappend 原地改并返回同一引用），
       先 free 会让 rt_val_dup 读到已释放内存。 */
    Val dup = rt_val_dup(c);
    rt_val_free(a.a->items[i]);
    a.a->items[i] = dup;
    return c;
}

/* ================= v4.2 字典 =================
   存储：Arr->items 成对排列，n 为元素个数（2 倍键值对数）。
   键比较：数字（含 bool）按数值，字符串按内容，其余按类型 + 指针。 */
static int rt_key_eq(Val a, Val b) {
    if (rt_isnum(a) && rt_isnum(b)) return rt_num_eq_exact(a, b);
    if (a.t == V_STR && b.t == V_STR)
        return strcmp(a.s ? a.s : "", b.s ? b.s : "") == 0;
    if (a.t == V_NULL && b.t == V_NULL) return 1;
    if (a.t == V_OBJ && b.t == V_OBJ) return a.o == b.o;
    if (a.t == V_ARR && b.t == V_ARR) return a.a == b.a;
    if (a.t == V_DICT && b.t == V_DICT) return a.a == b.a;
    if (a.t == V_FUNC && b.t == V_FUNC) return a.fn == b.fn;
    return 0;
}
static Val rt_dict_new(void) {
    Val r = v_dict();
    r.a = arr_new(8);
    return r;
}
static Val rt_dict_set(Val d, Val k, Val v) {
    if (d.t != V_DICT || !d.a) rt_throw("TypeError", "字典赋值需要字典对象");
    for (long long i = 0; i + 1 < d.a->n; i += 2) {
        if (rt_key_eq(d.a->items[i], k)) {
            /* 先复制再释放：v 可能引用旧值本身（含 arrappend 原地改后返回同一引用） */
            Val dup = rt_val_dup(v);
            rt_val_free(d.a->items[i + 1]);
            d.a->items[i + 1] = dup;
            return v;
        }
    }
    arr_push(d.a, rt_val_dup(k));
    arr_push(d.a, rt_val_dup(v));
    return v;
}
static Val rt_dict_get(Val d, Val k) {
    if (d.t != V_DICT || !d.a) rt_throw("TypeError", "下标访问需要字典");
    for (long long i = 0; i + 1 < d.a->n; i += 2)
        if (rt_key_eq(d.a->items[i], k)) return d.a->items[i + 1];
    rt_throw("KeyError", "字典键不存在");
    return v_null();
}
static Val rt_dict_of(long long n, ...) {
    va_list ap;
    Val r = rt_dict_new();
    va_start(ap, n);
    for (long long k = 0; k < n; k++) {
        Val key = va_arg(ap, Val);
        Val val = va_arg(ap, Val);
        rt_dict_set(r, key, val);
    }
    va_end(ap);
    return r;
}
static Val rt_dict_len(Val d) { return v_int(d.t == V_DICT && d.a ? d.a->n / 2 : 0); }
static Val rt_dict_keys(Val d) {
    Val r = v_arr();
    r.a = arr_new(d.t == V_DICT && d.a ? d.a->n / 2 : 0);
    if (d.t == V_DICT && d.a)
        for (long long i = 0; i + 1 < d.a->n; i += 2) arr_push(r.a, rt_val_dup(d.a->items[i]));
    return r;
}
static Val rt_dict_values(Val d) {
    Val r = v_arr();
    r.a = arr_new(d.t == V_DICT && d.a ? d.a->n / 2 : 0);
    if (d.t == V_DICT && d.a)
        for (long long i = 1; i < d.a->n; i += 2) arr_push(r.a, rt_val_dup(d.a->items[i]));
    return r;
}
static Val rt_dict_get_or(Val d, Val k, Val fallback) {
    if (d.t != V_DICT || !d.a) rt_throw("TypeError", "get 需要字典");
    for (long long i = 0; i + 1 < d.a->n; i += 2)
        if (rt_key_eq(d.a->items[i], k)) return d.a->items[i + 1];
    return fallback;
}

/* 5.17.6：成员运算 `x in xs` / `x not in xs`。
   列表按值相等逐个比，字典只看键，字符串看子串（左边必须是字符串）。
   判据与解释器 Interpreter._contains 一一对应，四路后端必须给同一答案。 */
static Val rt_cmp(Val a, Val b, const char *op);   /* 定义在文件后部 */
static Val rt_contains(Val c, Val item) {
    if (c.t == V_ARR) {
        for (long long i = 0; i < c.a->n; i++)
            if (rt_truth(rt_cmp(c.a->items[i], item, "=="))) return v_bool(1);
        return v_bool(0);
    }
    if (c.t == V_STR) {
        if (item.t != V_STR) rt_throw("TypeError", "in 用在字符串上时，左边也得是字符串");
        return v_bool(c.s && item.s && strstr(c.s, item.s) != NULL);
    }
    if (c.t == V_DICT) {
        for (long long i = 0; i + 1 < c.a->n; i += 2)
            if (rt_key_eq(c.a->items[i], item)) return v_bool(1);
        return v_bool(0);
    }
    rt_throw("TypeError", "in 的右边必须是列表 / 字典 / 字符串");
    return v_bool(0);
}
static Val rt_len(Val v);
static Val rt_repr(Val v) {
    if (v.t == V_STR && v.s) {
        size_t cap = strlen(v.s) * 2 + 4, used = 0;
        char *b = (char *)malloc(cap);
        const char *p;
        if (!b) rt_abort("内存不足");
        b[used++] = '\'';
        for (p = v.s; *p; p++) {
            if (used + 4 > cap) { cap = (cap + 8) * 2; b = (char *)realloc(b, cap); if (!b) rt_abort("内存不足"); }
            if (*p == '\\' || *p == '\'') { b[used++] = '\\'; b[used++] = *p; }
            else if (*p == '\n') { b[used++] = '\\'; b[used++] = 'n'; }
            else if (*p == '\r') { b[used++] = '\\'; b[used++] = 'r'; }
            else if (*p == '\t') { b[used++] = '\\'; b[used++] = 't'; }
            else b[used++] = *p;
        }
        if (used + 2 > cap) { cap = used + 4; b = (char *)realloc(b, cap); if (!b) rt_abort("内存不足"); }
        b[used++] = '\''; b[used] = '\0';
        {
            Val r = v_str(b);
            free(b);
            return r;
        }
    }
    return rt_tostr(v);
}

static Val rt_arrfill(Val n, Val v) {
    long long sz = rt_int(n);
    if (sz < 0) rt_abort("arrfill 大小不能为负");
    Val r = v_arr();
    r.a = arr_new(sz);
    for (long long k = 0; k < sz; k++) arr_push(r.a, rt_val_dup(v));
    return r;
}
static Val rt_arrpop(Val a) {
    if (a.t != V_ARR || !a.a) rt_abort("arrpop 需要数组");
    if (a.a->n == 0) return v_null();
    return a.a->items[--a.a->n];
}
static Val rt_arrappend(Val a, Val v) {
    if (a.t != V_ARR || !a.a) rt_abort("arrappend 需要数组");
    arr_push(a.a, rt_val_dup(v));
    return a;
}
static Val rt_arrfind(Val a, Val v) {
    if (a.t != V_ARR || !a.a) rt_abort("arrfind 需要数组");
    for (long long k = 0; k < a.a->n; k++) {
        Val x = a.a->items[k];
        if ((x.t == V_INT && v.t == V_INT && x.i == v.i) ||
            (x.t == V_STR && v.t == V_STR && x.s && v.s && strcmp(x.s, v.s) == 0) ||
            (rt_isnum(x) && rt_isnum(v) && rt_num(x) == rt_num(v)))
            return v_int(k);
    }
    return v_int(-1);
}
static Val rt_arrdup(Val a) {
    if (a.t != V_ARR || !a.a) rt_abort("arrdup 需要数组");
    Val r = v_arr();
    r.a = arr_new(a.a->n);
    for (long long k = 0; k < a.a->n; k++) arr_push(r.a, rt_val_dup(a.a->items[k]));
    return r;
}
static Val rt_arrrev(Val a) {
    if (a.t != V_ARR || !a.a) rt_abort("arrrev 需要数组");
    Val r = v_arr();
    r.a = arr_new(a.a->n);
    for (long long k = a.a->n - 1; k >= 0; k--) arr_push(r.a, rt_val_dup(a.a->items[k]));
    return r;
}
static Val rt_shuffle(Val a) {
    if (a.t != V_ARR || !a.a) rt_abort("shuffle 需要数组");
    for (long long k = a.a->n - 1; k > 0; k--) {
        long long j = (long long)(rand() % (unsigned long long)(k + 1));
        Val t = a.a->items[k]; a.a->items[k] = a.a->items[j]; a.a->items[j] = t;
    }
    return a;
}
static Val rt_maxarr(Val a) {
    if (a.t != V_ARR || !a.a || a.a->n == 0) rt_abort("max_arr 需要非空数组");
    Val m = a.a->items[0];
    for (long long k = 1; k < a.a->n; k++)
        if (rt_num(a.a->items[k]) > rt_num(m)) m = a.a->items[k];
    return m;
}
static Val rt_minarr(Val a) {
    if (a.t != V_ARR || !a.a || a.a->n == 0) rt_abort("min_arr 需要非空数组");
    Val m = a.a->items[0];
    for (long long k = 1; k < a.a->n; k++)
        if (rt_num(a.a->items[k]) < rt_num(m)) m = a.a->items[k];
    return m;
}
static Val rt_sumarr(Val a) {
    if (a.t != V_ARR || !a.a) rt_abort("sum_arr 需要数组");
    double s = 0;
    for (long long k = 0; k < a.a->n; k++) s += rt_num(a.a->items[k]);
    return (s == (long long)s) ? v_int((long long)s) : v_float(s);
}

/* ================= 对象系统（v2.19：class / new / super / this） ================= */
static int cls_id_of(const char *name) {
    if (!name) return -1;
    for (int k = 0; k < g_cls_n; k++)
        if (g_cls_tab[k] && strcmp(g_cls_tab[k]->name, name) == 0) return k;
    return -1;
}
static int reg_class(ClassInfo *ci) {
    if (g_cls_n >= 64) rt_abort("类数量超出上限");
    g_cls_tab[g_cls_n] = ci;
    return g_cls_n++;
}
static Obj *obj_new(int cls_id) {
    Obj *o = (Obj *)malloc(sizeof(Obj));
    if (!o) rt_abort("内存不足");
    o->cls_id = cls_id;
    o->n = 0; o->cap = 4;
    o->fs = (Field *)malloc(sizeof(Field) * (size_t)o->cap);
    if (!o->fs) rt_abort("内存不足");
    rt_obj_reg(o);
    return o;
}
static int obj_find(Obj *o, const char *name) {
    for (int k = 0; k < o->n; k++)
        if (o->fs[k].name && strcmp(o->fs[k].name, name) == 0) return k;
    return -1;
}
static Val rt_objget(Obj *o, const char *name) {
    if (!o) rt_abort("空对象访问属性");
    int k = obj_find(o, name);
    if (k >= 0) return o->fs[k].v;
    {
        Val virt;
        if (rt_obj_virtual(o, name, &virt)) return virt;
    }
    {
        /* 5.17.1：报错带上"哪个对象、缺哪个名字"，否则读者只能靠猜。 */
        static char _buf[256];
        const char *cn = (o->cls_id >= 0 && o->cls_id < g_cls_n && g_cls_tab[o->cls_id])
                             ? (g_cls_tab[o->cls_id]->disp ? g_cls_tab[o->cls_id]->disp
                                                           : g_cls_tab[o->cls_id]->name)
                             : "对象";
        snprintf(_buf, sizeof(_buf),
                 "%s 的实例没有属性 %s（检查拼写与大小写；类字段要在类里声明；"
                 "若这是异常实例，消息在 .msg）",
                 cn, name ? name : "");
        rt_abort(_buf);
    }
    return v_null();
}
static Val rt_objset(Obj *o, const char *name, Val v) {
    if (!o) rt_abort("空对象写属性");
    int k = obj_find(o, name);
    if (k >= 0) {
        rt_val_free(o->fs[k].v);
        o->fs[k].v = rt_val_dup(v);
        return v;
    }
    if (o->n >= o->cap) {
        o->cap *= 2;
        o->fs = (Field *)realloc(o->fs, sizeof(Field) * (size_t)o->cap);
        if (!o->fs) rt_abort("内存不足");
    }
    o->fs[o->n].name = strdup(name);
    o->fs[o->n].v = rt_val_dup(v);
    o->n++;
    return v;
}

/* 5.17.7：属性写入的统一入口。
   `set x.p = v` 以前一律生成 rt_objset(x.o, ...)，但字典是 V_DICT——载荷是 Arr*
   而不是 Obj*，按 Obj 解释直接段错误（"空对象写属性"都轮不到）。读取侧
   rt_getattr 早就是按类型分派的，写入侧这里补齐，保持读写对称。 */
static Val rt_type(Val v);
static Val rt_setattr(Val self, const char *name, Val v) {
    if (self.t == V_OBJ) return rt_objset(self.o, name, v);
    if (self.t == V_DICT) return rt_dict_set(self, v_str(name), v);
    char buf[256];
    Val _tv = rt_type(self);
    snprintf(buf, sizeof(buf), "%s 这个值不能写属性 %s",
             (_tv.t == V_STR && _tv.s) ? _tv.s : "值", name ? name : "");
    rt_abort(buf);
    return v_null();
}

/* v4.2：模块对象。属性表是一个普通字典（导出名 -> 值） */
static Val v_mod(Mod *m) {
    Val v; v.t = V_MODULE;
    v.o = (Obj *)m;
    return v;
}
static Val rt_module_new(Val namev, Val attrs) {
    Mod *m = (Mod *)malloc(sizeof(Mod));
    if (!m) rt_abort("内存不足");
    m->name = (namev.t == V_STR && namev.s) ? namev.s : "?";
    m->attrs = attrs;
    rt_mod_reg(m);
    return v_mod(m);
}
static int mod_find(Mod *m, const char *name, Val *out) {
    if (!m || m->attrs.t != V_DICT || !m->attrs.a) return 0;
    for (long long i = 0; i + 1 < m->attrs.a->n; i += 2) {
        if (m->attrs.a->items[i].t == V_STR &&
            strcmp(m->attrs.a->items[i].s ? m->attrs.a->items[i].s : "", name ? name : "") == 0) {
            if (out) *out = m->attrs.a->items[i + 1];
            return 1;
        }
    }
    return 0;
}
static Val rt_type(Val v);
static Val rt_getattr(Val self, const char *name) {
    if (self.t == V_OBJ) return rt_objget(self.o, name);
    if (self.t == V_DICT) return rt_dict_get(self, v_str(name));
    if (self.t == V_MODULE) {
        Val out;
        if (mod_find((Mod *)self.o, name, &out)) return out;
        char buf[256];
        snprintf(buf, sizeof(buf), "模块没有属性 %s", name ? name : "");
        rt_abort(buf);
        return v_null();
    }
    char buf[256];
    Val _tv = rt_type(self);
    snprintf(buf, sizeof(buf),
             "%s 这个值没有属性 %s（属性名区分大小写；字典取键用 [\"%s\"]，不是 .%s）",
             (_tv.t == V_STR && _tv.s) ? _tv.s : "值",
             name ? name : "", name ? name : "", name ? name : "");
    rt_abort(buf);
    return v_null();
}
static const Method *cls_methods(int cls_id) {
    if (cls_id >= 0 && cls_id < g_cls_n && g_cls_tab[cls_id])
        return g_cls_tab[cls_id]->methods;
    return NULL;
}
/* 构造当前捕获的异常对象（含 name / msg 字段，供 catch 变量使用） */
static Val rt_err_obj(void) {
    Obj *o;
    /* 6.0：异常对象要有自己的类。原先写死 obj_new(0)——类号 0 是"第一个注册
       的类"，而内置类（Vec2/Color/File/取值序列）哪个先被用到就占 0 号；
       一旦它在用户类之前注册，异常对象就会顶着内置类的身份，打印时按内置
       类的字段去取值，直接炸在 str(e) 上。 */
    rt_bi_classes();
    o = obj_new(g_bi_err);
    rt_objset(o, "name", v_str(g_err_type));
    rt_objset(o, "msg", v_str(g_err_msg));
    rt_objset(o, "line", v_int(g_cur_line));
    /* 标记：这是被 catch 住的异常对象。str(e) 要跟解释器一样是 "类型: 消息"
       （ImporRuntimeError.__str__ 就是 f"{name}: {msg}"），而不是 <对象>。 */
    rt_objset(o, "_err", v_bool(1));
    return v_obj(o);
}

/* ================= v4.1：自定义异常与类型化 catch =================
   exception Foo 只在编译期登记名字；raise Foo("消息") 直接落成
   rt_throw("Foo", "消息")，catch Foo e 用 rt_err_matches("Foo") 过滤。
   类型不匹配时 rt_rethrow() 把异常抛给外一层 try，语义与解释器一致。 */
static int rt_err_matches(const char *t) {
    if (!t || !t[0]) return 1;
    return strcmp(g_err_type, t) == 0;
}
static void rt_rethrow(int level) {
    if (level > 0) longjmp(g_jmp_stack[level - 1], 1);
    rt_report_error();
    exit(1);
}
static Val obj_call(Obj *o, const char *name, Val *args, int n) {
    (void)n;
    if (!o) rt_abort("空对象调用方法");
    int cid = o->cls_id;
    while (cid >= 0) {
        const Method *ms = cls_methods(cid);
        for (const Method *m = ms; m && m->name; m++)
            if (strcmp(m->name, name) == 0) {
                Val r;
                rt_trace_push(m->name, 0);
                r = m->fn(o, args);
                rt_trace_pop();
                return r;
            }
        cid = g_cls_tab[cid]->base ? cls_id_of(g_cls_tab[cid]->base) : -1;
    }
    rt_abort("对象无此方法");
    return v_null();
}

/* v4.2：统一方法分派入口（类实例 / 字典 / 字符串 / 数组） */
/* v4.3.2：按字节区间造一个字符串。调用方负责保证区间落在 UTF-8 字符边界上
   （strstr 命中的分隔符前后天然是边界）。 */
static Val rt_vstr_range(const char *p, size_t len) {
    char *b = (char *)malloc(len + 1);
    if (!b) rt_abort("内存不足");
    memcpy(b, p, len);
    b[len] = '\0';
    return rt_str_own(b);
}

/* ==== 宿主标准模块兼容层（5.17.5）====
   纯 C 产物里没有 Python 标准库。以 `import math` 这类方式引入的模块没有磁盘
   源码，展开后正文只剩裸名字（g_pi / sin / dumps / g_ascii_lowercase …）。
   这里按 stdlib 示例实际用到的名字补一份等价实现，语义对齐 CPython。 */
Val g_pi, g_e, g_ascii_lowercase, g_dt;

static Val rt_bi_randint(Val lo, Val hi) {
    long long a2 = (long long)rt_num(lo), b2 = (long long)rt_num(hi);
    if (b2 < a2) { long long t2 = a2; a2 = b2; b2 = t2; }
    if (b2 == a2) return v_int(a2);
    return v_int(a2 + (long long)(rand() % (b2 - a2 + 1)));
}

static Val rt_bi_choice(Val a) {
    long long cnt;
    if (a.t != V_ARR || !a.a) return v_null();
    cnt = a.a->n;
    if (cnt <= 0) return v_null();
    return rt_arr_get(a, v_int((long long)(rand() % cnt)));
}

static Val rt_bi_getcwd(void) {
    char buf[4096];
#ifdef _WIN32
    if (_getcwd(buf, (int)sizeof(buf))) return v_str_lit(buf);
#else
    if (getcwd(buf, sizeof(buf))) return v_str_lit(buf);
#endif
    return v_str_lit(".");
}

static Val rt_host_now(void) { return v_float((double)time(NULL)); }

static Val rt_host_strftime(Val ts, Val fmt) {
    time_t t = (time_t)rt_num(ts);
    struct tm *lt = localtime(&t);
    char buf[512];
    const char *f = (fmt.t == V_STR && fmt.s) ? fmt.s : "%Y-%m-%d %H:%M";
    if (!lt) return v_str_lit("");
    if (strftime(buf, sizeof(buf), f, lt) == 0) return v_str_lit("");
    return v_str_lit(buf);
}

static void rt_host_init(void) {
    g_pi = v_float(3.14159265358979323846);
    g_e = v_float(2.71828182845904523536);
    g_ascii_lowercase = v_str_lit("abcdefghijklmnopqrstuvwxyz");
    g_dt = v_null();
}

/* ==================================================================
   v5.17.6：imporai —— C 后端的张量 + 反向自动微分
   ==================================================================
   解释器里的 imporai 是 Python 包：张量原语在 impor/native/imporai.dll，
   自动微分在 impor/imporai/_autograd.py。自举编译器（imporc）只会把
   `imporai.xxx(...)` 削成裸名字交给内置派发，所以这里用 C 把张量、磁带、
   Adam 和模型存取各实现一遍，口径对齐 _autograd.py：

     - 只做 1D / 2D；存储是连续的 row-major double
     - 广播只支持 标量↔张量、[1,m]↔[n,m]
     - 反向传播是显式磁带（节点记 op + 父节点 + 标量），不是符号求导
     - 张量表只增不减（与运行库其它容器一致：短命张量不回收）

   示例覆盖：randn / zeros / param / tensor / linear / tanh_t / sigmoid /
   log_t / mean / add / mul / Adam / save_model / load_model，
   以及张量方法 .mul .add .backward .flat .to_list .data .shape 与下标取值。
   ================================================================== */
typedef struct {
    double *v, *g;      /* 值 / 梯度（梯度按需分配） */
    long long n, r, c;  /* 元素总数 / 行 / 列 */
    int nd;             /* 1 = 向量，2 = 矩阵 */
    int req;            /* 需要梯度 */
    int op;             /* 0 叶子，1 add，2 mul，3 matmul，4 tanh，5 sigmoid，6 log，7 mean，8 addbias */
    int pa, pb;         /* 父节点，-1 表示没有 */
    double s;           /* 标量操作数（add/mul 与标量运算时用） */
} Tn;

typedef struct {
    double lr;
    int np;
    int *hs;
    double **m;
    double **v;
    int t;
} TnOpt;

static Tn *g_tn = NULL;
static int g_tn_n = 0, g_tn_cap = 0;
static TnOpt g_tnopt[8];
static int g_tnopt_n = 0;
static int g_tn_cls = -1, g_tnopt_cls = -1;

static void rt_ai_init(void) {
    static ClassInfo ci_tn = {"Tensor", "Tensor", NULL, NULL, NULL};
    static ClassInfo ci_opt = {"Opt", "Opt", NULL, NULL, NULL};
    if (g_tn_cls >= 0) return;
    g_tn_cls = reg_class(&ci_tn);
    g_tnopt_cls = reg_class(&ci_opt);
}

static int tn_is(Val v) {
    return v.t == V_OBJ && v.o && g_tn_cls >= 0 && v.o->cls_id == g_tn_cls;
}
static int tn_h(Val v) { return (int)rt_int(rt_objget(v.o, "h")); }
static Tn *tn_get(int h) { return (h >= 0 && h < g_tn_n) ? &g_tn[h] : NULL; }

static int tn_alloc(long long r, long long c, int nd) {
    Tn *t;
    if (g_tn_n >= g_tn_cap) {
        int cap = g_tn_cap ? g_tn_cap * 2 : 1024;
        Tn *p = (Tn *)realloc(g_tn, sizeof(Tn) * (size_t)cap);
        if (!p) rt_abort("内存不足（张量表）");
        g_tn = p;
        g_tn_cap = cap;
    }
    t = &g_tn[g_tn_n];
    memset(t, 0, sizeof(*t));
    t->n = r * c;
    t->r = r;
    t->c = c;
    t->nd = nd;
    t->v = (double *)calloc((size_t)(t->n > 0 ? t->n : 1), sizeof(double));
    if (!t->v) rt_abort("内存不足（张量）");
    t->pa = -1;
    t->pb = -1;
    return g_tn_n++;
}

static Val tn_obj(int h);

static Val tn_shape_arr(int h) {
    Tn *t = tn_get(h);
    Val sh = v_arr();
    sh.a = arr_new(2);
    if (!t) return sh;
    if (t->nd == 2) {
        arr_push(sh.a, v_int(t->r));
        arr_push(sh.a, v_int(t->c));
    } else {
        arr_push(sh.a, v_int(t->n));
    }
    return sh;
}

static Val tn_obj(int h) {
    Obj *o;
    rt_ai_init();
    o = obj_new(g_tn_cls);
    Val self = v_obj(o);
    rt_objset(o, "h", v_int(h));
    rt_objset(o, "shape", tn_shape_arr(h));
    rt_objset(o, "data", self);   /* .data 就是它自己（值视图），够示例用 */
    return self;
}

/* 形状参数：[a] → 向量，[a, b] → 矩阵 */
static int tn_shape_arg(Val v, long long *r, long long *c, int *nd) {
    if (v.t != V_ARR || !v.a || v.a->n < 1 || v.a->n > 2) {
        rt_throw("ValueError", "imporai: 形状必须是 [n] 或 [r, c] 数组");
        return 0;
    }
    if (v.a->n == 1) {
        *r = 1;
        *c = rt_int(v.a->items[0]);
        *nd = 1;
    } else {
        *r = rt_int(v.a->items[0]);
        *c = rt_int(v.a->items[1]);
        *nd = 2;
    }
    if (*r <= 0 || *c <= 0) {
        rt_throw("ValueError", "imporai: 形状必须为正");
        return 0;
    }
    return 1;
}

static double tn_gauss(void) {
    /* Box-Muller：不开 Python，也不用 libm 之外的依赖 */
    double u1 = ((double)rand() + 1.0) / ((double)RAND_MAX + 2.0);
    double u2 = ((double)rand() + 1.0) / ((double)RAND_MAX + 2.0);
    return sqrt(-2.0 * log(u1)) * cos(2.0 * 3.14159265358979323846 * u2);
}

static void tn_zero_grad(int h) {
    Tn *t = tn_get(h);
    if (!t || !t->g) return;
    memset(t->g, 0, sizeof(double) * (size_t)t->n);
}

static void tn_ensure_grad(int h) {
    Tn *t = tn_get(h);
    if (!t || t->g) return;
    t->g = (double *)calloc((size_t)(t->n > 0 ? t->n : 1), sizeof(double));
    if (!t->g) rt_abort("内存不足（梯度）");
}

/* 把 src（形状 r×c）累加到 dst_h 的梯度上，支持 [1,m] / [n,1] 广播回缩 */
static void tn_acc(int dst_h, const double *src, long long r, long long c) {
    Tn *d = tn_get(dst_h);
    long long i, j;
    if (!d) return;
    tn_ensure_grad(dst_h);
    if (d->r == r && d->c == c) {
        for (i = 0; i < d->n; i++) d->g[i] += src[i];
        return;
    }
    if (d->r == 1 && d->c == c) {
        for (i = 0; i < r; i++)
            for (j = 0; j < c; j++) d->g[j] += src[i * c + j];
        return;
    }
    if (d->r == r && d->c == 1) {
        for (i = 0; i < r; i++)
            for (j = 0; j < c; j++) d->g[i] += src[i * c + j];
        return;
    }
    {
        long long m = d->n < r * c ? d->n : r * c;
        for (i = 0; i < m; i++) d->g[i] += src[i];
    }
}

/* ---------- 前向算子 ---------- */
static int tn_op_add(int ha, int hb, double s) {
    Tn *A = tn_get(ha), *B = tn_get(hb);
    long long r = A->r, c = A->c, i;
    int h = tn_alloc(r, c, A->nd);
    Tn *Y = tn_get(h);
    Y->op = 1;
    Y->pa = ha;
    Y->pb = (B ? hb : -1);
    Y->s = s;
    Y->req = A->req || (B && B->req);
    if (!B) {
        for (i = 0; i < A->n; i++) Y->v[i] = A->v[i] + s;
        return h;
    }
    if (B->r == r && B->c == c) {
        for (i = 0; i < A->n; i++) Y->v[i] = A->v[i] + B->v[i];
    } else if (B->r == 1 && B->c == c) {
        long long j;
        for (i = 0; i < r; i++)
            for (j = 0; j < c; j++) Y->v[i * c + j] = A->v[i * c + j] + B->v[j];
    } else {
        rt_throw("ValueError", "imporai.add: 形状不匹配");
    }
    return h;
}

static int tn_op_mul(int ha, int hb, double s) {
    Tn *A = tn_get(ha), *B = tn_get(hb);
    long long r = A->r, c = A->c, i;
    int h = tn_alloc(r, c, A->nd);
    Tn *Y = tn_get(h);
    Y->op = 2;
    Y->pa = ha;
    Y->pb = (B ? hb : -1);
    Y->s = s;
    Y->req = A->req || (B && B->req);
    if (!B) {
        for (i = 0; i < A->n; i++) Y->v[i] = A->v[i] * s;
        return h;
    }
    if (B->r == r && B->c == c) {
        for (i = 0; i < A->n; i++) Y->v[i] = A->v[i] * B->v[i];
    } else if (B->r == 1 && B->c == c) {
        long long j;
        for (i = 0; i < r; i++)
            for (j = 0; j < c; j++) Y->v[i * c + j] = A->v[i * c + j] * B->v[j];
    } else {
        rt_throw("ValueError", "imporai.mul: 形状不匹配");
    }
    return h;
}

static int tn_op_matmul(int ha, int hb) {
    Tn *A = tn_get(ha), *B = tn_get(hb);
    long long n, k, m, i, j, x;
    int h;
    Tn *Y;
    if (!A || !B || A->c != B->r) {
        rt_throw("ValueError", "imporai: 矩阵乘法形状不匹配");
        return -1;
    }
    n = A->r;
    k = A->c;
    m = B->c;
    h = tn_alloc(n, m, (n == 1 && m == 1) ? 1 : 2);
    Y = tn_get(h);
    Y->op = 3;
    Y->pa = ha;
    Y->pb = hb;
    Y->req = A->req || B->req;
    for (i = 0; i < n; i++)
        for (j = 0; j < m; j++) {
            double s = 0.0;
            for (x = 0; x < k; x++) s += A->v[i * k + x] * B->v[x * m + j];
            Y->v[i * m + j] = s;
        }
    return h;
}

static int tn_op_addbias(int ha, int hb) {
    Tn *A = tn_get(ha), *B = tn_get(hb);
    long long i, j;
    int h;
    Tn *Y;
    if (!A || !B || B->r != 1 || B->c != A->c) {
        rt_throw("ValueError", "imporai: 偏置形状必须是 [1, 列数]");
        return -1;
    }
    h = tn_alloc(A->r, A->c, A->nd);
    Y = tn_get(h);
    Y->op = 8;
    Y->pa = ha;
    Y->pb = hb;
    Y->req = A->req || B->req;
    for (i = 0; i < A->r; i++)
        for (j = 0; j < A->c; j++) Y->v[i * A->c + j] = A->v[i * A->c + j] + B->v[j];
    return h;
}

static int tn_op_un(int op, int ha) {
    Tn *A = tn_get(ha);
    long long i;
    int h = tn_alloc(A->r, A->c, A->nd);
    Tn *Y = tn_get(h);
    Y->op = op;
    Y->pa = ha;
    Y->req = A->req;
    for (i = 0; i < A->n; i++) {
        double x = A->v[i];
        if (op == 4) Y->v[i] = tanh(x);
        else if (op == 5) Y->v[i] = 1.0 / (1.0 + exp(-x));
        else Y->v[i] = (x > 0.0) ? log(x) : -1e9;   /* log(0)/负数：给个下限，别变 -inf */
    }
    return h;
}

static int tn_op_mean(int ha) {
    Tn *A = tn_get(ha);
    long long i;
    int h = tn_alloc(1, 1, 1);
    Tn *Y = tn_get(h);
    double s = 0.0;
    Y->op = 7;
    Y->pa = ha;
    Y->req = A->req;
    for (i = 0; i < A->n; i++) s += A->v[i];
    Y->v[0] = A->n > 0 ? s / (double)A->n : 0.0;
    return h;
}

/* ---------- 反向传播 ---------- */
static void tn_dfs(int h, int *order, int *on, char *seen) {
    Tn *t = tn_get(h);
    if (!t || seen[h]) return;
    seen[h] = 1;
    if (t->pa >= 0) tn_dfs(t->pa, order, on, seen);
    if (t->pb >= 0) tn_dfs(t->pb, order, on, seen);
    order[(*on)++] = h;
}

static void tn_backward(int h) {
    int *order, on = 0, i;
    char *seen;
    Tn *root = tn_get(h);
    if (!root) return;
    order = (int *)malloc(sizeof(int) * (size_t)g_tn_n);
    seen = (char *)calloc((size_t)g_tn_n, 1);
    if (!order || !seen) rt_abort("内存不足（反向传播）");
    tn_dfs(h, order, &on, seen);
    tn_ensure_grad(h);
    for (i = 0; i < root->n; i++) g_tn[h].g[i] = 1.0;
    for (i = on - 1; i >= 0; i--) {
        int hh = order[i];
        Tn *t = tn_get(hh);
        if (!t || !t->g || t->op == 0) continue;
        if (t->op == 1) {                          /* add */
            if (t->pa >= 0) tn_acc(t->pa, t->g, t->r, t->c);
            if (t->pb >= 0) tn_acc(t->pb, t->g, t->r, t->c);
        } else if (t->op == 2) {                   /* mul */
            long long k;
            if (t->pa >= 0) {
                if (t->pb < 0) {
                    Tn *A = tn_get(t->pa);
                    if (!A->g) A->g = (double *)calloc((size_t)(A->n > 0 ? A->n : 1), sizeof(double));
                    for (k = 0; k < A->n; k++) A->g[k] += t->g[k] * t->s;
                } else {
                    Tn *B = tn_get(t->pb);
                    double *tmp = (double *)malloc(sizeof(double) * (size_t)t->n);
                    if (!tmp) rt_abort("内存不足（反向传播）");
                    for (k = 0; k < t->n; k++) {
                        long long bi = (B->r == 1 && B->c == t->c) ? (k % t->c) : k;
                        tmp[k] = t->g[k] * B->v[bi < B->n ? bi : 0];
                    }
                    tn_acc(t->pa, tmp, t->r, t->c);
                    free(tmp);
                }
            }
            if (t->pb >= 0) {
                Tn *A = tn_get(t->pa);
                Tn *B = tn_get(t->pb);
                double *tmp = (double *)malloc(sizeof(double) * (size_t)t->n);
                if (!tmp) rt_abort("内存不足（反向传播）");
                for (k = 0; k < t->n; k++) {
                    long long ai = (t->r == 1 && t->c == B->c) ? 0 : k;
                    if (A->r == 1 && A->c == B->c) ai = k % B->c;
                    else ai = k;
                    tmp[k] = t->g[k] * A->v[ai < A->n ? ai : 0];
                }
                tn_acc(t->pb, tmp, B->r, B->c);
                free(tmp);
            }
        } else if (t->op == 3) {                   /* matmul */
            Tn *A = tn_get(t->pa), *B = tn_get(t->pb);
            long long n, k, m, ii, jj, x;
            if (!A || !B) continue;
            n = A->r; k = A->c; m = B->c;
            if (!A->g) A->g = (double *)calloc((size_t)(A->n > 0 ? A->n : 1), sizeof(double));
            if (!B->g) B->g = (double *)calloc((size_t)(B->n > 0 ? B->n : 1), sizeof(double));
            for (ii = 0; ii < n; ii++)
                for (jj = 0; jj < m; jj++) {
                    double gy = t->g[ii * m + jj];
                    if (gy == 0.0) continue;
                    for (x = 0; x < k; x++) {
                        A->g[ii * k + x] += gy * B->v[x * m + jj];
                        B->g[x * m + jj] += gy * A->v[ii * k + x];
                    }
                }
        } else if (t->op == 4) {                   /* tanh */
            Tn *A = tn_get(t->pa);
            long long k;
            if (!A) continue;
            if (!A->g) A->g = (double *)calloc((size_t)(A->n > 0 ? A->n : 1), sizeof(double));
            for (k = 0; k < A->n; k++) A->g[k] += t->g[k] * (1.0 - t->v[k] * t->v[k]);
        } else if (t->op == 5) {                   /* sigmoid */
            Tn *A = tn_get(t->pa);
            long long k;
            if (!A) continue;
            if (!A->g) A->g = (double *)calloc((size_t)(A->n > 0 ? A->n : 1), sizeof(double));
            for (k = 0; k < A->n; k++) A->g[k] += t->g[k] * t->v[k] * (1.0 - t->v[k]);
        } else if (t->op == 6) {                   /* log */
            Tn *A = tn_get(t->pa);
            long long k;
            if (!A) continue;
            if (!A->g) A->g = (double *)calloc((size_t)(A->n > 0 ? A->n : 1), sizeof(double));
            for (k = 0; k < A->n; k++)
                A->g[k] += t->g[k] / (A->v[k] > 1e-12 ? A->v[k] : 1e-12);
        } else if (t->op == 7) {                   /* mean */
            Tn *A = tn_get(t->pa);
            long long k;
            if (!A) continue;
            if (!A->g) A->g = (double *)calloc((size_t)(A->n > 0 ? A->n : 1), sizeof(double));
            for (k = 0; k < A->n; k++) A->g[k] += t->g[0] / (double)A->n;
        } else if (t->op == 8) {                   /* addbias */
            Tn *A = tn_get(t->pa), *B = tn_get(t->pb);
            long long ii, jj;
            if (!A || !B) continue;
            if (!A->g) A->g = (double *)calloc((size_t)(A->n > 0 ? A->n : 1), sizeof(double));
            if (!B->g) B->g = (double *)calloc((size_t)(B->n > 0 ? B->n : 1), sizeof(double));
            for (ii = 0; ii < A->r; ii++)
                for (jj = 0; jj < A->c; jj++) {
                    A->g[ii * A->c + jj] += t->g[ii * A->c + jj];
                    B->g[jj] += t->g[ii * A->c + jj];
                }
        }
    }
    free(order);
    free(seen);
}

/* ---------- 张量 → 数组（给 .to_list() 与打印用） ---------- */
static Val tn_to_list(int h) {
    Tn *t = tn_get(h);
    Val out = v_arr();
    long long i, j;
    out.a = arr_new(t ? (t->nd == 2 ? t->r : t->n) : 1);
    if (!t) return out;
    if (t->nd == 2) {
        for (i = 0; i < t->r; i++) {
            Val row = v_arr();
            row.a = arr_new(t->c);
            for (j = 0; j < t->c; j++) arr_push(row.a, v_float(t->v[i * t->c + j]));
            arr_push(out.a, row);
        }
    } else {
        for (i = 0; i < t->n; i++) arr_push(out.a, v_float(t->v[i]));
    }
    return out;
}

/* ---------- Adam ---------- */
static int tn_adam_new(Val params, double lr) {
    TnOpt *o;
    long long i;
    if (g_tnopt_n >= 8) {
        rt_throw("RuntimeError", "imporai: Adam 实例太多（上限 8）");
        return -1;
    }
    if (params.t != V_ARR || !params.a || params.a->n < 1) {
        rt_throw("ValueError", "imporai.Adam: 需要非空的参数数组");
        return -1;
    }
    o = &g_tnopt[g_tnopt_n];
    memset(o, 0, sizeof(*o));
    o->lr = lr > 0.0 ? lr : 0.01;
    o->np = (int)params.a->n;
    o->hs = (int *)malloc(sizeof(int) * (size_t)o->np);
    o->m = (double **)calloc((size_t)o->np, sizeof(double *));
    o->v = (double **)calloc((size_t)o->np, sizeof(double *));
    if (!o->hs || !o->m || !o->v) rt_abort("内存不足（Adam）");
    for (i = 0; i < o->np; i++) {
        Tn *t;
        if (!tn_is(params.a->items[i])) {
            rt_throw("ValueError", "imporai.Adam: 参数必须是张量");
            return -1;
        }
        o->hs[i] = tn_h(params.a->items[i]);
        t = tn_get(o->hs[i]);
        o->m[i] = (double *)calloc((size_t)(t->n > 0 ? t->n : 1), sizeof(double));
        o->v[i] = (double *)calloc((size_t)(t->n > 0 ? t->n : 1), sizeof(double));
        if (!o->m[i] || !o->v[i]) rt_abort("内存不足（Adam 状态）");
    }
    return g_tnopt_n++;
}

static Val tn_adam_step(int oi) {
    TnOpt *o = (oi >= 0 && oi < g_tnopt_n) ? &g_tnopt[oi] : NULL;
    int i;
    long long k;
    double b1 = 0.9, b2 = 0.999, eps = 1e-8, c1, c2;
    if (!o) return v_null();
    o->t++;
    c1 = 1.0 - pow(b1, (double)o->t);
    c2 = 1.0 - pow(b2, (double)o->t);
    for (i = 0; i < o->np; i++) {
        Tn *t = tn_get(o->hs[i]);
        if (!t || !t->g) continue;
        for (k = 0; k < t->n; k++) {
            double g = t->g[k];
            o->m[i][k] = b1 * o->m[i][k] + (1.0 - b1) * g;
            o->v[i][k] = b2 * o->v[i][k] + (1.0 - b2) * g * g;
            t->v[k] -= o->lr * (o->m[i][k] / c1) / (sqrt(o->v[i][k] / c2) + eps);
        }
    }
    return v_null();
}

/* ---------- 模型存取 ----------
   格式与 impor/imporai/_optim.py 完全一致（小端）：
     magic "IA1" + count:int32
     每个张量：ndim:int32, shape:int64[ndim], data:double[prod(shape)]
   这样 C 产物存的文件 Python 能读，Python 存的 C 也能读。 */
static Val tn_save_model(Val pathv, Val params) {
    FILE *f;
    long long i, k;
    const char *path = rt_str_of(pathv);
    if (params.t != V_ARR || !params.a) {
        rt_throw("ValueError", "imporai.save_model: 第二个参数要参数数组");
        return v_null();
    }
    f = fopen(path, "wb");
    if (!f) {
        rt_throw("IOError", "imporai.save_model: 打不开文件");
        return v_null();
    }
    fwrite("IA1", 1, 3, f);
    {
        int cnt = (int)params.a->n;
        fwrite(&cnt, sizeof(int), 1, f);
    }
    for (i = 0; i < params.a->n; i++) {
        Tn *t = tn_is(params.a->items[i]) ? tn_get(tn_h(params.a->items[i])) : NULL;
        int nd;
        long long sh[2];
        if (!t) {
            fclose(f);
            rt_throw("ValueError", "imporai.save_model: 参数里有非张量");
            return v_null();
        }
        nd = t->nd;
        if (nd == 2) { sh[0] = t->r; sh[1] = t->c; }
        else { sh[0] = t->n; }
        fwrite(&nd, sizeof(int), 1, f);
        for (k = 0; k < nd; k++) fwrite(&sh[k], sizeof(long long), 1, f);
        for (k = 0; k < t->n; k++) fwrite(&t->v[k], sizeof(double), 1, f);
    }
    fclose(f);
    return v_null();
}

static Val tn_load_model(Val pathv) {
    FILE *f;
    char magic[4];
    int cnt = 0, i, nd;
    Val out = v_arr();
    const char *path = rt_str_of(pathv);
    f = fopen(path, "rb");
    if (!f) {
        rt_throw("IOError", "imporai.load_model: 打不开文件");
        return v_null();
    }
    magic[3] = '\0';
    if (fread(magic, 1, 3, f) != 3 || strcmp(magic, "IA1") != 0) {
        fclose(f);
        rt_throw("ValueError", "imporai.load_model: 不是 imporai 模型文件");
        return v_null();
    }
    if (fread(&cnt, sizeof(int), 1, f) != 1) cnt = 0;
    out.a = arr_new(cnt > 0 ? cnt : 1);
    for (i = 0; i < cnt; i++) {
        long long sh[2];
        long long r, c, k;
        int h;
        if (fread(&nd, sizeof(int), 1, f) != 1) break;
        if (nd < 1 || nd > 2) {
            fclose(f);
            rt_throw("ValueError", "imporai.load_model: ndim 只支持 1 或 2");
            return v_null();
        }
        if (fread(sh, sizeof(long long), (size_t)nd, f) != (size_t)nd) break;
        r = (nd == 2) ? sh[0] : 1;
        c = (nd == 2) ? sh[1] : sh[0];
        h = tn_alloc(r, c, nd);
        g_tn[h].nd = nd;
        for (k = 0; k < r * c; k++)
            if (fread(&g_tn[h].v[k], sizeof(double), 1, f) != 1) break;
        arr_push(out.a, tn_obj(h));
    }
    fclose(f);
    return out;
}

/* ---------- 方法派发（在 rt_method 里先于 obj_call） ---------- */
static Val rt_ai_method(Obj *o, const char *m, Val *args, int n) {
    int h = (int)rt_int(rt_objget(o, "h"));
    if (strcmp(m, "backward") == 0) {
        tn_backward(h);
        return v_null();
    }
    if (strcmp(m, "flat") == 0) {
        Tn *t = tn_get(h);
        int h2 = tn_alloc(1, t->n, 1);
        long long k;
        for (k = 0; k < t->n; k++) g_tn[h2].v[k] = t->v[k];
        return tn_obj(h2);
    }
    if (strcmp(m, "to_list") == 0 || strcmp(m, "tolist") == 0) return tn_to_list(h);
    if (strcmp(m, "zero_grad") == 0) {
        tn_zero_grad(h);
        return v_null();
    }
    if (strcmp(m, "mul") == 0 || strcmp(m, "add") == 0) {
        int ismul = (m[0] == 'm');
        if (n < 1) rt_throw("TypeError", "张量方法需要 1 个参数");
        if (tn_is(args[0])) {
            int h2 = tn_h(args[0]);
            return tn_obj(ismul ? tn_op_mul(h, h2, 0.0) : tn_op_add(h, h2, 0.0));
        }
        {
            double s = rt_num(args[0]);
            return tn_obj(ismul ? tn_op_mul(h, -1, s) : tn_op_add(h, -1, s));
        }
    }
    if (strcmp(m, "sum") == 0) return v_float(tn_get(h)->v[0]);
    rt_throw("AttributeError", "张量没有这个方法");
    return v_null();
}

static Val rt_ai_opt_method(Obj *o, const char *m, Val *args, int n) {
    int oi = (int)rt_int(rt_objget(o, "h"));
    TnOpt *op = (oi >= 0 && oi < g_tnopt_n) ? &g_tnopt[oi] : NULL;
    int i;
    (void)args;
    (void)n;
    if (!op) {
        rt_throw("RuntimeError", "Adam 实例已失效");
        return v_null();
    }
    if (strcmp(m, "zero_grad") == 0) {
        for (i = 0; i < op->np; i++) tn_zero_grad(op->hs[i]);
        return v_null();
    }
    if (strcmp(m, "step") == 0) return tn_adam_step(oi);
    rt_throw("AttributeError", "优化器没有这个方法");
    return v_null();
}

static Val rt_ai_index(Obj *o, Val iv) {
    int h = (int)rt_int(rt_objget(o, "h"));
    Tn *t = tn_get(h);
    long long k = rt_int(iv);
    if (!t) return v_null();
    if (k < 0) k += t->n;
    if (k < 0 || k >= t->n) rt_throw("IndexError", "张量下标越界");
    return v_float(t->v[k]);
}

/* ---------- 内建入口 ---------- */
static int rt_ai_builtin(const char *name, Val *a, int n, Val *out) {
    if (!name) return 0;

    if (!strcmp(name, "randn") || !strcmp(name, "rand_uniform")) {
        long long r, c;
        int nd, h;
        long long k;
        if (!tn_shape_arg(n > 0 ? a[0] : v_null(), &r, &c, &nd)) return 1;
        h = tn_alloc(r, c, nd);
        for (k = 0; k < r * c; k++) g_tn[h].v[k] = tn_gauss();
        *out = tn_obj(h);
        return 1;
    }
    if (!strcmp(name, "zeros") || !strcmp(name, "ones")) {
        long long r, c;
        int nd, h;
        long long k;
        double fill = (name[0] == 'o') ? 1.0 : 0.0;
        if (!tn_shape_arg(n > 0 ? a[0] : v_null(), &r, &c, &nd)) return 1;
        h = tn_alloc(r, c, nd);
        for (k = 0; k < r * c; k++) g_tn[h].v[k] = fill;
        *out = tn_obj(h);
        return 1;
    }
    if (!strcmp(name, "param")) {
        int h;
        if (n < 1 || !tn_is(a[0])) {
            rt_throw("ValueError", "imporai.param: 需要张量");
            *out = v_null();
            return 1;
        }
        h = tn_h(a[0]);
        g_tn[h].req = 1;
        *out = a[0];
        return 1;
    }
    if (!strcmp(name, "tensor")) {
        /* 支持 [[..],[..]] 与 [..] 两种写法 */
        Val src = n > 0 ? a[0] : v_null();
        int h;
        long long i, j;
        if (src.t != V_ARR || !src.a) {
            rt_throw("ValueError", "imporai.tensor: 需要数组");
            *out = v_null();
            return 1;
        }
        if (src.a->n > 0 && src.a->items[0].t == V_ARR) {
            long long rows = src.a->n, cols = src.a->items[0].a ? src.a->items[0].a->n : 0;
            h = tn_alloc(rows, cols > 0 ? cols : 1, 2);
            for (i = 0; i < rows; i++) {
                Val row = src.a->items[i];
                for (j = 0; j < cols; j++)
                    g_tn[h].v[i * cols + j] = (row.a && j < row.a->n) ? rt_num(row.a->items[j]) : 0.0;
            }
        } else {
            h = tn_alloc(1, src.a->n, 1);
            for (i = 0; i < src.a->n; i++) g_tn[h].v[i] = rt_num(src.a->items[i]);
        }
        *out = tn_obj(h);
        return 1;
    }
    if (!strcmp(name, "linear")) {
        int hx, hw, hb;
        if (n < 3 || !tn_is(a[0]) || !tn_is(a[1]) || !tn_is(a[2])) return 0;
        hx = tn_h(a[0]);
        hw = tn_h(a[1]);
        hb = tn_h(a[2]);
        {
            int hm = tn_op_matmul(hx, hw);
            if (hm < 0) { *out = v_null(); return 1; }
            *out = tn_obj(tn_op_addbias(hm, hb));
        }
        return 1;
    }
    if (!strcmp(name, "tanh_t") || !strcmp(name, "sigmoid") || !strcmp(name, "log_t")) {
        int op = (name[0] == 't') ? 4 : ((name[0] == 's') ? 5 : 6);
        if (n < 1 || !tn_is(a[0])) return 0;
        *out = tn_obj(tn_op_un(op, tn_h(a[0])));
        return 1;
    }
    if (!strcmp(name, "mean")) {
        if (n < 1 || !tn_is(a[0])) return 0;
        *out = tn_obj(tn_op_mean(tn_h(a[0])));
        return 1;
    }
    if (!strcmp(name, "add") || !strcmp(name, "mul")) {
        /* 只有出现张量时才接管，免得把别的模块的同名函数抢过来 */
        int ismul = (name[0] == 'm');
        if (n < 2) return 0;
        if (!tn_is(a[0]) && !tn_is(a[1])) return 0;
        if (tn_is(a[0]) && tn_is(a[1]))
            *out = tn_obj(ismul ? tn_op_mul(tn_h(a[0]), tn_h(a[1]), 0.0)
                                : tn_op_add(tn_h(a[0]), tn_h(a[1]), 0.0));
        else if (tn_is(a[0]))
            *out = tn_obj(ismul ? tn_op_mul(tn_h(a[0]), -1, rt_num(a[1]))
                                : tn_op_add(tn_h(a[0]), -1, rt_num(a[1])));
        else
            *out = tn_obj(ismul ? tn_op_mul(tn_h(a[1]), -1, rt_num(a[0]))
                                : tn_op_add(tn_h(a[1]), -1, rt_num(a[0])));
        return 1;
    }
    if (!strcmp(name, "Adam")) {
        int oi = tn_adam_new(n > 0 ? a[0] : v_null(), n > 1 ? rt_num(a[1]) : 0.001);
        Obj *o;
        if (oi < 0) { *out = v_null(); return 1; }
        o = obj_new(g_tnopt_cls);
        rt_objset(o, "h", v_int(oi));
        rt_objset(o, "lr", v_float(g_tnopt[oi].lr));
        *out = v_obj(o);
        return 1;
    }
    if (!strcmp(name, "save_model")) {
        *out = tn_save_model(n > 0 ? a[0] : v_null(), n > 1 ? a[1] : v_null());
        return 1;
    }
    if (!strcmp(name, "load_model")) {
        *out = tn_load_model(n > 0 ? a[0] : v_null());
        return 1;
    }

    return 0;
}

static Val rt_method(Val self, const char *name, Val *args, int n) {
    const char *m = name ? name : "";
    /* v5.17.6：imporai 的张量与优化器对象先自己接走方法（带 n，能判参数个数） */
    if (self.t == V_OBJ && self.o) {
        if (g_tn_cls >= 0 && self.o->cls_id == g_tn_cls) return rt_ai_method(self.o, m, args, n);
        if (g_tnopt_cls >= 0 && self.o->cls_id == g_tnopt_cls) return rt_ai_opt_method(self.o, m, args, n);
    }
    /* datetime 模块在纯 C 侧退化成 g_dt（v_null）：now 当"当前时间戳"，
       strftime 在浮点时间戳上格式化。 */
    if (self.t == V_NULL && strcmp(m, "now") == 0) return rt_host_now();
    if (self.t == V_FLOAT && strcmp(m, "strftime") == 0)
        return rt_host_strftime(self, n > 0 ? args[0] : v_null());
    /* 5.17.5：os.path.* / datetime.* 的退化解（接收者是 g_path / g_dt，均为 V_NULL） */
    if (self.t == V_NULL) {
        Val hv;
        if (rt_host_meth(m, args, n, &hv)) return hv;
    }
    if (self.t == V_OBJ) return obj_call(self.o, m, args, n);
    if (self.t == V_MODULE) {
        Val fn;
        if (mod_find((Mod *)self.o, m, &fn)) {
            if (fn.t == V_FUNC) return rt_call(fn, args, n);
            rt_throw("TypeError", "模块属性不是函数，不能调用");
            return v_null();
        }
        char buf[256];
        snprintf(buf, sizeof(buf), "模块没有属性 %s", m);
        rt_abort(buf);
        return v_null();
    }
    if (self.t == V_DICT) {
        if (strcmp(m, "keys") == 0) return rt_dict_keys(self);
        if (strcmp(m, "values") == 0) return rt_dict_values(self);
        if (strcmp(m, "items") == 0) {
            Val r = v_arr();
            r.a = arr_new(self.a ? self.a->n / 2 : 0);
            if (self.a)
                for (long long i = 0; i + 1 < self.a->n; i += 2)
                    arr_push(r.a, rt_arr_of(2, self.a->items[i], self.a->items[i + 1]));
            return r;
        }
        if (strcmp(m, "get") == 0) {
            if (n < 1) rt_throw("TypeError", "dict.get 至少需要 1 个参数");
            return rt_dict_get_or(self, args[0], n >= 2 ? args[1] : v_null());
        }
        if (strcmp(m, "has") == 0 || strcmp(m, "contains") == 0) {
            if (n < 1) rt_throw("TypeError", "dict.has 需要 1 个参数");
            for (long long i = 0; self.a && i + 1 < self.a->n; i += 2)
                if (rt_key_eq(self.a->items[i], args[0])) return v_bool(1);
            return v_bool(0);
        }
        rt_throw("AttributeError", "字典无此方法");
        return v_null();
    }
    if (self.t == V_STR) {
        const char *s = self.s ? self.s : "";
        if (strcmp(m, "upper") == 0) {
            char *b = strdup(s);
            for (char *p = b; *p; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 32);
            Val r = v_str(b); free(b); return r;
        }
        if (strcmp(m, "lower") == 0) {
            char *b = strdup(s);
            for (char *p = b; *p; p++) if (*p >= 'A' && *p <= 'Z') *p = (char)(*p + 32);
            Val r = v_str(b); free(b); return r;
        }
        if (strcmp(m, "trim") == 0 || strcmp(m, "strip") == 0) {
            const char *a = s; const char *e = s + strlen(s);
            while (*a == ' ' || *a == '\t' || *a == '\r' || *a == '\n') a++;
            while (e > a && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) e--;
            {
                size_t len = (size_t)(e - a);
                char *b = (char *)malloc(len + 1);
                if (!b) rt_abort("内存不足");
                memcpy(b, a, len); b[len] = '\0';
                Val r = v_str(b); free(b); return r;
            }
        }
        if (strcmp(m, "replace") == 0) {
            if (n < 2) rt_throw("TypeError", "replace 需要 2 个参数");
            const char *from = rt_str_of(args[0]);
            const char *to = rt_str_of(args[1]);
            size_t fl = strlen(from), tl = strlen(to), cap = strlen(s) * 2 + 8, used = 0;
            char *b = (char *)malloc(cap);
            const char *p = s;
            if (!b) rt_abort("内存不足");
            while (*p) {
                const char *hit = fl ? strstr(p, from) : NULL;
                if (!hit || hit > p + strlen(p)) {
                    size_t rest = strlen(p);
                    if (used + rest + 1 > cap) { cap = (used + rest + 8) * 2; b = (char *)realloc(b, cap); if (!b) rt_abort("内存不足"); }
                    memcpy(b + used, p, rest); used += rest; b[used] = '\0'; break;
                }
                size_t seg = (size_t)(hit - p);
                if (used + seg + tl + 1 > cap) { cap = (used + seg + tl + 8) * 2; b = (char *)realloc(b, cap); if (!b) rt_abort("内存不足"); }
                memcpy(b + used, p, seg); used += seg;
                memcpy(b + used, to, tl); used += tl; b[used] = '\0';
                p = hit + fl;
            }
            if (!*s) { b[0] = '\0'; }
            {
                Val r = v_str(b); free(b); return r;
            }
        }
        if (strcmp(m, "starts_with") == 0 || strcmp(m, "startsWith") == 0
            || strcmp(m, "startswith") == 0) {
            if (n < 1) return v_bool(0);
            return v_bool(strncmp(s, rt_str_of(args[0]), strlen(rt_str_of(args[0]))) == 0);
        }
        if (strcmp(m, "ends_with") == 0 || strcmp(m, "endsWith") == 0
            || strcmp(m, "endswith") == 0) {
            size_t sl, al;
            if (n < 1) return v_bool(0);
            sl = strlen(s); al = strlen(rt_str_of(args[0]));
            return v_bool(sl >= al && strcmp(s + sl - al, rt_str_of(args[0])) == 0);
        }
        if (strcmp(m, "find") == 0) {
            const char *hit;
            if (n < 1) return v_int(-1);
            hit = strstr(s, rt_str_of(args[0]));
            return v_int(hit ? rt_u8len_prefix(s, hit) : -1);
        }
        if (strcmp(m, "split") == 0) {
            /* v4.3.2：此前字符串 split 完全缺失，`use std.text` 的程序编 exe
               必抛 E1006。这里补上与解释器一致的语义：带分隔符按分隔符切；
               不带参数按连续空白切并丢弃空段；第二参数是 maxsplit。 */
            Val r = v_arr();
            r.a = arr_new(4);   /* v_arr() 只置类型，容器要单独分配 */
            if (n < 1) {
                const char *p = s;
                while (*p) {
                    const char *q;
                    while (*p == ' ' || *p == '\t' || *p == '\n'
                           || *p == '\r' || *p == '\v' || *p == '\f') p++;
                    if (!*p) break;
                    q = p;
                    while (*q && !(*q == ' ' || *q == '\t' || *q == '\n'
                                   || *q == '\r' || *q == '\v' || *q == '\f')) q++;
                    arr_push(r.a, rt_vstr_range(p, (size_t)(q - p)));
                    p = q;
                }
                return r;
            } else {
                const char *sep = rt_str_of(args[0]);
                size_t sl = strlen(sep);
                const char *p = s;
                long long left = (n >= 2) ? rt_int(args[1]) : -1;
                if (sl == 0) {
                    rt_throw("ValueError", "split 的分隔符不能为空");
                    return r;
                }
                while (1) {
                    const char *hit = strstr(p, sep);
                    if (!hit || left == 0) {
                        arr_push(r.a, rt_vstr_range(p, strlen(p)));
                        break;
                    }
                    arr_push(r.a, rt_vstr_range(p, (size_t)(hit - p)));
                    p = hit + sl;
                    if (left > 0) left--;
                }
                return r;
            }
        }
        rt_throw("AttributeError", "字符串无此方法");
        return v_null();
    }
    if (self.t == V_ARR) {
        if (strcmp(m, "append") == 0 || strcmp(m, "push") == 0) {
            if (n < 1) rt_throw("TypeError", "append 需要 1 个参数");
            return rt_arrappend(self, args[0]);
        }
        if (strcmp(m, "pop") == 0) return rt_arrpop(self);
        if (strcmp(m, "len") == 0 || strcmp(m, "size") == 0) return rt_len(self);
        /* v5.17.6：补 Python 语义的列表方法。此前只有 append/push/pop/len，
           snake 的 --smoke 直接卡在 snake.insert(0, ...) 上。 */
        if (strcmp(m, "insert") == 0) {
            long long i, n0;
            if (n < 2) rt_throw("TypeError", "insert 需要 2 个参数");
            if (self.a->n >= self.a->cap) {
                self.a->cap = self.a->cap > 0 ? self.a->cap * 2 : 8;
                self.a->items = (Val *)realloc(self.a->items,
                                               sizeof(Val) * (size_t)self.a->cap);
                if (!self.a->items) rt_abort("内存不足");
            }
            n0 = self.a->n;
            i = rt_int(args[0]);
            if (i < 0) { i += n0; if (i < 0) i = 0; }
            if (i > n0) i = n0;
            memmove(self.a->items + i + 1, self.a->items + i,
                    sizeof(Val) * (size_t)(n0 - i));
            self.a->items[i] = rt_val_dup(args[1]);
            self.a->n = n0 + 1;
            return v_null();
        }
        if (strcmp(m, "index") == 0) {
            long long k;
            if (n < 1) rt_throw("TypeError", "index 需要 1 个参数");
            for (k = 0; k < self.a->n; k++)
                if (rt_val_eq(self.a->items[k], args[0])) return v_int(k);
            rt_throw("ValueError", "index: 元素不在数组里");
            return v_int(-1);
        }
        if (strcmp(m, "remove") == 0) {
            long long k;
            if (n < 1) rt_throw("TypeError", "remove 需要 1 个参数");
            for (k = 0; k < self.a->n; k++) {
                if (rt_val_eq(self.a->items[k], args[0])) {
                    memmove(self.a->items + k, self.a->items + k + 1,
                            sizeof(Val) * (size_t)(self.a->n - k - 1));
                    self.a->n--;
                    return v_null();
                }
            }
            rt_throw("ValueError", "remove: 元素不在数组里");
            return v_null();
        }
        if (strcmp(m, "count") == 0) {
            long long k, c = 0;
            if (n < 1) rt_throw("TypeError", "count 需要 1 个参数");
            for (k = 0; k < self.a->n; k++)
                if (rt_val_eq(self.a->items[k], args[0])) c++;
            return v_int(c);
        }
        if (strcmp(m, "extend") == 0) {
            long long k;
            if (n < 1 || args[0].t != V_ARR || !args[0].a)
                rt_throw("TypeError", "extend 需要 1 个数组参数");
            for (k = 0; k < args[0].a->n; k++)
                arr_push(self.a, rt_val_dup(args[0].a->items[k]));
            return v_null();
        }
        if (strcmp(m, "reverse") == 0) {
            long long i2, j2;
            for (i2 = 0, j2 = self.a->n - 1; i2 < j2; i2++, j2--) {
                Val t2 = self.a->items[i2];
                self.a->items[i2] = self.a->items[j2];
                self.a->items[j2] = t2;
            }
            return v_null();
        }
        if (strcmp(m, "clear") == 0) { self.a->n = 0; return v_null(); }
        if (strcmp(m, "copy") == 0) {
            Val r2 = v_arr();
            long long k;
            r2.a = arr_new(self.a->n > 0 ? self.a->n : 4);
            for (k = 0; k < self.a->n; k++) arr_push(r2.a, rt_val_dup(self.a->items[k]));
            return r2;
        }
        rt_throw("AttributeError", "数组无此方法");
        return v_null();
    }
    rt_throw("AttributeError", "该类型不支持方法调用");
    return v_null();
}
static Val rt_supercall(Obj *o, const char *from_cls, const char *name, Val *args, int n) {
    (void)n;
    if (!o) rt_abort("空对象 super");
    int cid = from_cls ? cls_id_of(from_cls) : -1;
    if (cid >= 0 && g_cls_tab[cid]->base)
        cid = cls_id_of(g_cls_tab[cid]->base);
    else
        cid = -1;
    while (cid >= 0) {
        const Method *ms = cls_methods(cid);
        for (const Method *m = ms; m && m->name; m++)
            if (strcmp(m->name, name) == 0) return m->fn(o, args);
        cid = g_cls_tab[cid]->base ? cls_id_of(g_cls_tab[cid]->base) : -1;
    }
    rt_abort("super 未找到方法");
    return v_null();
}
static Val rt_new(const char *clsname, Val *args, int n) {
    int cid = cls_id_of(clsname);
    if (cid < 0) rt_abort("未定义的类");
    Obj *o = obj_new(cid);
    /* 5.17.9：字段初始化要沿父类链跑一遍（父在前、子在后，同名由子覆盖）。
       以前只跑本类的 init_fields，于是 `class 子(父)` 的实例读父类声明的字段
       直接报 E1006「没有属性」，而参考实现里 `b.x` 正常取到 7。 */
    {
        int chain[64];
        int cn = 0, ic0 = cid;
        while (ic0 >= 0 && cn < 64) {
            chain[cn++] = ic0;
            const char *b0 = g_cls_tab[ic0]->base;
            ic0 = (b0 && b0[0]) ? cls_id_of(b0) : -1;
        }
        for (int i = cn - 1; i >= 0; i--)
            if (g_cls_tab[chain[i]]->init_fields) g_cls_tab[chain[i]]->init_fields(o);
    }
    const Method *found = NULL;
    int ic = cid;
    while (ic >= 0 && !found) {
        const Method *ms = cls_methods(ic);
        for (const Method *m = ms; m && m->name; m++)
            if (strcmp(m->name, "__init__") == 0) { found = m; break; }
        ic = g_cls_tab[ic]->base ? cls_id_of(g_cls_tab[ic]->base) : -1;
    }
    if (found) found->fn(o, args);
    return v_obj(o);
}

/* ---------- 命令行参数（imporc 生成的 main 传入） ---------- */
static int g_argc = 0;
static char **g_argv = NULL;
static char g_exedir[4096] = ".";
static void rt_args_init(int argc, char **argv) {
    g_argc = argc;
    g_argv = argv;
    /* 5.17.5：宿主 stdlib 兼容层的常量/句柄在这里就位（pi、字母表、datetime） */
    rt_host_init();
    rt_host_init2();
    /* v5.19：这里只抬高上界，不能覆盖——main 已经用 rt_gc_stack_init() 记过更靠栈底的探针，
       而本函数有 8KB 的 wpath 缓冲，探针位置很深，覆盖会把上界打回内层。 */
    gc_note_stack();
    {
        int have_dir = 0;
#ifdef _WIN32
        /* Windows 的 argv[0] 是 ANSI 代码页字节，含中文路径会与 UTF-8 字符串混用；
           直接取宽字符模块路径再转 UTF-8，exedir() 在任何代码页下都可用。 */
        wchar_t wpath[4096];
        if (GetModuleFileNameW(NULL, wpath, (DWORD)(sizeof(wpath) / sizeof(wpath[0]))) > 0
            && WideCharToMultiByte(CP_UTF8, 0, wpath, -1, g_exedir,
                                   (int)sizeof(g_exedir), NULL, NULL) > 0) {
            have_dir = 1;
        }
#endif
        if (!have_dir && argc > 0 && argv && argv[0] && argv[0][0]) {
            size_t n = strlen(argv[0]);
            if (n >= sizeof(g_exedir)) n = sizeof(g_exedir) - 1;
            memcpy(g_exedir, argv[0], n);
            g_exedir[n] = '\0';
            have_dir = 1;
        }
        if (have_dir) {
            char *s1 = strrchr(g_exedir, '\\');
            char *s2 = strrchr(g_exedir, '/');
            char *s = NULL;
            if (s1 && s2) s = s1 > s2 ? s1 : s2;
            else s = s1 ? s1 : s2;
            if (s) *s = '\0';
            else strcpy(g_exedir, ".");
        } else {
            strcpy(g_exedir, ".");
        }
    }
}
static Val rt_args(void) {
    Val r = v_arr();
    r.a = arr_new(g_argc > 1 ? g_argc - 1 : 0);
    for (int k = 1; k < g_argc; k++) {
#ifdef _WIN32
        /* CRT 的 main 收到的是 ANSI argv；Impor 字符串统一 UTF-8，
           不转换会让中文路径变成 U+FFFD，tcc/重命名都无法使用。 */
        wchar_t warg[4096];
        char uarg[8192];
        if (MultiByteToWideChar(CP_ACP, 0, g_argv[k], -1, warg, 4096) > 0 &&
            WideCharToMultiByte(CP_UTF8, 0, warg, -1, uarg, 8192, NULL, NULL) > 0) {
            arr_push(r.a, v_str(uarg));
            continue;
        }
#endif
        arr_push(r.a, v_str(g_argv[k]));
    }
    return r;
}
/* 当前可执行文件所在目录；供自举编译器定位随包运行时。 */
static Val rt_exedir(void) { return v_str(g_exedir); }

static Val rt_len(Val v) {
    long long gv;
    if (v.t == V_STR) return v_int(rt_u8len(v.s));   /* v3.3：按字符计数 */
    if (v.t == V_ARR) return v_int(v.a ? v.a->n : 0);
    if (v.t == V_DICT) return v_int(v.a ? v.a->n / 2 : 0);
    /* 6.0：取值序列（yield 的产物）也有长度 */
    if (rt_gen_vals_len(v, &gv)) return v_int(gv);
    rt_abort("len 需要字符串、数组或字典");
    return v_int(0);
}

/* v3.3：统一下标访问——字符串取字符（UTF-8），数组取元素 */
static Val rt_index(Val c, Val i) {
    if (tn_is(c)) return rt_ai_index(c.o, i);
    if (c.t == V_DICT) return rt_dict_get(c, i);
    if (c.t == V_STR) {
        const char *s = c.s ? c.s : "";
        long long k = rt_int(i);
        long long n = rt_u8len(s);
        const char *p;
        size_t w;
        char *buf;
        Val r;
        if (k < 0) k += n;
        if (k < 0 || k >= n) rt_abort("string index out of range");
        p = rt_u8_at(s, k, &w);
        if (!p) rt_abort("string index out of range");
        buf = (char *)malloc(w + 1);
        if (!buf) rt_abort("内存不足");
        memcpy(buf, p, w);
        buf[w] = '\0';
        return rt_str_own(buf);
    }
    return rt_arr_get(c, i);
}

/* ================= v4.2 切片 =================
   Python 语义：start/end 省略用 v_null() 表示，step 省略等价 1。
   负索引按“从末尾数”解释，越界自动裁剪。 */
static long long rt_slice_start(long long n, Val v, long long step) {
    long long x;
    if (v.t == V_NULL) return step > 0 ? 0 : n - 1;
    x = rt_int(v);
    if (x < 0) x += n;
    if (step > 0) { if (x < 0) x = 0; if (x > n) x = n; }
    else { if (x < -1) x = -1; if (x > n - 1) x = n - 1; }
    return x;
}
static long long rt_slice_end(long long n, Val v, long long step) {
    long long x;
    if (v.t == V_NULL) return step > 0 ? n : -1;
    x = rt_int(v);
    if (x < 0) x += n;
    if (step > 0) { if (x < 0) x = 0; if (x > n) x = n; }
    else { if (x < -1) x = -1; if (x > n - 1) x = n - 1; }
    return x;
}
static Val rt_slice(Val c, Val start, Val end, Val stepv) {
    long long n, step, from, to, i;
    if (c.t == V_DICT) rt_throw("TypeError", "字典不支持切片");
    if (c.t != V_STR && (c.t != V_ARR || !c.a)) rt_throw("TypeError", "切片需要字符串或数组");
    step = stepv.t == V_NULL ? 1 : rt_int(stepv);
    if (step == 0) rt_throw("ValueError", "切片 step 不能为 0");
    n = c.t == V_STR ? rt_u8len(c.s) : c.a->n;
    from = rt_slice_start(n, start, step);
    to = rt_slice_end(n, end, step);
    if (c.t == V_ARR) {
        Val r = v_arr();
        long long cnt = 0;
        if (step > 0) for (i = from; i < to; i += step) cnt++;
        else for (i = from; i > to; i += step) cnt++;
        r.a = arr_new(cnt);
        if (step > 0) for (i = from; i < to; i += step) arr_push(r.a, rt_val_dup(c.a->items[i]));
        else for (i = from; i > to; i += step) arr_push(r.a, rt_val_dup(c.a->items[i]));
        return r;
    } else {
        const char *s = c.s ? c.s : "";
        size_t cap = 8, used = 0;
        char *buf = (char *)malloc(cap);
        if (!buf) rt_abort("内存不足");
        buf[0] = '\0';
        if (step > 0) {
            for (i = from; i < to; i += step) {
                size_t w; const char *p = rt_u8_at(s, i, &w);
                if (!p) break;
                if (used + w + 1 > cap) { while (used + w + 1 > cap) cap *= 2; buf = (char *)realloc(buf, cap); if (!buf) rt_abort("内存不足"); }
                memcpy(buf + used, p, w); used += w; buf[used] = '\0';
            }
        } else {
            for (i = from; i > to; i += step) {
                size_t w; const char *p = rt_u8_at(s, i, &w);
                if (!p) break;
                if (used + w + 1 > cap) { while (used + w + 1 > cap) cap *= 2; buf = (char *)realloc(buf, cap); if (!buf) rt_abort("内存不足"); }
                memcpy(buf + used, p, w); used += w; buf[used] = '\0';
            }
        }
        {
            Val r = v_str(buf);
            free(buf);
            return r;
        }
    }
}

static Val rt_str_repeat(const char *s, long long n) {
    size_t len = s ? strlen(s) : 0;
    char *buf, *p;
    long long k;
    Val r;
    if (n <= 0 || len == 0) return v_str("");
    if ((double)len * (double)n > 200000000.0) rt_abort("内存不足：字符串重复结果过大");
    buf = (char *)malloc(len * (size_t)n + 1);
    if (!buf) rt_abort("内存不足");
    p = buf;
    for (k = 0; k < n; k++) { memcpy(p, s, len); p += len; }
    *p = '\0';
    return rt_str_own(buf);
}
static Val rt_sub(Val a, Val b) {
    /* 5.17.13：整数直判，避开下面的对象/浮点/字符串分支 */
    if (a.t == V_INT && b.t == V_INT) return v_int(rt_ck_sub(a.i, b.i));
    if (a.t == V_OBJ || b.t == V_OBJ) {
        Val r;
        if (rt_obj_binop(a, b, "-", &r)) return r;
    }
    if (a.t == V_FLOAT || b.t == V_FLOAT) return v_float(rt_num(a) - rt_num(b));
    return v_int(rt_ck_sub(rt_int(a), rt_int(b)));
}
static Val rt_mul(Val a, Val b) {
    /* 5.17.13：整数直判，跳过对象/字符串/浮点分支 */
    if (a.t == V_INT && b.t == V_INT) return v_int(rt_ck_mul(a.i, b.i));
    if (a.t == V_OBJ || b.t == V_OBJ) {
        Val r;
        if (rt_obj_binop(a, b, "*", &r)) return r;
    }
    /* 对齐解释器：字符串 * 整数 = 重复；字符串 * 浮点报 TypeError */
    if (a.t == V_STR) {
        if (b.t == V_FLOAT) rt_abort("TypeError: 字符串只能与整数相乘");
        return rt_str_repeat(a.s, rt_int(b));
    }
    if (b.t == V_STR) {
        if (a.t == V_FLOAT) rt_abort("TypeError: 字符串只能与整数相乘");
        return rt_str_repeat(b.s, rt_int(a));
    }
    if (a.t == V_FLOAT || b.t == V_FLOAT) return v_float(rt_num(a) * rt_num(b));
    return v_int(rt_ck_mul(rt_int(a), rt_int(b)));
}
static Val rt_div(Val a, Val b) {
    double d = rt_num(b);
    if (d == 0) rt_throw("ZeroDivisionError", "division by zero");
    return v_float(rt_num(a) / d);
}
static Val rt_mod(Val a, Val b) {
    if (a.t == V_FLOAT || b.t == V_FLOAT) {
        double d = rt_num(b);
        if (d == 0) rt_throw("ZeroDivisionError", "integer division or modulo by zero");
        return v_float(rt_fmod_py(rt_num(a), d));
    }
    long long d = rt_int(b);
    if (d == 0) rt_throw("ZeroDivisionError", "integer modulo by zero");
    long long r = rt_int(a) % d;
    if (r != 0 && ((r < 0) != (d < 0))) r += d;  /* Python 取正模语义 */
    return v_int(r);
}
static Val rt_neg(Val a) {
    if (a.t == V_FLOAT) return v_float(-a.f);
    if (rt_int(a) == LLONG_MIN) rt_abort("整数溢出：超出 64 位有符号整数范围（取负）");
    return v_int(-rt_int(a));
}
static Val rt_not(Val a) { return v_bool(!rt_truth(a)); }
static Val rt_and(Val a, Val b) { return rt_truth(a) ? b : a; }
static Val rt_or(Val a, Val b) { return rt_truth(a) ? a : b; }

/* 5.17.x（内核档）：位运算。只接受整数（bool 按 0/1 算），浮点/字符串/容器
   一律 TypeError —— 与解释器、native64 同一口径，不做隐式转换。
   移位计数取低 6 位（x86 语义）；<< 不查溢出，它是位型操作，
   1 << 63 必须给出 0x8000000000000000 这个位型（页表 NX 位靠它）。 */
static long long rt_bit_operand(Val a, const char *op) {
    (void)op;
    if (a.t != V_INT && a.t != V_BOOL && a.t != V_NULL)
        rt_abort("TypeError: 位运算的操作数必须是整数（Impor 不做隐式转换）");
    if (a.t == V_NULL) return 0;
    return a.i;
}
static Val rt_bit_and(Val a, Val b) {
    return v_int(rt_bit_operand(a, "&") & rt_bit_operand(b, "&"));
}
static Val rt_bit_or(Val a, Val b) {
    return v_int(rt_bit_operand(a, "|") | rt_bit_operand(b, "|"));
}
static Val rt_bit_xor(Val a, Val b) {
    return v_int(rt_bit_operand(a, "^") ^ rt_bit_operand(b, "^"));
}
static Val rt_bit_not(Val a) { return v_int(~rt_bit_operand(a, "~")); }
static Val rt_bit_shl(Val a, Val b) {
    long long n = rt_bit_operand(b, "<<");
    if (n < 0) rt_throw("ValueError", "移位计数不能为负");
    return v_int((long long)((unsigned long long)rt_bit_operand(a, "<<")
                             << (n & 63)));
}
static Val rt_bit_shr(Val a, Val b) {
    long long n = rt_bit_operand(b, ">>");
    if (n < 0) rt_throw("ValueError", "移位计数不能为负");
    return v_int(rt_bit_operand(a, ">>") >> (n & 63));
}

static int rt_cmp_i(Val a, Val b) {
    /* -2 表示不可比较；-1/0/1 为比较结果 */
    if (a.t == V_STR && b.t == V_STR) {
        if (a.s == b.s) return 0;   /* 5.18.14：同一个共享串（短串缓存/字面量）直接相等 */
        int c = strcmp(a.s ? a.s : "", b.s ? b.s : "");
        return c < 0 ? -1 : (c > 0 ? 1 : 0);
    }
    if (rt_isnum(a) && rt_isnum(b)) {
        if ((a.t == V_INT || a.t == V_BOOL) && (b.t == V_INT || b.t == V_BOOL)) {
            long long x = (a.t == V_BOOL) ? (a.i ? 1 : 0) : a.i;
            long long y = (b.t == V_BOOL) ? (b.i ? 1 : 0) : b.i;
            return x < y ? -1 : (x > y ? 1 : 0);
        }
        double x = rt_num(a), y = rt_num(b);
        return x < y ? -1 : (x > y ? 1 : 0);
    }
    if (a.t == V_BOOL && b.t == V_BOOL) {
        return a.i < b.i ? -1 : (a.i > b.i ? 1 : 0);
    }
    if (a.t == V_NULL && b.t == V_NULL) return 0;
    return -2;
}
static int rt_val_eq(Val a, Val b) {
    if (rt_isnum(a) && rt_isnum(b)) return rt_num_eq_exact(a, b);
    if (a.t != b.t) return 0;
    if (a.t == V_NULL) return 1;
    if (a.t == V_STR) return a.s == b.s || strcmp(a.s ? a.s : "", b.s ? b.s : "") == 0;
    if (a.t == V_BOOL) return a.i == b.i;
    if (a.t == V_OBJ) return rt_obj_eqv(a, b);
    if (a.t == V_FUNC) return a.fn == b.fn;
    if (a.t == V_MODULE) {
        Mod *ma = (Mod *)a.o, *mb = (Mod *)b.o;
        if (!ma || !mb) return ma == mb;
        return strcmp(ma->name ? ma->name : "", mb->name ? mb->name : "") == 0;
    }
    if (a.t == V_ARR) {
        if (!a.a || !b.a) return a.a == b.a;
        if (a.a->n != b.a->n) return 0;
        for (long long i = 0; i < a.a->n; i++)
            if (!rt_val_eq(a.a->items[i], b.a->items[i])) return 0;
        return 1;
    }
    if (a.t == V_DICT) {
        if (!a.a || !b.a) return a.a == b.a;
        if (a.a->n != b.a->n) return 0;
        for (long long i = 0; i + 1 < a.a->n; i += 2) {
            int found = 0;
            for (long long j = 0; j + 1 < b.a->n; j += 2) {
                if (rt_key_eq(a.a->items[i], b.a->items[j])) {
                    found = 1;
                    if (!rt_val_eq(a.a->items[i + 1], b.a->items[j + 1])) return 0;
                    break;
                }
            }
            if (!found) return 0;
        }
        return 1;
    }
    return a.i == b.i;
}
static Val rt_expect(Val actual, Val expected, Val label) {
    if (rt_val_eq(actual, expected)) return actual;
    {
        char msg[640];
        Val a = rt_repr(actual), e = rt_repr(expected);
        snprintf(msg, sizeof(msg), "%s：期望 %s，实际 %s",
                 label.s && *label.s ? label.s : "expect",
                 e.s ? e.s : "", a.s ? a.s : "");
        rt_throw("AssertionError", msg);
    }
    return v_null();
}
static Val rt_cmp(Val a, Val b, const char *op) {
    /* 5.17.13：整数对整数的比较走直判，跳过三次 strcmp(op, ...)。
       语义与下面完全一致（rt_cmp_i 对 int/int 就是数值比较），只是省掉字符串比较。 */
    if (a.t == V_INT && b.t == V_INT && op && op[0]) {
        int eq = (op[1] == '=');
        if (op[1] == '\0' || (eq && op[2] == '\0')) {
            switch (op[0]) {
            case '<': return v_bool(eq ? a.i <= b.i : a.i < b.i);
            case '>': return v_bool(eq ? a.i >= b.i : a.i > b.i);
            case '=': if (eq) return v_bool(a.i == b.i); break;
            case '!': if (eq) return v_bool(a.i != b.i); break;
            }
        }
    }
    if (strcmp(op, "==") == 0) {
        if (a.t == V_NULL && b.t == V_NULL) return v_bool(1);
        if (a.t == V_STR && b.t == V_STR) return v_bool(a.s == b.s || strcmp(a.s, b.s) == 0);
        if (a.t == V_BOOL && b.t == V_BOOL) return v_bool(a.i == b.i);
        if (rt_isnum(a) && rt_isnum(b)) return v_bool(rt_num_eq_exact(a, b));
        return v_bool(rt_val_eq(a, b));
    }
    if (strcmp(op, "!=") == 0) {
        Val e = rt_cmp(a, b, "==");
        return v_bool(!rt_truth(e));
    }
    int c = rt_cmp_i(a, b);
    if (c == -2) rt_abort("类型不可比较");
    if (strcmp(op, "<") == 0) return v_bool(c < 0);
    if (strcmp(op, ">") == 0) return v_bool(c > 0);
    if (strcmp(op, "<=") == 0) return v_bool(c <= 0);
    if (strcmp(op, ">=") == 0) return v_bool(c >= 0);
    rt_abort("未知比较运算符");
    return v_bool(0);
}

/* 5.17.13：运算符内联。tcc 在 -O0 下不做内联，`a + b` 每次都是一次真实函数调用。
   这里的语句表达式让「整数 × 整数」在调用点直接算完，其它类型才落回原函数；
   与原来的先左后右求值顺序、溢出检查、报错文案完全一致。 */
/* 5.17.13：把已经发出去的 rt_add/rt_sub/rt_mul 调用点在预处理阶段改写成上面的内联宏。
   这样不用重建编译器，旧编译器产出的 C 也能吃到这份快路径。
   别名函数在宏生效之前就绑定了原函数，宏内部回退时用别名，避免自我展开。 */
static Val rt_add_fn(Val a, Val b) { return rt_add(a, b); }
static Val rt_sub_fn(Val a, Val b) { return rt_sub(a, b); }
static Val rt_mul_fn(Val a, Val b) { return rt_mul(a, b); }
static Val rt_cmp_fn(Val a, Val b, const char *op) { return rt_cmp(a, b, op); }
#define rt_add(A, B) ({ Val _ra = (A), _rb = (B); \
    (_ra.t == V_INT && _rb.t == V_INT) ? v_int(rt_ck_add(_ra.i, _rb.i)) : rt_add_fn(_ra, _rb); })
#define rt_sub(A, B) ({ Val _ra = (A), _rb = (B); \
    (_ra.t == V_INT && _rb.t == V_INT) ? v_int(rt_ck_sub(_ra.i, _rb.i)) : rt_sub_fn(_ra, _rb); })
#define rt_mul(A, B) ({ Val _ra = (A), _rb = (B); \
    (_ra.t == V_INT && _rb.t == V_INT) ? v_int(rt_ck_mul(_ra.i, _rb.i)) : rt_mul_fn(_ra, _rb); })

/* 5.18.1：给编译器直接发出的 RT_ADD / RT_CMP_* 等大写名字补定义。
   必须放在 rt_add_fn/rt_sub_fn/rt_mul_fn 之后，且回退时用 *_fn 别名 ——
   否则宏体里的 rt_add(...) 会被上面的 rt_add 宏再次展开，变成自引用初始化。 */
#define RT_ADD(A, B) ({ Val _ra = (A), _rb = (B); \
    (_ra.t == V_INT && _rb.t == V_INT) ? v_int(rt_ck_add(_ra.i, _rb.i)) : rt_add_fn(_ra, _rb); })
#define RT_SUB(A, B) ({ Val _ra = (A), _rb = (B); \
    (_ra.t == V_INT && _rb.t == V_INT) ? v_int(rt_ck_sub(_ra.i, _rb.i)) : rt_sub_fn(_ra, _rb); })
#define RT_MUL(A, B) ({ Val _ra = (A), _rb = (B); \
    (_ra.t == V_INT && _rb.t == V_INT) ? v_int(rt_ck_mul(_ra.i, _rb.i)) : rt_mul_fn(_ra, _rb); })
#define RT_CMP_LT(A, B) ({ Val _ra = (A), _rb = (B); \
    (_ra.t == V_INT && _rb.t == V_INT) ? v_bool(_ra.i < _rb.i) : rt_cmp_fn(_ra, _rb, "<"); })
#define RT_CMP_LE(A, B) ({ Val _ra = (A), _rb = (B); \
    (_ra.t == V_INT && _rb.t == V_INT) ? v_bool(_ra.i <= _rb.i) : rt_cmp_fn(_ra, _rb, "<="); })
#define RT_CMP_GT(A, B) ({ Val _ra = (A), _rb = (B); \
    (_ra.t == V_INT && _rb.t == V_INT) ? v_bool(_ra.i > _rb.i) : rt_cmp_fn(_ra, _rb, ">"); })
#define RT_CMP_GE(A, B) ({ Val _ra = (A), _rb = (B); \
    (_ra.t == V_INT && _rb.t == V_INT) ? v_bool(_ra.i >= _rb.i) : rt_cmp_fn(_ra, _rb, ">="); })
#define RT_CMP_EQ(A, B) ({ Val _ra = (A), _rb = (B); \
    (_ra.t == V_INT && _rb.t == V_INT) ? v_bool(_ra.i == _rb.i) : rt_cmp_fn(_ra, _rb, "=="); })
#define RT_CMP_NE(A, B) ({ Val _ra = (A), _rb = (B); \
    (_ra.t == V_INT && _rb.t == V_INT) ? v_bool(_ra.i != _rb.i) : rt_cmp_fn(_ra, _rb, "!="); })

/* ---------- 打印 ---------- */
static void rt_pstr(const char *s) { printf("%s", s ? s : ""); fflush(stdout); }
static void rt_print_val(Val v) { Val s = rt_tostr(v); printf("%s", s.s); fflush(stdout); }
static void rt_print_nl(void) { printf("\n"); fflush(stdout); }
/* 5.17.12: write(x) -- 原样写出，不加分隔符也不加换行。
   给 LSP / DAP 这类要按字节控制 stdout 的程序用（Content-Length 头不能多一个 \n）。 */
static void rt_write_val(Val v) { Val s = rt_tostr(v); printf("%s", s.s); fflush(stdout); }
static void rt_print_sep(void) { printf(" "); fflush(stdout); }

/* ---------- 输入 ---------- */
static Val rt_input(Val prompt) {
    const char *p = rt_str_of(prompt);
    if (p[0]) { printf("%s", p); fflush(stdout); }
    static char buf[4096];
    if (!fgets(buf, sizeof(buf), stdin)) return v_str("");
    buf[strcspn(buf, "\r\n")] = '\0';
    return v_str(buf);
}
static Val rt_inputstr(Val prompt) {
    const char *p = rt_str_of(prompt);
    if (p[0]) { printf("%s", p); fflush(stdout); }
    static char buf[4096];
    if (!fgets(buf, sizeof(buf), stdin)) return v_str("\n");
    buf[strcspn(buf, "\r\n")] = '\0';
    size_t n = strlen(buf);
    char *nb = (char *)malloc(n + 2);
    if (!nb) rt_abort("内存不足");
    memcpy(nb, buf, n);
    nb[n] = '\n';
    nb[n + 1] = '\0';
    return v_str(nb);
}

/* ---------- 转换 ---------- */
static Val rt_to_num(Val v) {
    if (rt_isnum(v)) return v;
    const char *s = v.t == V_STR ? (v.s ? v.s : "") : "";
    while (*s == ' ' || *s == '\t' || *s == '\n') s++;
    if (!*s) return v_int(0);
    if (strchr(s, '.') || strchr(s, 'e') || strchr(s, 'E')) {
        return v_float(strtod(s, NULL));
    }
    return v_int(atoll(s));
}
static Val rt_to_int(Val v) {
    if (v.t == V_INT) return v;
    if (v.t == V_FLOAT) return v_int((long long)v.f);
    if (v.t == V_BOOL) return v_int(v.i ? 1 : 0);
    if (v.t == V_STR) {
        const char *s = v.s ? v.s : "";
        while (*s == ' ' || *s == '\t' || *s == '\n') s++;
        return v_int(atoll(s));
    }
    return v_int(0);
}
static Val rt_type(Val v) {
    switch (v.t) {
        case V_NULL: return v_str("none");
        case V_INT: return v_str("int");
        case V_FLOAT: return v_str("float");
        case V_STR: return v_str("str");
        case V_BOOL: return v_str("bool");
        case V_ARR: return v_str("list");
        case V_DICT: return v_str("dict");
        case V_FUNC: return v_str("function");
        case V_MODULE: return v_str("module");
        case V_OBJ:
            if (v.o && v.o->cls_id >= 0 && v.o->cls_id < g_cls_n && g_cls_tab[v.o->cls_id])
                return v_str(g_cls_tab[v.o->cls_id]->disp ? g_cls_tab[v.o->cls_id]->disp
                                                          : g_cls_tab[v.o->cls_id]->name);
            return v_str("obj");
    }
    return v_str("unknown");
}

/* 4.9.1：`x have <类型名>` —— 运行期类型判定，返回布尔。
   判定口径与解释器 typename() 一致：bool 是独立类型，1 have float 为假。
   "object" / "instance" 是给类的通用判定（任意实例都为真）。 */
static Val rt_have(Val v, const char *tn) {
    Val t = rt_type(v);
    const char *s = (t.t == V_STR && t.s) ? t.s : "";
    if (!tn) return v_bool(0);
    if (strcmp(tn, "object") == 0 || strcmp(tn, "instance") == 0)
        return v_bool(v.t == V_OBJ);
    return v_bool(strcmp(s, tn) == 0);
}

/* ---------- 字符串工具（ASCII 版；中文原样保留） ---------- */
static Val rt_trim(Val v) {
    const char *s = v.t == V_STR && v.s ? v.s : rt_str_of(v);
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n' || s[n - 1] == '\r')) n--;
    char *buf = (char *)malloc(n + 1);
    if (!buf) rt_abort("内存不足");
    memcpy(buf, s, n);
    buf[n] = '\0';
    return v_str(buf);
}
static Val rt_uc_map(Val v, int to_upper);   /* 4.5：定义在文件末尾（Unicode 简单大小写） */
static Val rt_ord(Val v);                    /* 4.5：码点转换，定义在文件末尾 */
static Val rt_chr(Val v);
static Val rt_upper(Val v) { return rt_uc_map(v, 1); }
static Val rt_lower(Val v) { return rt_uc_map(v, 0); }
static Val rt_strpad(Val v, Val w, Val ch) {
    const char *s = rt_str_of(v);
    long long width = rt_int(w);
    const char *pad = rt_str_of(ch);
    size_t n = strlen(s);              /* 字节长度，用于拷贝 */
    long long chars = rt_u8len(s);     /* 4.5：按字符数比较，与解释器 rjust 一致 */
    long long cnt;
    size_t plen;
    char *buf;
    if (!pad[0]) pad = " ";
    plen = strlen(pad);
    if (width <= 0 || chars >= width) return v_str(s);
    cnt = width - chars;
    buf = (char *)malloc((size_t)cnt * plen + n + 1);
    if (!buf) rt_abort("内存不足");
    for (long long k = 0; k < cnt; k++) memcpy(buf + (size_t)k * plen, pad, plen);
    memcpy(buf + (size_t)cnt * plen, s, n);
    buf[(size_t)cnt * plen + n] = '\0';
    return v_str(buf);
}
/* 5.18.3：单字符切片的驻留缓存。
   strcut(s,i,i+1) 是编译器扫描源码时最热的调用（每个字符一次），原来每次
   malloc + memcpy + 登记，1 字节的切片也要付一次分配。这里把 0..127 的单字节
   字符串预先驻留成常量（不可释放），切片直接返回共享指针。字符串不可变，
   结果完全一致；非 ASCII 或长度不为 1 仍走原来的分配路径。 */
static const char *g_rt_one[128];
static const char *g_rt_empty = "";
static int g_rt_one_init = 0;
static void rt_one_init(void) {
    char b[2];
    int i;
    g_rt_empty = rt_intern("");
    for (i = 0; i < 128; i++) {
        b[0] = (char)i;
        b[1] = '\0';
        g_rt_one[i] = rt_intern(b);
    }
    g_rt_one_init = 1;
}
static Val rt_str_share(const char *s) { Val v; v.t = V_STR; v.s = (char *)s; return v; }


static Val rt_strcut(Val v, Val st, Val ed) {
    const char *s = rt_str_of(v);
    long long a = rt_int(st), b = rt_int(ed);
    RtU8cSlot *cs = rt_u8c_slot(s);
    long long n = cs->n;                 /* 该串缓存的字符数（槽位里算好，O(1) 取） */
    size_t boff, eoff;
    char *buf;
    Val r;
    if (a < 0) a = 0;
    if (b > n) b = n;
    if (a >= b) {
        if (!g_rt_one_init) rt_one_init();
        return rt_str_share(g_rt_empty);
    }
    boff = rt_u8c_at_slot(cs, a);
    eoff = rt_u8c_at_slot(cs, b);
    if (eoff - boff == 1) {
        unsigned char c1 = (unsigned char)s[boff];
        if (c1 < 128) {
            if (!g_rt_one_init) rt_one_init();
            return rt_str_share(g_rt_one[c1]);
        }
    }
    {   /* 5.18.14：短串缓存命中就不分配、不登记 */
        const char *ssc = rt_ssc_get(s + boff, (size_t)(eoff - boff));
        if (ssc) return rt_str_share(ssc);
    }
    buf = (char *)malloc(eoff - boff + 1);
    if (!buf) rt_abort("内存不足");
    memcpy(buf, s + boff, eoff - boff);
    buf[eoff - boff] = '\0';
    return rt_str_own(buf);
}

/* 5.18.12：按「字符下标」取该字符的首字节（0..255）。扫描器 / 花括号归一化 /
   插值三处都是逐字符 strcut(s,i,i+1) 再和 ASCII 字面量比，每次都要过一遍
   切片缓存并产生一个共享串对象；这里只回一个整数，省掉对象与登记开销。
   下标按字符算（UTF-8 多字节字符返回它的首字节，续字节不会被当成一个字符）。
   越界（i<0 或 i>=字符数）一律返回 0，与「空串」区分得开，调用方按需自己判。 */
static Val rt_strbyte(Val v, Val iv) {
    const char *s = rt_str_of(v);
    long long i = rt_int(iv);
    RtU8cSlot *cs;
    if (!s) return v_int(0);
    cs = rt_u8c_slot(s);
    if (i < 0 || i >= cs->n) return v_int(0);
    return v_int((long long)(unsigned char)s[rt_u8c_at_slot(cs, i)]);
}


/* 5.18.17：竖线列表成员判断。转译器里到处是
   `strfind("|" + 列表, "|" + 名字 + "|") >= 0` 这种写法：每判一次就要把整份
   列表（glocals / gvars / gdeclared 动辄上万字节）复制两遍、再对拼串做一次全文
   搜索，一次自举几十万次判断下来就是几百 MB 的无谓搬运。
   rt_list_has 不建任何临时串：按 | 切字段，逐字段比长度 + memcmp，语义等价
   （空名字按旧写法对 "||" 的判定给同一结果）。 */
static Val rt_list_has(Val lv, Val iv) {
    const char *l = rt_str_of(lv);
    const char *s = rt_str_of(iv);
    size_t ln = strlen(l), n = strlen(s), i = 0;
    if (n == 0) return v_int((ln == 0 || l[0] == 0x7c) ? 1 : 0);
    while (i < ln) {
        size_t st;
        while (i < ln && l[i] == 0x7c) i++;
        st = i;
        while (i < ln && l[i] != 0x7c) i++;
        if (i - st == n && (n == 0 || memcmp(l + st, s, n) == 0)) return v_int(1);
    }
    return v_int(0);
}

/* 5.18.13：输出段缓冲（分块列表 + 物化）。
   转译器往「函数段 / main 段」里不停追加 C 文本，遇到 while/for/if 要走
   通用回退时又得把刚写的尾部截掉重写。老实现是 `gfuncs = gfuncs + x` 加
   `strcut(gfuncs, 0, mark)`：追加摊还还行，但截断要把整段前缀复制一遍，
   到后期每段 600KB+，几千次回退就是几百 MB 的搬运。
   这里改成一个可原地截断的可增长缓冲：追加摊还 O(1)，截断只改长度 O(1)，
   只有「切片段 / 取成品文本」时才真正复制一次。
   下标一律用「字节偏移」，只在本缓冲内部自洽使用（转译器里所有 mark 都
   来自 sblen，和 strcut 的字符下标不再是同一套）。 */
typedef struct { char *buf; size_t len; size_t cap; } RtSb;
static RtSb g_rt_sb[2];

static RtSb *rt_sb_get(Val sv) {
    long long k = rt_int(sv);
    if (k < 0 || k > 1) k = 0;
    return &g_rt_sb[k];
}

static void rt_sb_grow(RtSb *b, size_t need) {
    size_t nc;
    char *nb;
    if (b->cap >= need) return;
    nc = b->cap ? b->cap : 16384;
    while (nc < need) nc *= 2;
    nb = (char *)realloc(b->buf, nc);
    if (!nb) rt_abort("内存不足");
    b->buf = nb;
    b->cap = nc;
}

static Val rt_sbadd(Val sv, Val v) {
    RtSb *b = rt_sb_get(sv);
    const char *s = rt_str_of(v);
    size_t n = strlen(s);
    if (n == 0) return v_int((long long)b->len);
    rt_sb_grow(b, b->len + n + 1);
    memcpy(b->buf + b->len, s, n);
    b->len += n;
    b->buf[b->len] = '\0';
    return v_int((long long)b->len);
}

static Val rt_sblen(Val sv) {
    return v_int((long long)rt_sb_get(sv)->len);
}

static Val rt_sbtrunc(Val sv, Val nv) {
    RtSb *b = rt_sb_get(sv);
    long long n = rt_int(nv);
    if (n < 0) n = 0;
    if ((size_t)n < b->len) {
        b->len = (size_t)n;
        if (b->buf) b->buf[b->len] = '\0';
    }
    return v_int((long long)b->len);
}

static Val rt_sbset(Val sv, Val v) {
    RtSb *b = rt_sb_get(sv);
    const char *s = rt_str_of(v);
    size_t n = strlen(s);
    b->len = 0;
    if (n == 0) {
        if (b->buf) b->buf[0] = '\0';
        return v_int(0);
    }
    rt_sb_grow(b, n + 1);
    memcpy(b->buf, s, n);
    b->len = n;
    b->buf[n] = '\0';
    return v_int((long long)b->len);
}

static Val rt_sbcut(Val sv, Val av, Val ev) {
    RtSb *b = rt_sb_get(sv);
    long long x = rt_int(av), y = rt_int(ev);
    char *buf;
    if (x < 0) x = 0;
    if (y > (long long)b->len) y = (long long)b->len;
    if (x >= y) {
        if (!g_rt_one_init) rt_one_init();
        return rt_str_share(g_rt_empty);
    }
    buf = (char *)malloc((size_t)(y - x) + 1);
    if (!buf) rt_abort("内存不足");
    memcpy(buf, b->buf + x, (size_t)(y - x));
    buf[y - x] = '\0';
    return rt_str_own(buf);
}

static Val rt_sbins(Val sv, Val pv, Val v) {
    RtSb *b = rt_sb_get(sv);
    long long p = rt_int(pv);
    const char *s = rt_str_of(v);
    size_t n = strlen(s);
    if (n == 0) return v_int((long long)b->len);
    if (p < 0) p = 0;
    if ((size_t)p > b->len) p = (long long)b->len;
    rt_sb_grow(b, b->len + n + 1);
    memmove(b->buf + p + n, b->buf + p, b->len - (size_t)p);
    memcpy(b->buf + p, s, n);
    b->len += n;
    b->buf[b->len] = '\0';
    return v_int((long long)b->len);
}

static Val rt_sbtext(Val sv) {
    RtSb *b = rt_sb_get(sv);
    char *buf = (char *)malloc(b->len + 1);
    if (!buf) rt_abort("内存不足");
    if (b->len) memcpy(buf, b->buf, b->len);
    buf[b->len] = '\0';
    return rt_str_own(buf);
}
static Val rt_strstart(Val v, Val pre) {          /* 5.14.0：C 后端补 strstart */
    const char *s = rt_str_of(v);
    const char *p = rt_str_of(pre);
    size_t n = strlen(p);
    return v_bool(strncmp(s, p, n) == 0);
}

static Val rt_round(Val v) {                      /* 5.14.0：C 后端补 round/floor/ceil */
    double x = rt_num(v);
    if (v.t != V_FLOAT) return v_int((long long)x);
    {
        /* 解释器就是 Python 的 round()：四舍六入、正好 .5 时取偶数。
           旧实现用 floor(x+0.5) 一律进位，round(2.5) 给 3（应为 2）、
           round(-2.5) 给 -3（应为 -2）。 */
        double f = floor(x);
        double d = x - f;
        double r;
        if (d > 0.5) r = f + 1.0;
        else if (d < 0.5) r = f;
        else r = (fmod(f, 2.0) == 0.0) ? f : f + 1.0;
        return v_int((long long)r);
    }
}

static Val rt_floor(Val v) {
    double x = rt_num(v);
    if (v.t != V_FLOAT) return v_int((long long)x);
    return v_int((long long)floor(x));
}

static Val rt_ceil(Val v) {
    double x = rt_num(v);
    if (v.t != V_FLOAT) return v_int((long long)x);
    return v_int((long long)ceil(x));
}

static Val rt_strend(Val v, Val suf) {
    const char *s = rt_str_of(v);
    const char *p = rt_str_of(suf);
    size_t n = strlen(p), m = strlen(s);
    if (n > m) return v_bool(0);
    return v_bool(strcmp(s + m - n, p) == 0);
}

static Val rt_strfind(Val v, Val sub, Val start) {
    const char *s = rt_str_of(v);
    const char *needle = rt_str_of(sub);
    long long st = rt_int(start);
    size_t off;
    const char *hit;
    RtU8cSlot *cs;
    if (st < 0) st = 0;
    cs = rt_u8c_slot(s);
    if (st > cs->n) return v_int(-1);
    off = rt_u8c_at_slot(cs, st);
    hit = strstr(s + off, needle);
    return v_int(hit ? (st + rt_u8len_prefix(s + off, hit)) : -1);
}

static Val rt_strjoin(Val arr, Val sep) {
    const char *s = rt_str_of(sep);
    size_t sl = strlen(s), total = 1, used = 0;
    long long i, n;
    char *buf;
    Val r;
    if (arr.t != V_ARR || !arr.a) rt_throw("TypeError", "strjoin 需要数组");
    n = arr.a->n;
    for (i = 0; i < n; i++) total += strlen(rt_str_of(arr.a->items[i])) + sl;
    buf = (char *)malloc(total);
    if (!buf) rt_abort("内存不足");
    for (i = 0; i < n; i++) {
        const char *item = rt_str_of(arr.a->items[i]);
        size_t il = strlen(item);
        if (i > 0) { memcpy(buf + used, s, sl); used += sl; }
        memcpy(buf + used, item, il); used += il;
    }
    buf[used] = '\0';
    r = v_str(buf);
    free(buf);
    return r;
}

static Val rt_strreplace(Val v, Val oldv, Val newv) {
    const char *s = rt_str_of(v);
    const char *o = rt_str_of(oldv);
    const char *n = rt_str_of(newv);
    size_t sl = strlen(s), ol = strlen(o), nl = strlen(n), count = 0, total;
    const char *p, *hit;
    char *buf, *w;
    Val r;
    if (ol == 0) return v_str(s);
    for (p = s; (hit = strstr(p, o)) != NULL; p = hit + ol) count++;
    if (nl >= ol) total = sl + 1 + count * (nl - ol);
    else total = sl + 1 - count * (ol - nl);
    buf = (char *)malloc(total);
    if (!buf) rt_abort("内存不足");
    p = s; w = buf;
    while ((hit = strstr(p, o)) != NULL) {
        size_t keep = (size_t)(hit - p);
        memcpy(w, p, keep); w += keep;
        memcpy(w, n, nl); w += nl;
        p = hit + ol;
    }
    memcpy(w, p, strlen(p) + 1);
    r = v_str(buf);
    free(buf);
    return r;
}

static Val rt_strlines(Val v) {
    const char *s = rt_str_of(v);
    const char *start = s, *p = s;
    Val r = v_arr();
    r.a = arr_new(16);
    while (1) {
        if (*p == '\n' || *p == '\0') {
            size_t len;
            char *buf;
            Val line;
            if (*p == '\0' && p == start) break;
            len = (size_t)(p - start);
            if (len > 0 && start[len - 1] == '\r') len--;
            buf = (char *)malloc(len + 1);
            if (!buf) rt_abort("内存不足");
            memcpy(buf, start, len); buf[len] = '\0';
            line = v_str(buf);
            free(buf);
            arr_push(r.a, line);
            if (*p == '\0') break;
            start = p + 1;
        }
        p++;
    }
    return r;
}

/* ---------- 数学 ---------- */
static Val rt_clamp(Val v, Val lo, Val hi) {
    double x = rt_num(v), l = rt_num(lo), h = rt_num(hi);
    if (x < l) x = l;
    if (x > h) x = h;
    /* 对齐解释器：全整数输入保持整数结果；有浮点参与才返回浮点 */
    if (v.t != V_FLOAT && lo.t != V_FLOAT && hi.t != V_FLOAT) return v_int((long long)x);
    return v_float(x);
}
static Val rt_sign(Val v) {
    double x = rt_num(v);
    return v_int(x < 0 ? -1 : (x > 0 ? 1 : 0));
}
static Val rt_min2(Val a, Val b) {
    if (rt_cmp_i(a, b) == -2) rt_abort("min 类型不可比较");
    return rt_cmp_i(a, b) <= 0 ? a : b;
}
static Val rt_max2(Val a, Val b) {
    if (rt_cmp_i(a, b) == -2) rt_abort("max 类型不可比较");
    return rt_cmp_i(a, b) >= 0 ? a : b;
}
static Val rt_abs(Val v) {
    if (v.t == V_FLOAT) return v_float(fabs(v.f));
    return v_int(v.i < 0 ? -v.i : v.i);
}
static Val rt_idiv(Val a, Val b) {
    long long x = rt_int(a), y = rt_int(b);
    if (y == 0) rt_throw("ZeroDivisionError", "division by zero");
    long long q = x / y;
    if ((x % y != 0) && ((x < 0) != (y < 0))) q -= 1;  /* 向下取整，与解释器一致 */
    return v_int(q);
}
static Val rt_sleep(Val v) {
    double sec = rt_num(v);
    if (sec > 0) {
#ifdef _WIN32
        Sleep((DWORD)(sec * 1000.0));
#else
        usleep((useconds_t)(sec * 1000000.0));
#endif
    }
    return v_null();
}
static Val rt_now(void) {
    time_t t = time(NULL);
    struct tm *lt = localtime(&t);
    char buf[64];
    if (lt) {
        strftime(buf, sizeof(buf), "%a %b %d %H:%M:%S %Y", lt);
        return v_str(buf);
    }
    return v_str("");
}
static Val rt_clock(void) { return v_float((double)clock() / (double)CLOCKS_PER_SEC); }

/* ---------- 随机 ---------- */
static int _rt_rand_seeded = 0;
static void rt_seed(Val v) { srand((unsigned)rt_int(v)); _rt_rand_seeded = 1; }
static Val rt_randi(Val lo, Val hi) {
    if (!_rt_rand_seeded) { srand((unsigned)time(NULL)); _rt_rand_seeded = 1; }
    long long a = rt_int(lo), b = rt_int(hi);
    if (a > b) { long long t = a; a = b; b = t; }
    long long range = b - a + 1;
    return v_int(a + (long long)(rand() % (unsigned long)range));
}
static Val rt_randstr(Val n) {
    static const char pool[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    long long cnt = rt_int(n);
    if (!_rt_rand_seeded) { srand((unsigned)time(NULL)); _rt_rand_seeded = 1; }
    char *buf = (char *)malloc((size_t)cnt + 1);
    if (!buf) rt_abort("内存不足");
    for (long long k = 0; k < cnt; k++) buf[k] = pool[rand() % (sizeof(pool) - 1)];
    buf[cnt] = '\0';
    return v_str(buf);
}

/* ---------- 杂项 ---------- */
static Val rt_exit_script(void) { exit(0); return v_null(); }
static Val rt_exit(Val n) { exit(rt_int(n)); return v_null(); }
static void rt_cls(void) {
#ifdef _WIN32
    system("cls");
#else
    printf("\033[2J\033[H");
#endif
}
static void rt_assert(Val v, const char *msg) {
    if (!rt_truth(v)) {
        fprintf(stderr, "ImporAssertionError: %s\n", msg ? msg : "断言失败");
        exit(1);
    }
}

/* ---------- v2.14 自举工具链：文件读写 / 外部命令 ---------- */
/* v3.6.13：Windows 下路径字符串是 UTF-8（args 文件 / 源码字符串），
   直接 fopen 会按 ANSI 代码页解释，中文目录打不开。统一先转 UTF-16。 */
static FILE *rt_fopen_utf8(const char *path, const char *mode) {
#ifdef _WIN32
    wchar_t wpath[4096];
    wchar_t wmode[16];
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 4096) > 0 &&
        MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode, 16) > 0) {
        FILE *fp = _wfopen(wpath, wmode);
        if (fp) return fp;
    }
#endif
    return fopen(path, mode);
}
static Val rt_fileread(Val path) {
    FILE *fp = rt_fopen_utf8(rt_str_of(path), "rb");
    if (!fp) rt_abort("fileread: 无法打开文件");
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    char *buf = (char *)malloc((size_t)n + 1);
    if (!buf) { fclose(fp); rt_abort("fileread: 内存不足"); }
    size_t got = fread(buf, 1, (size_t)n, fp);
    buf[got] = '\0';
    fclose(fp);
    /* v3.8.3：源码文件带 UTF-8 BOM 时剥离，避免 imporc 把 \ufeff 当成语句。 */
    if (got >= 3 && (unsigned char)buf[0] == 0xEF &&
        (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) {
        memmove(buf, buf + 3, got - 2);
    }
    {
        Val out;
        /* 文本读取要跟解释器同口径：CPython 的 universal newline 会把
           CRLF / 单独的 CR 都折成 \n。写侧走文本模式（\n → CRLF），
           读侧不折回来就会多出一堆 \r，长度和输出都对不上。 */
        size_t i, j = 0;
        for (i = 0; i < got; i++) {
            if (buf[i] == '\r') {
                buf[j++] = '\n';
                if (i + 1 < got && buf[i + 1] == '\n') i++;
            } else {
                buf[j++] = buf[i];
            }
        }
        buf[j] = '\0';
        out = v_str(buf);
        free(buf);
        return out;
    }
}
static Val rt_filelines(Val path) {
    Val text = rt_fileread(path);
    Val lines = rt_strlines(text);
    if (text.s) { rt_str_unreg(text.s); free(text.s); }
    return lines;
}
static Val rt_filewrite(Val path, Val content) {
    FILE *fp = rt_fopen_utf8(rt_str_of(path), "wb");
    if (!fp) rt_abort("filewrite: 无法写入文件");
    Val cs = rt_tostr(content);
    fwrite(cs.s, 1, strlen(cs.s), fp);
    fclose(fp);
    return v_bool(1);
}
static Val rt_filemv(Val oldpath, Val newpath) {
#ifdef _WIN32
    wchar_t wold[4096], wnew[4096];
    if (MultiByteToWideChar(CP_UTF8, 0, rt_str_of(oldpath), -1, wold, 4096) <= 0 ||
        MultiByteToWideChar(CP_UTF8, 0, rt_str_of(newpath), -1, wnew, 4096) <= 0)
        rt_abort("filemv: 路径无效");
    BOOL moved = MoveFileExW(wold, wnew, MOVEFILE_REPLACE_EXISTING);
    if (!moved) {
        /* 自举编译器从命令行拿到的路径可能是 ANSI（GBK）；UTF-8 解释失败时按 ANSI 再试。 */
        MultiByteToWideChar(CP_ACP, 0, rt_str_of(oldpath), -1, wold, 4096);
        MultiByteToWideChar(CP_ACP, 0, rt_str_of(newpath), -1, wnew, 4096);
        moved = MoveFileExW(wold, wnew, MOVEFILE_REPLACE_EXISTING);
    }
    if (!moved) {
        if (!CopyFileW(wold, wnew, FALSE))
            rt_abort("filemv: 移动/重命名失败");
        DeleteFileW(wold);
    }
#else
    if (rename(rt_str_of(oldpath), rt_str_of(newpath)) != 0)
        rt_abort("filemv: 移动/重命名失败");
#endif
    return v_bool(1);
}

static Val rt_fileexists(Val path) {
#ifdef _WIN32
    wchar_t w[4096];
    if (MultiByteToWideChar(CP_UTF8, 0, rt_str_of(path), -1, w, 4096) <= 0) {
        return v_bool(0);
    }
    DWORD attr = GetFileAttributesW(w);
    return v_bool(attr != INVALID_FILE_ATTRIBUTES);
#else
    struct stat st;
    return v_bool(stat(rt_str_of(path), &st) == 0);
#endif
}

static Val rt_filesize(Val path) {
    FILE *fp = rt_fopen_utf8(rt_str_of(path), "rb");
    if (!fp) {
        return v_int(0);
    }
    fseek(fp, 0, SEEK_END);
    long n = ftell(fp);
    fclose(fp);
    return v_int(n < 0 ? 0 : n);
}

static Val rt_filemkdir(Val path) {
#ifdef _WIN32
    wchar_t w[4096];
    if (MultiByteToWideChar(CP_UTF8, 0, rt_str_of(path), -1, w, 4096) <= 0) {
        rt_abort("filemkdir: 路径无效");
    }
    if (!CreateDirectoryW(w, NULL)) {
        DWORD err = GetLastError();
        if (err != ERROR_ALREADY_EXISTS) {
            rt_abort("filemkdir: 创建目录失败");
        }
    }
#else
    struct stat st;
    if (stat(rt_str_of(path), &st) != 0) {
        if (mkdir(rt_str_of(path), 0755) != 0 && errno != EEXIST) {
            rt_abort("filemkdir: 创建目录失败");
        }
    }
#endif
    return v_bool(1);
}

static Val rt_filelist(Val path) {
    Val r = v_arr();
    r.a = arr_new(16);
#ifdef _WIN32
    wchar_t w[4096], pattern[4098];
    if (MultiByteToWideChar(CP_UTF8, 0, rt_str_of(path), -1, w, 4096) <= 0) {
        rt_abort("filelist: 路径无效");
    }
    wcscpy(pattern, w);
    wcscat(pattern, L"\\*");
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        return r;
    }
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        char name[4096];
        if (WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, 4096, NULL, NULL) > 0) {
            arr_push(r.a, v_str(name));
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(rt_str_of(path));
    if (!d) {
        return r;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) {
            continue;
        }
        arr_push(r.a, v_str(e->d_name));
    }
    closedir(d);
#endif
    return r;
}

static Val rt_filewritebytes(Val path, Val data) {
    /* v3.8 原生工具链：把 0..255 的整数数组按字节写入文件 */
    if (data.t != V_ARR) rt_abort("filewritebytes: 第二个参数必须是整数数组");
    FILE *fp = rt_fopen_utf8(rt_str_of(path), "wb");
    if (!fp) rt_abort("filewritebytes: 无法写入文件");
    long long n = data.a ? data.a->n : 0;
    for (long long i = 0; i < n; i++) {
        Val v = data.a->items[i];
        long long x = v.t == V_INT ? v.i : (long long)v.f;
        if (x < 0 || x > 255) { fclose(fp); rt_abort("filewritebytes: 字节值必须在 0..255"); }
        fputc((unsigned char)x, fp);
    }
    fclose(fp);
    return v_bool(1);
}
/* v5.17.3：手拼 "cmd.exe /c \"" + cmd + "\""，不再用 swprintf。
   msvcrt.dll 里的 swprintf 是 C99 之前的旧签名（swprintf(buf, fmt, ...)），
   按 C99 传 (buf, size, fmt, ...) 时 size 被当成格式串指针 → 解引用 0x2040 直接 AV。
   这个坑让 `system("..\\bootstrap\\cc64.bat ...")` 在 tcc/32 位产物里 100% 崩，
   自举链的 B 环就死在这里。 */
/* 5.18：直连 exe 快路径。
   现状：system() / proc_spawn() 一律拼成 `cmd.exe /c "..."`，于是「跑一个已经
   编好的 exe」也要先开一个 cmd.exe——本机一次 cmd 启动约 25~40 ms，是
   impor run / impor build 里最贵的一跳。
   这里在命令行形状足够简单时（首个 token 是 .exe、整条命令不带 cmd 专有能力）
   直接 CreateProcessW，省掉 cmd。任何拿不准的形状一律回落 cmd：
     - .bat / .cmd（不是 PE，直调必失败）
     - cmd 内建命令（del / copy / echo / cd ...）
     - 重定向与管道 > < | & ^ 、变量展开 %VAR%、括号分组、换行、分号
   回落等于行为完全不变，只是慢一点。 */
static int rt_direct_exe_w(wchar_t *out, int cap, const char *cs) {
    wchar_t wcl[8192];
    int n, i, k = 0, end = 0, quoted = 0;
    if (!cs || !cs[0]) return -1;
    for (i = 0; cs[i]; i++) {
        char c = cs[i];
        if (c == '>' || c == '<' || c == '|' || c == '&' || c == '^' || c == '%' ||
            c == '(' || c == ')' || c == ';' || c == '\n' || c == '\r')
            return -1;
    }
    if (cs[0] == '"') quoted = 1;
    n = MultiByteToWideChar(CP_UTF8, 0, cs, -1, wcl, 8192);
    if (n <= 0) return -1;
    if (quoted) {
        for (i = 1; wcl[i]; i++) if (wcl[i] == L'"') break;
        if (!wcl[i]) return -1;
        end = i;
    } else {
        for (i = 0; wcl[i] && wcl[i] != L' '; i++) ;
        end = i;
    }
    if (end < 5) return -1;
    /* 必须以 .exe 结尾（大小写不敏感） */
    if (wcl[end - 4] != L'.') return -1;
    if (wcl[end - 3] != L'e' && wcl[end - 3] != L'E') return -1;
    if (wcl[end - 2] != L'x' && wcl[end - 2] != L'X') return -1;
    if (wcl[end - 1] != L'e' && wcl[end - 1] != L'E') return -1;
    for (i = 0; i < n && k < cap - 1; i++) out[k++] = wcl[i];
    out[k] = 0;
    return k;
}

static int rt_make_cmd_w(wchar_t *out, int cap, const char *cs) {
    static const wchar_t pre[] = L"cmd.exe /c \"";
    wchar_t wcl[8192];
    const wchar_t *suf = L"\"";
    int n, k = 0, i = 0;
    n = MultiByteToWideChar(CP_UTF8, 0, cs, -1, wcl, 8192);
    if (n <= 0) return -1;
    while (pre[i] && k < cap - 1) out[k++] = pre[i++];
    i = 0;
    while (wcl[i] && k < cap - 1) out[k++] = wcl[i++];
    i = 0;
    while (suf[i] && k < cap - 1) out[k++] = suf[i++];
    out[k] = 0;
    return k;
}

static Val rt_system(Val cmd) {
#ifdef _WIN32
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    wchar_t wsh[8192 + 64];
    const char *cs = rt_str_of(cmd);
    BOOL ok;
    DWORD code = 0;
    /* 统一走 cmd.exe /c，与 POSIX system() 的语义对齐：
       - .bat/.cmd 不是 PE，CreateProcessW 直调必然失败（这就是自举链跑不动的原因）；
       - echo/cd/set 之类是 cmd 内建命令，根本不是可执行文件；
       - 单个 exe + 参数经 cmd 转发后行为不变，退出码也照样透传。
       以前这里直调 CreateProcessW，`system("build.bat")` 只能拿到 -1。
       5.18：形状简单（直接是 .exe）时改走直连，见 rt_direct_exe_w。 */
    if (rt_direct_exe_w(wsh, 8192 + 64, cs) < 0)
        if (rt_make_cmd_w(wsh, 8192 + 64, cs) < 0)
            return v_int(-1);
    ok = CreateProcessW(NULL, wsh, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    if (!ok)
        return v_int(-1);
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return v_int((long long)code);
#else
    return v_int(system(rt_str_of(cmd)));
#endif
}

/* ================= v5.15 子进程句柄表 =================
   proc_spawn 后台拉起（不等退出），proc_wait 阻塞回收，proc_kill 强杀。
   输出不抓取：需要落盘就在命令里重定向（`> 文件 2>&1`）。 */
#define RT_MAX_PROCS 16
typedef struct {
    int used;
    int waited;
    long long exit_code;
#if defined(_WIN32)
    HANDLE h;
#else
    pid_t pid;
#endif
} RtProcSlot;
static RtProcSlot g_procs[RT_MAX_PROCS];

static RtProcSlot *rt_proc_slot(Val h, const char *what) {
    long long i;
    if (h.t != V_INT) rt_abort(what);
    i = h.i - 1;
    if (i < 0 || i >= RT_MAX_PROCS || !g_procs[i].used) rt_abort(what);
    return &g_procs[i];
}

static Val rt_proc_spawn(Val cmd) {
    int i;
    RtProcSlot *s;
#ifdef _WIN32
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    wchar_t wsh[8192 + 64];
    const char *cs = rt_str_of(cmd);
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (rt_direct_exe_w(wsh, 8192 + 64, cs) < 0)
        if (rt_make_cmd_w(wsh, 8192 + 64, cs) < 0)
            return v_int(-1);
    if (!CreateProcessW(NULL, wsh, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        return v_int(-1);
    CloseHandle(pi.hThread);   /* 等进程句柄即可，线程句柄立即释放 */
    for (i = 0; i < RT_MAX_PROCS; i++) if (!g_procs[i].used) break;
    if (i >= RT_MAX_PROCS) { CloseHandle(pi.hProcess); return v_int(-1); }
    s = &g_procs[i];
    memset(s, 0, sizeof(*s));
    s->used = 1;
    s->h = pi.hProcess;
    return v_int(i + 1);
#else
    pid_t pid = fork();
    if (pid < 0) return v_int(-1);
    if (pid == 0) {
        execl("/bin/sh", "sh", "-c", rt_str_of(cmd), (char *)NULL);
        _exit(127);
    }
    for (i = 0; i < RT_MAX_PROCS; i++) if (!g_procs[i].used) break;
    if (i >= RT_MAX_PROCS) { kill(pid, SIGKILL); return v_int(-1); }
    s = &g_procs[i];
    memset(s, 0, sizeof(*s));
    s->used = 1;
    s->pid = pid;
    return v_int(i + 1);
#endif
}

static Val rt_proc_wait(Val h) {
    RtProcSlot *s = rt_proc_slot(h, "proc_wait 的句柄无效");
#ifdef _WIN32
    if (!s->waited) {
        DWORD code = 0;
        if (s->h) {
            WaitForSingleObject(s->h, INFINITE);
            GetExitCodeProcess(s->h, &code);
            CloseHandle(s->h);
            s->h = NULL;
        }
        s->exit_code = (long long)code;
        s->waited = 1;
    }
    return v_int(s->exit_code);
#else
    if (!s->waited) {
        int st = 0;
        waitpid(s->pid, &st, 0);
        s->exit_code = WIFEXITED(st) ? (long long)WEXITSTATUS(st) : -1;
        s->waited = 1;
    }
    return v_int(s->exit_code);
#endif
}

static Val rt_proc_kill(Val h) {
    RtProcSlot *s = rt_proc_slot(h, "proc_kill 的句柄无效");
#ifdef _WIN32
    if (s->h) {
        TerminateProcess(s->h, 1);
        WaitForSingleObject(s->h, INFINITE);
        CloseHandle(s->h);
        s->h = NULL;
    }
#else
    kill(s->pid, SIGKILL);
    waitpid(s->pid, NULL, 0);
#endif
    s->used = 0;
    return v_int(0);
}

/* ================= v3.2.1 JSON / 正则 / FFI =================
   目标：解释器、C 后端、自举编译器共享同一组基础语义。
   JSON 解码器支持对象/数组/字符串/数字/true/false/null；正则支持
   ^ $ . * + ? \d \w \s、字符类 [abc]/[a-z]/[^...] 与转义字面量。
   这是“基础正则”，不引入 PCRE 依赖，保证 tcc 单文件可编译。 */

typedef struct { char *s; long long n, cap; } RtBuf;
static void rt_buf_init(RtBuf *b) { b->s = NULL; b->n = 0; b->cap = 0; }
static void rt_buf_need(RtBuf *b, long long extra) {
    if (b->n + extra + 1 > b->cap) {
        long long cap = b->cap ? b->cap * 2 : 64;
        while (cap < b->n + extra + 1) cap *= 2;
        b->s = (char *)realloc(b->s, (size_t)cap);
        if (!b->s) rt_abort("内存不足");
        b->cap = cap;
    }
}
static void rt_buf_addc(RtBuf *b, char c) { rt_buf_need(b, 1); b->s[b->n++] = c; b->s[b->n] = '\0'; }
static void rt_buf_add(RtBuf *b, const char *s) {
    long long n = (long long)strlen(s ? s : "");
    rt_buf_need(b, n);
    memcpy(b->s + b->n, s ? s : "", (size_t)n);
    b->n += n;
    b->s[b->n] = '\0';
}
static void rt_json_escape(RtBuf *b, const char *s) {
    rt_buf_addc(b, '"');
    for (const char *p = s ? s : ""; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') { rt_buf_addc(b, '\\'); rt_buf_addc(b, (char)c); }
        else if (c == '\n') rt_buf_add(b, "\\n");
        else if (c == '\r') rt_buf_add(b, "\\r");
        else if (c == '\t') rt_buf_add(b, "\\t");
        else if (c < 0x20) {
            char tmp[8]; snprintf(tmp, sizeof(tmp), "\\u%04x", c); rt_buf_add(b, tmp);
        } else rt_buf_addc(b, (char)c);
    }
    rt_buf_addc(b, '"');
}
static void rt_json_enc(Val v, RtBuf *b);
static void rt_json_enc_arr(Val v, RtBuf *b) {
    rt_buf_addc(b, '[');
    for (long long i = 0; i < (v.a ? v.a->n : 0); i++) {
        if (i) rt_buf_addc(b, ',');
        rt_json_enc(v.a->items[i], b);
    }
    rt_buf_addc(b, ']');
}
static void rt_json_enc_dict(Val v, RtBuf *b) {
    rt_buf_addc(b, '{');
    for (long long i = 0; i + 1 < (v.a ? v.a->n : 0); i += 2) {
        if (i) rt_buf_addc(b, ',');
        Val k = rt_tostr(v.a->items[i]);
        rt_json_escape(b, k.s ? k.s : "");
        rt_buf_addc(b, ':');
        rt_json_enc(v.a->items[i + 1], b);
    }
    rt_buf_addc(b, '}');
}
/* v4.1：浮点序列化取“最短且能原样读回”的写法。
   之前固定 %.17g 会把 6.6 写成 6.5999999999999996，与解释器 json.dumps 不同。 */
static void rt_fmt_shortest_double(double d, char *buf, size_t cap) {
    int p;
    for (p = 15; p <= 17; p++) {
        snprintf(buf, cap, "%.*g", p, d);
        if (strtod(buf, NULL) == d) break;
    }
    /* Python 的浮点 repr 一定带小数点：1024 要写成 1024.0 */
    if (!strchr(buf, '.') && !strchr(buf, 'e') && !strchr(buf, 'E')) {
        size_t n = strlen(buf);
        if (n + 3 <= cap) { buf[n] = '.'; buf[n + 1] = '0'; buf[n + 2] = '\0'; }
    }
}
static void rt_json_enc(Val v, RtBuf *b) {
    char tmp[64];
    switch (v.t) {
        case V_NULL: rt_buf_add(b, "null"); break;
        case V_BOOL: rt_buf_add(b, v.i ? "true" : "false"); break;
        case V_INT: snprintf(tmp, sizeof(tmp), "%lld", v.i); rt_buf_add(b, tmp); break;
        case V_FLOAT: rt_fmt_shortest_double(v.f, tmp, sizeof(tmp)); rt_buf_add(b, tmp); break;
        case V_STR: rt_json_escape(b, v.s ? v.s : ""); break;
        case V_ARR: rt_json_enc_arr(v, b); break;
        case V_DICT: rt_json_enc_dict(v, b); break;
        default: rt_buf_add(b, "null"); break;
    }
}
static Val rt_json_encode(Val v) {
    RtBuf b; rt_buf_init(&b); rt_buf_need(&b, 0);
    rt_json_enc(v, &b);
    Val out = v_str(b.s ? b.s : "");
    free(b.s);
    return out;
}

/* 5.17.5：json.dumps 的等价实现（宿主 stdlib 兼容层用）。
   与内建 json_encode 的紧凑格式不同，CPython 的 dumps 默认
   separators=(', ', ': ')、ensure_ascii=True，这里逐字符对齐。 */
static void rt_json_dp_str(RtBuf *b, const char *s) {
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    char tmp[16];
    rt_buf_addc(b, '"');
    while (*p) {
        unsigned int cp = 0;
        int len = 1;
        if (*p < 0x80) { cp = *p; }
        else if ((*p & 0xE0) == 0xC0) { cp = (*p & 0x1F); len = 2; }
        else if ((*p & 0xF0) == 0xE0) { cp = (*p & 0x0F); len = 3; }
        else if ((*p & 0xF8) == 0xF0) { cp = (*p & 0x07); len = 4; }
        else { cp = *p; len = 1; }
        for (int k = 1; k < len; k++) {
            if (!p[k]) { len = k; break; }
            cp = (cp << 6) | (p[k] & 0x3F);
        }
        p += len;
        if (cp == '"') rt_buf_add(b, "\\\"");
        else if (cp == '\\') rt_buf_add(b, "\\\\");
        else if (cp == '\n') rt_buf_add(b, "\\n");
        else if (cp == '\r') rt_buf_add(b, "\\r");
        else if (cp == '\t') rt_buf_add(b, "\\t");
        else if (cp == '\b') rt_buf_add(b, "\\b");
        else if (cp == '\f') rt_buf_add(b, "\\f");
        else if (cp < 0x20 || cp > 0x7E) {
            if (cp > 0xFFFF) {
                unsigned int v2 = cp - 0x10000;
                snprintf(tmp, sizeof(tmp), "\\u%04x\\u%04x",
                         (unsigned)(0xD800 + (v2 >> 10)), (unsigned)(0xDC00 + (v2 & 0x3FF)));
            } else {
                snprintf(tmp, sizeof(tmp), "\\u%04x", cp);
            }
            rt_buf_add(b, tmp);
        } else {
            rt_buf_addc(b, (char)cp);
        }
    }
    rt_buf_addc(b, '"');
}
static void rt_json_dp(Val v, RtBuf *b) {
    char tmp[64];
    switch (v.t) {
        case V_NULL: rt_buf_add(b, "null"); break;
        case V_BOOL: rt_buf_add(b, v.i ? "true" : "false"); break;
        case V_INT: snprintf(tmp, sizeof(tmp), "%lld", v.i); rt_buf_add(b, tmp); break;
        case V_FLOAT: rt_fmt_shortest_double(v.f, tmp, sizeof(tmp)); rt_buf_add(b, tmp); break;
        case V_STR: rt_json_dp_str(b, v.s); break;
        case V_ARR:
            rt_buf_addc(b, '[');
            for (long long i = 0; i < (v.a ? v.a->n : 0); i++) {
                if (i) rt_buf_add(b, ", ");
                rt_json_dp(v.a->items[i], b);
            }
            rt_buf_addc(b, ']');
            break;
        case V_DICT:
            rt_buf_addc(b, '{');
            for (long long i = 0; i + 1 < (v.a ? v.a->n : 0); i += 2) {
                Val k = rt_tostr(v.a->items[i]);
                if (i) rt_buf_add(b, ", ");
                rt_json_dp_str(b, k.s ? k.s : "");
                rt_buf_add(b, ": ");
                rt_json_dp(v.a->items[i + 1], b);
            }
            rt_buf_addc(b, '}');
            break;
        default: rt_buf_add(b, "null"); break;
    }
}
static Val rt_json_dumps(Val v) {
    RtBuf b; rt_buf_init(&b); rt_buf_need(&b, 0);
    rt_json_dp(v, &b);
    Val out = v_str(b.s ? b.s : "");
    free(b.s);
    return out;
}

typedef struct { const char *p; int err; } RtJson;
static void rt_json_ws(RtJson *j) {
    while (*j->p == ' ' || *j->p == '\n' || *j->p == '\r' || *j->p == '\t') j->p++;
}
static Val rt_json_value(RtJson *j);
static Val rt_json_string(RtJson *j) {
    RtBuf b; rt_buf_init(&b); rt_buf_need(&b, 0);
    j->p++;
    while (*j->p && *j->p != '"') {
        char c = *j->p++;
        if (c == '\\') {
            char e = *j->p++;
            if (e == 'n') c = '\n';
            else if (e == 'r') c = '\r';
            else if (e == 't') c = '\t';
            else if (e == 'b') c = '\b';
            else if (e == 'f') c = '\f';
            else if (e == 'u') {
                /* 只解 BMP 常用字符；代理对留给上层工具处理。 */
                unsigned int cp = 0;
                for (int k = 0; k < 4 && j->p[k]; k++) {
                    char h = j->p[k];
                    cp = cp * 16 + (unsigned int)(h >= '0' && h <= '9' ? h - '0' :
                                  h >= 'a' && h <= 'f' ? h - 'a' + 10 :
                                  h >= 'A' && h <= 'F' ? h - 'A' + 10 : 0);
                }
                j->p += 4;
                if (cp < 128) c = (char)cp;
                else { rt_buf_add(&b, "?"); continue; }
            } else c = e;
        }
        rt_buf_addc(&b, c);
    }
    if (*j->p == '"') j->p++;
    else j->err = 1;
    Val out = v_str(b.s ? b.s : "");
    free(b.s);
    return out;
}
static Val rt_json_value(RtJson *j) {
    rt_json_ws(j);
    if (*j->p == '{') {
        j->p++;
        Val d = rt_dict_new();
        rt_json_ws(j);
        if (*j->p == '}') { j->p++; return d; }
        while (*j->p) {
            rt_json_ws(j);
            if (*j->p != '"') { j->err = 1; break; }
            Val k = rt_json_string(j);
            rt_json_ws(j);
            if (*j->p != ':') { j->err = 1; break; }
            j->p++;
            Val v = rt_json_value(j);
            rt_dict_set(d, k, v);
            rt_json_ws(j);
            if (*j->p == ',') { j->p++; continue; }
            if (*j->p == '}') { j->p++; break; }
            j->err = 1; break;
        }
        return d;
    }
    if (*j->p == '[') {
        j->p++;
        Val a = v_arr(); a.a = arr_new(4);
        rt_json_ws(j);
        if (*j->p == ']') { j->p++; return a; }
        while (*j->p) {
            Val v = rt_json_value(j);
            arr_push(a.a, v);
            rt_json_ws(j);
            if (*j->p == ',') { j->p++; continue; }
            if (*j->p == ']') { j->p++; break; }
            j->err = 1; break;
        }
        return a;
    }
    if (*j->p == '"') return rt_json_string(j);
    if (strncmp(j->p, "true", 4) == 0) { j->p += 4; return v_bool(1); }
    if (strncmp(j->p, "false", 5) == 0) { j->p += 5; return v_bool(0); }
    if (strncmp(j->p, "null", 4) == 0) { j->p += 4; return v_null(); }
    if (*j->p == '-' || (*j->p >= '0' && *j->p <= '9')) {
        const char *start = j->p;
        if (*j->p == '-') j->p++;
        while (*j->p >= '0' && *j->p <= '9') j->p++;
        int isf = 0;
        if (*j->p == '.') { isf = 1; j->p++; while (*j->p >= '0' && *j->p <= '9') j->p++; }
        if (*j->p == 'e' || *j->p == 'E') {
            isf = 1; j->p++;
            if (*j->p == '+' || *j->p == '-') j->p++;
            while (*j->p >= '0' && *j->p <= '9') j->p++;
        }
        char *end = NULL;
        if (isf) return v_float(strtod(start, &end));
        long long iv = 0; int neg = 0; const char *q = start;
        if (*q == '-') { neg = 1; q++; }
        while (*q >= '0' && *q <= '9') { iv = iv * 10 + (*q - '0'); q++; }
        return v_int(neg ? -iv : iv);
    }
    j->err = 1;
    return v_null();
}
static Val rt_json_decode(Val text) {
    RtJson j; j.p = rt_str_of(text); j.err = 0;
    Val v = rt_json_value(&j);
    rt_json_ws(&j);
    if (j.err || *j.p) rt_throw("ValueError", "JSON 解析失败");
    return v;
}

/* ---- 基础正则（无捕获组；支持 ^ $ . * + ? \d \w \s 与字符类） ---- */
static int rt_re_class(const char **pp, char c) {
    const char *p = *pp; int neg = 0, hit = 0;
    if (*p == '^') { neg = 1; p++; }
    while (*p && *p != ']') {
        char a = *p++;
        if (*p == '-' && p[1] && p[1] != ']') {
            p++; char b = *p++;
            if (c >= a && c <= b) hit = 1;
        } else if (a == c) hit = 1;
    }
    if (*p == ']') p++;
    *pp = p;
    return neg ? !hit : hit;
}
static const char *rt_re_here(const char *p, const char *s, int *ok);
static const char *rt_re_atom(const char *p, const char *s, int *ok) {
    *ok = 0;
    if (!*p) { *ok = 1; return s; }
    if (*p == '.') { if (*s) { *ok = 1; return s + 1; } return NULL; }
    if (*p == '\\') {
        char e = p[1];
        if (e == 'd') { if (*s >= '0' && *s <= '9') { *ok = 1; return s + 1; } return NULL; }
        if (e == 'w') {
            if ((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'z') ||
                (*s >= 'A' && *s <= 'Z') || *s == '_') { *ok = 1; return s + 1; }
            return NULL;
        }
        if (e == 's') {
            if (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') { *ok = 1; return s + 1; }
            return NULL;
        }
        if (*s == e) { *ok = 1; return s + 1; }
        return NULL;
    }
    if (*p == '[') {
        const char *q = p + 1;
        int hit = rt_re_class(&q, *s);
        if (*s && hit) { *ok = 1; return s + 1; }
        return NULL;
    }
    if (*p == '^' || *p == '$') { *ok = 1; return s; }
    if (*s == *p) { *ok = 1; return s + 1; }
    return NULL;
}
static const char *rt_re_here(const char *p, const char *s, int *ok) {
    *ok = 1;
    if (!*p) return s;
    if (*p == '$' && !p[1]) { if (!*s) return s; *ok = 0; return NULL; }
    if (*p == '^') return rt_re_here(p + 1, s, ok);
    const char *atom_end = p + 1;
    if (*p == '\\') atom_end = p + 2;
    else if (*p == '[') {
        atom_end = p + 1;
        while (*atom_end && *atom_end != ']') atom_end++;
        if (*atom_end == ']') atom_end++;
    }
    char quant = *atom_end;
    if (quant == '*' || quant == '+' || quant == '?') {
        const char *rest = atom_end + 1;
        int min = quant == '+' ? 1 : 0;
        int max = quant == '?' ? 1 : -1;
        const char *cur = s; int count = 0; int aok = 0;
        while (1) {
            const char *next = rt_re_atom(p, cur, &aok);
            if (!aok || !next) break;
            cur = next; count++;
            if (max > 0 && count >= max) break;
        }
        if (count < min) { *ok = 0; return NULL; }
        for (int k = count; k >= min; k--) {
            const char *cand = s;
            for (int z = 0; z < k; z++) {
                int aok2 = 0; const char *nx = rt_re_atom(p, cand, &aok2);
                if (!aok2 || !nx) break;
                cand = nx;
            }
            int rok = 0;
            const char *end = rt_re_here(rest, cand, &rok);
            if (rok) return end;
        }
        *ok = 0; return NULL;
    }
    const char *next = rt_re_atom(p, s, ok);
    if (!*ok || !next) return NULL;
    return rt_re_here(atom_end, next, ok);
}
static int rt_re_full(const char *text, const char *pat) {
    int ok = 0;
    const char *end = rt_re_here(pat, text, &ok);
    return ok && end && *end == '\0';
}
static Val rt_regex_match(Val text, Val pattern) {
    return v_bool(rt_re_full(rt_str_of(text), rt_str_of(pattern)));
}
static Val rt_regex_find(Val text, Val pattern) {
    const char *s = rt_str_of(text), *p = rt_str_of(pattern);
    Val out = v_arr(); out.a = arr_new(4);
    int n = (int)strlen(s);
    for (int i = 0; i <= n; i++) {
        int ok = 0;
        const char *beg = s + i;
        const char *end = rt_re_here(p, beg, &ok);
        if (ok && end && end > beg) {
            char *piece = (char *)malloc((size_t)(end - beg) + 1);
            memcpy(piece, beg, (size_t)(end - beg)); piece[end - beg] = '\0';
            arr_push(out.a, v_str(piece));
            free(piece);
            i = (int)(end - s) - 1;
        }
    }
    return out;
}
static Val rt_regex_replace(Val text, Val pattern, Val repl) {
    const char *s = rt_str_of(text), *p = rt_str_of(pattern), *r = rt_str_of(repl);
    RtBuf b; rt_buf_init(&b); rt_buf_need(&b, 0);
    int n = (int)strlen(s);
    for (int i = 0; i <= n; i++) {
        int ok = 0;
        const char *beg = s + i;
        const char *end = rt_re_here(p, beg, &ok);
        if (ok && end && end > beg) {
            rt_buf_add(&b, r);
            i = (int)(end - s) - 1;
        } else if (i < n) rt_buf_addc(&b, s[i]);
    }
    Val out = v_str(b.s ? b.s : "");
    free(b.s);
    return out;
}

/* 3.2.1：C 后端 async 是同步语义，任务在调用点已经完成。
   run_tasks 返回已求值的结果数组；task_status 恒为 done。 */
static Val rt_run_tasks(Val tasks) {
    return tasks;
}

static Val rt_task_status(Val task) {
    (void)task;
    return v_str("done");
}

/* ---------------- v3.9：FFI（C 后端） ----------------
   允许清单由 ctrans 在编译期烘焙为 g_ffi_allow[]；运行时只读，不扩清单。
   ffi_call 的强类型调用在代码生成阶段按字面量 argtypes 生成（ctrans._gen_ffi_call），
   这里只负责库加载、清单校验和符号解析。 */
typedef struct { char *path; void *handle; } RtFfiLib;
#ifndef IMPOR_FFI_ALLOW_BAKED
/* 自举编译器生成的 C 没有 ctrans 的烘焙块：默认拒绝一切原生库。 */
static const char *g_ffi_allow[] = { NULL };
static int g_ffi_allow_n = 0;
#endif
static RtFfiLib g_ffi_libs[32];
static int g_ffi_lib_n = 0;

static const char *rt_ffi_base(const char *path) {
    const char *base = path ? path : "";
    const char *p = base;
    while (*p) {
        if (*p == '/' || *p == '\\') base = p + 1;
        p++;
    }
    return base;
}

static int rt_ffi_ieq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

#ifndef IMPOR_FFI_ALLOW_BAKED
/* 自举编译器（imporc）的产物没有编译期烘焙的清单，运行时从最近的
   .impor/ffi_allow.json 里做「文件名出现过」的简易匹配。
   只读不扩：清单里没有的库照样拒绝。 */
static int rt_ffi_allow_from_json(const char *base) {
    static char buf[8192];
    static int loaded = 0;
    if (!loaded) {
        static const char *cands[] = { ".impor/ffi_allow.json",
                                       "../.impor/ffi_allow.json",
                                       "../../.impor/ffi_allow.json",
                                       "../../../.impor/ffi_allow.json", NULL };
        int i;
        loaded = 1;
        for (i = 0; cands[i]; i++) {
            FILE *f = fopen(cands[i], "rb");
            size_t got;
            if (!f) continue;
            got = fread(buf, 1, sizeof(buf) - 1, f);
            fclose(f);
            buf[got] = '\0';
            break;
        }
    }
    if (!buf[0] || !base || !*base) return 0;
    return strstr(buf, base) != NULL;
}
#endif

static int rt_ffi_allowed(const char *path) {
    const char *base = rt_ffi_base(path);
    for (int i = 0; i < g_ffi_allow_n; i++) {
        if (g_ffi_allow[i] && rt_ffi_ieq(base, rt_ffi_base(g_ffi_allow[i])))
            return 1;
    }
#ifndef IMPOR_FFI_ALLOW_BAKED
    if (g_ffi_allow_n == 0 && rt_ffi_allow_from_json(base)) return 1;
#endif
    return 0;
}

#ifdef _WIN32
static int rt_pe_machine(const char *path, unsigned short *out) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char sig[4];
    unsigned int off = 0;
    unsigned short machine = 0;
    int ok = 0;
    if (fread(sig, 1, 2, f) == 2 && sig[0] == 'M' && sig[1] == 'Z') {
        fseek(f, 0x3c, SEEK_SET);
        if (fread(&off, 1, 4, f) == 4) {
            fseek(f, (long)off, SEEK_SET);
            if (fread(sig, 1, 4, f) == 4 && sig[0] == 'P' && sig[1] == 'E' &&
                sig[2] == 0 && sig[3] == 0) {
                fseek(f, (long)off + 4, SEEK_SET);
                if (fread(&machine, 1, 2, f) == 2) {
                    *out = machine;
                    ok = 1;
                }
            }
        }
    }
    fclose(f);
    return ok;
}
#endif

static void *rt_ffi_load(const char *path) {
    if (!path || !*path)
        rt_throw("FFIError", "ffi_open 需要非空的库路径");
    if (!rt_ffi_allowed(path)) {
        char msg[512];
        snprintf(msg, sizeof(msg),
                 "原生库 %s 不在编译期 FFI 允许清单内（清单来自 .impor/ffi_allow.json 与 IMPOR_FFI_ALLOW）",
                 path);
        rt_throw("FFIAccessError", msg);
    }
#ifdef _WIN32
    {
        unsigned short machine = 0;
        if (rt_pe_machine(path, &machine)) {
            int lib_bits = (machine == 0x014c || machine == 0x01c4) ? 32 : 64;
            int host_bits = (int)(sizeof(void *) * 8);
            if (lib_bits != host_bits) {
                char msg[640];
                snprintf(msg, sizeof(msg),
                         "位宽不匹配：当前产物为 %d 位，目标库为 %d 位。"
                         "32 位产物请加载 32 位库；64 位库请用 --c-source 以 cl / gcc -m64 编译",
                         host_bits, lib_bits);
                rt_throw("FFIArchError", msg);
            }
        }
    }
#endif
    for (int i = 0; i < g_ffi_lib_n; i++) {
        if (g_ffi_libs[i].path && strcmp(g_ffi_libs[i].path, path) == 0)
            return g_ffi_libs[i].handle;
    }
    if (g_ffi_lib_n >= 32)
        rt_throw("FFIError", "已加载的原生库超过 32 个");
#ifdef _WIN32
    HMODULE h = LoadLibraryA(path);
#else
    void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
#endif
    if (!h) {
        char msg[640];
        snprintf(msg, sizeof(msg), "加载原生库失败：%s（请确认位数与当前产物一致，且路径可访问）", path);
        rt_throw("FFIError", msg);
    }
    g_ffi_libs[g_ffi_lib_n].path = strdup(path);
    g_ffi_libs[g_ffi_lib_n].handle = (void *)h;
    g_ffi_lib_n++;
    return (void *)h;
}

static Val rt_ffi_open(Val path) {
    if (path.t != V_STR || !path.s)
        rt_throw("FFIError", "ffi_open 需要字符串库路径");
    rt_ffi_load(path.s);
    return v_str(path.s);
}

static void *rt_ffi_sym(Val lib, Val func) {
    if (lib.t != V_STR || !lib.s)
        rt_throw("FFIError", "ffi_call 的库句柄不是字符串（请先用 ffi_open 打开）");
    if (func.t != V_STR || !func.s)
        rt_throw("FFIError", "ffi_call 的函数名必须是字符串");
    void *h = rt_ffi_load(lib.s);
#ifdef _WIN32
    void *p = (void *)GetProcAddress((HMODULE)h, func.s);
#else
    void *p = dlsym(h, func.s);
#endif
    if (!p) {
        char msg[512];
        snprintf(msg, sizeof(msg), "原生库 %s 中找不到函数 %s", lib.s, func.s);
        rt_throw("FFIError", msg);
    }
    return p;
}

/* v5.18：受控 FFI 缓冲区表。解释器里 ffi_alloc 返回的是托管缓冲区 token，
   C 后端本来就只交地址，所以这里把「地址当 token」——脚本两种写法都一样：
   var t = ffi_alloc_str("abc")  然后 ffi_read_str(t)、ffi_buffer_size(t)。 */
typedef struct { void *ptr; long long size; } RtFfiBuf;
#define RT_MAX_FFI_BUFS 128
static RtFfiBuf g_ffi_bufs[RT_MAX_FFI_BUFS];
static int g_ffi_buf_n = 0;

static long long rt_ffi_buf_register(void *p, long long n) {
    if (g_ffi_buf_n >= RT_MAX_FFI_BUFS)
        rt_throw("FFIError", "受控缓冲区数量超过上限 128");
    g_ffi_bufs[g_ffi_buf_n].ptr = p;
    g_ffi_bufs[g_ffi_buf_n].size = n;
    g_ffi_buf_n++;
    return (long long)(intptr_t)p;
}

static RtFfiBuf *rt_ffi_buf_get(Val tok, const char *who) {
    (void)who;
    if (tok.t == V_INT && tok.i != 0) {
        for (int i = g_ffi_buf_n - 1; i >= 0; i--)
            if ((long long)(intptr_t)g_ffi_bufs[i].ptr == tok.i) return &g_ffi_bufs[i];
    }
    rt_throw("FFIError",
             "缓冲区句柄无效（请用 ffi_alloc / ffi_alloc_str 的返回值）");
    return NULL;
}

static long long rt_off_of(Val v) {
    if (v.t == V_INT) return v.i;
    if (v.t == V_FLOAT) return (long long)v.f;
    rt_throw("FFIError", "offset 必须是整数");
    return 0;
}

/* v3.10：最小指针桥。只提供“分配一块输出缓冲区 / 读一个地址 / 读一个 C 字符串”，
   不提供结构体布局、指针运算或把任意对象暴露给原生侧。 */
static Val rt_ffi_alloc(Val size) {
    long long n = size.i;
    if (size.t != V_INT || n <= 0)
        rt_throw("FFIError", "ffi_alloc 大小必须是正整数");
    void *p = calloc(1, (size_t)n);
    if (!p)
        rt_throw("FFIError", "ffi_alloc 分配失败");
    return v_int(rt_ffi_buf_register(p, n));
}

static Val rt_ffi_read_i64(Val addr) {
    if (addr.t != V_INT || addr.i == 0)
        rt_throw("FFIError", "ffi_read_i64 的地址必须是非零整数");
    return v_int(*(long long *)(intptr_t)addr.i);
}

static Val rt_ffi_read_str_at(Val addr) {
    if (addr.t != V_INT || addr.i == 0)
        return v_str("");
    const char *p = (const char *)(intptr_t)addr.i;
    return v_str(p ? p : "");
}

/* ---------- v5.18：受控缓冲区读写（与解释器 builtins 同名同签名） ---------- */
static Val rt_ffi_alloc_str(Val s) {
    if (s.t != V_STR)
        rt_throw("FFIError", "ffi_alloc_str 需要字符串");
    size_t n = strlen(s.s) + 1;
    char *p = (char *)calloc(1, n);
    if (!p)
        rt_throw("FFIError", "ffi_alloc_str 分配失败");
    memcpy(p, s.s, n - 1);
    return v_int(rt_ffi_buf_register(p, (long long)n));
}

static Val rt_ffi_buffer_size(Val tok) {
    RtFfiBuf *b = rt_ffi_buf_get(tok, "ffi_buffer_size");
    return v_int(b->size);
}

static Val rt_ffi_write_i64(Val tok, Val val, Val offv) {
    RtFfiBuf *b = rt_ffi_buf_get(tok, "ffi_write_i64");
    long long off = rt_off_of(offv);
    if (off < 0 || off + 8 > b->size) {
        char msg[160];
        snprintf(msg, sizeof(msg), "写入越界：offset=%lld size=%lld", off, b->size);
        rt_throw("FFIError", msg);
    }
    long long v = (val.t == V_INT) ? val.i : (long long)rt_num(val);
    memcpy((char *)b->ptr + off, &v, 8);
    return v_int(v);
}

static Val rt_ffi_read_f64(Val tok, Val offv) {
    RtFfiBuf *b = rt_ffi_buf_get(tok, "ffi_read_f64");
    long long off = rt_off_of(offv);
    if (off < 0 || off + 8 > b->size) {
        char msg[160];
        snprintf(msg, sizeof(msg), "读取越界：offset=%lld size=%lld", off, b->size);
        rt_throw("FFIError", msg);
    }
    double v;
    memcpy(&v, (char *)b->ptr + off, 8);
    return v_float(v);
}

static Val rt_ffi_write_f64(Val tok, Val val, Val offv) {
    RtFfiBuf *b = rt_ffi_buf_get(tok, "ffi_write_f64");
    long long off = rt_off_of(offv);
    if (off < 0 || off + 8 > b->size) {
        char msg[160];
        snprintf(msg, sizeof(msg), "写入越界：offset=%lld size=%lld", off, b->size);
        rt_throw("FFIError", msg);
    }
    double v = rt_num(val);
    memcpy((char *)b->ptr + off, &v, 8);
    return v_float(v);
}

static Val rt_ffi_read_str(Val tok, Val offv) {
    RtFfiBuf *b = rt_ffi_buf_get(tok, "ffi_read_str");
    long long off = rt_off_of(offv);
    if (off < 0 || off >= b->size) {
        char msg[160];
        snprintf(msg, sizeof(msg), "字符串读取越界：offset=%lld size=%lld", off, b->size);
        rt_throw("FFIError", msg);
    }
    const char *p = (const char *)b->ptr + off;
    long long room = b->size - off;
    long long n = 0;
    while (n < room && p[n] != 0) n++;
    return rt_str_ndup(p, (size_t)n);
}

static Val rt_ffi_write_str(Val tok, Val val, Val offv) {
    RtFfiBuf *b = rt_ffi_buf_get(tok, "ffi_write_str");
    long long off = rt_off_of(offv);
    Val s = (val.t == V_STR) ? val : rt_tostr(val);
    long long n = (long long)strlen(s.s);
    if (off < 0 || off + n > b->size) {
        char msg[160];
        snprintf(msg, sizeof(msg), "字符串写入越界：offset=%lld size=%lld", off, b->size);
        rt_throw("FFIError", msg);
    }
    memcpy((char *)b->ptr + off, s.s, (size_t)n);
    return s;
}

static Val rt_ffi_buffers(void) { return v_int(g_ffi_buf_n); }

/* 解释器的 ffi_read_i64 是 (token, offset=0)；C 后端原有的 1 参形式是
   “给定地址直接读”，两种写法都保留：2 参走这里，1 参走 rt_ffi_read_i64。 */
static Val rt_ffi_read_i64_off(Val tok, Val offv) {
    RtFfiBuf *b = rt_ffi_buf_get(tok, "ffi_read_i64");
    long long off = rt_off_of(offv);
    if (off < 0 || off + 8 > b->size) {
        char msg[160];
        snprintf(msg, sizeof(msg), "读取越界：offset=%lld size=%lld", off, b->size);
        rt_throw("FFIError", msg);
    }
    long long v;
    memcpy(&v, (char *)b->ptr + off, 8);
    return v_int(v);
}

/* v5.17.6：ffi_call 的运行期组包。
   ctrans 走编译期强类型包装；imporc（自举编译器）只会发内建调用，落到这里。
   约定：整数/指针/字符串走整数寄存器通道（long long 传参），全 double 走浮点通道，
   两者混用报错——Win64 的位置规则在运行期无法可靠推断。 */
static int rt_ffi_kind(const char *t) {
    if (!t) return 0;
    if (t[0] == 'i' || t[0] == 'I') {
        if (!strcmp(t, "int") || !strcmp(t, "i32") || !strcmp(t, "int32")
            || !strcmp(t, "i64") || !strcmp(t, "int64")) return 1;
    }
    if (!strcmp(t, "bool") || !strcmp(t, "bool32")) return 1;
    if (!strcmp(t, "addr") || !strcmp(t, "address") || !strcmp(t, "uintptr")
        || !strcmp(t, "ptr") || !strcmp(t, "pointer") || !strcmp(t, "void*")) return 1;
    if (!strcmp(t, "cstr") || !strcmp(t, "str") || !strcmp(t, "string")) return 2;
    if (!strcmp(t, "float") || !strcmp(t, "double") || !strcmp(t, "f64")) return 3;
    return 0;
}

#ifdef _WIN32
/* A → W：名字以 A 结尾且同名的 W 版能解析到时，改用 W 版并把 cstr/str 参数
   转成 UTF-16。返回值仍按原签名解释（W 版返回的指针在 64 位下同样是整数通道）。 */
static void *rt_ffi_sym_w(Val lib, Val func, int *switched) {
    const char *fname = rt_str_of(func);
    size_t fl = fname ? strlen(fname) : 0;
    char wname[128];
    if (switched) *switched = 0;
    if (fl < 2 || fl > 120 || fname[fl - 1] != 'A') return NULL;
    memcpy(wname, fname, fl - 1);
    wname[fl - 1] = 'W';
    wname[fl] = '\0';
    {
        Val vw = v_str(wname);
        void *p = rt_ffi_sym(lib, vw);
        if (p && switched) *switched = 1;
        return p;
    }
}
#endif

/* 返回类型是否走 64 位原型。默认 32 位（C 的 int）：绝大多数 C API 返回 int，
   按 64 位读会把寄存器高位的残留读进来。要 64 位必须显式写 int64 / ptr / addr。 */
static int rt_ffi_ret_is_wide(const char *rt) {
    if (!rt) return 0;
    return !strcmp(rt, "int64") || !strcmp(rt, "i64") || !strcmp(rt, "long")
        || !strcmp(rt, "size_t") || !strcmp(rt, "uint64") || !strcmp(rt, "u64")
        || !strcmp(rt, "addr") || !strcmp(rt, "address") || !strcmp(rt, "uintptr")
        || !strcmp(rt, "ptr") || !strcmp(rt, "pointer") || !strcmp(rt, "void*");
}

static Val rt_ffi_call(Val lib, Val func, Val args, Val ret, Val argtypes) {
    void *fn;
    int n = 0, i, kind_any = 0, nfl = 0, nint = 0;
    int rt_ffi_is_wide = 0;
    int kinds[8];
    const char *rt = (ret.t == V_STR && ret.s) ? ret.s : "int";

    fn = rt_ffi_sym(lib, func);
#ifdef _WIN32
    {
        int switched = 0;
        void *p = rt_ffi_sym_w(lib, func, &switched);
        if (switched && p) { fn = p; rt_ffi_is_wide = 1; }
        else {
            const char *fn2 = rt_str_of(func);
            size_t wl2 = fn2 ? strlen(fn2) : 0;
            if (wl2 >= 2 && fn2[wl2 - 1] == 'W') rt_ffi_is_wide = 1;  /* 直接写 W 版名也转 */
        }
    }
#endif
    if (!fn) {
        rt_throw("FFIError", "ffi_call: 该库里找不到这个符号");
        return v_null();
    }
    if (argtypes.t == V_ARR && argtypes.a) n = (int)argtypes.a->n;
    if (args.t == V_ARR && args.a && (int)args.a->n < n) n = (int)args.a->n;
    if (n > 6) {
        rt_throw("FFIError", "动态 ffi_call 最多 6 个参数（编译期包装可到 8 个）");
        return v_null();
    }
    for (i = 0; i < n; i++) {
        const char *t = rt_str_of(argtypes.a->items[i]);
        kinds[i] = rt_ffi_kind(t);
        if (!kinds[i]) {
            char msg[256];
            snprintf(msg, sizeof(msg), "ffi_call: 不认识的参数类型 \"%s\"", t ? t : "");
            rt_throw("FFIError", msg);
            return v_null();
        }
        if (kinds[i] == 3) nfl++;
        else nint++;
        kind_any = 1;
    }
    (void)kind_any;
    if (nfl && nint) {
        rt_throw("FFIError",
                 "ffi_call: 整数与浮点参数混用的动态签名不支持，请用 python Impor.py build 编译（会生成强类型包装）");
        return v_null();
    }

    if (nfl) {
        double d[8];
        double rd = 0.0;
        for (i = 0; i < n; i++) d[i] = rt_num(args.a->items[i]);
        switch (n) {
        case 0: rd = ((double (*)(void))fn)(); break;
        case 1: rd = ((double (*)(double))fn)(d[0]); break;
        case 2: rd = ((double (*)(double, double))fn)(d[0], d[1]); break;
        case 3: rd = ((double (*)(double, double, double))fn)(d[0], d[1], d[2]); break;
        case 4: rd = ((double (*)(double, double, double, double))fn)(d[0], d[1], d[2], d[3]); break;
        case 5: rd = ((double (*)(double, double, double, double, double))fn)(
                    d[0], d[1], d[2], d[3], d[4]); break;
        default: rd = ((double (*)(double, double, double, double, double, double))fn)(
                    d[0], d[1], d[2], d[3], d[4], d[5]); break;
        }
        if (!strcmp(rt, "float") || !strcmp(rt, "double") || !strcmp(rt, "f64"))
            return v_float(rd);
        return v_int((long long)rd);
    }

    {
        long long a[8];
        long long r = 0;
        for (i = 0; i < n; i++) {
            Val v = args.a->items[i];
            if (kinds[i] == 2) {
#ifdef _WIN32
                if (rt_ffi_is_wide) {            /* 调的是 W 版：UTF-8 → UTF-16 */
                    const char *s8 = v.s ? v.s : "";
                    int wl = MultiByteToWideChar(CP_UTF8, 0, s8, -1, NULL, 0);
                    wchar_t *wbuf = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(wl > 0 ? wl : 1));
                    if (!wbuf) rt_abort("内存不足");
                    if (wl > 0) MultiByteToWideChar(CP_UTF8, 0, s8, -1, wbuf, wl);
                    else wbuf[0] = 0;
                    a[i] = (long long)(intptr_t)wbuf;
                    continue;
                }
#endif
                a[i] = (long long)(intptr_t)(v.s ? v.s : "");   /* cstr：交给调用方保证生命周期 */
            } else if (kinds[i] == 1 && v.t == V_FLOAT) {
                a[i] = (long long)v.f;            /* addr 用浮点写的地址，取整 */
            } else if (v.t == V_INT) {
                a[i] = v.i;
            } else if (v.t == V_FLOAT) {
                a[i] = (long long)v.f;
            } else if (v.t == V_STR) {
                a[i] = (long long)(intptr_t)(v.s ? v.s : "");
            } else if (v.t == V_NULL) {
                a[i] = 0;
            } else {
                a[i] = (long long)(intptr_t)rt_tostr(v).s;
            }
        }
        /* 返回位宽必须与原生函数声明一致：C 的 `int` 只写 EAX，按 64 位去读会把
           RAX 高 32 位的残留当成结果（strlen("abc") 曾返回 0x7F62616000000003）。
           这里按 ret 名字分两档：int 系走 32 位原型再符号扩展，int64/ptr 系走 64 位。 */
#define RT_FFI_CALL_N(RETT, DST) \
        switch (n) { \
        case 0: DST = ((RETT (*)(void))fn)(); break; \
        case 1: DST = ((RETT (*)(long long))fn)(a[0]); break; \
        case 2: DST = ((RETT (*)(long long, long long))fn)(a[0], a[1]); break; \
        case 3: DST = ((RETT (*)(long long, long long, long long))fn)(a[0], a[1], a[2]); break; \
        case 4: DST = ((RETT (*)(long long, long long, long long, long long))fn)( \
                    a[0], a[1], a[2], a[3]); break; \
        case 5: DST = ((RETT (*)(long long, long long, long long, long long, long long))fn)( \
                    a[0], a[1], a[2], a[3], a[4]); break; \
        default: DST = ((RETT (*)(long long, long long, long long, long long, long long, long long))fn)( \
                    a[0], a[1], a[2], a[3], a[4], a[5]); break; \
        }
        if (rt_ffi_ret_is_wide(rt)) {
            RT_FFI_CALL_N(long long, r)
        } else {
            int ri = 0;
            RT_FFI_CALL_N(int, ri)
            r = (long long)ri;
        }
#undef RT_FFI_CALL_N
        if (!strcmp(rt, "void") || !strcmp(rt, "none") || !strcmp(rt, "null"))
            return v_null();
        if (!strcmp(rt, "bool")) return v_bool((int)r);
        if (!strcmp(rt, "float") || !strcmp(rt, "double") || !strcmp(rt, "f64"))
            return v_float((double)r);
        if (!strcmp(rt, "cstr") || !strcmp(rt, "str") || !strcmp(rt, "string")) {
            const char *p = (const char *)(intptr_t)r;
            return v_str(p ? p : "");
        }
        return v_int(r);
    }
}


/* ================= v4.2 并发：线程 / 互斥锁 / 原子量 =================
   与 impor/rt_concurrency.py 一一对应：句柄是整数、atomic_* 返回旧值、
   thread_join 返回线程函数结果。改一侧必须同步另一侧。
   共享可变容器（数组/字典/对象）跨线程使用时必须由调用方用 mutex 包住，
   运行库不做引用计数，也不提供 GC 屏障。 */

#define RT_MAX_THREADS 256
#define RT_MAX_MUTEXES 64
#define RT_MAX_ATOMS 128
#define RT_MAX_CONDS 64

typedef struct {
    int used, joined, done;
    Fn *fn;
    Val result;
#if defined(_WIN32)
    HANDLE th;
#else
    pthread_t th;
    int th_valid;
#endif
} RtThreadSlot;

typedef struct {
    int used;
#if defined(_WIN32)
    CRITICAL_SECTION cs;
#else
    pthread_mutex_t m;
#endif
} RtMutexSlot;

typedef struct {
    int used;
    long long v;
} RtAtomSlot;

typedef struct {
    int used;
#if defined(_WIN32)
#if defined(__TINYC__)
    /* 内置 tcc 的 win32 头文件没有 CONDITION_VARIABLE（Vista+ API），
       32 位端退化为「代际计数 + 1 ms 轮询」：语义仍是挂起后唤醒、不会丢通知，
       但唤醒粒度是 1 ms，不宣称「真阻塞」。 */
    volatile int gen;
#else
    CONDITION_VARIABLE cv;
#endif
#else
    pthread_cond_t c;
#endif
} RtCondSlot;

static RtThreadSlot g_threads[RT_MAX_THREADS];
static RtMutexSlot g_mutexes[RT_MAX_MUTEXES];
static RtAtomSlot g_atoms[RT_MAX_ATOMS];
static RtCondSlot g_conds[RT_MAX_CONDS];

static void gc_mark_thread_roots(void) {
    int i;
    for (i = 0; i < RT_MAX_THREADS; i++) {
        RtThreadSlot *s = &g_threads[i];
        if (!s->used) continue;
        gc_mark_val(s->result);
        if (s->fn) gc_mark_val(v_fn(s->fn));
    }
}

/* v5.19：还有线程在跑吗？GC 只扫当前线程的栈，别的线程栈上的活值扫不到，
   所以宁可不回收。 */
static int rt_threads_busy(void) {
    int i;
    for (i = 0; i < RT_MAX_THREADS; i++)
        if (g_threads[i].used && !g_threads[i].done) return 1;
    return 0;
}

static RtThreadSlot *rt_thread_slot(Val h, const char *what) {
    long long i;
    if (h.t != V_INT) rt_abort(what);
    i = h.i - 1;
    if (i < 0 || i >= RT_MAX_THREADS || !g_threads[i].used) rt_abort(what);
    return &g_threads[i];
}

#if defined(_WIN32)
static DWORD WINAPI rt_thread_entry(LPVOID arg)
#else
static void *rt_thread_entry(void *arg)
#endif
{
    RtThreadSlot *s = (RtThreadSlot *)arg;
    rt_tls();                     /* 本线程独立的跳转栈 / 错误槽 */
    s->result = s->fn ? rt_call(v_fn(s->fn), NULL, 0) : v_null();
    s->done = 1;
#if defined(_WIN32)
    return 0;
#else
    return NULL;
#endif
}

static Val rt_thread_spawn(Val fn) {
    int i;
    RtThreadSlot *s;
    if (fn.t != V_FUNC || !fn.fn) rt_abort("thread_spawn 需要函数（无参闭包）");
    rt_lock_mem();
    for (i = 0; i < RT_MAX_THREADS; i++) if (!g_threads[i].used) break;
    if (i >= RT_MAX_THREADS) { rt_unlock_mem(); rt_abort("线程数超过上限 256"); }
    s = &g_threads[i];
    memset(s, 0, sizeof(*s));
    s->used = 1;
    s->fn = fn.fn;
    rt_unlock_mem();
#if defined(_WIN32)
    s->th = CreateThread(NULL, 0, rt_thread_entry, s, 0, NULL);
    if (!s->th) { s->used = 0; rt_abort("CreateThread 失败"); }
#else
    if (pthread_create(&s->th, NULL, rt_thread_entry, s) != 0) {
        s->used = 0;
        rt_abort("pthread_create 失败");
    }
    s->th_valid = 1;
#endif
    return v_int(i + 1);
}

static Val rt_thread_join(Val h) {
    RtThreadSlot *s = rt_thread_slot(h, "thread_join 的句柄无效");
    if (!s->joined) {
#if defined(_WIN32)
        if (s->th) {
            WaitForSingleObject(s->th, INFINITE);
            CloseHandle(s->th);
            s->th = NULL;
        }
#else
        if (s->th_valid) {
            pthread_join(s->th, NULL);
            s->th_valid = 0;
        }
#endif
        s->joined = 1;
    }
    return s->result;
}

static Val rt_thread_alive(Val h) {
    RtThreadSlot *s = rt_thread_slot(h, "thread_alive 的句柄无效");
    return v_bool(!s->done);
}

static Val rt_thread_id(void) {
    RtTls *t = rt_tls();
    if (!t->tid) t->tid = rt_next_tid();
    return v_int(t->tid);
}

static Val rt_cpu_count(void) {
#if defined(_WIN32)
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    return v_int((long long)(si.dwNumberOfProcessors ? si.dwNumberOfProcessors : 1));
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    return v_int(n > 0 ? (long long)n : 1);
#endif
}

/* 退出前等所有线程收尾，避免 rt_shutdown 释放数组时还有线程在跑 */
static void rt_wait_all_threads(void) {
    int i;
    for (i = 0; i < RT_MAX_THREADS; i++) {
        RtThreadSlot *s = &g_threads[i];
        if (!s->used || s->joined) continue;
#if defined(_WIN32)
        if (s->th) { WaitForSingleObject(s->th, INFINITE); CloseHandle(s->th); s->th = NULL; }
#else
        if (s->th_valid) { pthread_join(s->th, NULL); s->th_valid = 0; }
#endif
        s->joined = 1;
    }
}

static RtMutexSlot *rt_mutex_slot(Val h, const char *what) {
    long long i;
    if (h.t != V_INT) rt_abort(what);
    i = h.i - 1;
    if (i < 0 || i >= RT_MAX_MUTEXES || !g_mutexes[i].used) rt_abort(what);
    return &g_mutexes[i];
}

static Val rt_mutex_new(void) {
    int i;
    for (i = 0; i < RT_MAX_MUTEXES; i++) {
        if (!g_mutexes[i].used) {
            g_mutexes[i].used = 1;
#if defined(_WIN32)
            InitializeCriticalSection(&g_mutexes[i].cs);
#else
            pthread_mutex_init(&g_mutexes[i].m, NULL);
#endif
            return v_int(i + 1);
        }
    }
    rt_abort("互斥锁数量超过上限 64");
    return v_null();
}

static Val rt_mutex_lock(Val h) {
    RtMutexSlot *m = rt_mutex_slot(h, "mutex_lock 的句柄无效");
#if defined(_WIN32)
    EnterCriticalSection(&m->cs);
#else
    pthread_mutex_lock(&m->m);
#endif
    return v_int(0);
}

static Val rt_mutex_unlock(Val h) {
    RtMutexSlot *m = rt_mutex_slot(h, "mutex_unlock 的句柄无效");
#if defined(_WIN32)
    LeaveCriticalSection(&m->cs);
#else
    pthread_mutex_unlock(&m->m);
#endif
    return v_int(0);
}

static Val rt_mutex_trylock(Val h) {
    RtMutexSlot *m = rt_mutex_slot(h, "mutex_trylock 的句柄无效");
#if defined(_WIN32)
    return v_bool(TryEnterCriticalSection(&m->cs) != 0);
#else
    return v_bool(pthread_mutex_trylock(&m->m) == 0);
#endif
}

/* ---- v4.3.1 条件变量：把轮询等待换成挂起/唤醒 ----
 * 口径与 impor/rt_concurrency.py 一致：
 *   - 句柄是整数 id，与锁/线程句柄不通用；
 *   - cond_wait 必须由已持有 mutex 的线程调用：内部先释放锁、挂起，
 *     被唤醒后重新拿回锁才返回；cond_wait_ms 超时返回 false；
 *   - cond_notify 唤醒一个，cond_notify_all 唤醒全部；无等待者时通知丢失
 *     （条件变量不是信号量，条件状态要调用方自己记住）。
 * Windows 用 CONDITION_VARIABLE + SleepConditionVariableCS（原子释放 CS），
 * POSIX 用 pthread_cond_t + pthread_cond_wait / timedwait。
 */
static RtCondSlot *rt_cond_slot(Val h, const char *what) {
    long long i;
    if (h.t != V_INT) rt_abort(what);
    i = h.i - 1;
    if (i < 0 || i >= RT_MAX_CONDS || !g_conds[i].used) rt_abort(what);
    return &g_conds[i];
}

static Val rt_cond_new(void) {
    int i;
    for (i = 0; i < RT_MAX_CONDS; i++) {
        if (!g_conds[i].used) {
            g_conds[i].used = 1;
#if defined(_WIN32)
#if defined(__TINYC__)
            g_conds[i].gen = 0;
#else
            InitializeConditionVariable(&g_conds[i].cv);
#endif
#else
            pthread_cond_init(&g_conds[i].c, NULL);
#endif
            return v_int(i + 1);
        }
    }
    rt_abort("条件变量数量超过上限 64");
    return v_null();
}

static Val rt_cond_wait(Val ch, Val mh) {
    RtCondSlot *c = rt_cond_slot(ch, "cond_wait 的条件变量句柄无效");
    RtMutexSlot *m = rt_mutex_slot(mh, "cond_wait 的互斥锁句柄无效");
#if defined(_WIN32)
#if defined(__TINYC__)
    int g = c->gen;
    LeaveCriticalSection(&m->cs);
    while (c->gen == g) Sleep(1);
    EnterCriticalSection(&m->cs);
#else
    if (!SleepConditionVariableCS(&c->cv, &m->cs, INFINITE))
        rt_abort("cond_wait 等待失败");
#endif
#else
    pthread_cond_wait(&c->c, &m->m);
#endif
    return v_int(0);
}

static Val rt_cond_wait_ms(Val ch, Val mh, Val ms) {
    RtCondSlot *c = rt_cond_slot(ch, "cond_wait_ms 的条件变量句柄无效");
    RtMutexSlot *m = rt_mutex_slot(mh, "cond_wait_ms 的互斥锁句柄无效");
    long long t = 0;
    if (ms.t == V_INT) t = ms.i; else if (ms.t == V_FLOAT) t = (long long)ms.f;
    if (t < 0) t = 0;
#if defined(_WIN32)
#if defined(__TINYC__)
    int g = c->gen;
    long long waited = 0;
    LeaveCriticalSection(&m->cs);
    while (c->gen == g && waited < t) { Sleep(1); waited += 1; }
    EnterCriticalSection(&m->cs);
    return v_bool(c->gen != g);
#else
    if (!SleepConditionVariableCS(&c->cv, &m->cs, (DWORD)t)) {
        if (GetLastError() == ERROR_TIMEOUT) return v_bool(0);
        rt_abort("cond_wait_ms 等待失败");
    }
#endif
#else
    if (t == 0) {
        pthread_cond_wait(&c->c, &m->m);
    } else {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_sec += t / 1000;
        ts.tv_nsec += (t % 1000) * 1000000L;
        if (ts.tv_nsec >= 1000000000L) { ts.tv_sec += 1; ts.tv_nsec -= 1000000000L; }
        if (pthread_cond_timedwait(&c->c, &m->m, &ts) != 0) return v_bool(0);
    }
#endif
    return v_bool(1);
}

static Val rt_cond_notify(Val ch) {
    RtCondSlot *c = rt_cond_slot(ch, "cond_notify 的条件变量句柄无效");
#if defined(_WIN32)
#if defined(__TINYC__)
    c->gen = c->gen + 1;
#else
    WakeConditionVariable(&c->cv);
#endif
#else
    pthread_cond_signal(&c->c);
#endif
    return v_int(0);
}

static Val rt_cond_notify_all(Val ch) {
    RtCondSlot *c = rt_cond_slot(ch, "cond_notify_all 的条件变量句柄无效");
#if defined(_WIN32)
#if defined(__TINYC__)
    c->gen = c->gen + 1;
#else
    WakeAllConditionVariable(&c->cv);
#endif
#else
    pthread_cond_broadcast(&c->c);
#endif
    return v_int(0);
}

static RtAtomSlot *rt_atom_slot(Val h, const char *what) {
    long long i;
    if (h.t != V_INT) rt_abort(what);
    i = h.i - 1;
    if (i < 0 || i >= RT_MAX_ATOMS || !g_atoms[i].used) rt_abort(what);
    return &g_atoms[i];
}

static Val rt_atomic_new(Val v) {
    int i;
    long long init = 0;
    if (v.t == V_INT) init = v.i;
    else if (v.t == V_FLOAT) init = (long long)v.f;
    else if (v.t == V_BOOL) init = v.i ? 1 : 0;
    for (i = 0; i < RT_MAX_ATOMS; i++) {
        if (!g_atoms[i].used) {
            g_atoms[i].used = 1;
            g_atoms[i].v = init;
            return v_int(i + 1);
        }
    }
    rt_abort("原子量数量超过上限 128");
    return v_null();
}

static Val rt_atomic_load(Val a) {
    RtAtomSlot *s = rt_atom_slot(a, "atomic_load 的句柄无效");
    long long cur;
    rt_lock_stat();
    cur = s->v;
    rt_unlock_stat();
    return v_int(cur);
}

static Val rt_atomic_store(Val a, Val v) {
    RtAtomSlot *s = rt_atom_slot(a, "atomic_store 的句柄无效");
    long long nv = (v.t == V_FLOAT) ? (long long)v.f : v.i;
    long long old;
    rt_lock_stat();
    old = s->v;
    s->v = nv;
    rt_unlock_stat();
    return v_int(old);
}

static Val rt_atomic_add(Val a, Val n) {
    RtAtomSlot *s = rt_atom_slot(a, "atomic_add 的句柄无效");
    long long d = (n.t == V_FLOAT) ? (long long)n.f : n.i;
    long long old;
    rt_lock_stat();
    old = s->v;
    s->v = old + d;
    rt_unlock_stat();
    return v_int(old);
}

static Val rt_atomic_sub(Val a, Val n) {
    RtAtomSlot *s = rt_atom_slot(a, "atomic_sub 的句柄无效");
    long long d = (n.t == V_FLOAT) ? (long long)n.f : n.i;
    long long old;
    rt_lock_stat();
    old = s->v;
    s->v = old - d;
    rt_unlock_stat();
    return v_int(old);
}

static Val rt_atomic_exchange(Val a, Val v) {
    return rt_atomic_store(a, v);
}

static Val rt_atomic_cas(Val a, Val expect, Val nv) {
    RtAtomSlot *s = rt_atom_slot(a, "atomic_cas 的句柄无效");
    long long ov = (expect.t == V_FLOAT) ? (long long)expect.f : expect.i;
    long long wv = (nv.t == V_FLOAT) ? (long long)nv.f : nv.i;
    int ok = 0;
    rt_lock_stat();
    if (s->v == ov) {
        s->v = wv;
        ok = 1;
    }
    rt_unlock_stat();
    return v_bool(ok);
}


/* ===== 4.5.0：IR 下降后端通用助手 =====
 * `impor/cir.py` 把 IR 的三地址码指令映射到这些函数上。放在文件末尾，
 * 保证引用的 rt_* 都已定义；ctrans 不调用它们，静态函数未使用不影响编译。
 */

/* ** 运算：整数走快速幂并检查溢出，任一侧是浮点则用 pow */
static Val rt_pow_impor(Val a, Val b) {
    if (a.t == V_FLOAT || b.t == V_FLOAT)
        return v_float(pow(rt_num(a), rt_num(b)));
    long long base = rt_int(a), e = rt_int(b);
    if (e < 0) {
        if (base == 0) rt_throw("DivisionByZero", "0 的负数次幂未定义");
        return v_float(pow((double)base, (double)e));
    }
    long long acc = 1;
    while (e > 0) {
        if (e & 1) acc = rt_ck_mul(acc, base);
        base = rt_ck_mul(base, base);
        e >>= 1;
    }
    return v_int(acc);
}

/* 一元 +：数值原样，字符串/其它类型按解释器口径返回原值 */
static Val rt_pos_impor(Val v) { return v; }

/* 下标写入：dict 走键值表，其余走数组（IR 的 SETINDEX 不区分容器种类） */
static Val rt_setindex(Val c, Val i, Val v) {
    if (c.t == V_DICT) return rt_dict_set(c, i, v);
    return rt_arr_set(c, i, v);
}

/* for 循环迭代：长度与第 i 个元素，容器种类在运行期决定 */
static long long rt_iter_n(Val c) {
    if (c.t == V_ARR) return c.a ? c.a->n : 0;
    if (c.t == V_STR) return rt_u8len(c.s ? c.s : "");
    if (c.t == V_DICT) return c.a ? c.a->n / 2 : 0;
    return 0;
}

/* dict 迭代按「键」进行（对齐解释器 for k in d）；数组/字符串原样返回 */
static Val rt_iter_keys(Val c) {
    if (c.t == V_DICT) return rt_dict_keys(c);
    return c;
}

static Val rt_iter_at(Val c, long long i) {
    if (c.t == V_STR) {
        size_t clen = 0;
        const char *q = rt_u8_at(c.s ? c.s : "", i, &clen);
        if (!q) return v_null();
        return rt_vstr_range(q, clen);
    }
    return rt_index(c, v_int(i));
}


/* range(start, stop[, step])：IR 里 range 是普通调用，需要多参数版本 */
static Val rt_range3(Val s, Val e, Val st) {
    long long start = rt_int(s), stop = rt_int(e), step = rt_int(st);
    if (step == 0) rt_throw("ValueError", "range 的步长不能为 0");
    Arr *a = arr_new(8);
    long long i;
    if (step > 0) {
        for (i = start; i < stop; i += step) arr_push(a, v_int(i));
    } else {
        for (i = start; i > stop; i += step) arr_push(a, v_int(i));
    }
    Val v = v_arr();
    v.a = a;
    return v;
}

/* ===== 4.5.0：Unicode 简单大小写映射（同 impor/unicode_case.py 的表） =====
/* 只覆盖 1:1 映射；二分查找，未命中的码点原样保留。 */
#define RT_UC_N 420
static const unsigned int rt_uc_upper_from[] = {
    0x0061, 0x0062, 0x0063, 0x0064, 0x0065, 0x0066, 0x0067, 0x0068, 0x0069, 0x006A, 0x006B, 0x006C, 0x006D, 0x006E, 0x006F, 0x0070, 0x0071, 0x0072, 0x0073, 0x0074, 0x0075, 0x0076, 0x0077, 0x0078, 0x0079, 0x007A, 0x00E0, 0x00E1, 0x00E2, 0x00E3, 0x00E4, 0x00E5, 0x00E6, 0x00E7, 0x00E8, 0x00E9, 0x00EA, 0x00EB, 0x00EC, 0x00ED, 0x00EE, 0x00EF, 0x00F0, 0x00F1, 0x00F2, 0x00F3, 0x00F4, 0x00F5, 0x00F6, 0x00F8, 0x00F9, 0x00FA, 0x00FB, 0x00FC, 0x00FD, 0x00FE, 0x00FF, 0x0101, 0x0103, 0x0105, 0x0107, 0x0109, 0x010B, 0x010D, 0x010F, 0x0111, 0x0113, 0x0115, 0x0117, 0x0119, 0x011B, 0x011D, 0x011F, 0x0121, 0x0123, 0x0125, 0x0127, 0x0129, 0x012B, 0x012D, 0x012F, 0x0131, 0x0133, 0x0135, 0x0137, 0x013A, 0x013C, 0x013E, 0x0140, 0x0142, 0x0144, 0x0146, 0x0148, 0x014B, 0x014D, 0x014F, 0x0151, 0x0153, 0x0155, 0x0157, 0x0159, 0x015B, 0x015D, 0x015F, 0x0161, 0x0163, 0x0165, 0x0167, 0x0169, 0x016B, 0x016D, 0x016F, 0x0171, 0x0173, 0x0175, 0x0177, 0x017A, 0x017C, 0x017E, 0x017F, 0x0180, 0x0183, 0x0185, 0x0188, 0x018C, 0x0192, 0x0195, 0x0199, 0x019A, 0x019E, 0x01A1, 0x01A3, 0x01A5, 0x01A8, 0x01AD, 0x01B0, 0x01B4, 0x01B6, 0x01B9, 0x01BD, 0x01BF, 0x01C5, 0x01C6, 0x01C8, 0x01C9, 0x01CB, 0x01CC, 0x01CE, 0x01D0, 0x01D2, 0x01D4, 0x01D6, 0x01D8, 0x01DA, 0x01DC, 0x01DD, 0x01DF, 0x01E1, 0x01E3, 0x01E5, 0x01E7, 0x01E9, 0x01EB, 0x01ED, 0x01EF, 0x01F2, 0x01F3, 0x01F5, 0x01F9, 0x01FB, 0x01FD, 0x01FF, 0x0201, 0x0203, 0x0205, 0x0207, 0x0209, 0x020B, 0x020D, 0x020F, 0x0211, 0x0213, 0x0215, 0x0217, 0x0219, 0x021B, 0x021D, 0x021F, 0x0223, 0x0225, 0x0227, 0x0229, 0x022B, 0x022D, 0x022F, 0x0231, 0x0233, 0x023C, 0x023F, 0x0240, 0x0242, 0x0247, 0x0249, 0x024B, 0x024D, 0x024F, 0x0371, 0x0373, 0x0377, 0x037B, 0x037C, 0x037D, 0x03AC, 0x03AD, 0x03AE, 0x03AF, 0x03B1, 0x03B2, 0x03B3, 0x03B4, 0x03B5, 0x03B6, 0x03B7, 0x03B8, 0x03B9, 0x03BA, 0x03BB, 0x03BC, 0x03BD, 0x03BE, 0x03BF, 0x03C0, 0x03C1, 0x03C2, 0x03C3, 0x03C4, 0x03C5, 0x03C6, 0x03C7, 0x03C8, 0x03C9, 0x03CA, 0x03CB, 0x03CC, 0x03CD, 0x03CE, 0x03D0, 0x03D1, 0x03D5, 0x03D6, 0x03D7, 0x03D9, 0x03DB, 0x03DD, 0x03DF, 0x03E1, 0x03E3, 0x03E5, 0x03E7, 0x03E9, 0x03EB, 0x03ED, 0x03EF, 0x03F0, 0x03F1, 0x03F2, 0x03F3, 0x03F5, 0x03F8, 0x03FB, 0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437, 0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F, 0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447, 0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D, 0x044E, 0x044F, 0x0450, 0x0451, 0x0452, 0x0453, 0x0454, 0x0455, 0x0456, 0x0457, 0x0458, 0x0459, 0x045A, 0x045B, 0x045C, 0x045D, 0x045E, 0x045F, 0x0461, 0x0463, 0x0465, 0x0467, 0x0469, 0x046B, 0x046D, 0x046F, 0x0471, 0x0473, 0x0475, 0x0477, 0x0479, 0x047B, 0x047D, 0x047F, 0x0481, 0x048B, 0x048D, 0x048F, 0x0491, 0x0493, 0x0495, 0x0497, 0x0499, 0x049B, 0x049D, 0x049F, 0x04A1, 0x04A3, 0x04A5, 0x04A7, 0x04A9, 0x04AB, 0x04AD, 0x04AF, 0x04B1, 0x04B3, 0x04B5, 0x04B7, 0x04B9, 0x04BB, 0x04BD, 0x04BF, 0x04C2, 0x04C4, 0x04C6, 0x04C8, 0x04CA, 0x04CC, 0x04CE, 0x04CF, 0x04D1, 0x04D3, 0x04D5, 0x04D7, 0x04D9, 0x04DB, 0x04DD, 0x04DF, 0x04E1, 0x04E3, 0x04E5, 0x04E7, 0x04E9, 0x04EB, 0x04ED, 0x04EF, 0x04F1, 0x04F3, 0x04F5, 0x04F7, 0x04F9, 0x04FB, 0x04FD, 0x04FF, 0xFF41, 0xFF42, 0xFF43, 0xFF44, 0xFF45, 0xFF46, 0xFF47, 0xFF48, 0xFF49, 0xFF4A, 0xFF4B, 0xFF4C, 0xFF4D, 0xFF4E, 0xFF4F, 0xFF50, 0xFF51, 0xFF52, 0xFF53, 0xFF54, 0xFF55, 0xFF56, 0xFF57, 0xFF58, 0xFF59, 0xFF5A
};
static const unsigned int rt_uc_upper_to[] = {
    0x0041, 0x0042, 0x0043, 0x0044, 0x0045, 0x0046, 0x0047, 0x0048, 0x0049, 0x004A, 0x004B, 0x004C, 0x004D, 0x004E, 0x004F, 0x0050, 0x0051, 0x0052, 0x0053, 0x0054, 0x0055, 0x0056, 0x0057, 0x0058, 0x0059, 0x005A, 0x00C0, 0x00C1, 0x00C2, 0x00C3, 0x00C4, 0x00C5, 0x00C6, 0x00C7, 0x00C8, 0x00C9, 0x00CA, 0x00CB, 0x00CC, 0x00CD, 0x00CE, 0x00CF, 0x00D0, 0x00D1, 0x00D2, 0x00D3, 0x00D4, 0x00D5, 0x00D6, 0x00D8, 0x00D9, 0x00DA, 0x00DB, 0x00DC, 0x00DD, 0x00DE, 0x0178, 0x0100, 0x0102, 0x0104, 0x0106, 0x0108, 0x010A, 0x010C, 0x010E, 0x0110, 0x0112, 0x0114, 0x0116, 0x0118, 0x011A, 0x011C, 0x011E, 0x0120, 0x0122, 0x0124, 0x0126, 0x0128, 0x012A, 0x012C, 0x012E, 0x0049, 0x0132, 0x0134, 0x0136, 0x0139, 0x013B, 0x013D, 0x013F, 0x0141, 0x0143, 0x0145, 0x0147, 0x014A, 0x014C, 0x014E, 0x0150, 0x0152, 0x0154, 0x0156, 0x0158, 0x015A, 0x015C, 0x015E, 0x0160, 0x0162, 0x0164, 0x0166, 0x0168, 0x016A, 0x016C, 0x016E, 0x0170, 0x0172, 0x0174, 0x0176, 0x0179, 0x017B, 0x017D, 0x0053, 0x0243, 0x0182, 0x0184, 0x0187, 0x018B, 0x0191, 0x01F6, 0x0198, 0x023D, 0x0220, 0x01A0, 0x01A2, 0x01A4, 0x01A7, 0x01AC, 0x01AF, 0x01B3, 0x01B5, 0x01B8, 0x01BC, 0x01F7, 0x01C4, 0x01C4, 0x01C7, 0x01C7, 0x01CA, 0x01CA, 0x01CD, 0x01CF, 0x01D1, 0x01D3, 0x01D5, 0x01D7, 0x01D9, 0x01DB, 0x018E, 0x01DE, 0x01E0, 0x01E2, 0x01E4, 0x01E6, 0x01E8, 0x01EA, 0x01EC, 0x01EE, 0x01F1, 0x01F1, 0x01F4, 0x01F8, 0x01FA, 0x01FC, 0x01FE, 0x0200, 0x0202, 0x0204, 0x0206, 0x0208, 0x020A, 0x020C, 0x020E, 0x0210, 0x0212, 0x0214, 0x0216, 0x0218, 0x021A, 0x021C, 0x021E, 0x0222, 0x0224, 0x0226, 0x0228, 0x022A, 0x022C, 0x022E, 0x0230, 0x0232, 0x023B, 0x2C7E, 0x2C7F, 0x0241, 0x0246, 0x0248, 0x024A, 0x024C, 0x024E, 0x0370, 0x0372, 0x0376, 0x03FD, 0x03FE, 0x03FF, 0x0386, 0x0388, 0x0389, 0x038A, 0x0391, 0x0392, 0x0393, 0x0394, 0x0395, 0x0396, 0x0397, 0x0398, 0x0399, 0x039A, 0x039B, 0x039C, 0x039D, 0x039E, 0x039F, 0x03A0, 0x03A1, 0x03A3, 0x03A3, 0x03A4, 0x03A5, 0x03A6, 0x03A7, 0x03A8, 0x03A9, 0x03AA, 0x03AB, 0x038C, 0x038E, 0x038F, 0x0392, 0x0398, 0x03A6, 0x03A0, 0x03CF, 0x03D8, 0x03DA, 0x03DC, 0x03DE, 0x03E0, 0x03E2, 0x03E4, 0x03E6, 0x03E8, 0x03EA, 0x03EC, 0x03EE, 0x039A, 0x03A1, 0x03F9, 0x037F, 0x0395, 0x03F7, 0x03FA, 0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417, 0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F, 0x0420, 0x0421, 0x0422, 0x0423, 0x0424, 0x0425, 0x0426, 0x0427, 0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F, 0x0400, 0x0401, 0x0402, 0x0403, 0x0404, 0x0405, 0x0406, 0x0407, 0x0408, 0x0409, 0x040A, 0x040B, 0x040C, 0x040D, 0x040E, 0x040F, 0x0460, 0x0462, 0x0464, 0x0466, 0x0468, 0x046A, 0x046C, 0x046E, 0x0470, 0x0472, 0x0474, 0x0476, 0x0478, 0x047A, 0x047C, 0x047E, 0x0480, 0x048A, 0x048C, 0x048E, 0x0490, 0x0492, 0x0494, 0x0496, 0x0498, 0x049A, 0x049C, 0x049E, 0x04A0, 0x04A2, 0x04A4, 0x04A6, 0x04A8, 0x04AA, 0x04AC, 0x04AE, 0x04B0, 0x04B2, 0x04B4, 0x04B6, 0x04B8, 0x04BA, 0x04BC, 0x04BE, 0x04C1, 0x04C3, 0x04C5, 0x04C7, 0x04C9, 0x04CB, 0x04CD, 0x04C0, 0x04D0, 0x04D2, 0x04D4, 0x04D6, 0x04D8, 0x04DA, 0x04DC, 0x04DE, 0x04E0, 0x04E2, 0x04E4, 0x04E6, 0x04E8, 0x04EA, 0x04EC, 0x04EE, 0x04F0, 0x04F2, 0x04F4, 0x04F6, 0x04F8, 0x04FA, 0x04FC, 0x04FE, 0xFF21, 0xFF22, 0xFF23, 0xFF24, 0xFF25, 0xFF26, 0xFF27, 0xFF28, 0xFF29, 0xFF2A, 0xFF2B, 0xFF2C, 0xFF2D, 0xFF2E, 0xFF2F, 0xFF30, 0xFF31, 0xFF32, 0xFF33, 0xFF34, 0xFF35, 0xFF36, 0xFF37, 0xFF38, 0xFF39, 0xFF3A
};
#define RT_UC_LN 432
static const unsigned int rt_uc_lower_from[] = {
    0x0041, 0x0042, 0x0043, 0x0044, 0x0045, 0x0046, 0x0047, 0x0048, 0x0049, 0x004A, 0x004B, 0x004C, 0x004D, 0x004E, 0x004F, 0x0050, 0x0051, 0x0052, 0x0053, 0x0054, 0x0055, 0x0056, 0x0057, 0x0058, 0x0059, 0x005A, 0x00C0, 0x00C1, 0x00C2, 0x00C3, 0x00C4, 0x00C5, 0x00C6, 0x00C7, 0x00C8, 0x00C9, 0x00CA, 0x00CB, 0x00CC, 0x00CD, 0x00CE, 0x00CF, 0x00D0, 0x00D1, 0x00D2, 0x00D3, 0x00D4, 0x00D5, 0x00D6, 0x00D8, 0x00D9, 0x00DA, 0x00DB, 0x00DC, 0x00DD, 0x00DE, 0x0100, 0x0102, 0x0104, 0x0106, 0x0108, 0x010A, 0x010C, 0x010E, 0x0110, 0x0112, 0x0114, 0x0116, 0x0118, 0x011A, 0x011C, 0x011E, 0x0120, 0x0122, 0x0124, 0x0126, 0x0128, 0x012A, 0x012C, 0x012E, 0x0132, 0x0134, 0x0136, 0x0139, 0x013B, 0x013D, 0x013F, 0x0141, 0x0143, 0x0145, 0x0147, 0x014A, 0x014C, 0x014E, 0x0150, 0x0152, 0x0154, 0x0156, 0x0158, 0x015A, 0x015C, 0x015E, 0x0160, 0x0162, 0x0164, 0x0166, 0x0168, 0x016A, 0x016C, 0x016E, 0x0170, 0x0172, 0x0174, 0x0176, 0x0178, 0x0179, 0x017B, 0x017D, 0x0181, 0x0182, 0x0184, 0x0186, 0x0187, 0x0189, 0x018A, 0x018B, 0x018E, 0x018F, 0x0190, 0x0191, 0x0193, 0x0194, 0x0196, 0x0197, 0x0198, 0x019C, 0x019D, 0x019F, 0x01A0, 0x01A2, 0x01A4, 0x01A6, 0x01A7, 0x01A9, 0x01AC, 0x01AE, 0x01AF, 0x01B1, 0x01B2, 0x01B3, 0x01B5, 0x01B7, 0x01B8, 0x01BC, 0x01C4, 0x01C5, 0x01C7, 0x01C8, 0x01CA, 0x01CB, 0x01CD, 0x01CF, 0x01D1, 0x01D3, 0x01D5, 0x01D7, 0x01D9, 0x01DB, 0x01DE, 0x01E0, 0x01E2, 0x01E4, 0x01E6, 0x01E8, 0x01EA, 0x01EC, 0x01EE, 0x01F1, 0x01F2, 0x01F4, 0x01F6, 0x01F7, 0x01F8, 0x01FA, 0x01FC, 0x01FE, 0x0200, 0x0202, 0x0204, 0x0206, 0x0208, 0x020A, 0x020C, 0x020E, 0x0210, 0x0212, 0x0214, 0x0216, 0x0218, 0x021A, 0x021C, 0x021E, 0x0220, 0x0222, 0x0224, 0x0226, 0x0228, 0x022A, 0x022C, 0x022E, 0x0230, 0x0232, 0x023A, 0x023B, 0x023D, 0x023E, 0x0241, 0x0243, 0x0244, 0x0245, 0x0246, 0x0248, 0x024A, 0x024C, 0x024E, 0x0370, 0x0372, 0x0376, 0x037F, 0x0386, 0x0388, 0x0389, 0x038A, 0x038C, 0x038E, 0x038F, 0x0391, 0x0392, 0x0393, 0x0394, 0x0395, 0x0396, 0x0397, 0x0398, 0x0399, 0x039A, 0x039B, 0x039C, 0x039D, 0x039E, 0x039F, 0x03A0, 0x03A1, 0x03A3, 0x03A4, 0x03A5, 0x03A6, 0x03A7, 0x03A8, 0x03A9, 0x03AA, 0x03AB, 0x03CF, 0x03D8, 0x03DA, 0x03DC, 0x03DE, 0x03E0, 0x03E2, 0x03E4, 0x03E6, 0x03E8, 0x03EA, 0x03EC, 0x03EE, 0x03F4, 0x03F7, 0x03F9, 0x03FA, 0x03FD, 0x03FE, 0x03FF, 0x0400, 0x0401, 0x0402, 0x0403, 0x0404, 0x0405, 0x0406, 0x0407, 0x0408, 0x0409, 0x040A, 0x040B, 0x040C, 0x040D, 0x040E, 0x040F, 0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417, 0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F, 0x0420, 0x0421, 0x0422, 0x0423, 0x0424, 0x0425, 0x0426, 0x0427, 0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F, 0x0460, 0x0462, 0x0464, 0x0466, 0x0468, 0x046A, 0x046C, 0x046E, 0x0470, 0x0472, 0x0474, 0x0476, 0x0478, 0x047A, 0x047C, 0x047E, 0x0480, 0x048A, 0x048C, 0x048E, 0x0490, 0x0492, 0x0494, 0x0496, 0x0498, 0x049A, 0x049C, 0x049E, 0x04A0, 0x04A2, 0x04A4, 0x04A6, 0x04A8, 0x04AA, 0x04AC, 0x04AE, 0x04B0, 0x04B2, 0x04B4, 0x04B6, 0x04B8, 0x04BA, 0x04BC, 0x04BE, 0x04C0, 0x04C1, 0x04C3, 0x04C5, 0x04C7, 0x04C9, 0x04CB, 0x04CD, 0x04D0, 0x04D2, 0x04D4, 0x04D6, 0x04D8, 0x04DA, 0x04DC, 0x04DE, 0x04E0, 0x04E2, 0x04E4, 0x04E6, 0x04E8, 0x04EA, 0x04EC, 0x04EE, 0x04F0, 0x04F2, 0x04F4, 0x04F6, 0x04F8, 0x04FA, 0x04FC, 0x04FE, 0xFF21, 0xFF22, 0xFF23, 0xFF24, 0xFF25, 0xFF26, 0xFF27, 0xFF28, 0xFF29, 0xFF2A, 0xFF2B, 0xFF2C, 0xFF2D, 0xFF2E, 0xFF2F, 0xFF30, 0xFF31, 0xFF32, 0xFF33, 0xFF34, 0xFF35, 0xFF36, 0xFF37, 0xFF38, 0xFF39, 0xFF3A
};
static const unsigned int rt_uc_lower_to[] = {
    0x0061, 0x0062, 0x0063, 0x0064, 0x0065, 0x0066, 0x0067, 0x0068, 0x0069, 0x006A, 0x006B, 0x006C, 0x006D, 0x006E, 0x006F, 0x0070, 0x0071, 0x0072, 0x0073, 0x0074, 0x0075, 0x0076, 0x0077, 0x0078, 0x0079, 0x007A, 0x00E0, 0x00E1, 0x00E2, 0x00E3, 0x00E4, 0x00E5, 0x00E6, 0x00E7, 0x00E8, 0x00E9, 0x00EA, 0x00EB, 0x00EC, 0x00ED, 0x00EE, 0x00EF, 0x00F0, 0x00F1, 0x00F2, 0x00F3, 0x00F4, 0x00F5, 0x00F6, 0x00F8, 0x00F9, 0x00FA, 0x00FB, 0x00FC, 0x00FD, 0x00FE, 0x0101, 0x0103, 0x0105, 0x0107, 0x0109, 0x010B, 0x010D, 0x010F, 0x0111, 0x0113, 0x0115, 0x0117, 0x0119, 0x011B, 0x011D, 0x011F, 0x0121, 0x0123, 0x0125, 0x0127, 0x0129, 0x012B, 0x012D, 0x012F, 0x0133, 0x0135, 0x0137, 0x013A, 0x013C, 0x013E, 0x0140, 0x0142, 0x0144, 0x0146, 0x0148, 0x014B, 0x014D, 0x014F, 0x0151, 0x0153, 0x0155, 0x0157, 0x0159, 0x015B, 0x015D, 0x015F, 0x0161, 0x0163, 0x0165, 0x0167, 0x0169, 0x016B, 0x016D, 0x016F, 0x0171, 0x0173, 0x0175, 0x0177, 0x00FF, 0x017A, 0x017C, 0x017E, 0x0253, 0x0183, 0x0185, 0x0254, 0x0188, 0x0256, 0x0257, 0x018C, 0x01DD, 0x0259, 0x025B, 0x0192, 0x0260, 0x0263, 0x0269, 0x0268, 0x0199, 0x026F, 0x0272, 0x0275, 0x01A1, 0x01A3, 0x01A5, 0x0280, 0x01A8, 0x0283, 0x01AD, 0x0288, 0x01B0, 0x028A, 0x028B, 0x01B4, 0x01B6, 0x0292, 0x01B9, 0x01BD, 0x01C6, 0x01C6, 0x01C9, 0x01C9, 0x01CC, 0x01CC, 0x01CE, 0x01D0, 0x01D2, 0x01D4, 0x01D6, 0x01D8, 0x01DA, 0x01DC, 0x01DF, 0x01E1, 0x01E3, 0x01E5, 0x01E7, 0x01E9, 0x01EB, 0x01ED, 0x01EF, 0x01F3, 0x01F3, 0x01F5, 0x0195, 0x01BF, 0x01F9, 0x01FB, 0x01FD, 0x01FF, 0x0201, 0x0203, 0x0205, 0x0207, 0x0209, 0x020B, 0x020D, 0x020F, 0x0211, 0x0213, 0x0215, 0x0217, 0x0219, 0x021B, 0x021D, 0x021F, 0x019E, 0x0223, 0x0225, 0x0227, 0x0229, 0x022B, 0x022D, 0x022F, 0x0231, 0x0233, 0x2C65, 0x023C, 0x019A, 0x2C66, 0x0242, 0x0180, 0x0289, 0x028C, 0x0247, 0x0249, 0x024B, 0x024D, 0x024F, 0x0371, 0x0373, 0x0377, 0x03F3, 0x03AC, 0x03AD, 0x03AE, 0x03AF, 0x03CC, 0x03CD, 0x03CE, 0x03B1, 0x03B2, 0x03B3, 0x03B4, 0x03B5, 0x03B6, 0x03B7, 0x03B8, 0x03B9, 0x03BA, 0x03BB, 0x03BC, 0x03BD, 0x03BE, 0x03BF, 0x03C0, 0x03C1, 0x03C3, 0x03C4, 0x03C5, 0x03C6, 0x03C7, 0x03C8, 0x03C9, 0x03CA, 0x03CB, 0x03D7, 0x03D9, 0x03DB, 0x03DD, 0x03DF, 0x03E1, 0x03E3, 0x03E5, 0x03E7, 0x03E9, 0x03EB, 0x03ED, 0x03EF, 0x03B8, 0x03F8, 0x03F2, 0x03FB, 0x037B, 0x037C, 0x037D, 0x0450, 0x0451, 0x0452, 0x0453, 0x0454, 0x0455, 0x0456, 0x0457, 0x0458, 0x0459, 0x045A, 0x045B, 0x045C, 0x045D, 0x045E, 0x045F, 0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437, 0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F, 0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447, 0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D, 0x044E, 0x044F, 0x0461, 0x0463, 0x0465, 0x0467, 0x0469, 0x046B, 0x046D, 0x046F, 0x0471, 0x0473, 0x0475, 0x0477, 0x0479, 0x047B, 0x047D, 0x047F, 0x0481, 0x048B, 0x048D, 0x048F, 0x0491, 0x0493, 0x0495, 0x0497, 0x0499, 0x049B, 0x049D, 0x049F, 0x04A1, 0x04A3, 0x04A5, 0x04A7, 0x04A9, 0x04AB, 0x04AD, 0x04AF, 0x04B1, 0x04B3, 0x04B5, 0x04B7, 0x04B9, 0x04BB, 0x04BD, 0x04BF, 0x04CF, 0x04C2, 0x04C4, 0x04C6, 0x04C8, 0x04CA, 0x04CC, 0x04CE, 0x04D1, 0x04D3, 0x04D5, 0x04D7, 0x04D9, 0x04DB, 0x04DD, 0x04DF, 0x04E1, 0x04E3, 0x04E5, 0x04E7, 0x04E9, 0x04EB, 0x04ED, 0x04EF, 0x04F1, 0x04F3, 0x04F5, 0x04F7, 0x04F9, 0x04FB, 0x04FD, 0x04FF, 0xFF41, 0xFF42, 0xFF43, 0xFF44, 0xFF45, 0xFF46, 0xFF47, 0xFF48, 0xFF49, 0xFF4A, 0xFF4B, 0xFF4C, 0xFF4D, 0xFF4E, 0xFF4F, 0xFF50, 0xFF51, 0xFF52, 0xFF53, 0xFF54, 0xFF55, 0xFF56, 0xFF57, 0xFF58, 0xFF59, 0xFF5A
};

static unsigned int rt_uc_lookup(const unsigned int *from, const unsigned int *to,
                                 int n, unsigned int cp) {
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (from[mid] == cp) return to[mid];
        if (from[mid] < cp) lo = mid + 1; else hi = mid - 1;
    }
    return cp;
}

/* UTF-8 解码一个码点；*len 返回字节数 */
static unsigned int rt_uc_decode(const unsigned char *p, int *len) {
    unsigned int cp;
    if (p[0] < 0x80) { *len = 1; return p[0]; }
    if ((p[0] & 0xE0) == 0xC0) { cp = p[0] & 0x1F; *len = 2; }
    else if ((p[0] & 0xF0) == 0xE0) { cp = p[0] & 0x0F; *len = 3; }
    else if ((p[0] & 0xF8) == 0xF0) { cp = p[0] & 0x07; *len = 4; }
    else { *len = 1; return p[0]; }
    {
        int i;
        for (i = 1; i < *len; i++) {
            if ((p[i] & 0xC0) != 0x80) { *len = 1; return p[0]; }
            cp = (cp << 6) | (p[i] & 0x3F);
        }
    }
    return cp;
}

static void rt_uc_encode(unsigned int cp, char *out, int *n) {
    if (cp < 0x80) { out[0] = (char)cp; *n = 1; }
    else if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F)); *n = 2;
    } else if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F)); *n = 3;
    } else {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F)); *n = 4;
    }
}

static Val rt_uc_map(Val v, int to_upper) {
    const char *s = rt_str_of(v);
    size_t blen = strlen(s);
    char *buf = (char *)malloc(blen * 2 + 1);
    size_t o = 0;
    const unsigned char *p = (const unsigned char *)s;
    if (!buf) rt_abort("内存不足");
    while (*p) {
        int clen = 1, elen = 1;
        unsigned int cp = rt_uc_decode(p, &clen);
        unsigned int out;
        char enc[4];
        if (to_upper) out = rt_uc_lookup(rt_uc_upper_from, rt_uc_upper_to, RT_UC_N, cp);
        else out = rt_uc_lookup(rt_uc_lower_from, rt_uc_lower_to, RT_UC_LN, cp);
        rt_uc_encode(out, enc, &elen);
        memcpy(buf + o, enc, (size_t)elen);
        o += (size_t)elen;
        p += clen;
    }
    buf[o] = '\0';
    {
        Val r = v_str(buf);
        free(buf);
        return r;
    }
}

/* 4.5：ord / chr —— 与解释器同口径（按 Unicode 码点，不是字节偏移）。
   依赖上面的 rt_uc_decode / rt_uc_encode，因此定义在本文件末尾。 */
static Val rt_ord(Val v) {
    const unsigned char *p = (const unsigned char *)rt_str_of(v);
    int len = 1;
    if (!p[0]) rt_abort("ord 的参数不能是空串");
    return v_int((long long)rt_uc_decode(p, &len));
}

static Val rt_chr(Val v) {
    long long cp = rt_int(v);
    char enc[4];
    char buf[8];
    int n = 1;
    if (cp < 0 || cp > 0x10FFFF) rt_abort("chr 的码点超出范围（0..1114111）");
    rt_uc_encode((unsigned int)cp, enc, &n);
    memcpy(buf, enc, (size_t)n);
    buf[n] = 0;
    return v_str(buf);
}

/* ==================================================================
   5.18：C 后端语义补全（与解释器 builtins.py 同口径）
   strsplit / strcount / arrinsert / arrremove / arrsort / arrcount
   any / all / zip / enumerate / map / filter / hash
   ------------------------------------------------------------------
   这些内建此前只在解释器可用，C 后端一编译就报“暂不支持”。
   本段追加在文件末尾，可直接复用上面已有的 arr_new / arr_push /
   rt_val_dup / rt_val_eq / rt_cmp_i / rt_call / rt_truth。
   ================================================================== */

static Val rt_str_ndup(const char *p, size_t n) {
    char *buf = (char *)malloc(n + 1);
    if (!buf) rt_abort("内存不足");
    memcpy(buf, p, n);
    buf[n] = '\0';
    {
        Val v = v_str(buf);
        free(buf);
        return v;
    }
}

static int rt_isspace_ch(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

/* strsplit(s[, sep[, maxsplit]])：sep 为 Null 时按连续空白切分（同 Python str.split()） */
static Val rt_strsplit(Val s, Val sep, Val maxsp) {
    const char *text = rt_str_of(s);
    const char *sp = (sep.t == V_NULL) ? NULL : rt_str_of(sep);
    long long maxs = (maxsp.t == V_NULL) ? -1 : rt_int(maxsp);
    Val r = v_arr();
    r.a = arr_new(8);
    if (!sp) {
        const char *p = text;
        long long done = 0;
        for (;;) {
            while (*p && rt_isspace_ch(*p)) p++;
            if (!*p) break;
            if (maxs >= 0 && done >= maxs) { arr_push(r.a, v_str(p)); break; }
            {
                const char *st = p;
                while (*p && !rt_isspace_ch(*p)) p++;
                arr_push(r.a, rt_str_ndup(st, (size_t)(p - st)));
            }
            done++;
        }
        return r;
    }
    {
        size_t sl = strlen(sp);
        const char *p = text;
        long long done = 0;
        if (sl == 0) rt_abort("strsplit 的分隔符不能是空串");
        for (;;) {
            const char *hit;
            if (maxs >= 0 && done >= maxs) { arr_push(r.a, v_str(p)); break; }
            hit = strstr(p, sp);
            if (!hit) { arr_push(r.a, v_str(p)); break; }
            arr_push(r.a, rt_str_ndup(p, (size_t)(hit - p)));
            p = hit + sl;
            done++;
        }
    }
    return r;
}

/* strcount(s, sub)：不重叠出现次数 */
static Val rt_strcount(Val s, Val sub) {
    const char *t = rt_str_of(s);
    const char *u = rt_str_of(sub);
    size_t ul = strlen(u);
    const char *p = t;
    long long n = 0;
    if (ul == 0) return v_int((long long)strlen(t) + 1);
    for (;;) {
        p = strstr(p, u);
        if (!p) break;
        n++;
        p += ul;
    }
    return v_int(n);
}

/* arrinsert(arr, i, v)：返回新数组，负数下标同 Python list.insert */
static Val rt_arrinsert(Val a, Val idx, Val v) {
    long long n, i, k;
    Val r;
    if (a.t != V_ARR || !a.a) rt_abort("arrinsert 需要数组");
    n = a.a->n;
    i = rt_int(idx);
    if (i < 0) {
        i += n;
        if (i < 0) i = 0;
    }
    if (i > n) i = n;
    r = v_arr();
    r.a = arr_new(n + 1);
    for (k = 0; k < i; k++) arr_push(r.a, rt_val_dup(a.a->items[k]));
    arr_push(r.a, rt_val_dup(v));
    for (k = i; k < n; k++) arr_push(r.a, rt_val_dup(a.a->items[k]));
    return r;
}

/* arrremove(arr, v)：删掉首个相等元素，返回新数组；找不到抛 ValueError */
static Val rt_arrremove(Val a, Val v) {
    long long n, k, found = -1;
    Val r;
    if (a.t != V_ARR || !a.a) rt_abort("arrremove 需要数组");
    n = a.a->n;
    for (k = 0; k < n; k++) {
        if (rt_val_eq(a.a->items[k], v)) { found = k; break; }
    }
    if (found < 0) {
        Val msg = rt_tostr(v);
        char buf[512];
        snprintf(buf, sizeof(buf), "arrremove 找不到元素：%s", msg.s ? msg.s : "");
        rt_throw("ValueError", buf);
        return v_null();
    }
    r = v_arr();
    r.a = arr_new(n > 0 ? n - 1 : 0);
    for (k = 0; k < n; k++) {
        if (k == found) continue;
        arr_push(r.a, rt_val_dup(a.a->items[k]));
    }
    return r;
}

/* 稳定归并排序，保证与解释器 sorted() 同序 */
static int rt_cmp_sort(Val a, Val b) {
    int c = rt_cmp_i(a, b);
    if (c != -2) return c;
    {
        Val sa = rt_tostr(a), sb = rt_tostr(b);
        int d = strcmp(sa.s ? sa.s : "", sb.s ? sb.s : "");
        rt_val_free(sa);
        rt_val_free(sb);
        return d < 0 ? -1 : (d > 0 ? 1 : 0);
    }
}

static void rt_msort_merge(Val *buf, Val *tmp, long long lo, long long mid, long long hi) {
    long long i = lo, j = mid, k = lo;
    while (i < mid && j < hi) {
        if (rt_cmp_sort(buf[i], buf[j]) <= 0) tmp[k++] = buf[i++];
        else tmp[k++] = buf[j++];
    }
    while (i < mid) tmp[k++] = buf[i++];
    while (j < hi) tmp[k++] = buf[j++];
    for (k = lo; k < hi; k++) buf[k] = tmp[k];
}

static void rt_msort(Val *buf, Val *tmp, long long lo, long long hi) {
    long long mid;
    if (hi - lo < 2) return;
    mid = lo + (hi - lo) / 2;
    rt_msort(buf, tmp, lo, mid);
    rt_msort(buf, tmp, mid, hi);
    rt_msort_merge(buf, tmp, lo, mid, hi);
}

/* arrsort(arr[, reverse])：返回排好序的新数组，不改原数组 */
static Val rt_arrsort(Val a, Val rev) {
    long long n, k;
    Val r;
    Val *buf;
    Val *tmp;
    if (a.t != V_ARR || !a.a) rt_abort("arrsort 需要数组");
    n = a.a->n;
    r = v_arr();
    r.a = arr_new(n);
    if (n <= 0) return r;
    buf = (Val *)malloc(sizeof(Val) * (size_t)n);
    tmp = (Val *)malloc(sizeof(Val) * (size_t)n);
    if (!buf || !tmp) {
        free(buf);
        free(tmp);
        rt_abort("内存不足");
    }
    for (k = 0; k < n; k++) buf[k] = rt_val_dup(a.a->items[k]);
    rt_msort(buf, tmp, 0, n);
    if (rt_truth(rev)) {
        for (k = n - 1; k >= 0; k--) arr_push(r.a, buf[k]);
    } else {
        for (k = 0; k < n; k++) arr_push(r.a, buf[k]);
    }
    free(buf);
    free(tmp);
    return r;
}

/* arrcount(arr, v)：等于 v 的元素个数 */
static Val rt_arrcount(Val a, Val v) {
    long long n, k, c = 0;
    if (a.t != V_ARR || !a.a) rt_abort("arrcount 需要数组");
    n = a.a->n;
    for (k = 0; k < n; k++) if (rt_val_eq(a.a->items[k], v)) c++;
    return v_int(c);
}

/* any(arr) / all(arr) */
static Val rt_any(Val a) {
    long long k;
    a = rt_iter_list(a);
    if (a.t != V_ARR || !a.a) rt_abort("any 需要数组");
    for (k = 0; k < a.a->n; k++) if (rt_truth(a.a->items[k])) return v_bool(1);
    return v_bool(0);
}

static Val rt_all(Val a) {
    long long k;
    a = rt_iter_list(a);
    if (a.t != V_ARR || !a.a) rt_abort("all 需要数组");
    for (k = 0; k < a.a->n; k++) if (!rt_truth(a.a->items[k])) return v_bool(0);
    return v_bool(1);
}

/* enumerate(arr)：[[0, x0], [1, x1], ...] */
static Val rt_enumerate(Val a) {
    long long n, k;
    Val r;
    a = rt_iter_list(a);
    if (a.t != V_ARR || !a.a) rt_abort("enumerate 需要数组");
    n = a.a->n;
    r = v_arr();
    r.a = arr_new(n);
    for (k = 0; k < n; k++) {
        Val row = rt_arr_of(2, v_int(k), a.a->items[k]);
        arr_push(r.a, row);
    }
    return r;
}

/* zip(a, b, ...)：按位组合，长度取最短；调用形式 rt_zip(参数个数, a, b, ...) */
static Val rt_zip(long long n, ...) {
    va_list ap;
    Val *arrs;
    Val r;
    long long k, i, minlen = -1;
    r = v_arr();
    r.a = arr_new(8);
    if (n <= 0) return r;
    arrs = (Val *)malloc(sizeof(Val) * (size_t)n);
    if (!arrs) rt_abort("内存不足");
    va_start(ap, n);
    for (k = 0; k < n; k++) arrs[k] = rt_iter_list(va_arg(ap, Val));
    va_end(ap);
    for (k = 0; k < n; k++) {
        if (arrs[k].t != V_ARR || !arrs[k].a) {
            free(arrs);
            rt_abort("zip 的每个参数都必须是数组");
        }
        if (minlen < 0 || arrs[k].a->n < minlen) minlen = arrs[k].a->n;
    }
    for (i = 0; i < minlen; i++) {
        Val row = v_arr();
        row.a = arr_new(n);
        for (k = 0; k < n; k++) arr_push(row.a, rt_val_dup(arrs[k].a->items[i]));
        arr_push(r.a, row);
    }
    free(arrs);
    return r;
}

/* map(fn, arr) / filter(fn, arr)：fn 是一元函数值，走 rt_call */
static Val rt_map(Val fn, Val a) {
    long long n, k;
    Val r;
    a = rt_iter_list(a);
    if (a.t != V_ARR || !a.a) rt_abort("map 的第二个参数需要数组");
    if (fn.t != V_FUNC || !fn.fn) rt_throw("TypeError", "map 的第一个参数必须是函数");
    n = a.a->n;
    r = v_arr();
    r.a = arr_new(n);
    for (k = 0; k < n; k++) {
        Val arg = rt_val_dup(a.a->items[k]);
        arr_push(r.a, rt_call(fn, &arg, 1));
    }
    return r;
}

static Val rt_filter(Val fn, Val a) {
    long long n, k;
    Val r;
    a = rt_iter_list(a);
    if (a.t != V_ARR || !a.a) rt_abort("filter 的第二个参数需要数组");
    if (fn.t != V_FUNC || !fn.fn) rt_throw("TypeError", "filter 的第一个参数必须是函数");
    n = a.a->n;
    r = v_arr();
    r.a = arr_new(n);
    for (k = 0; k < n; k++) {
        Val arg = rt_val_dup(a.a->items[k]);
        if (rt_truth(rt_call(fn, &arg, 1))) arr_push(r.a, rt_val_dup(a.a->items[k]));
    }
    return r;
}

/* ---------- hash：MD5(s) 的小写十六进制，与 hashlib.md5 一致 ---------- */
typedef struct {
    unsigned int st[4];
    unsigned long long len;
} RtMd5;

static unsigned int rt_md5_K[64];
static int rt_md5_K_ready = 0;

static void rt_md5_prepare(void) {
    int i;
    if (rt_md5_K_ready) return;
    /* K[i] = floor(|sin(i+1)| * 2^32)，现算避免手抄常量出错 */
    for (i = 0; i < 64; i++)
        rt_md5_K[i] = (unsigned int)(4294967296.0 * fabs(sin((double)(i + 1))));
    rt_md5_K_ready = 1;
}

static unsigned int rt_md5_rotl(unsigned int x, int c) {
    return (unsigned int)((x << c) | (x >> (32 - c)));
}

static void rt_md5_block(RtMd5 *m, const unsigned char *p) {
    static const int S[64] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
        6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21
    };
    unsigned int a = m->st[0], b = m->st[1], c = m->st[2], d = m->st[3];
    unsigned int M[16];
    int i;
    for (i = 0; i < 16; i++)
        M[i] = (unsigned int)p[i * 4] | ((unsigned int)p[i * 4 + 1] << 8) |
               ((unsigned int)p[i * 4 + 2] << 16) | ((unsigned int)p[i * 4 + 3] << 24);
    for (i = 0; i < 64; i++) {
        unsigned int f;
        int g;
        if (i < 16) { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) % 16; }
        else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) % 16; }
        else { f = c ^ (b | ~d); g = (7 * i) % 16; }
        {
            unsigned int tmp = d;
            d = c;
            c = b;
            b = b + rt_md5_rotl(a + f + rt_md5_K[i] + M[g], S[i]);
            a = tmp;
        }
    }
    m->st[0] += a;
    m->st[1] += b;
    m->st[2] += c;
    m->st[3] += d;
}

static Val rt_hash(Val v) {
    const unsigned char *p = (const unsigned char *)rt_str_of(v);
    unsigned long long total = (unsigned long long)strlen((const char *)p);
    unsigned long long remain = total;
    RtMd5 m;
    unsigned char pad[128];
    size_t rest, padlen, off;
    unsigned long long bits;
    char out[33];
    static const char *hexd = "0123456789abcdef";
    int i, j;

    rt_md5_prepare();
    m.st[0] = 0x67452301u;
    m.st[1] = 0xefcdab89u;
    m.st[2] = 0x98badcfeu;
    m.st[3] = 0x10325476u;
    m.len = total;
    while (remain >= 64) {
        rt_md5_block(&m, p);
        p += 64;
        remain -= 64;
    }
    rest = (size_t)remain;
    memset(pad, 0, sizeof(pad));
    memcpy(pad, p, rest);
    pad[rest] = 0x80;
    padlen = (rest + 9 <= 64) ? 64 : 128;
    bits = total * 8ULL;
    for (j = 0; j < 8; j++) pad[padlen - 8 + j] = (unsigned char)((bits >> (8 * j)) & 0xFF);
    for (off = 0; off < padlen; off += 64) rt_md5_block(&m, pad + off);
    for (i = 0; i < 4; i++) {
        for (j = 0; j < 4; j++) {
            unsigned char byte = (unsigned char)((m.st[i] >> (8 * j)) & 0xFF);
            out[i * 8 + j * 2] = hexd[byte >> 4];
            out[i * 8 + j * 2 + 1] = hexd[byte & 15];
        }
    }
    out[32] = '\0';
    return v_str(out);
}
/* ---------- 5.18：几何 / 插值内建（纯数值，语义同 builtins.py） ---------- */
static Val rt_lerp(Val a, Val b, Val t) {
    double x = rt_num(a), y = rt_num(b), u = rt_num(t);
    return v_float(x + (y - x) * u);
}

static Val rt_remap(Val v, Val i0, Val i1, Val o0, Val o1) {
    double x = rt_num(v), a = rt_num(i0), b = rt_num(i1);
    double c = rt_num(o0), d = rt_num(o1);
    if (b == a) return v_float(c);
    return v_float((x - a) / (b - a) * (d - c) + c);
}

static Val rt_distance(Val x1, Val y1, Val x2, Val y2) {
    double dx = rt_num(x2) - rt_num(x1);
    double dy = rt_num(y2) - rt_num(y1);
    return v_float(sqrt(dx * dx + dy * dy));
}

static Val rt_angle(Val x1, Val y1, Val x2, Val y2) {
    double dx = rt_num(x2) - rt_num(x1);
    double dy = rt_num(y2) - rt_num(y1);
    return v_float(atan2(dy, dx) * 180.0 / 3.14159265358979323846);
}

/* ---------- 5.18：round(x, n) 两参数形式 ----------
   解释器用 Python 的 round()，它按二进制真值做十进制舍入（round(2.675, 2) = 2.67）。
   这里用 "%.*f" 打印再解析回去，同样是按真值的十进制舍入，结果与解释器一致。 */
static Val rt_round_nd(Val x, Val n) {
    /* Python 的 round(x, n) 是对 x 的**二进制真值**做十进制舍入、正好 .5 取偶数。
       所以不能用 x*10^n 再 floor（2.675*100 在 double 里会变成 267.5，
       于是错误地进位成 2.68；而 2.675 的真值是 2.67499…，Python 给 2.67）。
       这里把 x 展开成 20 位小数的定点串，在串上按位舍入。 */
    double v = rt_num(x);
    long long nd = rt_int(n);
    char buf[600], digs[600];
    long long i, j = 0, intlen = 0, p, carry;
    int seen_dot = 0, neg = (v < 0), up = 0, tie = 0;
    double av = neg ? -v : v;
    if (nd > 20) return (x.t == V_FLOAT) ? v_float(v) : v_int((long long)v);
    if (nd < -300) return (x.t == V_FLOAT) ? v_float(0.0) : v_int(0);
    snprintf(buf, sizeof(buf), "%.20f", av);
    for (i = 0; buf[i]; i++) {
        if (buf[i] == '.') { seen_dot = 1; continue; }
        digs[j++] = buf[i];
        if (!seen_dot) intlen++;
    }
    digs[j] = '\0';
    p = intlen + nd;             /* 从这一位开始丢弃 */
    if (p < 0) p = 0;
    if (p < j) {
        char c = digs[p];
        long long k;
        if (c > '5') up = 1;
        else if (c == '5') {
            for (k = p + 1; k < j; k++)
                if (digs[k] != '0') { up = 1; break; }
            if (!up) tie = 1;
        }
        if (tie) {
            /* 取偶数：看保留部分的最后一位 */
            if (p == 0) up = 0;
            else up = ((digs[p - 1] - '0') % 2) ? 1 : 0;
        }
        digs[p] = '\0';
        j = p;
        if (up) {
            carry = 1;
            for (k = j - 1; k >= 0 && carry; k--) {
                if (digs[k] == '9') { digs[k] = '0'; }
                else { digs[k] = (char)(digs[k] + 1); carry = 0; }
            }
            if (carry) {
                memmove(digs + 1, digs, (size_t)j + 1);
                digs[0] = '1';
                j++;
                intlen++;
            }
        }
    }
    /* 重组：整数部分（至少 1 位）+ 小数部分 */
    {
        char out[700];
        long long o = 0, frac;
        if (neg) out[o++] = '-';
        if (intlen <= 0) { out[o++] = '0'; }
        else {
            for (i = 0; i < intlen; i++) out[o++] = (i < j) ? digs[i] : '0';
        }
        frac = (j > intlen) ? (j - intlen) : 0;
        if (frac > 0) {
            out[o++] = '.';
            for (i = 0; i < frac; i++) out[o++] = digs[intlen + i];
        }
        out[o] = '\0';
        v = strtod(out, NULL);
    }
    return (x.t == V_FLOAT) ? v_float(v) : v_int((long long)v);
}

/* ==================================================================
   5.18：autogc / memstats
   解释器这两个函数报的是 Python memory 模块的计数器。C 后端有自己的一套
   （g_rt_allocs / 字节水位 / 各类存活数 / 标记清扫次数），这里用**同样的键**
   报**本运行时的真实数字**：键名对齐是为了脚本可移植，数值本来就是各报各的
   （live_scope 会明确写清统计口径）。
   ================================================================== */
static Val rt_autogc(Val limit) {
    if (limit.t == V_NULL)
        return v_int(g_rt_auto_thr);
    {
        long long n = (limit.t == V_INT) ? limit.i : (long long)rt_num(limit);
        if (n <= 0) {
            g_rt_auto = 0;
            g_rt_since_gc = 0;
            return v_int(0);
        }
        g_rt_auto = 1;
        g_rt_auto_thr = n;
        g_rt_since_gc = 0;
        return v_int(g_rt_auto_thr);
    }
}

static Val rt_memstats(void) {
    Val d = rt_dict_new();
    Val by = rt_dict_new();
    Val kinds = rt_dict_new();
    long long live = g_rt_arr_n + g_rt_str_n + g_rt_obj_n + g_rt_fn_n + g_rt_mod_n;
    rt_dict_set(by, v_str("array"), v_int(g_rt_arr_n));
    rt_dict_set(by, v_str("string"), v_int(g_rt_str_n));
    rt_dict_set(by, v_str("object"), v_int(g_rt_obj_n));
    rt_dict_set(by, v_str("closure"), v_int(g_rt_fn_n));
    rt_dict_set(by, v_str("module"), v_int(g_rt_mod_n));
    /* kinds 与 live_by_type 在解释器里是两个独立的字典（前者是累计种类计数），
       这里也各建一个，避免改一个连带改另一个 */
    rt_dict_set(kinds, v_str("array"), v_int(g_rt_arr_n));
    rt_dict_set(kinds, v_str("string"), v_int(g_rt_str_n));
    rt_dict_set(kinds, v_str("object"), v_int(g_rt_obj_n));
    rt_dict_set(kinds, v_str("closure"), v_int(g_rt_fn_n));
    rt_dict_set(kinds, v_str("module"), v_int(g_rt_mod_n));
    rt_dict_set(d, v_str("alloc"), v_int(g_rt_allocs));
    rt_dict_set(d, v_str("peak"), v_int(g_rt_live_peak));
    rt_dict_set(d, v_str("live"), v_int(live));
    rt_dict_set(d, v_str("live_by_type"), by);
    rt_dict_set(d, v_str("live_scope"),
                v_str("C 运行时堆对象（数组/字符串/对象/闭包/模块）"));
    rt_dict_set(d, v_str("collections"), v_int(g_rt_collections));
    rt_dict_set(d, v_str("freed"), v_int(g_rt_last_freed));
    rt_dict_set(d, v_str("freed_total"), v_int(g_rt_freed_total));
    rt_dict_set(d, v_str("threshold"), v_int(g_rt_auto_thr));
    rt_dict_set(d, v_str("auto"), v_bool(g_rt_auto ? 1 : 0));
    rt_dict_set(d, v_str("since_gc"), v_int(g_rt_since_gc));
    rt_dict_set(d, v_str("kinds"), kinds);
    return d;
}

/* ==================================================================
   5.18：import_path / reload
   静态产物里的模块在编译期就被并进来了：
     · import_path(p) 的字面量路径在**编译期**已经交给链接器当搜索路径，
       之后 import 的模块确实从那个目录里取；运行期这里只做登记并返回 true。
     · reload(name) 能忠实重放，是因为链接器把每个模块的顶层语句另存了一份，
       代码生成器把它编成 __modinit_N()，这里按名字找到再执行一次，
       写的仍是同一批全局槽——等价于"重新执行模块初始化"。
   ================================================================== */
#define RT_IMPORT_PATH_MAX 64
static char *g_rt_import_paths[RT_IMPORT_PATH_MAX];
static int g_rt_import_paths_n = 0;

static char *rt_cstr_dup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (!p) rt_abort("内存不足");
    memcpy(p, s, n);
    return p;
}

static const char **s_rt_mi_names = NULL;
static void (**s_rt_mi_fns)(void) = NULL;
static int s_rt_mi_n = 0;

static void rt_modinit_bind(const char **names, void (**fns)(void), int n) {
    s_rt_mi_names = names;
    s_rt_mi_fns = fns;
    s_rt_mi_n = n;
}

static Val rt_import_path(Val p) {
    const char *s = rt_str_of(p);
    if (g_rt_import_paths_n < RT_IMPORT_PATH_MAX && s && *s) {
        int i, dup = 0;
        for (i = 0; i < g_rt_import_paths_n; i++)
            if (strcmp(g_rt_import_paths[i], s) == 0) { dup = 1; break; }
        if (!dup) g_rt_import_paths[g_rt_import_paths_n++] = rt_cstr_dup(s);
    }
    return v_bool(1);
}

static Val rt_reload(Val name) {
    const char *s = rt_str_of(name);
    int i;
    for (i = 0; i < s_rt_mi_n; i++) {
        if (s_rt_mi_names[i] && s && strcmp(s_rt_mi_names[i], s) == 0) {
            if (s_rt_mi_fns[i]) s_rt_mi_fns[i]();
            return rt_module_new(name, rt_dict_new());
        }
    }
    {
        char _buf[256];
        snprintf(_buf, sizeof(_buf), "模块 %s 未加载", s && *s ? s : "null");
        rt_throw("ModuleNotFound", _buf);
    }
    return v_null();
}

/* ==================================================================
   5.18：控制台版的游戏/调试内建
   解释器里 frame()/fps() 只有 GUI 帧循环在推进，控制台运行永远是 0；
   watch()/snapshot() 只在挂了 snapshot_cb（impor run-dbg / 图形面板）时
   才做事，裸 console 里返回 true 什么都不做；breakpoint() 只在 debug_mode
   下暂停。独立 exe 没有 GUI 宿主也没有调试面板，所以这几项按“控制台口径”
   实现即是解释器在同样环境下的行为，不是降级占位。
   ================================================================== */
static Val rt_frame(void) { return v_int(0); }
static Val rt_fps(void) { return v_float(0.0); }

static Val rt_pause(void) {
    int c;
    fputs("按回车继续...", stdout);
    fflush(stdout);
    while ((c = getchar()) != EOF && c != '\n') { }
    return v_null();
}

static Val rt_watch(Val *v, int n) {
    (void)v; (void)n;
    return v_bool(1);
}

static Val rt_snapshot(void) { return v_bool(1); }

static Val rt_breakpoint(void) { return v_null(); }

/* ==================================================================
   5.18：内置对象 Vec2 / Color
   解释器里 vec2() 返回 Vec2 实例（属性 x/y、方法 length/dist/angle_to），
   rgb() 返回 Color 实例（r/g/b 已裁剪到 0..255，hex 是只读属性）。
   C 后端没有 Python 对象，这里用运行时自带的 ClassInfo / Method 机制
   注册两个内置类，字段存在 Obj->fs 里，方法走同一套 obj_call 分派。
   ================================================================== */

static int g_bi_ready = 0;
static int g_bi_vec2 = -1;
static int g_bi_color = -1;
static int g_bi_file = -1;

static void fi_vec2(Obj *o) {
    rt_objset(o, "x", v_int(0));
    rt_objset(o, "y", v_int(0));
}

static void fi_color(Obj *o) {
    rt_objset(o, "r", v_int(0));
    rt_objset(o, "g", v_int(0));
    rt_objset(o, "b", v_int(0));
}

/* ==================================================================
   6.1：取值序列 = 真惰性流（协程）
   6.0 是"即时收集"：函数体在调用时跑完，把每个 yield 的值收进数组。
   6.1 改成惰性：调用只造一个生成器对象，函数体等第一次 next() 才跑，
   yield 把值交出去并**挂起**，调用方 send() 的值成为 yield 表达式的值。

   挂起用协程实现（不是线程、不是状态机）：
   - Windows：Fiber（ConvertThreadToFiber / CreateFiber / SwitchToFiber），
     生成器体跑在 fiber 自己的栈上，yield 就是 SwitchToFiber 回宿主；
   - POSIX：ucontext 的 makecontext / swapcontext，同一套协议。
   好处是函数体里可以有任意控制流（while / try / with / defer / 递归），
   不用把它拆成状态机；异常还是同一套 setjmp 机制（fiber 与宿主共享 TLS，
   fiber 入口自己立一个基准帧，越界的 longjmp 由它接住再交给调用方）。
   ================================================================== */

#if defined(_WIN32)
typedef void *RtFib;
#define RT_FIB_NEW(fn, arg) CreateFiber(512u * 1024u, (LPFIBER_START_ROUTINE)(fn), (arg))
#define RT_FIB_SWITCH(f)    SwitchToFiber(f)
/* 宿主 fiber 存在 RtTls 里（每线程一个），不能用全局变量 */
#else
#include <ucontext.h>
typedef ucontext_t *RtFib;
#define RT_FIB_SWITCH(f)    swapcontext(&g_fib_self, (f))
static ucontext_t g_fib_self;
static Gen *g_fib_pending = NULL;
#endif

typedef struct Gen {
    Val (*start)(void *env, Val *args);      /* 函数体 */
    Val (*startm)(Obj *self, Val *args);    /* 方法体 */
    void *env;
    Obj *self;
    Val *args;
    int nargs;
    RtFib fib;
    RtFib host;
    int state;                              /* 0=未启动 1=运行中 2=已交出 3=结束 4=出错 */
    Val out;
    Val in;
    char *err_type;
    char *err_msg;
    jmp_buf *jmp;                           /* 6.1：这条协程自己的跳转栈 */
    int jmp_n;
    Arr *vals;                              /* 已经产出过的值（遍历两次/len/str 靠它） */
    long long cursor;                       /* next() 的游标 */
    long long count;                        /* 累计交出过的值个数 */
    char *name;
} Gen;

/* fiber 入口：跑函数体；正常结束/异常都切回宿主 */
static void rt_gen_fiber_entry(void *arg) {
    Gen *g = (Gen *)arg;
    RtTls *t = rt_tls();
    int base = t->jmp_n;
    g->state = 1;
    if (setjmp(t->jmp[t->jmp_n++]) == 0) {
        if (g->startm) g->startm(g->self, g->args);
        else g->start(g->env, g->args);
        t->jmp_n = base;
        g->state = 3;
    } else {
        t->jmp_n = base;
        g->state = 4;
        g->err_type = rt_cstr_dup(t->err_type);
        g->err_msg = rt_cstr_dup(t->err_msg);
    }
    RT_FIB_SWITCH(g->host);
}

#if !defined(_WIN32)
static void rt_gen_tramp(void) { rt_gen_fiber_entry(g_fib_pending); }
#endif

static Gen *rt_gen_of(Val v) {
    Val p;
    if (v.t != V_OBJ || !v.o || g_bi_gen < 0 || v.o->cls_id != g_bi_gen) return NULL;
    p = rt_objget(v.o, "_g");
    if (p.t != V_INT || p.i == 0) return NULL;
    return (Gen *)(intptr_t)p.i;
}

static Val rt_gen_new(void *start, void *startm, void *env, Obj *self,
                      Val *args, int nargs, const char *name) {
    Gen *g = (Gen *)calloc(1, sizeof(Gen));
    Obj *o;
    int k, i;
    if (!g) rt_abort("生成器创建失败：内存不足");
    g->start = (Val (*)(void *, Val *))start;
    g->startm = (Val (*)(Obj *, Val *))startm;
    g->env = env;
    g->self = self;
    g->nargs = nargs;
    g->name = rt_cstr_dup(name ? name : "<generator>");
    if (nargs > 0) {
        g->args = (Val *)calloc((size_t)nargs, sizeof(Val));
        if (!g->args) rt_abort("生成器参数复制失败");
        for (i = 0; i < nargs; i++) g->args[i] = rt_val_dup(args[i]);
    }
    rt_bi_classes();
    o = obj_new(g_bi_gen);
    rt_objset(o, "name", v_str(g->name));
    rt_objset(o, "_i", v_int(0));
    rt_objset(o, "_g", v_int(0));
    k = obj_find(o, "_g");
    if (k >= 0) { o->fs[k].v.t = V_INT; o->fs[k].v.i = (long long)(intptr_t)g; }
    return v_obj(o);
}

/* 生成器体里的 yield：交出值、挂起，resume 后返回 send 进来的值 */
static Val rt_gen_yield(Val v) {
    RtTls *t = rt_tls();
    Gen *g = t->cur_gen;
    if (!g)
        rt_throw("YieldError", "yield 只能写在函数体里；顶层 yield 没有接收者");
    g->out = v;
    g->count++;
    if (!g->vals) g->vals = arr_new(8);
    arr_push(g->vals, rt_val_dup(v));
    g->state = 2;
    RT_FIB_SWITCH(g->host);
    return g->in;
}

/* 推进一步：产出值返回 1（写进 *out），结束返回 0；生成器内部出错照常抛出 */
static int rt_gen_step(Gen *g, Val sent, Val *out) {
    RtTls *t = rt_tls();
    Gen *prev;
    if (!g) rt_throw("TypeError", "不是取值序列");
    if (g->state == 3) return 0;
    if (g->state == 4) {
        char *ty = g->err_type;
        char *ms = g->err_msg;
        g->err_type = NULL;
        g->err_msg = NULL;
        g->state = 3;
        rt_throw(ty ? ty : "Error", ms ? ms : "");
    }
    g->in = sent;
#if defined(_WIN32)
    if (!g->fib) {
        if (!t->host_fib) {
            t->host_fib = ConvertThreadToFiber(NULL);
            if (!t->host_fib) rt_abort("ConvertThreadToFiber 失败");
        }
        g->fib = RT_FIB_NEW(rt_gen_fiber_entry, g);
        if (!g->fib) rt_abort("CreateFiber 失败（生成器栈分配不出来）");
    }
    g->host = GetCurrentFiber();
#else
    if (!g->fib) {
        g->fib = (ucontext_t *)calloc(1, sizeof(ucontext_t));
        if (!g->fib) rt_abort("生成器协程创建失败");
        if (getcontext(g->fib) != 0) rt_abort("getcontext 失败");
        g->fib->uc_stack.ss_sp = malloc(256u * 1024u);
        g->fib->uc_stack.ss_size = 256u * 1024u;
        g->fib->uc_link = NULL;
        g_fib_pending = g;
        makecontext(g->fib, rt_gen_tramp, 0);
    }
    g->host = &g_fib_self;
#endif
    prev = t->cur_gen;
    t->cur_gen = g;
    {
        /* 换一整套跳转栈：生成器挂起时，宿主后续的 try 不能踩到它的帧 */
        jmp_buf *hjmp = t->jmp;
        int hn = t->jmp_n;
        if (!g->jmp) {
            g->jmp = (jmp_buf *)calloc(64, sizeof(jmp_buf));
            if (!g->jmp) rt_abort("生成器跳转栈分配失败");
        }
        t->jmp = g->jmp;
        t->jmp_n = g->jmp_n;
        RT_FIB_SWITCH(g->fib);
        g->jmp = t->jmp;
        g->jmp_n = t->jmp_n;
        t->jmp = hjmp;
        t->jmp_n = hn;
    }
    t->cur_gen = prev;
#if !defined(_WIN32)
    if (g->state == 3 && g->fib) { free(g->fib); g->fib = NULL; }
#endif
    if (g->state == 2) {
        if (out) *out = g->out;
        return 1;
    }
    if (g->state == 3) return 0;
    {
        char *ty = g->err_type;
        char *ms = g->err_msg;
        g->err_type = NULL;
        g->err_msg = NULL;
        g->state = 3;
        rt_throw(ty ? ty : "Error", ms ? ms : "");
    }
    return 0;
}

/* 拉取下一个；取完抛 StopIteration（next() 的语义）。先吃缓存再推进协程 */
static Val rt_gen_resume(Gen *g, Val sent) {
    Val v = v_null();
    long long n;
    if (!g) rt_throw("TypeError", "不是取值序列");
    n = g->vals ? g->vals->n : 0;
    if (g->cursor < n) {
        v = g->vals->items[g->cursor];
        g->cursor++;
        return rt_val_dup(v);
    }
    if (!rt_gen_step(g, sent, &v)) rt_throw("StopIteration", "");
    g->cursor = g->vals ? g->vals->n : 0;
    return v;
}

/* 把剩下的值全部取完，返回历史产出总数（len / str / for / list 用） */
static long long rt_gen_drain(Gen *g) {
    Val tmp;
    if (!g) return 0;
    while (rt_gen_step(g, v_null(), &tmp)) { /* 丢弃 */ }
    return g->vals ? g->vals->n : 0;
}

static long long rt_gen_count(Val v) {
    Gen *g = rt_gen_of(v);
    if (!g) return 0;
    return rt_gen_drain(g);
}

static int rt_gen_vals_len(Val v, long long *out) {
    Gen *g;
    if (v.t != V_OBJ || !v.o || g_bi_gen < 0 || v.o->cls_id != g_bi_gen) return 0;
    g = rt_gen_of(v);
    *out = g ? rt_gen_drain(g) : 0;
    return 1;
}

/* 把生成器剩下的值全部取出来装数组（for 遍历 / list / any / zip 都走这里） */
static Val rt_gen_rest_array(Gen *g) {
    Val out = v_arr();
    long long k;
    out.a = arr_new(8);
    if (!g) return out;
    rt_gen_drain(g);
    if (!g->vals) return out;
    for (k = 0; k < g->vals->n; k++)
        arr_push(out.a, rt_val_dup(g->vals->items[k]));
    return out;
}

/* for x in X：字典给键、取值序列给剩下的数组、其余原样（行为与旧实现一致） */
static Val rt_iter_list(Val v) {
    if (v.t == V_DICT) return rt_dict_keys(v);
    if (v.t == V_OBJ && v.o && g_bi_gen >= 0 && v.o->cls_id == g_bi_gen)
        return rt_gen_rest_array(rt_gen_of(v));
    return v;
}

/* 取值序列.next()：拉取一个值，取完抛 StopIteration */
static Val m_gen_next(Obj *o, Val *a) {
    (void)a;
    return rt_gen_resume(rt_gen_of(v_obj(o)), v_null());
}

/* 取值序列.send(v)：把 v 交回 yield 表达式，再拉取下一个值 */
static Val m_gen_send(Obj *o, Val *a) {
    Val sent = (a && a[0].t != V_NULL) ? a[0] : v_null();
    return rt_gen_resume(rt_gen_of(v_obj(o)), sent);
}

static void fi_gen(Obj *o) { (void)o; }

static const Method mt_gen[] = {
    {"next", m_gen_next},
    {"send", m_gen_send},
    {NULL, NULL}
};

static ClassInfo ci_gen = {"取值序列", "ImporGenerator", NULL, mt_gen, fi_gen};

/* catch 住的异常对象：自己的类，不带方法，靠 _err 标记决定 str() 的输出 */
static ClassInfo ci_err = {"Error", "Error", NULL, NULL, NULL};

/* list(x)：数字 = n 个 0；数组/取值序列 = 复制一份；字典 = 键；字符串 = 逐字符 */
static Val rt_list(Val v) {
    long long gv, k, n;
    Val vals;
    if (v.t == V_INT || v.t == V_FLOAT) return rt_arrfill(v, v_int(0));
    if (v.t == V_ARR) return rt_val_dup(v);
    if (v.t == V_DICT) return rt_dict_keys(v);
    if (v.t == V_STR) {
        Val r = v_arr();
        n = rt_u8len(v.s);
        r.a = arr_new(n);
        for (k = 0; k < n; k++) {
            size_t w = 0;
            const char *p = rt_u8_at(v.s, k, &w);
            if (p) arr_push(r.a, rt_vstr_range(p, w));
        }
        return r;
    }
    if (rt_gen_vals_len(v, &gv)) {
        return rt_gen_rest_array(rt_gen_of(v));
    }
    rt_throw("TypeError", "list 需要数字、数组、字典、字符串或取值序列");
    return v_arr();
}

/* ==================================================================
   6.0：with 收尾栈
   解释器 visit_With：有 __enter__ 就 entered = __enter__()、收尾用 __exit__，
   否则退一步找 close；名字绑到 entered 上；块体怎么退出（正常/return/异常/
   break/continue）都必须收尾。这里把"收尾函数"压进一个运行时栈：
   - 正常走完 / 异常穿过：生成代码里的 try/finally 负责弹栈调用；
   - 提前 return / break / continue：C 的跳转会绕过 finally，所以生成侧按
     层数调用 rt_with_unwind(n) 手动弹。
   ================================================================== */

/* WithEnt 与收尾栈都在 RtTls 里（每线程一份） */

/* 沿继承链查方法表里有没有这个名字（with 要判断 __enter__ / __exit__ / close） */
static int obj_has_method(Obj *o, const char *name) {
    int cid;
    if (!o || !name) return 0;
    cid = o->cls_id;
    while (cid >= 0) {
        const Method *ms = cls_methods(cid);
        const Method *m;
        for (m = ms; m && m->name; m++)
            if (strcmp(m->name, name) == 0) return 1;
        cid = g_cls_tab[cid]->base ? cls_id_of(g_cls_tab[cid]->base) : -1;
    }
    return 0;
}

static void rt_with_push(Obj *o, const char *meth) {
    RtTls *t = rt_tls();
    if (t->with_n >= t->with_cap) {
        int nc = t->with_cap ? t->with_cap * 2 : 8;
        WithEnt *p = (WithEnt *)realloc(t->with_stk, sizeof(WithEnt) * (size_t)nc);
        if (!p) rt_abort("内存不足");
        t->with_stk = p;
        t->with_cap = nc;
    }
    t->with_stk[t->with_n].o = o;
    t->with_stk[t->with_n].meth = meth;
    t->with_n++;
}

static Val rt_with_open(Val obj) {
    if (obj.t == V_OBJ && obj.o) {
        Val entered;
        if (obj_has_method(obj.o, "__enter__")) {
            entered = obj_call(obj.o, "__enter__", NULL, 0);
            /* __enter__ 先跑再压栈：它抛异常时不该留下待收尾的层 */
            rt_with_push(obj.o, obj_has_method(obj.o, "__exit__") ? "__exit__" : NULL);
            return entered;
        }
        if (obj_has_method(obj.o, "close")) {
            rt_with_push(obj.o, "close");
            return obj;
        }
    }
    rt_with_push(NULL, NULL);
    return obj;
}

static int rt_with_end_ex(int has_exc) {
    RtTls *t = rt_tls();
    Obj *o;
    const char *meth;
    Val r;
    if (t->with_n <= 0) return 0;
    t->with_n--;
    o = t->with_stk[t->with_n].o;
    meth = t->with_stk[t->with_n].meth;
    if (!meth || !o) return 0;
    if (strcmp(meth, "__exit__") == 0) {
        /* 6.2：按上下文管理器协议把 (类型, 消息, 附加信息) 交给 __exit__，
           它返回真值就表示"这个异常我吞了"。零参 __exit__ 在 C 侧多传参数无害 */
        Val args[4];
        args[0] = has_exc ? v_str(g_err_type) : v_null();
        args[1] = has_exc ? v_str(g_err_msg) : v_null();
        args[2] = v_null();
        args[3] = v_null();
        r = obj_call(o, meth, args, 3);
        if (has_exc && rt_truth(r)) return 1;
        return 0;
    }
    /* close 协议：不带参数，也不吞异常 */
    obj_call(o, meth, NULL, 0);
    return 0;
}

static void rt_with_end(void) { rt_with_end_ex(0); }

static void rt_with_unwind(int k) {
    while (k-- > 0) rt_with_end();
}

/* ==================================================================
   5.18：文件对象 File（open 的返回值）
   解释器里 open() 直接给 Python 文件对象，脚本用法是 f.read() / f.readline()
   / f.write(x) / f.close() / for line in f 之外的那几种。C 后端用一个内置类
   承载：FILE* 以 int64 存在 _fp 字段（Val 只有整数槽，按 intptr_t 往返），
   path / mode 留作 f.name / 调试用。文本模式的换行翻译交给 C 库，
   与 Python 在 Windows 上的 universial newline 行为一致。
   ================================================================== */

static void fi_file(Obj *o) {
    rt_objset(o, "_fp", v_int(0));
    rt_objset(o, "path", v_str(""));
    rt_objset(o, "mode", v_str("r"));
}

static FILE *rt_file_of(Obj *o) {
    Val p = rt_objget(o, "_fp");
    if (p.t != V_INT || p.i == 0)
        rt_throw("IOError", "文件已关闭");
    return (FILE *)(intptr_t)p.i;
}

/* 读剩余全部内容（文本模式下换行已被 C 库翻译成 \n） */
static Val rt_file_slurp(FILE *fp) {
    size_t cap = 4096, n = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) rt_abort("读取文件: 内存不足");
    for (;;) {
        if (n + 4096 + 1 > cap) {
            cap *= 2;
            buf = (char *)realloc(buf, cap);
            if (!buf) rt_abort("读取文件: 内存不足");
        }
        size_t got = fread(buf + n, 1, 4096, fp);
        n += got;
        if (got == 0) break;
    }
    buf[n] = '\0';
    {
        Val r = rt_str_ndup(buf, n);
        free(buf);
        return r;
    }
}

static Val m_file_read(Obj *o, Val *a) {
    FILE *fp = rt_file_of(o);
    if (a && a[0].t != V_NULL) {
        long long want = rt_int(a[0]);
        size_t got;
        char *buf;
        Val r;
        if (want <= 0) return v_str("");
        buf = (char *)malloc((size_t)want + 1);
        if (!buf) rt_abort("read: 内存不足");
        got = fread(buf, 1, (size_t)want, fp);
        buf[got] = '\0';
        r = rt_str_ndup(buf, got);
        free(buf);
        return r;
    }
    return rt_file_slurp(fp);
}

static Val m_file_readline(Obj *o, Val *a) {
    FILE *fp = rt_file_of(o);
    size_t cap = 256, n = 0;
    char *buf = (char *)malloc(cap);
    Val r;
    (void)a;
    if (!buf) rt_abort("readline: 内存不足");
    for (;;) {
        int c = fgetc(fp);
        if (c == EOF) break;
        if (n + 2 > cap) {
            cap *= 2;
            buf = (char *)realloc(buf, cap);
            if (!buf) rt_abort("readline: 内存不足");
        }
        buf[n++] = (char)c;
        if (c == '\n') break;
    }
    buf[n] = '\0';
    r = rt_str_ndup(buf, n);
    free(buf);
    return r;
}

static Val m_file_readlines(Obj *o, Val *a) {
    Val out = v_arr();
    out.a = arr_new(8);
    for (;;) {
        Val line = m_file_readline(o, a);
        if (!line.s || line.s[0] == '\0') {
            if (line.s) { rt_str_unreg(line.s); free(line.s); }
            break;
        }
        arr_push(out.a, line);
    }
    return out;
}

static Val m_file_write(Obj *o, Val *a) {
    FILE *fp = rt_file_of(o);
    Val s;
    size_t n;
    if (!a) rt_throw("TypeError", "write 需要一个参数");
    s = (a[0].t == V_STR) ? a[0] : rt_tostr(a[0]);
    n = strlen(s.s);
    if (n && fwrite(s.s, 1, n, fp) != n)
        rt_throw("IOError", "写入文件失败");
    return v_int((long long)n);
}

static Val m_file_close(Obj *o, Val *a) {
    Val p = rt_objget(o, "_fp");
    (void)a;
    if (p.t == V_INT && p.i != 0) {
        fclose((FILE *)(intptr_t)p.i);
        rt_objset(o, "_fp", v_int(0));
    }
    return v_null();
}

static Val m_file_flush(Obj *o, Val *a) {
    FILE *fp = rt_file_of(o);
    (void)a;
    fflush(fp);
    return v_null();
}

static Val m_file_eof(Obj *o, Val *a) {
    FILE *fp = rt_file_of(o);
    (void)a;
    return v_bool(feof(fp) ? 1 : 0);
}

static const Method mt_file[] = {
    {"read", m_file_read},
    {"readline", m_file_readline},
    {"readlines", m_file_readlines},
    {"write", m_file_write},
    {"close", m_file_close},
    {"flush", m_file_flush},
    {"eof", m_file_eof},
    {NULL, NULL}
};

static ClassInfo ci_file = {"File", "File", NULL, mt_file, fi_file};

/* open(path[, mode])：失败抛 IOError，与解释器同类 */
static Val rt_file_open(Val path, Val mode) {
    const char *p = rt_str_of(path);
    const char *m = (mode.t == V_STR) ? mode.s : "r";
    FILE *fp = rt_fopen_utf8(p, m);
    Obj *o;
    if (!fp) {
        char msg[600];
        snprintf(msg, sizeof(msg), "[Errno %d] %s: '%s'", errno, strerror(errno), p);
        rt_throw("IOError", msg);
    }
    rt_bi_classes();
    o = obj_new(g_bi_file);
    rt_objset(o, "_fp", v_int((long long)(intptr_t)fp));
    rt_objset(o, "path", v_str(p));
    rt_objset(o, "mode", v_str(m));
    return v_obj(o);
}

/* readln(fn)：读文件的**第一行**（解释器每次重新打开，语义就是这样） */
static Val rt_file_readln(Val path) {
    Val f = rt_file_open(path, v_str("r"));
    Val line = m_file_readline(f.o, NULL);
    m_file_close(f.o, NULL);
    return line;
}

/* writeln(fn, txt)：追加一行（str(txt) + "\n"），返回 true */
static Val rt_file_writeln(Val path, Val txt) {
    Val f = rt_file_open(path, v_str("a"));
    Val s = (txt.t == V_STR) ? txt : rt_tostr(txt);
    FILE *fp = rt_file_of(f.o);
    fputs(s.s, fp);
    fputc('\n', fp);
    m_file_close(f.o, NULL);
    return v_bool(1);
}

/* filecat(f1, f2)：两个文件内容拼接（都按文本读） */
static Val rt_filecat(Val p1, Val p2) {
    Val f1 = rt_file_open(p1, v_str("r"));
    Val t1 = rt_file_slurp(rt_file_of(f1.o));
    Val f2, t2;
    m_file_close(f1.o, NULL);
    f2 = rt_file_open(p2, v_str("r"));
    t2 = rt_file_slurp(rt_file_of(f2.o));
    m_file_close(f2.o, NULL);
    {
        size_t n1 = t1.s ? strlen(t1.s) : 0;
        size_t n2 = t2.s ? strlen(t2.s) : 0;
        char *buf = (char *)malloc(n1 + n2 + 1);
        Val r;
        if (!buf) rt_abort("filecat: 内存不足");
        if (n1) memcpy(buf, t1.s, n1);
        if (n2) memcpy(buf + n1, t2.s, n2);
        buf[n1 + n2] = '\0';
        r = rt_str_ndup(buf, n1 + n2);
        free(buf);
        if (t1.s) { rt_str_unreg(t1.s); free(t1.s); }
        if (t2.s) { rt_str_unreg(t2.s); free(t2.s); }
        return r;
    }
}

static Val m_vec_len(Obj *o, Val *a) {
    double x, y;
    (void)a;
    x = rt_num(rt_objget(o, "x"));
    y = rt_num(rt_objget(o, "y"));
    return v_float(sqrt(x * x + y * y));
}

static Val m_vec_dist(Obj *o, Val *a) {
    double dx, dy;
    if (a[0].t != V_OBJ) rt_throw("TypeError", "dist 需要一个向量参数");
    dx = rt_num(rt_objget(o, "x")) - rt_num(rt_objget(a[0].o, "x"));
    dy = rt_num(rt_objget(o, "y")) - rt_num(rt_objget(a[0].o, "y"));
    return v_float(sqrt(dx * dx + dy * dy));
}

static Val m_vec_angle_to(Obj *o, Val *a) {
    double dx, dy;
    if (a[0].t != V_OBJ) rt_throw("TypeError", "angle_to 需要一个向量参数");
    dx = rt_num(rt_objget(a[0].o, "x")) - rt_num(rt_objget(o, "x"));
    dy = rt_num(rt_objget(a[0].o, "y")) - rt_num(rt_objget(o, "y"));
    return v_float(atan2(dy, dx) * 180.0 / 3.14159265358979323846);
}

static const Method mt_vec2[] = {
    {"length", m_vec_len},
    {"dist", m_vec_dist},
    {"angle_to", m_vec_angle_to},
    {NULL, NULL}
};

static ClassInfo ci_vec2 = {"Vec2", "Vec2", NULL, mt_vec2, fi_vec2};
static ClassInfo ci_color = {"Color", "Color", NULL, NULL, fi_color};

static void rt_bi_classes(void) {
    if (g_bi_ready) return;
    g_bi_ready = 1;
    g_bi_vec2 = reg_class(&ci_vec2);
    g_bi_color = reg_class(&ci_color);
    g_bi_file = reg_class(&ci_file);
    g_bi_gen = reg_class(&ci_gen);
    g_bi_err = reg_class(&ci_err);
}

static Val rt_vec2(Val x, Val y) {
    Obj *o;
    rt_bi_classes();
    o = obj_new(g_bi_vec2);
    rt_objset(o, "x", x);
    rt_objset(o, "y", y);
    return v_obj(o);
}

static long long rt_clamp255(Val v) {
    long long n = rt_int(v);
    if (n < 0) n = 0;
    if (n > 255) n = 255;
    return n;
}

static Val rt_rgb(Val r, Val g, Val b) {
    Obj *o;
    rt_bi_classes();
    o = obj_new(g_bi_color);
    rt_objset(o, "r", v_int(rt_clamp255(r)));
    rt_objset(o, "g", v_int(rt_clamp255(g)));
    rt_objset(o, "b", v_int(rt_clamp255(b)));
    return v_obj(o);
}

/* Color.hex 是只读属性：每次读取按当前 r/g/b 现算 */
static int rt_obj_virtual(Obj *o, const char *name, Val *out) {
    long long r, g, b;
    char buf[16];
    if (!o || !name) return 0;
    if (g_bi_color >= 0 && o->cls_id == g_bi_color && strcmp(name, "hex") == 0) {
        r = rt_int(rt_objget(o, "r"));
        g = rt_int(rt_objget(o, "g"));
        b = rt_int(rt_objget(o, "b"));
        snprintf(buf, sizeof(buf), "#%02X%02X%02X",
                 (unsigned)r, (unsigned)g, (unsigned)b);
        *out = v_str(buf);
        return 1;
    }
    return 0;
}

/* 字符串化：(x, y) / #RRGGBB */
static int rt_obj_disp(Obj *o, char *buf, size_t n) {
    if (!o) return 0;
    if (g_bi_vec2 >= 0 && o->cls_id == g_bi_vec2) {
        Val sx = rt_tostr(rt_objget(o, "x"));
        Val sy = rt_tostr(rt_objget(o, "y"));
        snprintf(buf, n, "(%s, %s)", sx.s ? sx.s : "0", sy.s ? sy.s : "0");
        rt_val_free(sx);
        rt_val_free(sy);
        return 1;
    }
    if (g_bi_color >= 0 && o->cls_id == g_bi_color) {
        long long r = rt_int(rt_objget(o, "r"));
        long long g = rt_int(rt_objget(o, "g"));
        long long b = rt_int(rt_objget(o, "b"));
        snprintf(buf, n, "#%02X%02X%02X", (unsigned)r, (unsigned)g, (unsigned)b);
        return 1;
    }
    if (g_bi_gen >= 0 && o->cls_id == g_bi_gen) {
        /* 6.0：与解释器 ImporGenerator.__str__ 逐字符一致 */
        long long gv = 0;
        Val nm = rt_objget(o, "name");
        rt_gen_vals_len(v_obj(o), &gv);
        snprintf(buf, n, "<取值序列 %s：%lld 项>",
                 (nm.t == V_STR && nm.s) ? nm.s : "<generator>", gv);
        return 1;
    }
    if (rt_truth(rt_objget(o, "_err"))) {
        Val nm = rt_tostr(rt_objget(o, "name"));
        Val ms = rt_tostr(rt_objget(o, "msg"));
        snprintf(buf, n, "%s: %s", nm.s ? nm.s : "", ms.s ? ms.s : "");
        rt_val_free(nm);
        rt_val_free(ms);
        return 1;
    }
    return 0;
}

/* 值相等：Vec2 比 x/y，Color 比 r/g/b，其余对象仍按引用 */
static int rt_obj_eqv(Val a, Val b) {
    if (a.t != V_OBJ || b.t != V_OBJ || !a.o || !b.o) return a.o == b.o;
    if (a.o->cls_id != b.o->cls_id) return 0;
    if (g_bi_vec2 >= 0 && a.o->cls_id == g_bi_vec2) {
        return rt_val_eq(rt_objget(a.o, "x"), rt_objget(b.o, "x")) &&
               rt_val_eq(rt_objget(a.o, "y"), rt_objget(b.o, "y"));
    }
    if (g_bi_color >= 0 && a.o->cls_id == g_bi_color) {
        return rt_val_eq(rt_objget(a.o, "r"), rt_objget(b.o, "r")) &&
               rt_val_eq(rt_objget(a.o, "g"), rt_objget(b.o, "g")) &&
               rt_val_eq(rt_objget(a.o, "b"), rt_objget(b.o, "b"));
    }
    return a.o == b.o;
}

/* 向量运算：+ - 只接受向量，* 接受数字（对应 __mul__ / __rmul__） */
static int rt_obj_binop(Val a, Val b, const char *op, Val *out) {
    int isa = (a.t == V_OBJ && a.o && g_bi_vec2 >= 0 && a.o->cls_id == g_bi_vec2);
    int isb = (b.t == V_OBJ && b.o && g_bi_vec2 >= 0 && b.o->cls_id == g_bi_vec2);
    if (!isa && !isb) return 0;
    if (strcmp(op, "*") == 0) {
        if (isa && (b.t == V_INT || b.t == V_FLOAT || b.t == V_BOOL)) {
            *out = rt_vec2(rt_mul(rt_objget(a.o, "x"), b),
                           rt_mul(rt_objget(a.o, "y"), b));
            return 1;
        }
        if (isb && (a.t == V_INT || a.t == V_FLOAT || a.t == V_BOOL)) {
            *out = rt_vec2(rt_mul(rt_objget(b.o, "x"), a),
                           rt_mul(rt_objget(b.o, "y"), a));
            return 1;
        }
        return 0;
    }
    if (isa && isb) {
        if (strcmp(op, "+") == 0) {
            *out = rt_vec2(rt_add(rt_objget(a.o, "x"), rt_objget(b.o, "x")),
                           rt_add(rt_objget(a.o, "y"), rt_objget(b.o, "y")));
            return 1;
        }
        if (strcmp(op, "-") == 0) {
            *out = rt_vec2(rt_sub(rt_objget(a.o, "x"), rt_objget(b.o, "x")),
                           rt_sub(rt_objget(a.o, "y"), rt_objget(b.o, "y")));
            return 1;
        }
    }
    return 0;
}

/* ==== std 模块的裸名字别名（v5.17.6）· 放在分派表标记之外 ====
   为什么必须在标记之外：下面 rt_builtin_call() 整段由
   bootstrap/gen_builtin_dispatch.py 从 ctrans.BUILTINS 重新生成，写进那个区
   域的 if 会被下一次生成整段抹掉。这里做成一个"先问一遍"的钩子，
   生成器在函数开头留了一行调用，重新生成也不会丢。

   为什么需要这些名字：imporc 编译 std.x.y(...) 时不内联模块源码，而是把前缀
   削掉、按裸名字发 rt_builtin_call("y", …)。表里没有 y 就运行期 rt_abort。 */
static Val rt_ex_arg(Val *a, int n, int i) { return i < n ? a[i] : v_null(); }

static Val rt_ex_index_of(Val a, Val x) {
    if (a.t == V_STR) return rt_strfind(a, x, v_int(0));
    if (a.t == V_ARR && a.a) {
        long long i;
        for (i = 0; i < a.a->n; i++)
            if (rt_val_eq(a.a->items[i], x)) return v_int(i);
    }
    return v_int(-1);
}

static Val rt_ex_bsearch(Val a, Val x) {
    long long lo = 0, hi;
    if (a.t != V_ARR || !a.a) return v_int(-1);
    hi = a.a->n - 1;
    while (lo <= hi) {
        long long mid = lo + (hi - lo) / 2;
        int c = rt_cmp_sort(a.a->items[mid], x);
        if (c == 0) return v_int(mid);
        if (c < 0) lo = mid + 1; else hi = mid - 1;
    }
    return v_int(-1);
}

static Val rt_ex_minmax_index(Val a, int want_max) {
    long long i, k = 0;
    if (a.t != V_ARR || !a.a || a.a->n <= 0) return v_int(-1);
    for (i = 1; i < a.a->n; i++) {
        int c = rt_cmp_sort(a.a->items[i], a.a->items[k]);
        if (want_max ? (c > 0) : (c < 0)) k = i;
    }
    return v_int(k);
}

/* pad_right(s, w, ch)：不足 w 个字符就在右边补 ch，对齐 std.text.pad_right */
static Val rt_ex_pad_right(Val s, Val width, Val ch) {
    const char *str = rt_str_of(s);
    const char *pad = rt_str_of(ch);
    long long w = rt_int(width);
    long long chars = rt_u8len(str);
    long long need, i;
    size_t slen, plen;
    char *buf;
    Val r;
    if (!pad[0]) pad = " ";
    if (chars >= w) return v_str(str);
    need = w - chars;
    slen = strlen(str);
    plen = strlen(pad);
    buf = (char *)malloc(slen + plen * (size_t)need + 1);
    if (!buf) rt_abort("内存不足");
    memcpy(buf, str, slen);
    for (i = 0; i < need; i++) memcpy(buf + slen + plen * (size_t)i, pad, plen);
    buf[slen + plen * (size_t)need] = 0;
    r = v_str(buf);
    free(buf);
    return r;
}

/* count_sub：空子串返回 0（rt_strcount 对空子串返回 len+1，语义不同） */
static Val rt_ex_count_sub(Val s, Val sub) {
    const char *t = rt_str_of(s);
    const char *u = rt_str_of(sub);
    size_t ul = strlen(u);
    const char *p = t;
    long long k = 0;
    if (ul == 0) return v_int(0);
    for (;;) {
        p = strstr(p, u);
        if (!p) break;
        k++;
        p += ul;
    }
    return v_int(k);
}

static Val rt_ex_find(Val lst, Val fn) {
    long long i;
    if (lst.t != V_ARR || !lst.a) return v_int(0);
    for (i = 0; i < lst.a->n; i++) {
        Val arg[1];
        arg[0] = lst.a->items[i];
        if (rt_truth(rt_call(fn, arg, 1))) return rt_val_dup(lst.a->items[i]);
    }
    return v_int(0);   /* std.collections.find 找不到时返回 0 */
}

static Val rt_ex_find_index(Val lst, Val fn) {
    long long i;
    if (lst.t != V_ARR || !lst.a) return v_int(-1);
    for (i = 0; i < lst.a->n; i++) {
        Val arg[1];
        arg[0] = lst.a->items[i];
        if (rt_truth(rt_call(fn, arg, 1))) return v_int(i);
    }
    return v_int(-1);
}

static Val rt_ex_take(Val a, Val n) {
    long long k, lim;
    Val r = v_arr();
    if (a.t != V_ARR || !a.a) return r;
    r.a = arr_new(8);
    lim = rt_int(n);
    for (k = 0; k < a.a->n && k < lim; k++) arr_push(r.a, rt_val_dup(a.a->items[k]));
    return r;
}

static Val rt_ex_drop(Val a, Val n) {
    long long k = rt_int(n);
    Val r = v_arr();
    if (a.t != V_ARR || !a.a) return r;
    r.a = arr_new(8);
    if (k < 0) k = 0;
    for (; k < a.a->n; k++) arr_push(r.a, rt_val_dup(a.a->items[k]));
    return r;
}

/* 返回 1 表示已经处理（含故意抛错的情况），0 表示不认识、交回分派表继续找 */
/* ==== v5.17.7：底层层内建（编进每个 Impor 程序的运行时，不走 ffi_call）====
   为什么单独一组：ffi_call 要写 DLL 名字、要 .impor/ffi_allow.json、动态模式最多 6 个
   参数；而 VirtualAlloc / CreateFileA / CreateThread 是"操作系统的地基"，C 里也是直接
   链进来用的。所以这里按内建实现，写了 Impor 代码就能调，不需要任何清单和配置。

   mem_alloc / mem_exec / mem_free   可读写页 / 可执行页 / 归还
   mem_get8|16|32|64  mem_set8|16|32|64   裸指针读写（mem_get8 早在 5.17 就有，这里补齐）
   mem_bytes / mem_set_bytes         整段字节读成数组 / 从数组写回
   machine_run(字节数组, 参数)        当机器码执行，参数进 rcx，返回 eax
   phys_read(盘号, lba, 扇区数)       读 \\.\PhysicalDriveN 原始扇区（需管理员）
   is_admin()                        能不能打开物理磁盘（等价于有没有管理员权限） */

static long long rt_low_alloc(long long size, int exec) {
    if (size <= 0) size = 4096;
#ifdef _WIN32
    {
        void *p = VirtualAlloc(NULL, (size_t)size, MEM_COMMIT | MEM_RESERVE,
                               exec ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE);
        return (long long)(intptr_t)p;
    }
#else
    {
        void *p = mmap(NULL, (size_t)size,
                       PROT_READ | PROT_WRITE | (exec ? PROT_EXEC : 0),
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) return 0;
        return (long long)(intptr_t)p;
    }
#endif
}

static void rt_low_free(Val addr) {
    if (addr.t != V_INT || addr.i == 0) return;
#ifdef _WIN32
    VirtualFree((void *)(intptr_t)addr.i, 0, MEM_RELEASE);
#else
    munmap((void *)(intptr_t)addr.i, 4096);
#endif
}

static intptr_t rt_low_ptr(Val addr, const char *msg) {
    if (addr.t != V_INT || addr.i == 0) rt_throw("FFIError", msg);
    return (intptr_t)addr.i;
}

static Val rt_low_get(Val addr, int w) {
    intptr_t p = rt_low_ptr(addr, "底层内存读: 地址必须是非零整数");
    if (w == 16) return v_int((long long)(*(volatile unsigned short *)p));
    if (w == 32) return v_int((long long)(*(volatile unsigned int *)p));
    return v_int(*(volatile long long *)p);
}

static Val rt_low_set(Val addr, Val v, int w) {
    intptr_t p = rt_low_ptr(addr, "底层内存写: 地址必须是非零整数");
    unsigned long long n = (unsigned long long)rt_asm_i64(v);
    if (w == 8) *(volatile unsigned char *)p = (unsigned char)(n & 0xFFULL);
    else if (w == 16) *(volatile unsigned short *)p = (unsigned short)(n & 0xFFFFULL);
    else if (w == 32) *(volatile unsigned int *)p = (unsigned int)(n & 0xFFFFFFFFULL);
    else *(volatile long long *)p = (long long)n;
    return v_int((long long)n);
}

static Val rt_low_bytes(Val addr, Val cnt) {
    intptr_t p = rt_low_ptr(addr, "底层内存读: 地址必须是非零整数");
    long long i, n = rt_asm_i64(cnt);
    Val out = v_arr();
    if (n < 0) n = 0;
    out.a = arr_new(n);
    for (i = 0; i < n; i++)
        arr_push(out.a, v_int((long long)((unsigned char *)p)[i]));
    return out;
}

static Val rt_low_set_bytes(Val addr, Val arr) {
    intptr_t p = rt_low_ptr(addr, "底层内存写: 地址必须是非零整数");
    long long i;
    if (arr.t != V_ARR || !arr.a) return v_int(0);
    for (i = 0; i < arr.a->n; i++)
        ((unsigned char *)p)[i] = (unsigned char)(rt_asm_i64(arr.a->items[i]) & 0xFFLL);
    return v_int(arr.a->n);
}

static Val rt_low_machine_run(Val code, Val arg) {
    if (code.t != V_ARR || !code.a) rt_throw("FFIError", "machine_run 需要字节数组");
    {
        long long n = code.a->n, i;
        if (n <= 0) return v_int(0);
#ifdef _WIN32
        {
            unsigned char *mem = (unsigned char *)VirtualAlloc(NULL, (size_t)n,
                MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
            DWORD tid = 0, ec = 0;
            HANDLE th;
            if (!mem) rt_throw("FFIError", "machine_run: 申请可执行内存失败");
            for (i = 0; i < n; i++)
                mem[i] = (unsigned char)(rt_asm_i64(code.a->items[i]) & 0xFFLL);
            FlushInstructionCache(GetCurrentProcess(), mem, (size_t)n);
            th = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)(void *)mem,
                              (LPVOID)(intptr_t)rt_asm_i64(arg), 0, &tid);
            if (!th) { VirtualFree(mem, 0, MEM_RELEASE); rt_throw("FFIError", "machine_run: CreateThread 失败"); }
            WaitForSingleObject(th, INFINITE);
            GetExitCodeThread(th, &ec);
            CloseHandle(th);
            VirtualFree(mem, 0, MEM_RELEASE);
            return v_int((long long)(int)ec);
        }
#else
        return v_int(0);
#endif
    }
}

static Val rt_low_phys_read(Val drv, Val lba, Val cnt) {
#ifdef _WIN32
    char path[64];
    HANDLE h;
    LARGE_INTEGER off;
    DWORD want, got = 0;
    unsigned char *buf;
    Val out = v_arr();
    long long i;
    snprintf(path, sizeof(path), "\\\\.\\PhysicalDrive%lld", rt_asm_i64(drv));
    h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                    NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE) return v_null();
    want = (DWORD)(rt_asm_i64(cnt) * 512);
    if (want == 0) { CloseHandle(h); out.a = arr_new(0); return out; }
    off.QuadPart = (LONGLONG)(rt_asm_i64(lba) * 512);
    if (!SetFilePointerEx(h, off, NULL, FILE_BEGIN)) { CloseHandle(h); return v_null(); }
    buf = (unsigned char *)malloc((size_t)want);
    if (!buf) { CloseHandle(h); return v_null(); }
    if (!ReadFile(h, buf, want, &got, NULL)) { free(buf); CloseHandle(h); return v_null(); }
    CloseHandle(h);
    out.a = arr_new((long long)got);
    for (i = 0; i < (long long)got; i++) arr_push(out.a, v_int((long long)buf[i]));
    free(buf);
    return out;
#else
    return v_null();
#endif
}

static Val rt_low_is_admin(void) {
#ifdef _WIN32
    {
        HANDLE h = CreateFileA("\\\\.\\PhysicalDrive0", GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) return v_int(0);
        CloseHandle(h);
        return v_int(1);
    }
#else
    return v_int(0);
#endif
}

/* v5.17.7：从 ntdll 的桩里抠出系统调用号（SSN）。
   桩的样子：4C 8B D1 (mov r10,rcx) B8 xx 00 00 00 (mov eax, SSN) 0F 05 (syscall)。
   现代 Windows 有些 Nt* 是转发器（E9 相对跳转），一路跟过去再找。
   找不到（比如 NtQuerySystemTime 现在被改成用户态读 KUSER_SHARED_DATA）返回 -1。 */
static long long rt_low_ntdll_ssn(const char *fn) {
#ifdef _WIN32
    static HMODULE nt = NULL;
    unsigned char *p;
    int depth = 0;
    if (!fn || !*fn) return -1;
    if (!nt) { nt = GetModuleHandleA("ntdll.dll"); if (!nt) nt = LoadLibraryA("ntdll.dll"); }
    if (!nt) return -1;
    p = (unsigned char *)GetProcAddress(nt, fn);
    if (!p) return -1;
    while (depth++ < 8) {
        if (p[0] == 0x4C && p[1] == 0x8B && p[2] == 0xD1 && p[3] == 0xB8)
            return (long long)(*(unsigned int *)(p + 4));
        if (p[0] == 0xE9) { p = p + 5 + *(int *)(p + 1); continue; }
        if (p[0] == 0xEB) { p = p + 2 + *(signed char *)(p + 1); continue; }
        if (p[0] == 0xFF && p[1] == 0x25) {
            /* jmp qword ptr [rip+disp32]：CFG 派发桩，真桩常紧跟在它后面几个字节 */
            int k;
            for (k = 0; k < 48; k++) {
                unsigned char *t = p + k;
                if (t[0] == 0x4C && t[1] == 0x8B && t[2] == 0xD1 && t[3] == 0xB8)
                    return (long long)(*(unsigned int *)(t + 4));
            }
            break;
        }
        break;
    }
    return -1;
#else
    (void)fn;
    return -1;
#endif
}

static int rt_low_builtin(const char *name, Val *a, int n, Val *out) {
    if (!strcmp(name, "mem_alloc")) { *out = v_int(rt_low_alloc(rt_asm_i64(rt_ex_arg(a, n, 0)), 0)); return 1; }
    if (!strcmp(name, "mem_exec"))  { *out = v_int(rt_low_alloc(rt_asm_i64(rt_ex_arg(a, n, 0)), 1)); return 1; }
    if (!strcmp(name, "mem_free"))  { rt_low_free(rt_ex_arg(a, n, 0)); *out = v_null(); return 1; }
    if (!strcmp(name, "mem_get16")) { *out = rt_low_get(rt_ex_arg(a, n, 0), 16); return 1; }
    if (!strcmp(name, "mem_get32")) { *out = rt_low_get(rt_ex_arg(a, n, 0), 32); return 1; }
    if (!strcmp(name, "mem_get64")) { *out = rt_low_get(rt_ex_arg(a, n, 0), 64); return 1; }
    if (!strcmp(name, "mem_set8"))  { *out = rt_low_set(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1), 8); return 1; }
    if (!strcmp(name, "mem_set16")) { *out = rt_low_set(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1), 16); return 1; }
    if (!strcmp(name, "mem_set32")) { *out = rt_low_set(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1), 32); return 1; }
    if (!strcmp(name, "mem_set64")) { *out = rt_low_set(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1), 64); return 1; }
    if (!strcmp(name, "mem_bytes")) { *out = rt_low_bytes(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1)); return 1; }
    if (!strcmp(name, "mem_set_bytes")) { *out = rt_low_set_bytes(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1)); return 1; }
    if (!strcmp(name, "machine_run")) { *out = rt_low_machine_run(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1)); return 1; }
    if (!strcmp(name, "phys_read")) { *out = rt_low_phys_read(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1), rt_ex_arg(a, n, 2)); return 1; }
    if (!strcmp(name, "is_admin"))  { *out = rt_low_is_admin(); return 1; }
    if (!strcmp(name, "sys_ssn"))   { *out = v_int(rt_low_ntdll_ssn(rt_str_of(rt_ex_arg(a, n, 0)))); return 1; }
    return 0;
}

static int rt_std_extra(const char *name, Val *a, int n, Val *out) {
    if (rt_low_builtin(name, a, n, out)) return 1;   /* v5.17.7：底层层内建（内存/机器码/磁盘） */
    if (rt_ai_builtin(name, a, n, out)) return 1;   /* v5.17.6：imporai 张量/自动微分 */
    if (!strcmp(name, "sorted")) { *out = rt_arrsort(rt_ex_arg(a, n, 0), v_bool(0)); return 1; }
    if (!strcmp(name, "sorted_desc")) { *out = rt_arrsort(rt_ex_arg(a, n, 0), v_bool(1)); return 1; }
    if (!strcmp(name, "index_of")) { *out = rt_ex_index_of(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1)); return 1; }
    if (!strcmp(name, "bsearch")) { *out = rt_ex_bsearch(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1)); return 1; }
    if (!strcmp(name, "min_index")) { *out = rt_ex_minmax_index(rt_ex_arg(a, n, 0), 0); return 1; }
    if (!strcmp(name, "max_index")) { *out = rt_ex_minmax_index(rt_ex_arg(a, n, 0), 1); return 1; }
    if (!strcmp(name, "pad_left")) { *out = rt_strpad(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1), rt_ex_arg(a, n, 2)); return 1; }
    if (!strcmp(name, "pad_right")) { *out = rt_ex_pad_right(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1), rt_ex_arg(a, n, 2)); return 1; }
    if (!strcmp(name, "count_sub")) { *out = rt_ex_count_sub(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1)); return 1; }
    if (!strcmp(name, "split_lines")) { *out = rt_strlines(rt_ex_arg(a, n, 0)); return 1; }
    if (!strcmp(name, "find")) { *out = rt_ex_find(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1)); return 1; }
    if (!strcmp(name, "find_index")) { *out = rt_ex_find_index(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1)); return 1; }
    if (!strcmp(name, "take")) { *out = rt_ex_take(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1)); return 1; }
    if (!strcmp(name, "drop")) { *out = rt_ex_drop(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1)); return 1; }
    /* 宿主专属能力：解释器有、C 产物没有。说清楚，别让用户以为是自己写错了。 */
    if (!strcmp(name, "Tk") || !strcmp(name, "Toplevel") || !strcmp(name, "mainloop"))
        rt_abort("C 产物不生成图形界面：tkinter 只在解释器模式下可用，请用 impor run 运行本脚本");
    if (!strcmp(name, "randn") || !strcmp(name, "param"))
        rt_abort("imporai 是宿主 Python 包，C 后端无法链接，请用 impor run 运行本脚本");
    return 0;
}

/* ==== BEGIN IMPOR_BUILTIN_DISPATCH (generated by bootstrap/gen_builtin_dispatch.py) ====
   v5.17.4：内建的「按名字调用」入口。表来自 impor/ctrans.py 的 BUILTINS，
   自举编译器只需要发 rt_builtin_call("名字", 数组, 个数)，不必为每个内建写 if。
   重新生成：python bootstrap/gen_builtin_dispatch.py                            */

static Val rt_ba(Val *a, int n, int i) { return i < n ? a[i] : v_null(); }
static int rt_bi_nargs = 0;   /* 仅供 rt_builtin_call 内部用，避免逐函数传参 */

static Val rt_builtin_call(const char *name, Val *a, int n) {
    if (!name) rt_abort("内建调用缺少函数名");
    /* v5.17.6：std 模块的裸名字（sorted / pad_left / find …）在生成区之外单独
       登记，这里先问一遍。放在标记内的 if 每次重新生成都会被抹掉，所以只能这样留钩子。 */
    {
        Val ex_out;
        if (rt_std_extra(name, a, n, &ex_out)) return ex_out;
    }
    /* 5.17.5：宿主 stdlib 扩展面（math / random / time / os / json / string 的裸名字
       以及 os.path、datetime 的方法）。和上面的 rt_std_extra 一样，这段必须写在
       生成模板 HEAD 里，否则重新生成一次 rt_builtin_call 就把钩子抹掉了。 */
    {
        Val hs_out;
        if (rt_host_std(name, a, n, &hs_out)) return hs_out;
    }
    if (!strcmp(name, "print")) {   /* print 是多参数、无返回值的内建，单独处理 */
        int i;
        for (i = 0; i < n; i++) {
            if (i > 0) rt_print_sep();
            rt_print_val(rt_ba(a, n, i));
        }
        rt_print_nl();
        return v_null();
    }
    if (!strcmp(name, "range")) {
        /* 只在 for 里特殊处理，这里给个兜底：range(n) / range(a,b) / range(a,b,step) */
        long long lo = 0, hi = 0, step = 1, i;
        Val out;
        if (n == 1) { hi = rt_ba(a, n, 0).i; }
        else if (n >= 2) { lo = rt_ba(a, n, 0).i; hi = rt_ba(a, n, 1).i;
                           if (n >= 3) step = rt_ba(a, n, 2).i; }
        out = v_arr();
        for (i = lo; step >= 0 ? i < hi : i > hi; i += step) out = rt_arrappend(out, v_int(i));
        return out;
    }
    if (!strcmp(name, "__module__")) return rt_module_new(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "abs")) return rt_abs(rt_ba(a, n, 0));
    if (!strcmp(name, "all")) return rt_all(rt_ba(a, n, 0));
    if (!strcmp(name, "angle")) return rt_angle(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2), rt_ba(a, n, 3));
    if (!strcmp(name, "any")) return rt_any(rt_ba(a, n, 0));
    if (!strcmp(name, "args")) return rt_args();
    if (!strcmp(name, "arrappend")) return rt_arrappend(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "arrcount")) return rt_arrcount(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "arrdup")) return rt_arrdup(rt_ba(a, n, 0));
    if (!strcmp(name, "arrfill")) return rt_arrfill(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "arrfind")) return rt_arrfind(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "arrinsert")) return rt_arrinsert(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "arrpop")) return rt_arrpop(rt_ba(a, n, 0));
    if (!strcmp(name, "arrremove")) return rt_arrremove(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "arrrev")) return rt_arrrev(rt_ba(a, n, 0));
    if (!strcmp(name, "arrsort")) return rt_arrsort(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "atomic_add")) return rt_atomic_add(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "atomic_cas")) return rt_atomic_cas(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "atomic_exchange")) return rt_atomic_exchange(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "atomic_load")) return rt_atomic_load(rt_ba(a, n, 0));
    if (!strcmp(name, "atomic_new")) return rt_atomic_new(rt_ba(a, n, 0));
    if (!strcmp(name, "atomic_store")) return rt_atomic_store(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "atomic_sub")) return rt_atomic_sub(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "autogc")) return rt_autogc(rt_ba(a, n, 0));
    if (!strcmp(name, "breakpoint")) return rt_breakpoint();
    if (!strcmp(name, "ceil")) return rt_ceil(rt_ba(a, n, 0));
    if (!strcmp(name, "chr")) return rt_chr(rt_ba(a, n, 0));
    if (!strcmp(name, "clamp")) return rt_clamp(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "clock")) return rt_clock();
    if (!strcmp(name, "cond_new")) return rt_cond_new();
    if (!strcmp(name, "cond_notify")) return rt_cond_notify(rt_ba(a, n, 0));
    if (!strcmp(name, "cond_notify_all")) return rt_cond_notify_all(rt_ba(a, n, 0));
    if (!strcmp(name, "cond_wait")) return rt_cond_wait(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "cond_wait_ms")) return rt_cond_wait_ms(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "cpu_count")) return rt_cpu_count();
    if (!strcmp(name, "distance")) return rt_distance(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2), rt_ba(a, n, 3));
    if (!strcmp(name, "div")) return rt_idiv(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "enumerate")) return rt_enumerate(rt_ba(a, n, 0));
    if (!strcmp(name, "exedir")) return rt_exedir();
    if (!strcmp(name, "exit")) return rt_exit(rt_ba(a, n, 0));
    if (!strcmp(name, "expect")) return rt_expect(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "ffi_alloc")) return rt_ffi_alloc(rt_ba(a, n, 0));
    if (!strcmp(name, "ffi_alloc_str")) return rt_ffi_alloc_str(rt_ba(a, n, 0));
    if (!strcmp(name, "ffi_buffer_size")) return rt_ffi_buffer_size(rt_ba(a, n, 0));
    if (!strcmp(name, "ffi_buffers")) return rt_ffi_buffers();
    if (!strcmp(name, "ffi_call")) return rt_ffi_call(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2), rt_ba(a, n, 3), rt_ba(a, n, 4));
    if (!strcmp(name, "ffi_open")) return rt_ffi_open(rt_ba(a, n, 0));
    if (!strcmp(name, "ffi_read_f64")) return rt_ffi_read_f64(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "ffi_read_i64")) return rt_ffi_read_i64(rt_ba(a, n, 0));
    if (!strcmp(name, "ffi_read_str")) return rt_ffi_read_str(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "ffi_read_str_at")) return rt_ffi_read_str_at(rt_ba(a, n, 0));
    if (!strcmp(name, "ffi_write_f64")) return rt_ffi_write_f64(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "ffi_write_i64")) return rt_ffi_write_i64(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "ffi_write_str")) return rt_ffi_write_str(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "filecat")) return rt_filecat(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "fileexists")) return rt_fileexists(rt_ba(a, n, 0));
    if (!strcmp(name, "filelines")) return rt_filelines(rt_ba(a, n, 0));
    if (!strcmp(name, "filelist")) return rt_filelist(rt_ba(a, n, 0));
    if (!strcmp(name, "filemkdir")) return rt_filemkdir(rt_ba(a, n, 0));
    if (!strcmp(name, "filemv")) return rt_filemv(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "fileread")) return rt_fileread(rt_ba(a, n, 0));
    if (!strcmp(name, "filesize")) return rt_filesize(rt_ba(a, n, 0));
    if (!strcmp(name, "filewrite")) return rt_filewrite(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "filewritebytes")) return rt_filewritebytes(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "filter")) return rt_filter(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "floor")) return rt_floor(rt_ba(a, n, 0));
    if (!strcmp(name, "fps")) return rt_fps();
    if (!strcmp(name, "frame")) return rt_frame();
    if (!strcmp(name, "gc")) return rt_gc();
    if (!strcmp(name, "hash")) return rt_hash(rt_ba(a, n, 0));
    if (!strcmp(name, "import_path")) return rt_import_path(rt_ba(a, n, 0));
    if (!strcmp(name, "input")) return rt_input(rt_ba(a, n, 0));
    if (!strcmp(name, "inputstr")) return rt_inputstr(rt_ba(a, n, 0));
    if (!strcmp(name, "int")) return rt_to_int(rt_ba(a, n, 0));
    if (!strcmp(name, "json_decode")) return rt_json_decode(rt_ba(a, n, 0));
    if (!strcmp(name, "json_encode")) return rt_json_encode(rt_ba(a, n, 0));
    if (!strcmp(name, "list_has")) return rt_list_has(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "len")) return rt_len(rt_ba(a, n, 0));
    if (!strcmp(name, "lerp")) return rt_lerp(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "lower")) return rt_lower(rt_ba(a, n, 0));
    if (!strcmp(name, "map")) return rt_map(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "max")) return rt_max2(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "max_arr")) return rt_maxarr(rt_ba(a, n, 0));
    if (!strcmp(name, "mem")) return rt_mem();
    if (!strcmp(name, "mem_get8")) return rt_mem_get8(rt_ba(a, n, 0));
        if (!strcmp(name, "memstats")) return rt_memstats();
    if (!strcmp(name, "min")) return rt_min2(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "min_arr")) return rt_minarr(rt_ba(a, n, 0));
    if (!strcmp(name, "mutex_lock")) return rt_mutex_lock(rt_ba(a, n, 0));
    if (!strcmp(name, "mutex_new")) return rt_mutex_new();
    if (!strcmp(name, "mutex_trylock")) return rt_mutex_trylock(rt_ba(a, n, 0));
    if (!strcmp(name, "mutex_unlock")) return rt_mutex_unlock(rt_ba(a, n, 0));
    if (!strcmp(name, "now")) return rt_now();
    if (!strcmp(name, "open")) return rt_file_open(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "ord")) return rt_ord(rt_ba(a, n, 0));
    if (!strcmp(name, "pause")) return rt_pause();
    if (!strcmp(name, "proc_kill")) return rt_proc_kill(rt_ba(a, n, 0));
    if (!strcmp(name, "proc_spawn")) return rt_proc_spawn(rt_ba(a, n, 0));
    if (!strcmp(name, "proc_wait")) return rt_proc_wait(rt_ba(a, n, 0));
    if (!strcmp(name, "randi")) return rt_randi(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "randstr")) return rt_randstr(rt_ba(a, n, 0));
    if (!strcmp(name, "readln")) return rt_file_readln(rt_ba(a, n, 0));
    if (!strcmp(name, "regex_find")) return rt_regex_find(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "regex_match")) return rt_regex_match(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "regex_replace")) return rt_regex_replace(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "reload")) return rt_reload(rt_ba(a, n, 0));
    if (!strcmp(name, "remap")) return rt_remap(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2), rt_ba(a, n, 3), rt_ba(a, n, 4));
    if (!strcmp(name, "rgb")) return rt_rgb(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "round")) return rt_round(rt_ba(a, n, 0));
    if (!strcmp(name, "run_tasks")) return rt_run_tasks(rt_ba(a, n, 0));
    if (!strcmp(name, "seed")) { rt_seed(rt_ba(a, n, 0)); return v_null(); }
    if (!strcmp(name, "shuffle")) return rt_shuffle(rt_ba(a, n, 0));
    if (!strcmp(name, "sign")) return rt_sign(rt_ba(a, n, 0));
    if (!strcmp(name, "sleep")) return rt_sleep(rt_ba(a, n, 0));
    if (!strcmp(name, "snapshot")) return rt_snapshot();
    if (!strcmp(name, "str")) return rt_tostr(rt_ba(a, n, 0));
    if (!strcmp(name, "strcount")) return rt_strcount(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "strcut")) return rt_strcut(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "strbyte")) return rt_strbyte(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "sbadd")) return rt_sbadd(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "sblen")) return rt_sblen(rt_ba(a, n, 0));
    if (!strcmp(name, "sbtrunc")) return rt_sbtrunc(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "sbset")) return rt_sbset(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "sbcut")) return rt_sbcut(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "sbins")) return rt_sbins(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "sbtext")) return rt_sbtext(rt_ba(a, n, 0));
    if (!strcmp(name, "strend")) return rt_strend(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "strfind")) return rt_strfind(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "strjoin")) return rt_strjoin(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "strlines")) return rt_strlines(rt_ba(a, n, 0));
    if (!strcmp(name, "strpad")) return rt_strpad(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "strreplace")) return rt_strreplace(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "strsplit")) return rt_strsplit(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "strstart")) return rt_strstart(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "sum_arr")) return rt_sumarr(rt_ba(a, n, 0));
    if (!strcmp(name, "system")) return rt_system(rt_ba(a, n, 0));
    if (!strcmp(name, "task_status")) return rt_task_status(rt_ba(a, n, 0));
    if (!strcmp(name, "thread_alive")) return rt_thread_alive(rt_ba(a, n, 0));
    if (!strcmp(name, "thread_id")) return rt_thread_id();
    if (!strcmp(name, "thread_join")) return rt_thread_join(rt_ba(a, n, 0));
    if (!strcmp(name, "thread_spawn")) return rt_thread_spawn(rt_ba(a, n, 0));
    if (!strcmp(name, "to_num")) return rt_to_num(rt_ba(a, n, 0));
    if (!strcmp(name, "to_str")) return rt_tostr(rt_ba(a, n, 0));
    if (!strcmp(name, "trim")) return rt_trim(rt_ba(a, n, 0));
    if (!strcmp(name, "type")) return rt_type(rt_ba(a, n, 0));
    if (!strcmp(name, "type_of")) return rt_type(rt_ba(a, n, 0));
    if (!strcmp(name, "upper")) return rt_upper(rt_ba(a, n, 0));
    if (!strcmp(name, "vec2")) return rt_vec2(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "wait")) return rt_sleep(rt_ba(a, n, 0));
    if (!strcmp(name, "writeln")) return rt_file_writeln(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "imporc_module")) return rt_module_new(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "split")) return rt_strsplit(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    if (!strcmp(name, "strsplit")) return rt_strsplit(rt_ba(a, n, 0), rt_ba(a, n, 1), rt_ba(a, n, 2));
    /* 分派失败必须带上名字：以前只报一句"不认识这个内建函数"，既不知道是谁、
       也没法照着补，实测 examples 里就卡在这种没有信息的报错上。 */
    {
        static char bi_msg[256];
        snprintf(bi_msg, sizeof(bi_msg),
                 "C 后端不认识这个内建函数 \"%s\"（%d 个实参）",
                 name ? name : "(null)", n);
        rt_abort(bi_msg);
    }
    return v_null();
}
/* ==== END IMPOR_BUILTIN_DISPATCH ==== */

/* ==== 宿主标准库兼容层 · 扩展面（5.17.5）====
   红线②：以前只补了 stdlib 示例碰到的那几个名字（pi / sin / randint / dumps …），
   其余名字在 C 产物里全是 `g_xxx undeclared`，或者直接落到 rt_abort。

   规则仍然是：`import math` 这类宿主模块没有磁盘源码，import 行被吞掉、前缀被削掉，
   正文里只剩裸名字（`math.tau` → `tau` → `g_tau`；`math.log2(x)` → `log2(x)` →
   rt_builtin_call）。所以这里一律按裸名字注册，语义对齐 CPython 3.11。

   两条纪律：
   1) 查不到的名字继续落到 rt_builtin_call 末尾的 rt_abort，绝不给假值；
   2) 返回类型必须和 CPython 一致（floor/ceil/trunc/factorial/gcd/comb/perm/prod
      返回整数，fabs/fmod/hypot 返回浮点），否则 print 出来的 120 和 120.0 对不上。 */

/* ---- 上面这些名字在 tcc 的 Windows math 库里没有（C99 符号未导出），
   自己实现，避免链接期 undefined symbol。算法都用基础 log/exp/sqrt/floor，
   与 CPython 的 libm 在常规输入上逐位一致（极端值可能差最后一位）。 ---- */

static double h_nan(void) {
    union { double d; unsigned long long u; } v;
    v.u = 0x7FF8000000000000ULL;
    return v.d;
}

static double h_log2(double x) { return log(x) / 0.69314718055994530942; }

static double h_log1p(double x) {
    if (x > -1e-4 && x < 1e-4) {
        /* 小量用级数，避免 log(1+x) 的相消 */
        double x2 = x * x;
        return x - x2 / 2.0 + x2 * x / 3.0 - x2 * x2 / 4.0;
    }
    return log(1.0 + x);
}

static double h_expm1(double x) {
    if (x > -1e-5 && x < 1e-5) {
        double x2 = x * x;
        return x + x2 / 2.0 + x2 * x / 6.0 + x2 * x2 / 24.0;
    }
    return exp(x) - 1.0;
}

static double h_sinh(double x) { return (exp(x) - exp(-x)) / 2.0; }
static double h_cosh(double x) { return (exp(x) + exp(-x)) / 2.0; }
static double h_tanh(double x) {
    double e;
    if (x > 20.0) return 1.0;
    if (x < -20.0) return -1.0;
    e = exp(2.0 * x);
    return (e - 1.0) / (e + 1.0);
}

static double h_asinh(double x) {
    double ax = fabs(x);
    if (ax > 1e8) return x > 0 ? log(x) + 0.6931471805599453 : -(log(-x) + 0.6931471805599453);
    return x < 0 ? -log(ax + sqrt(ax * ax + 1.0)) : log(ax + sqrt(ax * ax + 1.0));
}

static double h_acosh(double x) {
    if (x < 1.0) return 0.0;
    return log(x + sqrt(x * x - 1.0));
}

static double h_atanh(double x) {
    if (x <= -1.0 || x >= 1.0) return x > 0 ? HUGE_VAL : -HUGE_VAL;
    return 0.5 * log((1.0 + x) / (1.0 - x));
}

/* IEEE remainder：先取 fmod，再按"就近取偶"修正 */
static double h_remainder(double x, double y) {
    double r;
    if (y == 0.0) return h_nan();
    r = fmod(x, y);
    if (fabs(r) * 2.0 > fabs(y)) r -= (r > 0 ? fabs(y) : -fabs(y));
    else if (fabs(r) * 2.0 == fabs(y)) {
        double q = (x - r) / y;
        if (fmod(q, 2.0) != 0.0) r -= (r > 0 ? fabs(y) : -fabs(y));
    }
    return r;
}

/* nextafter：按位加减一个 ulp */
static double h_nextafter(double x, double y) {
    union { double d; unsigned long long u; } v;
    if (x == y) return y;
    if (x == 0.0) {
        v.u = 1ULL;
        return y > 0 ? v.d : -v.d;
    }
    v.d = x;
    if ((y > x) == (x > 0)) v.u += 1ULL;
    else v.u -= 1ULL;
    return v.d;
}
Val g_tau, g_inf, g_nan;
Val g_ascii_uppercase, g_ascii_letters, g_digits, g_hexdigits, g_octdigits;
Val g_punctuation, g_printable, g_whitespace;
Val g_sep, g_name, g_path, g_platform, g_maxsize, g_linesep, g_pathsep;

static long long h_i64(Val v) { return (long long)rt_num(v); }
static int h_isarr(Val v) { return v.t == V_ARR && v.a != NULL; }

static const char *h_sep_c(void) {
#ifdef _WIN32
    return "\\";
#else
    return "/";
#endif
}

/* ---------- math ---------- */

static long long h_gcd2(long long a, long long b) {
    if (a < 0) a = -a;
    if (b < 0) b = -b;
    while (b) { long long t = a % b; a = b; b = t; }
    return a;
}

static Val h_math_factorial(Val v) {
    long long n = h_i64(v), r = 1, i;
    if (n < 0) { rt_throw("ValueError", "factorial() not defined for negative values"); return v_null(); }
    for (i = 2; i <= n; i++) r *= i;
    return v_int(r);
}

static Val h_math_comb(Val nv, Val kv) {
    long long n = h_i64(nv), k = h_i64(kv), r = 1, i;
    if (n < 0 || k < 0) { rt_throw("ValueError", "comb() 参数为负"); return v_null(); }
    if (k > n) return v_int(0);
    if (k > n - k) k = n - k;
    for (i = 1; i <= k; i++) r = r * (n - k + i) / i;
    return v_int(r);
}

static Val h_math_perm(Val nv, Val kv) {
    long long n = h_i64(nv), k = kv.t == V_NULL ? n : h_i64(kv), r = 1, i;
    if (n < 0 || k < 0) { rt_throw("ValueError", "perm() 参数为负"); return v_null(); }
    if (k > n) return v_int(0);
    for (i = 0; i < k; i++) r *= (n - i);
    return v_int(r);
}

static Val h_math_isqrt(Val v) {
    long long n = h_i64(v), x, y;
    if (n < 0) { rt_throw("ValueError", "isqrt() 参数为负"); return v_null(); }
    if (n < 2) return v_int(n);
    x = n;
    y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + n / x) / 2; }
    return v_int(x);
}

static Val h_math_lcm(Val av, Val bv) {
    long long a = h_i64(av), b = h_i64(bv), g, r;
    if (a == 0 || b == 0) return v_int(0);
    g = h_gcd2(a, b);
    r = (a / g) * b;
    if (r < 0) r = -r;
    return v_int(r);
}

static Val h_math_prod(Val arr, Val start) {
    long long i, ip = 1;
    double fp = 1.0;
    int allint = 1;
    if (start.t == V_INT) ip = start.i;
    else if (start.t == V_FLOAT) { allint = 0; fp = start.f; }
    if (!h_isarr(arr)) return start.t == V_NULL ? v_int(1) : start;
    for (i = 0; i < arr.a->n; i++) {
        Val e = arr.a->items[i];
        if (e.t == V_INT) { ip *= e.i; fp *= (double)e.i; }
        else if (e.t == V_FLOAT) { allint = 0; fp *= e.f; }
        else { allint = 0; fp *= rt_num(e); }
    }
    return allint ? v_int(ip) : v_float(fp);
}

/* CPython 的 math.fsum 用精确求和（Shewchuk），这里用 Neumaier 补偿求和：
   常规输入能对上末位，极端病态输入仍可能差 1ulp。 */
static Val h_math_fsum(Val arr) {
    double s = 0.0, c = 0.0;
    long long i;
    if (h_isarr(arr)) {
        for (i = 0; i < arr.a->n; i++) {
            double x = rt_num(arr.a->items[i]);
            double t = s + x;
            if (fabs(s) >= fabs(x)) c += (s - t) + x;
            else c += (x - t) + s;
            s = t;
        }
    }
    return v_float(s + c);
}

static Val h_math_dist(Val p, Val q) {
    double s = 0.0;
    long long i, n;
    if (!h_isarr(p) || !h_isarr(q)) { rt_throw("TypeError", "dist() 需要两个序列"); return v_null(); }
    n = p.a->n < q.a->n ? p.a->n : q.a->n;
    for (i = 0; i < n; i++) {
        double d = rt_num(p.a->items[i]) - rt_num(q.a->items[i]);
        s += d * d;
    }
    return v_float(sqrt(s));
}

static Val h_math_hypot(Val *a, int n) {
    double s = 0.0;
    int i;
    for (i = 0; i < n; i++) { double d = rt_num(a[i]); s += d * d; }
    return v_float(sqrt(s));
}

static Val h_math_isclose(Val av, Val bv, Val rel, Val ab) {
    double a = rt_num(av), b = rt_num(bv);
    double r = rel.t == V_NULL ? 1e-09 : rt_num(rel);
    double t = ab.t == V_NULL ? 0.0 : rt_num(ab);
    double d = fabs(a - b);
    if (a == b) return v_bool(1);
    if (isinf(a) || isinf(b)) return v_bool(0);
    if (d <= fabs(r * b)) return v_bool(1);
    if (d <= fabs(r * a)) return v_bool(1);
    return v_bool(d <= t);
}

static Val h_math_modf(Val v) {
    double ip = 0.0, fp = modf(rt_num(v), &ip);
    Val r = v_arr();
    r.a = arr_new(4);
    r = rt_arrappend(r, v_float(fp));
    r = rt_arrappend(r, v_float(ip));
    return r;
}

static Val h_math_frexp(Val v) {
    int e = 0;
    double m = frexp(rt_num(v), &e);
    Val r = v_arr();
    r.a = arr_new(4);
    r = rt_arrappend(r, v_float(m));
    r = rt_arrappend(r, v_int((long long)e));
    return r;
}

/* ---------- random（与 CPython 的 MT 序列不同，只保证同分布；对拍时只看范围） ---------- */

static double h_rand01(void) {
    return (double)rand() / ((double)RAND_MAX + 1.0);
}

static Val h_rand_range(Val a0, Val a1, Val a2) {
    long long lo, hi, step, cnt, pick;
    if (a1.t == V_NULL) { lo = 0; hi = h_i64(a0); step = 1; }
    else { lo = h_i64(a0); hi = h_i64(a1); step = a2.t == V_NULL ? 1 : h_i64(a2); }
    if (step == 0) { rt_throw("ValueError", "randrange() step 不能为 0"); return v_null(); }
    if (step > 0) { if (hi <= lo) { rt_throw("ValueError", "randrange() 区间为空"); return v_null(); } }
    else { if (hi >= lo) { rt_throw("ValueError", "randrange() 区间为空"); return v_null(); } }
    cnt = step > 0 ? (hi - lo + step - 1) / step : (lo - hi + (-step) - 1) / (-step);
    if (cnt <= 0) { rt_throw("ValueError", "randrange() 区间为空"); return v_null(); }
    pick = (long long)(((double)rand() / ((double)RAND_MAX + 1.0)) * (double)cnt);
    if (pick >= cnt) pick = cnt - 1;
    return v_int(lo + pick * step);
}

static Val h_rand_sample(Val arr, Val kv) {
    long long k = h_i64(kv), i, n;
    Val out = v_arr();
    Val work;
    if (!h_isarr(arr)) { rt_throw("TypeError", "sample() 需要序列"); return v_null(); }
    n = arr.a->n;
    if (k < 0 || k > n) { rt_throw("ValueError", "sample(): k 超出范围"); return v_null(); }
    work = rt_arrdup(arr);
    for (i = 0; i < k; i++) {
        long long j = i + (long long)(rand() % (n - i));
        Val t = work.a->items[i];
        work.a->items[i] = work.a->items[j];
        work.a->items[j] = t;
    }
    for (i = 0; i < k; i++) out = rt_arrappend(out, work.a->items[i]);
    return out;
}

static Val h_rand_choices(Val arr, Val kv) {
    long long k = kv.t == V_NULL ? 1 : h_i64(kv), i;
    Val out = v_arr();
    if (!h_isarr(arr) || arr.a->n == 0) { rt_throw("IndexError", "choices() 序列为空"); return v_null(); }
    for (i = 0; i < k; i++)
        out = rt_arrappend(out, arr.a->items[(long long)(rand() % arr.a->n)]);
    return out;
}

static Val h_rand_gauss(Val mu, Val sigma) {
    double m = mu.t == V_NULL ? 0.0 : rt_num(mu);
    double s = sigma.t == V_NULL ? 1.0 : rt_num(sigma);
    double u1 = h_rand01();
    double u2 = h_rand01();
    if (u1 < 1e-12) u1 = 1e-12;
    return v_float(m + s * sqrt(-2.0 * log(u1)) * cos(6.283185307179586 * u2));
}

static Val h_rand_triangular(Val lo, Val hi, Val mode) {
    double low = lo.t == V_NULL ? 0.0 : rt_num(lo);
    double high = hi.t == V_NULL ? 1.0 : rt_num(hi);
    double c, u, w;
    if (mode.t == V_NULL) c = (low + high) / 2.0;
    else c = rt_num(mode);
    u = h_rand01();
    w = (high - low) > 0 ? (c - low) / (high - low) : 0.0;
    if (u <= w) return v_float(low + sqrt(u * (high - low) * (c - low)));
    return v_float(high - sqrt((1.0 - u) * (high - low) * (high - c)));
}

static Val h_rand_getrandbits(Val kv) {
    long long k = h_i64(kv), i;
    unsigned long long r = 0;
    if (k < 0) { rt_throw("ValueError", "getrandbits() 需要非负整数"); return v_null(); }
    for (i = 0; i < k; i += 15) r = (r << 15) | (unsigned long long)(rand() & 0x7FFF);
    if (k > 0 && k < 63) r &= ((1ULL << k) - 1);
    return v_int((long long)r);
}

/* ---------- time ---------- */

static double h_monotonic(void) {
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart / (double)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
#endif
}

static Val h_time_strftime(Val fmt, Val ts) {
    double d = ts.t == V_NULL ? (double)time(NULL) : rt_num(ts);
    return rt_host_strftime(v_float(d), fmt);
}

static Val h_time_ctime(Val ts) {
    time_t t = ts.t == V_NULL ? time(NULL) : (time_t)rt_num(ts);
    char buf[64];
    const char *s = ctime(&t);
    size_t ln;
    if (!s) return v_str_lit("");
    snprintf(buf, sizeof(buf), "%s", s);
    ln = strlen(buf);
    if (ln > 0 && buf[ln - 1] == '\n') buf[ln - 1] = '\0';
    return v_str_lit(buf);
}

/* ---------- os / os.path ---------- */

static int h_is_sep(char c) { return c == '/' || c == '\\'; }

static Val h_os_chdir(Val p) {
    const char *s = rt_str_of(p);
#ifdef _WIN32
    wchar_t w[4096];
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 4096) <= 0) { rt_throw("OSError", "chdir: 路径无效"); return v_null(); }
    if (!SetCurrentDirectoryW(w)) { rt_throw("OSError", "chdir 失败"); }
#else
    if (chdir(s) != 0) { rt_throw("OSError", "chdir 失败"); }
#endif
    return v_null();
}

static Val h_os_remove(Val p) {
    const char *s = rt_str_of(p);
#ifdef _WIN32
    wchar_t w[4096];
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 4096) <= 0) { rt_throw("OSError", "remove: 路径无效"); return v_null(); }
    if (!DeleteFileW(w)) { rt_throw("OSError", "remove 失败"); }
#else
    if (remove(s) != 0) { rt_throw("OSError", "remove 失败"); }
#endif
    return v_null();
}

static Val h_os_rmdir(Val p) {
    const char *s = rt_str_of(p);
#ifdef _WIN32
    wchar_t w[4096];
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 4096) <= 0) { rt_throw("OSError", "rmdir: 路径无效"); return v_null(); }
    if (!RemoveDirectoryW(w)) { rt_throw("OSError", "rmdir 失败"); }
#else
    if (rmdir(s) != 0) { rt_throw("OSError", "rmdir 失败"); }
#endif
    return v_null();
}

static Val h_os_getenv(Val k, Val dflt) {
    const char *v = getenv(rt_str_of(k));
    if (!v) return dflt.t == V_NULL ? v_null() : dflt;
    return v_str_lit(v);
}

static Val h_path_join(Val *a, int n) {
    char buf[4096];
    int i;
    buf[0] = '\0';
    for (i = 0; i < n; i++) {
        const char *p = rt_str_of(a[i]);
        size_t len = strlen(p);
        size_t cur;
        if (len == 0) continue;
        if (h_is_sep(p[0]) || (len >= 2 && p[1] == ':')) buf[0] = '\0';
        cur = strlen(buf);
        if (cur > 0 && !h_is_sep(buf[cur - 1]))
            strncat(buf, h_sep_c(), sizeof(buf) - strlen(buf) - 1);
        strncat(buf, p, sizeof(buf) - strlen(buf) - 1);
    }
    return v_str_lit(buf);
}

static Val h_path_basename(Val p) {
    const char *s = rt_str_of(p);
    const char *last = s;
    const char *it = s;
    for (; *it; it++) if (h_is_sep(*it)) last = it + 1;
    return v_str_lit(last);
}

static Val h_path_dirname(Val p) {
    const char *s = rt_str_of(p);
    const char *last = NULL;
    const char *it = s;
    for (; *it; it++) if (h_is_sep(*it)) last = it;
    if (!last) return v_str_lit("");
    if (last == s) return v_str_lit(h_sep_c());
    {
        size_t n = (size_t)(last - s);
        char *b = (char *)malloc(n + 1);
        if (!b) rt_abort("内存不足");
        memcpy(b, s, n);
        b[n] = '\0';
        return rt_str_own(b);
    }
}

static Val h_path_splitext(Val p) {
    const char *s = rt_str_of(p);
    const char *dot = NULL;
    const char *it = s;
    const char *lastsep = NULL;
    Val r = v_arr();
    r.a = arr_new(4);
    for (; *it; it++) {
        if (h_is_sep(*it)) { lastsep = it; dot = NULL; }
        else if (*it == '.') dot = it;
    }
    if (!dot || dot == s || (lastsep && dot == lastsep + 1)) {
        r = rt_arrappend(r, v_str_lit(s));
        r = rt_arrappend(r, v_str_lit(""));
    } else {
        size_t n = (size_t)(dot - s);
        char *b = (char *)malloc(n + 1);
        if (!b) rt_abort("内存不足");
        memcpy(b, s, n);
        b[n] = '\0';
        r = rt_arrappend(r, rt_str_own(b));
        r = rt_arrappend(r, v_str_lit(dot));
    }
    return r;
}

static Val h_path_normpath(Val p) {
    const char *s = rt_str_of(p);
    char buf[4096];
    size_t bl = 0;
    int absolute = h_is_sep(s[0]);
    size_t i = 0;
    buf[0] = '\0';
    while (s[i]) {
        size_t start, len;
        while (s[i] && h_is_sep(s[i])) i++;
        start = i;
        while (s[i] && !h_is_sep(s[i])) i++;
        len = i - start;
        if (len == 0) break;
        if (len == 1 && s[start] == '.') continue;
        if (len == 2 && s[start] == '.' && s[start + 1] == '.') {
            if (bl > 0) {
                while (bl > 0 && !h_is_sep(buf[bl - 1])) bl--;
                if (bl > 0) bl--;
                buf[bl] = '\0';
            } else if (!absolute) {
                memcpy(buf + bl, "..", 2);
                bl += 2;
                buf[bl] = '\0';
            }
            continue;
        }
        if (bl > 0 && !h_is_sep(buf[bl - 1]) && bl + len + 2 < sizeof(buf)) buf[bl++] = h_sep_c()[0];
        if (bl + len < sizeof(buf)) {
            memcpy(buf + bl, s + start, len);
            bl += len;
            buf[bl] = '\0';
        }
    }
    if (bl == 0) {
        if (absolute) { buf[0] = h_sep_c()[0]; buf[1] = '\0'; }
        else { buf[0] = '.'; buf[1] = '\0'; }
    } else if (absolute) {
        memmove(buf + 1, buf, bl + 1);
        buf[0] = h_sep_c()[0];
    }
    return v_str_lit(buf);
}

static Val h_path_abspath(Val p) {
    const char *s = rt_str_of(p);
    if (h_is_sep(s[0]) || (strlen(s) >= 2 && s[1] == ':')) return h_path_normpath(p);
    {
        Val pair[2];
        pair[0] = rt_bi_getcwd();
        pair[1] = p;
        return h_path_normpath(h_path_join(pair, 2));
    }
}

static Val h_path_isfile(Val p) {
    const char *s = rt_str_of(p);
#ifdef _WIN32
    wchar_t w[4096];
    DWORD attr;
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 4096) <= 0) return v_bool(0);
    attr = GetFileAttributesW(w);
    return v_bool(attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY));
#else
    struct stat st;
    if (stat(s, &st) != 0) return v_bool(0);
    return v_bool(S_ISREG(st.st_mode));
#endif
}

static Val h_path_isdir(Val p) {
    const char *s = rt_str_of(p);
#ifdef _WIN32
    wchar_t w[4096];
    DWORD attr;
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, w, 4096) <= 0) return v_bool(0);
    attr = GetFileAttributesW(w);
    return v_bool(attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY));
#else
    struct stat st;
    if (stat(s, &st) != 0) return v_bool(0);
    return v_bool(S_ISDIR(st.st_mode));
#endif
}

static Val h_os_makedirs(Val p) {
    char buf[4096];
    size_t i, n;
    snprintf(buf, sizeof(buf), "%s", rt_str_of(p));
    n = strlen(buf);
    for (i = 1; i <= n; i++) {
        if (i == n || h_is_sep(buf[i])) {
            char save = buf[i];
            buf[i] = '\0';
            if (buf[0] && !h_path_isdir(v_str_lit(buf)).i) rt_filemkdir(v_str_lit(buf));
            buf[i] = save;
        }
    }
    return v_null();
}

/* ---------- 裸名字派发 ---------- */

static int rt_host_std(const char *name, Val *a, int n, Val *out) {
    Val x0 = rt_ba(a, n, 0), x1 = rt_ba(a, n, 1), x2 = rt_ba(a, n, 2);

    if (!strcmp(name, "fabs")) { *out = v_float(fabs(rt_num(x0))); return 1; }
    if (!strcmp(name, "fmod")) { *out = v_float(fmod(rt_num(x0), rt_num(x1))); return 1; }
    if (!strcmp(name, "trunc")) { *out = v_int((long long)trunc(rt_num(x0))); return 1; }
    if (!strcmp(name, "hypot")) { *out = h_math_hypot(a, n); return 1; }
    if (!strcmp(name, "gcd")) {
        long long g = h_gcd2(h_i64(x0), h_i64(x1));
        int i;
        for (i = 2; i < n; i++) g = h_gcd2(g, h_i64(a[i]));
        *out = v_int(g);
        return 1;
    }
    if (!strcmp(name, "lcm")) { *out = h_math_lcm(x0, x1); return 1; }
    if (!strcmp(name, "factorial")) { *out = h_math_factorial(x0); return 1; }
    if (!strcmp(name, "comb")) { *out = h_math_comb(x0, x1); return 1; }
    if (!strcmp(name, "perm")) { *out = h_math_perm(x0, x1); return 1; }
    if (!strcmp(name, "isqrt")) { *out = h_math_isqrt(x0); return 1; }
    if (!strcmp(name, "prod")) { *out = h_math_prod(x0, x1); return 1; }
    if (!strcmp(name, "fsum")) { *out = h_math_fsum(x0); return 1; }
    if (!strcmp(name, "dist")) { *out = h_math_dist(x0, x1); return 1; }
    if (!strcmp(name, "isclose")) { *out = h_math_isclose(x0, x1, x2, rt_ba(a, n, 3)); return 1; }
    if (!strcmp(name, "isfinite")) { *out = v_bool(isfinite(rt_num(x0))); return 1; }
    if (!strcmp(name, "isinf")) { *out = v_bool(isinf(rt_num(x0))); return 1; }
    if (!strcmp(name, "isnan")) { *out = v_bool(isnan(rt_num(x0))); return 1; }
    if (!strcmp(name, "copysign")) { *out = v_float(copysign(rt_num(x0), rt_num(x1))); return 1; }
    if (!strcmp(name, "log2")) { *out = v_float(h_log2(rt_num(x0))); return 1; }
    if (!strcmp(name, "log1p")) { *out = v_float(h_log1p(rt_num(x0))); return 1; }
    if (!strcmp(name, "expm1")) { *out = v_float(h_expm1(rt_num(x0))); return 1; }
    if (!strcmp(name, "sinh")) { *out = v_float(h_sinh(rt_num(x0))); return 1; }
    if (!strcmp(name, "cosh")) { *out = v_float(h_cosh(rt_num(x0))); return 1; }
    if (!strcmp(name, "tanh")) { *out = v_float(h_tanh(rt_num(x0))); return 1; }
    if (!strcmp(name, "asinh")) { *out = v_float(h_asinh(rt_num(x0))); return 1; }
    if (!strcmp(name, "acosh")) { *out = v_float(h_acosh(rt_num(x0))); return 1; }
    if (!strcmp(name, "atanh")) { *out = v_float(h_atanh(rt_num(x0))); return 1; }
                    if (!strcmp(name, "remainder")) { *out = v_float(h_remainder(rt_num(x0), rt_num(x1))); return 1; }
    if (!strcmp(name, "ldexp")) { *out = v_float(ldexp(rt_num(x0), (int)h_i64(x1))); return 1; }
    if (!strcmp(name, "modf")) { *out = h_math_modf(x0); return 1; }
    if (!strcmp(name, "frexp")) { *out = h_math_frexp(x0); return 1; }
    if (!strcmp(name, "nextafter")) { *out = v_float(h_nextafter(rt_num(x0), rt_num(x1))); return 1; }
    if (!strcmp(name, "ulp")) {
        double v = fabs(rt_num(x0));
        *out = v_float(v == 0.0 ? 4.9406564584124654e-324 : h_nextafter(v, 1e308) - v);
        return 1;
    }
    if (!strcmp(name, "log") && n >= 2) { *out = v_float(log(rt_num(x0)) / log(rt_num(x1))); return 1; }

    /* v5.17.6：这些名字原本是手工写在派发链里的，被 gen_builtin_dispatch.py 重新生成时
       整段抹掉（radians 就是这么丢的）。改登记在这里——rt_host_std 在生成标记之外，重生成不动它。 */
    if (!strcmp(name, "sin")) { *out = v_float(sin(rt_num(x0))); return 1; }
    if (!strcmp(name, "cos")) { *out = v_float(cos(rt_num(x0))); return 1; }
    if (!strcmp(name, "tan")) { *out = v_float(tan(rt_num(x0))); return 1; }
    if (!strcmp(name, "asin")) { *out = v_float(asin(rt_num(x0))); return 1; }
    if (!strcmp(name, "acos")) { *out = v_float(acos(rt_num(x0))); return 1; }
    if (!strcmp(name, "atan")) { *out = v_float(atan(rt_num(x0))); return 1; }
    if (!strcmp(name, "atan2")) { *out = v_float(atan2(rt_num(x0), rt_num(x1))); return 1; }
    if (!strcmp(name, "radians")) { *out = v_float(rt_num(x0) * 3.14159265358979323846 / 180.0); return 1; }
    if (!strcmp(name, "degrees")) { *out = v_float(rt_num(x0) * 180.0 / 3.14159265358979323846); return 1; }
    if (!strcmp(name, "pow")) { *out = v_float(pow(rt_num(x0), rt_num(x1))); return 1; }
    if (!strcmp(name, "sqrt")) { *out = v_float(sqrt(rt_num(x0))); return 1; }
    if (!strcmp(name, "log")) { *out = v_float(log(rt_num(x0))); return 1; }
    if (!strcmp(name, "log10")) { *out = v_float(log10(rt_num(x0))); return 1; }
    if (!strcmp(name, "exp")) { *out = v_float(exp(rt_num(x0))); return 1; }
    if (!strcmp(name, "randint")) { *out = rt_bi_randint(x0, x1); return 1; }
    if (!strcmp(name, "choice")) { *out = rt_bi_choice(x0); return 1; }
    if (!strcmp(name, "dumps")) { *out = rt_json_dumps(x0); return 1; }
    if (!strcmp(name, "getcwd")) { *out = rt_bi_getcwd(); return 1; }

    if (!strcmp(name, "random")) { *out = v_float(h_rand01()); return 1; }
    if (!strcmp(name, "uniform")) {
        double lo = rt_num(x0), hi = rt_num(x1);
        *out = v_float(lo + (hi - lo) * h_rand01());
        return 1;
    }
    if (!strcmp(name, "randrange")) { *out = h_rand_range(x0, x1, x2); return 1; }
    if (!strcmp(name, "sample")) { *out = h_rand_sample(x0, x1); return 1; }
    if (!strcmp(name, "choices")) { *out = h_rand_choices(x0, x1); return 1; }
    if (!strcmp(name, "gauss")) { *out = h_rand_gauss(x0, x1); return 1; }
    if (!strcmp(name, "triangular")) { *out = h_rand_triangular(x0, x1, x2); return 1; }
    if (!strcmp(name, "getrandbits")) { *out = h_rand_getrandbits(x0); return 1; }
    if (!strcmp(name, "expovariate")) {
        double lam = n >= 1 ? rt_num(x0) : 1.0;
        *out = v_float(-log(1.0 - h_rand01()) / lam);
        return 1;
    }
    if (!strcmp(name, "shuffle")) {
        if (h_isarr(x0)) {
            long long i, m = x0.a->n;
            for (i = m - 1; i > 0; i--) {
                long long j = (long long)(rand() % (i + 1));
                Val t = x0.a->items[i];
                x0.a->items[i] = x0.a->items[j];
                x0.a->items[j] = t;
            }
        }
        *out = v_null();
        return 1;
    }
    if (!strcmp(name, "seed")) {
        srand((unsigned)(n >= 1 ? h_i64(x0) : (long long)time(NULL)));
        *out = v_null();
        return 1;
    }

    if (!strcmp(name, "time")) { *out = v_float((double)time(NULL)); return 1; }
    if (!strcmp(name, "monotonic") || !strcmp(name, "perf_counter")) { *out = v_float(h_monotonic()); return 1; }
    if (!strcmp(name, "strftime")) { *out = h_time_strftime(x0, x1); return 1; }
    if (!strcmp(name, "ctime")) { *out = h_time_ctime(x0); return 1; }

    if (!strcmp(name, "chdir")) { *out = h_os_chdir(x0); return 1; }
    if (!strcmp(name, "listdir")) { *out = rt_filelist(x0.t == V_NULL ? v_str_lit(".") : x0); return 1; }
    if (!strcmp(name, "mkdir")) { *out = rt_filemkdir(x0); return 1; }
    if (!strcmp(name, "makedirs")) { *out = h_os_makedirs(x0); return 1; }
    if (!strcmp(name, "remove")) { *out = h_os_remove(x0); return 1; }
    if (!strcmp(name, "rmdir")) { *out = h_os_rmdir(x0); return 1; }
    if (!strcmp(name, "rename")) { *out = rt_filemv(x0, x1); return 1; }
    if (!strcmp(name, "getenv")) { *out = h_os_getenv(x0, x1); return 1; }

    if (!strcmp(name, "loads")) { *out = rt_json_decode(x0); return 1; }

    return 0;
}

/* os.path.* 与 datetime.* 都退化成 V_NULL 接收者（g_path / g_dt）。
   两边方法名不重叠（join/… 与 now/today/…），所以按名字分派是安全的。 */
static int rt_host_meth(const char *m, Val *a, int n, Val *out) {
    Val x0 = rt_ba(a, n, 0);
    if (!strcmp(m, "join")) { *out = h_path_join(a, n); return 1; }
    if (!strcmp(m, "basename")) { *out = h_path_basename(x0); return 1; }
    if (!strcmp(m, "dirname")) { *out = h_path_dirname(x0); return 1; }
    if (!strcmp(m, "splitext")) { *out = h_path_splitext(x0); return 1; }
    if (!strcmp(m, "normpath")) { *out = h_path_normpath(x0); return 1; }
    if (!strcmp(m, "abspath")) { *out = h_path_abspath(x0); return 1; }
    if (!strcmp(m, "isfile")) { *out = h_path_isfile(x0); return 1; }
    if (!strcmp(m, "isdir")) { *out = h_path_isdir(x0); return 1; }
    if (!strcmp(m, "getsize")) { *out = rt_filesize(x0); return 1; }
    if (!strcmp(m, "today")) { *out = v_float((double)time(NULL)); return 1; }
    if (!strcmp(m, "fromtimestamp")) { *out = v_float(rt_num(x0)); return 1; }
    if (!strcmp(m, "utcnow")) { *out = v_float((double)time(NULL)); return 1; }
    return 0;
}

static void rt_host_init2(void) {
    g_tau = v_float(6.28318530717958647692);
    g_inf = v_float(HUGE_VAL);
    g_nan = v_float(h_nan());
    g_ascii_uppercase = v_str_lit("ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    g_ascii_letters = v_str_lit("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ");
    g_digits = v_str_lit("0123456789");
    g_hexdigits = v_str_lit("0123456789abcdefABCDEF");
    g_octdigits = v_str_lit("01234567");
    g_punctuation = v_str_lit("!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~");
    g_printable = v_str_lit("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                            "!\"#$%&'()*+,-./:;<=>?@[\\]^_`{|}~ \t\n\r\v\f");
    g_whitespace = v_str_lit(" \t\n\r\v\f");
    g_sep = v_str_lit(h_sep_c());
    g_linesep = v_str_lit(h_sep_c()[0] == '\\' ? "\r\n" : "\n");
    g_pathsep = v_str_lit(h_sep_c()[0] == '\\' ? ";" : ":");
#ifdef _WIN32
    g_name = v_str_lit("nt");
    g_platform = v_str_lit("win32");
#else
    g_name = v_str_lit("posix");
    g_platform = v_str_lit("linux");
#endif
    g_maxsize = v_int(9223372036854775807LL);
    g_path = v_null();
}
static Val c_mi_eol(Val, Val);
static Val c_is_digit(Val);
static Val c_is_alpha(Val);
static Val c_top_ind();
static Val c_pop_ind();
static Val c_push_ind(Val);
static Val c_top_sw();
static Val c_push_sw(Val);
static Val c_pop_sw();
static Val c_add_func(Val, Val);
static Val c_is_func(Val);
static Val c_param_idx(Val);
static Val c_gf_take();
static Val c_go_take();
static Val c_gf_add(Val);
static Val c_gf_restore(Val);
static Val c_gout_add(Val);
static Val c_gf_len();
static Val c_out(Val);
static Val c_mi_decls_of(Val);
static Val c_cap_index(Val);
static Val c_bo_seq(Val, Val, Val, Val, Val, Val);
static Val c_env_ptrs(Val);
static Val c_env_ptrs2(Val, Val);
static Val c_env_count(Val);
static Val c_call_expr(Val, Val, Val);
static Val c_bi_expr(Val, Val, Val);
static Val c_bi_expr0(Val, Val, Val);
static Val c_var_ref(Val);
static Val c_lv_ref(Val);
static Val c_list_at(Val, Val);
static Val c_mi_rtrim(Val);
static Val c_mi_has_brace_style(Val);
static Val c_mi_lead(Val);
static Val c_mi_brace_to_indent(Val);
static Val c_is_digit_b(Val);
static Val c_is_alpha_b(Val);
static Val c_scan();
static Val c_expect_op(Val);
static Val c_mi_skip_angle();
static Val c_mi_skip_annot();
static Val c_mi_skip_ret();
static Val c_esc_str(Val);
static Val c_mi_skip_layout();
static Val c_mi_lambda();
static Val c_parse_primary0();
static Val c_parse_primary();
static Val c_parse_unary();
static Val c_parse_mul();
static Val c_parse_add();
static Val c_parse_cmp();
static Val c_parse_not();
static Val c_parse_and();
static Val c_parse_or();
static Val c_mi_has_cn_decl(Val);
static Val c_mi_cnmap(Val);
static Val c_mi_interp(Val);
static Val c_mi_wordchar(Val);
static Val c_mi_has_bare_space(Val);
static Val c_mi_bare_colon(Val);
static Val c_mi_expr_start(Val);
static Val c_mi_interp_bad(Val);
static Val c_mi_interp_parts(Val);
static Val c_mi_pipe_call(Val, Val, Val);
static Val c_parse_pipe();
static Val c_parse_expr();
static Val c_add_var(Val);
static Val c_mi_atrim(Val);
static Val c_mi_aisreg(Val);
static Val c_mi_areg(Val);
static Val c_mi_rex(Val, Val);
static Val c_mi_mrm(Val, Val, Val);
static Val c_mi_ind(Val);
static Val c_mi_mrm_ind(Val, Val);
static Val c_mi_len_ind(Val);
static Val c_mi_ax_kind(Val);
static Val c_mi_aregnum(Val);
static Val c_mi_ax_slot(Val);
static Val c_mi_p1(Val);
static Val c_mi_p32(Val);
static Val c_mi_p64(Val);
static Val c_mi_ax_parse(Val);
static Val c_mi_ax_len();
static Val c_mi_ax_rel(Val);
static Val c_mi_ax_emit();
static Val c_mi_ax_bad(Val);
static Val c_mi_ax_lines(Val, Val);
static Val c_gen_asm();
static Val c_fl_isdigit(Val);
static Val c_fl_isid(Val);
static Val c_fl_trim(Val);
static Val c_fl_name_at(Val, Val);
static Val c_fl_split2(Val);
static Val c_fl_split3(Val);
static Val c_fl_at(Val, Val);
static Val c_fl_isnum(Val);
static Val c_fl_operand(Val);
static Val c_fl_stmt(Val);
static Val c_fl_cond(Val);
static Val c_fl_name2(Val);
static Val c_fl_acc(Val);
static Val c_fl_isvar(Val);
static Val c_fl_side(Val);
static Val c_fl_addvar(Val, Val);
static Val c_fl_prog(Val);
static Val c_fl_prog_vars(Val, Val);
static Val c_fl_dropvar(Val, Val);
static Val c_fl_guard(Val);
static Val c_fl_hoist(Val);
static Val c_fl_writeback(Val);
static Val c_fl_syncall_of(Val);
static Val c_fl_refresh_of(Val);
static Val c_fl_emit(Val);
static Val c_fl_range_head(Val);
static Val c_fl_hasC(Val);
static Val c_fl_keepL(Val);
static Val c_fl_addG(Val, Val);
static Val c_fl_build_for(Val, Val, Val, Val);
static Val c_fl_build_rep(Val, Val);
static Val c_fl_rep(Val, Val, Val);
static Val c_rw_ws(Val);
static Val c_rw_head(Val, Val);
static Val c_rw_eat(Val, Val);
static Val c_rw_name(Val);
static Val c_rw_put(Val);
static Val c_rw_var(Val);
static Val c_rw_expr(Val);
static Val c_rw_cond(Val);
static Val c_rw_loop(Val);
static Val c_rw_loop2(Val);
static Val c_rw_skipbr(Val);
static Val c_rw_skipp(Val);
static Val c_rw_fastblk(Val);
static Val c_rw_verb(Val);
static Val c_rw_pv(Val);
static Val c_rw_if(Val);
static Val c_rw_ret(Val);
static Val c_rw_ban(Val);
static Val c_rw_sync(Val);
static Val c_rw_syncall();
static Val c_rw_refresh();
static Val c_rw_generic(Val);
static Val c_rw_tboxname(Val);
static Val c_rw_bannew(Val, Val);
static Val c_rw_stmt(Val);
static Val c_rw_stmt1(Val);
static Val c_rw_block(Val);
static Val c_rw_top(Val);
static Val c_rw_hitsafe();
static Val c_fl_rw1(Val, Val, Val);
static Val c_fl_rw(Val, Val, Val);
static Val c_fl_cndx(Val);
static Val c_fl_build_if(Val, Val);
static Val c_fl_build_ifor(Val, Val, Val, Val);
static Val c_fl_build_irep(Val, Val);
static Val c_fl_build(Val, Val);
static Val c_gen_block();
static Val c_gen_block2();
static Val c_mi_kv_get(Val, Val);
static Val c_mi_cls_has_m(Val, Val);
static Val c_gen_interface();
static Val c_mi_is_declared(Val);
static Val c_ann_is_float(Val);
static Val c_gen_stmt();
static Val c_next_arg();
static Val c_mi_is_word(Val);
static Val c_mi_replace_word(Val, Val, Val);
static Val c_mi_trim(Val);
static Val c_mi_dir_of(Val);
static Val c_mi_sanitize(Val);
static Val c_mi_replace_dots(Val);
static Val c_mi_strip_header(Val);
static Val c_mi_strip_export(Val);
static Val c_mi_ident_list(Val);
static Val c_mi_syms_merge(Val, Val);
static Val c_mi_export_symbols(Val);
static Val c_mi_ctype(Val);
static Val c_mi_toval(Val, Val);
static Val c_mi_fromval(Val, Val);
static Val c_mi_export_defs(Val);
static Val c_mi_wrap_one(Val, Val, Val);
static Val c_mi_lib_wrap(Val);
static Val c_mi_decl_symbols(Val);
static Val c_mi_mangle_symbols(Val, Val, Val);
static Val c_mi_attrs_of(Val, Val);
static Val c_mi_indent_of(Val);
static Val c_mi_split_import(Val);
static Val c_mi_line_at(Val);
static Val c_mi_src_line(Val);
static Val c_mi_split_from(Val);
static Val c_mi_prefix_of(Val);
static Val c_mi_read_module(Val, Val);
static Val c_mi_bind_from(Val, Val, Val);
static Val c_mi_bind_module_imports(Val, Val);
static Val c_mi_replace_all(Val, Val, Val);
static Val c_mi_apply_drops(Val, Val);
static Val c_mi_defnames(Val);
static Val c_mi_demote_dups(Val, Val, Val);
static Val c_mi_inline_body(Val);
static Val c_mi_preregister(Val);
static Val c_mi_expand_imports(Val, Val);
static Val c_cc_cmd(Val, Val, Val);
static Fn fob_c_mi_eol;
static Fn fob_c_is_digit;
static Fn fob_c_is_alpha;
static Fn fob_c_top_ind;
static Fn fob_c_pop_ind;
static Fn fob_c_push_ind;
static Fn fob_c_top_sw;
static Fn fob_c_push_sw;
static Fn fob_c_pop_sw;
static Fn fob_c_add_func;
static Fn fob_c_is_func;
static Fn fob_c_param_idx;
static Fn fob_c_gf_take;
static Fn fob_c_go_take;
static Fn fob_c_gf_add;
static Fn fob_c_gf_restore;
static Fn fob_c_gout_add;
static Fn fob_c_gf_len;
static Fn fob_c_out;
static Fn fob_c_mi_decls_of;
static Fn fob_c_cap_index;
static Fn fob_c_bo_seq;
static Fn fob_c_env_ptrs;
static Fn fob_c_env_ptrs2;
static Fn fob_c_env_count;
static Fn fob_c_call_expr;
static Fn fob_c_bi_expr;
static Fn fob_c_bi_expr0;
static Fn fob_c_var_ref;
static Fn fob_c_lv_ref;
static Fn fob_c_list_at;
static Fn fob_c_mi_rtrim;
static Fn fob_c_mi_has_brace_style;
static Fn fob_c_mi_lead;
static Fn fob_c_mi_brace_to_indent;
static Fn fob_c_is_digit_b;
static Fn fob_c_is_alpha_b;
static Fn fob_c_scan;
static Fn fob_c_expect_op;
static Fn fob_c_mi_skip_angle;
static Fn fob_c_mi_skip_annot;
static Fn fob_c_mi_skip_ret;
static Fn fob_c_esc_str;
static Fn fob_c_mi_skip_layout;
static Fn fob_c_mi_lambda;
static Fn fob_c_parse_primary0;
static Fn fob_c_parse_primary;
static Fn fob_c_parse_unary;
static Fn fob_c_parse_mul;
static Fn fob_c_parse_add;
static Fn fob_c_parse_cmp;
static Fn fob_c_parse_not;
static Fn fob_c_parse_and;
static Fn fob_c_parse_or;
static Fn fob_c_mi_has_cn_decl;
static Fn fob_c_mi_cnmap;
static Fn fob_c_mi_interp;
static Fn fob_c_mi_wordchar;
static Fn fob_c_mi_has_bare_space;
static Fn fob_c_mi_bare_colon;
static Fn fob_c_mi_expr_start;
static Fn fob_c_mi_interp_bad;
static Fn fob_c_mi_interp_parts;
static Fn fob_c_mi_pipe_call;
static Fn fob_c_parse_pipe;
static Fn fob_c_parse_expr;
static Fn fob_c_add_var;
static Fn fob_c_mi_atrim;
static Fn fob_c_mi_aisreg;
static Fn fob_c_mi_areg;
static Fn fob_c_mi_rex;
static Fn fob_c_mi_mrm;
static Fn fob_c_mi_ind;
static Fn fob_c_mi_mrm_ind;
static Fn fob_c_mi_len_ind;
static Fn fob_c_mi_ax_kind;
static Fn fob_c_mi_aregnum;
static Fn fob_c_mi_ax_slot;
static Fn fob_c_mi_p1;
static Fn fob_c_mi_p32;
static Fn fob_c_mi_p64;
static Fn fob_c_mi_ax_parse;
static Fn fob_c_mi_ax_len;
static Fn fob_c_mi_ax_rel;
static Fn fob_c_mi_ax_emit;
static Fn fob_c_mi_ax_bad;
static Fn fob_c_mi_ax_lines;
static Fn fob_c_gen_asm;
static Fn fob_c_fl_isdigit;
static Fn fob_c_fl_isid;
static Fn fob_c_fl_trim;
static Fn fob_c_fl_name_at;
static Fn fob_c_fl_split2;
static Fn fob_c_fl_split3;
static Fn fob_c_fl_at;
static Fn fob_c_fl_isnum;
static Fn fob_c_fl_operand;
static Fn fob_c_fl_stmt;
static Fn fob_c_fl_cond;
static Fn fob_c_fl_name2;
static Fn fob_c_fl_acc;
static Fn fob_c_fl_isvar;
static Fn fob_c_fl_side;
static Fn fob_c_fl_addvar;
static Fn fob_c_fl_prog;
static Fn fob_c_fl_prog_vars;
static Fn fob_c_fl_dropvar;
static Fn fob_c_fl_guard;
static Fn fob_c_fl_hoist;
static Fn fob_c_fl_writeback;
static Fn fob_c_fl_syncall_of;
static Fn fob_c_fl_refresh_of;
static Fn fob_c_fl_emit;
static Fn fob_c_fl_range_head;
static Fn fob_c_fl_hasC;
static Fn fob_c_fl_keepL;
static Fn fob_c_fl_addG;
static Fn fob_c_fl_build_for;
static Fn fob_c_fl_build_rep;
static Fn fob_c_fl_rep;
static Fn fob_c_rw_ws;
static Fn fob_c_rw_head;
static Fn fob_c_rw_eat;
static Fn fob_c_rw_name;
static Fn fob_c_rw_put;
static Fn fob_c_rw_var;
static Fn fob_c_rw_expr;
static Fn fob_c_rw_cond;
static Fn fob_c_rw_loop;
static Fn fob_c_rw_loop2;
static Fn fob_c_rw_skipbr;
static Fn fob_c_rw_skipp;
static Fn fob_c_rw_fastblk;
static Fn fob_c_rw_verb;
static Fn fob_c_rw_pv;
static Fn fob_c_rw_if;
static Fn fob_c_rw_ret;
static Fn fob_c_rw_ban;
static Fn fob_c_rw_sync;
static Fn fob_c_rw_syncall;
static Fn fob_c_rw_refresh;
static Fn fob_c_rw_generic;
static Fn fob_c_rw_tboxname;
static Fn fob_c_rw_bannew;
static Fn fob_c_rw_stmt;
static Fn fob_c_rw_stmt1;
static Fn fob_c_rw_block;
static Fn fob_c_rw_top;
static Fn fob_c_rw_hitsafe;
static Fn fob_c_fl_rw1;
static Fn fob_c_fl_rw;
static Fn fob_c_fl_cndx;
static Fn fob_c_fl_build_if;
static Fn fob_c_fl_build_ifor;
static Fn fob_c_fl_build_irep;
static Fn fob_c_fl_build;
static Fn fob_c_gen_block;
static Fn fob_c_gen_block2;
static Fn fob_c_mi_kv_get;
static Fn fob_c_mi_cls_has_m;
static Fn fob_c_gen_interface;
static Fn fob_c_mi_is_declared;
static Fn fob_c_ann_is_float;
static Fn fob_c_gen_stmt;
static Fn fob_c_next_arg;
static Fn fob_c_mi_is_word;
static Fn fob_c_mi_replace_word;
static Fn fob_c_mi_trim;
static Fn fob_c_mi_dir_of;
static Fn fob_c_mi_sanitize;
static Fn fob_c_mi_replace_dots;
static Fn fob_c_mi_strip_header;
static Fn fob_c_mi_strip_export;
static Fn fob_c_mi_ident_list;
static Fn fob_c_mi_syms_merge;
static Fn fob_c_mi_export_symbols;
static Fn fob_c_mi_ctype;
static Fn fob_c_mi_toval;
static Fn fob_c_mi_fromval;
static Fn fob_c_mi_export_defs;
static Fn fob_c_mi_wrap_one;
static Fn fob_c_mi_lib_wrap;
static Fn fob_c_mi_decl_symbols;
static Fn fob_c_mi_mangle_symbols;
static Fn fob_c_mi_attrs_of;
static Fn fob_c_mi_indent_of;
static Fn fob_c_mi_split_import;
static Fn fob_c_mi_line_at;
static Fn fob_c_mi_src_line;
static Fn fob_c_mi_split_from;
static Fn fob_c_mi_prefix_of;
static Fn fob_c_mi_read_module;
static Fn fob_c_mi_bind_from;
static Fn fob_c_mi_bind_module_imports;
static Fn fob_c_mi_replace_all;
static Fn fob_c_mi_apply_drops;
static Fn fob_c_mi_defnames;
static Fn fob_c_mi_demote_dups;
static Fn fob_c_mi_inline_body;
static Fn fob_c_mi_preregister;
static Fn fob_c_mi_expand_imports;
static Fn fob_c_cc_cmd;
Val g_gsrc;
Val g_gsrcn;
Val g_gpos;
Val g_gname;
Val g_gtok;
Val g_gtype;
Val g_gvars;
Val g_gfuncs2;
Val g_ginfunc;
Val g_glocals;
Val g_ganns;
Val g_gconsts;
Val g_gindstack;
Val g_g_swinds;
Val g_gprev_nl;
Val g_gnl_seen;
Val g_gtok_nl;
Val g_gpdepth;
Val g_gline_cpos;
Val g_gline_cline;
Val g_gfail;
Val g_grc;
Val g_gwith_n;
Val g_gded_pending;
Val g_gminlined;
Val g_gded_target;
Val g_gcur_cls;
Val g_gsuper_pending;
Val g_gcn;
Val g_gcntbl;
Val g_gbdepth;
Val g_gexprpos;
Val g_gexprd;
Val g_gassign_kind;
Val g_gassign_name;
Val g_gassign_base;
Val g_gargseq;
Val g_gassign_prop;
Val g_gassign_idx;
Val g_gparams;
Val g_gmethod;
Val g_gassign_raw;
Val g_genum_types;
Val g_gclosure;
Val g_gdecls;
Val g_gdeclared;
Val g_gtmp;
Val g_grwp;
Val g_grwok;
Val g_grwout;
Val g_grwvs;
Val g_grwiv;
Val g_grwtiv;
Val g_grwban;
Val g_grwsafe;
Val g_grwall;
Val g_grwsync;
Val g_grwivok;
Val g_grwcall;
Val g_grwrawif;
Val g_gexpdefs;
Val g_glib;
Val g_glibhdr;
Val g_gcaps;
Val g_gclos_seq;
Val g_gclosure_depth;
Val g_gcalln;
Val g_gbo;
Val g_gifs;
Val g_gifm;
Val g_gclsm;
Val g_gclsb;
Val g_gabs;
Val g_gnextabs;
Val g_ga_slots;
Val g_ga_nslot;
Val g_ga_vars;
Val g_ga_written;
Val g_ga_buf;
Val g_ga_labels;
Val g_ga_pos;
Val g_ga_il;
Val g_ga_op;
Val g_ga_k1;
Val g_ga_o1;
Val g_ga_k2;
Val g_ga_o2;
Val g_gargs;
Val g_gt2;
Val g_gp2;
Val g_gmid;
Val g_gmdemote;
Val g_gm;
Val g_cargs;
Val g_ca;
Val g_gmode;
Val g_gscript;
Val g_goutname;
Val g_gextra;
Val g_gexedir;
Val g_gk;
Val g_gc;
Val g_glast;
Val g_ghome;
Val g_src;
Val g_graw;
Val g_sidef;
Val g_stamp;
Val g_nlp0;
Val g_nlpos;
Val g_cldepth;
Val g_fname;
Val g_np;
Val g_rt;
Val g_ccode;
Val g_proto;
Val g_i2;
Val g_f1;
Val g_fcnt;
Val g_curname;
Val g_curnp;
Val g_c2;
Val g_ps;
Val g_j2;
Val g_i;
Val g_vn;
Val g_c;
Val g_rsrc;
Val g_rexe;
Val g_rst;
Val g_rhit;
Val g_rrc;
Val g_rrun;
Val g_gtccout;
Val g_htxt;
Val g_dllout;
Val g_lrc;
Val g_hname;
Val g_rc;
Val g_rc2;
static Val c_mi_eol(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_from = rt_box_new(p1);
Val *l_p = NULL;
l_p = rt_box_new(rt_strfind((*l_s), v_str_lit("\n"), (*l_from)));
if (rt_truth(rt_cmp((*l_p), v_int(0), "<"))) {
return rt_len((*l_s));
}
return (*l_p);
return v_null();
}
static Val wrap_c_mi_eol(void *env, Val *args) { (void)env; (void)args; return c_mi_eol(args[0], args[1]); }
static Fn fob_c_mi_eol = {wrap_c_mi_eol, 0, 0, 2, "mi_eol"};
static Val c_is_digit(Val p0) {
Val *l_c = rt_box_new(p0);
if (rt_truth(({ Val _an1 = (rt_cmp((*l_c), v_str_lit("0"), ">=")); rt_truth(_an1) ? (rt_cmp((*l_c), v_str_lit("9"), "<=")) : _an1; }))) {
return v_bool(1);
}
return v_bool(0);
return v_null();
}
static Val wrap_c_is_digit(void *env, Val *args) { (void)env; (void)args; return c_is_digit(args[0]); }
static Fn fob_c_is_digit = {wrap_c_is_digit, 0, 0, 1, "is_digit"};
static Val c_is_alpha(Val p0) {
Val *l_c = rt_box_new(p0);
if (rt_truth(({ Val _an2 = (rt_cmp((*l_c), v_str_lit("a"), ">=")); rt_truth(_an2) ? (rt_cmp((*l_c), v_str_lit("z"), "<=")) : _an2; }))) {
return v_bool(1);
}
if (rt_truth(({ Val _an3 = (rt_cmp((*l_c), v_str_lit("A"), ">=")); rt_truth(_an3) ? (rt_cmp((*l_c), v_str_lit("Z"), "<=")) : _an3; }))) {
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_c), v_str_lit("_"), "=="))) {
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_c), v_str_lit("~"), ">"))) {
return v_bool(1);
}
return v_bool(0);
return v_null();
}
static Val wrap_c_is_alpha(void *env, Val *args) { (void)env; (void)args; return c_is_alpha(args[0]); }
static Fn fob_c_is_alpha = {wrap_c_is_alpha, 0, 0, 1, "is_alpha"};
static Val c_top_ind() {
Val *l_s = NULL;
Val *l_last = NULL;
Val *l_prev = NULL;
Val *l_i = NULL;
l_s = rt_box_new(g_gindstack);
l_last = rt_box_new(rt_neg(v_int(1)));
l_prev = rt_box_new(rt_neg(v_int(1)));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
(*l_prev) = (*l_last);
(*l_last) = (*l_i);
}
(*l_i) = rt_add((*l_i), v_int(1));
}
if (rt_truth(rt_cmp((*l_prev), v_int(0), "<"))) {
return v_int(0);
}
return rt_to_num(rt_strcut((*l_s), rt_add((*l_prev), v_int(1)), (*l_last)));
return v_null();
}
static Val wrap_c_top_ind(void *env, Val *args) { (void)env; (void)args; return c_top_ind(); }
static Fn fob_c_top_ind = {wrap_c_top_ind, 0, 0, 0, "top_ind"};
static Val c_pop_ind() {
Val *l_s = NULL;
Val *l_last = NULL;
Val *l_prev = NULL;
Val *l_i = NULL;
l_s = rt_box_new(g_gindstack);
l_last = rt_box_new(rt_neg(v_int(1)));
l_prev = rt_box_new(rt_neg(v_int(1)));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
(*l_prev) = (*l_last);
(*l_last) = (*l_i);
}
(*l_i) = rt_add((*l_i), v_int(1));
}
if (rt_truth(rt_cmp((*l_last), v_int(0), "<"))) {
g_gindstack = v_str_lit("");
}
else {
if (rt_truth(rt_cmp((*l_prev), v_int(0), "<"))) {
g_gindstack = v_str_lit("");
}
else {
g_gindstack = rt_strcut((*l_s), v_int(0), rt_add((*l_prev), v_int(1)));
}
}
return v_bool(1);
return v_null();
}
static Val wrap_c_pop_ind(void *env, Val *args) { (void)env; (void)args; return c_pop_ind(); }
static Fn fob_c_pop_ind = {wrap_c_pop_ind, 0, 0, 0, "pop_ind"};
static Val c_push_ind(Val p0) {
Val *l_ind = rt_box_new(p0);
g_gindstack = rt_add(rt_add(g_gindstack, rt_tostr((*l_ind))), v_str_lit("|"));
return v_bool(1);
return v_null();
}
static Val wrap_c_push_ind(void *env, Val *args) { (void)env; (void)args; return c_push_ind(args[0]); }
static Fn fob_c_push_ind = {wrap_c_push_ind, 0, 0, 1, "push_ind"};
static Val c_top_sw() {
Val *l_s = NULL;
Val *l_last = NULL;
Val *l_prev = NULL;
Val *l_i = NULL;
l_s = rt_box_new(g_g_swinds);
l_last = rt_box_new(rt_neg(v_int(1)));
l_prev = rt_box_new(rt_neg(v_int(1)));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
(*l_prev) = (*l_last);
(*l_last) = (*l_i);
}
(*l_i) = rt_add((*l_i), v_int(1));
}
if (rt_truth(rt_cmp((*l_last), v_int(0), "<"))) {
return v_int(0);
}
if (rt_truth(rt_cmp((*l_prev), v_int(0), "<"))) {
return rt_to_num(rt_strcut((*l_s), v_int(0), (*l_last)));
}
return rt_to_num(rt_strcut((*l_s), rt_add((*l_prev), v_int(1)), (*l_last)));
return v_null();
}
static Val wrap_c_top_sw(void *env, Val *args) { (void)env; (void)args; return c_top_sw(); }
static Fn fob_c_top_sw = {wrap_c_top_sw, 0, 0, 0, "top_sw"};
static Val c_push_sw(Val p0) {
Val *l_ind = rt_box_new(p0);
g_g_swinds = rt_add(rt_add(g_g_swinds, rt_tostr((*l_ind))), v_str_lit("|"));
return v_bool(1);
return v_null();
}
static Val wrap_c_push_sw(void *env, Val *args) { (void)env; (void)args; return c_push_sw(args[0]); }
static Fn fob_c_push_sw = {wrap_c_push_sw, 0, 0, 1, "push_sw"};
static Val c_pop_sw() {
Val *l_v = NULL;
Val *l_s = NULL;
Val *l_last = NULL;
Val *l_prev = NULL;
Val *l_i = NULL;
l_v = rt_box_new(({ rt_trace_push("top_sw", 193); Val _tr = c_top_sw(); rt_trace_pop(); _tr; }));
l_s = rt_box_new(g_g_swinds);
l_last = rt_box_new(rt_neg(v_int(1)));
l_prev = rt_box_new(rt_neg(v_int(1)));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
(*l_prev) = (*l_last);
(*l_last) = (*l_i);
}
(*l_i) = rt_add((*l_i), v_int(1));
}
if (rt_truth(rt_cmp((*l_prev), v_int(0), "<"))) {
g_g_swinds = v_str_lit("");
}
else {
g_g_swinds = rt_strcut((*l_s), v_int(0), rt_add((*l_prev), v_int(1)));
}
return (*l_v);
return v_null();
}
static Val wrap_c_pop_sw(void *env, Val *args) { (void)env; (void)args; return c_pop_sw(); }
static Fn fob_c_pop_sw = {wrap_c_pop_sw, 0, 0, 0, "pop_sw"};
static Val c_add_func(Val p0, Val p1) {
Val *l_name = rt_box_new(p0);
Val *l_np = rt_box_new(p1);
if (rt_truth(({ Val _bo1 = rt_strfind(rt_add(v_str_lit(";"), g_gfuncs2), rt_add(rt_add(v_str_lit(";"), (*l_name)), v_str_lit(";")), v_int(0)); Val _bo2 = v_int(0); rt_cmp(_bo1, _bo2, "<"); }))) {
g_gfuncs2 = rt_add(rt_add(rt_add(rt_add(g_gfuncs2, (*l_name)), v_str_lit(";")), rt_tostr((*l_np))), v_str_lit(";"));
}
return v_bool(1);
return v_null();
}
static Val wrap_c_add_func(void *env, Val *args) { (void)env; (void)args; return c_add_func(args[0], args[1]); }
static Fn fob_c_add_func = {wrap_c_add_func, 0, 0, 2, "add_func"};
static Val c_is_func(Val p0) {
Val *l_name = rt_box_new(p0);
if (rt_truth(({ Val _bo3 = rt_strfind(rt_add(v_str_lit(";"), g_gfuncs2), rt_add(rt_add(v_str_lit(";"), (*l_name)), v_str_lit(";")), v_int(0)); Val _bo4 = v_int(0); rt_cmp(_bo3, _bo4, ">="); }))) {
return v_bool(1);
}
return v_bool(0);
return v_null();
}
static Val wrap_c_is_func(void *env, Val *args) { (void)env; (void)args; return c_is_func(args[0]); }
static Fn fob_c_is_func = {wrap_c_is_func, 0, 0, 1, "is_func"};
static Val c_param_idx(Val p0) {
Val *l_t = rt_box_new(p0);
Val *l_s = NULL;
Val *l_k = NULL;
Val *l_cur = NULL;
Val *l_i = NULL;
l_s = rt_box_new(g_gparams);
l_k = rt_box_new(v_int(0));
l_cur = rt_box_new(v_str_lit(""));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit(";"), "=="))) {
if (rt_truth(rt_cmp((*l_cur), (*l_t), "=="))) {
return (*l_k);
}
(*l_k) = rt_add((*l_k), v_int(1));
(*l_cur) = v_str_lit("");
}
else {
(*l_cur) = rt_add((*l_cur), rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return rt_neg(v_int(1));
return v_null();
}
static Val wrap_c_param_idx(void *env, Val *args) { (void)env; (void)args; return c_param_idx(args[0]); }
static Fn fob_c_param_idx = {wrap_c_param_idx, 0, 0, 1, "param_idx"};
static Val c_gf_take() {
return v_str_lit("");
return v_null();
}
static Val wrap_c_gf_take(void *env, Val *args) { (void)env; (void)args; return c_gf_take(); }
static Fn fob_c_gf_take = {wrap_c_gf_take, 0, 0, 0, "gf_take"};
static Val c_go_take() {
return v_str_lit("");
return v_null();
}
static Val wrap_c_go_take(void *env, Val *args) { (void)env; (void)args; return c_go_take(); }
static Fn fob_c_go_take = {wrap_c_go_take, 0, 0, 0, "go_take"};
static Val c_gf_add(Val p0) {
Val *l_x = rt_box_new(p0);
rt_sbadd(v_int(0), (*l_x));
return v_bool(1);
return v_null();
}
static Val wrap_c_gf_add(void *env, Val *args) { (void)env; (void)args; return c_gf_add(args[0]); }
static Fn fob_c_gf_add = {wrap_c_gf_add, 0, 0, 1, "gf_add"};
static Val c_gf_restore(Val p0) {
Val *l_x = rt_box_new(p0);
rt_sbset(v_int(0), (*l_x));
return v_bool(1);
return v_null();
}
static Val wrap_c_gf_restore(void *env, Val *args) { (void)env; (void)args; return c_gf_restore(args[0]); }
static Fn fob_c_gf_restore = {wrap_c_gf_restore, 0, 0, 1, "gf_restore"};
static Val c_gout_add(Val p0) {
Val *l_x = rt_box_new(p0);
rt_sbadd(v_int(1), (*l_x));
return v_bool(1);
return v_null();
}
static Val wrap_c_gout_add(void *env, Val *args) { (void)env; (void)args; return c_gout_add(args[0]); }
static Fn fob_c_gout_add = {wrap_c_gout_add, 0, 0, 1, "gout_add"};
static Val c_gf_len() {
return rt_sblen(v_int(0));
return v_null();
}
static Val wrap_c_gf_len(void *env, Val *args) { (void)env; (void)args; return c_gf_len(); }
static Fn fob_c_gf_len = {wrap_c_gf_len, 0, 0, 0, "gf_len"};
static Val c_out(Val p0) {
Val *l_s = rt_box_new(p0);
if (rt_truth(g_ginfunc)) {
rt_sbadd(v_int(0), (*l_s));
}
else {
rt_sbadd(v_int(1), (*l_s));
}
return v_bool(1);
return v_null();
}
static Val wrap_c_out(void *env, Val *args) { (void)env; (void)args; return c_out(args[0]); }
static Fn fob_c_out = {wrap_c_out, 0, 0, 1, "out"};
static Val c_mi_decls_of(Val p0) {
Val *l_names = rt_box_new(p0);
Val *l_res = NULL;
Val *l_cur = NULL;
Val *l_seen = NULL;
Val *l_k = NULL;
Val *l_n = NULL;
Val *l_ch = NULL;
l_res = rt_box_new(v_str_lit(""));
l_cur = rt_box_new(v_str_lit(""));
l_seen = rt_box_new(v_str_lit("|"));
l_k = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_names)));
while (rt_truth(rt_cmp((*l_k), (*l_n), "<="))) {
l_ch = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_k), (*l_n), "<"))) {
(*l_ch) = rt_strcut((*l_names), (*l_k), rt_add((*l_k), v_int(1)));
}
if (rt_truth(({ Val _or4 = (rt_cmp((*l_ch), v_str_lit("|"), "==")); rt_truth(_or4) ? _or4 : (rt_cmp((*l_k), (*l_n), "==")); }))) {
if (rt_truth(({ Val _an5 = (rt_cmp(rt_len((*l_cur)), v_int(0), ">")); rt_truth(_an5) ? (({ Val _bo5 = rt_list_has((*l_seen), (*l_cur)); Val _bo6 = v_int(0); rt_cmp(_bo5, _bo6, "=="); })) : _an5; }))) {
(*l_res) = rt_add(rt_add(rt_add((*l_res), v_str_lit("Val *l_")), (*l_cur)), v_str_lit(" = NULL;\n"));
(*l_seen) = rt_add(rt_add((*l_seen), (*l_cur)), v_str_lit("|"));
}
(*l_cur) = v_str_lit("");
}
else {
(*l_cur) = rt_add((*l_cur), (*l_ch));
}
(*l_k) = rt_add((*l_k), v_int(1));
}
return (*l_res);
return v_null();
}
static Val wrap_c_mi_decls_of(void *env, Val *args) { (void)env; (void)args; return c_mi_decls_of(args[0]); }
static Fn fob_c_mi_decls_of = {wrap_c_mi_decls_of, 0, 0, 1, "mi_decls_of"};
static Val c_cap_index(Val p0) {
Val *l_name = rt_box_new(p0);
Val *l_idx = NULL;
Val *l_cur = NULL;
Val *l_i = NULL;
l_idx = rt_box_new(v_int(0));
l_cur = rt_box_new(v_str_lit(""));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), rt_len(g_gcaps), "<"))) {
if (rt_truth(rt_cmp(rt_strcut(g_gcaps, (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
if (rt_truth(rt_cmp((*l_cur), (*l_name), "=="))) {
return (*l_idx);
}
(*l_idx) = rt_add((*l_idx), v_int(1));
(*l_cur) = v_str_lit("");
}
else {
(*l_cur) = rt_add((*l_cur), rt_strcut(g_gcaps, (*l_i), rt_add((*l_i), v_int(1))));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return rt_neg(v_int(1));
return v_null();
}
static Val wrap_c_cap_index(void *env, Val *args) { (void)env; (void)args; return c_cap_index(args[0]); }
static Fn fob_c_cap_index = {wrap_c_cap_index, 0, 0, 1, "cap_index"};
static Val c_bo_seq(Val p0, Val p1, Val p2, Val p3, Val p4, Val p5) {
Val *l_l = rt_box_new(p0);
Val *l_lc = rt_box_new(p1);
Val *l_r = rt_box_new(p2);
Val *l_rc = rt_box_new(p3);
Val *l_kind = rt_box_new(p4);
Val *l_extra = rt_box_new(p5);
Val *l_seqd = NULL;
Val *l_sl = NULL;
Val *l_sr = NULL;
Val *l_head = NULL;
Val *l_t1 = NULL;
Val *l_t2 = NULL;
Val *l_core = NULL;
l_seqd = rt_box_new(({ Val _or6 = ((*l_lc)); rt_truth(_or6) ? _or6 : ((*l_rc)); }));
l_sl = rt_box_new((*l_l));
l_sr = rt_box_new((*l_r));
l_head = rt_box_new(v_str_lit(""));
if (rt_truth((*l_seqd))) {
g_gbo = rt_add(g_gbo, v_int(1));
l_t1 = rt_box_new(rt_add(v_str_lit("_bo"), rt_tostr(g_gbo)));
g_gbo = rt_add(g_gbo, v_int(1));
l_t2 = rt_box_new(rt_add(v_str_lit("_bo"), rt_tostr(g_gbo)));
(*l_head) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val "), (*l_t1)), v_str_lit(" = ")), (*l_l)), v_str_lit("; Val ")), (*l_t2)), v_str_lit(" = ")), (*l_r)), v_str_lit("; "));
(*l_sl) = (*l_t1);
(*l_sr) = (*l_t2);
}
l_core = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_kind), v_str_lit("add"), "=="))) {
(*l_core) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_add("), (*l_sl)), v_str_lit(", ")), (*l_sr)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_kind), v_str_lit("sub"), "=="))) {
(*l_core) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_sub("), (*l_sl)), v_str_lit(", ")), (*l_sr)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_kind), v_str_lit("mul"), "=="))) {
(*l_core) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_mul("), (*l_sl)), v_str_lit(", ")), (*l_sr)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_kind), v_str_lit("div"), "=="))) {
(*l_core) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_div("), (*l_sl)), v_str_lit(", ")), (*l_sr)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_kind), v_str_lit("mod"), "=="))) {
(*l_core) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_mod("), (*l_sl)), v_str_lit(", ")), (*l_sr)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_kind), v_str_lit("cmp"), "=="))) {
(*l_core) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_cmp("), (*l_sl)), v_str_lit(", ")), (*l_sr)), v_str_lit(", \"")), (*l_extra)), v_str_lit("\")"));
}
if (rt_truth(rt_cmp((*l_kind), v_str_lit("in"), "=="))) {
(*l_core) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_contains("), (*l_sr)), v_str_lit(", ")), (*l_sl)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_kind), v_str_lit("notin"), "=="))) {
(*l_core) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_not(rt_contains("), (*l_sr)), v_str_lit(", ")), (*l_sl)), v_str_lit("))"));
}
if (rt_truth((*l_seqd))) {
return rt_add(rt_add((*l_head), (*l_core)), v_str_lit("; })"));
}
return (*l_core);
return v_null();
}
static Val wrap_c_bo_seq(void *env, Val *args) { (void)env; (void)args; return c_bo_seq(args[0], args[1], args[2], args[3], args[4], args[5]); }
static Fn fob_c_bo_seq = {wrap_c_bo_seq, 0, 0, 6, "bo_seq"};
static Val c_env_ptrs(Val p0) {
Val *l_gl = rt_box_new(p0);
Val *l_s = NULL;
Val *l_cur = NULL;
Val *l_i = NULL;
l_s = rt_box_new(v_str_lit(""));
l_cur = rt_box_new(v_str_lit(""));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), rt_len((*l_gl)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_gl), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
if (rt_truth(rt_cmp(rt_len((*l_cur)), v_int(0), ">"))) {
(*l_s) = rt_add(rt_add(rt_add((*l_s), v_str_lit("l_")), (*l_cur)), v_str_lit(", "));
}
(*l_cur) = v_str_lit("");
}
else {
(*l_cur) = rt_add((*l_cur), rt_strcut((*l_gl), (*l_i), rt_add((*l_i), v_int(1))));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return (*l_s);
return v_null();
}
static Val wrap_c_env_ptrs(void *env, Val *args) { (void)env; (void)args; return c_env_ptrs(args[0]); }
static Fn fob_c_env_ptrs = {wrap_c_env_ptrs, 0, 0, 1, "env_ptrs"};
static Val c_env_ptrs2(Val p0, Val p1) {
Val *l_gl = rt_box_new(p0);
Val *l_outer = rt_box_new(p1);
Val *l_s = NULL;
Val *l_cur = NULL;
Val *l_i = NULL;
l_s = rt_box_new(v_str_lit(""));
l_cur = rt_box_new(v_str_lit(""));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), rt_len((*l_gl)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_gl), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
if (rt_truth(rt_cmp(rt_len((*l_cur)), v_int(0), ">"))) {
if (rt_truth(rt_cmp(({ rt_trace_push("cap_index", 378); Val _tr = c_cap_index((*l_cur)); rt_trace_pop(); _tr; }), v_int(0), ">="))) {
(*l_s) = rt_add(rt_add(rt_add((*l_s), v_str_lit("c_")), (*l_cur)), v_str_lit(", "));
}
else {
(*l_s) = rt_add(rt_add(rt_add((*l_s), v_str_lit("l_")), (*l_cur)), v_str_lit(", "));
}
}
(*l_cur) = v_str_lit("");
}
else {
(*l_cur) = rt_add((*l_cur), rt_strcut((*l_gl), (*l_i), rt_add((*l_i), v_int(1))));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return (*l_s);
return v_null();
}
static Val wrap_c_env_ptrs2(void *env, Val *args) { (void)env; (void)args; return c_env_ptrs2(args[0], args[1]); }
static Fn fob_c_env_ptrs2 = {wrap_c_env_ptrs2, 0, 0, 2, "env_ptrs2"};
static Val c_env_count(Val p0) {
Val *l_gl = rt_box_new(p0);
Val *l_n = NULL;
Val *l_cur = NULL;
Val *l_i = NULL;
l_n = rt_box_new(v_int(0));
l_cur = rt_box_new(v_str_lit(""));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), rt_len((*l_gl)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_gl), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
if (rt_truth(rt_cmp(rt_len((*l_cur)), v_int(0), ">"))) {
(*l_n) = rt_add((*l_n), v_int(1));
}
(*l_cur) = v_str_lit("");
}
else {
(*l_cur) = rt_add((*l_cur), rt_strcut((*l_gl), (*l_i), rt_add((*l_i), v_int(1))));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return (*l_n);
return v_null();
}
static Val wrap_c_env_count(void *env, Val *args) { (void)env; (void)args; return c_env_count(args[0]); }
static Fn fob_c_env_count = {wrap_c_env_count, 0, 0, 1, "env_count"};
static Val c_call_expr(Val p0, Val p1, Val p2) {
Val *l_target = rt_box_new(p0);
Val *l_args = rt_box_new(p1);
Val *l_narg = rt_box_new(p2);
Val *l_an = NULL;
g_gcalln = rt_add(g_gcalln, v_int(1));
if (rt_truth(rt_cmp((*l_narg), v_int(0), ">"))) {
g_gargseq = rt_add(g_gargseq, v_int(1));
l_an = rt_box_new(rt_add(v_str_lit("_ia"), rt_tostr(g_gargseq)));
return rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val "), (*l_an)), v_str_lit("[")), rt_tostr((*l_narg))), v_str_lit("] = {")), (*l_args)), v_str_lit("}; rt_call(")), (*l_target)), v_str_lit(", ")), (*l_an)), v_str_lit(", ")), rt_tostr((*l_narg))), v_str_lit("); })"));
}
return rt_add(rt_add(v_str_lit("rt_call("), (*l_target)), v_str_lit(", 0, 0)"));
return v_null();
}
static Val wrap_c_call_expr(void *env, Val *args) { (void)env; (void)args; return c_call_expr(args[0], args[1], args[2]); }
static Fn fob_c_call_expr = {wrap_c_call_expr, 0, 0, 3, "call_expr"};
static Val c_bi_expr(Val p0, Val p1, Val p2) {
Val *l_t = rt_box_new(p0);
Val *l_args = rt_box_new(p1);
Val *l_narg = rt_box_new(p2);
Val *l_r = NULL;
l_r = rt_box_new(({ rt_trace_push("bi_expr0", 416); Val _tr = c_bi_expr0((*l_t), (*l_args), (*l_narg)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_r), v_str_lit(""), "!="))) {
g_gcalln = rt_add(g_gcalln, v_int(1));
}
return (*l_r);
return v_null();
}
static Val wrap_c_bi_expr(void *env, Val *args) { (void)env; (void)args; return c_bi_expr(args[0], args[1], args[2]); }
static Fn fob_c_bi_expr = {wrap_c_bi_expr, 0, 0, 3, "bi_expr"};
static Val c_bi_expr0(Val p0, Val p1, Val p2) {
Val *l_t = rt_box_new(p0);
Val *l_args = rt_box_new(p1);
Val *l_narg = rt_box_new(p2);
Val *l_bn = NULL;
if (rt_truth(({ Val _bo7 = rt_list_has(g_gvars, (*l_t)); Val _bo8 = v_int(1); rt_cmp(_bo7, _bo8, "=="); }))) {
return ({ rt_trace_push("call_expr", 428); Val _tr = c_call_expr(rt_add(v_str_lit("g_"), (*l_t)), (*l_args), (*l_narg)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("mutex_new"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_mutex_new("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("mutex_lock"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_mutex_lock("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("mutex_unlock"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_mutex_unlock("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("mutex_trylock"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_mutex_trylock("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("cond_new"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_cond_new("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("cond_wait"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_cond_wait("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("cond_wait_ms"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_cond_wait_ms("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("cond_notify"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_cond_notify("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("cond_notify_all"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_cond_notify_all("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_new"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_atomic_new("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_load"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_atomic_load("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_store"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_atomic_store("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_add"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_atomic_add("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_sub"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_atomic_sub("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_exchange"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_atomic_exchange("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_cas"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_atomic_cas("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("thread_spawn"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_thread_spawn("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("thread_join"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_thread_join("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("thread_alive"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_thread_alive("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("thread_id"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_thread_id("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("arrappend"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_arrappend("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("arrpop"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_arrpop("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("arrfind"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_arrfind("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("arrdup"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_arrdup("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("arrrev"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_arrrev("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("strfind"), "=="))) {
if (rt_truth(rt_cmp((*l_narg), v_int(2), "=="))) {
return rt_add(rt_add(v_str_lit("rt_strfind("), (*l_args)), v_str_lit(", v_int(0))"));
}
return rt_add(rt_add(v_str_lit("rt_strfind("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("sbadd"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_sbadd("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("sblen"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_sblen("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("sbtrunc"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_sbtrunc("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("sbset"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_sbset("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("sbcut"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_sbcut("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("sbins"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_sbins("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("sbtext"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_sbtext("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("strbyte"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_strbyte("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("list_has"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_list_has("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("clock"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_clock("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("now"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_now("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("seed"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_seed("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("randi"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_randi("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("randstr"), "=="))) {
return rt_add(rt_add(v_str_lit("rt_randstr("), (*l_args)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_narg), v_int(0), ">"))) {
g_gargseq = rt_add(g_gargseq, v_int(1));
l_bn = rt_box_new(rt_add(v_str_lit("_ib"), rt_tostr(g_gargseq)));
return rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val "), (*l_bn)), v_str_lit("[")), rt_tostr((*l_narg))), v_str_lit("] = {")), (*l_args)), v_str_lit("}; rt_builtin_call(\"")), (*l_t)), v_str_lit("\", ")), (*l_bn)), v_str_lit(", ")), rt_tostr((*l_narg))), v_str_lit("); })"));
}
return rt_add(rt_add(v_str_lit("rt_builtin_call(\""), (*l_t)), v_str_lit("\", 0, 0)"));
return v_null();
}
static Val wrap_c_bi_expr0(void *env, Val *args) { (void)env; (void)args; return c_bi_expr0(args[0], args[1], args[2]); }
static Fn fob_c_bi_expr0 = {wrap_c_bi_expr0, 0, 0, 3, "bi_expr0"};
static Val c_var_ref(Val p0) {
Val *l_name = rt_box_new(p0);
if (rt_truth(({ Val _an7 = (g_ginfunc); rt_truth(_an7) ? (({ Val _bo9 = rt_list_has(g_glocals, (*l_name)); Val _bo10 = v_int(1); rt_cmp(_bo9, _bo10, "=="); })) : _an7; }))) {
return rt_add(rt_add(v_str_lit("(*l_"), (*l_name)), v_str_lit(")"));
}
return rt_add(v_str_lit("g_"), (*l_name));
return v_null();
}
static Val wrap_c_var_ref(void *env, Val *args) { (void)env; (void)args; return c_var_ref(args[0]); }
static Fn fob_c_var_ref = {wrap_c_var_ref, 0, 0, 1, "var_ref"};
static Val c_lv_ref(Val p0) {
Val *l_name = rt_box_new(p0);
if (rt_truth(({ Val _an8 = (g_ginfunc); rt_truth(_an8) ? (({ Val _bo11 = rt_list_has(g_glocals, (*l_name)); Val _bo12 = v_int(1); rt_cmp(_bo11, _bo12, "=="); })) : _an8; }))) {
return ({ rt_trace_push("var_ref", 535); Val _tr = c_var_ref((*l_name)); rt_trace_pop(); _tr; });
}
if (rt_truth(({ Val _an9 = (g_ginfunc); rt_truth(_an9) ? (rt_cmp(({ rt_trace_push("cap_index", 535); Val _tr = c_cap_index((*l_name)); rt_trace_pop(); _tr; }), v_int(0), ">=")) : _an9; }))) {
return rt_add(rt_add(v_str_lit("(*c_"), (*l_name)), v_str_lit(")"));
}
if (rt_truth(rt_not(g_ginfunc))) {
({ rt_trace_push("add_var", 539); Val _tr = c_add_var((*l_name)); rt_trace_pop(); _tr; });
}
return rt_add(v_str_lit("g_"), (*l_name));
return v_null();
}
static Val wrap_c_lv_ref(void *env, Val *args) { (void)env; (void)args; return c_lv_ref(args[0]); }
static Fn fob_c_lv_ref = {wrap_c_lv_ref, 0, 0, 1, "lv_ref"};
static Val c_list_at(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_idx = rt_box_new(p1);
Val *l_k = NULL;
Val *l_cur = NULL;
Val *l_i = NULL;
l_k = rt_box_new(v_int(0));
l_cur = rt_box_new(v_str_lit(""));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
if (rt_truth(rt_cmp((*l_k), (*l_idx), "=="))) {
return (*l_cur);
}
(*l_k) = rt_add((*l_k), v_int(1));
(*l_cur) = v_str_lit("");
}
else {
(*l_cur) = rt_add((*l_cur), rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return v_str_lit("");
return v_null();
}
static Val wrap_c_list_at(void *env, Val *args) { (void)env; (void)args; return c_list_at(args[0], args[1]); }
static Fn fob_c_list_at = {wrap_c_list_at, 0, 0, 2, "list_at"};
static Val c_mi_rtrim(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_e = NULL;
Val *l_b = NULL;
l_e = rt_box_new(rt_len((*l_s)));
while (rt_truth(rt_cmp((*l_e), v_int(0), ">"))) {
l_b = rt_box_new(rt_strbyte((*l_s), rt_sub((*l_e), v_int(1))));
if (rt_truth(({ Val _or11 = (({ Val _or10 = (rt_cmp((*l_b), v_int(32), "==")); rt_truth(_or10) ? _or10 : (rt_cmp((*l_b), v_int(9), "==")); })); rt_truth(_or11) ? _or11 : (rt_cmp((*l_b), v_int(13), "==")); }))) {
(*l_e) = rt_sub((*l_e), v_int(1));
}
else {
break;
}
}
if (rt_truth(rt_cmp((*l_e), rt_len((*l_s)), "=="))) {
return (*l_s);
}
return rt_strcut((*l_s), v_int(0), (*l_e));
return v_null();
}
static Val wrap_c_mi_rtrim(void *env, Val *args) { (void)env; (void)args; return c_mi_rtrim(args[0]); }
static Fn fob_c_mi_rtrim = {wrap_c_mi_rtrim, 0, 0, 1, "mi_rtrim"};
static Val c_mi_has_brace_style(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_i = NULL;
Val *l_n = NULL;
Val *l_eol = NULL;
Val *l_line = NULL;
Val *l_t = NULL;
l_i = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_s)));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
l_eol = rt_box_new(({ rt_trace_push("mi_eol", 581); Val _tr = c_mi_eol((*l_s), (*l_i)); rt_trace_pop(); _tr; }));
l_line = rt_box_new(rt_strcut((*l_s), (*l_i), (*l_eol)));
l_t = rt_box_new(({ rt_trace_push("mi_rtrim", 583); Val _tr = c_mi_rtrim((*l_line)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_t)), v_int(0), ">"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_t), v_int(0), v_int(1)), v_str_lit("#"), "!="))) {
if (rt_truth(rt_cmp(rt_strcut((*l_t), v_int(0), v_int(1)), v_str_lit("}"), "=="))) {
return v_bool(1);
}
if (rt_truth(rt_cmp(rt_strcut((*l_t), rt_sub(rt_len((*l_t)), v_int(1)), rt_len((*l_t))), v_str_lit("{"), "=="))) {
return v_bool(1);
}
}
}
(*l_i) = rt_add((*l_eol), v_int(1));
}
return v_bool(0);
return v_null();
}
static Val wrap_c_mi_has_brace_style(void *env, Val *args) { (void)env; (void)args; return c_mi_has_brace_style(args[0]); }
static Fn fob_c_mi_has_brace_style = {wrap_c_mi_has_brace_style, 0, 0, 1, "mi_has_brace_style"};
static Val c_mi_lead(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_p = NULL;
Val *l_n = NULL;
Val *l_b = NULL;
l_p = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_s)));
while (rt_truth(rt_cmp((*l_p), (*l_n), "<"))) {
l_b = rt_box_new(rt_strbyte((*l_s), (*l_p)));
if (rt_truth(rt_cmp((*l_b), v_int(32), "=="))) {
(*l_p) = rt_add((*l_p), v_int(1));
}
else {
if (rt_truth(rt_cmp((*l_b), v_int(9), "=="))) {
(*l_p) = rt_add((*l_p), v_int(4));
}
else {
break;
}
}
}
return (*l_p);
return v_null();
}
static Val wrap_c_mi_lead(void *env, Val *args) { (void)env; (void)args; return c_mi_lead(args[0]); }
static Fn fob_c_mi_lead = {wrap_c_mi_lead, 0, 0, 1, "mi_lead"};
static Val c_mi_brace_to_indent(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_out = NULL;
Val *l_depth = NULL;
Val *l_obuf = NULL;
Val *l_obufn = NULL;
Val *l_lits = NULL;
Val *l_i = NULL;
Val *l_n = NULL;
Val *l_eol = NULL;
Val *l_line = NULL;
Val *l_lead = NULL;
Val *l_body = NULL;
Val *l_ind0 = NULL;
Val *l_k0 = NULL;
Val *l_closes = NULL;
Val *l_p = NULL;
Val *l_blen2 = NULL;
Val *l_d = NULL;
Val *l_removed = NULL;
Val *l_lp = NULL;
Val *l_total = NULL;
Val *l_opens = NULL;
Val *l_wend = NULL;
Val *l_w0 = NULL;
Val *l_r2 = NULL;
Val *l_wend2 = NULL;
Val *l_is_block = NULL;
Val *l_ind = NULL;
Val *l_k = NULL;
if (rt_truth(rt_not(({ rt_trace_push("mi_has_brace_style", 609); Val _tr = c_mi_has_brace_style((*l_s)); rt_trace_pop(); _tr; })))) {
return (*l_s);
}
l_out = rt_box_new(v_str_lit(""));
l_depth = rt_box_new(v_int(0));
l_obuf = rt_box_new(v_str_lit(""));
l_obufn = rt_box_new(v_int(0));
l_lits = rt_box_new(v_int(0));
l_i = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_s)));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
l_eol = rt_box_new(({ rt_trace_push("mi_eol", 619); Val _tr = c_mi_eol((*l_s), (*l_i)); rt_trace_pop(); _tr; }));
l_line = rt_box_new(rt_strcut((*l_s), (*l_i), (*l_eol)));
l_lead = rt_box_new(({ rt_trace_push("mi_lead", 622); Val _tr = c_mi_lead((*l_line)); rt_trace_pop(); _tr; }));
l_body = rt_box_new(({ rt_trace_push("mi_rtrim", 627); Val _tr = c_mi_rtrim(rt_strcut((*l_line), (*l_lead), rt_len((*l_line)))); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or12 = (rt_cmp(rt_strcut((*l_body), v_int(0), v_int(1)), v_str_lit("#"), "==")); rt_truth(_or12) ? _or12 : (rt_cmp(rt_strcut((*l_body), v_int(0), v_int(2)), v_str_lit("//"), "==")); }))) {
l_ind0 = rt_box_new(v_str_lit(""));
l_k0 = rt_box_new(v_int(0));
/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_k0 != NULL && (*l_k0).t == V_INT && l_lead != NULL && (*l_lead).t == V_INT) {
long long _f_k0 = (*l_k0).i;
long long _f_lead = (*l_lead).i;
while ((_f_k0 < _f_lead)) {
(*l_ind0) = rt_add((*l_ind0), v_str_lit(" "));
{ long long _a = _f_k0, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_k0 = _r; }
}
if (_fdv == 0) {
(*l_k0) = v_int(_f_k0);
(*l_lead) = v_int(_f_lead);
}
}
while (rt_truth(rt_cmp((*l_k0), (*l_lead), "<"))) {
(*l_ind0) = rt_add((*l_ind0), v_str_lit(" "));
(*l_k0) = rt_add((*l_k0), v_int(1));
}
}
(*l_obuf) = rt_add(rt_add(rt_add((*l_obuf), (*l_ind0)), (*l_body)), v_str_lit("\n"));
(*l_obufn) = rt_add(rt_add(rt_add((*l_obufn), rt_len((*l_ind0))), rt_len((*l_body))), v_int(1));
if (rt_truth(rt_cmp((*l_obufn), v_int(8192), ">="))) {
(*l_out) = rt_add((*l_out), (*l_obuf));
(*l_obuf) = v_str_lit("");
(*l_obufn) = v_int(0);
}
(*l_i) = rt_add((*l_eol), v_int(1));
continue;
}
l_closes = rt_box_new(v_int(0));
l_p = rt_box_new(v_int(0));
l_blen2 = rt_box_new(rt_len((*l_body)));
while (rt_truth(({ Val _an13 = (rt_cmp((*l_p), (*l_blen2), "<")); rt_truth(_an13) ? (({ Val _bo13 = rt_strbyte((*l_body), (*l_p)); Val _bo14 = v_int(125); rt_cmp(_bo13, _bo14, "=="); })) : _an13; }))) {
(*l_closes) = rt_add((*l_closes), v_int(1));
(*l_p) = rt_add((*l_p), v_int(1));
}
l_d = rt_box_new(v_int(0));
l_removed = rt_box_new(v_int(0));
if (rt_truth(({ Val _an14 = (rt_cmp((*l_lits), v_int(0), ">")); rt_truth(_an14) ? (rt_cmp((*l_closes), v_int(0), ">")) : _an14; }))) {
(*l_lits) = rt_sub((*l_lits), v_int(1));
(*l_removed) = v_int(0);
}
else {
/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_depth != NULL && (*l_depth).t == V_INT && l_removed != NULL && (*l_removed).t == V_INT && l_d != NULL && (*l_d).t == V_INT && l_closes != NULL && (*l_closes).t == V_INT) {
long long _f_depth = (*l_depth).i;
long long _f_removed = (*l_removed).i;
long long _f_d = (*l_d).i;
long long _f_closes = (*l_closes).i;
while (((_f_d < _f_closes) && (_f_depth > 0LL))) {
{ long long _a = _f_depth, _b = 1LL; unsigned long long _w = (unsigned long long)_a - (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _b) & (_a ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（减法）"); _f_depth = _r; }
{ long long _a = _f_removed, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_removed = _r; }
{ long long _a = _f_d, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_d = _r; }
}
if (_fdv == 0) {
(*l_depth) = v_int(_f_depth);
(*l_removed) = v_int(_f_removed);
(*l_d) = v_int(_f_d);
(*l_closes) = v_int(_f_closes);
}
}
while (rt_truth(({ Val _an15 = (rt_cmp((*l_d), (*l_closes), "<")); rt_truth(_an15) ? (rt_cmp((*l_depth), v_int(0), ">")) : _an15; }))) {
(*l_depth) = rt_sub((*l_depth), v_int(1));
(*l_removed) = rt_add((*l_removed), v_int(1));
(*l_d) = rt_add((*l_d), v_int(1));
}
}
}
(*l_body) = ({ rt_trace_push("mi_rtrim", 664); Val _tr = c_mi_rtrim(rt_strcut((*l_body), (*l_removed), rt_len((*l_body)))); rt_trace_pop(); _tr; });
l_lp = rt_box_new(v_int(0));
while (rt_truth(({ Val _an16 = (rt_cmp((*l_lp), (*l_blen2), "<")); rt_truth(_an16) ? (({ Val _bo15 = rt_strbyte((*l_body), (*l_lp)); Val _bo16 = v_int(32); rt_cmp(_bo15, _bo16, "=="); })) : _an16; }))) {
(*l_lp) = rt_add((*l_lp), v_int(1));
}
if (rt_truth(rt_cmp((*l_lp), v_int(0), ">"))) {
(*l_body) = rt_strcut((*l_body), (*l_lp), rt_len((*l_body)));
}
l_total = rt_box_new(rt_add((*l_lead), rt_mul(v_int(4), (*l_depth))));
l_opens = rt_box_new(v_int(0));
if (rt_truth(rt_cmp(rt_len((*l_body)), v_int(0), ">"))) {
if (rt_truth(({ Val _bo17 = rt_strbyte((*l_body), rt_sub(rt_len((*l_body)), v_int(1))); Val _bo18 = v_int(123); rt_cmp(_bo17, _bo18, "=="); }))) {
l_wend = rt_box_new(rt_strfind((*l_body), v_str_lit(" "), v_int(0)));
l_w0 = rt_box_new((*l_body));
if (rt_truth(rt_cmp((*l_wend), v_int(0), ">="))) {
(*l_w0) = rt_strcut((*l_body), v_int(0), (*l_wend));
}
if (rt_truth(({ Val _or18 = (({ Val _or17 = (rt_cmp((*l_w0), v_str_lit("export"), "==")); rt_truth(_or17) ? _or17 : (rt_cmp((*l_w0), v_str_lit("pub"), "==")); })); rt_truth(_or18) ? _or18 : (rt_cmp((*l_w0), v_str_lit("public"), "==")); }))) {
l_r2 = rt_box_new(({ rt_trace_push("mi_rtrim", 685); Val _tr = c_mi_rtrim(rt_strcut((*l_body), rt_add((*l_wend), v_int(1)), rt_len((*l_body)))); rt_trace_pop(); _tr; }));
l_wend2 = rt_box_new(rt_strfind((*l_r2), v_str_lit(" "), v_int(0)));
if (rt_truth(rt_cmp((*l_wend2), v_int(0), ">="))) {
(*l_w0) = rt_strcut((*l_r2), v_int(0), (*l_wend2));
}
else {
(*l_w0) = (*l_r2);
}
}
l_is_block = rt_box_new(v_bool(0));
if (rt_truth(({ Val _or21 = (({ Val _or20 = (({ Val _or19 = (rt_cmp((*l_w0), v_str_lit("if"), "==")); rt_truth(_or19) ? _or19 : (rt_cmp((*l_w0), v_str_lit("else"), "==")); })); rt_truth(_or20) ? _or20 : (rt_cmp((*l_w0), v_str_lit("elif"), "==")); })); rt_truth(_or21) ? _or21 : (rt_cmp((*l_w0), v_str_lit("while"), "==")); }))) {
(*l_is_block) = v_bool(1);
}
if (rt_truth(({ Val _or24 = (({ Val _or23 = (({ Val _or22 = (rt_cmp((*l_w0), v_str_lit("for"), "==")); rt_truth(_or22) ? _or22 : (rt_cmp((*l_w0), v_str_lit("def"), "==")); })); rt_truth(_or23) ? _or23 : (rt_cmp((*l_w0), v_str_lit("class"), "==")); })); rt_truth(_or24) ? _or24 : (rt_cmp((*l_w0), v_str_lit("switch"), "==")); }))) {
(*l_is_block) = v_bool(1);
}
if (rt_truth(({ Val _or27 = (({ Val _or26 = (({ Val _or25 = (rt_cmp((*l_w0), v_str_lit("try"), "==")); rt_truth(_or25) ? _or25 : (rt_cmp((*l_w0), v_str_lit("catch"), "==")); })); rt_truth(_or26) ? _or26 : (rt_cmp((*l_w0), v_str_lit("finally"), "==")); })); rt_truth(_or27) ? _or27 : (rt_cmp((*l_body), v_str_lit("{"), "==")); }))) {
(*l_is_block) = v_bool(1);
}
if (rt_truth((*l_is_block))) {
(*l_body) = ({ rt_trace_push("mi_rtrim", 699); Val _tr = c_mi_rtrim(rt_strcut((*l_body), v_int(0), rt_sub(rt_len((*l_body)), v_int(1)))); rt_trace_pop(); _tr; });
(*l_opens) = v_int(1);
}
else {
(*l_lits) = rt_add((*l_lits), v_int(1));
}
}
}
l_ind = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_k != NULL && (*l_k).t == V_INT && l_total != NULL && (*l_total).t == V_INT) {
long long _f_k = (*l_k).i;
long long _f_total = (*l_total).i;
while ((_f_k < _f_total)) {
(*l_ind) = rt_add((*l_ind), v_str_lit(" "));
{ long long _a = _f_k, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_k = _r; }
}
if (_fdv == 0) {
(*l_k) = v_int(_f_k);
(*l_total) = v_int(_f_total);
}
}
while (rt_truth(rt_cmp((*l_k), (*l_total), "<"))) {
(*l_ind) = rt_add((*l_ind), v_str_lit(" "));
(*l_k) = rt_add((*l_k), v_int(1));
}
}
if (rt_truth(rt_cmp(rt_len((*l_body)), v_int(0), ">"))) {
(*l_obuf) = rt_add(rt_add(rt_add((*l_obuf), (*l_ind)), (*l_body)), v_str_lit("\n"));
(*l_obufn) = rt_add(rt_add(rt_add((*l_obufn), rt_len((*l_ind))), rt_len((*l_body))), v_int(1));
if (rt_truth(rt_cmp((*l_obufn), v_int(8192), ">="))) {
(*l_out) = rt_add((*l_out), (*l_obuf));
(*l_obuf) = v_str_lit("");
(*l_obufn) = v_int(0);
}
}
else {
(*l_obuf) = rt_add((*l_obuf), v_str_lit("\n"));
(*l_obufn) = rt_add((*l_obufn), v_int(1));
if (rt_truth(rt_cmp((*l_obufn), v_int(8192), ">="))) {
(*l_out) = rt_add((*l_out), (*l_obuf));
(*l_obuf) = v_str_lit("");
(*l_obufn) = v_int(0);
}
}
(*l_depth) = rt_add((*l_depth), (*l_opens));
(*l_i) = rt_add((*l_eol), v_int(1));
}
return rt_add((*l_out), (*l_obuf));
return v_null();
}
static Val wrap_c_mi_brace_to_indent(void *env, Val *args) { (void)env; (void)args; return c_mi_brace_to_indent(args[0]); }
static Fn fob_c_mi_brace_to_indent = {wrap_c_mi_brace_to_indent, 0, 0, 1, "mi_brace_to_indent"};
static Val c_is_digit_b(Val p0) {
Val *l_b = rt_box_new(p0);
if (rt_truth(({ Val _an28 = (rt_cmp((*l_b), v_int(48), ">=")); rt_truth(_an28) ? (rt_cmp((*l_b), v_int(57), "<=")) : _an28; }))) {
return v_bool(1);
}
return v_bool(0);
return v_null();
}
static Val wrap_c_is_digit_b(void *env, Val *args) { (void)env; (void)args; return c_is_digit_b(args[0]); }
static Fn fob_c_is_digit_b = {wrap_c_is_digit_b, 0, 0, 1, "is_digit_b"};
static Val c_is_alpha_b(Val p0) {
Val *l_b = rt_box_new(p0);
if (rt_truth(({ Val _an29 = (rt_cmp((*l_b), v_int(97), ">=")); rt_truth(_an29) ? (rt_cmp((*l_b), v_int(122), "<=")) : _an29; }))) {
return v_bool(1);
}
if (rt_truth(({ Val _an30 = (rt_cmp((*l_b), v_int(65), ">=")); rt_truth(_an30) ? (rt_cmp((*l_b), v_int(90), "<=")) : _an30; }))) {
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_b), v_int(95), "=="))) {
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_b), v_int(126), ">"))) {
return v_bool(1);
}
return v_bool(0);
return v_null();
}
static Val wrap_c_is_alpha_b(void *env, Val *args) { (void)env; (void)args; return c_is_alpha_b(args[0]); }
static Fn fob_c_is_alpha_b = {wrap_c_is_alpha_b, 0, 0, 1, "is_alpha_b"};
static Val c_scan() {
Val *l_b0 = NULL;
Val *l_bb = NULL;
Val *l_d = NULL;
Val *l_st = NULL;
Val *l_n0 = NULL;
Val *l_ind = NULL;
Val *l_n = NULL;
Val *l_q = NULL;
Val *l_nx = NULL;
Val *l_nb = NULL;
if (rt_truth(g_gded_pending)) {
({ rt_trace_push("pop_ind", 751); Val _tr = c_pop_ind(); rt_trace_pop(); _tr; });
g_gtype = v_int(7);
g_gtok = v_str_lit("");
g_gprev_nl = v_bool(0);
if (rt_truth(rt_cmp(g_gded_target, ({ rt_trace_push("top_ind", 755); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }), "<"))) {
return v_null();
}
g_gded_pending = v_bool(0);
return v_null();
}
l_b0 = rt_box_new(v_int(0));
l_bb = rt_box_new(v_int(0));
l_d = rt_box_new(v_int(0));
l_st = rt_box_new(v_int(0));
if (rt_truth(g_gprev_nl)) {
l_n0 = rt_box_new(g_gsrcn);
while (rt_truth(rt_cmp(g_gpos, (*l_n0), "<"))) {
(*l_b0) = rt_strbyte(g_gsrc, g_gpos);
if (rt_truth(({ Val _or31 = (rt_cmp((*l_b0), v_int(10), "==")); rt_truth(_or31) ? _or31 : (rt_cmp((*l_b0), v_int(13), "==")); }))) {
g_gpos = rt_add(g_gpos, v_int(1));
}
else {
break;
}
}
l_ind = rt_box_new(v_int(0));
while (rt_truth(rt_cmp(g_gpos, (*l_n0), "<"))) {
(*l_b0) = rt_strbyte(g_gsrc, g_gpos);
if (rt_truth(rt_cmp((*l_b0), v_int(32), "=="))) {
(*l_ind) = rt_add((*l_ind), v_int(1));
g_gpos = rt_add(g_gpos, v_int(1));
}
else {
if (rt_truth(rt_cmp((*l_b0), v_int(9), "=="))) {
(*l_ind) = rt_add((*l_ind), v_int(4));
g_gpos = rt_add(g_gpos, v_int(1));
}
else {
break;
}
}
}
if (rt_truth(rt_cmp(g_gpos, (*l_n0), ">="))) {
g_gtype = v_int(5);
g_gtok = v_str_lit("");
return v_null();
}
if (rt_truth(rt_cmp((*l_b0), v_int(35), "=="))) {
while (rt_truth(({ Val _an32 = (rt_cmp(g_gpos, (*l_n0), "<")); rt_truth(_an32) ? (({ Val _bo19 = rt_strbyte(g_gsrc, g_gpos); Val _bo20 = v_int(10); rt_cmp(_bo19, _bo20, "!="); })) : _an32; }))) {
g_gpos = rt_add(g_gpos, v_int(1));
}
({ rt_trace_push("scan", 794); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return v_null();
}
if (rt_truth(({ Val _an34 = (({ Val _an33 = (rt_cmp((*l_b0), v_int(47), "==")); rt_truth(_an33) ? (rt_cmp(rt_add(g_gpos, v_int(1)), (*l_n0), "<")) : _an33; })); rt_truth(_an34) ? (({ Val _bo21 = rt_strbyte(g_gsrc, rt_add(g_gpos, v_int(1))); Val _bo22 = v_int(47); rt_cmp(_bo21, _bo22, "=="); })) : _an34; }))) {
while (rt_truth(({ Val _an35 = (rt_cmp(g_gpos, (*l_n0), "<")); rt_truth(_an35) ? (({ Val _bo23 = rt_strbyte(g_gsrc, g_gpos); Val _bo24 = v_int(10); rt_cmp(_bo23, _bo24, "!="); })) : _an35; }))) {
g_gpos = rt_add(g_gpos, v_int(1));
}
({ rt_trace_push("scan", 800); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return v_null();
}
if (rt_truth(({ Val _an36 = (rt_cmp(g_gpdepth, v_int(0), "==")); rt_truth(_an36) ? (rt_cmp((*l_ind), ({ rt_trace_push("top_ind", 804); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }), ">")) : _an36; }))) {
({ rt_trace_push("push_ind", 805); Val _tr = c_push_ind((*l_ind)); rt_trace_pop(); _tr; });
g_gtype = v_int(6);
g_gtok = v_str_lit("");
g_gprev_nl = v_bool(0);
return v_null();
}
if (rt_truth(({ Val _an37 = (rt_cmp(g_gpdepth, v_int(0), "==")); rt_truth(_an37) ? (rt_cmp((*l_ind), ({ rt_trace_push("top_ind", 810); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }), "<")) : _an37; }))) {
({ rt_trace_push("pop_ind", 811); Val _tr = c_pop_ind(); rt_trace_pop(); _tr; });
g_gtype = v_int(7);
g_gtok = v_str_lit("");
g_gprev_nl = v_bool(0);
if (rt_truth(rt_cmp((*l_ind), ({ rt_trace_push("top_ind", 815); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }), "<"))) {
g_gded_pending = v_bool(1);
g_gded_target = (*l_ind);
}
return v_null();
}
}
l_n = rt_box_new(g_gsrcn);
while (rt_truth(rt_cmp(g_gpos, (*l_n), "<"))) {
(*l_bb) = rt_strbyte(g_gsrc, g_gpos);
if (rt_truth(({ Val _or38 = (rt_cmp((*l_bb), v_int(32), "==")); rt_truth(_or38) ? _or38 : (rt_cmp((*l_bb), v_int(9), "==")); }))) {
g_gpos = rt_add(g_gpos, v_int(1));
}
else {
if (rt_truth(({ Val _or39 = (rt_cmp((*l_bb), v_int(10), "==")); rt_truth(_or39) ? _or39 : (rt_cmp((*l_bb), v_int(13), "==")); }))) {
g_gpos = rt_add(g_gpos, v_int(1));
g_gprev_nl = v_bool(1);
g_gnl_seen = rt_add(g_gnl_seen, v_int(1));
({ rt_trace_push("scan", 831); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return v_null();
}
else {
break;
}
}
}
if (rt_truth(rt_cmp(g_gpos, (*l_n), ">="))) {
g_gtype = v_int(5);
g_gtok = v_str_lit("");
return v_null();
}
g_gprev_nl = v_bool(0);
g_gtok_nl = g_gnl_seen;
g_gnl_seen = v_int(0);
(*l_bb) = rt_strbyte(g_gsrc, g_gpos);
if (rt_truth(rt_cmp((*l_bb), v_int(35), "=="))) {
while (rt_truth(({ Val _an40 = (rt_cmp(g_gpos, (*l_n), "<")); rt_truth(_an40) ? (({ Val _bo25 = rt_strbyte(g_gsrc, g_gpos); Val _bo26 = v_int(10); rt_cmp(_bo25, _bo26, "!="); })) : _an40; }))) {
g_gpos = rt_add(g_gpos, v_int(1));
}
({ rt_trace_push("scan", 847); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return v_null();
}
if (rt_truth(({ Val _an42 = (({ Val _an41 = (rt_cmp((*l_bb), v_int(47), "==")); rt_truth(_an41) ? (rt_cmp(rt_add(g_gpos, v_int(1)), (*l_n), "<")) : _an41; })); rt_truth(_an42) ? (({ Val _bo27 = rt_strbyte(g_gsrc, rt_add(g_gpos, v_int(1))); Val _bo28 = v_int(47); rt_cmp(_bo27, _bo28, "=="); })) : _an42; }))) {
while (rt_truth(({ Val _an43 = (rt_cmp(g_gpos, (*l_n), "<")); rt_truth(_an43) ? (({ Val _bo29 = rt_strbyte(g_gsrc, g_gpos); Val _bo30 = v_int(10); rt_cmp(_bo29, _bo30, "!="); })) : _an43; }))) {
g_gpos = rt_add(g_gpos, v_int(1));
}
({ rt_trace_push("scan", 852); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return v_null();
}
if (rt_truth(({ rt_trace_push("is_digit_b", 854); Val _tr = c_is_digit_b((*l_bb)); rt_trace_pop(); _tr; }))) {
(*l_st) = g_gpos;
while (rt_truth(rt_cmp(g_gpos, (*l_n), "<"))) {
(*l_d) = rt_strbyte(g_gsrc, g_gpos);
if (rt_truth(({ Val _or44 = (({ rt_trace_push("is_digit_b", 857); Val _tr = c_is_digit_b((*l_d)); rt_trace_pop(); _tr; })); rt_truth(_or44) ? _or44 : (rt_cmp((*l_d), v_int(46), "==")); }))) {
g_gpos = rt_add(g_gpos, v_int(1));
}
else {
break;
}
}
g_gtok = rt_strcut(g_gsrc, (*l_st), g_gpos);
g_gtype = v_int(2);
return v_null();
}
if (rt_truth(({ rt_trace_push("is_alpha_b", 865); Val _tr = c_is_alpha_b((*l_bb)); rt_trace_pop(); _tr; }))) {
(*l_st) = g_gpos;
while (rt_truth(rt_cmp(g_gpos, (*l_n), "<"))) {
(*l_d) = rt_strbyte(g_gsrc, g_gpos);
if (rt_truth(({ Val _or45 = (({ rt_trace_push("is_alpha_b", 868); Val _tr = c_is_alpha_b((*l_d)); rt_trace_pop(); _tr; })); rt_truth(_or45) ? _or45 : (({ rt_trace_push("is_digit_b", 869); Val _tr = c_is_digit_b((*l_d)); rt_trace_pop(); _tr; })); }))) {
g_gpos = rt_add(g_gpos, v_int(1));
}
else {
break;
}
}
g_gtok = rt_strcut(g_gsrc, (*l_st), g_gpos);
if (rt_truth(g_gcn)) {
g_gtok = ({ rt_trace_push("mi_cnmap", 875); Val _tr = c_mi_cnmap(g_gtok); rt_trace_pop(); _tr; });
}
g_gtype = v_int(1);
return v_null();
}
if (rt_truth(({ Val _or46 = (rt_cmp((*l_bb), v_int(34), "==")); rt_truth(_or46) ? _or46 : (rt_cmp((*l_bb), v_int(39), "==")); }))) {
l_q = rt_box_new((*l_bb));
(*l_st) = g_gpos;
g_gpos = rt_add(g_gpos, v_int(1));
while (rt_truth(rt_cmp(g_gpos, (*l_n), "<"))) {
(*l_d) = rt_strbyte(g_gsrc, g_gpos);
if (rt_truth(rt_cmp((*l_d), v_int(92), "=="))) {
g_gpos = rt_add(g_gpos, v_int(2));
}
else {
if (rt_truth(rt_cmp((*l_d), (*l_q), "=="))) {
g_gpos = rt_add(g_gpos, v_int(1));
break;
}
g_gpos = rt_add(g_gpos, v_int(1));
}
}
g_gtok = rt_strcut(g_gsrc, (*l_st), g_gpos);
g_gtype = v_int(3);
return v_null();
}
l_nx = rt_box_new(rt_add(g_gpos, v_int(1)));
l_nb = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_nx), (*l_n), "<"))) {
(*l_nb) = rt_strbyte(g_gsrc, (*l_nx));
}
if (rt_truth(({ Val _an48 = (({ Val _an47 = (rt_cmp((*l_bb), v_int(61), "==")); rt_truth(_an47) ? (rt_cmp((*l_nx), (*l_n), "<")) : _an47; })); rt_truth(_an48) ? (rt_cmp((*l_nb), v_int(61), "==")) : _an48; }))) {
g_gtok = v_str_lit("==");
g_gtype = v_int(4);
g_gpos = rt_add(g_gpos, v_int(2));
return v_null();
}
if (rt_truth(({ Val _an50 = (({ Val _an49 = (rt_cmp((*l_bb), v_int(33), "==")); rt_truth(_an49) ? (rt_cmp((*l_nx), (*l_n), "<")) : _an49; })); rt_truth(_an50) ? (rt_cmp((*l_nb), v_int(61), "==")) : _an50; }))) {
g_gtok = v_str_lit("!=");
g_gtype = v_int(4);
g_gpos = rt_add(g_gpos, v_int(2));
return v_null();
}
if (rt_truth(({ Val _an52 = (({ Val _an51 = (rt_cmp((*l_bb), v_int(60), "==")); rt_truth(_an51) ? (rt_cmp((*l_nx), (*l_n), "<")) : _an51; })); rt_truth(_an52) ? (rt_cmp((*l_nb), v_int(61), "==")) : _an52; }))) {
g_gtok = v_str_lit("<=");
g_gtype = v_int(4);
g_gpos = rt_add(g_gpos, v_int(2));
return v_null();
}
if (rt_truth(({ Val _an54 = (({ Val _an53 = (rt_cmp((*l_bb), v_int(62), "==")); rt_truth(_an53) ? (rt_cmp((*l_nx), (*l_n), "<")) : _an53; })); rt_truth(_an54) ? (rt_cmp((*l_nb), v_int(61), "==")) : _an54; }))) {
g_gtok = v_str_lit(">=");
g_gtype = v_int(4);
g_gpos = rt_add(g_gpos, v_int(2));
return v_null();
}
if (rt_truth(({ Val _an56 = (({ Val _an55 = (rt_cmp((*l_bb), v_int(124), "==")); rt_truth(_an55) ? (rt_cmp((*l_nx), (*l_n), "<")) : _an55; })); rt_truth(_an56) ? (rt_cmp((*l_nb), v_int(62), "==")) : _an56; }))) {
g_gtok = v_str_lit("|>");
g_gtype = v_int(4);
g_gpos = rt_add(g_gpos, v_int(2));
return v_null();
}
if (rt_truth(({ Val _an58 = (({ Val _an57 = (rt_cmp((*l_bb), v_int(124), "==")); rt_truth(_an57) ? (rt_cmp((*l_nx), (*l_n), "<")) : _an57; })); rt_truth(_an58) ? (rt_cmp((*l_nb), v_int(124), "==")) : _an58; }))) {
g_gtok = v_str_lit("or");
g_gtype = v_int(4);
g_gpos = rt_add(g_gpos, v_int(2));
return v_null();
}
if (rt_truth(({ Val _an60 = (({ Val _an59 = (rt_cmp((*l_bb), v_int(38), "==")); rt_truth(_an59) ? (rt_cmp((*l_nx), (*l_n), "<")) : _an59; })); rt_truth(_an60) ? (rt_cmp((*l_nb), v_int(38), "==")) : _an60; }))) {
g_gtok = v_str_lit("and");
g_gtype = v_int(4);
g_gpos = rt_add(g_gpos, v_int(2));
return v_null();
}
if (rt_truth(({ Val _an61 = (rt_cmp((*l_nx), (*l_n), "<")); rt_truth(_an61) ? (rt_cmp((*l_nb), v_int(61), "==")) : _an61; }))) {
if (rt_truth(({ Val _or65 = (({ Val _or64 = (({ Val _or63 = (({ Val _or62 = (rt_cmp((*l_bb), v_int(43), "==")); rt_truth(_or62) ? _or62 : (rt_cmp((*l_bb), v_int(45), "==")); })); rt_truth(_or63) ? _or63 : (rt_cmp((*l_bb), v_int(42), "==")); })); rt_truth(_or64) ? _or64 : (rt_cmp((*l_bb), v_int(47), "==")); })); rt_truth(_or65) ? _or65 : (rt_cmp((*l_bb), v_int(37), "==")); }))) {
g_gtok = rt_add(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))), v_str_lit("="));
g_gtype = v_int(4);
g_gpos = rt_add(g_gpos, v_int(2));
return v_null();
}
}
if (rt_truth(({ Val _an67 = (({ Val _an66 = (rt_cmp((*l_bb), v_int(45), "==")); rt_truth(_an66) ? (rt_cmp((*l_nx), (*l_n), "<")) : _an66; })); rt_truth(_an67) ? (rt_cmp((*l_nb), v_int(62), "==")) : _an67; }))) {
g_gtok = v_str_lit("->");
g_gtype = v_int(4);
g_gpos = rt_add(g_gpos, v_int(2));
return v_null();
}
g_gtok = rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1)));
g_gtype = v_int(4);
g_gpos = rt_add(g_gpos, v_int(1));
if (rt_truth(({ Val _or69 = (({ Val _or68 = (rt_cmp((*l_bb), v_int(40), "==")); rt_truth(_or68) ? _or68 : (rt_cmp((*l_bb), v_int(91), "==")); })); rt_truth(_or69) ? _or69 : (rt_cmp((*l_bb), v_int(123), "==")); }))) {
g_gpdepth = rt_add(g_gpdepth, v_int(1));
}
if (rt_truth(({ Val _or71 = (({ Val _or70 = (rt_cmp((*l_bb), v_int(41), "==")); rt_truth(_or70) ? _or70 : (rt_cmp((*l_bb), v_int(93), "==")); })); rt_truth(_or71) ? _or71 : (rt_cmp((*l_bb), v_int(125), "==")); }))) {
if (rt_truth(rt_cmp(g_gpdepth, v_int(0), ">"))) {
g_gpdepth = rt_sub(g_gpdepth, v_int(1));
}
}
return v_null();
return v_null();
}
static Val wrap_c_scan(void *env, Val *args) { (void)env; (void)args; return c_scan(); }
static Fn fob_c_scan = {wrap_c_scan, 0, 0, 0, "scan"};
static Val c_expect_op(Val p0) {
Val *l_op = rt_box_new(p0);
if (rt_truth(rt_cmp(g_gtok, (*l_op), "!="))) {
Val _pv72 = g_gname;
Val _pv73 = v_str_lit(": 第");
Val _pv74 = ({ rt_trace_push("mi_line_at", 960); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv75 = v_str_lit("行: 期望 ");
Val _pv76 = (*l_op);
Val _pv77 = v_str_lit(" 实际 ");
Val _pv78 = g_gtok;
rt_print_val(_pv72); rt_print_sep(); rt_print_val(_pv73); rt_print_sep(); rt_print_val(_pv74); rt_print_sep(); rt_print_val(_pv75); rt_print_sep(); rt_print_val(_pv76); rt_print_sep(); rt_print_val(_pv77); rt_print_sep(); rt_print_val(_pv78); rt_print_nl();
g_gfail = v_bool(1);
}
return ({ rt_trace_push("scan", 964); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_expect_op(void *env, Val *args) { (void)env; (void)args; return c_expect_op(args[0]); }
static Fn fob_c_expect_op = {wrap_c_expect_op, 0, 0, 1, "expect_op"};
static Val c_mi_skip_angle() {
Val *l_dep = NULL;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("<"), "=="))) {
({ rt_trace_push("scan", 968); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_dep = rt_box_new(v_int(1));
while (rt_truth(({ Val _an79 = (rt_cmp((*l_dep), v_int(0), ">")); rt_truth(_an79) ? (rt_cmp(g_gtype, v_int(5), "!=")) : _an79; }))) {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("<"), "=="))) {
(*l_dep) = rt_add((*l_dep), v_int(1));
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit(">"), "=="))) {
(*l_dep) = rt_sub((*l_dep), v_int(1));
}
({ rt_trace_push("scan", 975); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
return v_bool(1);
}
return v_null();
}
static Val wrap_c_mi_skip_angle(void *env, Val *args) { (void)env; (void)args; return c_mi_skip_angle(); }
static Fn fob_c_mi_skip_angle = {wrap_c_mi_skip_angle, 0, 0, 0, "mi_skip_angle"};
static Val c_mi_skip_annot() {
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
({ rt_trace_push("scan", 981); Val _tr = c_scan(); rt_trace_pop(); _tr; });
while (rt_truth(({ Val _an85 = (({ Val _an84 = (({ Val _an83 = (({ Val _an82 = (({ Val _an81 = (({ Val _an80 = (rt_cmp(g_gtype, v_int(5), "!=")); rt_truth(_an80) ? (rt_cmp(g_gtype, v_int(6), "!=")) : _an80; })); rt_truth(_an81) ? (rt_cmp(g_gtype, v_int(7), "!=")) : _an81; })); rt_truth(_an82) ? (rt_cmp(g_gtok, v_str_lit(","), "!=")) : _an82; })); rt_truth(_an83) ? (rt_cmp(g_gtok, v_str_lit(")"), "!=")) : _an83; })); rt_truth(_an84) ? (rt_cmp(g_gtok, v_str_lit("{"), "!=")) : _an84; })); rt_truth(_an85) ? (rt_cmp(g_gtok, v_str_lit("->"), "!=")) : _an85; }))) {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("<"), "=="))) {
({ rt_trace_push("mi_skip_angle", 984); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("scan", 986); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
return v_bool(1);
}
return v_null();
}
static Val wrap_c_mi_skip_annot(void *env, Val *args) { (void)env; (void)args; return c_mi_skip_annot(); }
static Fn fob_c_mi_skip_annot = {wrap_c_mi_skip_annot, 0, 0, 0, "mi_skip_annot"};
static Val c_mi_skip_ret() {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("->"), "=="))) {
({ rt_trace_push("scan", 992); Val _tr = c_scan(); rt_trace_pop(); _tr; });
while (rt_truth(({ Val _an88 = (({ Val _an87 = (({ Val _an86 = (rt_cmp(g_gtype, v_int(5), "!=")); rt_truth(_an86) ? (rt_cmp(g_gtype, v_int(6), "!=")) : _an86; })); rt_truth(_an87) ? (rt_cmp(g_gtype, v_int(7), "!=")) : _an87; })); rt_truth(_an88) ? (rt_cmp(g_gtok, v_str_lit("{"), "!=")) : _an88; }))) {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("<"), "=="))) {
({ rt_trace_push("mi_skip_angle", 995); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("scan", 997); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
return v_bool(1);
}
return v_null();
}
static Val wrap_c_mi_skip_ret(void *env, Val *args) { (void)env; (void)args; return c_mi_skip_ret(); }
static Fn fob_c_mi_skip_ret = {wrap_c_mi_skip_ret, 0, 0, 0, "mi_skip_ret"};
static Val c_esc_str(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
Val *l_inner = NULL;
Val *l_out = NULL;
Val *l_i = NULL;
Val *l_c = NULL;
Val *l_nxt = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_inner = rt_box_new(rt_strcut((*l_s), v_int(1), rt_sub((*l_n), v_int(1))));
l_out = rt_box_new(v_str_lit(""));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), rt_len((*l_inner)), "<"))) {
l_c = rt_box_new(rt_strcut((*l_inner), (*l_i), rt_add((*l_i), v_int(1))));
if (rt_truth(rt_cmp((*l_c), v_str_lit("\\"), "=="))) {
if (rt_truth(rt_cmp(rt_add((*l_i), v_int(1)), rt_len((*l_inner)), "<"))) {
l_nxt = rt_box_new(rt_strcut((*l_inner), rt_add((*l_i), v_int(1)), rt_add((*l_i), v_int(2))));
(*l_out) = rt_add(rt_add((*l_out), v_str_lit("\\")), (*l_nxt));
(*l_i) = rt_add((*l_i), v_int(2));
}
else {
(*l_out) = rt_add((*l_out), v_str_lit("\\\\"));
(*l_i) = rt_add((*l_i), v_int(1));
}
}
else {
if (rt_truth(rt_cmp((*l_c), v_str_lit("\""), "=="))) {
(*l_out) = rt_add((*l_out), v_str_lit("\\\""));
}
else {
(*l_out) = rt_add((*l_out), (*l_c));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
}
return (*l_out);
return v_null();
}
static Val wrap_c_esc_str(void *env, Val *args) { (void)env; (void)args; return c_esc_str(args[0]); }
static Fn fob_c_esc_str = {wrap_c_esc_str, 0, 0, 1, "esc_str"};
static Val c_mi_skip_layout() {
/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (g_gtype.t == V_INT) {
long long _f_gtype = g_gtype.i;
while (((_f_gtype == 6LL) || (_f_gtype == 7LL))) {
g_gtype = v_int(_f_gtype);
({ rt_trace_push("scan", 1033); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (g_gtype.t != V_INT) { _fdv = 1; break; }
_f_gtype = g_gtype.i;
}
if (_fdv == 0) {
g_gtype = v_int(_f_gtype);
}
}
while (rt_truth(({ Val _or89 = (rt_cmp(g_gtype, v_int(6), "==")); rt_truth(_or89) ? _or89 : (rt_cmp(g_gtype, v_int(7), "==")); }))) {
({ rt_trace_push("scan", 1033); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
return v_null();
}
static Val wrap_c_mi_skip_layout(void *env, Val *args) { (void)env; (void)args; return c_mi_skip_layout(); }
static Fn fob_c_mi_skip_layout = {wrap_c_mi_skip_layout, 0, 0, 0, "mi_skip_layout"};
static Val c_mi_lambda() {
Val *l_lplist = NULL;
Val *l_lnp = NULL;
Val *l_caps = NULL;
Val *l_capn = NULL;
Val *l_cname = NULL;
Val *l_saved_funcs = NULL;
Val *l_saved_caps = NULL;
Val *l_saved_locals = NULL;
Val *l_saved_decl = NULL;
Val *l_saved_infunc = NULL;
Val *l_saved_method = NULL;
Val *l_ci = NULL;
Val *l_ccur = NULL;
Val *l_ck = NULL;
Val *l_li = NULL;
Val *l_lbody = NULL;
({ rt_trace_push("scan", 1040); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_lplist = rt_box_new(v_str_lit(""));
l_lnp = rt_box_new(v_int(0));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 1044); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
while (rt_truth(v_int(1))) {
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv90 = g_gname;
Val _pv91 = v_str_lit(": 第");
Val _pv92 = ({ rt_trace_push("mi_line_at", 1047); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv93 = v_str_lit("行: lambda 参数名应为标识符");
rt_print_val(_pv90); rt_print_sep(); rt_print_val(_pv91); rt_print_sep(); rt_print_val(_pv92); rt_print_sep(); rt_print_val(_pv93); rt_print_nl();
g_gfail = v_bool(1);
return v_str_lit("v_null()");
}
(*l_lplist) = rt_add(rt_add((*l_lplist), g_gtok), v_str_lit("|"));
(*l_lnp) = rt_add((*l_lnp), v_int(1));
({ rt_trace_push("scan", 1053); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 1055); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
({ rt_trace_push("expect_op", 1058); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
}
else {
while (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
(*l_lplist) = rt_add(rt_add((*l_lplist), g_gtok), v_str_lit("|"));
(*l_lnp) = rt_add((*l_lnp), v_int(1));
({ rt_trace_push("scan", 1063); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 1065); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "!="))) {
Val _pv94 = g_gname;
Val _pv95 = v_str_lit(": 第");
Val _pv96 = ({ rt_trace_push("mi_line_at", 1068); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv97 = v_str_lit("行: lambda 参数表后需要冒号，例如 lambda x: x * 2");
rt_print_val(_pv94); rt_print_sep(); rt_print_val(_pv95); rt_print_sep(); rt_print_val(_pv96); rt_print_sep(); rt_print_val(_pv97); rt_print_nl();
g_gfail = v_bool(1);
return v_str_lit("v_null()");
}
({ rt_trace_push("scan", 1074); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_caps = rt_box_new(v_str_lit(""));
if (rt_truth(g_ginfunc)) {
(*l_caps) = rt_add(g_gcaps, g_glocals);
}
l_capn = rt_box_new(({ rt_trace_push("env_count", 1078); Val _tr = c_env_count((*l_caps)); rt_trace_pop(); _tr; }));
g_gclos_seq = rt_add(g_gclos_seq, v_int(1));
l_cname = rt_box_new(rt_add(v_str_lit("clo"), rt_tostr(g_gclos_seq)));
g_gdecls = rt_add(rt_add(rt_add(g_gdecls, v_str_lit("static Val ")), (*l_cname)), v_str_lit("(void *_env, Val *_args);\n"));
({ rt_trace_push("gf_add", 1082); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 1081); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
l_saved_funcs = rt_box_new(rt_sbtext(v_int(0)));
l_saved_caps = rt_box_new(g_gcaps);
l_saved_locals = rt_box_new(g_glocals);
l_saved_decl = rt_box_new(g_gdeclared);
l_saved_infunc = rt_box_new(g_ginfunc);
l_saved_method = rt_box_new(g_gmethod);
rt_sbtrunc(v_int(0), v_int(0));
g_gcaps = (*l_caps);
g_glocals = v_str_lit("");
g_gdeclared = v_str_lit("|");
g_ginfunc = v_bool(1);
g_gmethod = v_bool(0);
g_gclosure_depth = rt_add(g_gclosure_depth, v_int(1));
({ rt_trace_push("gf_add", 1097); Val _tr = c_gf_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 1096); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static Val ")), (*l_cname)), v_str_lit("(void *_env, Val *_args) {\n"))); rt_trace_pop(); _tr; });
l_ci = rt_box_new(v_int(0));
l_ccur = rt_box_new(v_str_lit(""));
l_ck = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_ck), rt_len((*l_caps)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_caps), (*l_ck), rt_add((*l_ck), v_int(1))), v_str_lit("|"), "=="))) {
if (rt_truth(rt_cmp(rt_len((*l_ccur)), v_int(0), ">"))) {
({ rt_trace_push("gf_add", 1104); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 1103); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("Val *c_")), (*l_ccur)), v_str_lit(" = ((Val **)_env)[")), rt_tostr((*l_ci))), v_str_lit("];\n"))); rt_trace_pop(); _tr; });
(*l_ci) = rt_add((*l_ci), v_int(1));
}
(*l_ccur) = v_str_lit("");
}
else {
(*l_ccur) = rt_add((*l_ccur), rt_strcut((*l_caps), (*l_ck), rt_add((*l_ck), v_int(1))));
}
(*l_ck) = rt_add((*l_ck), v_int(1));
}
l_li = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_li), (*l_lnp), "<"))) {
({ rt_trace_push("gf_add", 1112); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 1111); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("Val *l_")), ({ rt_trace_push("list_at", 1111); Val _tr = c_list_at((*l_lplist), (*l_li)); rt_trace_pop(); _tr; })), v_str_lit(" = rt_box_new(_args[")), rt_tostr((*l_li))), v_str_lit("]);\n"))); rt_trace_pop(); _tr; });
g_glocals = rt_add(rt_add(g_glocals, ({ rt_trace_push("list_at", 1112); Val _tr = c_list_at((*l_lplist), (*l_li)); rt_trace_pop(); _tr; })), v_str_lit("|"));
(*l_li) = rt_add((*l_li), v_int(1));
}
l_lbody = rt_box_new(({ rt_trace_push("parse_expr", 1115); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
({ rt_trace_push("gf_add", 1116); Val _tr = c_gf_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 1115); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("return ")), (*l_lbody)), v_str_lit(";\n}\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gf_add", 1117); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 1116); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
g_gclosure = ({ Val _bo31 = g_gclosure; Val _bo32 = rt_sbtext(v_int(0)); rt_add(_bo31, _bo32); });
({ rt_trace_push("gf_restore", 1119); Val _tr = c_gf_restore((*l_saved_funcs)); rt_trace_pop(); _tr; });
g_gcaps = (*l_saved_caps);
g_glocals = (*l_saved_locals);
g_gdeclared = (*l_saved_decl);
g_ginfunc = (*l_saved_infunc);
g_gmethod = (*l_saved_method);
g_gclosure_depth = rt_sub(g_gclosure_depth, v_int(1));
if (rt_truth(rt_cmp((*l_capn), v_int(0), ">"))) {
return rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val *_lem"), rt_tostr(g_gclos_seq)), v_str_lit("[")), rt_tostr((*l_capn))), v_str_lit("] = {")), ({ rt_trace_push("env_ptrs2", 1126); Val _tr = c_env_ptrs2((*l_caps), (*l_saved_caps)); rt_trace_pop(); _tr; })), v_str_lit("}; rt_fn_new(")), (*l_cname)), v_str_lit(", _lem")), rt_tostr(g_gclos_seq)), v_str_lit(", ")), rt_tostr((*l_capn))), v_str_lit(", \"lambda\", ")), rt_tostr((*l_lnp))), v_str_lit("); })"));
}
return rt_add(rt_add(rt_add(rt_add(v_str_lit("({ rt_fn_new("), (*l_cname)), v_str_lit(", 0, 0, \"lambda\", ")), rt_tostr((*l_lnp))), v_str_lit("); })"));
return v_null();
}
static Val wrap_c_mi_lambda(void *env, Val *args) { (void)env; (void)args; return c_mi_lambda(); }
static Fn fob_c_mi_lambda = {wrap_c_mi_lambda, 0, 0, 0, "mi_lambda"};
static Val c_parse_primary0() {
Val *l_t = NULL;
Val *l_ditems = NULL;
Val *l_dcnt = NULL;
Val *l_items = NULL;
Val *l_cnt = NULL;
Val *l_rn = NULL;
Val *l_fep = NULL;
Val *l_base = NULL;
Val *l_emem = NULL;
Val *l_clsname = NULL;
Val *l_cargs = NULL;
Val *l_cn = NULL;
Val *l_args = NULL;
Val *l_narg = NULL;
Val *l_be = NULL;
Val *l_pidx = NULL;
Val *l_mname = NULL;
Val *l_margs = NULL;
Val *l_mn = NULL;
Val *l_iold = NULL;
Val *l_start = NULL;
Val *l_send = NULL;
Val *l_sstep = NULL;
Val *l_e = NULL;
l_t = rt_box_new(g_gtok);
if (rt_truth(rt_cmp((*l_t), v_str_lit("str"), "=="))) {
(*l_t) = v_str_lit("to_str");
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("int"), "=="))) {
(*l_t) = v_str_lit("to_int");
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("{"), "=="))) {
({ rt_trace_push("scan", 1138); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1139); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
l_ditems = rt_box_new(v_str_lit(""));
l_dcnt = rt_box_new(v_int(0));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("}"), "!="))) {
while (rt_truth(v_int(1))) {
if (rt_truth(rt_cmp((*l_dcnt), v_int(0), ">"))) {
(*l_ditems) = rt_add((*l_ditems), v_str_lit(", "));
}
(*l_ditems) = rt_add((*l_ditems), ({ rt_trace_push("parse_expr", 1146); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
({ rt_trace_push("expect_op", 1147); Val _tr = c_expect_op(v_str_lit(":")); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1148); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
(*l_ditems) = rt_add(rt_add((*l_ditems), v_str_lit(", ")), ({ rt_trace_push("parse_expr", 1149); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
(*l_dcnt) = rt_add((*l_dcnt), v_int(1));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 1152); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1153); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("}"), "=="))) {
break;
}
}
else {
break;
}
}
}
({ rt_trace_push("mi_skip_layout", 1158); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 1159); Val _tr = c_expect_op(v_str_lit("}")); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp((*l_dcnt), v_int(0), ">"))) {
return rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_dict_of("), rt_tostr((*l_dcnt))), v_str_lit(", ")), (*l_ditems)), v_str_lit(")"));
}
return v_str_lit("rt_dict_of(0)");
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("["), "=="))) {
({ rt_trace_push("scan", 1165); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1166); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
l_items = rt_box_new(v_str_lit(""));
l_cnt = rt_box_new(v_int(0));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("]"), "!="))) {
(*l_items) = ({ rt_trace_push("parse_expr", 1170); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
(*l_cnt) = v_int(1);
while (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 1173); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1174); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("]"), "=="))) {
break;
}
(*l_items) = rt_add(rt_add((*l_items), v_str_lit(", ")), ({ rt_trace_push("parse_expr", 1177); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
(*l_cnt) = rt_add((*l_cnt), v_int(1));
({ rt_trace_push("mi_skip_layout", 1179); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
}
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("]"), "!="))) {
Val _pv98 = g_gname;
Val _pv99 = v_str_lit(": 第");
Val _pv100 = ({ rt_trace_push("mi_line_at", 1180); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv101 = v_str_lit("行: 数组字面量需要 ]");
rt_print_val(_pv98); rt_print_sep(); rt_print_val(_pv99); rt_print_sep(); rt_print_val(_pv100); rt_print_sep(); rt_print_val(_pv101); rt_print_nl();
g_gfail = v_bool(1);
return v_str_lit("0");
}
({ rt_trace_push("scan", 1184); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp((*l_cnt), v_int(0), ">"))) {
return rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_arr_of("), rt_tostr((*l_cnt))), v_str_lit(", ")), (*l_items)), v_str_lit(")"));
}
return v_str_lit("rt_arr_of(0)");
}
if (rt_truth(rt_cmp(g_gtype, v_int(2), "=="))) {
({ rt_trace_push("scan", 1189); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _bo33 = rt_strfind((*l_t), v_str_lit("."), v_int(0)); Val _bo34 = v_int(0); rt_cmp(_bo33, _bo34, ">="); }))) {
return rt_add(rt_add(v_str_lit("v_float("), (*l_t)), v_str_lit(")"));
}
return rt_add(rt_add(v_str_lit("v_int("), (*l_t)), v_str_lit(")"));
}
if (rt_truth(rt_cmp(g_gtype, v_int(3), "=="))) {
({ rt_trace_push("scan", 1194); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return rt_add(rt_add(v_str_lit("v_str_lit(\""), ({ rt_trace_push("esc_str", 1194); Val _tr = c_esc_str((*l_t)); rt_trace_pop(); _tr; })), v_str_lit("\")"));
}
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
if (rt_truth(rt_cmp((*l_t), v_str_lit("lambda"), "=="))) {
return ({ rt_trace_push("mi_lambda", 1198); Val _tr = c_mi_lambda(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("range"), "=="))) {
({ rt_trace_push("scan", 1200); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 1201); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
l_rn = rt_box_new(({ rt_trace_push("parse_expr", 1202); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
({ rt_trace_push("expect_op", 1203); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
return rt_add(rt_add(v_str_lit("rt_range("), (*l_rn)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("true"), "=="))) {
({ rt_trace_push("scan", 1206); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return v_str_lit("v_bool(1)");
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("false"), "=="))) {
({ rt_trace_push("scan", 1209); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return v_str_lit("v_bool(0)");
}
if (rt_truth(({ Val _or104 = (({ Val _or103 = (({ Val _or102 = (rt_cmp((*l_t), v_str_lit("nil"), "==")); rt_truth(_or102) ? _or102 : (rt_cmp((*l_t), v_str_lit("null"), "==")); })); rt_truth(_or103) ? _or103 : (rt_cmp((*l_t), v_str_lit("none"), "==")); })); rt_truth(_or104) ? _or104 : (rt_cmp((*l_t), v_str_lit("None"), "==")); }))) {
({ rt_trace_push("scan", 1212); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return v_str_lit("v_null()");
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("fileexists"), "=="))) {
({ rt_trace_push("scan", 1216); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 1217); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
l_fep = rt_box_new(({ rt_trace_push("parse_expr", 1218); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
({ rt_trace_push("expect_op", 1219); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
return rt_add(rt_add(v_str_lit("rt_fileexists("), (*l_fep)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("not"), "=="))) {
({ rt_trace_push("scan", 1222); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return rt_add(rt_add(v_str_lit("rt_not("), ({ rt_trace_push("parse_unary", 1222); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
({ rt_trace_push("scan", 1225); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_base = rt_box_new(v_str_lit(""));
g_gassign_kind = v_str_lit("");
if (rt_truth(({ Val _an105 = (rt_cmp(g_gtok, v_str_lit("."), "==")); rt_truth(_an105) ? (({ Val _bo35 = rt_list_has(g_genum_types, (*l_t)); Val _bo36 = v_int(1); rt_cmp(_bo35, _bo36, "=="); })) : _an105; }))) {
({ rt_trace_push("scan", 1230); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_emem = rt_box_new(g_gtok);
({ rt_trace_push("scan", 1232); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_t) = rt_add(rt_add(rt_add(v_str_lit("__enum_"), (*l_t)), v_str_lit("_")), (*l_emem));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("new"), "=="))) {
l_clsname = rt_box_new(g_gtok);
({ rt_trace_push("scan", 1240); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _bo37 = rt_list_has(g_gifs, (*l_clsname)); Val _bo38 = v_int(1); rt_cmp(_bo37, _bo38, "=="); }))) {
Val _pv106 = g_gname;
Val _pv107 = v_str_lit(": 第");
Val _pv108 = ({ rt_trace_push("mi_line_at", 1241); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv109 = v_str_lit("行:");
Val _pv110 = (*l_clsname);
Val _pv111 = v_str_lit("是 interface，不能 new；new 一个实现它的类");
rt_print_val(_pv106); rt_print_sep(); rt_print_val(_pv107); rt_print_sep(); rt_print_val(_pv108); rt_print_sep(); rt_print_val(_pv109); rt_print_sep(); rt_print_val(_pv110); rt_print_sep(); rt_print_val(_pv111); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_str_lit("v_null()");
}
if (rt_truth(({ Val _bo39 = rt_list_has(g_gabs, (*l_clsname)); Val _bo40 = v_int(1); rt_cmp(_bo39, _bo40, "=="); }))) {
Val _pv112 = g_gname;
Val _pv113 = v_str_lit(": 第");
Val _pv114 = ({ rt_trace_push("mi_line_at", 1246); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv115 = v_str_lit("行:");
Val _pv116 = (*l_clsname);
Val _pv117 = v_str_lit("是抽象类，不能 new；new 它的具体子类");
rt_print_val(_pv112); rt_print_sep(); rt_print_val(_pv113); rt_print_sep(); rt_print_val(_pv114); rt_print_sep(); rt_print_val(_pv115); rt_print_sep(); rt_print_val(_pv116); rt_print_sep(); rt_print_val(_pv117); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_str_lit("v_null()");
}
l_cargs = rt_box_new(v_str_lit(""));
l_cn = rt_box_new(v_int(0));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 1254); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1255); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
while (rt_truth(v_int(1))) {
if (rt_truth(rt_cmp((*l_cn), v_int(0), ">"))) {
(*l_cargs) = rt_add((*l_cargs), v_str_lit(", "));
}
(*l_cargs) = rt_add((*l_cargs), ({ rt_trace_push("parse_expr", 1260); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
(*l_cn) = rt_add((*l_cn), v_int(1));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 1263); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1264); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
({ rt_trace_push("mi_skip_layout", 1267); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 1268); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
}
g_gcalln = rt_add(g_gcalln, v_int(1));
if (rt_truth(rt_cmp((*l_cn), v_int(0), ">"))) {
g_gargseq = rt_add(g_gargseq, v_int(1));
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val _ia"), rt_tostr(g_gargseq)), v_str_lit("[")), rt_tostr((*l_cn))), v_str_lit("] = {")), (*l_cargs)), v_str_lit("}; rt_new(\"")), (*l_clsname)), v_str_lit("\", _ia")), rt_tostr(g_gargseq)), v_str_lit(", ")), rt_tostr((*l_cn))), v_str_lit("); })"));
}
else {
(*l_base) = rt_add(rt_add(v_str_lit("rt_new(\""), (*l_clsname)), v_str_lit("\", 0, 0)"));
}
}
else {
if (rt_truth(({ Val _or118 = (rt_cmp((*l_t), v_str_lit("self"), "==")); rt_truth(_or118) ? _or118 : (rt_cmp((*l_t), v_str_lit("this"), "==")); }))) {
(*l_base) = v_str_lit("v_obj(self)");
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("super"), "=="))) {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 1283); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 1284); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
}
g_gsuper_pending = v_bool(1);
(*l_base) = v_str_lit("self");
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 1289); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1290); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
l_args = rt_box_new(v_str_lit(""));
l_narg = rt_box_new(v_int(0));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
while (rt_truth(v_int(1))) {
if (rt_truth(rt_cmp((*l_narg), v_int(0), ">"))) {
(*l_args) = rt_add((*l_args), v_str_lit(", "));
}
(*l_args) = rt_add((*l_args), ({ rt_trace_push("parse_expr", 1297); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
(*l_narg) = rt_add((*l_narg), v_int(1));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 1300); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1301); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
({ rt_trace_push("mi_skip_layout", 1304); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 1305); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp((*l_t), v_str_lit("len"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_len("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("strcut"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_strcut("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("strpad"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_strpad("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("to_num"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_to_num("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(({ Val _or120 = (({ Val _or119 = (rt_cmp((*l_t), v_str_lit("to_str"), "==")); rt_truth(_or119) ? _or119 : (rt_cmp((*l_t), v_str_lit("str"), "==")); })); rt_truth(_or120) ? _or120 : (rt_cmp((*l_t), v_str_lit("to_int"), "==")); }))) {
if (rt_truth(rt_cmp((*l_t), v_str_lit("to_int"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_to_int(rt_to_num("), (*l_args)), v_str_lit("))"));
}
else {
(*l_base) = rt_add(rt_add(v_str_lit("rt_tostr("), (*l_args)), v_str_lit(")"));
}
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("upper"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_upper("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("lower"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_lower("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("trim"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_trim("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("abs"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_abs("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("min"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_min2("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("max"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_max2("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("sign"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_sign("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("clamp"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_clamp("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("fileread"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_fileread("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("filewrite"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_filewrite("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("filemv"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_filemv("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("system"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_system("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("exit"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_exit("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("mem"), "=="))) {
(*l_base) = v_str_lit("rt_mem()");
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("gc"), "=="))) {
(*l_base) = v_str_lit("rt_gc()");
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("sleep"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_sleep("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("div"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_idiv("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(({ Val _or121 = (rt_cmp((*l_t), v_str_lit("type"), "==")); rt_truth(_or121) ? _or121 : (rt_cmp((*l_t), v_str_lit("type_of"), "==")); }))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_type("), (*l_args)), v_str_lit(")"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("args"), "=="))) {
(*l_base) = v_str_lit("rt_args()");
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("exedir"), "=="))) {
(*l_base) = v_str_lit("rt_exedir()");
}
else {
if (rt_truth(({ Val _an122 = (g_ginfunc); rt_truth(_an122) ? (({ Val _bo41 = rt_list_has(g_glocals, (*l_t)); Val _bo42 = v_int(1); rt_cmp(_bo41, _bo42, "=="); })) : _an122; }))) {
(*l_base) = ({ rt_trace_push("call_expr", 1385); Val _tr = c_call_expr(({ rt_trace_push("var_ref", 1384); Val _tr = c_var_ref((*l_t)); rt_trace_pop(); _tr; }), (*l_args), (*l_narg)); rt_trace_pop(); _tr; });
}
else {
if (rt_truth(({ Val _an123 = (g_ginfunc); rt_truth(_an123) ? (rt_cmp(({ rt_trace_push("cap_index", 1386); Val _tr = c_cap_index((*l_t)); rt_trace_pop(); _tr; }), v_int(0), ">=")) : _an123; }))) {
(*l_base) = ({ rt_trace_push("call_expr", 1388); Val _tr = c_call_expr(rt_add(rt_add(v_str_lit("(*c_"), (*l_t)), v_str_lit(")")), (*l_args), (*l_narg)); rt_trace_pop(); _tr; });
}
else {
if (rt_truth(({ rt_trace_push("is_func", 1390); Val _tr = c_is_func((*l_t)); rt_trace_pop(); _tr; }))) {
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ rt_trace_push(\""), (*l_t)), v_str_lit("\", ")), rt_tostr(({ rt_trace_push("mi_line_at", 1390); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; }))), v_str_lit("); Val _tr = c_")), (*l_t)), v_str_lit("(")), (*l_args)), v_str_lit("); rt_trace_pop(); _tr; })"));
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("expect"), "=="))) {
if (rt_truth(rt_cmp((*l_narg), v_int(2), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_expect("), (*l_args)), v_str_lit(", v_str(\"\"))"));
}
else {
(*l_base) = rt_add(rt_add(v_str_lit("rt_expect("), (*l_args)), v_str_lit(")"));
}
}
else {
if (rt_truth(rt_cmp((*l_t), v_str_lit("imporc_module"), "=="))) {
(*l_base) = rt_add(rt_add(v_str_lit("rt_module_new("), (*l_args)), v_str_lit(")"));
}
else {
l_be = rt_box_new(({ rt_trace_push("bi_expr", 1402); Val _tr = c_bi_expr((*l_t), (*l_args), (*l_narg)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_be), v_str_lit(""), "!="))) {
(*l_base) = (*l_be);
}
else {
(*l_base) = ({ rt_trace_push("call_expr", 1407); Val _tr = c_call_expr(rt_add(v_str_lit("g_"), (*l_t)), (*l_args), (*l_narg)); rt_trace_pop(); _tr; });
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
}
else {
if (rt_truth(g_gmethod)) {
l_pidx = rt_box_new(({ rt_trace_push("param_idx", 1410); Val _tr = c_param_idx((*l_t)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_pidx), v_int(0), ">="))) {
(*l_base) = rt_add(rt_add(v_str_lit("args["), rt_tostr((*l_pidx))), v_str_lit("]"));
}
else {
if (rt_truth(({ Val _an124 = (g_ginfunc); rt_truth(_an124) ? (({ Val _bo43 = rt_list_has(g_glocals, (*l_t)); Val _bo44 = v_int(1); rt_cmp(_bo43, _bo44, "=="); })) : _an124; }))) {
(*l_base) = ({ rt_trace_push("var_ref", 1415); Val _tr = c_var_ref((*l_t)); rt_trace_pop(); _tr; });
}
else {
if (rt_truth(({ Val _an125 = (g_ginfunc); rt_truth(_an125) ? (rt_cmp(({ rt_trace_push("cap_index", 1416); Val _tr = c_cap_index((*l_t)); rt_trace_pop(); _tr; }), v_int(0), ">=")) : _an125; }))) {
(*l_base) = rt_add(rt_add(v_str_lit("(*c_"), (*l_t)), v_str_lit(")"));
}
else {
(*l_base) = rt_add(v_str_lit("g_"), (*l_t));
}
}
}
}
else {
if (rt_truth(({ Val _an126 = (g_ginfunc); rt_truth(_an126) ? (({ Val _bo45 = rt_list_has(g_glocals, (*l_t)); Val _bo46 = v_int(1); rt_cmp(_bo45, _bo46, "=="); })) : _an126; }))) {
(*l_base) = ({ rt_trace_push("var_ref", 1423); Val _tr = c_var_ref((*l_t)); rt_trace_pop(); _tr; });
}
else {
if (rt_truth(({ Val _an127 = (g_ginfunc); rt_truth(_an127) ? (rt_cmp(({ rt_trace_push("cap_index", 1424); Val _tr = c_cap_index((*l_t)); rt_trace_pop(); _tr; }), v_int(0), ">=")) : _an127; }))) {
(*l_base) = rt_add(rt_add(v_str_lit("(*c_"), (*l_t)), v_str_lit(")"));
}
else {
if (rt_truth(({ rt_trace_push("is_func", 1430); Val _tr = c_is_func((*l_t)); rt_trace_pop(); _tr; }))) {
(*l_base) = rt_add(rt_add(v_str_lit("v_fn(&fob_c_"), (*l_t)), v_str_lit(")"));
}
else {
(*l_base) = rt_add(v_str_lit("g_"), (*l_t));
}
}
}
}
g_gassign_kind = v_str_lit("var");
g_gassign_name = (*l_base);
g_gassign_raw = (*l_t);
}
}
}
}
while (rt_truth(({ Val _or128 = (rt_cmp(g_gtok, v_str_lit("."), "==")); rt_truth(_or128) ? _or128 : (rt_cmp(g_gtok, v_str_lit("["), "==")); }))) {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("."), "=="))) {
({ rt_trace_push("scan", 1440); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_mname = rt_box_new(g_gtok);
({ rt_trace_push("scan", 1442); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 1444); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_margs = rt_box_new(v_str_lit(""));
l_mn = rt_box_new(v_int(0));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
while (rt_truth(v_int(1))) {
if (rt_truth(rt_cmp((*l_mn), v_int(0), ">"))) {
(*l_margs) = rt_add((*l_margs), v_str_lit(", "));
}
(*l_margs) = rt_add((*l_margs), ({ rt_trace_push("parse_expr", 1451); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
(*l_mn) = rt_add((*l_mn), v_int(1));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 1454); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
({ rt_trace_push("expect_op", 1457); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_gassign_kind = v_str_lit("");
g_gcalln = rt_add(g_gcalln, v_int(1));
if (rt_truth(g_gsuper_pending)) {
if (rt_truth(rt_cmp((*l_mn), v_int(0), ">"))) {
g_gargseq = rt_add(g_gargseq, v_int(1));
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val _ia"), rt_tostr(g_gargseq)), v_str_lit("[")), rt_tostr((*l_mn))), v_str_lit("] = {")), (*l_margs)), v_str_lit("}; rt_supercall(")), (*l_base)), v_str_lit(", \"")), g_gcur_cls), v_str_lit("\", \"")), (*l_mname)), v_str_lit("\", _ia")), rt_tostr(g_gargseq)), v_str_lit(", ")), rt_tostr((*l_mn))), v_str_lit("); })"));
}
else {
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_supercall("), (*l_base)), v_str_lit(", \"")), g_gcur_cls), v_str_lit("\", \"")), (*l_mname)), v_str_lit("\", 0, 0)"));
}
g_gsuper_pending = v_bool(0);
}
else {
if (rt_truth(rt_cmp((*l_mn), v_int(0), ">"))) {
g_gargseq = rt_add(g_gargseq, v_int(1));
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val _ia"), rt_tostr(g_gargseq)), v_str_lit("[")), rt_tostr((*l_mn))), v_str_lit("] = {")), (*l_margs)), v_str_lit("}; rt_method(")), (*l_base)), v_str_lit(", \"")), (*l_mname)), v_str_lit("\", _ia")), rt_tostr(g_gargseq)), v_str_lit(", ")), rt_tostr((*l_mn))), v_str_lit("); })"));
}
else {
(*l_base) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_method("), (*l_base)), v_str_lit(", \"")), (*l_mname)), v_str_lit("\", 0, 0)"));
}
}
}
else {
if (rt_truth(g_gsuper_pending)) {
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_supercall("), (*l_base)), v_str_lit(", \"")), g_gcur_cls), v_str_lit("\", \"")), (*l_mname)), v_str_lit("\", 0, 0)"));
g_gsuper_pending = v_bool(0);
}
else {
g_gassign_kind = v_str_lit("prop");
g_gassign_base = (*l_base);
g_gassign_prop = (*l_mname);
(*l_base) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_getattr("), (*l_base)), v_str_lit(", \"")), (*l_mname)), v_str_lit("\")"));
}
}
}
else {
({ rt_trace_push("scan", 1485); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_iold = rt_box_new((*l_base));
l_start = rt_box_new(v_str_lit("v_null()"));
if (rt_truth(({ Val _an129 = (rt_cmp(g_gtok, v_str_lit(":"), "!=")); rt_truth(_an129) ? (rt_cmp(g_gtok, v_str_lit("]"), "!=")) : _an129; }))) {
(*l_start) = ({ rt_trace_push("parse_expr", 1489); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
({ rt_trace_push("scan", 1491); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_send = rt_box_new(v_str_lit("v_null()"));
if (rt_truth(({ Val _an130 = (rt_cmp(g_gtok, v_str_lit(":"), "!=")); rt_truth(_an130) ? (rt_cmp(g_gtok, v_str_lit("]"), "!=")) : _an130; }))) {
(*l_send) = ({ rt_trace_push("parse_expr", 1494); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
l_sstep = rt_box_new(v_str_lit("v_null()"));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
({ rt_trace_push("scan", 1497); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("]"), "!="))) {
(*l_sstep) = ({ rt_trace_push("parse_expr", 1499); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
}
({ rt_trace_push("expect_op", 1500); Val _tr = c_expect_op(v_str_lit("]")); rt_trace_pop(); _tr; });
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_slice("), (*l_iold)), v_str_lit(", ")), (*l_start)), v_str_lit(", ")), (*l_send)), v_str_lit(", ")), (*l_sstep)), v_str_lit(")"));
g_gassign_kind = v_str_lit("");
}
else {
({ rt_trace_push("expect_op", 1504); Val _tr = c_expect_op(v_str_lit("]")); rt_trace_pop(); _tr; });
(*l_base) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_index("), (*l_iold)), v_str_lit(", ")), (*l_start)), v_str_lit(")"));
g_gassign_kind = v_str_lit("idx");
g_gassign_base = (*l_iold);
g_gassign_idx = (*l_start);
}
}
}
return (*l_base);
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 1511); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_e = rt_box_new(({ rt_trace_push("parse_expr", 1512); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
({ rt_trace_push("expect_op", 1513); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
return (*l_e);
}
Val _pv131 = g_gname;
Val _pv132 = v_str_lit(": 第");
Val _pv133 = ({ rt_trace_push("mi_line_at", 1514); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv134 = v_str_lit("行: 表达式错误 token=");
Val _pv135 = (*l_t);
rt_print_val(_pv131); rt_print_sep(); rt_print_val(_pv132); rt_print_sep(); rt_print_val(_pv133); rt_print_sep(); rt_print_val(_pv134); rt_print_sep(); rt_print_val(_pv135); rt_print_nl();
g_gfail = v_bool(1);
return v_str_lit("");
return v_null();
}
static Val wrap_c_parse_primary0(void *env, Val *args) { (void)env; (void)args; return c_parse_primary0(); }
static Fn fob_c_parse_primary0 = {wrap_c_parse_primary0, 0, 0, 0, "parse_primary0"};
static Val c_parse_primary() {
Val *l_base = NULL;
Val *l_pargs = NULL;
Val *l_pn = NULL;
Val *l_ibase = NULL;
Val *l_istart = NULL;
Val *l_iend = NULL;
Val *l_istep = NULL;
l_base = rt_box_new(({ rt_trace_push("parse_primary0", 1523); Val _tr = c_parse_primary0(); rt_trace_pop(); _tr; }));
while (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 1525); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1526); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
l_pargs = rt_box_new(v_str_lit(""));
l_pn = rt_box_new(v_int(0));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
while (rt_truth(v_int(1))) {
if (rt_truth(rt_cmp((*l_pn), v_int(0), ">"))) {
(*l_pargs) = rt_add((*l_pargs), v_str_lit(", "));
}
(*l_pargs) = rt_add((*l_pargs), ({ rt_trace_push("parse_expr", 1533); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
(*l_pn) = rt_add((*l_pn), v_int(1));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 1536); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1537); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
({ rt_trace_push("mi_skip_layout", 1540); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
Val _pv136 = g_gname;
Val _pv137 = v_str_lit(": 第");
Val _pv138 = ({ rt_trace_push("mi_line_at", 1541); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv139 = v_str_lit("行: 调用实参表需要 )");
rt_print_val(_pv136); rt_print_sep(); rt_print_val(_pv137); rt_print_sep(); rt_print_val(_pv138); rt_print_sep(); rt_print_val(_pv139); rt_print_nl();
g_gfail = v_bool(1);
return (*l_base);
}
({ rt_trace_push("scan", 1545); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_gcalln = rt_add(g_gcalln, v_int(1));
if (rt_truth(rt_cmp((*l_pn), v_int(0), ">"))) {
g_gargseq = rt_add(g_gargseq, v_int(1));
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val _ia"), rt_tostr(g_gargseq)), v_str_lit("[")), rt_tostr((*l_pn))), v_str_lit("] = {")), (*l_pargs)), v_str_lit("}; rt_call(")), (*l_base)), v_str_lit(", _ia")), rt_tostr(g_gargseq)), v_str_lit(", ")), rt_tostr((*l_pn))), v_str_lit("); })"));
}
else {
(*l_base) = rt_add(rt_add(v_str_lit("rt_call("), (*l_base)), v_str_lit(", 0, 0)"));
}
}
while (rt_truth(rt_cmp(g_gtok, v_str_lit("["), "=="))) {
({ rt_trace_push("scan", 1556); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1557); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
l_ibase = rt_box_new((*l_base));
l_istart = rt_box_new(v_str_lit("v_null()"));
if (rt_truth(({ Val _an140 = (rt_cmp(g_gtok, v_str_lit(":"), "!=")); rt_truth(_an140) ? (rt_cmp(g_gtok, v_str_lit("]"), "!=")) : _an140; }))) {
(*l_istart) = ({ rt_trace_push("parse_expr", 1561); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
({ rt_trace_push("scan", 1563); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_iend = rt_box_new(v_str_lit("v_null()"));
if (rt_truth(({ Val _an141 = (rt_cmp(g_gtok, v_str_lit(":"), "!=")); rt_truth(_an141) ? (rt_cmp(g_gtok, v_str_lit("]"), "!=")) : _an141; }))) {
(*l_iend) = ({ rt_trace_push("parse_expr", 1566); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
l_istep = rt_box_new(v_str_lit("v_null()"));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
({ rt_trace_push("scan", 1569); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("]"), "!="))) {
(*l_istep) = ({ rt_trace_push("parse_expr", 1571); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
}
({ rt_trace_push("expect_op", 1572); Val _tr = c_expect_op(v_str_lit("]")); rt_trace_pop(); _tr; });
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_slice("), (*l_ibase)), v_str_lit(", ")), (*l_istart)), v_str_lit(", ")), (*l_iend)), v_str_lit(", ")), (*l_istep)), v_str_lit(")"));
}
else {
({ rt_trace_push("expect_op", 1575); Val _tr = c_expect_op(v_str_lit("]")); rt_trace_pop(); _tr; });
(*l_base) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_index("), (*l_ibase)), v_str_lit(", ")), (*l_istart)), v_str_lit(")"));
}
}
return (*l_base);
return v_null();
}
static Val wrap_c_parse_primary(void *env, Val *args) { (void)env; (void)args; return c_parse_primary(); }
static Fn fob_c_parse_primary = {wrap_c_parse_primary, 0, 0, 0, "parse_primary"};
static Val c_parse_unary() {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("-"), "=="))) {
({ rt_trace_push("scan", 1581); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return rt_add(rt_add(v_str_lit("rt_neg("), ({ rt_trace_push("parse_unary", 1581); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("!"), "=="))) {
({ rt_trace_push("scan", 1584); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return rt_add(rt_add(v_str_lit("rt_not("), ({ rt_trace_push("parse_unary", 1584); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
return ({ rt_trace_push("parse_primary", 1587); Val _tr = c_parse_primary(); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_parse_unary(void *env, Val *args) { (void)env; (void)args; return c_parse_unary(); }
static Fn fob_c_parse_unary = {wrap_c_parse_unary, 0, 0, 0, "parse_unary"};
static Val c_parse_mul() {
Val *l_c0 = NULL;
Val *l_a = NULL;
Val *l_la = NULL;
Val *l_rbm = NULL;
Val *l_rbd = NULL;
Val *l_rbr = NULL;
l_c0 = rt_box_new(g_gcalln);
l_a = rt_box_new(({ rt_trace_push("parse_unary", 1590); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; }));
l_la = rt_box_new(rt_cmp(g_gcalln, (*l_c0), ">"));
while (rt_truth(v_int(1))) {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("*"), "=="))) {
({ rt_trace_push("scan", 1594); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_c0) = g_gcalln;
l_rbm = rt_box_new(({ rt_trace_push("parse_unary", 1596); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; }));
(*l_a) = ({ rt_trace_push("bo_seq", 1597); Val _tr = c_bo_seq((*l_a), (*l_la), (*l_rbm), rt_cmp(g_gcalln, (*l_c0), ">"), v_str_lit("mul"), v_str_lit("")); rt_trace_pop(); _tr; });
(*l_la) = ({ Val _or142 = ((*l_la)); rt_truth(_or142) ? _or142 : (rt_cmp(g_gcalln, (*l_c0), ">")); });
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("/"), "=="))) {
({ rt_trace_push("scan", 1601); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_c0) = g_gcalln;
l_rbd = rt_box_new(({ rt_trace_push("parse_unary", 1603); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; }));
(*l_a) = ({ rt_trace_push("bo_seq", 1604); Val _tr = c_bo_seq((*l_a), (*l_la), (*l_rbd), rt_cmp(g_gcalln, (*l_c0), ">"), v_str_lit("div"), v_str_lit("")); rt_trace_pop(); _tr; });
(*l_la) = ({ Val _or143 = ((*l_la)); rt_truth(_or143) ? _or143 : (rt_cmp(g_gcalln, (*l_c0), ">")); });
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("%"), "=="))) {
({ rt_trace_push("scan", 1608); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_c0) = g_gcalln;
l_rbr = rt_box_new(({ rt_trace_push("parse_unary", 1610); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; }));
(*l_a) = ({ rt_trace_push("bo_seq", 1611); Val _tr = c_bo_seq((*l_a), (*l_la), (*l_rbr), rt_cmp(g_gcalln, (*l_c0), ">"), v_str_lit("mod"), v_str_lit("")); rt_trace_pop(); _tr; });
(*l_la) = ({ Val _or144 = ((*l_la)); rt_truth(_or144) ? _or144 : (rt_cmp(g_gcalln, (*l_c0), ">")); });
}
else {
break;
}
}
}
}
return (*l_a);
return v_null();
}
static Val wrap_c_parse_mul(void *env, Val *args) { (void)env; (void)args; return c_parse_mul(); }
static Fn fob_c_parse_mul = {wrap_c_parse_mul, 0, 0, 0, "parse_mul"};
static Val c_parse_add() {
Val *l_c0 = NULL;
Val *l_a = NULL;
Val *l_la = NULL;
Val *l_rba = NULL;
Val *l_rbs = NULL;
l_c0 = rt_box_new(g_gcalln);
l_a = rt_box_new(({ rt_trace_push("parse_mul", 1619); Val _tr = c_parse_mul(); rt_trace_pop(); _tr; }));
l_la = rt_box_new(rt_cmp(g_gcalln, (*l_c0), ">"));
while (rt_truth(v_int(1))) {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("+"), "=="))) {
({ rt_trace_push("scan", 1623); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_c0) = g_gcalln;
l_rba = rt_box_new(({ rt_trace_push("parse_mul", 1625); Val _tr = c_parse_mul(); rt_trace_pop(); _tr; }));
(*l_a) = ({ rt_trace_push("bo_seq", 1626); Val _tr = c_bo_seq((*l_a), (*l_la), (*l_rba), rt_cmp(g_gcalln, (*l_c0), ">"), v_str_lit("add"), v_str_lit("")); rt_trace_pop(); _tr; });
(*l_la) = ({ Val _or145 = ((*l_la)); rt_truth(_or145) ? _or145 : (rt_cmp(g_gcalln, (*l_c0), ">")); });
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("-"), "=="))) {
({ rt_trace_push("scan", 1630); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_c0) = g_gcalln;
l_rbs = rt_box_new(({ rt_trace_push("parse_mul", 1632); Val _tr = c_parse_mul(); rt_trace_pop(); _tr; }));
(*l_a) = ({ rt_trace_push("bo_seq", 1633); Val _tr = c_bo_seq((*l_a), (*l_la), (*l_rbs), rt_cmp(g_gcalln, (*l_c0), ">"), v_str_lit("sub"), v_str_lit("")); rt_trace_pop(); _tr; });
(*l_la) = ({ Val _or146 = ((*l_la)); rt_truth(_or146) ? _or146 : (rt_cmp(g_gcalln, (*l_c0), ">")); });
}
else {
break;
}
}
}
return (*l_a);
return v_null();
}
static Val wrap_c_parse_add(void *env, Val *args) { (void)env; (void)args; return c_parse_add(); }
static Fn fob_c_parse_add = {wrap_c_parse_add, 0, 0, 0, "parse_add"};
static Val c_parse_cmp() {
Val *l_c0 = NULL;
Val *l_a = NULL;
Val *l_la = NULL;
Val *l_op = NULL;
Val *l_rbc = NULL;
Val *l_rbi = NULL;
Val *l_rbn = NULL;
l_c0 = rt_box_new(g_gcalln);
l_a = rt_box_new(({ rt_trace_push("parse_add", 1641); Val _tr = c_parse_add(); rt_trace_pop(); _tr; }));
l_la = rt_box_new(rt_cmp(g_gcalln, (*l_c0), ">"));
while (rt_truth(v_int(1))) {
if (rt_truth(({ Val _or151 = (({ Val _or150 = (({ Val _or149 = (({ Val _or148 = (({ Val _or147 = (rt_cmp(g_gtok, v_str_lit("=="), "==")); rt_truth(_or147) ? _or147 : (rt_cmp(g_gtok, v_str_lit("!="), "==")); })); rt_truth(_or148) ? _or148 : (rt_cmp(g_gtok, v_str_lit("<"), "==")); })); rt_truth(_or149) ? _or149 : (rt_cmp(g_gtok, v_str_lit(">"), "==")); })); rt_truth(_or150) ? _or150 : (rt_cmp(g_gtok, v_str_lit("<="), "==")); })); rt_truth(_or151) ? _or151 : (rt_cmp(g_gtok, v_str_lit(">="), "==")); }))) {
l_op = rt_box_new(g_gtok);
({ rt_trace_push("scan", 1646); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_c0) = g_gcalln;
l_rbc = rt_box_new(({ rt_trace_push("parse_add", 1648); Val _tr = c_parse_add(); rt_trace_pop(); _tr; }));
(*l_a) = ({ rt_trace_push("bo_seq", 1649); Val _tr = c_bo_seq((*l_a), (*l_la), (*l_rbc), rt_cmp(g_gcalln, (*l_c0), ">"), v_str_lit("cmp"), (*l_op)); rt_trace_pop(); _tr; });
(*l_la) = ({ Val _or152 = ((*l_la)); rt_truth(_or152) ? _or152 : (rt_cmp(g_gcalln, (*l_c0), ">")); });
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("in"), "=="))) {
({ rt_trace_push("scan", 1655); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_c0) = g_gcalln;
l_rbi = rt_box_new(({ rt_trace_push("parse_add", 1657); Val _tr = c_parse_add(); rt_trace_pop(); _tr; }));
(*l_a) = ({ rt_trace_push("bo_seq", 1658); Val _tr = c_bo_seq((*l_a), (*l_la), (*l_rbi), rt_cmp(g_gcalln, (*l_c0), ">"), v_str_lit("in"), v_str_lit("")); rt_trace_pop(); _tr; });
(*l_la) = ({ Val _or153 = ((*l_la)); rt_truth(_or153) ? _or153 : (rt_cmp(g_gcalln, (*l_c0), ">")); });
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("not"), "=="))) {
({ rt_trace_push("scan", 1663); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("in"), "!="))) {
Val _pv154 = g_gname;
Val _pv155 = v_str_lit(": 第");
Val _pv156 = ({ rt_trace_push("mi_line_at", 1664); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv157 = v_str_lit("行: not 后面应跟 in");
rt_print_val(_pv154); rt_print_sep(); rt_print_val(_pv155); rt_print_sep(); rt_print_val(_pv156); rt_print_sep(); rt_print_val(_pv157); rt_print_nl();
g_gfail = v_bool(1);
return (*l_a);
}
({ rt_trace_push("scan", 1668); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_c0) = g_gcalln;
l_rbn = rt_box_new(({ rt_trace_push("parse_add", 1670); Val _tr = c_parse_add(); rt_trace_pop(); _tr; }));
(*l_a) = ({ rt_trace_push("bo_seq", 1671); Val _tr = c_bo_seq((*l_a), (*l_la), (*l_rbn), rt_cmp(g_gcalln, (*l_c0), ">"), v_str_lit("notin"), v_str_lit("")); rt_trace_pop(); _tr; });
(*l_la) = ({ Val _or158 = ((*l_la)); rt_truth(_or158) ? _or158 : (rt_cmp(g_gcalln, (*l_c0), ">")); });
}
else {
break;
}
}
}
}
return (*l_a);
return v_null();
}
static Val wrap_c_parse_cmp(void *env, Val *args) { (void)env; (void)args; return c_parse_cmp(); }
static Fn fob_c_parse_cmp = {wrap_c_parse_cmp, 0, 0, 0, "parse_cmp"};
static Val c_parse_not() {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("not"), "=="))) {
({ rt_trace_push("scan", 1682); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return rt_add(rt_add(v_str_lit("rt_not("), ({ rt_trace_push("parse_not", 1682); Val _tr = c_parse_not(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
return ({ rt_trace_push("parse_cmp", 1685); Val _tr = c_parse_cmp(); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_parse_not(void *env, Val *args) { (void)env; (void)args; return c_parse_not(); }
static Fn fob_c_parse_not = {wrap_c_parse_not, 0, 0, 0, "parse_not"};
static Val c_parse_and() {
Val *l_a = NULL;
Val *l_lb = NULL;
l_a = rt_box_new(({ rt_trace_push("parse_not", 1687); Val _tr = c_parse_not(); rt_trace_pop(); _tr; }));
while (rt_truth(rt_cmp(g_gtok, v_str_lit("and"), "=="))) {
({ rt_trace_push("scan", 1691); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_gtmp = rt_add(g_gtmp, v_int(1));
l_lb = rt_box_new(rt_add(v_str_lit("_an"), rt_tostr(g_gtmp)));
(*l_a) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val "), (*l_lb)), v_str_lit(" = (")), (*l_a)), v_str_lit("); rt_truth(")), (*l_lb)), v_str_lit(") ? (")), ({ rt_trace_push("parse_not", 1693); Val _tr = c_parse_not(); rt_trace_pop(); _tr; })), v_str_lit(") : ")), (*l_lb)), v_str_lit("; })"));
}
return (*l_a);
return v_null();
}
static Val wrap_c_parse_and(void *env, Val *args) { (void)env; (void)args; return c_parse_and(); }
static Fn fob_c_parse_and = {wrap_c_parse_and, 0, 0, 0, "parse_and"};
static Val c_parse_or() {
Val *l_a = NULL;
Val *l_lb2 = NULL;
l_a = rt_box_new(({ rt_trace_push("parse_and", 1698); Val _tr = c_parse_and(); rt_trace_pop(); _tr; }));
while (rt_truth(rt_cmp(g_gtok, v_str_lit("or"), "=="))) {
({ rt_trace_push("scan", 1701); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_gtmp = rt_add(g_gtmp, v_int(1));
l_lb2 = rt_box_new(rt_add(v_str_lit("_or"), rt_tostr(g_gtmp)));
(*l_a) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val "), (*l_lb2)), v_str_lit(" = (")), (*l_a)), v_str_lit("); rt_truth(")), (*l_lb2)), v_str_lit(") ? ")), (*l_lb2)), v_str_lit(" : (")), ({ rt_trace_push("parse_and", 1703); Val _tr = c_parse_and(); rt_trace_pop(); _tr; })), v_str_lit("); })"));
}
return (*l_a);
return v_null();
}
static Val wrap_c_parse_or(void *env, Val *args) { (void)env; (void)args; return c_parse_or(); }
static Fn fob_c_parse_or = {wrap_c_parse_or, 0, 0, 0, "parse_or"};
static Val c_mi_has_cn_decl(Val p0) {
Val *l_src = rt_box_new(p0);
Val *l_i = NULL;
Val *l_n = NULL;
Val *l_bol = NULL;
Val *l_c = NULL;
Val *l_rest = NULL;
l_i = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_src)));
l_bol = rt_box_new(v_bool(1));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
l_c = rt_box_new(rt_strcut((*l_src), (*l_i), rt_add((*l_i), v_int(1))));
if (rt_truth(({ Val _an159 = ((*l_bol)); rt_truth(_an159) ? (({ Val _or160 = (rt_cmp((*l_c), v_str_lit(" "), "==")); rt_truth(_or160) ? _or160 : (rt_cmp((*l_c), v_str_lit("\t"), "==")); })) : _an159; }))) {
(*l_i) = rt_add((*l_i), v_int(1));
}
else {
if (rt_truth((*l_bol))) {
l_rest = rt_box_new(rt_strcut((*l_src), (*l_i), rt_add((*l_i), v_int(8))));
if (rt_truth(({ Val _or164 = (({ Val _or163 = (({ Val _or162 = (({ Val _or161 = (({ Val _bo47 = rt_strfind((*l_rest), v_str_lit("函数 "), v_int(0)); Val _bo48 = v_int(0); rt_cmp(_bo47, _bo48, "=="); })); rt_truth(_or161) ? _or161 : (({ Val _bo49 = rt_strfind((*l_rest), v_str_lit("变量 "), v_int(0)); Val _bo50 = v_int(0); rt_cmp(_bo49, _bo50, "=="); })); })); rt_truth(_or162) ? _or162 : (({ Val _bo51 = rt_strfind((*l_rest), v_str_lit("如果 "), v_int(0)); Val _bo52 = v_int(0); rt_cmp(_bo51, _bo52, "=="); })); })); rt_truth(_or163) ? _or163 : (({ Val _bo53 = rt_strfind((*l_rest), v_str_lit("断言 "), v_int(0)); Val _bo54 = v_int(0); rt_cmp(_bo53, _bo54, "=="); })); })); rt_truth(_or164) ? _or164 : (({ Val _bo55 = rt_strfind((*l_rest), v_str_lit("否则"), v_int(0)); Val _bo56 = v_int(0); rt_cmp(_bo55, _bo56, "=="); })); }))) {
return v_bool(1);
}
(*l_bol) = v_bool(0);
(*l_i) = rt_add((*l_i), v_int(1));
}
else {
if (rt_truth(rt_cmp((*l_c), v_str_lit("\n"), "=="))) {
(*l_bol) = v_bool(1);
}
(*l_i) = rt_add((*l_i), v_int(1));
}
}
}
return v_bool(0);
return v_null();
}
static Val wrap_c_mi_has_cn_decl(void *env, Val *args) { (void)env; (void)args; return c_mi_has_cn_decl(args[0]); }
static Fn fob_c_mi_has_cn_decl = {wrap_c_mi_has_cn_decl, 0, 0, 1, "mi_has_cn_decl"};
static Val c_mi_cnmap(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_hit = NULL;
Val *l_v0 = NULL;
Val *l_v1 = NULL;
l_hit = rt_box_new(rt_strfind(g_gcntbl, rt_add(rt_add(v_str_lit(","), (*l_s)), v_str_lit("=")), v_int(0)));
if (rt_truth(rt_cmp((*l_hit), v_int(0), "<"))) {
return (*l_s);
}
l_v0 = rt_box_new(rt_add(rt_add((*l_hit), rt_len((*l_s))), v_int(2)));
l_v1 = rt_box_new((*l_v0));
while (rt_truth(({ Val _an165 = (rt_cmp((*l_v1), rt_len(g_gcntbl), "<")); rt_truth(_an165) ? (rt_cmp(rt_strcut(g_gcntbl, (*l_v1), rt_add((*l_v1), v_int(1))), v_str_lit(","), "!=")) : _an165; }))) {
(*l_v1) = rt_add((*l_v1), v_int(1));
}
return rt_strcut(g_gcntbl, (*l_v0), (*l_v1));
return v_null();
}
static Val wrap_c_mi_cnmap(void *env, Val *args) { (void)env; (void)args; return c_mi_cnmap(args[0]); }
static Fn fob_c_mi_cnmap = {wrap_c_mi_cnmap, 0, 0, 1, "mi_cnmap"};
static Val c_mi_interp(Val p0) {
Val *l_src = rt_box_new(p0);
Val *l_res = NULL;
Val *l_i = NULL;
Val *l_n = NULL;
Val *l_lasti = NULL;
Val *l_cb = NULL;
Val *l_qb = NULL;
Val *l_j = NULL;
Val *l_fin = NULL;
Val *l_db = NULL;
Val *l_lit = NULL;
if (rt_truth(({ Val _bo57 = rt_strfind((*l_src), v_str_lit("{"), v_int(0)); Val _bo58 = v_int(0); rt_cmp(_bo57, _bo58, "<"); }))) {
return (*l_src);
}
l_res = rt_box_new(v_str_lit(""));
l_i = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_src)));
l_lasti = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
l_cb = rt_box_new(rt_strbyte((*l_src), (*l_i)));
if (rt_truth(({ Val _an167 = (({ Val _an166 = (rt_cmp((*l_cb), v_int(47), "==")); rt_truth(_an166) ? (rt_cmp(rt_add((*l_i), v_int(1)), (*l_n), "<")) : _an166; })); rt_truth(_an167) ? (({ Val _bo59 = rt_strbyte((*l_src), rt_add((*l_i), v_int(1))); Val _bo60 = v_int(47); rt_cmp(_bo59, _bo60, "=="); })) : _an167; }))) {
while (rt_truth(({ Val _an168 = (rt_cmp((*l_i), (*l_n), "<")); rt_truth(_an168) ? (({ Val _bo61 = rt_strbyte((*l_src), (*l_i)); Val _bo62 = v_int(10); rt_cmp(_bo61, _bo62, "!="); })) : _an168; }))) {
(*l_i) = rt_add((*l_i), v_int(1));
}
}
else {
if (rt_truth(({ Val _or169 = (rt_cmp((*l_cb), v_int(34), "==")); rt_truth(_or169) ? _or169 : (rt_cmp((*l_cb), v_int(39), "==")); }))) {
l_qb = rt_box_new((*l_cb));
l_j = rt_box_new(rt_add((*l_i), v_int(1)));
l_fin = rt_box_new(v_int(0));
while (rt_truth(({ Val _an170 = (rt_cmp((*l_j), (*l_n), "<")); rt_truth(_an170) ? (rt_cmp((*l_fin), v_int(0), "==")) : _an170; }))) {
l_db = rt_box_new(rt_strbyte((*l_src), (*l_j)));
if (rt_truth(rt_cmp((*l_db), v_int(92), "=="))) {
(*l_j) = rt_add((*l_j), v_int(2));
}
else {
if (rt_truth(rt_cmp((*l_db), (*l_qb), "=="))) {
(*l_fin) = v_int(1);
(*l_j) = rt_add((*l_j), v_int(1));
}
else {
(*l_j) = rt_add((*l_j), v_int(1));
}
}
}
l_lit = rt_box_new(rt_strcut((*l_src), rt_add((*l_i), v_int(1)), (*l_j)));
if (rt_truth(rt_cmp((*l_fin), v_int(1), "=="))) {
(*l_lit) = rt_strcut((*l_src), rt_add((*l_i), v_int(1)), rt_sub((*l_j), v_int(1)));
}
if (rt_truth(({ Val _bo63 = rt_strfind((*l_lit), v_str_lit("{"), v_int(0)); Val _bo64 = v_int(0); rt_cmp(_bo63, _bo64, "<"); }))) {
(*l_i) = (*l_j);
}
else {
(*l_res) = rt_add((*l_res), rt_strcut((*l_src), (*l_lasti), (*l_i)));
(*l_res) = rt_add(rt_add(rt_add((*l_res), v_str_lit("(")), ({ rt_trace_push("mi_interp_parts", 1782); Val _tr = c_mi_interp_parts((*l_lit)); rt_trace_pop(); _tr; })), v_str_lit(")"));
(*l_lasti) = (*l_j);
(*l_i) = (*l_j);
}
}
else {
(*l_i) = rt_add((*l_i), v_int(1));
}
}
}
(*l_res) = rt_add((*l_res), rt_strcut((*l_src), (*l_lasti), (*l_n)));
return (*l_res);
return v_null();
}
static Val wrap_c_mi_interp(void *env, Val *args) { (void)env; (void)args; return c_mi_interp(args[0]); }
static Fn fob_c_mi_interp = {wrap_c_mi_interp, 0, 0, 1, "mi_interp"};
static Val c_mi_wordchar(Val p0) {
Val *l_c = rt_box_new(p0);
if (rt_truth(({ Val _bo65 = rt_strfind(v_str_lit("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_"), (*l_c), v_int(0)); Val _bo66 = v_int(0); rt_cmp(_bo65, _bo66, ">="); }))) {
return v_int(1);
}
return v_int(0);
return v_null();
}
static Val wrap_c_mi_wordchar(void *env, Val *args) { (void)env; (void)args; return c_mi_wordchar(args[0]); }
static Fn fob_c_mi_wordchar = {wrap_c_mi_wordchar, 0, 0, 1, "mi_wordchar"};
static Val c_mi_has_bare_space(Val p0) {
Val *l_ex = rt_box_new(p0);
Val *l_k2 = NULL;
Val *l_ln2 = NULL;
Val *l_pb = NULL;
Val *l_pa = NULL;
l_k2 = rt_box_new(v_int(1));
l_ln2 = rt_box_new(rt_len((*l_ex)));
while (rt_truth(rt_cmp((*l_k2), rt_sub((*l_ln2), v_int(1)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_ex), (*l_k2), rt_add((*l_k2), v_int(1))), v_str_lit(" "), "=="))) {
l_pb = rt_box_new(rt_strcut((*l_ex), rt_sub((*l_k2), v_int(1)), (*l_k2)));
l_pa = rt_box_new(rt_strcut((*l_ex), rt_add((*l_k2), v_int(1)), rt_add((*l_k2), v_int(2))));
if (rt_truth(rt_cmp(({ rt_trace_push("mi_wordchar", 1805); Val _tr = c_mi_wordchar((*l_pb)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
if (rt_truth(rt_cmp(({ rt_trace_push("mi_wordchar", 1806); Val _tr = c_mi_wordchar((*l_pa)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return v_int(1);
}
}
}
(*l_k2) = rt_add((*l_k2), v_int(1));
}
return v_int(0);
return v_null();
}
static Val wrap_c_mi_has_bare_space(void *env, Val *args) { (void)env; (void)args; return c_mi_has_bare_space(args[0]); }
static Fn fob_c_mi_has_bare_space = {wrap_c_mi_has_bare_space, 0, 0, 1, "mi_has_bare_space"};
static Val c_mi_bare_colon(Val p0) {
Val *l_ex = rt_box_new(p0);
Val *l_d = NULL;
Val *l_k = NULL;
Val *l_n2 = NULL;
Val *l_c2 = NULL;
l_d = rt_box_new(v_int(0));
l_k = rt_box_new(v_int(0));
l_n2 = rt_box_new(rt_len((*l_ex)));
while (rt_truth(rt_cmp((*l_k), (*l_n2), "<"))) {
l_c2 = rt_box_new(rt_strcut((*l_ex), (*l_k), rt_add((*l_k), v_int(1))));
if (rt_truth(({ Val _or171 = (rt_cmp((*l_c2), v_str_lit("["), "==")); rt_truth(_or171) ? _or171 : (rt_cmp((*l_c2), v_str_lit("("), "==")); }))) {
(*l_d) = rt_add((*l_d), v_int(1));
}
if (rt_truth(({ Val _or172 = (rt_cmp((*l_c2), v_str_lit("]"), "==")); rt_truth(_or172) ? _or172 : (rt_cmp((*l_c2), v_str_lit(")"), "==")); }))) {
if (rt_truth(rt_cmp((*l_d), v_int(0), ">"))) {
(*l_d) = rt_sub((*l_d), v_int(1));
}
}
if (rt_truth(({ Val _an173 = (rt_cmp((*l_c2), v_str_lit(":"), "==")); rt_truth(_an173) ? (rt_cmp((*l_d), v_int(0), "==")) : _an173; }))) {
return v_int(1);
}
(*l_k) = rt_add((*l_k), v_int(1));
}
return v_int(0);
return v_null();
}
static Val wrap_c_mi_bare_colon(void *env, Val *args) { (void)env; (void)args; return c_mi_bare_colon(args[0]); }
static Fn fob_c_mi_bare_colon = {wrap_c_mi_bare_colon, 0, 0, 1, "mi_bare_colon"};
static Val c_mi_expr_start(Val p0) {
Val *l_c = rt_box_new(p0);
if (rt_truth(rt_cmp(({ rt_trace_push("mi_wordchar", 1832); Val _tr = c_mi_wordchar((*l_c)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return v_int(1);
}
if (rt_truth(({ Val _or178 = (({ Val _or177 = (({ Val _or176 = (({ Val _or175 = (({ Val _or174 = (rt_cmp((*l_c), v_str_lit("("), "==")); rt_truth(_or174) ? _or174 : (rt_cmp((*l_c), v_str_lit("["), "==")); })); rt_truth(_or175) ? _or175 : (rt_cmp((*l_c), v_str_lit("-"), "==")); })); rt_truth(_or176) ? _or176 : (rt_cmp((*l_c), v_str_lit("!"), "==")); })); rt_truth(_or177) ? _or177 : (rt_cmp((*l_c), v_str_lit("\""), "==")); })); rt_truth(_or178) ? _or178 : (rt_cmp((*l_c), v_str_lit("'"), "==")); }))) {
return v_int(1);
}
return v_int(0);
return v_null();
}
static Val wrap_c_mi_expr_start(void *env, Val *args) { (void)env; (void)args; return c_mi_expr_start(args[0]); }
static Fn fob_c_mi_expr_start = {wrap_c_mi_expr_start, 0, 0, 1, "mi_expr_start"};
static Val c_mi_interp_bad(Val p0) {
Val *l_ex = rt_box_new(p0);
if (rt_truth(rt_cmp(rt_len((*l_ex)), v_int(0), "=="))) {
return v_int(1);
}
if (rt_truth(rt_cmp(rt_len((*l_ex)), v_int(0), "=="))) {
return v_int(1);
}
if (rt_truth(rt_cmp(({ rt_trace_push("mi_expr_start", 1847); Val _tr = c_mi_expr_start(rt_strcut((*l_ex), v_int(0), v_int(1))); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(1);
}
if (rt_truth(({ Val _bo67 = rt_strfind((*l_ex), v_str_lit(";"), v_int(0)); Val _bo68 = v_int(0); rt_cmp(_bo67, _bo68, ">="); }))) {
return v_int(1);
}
if (rt_truth(({ Val _bo69 = rt_strfind((*l_ex), v_str_lit("="), v_int(0)); Val _bo70 = v_int(0); rt_cmp(_bo69, _bo70, ">="); }))) {
return v_int(1);
}
if (rt_truth(({ Val _bo71 = rt_strfind((*l_ex), v_str_lit("{"), v_int(0)); Val _bo72 = v_int(0); rt_cmp(_bo71, _bo72, ">="); }))) {
return v_int(1);
}
if (rt_truth(({ Val _bo73 = rt_strfind((*l_ex), v_str_lit("}"), v_int(0)); Val _bo74 = v_int(0); rt_cmp(_bo73, _bo74, ">="); }))) {
return v_int(1);
}
if (rt_truth(({ Val _bo75 = rt_strfind((*l_ex), v_str_lit("\\"), v_int(0)); Val _bo76 = v_int(0); rt_cmp(_bo75, _bo76, ">="); }))) {
return v_int(1);
}
if (rt_truth(({ Val _bo77 = rt_strfind((*l_ex), v_str_lit("\""), v_int(0)); Val _bo78 = v_int(0); rt_cmp(_bo77, _bo78, ">="); }))) {
return v_int(1);
}
if (rt_truth(rt_cmp(({ rt_trace_push("mi_has_bare_space", 1861); Val _tr = c_mi_has_bare_space((*l_ex)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return v_int(1);
}
if (rt_truth(rt_cmp(({ rt_trace_push("mi_bare_colon", 1863); Val _tr = c_mi_bare_colon((*l_ex)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return v_int(1);
}
if (rt_truth(({ Val _bo79 = rt_strfind((*l_ex), v_str_lit(","), v_int(0)); Val _bo80 = v_int(0); rt_cmp(_bo79, _bo80, ">="); }))) {
if (rt_truth(({ Val _bo81 = rt_strfind((*l_ex), v_str_lit("("), v_int(0)); Val _bo82 = v_int(0); rt_cmp(_bo81, _bo82, "<"); }))) {
return v_int(1);
}
}
return v_int(0);
return v_null();
}
static Val wrap_c_mi_interp_bad(void *env, Val *args) { (void)env; (void)args; return c_mi_interp_bad(args[0]); }
static Fn fob_c_mi_interp_bad = {wrap_c_mi_interp_bad, 0, 0, 1, "mi_interp_bad"};
static Val c_mi_interp_parts(Val p0) {
Val *l_lit = rt_box_new(p0);
Val *l_acc = NULL;
Val *l_buf = NULL;
Val *l_k = NULL;
Val *l_ln = NULL;
Val *l_e = NULL;
Val *l_m = NULL;
Val *l_depth = NULL;
Val *l_ex = NULL;
Val *l_raw = NULL;
Val *l_f = NULL;
Val *l_bad = NULL;
l_acc = rt_box_new(v_str_lit(""));
l_buf = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
l_ln = rt_box_new(rt_len((*l_lit)));
while (rt_truth(rt_cmp((*l_k), (*l_ln), "<"))) {
l_e = rt_box_new(rt_strcut((*l_lit), (*l_k), rt_add((*l_k), v_int(1))));
if (rt_truth(rt_cmp((*l_e), v_str_lit("{"), "=="))) {
l_m = rt_box_new(rt_add((*l_k), v_int(1)));
l_depth = rt_box_new(v_int(1));
l_ex = rt_box_new(v_str_lit(""));
l_raw = rt_box_new(v_str_lit("{"));
while (rt_truth(({ Val _an179 = (rt_cmp((*l_m), (*l_ln), "<")); rt_truth(_an179) ? (rt_cmp((*l_depth), v_int(0), ">")) : _an179; }))) {
l_f = rt_box_new(rt_strcut((*l_lit), (*l_m), rt_add((*l_m), v_int(1))));
(*l_raw) = rt_add((*l_raw), (*l_f));
if (rt_truth(rt_cmp((*l_f), v_str_lit("{"), "=="))) {
(*l_depth) = rt_add((*l_depth), v_int(1));
}
if (rt_truth(rt_cmp((*l_f), v_str_lit("}"), "=="))) {
(*l_depth) = rt_sub((*l_depth), v_int(1));
if (rt_truth(rt_cmp((*l_depth), v_int(0), "=="))) {
(*l_m) = rt_add((*l_m), v_int(1));
}
else {
(*l_ex) = rt_add((*l_ex), (*l_f));
(*l_m) = rt_add((*l_m), v_int(1));
}
}
else {
(*l_ex) = rt_add((*l_ex), (*l_f));
(*l_m) = rt_add((*l_m), v_int(1));
}
}
l_bad = rt_box_new(({ rt_trace_push("mi_interp_bad", 1899); Val _tr = c_mi_interp_bad((*l_ex)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_depth), v_int(0), ">"))) {
(*l_bad) = v_int(1);
}
if (rt_truth(rt_cmp((*l_bad), v_int(1), "=="))) {
(*l_buf) = rt_add((*l_buf), (*l_raw));
(*l_k) = (*l_m);
}
else {
if (rt_truth(rt_cmp(rt_len((*l_buf)), v_int(0), ">"))) {
if (rt_truth(rt_cmp(rt_len((*l_acc)), v_int(0), ">"))) {
(*l_acc) = rt_add((*l_acc), v_str_lit(" + "));
}
(*l_acc) = rt_add(rt_add(rt_add((*l_acc), v_str_lit("\"")), (*l_buf)), v_str_lit("\""));
(*l_buf) = v_str_lit("");
}
if (rt_truth(rt_cmp(rt_len((*l_acc)), v_int(0), ">"))) {
(*l_acc) = rt_add((*l_acc), v_str_lit(" + "));
}
(*l_acc) = rt_add(rt_add(rt_add((*l_acc), v_str_lit("to_str(")), (*l_ex)), v_str_lit(")"));
(*l_k) = (*l_m);
}
}
else {
(*l_buf) = rt_add((*l_buf), (*l_e));
(*l_k) = rt_add((*l_k), v_int(1));
}
}
if (rt_truth(rt_cmp(rt_len((*l_buf)), v_int(0), ">"))) {
if (rt_truth(rt_cmp(rt_len((*l_acc)), v_int(0), ">"))) {
(*l_acc) = rt_add((*l_acc), v_str_lit(" + "));
}
(*l_acc) = rt_add(rt_add(rt_add((*l_acc), v_str_lit("\"")), (*l_buf)), v_str_lit("\""));
}
if (rt_truth(rt_cmp(rt_len((*l_acc)), v_int(0), "=="))) {
return v_str_lit("\"\"");
}
return (*l_acc);
return v_null();
}
static Val wrap_c_mi_interp_parts(void *env, Val *args) { (void)env; (void)args; return c_mi_interp_parts(args[0]); }
static Fn fob_c_mi_interp_parts = {wrap_c_mi_interp_parts, 0, 0, 1, "mi_interp_parts"};
static Val c_mi_pipe_call(Val p0, Val p1, Val p2) {
Val *l_fn = rt_box_new(p0);
Val *l_args = rt_box_new(p1);
Val *l_narg = rt_box_new(p2);
Val *l_be2 = NULL;
if (rt_truth(({ rt_trace_push("is_func", 1928); Val _tr = c_is_func((*l_fn)); rt_trace_pop(); _tr; }))) {
return rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ rt_trace_push(\""), (*l_fn)), v_str_lit("\", ")), rt_tostr(({ rt_trace_push("mi_line_at", 1928); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; }))), v_str_lit("); Val _tr = c_")), (*l_fn)), v_str_lit("(")), (*l_args)), v_str_lit("); rt_trace_pop(); _tr; })"));
}
if (rt_truth(({ Val _an180 = (g_ginfunc); rt_truth(_an180) ? (({ Val _bo83 = rt_list_has(g_glocals, (*l_fn)); Val _bo84 = v_int(1); rt_cmp(_bo83, _bo84, "=="); })) : _an180; }))) {
return ({ rt_trace_push("call_expr", 1931); Val _tr = c_call_expr(({ rt_trace_push("var_ref", 1930); Val _tr = c_var_ref((*l_fn)); rt_trace_pop(); _tr; }), (*l_args), (*l_narg)); rt_trace_pop(); _tr; });
}
if (rt_truth(({ Val _an181 = (g_ginfunc); rt_truth(_an181) ? (rt_cmp(({ rt_trace_push("cap_index", 1931); Val _tr = c_cap_index((*l_fn)); rt_trace_pop(); _tr; }), v_int(0), ">=")) : _an181; }))) {
return ({ rt_trace_push("call_expr", 1933); Val _tr = c_call_expr(rt_add(rt_add(v_str_lit("(*c_"), (*l_fn)), v_str_lit(")")), (*l_args), (*l_narg)); rt_trace_pop(); _tr; });
}
l_be2 = rt_box_new(({ rt_trace_push("bi_expr", 1934); Val _tr = c_bi_expr((*l_fn), (*l_args), (*l_narg)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_be2), v_str_lit(""), "!="))) {
return (*l_be2);
}
if (rt_truth(rt_cmp((*l_narg), v_int(0), ">"))) {
g_gargseq = rt_add(g_gargseq, v_int(1));
return rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val _ia"), rt_tostr(g_gargseq)), v_str_lit("[")), rt_tostr((*l_narg))), v_str_lit("] = {")), (*l_args)), v_str_lit("}; rt_builtin_call(\"")), (*l_fn)), v_str_lit("\", _ia")), rt_tostr(g_gargseq)), v_str_lit(", ")), rt_tostr((*l_narg))), v_str_lit("); })"));
}
return rt_add(rt_add(v_str_lit("rt_builtin_call(\""), (*l_fn)), v_str_lit("\", 0, 0)"));
return v_null();
}
static Val wrap_c_mi_pipe_call(void *env, Val *args) { (void)env; (void)args; return c_mi_pipe_call(args[0], args[1], args[2]); }
static Fn fob_c_mi_pipe_call = {wrap_c_mi_pipe_call, 0, 0, 3, "mi_pipe_call"};
static Val c_parse_pipe() {
Val *l_a = NULL;
Val *l_fn = NULL;
Val *l_args = NULL;
Val *l_narg = NULL;
l_a = rt_box_new(({ rt_trace_push("parse_or", 1944); Val _tr = c_parse_or(); rt_trace_pop(); _tr; }));
while (rt_truth(rt_cmp(g_gtok, v_str_lit("|>"), "=="))) {
({ rt_trace_push("scan", 1946); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1947); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv182 = g_gname;
Val _pv183 = v_str_lit(": 第");
Val _pv184 = ({ rt_trace_push("mi_line_at", 1948); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv185 = v_str_lit("行: |> 右侧应为函数名，实际 [");
Val _pv186 = g_gtok;
Val _pv187 = v_str_lit("]");
rt_print_val(_pv182); rt_print_sep(); rt_print_val(_pv183); rt_print_sep(); rt_print_val(_pv184); rt_print_sep(); rt_print_val(_pv185); rt_print_sep(); rt_print_val(_pv186); rt_print_sep(); rt_print_val(_pv187); rt_print_nl();
g_gfail = v_bool(1);
return (*l_a);
}
l_fn = rt_box_new(g_gtok);
({ rt_trace_push("scan", 1953); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_args = rt_box_new((*l_a));
l_narg = rt_box_new(v_int(1));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 1957); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1958); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
while (rt_truth(v_int(1))) {
(*l_args) = rt_add(rt_add((*l_args), v_str_lit(", ")), ({ rt_trace_push("parse_expr", 1961); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
(*l_narg) = rt_add((*l_narg), v_int(1));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 1964); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_layout", 1965); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
({ rt_trace_push("mi_skip_layout", 1968); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 1969); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
}
(*l_a) = ({ rt_trace_push("mi_pipe_call", 1970); Val _tr = c_mi_pipe_call((*l_fn), (*l_args), (*l_narg)); rt_trace_pop(); _tr; });
}
return (*l_a);
return v_null();
}
static Val wrap_c_parse_pipe(void *env, Val *args) { (void)env; (void)args; return c_parse_pipe(); }
static Fn fob_c_parse_pipe = {wrap_c_parse_pipe, 0, 0, 0, "parse_pipe"};
static Val c_parse_expr() {
return ({ rt_trace_push("parse_pipe", 1976); Val _tr = c_parse_pipe(); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_parse_expr(void *env, Val *args) { (void)env; (void)args; return c_parse_expr(); }
static Fn fob_c_parse_expr = {wrap_c_parse_expr, 0, 0, 0, "parse_expr"};
static Val c_add_var(Val p0) {
Val *l_name = rt_box_new(p0);
if (rt_truth(({ Val _bo85 = rt_list_has(g_gvars, (*l_name)); Val _bo86 = v_int(0); rt_cmp(_bo85, _bo86, "=="); }))) {
g_gvars = rt_add(rt_add(g_gvars, (*l_name)), v_str_lit("|"));
}
return v_bool(1);
return v_null();
}
static Val wrap_c_add_var(void *env, Val *args) { (void)env; (void)args; return c_add_var(args[0]); }
static Fn fob_c_add_var = {wrap_c_add_var, 0, 0, 1, "add_var"};
static Val c_mi_atrim(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_a = NULL;
Val *l_b = NULL;
Val *l_b0 = NULL;
Val *l_b1 = NULL;
l_a = rt_box_new(v_int(0));
l_b = rt_box_new(rt_len((*l_s)));
while (rt_truth(rt_cmp((*l_a), (*l_b), "<"))) {
l_b0 = rt_box_new(rt_strbyte((*l_s), (*l_a)));
if (rt_truth(({ Val _or189 = (({ Val _or188 = (rt_cmp((*l_b0), v_int(32), "==")); rt_truth(_or188) ? _or188 : (rt_cmp((*l_b0), v_int(9), "==")); })); rt_truth(_or189) ? _or189 : (rt_cmp((*l_b0), v_int(13), "==")); }))) {
(*l_a) = rt_add((*l_a), v_int(1));
}
else {
break;
}
}
while (rt_truth(rt_cmp((*l_b), (*l_a), ">"))) {
l_b1 = rt_box_new(rt_strbyte((*l_s), rt_sub((*l_b), v_int(1))));
if (rt_truth(({ Val _or191 = (({ Val _or190 = (rt_cmp((*l_b1), v_int(32), "==")); rt_truth(_or190) ? _or190 : (rt_cmp((*l_b1), v_int(9), "==")); })); rt_truth(_or191) ? _or191 : (rt_cmp((*l_b1), v_int(13), "==")); }))) {
(*l_b) = rt_sub((*l_b), v_int(1));
}
else {
break;
}
}
if (rt_truth(({ Val _an192 = (rt_cmp((*l_a), v_int(0), "==")); rt_truth(_an192) ? (rt_cmp((*l_b), rt_len((*l_s)), "==")) : _an192; }))) {
return (*l_s);
}
return rt_strcut((*l_s), (*l_a), (*l_b));
return v_null();
}
static Val wrap_c_mi_atrim(void *env, Val *args) { (void)env; (void)args; return c_mi_atrim(args[0]); }
static Fn fob_c_mi_atrim = {wrap_c_mi_atrim, 0, 0, 1, "mi_atrim"};
static Val c_mi_aisreg(Val p0) {
Val *l_s = rt_box_new(p0);
if (rt_truth(({ Val _or197 = (({ Val _or196 = (({ Val _or195 = (({ Val _or194 = (({ Val _or193 = (rt_cmp((*l_s), v_str_lit("rax"), "==")); rt_truth(_or193) ? _or193 : (rt_cmp((*l_s), v_str_lit("rbx"), "==")); })); rt_truth(_or194) ? _or194 : (rt_cmp((*l_s), v_str_lit("rcx"), "==")); })); rt_truth(_or195) ? _or195 : (rt_cmp((*l_s), v_str_lit("rdx"), "==")); })); rt_truth(_or196) ? _or196 : (rt_cmp((*l_s), v_str_lit("rsi"), "==")); })); rt_truth(_or197) ? _or197 : (rt_cmp((*l_s), v_str_lit("rdi"), "==")); }))) {
return v_bool(1);
}
if (rt_truth(({ Val _or198 = (rt_cmp((*l_s), v_str_lit("rsp"), "==")); rt_truth(_or198) ? _or198 : (rt_cmp((*l_s), v_str_lit("rbp"), "==")); }))) {
return v_bool(1);
}
if (rt_truth(({ Val _or201 = (({ Val _or200 = (({ Val _or199 = (rt_cmp((*l_s), v_str_lit("r8"), "==")); rt_truth(_or199) ? _or199 : (rt_cmp((*l_s), v_str_lit("r9"), "==")); })); rt_truth(_or200) ? _or200 : (rt_cmp((*l_s), v_str_lit("r10"), "==")); })); rt_truth(_or201) ? _or201 : (rt_cmp((*l_s), v_str_lit("r11"), "==")); }))) {
return v_bool(1);
}
if (rt_truth(({ Val _or204 = (({ Val _or203 = (({ Val _or202 = (rt_cmp((*l_s), v_str_lit("r12"), "==")); rt_truth(_or202) ? _or202 : (rt_cmp((*l_s), v_str_lit("r13"), "==")); })); rt_truth(_or203) ? _or203 : (rt_cmp((*l_s), v_str_lit("r14"), "==")); })); rt_truth(_or204) ? _or204 : (rt_cmp((*l_s), v_str_lit("r15"), "==")); }))) {
return v_bool(1);
}
if (rt_truth(({ Val _or207 = (({ Val _or206 = (({ Val _or205 = (rt_cmp((*l_s), v_str_lit("eax"), "==")); rt_truth(_or205) ? _or205 : (rt_cmp((*l_s), v_str_lit("ebx"), "==")); })); rt_truth(_or206) ? _or206 : (rt_cmp((*l_s), v_str_lit("ecx"), "==")); })); rt_truth(_or207) ? _or207 : (rt_cmp((*l_s), v_str_lit("edx"), "==")); }))) {
return v_bool(1);
}
return v_bool(0);
return v_null();
}
static Val wrap_c_mi_aisreg(void *env, Val *args) { (void)env; (void)args; return c_mi_aisreg(args[0]); }
static Fn fob_c_mi_aisreg = {wrap_c_mi_aisreg, 0, 0, 1, "mi_aisreg"};
static Val c_mi_areg(Val p0) {
Val *l_s = rt_box_new(p0);
if (rt_truth(rt_cmp((*l_s), v_str_lit("eax"), "=="))) {
return v_str_lit("rax");
}
if (rt_truth(rt_cmp((*l_s), v_str_lit("ebx"), "=="))) {
return v_str_lit("rbx");
}
if (rt_truth(rt_cmp((*l_s), v_str_lit("ecx"), "=="))) {
return v_str_lit("rcx");
}
if (rt_truth(rt_cmp((*l_s), v_str_lit("edx"), "=="))) {
return v_str_lit("rdx");
}
return (*l_s);
return v_null();
}
static Val wrap_c_mi_areg(void *env, Val *args) { (void)env; (void)args; return c_mi_areg(args[0]); }
static Fn fob_c_mi_areg = {wrap_c_mi_areg, 0, 0, 1, "mi_areg"};
static Val c_mi_rex(Val p0, Val p1) {
Val *l_r = rt_box_new(p0);
Val *l_b = rt_box_new(p1);
({ rt_trace_push("mi_p1", 2031); Val _tr = c_mi_p1(rt_add(rt_add(v_int(72), rt_mul((*l_r), v_int(4))), (*l_b))); rt_trace_pop(); _tr; });
return v_bool(1);
return v_null();
}
static Val wrap_c_mi_rex(void *env, Val *args) { (void)env; (void)args; return c_mi_rex(args[0], args[1]); }
static Fn fob_c_mi_rex = {wrap_c_mi_rex, 0, 0, 2, "mi_rex"};
static Val c_mi_mrm(Val p0, Val p1, Val p2) {
Val *l_mod = rt_box_new(p0);
Val *l_reg = rt_box_new(p1);
Val *l_rm = rt_box_new(p2);
({ rt_trace_push("mi_p1", 2036); Val _tr = c_mi_p1(rt_add(rt_add(rt_mul((*l_mod), v_int(64)), rt_mul(rt_mod((*l_reg), v_int(8)), v_int(8))), rt_mod((*l_rm), v_int(8)))); rt_trace_pop(); _tr; });
return v_bool(1);
return v_null();
}
static Val wrap_c_mi_mrm(void *env, Val *args) { (void)env; (void)args; return c_mi_mrm(args[0], args[1], args[2]); }
static Fn fob_c_mi_mrm = {wrap_c_mi_mrm, 0, 0, 3, "mi_mrm"};
static Val c_mi_ind(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_inner = NULL;
if (rt_truth(rt_cmp(rt_len((*l_s)), v_int(3), "<"))) {
return rt_neg(v_int(1));
}
if (rt_truth(({ Val _or208 = (rt_cmp(rt_strcut((*l_s), v_int(0), v_int(1)), v_str_lit("["), "!=")); rt_truth(_or208) ? _or208 : (rt_cmp(rt_strcut((*l_s), rt_sub(rt_len((*l_s)), v_int(1)), rt_len((*l_s))), v_str_lit("]"), "!=")); }))) {
return rt_neg(v_int(1));
}
l_inner = rt_box_new(({ rt_trace_push("mi_atrim", 2045); Val _tr = c_mi_atrim(rt_strcut((*l_s), v_int(1), rt_sub(rt_len((*l_s)), v_int(1)))); rt_trace_pop(); _tr; }));
if (rt_truth(rt_not(({ rt_trace_push("mi_aisreg", 2045); Val _tr = c_mi_aisreg((*l_inner)); rt_trace_pop(); _tr; })))) {
return rt_neg(v_int(1));
}
return ({ rt_trace_push("mi_aregnum", 2049); Val _tr = c_mi_aregnum((*l_inner)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_mi_ind(void *env, Val *args) { (void)env; (void)args; return c_mi_ind(args[0]); }
static Fn fob_c_mi_ind = {wrap_c_mi_ind, 0, 0, 1, "mi_ind"};
static Val c_mi_mrm_ind(Val p0, Val p1) {
Val *l_reg = rt_box_new(p0);
Val *l_base = rt_box_new(p1);
if (rt_truth(rt_cmp(rt_mod((*l_base), v_int(8)), v_int(5), "=="))) {
({ rt_trace_push("mi_mrm", 2053); Val _tr = c_mi_mrm(v_int(1), (*l_reg), (*l_base)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2054); Val _tr = c_mi_p1(v_int(0)); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("mi_mrm", 2056); Val _tr = c_mi_mrm(v_int(0), (*l_reg), (*l_base)); rt_trace_pop(); _tr; });
}
return v_bool(1);
return v_null();
}
static Val wrap_c_mi_mrm_ind(void *env, Val *args) { (void)env; (void)args; return c_mi_mrm_ind(args[0], args[1]); }
static Fn fob_c_mi_mrm_ind = {wrap_c_mi_mrm_ind, 0, 0, 2, "mi_mrm_ind"};
static Val c_mi_len_ind(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_b = NULL;
l_b = rt_box_new(({ rt_trace_push("mi_ind", 2060); Val _tr = c_mi_ind((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_b), v_int(0), "<"))) {
return v_int(0);
}
if (rt_truth(rt_cmp(rt_mod((*l_b), v_int(8)), v_int(5), "=="))) {
return v_int(4);
}
return v_int(3);
return v_null();
}
static Val wrap_c_mi_len_ind(void *env, Val *args) { (void)env; (void)args; return c_mi_len_ind(args[0]); }
static Fn fob_c_mi_len_ind = {wrap_c_mi_len_ind, 0, 0, 1, "mi_len_ind"};
static Val c_mi_ax_kind(Val p0) {
Val *l_s = rt_box_new(p0);
if (rt_truth(rt_cmp(rt_len((*l_s)), v_int(0), "=="))) {
return v_str_lit("");
}
if (rt_truth(rt_cmp(rt_strcut((*l_s), v_int(0), v_int(1)), v_str_lit("["), "=="))) {
return v_str_lit("ind");
}
if (rt_truth(({ rt_trace_push("mi_aisreg", 2092); Val _tr = c_mi_aisreg((*l_s)); rt_trace_pop(); _tr; }))) {
return v_str_lit("reg");
}
if (rt_truth(({ Val _bo87 = rt_strfind(v_str_lit("0123456789-"), rt_strcut((*l_s), v_int(0), v_int(1)), v_int(0)); Val _bo88 = v_int(0); rt_cmp(_bo87, _bo88, ">="); }))) {
return v_str_lit("imm");
}
return v_str_lit("mem");
return v_null();
}
static Val wrap_c_mi_ax_kind(void *env, Val *args) { (void)env; (void)args; return c_mi_ax_kind(args[0]); }
static Fn fob_c_mi_ax_kind = {wrap_c_mi_ax_kind, 0, 0, 1, "mi_ax_kind"};
static Val c_mi_aregnum(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_r = NULL;
l_r = rt_box_new(({ rt_trace_push("mi_areg", 2100); Val _tr = c_mi_areg((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_r), v_str_lit("rax"), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("rcx"), "=="))) {
return v_int(1);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("rdx"), "=="))) {
return v_int(2);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("rbx"), "=="))) {
return v_int(3);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("rsp"), "=="))) {
return v_int(4);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("rbp"), "=="))) {
return v_int(5);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("rsi"), "=="))) {
return v_int(6);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("rdi"), "=="))) {
return v_int(7);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("r8"), "=="))) {
return v_int(8);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("r9"), "=="))) {
return v_int(9);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("r10"), "=="))) {
return v_int(10);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("r11"), "=="))) {
return v_int(11);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("r12"), "=="))) {
return v_int(12);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("r13"), "=="))) {
return v_int(13);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("r14"), "=="))) {
return v_int(14);
}
if (rt_truth(rt_cmp((*l_r), v_str_lit("r15"), "=="))) {
return v_int(15);
}
return rt_neg(v_int(1));
return v_null();
}
static Val wrap_c_mi_aregnum(void *env, Val *args) { (void)env; (void)args; return c_mi_aregnum(args[0]); }
static Fn fob_c_mi_aregnum = {wrap_c_mi_aregnum, 0, 0, 1, "mi_aregnum"};
static Val c_mi_ax_slot(Val p0) {
Val *l_name = rt_box_new(p0);
Val *l_hit = NULL;
Val *l_hp = NULL;
Val *l_hq = NULL;
l_hit = rt_box_new(rt_strfind(g_ga_slots, rt_add(rt_add(v_str_lit(","), (*l_name)), v_str_lit("=")), v_int(0)));
if (rt_truth(rt_cmp((*l_hit), v_int(0), ">="))) {
l_hp = rt_box_new(rt_add(rt_add((*l_hit), rt_len((*l_name))), v_int(2)));
l_hq = rt_box_new((*l_hp));
while (rt_truth(({ Val _an209 = (rt_cmp((*l_hq), rt_len(g_ga_slots), "<")); rt_truth(_an209) ? (rt_cmp(rt_strcut(g_ga_slots, (*l_hq), rt_add((*l_hq), v_int(1))), v_str_lit(","), "!=")) : _an209; }))) {
(*l_hq) = rt_add((*l_hq), v_int(1));
}
return rt_to_num(rt_strcut(g_ga_slots, (*l_hp), (*l_hq)));
}
if (rt_truth(({ Val _an210 = (g_ginfunc); rt_truth(_an210) ? (({ Val _bo89 = rt_list_has(g_glocals, (*l_name)); Val _bo90 = v_int(1); rt_cmp(_bo89, _bo90, "=="); })) : _an210; }))) {
g_ga_vars = rt_add(rt_add(rt_add(g_ga_vars, v_str_lit("L")), (*l_name)), v_str_lit("|"));
}
else {
if (rt_truth(({ Val _bo91 = rt_list_has(g_gvars, (*l_name)); Val _bo92 = v_int(1); rt_cmp(_bo91, _bo92, "=="); }))) {
g_ga_vars = rt_add(rt_add(rt_add(g_ga_vars, v_str_lit("G")), (*l_name)), v_str_lit("|"));
}
else {
if (rt_truth(g_ginfunc)) {
g_glocals = rt_add(rt_add(g_glocals, (*l_name)), v_str_lit("|"));
g_gdeclared = rt_add(rt_add(g_gdeclared, (*l_name)), v_str_lit("|"));
g_ga_vars = rt_add(rt_add(rt_add(g_ga_vars, v_str_lit("L")), (*l_name)), v_str_lit("|"));
}
else {
g_gvars = rt_add(rt_add(g_gvars, (*l_name)), v_str_lit("|"));
g_ga_vars = rt_add(rt_add(rt_add(g_ga_vars, v_str_lit("G")), (*l_name)), v_str_lit("|"));
}
}
}
g_ga_slots = rt_add(rt_add(rt_add(rt_add(g_ga_slots, (*l_name)), v_str_lit("=")), rt_tostr(g_ga_nslot)), v_str_lit(","));
g_ga_nslot = rt_add(g_ga_nslot, v_int(1));
return rt_sub(g_ga_nslot, v_int(1));
return v_null();
}
static Val wrap_c_mi_ax_slot(void *env, Val *args) { (void)env; (void)args; return c_mi_ax_slot(args[0]); }
static Fn fob_c_mi_ax_slot = {wrap_c_mi_ax_slot, 0, 0, 1, "mi_ax_slot"};
static Val c_mi_p1(Val p0) {
Val *l_b = rt_box_new(p0);
Val *l_v = NULL;
l_v = rt_box_new((*l_b));
/* 5.18 整数快循环 */
{
if (l_v != NULL && (*l_v).t == V_INT) {
long long _f_v = (*l_v).i;
while (_f_v < 0LL) {
{ long long _a = _f_v, _b = 256LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_v = _r; }
}
(*l_v) = v_int(_f_v);
} else {
while (rt_truth(rt_cmp((*l_v), v_int(0), "<"))) {
(*l_v) = rt_add((*l_v), v_int(256));
}
}
}
/* 5.18 整数快循环 */
{
if (l_v != NULL && (*l_v).t == V_INT) {
long long _f_v = (*l_v).i;
while (_f_v > 255LL) {
{ long long _a = _f_v, _b = 256LL; unsigned long long _w = (unsigned long long)_a - (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _b) & (_a ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（减法）"); _f_v = _r; }
}
(*l_v) = v_int(_f_v);
} else {
while (rt_truth(rt_cmp((*l_v), v_int(255), ">"))) {
(*l_v) = rt_sub((*l_v), v_int(256));
}
}
}
g_ga_buf = rt_add(rt_add(g_ga_buf, rt_tostr((*l_v))), v_str_lit(","));
return v_null();
}
static Val wrap_c_mi_p1(void *env, Val *args) { (void)env; (void)args; return c_mi_p1(args[0]); }
static Fn fob_c_mi_p1 = {wrap_c_mi_p1, 0, 0, 1, "mi_p1"};
static Val c_mi_p32(Val p0) {
Val *l_v = rt_box_new(p0);
Val *l_n = NULL;
Val *l_b0 = NULL;
Val *l_b1 = NULL;
Val *l_b2 = NULL;
Val *l_b3 = NULL;
l_n = rt_box_new((*l_v));
if (rt_truth(rt_cmp((*l_n), v_int(0), "<"))) {
(*l_n) = rt_add((*l_n), v_int(4294967296));
}
l_b0 = rt_box_new(rt_mod((*l_n), v_int(256)));
(*l_n) = rt_div(rt_sub((*l_n), (*l_b0)), v_int(256));
l_b1 = rt_box_new(rt_mod((*l_n), v_int(256)));
(*l_n) = rt_div(rt_sub((*l_n), (*l_b1)), v_int(256));
l_b2 = rt_box_new(rt_mod((*l_n), v_int(256)));
(*l_n) = rt_div(rt_sub((*l_n), (*l_b2)), v_int(256));
l_b3 = rt_box_new(rt_mod((*l_n), v_int(256)));
({ rt_trace_push("mi_p1", 2182); Val _tr = c_mi_p1((*l_b0)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2183); Val _tr = c_mi_p1((*l_b1)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2184); Val _tr = c_mi_p1((*l_b2)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2185); Val _tr = c_mi_p1((*l_b3)); rt_trace_pop(); _tr; });
return v_bool(1);
return v_null();
}
static Val wrap_c_mi_p32(void *env, Val *args) { (void)env; (void)args; return c_mi_p32(args[0]); }
static Fn fob_c_mi_p32 = {wrap_c_mi_p32, 0, 0, 1, "mi_p32"};
static Val c_mi_p64(Val p0) {
Val *l_v = rt_box_new(p0);
Val *l_n = NULL;
Val *l_k = NULL;
Val *l_b = NULL;
l_n = rt_box_new((*l_v));
l_k = rt_box_new(v_int(0));
/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_k != NULL && (*l_k).t == V_INT) {
long long _f_k = (*l_k).i;
while ((_f_k < 8LL)) {
l_b = rt_box_new(rt_mod((*l_n), v_int(256)));
(*l_n) = rt_div(rt_sub((*l_n), (*l_b)), v_int(256));
({ rt_trace_push("mi_p1", 2195); Val _tr = c_mi_p1((*l_b)); rt_trace_pop(); _tr; });
{ long long _a = _f_k, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_k = _r; }
}
if (_fdv == 0) {
(*l_k) = v_int(_f_k);
}
}
while (rt_truth(rt_cmp((*l_k), v_int(8), "<"))) {
l_b = rt_box_new(rt_mod((*l_n), v_int(256)));
(*l_n) = rt_div(rt_sub((*l_n), (*l_b)), v_int(256));
({ rt_trace_push("mi_p1", 2195); Val _tr = c_mi_p1((*l_b)); rt_trace_pop(); _tr; });
(*l_k) = rt_add((*l_k), v_int(1));
}
}
return v_bool(1);
return v_null();
}
static Val wrap_c_mi_p64(void *env, Val *args) { (void)env; (void)args; return c_mi_p64(args[0]); }
static Fn fob_c_mi_p64 = {wrap_c_mi_p64, 0, 0, 1, "mi_p64"};
static Val c_mi_ax_parse(Val p0) {
Val *l_line = rt_box_new(p0);
Val *l_sp = NULL;
Val *l_tb = NULL;
Val *l_rest = NULL;
Val *l_cm = NULL;
g_ga_op = v_str_lit("");
g_ga_k1 = v_str_lit("");
g_ga_o1 = v_str_lit("");
g_ga_k2 = v_str_lit("");
g_ga_o2 = v_str_lit("");
if (rt_truth(rt_cmp(rt_len((*l_line)), v_int(0), "=="))) {
return v_bool(0);
}
if (rt_truth(rt_cmp(rt_strcut((*l_line), rt_sub(rt_len((*l_line)), v_int(1)), rt_len((*l_line))), v_str_lit(":"), "=="))) {
g_ga_op = v_str_lit("label");
g_ga_o1 = ({ rt_trace_push("mi_atrim", 2210); Val _tr = c_mi_atrim(rt_strcut((*l_line), v_int(0), rt_sub(rt_len((*l_line)), v_int(1)))); rt_trace_pop(); _tr; });
return v_bool(1);
}
l_sp = rt_box_new(rt_strfind((*l_line), v_str_lit(" "), v_int(0)));
l_tb = rt_box_new(rt_strfind((*l_line), v_str_lit("\t"), v_int(0)));
if (rt_truth(({ Val _an211 = (rt_cmp((*l_tb), v_int(0), ">=")); rt_truth(_an211) ? (({ Val _or212 = (rt_cmp((*l_sp), v_int(0), "<")); rt_truth(_or212) ? _or212 : (rt_cmp((*l_tb), (*l_sp), "<")); })) : _an211; }))) {
(*l_sp) = (*l_tb);
}
g_ga_op = (*l_line);
l_rest = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_sp), v_int(0), ">="))) {
g_ga_op = rt_strcut((*l_line), v_int(0), (*l_sp));
(*l_rest) = ({ rt_trace_push("mi_atrim", 2220); Val _tr = c_mi_atrim(rt_strcut((*l_line), rt_add((*l_sp), v_int(1)), rt_len((*l_line)))); rt_trace_pop(); _tr; });
}
g_ga_o1 = (*l_rest);
l_cm = rt_box_new(rt_strfind((*l_rest), v_str_lit(","), v_int(0)));
if (rt_truth(rt_cmp((*l_cm), v_int(0), ">="))) {
g_ga_o1 = ({ rt_trace_push("mi_atrim", 2224); Val _tr = c_mi_atrim(rt_strcut((*l_rest), v_int(0), (*l_cm))); rt_trace_pop(); _tr; });
g_ga_o2 = ({ rt_trace_push("mi_atrim", 2225); Val _tr = c_mi_atrim(rt_strcut((*l_rest), rt_add((*l_cm), v_int(1)), rt_len((*l_rest)))); rt_trace_pop(); _tr; });
}
g_ga_k1 = ({ rt_trace_push("mi_ax_kind", 2226); Val _tr = c_mi_ax_kind(g_ga_o1); rt_trace_pop(); _tr; });
g_ga_k2 = ({ rt_trace_push("mi_ax_kind", 2227); Val _tr = c_mi_ax_kind(g_ga_o2); rt_trace_pop(); _tr; });
return v_bool(1);
return v_null();
}
static Val wrap_c_mi_ax_parse(void *env, Val *args) { (void)env; (void)args; return c_mi_ax_parse(args[0]); }
static Fn fob_c_mi_ax_parse = {wrap_c_mi_ax_parse, 0, 0, 1, "mi_ax_parse"};
static Val c_mi_ax_len() {
if (rt_truth(({ Val _or213 = (rt_cmp(g_ga_op, v_str_lit("ret"), "==")); rt_truth(_or213) ? _or213 : (rt_cmp(g_ga_op, v_str_lit("nop"), "==")); }))) {
return v_int(1);
}
if (rt_truth(({ Val _or214 = (rt_cmp(g_ga_op, v_str_lit("cpuid"), "==")); rt_truth(_or214) ? _or214 : (rt_cmp(g_ga_op, v_str_lit("rdtsc"), "==")); }))) {
return v_int(2);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("syscall"), "=="))) {
return v_int(9);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("jmp"), "=="))) {
return v_int(5);
}
if (rt_truth(({ Val _or217 = (({ Val _or216 = (({ Val _or215 = (rt_cmp(g_ga_op, v_str_lit("je"), "==")); rt_truth(_or215) ? _or215 : (rt_cmp(g_ga_op, v_str_lit("jz"), "==")); })); rt_truth(_or216) ? _or216 : (rt_cmp(g_ga_op, v_str_lit("jne"), "==")); })); rt_truth(_or217) ? _or217 : (rt_cmp(g_ga_op, v_str_lit("jnz"), "==")); }))) {
return v_int(6);
}
if (rt_truth(({ Val _or220 = (({ Val _or219 = (({ Val _or218 = (rt_cmp(g_ga_op, v_str_lit("jg"), "==")); rt_truth(_or218) ? _or218 : (rt_cmp(g_ga_op, v_str_lit("jge"), "==")); })); rt_truth(_or219) ? _or219 : (rt_cmp(g_ga_op, v_str_lit("jl"), "==")); })); rt_truth(_or220) ? _or220 : (rt_cmp(g_ga_op, v_str_lit("jle"), "==")); }))) {
return v_int(6);
}
if (rt_truth(({ Val _or221 = (rt_cmp(g_ga_op, v_str_lit("inc"), "==")); rt_truth(_or221) ? _or221 : (rt_cmp(g_ga_op, v_str_lit("dec"), "==")); }))) {
if (rt_truth(rt_cmp(g_ga_k1, v_str_lit("reg"), "=="))) {
return v_int(3);
}
return v_int(0);
}
if (rt_truth(({ Val _or223 = (({ Val _or222 = (rt_cmp(g_ga_op, v_str_lit("mov"), "==")); rt_truth(_or222) ? _or222 : (rt_cmp(g_ga_op, v_str_lit("movq"), "==")); })); rt_truth(_or223) ? _or223 : (rt_cmp(g_ga_op, v_str_lit("set"), "==")); }))) {
if (rt_truth(rt_cmp(g_ga_k1, v_str_lit("reg"), "=="))) {
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("reg"), "=="))) {
return v_int(3);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("imm"), "=="))) {
return v_int(10);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("mem"), "=="))) {
return v_int(7);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("ind"), "=="))) {
return ({ rt_trace_push("mi_len_ind", 2260); Val _tr = c_mi_len_ind(g_ga_o2); rt_trace_pop(); _tr; });
}
}
if (rt_truth(({ Val _an224 = (rt_cmp(g_ga_k1, v_str_lit("mem"), "==")); rt_truth(_an224) ? (rt_cmp(g_ga_k2, v_str_lit("reg"), "==")) : _an224; }))) {
return v_int(7);
}
if (rt_truth(({ Val _an225 = (rt_cmp(g_ga_k1, v_str_lit("ind"), "==")); rt_truth(_an225) ? (rt_cmp(g_ga_k2, v_str_lit("reg"), "==")) : _an225; }))) {
return ({ rt_trace_push("mi_len_ind", 2264); Val _tr = c_mi_len_ind(g_ga_o1); rt_trace_pop(); _tr; });
}
if (rt_truth(({ Val _an226 = (rt_cmp(g_ga_k1, v_str_lit("ind"), "==")); rt_truth(_an226) ? (rt_cmp(g_ga_k2, v_str_lit("imm"), "==")) : _an226; }))) {
return v_int(7);
}
return v_int(0);
}
if (rt_truth(({ Val _or231 = (({ Val _or230 = (({ Val _or229 = (({ Val _or228 = (({ Val _or227 = (rt_cmp(g_ga_op, v_str_lit("add"), "==")); rt_truth(_or227) ? _or227 : (rt_cmp(g_ga_op, v_str_lit("sub"), "==")); })); rt_truth(_or228) ? _or228 : (rt_cmp(g_ga_op, v_str_lit("cmp"), "==")); })); rt_truth(_or229) ? _or229 : (rt_cmp(g_ga_op, v_str_lit("xor"), "==")); })); rt_truth(_or230) ? _or230 : (rt_cmp(g_ga_op, v_str_lit("and"), "==")); })); rt_truth(_or231) ? _or231 : (rt_cmp(g_ga_op, v_str_lit("or"), "==")); }))) {
if (rt_truth(rt_cmp(g_ga_k1, v_str_lit("reg"), "=="))) {
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("reg"), "=="))) {
return v_int(3);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("imm"), "=="))) {
return v_int(7);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("mem"), "=="))) {
return v_int(7);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("ind"), "=="))) {
return ({ rt_trace_push("mi_len_ind", 2277); Val _tr = c_mi_len_ind(g_ga_o2); rt_trace_pop(); _tr; });
}
}
if (rt_truth(({ Val _an232 = (rt_cmp(g_ga_k1, v_str_lit("mem"), "==")); rt_truth(_an232) ? (rt_cmp(g_ga_k2, v_str_lit("reg"), "==")) : _an232; }))) {
return v_int(7);
}
if (rt_truth(({ Val _an233 = (rt_cmp(g_ga_k1, v_str_lit("ind"), "==")); rt_truth(_an233) ? (rt_cmp(g_ga_k2, v_str_lit("reg"), "==")) : _an233; }))) {
return ({ rt_trace_push("mi_len_ind", 2281); Val _tr = c_mi_len_ind(g_ga_o1); rt_trace_pop(); _tr; });
}
return v_int(0);
}
if (rt_truth(({ Val _or234 = (rt_cmp(g_ga_op, v_str_lit("shl"), "==")); rt_truth(_or234) ? _or234 : (rt_cmp(g_ga_op, v_str_lit("shr"), "==")); }))) {
if (rt_truth(({ Val _an235 = (rt_cmp(g_ga_k1, v_str_lit("reg"), "==")); rt_truth(_an235) ? (rt_cmp(g_ga_k2, v_str_lit("imm"), "==")) : _an235; }))) {
return v_int(4);
}
return v_int(0);
}
if (rt_truth(({ Val _or236 = (rt_cmp(g_ga_op, v_str_lit("imul"), "==")); rt_truth(_or236) ? _or236 : (rt_cmp(g_ga_op, v_str_lit("mul"), "==")); }))) {
if (rt_truth(rt_cmp(g_ga_k1, v_str_lit("reg"), "=="))) {
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("reg"), "=="))) {
return v_int(4);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("imm"), "=="))) {
return v_int(7);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("mem"), "=="))) {
return v_int(8);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("ind"), "=="))) {
return rt_add(({ rt_trace_push("mi_len_ind", 2295); Val _tr = c_mi_len_ind(g_ga_o2); rt_trace_pop(); _tr; }), v_int(1));
}
}
return v_int(0);
}
return v_int(0);
return v_null();
}
static Val wrap_c_mi_ax_len(void *env, Val *args) { (void)env; (void)args; return c_mi_ax_len(); }
static Fn fob_c_mi_ax_len = {wrap_c_mi_ax_len, 0, 0, 0, "mi_ax_len"};
static Val c_mi_ax_rel(Val p0) {
Val *l_lbl = rt_box_new(p0);
Val *l_hit = NULL;
Val *l_tgt = NULL;
Val *l_rp = NULL;
Val *l_rq = NULL;
l_hit = rt_box_new(rt_strfind(g_ga_labels, rt_add(rt_add(v_str_lit("|"), (*l_lbl)), v_str_lit("=")), v_int(0)));
l_tgt = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_hit), v_int(0), ">="))) {
l_rp = rt_box_new(rt_add(rt_add((*l_hit), rt_len((*l_lbl))), v_int(2)));
l_rq = rt_box_new((*l_rp));
while (rt_truth(({ Val _an237 = (rt_cmp((*l_rq), rt_len(g_ga_labels), "<")); rt_truth(_an237) ? (rt_cmp(rt_strcut(g_ga_labels, (*l_rq), rt_add((*l_rq), v_int(1))), v_str_lit("|"), "!=")) : _an237; }))) {
(*l_rq) = rt_add((*l_rq), v_int(1));
}
(*l_tgt) = rt_to_num(rt_strcut(g_ga_labels, (*l_rp), (*l_rq)));
}
return rt_sub(rt_sub((*l_tgt), g_ga_pos), g_ga_il);
return v_null();
}
static Val wrap_c_mi_ax_rel(void *env, Val *args) { (void)env; (void)args; return c_mi_ax_rel(args[0]); }
static Fn fob_c_mi_ax_rel = {wrap_c_mi_ax_rel, 0, 0, 1, "mi_ax_rel"};
static Val c_mi_ax_emit() {
Val *l_dr = NULL;
Val *l_drh = NULL;
Val *l_md = NULL;
Val *l_mh = NULL;
Val *l_sr = NULL;
Val *l_sh = NULL;
Val *l_ms = NULL;
Val *l_ib = NULL;
Val *l_ibh = NULL;
Val *l_ms2 = NULL;
Val *l_s2 = NULL;
Val *l_s2h = NULL;
Val *l_ib2 = NULL;
Val *l_s3 = NULL;
Val *l_ib2h = NULL;
Val *l_s3h = NULL;
Val *l_ib3 = NULL;
Val *l_ib3h = NULL;
Val *l_al_op = NULL;
Val *l_al_mr = NULL;
Val *l_al_ext = NULL;
Val *l_ad = NULL;
Val *l_adh = NULL;
Val *l_ar = NULL;
Val *l_arh = NULL;
Val *l_as1 = NULL;
Val *l_ab = NULL;
Val *l_abh = NULL;
Val *l_as2 = NULL;
Val *l_a2 = NULL;
Val *l_a2h = NULL;
Val *l_ib4 = NULL;
Val *l_a3 = NULL;
Val *l_ib4h = NULL;
Val *l_a3h = NULL;
Val *l_sd = NULL;
Val *l_sdh = NULL;
Val *l_id = NULL;
Val *l_idh = NULL;
Val *l_ir = NULL;
Val *l_irh = NULL;
Val *l_is1 = NULL;
Val *l_ib5 = NULL;
Val *l_ib5h = NULL;
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("ret"), "=="))) {
({ rt_trace_push("mi_p1", 2314); Val _tr = c_mi_p1(v_int(195)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("nop"), "=="))) {
({ rt_trace_push("mi_p1", 2317); Val _tr = c_mi_p1(v_int(144)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("cpuid"), "=="))) {
({ rt_trace_push("mi_p1", 2321); Val _tr = c_mi_p1(v_int(15)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2322); Val _tr = c_mi_p1(v_int(162)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("rdtsc"), "=="))) {
({ rt_trace_push("mi_p1", 2326); Val _tr = c_mi_p1(v_int(15)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2327); Val _tr = c_mi_p1(v_int(49)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("syscall"), "=="))) {
({ rt_trace_push("mi_p1", 2333); Val _tr = c_mi_p1(v_int(65)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2334); Val _tr = c_mi_p1(v_int(82)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2335); Val _tr = c_mi_p1(v_int(73)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2336); Val _tr = c_mi_p1(v_int(137)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2337); Val _tr = c_mi_p1(v_int(202)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2338); Val _tr = c_mi_p1(v_int(15)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2339); Val _tr = c_mi_p1(v_int(5)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2340); Val _tr = c_mi_p1(v_int(65)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2341); Val _tr = c_mi_p1(v_int(90)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("jmp"), "=="))) {
({ rt_trace_push("mi_p1", 2344); Val _tr = c_mi_p1(v_int(233)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2345); Val _tr = c_mi_p32(({ rt_trace_push("mi_ax_rel", 2344); Val _tr = c_mi_ax_rel(g_ga_o1); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(({ Val _or238 = (rt_cmp(g_ga_op, v_str_lit("je"), "==")); rt_truth(_or238) ? _or238 : (rt_cmp(g_ga_op, v_str_lit("jz"), "==")); }))) {
({ rt_trace_push("mi_p1", 2348); Val _tr = c_mi_p1(v_int(15)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2349); Val _tr = c_mi_p1(v_int(132)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2350); Val _tr = c_mi_p32(({ rt_trace_push("mi_ax_rel", 2349); Val _tr = c_mi_ax_rel(g_ga_o1); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(({ Val _or239 = (rt_cmp(g_ga_op, v_str_lit("jne"), "==")); rt_truth(_or239) ? _or239 : (rt_cmp(g_ga_op, v_str_lit("jnz"), "==")); }))) {
({ rt_trace_push("mi_p1", 2353); Val _tr = c_mi_p1(v_int(15)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2354); Val _tr = c_mi_p1(v_int(133)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2355); Val _tr = c_mi_p32(({ rt_trace_push("mi_ax_rel", 2354); Val _tr = c_mi_ax_rel(g_ga_o1); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("jg"), "=="))) {
({ rt_trace_push("mi_p1", 2358); Val _tr = c_mi_p1(v_int(15)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2359); Val _tr = c_mi_p1(v_int(143)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2360); Val _tr = c_mi_p32(({ rt_trace_push("mi_ax_rel", 2359); Val _tr = c_mi_ax_rel(g_ga_o1); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("jge"), "=="))) {
({ rt_trace_push("mi_p1", 2363); Val _tr = c_mi_p1(v_int(15)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2364); Val _tr = c_mi_p1(v_int(141)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2365); Val _tr = c_mi_p32(({ rt_trace_push("mi_ax_rel", 2364); Val _tr = c_mi_ax_rel(g_ga_o1); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("jl"), "=="))) {
({ rt_trace_push("mi_p1", 2368); Val _tr = c_mi_p1(v_int(15)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2369); Val _tr = c_mi_p1(v_int(140)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2370); Val _tr = c_mi_p32(({ rt_trace_push("mi_ax_rel", 2369); Val _tr = c_mi_ax_rel(g_ga_o1); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("jle"), "=="))) {
({ rt_trace_push("mi_p1", 2373); Val _tr = c_mi_p1(v_int(15)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2374); Val _tr = c_mi_p1(v_int(142)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2375); Val _tr = c_mi_p32(({ rt_trace_push("mi_ax_rel", 2374); Val _tr = c_mi_ax_rel(g_ga_o1); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(({ Val _or240 = (rt_cmp(g_ga_op, v_str_lit("inc"), "==")); rt_truth(_or240) ? _or240 : (rt_cmp(g_ga_op, v_str_lit("dec"), "==")); }))) {
if (rt_truth(rt_cmp(g_ga_k1, v_str_lit("reg"), "!="))) {
return v_bool(0);
}
l_dr = rt_box_new(({ rt_trace_push("mi_aregnum", 2380); Val _tr = c_mi_aregnum(g_ga_o1); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_dr), v_int(0), "<"))) {
return v_bool(0);
}
l_drh = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_dr), v_int(8), ">="))) {
(*l_drh) = v_int(1);
}
({ rt_trace_push("mi_rex", 2386); Val _tr = c_mi_rex(v_int(0), (*l_drh)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2387); Val _tr = c_mi_p1(v_int(255)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("inc"), "=="))) {
({ rt_trace_push("mi_mrm", 2389); Val _tr = c_mi_mrm(v_int(3), v_int(0), (*l_dr)); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("mi_mrm", 2391); Val _tr = c_mi_mrm(v_int(3), v_int(1), (*l_dr)); rt_trace_pop(); _tr; });
}
return v_bool(1);
}
if (rt_truth(({ Val _or242 = (({ Val _or241 = (rt_cmp(g_ga_op, v_str_lit("mov"), "==")); rt_truth(_or241) ? _or241 : (rt_cmp(g_ga_op, v_str_lit("movq"), "==")); })); rt_truth(_or242) ? _or242 : (rt_cmp(g_ga_op, v_str_lit("set"), "==")); }))) {
if (rt_truth(rt_cmp(g_ga_k1, v_str_lit("reg"), "=="))) {
l_md = rt_box_new(({ rt_trace_push("mi_aregnum", 2395); Val _tr = c_mi_aregnum(g_ga_o1); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_md), v_int(0), "<"))) {
return v_bool(0);
}
l_mh = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_md), v_int(8), ">="))) {
(*l_mh) = v_int(1);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("reg"), "=="))) {
l_sr = rt_box_new(({ rt_trace_push("mi_aregnum", 2402); Val _tr = c_mi_aregnum(g_ga_o2); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_sr), v_int(0), "<"))) {
return v_bool(0);
}
l_sh = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_sr), v_int(8), ">="))) {
(*l_sh) = v_int(1);
}
({ rt_trace_push("mi_rex", 2408); Val _tr = c_mi_rex((*l_sh), (*l_mh)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2409); Val _tr = c_mi_p1(v_int(137)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm", 2410); Val _tr = c_mi_mrm(v_int(3), (*l_sr), (*l_md)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("imm"), "=="))) {
if (rt_truth(rt_cmp((*l_mh), v_int(1), "=="))) {
({ rt_trace_push("mi_p1", 2414); Val _tr = c_mi_p1(v_int(73)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2415); Val _tr = c_mi_p1(rt_sub(rt_add(v_int(184), (*l_md)), v_int(8))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("mi_p1", 2417); Val _tr = c_mi_p1(v_int(72)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2418); Val _tr = c_mi_p1(rt_add(v_int(184), (*l_md))); rt_trace_pop(); _tr; });
}
({ rt_trace_push("mi_p64", 2419); Val _tr = c_mi_p64(rt_to_num(g_ga_o2)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("mem"), "=="))) {
l_ms = rt_box_new(({ rt_trace_push("mi_ax_slot", 2422); Val _tr = c_mi_ax_slot(g_ga_o2); rt_trace_pop(); _tr; }));
({ rt_trace_push("mi_rex", 2423); Val _tr = c_mi_rex((*l_mh), v_int(1)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2424); Val _tr = c_mi_p1(v_int(139)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm", 2425); Val _tr = c_mi_mrm(v_int(2), (*l_md), v_int(2)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2426); Val _tr = c_mi_p32(rt_mul((*l_ms), v_int(8))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("ind"), "=="))) {
l_ib = rt_box_new(({ rt_trace_push("mi_ind", 2429); Val _tr = c_mi_ind(g_ga_o2); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_ib), v_int(0), "<"))) {
return v_bool(0);
}
l_ibh = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_ib), v_int(8), ">="))) {
(*l_ibh) = v_int(1);
}
({ rt_trace_push("mi_rex", 2435); Val _tr = c_mi_rex((*l_mh), (*l_ibh)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2436); Val _tr = c_mi_p1(v_int(139)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm_ind", 2437); Val _tr = c_mi_mrm_ind((*l_md), (*l_ib)); rt_trace_pop(); _tr; });
return v_bool(1);
}
return v_bool(0);
}
if (rt_truth(({ Val _an243 = (rt_cmp(g_ga_k1, v_str_lit("mem"), "==")); rt_truth(_an243) ? (rt_cmp(g_ga_k2, v_str_lit("reg"), "==")) : _an243; }))) {
l_ms2 = rt_box_new(({ rt_trace_push("mi_ax_slot", 2441); Val _tr = c_mi_ax_slot(g_ga_o1); rt_trace_pop(); _tr; }));
g_ga_written = rt_add(rt_add(g_ga_written, rt_tostr((*l_ms2))), v_str_lit(","));
l_s2 = rt_box_new(({ rt_trace_push("mi_aregnum", 2443); Val _tr = c_mi_aregnum(g_ga_o2); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_s2), v_int(0), "<"))) {
return v_bool(0);
}
l_s2h = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_s2), v_int(8), ">="))) {
(*l_s2h) = v_int(1);
}
({ rt_trace_push("mi_rex", 2449); Val _tr = c_mi_rex((*l_s2h), v_int(1)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2450); Val _tr = c_mi_p1(v_int(137)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm", 2451); Val _tr = c_mi_mrm(v_int(2), (*l_s2), v_int(2)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2452); Val _tr = c_mi_p32(rt_mul((*l_ms2), v_int(8))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(({ Val _an244 = (rt_cmp(g_ga_k1, v_str_lit("ind"), "==")); rt_truth(_an244) ? (rt_cmp(g_ga_k2, v_str_lit("reg"), "==")) : _an244; }))) {
l_ib2 = rt_box_new(({ rt_trace_push("mi_ind", 2455); Val _tr = c_mi_ind(g_ga_o1); rt_trace_pop(); _tr; }));
l_s3 = rt_box_new(({ rt_trace_push("mi_aregnum", 2456); Val _tr = c_mi_aregnum(g_ga_o2); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or245 = (rt_cmp((*l_ib2), v_int(0), "<")); rt_truth(_or245) ? _or245 : (rt_cmp((*l_s3), v_int(0), "<")); }))) {
return v_bool(0);
}
l_ib2h = rt_box_new(v_int(0));
l_s3h = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_ib2), v_int(8), ">="))) {
(*l_ib2h) = v_int(1);
}
if (rt_truth(rt_cmp((*l_s3), v_int(8), ">="))) {
(*l_s3h) = v_int(1);
}
({ rt_trace_push("mi_rex", 2465); Val _tr = c_mi_rex((*l_s3h), (*l_ib2h)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2466); Val _tr = c_mi_p1(v_int(137)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm_ind", 2467); Val _tr = c_mi_mrm_ind((*l_s3), (*l_ib2)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(({ Val _an246 = (rt_cmp(g_ga_k1, v_str_lit("ind"), "==")); rt_truth(_an246) ? (rt_cmp(g_ga_k2, v_str_lit("imm"), "==")) : _an246; }))) {
l_ib3 = rt_box_new(({ rt_trace_push("mi_ind", 2470); Val _tr = c_mi_ind(g_ga_o1); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_ib3), v_int(0), "<"))) {
return v_bool(0);
}
l_ib3h = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_ib3), v_int(8), ">="))) {
(*l_ib3h) = v_int(1);
}
({ rt_trace_push("mi_rex", 2476); Val _tr = c_mi_rex(v_int(0), (*l_ib3h)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2477); Val _tr = c_mi_p1(v_int(199)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm_ind", 2478); Val _tr = c_mi_mrm_ind(v_int(0), (*l_ib3)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2479); Val _tr = c_mi_p32(rt_to_num(g_ga_o2)); rt_trace_pop(); _tr; });
return v_bool(1);
}
return v_bool(0);
}
if (rt_truth(({ Val _or251 = (({ Val _or250 = (({ Val _or249 = (({ Val _or248 = (({ Val _or247 = (rt_cmp(g_ga_op, v_str_lit("add"), "==")); rt_truth(_or247) ? _or247 : (rt_cmp(g_ga_op, v_str_lit("sub"), "==")); })); rt_truth(_or248) ? _or248 : (rt_cmp(g_ga_op, v_str_lit("cmp"), "==")); })); rt_truth(_or249) ? _or249 : (rt_cmp(g_ga_op, v_str_lit("xor"), "==")); })); rt_truth(_or250) ? _or250 : (rt_cmp(g_ga_op, v_str_lit("and"), "==")); })); rt_truth(_or251) ? _or251 : (rt_cmp(g_ga_op, v_str_lit("or"), "==")); }))) {
l_al_op = rt_box_new(v_int(1));
l_al_mr = rt_box_new(v_int(3));
l_al_ext = rt_box_new(v_int(0));
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("sub"), "=="))) {
(*l_al_op) = v_int(41);
(*l_al_mr) = v_int(43);
(*l_al_ext) = v_int(5);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("cmp"), "=="))) {
(*l_al_op) = v_int(57);
(*l_al_mr) = v_int(59);
(*l_al_ext) = v_int(7);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("xor"), "=="))) {
(*l_al_op) = v_int(49);
(*l_al_mr) = v_int(51);
(*l_al_ext) = v_int(6);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("and"), "=="))) {
(*l_al_op) = v_int(33);
(*l_al_mr) = v_int(35);
(*l_al_ext) = v_int(4);
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("or"), "=="))) {
(*l_al_op) = v_int(9);
(*l_al_mr) = v_int(11);
(*l_al_ext) = v_int(1);
}
if (rt_truth(rt_cmp(g_ga_k1, v_str_lit("reg"), "=="))) {
l_ad = rt_box_new(({ rt_trace_push("mi_aregnum", 2507); Val _tr = c_mi_aregnum(g_ga_o1); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_ad), v_int(0), "<"))) {
return v_bool(0);
}
l_adh = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_ad), v_int(8), ">="))) {
(*l_adh) = v_int(1);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("reg"), "=="))) {
l_ar = rt_box_new(({ rt_trace_push("mi_aregnum", 2514); Val _tr = c_mi_aregnum(g_ga_o2); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_ar), v_int(0), "<"))) {
return v_bool(0);
}
l_arh = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_ar), v_int(8), ">="))) {
(*l_arh) = v_int(1);
}
({ rt_trace_push("mi_rex", 2520); Val _tr = c_mi_rex((*l_arh), (*l_adh)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2521); Val _tr = c_mi_p1((*l_al_op)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm", 2522); Val _tr = c_mi_mrm(v_int(3), (*l_ar), (*l_ad)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("imm"), "=="))) {
({ rt_trace_push("mi_rex", 2525); Val _tr = c_mi_rex(v_int(0), (*l_adh)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2526); Val _tr = c_mi_p1(v_int(129)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm", 2527); Val _tr = c_mi_mrm(v_int(3), (*l_al_ext), (*l_ad)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2528); Val _tr = c_mi_p32(rt_to_num(g_ga_o2)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("mem"), "=="))) {
l_as1 = rt_box_new(({ rt_trace_push("mi_ax_slot", 2531); Val _tr = c_mi_ax_slot(g_ga_o2); rt_trace_pop(); _tr; }));
({ rt_trace_push("mi_rex", 2532); Val _tr = c_mi_rex((*l_adh), v_int(1)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2533); Val _tr = c_mi_p1((*l_al_mr)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm", 2534); Val _tr = c_mi_mrm(v_int(2), (*l_ad), v_int(2)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2535); Val _tr = c_mi_p32(rt_mul((*l_as1), v_int(8))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("ind"), "=="))) {
l_ab = rt_box_new(({ rt_trace_push("mi_ind", 2538); Val _tr = c_mi_ind(g_ga_o2); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_ab), v_int(0), "<"))) {
return v_bool(0);
}
l_abh = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_ab), v_int(8), ">="))) {
(*l_abh) = v_int(1);
}
({ rt_trace_push("mi_rex", 2544); Val _tr = c_mi_rex((*l_adh), (*l_abh)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2545); Val _tr = c_mi_p1((*l_al_mr)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm_ind", 2546); Val _tr = c_mi_mrm_ind((*l_ad), (*l_ab)); rt_trace_pop(); _tr; });
return v_bool(1);
}
return v_bool(0);
}
if (rt_truth(({ Val _an252 = (rt_cmp(g_ga_k1, v_str_lit("mem"), "==")); rt_truth(_an252) ? (rt_cmp(g_ga_k2, v_str_lit("reg"), "==")) : _an252; }))) {
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("cmp"), "=="))) {
return v_bool(0);
}
l_as2 = rt_box_new(({ rt_trace_push("mi_ax_slot", 2552); Val _tr = c_mi_ax_slot(g_ga_o1); rt_trace_pop(); _tr; }));
g_ga_written = rt_add(rt_add(g_ga_written, rt_tostr((*l_as2))), v_str_lit(","));
l_a2 = rt_box_new(({ rt_trace_push("mi_aregnum", 2554); Val _tr = c_mi_aregnum(g_ga_o2); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_a2), v_int(0), "<"))) {
return v_bool(0);
}
l_a2h = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_a2), v_int(8), ">="))) {
(*l_a2h) = v_int(1);
}
({ rt_trace_push("mi_rex", 2560); Val _tr = c_mi_rex((*l_a2h), v_int(1)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2561); Val _tr = c_mi_p1((*l_al_op)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm", 2562); Val _tr = c_mi_mrm(v_int(2), (*l_a2), v_int(2)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2563); Val _tr = c_mi_p32(rt_mul((*l_as2), v_int(8))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(({ Val _an253 = (rt_cmp(g_ga_k1, v_str_lit("ind"), "==")); rt_truth(_an253) ? (rt_cmp(g_ga_k2, v_str_lit("reg"), "==")) : _an253; }))) {
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("cmp"), "=="))) {
return v_bool(0);
}
l_ib4 = rt_box_new(({ rt_trace_push("mi_ind", 2568); Val _tr = c_mi_ind(g_ga_o1); rt_trace_pop(); _tr; }));
l_a3 = rt_box_new(({ rt_trace_push("mi_aregnum", 2569); Val _tr = c_mi_aregnum(g_ga_o2); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or254 = (rt_cmp((*l_ib4), v_int(0), "<")); rt_truth(_or254) ? _or254 : (rt_cmp((*l_a3), v_int(0), "<")); }))) {
return v_bool(0);
}
l_ib4h = rt_box_new(v_int(0));
l_a3h = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_ib4), v_int(8), ">="))) {
(*l_ib4h) = v_int(1);
}
if (rt_truth(rt_cmp((*l_a3), v_int(8), ">="))) {
(*l_a3h) = v_int(1);
}
({ rt_trace_push("mi_rex", 2578); Val _tr = c_mi_rex((*l_a3h), (*l_ib4h)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2579); Val _tr = c_mi_p1((*l_al_op)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm_ind", 2580); Val _tr = c_mi_mrm_ind((*l_a3), (*l_ib4)); rt_trace_pop(); _tr; });
return v_bool(1);
}
return v_bool(0);
}
if (rt_truth(({ Val _or255 = (rt_cmp(g_ga_op, v_str_lit("shl"), "==")); rt_truth(_or255) ? _or255 : (rt_cmp(g_ga_op, v_str_lit("shr"), "==")); }))) {
if (rt_truth(({ Val _or256 = (rt_cmp(g_ga_k1, v_str_lit("reg"), "!=")); rt_truth(_or256) ? _or256 : (rt_cmp(g_ga_k2, v_str_lit("imm"), "!=")); }))) {
return v_bool(0);
}
l_sd = rt_box_new(({ rt_trace_push("mi_aregnum", 2586); Val _tr = c_mi_aregnum(g_ga_o1); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_sd), v_int(0), "<"))) {
return v_bool(0);
}
l_sdh = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_sd), v_int(8), ">="))) {
(*l_sdh) = v_int(1);
}
({ rt_trace_push("mi_rex", 2592); Val _tr = c_mi_rex(v_int(0), (*l_sdh)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2593); Val _tr = c_mi_p1(v_int(193)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("shl"), "=="))) {
({ rt_trace_push("mi_mrm", 2595); Val _tr = c_mi_mrm(v_int(3), v_int(4), (*l_sd)); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("mi_mrm", 2597); Val _tr = c_mi_mrm(v_int(3), v_int(5), (*l_sd)); rt_trace_pop(); _tr; });
}
({ rt_trace_push("mi_p1", 2598); Val _tr = c_mi_p1(rt_to_num(g_ga_o2)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(({ Val _or257 = (rt_cmp(g_ga_op, v_str_lit("imul"), "==")); rt_truth(_or257) ? _or257 : (rt_cmp(g_ga_op, v_str_lit("mul"), "==")); }))) {
if (rt_truth(rt_cmp(g_ga_k1, v_str_lit("reg"), "!="))) {
return v_bool(0);
}
l_id = rt_box_new(({ rt_trace_push("mi_aregnum", 2603); Val _tr = c_mi_aregnum(g_ga_o1); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_id), v_int(0), "<"))) {
return v_bool(0);
}
l_idh = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_id), v_int(8), ">="))) {
(*l_idh) = v_int(1);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("reg"), "=="))) {
l_ir = rt_box_new(({ rt_trace_push("mi_aregnum", 2610); Val _tr = c_mi_aregnum(g_ga_o2); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_ir), v_int(0), "<"))) {
return v_bool(0);
}
l_irh = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_ir), v_int(8), ">="))) {
(*l_irh) = v_int(1);
}
({ rt_trace_push("mi_rex", 2616); Val _tr = c_mi_rex((*l_irh), (*l_idh)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2617); Val _tr = c_mi_p1(v_int(15)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2618); Val _tr = c_mi_p1(v_int(175)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm", 2619); Val _tr = c_mi_mrm(v_int(3), (*l_id), (*l_ir)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("mem"), "=="))) {
l_is1 = rt_box_new(({ rt_trace_push("mi_ax_slot", 2622); Val _tr = c_mi_ax_slot(g_ga_o2); rt_trace_pop(); _tr; }));
({ rt_trace_push("mi_rex", 2623); Val _tr = c_mi_rex((*l_idh), v_int(1)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2624); Val _tr = c_mi_p1(v_int(15)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2625); Val _tr = c_mi_p1(v_int(175)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm", 2626); Val _tr = c_mi_mrm(v_int(2), (*l_id), v_int(2)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2627); Val _tr = c_mi_p32(rt_mul((*l_is1), v_int(8))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("imm"), "=="))) {
({ rt_trace_push("mi_rex", 2630); Val _tr = c_mi_rex((*l_idh), (*l_idh)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2631); Val _tr = c_mi_p1(v_int(105)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm", 2632); Val _tr = c_mi_mrm(v_int(3), (*l_id), (*l_id)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p32", 2633); Val _tr = c_mi_p32(rt_to_num(g_ga_o2)); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp(g_ga_k2, v_str_lit("ind"), "=="))) {
l_ib5 = rt_box_new(({ rt_trace_push("mi_ind", 2636); Val _tr = c_mi_ind(g_ga_o2); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_ib5), v_int(0), "<"))) {
return v_bool(0);
}
l_ib5h = rt_box_new(v_int(0));
if (rt_truth(rt_cmp((*l_ib5), v_int(8), ">="))) {
(*l_ib5h) = v_int(1);
}
({ rt_trace_push("mi_rex", 2642); Val _tr = c_mi_rex((*l_idh), (*l_ib5h)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2643); Val _tr = c_mi_p1(v_int(15)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2644); Val _tr = c_mi_p1(v_int(175)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_mrm_ind", 2645); Val _tr = c_mi_mrm_ind((*l_id), (*l_ib5)); rt_trace_pop(); _tr; });
return v_bool(1);
}
return v_bool(0);
}
return v_bool(0);
return v_null();
}
static Val wrap_c_mi_ax_emit(void *env, Val *args) { (void)env; (void)args; return c_mi_ax_emit(); }
static Fn fob_c_mi_ax_emit = {wrap_c_mi_ax_emit, 0, 0, 0, "mi_ax_emit"};
static Val c_mi_ax_bad(Val p0) {
Val *l_one = rt_box_new(p0);
Val *l_msg = NULL;
l_msg = rt_box_new(rt_add(rt_add(rt_add(g_gname, v_str_lit(": asm 里这条指令编不出来，一个字节都没生成 [ ")), (*l_one)), v_str_lit(" ]")));
if (rt_truth(({ Val _or258 = (rt_cmp(g_ga_op, v_str_lit("mul"), "==")); rt_truth(_or258) ? _or258 : (rt_cmp(g_ga_op, v_str_lit("imul"), "==")); }))) {
(*l_msg) = rt_add((*l_msg), v_str_lit("\n    单操作数的 mul/imul 没实现（rdx:rax 那种），写成 imul rax, rbx"));
}
if (rt_truth(({ Val _or259 = (rt_cmp(g_ga_op, v_str_lit("push"), "==")); rt_truth(_or259) ? _or259 : (rt_cmp(g_ga_op, v_str_lit("pop"), "==")); }))) {
(*l_msg) = rt_add((*l_msg), v_str_lit("\n    push/pop 还没实现；用 mov 读写变量代替"));
}
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("lea"), "=="))) {
(*l_msg) = rt_add((*l_msg), v_str_lit("\n    lea 还没实现；用 mov 取 [reg] 地址"));
}
Val _pv260 = (*l_msg);
rt_print_val(_pv260); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(1);
return v_null();
}
static Val wrap_c_mi_ax_bad(void *env, Val *args) { (void)env; (void)args; return c_mi_ax_bad(args[0]); }
static Fn fob_c_mi_ax_bad = {wrap_c_mi_ax_bad, 0, 0, 1, "mi_ax_bad"};
static Val c_mi_ax_lines(Val p0, Val p1) {
Val *l_lines = rt_box_new(p0);
Val *l_pass2 = rt_box_new(p1);
Val *l_i = NULL;
Val *l_n = NULL;
Val *l_e = NULL;
Val *l_one = NULL;
Val *l_blen = NULL;
l_i = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_lines)));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
l_e = rt_box_new((*l_i));
while (rt_truth(({ Val _an261 = (rt_cmp((*l_e), (*l_n), "<")); rt_truth(_an261) ? (rt_cmp(rt_strcut((*l_lines), (*l_e), rt_add((*l_e), v_int(1))), v_str_lit("\n"), "!=")) : _an261; }))) {
(*l_e) = rt_add((*l_e), v_int(1));
}
l_one = rt_box_new(rt_strcut((*l_lines), (*l_i), (*l_e)));
(*l_i) = rt_add((*l_e), v_int(1));
if (rt_truth(rt_cmp(rt_len((*l_one)), v_int(0), ">"))) {
({ rt_trace_push("mi_ax_parse", 2676); Val _tr = c_mi_ax_parse((*l_one)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_ga_op, v_str_lit("label"), "=="))) {
if (rt_truth(rt_cmp((*l_pass2), v_int(0), "=="))) {
g_ga_labels = rt_add(rt_add(rt_add(rt_add(g_ga_labels, g_ga_o1), v_str_lit("=")), rt_tostr(g_ga_pos)), v_str_lit("|"));
}
}
else {
l_blen = rt_box_new(({ rt_trace_push("mi_ax_len", 2681); Val _tr = c_mi_ax_len(); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_blen), v_int(0), "=="))) {
if (rt_truth(rt_cmp((*l_pass2), v_int(0), "=="))) {
({ rt_trace_push("mi_ax_bad", 2684); Val _tr = c_mi_ax_bad((*l_one)); rt_trace_pop(); _tr; });
}
}
else {
if (rt_truth(rt_cmp((*l_pass2), v_int(1), "=="))) {
g_ga_il = (*l_blen);
({ rt_trace_push("mi_ax_emit", 2688); Val _tr = c_mi_ax_emit(); rt_trace_pop(); _tr; });
}
g_ga_pos = rt_add(g_ga_pos, (*l_blen));
}
}
}
}
return v_bool(1);
return v_null();
}
static Val wrap_c_mi_ax_lines(void *env, Val *args) { (void)env; (void)args; return c_mi_ax_lines(args[0], args[1]); }
static Fn fob_c_mi_ax_lines = {wrap_c_mi_ax_lines, 0, 0, 2, "mi_ax_lines"};
static Val c_gen_asm() {
Val *l_atag = NULL;
Val *l_lines = NULL;
Val *l_line = NULL;
Val *l_lastln = NULL;
Val *l_curln = NULL;
Val *l_ns = NULL;
Val *l_tg = NULL;
Val *l_si = NULL;
Val *l_ent = NULL;
Val *l_mark = NULL;
Val *l_nm = NULL;
Val *l_wi = NULL;
Val *l_ent2 = NULL;
Val *l_mark2 = NULL;
Val *l_nm2 = NULL;
if (rt_truth(rt_not(({ Val _an262 = (rt_cmp(g_gtok, v_str_lit("{"), "==")); rt_truth(_an262) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an262; })))) {
Val _pv263 = g_gname;
Val _pv264 = v_str_lit(": 第");
Val _pv265 = ({ rt_trace_push("mi_line_at", 2694); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv266 = v_str_lit("行: asm 之后应为 { ，实际 [");
Val _pv267 = g_gtok;
Val _pv268 = v_str_lit("]");
rt_print_val(_pv263); rt_print_sep(); rt_print_val(_pv264); rt_print_sep(); rt_print_val(_pv265); rt_print_sep(); rt_print_val(_pv266); rt_print_sep(); rt_print_val(_pv267); rt_print_sep(); rt_print_val(_pv268); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
g_gtmp = rt_add(g_gtmp, v_int(1));
l_atag = rt_box_new(g_gtmp);
({ rt_trace_push("scan", 2700); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_lines = rt_box_new(v_str_lit(""));
l_line = rt_box_new(v_str_lit(""));
l_lastln = rt_box_new(({ rt_trace_push("mi_line_at", 2703); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; }));
while (rt_truth(rt_cmp(g_gtype, v_int(5), "!="))) {
if (rt_truth(({ Val _an269 = (rt_cmp(g_gtok, v_str_lit("}"), "==")); rt_truth(_an269) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an269; }))) {
if (rt_truth(rt_cmp(rt_len((*l_line)), v_int(0), ">"))) {
(*l_lines) = rt_add(rt_add((*l_lines), ({ rt_trace_push("mi_atrim", 2706); Val _tr = c_mi_atrim((*l_line)); rt_trace_pop(); _tr; })), v_str_lit("\n"));
(*l_line) = v_str_lit("");
}
({ rt_trace_push("scan", 2709); Val _tr = c_scan(); rt_trace_pop(); _tr; });
break;
}
l_curln = rt_box_new(({ rt_trace_push("mi_line_at", 2711); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _an270 = (rt_cmp((*l_curln), (*l_lastln), "!=")); rt_truth(_an270) ? (rt_cmp(rt_len((*l_line)), v_int(0), ">")) : _an270; }))) {
(*l_lines) = rt_add(rt_add((*l_lines), ({ rt_trace_push("mi_atrim", 2712); Val _tr = c_mi_atrim((*l_line)); rt_trace_pop(); _tr; })), v_str_lit("\n"));
(*l_line) = v_str_lit("");
(*l_lastln) = (*l_curln);
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
if (rt_truth(rt_cmp(rt_len((*l_line)), v_int(0), ">"))) {
(*l_line) = rt_add(rt_strcut((*l_line), v_int(0), rt_sub(rt_len((*l_line)), v_int(1))), v_str_lit(":"));
}
else {
(*l_line) = v_str_lit(":");
}
}
else {
(*l_line) = rt_add(rt_add((*l_line), g_gtok), v_str_lit(" "));
}
({ rt_trace_push("scan", 2723); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_ga_slots = v_str_lit("");
g_ga_nslot = v_int(0);
g_ga_vars = v_str_lit("");
g_ga_written = v_str_lit(",");
g_ga_labels = v_str_lit("|");
g_ga_buf = v_str_lit("");
g_ga_pos = v_int(6);
({ rt_trace_push("mi_ax_lines", 2731); Val _tr = c_mi_ax_lines((*l_lines), v_int(0)); rt_trace_pop(); _tr; });
g_ga_pos = v_int(6);
({ rt_trace_push("mi_ax_lines", 2733); Val _tr = c_mi_ax_lines((*l_lines), v_int(1)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2734); Val _tr = c_mi_p1(v_int(95)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2735); Val _tr = c_mi_p1(v_int(94)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2736); Val _tr = c_mi_p1(v_int(91)); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_p1", 2737); Val _tr = c_mi_p1(v_int(195)); rt_trace_pop(); _tr; });
g_ga_pos = rt_add(g_ga_pos, v_int(4));
l_ns = rt_box_new(g_ga_nslot);
if (rt_truth(rt_cmp((*l_ns), v_int(1), "<"))) {
(*l_ns) = v_int(1);
}
l_tg = rt_box_new(rt_tostr((*l_atag)));
({ rt_trace_push("out", 2743); Val _tr = c_out(v_str_lit("{\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 2744); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("long long _as"), (*l_tg)), v_str_lit("[")), rt_tostr((*l_ns))), v_str_lit("];\n"))); rt_trace_pop(); _tr; });
l_si = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_si), g_ga_nslot, "<"))) {
l_ent = rt_box_new(({ rt_trace_push("list_at", 2747); Val _tr = c_list_at(g_ga_vars, (*l_si)); rt_trace_pop(); _tr; }));
l_mark = rt_box_new(rt_strcut((*l_ent), v_int(0), v_int(1)));
l_nm = rt_box_new(rt_strcut((*l_ent), v_int(1), rt_len((*l_ent))));
if (rt_truth(rt_cmp((*l_mark), v_str_lit("L"), "=="))) {
({ rt_trace_push("out", 2751); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("_as"), (*l_tg)), v_str_lit("[")), rt_tostr((*l_si))), v_str_lit("] = rt_asm_i64(l_")), (*l_nm)), v_str_lit(" ? *l_")), (*l_nm)), v_str_lit(" : v_null());\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 2753); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("_as"), (*l_tg)), v_str_lit("[")), rt_tostr((*l_si))), v_str_lit("] = rt_asm_i64(g_")), (*l_nm)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
(*l_si) = rt_add((*l_si), v_int(1));
}
({ rt_trace_push("out", 2755); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("static const unsigned char _ab"), (*l_tg)), v_str_lit("[] = {")), g_ga_buf), v_str_lit("};\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 2756); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_asm_run(_ab"), (*l_tg)), v_str_lit(", ")), rt_tostr(rt_sub(g_ga_pos, v_int(6)))), v_str_lit(", _as")), (*l_tg)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
l_wi = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_wi), g_ga_nslot, "<"))) {
if (rt_truth(({ Val _bo93 = rt_strfind(g_ga_written, rt_add(rt_add(v_str_lit(","), rt_tostr((*l_wi))), v_str_lit(",")), v_int(0)); Val _bo94 = v_int(0); rt_cmp(_bo93, _bo94, ">="); }))) {
l_ent2 = rt_box_new(({ rt_trace_push("list_at", 2760); Val _tr = c_list_at(g_ga_vars, (*l_wi)); rt_trace_pop(); _tr; }));
l_mark2 = rt_box_new(rt_strcut((*l_ent2), v_int(0), v_int(1)));
l_nm2 = rt_box_new(rt_strcut((*l_ent2), v_int(1), rt_len((*l_ent2))));
if (rt_truth(rt_cmp((*l_mark2), v_str_lit("L"), "=="))) {
({ rt_trace_push("out", 2764); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_box_set(&l_"), (*l_nm2)), v_str_lit(", v_int(_as")), (*l_tg)), v_str_lit("[")), rt_tostr((*l_wi))), v_str_lit("]));\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 2766); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_nm2)), v_str_lit(" = v_int(_as")), (*l_tg)), v_str_lit("[")), rt_tostr((*l_wi))), v_str_lit("]);\n"))); rt_trace_pop(); _tr; });
}
}
(*l_wi) = rt_add((*l_wi), v_int(1));
}
({ rt_trace_push("out", 2768); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
return v_bool(1);
return v_null();
}
static Val wrap_c_gen_asm(void *env, Val *args) { (void)env; (void)args; return c_gen_asm(); }
static Fn fob_c_gen_asm = {wrap_c_gen_asm, 0, 0, 0, "gen_asm"};
static Val c_fl_isdigit(Val p0) {
Val *l_c = rt_box_new(p0);
if (rt_truth(rt_cmp(rt_len((*l_c)), v_int(1), "!="))) {
return v_int(0);
}
if (rt_truth(({ Val _bo95 = rt_strfind(v_str_lit("0123456789"), (*l_c), v_int(0)); Val _bo96 = v_int(0); rt_cmp(_bo95, _bo96, ">="); }))) {
return v_int(1);
}
return v_int(0);
return v_null();
}
static Val wrap_c_fl_isdigit(void *env, Val *args) { (void)env; (void)args; return c_fl_isdigit(args[0]); }
static Fn fob_c_fl_isdigit = {wrap_c_fl_isdigit, 0, 0, 1, "fl_isdigit"};
static Val c_fl_isid(Val p0) {
Val *l_c = rt_box_new(p0);
if (rt_truth(rt_cmp(rt_len((*l_c)), v_int(1), "!="))) {
return v_int(0);
}
if (rt_truth(({ Val _bo97 = rt_strfind(v_str_lit("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_"), (*l_c), v_int(0)); Val _bo98 = v_int(0); rt_cmp(_bo97, _bo98, ">="); }))) {
return v_int(1);
}
return v_int(0);
return v_null();
}
static Val wrap_c_fl_isid(void *env, Val *args) { (void)env; (void)args; return c_fl_isid(args[0]); }
static Fn fob_c_fl_isid = {wrap_c_fl_isid, 0, 0, 1, "fl_isid"};
static Val c_fl_trim(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_a = NULL;
Val *l_n = NULL;
Val *l_b = NULL;
l_a = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_s)));
while (rt_truth(rt_cmp((*l_a), (*l_n), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_a), rt_add((*l_a), v_int(1))), v_str_lit(" "), "!="))) {
break;
}
(*l_a) = rt_add((*l_a), v_int(1));
}
l_b = rt_box_new((*l_n));
while (rt_truth(rt_cmp((*l_b), (*l_a), ">"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), rt_sub((*l_b), v_int(1)), (*l_b)), v_str_lit(" "), "!="))) {
break;
}
(*l_b) = rt_sub((*l_b), v_int(1));
}
return rt_strcut((*l_s), (*l_a), (*l_b));
return v_null();
}
static Val wrap_c_fl_trim(void *env, Val *args) { (void)env; (void)args; return c_fl_trim(args[0]); }
static Fn fob_c_fl_trim = {wrap_c_fl_trim, 0, 0, 1, "fl_trim"};
static Val c_fl_name_at(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_p = rt_box_new(p1);
Val *l_n = NULL;
Val *l_q = NULL;
Val *l_nm = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_q = rt_box_new((*l_p));
l_nm = rt_box_new(v_str_lit(""));
while (rt_truth(rt_cmp((*l_q), (*l_n), "<"))) {
if (rt_truth(rt_cmp(({ rt_trace_push("fl_isid", 2812); Val _tr = c_fl_isid(rt_strcut((*l_s), (*l_q), rt_add((*l_q), v_int(1)))); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
break;
}
(*l_nm) = rt_add((*l_nm), rt_strcut((*l_s), (*l_q), rt_add((*l_q), v_int(1))));
(*l_q) = rt_add((*l_q), v_int(1));
}
return rt_add(rt_add((*l_nm), v_str_lit("|")), rt_tostr((*l_q)));
return v_null();
}
static Val wrap_c_fl_name_at(void *env, Val *args) { (void)env; (void)args; return c_fl_name_at(args[0], args[1]); }
static Fn fob_c_fl_name_at = {wrap_c_fl_name_at, 0, 0, 2, "fl_name_at"};
static Val c_fl_split2(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
Val *l_d = NULL;
Val *l_i = NULL;
Val *l_c = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_d = rt_box_new(v_int(0));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
l_c = rt_box_new(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
if (rt_truth(rt_cmp((*l_c), v_str_lit("("), "=="))) {
(*l_d) = rt_add((*l_d), v_int(1));
}
if (rt_truth(rt_cmp((*l_c), v_str_lit(")"), "=="))) {
(*l_d) = rt_sub((*l_d), v_int(1));
}
if (rt_truth(({ Val _an271 = (rt_cmp((*l_c), v_str_lit(","), "==")); rt_truth(_an271) ? (rt_cmp((*l_d), v_int(0), "==")) : _an271; }))) {
return rt_add(rt_add(rt_strcut((*l_s), v_int(0), (*l_i)), v_str_lit("|")), rt_strcut((*l_s), rt_add((*l_i), v_int(1)), (*l_n)));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return v_str_lit("");
return v_null();
}
static Val wrap_c_fl_split2(void *env, Val *args) { (void)env; (void)args; return c_fl_split2(args[0]); }
static Fn fob_c_fl_split2 = {wrap_c_fl_split2, 0, 0, 1, "fl_split2"};
static Val c_fl_split3(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_a = NULL;
Val *l_k = NULL;
Val *l_l = NULL;
Val *l_rest = NULL;
Val *l_b = NULL;
Val *l_k2 = NULL;
l_a = rt_box_new(({ rt_trace_push("fl_split2", 2837); Val _tr = c_fl_split2((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_a)), v_int(0), "=="))) {
return v_str_lit("");
}
l_k = rt_box_new(rt_strfind((*l_a), v_str_lit("|"), v_int(0)));
l_l = rt_box_new(rt_strcut((*l_a), v_int(0), (*l_k)));
l_rest = rt_box_new(rt_strcut((*l_a), rt_add((*l_k), v_int(1)), rt_len((*l_a))));
l_b = rt_box_new(({ rt_trace_push("fl_split2", 2843); Val _tr = c_fl_split2((*l_rest)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_b)), v_int(0), "=="))) {
return v_str_lit("");
}
l_k2 = rt_box_new(rt_strfind((*l_b), v_str_lit("|"), v_int(0)));
return rt_add(rt_add(rt_add(rt_add(rt_add((*l_l), v_str_lit("|")), rt_strcut((*l_b), v_int(0), (*l_k2))), v_str_lit("|")), rt_strcut((*l_b), rt_add((*l_k2), v_int(1)), rt_len((*l_b)))), v_str_lit("|"));
return v_null();
}
static Val wrap_c_fl_split3(void *env, Val *args) { (void)env; (void)args; return c_fl_split3(args[0]); }
static Fn fob_c_fl_split3 = {wrap_c_fl_split3, 0, 0, 1, "fl_split3"};
static Val c_fl_at(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_idx = rt_box_new(p1);
Val *l_k = NULL;
Val *l_cur = NULL;
Val *l_i = NULL;
Val *l_n = NULL;
Val *l_c = NULL;
l_k = rt_box_new(v_int(0));
l_cur = rt_box_new(v_str_lit(""));
l_i = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_s)));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
l_c = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
(*l_c) = rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1)));
}
if (rt_truth(({ Val _or272 = (rt_cmp((*l_c), v_str_lit(","), "==")); rt_truth(_or272) ? _or272 : (rt_cmp((*l_i), (*l_n), "==")); }))) {
if (rt_truth(rt_cmp((*l_k), (*l_idx), "=="))) {
return (*l_cur);
}
(*l_k) = rt_add((*l_k), v_int(1));
(*l_cur) = v_str_lit("");
}
else {
(*l_cur) = rt_add((*l_cur), (*l_c));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return v_str_lit("");
return v_null();
}
static Val wrap_c_fl_at(void *env, Val *args) { (void)env; (void)args; return c_fl_at(args[0], args[1]); }
static Fn fob_c_fl_at = {wrap_c_fl_at, 0, 0, 2, "fl_at"};
static Val c_fl_isnum(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
Val *l_i = NULL;
l_n = rt_box_new(rt_len((*l_s)));
if (rt_truth(rt_cmp((*l_n), v_int(0), "=="))) {
return v_int(0);
}
l_i = rt_box_new(v_int(0));
if (rt_truth(rt_cmp(rt_strcut((*l_s), v_int(0), v_int(1)), v_str_lit("-"), "=="))) {
(*l_i) = v_int(1);
}
if (rt_truth(rt_cmp((*l_i), (*l_n), ">="))) {
return v_int(0);
}
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
if (rt_truth(rt_cmp(({ rt_trace_push("fl_isdigit", 2878); Val _tr = c_fl_isdigit(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1)))); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return v_int(1);
return v_null();
}
static Val wrap_c_fl_isnum(void *env, Val *args) { (void)env; (void)args; return c_fl_isnum(args[0]); }
static Fn fob_c_fl_isnum = {wrap_c_fl_isnum, 0, 0, 1, "fl_isnum"};
static Val c_fl_operand(Val p0) {
Val *l_t = rt_box_new(p0);
Val *l_s = NULL;
Val *l_n = NULL;
Val *l_r = NULL;
Val *l_k = NULL;
Val *l_nm = NULL;
Val *l_rl = NULL;
Val *l_kl = NULL;
Val *l_nl = NULL;
Val *l_num = NULL;
l_s = rt_box_new(({ rt_trace_push("fl_trim", 2886); Val _tr = c_fl_trim((*l_t)); rt_trace_pop(); _tr; }));
l_n = rt_box_new(rt_len((*l_s)));
if (rt_truth(rt_cmp((*l_n), v_int(2), ">"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), v_int(0), v_int(2)), v_str_lit("g_"), "=="))) {
l_r = rt_box_new(({ rt_trace_push("fl_name_at", 2890); Val _tr = c_fl_name_at((*l_s), v_int(2)); rt_trace_pop(); _tr; }));
l_k = rt_box_new(rt_strfind((*l_r), v_str_lit("|"), v_int(0)));
l_nm = rt_box_new(rt_strcut((*l_r), v_int(0), (*l_k)));
if (rt_truth(({ Val _an273 = (rt_cmp(rt_len((*l_nm)), v_int(0), ">")); rt_truth(_an273) ? (rt_cmp(rt_add(v_int(2), rt_len((*l_nm))), (*l_n), "==")) : _an273; }))) {
return rt_add(v_str_lit("V:"), (*l_nm));
}
return v_str_lit("");
}
}
if (rt_truth(rt_cmp((*l_n), v_int(5), ">"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), v_int(0), v_int(4)), v_str_lit("(*l_"), "=="))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), rt_sub((*l_n), v_int(1)), (*l_n)), v_str_lit(")"), "=="))) {
l_rl = rt_box_new(({ rt_trace_push("fl_name_at", 2900); Val _tr = c_fl_name_at((*l_s), v_int(4)); rt_trace_pop(); _tr; }));
l_kl = rt_box_new(rt_strfind((*l_rl), v_str_lit("|"), v_int(0)));
l_nl = rt_box_new(rt_strcut((*l_rl), v_int(0), (*l_kl)));
if (rt_truth(({ Val _an274 = (rt_cmp(rt_len((*l_nl)), v_int(0), ">")); rt_truth(_an274) ? (rt_cmp(rt_add(v_int(5), rt_len((*l_nl))), (*l_n), "==")) : _an274; }))) {
return rt_add(v_str_lit("L:"), (*l_nl));
}
return v_str_lit("");
}
}
}
if (rt_truth(rt_cmp((*l_n), v_int(7), ">"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), v_int(0), v_int(6)), v_str_lit("v_int("), "=="))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), rt_sub((*l_n), v_int(1)), (*l_n)), v_str_lit(")"), "=="))) {
l_num = rt_box_new(rt_strcut((*l_s), v_int(6), rt_sub((*l_n), v_int(1))));
if (rt_truth(rt_cmp(({ rt_trace_push("fl_isnum", 2909); Val _tr = c_fl_isnum((*l_num)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return rt_add(v_str_lit("N:"), (*l_num));
}
}
}
}
return v_str_lit("");
return v_null();
}
static Val wrap_c_fl_operand(void *env, Val *args) { (void)env; (void)args; return c_fl_operand(args[0]); }
static Fn fob_c_fl_operand = {wrap_c_fl_operand, 0, 0, 1, "fl_operand"};
static Val c_fl_stmt(Val p0) {
Val *l_line = rt_box_new(p0);
Val *l_s = NULL;
Val *l_n = NULL;
Val *l_dst = NULL;
Val *l_head = NULL;
Val *l_pos = NULL;
Val *l_rg = NULL;
Val *l_kg = NULL;
Val *l_ng = NULL;
Val *l_rl = NULL;
Val *l_kl = NULL;
Val *l_nl = NULL;
Val *l_rhs = NULL;
Val *l_rn = NULL;
Val *l_num0 = NULL;
Val *l_kind = NULL;
Val *l_inner = NULL;
Val *l_two = NULL;
Val *l_kk = NULL;
Val *l_lft = NULL;
Val *l_rgt = NULL;
Val *l_want = NULL;
Val *l_lo = NULL;
Val *l_ro = NULL;
l_s = rt_box_new(({ rt_trace_push("fl_trim", 2916); Val _tr = c_fl_trim((*l_line)); rt_trace_pop(); _tr; }));
l_n = rt_box_new(rt_len((*l_s)));
if (rt_truth(rt_cmp((*l_n), v_int(8), "<"))) {
return v_str_lit("");
}
if (rt_truth(rt_cmp(rt_strcut((*l_s), rt_sub((*l_n), v_int(1)), (*l_n)), v_str_lit(";"), "!="))) {
return v_str_lit("");
}
(*l_s) = ({ rt_trace_push("fl_trim", 2922); Val _tr = c_fl_trim(rt_strcut((*l_s), v_int(0), rt_sub((*l_n), v_int(1)))); rt_trace_pop(); _tr; });
(*l_n) = rt_len((*l_s));
l_dst = rt_box_new(v_str_lit(""));
l_head = rt_box_new(v_str_lit(""));
l_pos = rt_box_new(v_int(0));
if (rt_truth(rt_cmp(rt_strcut((*l_s), v_int(0), v_int(2)), v_str_lit("g_"), "=="))) {
l_rg = rt_box_new(({ rt_trace_push("fl_name_at", 2928); Val _tr = c_fl_name_at((*l_s), v_int(2)); rt_trace_pop(); _tr; }));
l_kg = rt_box_new(rt_strfind((*l_rg), v_str_lit("|"), v_int(0)));
l_ng = rt_box_new(rt_strcut((*l_rg), v_int(0), (*l_kg)));
(*l_dst) = rt_add(v_str_lit("V:"), (*l_ng));
(*l_pos) = rt_add(v_int(2), rt_len((*l_ng)));
(*l_head) = rt_add(v_str_lit("g_"), (*l_ng));
}
if (rt_truth(rt_cmp(rt_strcut((*l_s), v_int(0), v_int(4)), v_str_lit("(*l_"), "=="))) {
l_rl = rt_box_new(({ rt_trace_push("fl_name_at", 2935); Val _tr = c_fl_name_at((*l_s), v_int(4)); rt_trace_pop(); _tr; }));
l_kl = rt_box_new(rt_strfind((*l_rl), v_str_lit("|"), v_int(0)));
l_nl = rt_box_new(rt_strcut((*l_rl), v_int(0), (*l_kl)));
(*l_dst) = rt_add(v_str_lit("L:"), (*l_nl));
(*l_pos) = rt_add(v_int(5), rt_len((*l_nl)));
(*l_head) = rt_add(rt_add(v_str_lit("(*l_"), (*l_nl)), v_str_lit(")"));
}
if (rt_truth(rt_cmp(rt_len((*l_dst)), v_int(2), "<="))) {
return v_str_lit("");
}
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_pos), rt_add((*l_pos), v_int(3))), v_str_lit(" = "), "!="))) {
return v_str_lit("");
}
l_rhs = rt_box_new(rt_strcut((*l_s), rt_add((*l_pos), v_int(3)), (*l_n)));
l_rn = rt_box_new(rt_len((*l_rhs)));
if (rt_truth(rt_cmp((*l_rn), v_int(7), ">"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_rhs), v_int(0), v_int(6)), v_str_lit("v_int("), "=="))) {
if (rt_truth(rt_cmp(rt_strcut((*l_rhs), rt_sub((*l_rn), v_int(1)), (*l_rn)), v_str_lit(")"), "=="))) {
l_num0 = rt_box_new(rt_strcut((*l_rhs), v_int(6), rt_sub((*l_rn), v_int(1))));
if (rt_truth(rt_cmp(({ rt_trace_push("fl_isnum", 2950); Val _tr = c_fl_isnum((*l_num0)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return rt_add(rt_add(rt_add(rt_add(v_str_lit("set,"), (*l_dst)), v_str_lit(",N:")), (*l_num0)), v_str_lit(",N:0"));
}
}
}
}
l_kind = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_rn), v_int(7), ">"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_rhs), v_int(0), v_int(7)), v_str_lit("rt_add("), "=="))) {
(*l_kind) = v_str_lit("add");
}
if (rt_truth(rt_cmp(rt_strcut((*l_rhs), v_int(0), v_int(7)), v_str_lit("rt_sub("), "=="))) {
(*l_kind) = v_str_lit("sub");
}
if (rt_truth(rt_cmp(rt_strcut((*l_rhs), v_int(0), v_int(7)), v_str_lit("rt_mul("), "=="))) {
(*l_kind) = v_str_lit("mul");
}
}
if (rt_truth(rt_cmp(rt_len((*l_kind)), v_int(0), "=="))) {
return v_str_lit("");
}
if (rt_truth(rt_cmp(rt_strcut((*l_rhs), rt_sub((*l_rn), v_int(1)), (*l_rn)), v_str_lit(")"), "!="))) {
return v_str_lit("");
}
l_inner = rt_box_new(rt_strcut((*l_rhs), v_int(7), rt_sub((*l_rn), v_int(1))));
l_two = rt_box_new(({ rt_trace_push("fl_split2", 2966); Val _tr = c_fl_split2((*l_inner)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_two)), v_int(0), "=="))) {
return v_str_lit("");
}
l_kk = rt_box_new(rt_strfind((*l_two), v_str_lit("|"), v_int(0)));
l_lft = rt_box_new(rt_strcut((*l_two), v_int(0), (*l_kk)));
l_rgt = rt_box_new(rt_strcut((*l_two), rt_add((*l_kk), v_int(1)), rt_len((*l_two))));
l_want = rt_box_new((*l_head));
if (rt_truth(rt_cmp(({ rt_trace_push("fl_trim", 2973); Val _tr = c_fl_trim((*l_lft)); rt_trace_pop(); _tr; }), (*l_want), "!="))) {
return v_str_lit("");
}
l_lo = rt_box_new(({ rt_trace_push("fl_operand", 2976); Val _tr = c_fl_operand((*l_lft)); rt_trace_pop(); _tr; }));
l_ro = rt_box_new(({ rt_trace_push("fl_operand", 2977); Val _tr = c_fl_operand((*l_rgt)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or275 = (rt_cmp(rt_len((*l_lo)), v_int(0), "==")); rt_truth(_or275) ? _or275 : (rt_cmp(rt_len((*l_ro)), v_int(0), "==")); }))) {
return v_str_lit("");
}
return rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_kind), v_str_lit(",")), (*l_dst)), v_str_lit(",")), (*l_lo)), v_str_lit(",")), (*l_ro));
return v_null();
}
static Val wrap_c_fl_stmt(void *env, Val *args) { (void)env; (void)args; return c_fl_stmt(args[0]); }
static Fn fob_c_fl_stmt = {wrap_c_fl_stmt, 0, 0, 1, "fl_stmt"};
static Val c_fl_cond(Val p0) {
Val *l_cond = rt_box_new(p0);
Val *l_s = NULL;
Val *l_n = NULL;
Val *l_three = NULL;
Val *l_a = NULL;
Val *l_b = NULL;
Val *l_ka = NULL;
Val *l_kb = NULL;
Val *l_opraw = NULL;
Val *l_m = NULL;
Val *l_op = NULL;
l_s = rt_box_new(({ rt_trace_push("fl_trim", 2984); Val _tr = c_fl_trim((*l_cond)); rt_trace_pop(); _tr; }));
l_n = rt_box_new(rt_len((*l_s)));
if (rt_truth(rt_cmp((*l_n), v_int(12), "<"))) {
return v_str_lit("");
}
if (rt_truth(rt_cmp(rt_strcut((*l_s), v_int(0), v_int(7)), v_str_lit("rt_cmp("), "!="))) {
return v_str_lit("");
}
if (rt_truth(rt_cmp(rt_strcut((*l_s), rt_sub((*l_n), v_int(1)), (*l_n)), v_str_lit(")"), "!="))) {
return v_str_lit("");
}
l_three = rt_box_new(({ rt_trace_push("fl_split3", 2992); Val _tr = c_fl_split3(rt_strcut((*l_s), v_int(7), rt_sub((*l_n), v_int(1)))); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_three)), v_int(0), "=="))) {
return v_str_lit("");
}
l_a = rt_box_new(({ rt_trace_push("fl_operand", 2995); Val _tr = c_fl_operand(({ rt_trace_push("list_at", 2994); Val _tr = c_list_at((*l_three), v_int(0)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; }));
l_b = rt_box_new(({ rt_trace_push("fl_operand", 2996); Val _tr = c_fl_operand(({ rt_trace_push("list_at", 2995); Val _tr = c_list_at((*l_three), v_int(1)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or276 = (rt_cmp(rt_len((*l_a)), v_int(0), "==")); rt_truth(_or276) ? _or276 : (rt_cmp(rt_len((*l_b)), v_int(0), "==")); }))) {
return v_str_lit("");
}
l_ka = rt_box_new(rt_strcut((*l_a), v_int(0), v_int(2)));
l_kb = rt_box_new(rt_strcut((*l_b), v_int(0), v_int(2)));
if (rt_truth(({ Val _an277 = (rt_cmp((*l_ka), v_str_lit("V:"), "!=")); rt_truth(_an277) ? (rt_cmp((*l_ka), v_str_lit("L:"), "!=")) : _an277; }))) {
return v_str_lit("");
}
if (rt_truth(({ Val _an279 = (({ Val _an278 = (rt_cmp((*l_kb), v_str_lit("V:"), "!=")); rt_truth(_an278) ? (rt_cmp((*l_kb), v_str_lit("L:"), "!=")) : _an278; })); rt_truth(_an279) ? (rt_cmp((*l_kb), v_str_lit("N:"), "!=")) : _an279; }))) {
return v_str_lit("");
}
l_opraw = rt_box_new(({ rt_trace_push("fl_trim", 3005); Val _tr = c_fl_trim(({ rt_trace_push("list_at", 3004); Val _tr = c_list_at((*l_three), v_int(2)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; }));
l_m = rt_box_new(rt_len((*l_opraw)));
if (rt_truth(rt_cmp((*l_m), v_int(3), "<"))) {
return v_str_lit("");
}
if (rt_truth(rt_cmp(rt_strcut((*l_opraw), v_int(0), v_int(1)), v_str_lit("\""), "!="))) {
return v_str_lit("");
}
if (rt_truth(rt_cmp(rt_strcut((*l_opraw), rt_sub((*l_m), v_int(1)), (*l_m)), v_str_lit("\""), "!="))) {
return v_str_lit("");
}
l_op = rt_box_new(rt_strcut((*l_opraw), v_int(1), rt_sub((*l_m), v_int(1))));
if (rt_truth(({ Val _an284 = (({ Val _an283 = (({ Val _an282 = (({ Val _an281 = (({ Val _an280 = (rt_cmp((*l_op), v_str_lit("<"), "!=")); rt_truth(_an280) ? (rt_cmp((*l_op), v_str_lit("<="), "!=")) : _an280; })); rt_truth(_an281) ? (rt_cmp((*l_op), v_str_lit(">"), "!=")) : _an281; })); rt_truth(_an282) ? (rt_cmp((*l_op), v_str_lit(">="), "!=")) : _an282; })); rt_truth(_an283) ? (rt_cmp((*l_op), v_str_lit("=="), "!=")) : _an283; })); rt_truth(_an284) ? (rt_cmp((*l_op), v_str_lit("!="), "!=")) : _an284; }))) {
return v_str_lit("");
}
return rt_add(rt_add(rt_add(rt_add(rt_add((*l_op), v_str_lit("|")), (*l_a)), v_str_lit("|")), (*l_b)), v_str_lit("|"));
return v_null();
}
static Val wrap_c_fl_cond(void *env, Val *args) { (void)env; (void)args; return c_fl_cond(args[0]); }
static Fn fob_c_fl_cond = {wrap_c_fl_cond, 0, 0, 1, "fl_cond"};
static Val c_fl_name2(Val p0) {
Val *l_e = rt_box_new(p0);
return rt_strcut((*l_e), v_int(2), rt_len((*l_e)));
return v_null();
}
static Val wrap_c_fl_name2(void *env, Val *args) { (void)env; (void)args; return c_fl_name2(args[0]); }
static Fn fob_c_fl_name2 = {wrap_c_fl_name2, 0, 0, 1, "fl_name2"};
static Val c_fl_acc(Val p0) {
Val *l_e = rt_box_new(p0);
if (rt_truth(rt_cmp(rt_strcut((*l_e), v_int(0), v_int(2)), v_str_lit("L:"), "=="))) {
return rt_add(rt_add(v_str_lit("(*l_"), ({ rt_trace_push("fl_name2", 3024); Val _tr = c_fl_name2((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
return rt_add(v_str_lit("g_"), ({ rt_trace_push("fl_name2", 3027); Val _tr = c_fl_name2((*l_e)); rt_trace_pop(); _tr; }));
return v_null();
}
static Val wrap_c_fl_acc(void *env, Val *args) { (void)env; (void)args; return c_fl_acc(args[0]); }
static Fn fob_c_fl_acc = {wrap_c_fl_acc, 0, 0, 1, "fl_acc"};
static Val c_fl_isvar(Val p0) {
Val *l_e = rt_box_new(p0);
if (rt_truth(rt_cmp(rt_strcut((*l_e), v_int(0), v_int(2)), v_str_lit("V:"), "=="))) {
return v_int(1);
}
if (rt_truth(rt_cmp(rt_strcut((*l_e), v_int(0), v_int(2)), v_str_lit("L:"), "=="))) {
return v_int(1);
}
return v_int(0);
return v_null();
}
static Val wrap_c_fl_isvar(void *env, Val *args) { (void)env; (void)args; return c_fl_isvar(args[0]); }
static Fn fob_c_fl_isvar = {wrap_c_fl_isvar, 0, 0, 1, "fl_isvar"};
static Val c_fl_side(Val p0) {
Val *l_e = rt_box_new(p0);
if (rt_truth(rt_cmp(rt_strcut((*l_e), v_int(0), v_int(2)), v_str_lit("V:"), "=="))) {
return rt_add(v_str_lit("_f_"), rt_strcut((*l_e), v_int(2), rt_len((*l_e))));
}
if (rt_truth(rt_cmp(rt_strcut((*l_e), v_int(0), v_int(2)), v_str_lit("L:"), "=="))) {
return rt_add(v_str_lit("_f_"), rt_strcut((*l_e), v_int(2), rt_len((*l_e))));
}
if (rt_truth(rt_cmp(rt_strcut((*l_e), v_int(0), v_int(2)), v_str_lit("N:"), "=="))) {
return rt_add(rt_strcut((*l_e), v_int(2), rt_len((*l_e))), v_str_lit("LL"));
}
return v_str_lit("0LL");
return v_null();
}
static Val wrap_c_fl_side(void *env, Val *args) { (void)env; (void)args; return c_fl_side(args[0]); }
static Fn fob_c_fl_side = {wrap_c_fl_side, 0, 0, 1, "fl_side"};
static Val c_fl_addvar(Val p0, Val p1) {
Val *l_vars = rt_box_new(p0);
Val *l_nm = rt_box_new(p1);
if (rt_truth(rt_cmp(rt_len((*l_nm)), v_int(0), "=="))) {
return (*l_vars);
}
if (rt_truth(({ Val _bo99 = rt_list_has((*l_vars), (*l_nm)); Val _bo100 = v_int(1); rt_cmp(_bo99, _bo100, "=="); }))) {
return (*l_vars);
}
return rt_add(rt_add((*l_vars), (*l_nm)), v_str_lit("|"));
return v_null();
}
static Val wrap_c_fl_addvar(void *env, Val *args) { (void)env; (void)args; return c_fl_addvar(args[0], args[1]); }
static Fn fob_c_fl_addvar = {wrap_c_fl_addvar, 0, 0, 2, "fl_addvar"};
static Val c_fl_prog(Val p0) {
Val *l_body = rt_box_new(p0);
Val *l_prog = NULL;
Val *l_i = NULL;
Val *l_n = NULL;
Val *l_e = NULL;
Val *l_line = NULL;
Val *l_st = NULL;
l_prog = rt_box_new(v_str_lit(""));
l_i = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_body)));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
l_e = rt_box_new((*l_i));
while (rt_truth(rt_cmp((*l_e), (*l_n), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_body), (*l_e), rt_add((*l_e), v_int(1))), v_str_lit("\n"), "=="))) {
break;
}
(*l_e) = rt_add((*l_e), v_int(1));
}
l_line = rt_box_new(rt_strcut((*l_body), (*l_i), (*l_e)));
if (rt_truth(rt_cmp(rt_len(({ rt_trace_push("fl_trim", 3064); Val _tr = c_fl_trim((*l_line)); rt_trace_pop(); _tr; })), v_int(0), ">"))) {
l_st = rt_box_new(({ rt_trace_push("fl_stmt", 3066); Val _tr = c_fl_stmt((*l_line)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_st)), v_int(0), "=="))) {
return v_str_lit("");
}
(*l_prog) = rt_add(rt_add((*l_prog), (*l_st)), v_str_lit("\n"));
}
(*l_i) = rt_add((*l_e), v_int(1));
}
return (*l_prog);
return v_null();
}
static Val wrap_c_fl_prog(void *env, Val *args) { (void)env; (void)args; return c_fl_prog(args[0]); }
static Fn fob_c_fl_prog = {wrap_c_fl_prog, 0, 0, 1, "fl_prog"};
static Val c_fl_prog_vars(Val p0, Val p1) {
Val *l_prog = rt_box_new(p0);
Val *l_seed = rt_box_new(p1);
Val *l_vars = NULL;
Val *l_i = NULL;
Val *l_n = NULL;
Val *l_e = NULL;
Val *l_st = NULL;
Val *l_o1 = NULL;
Val *l_o2 = NULL;
l_vars = rt_box_new((*l_seed));
l_i = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_prog)));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
l_e = rt_box_new((*l_i));
while (rt_truth(rt_cmp((*l_e), (*l_n), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_prog), (*l_e), rt_add((*l_e), v_int(1))), v_str_lit("\n"), "=="))) {
break;
}
(*l_e) = rt_add((*l_e), v_int(1));
}
l_st = rt_box_new(rt_strcut((*l_prog), (*l_i), (*l_e)));
if (rt_truth(rt_cmp(rt_len((*l_st)), v_int(0), ">"))) {
(*l_vars) = ({ rt_trace_push("fl_addvar", 3086); Val _tr = c_fl_addvar((*l_vars), ({ rt_trace_push("fl_at", 3085); Val _tr = c_fl_at((*l_st), v_int(1)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
l_o1 = rt_box_new(({ rt_trace_push("fl_at", 3087); Val _tr = c_fl_at((*l_st), v_int(2)); rt_trace_pop(); _tr; }));
l_o2 = rt_box_new(({ rt_trace_push("fl_at", 3088); Val _tr = c_fl_at((*l_st), v_int(3)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(({ rt_trace_push("fl_isvar", 3088); Val _tr = c_fl_isvar((*l_o1)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
(*l_vars) = ({ rt_trace_push("fl_addvar", 3090); Val _tr = c_fl_addvar((*l_vars), (*l_o1)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(({ rt_trace_push("fl_isvar", 3090); Val _tr = c_fl_isvar((*l_o2)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
(*l_vars) = ({ rt_trace_push("fl_addvar", 3092); Val _tr = c_fl_addvar((*l_vars), (*l_o2)); rt_trace_pop(); _tr; });
}
}
(*l_i) = rt_add((*l_e), v_int(1));
}
return (*l_vars);
return v_null();
}
static Val wrap_c_fl_prog_vars(void *env, Val *args) { (void)env; (void)args; return c_fl_prog_vars(args[0], args[1]); }
static Fn fob_c_fl_prog_vars = {wrap_c_fl_prog_vars, 0, 0, 2, "fl_prog_vars"};
static Val c_fl_dropvar(Val p0, Val p1) {
Val *l_vars = rt_box_new(p0);
Val *l_nm = rt_box_new(p1);
Val *l_res = NULL;
Val *l_k = NULL;
Val *l_a = NULL;
l_res = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
while (rt_truth(v_int(1))) {
l_a = rt_box_new(({ rt_trace_push("list_at", 3101); Val _tr = c_list_at((*l_vars), (*l_k)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_a)), v_int(0), "=="))) {
break;
}
if (rt_truth(rt_cmp((*l_a), (*l_nm), "!="))) {
(*l_res) = ({ rt_trace_push("fl_addvar", 3105); Val _tr = c_fl_addvar((*l_res), (*l_a)); rt_trace_pop(); _tr; });
}
(*l_k) = rt_add((*l_k), v_int(1));
}
return (*l_res);
return v_null();
}
static Val wrap_c_fl_dropvar(void *env, Val *args) { (void)env; (void)args; return c_fl_dropvar(args[0], args[1]); }
static Fn fob_c_fl_dropvar = {wrap_c_fl_dropvar, 0, 0, 2, "fl_dropvar"};
static Val c_fl_guard(Val p0) {
Val *l_vars = rt_box_new(p0);
Val *l_gd = NULL;
Val *l_k = NULL;
Val *l_e = NULL;
l_gd = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
while (rt_truth(v_int(1))) {
l_e = rt_box_new(({ rt_trace_push("list_at", 3115); Val _tr = c_list_at((*l_vars), (*l_k)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_e)), v_int(0), "=="))) {
break;
}
if (rt_truth(rt_cmp(rt_len((*l_gd)), v_int(0), ">"))) {
(*l_gd) = rt_add((*l_gd), v_str_lit(" && "));
}
if (rt_truth(rt_cmp(rt_strcut((*l_e), v_int(0), v_int(2)), v_str_lit("L:"), "=="))) {
(*l_gd) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_gd), v_str_lit("l_")), ({ rt_trace_push("fl_name2", 3120); Val _tr = c_fl_name2((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(" != NULL && (*l_")), ({ rt_trace_push("fl_name2", 3120); Val _tr = c_fl_name2((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(").t == V_INT"));
}
else {
(*l_gd) = rt_add(rt_add(rt_add((*l_gd), v_str_lit("g_")), ({ rt_trace_push("fl_name2", 3122); Val _tr = c_fl_name2((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(".t == V_INT"));
}
(*l_k) = rt_add((*l_k), v_int(1));
}
return (*l_gd);
return v_null();
}
static Val wrap_c_fl_guard(void *env, Val *args) { (void)env; (void)args; return c_fl_guard(args[0]); }
static Fn fob_c_fl_guard = {wrap_c_fl_guard, 0, 0, 1, "fl_guard"};
static Val c_fl_hoist(Val p0) {
Val *l_vars = rt_box_new(p0);
Val *l_code = NULL;
Val *l_k = NULL;
Val *l_e = NULL;
l_code = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
while (rt_truth(v_int(1))) {
l_e = rt_box_new(({ rt_trace_push("list_at", 3132); Val _tr = c_list_at((*l_vars), (*l_k)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_e)), v_int(0), "=="))) {
break;
}
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), v_str_lit("long long _f_")), ({ rt_trace_push("fl_name2", 3134); Val _tr = c_fl_name2((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(" = ")), ({ rt_trace_push("fl_acc", 3134); Val _tr = c_fl_acc((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(".i;\n"));
(*l_k) = rt_add((*l_k), v_int(1));
}
return (*l_code);
return v_null();
}
static Val wrap_c_fl_hoist(void *env, Val *args) { (void)env; (void)args; return c_fl_hoist(args[0]); }
static Fn fob_c_fl_hoist = {wrap_c_fl_hoist, 0, 0, 1, "fl_hoist"};
static Val c_fl_writeback(Val p0) {
Val *l_vars = rt_box_new(p0);
Val *l_code = NULL;
Val *l_k = NULL;
Val *l_e = NULL;
l_code = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
while (rt_truth(v_int(1))) {
l_e = rt_box_new(({ rt_trace_push("list_at", 3143); Val _tr = c_list_at((*l_vars), (*l_k)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_e)), v_int(0), "=="))) {
break;
}
(*l_code) = rt_add(rt_add(rt_add(rt_add((*l_code), ({ rt_trace_push("fl_acc", 3145); Val _tr = c_fl_acc((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(" = v_int(_f_")), ({ rt_trace_push("fl_name2", 3145); Val _tr = c_fl_name2((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(");\n"));
(*l_k) = rt_add((*l_k), v_int(1));
}
return (*l_code);
return v_null();
}
static Val wrap_c_fl_writeback(void *env, Val *args) { (void)env; (void)args; return c_fl_writeback(args[0]); }
static Fn fob_c_fl_writeback = {wrap_c_fl_writeback, 0, 0, 1, "fl_writeback"};
static Val c_fl_syncall_of(Val p0) {
Val *l_vars = rt_box_new(p0);
Val *l_code = NULL;
Val *l_k = NULL;
Val *l_e = NULL;
l_code = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
while (rt_truth(v_int(1))) {
l_e = rt_box_new(({ rt_trace_push("list_at", 3156); Val _tr = c_list_at((*l_vars), (*l_k)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_e)), v_int(0), "=="))) {
break;
}
if (rt_truth(rt_cmp(rt_strcut((*l_e), v_int(0), v_int(2)), v_str_lit("L:"), "!="))) {
(*l_code) = rt_add(rt_add(rt_add(rt_add((*l_code), ({ rt_trace_push("fl_acc", 3159); Val _tr = c_fl_acc((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(" = v_int(_f_")), ({ rt_trace_push("fl_name2", 3159); Val _tr = c_fl_name2((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(");\n"));
}
(*l_k) = rt_add((*l_k), v_int(1));
}
return (*l_code);
return v_null();
}
static Val wrap_c_fl_syncall_of(void *env, Val *args) { (void)env; (void)args; return c_fl_syncall_of(args[0]); }
static Fn fob_c_fl_syncall_of = {wrap_c_fl_syncall_of, 0, 0, 1, "fl_syncall_of"};
static Val c_fl_refresh_of(Val p0) {
Val *l_vars = rt_box_new(p0);
Val *l_code = NULL;
Val *l_k = NULL;
Val *l_e = NULL;
l_code = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
while (rt_truth(v_int(1))) {
l_e = rt_box_new(({ rt_trace_push("list_at", 3170); Val _tr = c_list_at((*l_vars), (*l_k)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_e)), v_int(0), "=="))) {
break;
}
if (rt_truth(rt_cmp(rt_strcut((*l_e), v_int(0), v_int(2)), v_str_lit("L:"), "!="))) {
(*l_code) = rt_add(rt_add(rt_add((*l_code), v_str_lit("if (")), ({ rt_trace_push("fl_acc", 3173); Val _tr = c_fl_acc((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(".t != V_INT) { __FLDP__ }\n"));
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), v_str_lit("_f_")), ({ rt_trace_push("fl_name2", 3174); Val _tr = c_fl_name2((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(" = ")), ({ rt_trace_push("fl_acc", 3174); Val _tr = c_fl_acc((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(".i;\n"));
}
(*l_k) = rt_add((*l_k), v_int(1));
}
return (*l_code);
return v_null();
}
static Val wrap_c_fl_refresh_of(void *env, Val *args) { (void)env; (void)args; return c_fl_refresh_of(args[0]); }
static Fn fob_c_fl_refresh_of = {wrap_c_fl_refresh_of, 0, 0, 1, "fl_refresh_of"};
static Val c_fl_emit(Val p0) {
Val *l_prog = rt_box_new(p0);
Val *l_code = NULL;
Val *l_pi = NULL;
Val *l_pn = NULL;
Val *l_pe = NULL;
Val *l_st2 = NULL;
Val *l_kd = NULL;
Val *l_dname = NULL;
Val *l_oa = NULL;
Val *l_ob = NULL;
Val *l_ea = NULL;
Val *l_eb = NULL;
l_code = rt_box_new(v_str_lit(""));
l_pi = rt_box_new(v_int(0));
l_pn = rt_box_new(rt_len((*l_prog)));
while (rt_truth(rt_cmp((*l_pi), (*l_pn), "<="))) {
l_pe = rt_box_new((*l_pi));
while (rt_truth(rt_cmp((*l_pe), (*l_pn), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_prog), (*l_pe), rt_add((*l_pe), v_int(1))), v_str_lit("\n"), "=="))) {
break;
}
(*l_pe) = rt_add((*l_pe), v_int(1));
}
l_st2 = rt_box_new(rt_strcut((*l_prog), (*l_pi), (*l_pe)));
if (rt_truth(rt_cmp(rt_len((*l_st2)), v_int(0), ">"))) {
l_kd = rt_box_new(({ rt_trace_push("fl_at", 3192); Val _tr = c_fl_at((*l_st2), v_int(0)); rt_trace_pop(); _tr; }));
l_dname = rt_box_new(({ rt_trace_push("fl_name2", 3193); Val _tr = c_fl_name2(({ rt_trace_push("fl_at", 3192); Val _tr = c_fl_at((*l_st2), v_int(1)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; }));
l_oa = rt_box_new(({ rt_trace_push("fl_at", 3194); Val _tr = c_fl_at((*l_st2), v_int(2)); rt_trace_pop(); _tr; }));
l_ob = rt_box_new(({ rt_trace_push("fl_at", 3195); Val _tr = c_fl_at((*l_st2), v_int(3)); rt_trace_pop(); _tr; }));
l_ea = rt_box_new(({ rt_trace_push("fl_side", 3196); Val _tr = c_fl_side((*l_oa)); rt_trace_pop(); _tr; }));
l_eb = rt_box_new(({ rt_trace_push("fl_side", 3197); Val _tr = c_fl_side((*l_ob)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_kd), v_str_lit("set"), "=="))) {
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), v_str_lit("_f_")), (*l_dname)), v_str_lit(" = ")), (*l_ea)), v_str_lit(";\n"));
}
if (rt_truth(rt_cmp((*l_kd), v_str_lit("mul"), "=="))) {
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), v_str_lit("_f_")), (*l_dname)), v_str_lit(" = rt_ck_mul(")), (*l_ea)), v_str_lit(", ")), (*l_eb)), v_str_lit(");\n"));
}
if (rt_truth(rt_cmp((*l_kd), v_str_lit("add"), "=="))) {
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), v_str_lit("{ long long _a = ")), (*l_ea)), v_str_lit(", _b = ")), (*l_eb)), v_str_lit("; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort(\"整数溢出：超出 64 位有符号整数范围（加法）\"); _f_")), (*l_dname)), v_str_lit(" = _r; }\n"));
}
if (rt_truth(rt_cmp((*l_kd), v_str_lit("sub"), "=="))) {
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), v_str_lit("{ long long _a = ")), (*l_ea)), v_str_lit(", _b = ")), (*l_eb)), v_str_lit("; unsigned long long _w = (unsigned long long)_a - (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _b) & (_a ^ _r)) < 0) rt_abort(\"整数溢出：超出 64 位有符号整数范围（减法）\"); _f_")), (*l_dname)), v_str_lit(" = _r; }\n"));
}
}
(*l_pi) = rt_add((*l_pe), v_int(1));
}
return (*l_code);
return v_null();
}
static Val wrap_c_fl_emit(void *env, Val *args) { (void)env; (void)args; return c_fl_emit(args[0]); }
static Fn fob_c_fl_emit = {wrap_c_fl_emit, 0, 0, 1, "fl_emit"};
static Val c_fl_range_head(Val p0) {
Val *l_tag = rt_box_new(p0);
Val *l_ti = NULL;
l_ti = rt_box_new(rt_add(v_str_lit("_t"), rt_tostr((*l_tag))));
return rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("for (long long "), (*l_ti)), v_str_lit("_i = ")), (*l_ti)), v_str_lit("_a.i; (")), (*l_ti)), v_str_lit("_s.i >= 0 ? ")), (*l_ti)), v_str_lit("_i < ")), (*l_ti)), v_str_lit("_n.i : ")), (*l_ti)), v_str_lit("_i > ")), (*l_ti)), v_str_lit("_n.i); ")), (*l_ti)), v_str_lit("_i += ")), (*l_ti)), v_str_lit("_s.i) {\n"));
return v_null();
}
static Val wrap_c_fl_range_head(void *env, Val *args) { (void)env; (void)args; return c_fl_range_head(args[0]); }
static Fn fob_c_fl_range_head = {wrap_c_fl_range_head, 0, 0, 1, "fl_range_head"};
static Val c_fl_hasC(Val p0) {
Val *l_body = rt_box_new(p0);
if (rt_truth(({ Val _bo101 = rt_strfind((*l_body), v_str_lit("c_"), v_int(0)); Val _bo102 = v_int(0); rt_cmp(_bo101, _bo102, ">="); }))) {
return v_int(1);
}
return v_int(0);
return v_null();
}
static Val wrap_c_fl_hasC(void *env, Val *args) { (void)env; (void)args; return c_fl_hasC(args[0]); }
static Fn fob_c_fl_hasC = {wrap_c_fl_hasC, 0, 0, 1, "fl_hasC"};
static Val c_fl_keepL(Val p0) {
Val *l_vars = rt_box_new(p0);
Val *l_res = NULL;
Val *l_k = NULL;
Val *l_e = NULL;
l_res = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
while (rt_truth(v_int(1))) {
l_e = rt_box_new(({ rt_trace_push("list_at", 3226); Val _tr = c_list_at((*l_vars), (*l_k)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_e)), v_int(0), "=="))) {
break;
}
if (rt_truth(rt_cmp(rt_strcut((*l_e), v_int(0), v_int(2)), v_str_lit("L:"), "=="))) {
(*l_res) = ({ rt_trace_push("fl_addvar", 3230); Val _tr = c_fl_addvar((*l_res), (*l_e)); rt_trace_pop(); _tr; });
}
(*l_k) = rt_add((*l_k), v_int(1));
}
return (*l_res);
return v_null();
}
static Val wrap_c_fl_keepL(void *env, Val *args) { (void)env; (void)args; return c_fl_keepL(args[0]); }
static Fn fob_c_fl_keepL = {wrap_c_fl_keepL, 0, 0, 1, "fl_keepL"};
static Val c_fl_addG(Val p0, Val p1) {
Val *l_dst = rt_box_new(p0);
Val *l_src = rt_box_new(p1);
Val *l_res = NULL;
Val *l_k = NULL;
Val *l_e = NULL;
l_res = rt_box_new((*l_dst));
l_k = rt_box_new(v_int(0));
while (rt_truth(v_int(1))) {
l_e = rt_box_new(({ rt_trace_push("list_at", 3239); Val _tr = c_list_at((*l_src), (*l_k)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_e)), v_int(0), "=="))) {
break;
}
if (rt_truth(rt_cmp(rt_strcut((*l_e), v_int(0), v_int(2)), v_str_lit("L:"), "!="))) {
(*l_res) = ({ rt_trace_push("fl_addvar", 3243); Val _tr = c_fl_addvar((*l_res), (*l_e)); rt_trace_pop(); _tr; });
}
(*l_k) = rt_add((*l_k), v_int(1));
}
return (*l_res);
return v_null();
}
static Val wrap_c_fl_addG(void *env, Val *args) { (void)env; (void)args; return c_fl_addG(args[0], args[1]); }
static Fn fob_c_fl_addG = {wrap_c_fl_addG, 0, 0, 2, "fl_addG"};
static Val c_fl_build_for(Val p0, Val p1, Val p2, Val p3) {
Val *l_tag = rt_box_new(p0);
Val *l_iv = rt_box_new(p1);
Val *l_ivkind = rt_box_new(p2);
Val *l_body = rt_box_new(p3);
Val *l_prog = NULL;
Val *l_ivacc = NULL;
Val *l_ivnul = NULL;
Val *l_vars = NULL;
Val *l_ti = NULL;
Val *l_head = NULL;
Val *l_code = NULL;
l_prog = rt_box_new(({ rt_trace_push("fl_prog", 3251); Val _tr = c_fl_prog((*l_body)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_prog)), v_int(0), "=="))) {
return v_str_lit("");
}
l_ivacc = rt_box_new(({ rt_trace_push("fl_acc", 3254); Val _tr = c_fl_acc(rt_add((*l_ivkind), (*l_iv))); rt_trace_pop(); _tr; }));
l_ivnul = rt_box_new(rt_add(v_str_lit("g_"), (*l_iv)));
if (rt_truth(rt_cmp((*l_ivkind), v_str_lit("L:"), "=="))) {
(*l_ivnul) = rt_add(rt_add(rt_add(rt_add(v_str_lit("l_"), (*l_iv)), v_str_lit(" != NULL && (*l_")), (*l_iv)), v_str_lit(").t == V_INT"));
}
l_vars = rt_box_new(({ rt_trace_push("fl_dropvar", 3258); Val _tr = c_fl_dropvar(({ rt_trace_push("fl_prog_vars", 3257); Val _tr = c_fl_prog_vars((*l_prog), v_str_lit("")); rt_trace_pop(); _tr; }), rt_add((*l_ivkind), (*l_iv))); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(({ rt_trace_push("fl_hasC", 3258); Val _tr = c_fl_hasC((*l_body)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
(*l_vars) = ({ rt_trace_push("fl_keepL", 3261); Val _tr = c_fl_keepL((*l_vars)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp((*l_ivkind), v_str_lit("L:"), "!="))) {
return v_str_lit("");
}
}
l_ti = rt_box_new(rt_add(v_str_lit("_t"), rt_tostr((*l_tag))));
l_head = rt_box_new(({ rt_trace_push("fl_range_head", 3267); Val _tr = c_fl_range_head((*l_tag)); rt_trace_pop(); _tr; }));
l_code = rt_box_new(rt_add(v_str_lit("/* 5.18 整数快循环（for range） */\nif ("), ({ rt_trace_push("fl_guard", 3268); Val _tr = c_fl_guard((*l_vars)); rt_trace_pop(); _tr; })));
if (rt_truth(rt_cmp(rt_len((*l_vars)), v_int(0), ">"))) {
(*l_code) = rt_add((*l_code), v_str_lit(" && "));
}
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), (*l_ti)), v_str_lit("_a.t == V_INT && ")), (*l_ti)), v_str_lit("_n.t == V_INT && ")), (*l_ti)), v_str_lit("_s.t == V_INT) {\n"));
(*l_code) = rt_add((*l_code), ({ rt_trace_push("fl_hoist", 3272); Val _tr = c_fl_hoist((*l_vars)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_ivkind), v_str_lit("L:"), "=="))) {
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), v_str_lit("long long _f_")), (*l_iv)), v_str_lit(" = (")), (*l_ivnul)), v_str_lit(") ? (*l_")), (*l_iv)), v_str_lit(").i : 0;\nint _f_")), (*l_iv)), v_str_lit("_hit = 0;\n"));
}
else {
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), v_str_lit("long long _f_")), (*l_iv)), v_str_lit(" = (")), (*l_ivnul)), v_str_lit(".t == V_INT) ? ")), (*l_ivnul)), v_str_lit(".i : 0;\nint _f_")), (*l_iv)), v_str_lit("_hit = 0;\n"));
}
(*l_code) = rt_add((*l_code), (*l_head));
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), v_str_lit("_f_")), (*l_iv)), v_str_lit(" = ")), (*l_ti)), v_str_lit("_i; _f_")), (*l_iv)), v_str_lit("_hit = 1;\n"));
(*l_code) = rt_add((*l_code), ({ rt_trace_push("fl_emit", 3279); Val _tr = c_fl_emit((*l_prog)); rt_trace_pop(); _tr; }));
(*l_code) = rt_add((*l_code), v_str_lit("}\n"));
(*l_code) = rt_add((*l_code), ({ rt_trace_push("fl_writeback", 3281); Val _tr = c_fl_writeback((*l_vars)); rt_trace_pop(); _tr; }));
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), v_str_lit("if (_f_")), (*l_iv)), v_str_lit("_hit) ")), (*l_ivacc)), v_str_lit(" = v_int(_f_")), (*l_iv)), v_str_lit(");\n"));
(*l_code) = rt_add((*l_code), v_str_lit("} else {\n"));
(*l_code) = rt_add((*l_code), (*l_head));
(*l_code) = rt_add(rt_add(rt_add(rt_add((*l_code), (*l_ivacc)), v_str_lit(" = v_int(")), (*l_ti)), v_str_lit("_i);\n"));
(*l_code) = rt_add((*l_code), (*l_body));
(*l_code) = rt_add((*l_code), v_str_lit("}\n}\n"));
return (*l_code);
return v_null();
}
static Val wrap_c_fl_build_for(void *env, Val *args) { (void)env; (void)args; return c_fl_build_for(args[0], args[1], args[2], args[3]); }
static Fn fob_c_fl_build_for = {wrap_c_fl_build_for, 0, 0, 4, "fl_build_for"};
static Val c_fl_build_rep(Val p0, Val p1) {
Val *l_tag = rt_box_new(p0);
Val *l_body = rt_box_new(p1);
Val *l_prog = NULL;
Val *l_vars = NULL;
Val *l_ti = NULL;
Val *l_head = NULL;
Val *l_code = NULL;
l_prog = rt_box_new(({ rt_trace_push("fl_prog", 3292); Val _tr = c_fl_prog((*l_body)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_prog)), v_int(0), "=="))) {
return v_str_lit("");
}
l_vars = rt_box_new(({ rt_trace_push("fl_prog_vars", 3295); Val _tr = c_fl_prog_vars((*l_prog), v_str_lit("")); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(({ rt_trace_push("fl_hasC", 3295); Val _tr = c_fl_hasC((*l_body)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
(*l_vars) = ({ rt_trace_push("fl_keepL", 3297); Val _tr = c_fl_keepL((*l_vars)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(rt_len((*l_vars)), v_int(0), "=="))) {
return v_str_lit("");
}
l_ti = rt_box_new(rt_add(v_str_lit("_t"), rt_tostr((*l_tag))));
l_head = rt_box_new(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("for (long long "), (*l_ti)), v_str_lit("_i = 0; ")), (*l_ti)), v_str_lit("_i < ")), (*l_ti)), v_str_lit("_n.i; ")), (*l_ti)), v_str_lit("_i++) {\n")));
l_code = rt_box_new(rt_add(rt_add(rt_add(rt_add(v_str_lit("/* 5.18 整数快循环（repeat） */\nif ("), ({ rt_trace_push("fl_guard", 3301); Val _tr = c_fl_guard((*l_vars)); rt_trace_pop(); _tr; })), v_str_lit(" && ")), (*l_ti)), v_str_lit("_n.t == V_INT) {\n")));
(*l_code) = rt_add((*l_code), ({ rt_trace_push("fl_hoist", 3303); Val _tr = c_fl_hoist((*l_vars)); rt_trace_pop(); _tr; }));
(*l_code) = rt_add((*l_code), (*l_head));
(*l_code) = rt_add((*l_code), ({ rt_trace_push("fl_emit", 3305); Val _tr = c_fl_emit((*l_prog)); rt_trace_pop(); _tr; }));
(*l_code) = rt_add((*l_code), v_str_lit("}\n"));
(*l_code) = rt_add((*l_code), ({ rt_trace_push("fl_writeback", 3307); Val _tr = c_fl_writeback((*l_vars)); rt_trace_pop(); _tr; }));
(*l_code) = rt_add((*l_code), v_str_lit("} else {\n"));
(*l_code) = rt_add((*l_code), (*l_head));
(*l_code) = rt_add((*l_code), (*l_body));
(*l_code) = rt_add((*l_code), v_str_lit("}\n}\n"));
return (*l_code);
return v_null();
}
static Val wrap_c_fl_build_rep(void *env, Val *args) { (void)env; (void)args; return c_fl_build_rep(args[0], args[1]); }
static Fn fob_c_fl_build_rep = {wrap_c_fl_build_rep, 0, 0, 2, "fl_build_rep"};
static Val c_fl_rep(Val p0, Val p1, Val p2) {
Val *l_s = rt_box_new(p0);
Val *l_a = rt_box_new(p1);
Val *l_b = rt_box_new(p2);
Val *l_la = NULL;
Val *l_out = NULL;
Val *l_i = NULL;
Val *l_n = NULL;
Val *l_f = NULL;
l_la = rt_box_new(rt_len((*l_a)));
if (rt_truth(rt_cmp((*l_la), v_int(0), "=="))) {
return (*l_s);
}
l_out = rt_box_new(v_str_lit(""));
l_i = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_s)));
while (rt_truth(v_int(1))) {
l_f = rt_box_new(rt_strfind(rt_strcut((*l_s), (*l_i), (*l_n)), (*l_a), v_int(0)));
if (rt_truth(rt_cmp((*l_f), v_int(0), "<"))) {
return rt_add((*l_out), rt_strcut((*l_s), (*l_i), (*l_n)));
}
(*l_out) = rt_add(rt_add((*l_out), rt_strcut((*l_s), (*l_i), rt_add((*l_i), (*l_f)))), (*l_b));
(*l_i) = rt_add(rt_add((*l_i), (*l_f)), (*l_la));
}
return v_null();
}
static Val wrap_c_fl_rep(void *env, Val *args) { (void)env; (void)args; return c_fl_rep(args[0], args[1], args[2]); }
static Fn fob_c_fl_rep = {wrap_c_fl_rep, 0, 0, 3, "fl_rep"};
static Val c_rw_ws(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
Val *l_c = NULL;
l_n = rt_box_new(rt_len((*l_s)));
while (rt_truth(rt_cmp(g_grwp, (*l_n), "<"))) {
l_c = rt_box_new(rt_strcut((*l_s), g_grwp, rt_add(g_grwp, v_int(1))));
if (rt_truth(({ Val _an287 = (({ Val _an286 = (({ Val _an285 = (rt_cmp((*l_c), v_str_lit(" "), "!=")); rt_truth(_an285) ? (rt_cmp((*l_c), v_str_lit("\n"), "!=")) : _an285; })); rt_truth(_an286) ? (rt_cmp((*l_c), v_str_lit("\t"), "!=")) : _an286; })); rt_truth(_an287) ? (rt_cmp((*l_c), v_str_lit("\r"), "!=")) : _an287; }))) {
break;
}
g_grwp = rt_add(g_grwp, v_int(1));
}
return v_int(0);
return v_null();
}
static Val wrap_c_rw_ws(void *env, Val *args) { (void)env; (void)args; return c_rw_ws(args[0]); }
static Fn fob_c_rw_ws = {wrap_c_rw_ws, 0, 0, 1, "rw_ws"};
static Val c_rw_head(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_t = rt_box_new(p1);
Val *l_n = NULL;
Val *l_m = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_m = rt_box_new(rt_len((*l_t)));
if (rt_truth(rt_cmp(rt_add(g_grwp, (*l_m)), (*l_n), ">"))) {
return v_int(0);
}
if (rt_truth(rt_cmp(rt_strcut((*l_s), g_grwp, rt_add(g_grwp, (*l_m))), (*l_t), "=="))) {
return v_int(1);
}
return v_int(0);
return v_null();
}
static Val wrap_c_rw_head(void *env, Val *args) { (void)env; (void)args; return c_rw_head(args[0], args[1]); }
static Fn fob_c_rw_head = {wrap_c_rw_head, 0, 0, 2, "rw_head"};
static Val c_rw_eat(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_t = rt_box_new(p1);
if (rt_truth(rt_cmp(g_grwok, v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3351); Val _tr = c_rw_head((*l_s), (*l_t)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_grwok = v_int(0);
return v_int(0);
}
g_grwp = rt_add(g_grwp, rt_len((*l_t)));
return v_int(1);
return v_null();
}
static Val wrap_c_rw_eat(void *env, Val *args) { (void)env; (void)args; return c_rw_eat(args[0], args[1]); }
static Fn fob_c_rw_eat = {wrap_c_rw_eat, 0, 0, 2, "rw_eat"};
static Val c_rw_name(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
Val *l_st = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_st = rt_box_new(g_grwp);
while (rt_truth(rt_cmp(g_grwp, (*l_n), "<"))) {
if (rt_truth(rt_cmp(({ rt_trace_push("fl_isid", 3362); Val _tr = c_fl_isid(rt_strcut((*l_s), g_grwp, rt_add(g_grwp, v_int(1)))); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
break;
}
g_grwp = rt_add(g_grwp, v_int(1));
}
return rt_strcut((*l_s), (*l_st), g_grwp);
return v_null();
}
static Val wrap_c_rw_name(void *env, Val *args) { (void)env; (void)args; return c_rw_name(args[0]); }
static Fn fob_c_rw_name = {wrap_c_rw_name, 0, 0, 1, "rw_name"};
static Val c_rw_put(Val p0) {
Val *l_e = rt_box_new(p0);
if (rt_truth(rt_cmp(rt_len((*l_e)), v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_ban", 3370); Val _tr = c_rw_ban((*l_e)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return v_int(0);
}
g_grwvs = ({ rt_trace_push("fl_addvar", 3373); Val _tr = c_fl_addvar(g_grwvs, (*l_e)); rt_trace_pop(); _tr; });
return v_int(1);
return v_null();
}
static Val wrap_c_rw_put(void *env, Val *args) { (void)env; (void)args; return c_rw_put(args[0]); }
static Fn fob_c_rw_put = {wrap_c_rw_put, 0, 0, 1, "rw_put"};
static Val c_rw_var(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_nm = NULL;
Val *l_nm2 = NULL;
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3377); Val _tr = c_rw_head((*l_s), v_str_lit("g_")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(2));
l_nm = rt_box_new(({ rt_trace_push("rw_name", 3380); Val _tr = c_rw_name((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_nm)), v_int(0), "=="))) {
g_grwok = v_int(0);
return v_str_lit("");
}
return rt_add(v_str_lit("V:"), (*l_nm));
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3384); Val _tr = c_rw_head((*l_s), v_str_lit("(*l_")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(4));
l_nm2 = rt_box_new(({ rt_trace_push("rw_name", 3387); Val _tr = c_rw_name((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_nm2)), v_int(0), "=="))) {
g_grwok = v_int(0);
return v_str_lit("");
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3390); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
return rt_add(v_str_lit("L:"), (*l_nm2));
}
g_grwok = v_int(0);
return v_str_lit("");
return v_null();
}
static Val wrap_c_rw_var(void *env, Val *args) { (void)env; (void)args; return c_rw_var(args[0]); }
static Fn fob_c_rw_var = {wrap_c_rw_var, 0, 0, 1, "rw_var"};
static Val c_rw_expr(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_save = NULL;
Val *l_e = NULL;
Val *l_sgn = NULL;
Val *l_dg = NULL;
Val *l_m1 = NULL;
Val *l_m2 = NULL;
Val *l_a1 = NULL;
Val *l_a2 = NULL;
Val *l_s1 = NULL;
Val *l_s2 = NULL;
Val *l_u1 = NULL;
Val *l_u2 = NULL;
({ rt_trace_push("rw_ws", 3400); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_grwok, v_int(0), "=="))) {
return v_str_lit("");
}
l_save = rt_box_new(g_grwp);
l_e = rt_box_new(({ rt_trace_push("rw_var", 3404); Val _tr = c_rw_var((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(g_grwok, v_int(1), "=="))) {
if (rt_truth(rt_cmp(rt_len((*l_e)), v_int(0), ">"))) {
if (rt_truth(rt_cmp(({ rt_trace_push("rw_ban", 3406); Val _tr = c_rw_ban((*l_e)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwok = v_int(0);
return v_str_lit("");
}
({ rt_trace_push("rw_put", 3411); Val _tr = c_rw_put((*l_e)); rt_trace_pop(); _tr; });
return ({ rt_trace_push("fl_side", 3412); Val _tr = c_fl_side((*l_e)); rt_trace_pop(); _tr; });
}
}
g_grwok = v_int(1);
g_grwp = (*l_save);
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3414); Val _tr = c_rw_head((*l_s), v_str_lit("v_int(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(6));
({ rt_trace_push("rw_ws", 3417); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
l_sgn = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3418); Val _tr = c_rw_head((*l_s), v_str_lit("-")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(1));
(*l_sgn) = v_str_lit("-");
}
l_dg = rt_box_new(({ rt_trace_push("rw_name", 3422); Val _tr = c_rw_name((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_dg)), v_int(0), "=="))) {
g_grwok = v_int(0);
return v_str_lit("");
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3425); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
if (rt_truth(({ Val _an288 = (rt_cmp(rt_len(g_grwtiv), v_int(0), ">")); rt_truth(_an288) ? (rt_cmp((*l_dg), g_grwtiv, "==")) : _an288; }))) {
g_grwok = v_int(0);
return v_str_lit("");
}
return rt_add(rt_add((*l_sgn), (*l_dg)), v_str_lit("LL"));
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3431); Val _tr = c_rw_head((*l_s), v_str_lit("rt_mod(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(7));
l_m1 = rt_box_new(({ rt_trace_push("rw_expr", 3434); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
({ rt_trace_push("rw_ws", 3435); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3435); Val _tr = c_rw_eat((*l_s), v_str_lit(",")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
l_m2 = rt_box_new(({ rt_trace_push("rw_expr", 3438); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
({ rt_trace_push("rw_ws", 3439); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3439); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
return rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_ck_mod("), (*l_m1)), v_str_lit(", ")), (*l_m2)), v_str_lit(")"));
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3442); Val _tr = c_rw_head((*l_s), v_str_lit("rt_add(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(7));
l_a1 = rt_box_new(({ rt_trace_push("rw_expr", 3445); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
({ rt_trace_push("rw_ws", 3446); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3446); Val _tr = c_rw_eat((*l_s), v_str_lit(",")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
l_a2 = rt_box_new(({ rt_trace_push("rw_expr", 3449); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
({ rt_trace_push("rw_ws", 3450); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3450); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
return rt_add(rt_add(rt_add(rt_add(v_str_lit("({ long long _ra = ("), (*l_a1)), v_str_lit("), _rb = (")), (*l_a2)), v_str_lit("); unsigned long long _rw = (unsigned long long)_ra + (unsigned long long)_rb; long long _rr = (long long)_rw; if (((_ra ^ _rr) & (_rb ^ _rr)) < 0) rt_abort(\"整数溢出：超出 64 位有符号整数范围（加法）\"); _rr; })"));
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3453); Val _tr = c_rw_head((*l_s), v_str_lit("rt_sub(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(7));
l_s1 = rt_box_new(({ rt_trace_push("rw_expr", 3456); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
({ rt_trace_push("rw_ws", 3457); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3457); Val _tr = c_rw_eat((*l_s), v_str_lit(",")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
l_s2 = rt_box_new(({ rt_trace_push("rw_expr", 3460); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
({ rt_trace_push("rw_ws", 3461); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3461); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
return rt_add(rt_add(rt_add(rt_add(v_str_lit("({ long long _ra = ("), (*l_s1)), v_str_lit("), _rb = (")), (*l_s2)), v_str_lit("); unsigned long long _rw = (unsigned long long)_ra - (unsigned long long)_rb; long long _rr = (long long)_rw; if (((_ra ^ _rb) & (_ra ^ _rr)) < 0) rt_abort(\"整数溢出：超出 64 位有符号整数范围（减法）\"); _rr; })"));
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3464); Val _tr = c_rw_head((*l_s), v_str_lit("rt_mul(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(7));
l_u1 = rt_box_new(({ rt_trace_push("rw_expr", 3467); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
({ rt_trace_push("rw_ws", 3468); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3468); Val _tr = c_rw_eat((*l_s), v_str_lit(",")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
l_u2 = rt_box_new(({ rt_trace_push("rw_expr", 3471); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
({ rt_trace_push("rw_ws", 3472); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3472); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
return rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_ck_mul("), (*l_u1)), v_str_lit(", ")), (*l_u2)), v_str_lit(")"));
}
g_grwok = v_int(0);
return v_str_lit("");
return v_null();
}
static Val wrap_c_rw_expr(void *env, Val *args) { (void)env; (void)args; return c_rw_expr(args[0]); }
static Fn fob_c_rw_expr = {wrap_c_rw_expr, 0, 0, 1, "rw_expr"};
static Val c_rw_cond(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_a1 = NULL;
Val *l_b1 = NULL;
Val *l_op = NULL;
Val *l_c = NULL;
Val *l_nm = NULL;
Val *l_c1 = NULL;
Val *l_save2 = NULL;
Val *l_c2o = NULL;
Val *l_c2 = NULL;
Val *l_cn = NULL;
Val *l_e1 = NULL;
({ rt_trace_push("rw_ws", 3481); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_grwok, v_int(0), "=="))) {
return v_str_lit("");
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3483); Val _tr = c_rw_head((*l_s), v_str_lit("rt_cmp(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(7));
l_a1 = rt_box_new(({ rt_trace_push("rw_expr", 3486); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
({ rt_trace_push("rw_ws", 3487); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3487); Val _tr = c_rw_eat((*l_s), v_str_lit(",")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
l_b1 = rt_box_new(({ rt_trace_push("rw_expr", 3490); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
({ rt_trace_push("rw_ws", 3491); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3491); Val _tr = c_rw_eat((*l_s), v_str_lit(",")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
({ rt_trace_push("rw_ws", 3494); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3494); Val _tr = c_rw_eat((*l_s), v_str_lit("\"")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
l_op = rt_box_new(v_str_lit(""));
while (rt_truth(({ Val _an289 = (rt_cmp(g_grwok, v_int(1), "==")); rt_truth(_an289) ? (rt_cmp(g_grwp, rt_len((*l_s)), "<")) : _an289; }))) {
l_c = rt_box_new(rt_strcut((*l_s), g_grwp, rt_add(g_grwp, v_int(1))));
if (rt_truth(rt_cmp((*l_c), v_str_lit("\""), "=="))) {
break;
}
(*l_op) = rt_add((*l_op), (*l_c));
g_grwp = rt_add(g_grwp, v_int(1));
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3503); Val _tr = c_rw_eat((*l_s), v_str_lit("\"")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3505); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
if (rt_truth(({ Val _an294 = (({ Val _an293 = (({ Val _an292 = (({ Val _an291 = (({ Val _an290 = (rt_cmp((*l_op), v_str_lit("<"), "!=")); rt_truth(_an290) ? (rt_cmp((*l_op), v_str_lit("<="), "!=")) : _an290; })); rt_truth(_an291) ? (rt_cmp((*l_op), v_str_lit(">"), "!=")) : _an291; })); rt_truth(_an292) ? (rt_cmp((*l_op), v_str_lit(">="), "!=")) : _an292; })); rt_truth(_an293) ? (rt_cmp((*l_op), v_str_lit("=="), "!=")) : _an293; })); rt_truth(_an294) ? (rt_cmp((*l_op), v_str_lit("!="), "!=")) : _an294; }))) {
g_grwok = v_int(0);
return v_str_lit("");
}
return rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("("), (*l_a1)), v_str_lit(" ")), (*l_op)), v_str_lit(" ")), (*l_b1)), v_str_lit(")"));
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3511); Val _tr = c_rw_head((*l_s), v_str_lit("({ Val ")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(7));
l_nm = rt_box_new(({ rt_trace_push("rw_name", 3515); Val _tr = c_rw_name((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_nm)), v_int(0), "=="))) {
g_grwok = v_int(0);
return v_str_lit("");
}
({ rt_trace_push("rw_ws", 3519); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3519); Val _tr = c_rw_eat((*l_s), v_str_lit("= (")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
l_c1 = rt_box_new(({ rt_trace_push("rw_cond", 3522); Val _tr = c_rw_cond((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_c1)), v_int(0), "=="))) {
return v_str_lit("");
}
({ rt_trace_push("rw_ws", 3525); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3525); Val _tr = c_rw_eat((*l_s), v_str_lit("); rt_truth(")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
({ rt_trace_push("rw_ws", 3528); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3528); Val _tr = c_rw_eat((*l_s), (*l_nm)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
({ rt_trace_push("rw_ws", 3531); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3531); Val _tr = c_rw_eat((*l_s), v_str_lit(") ? ")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
l_save2 = rt_box_new(g_grwp);
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3534); Val _tr = c_rw_eat((*l_s), (*l_nm)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
({ rt_trace_push("rw_ws", 3536); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3536); Val _tr = c_rw_eat((*l_s), v_str_lit(": (")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
l_c2o = rt_box_new(({ rt_trace_push("rw_cond", 3538); Val _tr = c_rw_cond((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_c2o)), v_int(0), "=="))) {
return v_str_lit("");
}
({ rt_trace_push("rw_ws", 3541); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3541); Val _tr = c_rw_eat((*l_s), v_str_lit("); })")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
return rt_add(rt_add(rt_add(rt_add(v_str_lit("("), (*l_c1)), v_str_lit(" || ")), (*l_c2o)), v_str_lit(")"));
}
}
g_grwp = (*l_save2);
g_grwok = v_int(1);
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3546); Val _tr = c_rw_eat((*l_s), v_str_lit("(")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
l_c2 = rt_box_new(({ rt_trace_push("rw_cond", 3549); Val _tr = c_rw_cond((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_c2)), v_int(0), "=="))) {
return v_str_lit("");
}
({ rt_trace_push("rw_ws", 3552); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3552); Val _tr = c_rw_eat((*l_s), v_str_lit(") : ")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
({ rt_trace_push("rw_ws", 3555); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3555); Val _tr = c_rw_eat((*l_s), rt_add((*l_nm), v_str_lit("; })"))); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
return rt_add(rt_add(rt_add(rt_add(v_str_lit("("), (*l_c1)), v_str_lit(" && ")), (*l_c2)), v_str_lit(")"));
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3558); Val _tr = c_rw_head((*l_s), v_str_lit("rt_not(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(7));
l_cn = rt_box_new(({ rt_trace_push("rw_cond", 3562); Val _tr = c_rw_cond((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or295 = (rt_cmp(rt_len((*l_cn)), v_int(0), "==")); rt_truth(_or295) ? _or295 : (rt_cmp(g_grwok, v_int(0), "==")); }))) {
g_grwok = v_int(0);
return v_str_lit("");
}
({ rt_trace_push("rw_ws", 3566); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3566); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
return rt_add(rt_add(v_str_lit("(!("), (*l_cn)), v_str_lit("))"));
}
l_e1 = rt_box_new(({ rt_trace_push("rw_expr", 3570); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or296 = (rt_cmp(g_grwok, v_int(0), "==")); rt_truth(_or296) ? _or296 : (rt_cmp(rt_len((*l_e1)), v_int(0), "==")); }))) {
g_grwok = v_int(0);
return v_str_lit("");
}
return rt_add(rt_add(v_str_lit("("), (*l_e1)), v_str_lit(" != 0)"));
return v_null();
}
static Val wrap_c_rw_cond(void *env, Val *args) { (void)env; (void)args; return c_rw_cond(args[0]); }
static Fn fob_c_rw_cond = {wrap_c_rw_cond, 0, 0, 1, "rw_cond"};
static Val c_rw_loop(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_st0 = NULL;
Val *l_so0 = NULL;
Val *l_sv0 = NULL;
Val *l_cd = NULL;
Val *l_h0 = NULL;
Val *l_raw0 = NULL;
Val *l_rt0 = NULL;
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3577); Val _tr = c_rw_eat((*l_s), v_str_lit("while (rt_truth(")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
l_st0 = rt_box_new(g_grwp);
l_so0 = rt_box_new(g_grwout);
l_sv0 = rt_box_new(g_grwvs);
l_cd = rt_box_new(({ rt_trace_push("rw_cond", 3583); Val _tr = c_rw_cond((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or297 = (rt_cmp(rt_len((*l_cd)), v_int(0), "==")); rt_truth(_or297) ? _or297 : (rt_cmp(g_grwok, v_int(0), "==")); }))) {
g_grwp = (*l_st0);
g_grwout = (*l_so0);
g_grwvs = (*l_sv0);
g_grwok = v_int(1);
if (rt_truth(rt_cmp(({ rt_trace_push("rw_skipp", 3589); Val _tr = c_rw_skipp((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
l_h0 = rt_box_new(rt_sub(g_grwp, v_int(1)));
l_raw0 = rt_box_new(rt_strcut((*l_s), (*l_st0), (*l_h0)));
g_grwp = (*l_h0);
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3594); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3596); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3599); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3599); Val _tr = c_rw_eat((*l_s), v_str_lit("{")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
l_rt0 = rt_box_new(rt_add(rt_add(v_str_lit("rt_truth("), (*l_raw0)), v_str_lit(")")));
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("while (1) {\n")), ({ rt_trace_push("rw_sync", 3602); Val _tr = c_rw_sync((*l_rt0)); rt_trace_pop(); _tr; })), v_str_lit("if (!(")), (*l_rt0)), v_str_lit(")) break;\n"));
if (rt_truth(rt_cmp(({ rt_trace_push("rw_block", 3603); Val _tr = c_rw_block((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3606); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3606); Val _tr = c_rw_eat((*l_s), v_str_lit("}")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwout = rt_add(g_grwout, v_str_lit("}\n"));
return v_int(1);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3610); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3612); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3615); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3615); Val _tr = c_rw_eat((*l_s), v_str_lit("{")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwout = rt_add(rt_add(rt_add(g_grwout, v_str_lit("while (")), (*l_cd)), v_str_lit(") {\n"));
if (rt_truth(rt_cmp(({ rt_trace_push("rw_block", 3618); Val _tr = c_rw_block((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3621); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3621); Val _tr = c_rw_eat((*l_s), v_str_lit("}")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwout = rt_add(g_grwout, v_str_lit("}\n"));
return v_int(1);
return v_null();
}
static Val wrap_c_rw_loop(void *env, Val *args) { (void)env; (void)args; return c_rw_loop(args[0]); }
static Fn fob_c_rw_loop = {wrap_c_rw_loop, 0, 0, 1, "rw_loop"};
static Val c_rw_loop2(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_hst = NULL;
Val *l_hend = NULL;
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3629); Val _tr = c_rw_eat((*l_s), v_str_lit("for (")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
l_hst = rt_box_new(g_grwp);
if (rt_truth(rt_cmp(({ rt_trace_push("rw_skipp", 3632); Val _tr = c_rw_skipp((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
l_hend = rt_box_new(rt_sub(g_grwp, v_int(1)));
({ rt_trace_push("rw_ws", 3636); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3636); Val _tr = c_rw_eat((*l_s), v_str_lit("{")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwout = rt_add(rt_add(rt_add(g_grwout, v_str_lit("for (")), rt_strcut((*l_s), (*l_hst), (*l_hend))), v_str_lit(") {\n"));
if (rt_truth(rt_cmp(({ rt_trace_push("rw_block", 3639); Val _tr = c_rw_block((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3642); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3642); Val _tr = c_rw_eat((*l_s), v_str_lit("}")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwout = rt_add(g_grwout, v_str_lit("}\n"));
return v_int(1);
return v_null();
}
static Val wrap_c_rw_loop2(void *env, Val *args) { (void)env; (void)args; return c_rw_loop2(args[0]); }
static Fn fob_c_rw_loop2 = {wrap_c_rw_loop2, 0, 0, 1, "rw_loop2"};
static Val c_rw_skipbr(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
Val *l_d = NULL;
Val *l_c = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_d = rt_box_new(v_int(1));
while (rt_truth(rt_cmp(g_grwp, (*l_n), "<"))) {
l_c = rt_box_new(rt_strcut((*l_s), g_grwp, rt_add(g_grwp, v_int(1))));
if (rt_truth(rt_cmp((*l_c), v_str_lit("{"), "=="))) {
(*l_d) = rt_add((*l_d), v_int(1));
}
if (rt_truth(rt_cmp((*l_c), v_str_lit("}"), "=="))) {
(*l_d) = rt_sub((*l_d), v_int(1));
if (rt_truth(rt_cmp((*l_d), v_int(0), "=="))) {
g_grwp = rt_add(g_grwp, v_int(1));
return v_int(1);
}
}
g_grwp = rt_add(g_grwp, v_int(1));
}
g_grwok = v_int(0);
return v_int(0);
return v_null();
}
static Val wrap_c_rw_skipbr(void *env, Val *args) { (void)env; (void)args; return c_rw_skipbr(args[0]); }
static Fn fob_c_rw_skipbr = {wrap_c_rw_skipbr, 0, 0, 1, "rw_skipbr"};
static Val c_rw_skipp(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
Val *l_d = NULL;
Val *l_c = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_d = rt_box_new(v_int(1));
while (rt_truth(rt_cmp(g_grwp, (*l_n), "<"))) {
l_c = rt_box_new(rt_strcut((*l_s), g_grwp, rt_add(g_grwp, v_int(1))));
if (rt_truth(rt_cmp((*l_c), v_str_lit("("), "=="))) {
(*l_d) = rt_add((*l_d), v_int(1));
}
if (rt_truth(rt_cmp((*l_c), v_str_lit(")"), "=="))) {
(*l_d) = rt_sub((*l_d), v_int(1));
if (rt_truth(rt_cmp((*l_d), v_int(0), "=="))) {
g_grwp = rt_add(g_grwp, v_int(1));
return v_int(1);
}
}
g_grwp = rt_add(g_grwp, v_int(1));
}
g_grwok = v_int(0);
return v_int(0);
return v_null();
}
static Val wrap_c_rw_skipp(void *env, Val *args) { (void)env; (void)args; return c_rw_skipp(args[0]); }
static Fn fob_c_rw_skipp = {wrap_c_rw_skipp, 0, 0, 1, "rw_skipp"};
static Val c_rw_fastblk(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
l_n = rt_box_new(rt_len((*l_s)));
while (rt_truth(rt_cmp(g_grwp, (*l_n), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), g_grwp, rt_add(g_grwp, v_int(1))), v_str_lit("\n"), "=="))) {
g_grwp = rt_add(g_grwp, v_int(1));
break;
}
g_grwp = rt_add(g_grwp, v_int(1));
}
({ rt_trace_push("rw_ws", 3695); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3695); Val _tr = c_rw_eat((*l_s), v_str_lit("{")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3698); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3698); Val _tr = c_rw_eat((*l_s), v_str_lit("if (")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_skipp", 3700); Val _tr = c_rw_skipp((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3703); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3703); Val _tr = c_rw_eat((*l_s), v_str_lit("{")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_skipbr", 3705); Val _tr = c_rw_skipbr((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3708); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3708); Val _tr = c_rw_eat((*l_s), v_str_lit("else {")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3711); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3711); Val _tr = c_rw_head((*l_s), v_str_lit("while (rt_truth(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
if (rt_truth(rt_cmp(({ rt_trace_push("rw_loop", 3712); Val _tr = c_rw_loop((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
}
else {
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3715); Val _tr = c_rw_head((*l_s), v_str_lit("for (")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
if (rt_truth(rt_cmp(({ rt_trace_push("rw_loop2", 3716); Val _tr = c_rw_loop2((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
}
else {
g_grwok = v_int(0);
return v_int(0);
}
}
({ rt_trace_push("rw_ws", 3722); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3722); Val _tr = c_rw_eat((*l_s), v_str_lit("}")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3725); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3725); Val _tr = c_rw_eat((*l_s), v_str_lit("}")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
return v_int(1);
return v_null();
}
static Val wrap_c_rw_fastblk(void *env, Val *args) { (void)env; (void)args; return c_rw_fastblk(args[0]); }
static Fn fob_c_rw_fastblk = {wrap_c_rw_fastblk, 0, 0, 1, "rw_fastblk"};
static Val c_rw_verb(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
Val *l_st = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_st = rt_box_new(g_grwp);
while (rt_truth(rt_cmp(g_grwp, (*l_n), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), g_grwp, rt_add(g_grwp, v_int(1))), v_str_lit("\n"), "=="))) {
g_grwp = rt_add(g_grwp, v_int(1));
g_grwout = rt_add(g_grwout, rt_strcut((*l_s), (*l_st), g_grwp));
return v_int(1);
}
g_grwp = rt_add(g_grwp, v_int(1));
}
g_grwok = v_int(0);
return v_int(0);
return v_null();
}
static Val wrap_c_rw_verb(void *env, Val *args) { (void)env; (void)args; return c_rw_verb(args[0]); }
static Fn fob_c_rw_verb = {wrap_c_rw_verb, 0, 0, 1, "rw_verb"};
static Val c_rw_pv(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_nm = NULL;
Val *l_st = NULL;
Val *l_n = NULL;
Val *l_rv = NULL;
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3744); Val _tr = c_rw_head((*l_s), v_str_lit("Val ")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(4));
l_nm = rt_box_new(({ rt_trace_push("rw_name", 3747); Val _tr = c_rw_name((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_nm)), v_int(0), "=="))) {
g_grwok = v_int(0);
return v_int(0);
}
({ rt_trace_push("rw_ws", 3751); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3751); Val _tr = c_rw_eat((*l_s), v_str_lit("= ")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3754); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _or301 = (({ Val _or300 = (({ Val _or299 = (({ Val _or298 = (rt_cmp(({ rt_trace_push("rw_head", 3754); Val _tr = c_rw_head((*l_s), v_str_lit("v_int(")); rt_trace_pop(); _tr; }), v_int(1), "==")); rt_truth(_or298) ? _or298 : (rt_cmp(({ rt_trace_push("rw_head", 3754); Val _tr = c_rw_head((*l_s), v_str_lit("v_str_lit(")); rt_trace_pop(); _tr; }), v_int(1), "==")); })); rt_truth(_or299) ? _or299 : (rt_cmp(({ rt_trace_push("rw_head", 3754); Val _tr = c_rw_head((*l_s), v_str_lit("v_float(")); rt_trace_pop(); _tr; }), v_int(1), "==")); })); rt_truth(_or300) ? _or300 : (rt_cmp(({ rt_trace_push("rw_head", 3754); Val _tr = c_rw_head((*l_s), v_str_lit("v_null()")); rt_trace_pop(); _tr; }), v_int(1), "==")); })); rt_truth(_or301) ? _or301 : (rt_cmp(({ rt_trace_push("rw_head", 3754); Val _tr = c_rw_head((*l_s), v_str_lit("v_bool(")); rt_trace_pop(); _tr; }), v_int(1), "==")); }))) {
l_st = rt_box_new(g_grwp);
l_n = rt_box_new(rt_len((*l_s)));
while (rt_truth(rt_cmp(g_grwp, (*l_n), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_s), g_grwp, rt_add(g_grwp, v_int(1))), v_str_lit(";"), "=="))) {
g_grwp = rt_add(g_grwp, v_int(1));
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("Val ")), (*l_nm)), v_str_lit(" = ")), rt_strcut((*l_s), (*l_st), rt_sub(g_grwp, v_int(1)))), v_str_lit(";\n"));
return v_int(1);
}
g_grwp = rt_add(g_grwp, v_int(1));
}
g_grwok = v_int(0);
return v_int(0);
}
l_rv = rt_box_new(({ rt_trace_push("rw_var", 3767); Val _tr = c_rw_var((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or302 = (rt_cmp(g_grwok, v_int(0), "==")); rt_truth(_or302) ? _or302 : (rt_cmp(rt_len((*l_rv)), v_int(0), "==")); }))) {
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_ban", 3769); Val _tr = c_rw_ban((*l_rv)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3772); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3772); Val _tr = c_rw_eat((*l_s), v_str_lit(";")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_put", 3775); Val _tr = c_rw_put((*l_rv)); rt_trace_pop(); _tr; });
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("Val ")), (*l_nm)), v_str_lit(" = v_int(_f_")), ({ rt_trace_push("fl_name2", 3775); Val _tr = c_fl_name2((*l_rv)); rt_trace_pop(); _tr; })), v_str_lit(");\n"));
return v_int(1);
}
return v_int(0);
return v_null();
}
static Val wrap_c_rw_pv(void *env, Val *args) { (void)env; (void)args; return c_rw_pv(args[0]); }
static Fn fob_c_rw_pv = {wrap_c_rw_pv, 0, 0, 1, "rw_pv"};
static Val c_rw_if(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_st0 = NULL;
Val *l_so0 = NULL;
Val *l_sv0 = NULL;
Val *l_cd = NULL;
Val *l_h0 = NULL;
Val *l_rt0 = NULL;
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3781); Val _tr = c_rw_eat((*l_s), v_str_lit("if (rt_truth(")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
l_st0 = rt_box_new(g_grwp);
l_so0 = rt_box_new(g_grwout);
l_sv0 = rt_box_new(g_grwvs);
l_cd = rt_box_new(({ rt_trace_push("rw_cond", 3787); Val _tr = c_rw_cond((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or303 = (rt_cmp(g_grwok, v_int(0), "==")); rt_truth(_or303) ? _or303 : (rt_cmp(rt_len((*l_cd)), v_int(0), "==")); }))) {
if (rt_truth(rt_cmp(g_grwrawif, v_int(0), "=="))) {
g_grwp = (*l_st0);
g_grwok = v_int(1);
return v_int(0);
}
g_grwp = (*l_st0);
g_grwout = (*l_so0);
g_grwvs = (*l_sv0);
g_grwok = v_int(1);
if (rt_truth(rt_cmp(({ rt_trace_push("rw_skipp", 3797); Val _tr = c_rw_skipp((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
l_h0 = rt_box_new(rt_sub(g_grwp, v_int(1)));
l_rt0 = rt_box_new(rt_add(rt_add(v_str_lit("rt_truth("), rt_strcut((*l_s), (*l_st0), (*l_h0))), v_str_lit(")")));
g_grwout = rt_add(g_grwout, ({ rt_trace_push("rw_sync", 3802); Val _tr = c_rw_sync((*l_rt0)); rt_trace_pop(); _tr; }));
g_grwp = (*l_h0);
(*l_cd) = rt_add(rt_add(v_str_lit("("), (*l_rt0)), v_str_lit(")"));
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3804); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3806); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3810); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3810); Val _tr = c_rw_eat((*l_s), v_str_lit("{")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwout = rt_add(rt_add(rt_add(g_grwout, v_str_lit("if ")), (*l_cd)), v_str_lit(" {\n"));
if (rt_truth(rt_cmp(({ rt_trace_push("rw_block", 3813); Val _tr = c_rw_block((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3816); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3816); Val _tr = c_rw_eat((*l_s), v_str_lit("}")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwout = rt_add(g_grwout, v_str_lit("}\n"));
({ rt_trace_push("rw_ws", 3820); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3820); Val _tr = c_rw_head((*l_s), v_str_lit("else")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(4));
({ rt_trace_push("rw_ws", 3823); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3823); Val _tr = c_rw_head((*l_s), v_str_lit("if (rt_truth(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwout = rt_add(g_grwout, v_str_lit("else "));
if (rt_truth(rt_cmp(({ rt_trace_push("rw_if", 3825); Val _tr = c_rw_if((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
}
else {
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3828); Val _tr = c_rw_eat((*l_s), v_str_lit("{")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwout = rt_add(g_grwout, v_str_lit("else {\n"));
if (rt_truth(rt_cmp(({ rt_trace_push("rw_block", 3831); Val _tr = c_rw_block((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3834); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3834); Val _tr = c_rw_eat((*l_s), v_str_lit("}")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwout = rt_add(g_grwout, v_str_lit("}\n"));
}
}
return v_int(1);
return v_null();
}
static Val wrap_c_rw_if(void *env, Val *args) { (void)env; (void)args; return c_rw_if(args[0]); }
static Fn fob_c_rw_if = {wrap_c_rw_if, 0, 0, 1, "rw_if"};
static Val c_rw_ret(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_sgn = NULL;
Val *l_dg = NULL;
Val *l_rv = NULL;
Val *l_known = NULL;
g_grwp = rt_add(g_grwp, v_int(7));
({ rt_trace_push("rw_ws", 3845); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3845); Val _tr = c_rw_head((*l_s), v_str_lit("v_null()")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(8));
({ rt_trace_push("rw_ws", 3848); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3848); Val _tr = c_rw_eat((*l_s), v_str_lit(";")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwout = rt_add(g_grwout, v_str_lit("__FLWB__return v_null();\n"));
return v_int(1);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3852); Val _tr = c_rw_head((*l_s), v_str_lit("v_int(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(6));
({ rt_trace_push("rw_ws", 3855); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
l_sgn = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 3856); Val _tr = c_rw_head((*l_s), v_str_lit("-")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(1));
(*l_sgn) = v_str_lit("-");
}
l_dg = rt_box_new(({ rt_trace_push("rw_name", 3860); Val _tr = c_rw_name((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_dg)), v_int(0), "=="))) {
g_grwok = v_int(0);
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3863); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3866); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3866); Val _tr = c_rw_eat((*l_s), v_str_lit(";")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwout = rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("__FLWB__return v_int(")), (*l_sgn)), (*l_dg)), v_str_lit(");\n"));
return v_int(1);
}
l_rv = rt_box_new(({ rt_trace_push("rw_var", 3871); Val _tr = c_rw_var((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or304 = (rt_cmp(g_grwok, v_int(0), "==")); rt_truth(_or304) ? _or304 : (rt_cmp(rt_len((*l_rv)), v_int(0), "==")); }))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 3874); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 3874); Val _tr = c_rw_eat((*l_s), v_str_lit(";")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
l_known = rt_box_new(v_int(0));
if (rt_truth(({ Val _an305 = (rt_cmp(rt_len(g_grwiv), v_int(0), ">")); rt_truth(_an305) ? (rt_cmp((*l_rv), g_grwiv, "==")) : _an305; }))) {
(*l_known) = v_int(2);
}
if (rt_truth(({ Val _bo103 = rt_list_has(g_grwvs, (*l_rv)); Val _bo104 = v_int(1); rt_cmp(_bo103, _bo104, "=="); }))) {
(*l_known) = v_int(1);
}
if (rt_truth(rt_cmp((*l_known), v_int(1), "=="))) {
g_grwout = rt_add(rt_add(rt_add(g_grwout, v_str_lit("__FLWB__return v_int(_f_")), ({ rt_trace_push("fl_name2", 3883); Val _tr = c_fl_name2((*l_rv)); rt_trace_pop(); _tr; })), v_str_lit(");\n"));
return v_int(1);
}
if (rt_truth(rt_cmp((*l_known), v_int(2), "=="))) {
g_grwout = rt_add(rt_add(rt_add(g_grwout, v_str_lit("__FLWB__return v_int(_f_")), ({ rt_trace_push("fl_name2", 3886); Val _tr = c_fl_name2((*l_rv)); rt_trace_pop(); _tr; })), v_str_lit(");\n"));
return v_int(1);
}
g_grwout = rt_add(rt_add(rt_add(g_grwout, v_str_lit("__FLWB__return ")), ({ rt_trace_push("fl_acc", 3889); Val _tr = c_fl_acc((*l_rv)); rt_trace_pop(); _tr; })), v_str_lit(";\n"));
return v_int(1);
return v_null();
}
static Val wrap_c_rw_ret(void *env, Val *args) { (void)env; (void)args; return c_rw_ret(args[0]); }
static Fn fob_c_rw_ret = {wrap_c_rw_ret, 0, 0, 1, "rw_ret"};
static Val c_rw_ban(Val p0) {
Val *l_e = rt_box_new(p0);
if (rt_truth(rt_cmp(rt_len(g_grwban), v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(rt_len((*l_e)), v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(({ Val _bo105 = rt_list_has(g_grwban, (*l_e)); Val _bo106 = v_int(1); rt_cmp(_bo105, _bo106, "=="); }))) {
return v_int(1);
}
return v_int(0);
return v_null();
}
static Val wrap_c_rw_ban(void *env, Val *args) { (void)env; (void)args; return c_rw_ban(args[0]); }
static Fn fob_c_rw_ban = {wrap_c_rw_ban, 0, 0, 1, "rw_ban"};
static Val c_rw_sync(Val p0) {
Val *l_t = rt_box_new(p0);
Val *l_code = NULL;
Val *l_k = NULL;
Val *l_e = NULL;
if (rt_truth(rt_cmp(g_grwsync, v_int(0), "=="))) {
return v_str_lit("");
}
l_code = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
while (rt_truth(v_int(1))) {
l_e = rt_box_new(({ rt_trace_push("list_at", 3912); Val _tr = c_list_at(g_grwall, (*l_k)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_e)), v_int(0), "=="))) {
break;
}
if (rt_truth(({ Val _bo107 = rt_strfind((*l_t), ({ rt_trace_push("fl_acc", 3914); Val _tr = c_fl_acc((*l_e)); rt_trace_pop(); _tr; }), v_int(0)); Val _bo108 = v_int(0); rt_cmp(_bo107, _bo108, ">="); }))) {
(*l_code) = rt_add(rt_add(rt_add(rt_add((*l_code), ({ rt_trace_push("fl_acc", 3915); Val _tr = c_fl_acc((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(" = v_int(_f_")), ({ rt_trace_push("fl_name2", 3915); Val _tr = c_fl_name2((*l_e)); rt_trace_pop(); _tr; })), v_str_lit(");\n"));
}
(*l_k) = rt_add((*l_k), v_int(1));
}
if (rt_truth(({ Val _an306 = (rt_cmp(rt_len(g_grwiv), v_int(0), ">")); rt_truth(_an306) ? (rt_cmp(g_grwivok, v_int(1), "==")) : _an306; }))) {
if (rt_truth(({ Val _bo109 = rt_strfind((*l_t), ({ rt_trace_push("fl_acc", 3918); Val _tr = c_fl_acc(g_grwiv); rt_trace_pop(); _tr; }), v_int(0)); Val _bo110 = v_int(0); rt_cmp(_bo109, _bo110, ">="); }))) {
(*l_code) = rt_add(rt_add(rt_add(rt_add((*l_code), ({ rt_trace_push("fl_acc", 3919); Val _tr = c_fl_acc(g_grwiv); rt_trace_pop(); _tr; })), v_str_lit(" = v_int(_f_")), ({ rt_trace_push("fl_name2", 3919); Val _tr = c_fl_name2(g_grwiv); rt_trace_pop(); _tr; })), v_str_lit(");\n"));
}
}
return (*l_code);
return v_null();
}
static Val wrap_c_rw_sync(void *env, Val *args) { (void)env; (void)args; return c_rw_sync(args[0]); }
static Fn fob_c_rw_sync = {wrap_c_rw_sync, 0, 0, 1, "rw_sync"};
static Val c_rw_syncall() {
return v_str_lit("__FLSY__");
return v_null();
}
static Val wrap_c_rw_syncall(void *env, Val *args) { (void)env; (void)args; return c_rw_syncall(); }
static Fn fob_c_rw_syncall = {wrap_c_rw_syncall, 0, 0, 0, "rw_syncall"};
static Val c_rw_refresh() {
return v_str_lit("__FLRF__");
return v_null();
}
static Val wrap_c_rw_refresh(void *env, Val *args) { (void)env; (void)args; return c_rw_refresh(); }
static Fn fob_c_rw_refresh = {wrap_c_rw_refresh, 0, 0, 0, "rw_refresh"};
static Val c_rw_generic(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_st = NULL;
Val *l_n = NULL;
Val *l_d = NULL;
Val *l_q = NULL;
Val *l_endp = NULL;
Val *l_c = NULL;
Val *l_t = NULL;
Val *l_bn = NULL;
Val *l_dv = NULL;
Val *l_saveok = NULL;
Val *l_vv = NULL;
l_st = rt_box_new(g_grwp);
l_n = rt_box_new(rt_len((*l_s)));
l_d = rt_box_new(v_int(0));
l_q = rt_box_new(v_int(0));
l_endp = rt_box_new(rt_neg(v_int(1)));
while (rt_truth(rt_cmp(g_grwp, (*l_n), "<"))) {
l_c = rt_box_new(rt_strcut((*l_s), g_grwp, rt_add(g_grwp, v_int(1))));
if (rt_truth(rt_cmp((*l_q), v_int(1), "=="))) {
if (rt_truth(rt_cmp((*l_c), v_str_lit("\\"), "=="))) {
g_grwp = rt_add(g_grwp, v_int(2));
}
else {
if (rt_truth(rt_cmp((*l_c), v_str_lit("\""), "=="))) {
(*l_q) = v_int(0);
}
g_grwp = rt_add(g_grwp, v_int(1));
}
}
else {
if (rt_truth(rt_cmp((*l_c), v_str_lit("\""), "=="))) {
(*l_q) = v_int(1);
g_grwp = rt_add(g_grwp, v_int(1));
}
else {
if (rt_truth(({ Val _or307 = (rt_cmp((*l_c), v_str_lit("{"), "==")); rt_truth(_or307) ? _or307 : (rt_cmp((*l_c), v_str_lit("}"), "==")); }))) {
if (rt_truth(rt_cmp((*l_d), v_int(0), "=="))) {
g_grwp = (*l_st);
return v_int(0);
}
g_grwp = rt_add(g_grwp, v_int(1));
}
else {
if (rt_truth(({ Val _or308 = (rt_cmp((*l_c), v_str_lit("("), "==")); rt_truth(_or308) ? _or308 : (rt_cmp((*l_c), v_str_lit("["), "==")); }))) {
(*l_d) = rt_add((*l_d), v_int(1));
g_grwp = rt_add(g_grwp, v_int(1));
}
else {
if (rt_truth(({ Val _or309 = (rt_cmp((*l_c), v_str_lit(")"), "==")); rt_truth(_or309) ? _or309 : (rt_cmp((*l_c), v_str_lit("]"), "==")); }))) {
(*l_d) = rt_sub((*l_d), v_int(1));
g_grwp = rt_add(g_grwp, v_int(1));
}
else {
if (rt_truth(({ Val _an310 = (rt_cmp((*l_c), v_str_lit(";"), "==")); rt_truth(_an310) ? (rt_cmp((*l_d), v_int(0), "==")) : _an310; }))) {
g_grwp = rt_add(g_grwp, v_int(1));
(*l_endp) = g_grwp;
break;
}
g_grwp = rt_add(g_grwp, v_int(1));
}
}
}
}
}
}
if (rt_truth(rt_cmp((*l_endp), v_int(0), "<"))) {
g_grwp = (*l_st);
return v_int(0);
}
l_t = rt_box_new(rt_strcut((*l_s), (*l_st), (*l_endp)));
l_bn = rt_box_new(v_str_lit(""));
if (rt_truth(({ Val _bo111 = rt_strfind((*l_t), v_str_lit("rt_box_new("), v_int(0)); Val _bo112 = v_int(0); rt_cmp(_bo111, _bo112, ">="); }))) {
(*l_bn) = ({ rt_trace_push("rw_tboxname", 3987); Val _tr = c_rw_tboxname((*l_t)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(rt_len((*l_bn)), v_int(0), "=="))) {
g_grwp = (*l_st);
return v_int(0);
}
g_grwsafe = ({ rt_trace_push("fl_addvar", 3991); Val _tr = c_fl_addvar(g_grwsafe, (*l_bn)); rt_trace_pop(); _tr; });
}
if (rt_truth(({ Val _bo113 = rt_strfind((*l_t), v_str_lit("c_"), v_int(0)); Val _bo114 = v_int(0); rt_cmp(_bo113, _bo114, ">="); }))) {
g_grwcall = v_int(1);
g_grwp = (*l_endp);
g_grwout = rt_add(rt_add(rt_add(rt_add(g_grwout, ({ rt_trace_push("rw_syncall", 3998); Val _tr = c_rw_syncall(); rt_trace_pop(); _tr; })), (*l_t)), v_str_lit("\n")), ({ rt_trace_push("rw_refresh", 3999); Val _tr = c_rw_refresh(); rt_trace_pop(); _tr; }));
return v_int(1);
}
g_grwp = (*l_st);
l_dv = rt_box_new(v_str_lit(""));
if (rt_truth(({ Val _or311 = (rt_cmp(({ rt_trace_push("rw_head", 4003); Val _tr = c_rw_head((*l_s), v_str_lit("g_")); rt_trace_pop(); _tr; }), v_int(1), "==")); rt_truth(_or311) ? _or311 : (rt_cmp(({ rt_trace_push("rw_head", 4003); Val _tr = c_rw_head((*l_s), v_str_lit("(*l_")); rt_trace_pop(); _tr; }), v_int(1), "==")); }))) {
l_saveok = rt_box_new(g_grwok);
l_vv = rt_box_new(({ rt_trace_push("rw_var", 4006); Val _tr = c_rw_var((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _an312 = (rt_cmp(g_grwok, v_int(1), "==")); rt_truth(_an312) ? (rt_cmp(rt_len((*l_vv)), v_int(0), ">")) : _an312; }))) {
({ rt_trace_push("rw_ws", 4008); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _an313 = (rt_cmp(({ rt_trace_push("rw_head", 4008); Val _tr = c_rw_head((*l_s), v_str_lit("=")); rt_trace_pop(); _tr; }), v_int(1), "==")); rt_truth(_an313) ? (rt_cmp(({ rt_trace_push("rw_head", 4008); Val _tr = c_rw_head((*l_s), v_str_lit("==")); rt_trace_pop(); _tr; }), v_int(0), "==")) : _an313; }))) {
(*l_dv) = (*l_vv);
}
}
g_grwok = (*l_saveok);
}
if (rt_truth(rt_cmp(rt_len((*l_dv)), v_int(0), ">"))) {
if (rt_truth(rt_cmp(({ rt_trace_push("rw_ban", 4012); Val _tr = c_rw_ban((*l_dv)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = (*l_endp);
g_grwout = rt_add(rt_add(rt_add(g_grwout, ({ rt_trace_push("rw_sync", 4015); Val _tr = c_rw_sync((*l_t)); rt_trace_pop(); _tr; })), (*l_t)), v_str_lit("\n"));
return v_int(1);
}
if (rt_truth(({ Val _an314 = (rt_cmp(rt_len(g_grwiv), v_int(0), ">")); rt_truth(_an314) ? (rt_cmp((*l_dv), g_grwiv, "==")) : _an314; }))) {
g_grwsafe = ({ rt_trace_push("fl_addvar", 4023); Val _tr = c_fl_addvar(g_grwsafe, (*l_dv)); rt_trace_pop(); _tr; });
g_grwp = (*l_endp);
g_grwout = rt_add(rt_add(rt_add(g_grwout, ({ rt_trace_push("rw_sync", 4024); Val _tr = c_rw_sync((*l_t)); rt_trace_pop(); _tr; })), (*l_t)), v_str_lit("\n"));
return v_int(1);
}
g_grwsafe = ({ rt_trace_push("fl_addvar", 4027); Val _tr = c_fl_addvar(g_grwsafe, (*l_dv)); rt_trace_pop(); _tr; });
}
g_grwp = (*l_endp);
g_grwout = rt_add(rt_add(rt_add(g_grwout, ({ rt_trace_push("rw_sync", 4028); Val _tr = c_rw_sync((*l_t)); rt_trace_pop(); _tr; })), (*l_t)), v_str_lit("\n"));
return v_int(1);
return v_null();
}
static Val wrap_c_rw_generic(void *env, Val *args) { (void)env; (void)args; return c_rw_generic(args[0]); }
static Fn fob_c_rw_generic = {wrap_c_rw_generic, 0, 0, 1, "rw_generic"};
static Val c_rw_tboxname(Val p0) {
Val *l_t = rt_box_new(p0);
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_nm = NULL;
if (rt_truth(rt_cmp(rt_strcut((*l_t), v_int(0), v_int(2)), v_str_lit("l_"), "!="))) {
return v_str_lit("");
}
l_n = rt_box_new(rt_len((*l_t)));
l_i = rt_box_new(v_int(2));
l_nm = rt_box_new(v_str_lit(""));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
if (rt_truth(rt_cmp(({ rt_trace_push("fl_isid", 4039); Val _tr = c_fl_isid(rt_strcut((*l_t), (*l_i), rt_add((*l_i), v_int(1)))); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
break;
}
(*l_nm) = rt_add((*l_nm), rt_strcut((*l_t), (*l_i), rt_add((*l_i), v_int(1))));
(*l_i) = rt_add((*l_i), v_int(1));
}
if (rt_truth(rt_cmp(rt_len((*l_nm)), v_int(0), "=="))) {
return v_str_lit("");
}
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_t), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit(" "), "!="))) {
break;
}
(*l_i) = rt_add((*l_i), v_int(1));
}
if (rt_truth(rt_cmp(rt_strcut((*l_t), (*l_i), rt_add((*l_i), v_int(13))), v_str_lit("= rt_box_new("), "!="))) {
return v_str_lit("");
}
return rt_add(v_str_lit("L:"), (*l_nm));
return v_null();
}
static Val wrap_c_rw_tboxname(void *env, Val *args) { (void)env; (void)args; return c_rw_tboxname(args[0]); }
static Fn fob_c_rw_tboxname = {wrap_c_rw_tboxname, 0, 0, 1, "rw_tboxname"};
static Val c_rw_bannew(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_st = rt_box_new(p1);
Val *l_nm = NULL;
g_grwp = (*l_st);
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4056); Val _tr = c_rw_head((*l_s), v_str_lit("l_")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwp = rt_add(g_grwp, v_int(2));
l_nm = rt_box_new(({ rt_trace_push("rw_name", 4060); Val _tr = c_rw_name((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_nm)), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 4063); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4063); Val _tr = c_rw_head((*l_s), v_str_lit("= rt_box_new(")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
g_grwsafe = ({ rt_trace_push("fl_addvar", 4066); Val _tr = c_fl_addvar(g_grwsafe, rt_add(v_str_lit("L:"), (*l_nm))); rt_trace_pop(); _tr; });
return v_int(1);
return v_null();
}
static Val wrap_c_rw_bannew(void *env, Val *args) { (void)env; (void)args; return c_rw_bannew(args[0], args[1]); }
static Fn fob_c_rw_bannew = {wrap_c_rw_bannew, 0, 0, 2, "rw_bannew"};
static Val c_rw_stmt(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_stp = NULL;
Val *l_so = NULL;
Val *l_sv = NULL;
Val *l_dv0 = NULL;
Val *l_k0 = NULL;
Val *l_r = NULL;
({ rt_trace_push("rw_ws", 4071); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_grwok, v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(g_grwp, rt_len((*l_s)), ">="))) {
return v_int(0);
}
l_stp = rt_box_new(g_grwp);
l_so = rt_box_new(g_grwout);
l_sv = rt_box_new(g_grwvs);
if (rt_truth(({ Val _or315 = (rt_cmp(({ rt_trace_push("rw_head", 4079); Val _tr = c_rw_head((*l_s), v_str_lit("g_")); rt_trace_pop(); _tr; }), v_int(1), "==")); rt_truth(_or315) ? _or315 : (rt_cmp(({ rt_trace_push("rw_head", 4079); Val _tr = c_rw_head((*l_s), v_str_lit("(*l_")); rt_trace_pop(); _tr; }), v_int(1), "==")); }))) {
l_dv0 = rt_box_new(({ rt_trace_push("rw_var", 4081); Val _tr = c_rw_var((*l_s)); rt_trace_pop(); _tr; }));
l_k0 = rt_box_new(g_grwok);
g_grwok = v_int(1);
g_grwp = (*l_stp);
if (rt_truth(({ Val _an317 = (({ Val _an316 = (rt_cmp((*l_k0), v_int(1), "==")); rt_truth(_an316) ? (rt_cmp(rt_len((*l_dv0)), v_int(0), ">")) : _an316; })); rt_truth(_an317) ? (rt_cmp(({ rt_trace_push("rw_ban", 4084); Val _tr = c_rw_ban((*l_dv0)); rt_trace_pop(); _tr; }), v_int(1), "==")) : _an317; }))) {
({ rt_trace_push("rw_ws", 4086); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _an318 = (rt_cmp(({ rt_trace_push("rw_head", 4086); Val _tr = c_rw_head((*l_s), v_str_lit("=")); rt_trace_pop(); _tr; }), v_int(1), "==")); rt_truth(_an318) ? (rt_cmp(({ rt_trace_push("rw_head", 4086); Val _tr = c_rw_head((*l_s), v_str_lit("==")); rt_trace_pop(); _tr; }), v_int(0), "==")) : _an318; }))) {
return ({ rt_trace_push("rw_generic", 4088); Val _tr = c_rw_generic((*l_s)); rt_trace_pop(); _tr; });
}
g_grwp = (*l_stp);
}
}
l_r = rt_box_new(({ rt_trace_push("rw_stmt1", 4090); Val _tr = c_rw_stmt1((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_r), v_int(1), "=="))) {
return v_int(1);
}
g_grwp = (*l_stp);
g_grwout = (*l_so);
g_grwvs = (*l_sv);
g_grwok = v_int(1);
g_grwp = (*l_stp);
return ({ rt_trace_push("rw_generic", 4099); Val _tr = c_rw_generic((*l_s)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_rw_stmt(void *env, Val *args) { (void)env; (void)args; return c_rw_stmt(args[0]); }
static Fn fob_c_rw_stmt = {wrap_c_rw_stmt, 0, 0, 1, "rw_stmt"};
static Val c_rw_stmt1(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_dst = NULL;
Val *l_sgn = NULL;
Val *l_dg = NULL;
Val *l_dn = NULL;
Val *l_isT = NULL;
Val *l_src = NULL;
Val *l_fn = NULL;
Val *l_l1 = NULL;
Val *l_r1 = NULL;
Val *l_d2 = NULL;
({ rt_trace_push("rw_ws", 4101); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_grwok, v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(g_grwp, rt_len((*l_s)), ">="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4105); Val _tr = c_rw_head((*l_s), v_str_lit("break;")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(6));
g_grwout = rt_add(g_grwout, v_str_lit("break;\n"));
return v_int(1);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4109); Val _tr = c_rw_head((*l_s), v_str_lit("continue;")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(9));
g_grwout = rt_add(g_grwout, v_str_lit("continue;\n"));
return v_int(1);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4113); Val _tr = c_rw_head((*l_s), v_str_lit("return ")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return ({ rt_trace_push("rw_ret", 4115); Val _tr = c_rw_ret((*l_s)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4115); Val _tr = c_rw_head((*l_s), v_str_lit("/* 5.18 ")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return ({ rt_trace_push("rw_fastblk", 4117); Val _tr = c_rw_fastblk((*l_s)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4117); Val _tr = c_rw_head((*l_s), v_str_lit("while (rt_truth(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return ({ rt_trace_push("rw_loop", 4119); Val _tr = c_rw_loop((*l_s)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4119); Val _tr = c_rw_head((*l_s), v_str_lit("for (")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return ({ rt_trace_push("rw_loop2", 4121); Val _tr = c_rw_loop2((*l_s)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4121); Val _tr = c_rw_head((*l_s), v_str_lit("rt_print_")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return ({ rt_trace_push("rw_verb", 4123); Val _tr = c_rw_verb((*l_s)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4123); Val _tr = c_rw_head((*l_s), v_str_lit("rt_write_")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return ({ rt_trace_push("rw_verb", 4125); Val _tr = c_rw_verb((*l_s)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4125); Val _tr = c_rw_head((*l_s), v_str_lit("Val ")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return ({ rt_trace_push("rw_pv", 4127); Val _tr = c_rw_pv((*l_s)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4127); Val _tr = c_rw_head((*l_s), v_str_lit("if (rt_truth(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return ({ rt_trace_push("rw_if", 4129); Val _tr = c_rw_if((*l_s)); rt_trace_pop(); _tr; });
}
l_dst = rt_box_new(({ rt_trace_push("rw_var", 4130); Val _tr = c_rw_var((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or319 = (rt_cmp(g_grwok, v_int(0), "==")); rt_truth(_or319) ? _or319 : (rt_cmp(rt_len((*l_dst)), v_int(0), "==")); }))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 4133); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 4133); Val _tr = c_rw_eat((*l_s), v_str_lit("=")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 4136); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4136); Val _tr = c_rw_head((*l_s), v_str_lit("v_int(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(6));
({ rt_trace_push("rw_ws", 4139); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
l_sgn = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4140); Val _tr = c_rw_head((*l_s), v_str_lit("-")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwp = rt_add(g_grwp, v_int(1));
(*l_sgn) = v_str_lit("-");
}
l_dg = rt_box_new(({ rt_trace_push("rw_name", 4144); Val _tr = c_rw_name((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_dg)), v_int(0), "=="))) {
g_grwok = v_int(0);
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 4147); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 4150); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 4150); Val _tr = c_rw_eat((*l_s), v_str_lit(";")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_ban", 4152); Val _tr = c_rw_ban((*l_dst)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_grwok = v_int(0);
return v_int(0);
}
({ rt_trace_push("rw_put", 4158); Val _tr = c_rw_put((*l_dst)); rt_trace_pop(); _tr; });
l_dn = rt_box_new(({ rt_trace_push("fl_name2", 4159); Val _tr = c_fl_name2((*l_dst)); rt_trace_pop(); _tr; }));
l_isT = rt_box_new(v_int(0));
if (rt_truth(({ Val _an320 = (rt_cmp(rt_strcut((*l_dg), v_int(0), v_int(2)), v_str_lit("_t"), "==")); rt_truth(_an320) ? (rt_cmp(rt_strcut((*l_dg), rt_sub(rt_len((*l_dg)), v_int(2)), rt_len((*l_dg))), v_str_lit("_i"), "==")) : _an320; }))) {
(*l_isT) = v_int(1);
}
if (rt_truth(({ Val _an321 = (rt_cmp(rt_len(g_grwtiv), v_int(0), ">")); rt_truth(_an321) ? (rt_cmp((*l_dg), g_grwtiv, "==")) : _an321; }))) {
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("_f_")), (*l_dn)), v_str_lit(" = ")), (*l_dg)), v_str_lit("; _f_")), (*l_dn)), v_str_lit("_hit = 1;\n"));
}
else {
if (rt_truth(rt_cmp((*l_isT), v_int(1), "=="))) {
if (rt_truth(({ Val _an322 = (rt_cmp(rt_len(g_grwiv), v_int(0), ">")); rt_truth(_an322) ? (rt_cmp((*l_dst), g_grwiv, "==")) : _an322; }))) {
g_grwok = v_int(0);
return v_int(0);
}
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("_f_")), (*l_dn)), v_str_lit(" = ")), (*l_dg)), v_str_lit(";\n"));
}
else {
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("_f_")), (*l_dn)), v_str_lit(" = ")), (*l_sgn)), (*l_dg)), v_str_lit("LL;\n"));
}
}
return v_int(1);
}
if (rt_truth(({ Val _or323 = (rt_cmp(({ rt_trace_push("rw_head", 4174); Val _tr = c_rw_head((*l_s), v_str_lit("g_")); rt_trace_pop(); _tr; }), v_int(1), "==")); rt_truth(_or323) ? _or323 : (rt_cmp(({ rt_trace_push("rw_head", 4174); Val _tr = c_rw_head((*l_s), v_str_lit("(*l_")); rt_trace_pop(); _tr; }), v_int(1), "==")); }))) {
l_src = rt_box_new(({ rt_trace_push("rw_var", 4177); Val _tr = c_rw_var((*l_s)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or324 = (rt_cmp(g_grwok, v_int(0), "==")); rt_truth(_or324) ? _or324 : (rt_cmp(rt_len((*l_src)), v_int(0), "==")); }))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 4180); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 4180); Val _tr = c_rw_eat((*l_s), v_str_lit(";")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(({ Val _an325 = (rt_cmp(rt_len(g_grwiv), v_int(0), ">")); rt_truth(_an325) ? (rt_cmp((*l_dst), g_grwiv, "==")) : _an325; }))) {
g_grwok = v_int(0);
return v_int(0);
}
if (rt_truth(({ Val _or326 = (rt_cmp(({ rt_trace_push("rw_ban", 4185); Val _tr = c_rw_ban((*l_dst)); rt_trace_pop(); _tr; }), v_int(1), "==")); rt_truth(_or326) ? _or326 : (rt_cmp(({ rt_trace_push("rw_ban", 4185); Val _tr = c_rw_ban((*l_src)); rt_trace_pop(); _tr; }), v_int(1), "==")); }))) {
g_grwok = v_int(0);
return v_int(0);
}
({ rt_trace_push("rw_put", 4189); Val _tr = c_rw_put((*l_dst)); rt_trace_pop(); _tr; });
({ rt_trace_push("rw_put", 4190); Val _tr = c_rw_put((*l_src)); rt_trace_pop(); _tr; });
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("_f_")), ({ rt_trace_push("fl_name2", 4190); Val _tr = c_fl_name2((*l_dst)); rt_trace_pop(); _tr; })), v_str_lit(" = _f_")), ({ rt_trace_push("fl_name2", 4190); Val _tr = c_fl_name2((*l_src)); rt_trace_pop(); _tr; })), v_str_lit(";\n"));
return v_int(1);
}
l_fn = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4193); Val _tr = c_rw_head((*l_s), v_str_lit("rt_add(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
(*l_fn) = v_str_lit("add");
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4195); Val _tr = c_rw_head((*l_s), v_str_lit("rt_sub(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
(*l_fn) = v_str_lit("sub");
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4197); Val _tr = c_rw_head((*l_s), v_str_lit("rt_mul(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
(*l_fn) = v_str_lit("mul");
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4199); Val _tr = c_rw_head((*l_s), v_str_lit("rt_mod(")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
(*l_fn) = v_str_lit("mod");
}
if (rt_truth(rt_cmp(rt_len((*l_fn)), v_int(0), "=="))) {
g_grwok = v_int(0);
return v_int(0);
}
g_grwp = rt_add(g_grwp, v_int(7));
l_l1 = rt_box_new(({ rt_trace_push("rw_expr", 4206); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
({ rt_trace_push("rw_ws", 4207); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 4207); Val _tr = c_rw_eat((*l_s), v_str_lit(",")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
l_r1 = rt_box_new(({ rt_trace_push("rw_expr", 4210); Val _tr = c_rw_expr((*l_s)); rt_trace_pop(); _tr; }));
({ rt_trace_push("rw_ws", 4211); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 4211); Val _tr = c_rw_eat((*l_s), v_str_lit(")")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 4214); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("rw_eat", 4214); Val _tr = c_rw_eat((*l_s), v_str_lit(";")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(rt_len((*l_l1)), v_int(0), "=="))) {
g_grwok = v_int(0);
return v_int(0);
}
if (rt_truth(({ Val _an327 = (rt_cmp(rt_len(g_grwiv), v_int(0), ">")); rt_truth(_an327) ? (rt_cmp((*l_dst), g_grwiv, "==")) : _an327; }))) {
g_grwok = v_int(0);
return v_int(0);
}
({ rt_trace_push("rw_put", 4224); Val _tr = c_rw_put((*l_dst)); rt_trace_pop(); _tr; });
l_d2 = rt_box_new(({ rt_trace_push("fl_name2", 4225); Val _tr = c_fl_name2((*l_dst)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_l1), ({ rt_trace_push("fl_side", 4227); Val _tr = c_fl_side((*l_dst)); rt_trace_pop(); _tr; }), "!="))) {
if (rt_truth(rt_cmp((*l_fn), v_str_lit("mul"), "=="))) {
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("_f_")), (*l_d2)), v_str_lit(" = rt_ck_mul(")), (*l_l1)), v_str_lit(", ")), (*l_r1)), v_str_lit(");\n"));
}
if (rt_truth(rt_cmp((*l_fn), v_str_lit("mod"), "=="))) {
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("_f_")), (*l_d2)), v_str_lit(" = rt_ck_mod(")), (*l_l1)), v_str_lit(", ")), (*l_r1)), v_str_lit(");\n"));
}
if (rt_truth(rt_cmp((*l_fn), v_str_lit("add"), "=="))) {
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("_f_")), (*l_d2)), v_str_lit(" = ({ long long _a = ")), (*l_l1)), v_str_lit(", _b = ")), (*l_r1)), v_str_lit("; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort(\"整数溢出：超出 64 位有符号整数范围（加法）\"); _r; });\n"));
}
if (rt_truth(rt_cmp((*l_fn), v_str_lit("sub"), "=="))) {
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("_f_")), (*l_d2)), v_str_lit(" = ({ long long _a = ")), (*l_l1)), v_str_lit(", _b = ")), (*l_r1)), v_str_lit("; unsigned long long _w = (unsigned long long)_a - (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _b) & (_a ^ _r)) < 0) rt_abort(\"整数溢出：超出 64 位有符号整数范围（减法）\"); _r; });\n"));
}
return v_int(1);
}
if (rt_truth(rt_cmp((*l_fn), v_str_lit("mul"), "=="))) {
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("_f_")), (*l_d2)), v_str_lit(" = rt_ck_mul(_f_")), (*l_d2)), v_str_lit(", ")), (*l_r1)), v_str_lit(");\n"));
}
if (rt_truth(rt_cmp((*l_fn), v_str_lit("mod"), "=="))) {
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("_f_")), (*l_d2)), v_str_lit(" = rt_ck_mod(_f_")), (*l_d2)), v_str_lit(", ")), (*l_r1)), v_str_lit(");\n"));
}
if (rt_truth(rt_cmp((*l_fn), v_str_lit("add"), "=="))) {
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("{ long long _a = _f_")), (*l_d2)), v_str_lit(", _b = ")), (*l_r1)), v_str_lit("; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort(\"整数溢出：超出 64 位有符号整数范围（加法）\"); _f_")), (*l_d2)), v_str_lit(" = _r; }\n"));
}
if (rt_truth(rt_cmp((*l_fn), v_str_lit("sub"), "=="))) {
g_grwout = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_grwout, v_str_lit("{ long long _a = _f_")), (*l_d2)), v_str_lit(", _b = ")), (*l_r1)), v_str_lit("; unsigned long long _w = (unsigned long long)_a - (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _b) & (_a ^ _r)) < 0) rt_abort(\"整数溢出：超出 64 位有符号整数范围（减法）\"); _f_")), (*l_d2)), v_str_lit(" = _r; }\n"));
}
return v_int(1);
return v_null();
}
static Val wrap_c_rw_stmt1(void *env, Val *args) { (void)env; (void)args; return c_rw_stmt1(args[0]); }
static Fn fob_c_rw_stmt1 = {wrap_c_rw_stmt1, 0, 0, 1, "rw_stmt1"};
static Val c_rw_block(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
l_n = rt_box_new(rt_len((*l_s)));
while (rt_truth(v_int(1))) {
if (rt_truth(rt_cmp(g_grwok, v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 4252); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_grwp, (*l_n), ">="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4254); Val _tr = c_rw_head((*l_s), v_str_lit("}")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return v_int(1);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_stmt", 4256); Val _tr = c_rw_stmt((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
}
return v_null();
}
static Val wrap_c_rw_block(void *env, Val *args) { (void)env; (void)args; return c_rw_block(args[0]); }
static Fn fob_c_rw_block = {wrap_c_rw_block, 0, 0, 1, "rw_block"};
static Val c_rw_top(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
l_n = rt_box_new(rt_len((*l_s)));
while (rt_truth(v_int(1))) {
if (rt_truth(rt_cmp(g_grwok, v_int(0), "=="))) {
return v_int(0);
}
({ rt_trace_push("rw_ws", 4266); Val _tr = c_rw_ws((*l_s)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_grwp, (*l_n), ">="))) {
return v_int(1);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_head", 4268); Val _tr = c_rw_head((*l_s), v_str_lit("}")); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
return v_int(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_stmt", 4270); Val _tr = c_rw_stmt((*l_s)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_int(0);
}
}
return v_null();
}
static Val wrap_c_rw_top(void *env, Val *args) { (void)env; (void)args; return c_rw_top(args[0]); }
static Fn fob_c_rw_top = {wrap_c_rw_top, 0, 0, 1, "rw_top"};
static Val c_rw_hitsafe() {
Val *l_k = NULL;
Val *l_e = NULL;
l_k = rt_box_new(v_int(0));
while (rt_truth(v_int(1))) {
l_e = rt_box_new(({ rt_trace_push("list_at", 4278); Val _tr = c_list_at(g_grwsafe, (*l_k)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_e)), v_int(0), "=="))) {
return v_int(0);
}
if (rt_truth(({ Val _an328 = (rt_cmp(rt_len(g_grwvs), v_int(0), ">")); rt_truth(_an328) ? (({ Val _bo115 = rt_list_has(g_grwvs, (*l_e)); Val _bo116 = v_int(1); rt_cmp(_bo115, _bo116, "=="); })) : _an328; }))) {
return v_int(1);
}
if (rt_truth(({ Val _an329 = (rt_cmp(rt_len(g_grwiv), v_int(0), ">")); rt_truth(_an329) ? (rt_cmp((*l_e), g_grwiv, "==")) : _an329; }))) {
return v_int(1);
}
(*l_k) = rt_add((*l_k), v_int(1));
}
return v_null();
}
static Val wrap_c_rw_hitsafe(void *env, Val *args) { (void)env; (void)args; return c_rw_hitsafe(); }
static Fn fob_c_rw_hitsafe = {wrap_c_rw_hitsafe, 0, 0, 0, "rw_hitsafe"};
static Val c_fl_rw1(Val p0, Val p1, Val p2) {
Val *l_body = rt_box_new(p0);
Val *l_ivenc = rt_box_new(p1);
Val *l_tiv = rt_box_new(p2);
g_grwp = v_int(0);
g_grwok = v_int(1);
g_grwout = v_str_lit("");
g_grwvs = v_str_lit("");
g_grwcall = v_int(0);
g_grwiv = (*l_ivenc);
g_grwtiv = (*l_tiv);
g_grwivok = v_int(0);
if (rt_truth(rt_cmp(rt_len((*l_ivenc)), v_int(0), ">"))) {
if (rt_truth(rt_cmp(({ rt_trace_push("rw_ban", 4296); Val _tr = c_rw_ban((*l_ivenc)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_grwivok = v_int(1);
}
}
if (rt_truth(rt_cmp(({ rt_trace_push("rw_top", 4298); Val _tr = c_rw_top((*l_body)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
return v_str_lit("");
}
if (rt_truth(({ Val _an331 = (({ Val _an330 = (rt_cmp(({ rt_trace_push("fl_hasC", 4300); Val _tr = c_fl_hasC(g_grwout); rt_trace_pop(); _tr; }), v_int(1), "==")); rt_truth(_an330) ? (rt_cmp(g_grwcall, v_int(0), "==")) : _an330; })); rt_truth(_an331) ? (rt_cmp(rt_len(g_grwvs), v_int(0), ">")) : _an331; }))) {
g_grwsafe = ({ rt_trace_push("fl_addG", 4305); Val _tr = c_fl_addG(g_grwsafe, g_grwvs); rt_trace_pop(); _tr; });
}
({ rt_trace_push("rw_ws", 4306); Val _tr = c_rw_ws((*l_body)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_grwp, rt_len((*l_body)), "<"))) {
return v_str_lit("");
}
if (rt_truth(rt_cmp(rt_len(g_grwout), v_int(0), "=="))) {
return v_str_lit("");
}
return g_grwout;
return v_null();
}
static Val wrap_c_fl_rw1(void *env, Val *args) { (void)env; (void)args; return c_fl_rw1(args[0], args[1], args[2]); }
static Fn fob_c_fl_rw1 = {wrap_c_fl_rw1, 0, 0, 3, "fl_rw1"};
static Val c_fl_rw(Val p0, Val p1, Val p2) {
Val *l_body = rt_box_new(p0);
Val *l_ivenc = rt_box_new(p1);
Val *l_tiv = rt_box_new(p2);
Val *l_r = NULL;
Val *l_it = NULL;
g_grwban = v_str_lit("");
g_grwsafe = v_str_lit("");
g_grwsync = v_int(0);
g_grwall = v_str_lit("");
l_r = rt_box_new(({ rt_trace_push("fl_rw1", 4329); Val _tr = c_fl_rw1((*l_body), (*l_ivenc), (*l_tiv)); rt_trace_pop(); _tr; }));
l_it = rt_box_new(v_int(0));
while (rt_truth(({ Val _an332 = (rt_cmp(rt_len(g_grwsafe), v_int(0), ">")); rt_truth(_an332) ? (rt_cmp((*l_it), v_int(24), "<")) : _an332; }))) {
if (rt_truth(rt_cmp(rt_len(g_grwban), v_int(0), "=="))) {
g_grwban = g_grwsafe;
}
else {
g_grwban = rt_add(g_grwban, g_grwsafe);
}
g_grwsafe = v_str_lit("");
(*l_r) = ({ rt_trace_push("fl_rw1", 4337); Val _tr = c_fl_rw1((*l_body), (*l_ivenc), (*l_tiv)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(rt_len((*l_r)), v_int(0), "=="))) {
return v_str_lit("");
}
(*l_it) = rt_add((*l_it), v_int(1));
}
if (rt_truth(rt_cmp(rt_len((*l_r)), v_int(0), "=="))) {
return v_str_lit("");
}
g_grwall = g_grwvs;
g_grwsync = v_int(1);
return ({ rt_trace_push("fl_rw1", 4346); Val _tr = c_fl_rw1((*l_body), (*l_ivenc), (*l_tiv)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_fl_rw(void *env, Val *args) { (void)env; (void)args; return c_fl_rw(args[0], args[1], args[2]); }
static Fn fob_c_fl_rw = {wrap_c_fl_rw, 0, 0, 3, "fl_rw"};
static Val c_fl_cndx(Val p0) {
Val *l_cond = rt_box_new(p0);
Val *l_cd = NULL;
g_grwp = v_int(0);
g_grwok = v_int(1);
l_cd = rt_box_new(({ rt_trace_push("rw_cond", 4352); Val _tr = c_rw_cond((*l_cond)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or333 = (rt_cmp(g_grwok, v_int(0), "==")); rt_truth(_or333) ? _or333 : (rt_cmp(rt_len((*l_cd)), v_int(0), "==")); }))) {
return v_str_lit("");
}
({ rt_trace_push("rw_ws", 4355); Val _tr = c_rw_ws((*l_cond)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_grwp, rt_len((*l_cond)), "<"))) {
return v_str_lit("");
}
return (*l_cd);
return v_null();
}
static Val wrap_c_fl_cndx(void *env, Val *args) { (void)env; (void)args; return c_fl_cndx(args[0]); }
static Fn fob_c_fl_cndx = {wrap_c_fl_cndx, 0, 0, 1, "fl_cndx"};
static Val c_fl_build_if(Val p0, Val p1) {
Val *l_cond = rt_box_new(p0);
Val *l_body = rt_box_new(p1);
Val *l_code = NULL;
Val *l_cd = NULL;
Val *l_vars = NULL;
Val *l_wc = NULL;
Val *l_wb = NULL;
Val *l_res = NULL;
l_code = rt_box_new(({ rt_trace_push("fl_rw", 4362); Val _tr = c_fl_rw((*l_body), v_str_lit(""), v_str_lit("")); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_code)), v_int(0), "=="))) {
return v_str_lit("");
}
l_cd = rt_box_new(({ rt_trace_push("fl_cndx", 4365); Val _tr = c_fl_cndx((*l_cond)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_cd)), v_int(0), "=="))) {
return v_str_lit("");
}
l_vars = rt_box_new(g_grwvs);
if (rt_truth(rt_cmp(rt_len((*l_vars)), v_int(0), "=="))) {
return v_str_lit("");
}
l_wc = rt_box_new((*l_cd));
l_wb = rt_box_new(({ rt_trace_push("fl_writeback", 4373); Val _tr = c_fl_writeback((*l_vars)); rt_trace_pop(); _tr; }));
(*l_code) = ({ rt_trace_push("fl_rep", 4375); Val _tr = c_fl_rep((*l_code), v_str_lit("__FLWB__"), (*l_wb)); rt_trace_pop(); _tr; });
(*l_code) = ({ rt_trace_push("fl_rep", 4376); Val _tr = c_fl_rep((*l_code), v_str_lit("__FLSY__"), ({ rt_trace_push("fl_syncall_of", 4375); Val _tr = c_fl_syncall_of((*l_vars)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_code) = ({ rt_trace_push("fl_rep", 4379); Val _tr = c_fl_rep((*l_code), v_str_lit("__FLRF__"), ({ rt_trace_push("fl_refresh_of", 4376); Val _tr = c_fl_refresh_of((*l_vars)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_code) = ({ rt_trace_push("fl_rep", 4380); Val _tr = c_fl_rep((*l_code), v_str_lit("__FLDP__"), v_str_lit("_fdv = 1; break;")); rt_trace_pop(); _tr; });
l_res = rt_box_new(rt_add(rt_add(v_str_lit("/* 5.18 整数快循环（带 if） */\n{\nint _fdv = 0;\nif ("), ({ rt_trace_push("fl_guard", 4380); Val _tr = c_fl_guard((*l_vars)); rt_trace_pop(); _tr; })), v_str_lit(") {\n")));
(*l_res) = rt_add((*l_res), ({ rt_trace_push("fl_hoist", 4382); Val _tr = c_fl_hoist((*l_vars)); rt_trace_pop(); _tr; }));
(*l_res) = rt_add(rt_add(rt_add((*l_res), v_str_lit("while (")), (*l_wc)), v_str_lit(") {\n"));
(*l_res) = rt_add((*l_res), (*l_code));
(*l_res) = rt_add((*l_res), v_str_lit("}\n"));
(*l_res) = rt_add(rt_add(rt_add((*l_res), v_str_lit("if (_fdv == 0) {\n")), (*l_wb)), v_str_lit("}\n"));
(*l_res) = rt_add((*l_res), v_str_lit("}\n"));
(*l_res) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_res), v_str_lit("while (rt_truth(")), (*l_cond)), v_str_lit(")) {\n")), (*l_body)), v_str_lit("}\n}\n"));
return (*l_res);
return v_null();
}
static Val wrap_c_fl_build_if(void *env, Val *args) { (void)env; (void)args; return c_fl_build_if(args[0], args[1]); }
static Fn fob_c_fl_build_if = {wrap_c_fl_build_if, 0, 0, 2, "fl_build_if"};
static Val c_fl_build_ifor(Val p0, Val p1, Val p2, Val p3) {
Val *l_tag = rt_box_new(p0);
Val *l_iv = rt_box_new(p1);
Val *l_ivkind = rt_box_new(p2);
Val *l_body = rt_box_new(p3);
Val *l_tiv = NULL;
Val *l_code = NULL;
Val *l_vars = NULL;
Val *l_ivacc = NULL;
Val *l_ivnul = NULL;
Val *l_ti = NULL;
Val *l_head = NULL;
Val *l_rcond = NULL;
Val *l_rinc = NULL;
Val *l_ivban = NULL;
Val *l_wb = NULL;
Val *l_hascall = NULL;
Val *l_cont = NULL;
Val *l_res = NULL;
l_tiv = rt_box_new(rt_add(rt_add(v_str_lit("_t"), rt_tostr((*l_tag))), v_str_lit("_i")));
l_code = rt_box_new(({ rt_trace_push("fl_rw", 4394); Val _tr = c_fl_rw((*l_body), rt_add((*l_ivkind), (*l_iv)), (*l_tiv)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_code)), v_int(0), "=="))) {
return v_str_lit("");
}
l_vars = rt_box_new(({ rt_trace_push("fl_dropvar", 4397); Val _tr = c_fl_dropvar(g_grwvs, rt_add((*l_ivkind), (*l_iv))); rt_trace_pop(); _tr; }));
l_ivacc = rt_box_new(({ rt_trace_push("fl_acc", 4398); Val _tr = c_fl_acc(rt_add((*l_ivkind), (*l_iv))); rt_trace_pop(); _tr; }));
l_ivnul = rt_box_new(rt_add(rt_add(v_str_lit("g_"), (*l_iv)), v_str_lit(".t == V_INT")));
if (rt_truth(rt_cmp((*l_ivkind), v_str_lit("L:"), "=="))) {
(*l_ivnul) = rt_add(rt_add(rt_add(rt_add(v_str_lit("l_"), (*l_iv)), v_str_lit(" != NULL && (*l_")), (*l_iv)), v_str_lit(").t == V_INT"));
}
l_ti = rt_box_new(rt_add(v_str_lit("_t"), rt_tostr((*l_tag))));
l_head = rt_box_new(({ rt_trace_push("fl_range_head", 4403); Val _tr = c_fl_range_head((*l_tag)); rt_trace_pop(); _tr; }));
l_rcond = rt_box_new(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("("), (*l_ti)), v_str_lit("_s.i >= 0 ? ")), (*l_ti)), v_str_lit("_i < ")), (*l_ti)), v_str_lit("_n.i : ")), (*l_ti)), v_str_lit("_i > ")), (*l_ti)), v_str_lit("_n.i)")));
l_rinc = rt_box_new(rt_add(rt_add(rt_add((*l_ti), v_str_lit("_i += ")), (*l_ti)), v_str_lit("_s.i")));
l_ivban = rt_box_new(({ rt_trace_push("rw_ban", 4409); Val _tr = c_rw_ban(rt_add((*l_ivkind), (*l_iv))); rt_trace_pop(); _tr; }));
l_wb = rt_box_new(({ rt_trace_push("fl_writeback", 4410); Val _tr = c_fl_writeback((*l_vars)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_ivban), v_int(0), "=="))) {
(*l_wb) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_wb), v_str_lit("if (_f_")), (*l_iv)), v_str_lit("_hit) ")), (*l_ivacc)), v_str_lit(" = v_int(_f_")), (*l_iv)), v_str_lit(");\n"));
}
(*l_code) = ({ rt_trace_push("fl_rep", 4415); Val _tr = c_fl_rep((*l_code), v_str_lit("__FLWB__"), (*l_wb)); rt_trace_pop(); _tr; });
(*l_code) = ({ rt_trace_push("fl_rep", 4416); Val _tr = c_fl_rep((*l_code), v_str_lit("__FLSY__"), ({ rt_trace_push("fl_syncall_of", 4415); Val _tr = c_fl_syncall_of((*l_vars)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_code) = ({ rt_trace_push("fl_rep", 4417); Val _tr = c_fl_rep((*l_code), v_str_lit("__FLRF__"), ({ rt_trace_push("fl_refresh_of", 4416); Val _tr = c_fl_refresh_of((*l_vars)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_code) = ({ rt_trace_push("fl_rep", 4420); Val _tr = c_fl_rep((*l_code), v_str_lit("__FLDP__"), v_str_lit("_fdv = 1; break;")); rt_trace_pop(); _tr; });
l_hascall = rt_box_new(({ rt_trace_push("fl_hasC", 4421); Val _tr = c_fl_hasC((*l_code)); rt_trace_pop(); _tr; }));
l_cont = rt_box_new(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("for (; "), (*l_rcond)), v_str_lit("; ")), (*l_rinc)), v_str_lit(") {\n")), (*l_ivacc)), v_str_lit(" = v_int(")), (*l_ti)), v_str_lit("_i);\n")), (*l_body)), v_str_lit("}\n")));
l_res = rt_box_new(v_str_lit("/* 5.18 整数快循环（for range 带 if） */\nif ("));
if (rt_truth(rt_cmp(rt_len((*l_vars)), v_int(0), "=="))) {
(*l_res) = rt_add((*l_res), v_str_lit("1 && "));
}
else {
(*l_res) = rt_add(rt_add((*l_res), ({ rt_trace_push("fl_guard", 4426); Val _tr = c_fl_guard((*l_vars)); rt_trace_pop(); _tr; })), v_str_lit(" && "));
}
(*l_res) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_res), (*l_ti)), v_str_lit("_a.t == V_INT && ")), (*l_ti)), v_str_lit("_n.t == V_INT && ")), (*l_ti)), v_str_lit("_s.t == V_INT) {\n"));
(*l_res) = rt_add((*l_res), ({ rt_trace_push("fl_hoist", 4429); Val _tr = c_fl_hoist((*l_vars)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_ivban), v_int(0), "=="))) {
if (rt_truth(rt_cmp((*l_ivkind), v_str_lit("L:"), "=="))) {
(*l_res) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_res), v_str_lit("long long _f_")), (*l_iv)), v_str_lit(" = (")), (*l_ivnul)), v_str_lit(") ? (*l_")), (*l_iv)), v_str_lit(").i : 0;\nint _f_")), (*l_iv)), v_str_lit("_hit = 0;\n"));
}
else {
(*l_res) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_res), v_str_lit("long long _f_")), (*l_iv)), v_str_lit(" = (")), (*l_ivnul)), v_str_lit(") ? g_")), (*l_iv)), v_str_lit(".i : 0;\nint _f_")), (*l_iv)), v_str_lit("_hit = 0;\n"));
}
}
(*l_res) = rt_add((*l_res), v_str_lit("int _fdv = 0;\n"));
(*l_res) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_res), v_str_lit("long long ")), (*l_ti)), v_str_lit("_i = ")), (*l_ti)), v_str_lit("_a.i;\n"));
(*l_res) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_res), v_str_lit("for (; ")), (*l_rcond)), v_str_lit("; ")), (*l_rinc)), v_str_lit(") {\n"));
if (rt_truth(rt_cmp((*l_ivban), v_int(0), "=="))) {
(*l_res) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_res), v_str_lit("_f_")), (*l_iv)), v_str_lit(" = ")), (*l_ti)), v_str_lit("_i; _f_")), (*l_iv)), v_str_lit("_hit = 1;\n"));
}
if (rt_truth(({ Val _or334 = (rt_cmp((*l_ivban), v_int(1), "==")); rt_truth(_or334) ? _or334 : (rt_cmp((*l_hascall), v_int(1), "==")); }))) {
(*l_res) = rt_add(rt_add(rt_add(rt_add((*l_res), (*l_ivacc)), v_str_lit(" = v_int(")), (*l_ti)), v_str_lit("_i);\n"));
}
(*l_res) = rt_add((*l_res), (*l_code));
(*l_res) = rt_add((*l_res), v_str_lit("}\n"));
(*l_res) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_res), v_str_lit("if (_fdv == 0) {\n")), (*l_wb)), v_str_lit("} else {\n")), (*l_cont)), v_str_lit("}\n"));
(*l_res) = rt_add((*l_res), v_str_lit("} else {\n"));
(*l_res) = rt_add((*l_res), (*l_head));
(*l_res) = rt_add(rt_add(rt_add(rt_add((*l_res), (*l_ivacc)), v_str_lit(" = v_int(")), (*l_ti)), v_str_lit("_i);\n"));
(*l_res) = rt_add((*l_res), (*l_body));
(*l_res) = rt_add((*l_res), v_str_lit("}\n}\n"));
return (*l_res);
return v_null();
}
static Val wrap_c_fl_build_ifor(void *env, Val *args) { (void)env; (void)args; return c_fl_build_ifor(args[0], args[1], args[2], args[3]); }
static Fn fob_c_fl_build_ifor = {wrap_c_fl_build_ifor, 0, 0, 4, "fl_build_ifor"};
static Val c_fl_build_irep(Val p0, Val p1) {
Val *l_tag = rt_box_new(p0);
Val *l_body = rt_box_new(p1);
Val *l_code = NULL;
Val *l_vars = NULL;
Val *l_ti = NULL;
Val *l_head = NULL;
Val *l_wb = NULL;
Val *l_cont = NULL;
Val *l_res = NULL;
l_code = rt_box_new(({ rt_trace_push("fl_rw", 4457); Val _tr = c_fl_rw((*l_body), v_str_lit(""), v_str_lit("")); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_code)), v_int(0), "=="))) {
return v_str_lit("");
}
l_vars = rt_box_new(g_grwvs);
l_ti = rt_box_new(rt_add(v_str_lit("_t"), rt_tostr((*l_tag))));
l_head = rt_box_new(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("for (long long "), (*l_ti)), v_str_lit("_i = 0; ")), (*l_ti)), v_str_lit("_i < ")), (*l_ti)), v_str_lit("_n.i; ")), (*l_ti)), v_str_lit("_i++) {\n")));
l_wb = rt_box_new(({ rt_trace_push("fl_writeback", 4463); Val _tr = c_fl_writeback((*l_vars)); rt_trace_pop(); _tr; }));
(*l_code) = ({ rt_trace_push("fl_rep", 4465); Val _tr = c_fl_rep((*l_code), v_str_lit("__FLWB__"), (*l_wb)); rt_trace_pop(); _tr; });
(*l_code) = ({ rt_trace_push("fl_rep", 4466); Val _tr = c_fl_rep((*l_code), v_str_lit("__FLSY__"), ({ rt_trace_push("fl_syncall_of", 4465); Val _tr = c_fl_syncall_of((*l_vars)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_code) = ({ rt_trace_push("fl_rep", 4467); Val _tr = c_fl_rep((*l_code), v_str_lit("__FLRF__"), ({ rt_trace_push("fl_refresh_of", 4466); Val _tr = c_fl_refresh_of((*l_vars)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_code) = ({ rt_trace_push("fl_rep", 4468); Val _tr = c_fl_rep((*l_code), v_str_lit("__FLDP__"), v_str_lit("_fdv = 1; break;")); rt_trace_pop(); _tr; });
l_cont = rt_box_new(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("for (; "), (*l_ti)), v_str_lit("_i < ")), (*l_ti)), v_str_lit("_n.i; ")), (*l_ti)), v_str_lit("_i++) {\n")), (*l_body)), v_str_lit("}\n")));
l_res = rt_box_new(v_str_lit("/* 5.18 整数快循环（repeat 带 if） */\nif ("));
if (rt_truth(rt_cmp(rt_len((*l_vars)), v_int(0), "=="))) {
(*l_res) = rt_add((*l_res), v_str_lit("1 && "));
}
else {
(*l_res) = rt_add(rt_add((*l_res), ({ rt_trace_push("fl_guard", 4473); Val _tr = c_fl_guard((*l_vars)); rt_trace_pop(); _tr; })), v_str_lit(" && "));
}
(*l_res) = rt_add(rt_add((*l_res), (*l_ti)), v_str_lit("_n.t == V_INT) {\n"));
(*l_res) = rt_add((*l_res), ({ rt_trace_push("fl_hoist", 4476); Val _tr = c_fl_hoist((*l_vars)); rt_trace_pop(); _tr; }));
(*l_res) = rt_add((*l_res), v_str_lit("int _fdv = 0;\n"));
(*l_res) = rt_add(rt_add(rt_add((*l_res), v_str_lit("long long ")), (*l_ti)), v_str_lit("_i = 0;\n"));
(*l_res) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_res), v_str_lit("for (; ")), (*l_ti)), v_str_lit("_i < ")), (*l_ti)), v_str_lit("_n.i; ")), (*l_ti)), v_str_lit("_i++) {\n"));
(*l_res) = rt_add((*l_res), (*l_code));
(*l_res) = rt_add((*l_res), v_str_lit("}\n"));
(*l_res) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_res), v_str_lit("if (_fdv == 0) {\n")), (*l_wb)), v_str_lit("} else {\n")), (*l_cont)), v_str_lit("}\n"));
(*l_res) = rt_add((*l_res), v_str_lit("} else {\n"));
(*l_res) = rt_add((*l_res), (*l_head));
(*l_res) = rt_add((*l_res), (*l_body));
(*l_res) = rt_add((*l_res), v_str_lit("}\n}\n"));
return (*l_res);
return v_null();
}
static Val wrap_c_fl_build_irep(void *env, Val *args) { (void)env; (void)args; return c_fl_build_irep(args[0], args[1]); }
static Fn fob_c_fl_build_irep = {wrap_c_fl_build_irep, 0, 0, 2, "fl_build_irep"};
static Val c_fl_build(Val p0, Val p1) {
Val *l_cond = rt_box_new(p0);
Val *l_body = rt_box_new(p1);
Val *l_cd = NULL;
Val *l_vars = NULL;
Val *l_cbr = NULL;
Val *l_prog = NULL;
Val *l_code = NULL;
l_cd = rt_box_new(({ rt_trace_push("fl_cond", 4491); Val _tr = c_fl_cond((*l_cond)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_cd)), v_int(0), "=="))) {
return v_str_lit("");
}
l_vars = rt_box_new(({ rt_trace_push("fl_addvar", 4494); Val _tr = c_fl_addvar(v_str_lit(""), ({ rt_trace_push("list_at", 4493); Val _tr = c_list_at((*l_cd), v_int(1)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; }));
l_cbr = rt_box_new(({ rt_trace_push("list_at", 4495); Val _tr = c_list_at((*l_cd), v_int(2)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(({ rt_trace_push("fl_isvar", 4495); Val _tr = c_fl_isvar((*l_cbr)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
(*l_vars) = ({ rt_trace_push("fl_addvar", 4497); Val _tr = c_fl_addvar((*l_vars), (*l_cbr)); rt_trace_pop(); _tr; });
}
l_prog = rt_box_new(({ rt_trace_push("fl_prog", 4498); Val _tr = c_fl_prog((*l_body)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_prog)), v_int(0), "=="))) {
return v_str_lit("");
}
(*l_vars) = ({ rt_trace_push("fl_prog_vars", 4501); Val _tr = c_fl_prog_vars((*l_prog), (*l_vars)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(({ rt_trace_push("fl_hasC", 4501); Val _tr = c_fl_hasC((*l_body)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
(*l_vars) = ({ rt_trace_push("fl_keepL", 4503); Val _tr = c_fl_keepL((*l_vars)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(rt_len((*l_vars)), v_int(0), "=="))) {
return v_str_lit("");
}
l_code = rt_box_new(rt_add(rt_add(v_str_lit("/* 5.18 整数快循环 */\n{\nif ("), ({ rt_trace_push("fl_guard", 4507); Val _tr = c_fl_guard((*l_vars)); rt_trace_pop(); _tr; })), v_str_lit(") {\n")));
(*l_code) = rt_add((*l_code), ({ rt_trace_push("fl_hoist", 4509); Val _tr = c_fl_hoist((*l_vars)); rt_trace_pop(); _tr; }));
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), v_str_lit("while (")), ({ rt_trace_push("fl_side", 4509); Val _tr = c_fl_side(({ rt_trace_push("list_at", 4509); Val _tr = c_list_at((*l_cd), v_int(1)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; })), v_str_lit(" ")), ({ rt_trace_push("list_at", 4509); Val _tr = c_list_at((*l_cd), v_int(0)); rt_trace_pop(); _tr; })), v_str_lit(" ")), ({ rt_trace_push("fl_side", 4509); Val _tr = c_fl_side(({ rt_trace_push("list_at", 4509); Val _tr = c_list_at((*l_cd), v_int(2)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; })), v_str_lit(") {\n"));
(*l_code) = rt_add((*l_code), ({ rt_trace_push("fl_emit", 4512); Val _tr = c_fl_emit((*l_prog)); rt_trace_pop(); _tr; }));
(*l_code) = rt_add((*l_code), v_str_lit("}\n"));
(*l_code) = rt_add((*l_code), ({ rt_trace_push("fl_writeback", 4514); Val _tr = c_fl_writeback((*l_vars)); rt_trace_pop(); _tr; }));
(*l_code) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_code), v_str_lit("} else {\nwhile (rt_truth(")), (*l_cond)), v_str_lit(")) {\n")), (*l_body)), v_str_lit("}\n}\n}\n"));
return (*l_code);
return v_null();
}
static Val wrap_c_fl_build(void *env, Val *args) { (void)env; (void)args; return c_fl_build(args[0], args[1]); }
static Fn fob_c_fl_build = {wrap_c_fl_build, 0, 0, 2, "fl_build"};
static Val c_gen_block() {
Val *l_sl_mode = NULL;
Val *l_isel = NULL;
if (rt_truth(({ Val _an335 = (rt_cmp(g_gtok, v_str_lit(":"), "==")); rt_truth(_an335) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an335; }))) {
({ rt_trace_push("scan", 4526); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_gbdepth = rt_add(g_gbdepth, v_int(1));
if (rt_truth(({ Val _an336 = (rt_cmp(g_gtok, v_str_lit("{"), "==")); rt_truth(_an336) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an336; }))) {
({ rt_trace_push("scan", 4529); Val _tr = c_scan(); rt_trace_pop(); _tr; });
while (rt_truth(({ Val _an338 = (({ Val _an337 = (rt_cmp(g_gtype, v_int(5), "!=")); rt_truth(_an337) ? (rt_not(g_gfail)) : _an337; })); rt_truth(_an338) ? (rt_not(({ Val _an339 = (rt_cmp(g_gtok, v_str_lit("}"), "==")); rt_truth(_an339) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an339; }))) : _an338; }))) {
if (rt_truth(({ Val _or340 = (rt_cmp(g_gtype, v_int(6), "==")); rt_truth(_or340) ? _or340 : (rt_cmp(g_gtype, v_int(7), "==")); }))) {
({ rt_trace_push("scan", 4532); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
({ rt_trace_push("gen_stmt", 4533); Val _tr = c_gen_stmt(); rt_trace_pop(); _tr; });
}
if (rt_truth(({ Val _an341 = (rt_cmp(g_gtok, v_str_lit("}"), "==")); rt_truth(_an341) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an341; }))) {
({ rt_trace_push("scan", 4535); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_gbdepth = rt_sub(g_gbdepth, v_int(1));
return v_bool(1);
}
l_sl_mode = rt_box_new(v_int(1));
if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
(*l_sl_mode) = v_int(0);
({ rt_trace_push("scan", 4549); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
l_isel = rt_box_new(v_int(0));
while (rt_truth(({ Val _an342 = (rt_cmp(g_gtype, v_int(5), "!=")); rt_truth(_an342) ? (rt_not(g_gfail)) : _an342; }))) {
if (rt_truth(({ Val _an343 = (rt_cmp(g_gtok, v_str_lit("else"), "==")); rt_truth(_an343) ? (rt_cmp(g_gtok_nl, v_int(0), "==")) : _an343; }))) {
break;
}
if (rt_truth(({ Val _an344 = (rt_cmp(g_gtok, v_str_lit("elif"), "==")); rt_truth(_an344) ? (rt_cmp(g_gtok_nl, v_int(0), "==")) : _an344; }))) {
break;
}
if (rt_truth(({ Val _an345 = (rt_cmp(g_gtok, v_str_lit("elseif"), "==")); rt_truth(_an345) ? (rt_cmp(g_gtok_nl, v_int(0), "==")) : _an345; }))) {
break;
}
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
({ rt_trace_push("scan", 4559); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_gbdepth = rt_sub(g_gbdepth, v_int(1));
return v_bool(1);
}
({ rt_trace_push("gen_stmt", 4562); Val _tr = c_gen_stmt(); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _an346 = (rt_cmp((*l_sl_mode), v_int(1), "==")); rt_truth(_an346) ? (rt_cmp(g_gtok_nl, v_int(0), ">")) : _an346; }))) {
(*l_isel) = v_int(0);
if (rt_truth(rt_cmp(g_gtok, v_str_lit("else"), "=="))) {
(*l_isel) = v_int(1);
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("elif"), "=="))) {
(*l_isel) = v_int(1);
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("elseif"), "=="))) {
(*l_isel) = v_int(1);
}
if (rt_truth(rt_cmp((*l_isel), v_int(0), "=="))) {
break;
}
}
}
g_gbdepth = rt_sub(g_gbdepth, v_int(1));
return v_bool(1);
return v_null();
}
static Val wrap_c_gen_block(void *env, Val *args) { (void)env; (void)args; return c_gen_block(); }
static Fn fob_c_gen_block = {wrap_c_gen_block, 0, 0, 0, "gen_block"};
static Val c_gen_block2() {
if (rt_truth(({ Val _an347 = (rt_cmp(g_gtok, v_str_lit("{"), "==")); rt_truth(_an347) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an347; }))) {
({ rt_trace_push("scan", 4579); Val _tr = c_scan(); rt_trace_pop(); _tr; });
while (rt_truth(({ Val _an349 = (({ Val _an348 = (rt_cmp(g_gtype, v_int(5), "!=")); rt_truth(_an348) ? (rt_not(g_gfail)) : _an348; })); rt_truth(_an349) ? (rt_not(({ Val _an350 = (rt_cmp(g_gtok, v_str_lit("}"), "==")); rt_truth(_an350) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an350; }))) : _an349; }))) {
if (rt_truth(({ Val _or351 = (rt_cmp(g_gtype, v_int(6), "==")); rt_truth(_or351) ? _or351 : (rt_cmp(g_gtype, v_int(7), "==")); }))) {
({ rt_trace_push("scan", 4582); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
({ rt_trace_push("gen_stmt", 4583); Val _tr = c_gen_stmt(); rt_trace_pop(); _tr; });
}
if (rt_truth(({ Val _an352 = (rt_cmp(g_gtok, v_str_lit("}"), "==")); rt_truth(_an352) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an352; }))) {
({ rt_trace_push("scan", 4585); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
else {
({ rt_trace_push("gen_block", 4587); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
}
return v_bool(1);
return v_null();
}
static Val wrap_c_gen_block2(void *env, Val *args) { (void)env; (void)args; return c_gen_block2(); }
static Fn fob_c_gen_block2 = {wrap_c_gen_block2, 0, 0, 0, "gen_block2"};
static Val c_mi_kv_get(Val p0, Val p1) {
Val *l_tbl = rt_box_new(p0);
Val *l_k = rt_box_new(p1);
Val *l_p = NULL;
Val *l_s = NULL;
Val *l_e = NULL;
l_p = rt_box_new(rt_strfind((*l_tbl), rt_add(rt_add(v_str_lit("|"), (*l_k)), v_str_lit("=")), v_int(0)));
if (rt_truth(rt_cmp((*l_p), v_int(0), "<"))) {
return v_str_lit("");
}
l_s = rt_box_new(rt_add(rt_add((*l_p), rt_len((*l_k))), v_int(2)));
l_e = rt_box_new(rt_strfind(rt_strcut((*l_tbl), (*l_s), rt_len((*l_tbl))), v_str_lit("|"), v_int(0)));
if (rt_truth(rt_cmp((*l_e), v_int(0), "<"))) {
return v_str_lit("");
}
return rt_strcut((*l_tbl), (*l_s), rt_add((*l_s), (*l_e)));
return v_null();
}
static Val wrap_c_mi_kv_get(void *env, Val *args) { (void)env; (void)args; return c_mi_kv_get(args[0], args[1]); }
static Fn fob_c_mi_kv_get = {wrap_c_mi_kv_get, 0, 0, 2, "mi_kv_get"};
static Val c_mi_cls_has_m(Val p0, Val p1) {
Val *l_cn = rt_box_new(p0);
Val *l_m = rt_box_new(p1);
Val *l_cur = NULL;
Val *l_d = NULL;
Val *l_ms = NULL;
l_cur = rt_box_new((*l_cn));
l_d = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_d), v_int(16), "<"))) {
l_ms = rt_box_new(({ rt_trace_push("mi_kv_get", 4611); Val _tr = c_mi_kv_get(g_gclsm, (*l_cur)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_ms)), v_int(0), ">"))) {
if (rt_truth(({ Val _bo117 = rt_strfind(rt_add(rt_add(v_str_lit(","), (*l_ms)), v_str_lit(",")), rt_add(rt_add(v_str_lit(","), (*l_m)), v_str_lit(",")), v_int(0)); Val _bo118 = v_int(0); rt_cmp(_bo117, _bo118, ">="); }))) {
return v_int(1);
}
}
(*l_cur) = ({ rt_trace_push("mi_kv_get", 4615); Val _tr = c_mi_kv_get(g_gclsb, (*l_cur)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(rt_len((*l_cur)), v_int(0), "=="))) {
return v_int(0);
}
(*l_d) = rt_add((*l_d), v_int(1));
}
return v_int(0);
return v_null();
}
static Val wrap_c_mi_cls_has_m(void *env, Val *args) { (void)env; (void)args; return c_mi_cls_has_m(args[0], args[1]); }
static Fn fob_c_mi_cls_has_m = {wrap_c_mi_cls_has_m, 0, 0, 2, "mi_cls_has_m"};
static Val c_gen_interface() {
Val *l_iname = NULL;
Val *l_ibase = NULL;
Val *l_imeths = NULL;
Val *l_inm = NULL;
Val *l_pd = NULL;
Val *l_mhasb = NULL;
Val *l_bms = NULL;
({ rt_trace_push("scan", 4625); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv353 = g_gname;
Val _pv354 = v_str_lit(": 第");
Val _pv355 = ({ rt_trace_push("mi_line_at", 4626); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv356 = v_str_lit("行: interface 后需要接口名");
rt_print_val(_pv353); rt_print_sep(); rt_print_val(_pv354); rt_print_sep(); rt_print_val(_pv355); rt_print_sep(); rt_print_val(_pv356); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
l_iname = rt_box_new(g_gtok);
({ rt_trace_push("scan", 4632); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_angle", 4633); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
l_ibase = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 4636); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_ibase) = g_gtok;
({ rt_trace_push("scan", 4638); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 4639); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("extends"), "=="))) {
({ rt_trace_push("scan", 4641); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_ibase) = g_gtok;
({ rt_trace_push("scan", 4643); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
({ rt_trace_push("scan", 4645); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtype, v_int(6), "!="))) {
Val _pv357 = g_gname;
Val _pv358 = v_str_lit(": 第");
Val _pv359 = ({ rt_trace_push("mi_line_at", 4646); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv360 = v_str_lit("行: interface 需要缩进块");
rt_print_val(_pv357); rt_print_sep(); rt_print_val(_pv358); rt_print_sep(); rt_print_val(_pv359); rt_print_sep(); rt_print_val(_pv360); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 4651); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_imeths = rt_box_new(v_str_lit(""));
while (rt_truth(({ Val _an362 = (({ Val _an361 = (rt_cmp(g_gtype, v_int(7), "!=")); rt_truth(_an361) ? (rt_cmp(g_gtype, v_int(5), "!=")) : _an361; })); rt_truth(_an362) ? (rt_not(g_gfail)) : _an362; }))) {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("def"), "=="))) {
({ rt_trace_push("scan", 4655); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv363 = g_gname;
Val _pv364 = v_str_lit(": 第");
Val _pv365 = ({ rt_trace_push("mi_line_at", 4656); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv366 = v_str_lit("行: 接口方法名应为标识符");
rt_print_val(_pv363); rt_print_sep(); rt_print_val(_pv364); rt_print_sep(); rt_print_val(_pv365); rt_print_sep(); rt_print_val(_pv366); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
l_inm = rt_box_new(g_gtok);
({ rt_trace_push("scan", 4662); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_angle", 4663); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 4665); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
l_pd = rt_box_new(v_int(0));
while (rt_truth(({ Val _an367 = (rt_cmp(g_gtype, v_int(5), "!=")); rt_truth(_an367) ? (rt_not(g_gfail)) : _an367; }))) {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
(*l_pd) = rt_add((*l_pd), v_int(1));
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "=="))) {
if (rt_truth(rt_cmp((*l_pd), v_int(0), "=="))) {
break;
}
(*l_pd) = rt_sub((*l_pd), v_int(1));
}
({ rt_trace_push("scan", 4674); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
({ rt_trace_push("expect_op", 4675); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_ret", 4678); Val _tr = c_mi_skip_ret(); rt_trace_pop(); _tr; });
l_mhasb = rt_box_new(v_int(0));
(*l_mhasb) = v_int(0);
if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
(*l_mhasb) = v_int(1);
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("{"), "=="))) {
(*l_mhasb) = v_int(1);
}
if (rt_truth(rt_cmp((*l_mhasb), v_int(1), "=="))) {
Val _pv368 = g_gname;
Val _pv369 = v_str_lit(": 第");
Val _pv370 = ({ rt_trace_push("mi_line_at", 4685); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv371 = v_str_lit("行: interface");
Val _pv372 = (*l_iname);
Val _pv373 = v_str_lit("的");
Val _pv374 = (*l_inm);
Val _pv375 = v_str_lit("不能带实现；接口成员只写签名");
rt_print_val(_pv368); rt_print_sep(); rt_print_val(_pv369); rt_print_sep(); rt_print_val(_pv370); rt_print_sep(); rt_print_val(_pv371); rt_print_sep(); rt_print_val(_pv372); rt_print_sep(); rt_print_val(_pv373); rt_print_sep(); rt_print_val(_pv374); rt_print_sep(); rt_print_val(_pv375); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
(*l_imeths) = rt_add(rt_add((*l_imeths), (*l_inm)), v_str_lit(","));
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("var"), "=="))) {
Val _pv376 = g_gname;
Val _pv377 = v_str_lit(": 第");
Val _pv378 = ({ rt_trace_push("mi_line_at", 4692); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv379 = v_str_lit("行: interface");
Val _pv380 = (*l_iname);
Val _pv381 = v_str_lit("不能有字段；接口只声明方法签名");
rt_print_val(_pv376); rt_print_sep(); rt_print_val(_pv377); rt_print_sep(); rt_print_val(_pv378); rt_print_sep(); rt_print_val(_pv379); rt_print_sep(); rt_print_val(_pv380); rt_print_sep(); rt_print_val(_pv381); rt_print_nl();
}
else {
Val _pv382 = g_gname;
Val _pv383 = v_str_lit(": 第");
Val _pv384 = ({ rt_trace_push("mi_line_at", 4694); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv385 = v_str_lit("行: interface 体内只允许方法签名 def，遇到 [");
Val _pv386 = g_gtok;
Val _pv387 = v_str_lit("]");
rt_print_val(_pv382); rt_print_sep(); rt_print_val(_pv383); rt_print_sep(); rt_print_val(_pv384); rt_print_sep(); rt_print_val(_pv385); rt_print_sep(); rt_print_val(_pv386); rt_print_sep(); rt_print_val(_pv387); rt_print_nl();
}
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
}
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
({ rt_trace_push("scan", 4701); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
l_bms = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(rt_len((*l_ibase)), v_int(0), ">"))) {
(*l_bms) = ({ rt_trace_push("mi_kv_get", 4704); Val _tr = c_mi_kv_get(g_gifm, (*l_ibase)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(rt_len((*l_bms)), v_int(0), "=="))) {
Val _pv388 = g_gname;
Val _pv389 = v_str_lit(": 第");
Val _pv390 = ({ rt_trace_push("mi_line_at", 4705); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv391 = v_str_lit("行: interface");
Val _pv392 = (*l_iname);
Val _pv393 = v_str_lit("继承的");
Val _pv394 = (*l_ibase);
Val _pv395 = v_str_lit("不是已声明的 interface");
rt_print_val(_pv388); rt_print_sep(); rt_print_val(_pv389); rt_print_sep(); rt_print_val(_pv390); rt_print_sep(); rt_print_val(_pv391); rt_print_sep(); rt_print_val(_pv392); rt_print_sep(); rt_print_val(_pv393); rt_print_sep(); rt_print_val(_pv394); rt_print_sep(); rt_print_val(_pv395); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
(*l_bms) = rt_add((*l_bms), v_str_lit(","));
}
g_gifm = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_gifm, v_str_lit("|")), (*l_iname)), v_str_lit("=")), (*l_bms)), (*l_imeths)), v_str_lit("|"));
g_gifs = rt_add(rt_add(rt_add(g_gifs, v_str_lit("|")), (*l_iname)), v_str_lit("|"));
return v_bool(1);
return v_null();
}
static Val wrap_c_gen_interface(void *env, Val *args) { (void)env; (void)args; return c_gen_interface(); }
static Fn fob_c_gen_interface = {wrap_c_gen_interface, 0, 0, 0, "gen_interface"};
static Val c_mi_is_declared(Val p0) {
Val *l_name = rt_box_new(p0);
if (rt_truth(({ Val _bo119 = rt_list_has(g_gvars, (*l_name)); Val _bo120 = v_int(1); rt_cmp(_bo119, _bo120, "=="); }))) {
return v_int(1);
}
if (rt_truth(({ Val _bo121 = rt_list_has(g_glocals, (*l_name)); Val _bo122 = v_int(1); rt_cmp(_bo121, _bo122, "=="); }))) {
return v_int(1);
}
if (rt_truth(({ Val _bo123 = rt_list_has(g_gdeclared, (*l_name)); Val _bo124 = v_int(1); rt_cmp(_bo123, _bo124, "=="); }))) {
return v_int(1);
}
return v_int(0);
return v_null();
}
static Val wrap_c_mi_is_declared(void *env, Val *args) { (void)env; (void)args; return c_mi_is_declared(args[0]); }
static Fn fob_c_mi_is_declared = {wrap_c_mi_is_declared, 0, 0, 1, "mi_is_declared"};
static Val c_ann_is_float(Val p0) {
Val *l_name = rt_box_new(p0);
if (rt_truth(rt_cmp(rt_len((*l_name)), v_int(0), "=="))) {
return v_bool(0);
}
if (rt_truth(({ Val _bo125 = rt_strfind(g_ganns, rt_add(rt_add(v_str_lit("|"), (*l_name)), v_str_lit(":float|")), v_int(0)); Val _bo126 = v_int(0); rt_cmp(_bo125, _bo126, ">="); }))) {
return v_bool(1);
}
return v_bool(0);
return v_null();
}
static Val wrap_c_ann_is_float(void *env, Val *args) { (void)env; (void)args; return c_ann_is_float(args[0]); }
static Fn fob_c_ann_is_float = {wrap_c_ann_is_float, 0, 0, 1, "ann_is_float"};
static Val c_gen_stmt() {
Val *l_t = NULL;
Val *l_name = NULL;
Val *l_skipg = NULL;
Val *l_val = NULL;
Val *l_ann = NULL;
Val *l_sidx = NULL;
Val *l_sval = NULL;
Val *l_sexpr = NULL;
Val *l_prop = NULL;
Val *l_pval = NULL;
Val *l_oexpr = NULL;
Val *l_narg = NULL;
Val *l_pcode = NULL;
Val *l_e = NULL;
Val *l_pv = NULL;
Val *l_wcode = NULL;
Val *l_we = NULL;
Val *l_wv = NULL;
Val *l_ename = NULL;
Val *l_ebrace = NULL;
Val *l_edefault = NULL;
Val *l_ecount = NULL;
Val *l_emem = NULL;
Val *l_ev = NULL;
Val *l_eneg = NULL;
Val *l_evname = NULL;
Val *l_stname = NULL;
Val *l_sbrace = NULL;
Val *l_sfiedefs = NULL;
Val *l_sinit = NULL;
Val *l_snf = NULL;
Val *l_sfname = NULL;
Val *l_sfval = NULL;
Val *l_sfg = NULL;
Val *l_sfip = NULL;
Val *l_clsname = NULL;
Val *l_basename = NULL;
Val *l_impls = NULL;
Val *l_mtlist = NULL;
Val *l_fiedefs = NULL;
Val *l_clsmeths = NULL;
Val *l_clsmabs = NULL;
Val *l_mhasb = NULL;
Val *l_mname = NULL;
Val *l_mplocals = NULL;
Val *l_nparam = NULL;
Val *l_pname = NULL;
Val *l_mdeclpos = NULL;
Val *l_mdecls = NULL;
Val *l_fname2 = NULL;
Val *l_fval = NULL;
Val *l_cfg = NULL;
Val *l_ichk = NULL;
Val *l_bp = NULL;
Val *l_ifn = NULL;
Val *l_ims = NULL;
Val *l_bp2 = NULL;
Val *l_mn = NULL;
Val *l_fip = NULL;
Val *l_cfn = NULL;
Val *l_cparams = NULL;
Val *l_cplist = NULL;
Val *l_cnp = NULL;
Val *l_outer_locals = NULL;
Val *l_outer_decl = NULL;
Val *l_cp = NULL;
Val *l_caps = NULL;
Val *l_capn = NULL;
Val *l_cname = NULL;
Val *l_saved_funcs = NULL;
Val *l_saved_caps = NULL;
Val *l_saved_method = NULL;
Val *l_ci = NULL;
Val *l_ccur = NULL;
Val *l_k = NULL;
Val *l_pi = NULL;
Val *l_cdeclpos = NULL;
Val *l_saved_exprd = NULL;
Val *l_saved_exprpos = NULL;
Val *l_saved_bdepth = NULL;
Val *l_cdecls = NULL;
Val *l_nlname = NULL;
Val *l_nlval = NULL;
Val *l_glname = NULL;
Val *l_glval = NULL;
Val *l_fname = NULL;
Val *l_params = NULL;
Val *l_fplist = NULL;
Val *l_fbi = NULL;
Val *l_saved_decl = NULL;
Val *l_fdeclpos = NULL;
Val *l_fdecls = NULL;
Val *l_argrefs = NULL;
Val *l_ai = NULL;
Val *l_cond = NULL;
Val *l_c2 = NULL;
Val *l_c3 = NULL;
Val *l_wmark = NULL;
Val *l_wfun = NULL;
Val *l_wbody = NULL;
Val *l_wfast = NULL;
Val *l_rw = NULL;
Val *l_iv = NULL;
Val *l_ite = NULL;
Val *l_is_range = NULL;
Val *l_r_a = NULL;
Val *l_r_step = NULL;
Val *l_tag = NULL;
Val *l_fmark = NULL;
Val *l_fbody = NULL;
Val *l_ffast = NULL;
Val *l_rn = NULL;
Val *l_rmark = NULL;
Val *l_rbody = NULL;
Val *l_rfast = NULL;
Val *l_sw_ind = NULL;
Val *l_msub = NULL;
Val *l_mbrace = NULL;
Val *l_cbind = NULL;
Val *l_cval = NULL;
Val *l_ctype = NULL;
Val *l_cmem = NULL;
Val *l_wexpr = NULL;
Val *l_wn = NULL;
Val *l_hadc = NULL;
Val *l_hadwild = NULL;
Val *l_cvar = NULL;
Val *l_emsg = NULL;
Val *l_cdummy = NULL;
Val *l_acond = NULL;
Val *l_uline = NULL;
Val *l_ustep = NULL;
Val *l_e0 = NULL;
Val *l_cop = NULL;
Val *l_ak = NULL;
Val *l_an = NULL;
Val *l_ar = NULL;
Val *l_ab = NULL;
Val *l_ap = NULL;
Val *l_opfn = NULL;
Val *l_curp = NULL;
l_t = rt_box_new(g_gtok);
g_gpdepth = v_int(0);
g_gexprd = v_int(0);
if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
Val _pv396 = g_gname;
Val _pv397 = v_str_lit(": 第");
Val _pv398 = ({ rt_trace_push("mi_line_at", 4748); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv399 = v_str_lit("行: 意外的缩进开始 pos=");
Val _pv400 = g_gpos;
Val _pv401 = v_str_lit(" tok=[");
Val _pv402 = g_gtok;
Val _pv403 = v_str_lit("] type=");
Val _pv404 = g_gtype;
Val _pv405 = v_str_lit(" ind=");
Val _pv406 = g_gindstack;
rt_print_val(_pv396); rt_print_sep(); rt_print_val(_pv397); rt_print_sep(); rt_print_val(_pv398); rt_print_sep(); rt_print_val(_pv399); rt_print_sep(); rt_print_val(_pv400); rt_print_sep(); rt_print_val(_pv401); rt_print_sep(); rt_print_val(_pv402); rt_print_sep(); rt_print_val(_pv403); rt_print_sep(); rt_print_val(_pv404); rt_print_sep(); rt_print_val(_pv405); rt_print_sep(); rt_print_val(_pv406); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
Val _pv407 = g_gname;
Val _pv408 = v_str_lit(": 第");
Val _pv409 = ({ rt_trace_push("mi_line_at", 4752); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv410 = v_str_lit("行: 意外的缩进结束 pos=");
Val _pv411 = g_gpos;
Val _pv412 = v_str_lit(" tok=[");
Val _pv413 = g_gtok;
Val _pv414 = v_str_lit("] type=");
Val _pv415 = g_gtype;
rt_print_val(_pv407); rt_print_sep(); rt_print_val(_pv408); rt_print_sep(); rt_print_val(_pv409); rt_print_sep(); rt_print_val(_pv410); rt_print_sep(); rt_print_val(_pv411); rt_print_sep(); rt_print_val(_pv412); rt_print_sep(); rt_print_val(_pv413); rt_print_sep(); rt_print_val(_pv414); rt_print_sep(); rt_print_val(_pv415); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(({ Val _or417 = (({ Val _or416 = (rt_cmp((*l_t), v_str_lit("export"), "==")); rt_truth(_or416) ? _or416 : (rt_cmp((*l_t), v_str_lit("pub"), "==")); })); rt_truth(_or417) ? _or417 : (rt_cmp((*l_t), v_str_lit("public"), "==")); }))) {
({ rt_trace_push("scan", 4758); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return ({ rt_trace_push("gen_stmt", 4759); Val _tr = c_gen_stmt(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("asm"), "=="))) {
({ rt_trace_push("scan", 4761); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return ({ rt_trace_push("gen_asm", 4764); Val _tr = c_gen_asm(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp((*l_t), v_str_lit(";"), "=="))) {
({ rt_trace_push("scan", 4766); Val _tr = c_scan(); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("async"), "=="))) {
Val _pv418 = g_gname;
Val _pv419 = v_str_lit(": 第");
Val _pv420 = ({ rt_trace_push("mi_line_at", 4771); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv421 = v_str_lit("行: async 尚未实现（v3.x 计划）；不再静默接受或执行 [E2001]");
rt_print_val(_pv418); rt_print_sep(); rt_print_val(_pv419); rt_print_sep(); rt_print_val(_pv420); rt_print_sep(); rt_print_val(_pv421); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("await"), "=="))) {
Val _pv422 = g_gname;
Val _pv423 = v_str_lit(": 第");
Val _pv424 = ({ rt_trace_push("mi_line_at", 4776); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv425 = v_str_lit("行: await 尚未实现（v3.x 计划）；不再静默接受或执行 [E2001]");
rt_print_val(_pv422); rt_print_sep(); rt_print_val(_pv423); rt_print_sep(); rt_print_val(_pv424); rt_print_sep(); rt_print_val(_pv425); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(({ Val _or427 = (({ Val _or426 = (rt_cmp((*l_t), v_str_lit("const"), "==")); rt_truth(_or426) ? _or426 : (rt_cmp((*l_t), v_str_lit("static"), "==")); })); rt_truth(_or427) ? _or427 : (rt_cmp((*l_t), v_str_lit("readonly"), "==")); }))) {
({ rt_trace_push("scan", 4789); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_name = rt_box_new(g_gtok);
({ rt_trace_push("scan", 4791); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _an428 = (rt_cmp(g_gtok, v_str_lit(":"), "==")); rt_truth(_an428) ? (rt_not(g_gprev_nl)) : _an428; }))) {
l_skipg = rt_box_new(v_int(0));
while (rt_truth(({ Val _an432 = (({ Val _an431 = (({ Val _an430 = (({ Val _an429 = (rt_cmp(g_gtok, v_str_lit("="), "!=")); rt_truth(_an429) ? (rt_not(g_gprev_nl)) : _an429; })); rt_truth(_an430) ? (rt_cmp(g_gtype, v_int(7), "!=")) : _an430; })); rt_truth(_an431) ? (rt_cmp(g_gtype, v_int(5), "!=")) : _an431; })); rt_truth(_an432) ? (rt_cmp((*l_skipg), v_int(16), "<")) : _an432; }))) {
({ rt_trace_push("scan", 4795); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_skipg) = rt_add((*l_skipg), v_int(1));
}
}
l_val = rt_box_new(v_str_lit("v_null()"));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
({ rt_trace_push("scan", 4799); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_val) = ({ rt_trace_push("parse_expr", 4800); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
g_gconsts = rt_add(rt_add(g_gconsts, (*l_name)), v_str_lit("|"));
if (rt_truth(g_ginfunc)) {
g_glocals = rt_add(rt_add(g_glocals, (*l_name)), v_str_lit("|"));
g_gdeclared = rt_add(rt_add(g_gdeclared, (*l_name)), v_str_lit("|"));
({ rt_trace_push("out", 4805); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("l_"), (*l_name)), v_str_lit(" = rt_box_new(")), (*l_val)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("add_var", 4807); Val _tr = c_add_var((*l_name)); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 4808); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_name)), v_str_lit(" = ")), (*l_val)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("var"), "=="))) {
({ rt_trace_push("scan", 4811); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_name = rt_box_new(g_gtok);
({ rt_trace_push("scan", 4817); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_ann = rt_box_new(v_str_lit(""));
if (rt_truth(({ Val _an433 = (rt_cmp(g_gtok, v_str_lit(":"), "==")); rt_truth(_an433) ? (rt_not(g_gprev_nl)) : _an433; }))) {
({ rt_trace_push("scan", 4820); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_skipg = rt_box_new(v_int(0));
while (rt_truth(({ Val _an437 = (({ Val _an436 = (({ Val _an435 = (({ Val _an434 = (rt_cmp(g_gtok, v_str_lit("="), "!=")); rt_truth(_an434) ? (rt_not(g_gprev_nl)) : _an434; })); rt_truth(_an435) ? (rt_cmp(g_gtype, v_int(7), "!=")) : _an435; })); rt_truth(_an436) ? (rt_cmp(g_gtype, v_int(5), "!=")) : _an436; })); rt_truth(_an437) ? (rt_cmp((*l_skipg), v_int(16), "<")) : _an437; }))) {
(*l_ann) = rt_add((*l_ann), g_gtok);
({ rt_trace_push("scan", 4824); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_skipg) = rt_add((*l_skipg), v_int(1));
}
}
l_val = rt_box_new(v_str_lit("v_null()"));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
({ rt_trace_push("scan", 4828); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_val) = ({ rt_trace_push("parse_expr", 4829); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp((*l_ann), v_str_lit("float"), "=="))) {
g_ganns = rt_add(rt_add(g_ganns, (*l_name)), v_str_lit(":float|"));
(*l_val) = rt_add(rt_add(v_str_lit("v_float(rt_num("), (*l_val)), v_str_lit("))"));
}
if (rt_truth(rt_cmp((*l_ann), v_str_lit("int"), "=="))) {
if (rt_truth(({ Val _bo127 = rt_strfind((*l_val), v_str_lit("v_float"), v_int(0)); Val _bo128 = v_int(0); rt_cmp(_bo127, _bo128, ">="); }))) {
Val _pv438 = g_gname;
Val _pv439 = v_str_lit(": 第");
Val _pv440 = ({ rt_trace_push("mi_line_at", 4837); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv441 = v_str_lit("行: 变量 ");
Val _pv442 = (*l_name);
Val _pv443 = v_str_lit(" 标注为 int，但初值是小数");
rt_print_val(_pv438); rt_print_sep(); rt_print_val(_pv439); rt_print_sep(); rt_print_val(_pv440); rt_print_sep(); rt_print_val(_pv441); rt_print_sep(); rt_print_val(_pv442); rt_print_sep(); rt_print_val(_pv443); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
}
if (rt_truth(rt_cmp((*l_ann), v_str_lit("str"), "=="))) {
if (rt_truth(({ Val _bo129 = rt_strfind((*l_val), v_str_lit("v_int"), v_int(0)); Val _bo130 = v_int(0); rt_cmp(_bo129, _bo130, ">="); }))) {
Val _pv444 = g_gname;
Val _pv445 = v_str_lit(": 第");
Val _pv446 = ({ rt_trace_push("mi_line_at", 4842); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv447 = v_str_lit("行: 变量 ");
Val _pv448 = (*l_name);
Val _pv449 = v_str_lit(" 标注为 str，但初值是数字");
rt_print_val(_pv444); rt_print_sep(); rt_print_val(_pv445); rt_print_sep(); rt_print_val(_pv446); rt_print_sep(); rt_print_val(_pv447); rt_print_sep(); rt_print_val(_pv448); rt_print_sep(); rt_print_val(_pv449); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(({ Val _bo131 = rt_strfind((*l_val), v_str_lit("v_float"), v_int(0)); Val _bo132 = v_int(0); rt_cmp(_bo131, _bo132, ">="); }))) {
Val _pv450 = g_gname;
Val _pv451 = v_str_lit(": 第");
Val _pv452 = ({ rt_trace_push("mi_line_at", 4846); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv453 = v_str_lit("行: 变量 ");
Val _pv454 = (*l_name);
Val _pv455 = v_str_lit(" 标注为 str，但初值是数字");
rt_print_val(_pv450); rt_print_sep(); rt_print_val(_pv451); rt_print_sep(); rt_print_val(_pv452); rt_print_sep(); rt_print_val(_pv453); rt_print_sep(); rt_print_val(_pv454); rt_print_sep(); rt_print_val(_pv455); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
}
if (rt_truth(g_ginfunc)) {
g_glocals = rt_add(rt_add(g_glocals, (*l_name)), v_str_lit("|"));
g_gdeclared = rt_add(rt_add(g_gdeclared, (*l_name)), v_str_lit("|"));
({ rt_trace_push("out", 4853); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("l_"), (*l_name)), v_str_lit(" = rt_box_new(")), (*l_val)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("add_var", 4855); Val _tr = c_add_var((*l_name)); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 4856); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_name)), v_str_lit(" = ")), (*l_val)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("set"), "=="))) {
({ rt_trace_push("scan", 4859); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_name = rt_box_new(g_gtok);
({ rt_trace_push("scan", 4861); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("["), "=="))) {
({ rt_trace_push("scan", 4864); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_sidx = rt_box_new(({ rt_trace_push("parse_expr", 4865); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
({ rt_trace_push("expect_op", 4866); Val _tr = c_expect_op(v_str_lit("]")); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 4867); Val _tr = c_expect_op(v_str_lit("=")); rt_trace_pop(); _tr; });
l_sval = rt_box_new(({ rt_trace_push("parse_expr", 4868); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
l_sexpr = rt_box_new(v_str_lit(""));
if (rt_truth(({ Val _or456 = (rt_cmp((*l_name), v_str_lit("self"), "==")); rt_truth(_or456) ? _or456 : (rt_cmp((*l_name), v_str_lit("this"), "==")); }))) {
(*l_sexpr) = v_str_lit("self");
}
else {
(*l_sexpr) = ({ rt_trace_push("lv_ref", 4873); Val _tr = c_lv_ref((*l_name)); rt_trace_pop(); _tr; });
}
({ rt_trace_push("out", 4874); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_arr_set("), (*l_sexpr)), v_str_lit(", ")), (*l_sidx)), v_str_lit(", ")), (*l_sval)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("."), "=="))) {
({ rt_trace_push("scan", 4878); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_prop = rt_box_new(g_gtok);
({ rt_trace_push("scan", 4880); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 4881); Val _tr = c_expect_op(v_str_lit("=")); rt_trace_pop(); _tr; });
l_pval = rt_box_new(({ rt_trace_push("parse_expr", 4882); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
l_oexpr = rt_box_new(v_str_lit(""));
if (rt_truth(({ Val _or457 = (rt_cmp((*l_name), v_str_lit("self"), "==")); rt_truth(_or457) ? _or457 : (rt_cmp((*l_name), v_str_lit("this"), "==")); }))) {
(*l_oexpr) = v_str_lit("self");
({ rt_trace_push("out", 4886); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_objset("), (*l_oexpr)), v_str_lit(", \"")), (*l_prop)), v_str_lit("\", ")), (*l_pval)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
(*l_oexpr) = ({ rt_trace_push("lv_ref", 4890); Val _tr = c_lv_ref((*l_name)); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 4891); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_setattr("), (*l_oexpr)), v_str_lit(", \"")), (*l_prop)), v_str_lit("\", ")), (*l_pval)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "!="))) {
Val _pv458 = g_gname;
Val _pv459 = v_str_lit(": 第");
Val _pv460 = ({ rt_trace_push("mi_line_at", 4893); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv461 = v_str_lit("行: set 缺 =");
rt_print_val(_pv458); rt_print_sep(); rt_print_val(_pv459); rt_print_sep(); rt_print_val(_pv460); rt_print_sep(); rt_print_val(_pv461); rt_print_nl();
rt_exit(v_int(1));
}
if (rt_truth(({ Val _bo133 = rt_list_has(g_gconsts, (*l_name)); Val _bo134 = v_int(1); rt_cmp(_bo133, _bo134, "=="); }))) {
Val _pv462 = g_gname;
Val _pv463 = v_str_lit(": 第");
Val _pv464 = ({ rt_trace_push("mi_line_at", 4898); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv465 = v_str_lit("行: 常量 ");
Val _pv466 = (*l_name);
Val _pv467 = v_str_lit(" 不可修改（const 声明后只能读）");
rt_print_val(_pv462); rt_print_sep(); rt_print_val(_pv463); rt_print_sep(); rt_print_val(_pv464); rt_print_sep(); rt_print_val(_pv465); rt_print_sep(); rt_print_val(_pv466); rt_print_sep(); rt_print_val(_pv467); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("mi_is_declared", 4904); Val _tr = c_mi_is_declared((*l_name)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
Val _pv468 = g_gname;
Val _pv469 = v_str_lit(": 第");
Val _pv470 = ({ rt_trace_push("mi_line_at", 4905); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv471 = v_str_lit("行: 变量");
Val _pv472 = (*l_name);
Val _pv473 = v_str_lit("未声明；首次赋值请写 var");
Val _pv474 = (*l_name);
Val _pv475 = v_str_lit("= ...");
rt_print_val(_pv468); rt_print_sep(); rt_print_val(_pv469); rt_print_sep(); rt_print_val(_pv470); rt_print_sep(); rt_print_val(_pv471); rt_print_sep(); rt_print_val(_pv472); rt_print_sep(); rt_print_val(_pv473); rt_print_sep(); rt_print_val(_pv474); rt_print_sep(); rt_print_val(_pv475); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 4910); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_val = rt_box_new(({ rt_trace_push("parse_expr", 4913); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
if (rt_truth(({ rt_trace_push("ann_is_float", 4914); Val _tr = c_ann_is_float((*l_name)); rt_trace_pop(); _tr; }))) {
(*l_val) = rt_add(rt_add(v_str_lit("v_float(rt_num("), (*l_val)), v_str_lit("))"));
}
({ rt_trace_push("out", 4916); Val _tr = c_out(rt_add(rt_add(rt_add(({ rt_trace_push("lv_ref", 4915); Val _tr = c_lv_ref((*l_name)); rt_trace_pop(); _tr; }), v_str_lit(" = ")), (*l_val)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
}
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("print"), "=="))) {
({ rt_trace_push("scan", 4919); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 4920); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
l_narg = rt_box_new(v_int(0));
l_pcode = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
while (rt_truth(v_int(1))) {
l_e = rt_box_new(({ rt_trace_push("parse_expr", 4928); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_gtmp = rt_add(g_gtmp, v_int(1));
l_pv = rt_box_new(rt_add(v_str_lit("_pv"), rt_tostr(g_gtmp)));
({ rt_trace_push("out", 4931); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val "), (*l_pv)), v_str_lit(" = ")), (*l_e)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp((*l_narg), v_int(0), ">"))) {
(*l_pcode) = rt_add((*l_pcode), v_str_lit("rt_print_sep(); "));
}
(*l_pcode) = rt_add(rt_add(rt_add((*l_pcode), v_str_lit("rt_print_val(")), (*l_pv)), v_str_lit("); "));
(*l_narg) = rt_add((*l_narg), v_int(1));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 4937); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
({ rt_trace_push("expect_op", 4940); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 4941); Val _tr = c_out(rt_add((*l_pcode), v_str_lit("rt_print_nl();\n"))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("write"), "=="))) {
({ rt_trace_push("scan", 4946); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 4947); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
l_wcode = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
while (rt_truth(v_int(1))) {
l_we = rt_box_new(({ rt_trace_push("parse_expr", 4951); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_gtmp = rt_add(g_gtmp, v_int(1));
l_wv = rt_box_new(rt_add(v_str_lit("_pw"), rt_tostr(g_gtmp)));
({ rt_trace_push("out", 4954); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val "), (*l_wv)), v_str_lit(" = ")), (*l_we)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
(*l_wcode) = rt_add(rt_add(rt_add((*l_wcode), v_str_lit("rt_write_val(")), (*l_wv)), v_str_lit("); "));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 4957); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
({ rt_trace_push("expect_op", 4960); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 4961); Val _tr = c_out(rt_add((*l_wcode), v_str_lit("\n"))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("enum"), "=="))) {
({ rt_trace_push("scan", 4966); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_ename = rt_box_new(g_gtok);
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv476 = g_gname;
Val _pv477 = v_str_lit(": 第");
Val _pv478 = ({ rt_trace_push("mi_line_at", 4968); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv479 = v_str_lit("行: enum 后需要类型名");
rt_print_val(_pv476); rt_print_sep(); rt_print_val(_pv477); rt_print_sep(); rt_print_val(_pv478); rt_print_sep(); rt_print_val(_pv479); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 4972); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
({ rt_trace_push("scan", 4974); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
l_ebrace = rt_box_new(v_bool(0));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("{"), "=="))) {
(*l_ebrace) = v_bool(1);
({ rt_trace_push("scan", 4978); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
({ rt_trace_push("scan", 4980); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
Val _pv480 = g_gname;
Val _pv481 = v_str_lit(": 第");
Val _pv482 = ({ rt_trace_push("mi_line_at", 4981); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv483 = v_str_lit("行: enum 需要缩进块或大括号块");
rt_print_val(_pv480); rt_print_sep(); rt_print_val(_pv481); rt_print_sep(); rt_print_val(_pv482); rt_print_sep(); rt_print_val(_pv483); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
l_edefault = rt_box_new(v_int(0));
l_ecount = rt_box_new(v_int(0));
while (rt_truth(rt_not(g_gfail))) {
if (rt_truth(({ Val _an484 = ((*l_ebrace)); rt_truth(_an484) ? (rt_cmp(g_gtok, v_str_lit("}"), "==")) : _an484; }))) {
break;
}
if (rt_truth(({ Val _an485 = (rt_not((*l_ebrace))); rt_truth(_an485) ? (({ Val _or486 = (rt_cmp(g_gtype, v_int(7), "==")); rt_truth(_or486) ? _or486 : (rt_cmp(g_gtype, v_int(5), "==")); })) : _an485; }))) {
break;
}
if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
({ rt_trace_push("scan", 4993); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
if (rt_truth(({ Val _or487 = (rt_cmp(g_gtok, v_str_lit(","), "==")); rt_truth(_or487) ? _or487 : (rt_cmp(g_gtok, v_str_lit(";"), "==")); }))) {
({ rt_trace_push("scan", 4996); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv488 = g_gname;
Val _pv489 = v_str_lit(": 第");
Val _pv490 = ({ rt_trace_push("mi_line_at", 4998); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv491 = v_str_lit("行: enum 成员名应为标识符");
rt_print_val(_pv488); rt_print_sep(); rt_print_val(_pv489); rt_print_sep(); rt_print_val(_pv490); rt_print_sep(); rt_print_val(_pv491); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
l_emem = rt_box_new(g_gtok);
({ rt_trace_push("scan", 5003); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_ev = rt_box_new((*l_edefault));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
({ rt_trace_push("scan", 5006); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_eneg = rt_box_new(v_bool(0));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("-"), "=="))) {
(*l_eneg) = v_bool(1);
({ rt_trace_push("scan", 5010); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtype, v_int(2), "!="))) {
Val _pv492 = g_gname;
Val _pv493 = v_str_lit(": 第");
Val _pv494 = ({ rt_trace_push("mi_line_at", 5011); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv495 = v_str_lit("行: enum 成员值必须是整数字面量");
rt_print_val(_pv492); rt_print_sep(); rt_print_val(_pv493); rt_print_sep(); rt_print_val(_pv494); rt_print_sep(); rt_print_val(_pv495); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
(*l_ev) = rt_to_num(g_gtok);
if (rt_truth((*l_eneg))) {
(*l_ev) = rt_sub(v_int(0), (*l_ev));
}
({ rt_trace_push("scan", 5018); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
l_evname = rt_box_new(rt_add(rt_add(rt_add(v_str_lit("__enum_"), (*l_ename)), v_str_lit("_")), (*l_emem)));
if (rt_truth(g_ginfunc)) {
g_glocals = rt_add(rt_add(g_glocals, (*l_evname)), v_str_lit("|"));
if (rt_truth(({ Val _bo135 = rt_list_has(g_gdeclared, (*l_evname)); Val _bo136 = v_int(0); rt_cmp(_bo135, _bo136, "=="); }))) {
g_gdeclared = rt_add(rt_add(g_gdeclared, (*l_evname)), v_str_lit("|"));
}
({ rt_trace_push("out", 5024); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("l_"), (*l_evname)), v_str_lit(" = rt_box_new(v_int(")), rt_tostr((*l_ev))), v_str_lit("));\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("add_var", 5026); Val _tr = c_add_var((*l_evname)); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5027); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_evname)), v_str_lit(" = v_int(")), rt_tostr((*l_ev))), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
(*l_edefault) = rt_add((*l_ev), v_int(1));
(*l_ecount) = rt_add((*l_ecount), v_int(1));
}
}
}
if (rt_truth(rt_cmp((*l_ecount), v_int(0), "=="))) {
Val _pv496 = g_gname;
Val _pv497 = v_str_lit(": 第");
Val _pv498 = ({ rt_trace_push("mi_line_at", 5030); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv499 = v_str_lit("行: enum 至少需要一个成员");
rt_print_val(_pv496); rt_print_sep(); rt_print_val(_pv497); rt_print_sep(); rt_print_val(_pv498); rt_print_sep(); rt_print_val(_pv499); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
g_genum_types = rt_add(rt_add(g_genum_types, (*l_ename)), v_str_lit("|"));
if (rt_truth((*l_ebrace))) {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("}"), "!="))) {
Val _pv500 = g_gname;
Val _pv501 = v_str_lit(": 第");
Val _pv502 = ({ rt_trace_push("mi_line_at", 5036); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv503 = v_str_lit("行: enum 缺少 } 闭合");
rt_print_val(_pv500); rt_print_sep(); rt_print_val(_pv501); rt_print_sep(); rt_print_val(_pv502); rt_print_sep(); rt_print_val(_pv503); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5040); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("struct"), "=="))) {
({ rt_trace_push("scan", 5045); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_stname = rt_box_new(g_gtok);
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv504 = g_gname;
Val _pv505 = v_str_lit(": 第");
Val _pv506 = ({ rt_trace_push("mi_line_at", 5047); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv507 = v_str_lit("行: struct 后需要结构体名");
rt_print_val(_pv504); rt_print_sep(); rt_print_val(_pv505); rt_print_sep(); rt_print_val(_pv506); rt_print_sep(); rt_print_val(_pv507); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5051); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_sbrace = rt_box_new(v_bool(0));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
({ rt_trace_push("scan", 5055); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("{"), "=="))) {
(*l_sbrace) = v_bool(1);
({ rt_trace_push("scan", 5058); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
({ rt_trace_push("scan", 5060); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
Val _pv508 = g_gname;
Val _pv509 = v_str_lit(": 第");
Val _pv510 = ({ rt_trace_push("mi_line_at", 5061); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv511 = v_str_lit("行: struct 需要缩进块或大括号块");
rt_print_val(_pv508); rt_print_sep(); rt_print_val(_pv509); rt_print_sep(); rt_print_val(_pv510); rt_print_sep(); rt_print_val(_pv511); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
l_sfiedefs = rt_box_new(v_str_lit(""));
l_sinit = rt_box_new(v_str_lit(""));
l_snf = rt_box_new(v_int(0));
while (rt_truth(rt_not(g_gfail))) {
if (rt_truth(({ Val _an512 = ((*l_sbrace)); rt_truth(_an512) ? (rt_cmp(g_gtok, v_str_lit("}"), "==")) : _an512; }))) {
break;
}
if (rt_truth(({ Val _an513 = (rt_not((*l_sbrace))); rt_truth(_an513) ? (({ Val _or514 = (rt_cmp(g_gtype, v_int(7), "==")); rt_truth(_or514) ? _or514 : (rt_cmp(g_gtype, v_int(5), "==")); })) : _an513; }))) {
break;
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit(";"), "=="))) {
({ rt_trace_push("scan", 5074); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("var"), "=="))) {
({ rt_trace_push("scan", 5077); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_sfname = rt_box_new(g_gtok);
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv515 = g_gname;
Val _pv516 = v_str_lit(": 第");
Val _pv517 = ({ rt_trace_push("mi_line_at", 5079); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv518 = v_str_lit("行: struct 字段名应为标识符");
rt_print_val(_pv515); rt_print_sep(); rt_print_val(_pv516); rt_print_sep(); rt_print_val(_pv517); rt_print_sep(); rt_print_val(_pv518); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5083); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_sfval = rt_box_new(v_str_lit("v_null()"));
if (rt_truth(({ Val _an519 = (rt_cmp(g_gtok, v_str_lit(":"), "==")); rt_truth(_an519) ? (rt_not(g_gprev_nl)) : _an519; }))) {
l_sfg = rt_box_new(v_int(0));
while (rt_truth(({ Val _an523 = (({ Val _an522 = (({ Val _an521 = (({ Val _an520 = (rt_cmp(g_gtok, v_str_lit("="), "!=")); rt_truth(_an520) ? (rt_not(g_gprev_nl)) : _an520; })); rt_truth(_an521) ? (rt_cmp(g_gtype, v_int(7), "!=")) : _an521; })); rt_truth(_an522) ? (rt_cmp(g_gtype, v_int(5), "!=")) : _an522; })); rt_truth(_an523) ? (rt_cmp((*l_sfg), v_int(16), "<")) : _an523; }))) {
({ rt_trace_push("scan", 5089); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_sfg) = rt_add((*l_sfg), v_int(1));
}
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
({ rt_trace_push("scan", 5092); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_sfval) = ({ rt_trace_push("parse_expr", 5093); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
(*l_sfiedefs) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_sfiedefs), v_str_lit("rt_objset(o, \"")), (*l_sfname)), v_str_lit("\", ")), (*l_sfval)), v_str_lit(");\n"));
(*l_sinit) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_sinit), v_str_lit("rt_objset(self, \"")), (*l_sfname)), v_str_lit("\", args[")), rt_tostr((*l_snf))), v_str_lit("]);\n"));
(*l_snf) = rt_add((*l_snf), v_int(1));
}
else {
Val _pv524 = g_gname;
Val _pv525 = v_str_lit(": 第");
Val _pv526 = ({ rt_trace_push("mi_line_at", 5097); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv527 = v_str_lit("行: struct 体内只支持 var 字段 [");
Val _pv528 = g_gtok;
Val _pv529 = v_str_lit("]");
rt_print_val(_pv524); rt_print_sep(); rt_print_val(_pv525); rt_print_sep(); rt_print_val(_pv526); rt_print_sep(); rt_print_val(_pv527); rt_print_sep(); rt_print_val(_pv528); rt_print_sep(); rt_print_val(_pv529); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
}
}
if (rt_truth((*l_sbrace))) {
({ rt_trace_push("expect_op", 5102); Val _tr = c_expect_op(v_str_lit("}")); rt_trace_pop(); _tr; });
}
else {
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
({ rt_trace_push("scan", 5105); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
if (rt_truth(rt_cmp((*l_snf), v_int(0), "=="))) {
Val _pv530 = g_gname;
Val _pv531 = v_str_lit(": 第");
Val _pv532 = ({ rt_trace_push("mi_line_at", 5106); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv533 = v_str_lit("行: struct 至少需要一个字段");
rt_print_val(_pv530); rt_print_sep(); rt_print_val(_pv531); rt_print_sep(); rt_print_val(_pv532); rt_print_sep(); rt_print_val(_pv533); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("gf_add", 5110); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5109); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static Val m_")), (*l_stname)), v_str_lit("___init__(Obj *self, Val *args) {\n")), (*l_sinit)), v_str_lit("return v_null();\n}\n"))); rt_trace_pop(); _tr; });
l_sfip = rt_box_new(v_str_lit("0"));
if (rt_truth(rt_cmp(rt_len((*l_sfiedefs)), v_int(0), ">"))) {
({ rt_trace_push("gf_add", 5113); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5112); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static void fi_")), (*l_stname)), v_str_lit("(Obj *o) {\n")), (*l_sfiedefs)), v_str_lit("}\n"))); rt_trace_pop(); _tr; });
(*l_sfip) = rt_add(v_str_lit("fi_"), (*l_stname));
}
({ rt_trace_push("gf_add", 5115); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5114); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static const Method mt_")), (*l_stname)), v_str_lit("[] = {{\"__init__\", m_")), (*l_stname)), v_str_lit("___init__}, {0, 0}};\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gf_add", 5116); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5115); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static ClassInfo ci_")), (*l_stname)), v_str_lit(" = {\"")), (*l_stname)), v_str_lit("\", \"")), (*l_stname)), v_str_lit("\", \"\", mt_")), (*l_stname)), v_str_lit(", ")), (*l_sfip)), v_str_lit("};\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5117); Val _tr = c_out(rt_add(rt_add(v_str_lit("reg_class(&ci_"), (*l_stname)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("interface"), "=="))) {
return ({ rt_trace_push("gen_interface", 5120); Val _tr = c_gen_interface(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("abstract"), "=="))) {
({ rt_trace_push("scan", 5125); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("class"), "!="))) {
Val _pv534 = g_gname;
Val _pv535 = v_str_lit(": 第");
Val _pv536 = ({ rt_trace_push("mi_line_at", 5126); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv537 = v_str_lit("行: abstract 只能修饰类（abstract class 名称）");
rt_print_val(_pv534); rt_print_sep(); rt_print_val(_pv535); rt_print_sep(); rt_print_val(_pv536); rt_print_sep(); rt_print_val(_pv537); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
g_gnextabs = v_int(1);
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("class"), "=="))) {
({ rt_trace_push("scan", 5134); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_clsname = rt_box_new(g_gtok);
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv538 = g_gname;
Val _pv539 = v_str_lit(": 第");
Val _pv540 = ({ rt_trace_push("mi_line_at", 5136); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv541 = v_str_lit("行: class 后需要类名");
rt_print_val(_pv538); rt_print_sep(); rt_print_val(_pv539); rt_print_sep(); rt_print_val(_pv540); rt_print_sep(); rt_print_val(_pv541); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5140); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_angle", 5141); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
l_basename = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 5144); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_basename) = g_gtok;
({ rt_trace_push("scan", 5146); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 5147); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("extends"), "=="))) {
({ rt_trace_push("scan", 5150); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_basename) = g_gtok;
({ rt_trace_push("scan", 5152); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
l_impls = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("implements"), "=="))) {
({ rt_trace_push("scan", 5155); Val _tr = c_scan(); rt_trace_pop(); _tr; });
while (rt_truth(v_int(1))) {
(*l_impls) = rt_add(rt_add((*l_impls), g_gtok), v_str_lit("|"));
({ rt_trace_push("scan", 5158); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 5160); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
({ rt_trace_push("scan", 5165); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtype, v_int(6), "!="))) {
Val _pv542 = g_gname;
Val _pv543 = v_str_lit(": 第");
Val _pv544 = ({ rt_trace_push("mi_line_at", 5166); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv545 = v_str_lit("行: class 需要缩进块");
rt_print_val(_pv542); rt_print_sep(); rt_print_val(_pv543); rt_print_sep(); rt_print_val(_pv544); rt_print_sep(); rt_print_val(_pv545); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5170); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gnextabs, v_int(1), "=="))) {
g_gabs = rt_add(rt_add(rt_add(g_gabs, v_str_lit("|")), (*l_clsname)), v_str_lit("|"));
g_gnextabs = v_int(0);
}
l_mtlist = rt_box_new(v_str_lit(""));
l_fiedefs = rt_box_new(v_str_lit(""));
l_clsmeths = rt_box_new(v_str_lit(""));
l_clsmabs = rt_box_new(v_str_lit(""));
l_mhasb = rt_box_new(v_int(0));
g_gcur_cls = (*l_clsname);
while (rt_truth(({ Val _an547 = (({ Val _an546 = (rt_cmp(g_gtype, v_int(7), "!=")); rt_truth(_an546) ? (rt_cmp(g_gtype, v_int(5), "!=")) : _an546; })); rt_truth(_an547) ? (rt_not(g_gfail)) : _an547; }))) {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("abstract"), "=="))) {
({ rt_trace_push("scan", 5184); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("def"), "!="))) {
Val _pv548 = g_gname;
Val _pv549 = v_str_lit(": 第");
Val _pv550 = ({ rt_trace_push("mi_line_at", 5185); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv551 = v_str_lit("行: abstract 只能修饰方法（abstract def 名称(...)）");
rt_print_val(_pv548); rt_print_sep(); rt_print_val(_pv549); rt_print_sep(); rt_print_val(_pv550); rt_print_sep(); rt_print_val(_pv551); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("def"), "=="))) {
({ rt_trace_push("scan", 5191); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_mname = rt_box_new(g_gtok);
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv552 = g_gname;
Val _pv553 = v_str_lit(": 第");
Val _pv554 = ({ rt_trace_push("mi_line_at", 5193); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv555 = v_str_lit("行: 方法名应为标识符");
rt_print_val(_pv552); rt_print_sep(); rt_print_val(_pv553); rt_print_sep(); rt_print_val(_pv554); rt_print_sep(); rt_print_val(_pv555); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5197); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_angle", 5198); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 5199); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
l_mplocals = rt_box_new(v_str_lit("self|"));
g_gparams = v_str_lit("");
l_nparam = rt_box_new(v_int(0));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
while (rt_truth(v_int(1))) {
l_pname = rt_box_new(g_gtok);
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv556 = g_gname;
Val _pv557 = v_str_lit(": 第");
Val _pv558 = ({ rt_trace_push("mi_line_at", 5206); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv559 = v_str_lit("行: 参数名应为标识符");
rt_print_val(_pv556); rt_print_sep(); rt_print_val(_pv557); rt_print_sep(); rt_print_val(_pv558); rt_print_sep(); rt_print_val(_pv559); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(rt_not(({ Val _an560 = (rt_cmp((*l_nparam), v_int(0), "==")); rt_truth(_an560) ? (({ Val _or561 = (rt_cmp((*l_pname), v_str_lit("self"), "==")); rt_truth(_or561) ? _or561 : (rt_cmp((*l_pname), v_str_lit("this"), "==")); })) : _an560; })))) {
g_gparams = rt_add(rt_add(g_gparams, (*l_pname)), v_str_lit(";"));
}
(*l_mplocals) = rt_add(rt_add((*l_mplocals), (*l_pname)), v_str_lit("|"));
(*l_nparam) = rt_add((*l_nparam), v_int(1));
({ rt_trace_push("scan", 5219); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_annot", 5220); Val _tr = c_mi_skip_annot(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 5222); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
({ rt_trace_push("expect_op", 5225); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_ret", 5228); Val _tr = c_mi_skip_ret(); rt_trace_pop(); _tr; });
(*l_clsmeths) = rt_add(rt_add((*l_clsmeths), (*l_mname)), v_str_lit(","));
(*l_mhasb) = v_int(0);
if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
(*l_mhasb) = v_int(1);
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("{"), "=="))) {
(*l_mhasb) = v_int(1);
}
if (rt_truth(rt_cmp((*l_mhasb), v_int(0), "=="))) {
(*l_clsmabs) = rt_add(rt_add((*l_clsmabs), (*l_mname)), v_str_lit(","));
continue;
}
g_glocals = (*l_mplocals);
({ rt_trace_push("gf_add", 5239); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5238); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static Val m_")), (*l_clsname)), v_str_lit("_")), (*l_mname)), v_str_lit("(Obj *self, Val *args) {\n"))); rt_trace_pop(); _tr; });
g_gmethod = v_bool(1);
g_ginfunc = v_bool(1);
g_gdeclared = v_str_lit("|");
l_mdeclpos = rt_box_new(({ rt_trace_push("gf_len", 5244); Val _tr = c_gf_len(); rt_trace_pop(); _tr; }));
g_gbdepth = v_int(0);
g_gexprd = v_int(0);
({ rt_trace_push("gen_block", 5247); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
g_ginfunc = v_bool(0);
g_gmethod = v_bool(0);
({ rt_trace_push("gf_add", 5250); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 5249); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _an563 = (({ Val _an562 = (rt_cmp(g_gexprd, v_int(1), "==")); rt_truth(_an562) ? (rt_cmp(g_gexprpos, (*l_mdeclpos), ">=")) : _an562; })); rt_truth(_an563) ? (({ Val _bo137 = g_gexprpos; Val _bo138 = rt_sblen(v_int(0)); rt_cmp(_bo137, _bo138, "<="); })) : _an563; }))) {
rt_sbins(v_int(0), g_gexprpos, v_str_lit("return "));
}
l_mdecls = rt_box_new(({ rt_trace_push("mi_decls_of", 5254); Val _tr = c_mi_decls_of(g_gdeclared); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_mdecls)), v_int(0), ">"))) {
rt_sbins(v_int(0), (*l_mdeclpos), (*l_mdecls));
}
g_gexprd = v_int(0);
({ rt_trace_push("gf_add", 5259); Val _tr = c_gf_add(rt_add(({ rt_trace_push("gf_take", 5258); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("return v_null();\n}\n"))); rt_trace_pop(); _tr; });
(*l_mtlist) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_mtlist), v_str_lit("{\"")), (*l_mname)), v_str_lit("\", m_")), (*l_clsname)), v_str_lit("_")), (*l_mname)), v_str_lit("}, "));
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("var"), "=="))) {
({ rt_trace_push("scan", 5263); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_fname2 = rt_box_new(g_gtok);
({ rt_trace_push("scan", 5265); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_fval = rt_box_new(v_str_lit("v_null()"));
if (rt_truth(({ Val _an564 = (rt_cmp(g_gtok, v_str_lit(":"), "==")); rt_truth(_an564) ? (rt_not(g_gprev_nl)) : _an564; }))) {
l_cfg = rt_box_new(v_int(0));
while (rt_truth(({ Val _an568 = (({ Val _an567 = (({ Val _an566 = (({ Val _an565 = (rt_cmp(g_gtok, v_str_lit("="), "!=")); rt_truth(_an565) ? (rt_not(g_gprev_nl)) : _an565; })); rt_truth(_an566) ? (rt_cmp(g_gtype, v_int(7), "!=")) : _an566; })); rt_truth(_an567) ? (rt_cmp(g_gtype, v_int(5), "!=")) : _an567; })); rt_truth(_an568) ? (rt_cmp((*l_cfg), v_int(16), "<")) : _an568; }))) {
({ rt_trace_push("scan", 5271); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_cfg) = rt_add((*l_cfg), v_int(1));
}
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
({ rt_trace_push("scan", 5274); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_fval) = ({ rt_trace_push("parse_expr", 5275); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
(*l_fiedefs) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_fiedefs), v_str_lit("rt_objset(o, \"")), (*l_fname2)), v_str_lit("\", ")), (*l_fval)), v_str_lit(");\n"));
}
else {
Val _pv569 = g_gname;
Val _pv570 = v_str_lit(": 第");
Val _pv571 = ({ rt_trace_push("mi_line_at", 5277); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv572 = v_str_lit("行: class 体内未知语句 [");
Val _pv573 = g_gtok;
Val _pv574 = v_str_lit("]");
rt_print_val(_pv569); rt_print_sep(); rt_print_val(_pv570); rt_print_sep(); rt_print_val(_pv571); rt_print_sep(); rt_print_val(_pv572); rt_print_sep(); rt_print_val(_pv573); rt_print_sep(); rt_print_val(_pv574); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
}
}
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
({ rt_trace_push("scan", 5284); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_gclsm = rt_add(rt_add(rt_add(rt_add(rt_add(g_gclsm, v_str_lit("|")), (*l_clsname)), v_str_lit("=")), (*l_clsmeths)), v_str_lit("|"));
g_gclsb = rt_add(rt_add(rt_add(rt_add(rt_add(g_gclsb, v_str_lit("|")), (*l_clsname)), v_str_lit("=")), (*l_basename)), v_str_lit("|"));
if (rt_truth(rt_cmp(rt_len((*l_clsmabs)), v_int(0), ">"))) {
if (rt_truth(({ Val _bo139 = rt_list_has(g_gabs, (*l_clsname)); Val _bo140 = v_int(0); rt_cmp(_bo139, _bo140, "=="); }))) {
Val _pv575 = g_gname;
Val _pv576 = v_str_lit(": 第");
Val _pv577 = ({ rt_trace_push("mi_line_at", 5288); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv578 = v_str_lit("行:");
Val _pv579 = (*l_clsname);
Val _pv580 = v_str_lit("有抽象成员（");
Val _pv581 = (*l_clsmabs);
Val _pv582 = v_str_lit("），类本身要写成 abstract class");
Val _pv583 = (*l_clsname);
rt_print_val(_pv575); rt_print_sep(); rt_print_val(_pv576); rt_print_sep(); rt_print_val(_pv577); rt_print_sep(); rt_print_val(_pv578); rt_print_sep(); rt_print_val(_pv579); rt_print_sep(); rt_print_val(_pv580); rt_print_sep(); rt_print_val(_pv581); rt_print_sep(); rt_print_val(_pv582); rt_print_sep(); rt_print_val(_pv583); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
}
l_ichk = rt_box_new((*l_impls));
while (rt_truth(rt_cmp(rt_len((*l_ichk)), v_int(0), ">"))) {
l_bp = rt_box_new(rt_strfind((*l_ichk), v_str_lit("|"), v_int(0)));
l_ifn = rt_box_new(rt_strcut((*l_ichk), v_int(0), (*l_bp)));
(*l_ichk) = rt_strcut((*l_ichk), rt_add((*l_bp), v_int(1)), rt_len((*l_ichk)));
if (rt_truth(rt_cmp(rt_len((*l_ifn)), v_int(0), ">"))) {
if (rt_truth(({ Val _bo141 = rt_list_has(g_gifs, (*l_ifn)); Val _bo142 = v_int(0); rt_cmp(_bo141, _bo142, "=="); }))) {
Val _pv584 = g_gname;
Val _pv585 = v_str_lit(": 第");
Val _pv586 = ({ rt_trace_push("mi_line_at", 5299); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv587 = v_str_lit("行:");
Val _pv588 = (*l_clsname);
Val _pv589 = v_str_lit("implements");
Val _pv590 = (*l_ifn);
Val _pv591 = v_str_lit("，但");
Val _pv592 = (*l_ifn);
Val _pv593 = v_str_lit("不是本文件里声明过的 interface");
rt_print_val(_pv584); rt_print_sep(); rt_print_val(_pv585); rt_print_sep(); rt_print_val(_pv586); rt_print_sep(); rt_print_val(_pv587); rt_print_sep(); rt_print_val(_pv588); rt_print_sep(); rt_print_val(_pv589); rt_print_sep(); rt_print_val(_pv590); rt_print_sep(); rt_print_val(_pv591); rt_print_sep(); rt_print_val(_pv592); rt_print_sep(); rt_print_val(_pv593); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
l_ims = rt_box_new(({ rt_trace_push("mi_kv_get", 5304); Val _tr = c_mi_kv_get(g_gifm, (*l_ifn)); rt_trace_pop(); _tr; }));
while (rt_truth(rt_cmp(rt_len((*l_ims)), v_int(0), ">"))) {
l_bp2 = rt_box_new(rt_strfind((*l_ims), v_str_lit(","), v_int(0)));
l_mn = rt_box_new((*l_ims));
if (rt_truth(rt_cmp((*l_bp2), v_int(0), ">="))) {
(*l_mn) = rt_strcut((*l_ims), v_int(0), (*l_bp2));
(*l_ims) = rt_strcut((*l_ims), rt_add((*l_bp2), v_int(1)), rt_len((*l_ims)));
}
else {
(*l_ims) = v_str_lit("");
}
if (rt_truth(rt_cmp(rt_len((*l_mn)), v_int(0), ">"))) {
if (rt_truth(rt_cmp(({ rt_trace_push("mi_cls_has_m", 5313); Val _tr = c_mi_cls_has_m((*l_clsname), (*l_mn)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
if (rt_truth(({ Val _bo143 = rt_list_has(g_gabs, (*l_clsname)); Val _bo144 = v_int(0); rt_cmp(_bo143, _bo144, "=="); }))) {
Val _pv594 = g_gname;
Val _pv595 = v_str_lit(": 第");
Val _pv596 = ({ rt_trace_push("mi_line_at", 5315); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv597 = v_str_lit("行:");
Val _pv598 = (*l_clsname);
Val _pv599 = v_str_lit("声明 implements");
Val _pv600 = (*l_ifn);
Val _pv601 = v_str_lit("，但没有实现：");
Val _pv602 = (*l_mn);
rt_print_val(_pv594); rt_print_sep(); rt_print_val(_pv595); rt_print_sep(); rt_print_val(_pv596); rt_print_sep(); rt_print_val(_pv597); rt_print_sep(); rt_print_val(_pv598); rt_print_sep(); rt_print_val(_pv599); rt_print_sep(); rt_print_val(_pv600); rt_print_sep(); rt_print_val(_pv601); rt_print_sep(); rt_print_val(_pv602); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
}
}
}
}
}
l_fip = rt_box_new(v_str_lit("0"));
if (rt_truth(rt_cmp(rt_len((*l_fiedefs)), v_int(0), ">"))) {
({ rt_trace_push("gf_add", 5322); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5321); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static void fi_")), (*l_clsname)), v_str_lit("(Obj *o) {\n")), (*l_fiedefs)), v_str_lit("}\n"))); rt_trace_pop(); _tr; });
(*l_fip) = rt_add(v_str_lit("fi_"), (*l_clsname));
}
({ rt_trace_push("gf_add", 5324); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5323); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static const Method mt_")), (*l_clsname)), v_str_lit("[] = {")), (*l_mtlist)), v_str_lit("{0, 0}};\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gf_add", 5325); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5324); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static ClassInfo ci_")), (*l_clsname)), v_str_lit(" = {\"")), (*l_clsname)), v_str_lit("\", \"")), (*l_clsname)), v_str_lit("\", \"")), (*l_basename)), v_str_lit("\", mt_")), (*l_clsname)), v_str_lit(", ")), (*l_fip)), v_str_lit("};\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5326); Val _tr = c_out(rt_add(rt_add(v_str_lit("reg_class(&ci_"), (*l_clsname)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(({ Val _an603 = (rt_cmp((*l_t), v_str_lit("def"), "==")); rt_truth(_an603) ? (g_ginfunc) : _an603; }))) {
if (rt_truth(g_gmethod)) {
Val _pv604 = g_gname;
Val _pv605 = v_str_lit(": 第");
Val _pv606 = ({ rt_trace_push("mi_line_at", 5330); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv607 = v_str_lit("行: 方法内暂不支持嵌套函数");
rt_print_val(_pv604); rt_print_sep(); rt_print_val(_pv605); rt_print_sep(); rt_print_val(_pv606); rt_print_sep(); rt_print_val(_pv607); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(rt_cmp(g_gclosure_depth, v_int(0), ">"))) {
Val _pv608 = g_gname;
Val _pv609 = v_str_lit(": 第");
Val _pv610 = ({ rt_trace_push("mi_line_at", 5334); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv611 = v_str_lit("行: 暂不支持两层以上嵌套函数");
rt_print_val(_pv608); rt_print_sep(); rt_print_val(_pv609); rt_print_sep(); rt_print_val(_pv610); rt_print_sep(); rt_print_val(_pv611); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5338); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_cfn = rt_box_new(g_gtok);
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv612 = g_gname;
Val _pv613 = v_str_lit(": 第");
Val _pv614 = ({ rt_trace_push("mi_line_at", 5340); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv615 = v_str_lit("行: def 后需要函数名");
rt_print_val(_pv612); rt_print_sep(); rt_print_val(_pv613); rt_print_sep(); rt_print_val(_pv614); rt_print_sep(); rt_print_val(_pv615); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5344); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_angle", 5345); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 5346); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
l_cparams = rt_box_new(v_str_lit(""));
l_cplist = rt_box_new(v_str_lit(""));
l_cnp = rt_box_new(v_int(0));
l_outer_locals = rt_box_new(g_glocals);
l_outer_decl = rt_box_new(g_gdeclared);
g_glocals = v_str_lit("");
g_gdeclared = v_str_lit("|");
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
while (rt_truth(v_int(1))) {
l_cp = rt_box_new(g_gtok);
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv616 = g_gname;
Val _pv617 = v_str_lit(": 第");
Val _pv618 = ({ rt_trace_push("mi_line_at", 5360); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv619 = v_str_lit("行: 参数名应为标识符");
rt_print_val(_pv616); rt_print_sep(); rt_print_val(_pv617); rt_print_sep(); rt_print_val(_pv618); rt_print_sep(); rt_print_val(_pv619); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(rt_cmp((*l_cnp), v_int(0), ">"))) {
(*l_cparams) = rt_add((*l_cparams), v_str_lit(", "));
}
(*l_cparams) = rt_add(rt_add((*l_cparams), v_str_lit("Val l_")), (*l_cp));
(*l_cplist) = rt_add(rt_add((*l_cplist), (*l_cp)), v_str_lit("|"));
g_glocals = rt_add(rt_add(g_glocals, (*l_cp)), v_str_lit("|"));
(*l_cnp) = rt_add((*l_cnp), v_int(1));
({ rt_trace_push("scan", 5370); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_annot", 5371); Val _tr = c_mi_skip_annot(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 5373); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
({ rt_trace_push("expect_op", 5376); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_ret", 5378); Val _tr = c_mi_skip_ret(); rt_trace_pop(); _tr; });
l_caps = rt_box_new((*l_outer_locals));
l_capn = rt_box_new(({ rt_trace_push("env_count", 5380); Val _tr = c_env_count((*l_caps)); rt_trace_pop(); _tr; }));
g_gclos_seq = rt_add(g_gclos_seq, v_int(1));
l_cname = rt_box_new(rt_add(v_str_lit("clo"), rt_tostr(g_gclos_seq)));
g_gdecls = rt_add(rt_add(rt_add(g_gdecls, v_str_lit("static Val ")), (*l_cname)), v_str_lit("(void *_env, Val *_args);\n"));
({ rt_trace_push("gf_add", 5384); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 5383); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
l_saved_funcs = rt_box_new(rt_sbtext(v_int(0)));
l_saved_caps = rt_box_new(g_gcaps);
l_saved_method = rt_box_new(g_gmethod);
rt_sbtrunc(v_int(0), v_int(0));
g_gcaps = (*l_caps);
g_gmethod = v_bool(0);
g_gclosure_depth = rt_add(g_gclosure_depth, v_int(1));
({ rt_trace_push("gf_add", 5393); Val _tr = c_gf_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5392); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("/* Impor 闭包：")), (*l_cfn)), v_str_lit(" */\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gf_add", 5394); Val _tr = c_gf_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5393); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static Val ")), (*l_cname)), v_str_lit("(void *_env, Val *_args) {\n"))); rt_trace_pop(); _tr; });
l_ci = rt_box_new(v_int(0));
l_ccur = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_k), rt_len((*l_caps)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_caps), (*l_k), rt_add((*l_k), v_int(1))), v_str_lit("|"), "=="))) {
if (rt_truth(rt_cmp(rt_len((*l_ccur)), v_int(0), ">"))) {
({ rt_trace_push("gf_add", 5401); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5400); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("Val *c_")), (*l_ccur)), v_str_lit(" = ((Val **)_env)[")), rt_tostr((*l_ci))), v_str_lit("];\n"))); rt_trace_pop(); _tr; });
(*l_ci) = rt_add((*l_ci), v_int(1));
}
(*l_ccur) = v_str_lit("");
}
else {
(*l_ccur) = rt_add((*l_ccur), rt_strcut((*l_caps), (*l_k), rt_add((*l_k), v_int(1))));
}
(*l_k) = rt_add((*l_k), v_int(1));
}
l_pi = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_pi), (*l_cnp), "<"))) {
({ rt_trace_push("gf_add", 5409); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5408); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("Val *l_")), ({ rt_trace_push("list_at", 5408); Val _tr = c_list_at((*l_cplist), (*l_pi)); rt_trace_pop(); _tr; })), v_str_lit(" = rt_box_new(_args[")), rt_tostr((*l_pi))), v_str_lit("]);\n"))); rt_trace_pop(); _tr; });
(*l_pi) = rt_add((*l_pi), v_int(1));
}
l_cdeclpos = rt_box_new(({ rt_trace_push("gf_len", 5418); Val _tr = c_gf_len(); rt_trace_pop(); _tr; }));
l_saved_exprd = rt_box_new(g_gexprd);
l_saved_exprpos = rt_box_new(g_gexprpos);
l_saved_bdepth = rt_box_new(g_gbdepth);
g_gbdepth = v_int(0);
g_gexprd = v_int(0);
({ rt_trace_push("gen_block", 5424); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
({ rt_trace_push("gf_add", 5425); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 5424); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _an621 = (({ Val _an620 = (rt_cmp(g_gexprd, v_int(1), "==")); rt_truth(_an620) ? (rt_cmp(g_gexprpos, (*l_cdeclpos), ">=")) : _an620; })); rt_truth(_an621) ? (({ Val _bo145 = g_gexprpos; Val _bo146 = rt_sblen(v_int(0)); rt_cmp(_bo145, _bo146, "<="); })) : _an621; }))) {
rt_sbins(v_int(0), g_gexprpos, v_str_lit("return "));
}
g_gexprd = (*l_saved_exprd);
g_gexprpos = (*l_saved_exprpos);
g_gbdepth = (*l_saved_bdepth);
l_cdecls = rt_box_new(({ rt_trace_push("mi_decls_of", 5432); Val _tr = c_mi_decls_of(g_gdeclared); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_cdecls)), v_int(0), ">"))) {
rt_sbins(v_int(0), (*l_cdeclpos), (*l_cdecls));
}
({ rt_trace_push("gf_add", 5436); Val _tr = c_gf_add(rt_add(({ rt_trace_push("gf_take", 5435); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("return v_null();\n}\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gf_add", 5437); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 5436); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
g_gclosure = ({ Val _bo147 = g_gclosure; Val _bo148 = rt_sbtext(v_int(0)); rt_add(_bo147, _bo148); });
({ rt_trace_push("gf_restore", 5439); Val _tr = c_gf_restore((*l_saved_funcs)); rt_trace_pop(); _tr; });
g_gcaps = (*l_saved_caps);
g_gmethod = (*l_saved_method);
g_gclosure_depth = rt_sub(g_gclosure_depth, v_int(1));
g_glocals = rt_add(rt_add((*l_outer_locals), (*l_cfn)), v_str_lit("|"));
g_gdeclared = (*l_outer_decl);
if (rt_truth(rt_cmp((*l_capn), v_int(0), ">"))) {
({ rt_trace_push("gf_add", 5448); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5447); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("Val *_env")), rt_tostr(g_gclos_seq)), v_str_lit("[")), rt_tostr((*l_capn))), v_str_lit("] = {")), ({ rt_trace_push("env_ptrs", 5447); Val _tr = c_env_ptrs((*l_caps)); rt_trace_pop(); _tr; })), v_str_lit("};\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gf_add", 5449); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5448); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("Val l_")), (*l_cfn)), v_str_lit("_v = rt_fn_new(")), (*l_cname)), v_str_lit(", _env")), rt_tostr(g_gclos_seq)), v_str_lit(", ")), rt_tostr((*l_capn))), v_str_lit(", \"")), (*l_cfn)), v_str_lit("\", ")), rt_tostr((*l_cnp))), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("gf_add", 5451); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5450); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("Val l_")), (*l_cfn)), v_str_lit("_v = rt_fn_new(")), (*l_cname)), v_str_lit(", 0, 0, \"")), (*l_cfn)), v_str_lit("\", ")), rt_tostr((*l_cnp))), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
({ rt_trace_push("gf_add", 5452); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5451); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("Val *l_")), (*l_cfn)), v_str_lit(" = rt_box_new(l_")), (*l_cfn)), v_str_lit("_v);\n"))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("nonlocal"), "=="))) {
({ rt_trace_push("scan", 5455); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("set"), "=="))) {
({ rt_trace_push("scan", 5457); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
l_nlname = rt_box_new(g_gtok);
({ rt_trace_push("scan", 5459); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
({ rt_trace_push("scan", 5461); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_nlval = rt_box_new(({ rt_trace_push("parse_expr", 5462); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(({ rt_trace_push("cap_index", 5462); Val _tr = c_cap_index((*l_nlname)); rt_trace_pop(); _tr; }), v_int(0), ">="))) {
({ rt_trace_push("out", 5464); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("(*c_"), (*l_nlname)), v_str_lit(") = ")), (*l_nlval)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
else {
Val _pv622 = g_gname;
Val _pv623 = v_str_lit(": 第");
Val _pv624 = ({ rt_trace_push("mi_line_at", 5465); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv625 = v_str_lit("行: nonlocal 只能指向外层局部：");
Val _pv626 = (*l_nlname);
rt_print_val(_pv622); rt_print_sep(); rt_print_val(_pv623); rt_print_sep(); rt_print_val(_pv624); rt_print_sep(); rt_print_val(_pv625); rt_print_sep(); rt_print_val(_pv626); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
}
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("global"), "=="))) {
({ rt_trace_push("scan", 5471); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("set"), "=="))) {
({ rt_trace_push("scan", 5473); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
l_glname = rt_box_new(g_gtok);
({ rt_trace_push("scan", 5475); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
({ rt_trace_push("scan", 5477); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_glval = rt_box_new(({ rt_trace_push("parse_expr", 5478); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
({ rt_trace_push("add_var", 5479); Val _tr = c_add_var((*l_glname)); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5480); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_glname)), v_str_lit(" = ")), (*l_glval)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("def"), "=="))) {
({ rt_trace_push("scan", 5483); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_fname = rt_box_new(g_gtok);
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv627 = g_gname;
Val _pv628 = v_str_lit(": 第");
Val _pv629 = ({ rt_trace_push("mi_line_at", 5485); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv630 = v_str_lit("行: def 后需要函数名");
rt_print_val(_pv627); rt_print_sep(); rt_print_val(_pv628); rt_print_sep(); rt_print_val(_pv629); rt_print_sep(); rt_print_val(_pv630); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5489); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_angle", 5490); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 5491); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
l_params = rt_box_new(v_str_lit(""));
l_fplist = rt_box_new(v_str_lit(""));
l_nparam = rt_box_new(v_int(0));
g_glocals = v_str_lit("");
g_gdeclared = v_str_lit("|");
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
while (rt_truth(v_int(1))) {
l_pname = rt_box_new(g_gtok);
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv631 = g_gname;
Val _pv632 = v_str_lit(": 第");
Val _pv633 = ({ rt_trace_push("mi_line_at", 5500); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv634 = v_str_lit("行: 参数名应为标识符");
rt_print_val(_pv631); rt_print_sep(); rt_print_val(_pv632); rt_print_sep(); rt_print_val(_pv633); rt_print_sep(); rt_print_val(_pv634); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(rt_cmp((*l_nparam), v_int(0), ">"))) {
(*l_params) = rt_add((*l_params), v_str_lit(", "));
}
(*l_params) = rt_add(rt_add((*l_params), v_str_lit("Val p")), rt_tostr((*l_nparam)));
(*l_fplist) = rt_add(rt_add((*l_fplist), (*l_pname)), v_str_lit("|"));
g_glocals = rt_add(rt_add(g_glocals, (*l_pname)), v_str_lit("|"));
(*l_nparam) = rt_add((*l_nparam), v_int(1));
({ rt_trace_push("scan", 5510); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_annot", 5511); Val _tr = c_mi_skip_annot(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 5513); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
({ rt_trace_push("expect_op", 5516); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_ret", 5517); Val _tr = c_mi_skip_ret(); rt_trace_pop(); _tr; });
({ rt_trace_push("gf_add", 5518); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5517); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static Val c_")), (*l_fname)), v_str_lit("(")), (*l_params)), v_str_lit(") {\n"))); rt_trace_pop(); _tr; });
l_fbi = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_fbi), (*l_nparam), "<"))) {
({ rt_trace_push("gf_add", 5521); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5520); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("Val *l_")), ({ rt_trace_push("list_at", 5520); Val _tr = c_list_at((*l_fplist), (*l_fbi)); rt_trace_pop(); _tr; })), v_str_lit(" = rt_box_new(p")), rt_tostr((*l_fbi))), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
(*l_fbi) = rt_add((*l_fbi), v_int(1));
}
g_ginfunc = v_bool(1);
l_saved_decl = rt_box_new(g_gdeclared);
g_gdeclared = v_str_lit("|");
l_fdeclpos = rt_box_new(({ rt_trace_push("gf_len", 5526); Val _tr = c_gf_len(); rt_trace_pop(); _tr; }));
g_gbdepth = v_int(0);
g_gexprd = v_int(0);
({ rt_trace_push("gen_block", 5529); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
g_ginfunc = v_bool(0);
({ rt_trace_push("gf_add", 5533); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 5532); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _an636 = (({ Val _an635 = (rt_cmp(g_gexprd, v_int(1), "==")); rt_truth(_an635) ? (rt_cmp(g_gexprpos, (*l_fdeclpos), ">=")) : _an635; })); rt_truth(_an636) ? (({ Val _bo149 = g_gexprpos; Val _bo150 = rt_sblen(v_int(0)); rt_cmp(_bo149, _bo150, "<="); })) : _an636; }))) {
rt_sbins(v_int(0), g_gexprpos, v_str_lit("return "));
}
g_gexprd = v_int(0);
l_fdecls = rt_box_new(({ rt_trace_push("mi_decls_of", 5538); Val _tr = c_mi_decls_of(g_gdeclared); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_fdecls)), v_int(0), ">"))) {
rt_sbins(v_int(0), (*l_fdeclpos), (*l_fdecls));
}
g_gdeclared = (*l_saved_decl);
({ rt_trace_push("gf_add", 5544); Val _tr = c_gf_add(rt_add(({ rt_trace_push("gf_take", 5542); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("return v_null();\n}\n"))); rt_trace_pop(); _tr; });
g_gdecls = rt_add(rt_add(rt_add(g_gdecls, v_str_lit("static Fn fob_c_")), (*l_fname)), v_str_lit(";\n"));
l_argrefs = rt_box_new(v_str_lit(""));
l_ai = rt_box_new(v_int(0));
/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_ai != NULL && (*l_ai).t == V_INT && l_nparam != NULL && (*l_nparam).t == V_INT) {
long long _f_ai = (*l_ai).i;
long long _f_nparam = (*l_nparam).i;
while ((_f_ai < _f_nparam)) {
if (_f_ai > 0LL) {
(*l_argrefs) = rt_add((*l_argrefs), v_str_lit(", "));
}
(*l_ai) = v_int(_f_ai);
(*l_argrefs) = rt_add(rt_add(rt_add((*l_argrefs), v_str_lit("args[")), rt_tostr((*l_ai))), v_str_lit("]"));
{ long long _a = _f_ai, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_ai = _r; }
}
if (_fdv == 0) {
(*l_ai) = v_int(_f_ai);
(*l_nparam) = v_int(_f_nparam);
}
}
while (rt_truth(rt_cmp((*l_ai), (*l_nparam), "<"))) {
if (rt_truth(rt_cmp((*l_ai), v_int(0), ">"))) {
(*l_argrefs) = rt_add((*l_argrefs), v_str_lit(", "));
}
(*l_argrefs) = rt_add(rt_add(rt_add((*l_argrefs), v_str_lit("args[")), rt_tostr((*l_ai))), v_str_lit("]"));
(*l_ai) = rt_add((*l_ai), v_int(1));
}
}
({ rt_trace_push("gf_add", 5553); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5552); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static Val wrap_c_")), (*l_fname)), v_str_lit("(void *env, Val *args) { (void)env; (void)args; return c_")), (*l_fname)), v_str_lit("(")), (*l_argrefs)), v_str_lit("); }\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gf_add", 5554); Val _tr = c_gf_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("gf_take", 5553); Val _tr = c_gf_take(); rt_trace_pop(); _tr; }), v_str_lit("static Fn fob_c_")), (*l_fname)), v_str_lit(" = {wrap_c_")), (*l_fname)), v_str_lit(", 0, 0, ")), rt_tostr((*l_nparam))), v_str_lit(", \"")), (*l_fname)), v_str_lit("\"};\n"))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("if"), "=="))) {
({ rt_trace_push("scan", 5557); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_cond = rt_box_new(({ rt_trace_push("parse_expr", 5558); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
({ rt_trace_push("out", 5559); Val _tr = c_out(rt_add(rt_add(v_str_lit("if (rt_truth("), (*l_cond)), v_str_lit(")) {\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gen_block", 5560); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5561); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
while (rt_truth(v_int(1))) {
if (rt_truth(({ Val _or637 = (rt_cmp(g_gtok, v_str_lit("elif"), "==")); rt_truth(_or637) ? _or637 : (rt_cmp(g_gtok, v_str_lit("elseif"), "==")); }))) {
({ rt_trace_push("scan", 5564); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_c2 = rt_box_new(({ rt_trace_push("parse_expr", 5565); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
({ rt_trace_push("out", 5566); Val _tr = c_out(rt_add(rt_add(v_str_lit("else if (rt_truth("), (*l_c2)), v_str_lit(")) {\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gen_block", 5567); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5568); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("else"), "=="))) {
({ rt_trace_push("scan", 5575); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _an638 = (rt_cmp(g_gtok, v_str_lit("if"), "==")); rt_truth(_an638) ? (rt_not(g_gprev_nl)) : _an638; }))) {
({ rt_trace_push("scan", 5577); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_c3 = rt_box_new(({ rt_trace_push("parse_expr", 5578); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
({ rt_trace_push("out", 5579); Val _tr = c_out(rt_add(rt_add(v_str_lit("else if (rt_truth("), (*l_c3)), v_str_lit(")) {\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gen_block", 5580); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5581); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 5583); Val _tr = c_out(v_str_lit("else {\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("gen_block", 5584); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5585); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
break;
}
}
else {
break;
}
}
}
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("while"), "=="))) {
({ rt_trace_push("scan", 5591); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_cond = rt_box_new(({ rt_trace_push("parse_expr", 5593); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
l_wmark = rt_box_new(v_int(0));
l_wfun = rt_box_new(g_ginfunc);
if (rt_truth((*l_wfun))) {
({ rt_trace_push("gf_add", 5597); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 5596); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_wmark) = rt_sblen(v_int(0));
}
else {
({ rt_trace_push("gout_add", 5600); Val _tr = c_gout_add(({ rt_trace_push("go_take", 5599); Val _tr = c_go_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_wmark) = rt_sblen(v_int(1));
}
({ rt_trace_push("gen_block", 5602); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
l_wbody = rt_box_new(v_str_lit(""));
if (rt_truth((*l_wfun))) {
({ rt_trace_push("gf_add", 5605); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 5604); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_wbody) = rt_sbcut(v_int(0), (*l_wmark), rt_sblen(v_int(0)));
rt_sbtrunc(v_int(0), (*l_wmark));
}
else {
({ rt_trace_push("gout_add", 5610); Val _tr = c_gout_add(({ rt_trace_push("go_take", 5609); Val _tr = c_go_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_wbody) = rt_sbcut(v_int(1), (*l_wmark), rt_sblen(v_int(1)));
rt_sbtrunc(v_int(1), (*l_wmark));
}
l_wfast = rt_box_new(({ rt_trace_push("fl_build", 5614); Val _tr = c_fl_build((*l_cond), (*l_wbody)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_wfast)), v_int(0), "=="))) {
(*l_wfast) = ({ rt_trace_push("fl_build_if", 5617); Val _tr = c_fl_build_if((*l_cond), (*l_wbody)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(rt_len((*l_wfast)), v_int(0), ">"))) {
({ rt_trace_push("out", 5619); Val _tr = c_out((*l_wfast)); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 5621); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("while (rt_truth("), (*l_cond)), v_str_lit(")) {\n")), (*l_wbody)), v_str_lit("}\n"))); rt_trace_pop(); _tr; });
}
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("return"), "=="))) {
({ rt_trace_push("scan", 5626); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_rw = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(g_gwith_n, v_int(0), ">"))) {
(*l_rw) = rt_add(rt_add(v_str_lit("rt_with_unwind("), rt_tostr(g_gwith_n)), v_str_lit("); "));
}
if (rt_truth(({ Val _or640 = (({ Val _or639 = (rt_cmp(g_gtype, v_int(5), "==")); rt_truth(_or639) ? _or639 : (rt_cmp(g_gtype, v_int(6), "==")); })); rt_truth(_or640) ? _or640 : (rt_cmp(g_gtype, v_int(7), "==")); }))) {
({ rt_trace_push("out", 5631); Val _tr = c_out(rt_add((*l_rw), v_str_lit("return v_null();\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 5633); Val _tr = c_out(rt_add(rt_add(rt_add((*l_rw), v_str_lit("return ")), ({ rt_trace_push("parse_expr", 5632); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; })), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
return v_bool(1);
}
if (rt_truth(({ Val _or642 = (({ Val _or641 = (rt_cmp((*l_t), v_str_lit("elif"), "==")); rt_truth(_or641) ? _or641 : (rt_cmp((*l_t), v_str_lit("elseif"), "==")); })); rt_truth(_or642) ? _or642 : (rt_cmp((*l_t), v_str_lit("else"), "==")); }))) {
Val _pv643 = g_gname;
Val _pv644 = v_str_lit(": 第");
Val _pv645 = ({ rt_trace_push("mi_line_at", 5635); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv646 = v_str_lit("行: ");
Val _pv647 = (*l_t);
Val _pv648 = v_str_lit(" 需要紧跟在 if 块后");
rt_print_val(_pv643); rt_print_sep(); rt_print_val(_pv644); rt_print_sep(); rt_print_val(_pv645); rt_print_sep(); rt_print_val(_pv646); rt_print_sep(); rt_print_val(_pv647); rt_print_sep(); rt_print_val(_pv648); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("break"), "=="))) {
({ rt_trace_push("scan", 5640); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5641); Val _tr = c_out(v_str_lit("break;\n")); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("continue"), "=="))) {
({ rt_trace_push("scan", 5644); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5645); Val _tr = c_out(v_str_lit("continue;\n")); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(({ Val _or649 = (rt_cmp((*l_t), v_str_lit("for"), "==")); rt_truth(_or649) ? _or649 : (rt_cmp((*l_t), v_str_lit("each"), "==")); }))) {
({ rt_trace_push("scan", 5649); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_iv = rt_box_new(g_gtok);
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv650 = g_gname;
Val _pv651 = v_str_lit(": 第");
Val _pv652 = ({ rt_trace_push("mi_line_at", 5651); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv653 = v_str_lit("行: for/each 后需要迭代变量");
rt_print_val(_pv650); rt_print_sep(); rt_print_val(_pv651); rt_print_sep(); rt_print_val(_pv652); rt_print_sep(); rt_print_val(_pv653); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5655); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("in"), "!="))) {
Val _pv654 = g_gname;
Val _pv655 = v_str_lit(": 第");
Val _pv656 = ({ rt_trace_push("mi_line_at", 5656); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv657 = v_str_lit("行: for/each 需要 in");
rt_print_val(_pv654); rt_print_sep(); rt_print_val(_pv655); rt_print_sep(); rt_print_val(_pv656); rt_print_sep(); rt_print_val(_pv657); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5660); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_ite = rt_box_new(v_str_lit(""));
l_is_range = rt_box_new(v_bool(0));
l_r_a = rt_box_new(v_str_lit("v_int(0)"));
l_r_step = rt_box_new(v_str_lit("v_int(1)"));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("range"), "=="))) {
({ rt_trace_push("scan", 5666); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "!="))) {
Val _pv658 = g_gname;
Val _pv659 = v_str_lit(": 第");
Val _pv660 = ({ rt_trace_push("mi_line_at", 5667); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv661 = v_str_lit("行: range 需要 (");
rt_print_val(_pv658); rt_print_sep(); rt_print_val(_pv659); rt_print_sep(); rt_print_val(_pv660); rt_print_sep(); rt_print_val(_pv661); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5674); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_ite) = ({ rt_trace_push("parse_expr", 5675); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 5677); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_r_a) = (*l_ite);
(*l_ite) = ({ rt_trace_push("parse_expr", 5679); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 5681); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_r_step) = ({ rt_trace_push("parse_expr", 5682); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
Val _pv662 = g_gname;
Val _pv663 = v_str_lit(": 第");
Val _pv664 = ({ rt_trace_push("mi_line_at", 5683); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv665 = v_str_lit("行: range 需要 )");
rt_print_val(_pv662); rt_print_sep(); rt_print_val(_pv663); rt_print_sep(); rt_print_val(_pv664); rt_print_sep(); rt_print_val(_pv665); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 5687); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_is_range) = v_bool(1);
}
else {
(*l_ite) = ({ rt_trace_push("parse_expr", 5690); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
g_gtmp = rt_add(g_gtmp, v_int(1));
l_tag = rt_box_new(g_gtmp);
if (rt_truth(g_ginfunc)) {
if (rt_truth(({ Val _bo151 = rt_list_has(g_gdeclared, (*l_iv)); Val _bo152 = v_int(0); rt_cmp(_bo151, _bo152, "=="); }))) {
g_gdeclared = rt_add(rt_add(g_gdeclared, (*l_iv)), v_str_lit("|"));
}
({ rt_trace_push("out", 5702); Val _tr = c_out(rt_add(rt_add(v_str_lit("l_"), (*l_iv)), v_str_lit(" = rt_box_new(v_null());\n"))); rt_trace_pop(); _tr; });
}
({ rt_trace_push("out", 5703); Val _tr = c_out(v_str_lit("{\n")); rt_trace_pop(); _tr; });
if (rt_truth(g_ginfunc)) {
g_glocals = rt_add(rt_add(g_glocals, (*l_iv)), v_str_lit("|"));
}
else {
({ rt_trace_push("add_var", 5707); Val _tr = c_add_var((*l_iv)); rt_trace_pop(); _tr; });
}
if (rt_truth((*l_is_range))) {
({ rt_trace_push("out", 5709); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val _t"), rt_tostr((*l_tag))), v_str_lit("_a = ")), (*l_r_a)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5710); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val _t"), rt_tostr((*l_tag))), v_str_lit("_n = ")), (*l_ite)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5712); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val _t"), rt_tostr((*l_tag))), v_str_lit("_s = ")), (*l_r_step)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
l_fmark = rt_box_new(v_int(0));
if (rt_truth(g_ginfunc)) {
({ rt_trace_push("gf_add", 5715); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 5714); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_fmark) = rt_sblen(v_int(0));
}
else {
({ rt_trace_push("gout_add", 5718); Val _tr = c_gout_add(({ rt_trace_push("go_take", 5717); Val _tr = c_go_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_fmark) = rt_sblen(v_int(1));
}
({ rt_trace_push("gen_block2", 5720); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
l_fbody = rt_box_new(v_str_lit(""));
if (rt_truth(g_ginfunc)) {
({ rt_trace_push("gf_add", 5723); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 5722); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_fbody) = rt_sbcut(v_int(0), (*l_fmark), rt_sblen(v_int(0)));
rt_sbtrunc(v_int(0), (*l_fmark));
}
else {
({ rt_trace_push("gout_add", 5728); Val _tr = c_gout_add(({ rt_trace_push("go_take", 5727); Val _tr = c_go_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_fbody) = rt_sbcut(v_int(1), (*l_fmark), rt_sblen(v_int(1)));
rt_sbtrunc(v_int(1), (*l_fmark));
}
l_ffast = rt_box_new(v_str_lit(""));
if (rt_truth(g_ginfunc)) {
(*l_ffast) = ({ rt_trace_push("fl_build_for", 5734); Val _tr = c_fl_build_for((*l_tag), (*l_iv), v_str_lit("L:"), (*l_fbody)); rt_trace_pop(); _tr; });
}
else {
(*l_ffast) = ({ rt_trace_push("fl_build_for", 5736); Val _tr = c_fl_build_for((*l_tag), (*l_iv), v_str_lit("V:"), (*l_fbody)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(rt_len((*l_ffast)), v_int(0), "=="))) {
if (rt_truth(g_ginfunc)) {
(*l_ffast) = ({ rt_trace_push("fl_build_ifor", 5740); Val _tr = c_fl_build_ifor((*l_tag), (*l_iv), v_str_lit("L:"), (*l_fbody)); rt_trace_pop(); _tr; });
}
else {
(*l_ffast) = ({ rt_trace_push("fl_build_ifor", 5742); Val _tr = c_fl_build_ifor((*l_tag), (*l_iv), v_str_lit("V:"), (*l_fbody)); rt_trace_pop(); _tr; });
}
}
if (rt_truth(rt_cmp(rt_len((*l_ffast)), v_int(0), ">"))) {
({ rt_trace_push("out", 5744); Val _tr = c_out((*l_ffast)); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 5746); Val _tr = c_out(({ rt_trace_push("fl_range_head", 5745); Val _tr = c_fl_range_head((*l_tag)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
if (rt_truth(g_ginfunc)) {
({ rt_trace_push("out", 5748); Val _tr = c_out(rt_add(rt_add(rt_add(({ rt_trace_push("var_ref", 5747); Val _tr = c_var_ref((*l_iv)); rt_trace_pop(); _tr; }), v_str_lit(" = v_int(_t")), rt_tostr((*l_tag))), v_str_lit("_i);\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 5750); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_iv)), v_str_lit(" = v_int(_t")), rt_tostr((*l_tag))), v_str_lit("_i);\n"))); rt_trace_pop(); _tr; });
}
({ rt_trace_push("out", 5751); Val _tr = c_out((*l_fbody)); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5752); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
}
else {
({ rt_trace_push("out", 5754); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val _t"), rt_tostr((*l_tag))), v_str_lit("_a = ")), (*l_ite)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5755); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val _t"), rt_tostr((*l_tag))), v_str_lit("_k = (_t")), rt_tostr((*l_tag))), v_str_lit("_a.t == V_DICT) ? rt_dict_keys(_t")), rt_tostr((*l_tag))), v_str_lit("_a) : _t")), rt_tostr((*l_tag))), v_str_lit("_a;\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5756); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("for (long long _t"), rt_tostr((*l_tag))), v_str_lit("_i = 0; _t")), rt_tostr((*l_tag))), v_str_lit("_i < (_t")), rt_tostr((*l_tag))), v_str_lit("_k.t == V_ARR && _t")), rt_tostr((*l_tag))), v_str_lit("_k.a ? _t")), rt_tostr((*l_tag))), v_str_lit("_k.a->n : 0); _t")), rt_tostr((*l_tag))), v_str_lit("_i++) {\n"))); rt_trace_pop(); _tr; });
if (rt_truth(g_ginfunc)) {
({ rt_trace_push("out", 5758); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("var_ref", 5757); Val _tr = c_var_ref((*l_iv)); rt_trace_pop(); _tr; }), v_str_lit(" = rt_arr_get(_t")), rt_tostr((*l_tag))), v_str_lit("_k, v_int(_t")), rt_tostr((*l_tag))), v_str_lit("_i));\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 5760); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_iv)), v_str_lit(" = rt_arr_get(_t")), rt_tostr((*l_tag))), v_str_lit("_k, v_int(_t")), rt_tostr((*l_tag))), v_str_lit("_i));\n"))); rt_trace_pop(); _tr; });
}
({ rt_trace_push("gen_block2", 5761); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5762); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
({ rt_trace_push("out", 5763); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("repeat"), "=="))) {
({ rt_trace_push("scan", 5767); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_rn = rt_box_new(({ rt_trace_push("parse_expr", 5768); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_gtmp = rt_add(g_gtmp, v_int(1));
l_tag = rt_box_new(g_gtmp);
({ rt_trace_push("out", 5772); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val _t"), rt_tostr((*l_tag))), v_str_lit("_n = ")), (*l_rn)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
l_rmark = rt_box_new(v_int(0));
if (rt_truth(g_ginfunc)) {
({ rt_trace_push("gf_add", 5775); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 5774); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_rmark) = rt_sblen(v_int(0));
}
else {
({ rt_trace_push("gout_add", 5778); Val _tr = c_gout_add(({ rt_trace_push("go_take", 5777); Val _tr = c_go_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_rmark) = rt_sblen(v_int(1));
}
({ rt_trace_push("gen_block2", 5780); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
l_rbody = rt_box_new(v_str_lit(""));
if (rt_truth(g_ginfunc)) {
({ rt_trace_push("gf_add", 5783); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 5782); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_rbody) = rt_sbcut(v_int(0), (*l_rmark), rt_sblen(v_int(0)));
rt_sbtrunc(v_int(0), (*l_rmark));
}
else {
({ rt_trace_push("gout_add", 5788); Val _tr = c_gout_add(({ rt_trace_push("go_take", 5787); Val _tr = c_go_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_rbody) = rt_sbcut(v_int(1), (*l_rmark), rt_sblen(v_int(1)));
rt_sbtrunc(v_int(1), (*l_rmark));
}
l_rfast = rt_box_new(({ rt_trace_push("fl_build_rep", 5792); Val _tr = c_fl_build_rep((*l_tag), (*l_rbody)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_rfast)), v_int(0), "=="))) {
(*l_rfast) = ({ rt_trace_push("fl_build_irep", 5795); Val _tr = c_fl_build_irep((*l_tag), (*l_rbody)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(rt_len((*l_rfast)), v_int(0), ">"))) {
({ rt_trace_push("out", 5797); Val _tr = c_out((*l_rfast)); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 5799); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("for (long long _t"), rt_tostr((*l_tag))), v_str_lit("_i = 0; _t")), rt_tostr((*l_tag))), v_str_lit("_i < _t")), rt_tostr((*l_tag))), v_str_lit("_n.i; _t")), rt_tostr((*l_tag))), v_str_lit("_i++) {\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5800); Val _tr = c_out((*l_rbody)); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5801); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
return v_bool(1);
}
if (rt_truth(({ Val _or666 = (rt_cmp((*l_t), v_str_lit("match"), "==")); rt_truth(_or666) ? _or666 : (rt_cmp((*l_t), v_str_lit("switch"), "==")); }))) {
l_sw_ind = rt_box_new(({ rt_trace_push("top_ind", 5806); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }));
({ rt_trace_push("push_sw", 5807); Val _tr = c_push_sw((*l_sw_ind)); rt_trace_pop(); _tr; });
({ rt_trace_push("scan", 5808); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_msub = rt_box_new(({ rt_trace_push("parse_expr", 5809); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_gtmp = rt_add(g_gtmp, v_int(1));
l_tag = rt_box_new(g_gtmp);
l_mbrace = rt_box_new(v_bool(0));
if (rt_truth(({ Val _an667 = (rt_cmp(g_gtok, v_str_lit("{"), "==")); rt_truth(_an667) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an667; }))) {
({ rt_trace_push("scan", 5814); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_mbrace) = v_bool(1);
}
({ rt_trace_push("out", 5816); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val _m"), rt_tostr((*l_tag))), v_str_lit(" = ")), (*l_msub)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5817); Val _tr = c_out(rt_add(rt_add(v_str_lit("int _m"), rt_tostr((*l_tag))), v_str_lit("_done = 0;\n"))); rt_trace_pop(); _tr; });
while (rt_truth(({ Val _an669 = (({ Val _an668 = (rt_cmp(g_gtype, v_int(5), "!=")); rt_truth(_an668) ? (rt_not(g_gfail)) : _an668; })); rt_truth(_an669) ? (rt_not(({ Val _an671 = (({ Val _an670 = ((*l_mbrace)); rt_truth(_an670) ? (rt_cmp(g_gtok, v_str_lit("}"), "==")) : _an670; })); rt_truth(_an671) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an671; }))) : _an669; }))) {
if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
({ rt_trace_push("scan", 5820); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("case"), "=="))) {
({ rt_trace_push("scan", 5824); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_cbind = rt_box_new(v_str_lit(""));
l_cval = rt_box_new(v_str_lit("v_null()"));
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
(*l_cbind) = g_gtok;
({ rt_trace_push("scan", 5829); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _an672 = (rt_cmp(g_gtok, v_str_lit("."), "==")); rt_truth(_an672) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an672; }))) {
l_ctype = rt_box_new((*l_cbind));
({ rt_trace_push("scan", 5832); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_cmem = rt_box_new(g_gtok);
({ rt_trace_push("scan", 5834); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_cval) = rt_add(rt_add(rt_add(v_str_lit("g___enum_"), (*l_ctype)), v_str_lit("_")), (*l_cmem));
(*l_cbind) = v_str_lit("");
}
else {
if (rt_truth(rt_cmp((*l_cbind), v_str_lit("_"), "=="))) {
(*l_cbind) = v_str_lit("");
}
}
}
else {
(*l_cval) = ({ rt_trace_push("parse_expr", 5841); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
({ rt_trace_push("scan", 5843); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp((*l_cbind), v_str_lit(""), "!="))) {
({ rt_trace_push("out", 5845); Val _tr = c_out(rt_add(rt_add(v_str_lit("if (_m"), rt_tostr((*l_tag))), v_str_lit("_done == 0) {\n"))); rt_trace_pop(); _tr; });
if (rt_truth(g_ginfunc)) {
g_glocals = rt_add(rt_add(g_glocals, (*l_cbind)), v_str_lit("|"));
if (rt_truth(({ Val _bo153 = rt_list_has(g_gdeclared, (*l_cbind)); Val _bo154 = v_int(0); rt_cmp(_bo153, _bo154, "=="); }))) {
g_gdeclared = rt_add(rt_add(g_gdeclared, (*l_cbind)), v_str_lit("|"));
}
({ rt_trace_push("out", 5850); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("l_"), (*l_cbind)), v_str_lit(" = rt_box_new(_m")), rt_tostr((*l_tag))), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("add_var", 5852); Val _tr = c_add_var((*l_cbind)); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5853); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_cbind)), v_str_lit(" = _m")), rt_tostr((*l_tag))), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
({ rt_trace_push("out", 5854); Val _tr = c_out(rt_add(rt_add(v_str_lit("_m"), rt_tostr((*l_tag))), v_str_lit("_done = 1;\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gen_block2", 5855); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
(*l_sw_ind) = ({ rt_trace_push("top_sw", 5856); Val _tr = c_top_sw(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5857); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 5859); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("if (_m"), rt_tostr((*l_tag))), v_str_lit("_done == 0 && rt_truth(rt_cmp(_m")), rt_tostr((*l_tag))), v_str_lit(", ")), (*l_cval)), v_str_lit(", \"==\"))) {\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5860); Val _tr = c_out(rt_add(rt_add(v_str_lit("_m"), rt_tostr((*l_tag))), v_str_lit("_done = 1;\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gen_block2", 5861); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
(*l_sw_ind) = ({ rt_trace_push("top_sw", 5862); Val _tr = c_top_sw(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5863); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
}
else {
if (rt_truth(({ Val _or673 = (rt_cmp(g_gtok, v_str_lit("default"), "==")); rt_truth(_or673) ? _or673 : (rt_cmp(g_gtok, v_str_lit("else"), "==")); }))) {
({ rt_trace_push("scan", 5866); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
({ rt_trace_push("scan", 5868); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
({ rt_trace_push("out", 5869); Val _tr = c_out(rt_add(rt_add(v_str_lit("if (_m"), rt_tostr((*l_tag))), v_str_lit("_done == 0) {\n"))); rt_trace_pop(); _tr; });
({ rt_trace_push("gen_block2", 5870); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
(*l_sw_ind) = ({ rt_trace_push("top_sw", 5871); Val _tr = c_top_sw(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5872); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
break;
}
else {
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
while (rt_truth(({ Val _an674 = (rt_cmp(g_gtype, v_int(7), "==")); rt_truth(_an674) ? (rt_cmp(({ rt_trace_push("top_ind", 5877); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }), (*l_sw_ind), ">")) : _an674; }))) {
({ rt_trace_push("scan", 5879); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
break;
}
if (rt_truth(({ Val _an676 = (({ Val _an675 = (rt_cmp(g_gtok, v_str_lit("case"), "!=")); rt_truth(_an675) ? (rt_cmp(g_gtok, v_str_lit("default"), "!=")) : _an675; })); rt_truth(_an676) ? (rt_cmp(g_gtok, v_str_lit("else"), "!=")) : _an676; }))) {
break;
}
}
else {
break;
}
}
}
}
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
while (rt_truth(({ Val _an677 = (rt_cmp(g_gtype, v_int(7), "==")); rt_truth(_an677) ? (rt_cmp(({ rt_trace_push("top_ind", 5887); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }), (*l_sw_ind), ">=")) : _an677; }))) {
({ rt_trace_push("scan", 5889); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
if (rt_truth((*l_mbrace))) {
if (rt_truth(({ Val _an678 = (rt_cmp(g_gtok, v_str_lit("}"), "==")); rt_truth(_an678) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an678; }))) {
({ rt_trace_push("scan", 5892); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
({ rt_trace_push("pop_sw", 5893); Val _tr = c_pop_sw(); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("with"), "=="))) {
({ rt_trace_push("scan", 5900); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_wexpr = rt_box_new(({ rt_trace_push("parse_expr", 5901); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
l_wn = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(g_gtok, v_str_lit("as"), "=="))) {
({ rt_trace_push("scan", 5904); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
(*l_wn) = g_gtok;
({ rt_trace_push("scan", 5907); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
({ rt_trace_push("out", 5908); Val _tr = c_out(v_str_lit("{\n")); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp((*l_wn), v_str_lit(""), "!="))) {
if (rt_truth(g_ginfunc)) {
g_glocals = rt_add(rt_add(g_glocals, (*l_wn)), v_str_lit("|"));
if (rt_truth(({ Val _bo155 = rt_list_has(g_gdeclared, (*l_wn)); Val _bo156 = v_int(0); rt_cmp(_bo155, _bo156, "=="); }))) {
g_gdeclared = rt_add(rt_add(g_gdeclared, (*l_wn)), v_str_lit("|"));
}
({ rt_trace_push("out", 5914); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("l_"), (*l_wn)), v_str_lit(" = rt_box_new(rt_with_open(")), (*l_wexpr)), v_str_lit("));\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("add_var", 5916); Val _tr = c_add_var((*l_wn)); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5917); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_wn)), v_str_lit(" = rt_with_open(")), (*l_wexpr)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
}
else {
({ rt_trace_push("out", 5920); Val _tr = c_out(rt_add(rt_add(v_str_lit("rt_with_open("), (*l_wexpr)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
g_gwith_n = rt_add(g_gwith_n, v_int(1));
({ rt_trace_push("out", 5922); Val _tr = c_out(v_str_lit("if (setjmp(g_jmp_stack[g_jmp_n]) == 0) {\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5923); Val _tr = c_out(v_str_lit("g_jmp_n++;\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("gen_block2", 5924); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5925); Val _tr = c_out(v_str_lit("g_jmp_n--;\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5926); Val _tr = c_out(v_str_lit("rt_with_end();\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5927); Val _tr = c_out(v_str_lit("} else {\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5929); Val _tr = c_out(v_str_lit("g_jmp_n--;\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5930); Val _tr = c_out(v_str_lit("if (rt_with_end_ex(1) == 0) {\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5931); Val _tr = c_out(v_str_lit("rt_throw_again();\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5932); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5933); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5934); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
g_gwith_n = rt_sub(g_gwith_n, v_int(1));
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("try"), "=="))) {
({ rt_trace_push("scan", 5939); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_gtmp = rt_add(g_gtmp, v_int(1));
l_tag = rt_box_new(g_gtmp);
({ rt_trace_push("out", 5942); Val _tr = c_out(v_str_lit("if (setjmp(g_jmp_stack[g_jmp_n]) == 0) {\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5943); Val _tr = c_out(v_str_lit("g_jmp_n++;\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("gen_block2", 5944); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5945); Val _tr = c_out(v_str_lit("g_jmp_n--;\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5946); Val _tr = c_out(v_str_lit("} else {\n")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5947); Val _tr = c_out(v_str_lit("g_jmp_n--;\n")); rt_trace_pop(); _tr; });
l_hadc = rt_box_new(v_bool(0));
l_hadwild = rt_box_new(v_bool(0));
while (rt_truth(rt_cmp(g_gtok, v_str_lit("catch"), "=="))) {
({ rt_trace_push("scan", 5951); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_ctype = rt_box_new(v_str_lit(""));
l_cvar = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
(*l_cvar) = g_gtok;
({ rt_trace_push("scan", 5956); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
(*l_ctype) = (*l_cvar);
(*l_cvar) = g_gtok;
({ rt_trace_push("scan", 5960); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 5962); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 5965); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 5970); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_cvar) = g_gtok;
({ rt_trace_push("scan", 5972); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 5973); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
}
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
({ rt_trace_push("scan", 5975); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp((*l_ctype), v_str_lit(""), "=="))) {
(*l_hadwild) = v_bool(1);
if (rt_truth((*l_hadc))) {
({ rt_trace_push("out", 5979); Val _tr = c_out(v_str_lit("else {\n")); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 5981); Val _tr = c_out(v_str_lit("{\n")); rt_trace_pop(); _tr; });
}
}
else {
if (rt_truth((*l_hadc))) {
({ rt_trace_push("out", 5984); Val _tr = c_out(rt_add(rt_add(v_str_lit("else if (strcmp(g_err_type, \""), (*l_ctype)), v_str_lit("\") == 0) {\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 5986); Val _tr = c_out(rt_add(rt_add(v_str_lit("if (strcmp(g_err_type, \""), (*l_ctype)), v_str_lit("\") == 0) {\n"))); rt_trace_pop(); _tr; });
}
}
(*l_hadc) = v_bool(1);
if (rt_truth(rt_cmp((*l_cvar), v_str_lit(""), "!="))) {
if (rt_truth(g_ginfunc)) {
g_glocals = rt_add(rt_add(g_glocals, (*l_cvar)), v_str_lit("|"));
if (rt_truth(({ Val _bo157 = rt_list_has(g_gdeclared, (*l_cvar)); Val _bo158 = v_int(0); rt_cmp(_bo157, _bo158, "=="); }))) {
g_gdeclared = rt_add(rt_add(g_gdeclared, (*l_cvar)), v_str_lit("|"));
}
({ rt_trace_push("out", 5994); Val _tr = c_out(rt_add(rt_add(v_str_lit("l_"), (*l_cvar)), v_str_lit(" = rt_box_new(rt_err_obj());\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("add_var", 5996); Val _tr = c_add_var((*l_cvar)); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5997); Val _tr = c_out(rt_add(rt_add(v_str_lit("g_"), (*l_cvar)), v_str_lit(" = rt_err_obj();\n"))); rt_trace_pop(); _tr; });
}
}
({ rt_trace_push("gen_block2", 5998); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 5999); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
if (rt_truth((*l_hadc))) {
if (rt_truth(rt_not((*l_hadwild)))) {
({ rt_trace_push("out", 6002); Val _tr = c_out(v_str_lit("else { rt_throw_again(); }\n")); rt_trace_pop(); _tr; });
}
}
else {
({ rt_trace_push("out", 6004); Val _tr = c_out(v_str_lit("rt_throw_again();\n")); rt_trace_pop(); _tr; });
}
({ rt_trace_push("out", 6005); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("finally"), "=="))) {
({ rt_trace_push("scan", 6007); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("gen_block2", 6008); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
}
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("exception"), "=="))) {
({ rt_trace_push("scan", 6013); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
({ rt_trace_push("scan", 6015); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("raise"), "=="))) {
({ rt_trace_push("scan", 6018); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_ename = rt_box_new(g_gtok);
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
Val _pv679 = g_gname;
Val _pv680 = v_str_lit(": 第");
Val _pv681 = ({ rt_trace_push("mi_line_at", 6020); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv682 = v_str_lit("行: raise 后需要异常类型名");
rt_print_val(_pv679); rt_print_sep(); rt_print_val(_pv680); rt_print_sep(); rt_print_val(_pv681); rt_print_sep(); rt_print_val(_pv682); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
({ rt_trace_push("scan", 6024); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 6025); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
l_emsg = rt_box_new(({ rt_trace_push("parse_expr", 6026); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 6028); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit("from"), "=="))) {
({ rt_trace_push("scan", 6030); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
l_cdummy = rt_box_new(({ rt_trace_push("parse_expr", 6031); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
}
({ rt_trace_push("expect_op", 6032); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
({ rt_trace_push("out", 6033); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_throw(\""), (*l_ename)), v_str_lit("\", rt_tostr(")), (*l_emsg)), v_str_lit(").s);\n"))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("assert"), "=="))) {
({ rt_trace_push("scan", 6039); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_acond = rt_box_new(({ rt_trace_push("parse_expr", 6040); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
({ rt_trace_push("out", 6041); Val _tr = c_out(rt_add(rt_add(v_str_lit("rt_assert("), (*l_acond)), v_str_lit(", \"断言失败\");\n"))); rt_trace_pop(); _tr; });
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("defer"), "=="))) {
Val _pv683 = g_gname;
Val _pv684 = v_str_lit(": 第");
Val _pv685 = ({ rt_trace_push("mi_line_at", 6046); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv686 = v_str_lit("行: imporc 暂不支持 defer 清理块，本脚本请用 impor run / impor build / --py 跑");
rt_print_val(_pv683); rt_print_sep(); rt_print_val(_pv684); rt_print_sep(); rt_print_val(_pv685); rt_print_sep(); rt_print_val(_pv686); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("yield"), "=="))) {
Val _pv687 = g_gname;
Val _pv688 = v_str_lit(": 第");
Val _pv689 = ({ rt_trace_push("mi_line_at", 6054); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv690 = v_str_lit("行: imporc 暂不支持 yield 生成器（参考实现的 coroutine 尚未移植），本脚本请用 impor run / impor build / --py 跑");
rt_print_val(_pv687); rt_print_sep(); rt_print_val(_pv688); rt_print_sep(); rt_print_val(_pv689); rt_print_sep(); rt_print_val(_pv690); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("use"), "=="))) {
l_uline = rt_box_new(({ rt_trace_push("mi_line_at", 6063); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; }));
({ rt_trace_push("scan", 6064); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _an691 = (rt_cmp(g_gtok, v_str_lit("("), "==")); rt_truth(_an691) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an691; }))) {
({ rt_trace_push("scan", 6066); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
l_ustep = rt_box_new(v_int(0));
while (rt_truth(({ Val _an695 = (({ Val _an694 = (({ Val _or692 = (rt_cmp(g_gtype, v_int(1), "==")); rt_truth(_or692) ? _or692 : (({ Val _an693 = (rt_cmp(g_gtok, v_str_lit("."), "==")); rt_truth(_an693) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an693; })); })); rt_truth(_an694) ? (rt_cmp(({ rt_trace_push("mi_line_at", 6067); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; }), (*l_uline), "==")) : _an694; })); rt_truth(_an695) ? (rt_cmp((*l_ustep), v_int(24), "<")) : _an695; }))) {
({ rt_trace_push("scan", 6069); Val _tr = c_scan(); rt_trace_pop(); _tr; });
(*l_ustep) = rt_add((*l_ustep), v_int(1));
}
if (rt_truth(({ Val _an697 = (({ Val _an696 = (rt_cmp(g_gtok, v_str_lit(")"), "==")); rt_truth(_an696) ? (rt_cmp(g_gtype, v_int(4), "==")) : _an696; })); rt_truth(_an697) ? (rt_cmp(({ rt_trace_push("mi_line_at", 6070); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; }), (*l_uline), "==")) : _an697; }))) {
({ rt_trace_push("scan", 6072); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
return v_bool(1);
}
if (rt_truth(({ Val _or700 = (({ Val _or699 = (({ Val _or698 = (rt_cmp(g_gtype, v_int(1), "==")); rt_truth(_or698) ? _or698 : (rt_cmp(g_gtype, v_int(2), "==")); })); rt_truth(_or699) ? _or699 : (rt_cmp(g_gtype, v_int(3), "==")); })); rt_truth(_or700) ? _or700 : (({ Val _an701 = (rt_cmp(g_gtype, v_int(4), "==")); rt_truth(_an701) ? (({ Val _or703 = (({ Val _or702 = (rt_cmp(g_gtok, v_str_lit("-"), "==")); rt_truth(_or702) ? _or702 : (rt_cmp(g_gtok, v_str_lit("("), "==")); })); rt_truth(_or703) ? _or703 : (rt_cmp(g_gtok, v_str_lit("["), "==")); })) : _an701; })); }))) {
l_e0 = rt_box_new(({ rt_trace_push("parse_expr", 6080); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
l_cop = rt_box_new(v_str_lit(""));
if (rt_truth(({ Val _or707 = (({ Val _or706 = (({ Val _or705 = (({ Val _or704 = (rt_cmp(g_gtok, v_str_lit("+="), "==")); rt_truth(_or704) ? _or704 : (rt_cmp(g_gtok, v_str_lit("-="), "==")); })); rt_truth(_or705) ? _or705 : (rt_cmp(g_gtok, v_str_lit("*="), "==")); })); rt_truth(_or706) ? _or706 : (rt_cmp(g_gtok, v_str_lit("/="), "==")); })); rt_truth(_or707) ? _or707 : (rt_cmp(g_gtok, v_str_lit("%="), "==")); }))) {
(*l_cop) = rt_strcut(g_gtok, v_int(0), v_int(1));
}
if (rt_truth(({ Val _or708 = (rt_cmp(g_gtok, v_str_lit("="), "==")); rt_truth(_or708) ? _or708 : (rt_cmp((*l_cop), v_str_lit(""), "!=")); }))) {
l_ak = rt_box_new(g_gassign_kind);
l_an = rt_box_new(g_gassign_name);
l_ar = rt_box_new(g_gassign_raw);
l_ab = rt_box_new(g_gassign_base);
l_ap = rt_box_new(g_gassign_prop);
l_ai = rt_box_new(g_gassign_idx);
if (rt_truth(rt_cmp((*l_ak), v_str_lit("var"), "=="))) {
if (rt_truth(({ Val _bo159 = rt_list_has(g_gconsts, (*l_ar)); Val _bo160 = v_int(1); rt_cmp(_bo159, _bo160, "=="); }))) {
Val _pv709 = g_gname;
Val _pv710 = v_str_lit(": 第");
Val _pv711 = ({ rt_trace_push("mi_line_at", 6095); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv712 = v_str_lit("行: 常量 ");
Val _pv713 = (*l_ar);
Val _pv714 = v_str_lit(" 不可修改（const 声明后只能读）");
rt_print_val(_pv709); rt_print_sep(); rt_print_val(_pv710); rt_print_sep(); rt_print_val(_pv711); rt_print_sep(); rt_print_val(_pv712); rt_print_sep(); rt_print_val(_pv713); rt_print_sep(); rt_print_val(_pv714); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
}
if (rt_truth(rt_cmp(({ rt_trace_push("mi_is_declared", 6099); Val _tr = c_mi_is_declared((*l_ar)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
Val _pv715 = g_gname;
Val _pv716 = v_str_lit(": 第");
Val _pv717 = ({ rt_trace_push("mi_line_at", 6100); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv718 = v_str_lit("行: 变量");
Val _pv719 = (*l_ar);
Val _pv720 = v_str_lit("未声明；首次赋值请写 var");
Val _pv721 = (*l_ar);
Val _pv722 = v_str_lit("= ...");
rt_print_val(_pv715); rt_print_sep(); rt_print_val(_pv716); rt_print_sep(); rt_print_val(_pv717); rt_print_sep(); rt_print_val(_pv718); rt_print_sep(); rt_print_val(_pv719); rt_print_sep(); rt_print_val(_pv720); rt_print_sep(); rt_print_val(_pv721); rt_print_sep(); rt_print_val(_pv722); rt_print_nl();
g_grc = v_int(2);
g_gfail = v_bool(1);
return v_bool(0);
}
}
({ rt_trace_push("scan", 6105); Val _tr = c_scan(); rt_trace_pop(); _tr; });
l_ev = rt_box_new(({ rt_trace_push("parse_expr", 6106); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
l_opfn = rt_box_new(v_str_lit("rt_add"));
if (rt_truth(rt_cmp((*l_cop), v_str_lit("-"), "=="))) {
(*l_opfn) = v_str_lit("rt_sub");
}
if (rt_truth(rt_cmp((*l_cop), v_str_lit("*"), "=="))) {
(*l_opfn) = v_str_lit("rt_mul");
}
if (rt_truth(rt_cmp((*l_cop), v_str_lit("/"), "=="))) {
(*l_opfn) = v_str_lit("rt_div");
}
if (rt_truth(rt_cmp((*l_cop), v_str_lit("%"), "=="))) {
(*l_opfn) = v_str_lit("rt_mod");
}
if (rt_truth(rt_cmp((*l_ak), v_str_lit("prop"), "=="))) {
l_curp = rt_box_new(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_getattr("), (*l_ab)), v_str_lit(", \"")), (*l_ap)), v_str_lit("\")")));
if (rt_truth(rt_cmp((*l_cop), v_str_lit(""), "!="))) {
(*l_ev) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_opfn), v_str_lit("(")), (*l_curp)), v_str_lit(", ")), (*l_ev)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_ab), v_str_lit("self"), "=="))) {
({ rt_trace_push("out", 6122); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_objset("), (*l_ab)), v_str_lit(", \"")), (*l_ap)), v_str_lit("\", ")), (*l_ev)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
({ rt_trace_push("out", 6124); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_setattr("), (*l_ab)), v_str_lit(", \"")), (*l_ap)), v_str_lit("\", ")), (*l_ev)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
}
else {
if (rt_truth(rt_cmp((*l_ak), v_str_lit("var"), "=="))) {
if (rt_truth(rt_not(g_ginfunc))) {
({ rt_trace_push("add_var", 6128); Val _tr = c_add_var((*l_ar)); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp((*l_cop), v_str_lit(""), "!="))) {
(*l_ev) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_opfn), v_str_lit("(")), (*l_an)), v_str_lit(", ")), (*l_ev)), v_str_lit(")"));
}
({ rt_trace_push("out", 6131); Val _tr = c_out(rt_add(rt_add(rt_add((*l_an), v_str_lit(" = ")), (*l_ev)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
else {
if (rt_truth(rt_cmp((*l_ak), v_str_lit("idx"), "=="))) {
if (rt_truth(rt_cmp((*l_cop), v_str_lit(""), "!="))) {
(*l_ev) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_opfn), v_str_lit("(rt_index(")), (*l_ab)), v_str_lit(", ")), (*l_ai)), v_str_lit("), ")), (*l_ev)), v_str_lit(")"));
}
({ rt_trace_push("out", 6136); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_arr_set("), (*l_ab)), v_str_lit(", ")), (*l_ai)), v_str_lit(", ")), (*l_ev)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
Val _pv723 = g_gname;
Val _pv724 = v_str_lit(": 第");
Val _pv725 = ({ rt_trace_push("mi_line_at", 6137); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv726 = v_str_lit("行: 不能赋值的表达式");
rt_print_val(_pv723); rt_print_sep(); rt_print_val(_pv724); rt_print_sep(); rt_print_val(_pv725); rt_print_sep(); rt_print_val(_pv726); rt_print_nl();
g_gfail = v_bool(1);
}
}
}
return v_bool(1);
}
if (rt_truth(g_ginfunc)) {
if (rt_truth(rt_cmp(g_gbdepth, v_int(1), "=="))) {
g_gexprpos = ({ rt_trace_push("gf_len", 6144); Val _tr = c_gf_len(); rt_trace_pop(); _tr; });
g_gexprd = v_int(1);
}
else {
g_gexprd = v_int(0);
}
}
({ rt_trace_push("out", 6148); Val _tr = c_out(rt_add((*l_e0), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
return v_bool(1);
}
Val _pv727 = g_gname;
Val _pv728 = v_str_lit(": 第");
Val _pv729 = ({ rt_trace_push("mi_line_at", 6149); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv730 = v_str_lit("行: 无法识别的语句 [");
Val _pv731 = (*l_t);
Val _pv732 = v_str_lit("] type=");
Val _pv733 = g_gtype;
Val _pv734 = v_str_lit(" pos=");
Val _pv735 = g_gpos;
rt_print_val(_pv727); rt_print_sep(); rt_print_val(_pv728); rt_print_sep(); rt_print_val(_pv729); rt_print_sep(); rt_print_val(_pv730); rt_print_sep(); rt_print_val(_pv731); rt_print_sep(); rt_print_val(_pv732); rt_print_sep(); rt_print_val(_pv733); rt_print_sep(); rt_print_val(_pv734); rt_print_sep(); rt_print_val(_pv735); rt_print_nl();
g_gfail = v_bool(1);
return v_bool(0);
return v_null();
}
static Val wrap_c_gen_stmt(void *env, Val *args) { (void)env; (void)args; return c_gen_stmt(); }
static Fn fob_c_gen_stmt = {wrap_c_gen_stmt, 0, 0, 0, "gen_stmt"};
static Val c_next_arg() {
Val *l_n = NULL;
Val *l_c3 = NULL;
Val *l_stq = NULL;
Val *l_st = NULL;
l_n = rt_box_new(rt_len(g_gargs));
while (rt_truth(rt_cmp(g_gp2, (*l_n), "<"))) {
l_c3 = rt_box_new(rt_strcut(g_gargs, g_gp2, rt_add(g_gp2, v_int(1))));
if (rt_truth(({ Val _or738 = (({ Val _or737 = (({ Val _or736 = (rt_cmp((*l_c3), v_str_lit(" "), "==")); rt_truth(_or736) ? _or736 : (rt_cmp((*l_c3), v_str_lit("\t"), "==")); })); rt_truth(_or737) ? _or737 : (rt_cmp((*l_c3), v_str_lit("\r"), "==")); })); rt_truth(_or738) ? _or738 : (rt_cmp((*l_c3), v_str_lit("\n"), "==")); }))) {
g_gp2 = rt_add(g_gp2, v_int(1));
}
else {
break;
}
}
if (rt_truth(rt_cmp(g_gp2, (*l_n), ">="))) {
g_gt2 = v_str_lit("");
return v_bool(1);
}
if (rt_truth(rt_cmp(rt_strcut(g_gargs, g_gp2, rt_add(g_gp2, v_int(1))), v_str_lit("\""), "=="))) {
g_gp2 = rt_add(g_gp2, v_int(1));
l_stq = rt_box_new(g_gp2);
while (rt_truth(rt_cmp(g_gp2, (*l_n), "<"))) {
if (rt_truth(rt_cmp(rt_strcut(g_gargs, g_gp2, rt_add(g_gp2, v_int(1))), v_str_lit("\""), "=="))) {
break;
}
g_gp2 = rt_add(g_gp2, v_int(1));
}
g_gt2 = rt_strcut(g_gargs, (*l_stq), g_gp2);
if (rt_truth(rt_cmp(g_gp2, (*l_n), "<"))) {
g_gp2 = rt_add(g_gp2, v_int(1));
}
return v_bool(1);
}
l_st = rt_box_new(g_gp2);
while (rt_truth(rt_cmp(g_gp2, (*l_n), "<"))) {
l_c3 = rt_box_new(rt_strcut(g_gargs, g_gp2, rt_add(g_gp2, v_int(1))));
if (rt_truth(({ Val _or741 = (({ Val _or740 = (({ Val _or739 = (rt_cmp((*l_c3), v_str_lit(" "), "==")); rt_truth(_or739) ? _or739 : (rt_cmp((*l_c3), v_str_lit("\t"), "==")); })); rt_truth(_or740) ? _or740 : (rt_cmp((*l_c3), v_str_lit("\r"), "==")); })); rt_truth(_or741) ? _or741 : (rt_cmp((*l_c3), v_str_lit("\n"), "==")); }))) {
break;
}
g_gp2 = rt_add(g_gp2, v_int(1));
}
g_gt2 = rt_strcut(g_gargs, (*l_st), g_gp2);
return v_bool(1);
return v_null();
}
static Val wrap_c_next_arg(void *env, Val *args) { (void)env; (void)args; return c_next_arg(); }
static Fn fob_c_next_arg = {wrap_c_next_arg, 0, 0, 0, "next_arg"};
static Val c_mi_is_word(Val p0) {
Val *l_c = rt_box_new(p0);
if (rt_truth(rt_cmp((*l_c), v_str_lit(""), "=="))) {
return v_bool(0);
}
if (rt_truth(({ Val _an742 = (rt_cmp((*l_c), v_str_lit("a"), ">=")); rt_truth(_an742) ? (rt_cmp((*l_c), v_str_lit("z"), "<=")) : _an742; }))) {
return v_bool(1);
}
if (rt_truth(({ Val _an743 = (rt_cmp((*l_c), v_str_lit("A"), ">=")); rt_truth(_an743) ? (rt_cmp((*l_c), v_str_lit("Z"), "<=")) : _an743; }))) {
return v_bool(1);
}
if (rt_truth(({ Val _an744 = (rt_cmp((*l_c), v_str_lit("0"), ">=")); rt_truth(_an744) ? (rt_cmp((*l_c), v_str_lit("9"), "<=")) : _an744; }))) {
return v_bool(1);
}
if (rt_truth(rt_cmp((*l_c), v_str_lit("_"), "=="))) {
return v_bool(1);
}
return v_bool(0);
return v_null();
}
static Val wrap_c_mi_is_word(void *env, Val *args) { (void)env; (void)args; return c_mi_is_word(args[0]); }
static Fn fob_c_mi_is_word = {wrap_c_mi_is_word, 0, 0, 1, "mi_is_word"};
static Val c_mi_replace_word(Val p0, Val p1, Val p2) {
Val *l_s = rt_box_new(p0);
Val *l_old = rt_box_new(p1);
Val *l_rep = rt_box_new(p2);
Val *l_n = NULL;
Val *l_m = NULL;
Val *l_i = NULL;
Val *l_out = NULL;
Val *l_prev = NULL;
Val *l_nxt = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_m = rt_box_new(rt_len((*l_old)));
if (rt_truth(rt_cmp((*l_m), v_int(0), "=="))) {
return (*l_s);
}
l_i = rt_box_new(v_int(0));
l_out = rt_box_new(v_str_lit(""));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
if (rt_truth(({ Val _an745 = (rt_cmp(rt_add((*l_i), (*l_m)), (*l_n), "<=")); rt_truth(_an745) ? (rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), (*l_m))), (*l_old), "==")) : _an745; }))) {
l_prev = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_i), v_int(0), ">"))) {
(*l_prev) = rt_strcut((*l_s), rt_sub((*l_i), v_int(1)), (*l_i));
}
l_nxt = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(rt_add((*l_i), (*l_m)), (*l_n), "<"))) {
(*l_nxt) = rt_strcut((*l_s), rt_add((*l_i), (*l_m)), rt_add(rt_add((*l_i), (*l_m)), v_int(1)));
}
if (rt_truth(({ Val _an746 = (rt_not(({ rt_trace_push("mi_is_word", 6221); Val _tr = c_mi_is_word((*l_prev)); rt_trace_pop(); _tr; }))); rt_truth(_an746) ? (rt_not(({ rt_trace_push("mi_is_word", 6222); Val _tr = c_mi_is_word((*l_nxt)); rt_trace_pop(); _tr; }))) : _an746; }))) {
(*l_out) = rt_add((*l_out), (*l_rep));
(*l_i) = rt_add((*l_i), (*l_m));
}
else {
(*l_out) = rt_add((*l_out), rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
(*l_i) = rt_add((*l_i), v_int(1));
}
}
else {
(*l_out) = rt_add((*l_out), rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
(*l_i) = rt_add((*l_i), v_int(1));
}
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_replace_word(void *env, Val *args) { (void)env; (void)args; return c_mi_replace_word(args[0], args[1], args[2]); }
static Fn fob_c_mi_replace_word = {wrap_c_mi_replace_word, 0, 0, 3, "mi_replace_word"};
static Val c_mi_trim(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
Val *l_a = NULL;
Val *l_b0 = NULL;
Val *l_b = NULL;
Val *l_b1 = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_a = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_a), (*l_n), "<"))) {
l_b0 = rt_box_new(rt_strbyte((*l_s), (*l_a)));
if (rt_truth(({ Val _or749 = (({ Val _or748 = (({ Val _or747 = (rt_cmp((*l_b0), v_int(32), "==")); rt_truth(_or747) ? _or747 : (rt_cmp((*l_b0), v_int(9), "==")); })); rt_truth(_or748) ? _or748 : (rt_cmp((*l_b0), v_int(13), "==")); })); rt_truth(_or749) ? _or749 : (rt_cmp((*l_b0), v_int(10), "==")); }))) {
(*l_a) = rt_add((*l_a), v_int(1));
}
else {
break;
}
}
l_b = rt_box_new((*l_n));
while (rt_truth(rt_cmp((*l_b), (*l_a), ">"))) {
l_b1 = rt_box_new(rt_strbyte((*l_s), rt_sub((*l_b), v_int(1))));
if (rt_truth(({ Val _or752 = (({ Val _or751 = (({ Val _or750 = (rt_cmp((*l_b1), v_int(32), "==")); rt_truth(_or750) ? _or750 : (rt_cmp((*l_b1), v_int(9), "==")); })); rt_truth(_or751) ? _or751 : (rt_cmp((*l_b1), v_int(13), "==")); })); rt_truth(_or752) ? _or752 : (rt_cmp((*l_b1), v_int(10), "==")); }))) {
(*l_b) = rt_sub((*l_b), v_int(1));
}
else {
break;
}
}
if (rt_truth(({ Val _an753 = (rt_cmp((*l_a), v_int(0), "==")); rt_truth(_an753) ? (rt_cmp((*l_b), (*l_n), "==")) : _an753; }))) {
return (*l_s);
}
return rt_strcut((*l_s), (*l_a), (*l_b));
return v_null();
}
static Val wrap_c_mi_trim(void *env, Val *args) { (void)env; (void)args; return c_mi_trim(args[0]); }
static Fn fob_c_mi_trim = {wrap_c_mi_trim, 0, 0, 1, "mi_trim"};
static Val c_mi_dir_of(Val p0) {
Val *l_p = rt_box_new(p0);
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_c = NULL;
l_n = rt_box_new(rt_len((*l_p)));
l_i = rt_box_new(rt_sub((*l_n), v_int(1)));
while (rt_truth(rt_cmp((*l_i), v_int(0), ">="))) {
l_c = rt_box_new(rt_strcut((*l_p), (*l_i), rt_add((*l_i), v_int(1))));
if (rt_truth(({ Val _or754 = (rt_cmp((*l_c), v_str_lit("/"), "==")); rt_truth(_or754) ? _or754 : (rt_cmp((*l_c), v_str_lit("\\"), "==")); }))) {
return rt_strcut((*l_p), v_int(0), rt_add((*l_i), v_int(1)));
}
(*l_i) = rt_sub((*l_i), v_int(1));
}
return v_str_lit("");
return v_null();
}
static Val wrap_c_mi_dir_of(void *env, Val *args) { (void)env; (void)args; return c_mi_dir_of(args[0]); }
static Fn fob_c_mi_dir_of = {wrap_c_mi_dir_of, 0, 0, 1, "mi_dir_of"};
static Val c_mi_sanitize(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_out = NULL;
Val *l_c = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_i = rt_box_new(v_int(0));
l_out = rt_box_new(v_str_lit(""));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
l_c = rt_box_new(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
if (rt_truth(({ rt_trace_push("mi_is_word", 6270); Val _tr = c_mi_is_word((*l_c)); rt_trace_pop(); _tr; }))) {
(*l_out) = rt_add((*l_out), (*l_c));
}
else {
(*l_out) = rt_add((*l_out), v_str_lit("_"));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_sanitize(void *env, Val *args) { (void)env; (void)args; return c_mi_sanitize(args[0]); }
static Fn fob_c_mi_sanitize = {wrap_c_mi_sanitize, 0, 0, 1, "mi_sanitize"};
static Val c_mi_replace_dots(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_out = NULL;
Val *l_c = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_i = rt_box_new(v_int(0));
l_out = rt_box_new(v_str_lit(""));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
l_c = rt_box_new(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
if (rt_truth(rt_cmp((*l_c), v_str_lit("."), "=="))) {
(*l_out) = rt_add((*l_out), v_str_lit("/"));
}
else {
(*l_out) = rt_add((*l_out), (*l_c));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_replace_dots(void *env, Val *args) { (void)env; (void)args; return c_mi_replace_dots(args[0]); }
static Fn fob_c_mi_replace_dots = {wrap_c_mi_replace_dots, 0, 0, 1, "mi_replace_dots"};
static Val c_mi_strip_header(Val p0) {
Val *l_src = rt_box_new(p0);
Val *l_nl = NULL;
if (rt_truth(({ Val _bo161 = rt_strfind((*l_src), v_str_lit("important"), v_int(0)); Val _bo162 = v_int(0); rt_cmp(_bo161, _bo162, "=="); }))) {
l_nl = rt_box_new(rt_strfind((*l_src), v_str_lit("\n"), v_int(0)));
if (rt_truth(rt_cmp((*l_nl), v_int(0), ">="))) {
return rt_strcut((*l_src), rt_add((*l_nl), v_int(1)), rt_len((*l_src)));
}
return v_str_lit("");
}
return (*l_src);
return v_null();
}
static Val wrap_c_mi_strip_header(void *env, Val *args) { (void)env; (void)args; return c_mi_strip_header(args[0]); }
static Fn fob_c_mi_strip_header = {wrap_c_mi_strip_header, 0, 0, 1, "mi_strip_header"};
static Val c_mi_strip_export(Val p0) {
Val *l_src = rt_box_new(p0);
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_out = NULL;
Val *l_end = NULL;
Val *l_line = NULL;
Val *l_se_t = NULL;
Val *l_se_b = NULL;
l_n = rt_box_new(rt_len((*l_src)));
l_i = rt_box_new(v_int(0));
l_out = rt_box_new(v_str_lit(""));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
l_end = rt_box_new(({ rt_trace_push("mi_eol", 6303); Val _tr = c_mi_eol((*l_src), (*l_i)); rt_trace_pop(); _tr; }));
l_line = rt_box_new(rt_strcut((*l_src), (*l_i), (*l_end)));
if (rt_truth(({ Val _bo163 = rt_strfind(({ rt_trace_push("mi_trim", 6304); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }), v_str_lit("export "), v_int(0)); Val _bo164 = v_int(0); rt_cmp(_bo163, _bo164, "!="); }))) {
(*l_out) = rt_add((*l_out), (*l_line));
if (rt_truth(rt_cmp((*l_end), (*l_n), "<"))) {
(*l_out) = rt_add((*l_out), v_str_lit("\n"));
}
}
else {
l_se_t = rt_box_new(({ rt_trace_push("mi_trim", 6313); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }));
l_se_b = rt_box_new(rt_strcut((*l_se_t), v_int(7), rt_len((*l_se_t))));
if (rt_truth(({ Val _bo165 = rt_strfind((*l_se_b), v_str_lit(" "), v_int(0)); Val _bo166 = v_int(0); rt_cmp(_bo165, _bo166, "<"); }))) {
(*l_out) = (*l_out);
}
else {
(*l_out) = rt_add(rt_add((*l_out), ({ rt_trace_push("mi_indent_of", 6318); Val _tr = c_mi_indent_of((*l_line)); rt_trace_pop(); _tr; })), (*l_se_b));
if (rt_truth(rt_cmp((*l_end), (*l_n), "<"))) {
(*l_out) = rt_add((*l_out), v_str_lit("\n"));
}
}
}
(*l_i) = rt_add((*l_end), v_int(1));
if (rt_truth(rt_cmp((*l_end), (*l_n), ">="))) {
break;
}
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_strip_export(void *env, Val *args) { (void)env; (void)args; return c_mi_strip_export(args[0]); }
static Fn fob_c_mi_strip_export = {wrap_c_mi_strip_export, 0, 0, 1, "mi_strip_export"};
static Val c_mi_ident_list(Val p0) {
Val *l_rest = rt_box_new(p0);
Val *l_out = NULL;
Val *l_j = NULL;
Val *l_cur = NULL;
Val *l_ok = NULL;
Val *l_ch = NULL;
Val *l_name2 = NULL;
Val *l_k = NULL;
l_out = rt_box_new(v_str_lit("|"));
l_j = rt_box_new(v_int(0));
l_cur = rt_box_new(v_str_lit(""));
l_ok = rt_box_new(v_int(1));
while (rt_truth(rt_cmp((*l_j), rt_len((*l_rest)), "<="))) {
l_ch = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_j), rt_len((*l_rest)), "<"))) {
(*l_ch) = rt_strcut((*l_rest), (*l_j), rt_add((*l_j), v_int(1)));
}
if (rt_truth(({ Val _or755 = (rt_cmp((*l_ch), v_str_lit(","), "==")); rt_truth(_or755) ? _or755 : (rt_cmp((*l_j), rt_len((*l_rest)), ">=")); }))) {
l_name2 = rt_box_new(({ rt_trace_push("mi_trim", 6339); Val _tr = c_mi_trim((*l_cur)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_name2)), v_int(0), "=="))) {
(*l_ok) = v_int(0);
}
else {
l_k = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_k), rt_len((*l_name2)), "<"))) {
if (rt_truth(rt_cmp(({ rt_trace_push("mi_is_word", 6344); Val _tr = c_mi_is_word(rt_strcut((*l_name2), (*l_k), rt_add((*l_k), v_int(1)))); rt_trace_pop(); _tr; }), v_bool(0), "=="))) {
(*l_ok) = v_int(0);
}
(*l_k) = rt_add((*l_k), v_int(1));
}
(*l_out) = rt_add(rt_add((*l_out), (*l_name2)), v_str_lit("|"));
}
(*l_cur) = v_str_lit("");
}
else {
(*l_cur) = rt_add((*l_cur), (*l_ch));
}
(*l_j) = rt_add((*l_j), v_int(1));
}
if (rt_truth(rt_cmp((*l_ok), v_int(0), "=="))) {
return v_str_lit("");
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_ident_list(void *env, Val *args) { (void)env; (void)args; return c_mi_ident_list(args[0]); }
static Fn fob_c_mi_ident_list = {wrap_c_mi_ident_list, 0, 0, 1, "mi_ident_list"};
static Val c_mi_syms_merge(Val p0, Val p1) {
Val *l_a = rt_box_new(p0);
Val *l_b = rt_box_new(p1);
Val *l_out = NULL;
Val *l_list = NULL;
Val *l_j = NULL;
Val *l_bar = NULL;
Val *l_name2 = NULL;
l_out = rt_box_new((*l_a));
l_list = rt_box_new(rt_strcut((*l_b), v_int(1), rt_len((*l_b))));
l_j = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_j), rt_len((*l_list)), "<"))) {
l_bar = rt_box_new(rt_strfind(rt_strcut((*l_list), (*l_j), rt_len((*l_list))), v_str_lit("|"), v_int(0)));
if (rt_truth(rt_cmp((*l_bar), v_int(0), "<"))) {
break;
}
l_name2 = rt_box_new(rt_strcut((*l_list), (*l_j), rt_add((*l_j), (*l_bar))));
if (rt_truth(({ Val _an756 = (rt_cmp(rt_len((*l_name2)), v_int(0), ">")); rt_truth(_an756) ? (({ Val _bo167 = rt_list_has((*l_out), (*l_name2)); Val _bo168 = v_int(0); rt_cmp(_bo167, _bo168, "=="); })) : _an756; }))) {
(*l_out) = rt_add(rt_add((*l_out), (*l_name2)), v_str_lit("|"));
}
(*l_j) = rt_add(rt_add((*l_j), (*l_bar)), v_int(1));
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_syms_merge(void *env, Val *args) { (void)env; (void)args; return c_mi_syms_merge(args[0], args[1]); }
static Fn fob_c_mi_syms_merge = {wrap_c_mi_syms_merge, 0, 0, 2, "mi_syms_merge"};
static Val c_mi_export_symbols(Val p0) {
Val *l_src = rt_box_new(p0);
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_out = NULL;
Val *l_end = NULL;
Val *l_line = NULL;
Val *l_t = NULL;
Val *l_rest = NULL;
Val *l_got = NULL;
l_n = rt_box_new(rt_len((*l_src)));
l_i = rt_box_new(v_int(0));
l_out = rt_box_new(v_str_lit("|"));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
l_end = rt_box_new(({ rt_trace_push("mi_eol", 6377); Val _tr = c_mi_eol((*l_src), (*l_i)); rt_trace_pop(); _tr; }));
l_line = rt_box_new(rt_strcut((*l_src), (*l_i), (*l_end)));
l_t = rt_box_new(({ rt_trace_push("mi_trim", 6379); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _bo169 = rt_strfind((*l_t), v_str_lit("export "), v_int(0)); Val _bo170 = v_int(0); rt_cmp(_bo169, _bo170, "=="); }))) {
l_rest = rt_box_new(({ rt_trace_push("mi_trim", 6385); Val _tr = c_mi_trim(rt_strcut((*l_t), v_int(7), rt_len((*l_t)))); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _an758 = (({ Val _an757 = (({ Val _bo171 = rt_strfind((*l_rest), v_str_lit("def "), v_int(0)); Val _bo172 = v_int(0); rt_cmp(_bo171, _bo172, "!="); })); rt_truth(_an757) ? (({ Val _bo173 = rt_strfind((*l_rest), v_str_lit("var "), v_int(0)); Val _bo174 = v_int(0); rt_cmp(_bo173, _bo174, "!="); })) : _an757; })); rt_truth(_an758) ? (({ Val _bo175 = rt_strfind((*l_rest), v_str_lit("class "), v_int(0)); Val _bo176 = v_int(0); rt_cmp(_bo175, _bo176, "!="); })) : _an758; }))) {
l_got = rt_box_new(({ rt_trace_push("mi_ident_list", 6387); Val _tr = c_mi_ident_list((*l_rest)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_got)), v_int(1), ">"))) {
(*l_out) = rt_add((*l_out), rt_strcut((*l_got), v_int(1), rt_len((*l_got))));
}
}
}
(*l_i) = rt_add((*l_end), v_int(1));
if (rt_truth(rt_cmp((*l_end), (*l_n), ">="))) {
break;
}
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_export_symbols(void *env, Val *args) { (void)env; (void)args; return c_mi_export_symbols(args[0]); }
static Fn fob_c_mi_export_symbols = {wrap_c_mi_export_symbols, 0, 0, 1, "mi_export_symbols"};
static Val c_mi_ctype(Val p0) {
Val *l_t = rt_box_new(p0);
if (rt_truth(rt_cmp((*l_t), v_str_lit("int"), "=="))) {
return v_str_lit("long long");
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("float"), "=="))) {
return v_str_lit("double");
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("bool"), "=="))) {
return v_str_lit("int");
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("str"), "=="))) {
return v_str_lit("const char *");
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("size_t"), "=="))) {
return v_str_lit("size_t");
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("void"), "=="))) {
return v_str_lit("void");
}
return v_str_lit("");
return v_null();
}
static Val wrap_c_mi_ctype(void *env, Val *args) { (void)env; (void)args; return c_mi_ctype(args[0]); }
static Fn fob_c_mi_ctype = {wrap_c_mi_ctype, 0, 0, 1, "mi_ctype"};
static Val c_mi_toval(Val p0, Val p1) {
Val *l_t = rt_box_new(p0);
Val *l_a = rt_box_new(p1);
if (rt_truth(rt_cmp((*l_t), v_str_lit("int"), "=="))) {
return rt_add(rt_add(v_str_lit("v_int("), (*l_a)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("float"), "=="))) {
return rt_add(rt_add(v_str_lit("v_float("), (*l_a)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("bool"), "=="))) {
return rt_add(rt_add(v_str_lit("v_bool("), (*l_a)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("str"), "=="))) {
return rt_add(rt_add(v_str_lit("v_str("), (*l_a)), v_str_lit(")"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("size_t"), "=="))) {
return rt_add(rt_add(v_str_lit("v_int((long long)"), (*l_a)), v_str_lit(")"));
}
return v_str_lit("v_null()");
return v_null();
}
static Val wrap_c_mi_toval(void *env, Val *args) { (void)env; (void)args; return c_mi_toval(args[0], args[1]); }
static Fn fob_c_mi_toval = {wrap_c_mi_toval, 0, 0, 2, "mi_toval"};
static Val c_mi_fromval(Val p0, Val p1) {
Val *l_t = rt_box_new(p0);
Val *l_e = rt_box_new(p1);
if (rt_truth(rt_cmp((*l_t), v_str_lit("int"), "=="))) {
return rt_add(rt_add(v_str_lit("return rt_int("), (*l_e)), v_str_lit(");"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("float"), "=="))) {
return rt_add(rt_add(v_str_lit("return rt_num("), (*l_e)), v_str_lit(");"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("bool"), "=="))) {
return rt_add(rt_add(v_str_lit("return rt_truth("), (*l_e)), v_str_lit(");"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("str"), "=="))) {
return rt_add(rt_add(v_str_lit("return strdup(rt_str_of("), (*l_e)), v_str_lit("));"));
}
if (rt_truth(rt_cmp((*l_t), v_str_lit("size_t"), "=="))) {
return rt_add(rt_add(v_str_lit("return (size_t)rt_int("), (*l_e)), v_str_lit(");"));
}
return v_str_lit("return;");
return v_null();
}
static Val wrap_c_mi_fromval(void *env, Val *args) { (void)env; (void)args; return c_mi_fromval(args[0], args[1]); }
static Fn fob_c_mi_fromval = {wrap_c_mi_fromval, 0, 0, 2, "mi_fromval"};
static Val c_mi_export_defs(Val p0) {
Val *l_src = rt_box_new(p0);
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_out = NULL;
Val *l_end = NULL;
Val *l_line = NULL;
Val *l_t = NULL;
Val *l_rest = NULL;
Val *l_k1 = NULL;
Val *l_k2 = NULL;
Val *l_nm = NULL;
Val *l_ps = NULL;
Val *l_tail = NULL;
Val *l_rt = NULL;
Val *l_ka = NULL;
Val *l_raw = NULL;
Val *l_ty = NULL;
Val *l_j = NULL;
Val *l_cur = NULL;
Val *l_ch = NULL;
Val *l_one = NULL;
Val *l_kc = NULL;
Val *l_tt = NULL;
l_n = rt_box_new(rt_len((*l_src)));
l_i = rt_box_new(v_int(0));
l_out = rt_box_new(v_str_lit("|"));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
l_end = rt_box_new(({ rt_trace_push("mi_eol", 6447); Val _tr = c_mi_eol((*l_src), (*l_i)); rt_trace_pop(); _tr; }));
l_line = rt_box_new(rt_strcut((*l_src), (*l_i), (*l_end)));
l_t = rt_box_new(({ rt_trace_push("mi_trim", 6449); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _bo177 = rt_strfind((*l_t), v_str_lit("export def "), v_int(0)); Val _bo178 = v_int(0); rt_cmp(_bo177, _bo178, "=="); }))) {
l_rest = rt_box_new(rt_strcut((*l_t), v_int(11), rt_len((*l_t))));
l_k1 = rt_box_new(rt_strfind((*l_rest), v_str_lit("("), v_int(0)));
l_k2 = rt_box_new(rt_strfind((*l_rest), v_str_lit(")"), v_int(0)));
if (rt_truth(({ Val _an759 = (rt_cmp((*l_k1), v_int(0), ">")); rt_truth(_an759) ? (rt_cmp((*l_k2), (*l_k1), ">")) : _an759; }))) {
l_nm = rt_box_new(({ rt_trace_push("mi_trim", 6455); Val _tr = c_mi_trim(rt_strcut((*l_rest), v_int(0), (*l_k1))); rt_trace_pop(); _tr; }));
l_ps = rt_box_new(({ rt_trace_push("mi_trim", 6456); Val _tr = c_mi_trim(rt_strcut((*l_rest), rt_add((*l_k1), v_int(1)), (*l_k2))); rt_trace_pop(); _tr; }));
l_tail = rt_box_new(rt_strcut((*l_rest), rt_add((*l_k2), v_int(1)), rt_len((*l_rest))));
l_rt = rt_box_new(v_str_lit("void"));
l_ka = rt_box_new(rt_strfind((*l_tail), v_str_lit("->"), v_int(0)));
if (rt_truth(rt_cmp((*l_ka), v_int(0), ">="))) {
l_raw = rt_box_new(({ rt_trace_push("mi_trim", 6461); Val _tr = c_mi_trim(rt_strcut((*l_tail), rt_add((*l_ka), v_int(2)), rt_len((*l_tail)))); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _bo179 = rt_strfind((*l_raw), v_str_lit("{"), v_int(0)); Val _bo180 = v_int(0); rt_cmp(_bo179, _bo180, ">="); }))) {
(*l_raw) = ({ rt_trace_push("mi_trim", 6463); Val _tr = c_mi_trim(rt_strcut((*l_raw), v_int(0), rt_strfind((*l_raw), v_str_lit("{"), v_int(0)))); rt_trace_pop(); _tr; });
}
(*l_rt) = (*l_raw);
}
l_ty = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp(rt_len((*l_ps)), v_int(0), ">"))) {
l_j = rt_box_new(v_int(0));
l_cur = rt_box_new(v_str_lit(""));
while (rt_truth(rt_cmp((*l_j), rt_len((*l_ps)), "<="))) {
l_ch = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_j), rt_len((*l_ps)), "<"))) {
(*l_ch) = rt_strcut((*l_ps), (*l_j), rt_add((*l_j), v_int(1)));
}
if (rt_truth(({ Val _or760 = (rt_cmp((*l_ch), v_str_lit(","), "==")); rt_truth(_or760) ? _or760 : (rt_cmp((*l_j), rt_len((*l_ps)), ">=")); }))) {
l_one = rt_box_new(({ rt_trace_push("mi_trim", 6474); Val _tr = c_mi_trim((*l_cur)); rt_trace_pop(); _tr; }));
(*l_cur) = v_str_lit("");
if (rt_truth(rt_cmp(rt_len((*l_one)), v_int(0), ">"))) {
l_kc = rt_box_new(rt_strfind((*l_one), v_str_lit(":"), v_int(0)));
l_tt = rt_box_new(v_str_lit("?"));
if (rt_truth(rt_cmp((*l_kc), v_int(0), ">="))) {
(*l_tt) = ({ rt_trace_push("mi_trim", 6480); Val _tr = c_mi_trim(rt_strcut((*l_one), rt_add((*l_kc), v_int(1)), rt_len((*l_one)))); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(rt_len((*l_ty)), v_int(0), ">"))) {
(*l_ty) = rt_add((*l_ty), v_str_lit(","));
}
(*l_ty) = rt_add((*l_ty), (*l_tt));
}
}
else {
(*l_cur) = rt_add((*l_cur), (*l_ch));
}
(*l_j) = rt_add((*l_j), v_int(1));
}
}
(*l_out) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_out), (*l_nm)), v_str_lit(":")), (*l_ty)), v_str_lit(":")), (*l_rt)), v_str_lit("|"));
}
}
(*l_i) = rt_add((*l_end), v_int(1));
if (rt_truth(rt_cmp((*l_end), (*l_n), ">="))) {
break;
}
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_export_defs(void *env, Val *args) { (void)env; (void)args; return c_mi_export_defs(args[0]); }
static Fn fob_c_mi_export_defs = {wrap_c_mi_export_defs, 0, 0, 1, "mi_export_defs"};
static Val c_mi_wrap_one(Val p0, Val p1, Val p2) {
Val *l_nm = rt_box_new(p0);
Val *l_ty = rt_box_new(p1);
Val *l_rt = rt_box_new(p2);
Val *l_cty = NULL;
Val *l_sig = NULL;
Val *l_cargs = NULL;
Val *l_k = NULL;
Val *l_cur = NULL;
Val *l_idx = NULL;
Val *l_bad = NULL;
Val *l_ch = NULL;
Val *l_one = NULL;
Val *l_cc = NULL;
Val *l_an = NULL;
Val *l_body = NULL;
l_cty = rt_box_new(({ rt_trace_push("mi_ctype", 6495); Val _tr = c_mi_ctype((*l_rt)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_cty)), v_int(0), "=="))) {
return rt_add(rt_add(v_str_lit("/* 跳过 "), (*l_nm)), v_str_lit("：返回类型不支持（只能是 int/float/bool/str/size_t/void） */\n"));
}
l_sig = rt_box_new(v_str_lit(""));
l_cargs = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
l_cur = rt_box_new(v_str_lit(""));
l_idx = rt_box_new(v_int(0));
l_bad = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_k), rt_len((*l_ty)), "<="))) {
l_ch = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_k), rt_len((*l_ty)), "<"))) {
(*l_ch) = rt_strcut((*l_ty), (*l_k), rt_add((*l_k), v_int(1)));
}
if (rt_truth(({ Val _or761 = (rt_cmp((*l_ch), v_str_lit(","), "==")); rt_truth(_or761) ? _or761 : (rt_cmp((*l_k), rt_len((*l_ty)), ">=")); }))) {
l_one = rt_box_new(({ rt_trace_push("mi_trim", 6509); Val _tr = c_mi_trim((*l_cur)); rt_trace_pop(); _tr; }));
(*l_cur) = v_str_lit("");
if (rt_truth(rt_cmp(rt_len((*l_one)), v_int(0), ">"))) {
l_cc = rt_box_new(({ rt_trace_push("mi_ctype", 6512); Val _tr = c_mi_ctype((*l_one)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_cc)), v_int(0), "=="))) {
(*l_bad) = v_int(1);
}
else {
l_an = rt_box_new(rt_add(v_str_lit("a"), rt_tostr((*l_idx))));
if (rt_truth(rt_cmp((*l_idx), v_int(0), ">"))) {
(*l_sig) = rt_add((*l_sig), v_str_lit(", "));
(*l_cargs) = rt_add((*l_cargs), v_str_lit(", "));
}
(*l_sig) = rt_add(rt_add(rt_add((*l_sig), (*l_cc)), v_str_lit(" ")), (*l_an));
(*l_cargs) = rt_add((*l_cargs), ({ rt_trace_push("mi_toval", 6521); Val _tr = c_mi_toval((*l_one), (*l_an)); rt_trace_pop(); _tr; }));
(*l_idx) = rt_add((*l_idx), v_int(1));
}
}
}
else {
(*l_cur) = rt_add((*l_cur), (*l_ch));
}
(*l_k) = rt_add((*l_k), v_int(1));
}
if (rt_truth(rt_cmp((*l_bad), v_int(1), "=="))) {
return rt_add(rt_add(v_str_lit("/* 跳过 "), (*l_nm)), v_str_lit("：有参数类型不支持（只能是 int/float/bool/str/size_t） */\n"));
}
if (rt_truth(rt_cmp((*l_idx), v_int(0), "=="))) {
(*l_sig) = v_str_lit("void");
}
g_glibhdr = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_glibhdr, v_str_lit("IMPOR_API ")), (*l_cty)), v_str_lit(" impor_")), (*l_nm)), v_str_lit("(")), (*l_sig)), v_str_lit(");\n"));
l_body = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_rt), v_str_lit("void"), "=="))) {
(*l_body) = rt_add(rt_add(rt_add(rt_add(v_str_lit("    c_"), (*l_nm)), v_str_lit("(")), (*l_cargs)), v_str_lit(");\n    return;\n"));
}
else {
(*l_body) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("    Val _r = c_"), (*l_nm)), v_str_lit("(")), (*l_cargs)), v_str_lit(");\n    ")), ({ rt_trace_push("mi_fromval", 6534); Val _tr = c_mi_fromval((*l_rt), v_str_lit("_r")); rt_trace_pop(); _tr; })), v_str_lit("\n"));
}
return rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("IMPOR_API "), (*l_cty)), v_str_lit(" impor_")), (*l_nm)), v_str_lit("(")), (*l_sig)), v_str_lit(") {\n")), (*l_body)), v_str_lit("}\n"));
return v_null();
}
static Val wrap_c_mi_wrap_one(void *env, Val *args) { (void)env; (void)args; return c_mi_wrap_one(args[0], args[1], args[2]); }
static Fn fob_c_mi_wrap_one = {wrap_c_mi_wrap_one, 0, 0, 3, "mi_wrap_one"};
static Val c_mi_lib_wrap(Val p0) {
Val *l_defs = rt_box_new(p0);
Val *l_out = NULL;
Val *l_i = NULL;
Val *l_cur = NULL;
Val *l_ch = NULL;
Val *l_entry = NULL;
Val *l_c1 = NULL;
Val *l_rest = NULL;
Val *l_c2 = NULL;
Val *l_nm2 = NULL;
Val *l_ty2 = NULL;
Val *l_rt2 = NULL;
g_glibhdr = v_str_lit("");
l_out = rt_box_new(v_str_lit("\n/* ===== 5.17.12 C ABI 包装：由 imporc --lib 生成，勿手改 ===== */\n"));
(*l_out) = rt_add((*l_out), v_str_lit("#define IMPOR_API __declspec(dllexport)\n#include <stdlib.h>\n#include <string.h>\n"));
l_i = rt_box_new(v_int(0));
l_cur = rt_box_new(v_str_lit(""));
while (rt_truth(rt_cmp((*l_i), rt_len((*l_defs)), "<="))) {
l_ch = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_i), rt_len((*l_defs)), "<"))) {
(*l_ch) = rt_strcut((*l_defs), (*l_i), rt_add((*l_i), v_int(1)));
}
if (rt_truth(({ Val _or762 = (rt_cmp((*l_ch), v_str_lit("|"), "==")); rt_truth(_or762) ? _or762 : (rt_cmp((*l_i), rt_len((*l_defs)), ">=")); }))) {
l_entry = rt_box_new((*l_cur));
(*l_cur) = v_str_lit("");
if (rt_truth(rt_cmp(rt_len((*l_entry)), v_int(0), ">"))) {
l_c1 = rt_box_new(rt_strfind((*l_entry), v_str_lit(":"), v_int(0)));
l_rest = rt_box_new(rt_strcut((*l_entry), rt_add((*l_c1), v_int(1)), rt_len((*l_entry))));
l_c2 = rt_box_new(rt_strfind((*l_rest), v_str_lit(":"), v_int(0)));
l_nm2 = rt_box_new(rt_strcut((*l_entry), v_int(0), (*l_c1)));
l_ty2 = rt_box_new(rt_strcut((*l_rest), v_int(0), (*l_c2)));
l_rt2 = rt_box_new(rt_strcut((*l_rest), rt_add((*l_c2), v_int(1)), rt_len((*l_rest))));
(*l_out) = rt_add((*l_out), ({ rt_trace_push("mi_wrap_one", 6558); Val _tr = c_mi_wrap_one((*l_nm2), (*l_ty2), (*l_rt2)); rt_trace_pop(); _tr; }));
}
}
else {
(*l_cur) = rt_add((*l_cur), (*l_ch));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
(*l_out) = rt_add((*l_out), v_str_lit("IMPOR_API void impor_free_str(const char *s) { (void)s; }\n"));
(*l_out) = rt_add((*l_out), v_str_lit("IMPOR_API void impor_runtime_shutdown(void) { }\n"));
return (*l_out);
return v_null();
}
static Val wrap_c_mi_lib_wrap(void *env, Val *args) { (void)env; (void)args; return c_mi_lib_wrap(args[0]); }
static Fn fob_c_mi_lib_wrap = {wrap_c_mi_lib_wrap, 0, 0, 1, "mi_lib_wrap"};
static Val c_mi_decl_symbols(Val p0) {
Val *l_src = rt_box_new(p0);
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_out = NULL;
Val *l_end = NULL;
Val *l_line = NULL;
Val *l_t = NULL;
Val *l_head = NULL;
Val *l_name2 = NULL;
Val *l_j = NULL;
Val *l_ch = NULL;
l_n = rt_box_new(rt_len((*l_src)));
l_i = rt_box_new(v_int(0));
l_out = rt_box_new(v_str_lit("|"));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
l_end = rt_box_new(({ rt_trace_push("mi_eol", 6571); Val _tr = c_mi_eol((*l_src), (*l_i)); rt_trace_pop(); _tr; }));
l_line = rt_box_new(rt_strcut((*l_src), (*l_i), (*l_end)));
l_t = rt_box_new(({ rt_trace_push("mi_trim", 6575); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len(({ rt_trace_push("mi_indent_of", 6575); Val _tr = c_mi_indent_of((*l_line)); rt_trace_pop(); _tr; })), v_int(0), ">"))) {
(*l_t) = v_str_lit("");
}
l_head = rt_box_new(v_str_lit(""));
if (rt_truth(({ Val _bo181 = rt_strfind((*l_t), v_str_lit("def "), v_int(0)); Val _bo182 = v_int(0); rt_cmp(_bo181, _bo182, "=="); }))) {
(*l_head) = rt_strcut((*l_t), v_int(4), rt_len((*l_t)));
}
else {
if (rt_truth(({ Val _bo183 = rt_strfind((*l_t), v_str_lit("var "), v_int(0)); Val _bo184 = v_int(0); rt_cmp(_bo183, _bo184, "=="); }))) {
(*l_head) = rt_strcut((*l_t), v_int(4), rt_len((*l_t)));
}
}
if (rt_truth(rt_cmp(rt_len((*l_head)), v_int(0), ">"))) {
l_name2 = rt_box_new(v_str_lit(""));
l_j = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_j), rt_len((*l_head)), "<"))) {
l_ch = rt_box_new(rt_strcut((*l_head), (*l_j), rt_add((*l_j), v_int(1))));
if (rt_truth(({ rt_trace_push("mi_is_word", 6589); Val _tr = c_mi_is_word((*l_ch)); rt_trace_pop(); _tr; }))) {
(*l_name2) = rt_add((*l_name2), (*l_ch));
(*l_j) = rt_add((*l_j), v_int(1));
}
else {
break;
}
}
if (rt_truth(({ Val _an763 = (rt_cmp(rt_len((*l_name2)), v_int(0), ">")); rt_truth(_an763) ? (({ Val _bo185 = rt_list_has((*l_out), (*l_name2)); Val _bo186 = v_int(0); rt_cmp(_bo185, _bo186, "=="); })) : _an763; }))) {
(*l_out) = rt_add(rt_add((*l_out), (*l_name2)), v_str_lit("|"));
}
}
(*l_i) = rt_add((*l_end), v_int(1));
if (rt_truth(rt_cmp((*l_end), (*l_n), ">="))) {
break;
}
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_decl_symbols(void *env, Val *args) { (void)env; (void)args; return c_mi_decl_symbols(args[0]); }
static Fn fob_c_mi_decl_symbols = {wrap_c_mi_decl_symbols, 0, 0, 1, "mi_decl_symbols"};
static Val c_mi_mangle_symbols(Val p0, Val p1, Val p2) {
Val *l_src = rt_box_new(p0);
Val *l_syms = rt_box_new(p1);
Val *l_prefix = rt_box_new(p2);
Val *l_out = NULL;
Val *l_list = NULL;
Val *l_j = NULL;
Val *l_bar = NULL;
Val *l_name2 = NULL;
l_out = rt_box_new((*l_src));
l_list = rt_box_new(rt_strcut((*l_syms), v_int(1), rt_len((*l_syms))));
l_j = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_j), rt_len((*l_list)), "<"))) {
l_bar = rt_box_new(rt_strfind(rt_strcut((*l_list), (*l_j), rt_len((*l_list))), v_str_lit("|"), v_int(0)));
if (rt_truth(rt_cmp((*l_bar), v_int(0), "<"))) {
break;
}
l_name2 = rt_box_new(rt_strcut((*l_list), (*l_j), rt_add((*l_j), (*l_bar))));
(*l_out) = ({ rt_trace_push("mi_replace_word", 6610); Val _tr = c_mi_replace_word((*l_out), (*l_name2), rt_add((*l_prefix), (*l_name2))); rt_trace_pop(); _tr; });
(*l_j) = rt_add(rt_add((*l_j), (*l_bar)), v_int(1));
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_mangle_symbols(void *env, Val *args) { (void)env; (void)args; return c_mi_mangle_symbols(args[0], args[1], args[2]); }
static Fn fob_c_mi_mangle_symbols = {wrap_c_mi_mangle_symbols, 0, 0, 3, "mi_mangle_symbols"};
static Val c_mi_attrs_of(Val p0, Val p1) {
Val *l_syms = rt_box_new(p0);
Val *l_prefix = rt_box_new(p1);
Val *l_out = NULL;
Val *l_list = NULL;
Val *l_j = NULL;
Val *l_first = NULL;
Val *l_bar = NULL;
Val *l_name2 = NULL;
l_out = rt_box_new(v_str_lit("{"));
l_list = rt_box_new(rt_strcut((*l_syms), v_int(1), rt_len((*l_syms))));
l_j = rt_box_new(v_int(0));
l_first = rt_box_new(v_bool(1));
while (rt_truth(rt_cmp((*l_j), rt_len((*l_list)), "<"))) {
l_bar = rt_box_new(rt_strfind(rt_strcut((*l_list), (*l_j), rt_len((*l_list))), v_str_lit("|"), v_int(0)));
if (rt_truth(rt_cmp((*l_bar), v_int(0), "<"))) {
break;
}
l_name2 = rt_box_new(rt_strcut((*l_list), (*l_j), rt_add((*l_j), (*l_bar))));
if (rt_truth(rt_not((*l_first)))) {
(*l_out) = rt_add((*l_out), v_str_lit(", "));
}
(*l_first) = v_bool(0);
(*l_out) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_out), v_str_lit("\"")), (*l_name2)), v_str_lit("\": ")), (*l_prefix)), (*l_name2));
(*l_j) = rt_add(rt_add((*l_j), (*l_bar)), v_int(1));
}
return rt_add((*l_out), v_str_lit("}"));
return v_null();
}
static Val wrap_c_mi_attrs_of(void *env, Val *args) { (void)env; (void)args; return c_mi_attrs_of(args[0], args[1]); }
static Fn fob_c_mi_attrs_of = {wrap_c_mi_attrs_of, 0, 0, 2, "mi_attrs_of"};
static Val c_mi_indent_of(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_i = NULL;
Val *l_c = NULL;
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
l_c = rt_box_new(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
if (rt_truth(({ Val _or764 = (rt_cmp((*l_c), v_str_lit(" "), "==")); rt_truth(_or764) ? _or764 : (rt_cmp((*l_c), v_str_lit("\t"), "==")); }))) {
(*l_i) = rt_add((*l_i), v_int(1));
}
else {
break;
}
}
return rt_strcut((*l_s), v_int(0), (*l_i));
return v_null();
}
static Val wrap_c_mi_indent_of(void *env, Val *args) { (void)env; (void)args; return c_mi_indent_of(args[0]); }
static Fn fob_c_mi_indent_of = {wrap_c_mi_indent_of, 0, 0, 1, "mi_indent_of"};
static Val c_mi_split_import(Val p0) {
Val *l_rest = rt_box_new(p0);
Val *l_pos = NULL;
Val *l_mod1 = NULL;
Val *l_alias1 = NULL;
Val *l_mod2 = NULL;
Val *l_alias2 = NULL;
Val *l_i = NULL;
Val *l_c = NULL;
l_pos = rt_box_new(rt_strfind((*l_rest), v_str_lit(" as "), v_int(0)));
if (rt_truth(rt_cmp((*l_pos), v_int(0), ">="))) {
l_mod1 = rt_box_new(({ rt_trace_push("mi_trim", 6645); Val _tr = c_mi_trim(rt_strcut((*l_rest), v_int(0), (*l_pos))); rt_trace_pop(); _tr; }));
l_alias1 = rt_box_new(({ rt_trace_push("mi_trim", 6646); Val _tr = c_mi_trim(rt_strcut((*l_rest), rt_add((*l_pos), v_int(4)), rt_len((*l_rest)))); rt_trace_pop(); _tr; }));
return rt_add(rt_add((*l_mod1), v_str_lit("|")), (*l_alias1));
}
l_mod2 = rt_box_new(({ rt_trace_push("mi_trim", 6648); Val _tr = c_mi_trim((*l_rest)); rt_trace_pop(); _tr; }));
l_alias2 = rt_box_new((*l_mod2));
l_i = rt_box_new(rt_sub(rt_len((*l_mod2)), v_int(1)));
while (rt_truth(rt_cmp((*l_i), v_int(0), ">="))) {
l_c = rt_box_new(rt_strcut((*l_mod2), (*l_i), rt_add((*l_i), v_int(1))));
if (rt_truth(({ Val _or766 = (({ Val _or765 = (rt_cmp((*l_c), v_str_lit("."), "==")); rt_truth(_or765) ? _or765 : (rt_cmp((*l_c), v_str_lit("/"), "==")); })); rt_truth(_or766) ? _or766 : (rt_cmp((*l_c), v_str_lit("\\"), "==")); }))) {
(*l_alias2) = rt_strcut((*l_mod2), rt_add((*l_i), v_int(1)), rt_len((*l_mod2)));
break;
}
(*l_i) = rt_sub((*l_i), v_int(1));
}
return rt_add(rt_add((*l_mod2), v_str_lit("|")), (*l_alias2));
return v_null();
}
static Val wrap_c_mi_split_import(void *env, Val *args) { (void)env; (void)args; return c_mi_split_import(args[0]); }
static Fn fob_c_mi_split_import = {wrap_c_mi_split_import, 0, 0, 1, "mi_split_import"};
static Val c_mi_line_at(Val p0) {
Val *l_pos = rt_box_new(p0);
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_line = NULL;
l_n = rt_box_new(g_gsrcn);
l_i = rt_box_new(v_int(0));
l_line = rt_box_new(v_int(1));
if (rt_truth(rt_cmp((*l_pos), g_gline_cpos, ">="))) {
(*l_i) = g_gline_cpos;
(*l_line) = g_gline_cline;
}
while (rt_truth(({ Val _an767 = (rt_cmp((*l_i), (*l_pos), "<")); rt_truth(_an767) ? (rt_cmp((*l_i), (*l_n), "<")) : _an767; }))) {
if (rt_truth(rt_cmp(rt_strcut(g_gsrc, (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("\n"), "=="))) {
(*l_line) = rt_add((*l_line), v_int(1));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
if (rt_truth(rt_cmp((*l_i), g_gline_cpos, ">"))) {
g_gline_cpos = (*l_i);
g_gline_cline = (*l_line);
}
return (*l_line);
return v_null();
}
static Val wrap_c_mi_line_at(void *env, Val *args) { (void)env; (void)args; return c_mi_line_at(args[0]); }
static Fn fob_c_mi_line_at = {wrap_c_mi_line_at, 0, 0, 1, "mi_line_at"};
static Val c_mi_src_line(Val p0) {
Val *l_no = rt_box_new(p0);
Val *l_i = NULL;
Val *l_line = NULL;
Val *l_start = NULL;
Val *l_n = NULL;
l_i = rt_box_new(v_int(0));
l_line = rt_box_new(v_int(1));
l_start = rt_box_new(v_int(0));
l_n = rt_box_new(g_gsrcn);
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
if (rt_truth(({ Val _or768 = (rt_cmp((*l_i), (*l_n), "==")); rt_truth(_or768) ? _or768 : (rt_cmp(rt_strcut(g_gsrc, (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("\n"), "==")); }))) {
if (rt_truth(rt_cmp((*l_line), (*l_no), "=="))) {
return rt_strcut(g_gsrc, (*l_start), (*l_i));
}
(*l_line) = rt_add((*l_line), v_int(1));
(*l_start) = rt_add((*l_i), v_int(1));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return v_str_lit("");
return v_null();
}
static Val wrap_c_mi_src_line(void *env, Val *args) { (void)env; (void)args; return c_mi_src_line(args[0]); }
static Fn fob_c_mi_src_line = {wrap_c_mi_src_line, 0, 0, 1, "mi_src_line"};
static Val c_mi_split_from(Val p0) {
Val *l_rest = rt_box_new(p0);
Val *l_pos = NULL;
Val *l_mod1 = NULL;
Val *l_names1 = NULL;
l_pos = rt_box_new(rt_strfind((*l_rest), v_str_lit(" import "), v_int(0)));
if (rt_truth(rt_cmp((*l_pos), v_int(0), "<"))) {
return v_str_lit("");
}
l_mod1 = rt_box_new(({ rt_trace_push("mi_trim", 6696); Val _tr = c_mi_trim(rt_strcut((*l_rest), v_int(0), (*l_pos))); rt_trace_pop(); _tr; }));
l_names1 = rt_box_new(({ rt_trace_push("mi_trim", 6697); Val _tr = c_mi_trim(rt_strcut((*l_rest), rt_add((*l_pos), v_int(8)), rt_len((*l_rest)))); rt_trace_pop(); _tr; }));
return rt_add(rt_add((*l_mod1), v_str_lit("|")), (*l_names1));
return v_null();
}
static Val wrap_c_mi_split_from(void *env, Val *args) { (void)env; (void)args; return c_mi_split_from(args[0]); }
static Fn fob_c_mi_split_from = {wrap_c_mi_split_from, 0, 0, 1, "mi_split_from"};
static Val c_mi_prefix_of(Val p0) {
Val *l_modname = rt_box_new(p0);
return rt_add(rt_add(v_str_lit("imx_"), ({ rt_trace_push("mi_sanitize", 6704); Val _tr = c_mi_sanitize((*l_modname)); rt_trace_pop(); _tr; })), v_str_lit("_"));
return v_null();
}
static Val wrap_c_mi_prefix_of(void *env, Val *args) { (void)env; (void)args; return c_mi_prefix_of(args[0]); }
static Fn fob_c_mi_prefix_of = {wrap_c_mi_prefix_of, 0, 0, 1, "mi_prefix_of"};
static Val c_mi_read_module(Val p0, Val p1) {
Val *l_modname = rt_box_new(p0);
Val *l_script = rt_box_new(p1);
Val *l_rel = NULL;
Val *l_mpath = NULL;
Val *l_msrc = NULL;
l_rel = rt_box_new(rt_add(({ rt_trace_push("mi_replace_dots", 6707); Val _tr = c_mi_replace_dots((*l_modname)); rt_trace_pop(); _tr; }), v_str_lit(".impor")));
l_mpath = rt_box_new(rt_add(({ rt_trace_push("mi_dir_of", 6708); Val _tr = c_mi_dir_of((*l_script)); rt_trace_pop(); _tr; }), (*l_rel)));
l_msrc = rt_box_new(v_str_lit(""));
if (rt_truth(rt_fileexists((*l_mpath)))) {
(*l_msrc) = rt_fileread((*l_mpath));
}
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), "=="))) {
(*l_mpath) = (*l_rel);
if (rt_truth(rt_fileexists((*l_mpath)))) {
(*l_msrc) = rt_fileread((*l_mpath));
}
}
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), "=="))) {
(*l_mpath) = rt_add(v_str_lit("impor/"), (*l_rel));
if (rt_truth(rt_fileexists((*l_mpath)))) {
(*l_msrc) = rt_fileread((*l_mpath));
}
}
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), "=="))) {
(*l_mpath) = rt_add(rt_add(({ rt_trace_push("mi_dir_of", 6722); Val _tr = c_mi_dir_of((*l_script)); rt_trace_pop(); _tr; }), v_str_lit("../impor/")), (*l_rel));
if (rt_truth(rt_fileexists((*l_mpath)))) {
(*l_msrc) = rt_fileread((*l_mpath));
}
}
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), "=="))) {
(*l_mpath) = rt_add(rt_add(g_ghome, v_str_lit("/impor/")), (*l_rel));
if (rt_truth(rt_fileexists((*l_mpath)))) {
(*l_msrc) = rt_fileread((*l_mpath));
}
}
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), "=="))) {
(*l_mpath) = rt_add(rt_add(g_ghome, v_str_lit("/")), (*l_rel));
if (rt_truth(rt_fileexists((*l_mpath)))) {
(*l_msrc) = rt_fileread((*l_mpath));
}
}
return (*l_msrc);
return v_null();
}
static Val wrap_c_mi_read_module(void *env, Val *args) { (void)env; (void)args; return c_mi_read_module(args[0], args[1]); }
static Fn fob_c_mi_read_module = {wrap_c_mi_read_module, 0, 0, 2, "mi_read_module"};
static Val c_mi_bind_from(Val p0, Val p1, Val p2) {
Val *l_names = rt_box_new(p0);
Val *l_syms = rt_box_new(p1);
Val *l_prefix = rt_box_new(p2);
Val *l_out = NULL;
Val *l_list0 = NULL;
Val *l_j0 = NULL;
Val *l_bar0 = NULL;
Val *l_n0 = NULL;
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_cur = NULL;
Val *l_ch = NULL;
Val *l_item = NULL;
Val *l_apos = NULL;
Val *l_orig = NULL;
Val *l_localname = NULL;
l_out = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_names), v_str_lit("*"), "=="))) {
l_list0 = rt_box_new(rt_strcut((*l_syms), v_int(1), rt_len((*l_syms))));
l_j0 = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_j0), rt_len((*l_list0)), "<"))) {
l_bar0 = rt_box_new(rt_strfind(rt_strcut((*l_list0), (*l_j0), rt_len((*l_list0))), v_str_lit("|"), v_int(0)));
if (rt_truth(rt_cmp((*l_bar0), v_int(0), "<"))) {
break;
}
l_n0 = rt_box_new(rt_strcut((*l_list0), (*l_j0), rt_add((*l_j0), (*l_bar0))));
if (rt_truth(rt_cmp(rt_len((*l_n0)), v_int(0), ">"))) {
(*l_out) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_out), v_str_lit("var ")), (*l_n0)), v_str_lit(" = ")), (*l_prefix)), (*l_n0)), v_str_lit("\n"));
}
(*l_j0) = rt_add(rt_add((*l_j0), (*l_bar0)), v_int(1));
}
return (*l_out);
}
l_n = rt_box_new(rt_len((*l_names)));
l_i = rt_box_new(v_int(0));
l_cur = rt_box_new(v_str_lit(""));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
l_ch = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
(*l_ch) = rt_strcut((*l_names), (*l_i), rt_add((*l_i), v_int(1)));
}
if (rt_truth(({ Val _or769 = (rt_cmp((*l_ch), v_str_lit(","), "==")); rt_truth(_or769) ? _or769 : (rt_cmp((*l_i), (*l_n), ">=")); }))) {
l_item = rt_box_new(({ rt_trace_push("mi_trim", 6760); Val _tr = c_mi_trim((*l_cur)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_item)), v_int(0), ">"))) {
l_apos = rt_box_new(rt_strfind((*l_item), v_str_lit(" as "), v_int(0)));
if (rt_truth(rt_cmp((*l_apos), v_int(0), ">="))) {
l_orig = rt_box_new(({ rt_trace_push("mi_trim", 6764); Val _tr = c_mi_trim(rt_strcut((*l_item), v_int(0), (*l_apos))); rt_trace_pop(); _tr; }));
l_localname = rt_box_new(({ rt_trace_push("mi_trim", 6765); Val _tr = c_mi_trim(rt_strcut((*l_item), rt_add((*l_apos), v_int(4)), rt_len((*l_item)))); rt_trace_pop(); _tr; }));
(*l_out) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_out), v_str_lit("var ")), (*l_localname)), v_str_lit(" = ")), (*l_prefix)), (*l_orig)), v_str_lit("\n"));
}
else {
(*l_out) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_out), v_str_lit("var ")), (*l_item)), v_str_lit(" = ")), (*l_prefix)), (*l_item)), v_str_lit("\n"));
}
}
(*l_cur) = v_str_lit("");
}
else {
(*l_cur) = rt_add((*l_cur), (*l_ch));
}
(*l_i) = rt_add((*l_i), v_int(1));
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_bind_from(void *env, Val *args) { (void)env; (void)args; return c_mi_bind_from(args[0], args[1], args[2]); }
static Fn fob_c_mi_bind_from = {wrap_c_mi_bind_from, 0, 0, 3, "mi_bind_from"};
static Val c_mi_bind_module_imports(Val p0, Val p1) {
Val *l_body = rt_box_new(p0);
Val *l_script = rt_box_new(p1);
Val *l_out = NULL;
Val *l_pre = NULL;
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_nl = NULL;
Val *l_end = NULL;
Val *l_line = NULL;
Val *l_t = NULL;
Val *l_handled = NULL;
Val *l_rest = NULL;
Val *l_pair = NULL;
Val *l_bar = NULL;
Val *l_modname = NULL;
Val *l_alias = NULL;
Val *l_prefix = NULL;
Val *l_msrc = NULL;
Val *l_syms = NULL;
Val *l_mbody = NULL;
l_out = rt_box_new(v_str_lit(""));
l_pre = rt_box_new(v_str_lit(""));
l_n = rt_box_new(rt_len((*l_body)));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
l_nl = rt_box_new(rt_strfind(rt_strcut((*l_body), (*l_i), (*l_n)), v_str_lit("\n"), v_int(0)));
l_end = rt_box_new((*l_n));
l_line = rt_box_new(rt_strcut((*l_body), (*l_i), (*l_n)));
if (rt_truth(rt_cmp((*l_nl), v_int(0), ">="))) {
(*l_end) = rt_add((*l_i), (*l_nl));
(*l_line) = rt_strcut((*l_body), (*l_i), (*l_end));
}
l_t = rt_box_new(({ rt_trace_push("mi_trim", 6789); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }));
l_handled = rt_box_new(v_bool(0));
if (rt_truth(({ Val _bo187 = rt_strfind((*l_t), v_str_lit("import "), v_int(0)); Val _bo188 = v_int(0); rt_cmp(_bo187, _bo188, "=="); }))) {
(*l_handled) = v_bool(1);
if (rt_truth(({ Val _an770 = (({ Val _bo189 = rt_strfind((*l_t), v_str_lit("import std."), v_int(0)); Val _bo190 = v_int(0); rt_cmp(_bo189, _bo190, "=="); })); rt_truth(_an770) ? (({ Val _bo191 = rt_strfind((*l_t), v_str_lit(" as "), v_int(0)); Val _bo192 = v_int(0); rt_cmp(_bo191, _bo192, "<"); })) : _an770; }))) {
(*l_handled) = v_bool(1);
}
else {
l_rest = rt_box_new(({ rt_trace_push("mi_trim", 6799); Val _tr = c_mi_trim(rt_strcut((*l_t), v_int(7), rt_len((*l_t)))); rt_trace_pop(); _tr; }));
l_pair = rt_box_new(({ rt_trace_push("mi_split_import", 6800); Val _tr = c_mi_split_import((*l_rest)); rt_trace_pop(); _tr; }));
l_bar = rt_box_new(rt_strfind((*l_pair), v_str_lit("|"), v_int(0)));
l_modname = rt_box_new(rt_strcut((*l_pair), v_int(0), (*l_bar)));
l_alias = rt_box_new(rt_strcut((*l_pair), rt_add((*l_bar), v_int(1)), rt_len((*l_pair))));
l_prefix = rt_box_new(({ rt_trace_push("mi_prefix_of", 6804); Val _tr = c_mi_prefix_of((*l_modname)); rt_trace_pop(); _tr; }));
l_msrc = rt_box_new(({ rt_trace_push("mi_read_module", 6805); Val _tr = c_mi_read_module((*l_modname), (*l_script)); rt_trace_pop(); _tr; }));
l_syms = rt_box_new(v_str_lit("|"));
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), ">"))) {
l_mbody = rt_box_new(({ rt_trace_push("mi_strip_header", 6808); Val _tr = c_mi_strip_header((*l_msrc)); rt_trace_pop(); _tr; }));
(*l_syms) = ({ rt_trace_push("mi_export_symbols", 6809); Val _tr = c_mi_export_symbols((*l_mbody)); rt_trace_pop(); _tr; });
(*l_mbody) = ({ rt_trace_push("mi_strip_export", 6810); Val _tr = c_mi_strip_export((*l_mbody)); rt_trace_pop(); _tr; });
(*l_syms) = ({ rt_trace_push("mi_syms_merge", 6815); Val _tr = c_mi_syms_merge((*l_syms), ({ rt_trace_push("mi_decl_symbols", 6810); Val _tr = c_mi_decl_symbols((*l_mbody)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _bo193 = rt_list_has(g_gminlined, (*l_modname)); Val _bo194 = v_int(0); rt_cmp(_bo193, _bo194, "=="); }))) {
g_gminlined = rt_add(rt_add(g_gminlined, (*l_modname)), v_str_lit("|"));
(*l_mbody) = ({ rt_trace_push("mi_mangle_symbols", 6820); Val _tr = c_mi_mangle_symbols((*l_mbody), (*l_syms), (*l_prefix)); rt_trace_pop(); _tr; });
(*l_mbody) = ({ rt_trace_push("mi_inline_body", 6821); Val _tr = c_mi_inline_body((*l_mbody)); rt_trace_pop(); _tr; });
(*l_mbody) = ({ rt_trace_push("mi_bind_module_imports", 6822); Val _tr = c_mi_bind_module_imports((*l_mbody), (*l_script)); rt_trace_pop(); _tr; });
(*l_pre) = rt_add(rt_add((*l_pre), (*l_mbody)), v_str_lit("\n"));
}
}
(*l_pre) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_pre), v_str_lit("var ")), (*l_alias)), v_str_lit(" = imporc_module(\"")), (*l_modname)), v_str_lit("\", ")), ({ rt_trace_push("mi_attrs_of", 6823); Val _tr = c_mi_attrs_of((*l_syms), (*l_prefix)); rt_trace_pop(); _tr; })), v_str_lit(")\n"));
}
}
if (rt_truth(({ Val _bo195 = rt_strfind((*l_t), v_str_lit("from "), v_int(0)); Val _bo196 = v_int(0); rt_cmp(_bo195, _bo196, "=="); }))) {
(*l_handled) = v_bool(1);
}
if (rt_truth(rt_not((*l_handled)))) {
(*l_out) = rt_add((*l_out), (*l_line));
if (rt_truth(rt_cmp((*l_end), (*l_n), "<"))) {
(*l_out) = rt_add((*l_out), v_str_lit("\n"));
}
}
(*l_i) = rt_add((*l_end), v_int(1));
if (rt_truth(rt_cmp((*l_end), (*l_n), ">="))) {
break;
}
}
return rt_add((*l_pre), (*l_out));
return v_null();
}
static Val wrap_c_mi_bind_module_imports(void *env, Val *args) { (void)env; (void)args; return c_mi_bind_module_imports(args[0], args[1]); }
static Fn fob_c_mi_bind_module_imports = {wrap_c_mi_bind_module_imports, 0, 0, 2, "mi_bind_module_imports"};
static Val c_mi_replace_all(Val p0, Val p1, Val p2) {
Val *l_s = rt_box_new(p0);
Val *l_frm = rt_box_new(p1);
Val *l_to = rt_box_new(p2);
Val *l_out = NULL;
Val *l_i = NULL;
Val *l_n = NULL;
Val *l_m = NULL;
if (rt_truth(rt_cmp(rt_len((*l_frm)), v_int(0), "=="))) {
return (*l_s);
}
l_out = rt_box_new(v_str_lit(""));
l_i = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_s)));
l_m = rt_box_new(rt_len((*l_frm)));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
if (rt_truth(({ Val _an771 = (rt_cmp(rt_add((*l_i), (*l_m)), (*l_n), "<=")); rt_truth(_an771) ? (rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), (*l_m))), (*l_frm), "==")) : _an771; }))) {
(*l_out) = rt_add((*l_out), (*l_to));
(*l_i) = rt_add((*l_i), (*l_m));
}
else {
(*l_out) = rt_add((*l_out), rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
(*l_i) = rt_add((*l_i), v_int(1));
}
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_replace_all(void *env, Val *args) { (void)env; (void)args; return c_mi_replace_all(args[0], args[1], args[2]); }
static Fn fob_c_mi_replace_all = {wrap_c_mi_replace_all, 0, 0, 3, "mi_replace_all"};
static Val c_mi_apply_drops(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_drops = rt_box_new(p1);
Val *l_res = NULL;
Val *l_cur = NULL;
Val *l_k = NULL;
Val *l_n = NULL;
Val *l_ch = NULL;
l_res = rt_box_new((*l_s));
l_cur = rt_box_new(v_str_lit(""));
l_k = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_drops)));
while (rt_truth(rt_cmp((*l_k), (*l_n), "<="))) {
l_ch = rt_box_new(v_str_lit(""));
if (rt_truth(rt_cmp((*l_k), (*l_n), "<"))) {
(*l_ch) = rt_strcut((*l_drops), (*l_k), rt_add((*l_k), v_int(1)));
}
if (rt_truth(({ Val _or772 = (rt_cmp((*l_ch), v_str_lit("\n"), "==")); rt_truth(_or772) ? _or772 : (rt_cmp((*l_k), (*l_n), "==")); }))) {
if (rt_truth(rt_cmp(rt_len((*l_cur)), v_int(0), ">"))) {
(*l_res) = ({ rt_trace_push("mi_replace_all", 6866); Val _tr = c_mi_replace_all((*l_res), rt_add((*l_cur), v_str_lit(".")), v_str_lit("")); rt_trace_pop(); _tr; });
}
(*l_cur) = v_str_lit("");
}
else {
(*l_cur) = rt_add((*l_cur), (*l_ch));
}
(*l_k) = rt_add((*l_k), v_int(1));
}
return (*l_res);
return v_null();
}
static Val wrap_c_mi_apply_drops(void *env, Val *args) { (void)env; (void)args; return c_mi_apply_drops(args[0], args[1]); }
static Fn fob_c_mi_apply_drops = {wrap_c_mi_apply_drops, 0, 0, 2, "mi_apply_drops"};
static Val c_mi_defnames(Val p0) {
Val *l_src = rt_box_new(p0);
Val *l_res = NULL;
Val *l_i = NULL;
Val *l_n = NULL;
Val *l_e = NULL;
Val *l_l = NULL;
Val *l_t = NULL;
Val *l_p = NULL;
Val *l_d = NULL;
l_res = rt_box_new(v_str_lit("|"));
l_i = rt_box_new(v_int(0));
l_n = rt_box_new(rt_len((*l_src)));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
l_e = rt_box_new(rt_strfind(rt_strcut((*l_src), (*l_i), (*l_n)), v_str_lit("\n"), v_int(0)));
l_l = rt_box_new(rt_strcut((*l_src), (*l_i), (*l_n)));
if (rt_truth(rt_cmp((*l_e), v_int(0), ">="))) {
(*l_l) = rt_strcut((*l_src), (*l_i), rt_add((*l_i), (*l_e)));
}
l_t = rt_box_new(({ rt_trace_push("mi_trim", 6887); Val _tr = c_mi_trim((*l_l)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _bo197 = rt_strfind((*l_t), v_str_lit("def "), v_int(0)); Val _bo198 = v_int(0); rt_cmp(_bo197, _bo198, "=="); }))) {
l_p = rt_box_new(rt_strfind((*l_t), v_str_lit("("), v_int(0)));
if (rt_truth(rt_cmp((*l_p), v_int(0), ">"))) {
l_d = rt_box_new(({ rt_trace_push("mi_trim", 6891); Val _tr = c_mi_trim(rt_strcut((*l_t), v_int(4), (*l_p))); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _an773 = (rt_cmp(rt_len((*l_d)), v_int(0), ">")); rt_truth(_an773) ? (({ Val _bo199 = rt_list_has((*l_res), (*l_d)); Val _bo200 = v_int(0); rt_cmp(_bo199, _bo200, "=="); })) : _an773; }))) {
(*l_res) = rt_add(rt_add((*l_res), (*l_d)), v_str_lit("|"));
}
}
}
if (rt_truth(rt_cmp((*l_e), v_int(0), "<"))) {
break;
}
(*l_i) = rt_add(rt_add((*l_i), (*l_e)), v_int(1));
}
return (*l_res);
return v_null();
}
static Val wrap_c_mi_defnames(void *env, Val *args) { (void)env; (void)args; return c_mi_defnames(args[0]); }
static Fn fob_c_mi_defnames = {wrap_c_mi_defnames, 0, 0, 1, "mi_defnames"};
static Val c_mi_demote_dups(Val p0, Val p1, Val p2) {
Val *l_head = rt_box_new(p0);
Val *l_body = rt_box_new(p1);
Val *l_tag = rt_box_new(p2);
Val *l_names = NULL;
Val *l_list = NULL;
Val *l_j = NULL;
Val *l_res = NULL;
Val *l_bar = NULL;
Val *l_nm = NULL;
Val *l_pre2 = NULL;
l_names = rt_box_new(({ rt_trace_push("mi_defnames", 6903); Val _tr = c_mi_defnames((*l_body)); rt_trace_pop(); _tr; }));
l_list = rt_box_new(rt_strcut((*l_names), v_int(1), rt_len((*l_names))));
l_j = rt_box_new(v_int(0));
l_res = rt_box_new((*l_head));
while (rt_truth(rt_cmp((*l_j), rt_len((*l_list)), "<"))) {
l_bar = rt_box_new(rt_strfind(rt_strcut((*l_list), (*l_j), rt_len((*l_list))), v_str_lit("|"), v_int(0)));
if (rt_truth(rt_cmp((*l_bar), v_int(0), "<"))) {
break;
}
l_nm = rt_box_new(rt_strcut((*l_list), (*l_j), rt_add((*l_j), (*l_bar))));
if (rt_truth(({ Val _an774 = (rt_cmp(rt_len((*l_nm)), v_int(0), ">")); rt_truth(_an774) ? (({ Val _bo201 = rt_list_has(g_gmid, (*l_nm)); Val _bo202 = v_int(1); rt_cmp(_bo201, _bo202, "=="); })) : _an774; }))) {
g_gmdemote = rt_add(g_gmdemote, v_int(1));
l_pre2 = rt_box_new(rt_add(rt_add(rt_add(rt_add(v_str_lit("d"), rt_tostr(g_gmdemote)), v_str_lit("_")), (*l_tag)), v_str_lit("_")));
(*l_res) = ({ rt_trace_push("mi_replace_word", 6916); Val _tr = c_mi_replace_word((*l_res), (*l_nm), rt_add((*l_pre2), (*l_nm))); rt_trace_pop(); _tr; });
g_gmid = ({ rt_trace_push("mi_replace_all", 6917); Val _tr = c_mi_replace_all(g_gmid, rt_add(rt_add(v_str_lit("|"), (*l_nm)), v_str_lit("|")), v_str_lit("|")); rt_trace_pop(); _tr; });
}
(*l_j) = rt_add(rt_add((*l_j), (*l_bar)), v_int(1));
}
return (*l_res);
return v_null();
}
static Val wrap_c_mi_demote_dups(void *env, Val *args) { (void)env; (void)args; return c_mi_demote_dups(args[0], args[1], args[2]); }
static Fn fob_c_mi_demote_dups = {wrap_c_mi_demote_dups, 0, 0, 3, "mi_demote_dups"};
static Val c_mi_inline_body(Val p0) {
Val *l_src = rt_box_new(p0);
Val *l_out = NULL;
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_skipind = NULL;
Val *l_eol = NULL;
Val *l_line = NULL;
Val *l_tb = NULL;
Val *l_li = NULL;
Val *l_keep = NULL;
Val *l_pn = NULL;
Val *l_dn = NULL;
l_out = rt_box_new(v_str_lit(""));
l_n = rt_box_new(rt_len((*l_src)));
l_i = rt_box_new(v_int(0));
l_skipind = rt_box_new(rt_neg(v_int(1)));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
l_eol = rt_box_new(({ rt_trace_push("mi_eol", 6927); Val _tr = c_mi_eol((*l_src), (*l_i)); rt_trace_pop(); _tr; }));
l_line = rt_box_new(rt_strcut((*l_src), (*l_i), (*l_eol)));
l_tb = rt_box_new(({ rt_trace_push("mi_trim", 6929); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }));
l_li = rt_box_new(({ rt_trace_push("mi_lead", 6930); Val _tr = c_mi_lead((*l_line)); rt_trace_pop(); _tr; }));
l_keep = rt_box_new(v_bool(1));
if (rt_truth(({ Val _an775 = (rt_cmp(rt_len((*l_tb)), v_int(0), ">")); rt_truth(_an775) ? (rt_cmp((*l_skipind), v_int(0), ">=")) : _an775; }))) {
if (rt_truth(rt_cmp((*l_li), (*l_skipind), ">"))) {
(*l_keep) = v_bool(0);
}
else {
if (rt_truth(rt_cmp(rt_strcut((*l_tb), v_int(0), v_int(1)), v_str_lit("}"), "=="))) {
(*l_keep) = v_bool(0);
}
(*l_skipind) = rt_neg(v_int(1));
}
}
if (rt_truth((*l_keep))) {
if (rt_truth(({ Val _an776 = (rt_cmp(rt_len((*l_tb)), v_int(0), ">")); rt_truth(_an776) ? (({ Val _bo203 = rt_strfind((*l_tb), v_str_lit("def "), v_int(0)); Val _bo204 = v_int(0); rt_cmp(_bo203, _bo204, "=="); })) : _an776; }))) {
l_pn = rt_box_new(rt_strfind((*l_tb), v_str_lit("("), v_int(0)));
l_dn = rt_box_new(v_str_lit("?"));
if (rt_truth(rt_cmp((*l_pn), v_int(0), ">"))) {
(*l_dn) = ({ rt_trace_push("mi_trim", 6945); Val _tr = c_mi_trim(rt_strcut((*l_tb), v_int(4), (*l_pn))); rt_trace_pop(); _tr; });
}
if (rt_truth(({ Val _bo205 = rt_list_has(g_gmid, (*l_dn)); Val _bo206 = v_int(1); rt_cmp(_bo205, _bo206, "=="); }))) {
(*l_skipind) = (*l_li);
(*l_keep) = v_bool(0);
}
else {
g_gmid = rt_add(rt_add(g_gmid, (*l_dn)), v_str_lit("|"));
}
}
}
if (rt_truth((*l_keep))) {
(*l_out) = rt_add(rt_add((*l_out), (*l_line)), v_str_lit("\n"));
}
(*l_i) = rt_add((*l_eol), v_int(1));
}
return (*l_out);
return v_null();
}
static Val wrap_c_mi_inline_body(void *env, Val *args) { (void)env; (void)args; return c_mi_inline_body(args[0]); }
static Fn fob_c_mi_inline_body = {wrap_c_mi_inline_body, 0, 0, 1, "mi_inline_body"};
static Val c_mi_preregister(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_eol = NULL;
Val *l_line = NULL;
Val *l_tb = NULL;
Val *l_li = NULL;
Val *l_pn = NULL;
Val *l_dn = NULL;
Val *l_np = NULL;
Val *l_pe = NULL;
Val *l_inner = NULL;
Val *l_kk = NULL;
l_n = rt_box_new(rt_len((*l_s)));
l_i = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
l_eol = rt_box_new(({ rt_trace_push("mi_eol", 6963); Val _tr = c_mi_eol((*l_s), (*l_i)); rt_trace_pop(); _tr; }));
l_line = rt_box_new(rt_strcut((*l_s), (*l_i), (*l_eol)));
l_tb = rt_box_new(({ rt_trace_push("mi_trim", 6965); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }));
l_li = rt_box_new(({ rt_trace_push("mi_lead", 6966); Val _tr = c_mi_lead((*l_line)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _an777 = (rt_cmp((*l_li), v_int(0), "==")); rt_truth(_an777) ? (({ Val _bo207 = rt_strfind((*l_tb), v_str_lit("def "), v_int(0)); Val _bo208 = v_int(0); rt_cmp(_bo207, _bo208, "=="); })) : _an777; }))) {
l_pn = rt_box_new(rt_strfind((*l_tb), v_str_lit("("), v_int(0)));
if (rt_truth(rt_cmp((*l_pn), v_int(0), ">"))) {
l_dn = rt_box_new(({ rt_trace_push("mi_trim", 6972); Val _tr = c_mi_trim(rt_strcut((*l_tb), v_int(4), (*l_pn))); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _bo209 = rt_strfind((*l_dn), v_str_lit(" "), v_int(0)); Val _bo210 = v_int(0); rt_cmp(_bo209, _bo210, ">="); }))) {
(*l_dn) = ({ rt_trace_push("mi_trim", 6974); Val _tr = c_mi_trim(rt_strcut((*l_dn), v_int(0), rt_strfind((*l_dn), v_str_lit(" "), v_int(0)))); rt_trace_pop(); _tr; });
}
l_np = rt_box_new(v_int(0));
l_pe = rt_box_new(rt_strfind((*l_tb), v_str_lit(")"), v_int(0)));
if (rt_truth(rt_cmp((*l_pe), v_int(0), "<"))) {
(*l_pe) = rt_len((*l_tb));
}
l_inner = rt_box_new(({ rt_trace_push("mi_trim", 6979); Val _tr = c_mi_trim(rt_strcut((*l_tb), rt_add((*l_pn), v_int(1)), (*l_pe))); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_inner)), v_int(0), ">"))) {
(*l_np) = v_int(1);
l_kk = rt_box_new(v_int(0));
while (rt_truth(rt_cmp((*l_kk), rt_len((*l_inner)), "<"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_inner), (*l_kk), rt_add((*l_kk), v_int(1))), v_str_lit(","), "=="))) {
(*l_np) = rt_add((*l_np), v_int(1));
}
(*l_kk) = rt_add((*l_kk), v_int(1));
}
}
if (rt_truth(rt_cmp(rt_len((*l_dn)), v_int(0), ">"))) {
({ rt_trace_push("add_func", 6988); Val _tr = c_add_func((*l_dn), (*l_np)); rt_trace_pop(); _tr; });
}
}
}
(*l_i) = rt_add((*l_eol), v_int(1));
}
return v_bool(1);
return v_null();
}
static Val wrap_c_mi_preregister(void *env, Val *args) { (void)env; (void)args; return c_mi_preregister(args[0]); }
static Fn fob_c_mi_preregister = {wrap_c_mi_preregister, 0, 0, 1, "mi_preregister"};
static Val c_mi_expand_imports(Val p0, Val p1) {
Val *l_src = rt_box_new(p0);
Val *l_script = rt_box_new(p1);
Val *l_n = NULL;
Val *l_i = NULL;
Val *l_out = NULL;
Val *l_obuf = NULL;
Val *l_obufn = NULL;
Val *l_head = NULL;
Val *l_seen = NULL;
Val *l_drops = NULL;
Val *l_end = NULL;
Val *l_line = NULL;
Val *l_t = NULL;
Val *l_is_imp = NULL;
Val *l_uu = NULL;
Val *l_usrc = NULL;
Val *l_ubody = NULL;
Val *l_frest = NULL;
Val *l_fparts = NULL;
Val *l_fbar = NULL;
Val *l_fmod = NULL;
Val *l_fnames = NULL;
Val *l_fsyms = NULL;
Val *l_fprefix = NULL;
Val *l_fsrc = NULL;
Val *l_fbody = NULL;
Val *l_fsrc2 = NULL;
Val *l_fbody2 = NULL;
Val *l_rest = NULL;
Val *l_pair = NULL;
Val *l_bar = NULL;
Val *l_modname = NULL;
Val *l_alias = NULL;
Val *l_prefix = NULL;
Val *l_syms = NULL;
Val *l_msrc = NULL;
Val *l_body = NULL;
Val *l_msrc2 = NULL;
Val *l_body2 = NULL;
Val *l_ind = NULL;
l_n = rt_box_new(rt_len((*l_src)));
l_i = rt_box_new(v_int(0));
l_out = rt_box_new(v_str_lit(""));
l_obuf = rt_box_new(v_str_lit(""));
l_obufn = rt_box_new(v_int(0));
l_head = rt_box_new(v_str_lit(""));
l_seen = rt_box_new(v_str_lit("|"));
g_gminlined = v_str_lit("|");
l_drops = rt_box_new(v_str_lit(""));
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
l_end = rt_box_new(({ rt_trace_push("mi_eol", 7003); Val _tr = c_mi_eol((*l_src), (*l_i)); rt_trace_pop(); _tr; }));
l_line = rt_box_new(rt_strcut((*l_src), (*l_i), (*l_end)));
l_t = rt_box_new(({ rt_trace_push("mi_trim", 7005); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }));
l_is_imp = rt_box_new(v_bool(0));
if (rt_truth(({ Val _or778 = (({ Val _bo211 = rt_strfind((*l_t), v_str_lit("use "), v_int(0)); Val _bo212 = v_int(0); rt_cmp(_bo211, _bo212, "=="); })); rt_truth(_or778) ? _or778 : (({ Val _bo213 = rt_strfind((*l_t), v_str_lit("use("), v_int(0)); Val _bo214 = v_int(0); rt_cmp(_bo213, _bo214, "=="); })); }))) {
l_uu = rt_box_new(({ rt_trace_push("mi_trim", 7011); Val _tr = c_mi_trim(rt_strcut((*l_t), v_int(3), rt_len((*l_t)))); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_uu)), v_int(0), ">"))) {
if (rt_truth(rt_cmp(rt_strcut((*l_uu), v_int(0), v_int(1)), v_str_lit("("), "=="))) {
(*l_uu) = ({ rt_trace_push("mi_trim", 7014); Val _tr = c_mi_trim(rt_strcut((*l_uu), v_int(1), rt_len((*l_uu)))); rt_trace_pop(); _tr; });
if (rt_truth(({ Val _an779 = (rt_cmp(rt_len((*l_uu)), v_int(0), ">")); rt_truth(_an779) ? (rt_cmp(rt_strcut((*l_uu), rt_sub(rt_len((*l_uu)), v_int(1)), rt_len((*l_uu))), v_str_lit(")"), "==")) : _an779; }))) {
(*l_uu) = ({ rt_trace_push("mi_trim", 7016); Val _tr = c_mi_trim(rt_strcut((*l_uu), v_int(0), rt_sub(rt_len((*l_uu)), v_int(1)))); rt_trace_pop(); _tr; });
}
}
}
if (rt_truth(({ Val _bo215 = rt_strfind((*l_uu), v_str_lit(" as "), v_int(0)); Val _bo216 = v_int(0); rt_cmp(_bo215, _bo216, ">="); }))) {
(*l_uu) = ({ rt_trace_push("mi_trim", 7018); Val _tr = c_mi_trim(rt_strcut((*l_uu), v_int(0), rt_strfind((*l_uu), v_str_lit(" as "), v_int(0)))); rt_trace_pop(); _tr; });
}
if (rt_truth(({ Val _an780 = (rt_cmp(rt_len((*l_uu)), v_int(0), ">")); rt_truth(_an780) ? (({ Val _bo217 = rt_list_has((*l_seen), (*l_uu)); Val _bo218 = v_int(0); rt_cmp(_bo217, _bo218, "=="); })) : _an780; }))) {
(*l_seen) = rt_add(rt_add((*l_seen), (*l_uu)), v_str_lit("|"));
g_gminlined = rt_add(rt_add(g_gminlined, (*l_uu)), v_str_lit("|"));
l_usrc = rt_box_new(({ rt_trace_push("mi_read_module", 7024); Val _tr = c_mi_read_module((*l_uu), (*l_script)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_usrc)), v_int(0), ">"))) {
l_ubody = rt_box_new(({ rt_trace_push("mi_strip_export", 7026); Val _tr = c_mi_strip_export(({ rt_trace_push("mi_strip_header", 7025); Val _tr = c_mi_strip_header((*l_usrc)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; }));
(*l_head) = ({ rt_trace_push("mi_demote_dups", 7027); Val _tr = c_mi_demote_dups((*l_head), (*l_ubody), ({ rt_trace_push("mi_sanitize", 7026); Val _tr = c_mi_sanitize((*l_uu)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_ubody) = ({ rt_trace_push("mi_inline_body", 7028); Val _tr = c_mi_inline_body((*l_ubody)); rt_trace_pop(); _tr; });
(*l_head) = rt_add((*l_head), (*l_ubody));
if (rt_truth(({ Val _bo219 = rt_strfind((*l_ubody), v_str_lit("\n"), v_int(0)); Val _bo220 = rt_sub(rt_len((*l_ubody)), v_int(1)); rt_cmp(_bo219, _bo220, "!="); }))) {
(*l_head) = rt_add((*l_head), v_str_lit("\n"));
}
}
}
(*l_line) = v_str_lit("");
(*l_t) = v_str_lit("");
(*l_is_imp) = v_bool(1);
}
if (rt_truth(({ Val _bo221 = rt_strfind((*l_t), v_str_lit("from "), v_int(0)); Val _bo222 = v_int(0); rt_cmp(_bo221, _bo222, "=="); }))) {
(*l_is_imp) = v_bool(1);
l_frest = rt_box_new(({ rt_trace_push("mi_trim", 7038); Val _tr = c_mi_trim(rt_strcut((*l_t), v_int(5), rt_len((*l_t)))); rt_trace_pop(); _tr; }));
l_fparts = rt_box_new(({ rt_trace_push("mi_split_from", 7039); Val _tr = c_mi_split_from((*l_frest)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp((*l_fparts), v_str_lit(""), "=="))) {
(*l_obuf) = rt_add((*l_obuf), (*l_line));
(*l_obufn) = rt_add((*l_obufn), rt_len((*l_line)));
if (rt_truth(rt_cmp((*l_end), (*l_n), "<"))) {
(*l_obuf) = rt_add((*l_obuf), v_str_lit("\n"));
(*l_obufn) = rt_add((*l_obufn), v_int(1));
}
}
else {
l_fbar = rt_box_new(rt_strfind((*l_fparts), v_str_lit("|"), v_int(0)));
l_fmod = rt_box_new(rt_strcut((*l_fparts), v_int(0), (*l_fbar)));
l_fnames = rt_box_new(rt_strcut((*l_fparts), rt_add((*l_fbar), v_int(1)), rt_len((*l_fparts))));
l_fsyms = rt_box_new(v_str_lit("|"));
l_fprefix = rt_box_new(({ rt_trace_push("mi_prefix_of", 7051); Val _tr = c_mi_prefix_of((*l_fmod)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _bo223 = rt_list_has((*l_seen), (*l_fmod)); Val _bo224 = v_int(0); rt_cmp(_bo223, _bo224, "=="); }))) {
l_fsrc = rt_box_new(({ rt_trace_push("mi_read_module", 7053); Val _tr = c_mi_read_module((*l_fmod), (*l_script)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_fsrc)), v_int(0), "=="))) {
(*l_out) = (*l_out);
(*l_drops) = rt_add(rt_add((*l_drops), (*l_fmod)), v_str_lit("\n"));
}
else {
(*l_seen) = rt_add(rt_add((*l_seen), (*l_fmod)), v_str_lit("|"));
g_gminlined = rt_add(rt_add(g_gminlined, (*l_fmod)), v_str_lit("|"));
l_fbody = rt_box_new(({ rt_trace_push("mi_strip_header", 7061); Val _tr = c_mi_strip_header((*l_fsrc)); rt_trace_pop(); _tr; }));
(*l_fsyms) = ({ rt_trace_push("mi_export_symbols", 7062); Val _tr = c_mi_export_symbols((*l_fbody)); rt_trace_pop(); _tr; });
(*l_fbody) = ({ rt_trace_push("mi_strip_export", 7063); Val _tr = c_mi_strip_export((*l_fbody)); rt_trace_pop(); _tr; });
(*l_fsyms) = ({ rt_trace_push("mi_syms_merge", 7064); Val _tr = c_mi_syms_merge((*l_fsyms), ({ rt_trace_push("mi_decl_symbols", 7063); Val _tr = c_mi_decl_symbols((*l_fbody)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_fbody) = ({ rt_trace_push("mi_mangle_symbols", 7065); Val _tr = c_mi_mangle_symbols((*l_fbody), (*l_fsyms), (*l_fprefix)); rt_trace_pop(); _tr; });
(*l_fbody) = ({ rt_trace_push("mi_inline_body", 7066); Val _tr = c_mi_inline_body((*l_fbody)); rt_trace_pop(); _tr; });
(*l_fbody) = ({ rt_trace_push("mi_bind_module_imports", 7067); Val _tr = c_mi_bind_module_imports((*l_fbody), (*l_script)); rt_trace_pop(); _tr; });
(*l_head) = rt_add((*l_head), (*l_fbody));
if (rt_truth(({ Val _bo225 = rt_strfind((*l_fbody), v_str_lit("\n"), v_int(0)); Val _bo226 = rt_sub(rt_len((*l_fbody)), v_int(1)); rt_cmp(_bo225, _bo226, "!="); }))) {
(*l_head) = rt_add((*l_head), v_str_lit("\n"));
}
(*l_head) = rt_add((*l_head), ({ rt_trace_push("mi_bind_from", 7071); Val _tr = c_mi_bind_from((*l_fnames), (*l_fsyms), (*l_fprefix)); rt_trace_pop(); _tr; }));
}
}
else {
l_fsrc2 = rt_box_new(({ rt_trace_push("mi_read_module", 7074); Val _tr = c_mi_read_module((*l_fmod), (*l_script)); rt_trace_pop(); _tr; }));
l_fbody2 = rt_box_new(({ rt_trace_push("mi_strip_header", 7075); Val _tr = c_mi_strip_header((*l_fsrc2)); rt_trace_pop(); _tr; }));
(*l_fsyms) = ({ rt_trace_push("mi_export_symbols", 7076); Val _tr = c_mi_export_symbols((*l_fbody2)); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp((*l_fsyms), v_str_lit("|"), "=="))) {
(*l_fsyms) = ({ rt_trace_push("mi_decl_symbols", 7078); Val _tr = c_mi_decl_symbols((*l_fbody2)); rt_trace_pop(); _tr; });
}
(*l_head) = rt_add((*l_head), ({ rt_trace_push("mi_bind_from", 7079); Val _tr = c_mi_bind_from((*l_fnames), (*l_fsyms), (*l_fprefix)); rt_trace_pop(); _tr; }));
}
}
}
else {
if (rt_truth(({ Val _bo227 = rt_strfind((*l_t), v_str_lit("import "), v_int(0)); Val _bo228 = v_int(0); rt_cmp(_bo227, _bo228, "=="); }))) {
(*l_is_imp) = v_bool(1);
l_rest = rt_box_new(({ rt_trace_push("mi_trim", 7083); Val _tr = c_mi_trim(rt_strcut((*l_t), v_int(7), rt_len((*l_t)))); rt_trace_pop(); _tr; }));
l_pair = rt_box_new(({ rt_trace_push("mi_split_import", 7084); Val _tr = c_mi_split_import((*l_rest)); rt_trace_pop(); _tr; }));
l_bar = rt_box_new(rt_strfind((*l_pair), v_str_lit("|"), v_int(0)));
l_modname = rt_box_new(rt_strcut((*l_pair), v_int(0), (*l_bar)));
l_alias = rt_box_new(rt_strcut((*l_pair), rt_add((*l_bar), v_int(1)), rt_len((*l_pair))));
l_prefix = rt_box_new(({ rt_trace_push("mi_prefix_of", 7088); Val _tr = c_mi_prefix_of((*l_modname)); rt_trace_pop(); _tr; }));
l_syms = rt_box_new(v_str_lit("|"));
if (rt_truth(({ Val _bo229 = rt_list_has((*l_seen), (*l_modname)); Val _bo230 = v_int(0); rt_cmp(_bo229, _bo230, "=="); }))) {
l_msrc = rt_box_new(({ rt_trace_push("mi_read_module", 7091); Val _tr = c_mi_read_module((*l_modname), (*l_script)); rt_trace_pop(); _tr; }));
if (rt_truth(({ Val _or781 = (rt_cmp(rt_len((*l_msrc)), v_int(0), "==")); rt_truth(_or781) ? _or781 : (({ Val _an782 = (({ Val _bo231 = rt_strfind((*l_t), v_str_lit("import std."), v_int(0)); Val _bo232 = v_int(0); rt_cmp(_bo231, _bo232, "=="); })); rt_truth(_an782) ? (({ Val _bo233 = rt_strfind((*l_t), v_str_lit(" as "), v_int(0)); Val _bo234 = v_int(0); rt_cmp(_bo233, _bo234, "<"); })) : _an782; })); }))) {
(*l_out) = (*l_out);
(*l_drops) = rt_add(rt_add((*l_drops), (*l_modname)), v_str_lit("\n"));
}
else {
(*l_seen) = rt_add(rt_add((*l_seen), (*l_modname)), v_str_lit("|"));
g_gminlined = rt_add(rt_add(g_gminlined, (*l_modname)), v_str_lit("|"));
l_body = rt_box_new(({ rt_trace_push("mi_strip_header", 7103); Val _tr = c_mi_strip_header((*l_msrc)); rt_trace_pop(); _tr; }));
(*l_syms) = ({ rt_trace_push("mi_export_symbols", 7104); Val _tr = c_mi_export_symbols((*l_body)); rt_trace_pop(); _tr; });
(*l_body) = ({ rt_trace_push("mi_strip_export", 7107); Val _tr = c_mi_strip_export((*l_body)); rt_trace_pop(); _tr; });
(*l_syms) = ({ rt_trace_push("mi_syms_merge", 7108); Val _tr = c_mi_syms_merge((*l_syms), ({ rt_trace_push("mi_decl_symbols", 7107); Val _tr = c_mi_decl_symbols((*l_body)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_body) = ({ rt_trace_push("mi_mangle_symbols", 7109); Val _tr = c_mi_mangle_symbols((*l_body), (*l_syms), (*l_prefix)); rt_trace_pop(); _tr; });
(*l_body) = ({ rt_trace_push("mi_inline_body", 7110); Val _tr = c_mi_inline_body((*l_body)); rt_trace_pop(); _tr; });
(*l_body) = ({ rt_trace_push("mi_bind_module_imports", 7111); Val _tr = c_mi_bind_module_imports((*l_body), (*l_script)); rt_trace_pop(); _tr; });
(*l_head) = rt_add((*l_head), (*l_body));
if (rt_truth(({ Val _bo235 = rt_strfind((*l_body), v_str_lit("\n"), v_int(0)); Val _bo236 = rt_sub(rt_len((*l_body)), v_int(1)); rt_cmp(_bo235, _bo236, "!="); }))) {
(*l_head) = rt_add((*l_head), v_str_lit("\n"));
}
(*l_head) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_head), v_str_lit("var ")), (*l_alias)), v_str_lit(" = imporc_module(\"")), (*l_modname)), v_str_lit("\", ")), ({ rt_trace_push("mi_attrs_of", 7114); Val _tr = c_mi_attrs_of((*l_syms), (*l_prefix)); rt_trace_pop(); _tr; })), v_str_lit(")\n"));
}
}
else {
if (rt_truth(({ Val _an783 = (({ Val _bo237 = rt_strfind((*l_t), v_str_lit("import std."), v_int(0)); Val _bo238 = v_int(0); rt_cmp(_bo237, _bo238, "=="); })); rt_truth(_an783) ? (({ Val _bo239 = rt_strfind((*l_t), v_str_lit(" as "), v_int(0)); Val _bo240 = v_int(0); rt_cmp(_bo239, _bo240, "<"); })) : _an783; }))) {
(*l_out) = (*l_out);
(*l_drops) = rt_add(rt_add((*l_drops), (*l_modname)), v_str_lit("\n"));
}
else {
l_msrc2 = rt_box_new(({ rt_trace_push("mi_read_module", 7124); Val _tr = c_mi_read_module((*l_modname), (*l_script)); rt_trace_pop(); _tr; }));
l_body2 = rt_box_new(({ rt_trace_push("mi_strip_header", 7125); Val _tr = c_mi_strip_header((*l_msrc2)); rt_trace_pop(); _tr; }));
(*l_syms) = ({ rt_trace_push("mi_export_symbols", 7126); Val _tr = c_mi_export_symbols((*l_body2)); rt_trace_pop(); _tr; });
(*l_body2) = ({ rt_trace_push("mi_strip_export", 7127); Val _tr = c_mi_strip_export((*l_body2)); rt_trace_pop(); _tr; });
(*l_syms) = ({ rt_trace_push("mi_syms_merge", 7128); Val _tr = c_mi_syms_merge((*l_syms), ({ rt_trace_push("mi_decl_symbols", 7127); Val _tr = c_mi_decl_symbols((*l_body2)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
(*l_head) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_head), v_str_lit("var ")), (*l_alias)), v_str_lit(" = imporc_module(\"")), (*l_modname)), v_str_lit("\", ")), ({ rt_trace_push("mi_attrs_of", 7128); Val _tr = c_mi_attrs_of((*l_syms), (*l_prefix)); rt_trace_pop(); _tr; })), v_str_lit(")\n"));
}
}
}
else {
(*l_obuf) = rt_add((*l_obuf), (*l_line));
(*l_obufn) = rt_add((*l_obufn), rt_len((*l_line)));
if (rt_truth(rt_cmp((*l_end), (*l_n), "<"))) {
(*l_obuf) = rt_add((*l_obuf), v_str_lit("\n"));
(*l_obufn) = rt_add((*l_obufn), v_int(1));
}
}
}
if (rt_truth((*l_is_imp))) {
l_ind = rt_box_new(({ rt_trace_push("mi_indent_of", 7137); Val _tr = c_mi_indent_of((*l_line)); rt_trace_pop(); _tr; }));
if (rt_truth(rt_cmp(rt_len((*l_ind)), v_int(0), ">"))) {
(*l_obuf) = rt_add(rt_add((*l_obuf), (*l_ind)), v_str_lit("var mi_import_dummy = 0\n"));
(*l_obufn) = rt_add(rt_add((*l_obufn), rt_len((*l_ind))), v_int(26));
}
}
if (rt_truth(rt_cmp((*l_obufn), v_int(8192), ">="))) {
(*l_out) = rt_add((*l_out), (*l_obuf));
(*l_obuf) = v_str_lit("");
(*l_obufn) = v_int(0);
}
(*l_i) = rt_add((*l_end), v_int(1));
if (rt_truth(rt_cmp((*l_end), (*l_n), ">="))) {
break;
}
}
return ({ rt_trace_push("mi_apply_drops", 7149); Val _tr = c_mi_apply_drops(rt_add(rt_add((*l_head), (*l_out)), (*l_obuf)), (*l_drops)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_mi_expand_imports(void *env, Val *args) { (void)env; (void)args; return c_mi_expand_imports(args[0], args[1]); }
static Fn fob_c_mi_expand_imports = {wrap_c_mi_expand_imports, 0, 0, 2, "mi_expand_imports"};
static Val c_cc_cmd(Val p0, Val p1, Val p2) {
Val *l_src = rt_box_new(p0);
Val *l_out = rt_box_new(p1);
Val *l_home = rt_box_new(p2);
Val *l_base = NULL;
Val *l_probe = NULL;
Val *l_tcc = NULL;
l_base = rt_box_new(({ Val _ib1[2] = {v_str_lit("LOCALAPPDATA"), v_str_lit("")}; rt_builtin_call("getenv", _ib1, 2); }));
if (rt_truth(rt_cmp(rt_len((*l_base)), v_int(0), ">"))) {
l_probe = rt_box_new(rt_add((*l_base), v_str_lit("\\Impor\\cc_probe.txt")));
l_tcc = rt_box_new(rt_add((*l_home), v_str_lit("\\impor\\tcc\\win32\\x86_64-win32-tcc.exe")));
if (rt_truth(({ Val _an797 = (rt_fileexists((*l_probe))); rt_truth(_an797) ? (rt_fileexists((*l_tcc))) : _an797; }))) {
if (rt_truth(rt_cmp(rt_trim(rt_fileread((*l_probe))), v_str_lit("tcc"), "=="))) {
return rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("\""), (*l_tcc)), v_str_lit("\" ")), (*l_src)), v_str_lit(" -o ")), (*l_out)), v_str_lit(" -Wl,-stack,67108864"));
}
}
}
return rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("\""), (*l_home)), v_str_lit("\\bootstrap\\cc64.bat\" ")), (*l_src)), v_str_lit(" -o ")), (*l_out));
return v_null();
}
static Val wrap_c_cc_cmd(void *env, Val *args) { (void)env; (void)args; return c_cc_cmd(args[0], args[1], args[2]); }
static Fn fob_c_cc_cmd = {wrap_c_cc_cmd, 0, 0, 3, "cc_cmd"};
int main(int argc, char **argv) {
    rt_args_init(argc, argv);
g_gsrc = v_str_lit("");
g_gsrcn = v_int(0);
g_gpos = v_int(0);
g_gname = v_str_lit("imporc.impor");
g_gtok = v_str_lit("");
g_gtype = v_int(0);
g_gvars = v_str_lit("");
g_gfuncs2 = v_str_lit("");
g_ginfunc = v_bool(0);
g_glocals = v_str_lit("");
g_ganns = v_str_lit("|");
g_gconsts = v_str_lit("|");
g_gindstack = v_str_lit("0|");
g_g_swinds = v_str_lit("");
g_gprev_nl = v_bool(1);
g_gnl_seen = v_int(0);
g_gtok_nl = v_int(0);
g_gpdepth = v_int(0);
g_gline_cpos = v_int(0);
g_gline_cline = v_int(1);
g_gfail = v_bool(0);
g_grc = v_int(1);
g_gwith_n = v_int(0);
g_gded_pending = v_bool(0);
g_gminlined = v_str_lit("|");
g_gded_target = v_int(0);
g_gcur_cls = v_str_lit("");
g_gsuper_pending = v_bool(0);
g_gcn = v_int(0);
g_gcntbl = v_str_lit(",如果=if,否则如果=elseif,否则若=elseif,否则当=elseif,否则=else,当=while,只要=while,循环=loop,对于=for,遍历=for,每=for,重复=for,在=in,打断=break,继续=continue,函数=def,定义=def,变量=var,设置=set,为=set,将=set,把=set,让=set,类=class,新=new,异常=exception,导出=export,导入=import,从=from,用=use,返回=return,真=true,假=false,并且=and,且=and,或者=or,或=or,非=not,尝试=try,捕获=catch,最终=finally,抛出=raise,退出=exit,父类=super,全局=global,非局部=nonlocal,断言=assert,空=none,无=none,直到=until,静态=static,只读=readonly,产出=yield,异步=async,等待=await,此=this,实例=this,打印=print,");
g_gbdepth = v_int(0);
g_gexprpos = rt_neg(v_int(1));
g_gexprd = v_int(0);
g_gassign_kind = v_str_lit("");
g_gassign_name = v_str_lit("");
g_gassign_base = v_str_lit("");
g_gargseq = v_int(0);
g_gassign_prop = v_str_lit("");
g_gassign_idx = v_str_lit("");
g_gparams = v_str_lit("");
g_gmethod = v_bool(0);
g_gassign_raw = v_str_lit("");
g_genum_types = v_str_lit("");
g_gclosure = v_str_lit("");
g_gdecls = v_str_lit("");
g_gdeclared = v_str_lit("|");
g_gtmp = v_int(0);
g_grwp = v_int(0);
g_grwok = v_int(1);
g_grwout = v_str_lit("");
g_grwvs = v_str_lit("");
g_grwiv = v_str_lit("");
g_grwtiv = v_str_lit("");
g_grwban = v_str_lit("");
g_grwsafe = v_str_lit("");
g_grwall = v_str_lit("");
g_grwsync = v_int(0);
g_grwivok = v_int(1);
g_grwcall = v_int(0);
g_grwrawif = v_int(0);
g_gexpdefs = v_str_lit("|");
g_glib = v_int(0);
g_glibhdr = v_str_lit("");
g_gcaps = v_str_lit("");
g_gclos_seq = v_int(0);
g_gclosure_depth = v_int(0);
g_gcalln = v_int(0);
g_gbo = v_int(0);
g_gifs = v_str_lit("");
g_gifm = v_str_lit("");
g_gclsm = v_str_lit("");
g_gclsb = v_str_lit("");
g_gabs = v_str_lit("");
g_gnextabs = v_int(0);
g_ga_slots = v_str_lit("");
g_ga_nslot = v_int(0);
g_ga_vars = v_str_lit("");
g_ga_written = v_str_lit(",");
g_ga_buf = v_str_lit("");
g_ga_labels = v_str_lit("|");
g_ga_pos = v_int(6);
g_ga_il = v_int(0);
g_ga_op = v_str_lit("");
g_ga_k1 = v_str_lit("");
g_ga_o1 = v_str_lit("");
g_ga_k2 = v_str_lit("");
g_ga_o2 = v_str_lit("");
g_gargs = v_str_lit("");
g_gt2 = v_str_lit("");
g_gp2 = v_int(0);
g_gmid = v_str_lit("|");
g_gmdemote = v_int(0);
g_gm = v_str_lit("");
g_cargs = rt_args();
if (rt_truth(rt_cmp(rt_len(g_cargs), v_int(0), ">"))) {
{
Val _t784_a = g_cargs;
Val _t784_k = (_t784_a.t == V_DICT) ? rt_dict_keys(_t784_a) : _t784_a;
for (long long _t784_i = 0; _t784_i < (_t784_k.t == V_ARR && _t784_k.a ? _t784_k.a->n : 0); _t784_i++) {
g_ca = rt_arr_get(_t784_k, v_int(_t784_i));
if (rt_truth(({ Val _bo241 = rt_strfind(g_ca, v_str_lit(" "), v_int(0)); Val _bo242 = v_int(0); rt_cmp(_bo241, _bo242, ">="); }))) {
g_gm = rt_add(rt_add(rt_add(g_gm, v_str_lit("\"")), g_ca), v_str_lit("\" "));
}
else {
g_gm = rt_add(rt_add(g_gm, g_ca), v_str_lit(" "));
}
}
}
}
else {
g_gm = rt_fileread(v_str_lit("imporc_args.txt"));
}
g_gargs = g_gm;
g_gp2 = v_int(0);
({ rt_trace_push("next_arg", 7168); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
g_gmode = v_str_lit("build");
g_gscript = v_str_lit("arg_script.impor");
g_goutname = v_str_lit("out2.exe");
g_gextra = v_str_lit("");
if (rt_truth(rt_cmp(rt_len(g_gt2), v_int(0), ">"))) {
g_gmode = g_gt2;
if (rt_truth(({ Val _or785 = (rt_cmp(g_gmode, v_str_lit("version"), "==")); rt_truth(_or785) ? _or785 : (rt_cmp(g_gmode, v_str_lit("--version"), "==")); }))) {
Val _pv786 = v_str_lit("imporc (Impor 自举编译器) v5.17 · 子集模式");
rt_print_val(_pv786); rt_print_nl();
rt_exit(v_int(0));
}
if (rt_truth(({ Val _or788 = (({ Val _or787 = (rt_cmp(g_gmode, v_str_lit(""), "==")); rt_truth(_or787) ? _or787 : (rt_cmp(g_gmode, v_str_lit("help"), "==")); })); rt_truth(_or788) ? _or788 : (rt_cmp(g_gmode, v_str_lit("--help"), "==")); }))) {
Val _pv789 = v_str_lit("用法：imporc [run|build|check] <脚本> [-o 输出]  或  imporc version");
rt_print_val(_pv789); rt_print_nl();
Val _pv790 = v_str_lit("  check 只跑前端（解析 + 转译），不读运行库、不调 C 编译器、不生成产物");
rt_print_val(_pv790); rt_print_nl();
rt_exit(v_int(0));
}
if (rt_truth(({ Val _or792 = (({ Val _or791 = (rt_cmp(g_gmode, v_str_lit("run"), "==")); rt_truth(_or791) ? _or791 : (rt_cmp(g_gmode, v_str_lit("build"), "==")); })); rt_truth(_or792) ? _or792 : (rt_cmp(g_gmode, v_str_lit("check"), "==")); }))) {
({ rt_trace_push("next_arg", 7186); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(rt_len(g_gt2), v_int(0), "=="))) {
Val _pv793 = v_str_lit("imporc: 缺少脚本文件");
rt_print_val(_pv793); rt_print_nl();
rt_exit(v_int(2));
}
g_gscript = g_gt2;
}
else {
g_gscript = g_gmode;
g_gmode = v_str_lit("build");
}
({ rt_trace_push("next_arg", 7196); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
while (rt_truth(rt_cmp(rt_len(g_gt2), v_int(0), ">"))) {
if (rt_truth(rt_cmp(g_gt2, v_str_lit("-o"), "=="))) {
({ rt_trace_push("next_arg", 7199); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(rt_len(g_gt2), v_int(0), "=="))) {
Val _pv794 = v_str_lit("imporc: -o 缺少输出文件名");
rt_print_val(_pv794); rt_print_nl();
rt_exit(v_int(2));
}
g_goutname = g_gt2;
({ rt_trace_push("next_arg", 7204); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
}
else if (rt_truth(rt_cmp(g_gt2, v_str_lit("--lib"), "=="))) {
g_glib = v_int(1);
({ rt_trace_push("next_arg", 7208); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
}
else if (rt_truth(rt_cmp(g_gmode, v_str_lit("run"), "=="))) {
g_gextra = rt_add(g_gextra, v_str_lit(" "));
if (rt_truth(({ Val _bo243 = rt_strfind(g_gt2, v_str_lit(" "), v_int(0)); Val _bo244 = v_int(0); rt_cmp(_bo243, _bo244, ">="); }))) {
g_gextra = rt_add(rt_add(rt_add(g_gextra, v_str_lit("\"")), g_gt2), v_str_lit("\""));
}
else {
g_gextra = rt_add(g_gextra, g_gt2);
}
({ rt_trace_push("next_arg", 7215); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
}
else {
Val _pv795 = rt_add(v_str_lit("imporc: 未知参数 "), g_gt2);
rt_print_val(_pv795); rt_print_nl();
Val _pv796 = v_str_lit("用法：imporc [run|build|check] <脚本> [-o 输出]  或  imporc version");
rt_print_val(_pv796); rt_print_nl();
rt_exit(v_int(2));
}
}
}
g_gexedir = rt_exedir();
g_gk = rt_sub(rt_len(g_gexedir), v_int(1));
while (rt_truth(rt_cmp(g_gk, v_int(0), ">"))) {
g_gc = rt_strcut(g_gexedir, g_gk, rt_add(g_gk, v_int(1)));
if (rt_truth(({ Val _or798 = (rt_cmp(g_gc, v_str_lit("\\"), "==")); rt_truth(_or798) ? _or798 : (rt_cmp(g_gc, v_str_lit("/"), "==")); }))) {
break;
}
g_gk = rt_sub(g_gk, v_int(1));
}
g_glast = rt_strcut(g_gexedir, rt_add(g_gk, v_int(1)), rt_len(g_gexedir));
g_ghome = v_str_lit(".");
if (rt_truth(rt_cmp(g_glast, v_str_lit("impor"), "=="))) {
g_ghome = rt_strcut(g_gexedir, v_int(0), g_gk);
}
if (rt_truth(rt_cmp(rt_len(g_ghome), v_int(0), "=="))) {
g_ghome = v_str_lit(".");
}
g_src = rt_fileread(g_gscript);
g_graw = g_src;
if (rt_truth(rt_cmp(g_glib, v_int(1), "=="))) {
g_gexpdefs = ({ rt_trace_push("mi_export_defs", 7260); Val _tr = c_mi_export_defs(g_src); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_goutname, v_str_lit("out2.exe"), "=="))) {
g_goutname = v_str_lit("out2.dll");
}
}
if (rt_truth(({ Val _an799 = (rt_cmp(g_gmode, v_str_lit("build"), "==")); rt_truth(_an799) ? (rt_cmp(g_glib, v_int(0), "==")) : _an799; }))) {
if (rt_truth(rt_fileexists(g_goutname))) {
g_sidef = rt_add(g_goutname, v_str_lit(".impsrc"));
if (rt_truth(rt_fileexists(g_sidef))) {
g_stamp = ({ Val _bo245 = rt_add(g_graw, v_str_lit("\n@@rt:")); Val _bo246 = rt_tostr(({ Val _ib2[1] = {rt_add(g_ghome, v_str_lit("\\impor\\c_runtime.c"))}; rt_builtin_call("filesize", _ib2, 1); })); rt_add(_bo245, _bo246); });
if (rt_truth(rt_cmp(rt_fileread(g_sidef), g_stamp, "=="))) {
Val _pv800 = g_gname;
Val _pv801 = v_str_lit(": 已是最新（源码未变，跳过编译） ");
Val _pv802 = g_goutname;
rt_print_val(_pv800); rt_print_sep(); rt_print_val(_pv801); rt_print_sep(); rt_print_val(_pv802); rt_print_nl();
rt_exit(v_int(0));
}
}
}
}
g_gname = g_gscript;
if (rt_truth(({ Val _bo247 = rt_strfind(g_src, v_str_lit("important"), v_int(0)); Val _bo248 = v_int(0); rt_cmp(_bo247, _bo248, "=="); }))) {
g_nlp0 = rt_strfind(g_src, v_str_lit("\n"), v_int(0));
if (rt_truth(rt_cmp(g_nlp0, v_int(0), ">="))) {
g_src = rt_strcut(g_src, rt_add(g_nlp0, v_int(1)), rt_len(g_src));
}
else {
g_src = v_str_lit("");
}
}
g_src = ({ rt_trace_push("mi_expand_imports", 7285); Val _tr = c_mi_expand_imports(g_src, g_gscript); rt_trace_pop(); _tr; });
if (rt_truth(rt_fileexists(v_str_lit("_dump_expanded")))) {
rt_filewrite(v_str_lit("_expanded.impor"), g_src);
}
if (rt_truth(({ rt_trace_push("mi_has_cn_decl", 7291); Val _tr = c_mi_has_cn_decl(g_src); rt_trace_pop(); _tr; }))) {
g_gcn = v_int(1);
}
if (rt_truth(({ Val _bo249 = rt_strfind(g_src, v_str_lit("important"), v_int(0)); Val _bo250 = v_int(0); rt_cmp(_bo249, _bo250, "=="); }))) {
g_nlpos = rt_strfind(g_src, v_str_lit("\n"), v_int(0));
if (rt_truth(rt_cmp(g_nlpos, v_int(0), ">="))) {
g_src = rt_strcut(g_src, rt_add(g_nlpos, v_int(1)), rt_len(g_src));
}
else {
g_src = v_str_lit("");
}
}
g_src = ({ rt_trace_push("mi_brace_to_indent", 7303); Val _tr = c_mi_brace_to_indent(g_src); rt_trace_pop(); _tr; });
g_src = ({ rt_trace_push("mi_interp", 7304); Val _tr = c_mi_interp(g_src); rt_trace_pop(); _tr; });
g_gsrc = g_src;
g_gsrcn = rt_len(g_gsrc);
g_gpdepth = v_int(0);
({ rt_trace_push("mi_preregister", 7308); Val _tr = c_mi_preregister(g_gsrc); rt_trace_pop(); _tr; });
g_gline_cpos = v_int(0);
g_gline_cline = v_int(1);
g_gpos = v_int(0);
g_gprev_nl = v_bool(1);
({ rt_trace_push("scan", 7316); Val _tr = c_scan(); rt_trace_pop(); _tr; });
while (rt_truth(rt_cmp(g_gtype, v_int(5), "!="))) {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("class"), "=="))) {
({ rt_trace_push("scan", 7320); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
({ rt_trace_push("scan", 7322); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 7324); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("scan", 7325); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("expect_op", 7326); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
}
g_cldepth = v_int(1);
/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (g_gtype.t == V_INT && g_cldepth.t == V_INT) {
long long _f_gtype = g_gtype.i;
long long _f_cldepth = g_cldepth.i;
while (((_f_cldepth > 0LL) && (_f_gtype != 5LL))) {
if (_f_gtype == 6LL) {
{ long long _a = _f_cldepth, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_cldepth = _r; }
}
else {
if (_f_gtype == 7LL) {
{ long long _a = _f_cldepth, _b = 1LL; unsigned long long _w = (unsigned long long)_a - (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _b) & (_a ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（减法）"); _f_cldepth = _r; }
}
}
g_gtype = v_int(_f_gtype);
g_cldepth = v_int(_f_cldepth);
({ rt_trace_push("scan", 7334); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (g_gtype.t != V_INT) { _fdv = 1; break; }
_f_gtype = g_gtype.i;
if (g_cldepth.t != V_INT) { _fdv = 1; break; }
_f_cldepth = g_cldepth.i;
}
if (_fdv == 0) {
g_gtype = v_int(_f_gtype);
g_cldepth = v_int(_f_cldepth);
}
}
while (rt_truth(({ Val _an803 = (rt_cmp(g_cldepth, v_int(0), ">")); rt_truth(_an803) ? (rt_cmp(g_gtype, v_int(5), "!=")) : _an803; }))) {
if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
g_cldepth = rt_add(g_cldepth, v_int(1));
}
else {
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
g_cldepth = rt_sub(g_cldepth, v_int(1));
}
}
({ rt_trace_push("scan", 7334); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
}
else {
if (rt_truth(rt_cmp(g_gtok, v_str_lit("def"), "=="))) {
({ rt_trace_push("scan", 7337); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
g_fname = g_gtok;
({ rt_trace_push("scan", 7340); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_np = v_int(0);
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
({ rt_trace_push("scan", 7343); Val _tr = c_scan(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
while (rt_truth(v_int(1))) {
g_np = rt_add(g_np, v_int(1));
({ rt_trace_push("scan", 7350); Val _tr = c_scan(); rt_trace_pop(); _tr; });
({ rt_trace_push("mi_skip_annot", 7351); Val _tr = c_mi_skip_annot(); rt_trace_pop(); _tr; });
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
({ rt_trace_push("scan", 7353); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
break;
}
}
}
}
({ rt_trace_push("add_func", 7356); Val _tr = c_add_func(g_fname, g_np); rt_trace_pop(); _tr; });
}
}
({ rt_trace_push("scan", 7359); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
g_gpos = v_int(0);
g_gpdepth = v_int(0);
g_gprev_nl = v_bool(1);
g_gindstack = v_str_lit("0|");
g_gvars = v_str_lit("");
rt_sbtrunc(v_int(1), v_int(0));
rt_sbtrunc(v_int(1), v_int(0));
rt_sbtrunc(v_int(0), v_int(0));
rt_sbtrunc(v_int(0), v_int(0));
g_gclosure = v_str_lit("");
g_gdecls = v_str_lit("");
g_gcaps = v_str_lit("");
g_gclos_seq = v_int(0);
g_gclosure_depth = v_int(0);
({ rt_trace_push("scan", 7379); Val _tr = c_scan(); rt_trace_pop(); _tr; });
/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (g_gtype.t == V_INT && g_gfail.t == V_INT) {
long long _f_gtype = g_gtype.i;
long long _f_gfail = g_gfail.i;
while (((_f_gtype != 5LL) && (!((_f_gfail != 0))))) {
g_gtype = v_int(_f_gtype);
g_gfail = v_int(_f_gfail);
({ rt_trace_push("gen_block", 7382); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
if (g_gtype.t != V_INT) { _fdv = 1; break; }
_f_gtype = g_gtype.i;
if (g_gfail.t != V_INT) { _fdv = 1; break; }
_f_gfail = g_gfail.i;
}
if (_fdv == 0) {
g_gtype = v_int(_f_gtype);
g_gfail = v_int(_f_gfail);
}
}
while (rt_truth(({ Val _an804 = (rt_cmp(g_gtype, v_int(5), "!=")); rt_truth(_an804) ? (rt_not(g_gfail)) : _an804; }))) {
({ rt_trace_push("gen_block", 7382); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
}
}
if (rt_truth(g_gfail)) {
Val _pv805 = g_gname;
Val _pv806 = v_str_lit(": 第");
Val _pv807 = ({ rt_trace_push("mi_line_at", 7383); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv808 = v_str_lit("行: 编译失败，不生成产物");
rt_print_val(_pv805); rt_print_sep(); rt_print_val(_pv806); rt_print_sep(); rt_print_val(_pv807); rt_print_sep(); rt_print_val(_pv808); rt_print_nl();
rt_exit(g_grc);
}
else {
if (rt_truth(rt_cmp(g_gmode, v_str_lit("check"), "=="))) {
Val _pv809 = g_gname;
Val _pv810 = v_str_lit(": 检查通过（语法与转译；未调用 C 编译器、未生成产物）");
rt_print_val(_pv809); rt_print_sep(); rt_print_val(_pv810); rt_print_nl();
rt_exit(v_int(0));
}
g_rt = rt_fileread(rt_add(g_ghome, v_str_lit("\\impor\\c_runtime.c")));
g_ccode = rt_add(v_str_lit("/* by imporc.impor (self-hosted) */\n"), g_rt);
g_proto = v_str_lit("");
g_i2 = v_int(0);
g_f1 = v_str_lit("");
g_fcnt = v_int(0);
g_curname = v_str_lit("");
g_curnp = v_int(0);
while (rt_truth(rt_cmp(g_i2, rt_len(g_gfuncs2), "<"))) {
g_c2 = rt_strcut(g_gfuncs2, g_i2, rt_add(g_i2, v_int(1)));
if (rt_truth(rt_cmp(g_c2, v_str_lit(";"), "=="))) {
if (rt_truth(rt_cmp(g_fcnt, v_int(0), "=="))) {
g_curname = g_f1;
g_fcnt = v_int(1);
}
else {
g_curnp = rt_to_num(g_f1);
g_ps = v_str_lit("");
g_j2 = v_int(0);
/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (g_j2.t == V_INT && g_curnp.t == V_INT) {
long long _f_j2 = g_j2.i;
long long _f_curnp = g_curnp.i;
while ((_f_j2 < _f_curnp)) {
if (_f_j2 > 0LL) {
g_ps = rt_add(g_ps, v_str_lit(", "));
}
g_ps = rt_add(g_ps, v_str_lit("Val"));
{ long long _a = _f_j2, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_j2 = _r; }
}
if (_fdv == 0) {
g_j2 = v_int(_f_j2);
g_curnp = v_int(_f_curnp);
}
}
while (rt_truth(rt_cmp(g_j2, g_curnp, "<"))) {
if (rt_truth(rt_cmp(g_j2, v_int(0), ">"))) {
g_ps = rt_add(g_ps, v_str_lit(", "));
}
g_ps = rt_add(g_ps, v_str_lit("Val"));
g_j2 = rt_add(g_j2, v_int(1));
}
}
g_proto = rt_add(rt_add(rt_add(rt_add(rt_add(g_proto, v_str_lit("static Val c_")), g_curname), v_str_lit("(")), g_ps), v_str_lit(");\n"));
g_fcnt = v_int(0);
}
g_f1 = v_str_lit("");
}
else {
g_f1 = rt_add(g_f1, g_c2);
}
g_i2 = rt_add(g_i2, v_int(1));
}
g_ccode = rt_add(g_ccode, g_proto);
g_ccode = rt_add(g_ccode, g_gdecls);
g_i = v_int(0);
g_vn = v_str_lit("");
while (rt_truth(rt_cmp(g_i, rt_len(g_gvars), "<"))) {
g_c = rt_strcut(g_gvars, g_i, rt_add(g_i, v_int(1)));
if (rt_truth(rt_cmp(g_c, v_str_lit("|"), "=="))) {
if (rt_truth(rt_cmp(rt_len(g_vn), v_int(0), ">"))) {
g_ccode = rt_add(rt_add(rt_add(g_ccode, v_str_lit("Val g_")), g_vn), v_str_lit(";\n"));
g_vn = v_str_lit("");
}
}
else {
g_vn = rt_add(g_vn, g_c);
}
g_i = rt_add(g_i, v_int(1));
}
({ rt_trace_push("gf_add", 7439); Val _tr = c_gf_add(({ rt_trace_push("gf_take", 7438); Val _tr = c_gf_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
g_ccode = ({ Val _bo251 = g_ccode; Val _bo252 = rt_sbtext(v_int(0)); rt_add(_bo251, _bo252); });
g_ccode = rt_add(g_ccode, g_gclosure);
if (rt_truth(rt_cmp(g_glib, v_int(1), "=="))) {
g_ccode = rt_add(g_ccode, ({ rt_trace_push("mi_lib_wrap", 7444); Val _tr = c_mi_lib_wrap(g_gexpdefs); rt_trace_pop(); _tr; }));
}
({ rt_trace_push("gout_add", 7445); Val _tr = c_gout_add(({ rt_trace_push("go_take", 7444); Val _tr = c_go_take(); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
g_ccode = ({ Val _bo255 = ({ Val _bo253 = rt_add(g_ccode, v_str_lit("int main(int argc, char **argv) {\n    rt_args_init(argc, argv);\n")); Val _bo254 = rt_sbtext(v_int(1)); rt_add(_bo253, _bo254); }); Val _bo256 = v_str_lit("    return 0;\n}\n"); rt_add(_bo255, _bo256); });
if (rt_truth(rt_cmp(g_gmode, v_str_lit("run"), "=="))) {
({ Val _ib3[1] = {v_str_lit("_run_tmp")}; rt_builtin_call("filemkdir", _ib3, 1); });
g_rsrc = v_str_lit("_run_tmp\\run.c");
g_rexe = v_str_lit("_run_tmp\\run.exe");
g_rst = v_str_lit("_run_tmp\\run.seal");
g_rhit = v_bool(0);
if (rt_truth(({ Val _an811 = (rt_fileexists(g_rst)); rt_truth(_an811) ? (rt_fileexists(g_rexe)) : _an811; }))) {
if (rt_truth(rt_cmp(rt_fileread(g_rst), g_ccode, "=="))) {
g_rhit = v_bool(1);
}
}
if (rt_truth(rt_not(g_rhit))) {
rt_filewrite(g_rsrc, g_ccode);
rt_filewrite(g_rst, v_str_lit("__IMPORC_STALE__"));
if (rt_truth(rt_fileexists(g_rexe))) {
rt_system(rt_add(rt_add(v_str_lit("del /q \""), g_rexe), v_str_lit("\"")));
}
g_rrc = rt_system(({ rt_trace_push("cc_cmd", 7473); Val _tr = c_cc_cmd(g_rsrc, g_rexe, g_ghome); rt_trace_pop(); _tr; }));
if (rt_truth(rt_not(rt_fileexists(g_rexe)))) {
Val _pv812 = g_gname;
Val _pv813 = v_str_lit(": 第");
Val _pv814 = ({ rt_trace_push("mi_line_at", 7477); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv815 = v_str_lit("行: C 编译失败，未生成可执行文件 rc=");
Val _pv816 = g_rrc;
rt_print_val(_pv812); rt_print_sep(); rt_print_val(_pv813); rt_print_sep(); rt_print_val(_pv814); rt_print_sep(); rt_print_val(_pv815); rt_print_sep(); rt_print_val(_pv816); rt_print_nl();
rt_exit(v_int(2));
}
rt_filewrite(g_rst, g_ccode);
}
g_rrun = rt_system(rt_add(g_rexe, g_gextra));
rt_exit(g_rrun);
}
rt_filewrite(v_str_lit("out2.c"), g_ccode);
g_gtccout = v_str_lit("out2_tcc.exe");
if (rt_truth(rt_cmp(g_glib, v_int(1), "=="))) {
g_htxt = v_str_lit("/* 由 Impor imporc --lib 生成，勿手改。 */\n#ifndef IMPOR_LIB_H\n#define IMPOR_LIB_H\n\n#include <stddef.h>\n\n#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n#ifndef IMPOR_API\n#  define IMPOR_API __declspec(dllexport)\n#endif\n\n");
g_htxt = rt_add(g_htxt, g_glibhdr);
g_htxt = rt_add(g_htxt, v_str_lit("\nIMPOR_API void impor_free_str(const char *s);\nIMPOR_API void impor_runtime_shutdown(void);\n\n#ifdef __cplusplus\n}\n#endif\n\n#endif\n"));
rt_filewrite(v_str_lit("out2_lib.h"), g_htxt);
g_dllout = v_str_lit("out2_tcc.dll");
if (rt_truth(rt_fileexists(g_dllout))) {
rt_system(rt_add(rt_add(v_str_lit("del /q \""), g_dllout), v_str_lit("\"")));
}
g_lrc = rt_system(rt_add(rt_add(rt_add(v_str_lit("\""), g_ghome), v_str_lit("\\impor\\tcc\\win32\\x86_64-win32-tcc.exe\" -shared -rdynamic -DIMPOR_BUILD_DLL out2.c -o ")), g_dllout));
if (rt_truth(rt_not(rt_fileexists(g_dllout)))) {
Val _pv817 = g_gname;
Val _pv818 = v_str_lit(": 第");
Val _pv819 = ({ rt_trace_push("mi_line_at", 7500); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv820 = v_str_lit("行: DLL 链接失败 rc=");
Val _pv821 = g_lrc;
rt_print_val(_pv817); rt_print_sep(); rt_print_val(_pv818); rt_print_sep(); rt_print_val(_pv819); rt_print_sep(); rt_print_val(_pv820); rt_print_sep(); rt_print_val(_pv821); rt_print_nl();
rt_exit(v_int(2));
}
g_hname = g_goutname;
if (rt_truth(({ Val _bo257 = rt_strfind(g_hname, v_str_lit(".dll"), v_int(0)); Val _bo258 = v_int(0); rt_cmp(_bo257, _bo258, ">="); }))) {
g_hname = rt_add(rt_strcut(g_hname, v_int(0), rt_sub(rt_len(g_hname), v_int(4))), v_str_lit(".h"));
}
if (rt_truth(rt_cmp(g_goutname, g_dllout, "!="))) {
rt_filemv(g_dllout, g_goutname);
}
rt_filemv(v_str_lit("out2_lib.h"), g_hname);
Val _pv822 = g_gname;
Val _pv823 = v_str_lit(": 已生成 ");
Val _pv824 = g_goutname;
Val _pv825 = v_str_lit(" 和 ");
Val _pv826 = g_hname;
rt_print_val(_pv822); rt_print_sep(); rt_print_val(_pv823); rt_print_sep(); rt_print_val(_pv824); rt_print_sep(); rt_print_val(_pv825); rt_print_sep(); rt_print_val(_pv826); rt_print_nl();
rt_exit(v_int(0));
}
if (rt_truth(rt_fileexists(g_gtccout))) {
rt_system(rt_add(rt_add(v_str_lit("del /q \""), g_gtccout), v_str_lit("\"")));
}
g_rc = rt_system(({ rt_trace_push("cc_cmd", 7512); Val _tr = c_cc_cmd(v_str_lit("out2.c"), g_gtccout, g_ghome); rt_trace_pop(); _tr; }));
if (rt_truth(rt_not(rt_fileexists(g_gtccout)))) {
Val _pv827 = g_gname;
Val _pv828 = v_str_lit(": 第");
Val _pv829 = ({ rt_trace_push("mi_line_at", 7516); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _pv830 = v_str_lit("行: C 编译失败，未生成产物 rc=");
Val _pv831 = g_rc;
rt_print_val(_pv827); rt_print_sep(); rt_print_val(_pv828); rt_print_sep(); rt_print_val(_pv829); rt_print_sep(); rt_print_val(_pv830); rt_print_sep(); rt_print_val(_pv831); rt_print_nl();
rt_exit(v_int(2));
}
else {
if (rt_truth(rt_cmp(g_goutname, g_gtccout, "!="))) {
rt_filemv(g_gtccout, g_goutname);
}
rt_filewrite(rt_add(g_goutname, v_str_lit(".impsrc")), ({ Val _bo259 = rt_add(g_graw, v_str_lit("\n@@rt:")); Val _bo260 = rt_tostr(({ Val _ib4[1] = {rt_add(g_ghome, v_str_lit("\\impor\\c_runtime.c"))}; rt_builtin_call("filesize", _ib4, 1); })); rt_add(_bo259, _bo260); }));
Val _pv832 = g_gname;
Val _pv833 = v_str_lit(": 已生成 ");
Val _pv834 = g_goutname;
rt_print_val(_pv832); rt_print_sep(); rt_print_val(_pv833); rt_print_sep(); rt_print_val(_pv834); rt_print_nl();
if (rt_truth(rt_cmp(g_gmode, v_str_lit("run"), "=="))) {
g_rc2 = rt_system(rt_add(rt_add(v_str_lit("\""), g_goutname), v_str_lit("\"")));
rt_exit(g_rc2);
}
}
}
    return 0;
}
