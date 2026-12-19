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
/* v5.25：_msize / malloc_usable_size —— 用来精确记账当前占用。
   只在有它的平台上引入：musl（--static 构建）没有 <malloc.h>，那边不记账（预算形同关闭），
   但分配失败仍然照常报 E1013。 */
#if defined(_WIN32) || defined(__GLIBC__)
#include <malloc.h>
#endif
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#include <process.h>   /* v5.21：_beginthreadex —— 线程要 malloc/fprintf，不能裸用 CreateThread */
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
#include <unistd.h>
#include <dirent.h>
#include <dlfcn.h>
#include <pthread.h>
#include <sys/wait.h>
#include <signal.h>
#define IMPOR_STDCALL
#endif

/* ===== 分配器（v4.1 DLL 堆 + v5.25 内存安全网） =====
   v4.1 的背景：tcc 生成的 DLL 第一次走 CRT malloc 时，会往 msvcrt.dll 的共享退出表
   登记堆清理钩子；宿主 FreeLibrary 卸载 DLL 后，进程退出仍会调到已卸载代码，触发
   0xC0000005。改用 GetProcessHeap() 分配后，DLL 不再登记该钩子，
   “加载 → 调用 → 卸载 → 退出”全程退出码为 0（2026-11-21 实测）。

   v5.25 的背景：所有分配都改走 rt_malloc / rt_calloc / rt_realloc / rt_free，因为
   「运行时一句错都不报、跑了一阵才崩」几乎都出在内存上，而旧实现有三处漏洞：
   1) 失败返回 NULL 就完事。40 个 malloc 里有多半写成 `if (p) { ... }`，分配失败时
      静默少做一步，最后在某个不相关的地方踩空指针 —— 报错位置离真凶几万行。
   2) 没有任何预算。`while (true) { a.push(i) }` 会把机器跑到换页，十几秒后
      0xC00000FD / 0xC0000005 退出，用户只看到窗口没了。
   3) `calloc(c, n)` 的 c*n 不查溢出，溢出成小数字反而"分配成功"，之后按原意
      越界写 —— 这是最难查的一种：写坏的是别人的堆。
   现在的口径：分配失败 → MemoryError[E1013]；占用超过预算 → MemoryLimit[E1022]；
   元素数相乘溢出 → MemoryError[E1013]（文案里点明是数量级算错）。三条都有位置、
   为什么、修复，和解释器同一套。 */
static void rt_throw(const char *t, const char *m);
static void rt_abort(const char *msg);
static void rt_free(void *p);
static void rt_fatal(const char *t, const char *m);
static const char *rt_diag_why(const char *t);
static const char *rt_diag_fix(const char *t);
static const char *rt_err_code(const char *t);

static unsigned long long g_live_bytes = 0;    /* 当前占用（按真实块大小记账） */
static unsigned long long g_peak_bytes = 0;    /* 峰值，给 impor mem / 诊断用 */
static unsigned long long g_alloc_budget = 0;  /* 0 = 不设上限 */
static int g_alloc_ready = 0;

static void *rt_raw_alloc(size_t n);
static void *rt_raw_realloc(void *p, size_t n);
static void rt_raw_free(void *p);
static size_t rt_raw_size(void *p);

#if defined(IMPOR_BUILD_DLL) && defined(_WIN32)
static void *rt_raw_alloc(size_t n) {
    return HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n ? n : (size_t)1);
}
static void *rt_raw_realloc(void *p, size_t n) {
    HANDLE hp = GetProcessHeap();
    if (!p) return HeapAlloc(hp, HEAP_ZERO_MEMORY, n ? n : (size_t)1);
    if (!n) { HeapFree(hp, 0, p); return NULL; }
    return HeapReAlloc(hp, HEAP_ZERO_MEMORY, p, n);
}
static void rt_raw_free(void *p) { if (p) HeapFree(GetProcessHeap(), 0, p); }
static size_t rt_raw_size(void *p) { return p ? (size_t)HeapSize(GetProcessHeap(), 0, p) : 0; }
#else
/* (malloc) 这种写法是故意的：本文件后面会 #define malloc，加了括号的宏名不会被展开，
   这里必须拿到真正的 libc 分配器，否则会变成自己调自己。 */
static void *rt_raw_alloc(size_t n) { return (malloc)(n ? n : (size_t)1); }
static void *rt_raw_realloc(void *p, size_t n) { return (realloc)(p, n); }
static void rt_raw_free(void *p) { (free)(p); }
#if defined(_WIN32)
/* MinGW / MSVC 同源：_msize 拿真实块大小。
   这一条很重要 —— v5.25 第一版在 Windows 上退化成「只按请求大小加、永不减」，
   自举编译跑到 2GB 预算就误报 E1022，等于把好程序当坏程序掐掉。
   拿不到真实大小时一律返回 0，调用方据此完全不记账（宁可没有预算，也不要错账）。 */
static size_t rt_raw_size(void *p) { return p ? _msize(p) : 0; }
#elif defined(__GLIBC__)
static size_t rt_raw_size(void *p) { return p ? malloc_usable_size(p) : 0; }
#else
static size_t rt_raw_size(void *p) { (void)p; return 0; }
#endif
#endif

/* 机器总内存（MB）。拿不到返回 0，调用方退回固定默认值。
   Windows 走 GlobalMemoryStatusEx；Linux 读 /proc/meminfo 的 MemTotal。
   这一层只读一次、只用来定预算，失败不影响任何功能。 */
static unsigned long long rt_total_ram_mb(void) {
#if defined(_WIN32)
    MEMORYSTATUSEX ms;
    memset(&ms, 0, sizeof(ms));
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms))
        return (unsigned long long)(ms.ullTotalPhys >> 20);
    return 0;
#elif defined(__linux__)
    FILE *f = fopen("/proc/meminfo", "r");
    char line[128];
    unsigned long long kb = 0;
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "MemTotal:", 9) == 0) { sscanf(line + 9, "%llu", &kb); break; }
    }
    fclose(f);
    return kb >> 10;
#else
    return 0;
#endif
}

static void rt_alloc_stats(void) {
    if (!getenv("IMPOR_ALLOC_STATS")) return;
    fprintf(stderr, "[alloc] 当前占用 %llu MB，峰值 %llu MB，上限 %llu MB\n",
            g_live_bytes >> 20, g_peak_bytes >> 20, g_alloc_budget >> 20);
}

static void rt_alloc_init(void) {
    const char *e;
    unsigned long long ram;
    if (g_alloc_ready) return;
    g_alloc_ready = 1;
    atexit(rt_alloc_stats);
    e = getenv("IMPOR_MAX_ALLOC_MB");
    if (e && *e) {
        long long mb = atoll(e);
        g_alloc_budget = mb > 0 ? (unsigned long long)mb * 1024ULL * 1024ULL : 0ULL;
        return;
    }
    /* v5.25：默认上限跟着机器走，而不是写死一个数字。
       为什么要自适应：自举编译种子（imporc 编自己）的峰值实测 4478 MB（IMPOR_ALLOC_STATS=1
       测得，64 位产物；32 位时代是 2.01GB）。写死 2048 会把编译器自己掐死 —— 实测
       rc=0xC0000005，而且因为发生在深层分配中，连报错都没来得及打出来。
       所以取「总内存的 65%，不低于 6144MB、不高于 32GB」：
         · 8GB 机器 → 6.0GB，够自举（4478MB）；
         · 16GB 机器 → 10.4GB，跑飞的大循环仍会在拖垮系统之前被拦住；
         · 32GB 以上 → 封顶 32GB，避免预算大到失去意义。
       仍然留 IMPOR_MAX_ALLOC_MB 手动覆盖，设 0 表示完全不设上限。 */
    ram = rt_total_ram_mb();
    if (ram) {
        unsigned long long mb = ram * 65ULL / 100ULL;
        if (mb < 6144ULL) mb = 6144ULL;
        if (mb > 32768ULL) mb = 32768ULL;
        g_alloc_budget = mb * 1024ULL * 1024ULL;
    } else {
        g_alloc_budget = 6144ULL * 1024ULL * 1024ULL;
    }
    atexit(rt_alloc_stats);
}

/* 分配失败的三条出口。注意：这条路径本身不能分配内存（否则失败里再失败），
   所以文案走静态缓冲 + snprintf。
   v5.25 起这里是 fatal：直接打完整诊断再 exit(1)，不走 rt_throw。
   理由是 Rust 的默认口径 —— 分配失败是 abort，不是 panic 可捕获。
   一旦让它进 try/catch，程序会在「数组长到一半、字符串拼到一半」的状态里被 catch 接住
   继续跑，随后在别处踩空指针（实测就是这样变成 0xC0000005 的）。
   宁可在错的地方干净停住，也不要带着半个结构体继续跑。 */
static void rt_alloc_fail(unsigned long long want, int overflow) {
    static char buf[400];
    static char w[32], live[32], cap[32];
    static int in_fail = 0;
    /* 小请求按 KB 显示，否则 "本次还要 0 MB" 会误导。 */
#define RT_SZ(dst, v) do { \
        if ((v) >= 1024ULL * 1024ULL) snprintf(dst, sizeof(dst), "%llu MB", (v) >> 20); \
        else snprintf(dst, sizeof(dst), "%llu KB", ((v) + 1023ULL) >> 10); \
    } while (0)
    RT_SZ(w, (unsigned long long)(want ? want : 1));
    RT_SZ(live, g_live_bytes);
    RT_SZ(cap, g_alloc_budget);
#undef RT_SZ
    if (overflow) {
        snprintf(buf, sizeof(buf),
                 "内存请求的数量级算错了：元素数 × 单元素字节数已经超出可分配范围"
                 "（本次请求 %s），通常是 << 或 * 的倍数写多了几位", w);
    } else if (g_alloc_budget && g_live_bytes + want > g_alloc_budget) {
        snprintf(buf, sizeof(buf),
                 "内存占用超过上限：当前占用 %s，本次还要 %s（上限 %s，"
                 "可用 IMPOR_MAX_ALLOC_MB 调大，设 0 表示不限）。最常见的原因是循环里"
                 "不停 push / 拼字符串，而没有把旧数据放掉", live, w, cap);
    } else {
        snprintf(buf, sizeof(buf),
                 "内存分配失败：本次申请 %s，系统已经给不出这么多连续内存"
                 "（当前占用 %s）", w, live);
    }
    /* 收尾本身可能还要分配（诊断用的 TLS 块、行号表）。这时不能再走一遍完整诊断，
       否则就是「失败里再失败」的无限递归。宁可少打两行，也绝不打转。 */
    if (in_fail) {
        fprintf(stderr, "%s: %s [%s]\n", overflow ? "MemoryError" :
                (g_alloc_budget && g_live_bytes + want > g_alloc_budget ? "MemoryLimit" : "MemoryError"),
                buf, "E1013");
        fflush(stderr);
        exit(1);
    }
    in_fail = 1;
    if (overflow) rt_fatal("MemoryError", buf);
    else if (g_alloc_budget && g_live_bytes + want > g_alloc_budget)
        rt_fatal("MemoryLimit", buf);
    else
        rt_fatal("MemoryError", buf);
}

static void *rt_alloc_impl(size_t n, int zero) {
    void *p;
    size_t real;
    rt_alloc_init();
    if (!n) n = 1;
    if (g_alloc_budget && g_live_bytes + (unsigned long long)n > g_alloc_budget)
        rt_alloc_fail((unsigned long long)n, 0);
    p = rt_raw_alloc(n);
    if (!p) rt_alloc_fail((unsigned long long)n, 0);
    if (zero) memset(p, 0, n);
    /* 只有能问到真实块大小才记账：拿不到就不记（g_live_bytes 恒 0，预算形同关闭）。
       绝不用「请求大小」冒充真实大小 —— 那样释放时对不上账，会把正常程序误判成超限。 */
    real = rt_raw_size(p);
    if (real) {
        g_live_bytes += (unsigned long long)real;
        if (g_live_bytes > g_peak_bytes) g_peak_bytes = g_live_bytes;
    }
    return p;
}

static void *rt_malloc(size_t n) { return rt_alloc_impl(n, 0); }

static void *rt_calloc(size_t c, size_t n) {
    if (c && n > (size_t)-1 / c) rt_alloc_fail((unsigned long long)c * n, 1);
    return rt_alloc_impl(c * n, 1);
}

static void *rt_realloc(void *p, size_t n) {
    void *q;
    size_t old, nw;
    rt_alloc_init();
    if (!n) { if (p) rt_free(p); return NULL; }
    if (p && !(old = rt_raw_size(p))) {
        /* 拿不到旧块大小：照常 realloc，但不记账（账目不能猜）。 */
        q = rt_raw_realloc(p, n);
        if (!q) rt_alloc_fail((unsigned long long)n, 0);
        return q;
    }
    old = p ? old : 0;
    if (g_alloc_budget && g_live_bytes - old + (unsigned long long)n > g_alloc_budget)
        rt_alloc_fail((unsigned long long)n, 0);
    q = rt_raw_realloc(p, n);
    if (!q) rt_alloc_fail((unsigned long long)n, 0);
    nw = rt_raw_size(q);
    if (nw) {
        g_live_bytes = g_live_bytes >= (unsigned long long)old
                       ? g_live_bytes - (unsigned long long)old : 0ULL;
        g_live_bytes += (unsigned long long)nw;
        if (g_live_bytes > g_peak_bytes) g_peak_bytes = g_live_bytes;
    }
    return q;
}

static void rt_free(void *p) {
    size_t real;
    if (!p) return;
    real = rt_raw_size(p);
    if (real && g_live_bytes >= (unsigned long long)real) g_live_bytes -= (unsigned long long)real;
    rt_raw_free(p);
}

static char *rt_strdup(const char *s) {
    size_t n = strlen(s ? s : "") + 1;
    char *d = (char *)rt_malloc(n);
    memcpy(d, s ? s : "", n);
    return d;
}

#define malloc(n) rt_malloc((size_t)(n))
#define calloc(c, n) rt_calloc((size_t)(c), (size_t)(n))
#define realloc(p, n) rt_realloc((void *)(p), (size_t)(n))
#define free(p) rt_free((void *)(p))
#define strdup(s) rt_strdup(s)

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
static ClassInfo *g_cls_tab[64];
static int g_cls_n = 0;

/* v3.9：FFI 调用。ffi_open 返回库路径；ffi_call 由代码生成器按字面量
   argtypes 生成强类型包装（见 ctrans._gen_ffi_call），这里提供符号解析。 */
static Val rt_ffi_open(Val path);
static Val rt_ffi_call(Val lib, Val func, Val args, Val ret, Val argtypes);
static Val rt_ffi_alloc(Val size);
static Val rt_ffi_read_i64(Val addr);
static Val rt_ffi_read_str_at(Val addr);
static Val rt_mem_get8(Val addr);
static void *rt_ffi_sym(Val lib, Val func);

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
    long spin = 0;
    while (RT_CAS32(&g_rt_lock_mem, 1, 0) != 0) {
#if defined(_WIN32)
        Sleep(0);
#endif
        /* v5.21 诊断：设 IMPOR_LOCK_DEBUG=1 时，卡在内存锁上超过 2000 万次就喊一声，
           省得以后又对着「程序不动了」干瞪眼。*/
        if (++spin == 20000000L) {
            const char *dbg = getenv("IMPOR_LOCK_DEBUG");
            if (dbg && *dbg && *dbg != '0')
                fprintf(stderr, "[lock] 内存锁等待超过 2000 万次，仍被占用\n");
        }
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

typedef struct RtTls {
    jmp_buf jmp[64];
    int jmp_n;
    char err_type[128];
    char err_msg[512];
    const char *trace[128];
    int trace_line[128];
    int trace_n;
    int cur_line;
    long long tid;          /* 首次访问时分配，线程内稳定 */
    char *stack_top;        /* v5.21：本线程的栈基准（递归守卫用，绝不能放全局） */
    char *stack_lo;         /* v5.24：本线程栈的真实下界（Windows 上按 API 取，取不到就留空） */
    char *stack_hi;         /* v5.24：上界，只用来在报错里说"本线程栈多大" */
    long long fn_depth;     /* v5.22：本线程当前的 Impor 函数嵌套层数 */
    long long depth_save[66]; /* v5.22：try 块的层数快照（longjmp 回来要还原） */
    char stack_msg[256];    /* v5.24：栈告警文案（每线程一份，两个线程同时炸也不抢同一块缓冲） */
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
/* GC：对象 / 模块 / 堆闭包（静态 fob_* 不入表，由代码段长期持有）登记表 */
static Obj *g_rt_obj_head = NULL;
static long long g_rt_obj_n = 0;
static Mod *g_rt_mod_head = NULL;
static long long g_rt_mod_n = 0;
static Fn *g_rt_fn_head = NULL;
static long long g_rt_fn_n = 0;
/* GC 根表：由代码生成器在文件尾部按全局 static Val 变量发出（见 ctrans 全局变量段）。 */
static Val **g_rt_gc_roots;
static int g_rt_gc_roots_n;
static int g_rt_shutdown_ready = 0;
static void rt_shutdown(void);
static void rt_wait_all_threads(void);   /* v4.2：定义在本文件末尾的并发区 */
static void rt_note_alloc(long long bytes) {
    rt_lock_stat();
    g_rt_allocs++;
    g_rt_bytes += bytes;
    if (g_rt_bytes > g_rt_peak) g_rt_peak = g_rt_bytes;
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
    rt_unlock_mem();
}
static void rt_str_unreg(const char *s) {
    RtGcStr *n;
    if (!s) return;
    rt_lock_mem();
    for (n = g_rt_str_head; n; n = n->next) {
        if (n->s == s) {
            if (n->prev) n->prev->next = n->next;
            else if (g_rt_str_head == n) g_rt_str_head = n->next;
            if (n->next) n->next->prev = n->prev;
            if (g_rt_str_n > 0) g_rt_str_n--;
            free(n);
            break;
        }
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
/* v5.18 诊断行号：热路径专用。
   rt_tls() 在 Windows 上是一次 TlsGetValue 函数调用（实测约 19ns），
   语句级行号如果每次都走它，1e7 次循环会多出 0.4 秒（实测 610ms → 999ms）。
   所以生成器直接写这个普通全局（一条 mov），错误输出时优先读它；
   多线程程序里它是「最近一次执行的语句」，可能属于另一条线程，
   这种情形下退回 rt_set_line() 写过的线程局部值。 */
static int g_hot_pos = 0;   /* v5.19：三段打包进一个 int —— 文件id<<22 | 行<<11 | 列。
                               一条 mov 就够，热循环不再多写第二个全局。 */
/* v5.19：文件 id 表。0=用户脚本，1..15=库文件（std/xxx.impor）。
   由编译器生成的 mi_filetab_init() 在 main 开头填一次。 */
static const char *g_filetab[16] = {""};
static void rt_set_line(int n) { g_cur_line = n; g_hot_pos = n << 11; }
static int rt_fault_file_id(void) { return (g_hot_pos >> 22) & 15; }
static int rt_fault_line(void) {
    int n = (g_hot_pos >> 11) & 2047;
    if (n < 1) n = g_cur_line;
    return n;
}
static int rt_fault_col(void) { return g_hot_pos & 2047; }
/* 位置前缀：有列号打「第N行 列M」，没有就只打「第N行」，与解释器同一套措辞。
   库内错误多打一个文件名，避免把 std 库的行号算到用户脚本头上。 */
static void rt_print_pos(int ln, int col) {
    const char *f = g_filetab[rt_fault_file_id()];
    if (f && f[0]) {
        if (ln < 1) fprintf(stderr, "运行错误: %s: ", f);
        else if (col >= 1) fprintf(stderr, "运行错误: %s 第%d行 列%d: ", f, ln, col);
        else fprintf(stderr, "运行错误: %s 第%d行: ", f, ln);
        return;
    }
    if (ln < 1) fprintf(stderr, "运行错误: 第0行: ");
    else if (col >= 1) fprintf(stderr, "运行错误: 第%d行 列%d: ", ln, col);
    else fprintf(stderr, "运行错误: 第%d行: ", ln);
}
static void rt_print_snippet(void) {
    /* 库内错误：g_src_lines 是主脚本的行，拿库行号去取会指错行，宁可不打印 */
    if (g_filetab[rt_fault_file_id()][0]) return;
    int ln = g_cur_line;
    if (ln < 1 || ln > g_src_n) return;
    fprintf(stderr, "  %d │ %s\n", ln, g_src_lines[ln - 1]);
    fprintf(stderr, "    │ ^\n");
}

static const char *rt_diag_why(const char *t) {
    if (strcmp(t, "ZeroDivisionError") == 0) return "除数是 0，数学上没有定义，运行无法继续。";
    if (strcmp(t, "TypeError") == 0) return "操作数的类型不匹配；Impor 不做隐式类型转换。";
    if (strcmp(t, "IndexError") == 0) return "下标超出了容器的有效范围（Impor 下标从 0 开始，-1 表示最后一项）。";
    if (strcmp(t, "KeyError") == 0) return "字典里没有这个键；读取前应先确认键存在。";
    if (strcmp(t, "ValueError") == 0) return "传入的值不符合该函数或操作的要求。";
    if (strcmp(t, "AttributeError") == 0) return "这个对象 / 类 / 实例上没有该属性。";
    if (strcmp(t, "AssertionError") == 0) return "assert 后面的条件求值为 false，说明代码假设不成立。";
    if (strcmp(t, "NameError") == 0) return "Impor 不做隐式全局：名字必须先用 var / const / func / import 声明，之后才能使用。";
    if (strcmp(t, "ConstError") == 0) return "const 声明的名字是只读的，再次赋值会破坏它的不变式。";
    if (strcmp(t, "ImportError") == 0) return "导入的名字在模块搜索路径里找不到对应的文件或包。";
    if (strcmp(t, "RecursionError") == 0) return "递归层数超过了上限，继续下去会耗尽调用栈。";
    if (strcmp(t, "RecursionDeep") == 0) return "递归没有收敛：函数一直在调用自己或互相调用，嵌套层数超过了 --max-depth（解释器与产物同一个口径，默认 3200 层）。另有一条按字节的兜底：本线程栈剩下不到 192KB 也会中止（Windows 上量真实栈边界；老系统按 640KB 记账）。";
    if (strcmp(t, "OverflowError") == 0) return "交付层把整数固定为 int64（−9223372036854775808 ~ 9223372036854775807）。加减乘越界时报错中止，而不是像 C 那样静默回绕成一个错误的值。";
    if (strcmp(t, "MemoryError") == 0) return "内存分配失败，或一次申请的数量级算错了。分配失败不是「继续跑下去就会好」的情况，所以在这里中止，而不是返回空值让后面某一行莫名其妙地崩。";
    if (strcmp(t, "MemoryLimit") == 0) return "进程占用超过了内存上限（默认按机器总内存的 65% 算，下限 6144MB，上限 32768MB；可用 IMPOR_MAX_ALLOC_MB 覆盖）。这条守卫存在的意义：让「跑十几秒后进程直接消失 / 0xC0000005」变成运行几百毫秒就能看到的定位报错。";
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
    if (strcmp(t, "RecursionDeep") == 0) return "先确认递归一定能到终止条件；能写成循环就别用递归。确实需要更深的递归：把 IMPOR_MAX_DEPTH 调大（层数门限），同时用 -Wl,--stack 把产物栈开大；字节兜底在 Windows 上跟着真实栈边界走，不用再手调（老系统可设 IMPOR_MAX_STACK_KB）。";
    if (strcmp(t, "OverflowError") == 0) return "缩小数值范围，或把大数拆成多步并检查边界；确实需要任意精度时用 `impor run 脚本.impor --big`（C 产物按 int64 编译，不提供大整数）。";
    if (strcmp(t, "MemoryError") == 0) return "减少一次申请的元素数量，或改成分批处理；看到「数量级算错」时先回头核对乘法的倍数（少写一个 0 就是 10 倍，多写一个就是 10 倍）。";
    if (strcmp(t, "MemoryLimit") == 0) return "先把不再使用的大容器置空（set a = []），或分块处理；确认程序本来就该占这么多，再把 IMPOR_MAX_ALLOC_MB 调大（例：IMPOR_MAX_ALLOC_MB=8192 impor run 脚本.impor），设 0 表示不限。";
    if (strcmp(t, "FFIArchError") == 0) return "32 位产物请加载 32 位库，64 位产物请加载 64 位库；64 位库用 --c-source 以 cl / gcc -m64 编译。";
    if (strcmp(t, "FFIAccessError") == 0) return "在源码同目录或上层的 .impor/ffi_allow.json 的 allow 数组登记库文件名，然后重新 build（清单会烘焙进产物）。";
    if (strcmp(t, "FFIError") == 0) return "确认库文件存在、函数名拼写正确，并让 argtypes 与原生函数签名逐项一致；C 后端只支持字面量 argtypes。";
    return "检查该行的输入与状态；若怀疑是编译器内部问题，设 IMPOR_DEBUG=1 查看完整调试栈。";
}

static void rt_trace_push(const char *name, int line) {
    if (g_trace_n < 128) {
        g_trace[g_trace_n] = name ? name : "?";
        g_trace_line[g_trace_n] = line;
        g_trace_n++;
    }
}
static void rt_trace_pop(void) {
    if (g_trace_n > 0) g_trace_n--;
}
static void rt_trace_print(void) {
    int i;
    fprintf(stderr, "调用栈（自顶向下）:\n");
    if (g_trace_n == 0) { fprintf(stderr, "  <main>\n"); return; }
    /* v5.22：递归炸栈时同一条帧会重复几百次，逐条打印等于把终端灌满，
     * 真正有用的首尾几层反而被淹掉。相同（函数名, 行号）的连续帧折叠成
     * 「f（第5行） ×120 层」。 */
    for (i = g_trace_n - 1; i >= 0; i--) {
        int hi = i, run = 1;
        while (hi - 1 >= 0 && strcmp(g_trace[hi - 1], g_trace[i]) == 0 &&
               g_trace_line[hi - 1] == g_trace_line[i]) { hi--; run++; }
        if (g_trace_line[i] > 0)
            fprintf(stderr, "%s %s（第%d行）\n", i == g_trace_n - 1 ? " ->" : "   ",
                    g_trace[i], g_trace_line[i]);
        else
            fprintf(stderr, "%s %s\n", i == g_trace_n - 1 ? " ->" : "   ", g_trace[i]);
        if (run > 2) {
            fprintf(stderr, "    … 同一帧连续 %d 层（已折叠）…\n", run - 2);
            /* 保留最深的一层，作为「根部」，避免整段吞掉无法判断调用链 */
            if (g_trace_line[hi] > 0)
                fprintf(stderr, "    %s（第%d行）\n", g_trace[hi], g_trace_line[hi]);
            i = hi;
        }
    }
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
    /* v5.25：内存预算守卫。以前这类情况根本没有码（进程直接消失），现在给它 E1022。 */
    if (strcmp(t, "MemoryLimit") == 0) return "E1022";
    /* v5.20：RecursionDeep 以前落到兜底 E1099，解释器报 E1016、产物报 E1099，同一个错两个码。 */
    if (strcmp(t, "RecursionDeep") == 0) return "E1016";
    return "E1099";
}
static void rt_report_error(void) {
    const char *t = g_err_type[0] ? g_err_type : "Error";
    const char *c = rt_err_code(g_err_type);
    int fl = rt_fault_line();
    int fc = rt_fault_col();   /* 先取列号：下面重写 g_hot_pos 会把它清零 */
    if (fl < 1 && g_cur_line >= 1) fl = g_cur_line;
    if (fl < 1 && g_trace_n > 0) fl = g_trace_line[g_trace_n - 1];
    { int fid = rt_fault_file_id(); if (fl >= 1) g_hot_pos = (fid << 22) | (fl << 11); }
    rt_print_pos(fl, fc);
    fprintf(stderr, "%s: %s [%s]\n", t, g_err_msg, c);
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
    if (strstr(m, "无属性") || strstr(m, "无此方法") || strstr(m, "空对象"))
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
    int fl = rt_fault_line();
    int fc = rt_fault_col();   /* 先取列号：下面重写 g_hot_pos 会把它清零 */
    if (fl < 1 && g_cur_line >= 1) fl = g_cur_line;
    if (fl < 1 && g_trace_n > 0) fl = g_trace_line[g_trace_n - 1];
    { int fid = rt_fault_file_id(); if (fl >= 1) g_hot_pos = (fid << 22) | (fl << 11); }
    rt_print_pos(fl, fc);
    fprintf(stderr, "%s: %s [%s]\n", t, msg ? msg : "", c);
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

/* v5.25：不可捕获的致命错误。
   分配失败 / 超预算属于这一类 —— 参照 Rust：OOM 是 abort，不是 panic。
   如果让它走 rt_throw，程序会被用户的 try/catch 接住，然后带着「数组长到一半」
   的状态继续跑，几百毫秒后在完全无关的一行踩空指针（本次实测正是如此）；
   走这里则是：打完整四段式诊断（码 / 位置 / 为什么 / 修复）→ exit(1)。 */
static void rt_fatal(const char *t, const char *m) {
    int i = 0;
    const char *tt = t ? t : "Error";
    const char *mm = m ? m : "";
    while (tt[i] && i < 127) { g_err_type[i] = tt[i]; i++; }
    g_err_type[i] = '\0';
    i = 0;
    while (mm[i] && i < 511) { g_err_msg[i] = mm[i]; i++; }
    g_err_msg[i] = '\0';
    rt_report_error();
    fflush(stderr);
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
static void gc_mark_arr(Arr *a) {
    long long k;
    if (!a || a->mark) return;
    a->mark = 1;
    for (k = 0; k < a->n; k++) gc_mark_val(a->items[k]);
}
static void gc_mark_str(const char *s) {
    RtGcStr *n;
    if (!s) return;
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
    char b[360];
    snprintf(b, sizeof(b),
             "C 运行时内存: 分配 %lld 次 / 累计 %lld 字节 / 峰值 %lld 字节 / 存活数组 %lld 个 / 存活字符串 %lld 条 / 对象 %lld 个 / 闭包 %lld 个 / 模块 %lld 个 / 驻留常量 %lld 条",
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
static Val rt_gc(void) {
    Arr *a; RtGcStr *n; Obj *o; Mod *m; Fn *f;
    long long freed_arr = 0, freed_str = 0, freed_obj = 0, freed_fn = 0, freed_mod = 0;
    int i;
    rt_lock_mem();
    for (a = g_rt_arr_head; a; a = a->rp_next) a->mark = 0;
    for (n = g_rt_str_head; n; n = n->next) n->mark = 0;
    for (o = g_rt_obj_head; o; o = o->gc_next) o->gc_mark = 0;
    for (m = g_rt_mod_head; m; m = m->gc_next) m->gc_mark = 0;
    for (f = g_rt_fn_head; f; f = f->gc_next) f->gc_mark = 0;
    if (g_rt_gc_roots) {
        for (i = 0; i < g_rt_gc_roots_n; i++)
            if (g_rt_gc_roots[i]) gc_mark_val(*g_rt_gc_roots[i]);
    }
    gc_mark_thread_roots();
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
    printf("gc(): 回收数组 %lld / 字符串 %lld / 对象 %lld / 闭包 %lld / 模块 %lld，存活数组 %lld / 字符串 %lld / 对象 %lld / 闭包 %lld / 模块 %lld\n",
           freed_arr, freed_str, freed_obj, freed_fn, freed_mod,
           g_rt_arr_n, g_rt_str_n, g_rt_obj_n, g_rt_fn_n, g_rt_mod_n);
    return v_int(freed_arr + freed_str + freed_obj + freed_fn + freed_mod);
}
static Val v_arr(void) { Val v; v.t = V_ARR; v.a = NULL; return v; }
static Val v_obj(Obj *o) { Val v; v.t = V_OBJ; v.o = o; return v; }
/* v4.2：字典复用 Arr 存储，items 按 [key0, val0, key1, val1, ...] 成对排列 */
static Val v_dict(void) { Val v; v.t = V_DICT; v.a = NULL; return v; }
/* v4.2：一等函数值（闭包） */
static Val v_fn(Fn *f) { Val v; v.t = V_FUNC; v.fn = f; return v; }
static Val *rt_box_new(Val v) {
    Val *b = (Val *)malloc(sizeof(Val));
    if (!b) rt_abort("内存不足");
    *b = v;
    return b;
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
static Val rt_call(Val fv, Val *args, int n) {
    if (fv.t != V_FUNC || !fv.fn)
        rt_throw("TypeError", "这个值不是函数，不能调用（名字可能未定义，或该内建在原生后端尚未实现）");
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
   这里缓存“同一字符串上一次的字符下标 → 字节偏移”，顺序访问退化为 O(1)。 */
static const char *rt_u8c_s = NULL;
static size_t rt_u8c_blen = 0;
static long long rt_u8c_n = 0;
static long long rt_u8c_idx = 0;
static size_t rt_u8c_off = 0;
static unsigned char rt_u8c_first = 0, rt_u8c_last = 0;

static void rt_u8c_reset(const char *s) {
    rt_u8c_s = s;
    rt_u8c_blen = s ? strlen(s) : 0;
    rt_u8c_n = s ? rt_u8len(s) : 0;
    rt_u8c_idx = 0;
    rt_u8c_off = 0;
    rt_u8c_first = (s && rt_u8c_blen) ? (unsigned char)s[0] : 0;
    rt_u8c_last = (s && rt_u8c_blen) ? (unsigned char)s[rt_u8c_blen - 1] : 0;
}

static size_t rt_u8c_at(const char *s, long long idx) {
    if (!s) return 0;
    if (s != rt_u8c_s ||
        (rt_u8c_blen && ((unsigned char)s[0] != rt_u8c_first ||
                         (unsigned char)s[rt_u8c_blen - 1] != rt_u8c_last)))
        rt_u8c_reset(s);
    if (idx <= 0) return 0;
    if (idx > rt_u8c_n) idx = rt_u8c_n;
    if (idx < rt_u8c_idx) {
        rt_u8c_idx = 0;
        rt_u8c_off = 0;
    }
    while (rt_u8c_idx < idx && rt_u8c_off < rt_u8c_blen) {
        unsigned char c = (unsigned char)s[rt_u8c_off];
        size_t w = 1;
        if (c >= 0xF0) w = 4; else if (c >= 0xE0) w = 3; else if (c >= 0xC0) w = 2;
        rt_u8c_off += w;
        rt_u8c_idx++;
    }
    if (rt_u8c_off > rt_u8c_blen) rt_u8c_off = rt_u8c_blen;
    return rt_u8c_off;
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

/* ================= 纯整数子集直算（v5.20 / P1b） =================
 * imporc 在确认「整个程序只有 int」之后，把 v_int(N) / rt_add / rt_cmp / rt_print_val
 * 换成下面这一组：变量是 long long，算术直接落到寄存器，不经过 16 字节 Val 结构体。
 *
 * 语义必须与装箱路径逐位一致，所以这里不自己发明规则：
 *   - 加减乘一律复用 rt_ck_*（同样的溢出检测、同样的报错文案与位置）；
 *   - 取模沿用 rt_mod 的 Python 取正模语义；
 *   - 打印走 %lld，与 rt_tostr 对 int 的输出一致。
 * 只要有一处不一致，纯整数模式的输出就会和装箱模式对不上，自举链会立刻露馅。
 */
static long long rt_iadd(long long a, long long b) { return rt_ck_add(a, b); }
static long long rt_isub(long long a, long long b) { return rt_ck_sub(a, b); }
static long long rt_imul(long long a, long long b) { return rt_ck_mul(a, b); }
static long long rt_ineg(long long a) {
    if (a == LLONG_MIN) rt_abort("整数溢出：超出 64 位有符号整数范围（取负）");
    return -a;
}
static long long rt_imod(long long a, long long b) {
    long long r;
    if (b == 0) rt_throw("ZeroDivisionError", "integer modulo by zero");
    r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) r += b;   /* Python 取正模语义，与 rt_mod 一致 */
    return r;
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

static Val rt_add(Val a, Val b) {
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
/* v5.25：`for x in range(n)` 只要个数，不需要真的把 0..n-1 物化成数组。
   v5.19 的 imporc 生成的是 `Val _t_n = rt_range(v_int(5)); ... _t_n.i` ——
   rt_range 返回的是 V_ARR，`.i` 读到的是 a 指针（一个 2 万亿量级的垃圾数），
   于是循环上界成了指针值：多跑两千万次、把内存吃到 10GB、再以 E1012/E1003 崩掉。
   conformance 里 25 个 DIFF 全是这一个根因的下游症状。
   现在生成 `long long _t_n = rt_range_count(v_int(5));`：不分配、上界精确。 */
static long long rt_range_count(Val n) {
    long long c = rt_int(n);
    return c > 0 ? c : 0;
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
    if (rt_isnum(a) && rt_isnum(b)) return rt_num(a) == rt_num(b);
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
    if (a.t != V_ARR || !a.a || a.a->n == 0) rt_throw("ValueError", "max_arr 需要非空数组");
    Val m = a.a->items[0];
    for (long long k = 1; k < a.a->n; k++)
        if (rt_num(a.a->items[k]) > rt_num(m)) m = a.a->items[k];
    return m;
}
static Val rt_minarr(Val a) {
    if (a.t != V_ARR || !a.a || a.a->n == 0) rt_throw("ValueError", "min_arr 需要非空数组");
    Val m = a.a->items[0];
    for (long long k = 1; k < a.a->n; k++)
        if (rt_num(a.a->items[k]) < rt_num(m)) m = a.a->items[k];
    return m;
}
static Val rt_sumarr(Val a) {
    if (a.t != V_ARR || !a.a) rt_throw("TypeError", "sum_arr 需要数组");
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
        rt_throw("AttributeError", buf);
        return v_null();
    }
    char buf[256];
    Val _tv = rt_type(self);
    snprintf(buf, sizeof(buf),
             "%s 这个值没有属性 %s（属性名区分大小写；字典取键用 [\"%s\"]，不是 .%s）",
             (_tv.t == V_STR && _tv.s) ? _tv.s : "值",
             name ? name : "", name ? name : "", name ? name : "");
    /* v5.20：这里以前是 rt_abort（分类成 RuntimeError[E1099]），于是「读不存在的属性」
       在产物里报 E1099，在解释器里报 E1006，同一个错两个码。现在统一走 AttributeError。 */
    rt_throw("AttributeError", buf);
    return v_null();
}
static const Method *cls_methods(int cls_id) {
    if (cls_id >= 0 && cls_id < g_cls_n && g_cls_tab[cls_id])
        return g_cls_tab[cls_id]->methods;
    return NULL;
}
/* 构造当前捕获的异常对象（含 name / msg 字段，供 catch 变量使用） */
static Val rt_err_obj(void) {
    Obj *o = obj_new(0);
    rt_objset(o, "name", v_str(g_err_type));
    rt_objset(o, "msg", v_str(g_err_msg));
    rt_objset(o, "line", v_int(g_cur_line));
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

/* ================= v5.23：方法层的公共工具 =================
   这一段的规矩只有一条：解释器能跑的方法，原生也必须能跑。
   解释器借的是 Python 的字符串/列表方法，原生一条都没有，`"，".join(x)`
   于是变成「解释器正常、编成 exe 就 E1006」。补齐时按 Python 语义写，
   UTF-8 一律按「字符」计数，不按字节。 */

/* 一个 UTF-8 字符占几个字节；非法首字节按 1 处理，宁可少吞也不越界。 */
static int rt_u8_char_len(unsigned char c) {
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}
static int rt_is_space_byte(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}
/* 字符是否在 chars 集合里（Python 的 strip(chars) 把 chars 当「字符集合」，不是前缀） */
static int rt_set_has_char(const char *set, const char *p, int clen) {
    const char *q = set;
    while (*q) {
        int ql = rt_u8_char_len((unsigned char)*q);
        if (ql == clen && memcmp(q, p, (size_t)clen) == 0) return 1;
        q += ql;
    }
    return 0;
}
/* 按空白切分并丢弃空段：split() 与 rsplit() 不带参数时共用这一份实现，
   避免两条路径各写一遍、日后走样。 */
static Val rt_split_ws(const char *s) {
    Val r = v_arr();
    const char *p = s;
    r.a = arr_new(4);
    while (*p) {
        const char *q;
        while (rt_is_space_byte((unsigned char)*p)) p++;
        if (!*p) break;
        q = p;
        while (*q && !rt_is_space_byte((unsigned char)*q)) q++;
        arr_push(r.a, rt_vstr_range(p, (size_t)(q - p)));
        p = q;
    }
    return r;
}
/* 按「字符宽度」填充。mode：0 左对齐（右侧补）、1 右对齐、2 居中。 */
static Val rt_pad_str(const char *s, long long width, const char *fill, int mode) {
    long long cur, fl, marg, left, right, cap, used = 0, i;
    size_t sl = strlen(s);
    char *b;
    if (!fill || !*fill) fill = " ";
    cur = rt_u8len(s);
    if (width <= cur) return v_str(s);
    fl = (long long)strlen(fill);
    marg = width - cur;
    left = (mode == 0) ? 0 : (mode == 1 ? marg : marg / 2);
    right = marg - left;
    cap = (long long)sl + (left + right) * fl + 1;
    b = (char *)malloc((size_t)cap);
    if (!b) rt_abort("内存不足");
    for (i = 0; i < left * fl; i++) b[used++] = fill[i % fl];
    memcpy(b + used, s, sl);
    used += (long long)sl;
    for (i = 0; i < right * fl; i++) b[used++] = fill[i % fl];
    b[used] = '\0';
    return rt_str_own(b);
}

/* 数组 sort 的比较器：排序前先判型，数字与字符串各排各的，混排直接报错。
   用全局变量传模式是 qsort 没有上下文的折中；本运行时是单线程入口，
   排序期间不会有人重入。 */
static int g_rt_sort_mode = 0;   /* 0 = 数字，1 = 字符串 */
static int rt_sort_cmp(const void *pa, const void *pb) {
    Val a = *(const Val *)pa, b = *(const Val *)pb;
    if (g_rt_sort_mode == 0) {
        double x = rt_num(a), y = rt_num(b);
        return (x < y) ? -1 : (x > y ? 1 : 0);
    }
    {
        const char *x = a.s ? a.s : "", *y = b.s ? b.s : "";
        int c = strcmp(x, y);
        return (c < 0) ? -1 : (c > 0 ? 1 : 0);
    }
}

/* ---- 报错口吻：说清「哪个类型、哪个方法、有哪些可用、是不是拼错」 ---- */
static int rt_edit_distance(const char *a, const char *b) {
    int la = (int)strlen(a), lb = (int)strlen(b), i, j;
    int prev[64], cur[64];
    if (la >= 63 || lb >= 63) return 99;
    for (j = 0; j <= lb; j++) prev[j] = j;
    for (i = 1; i <= la; i++) {
        cur[0] = i;
        for (j = 1; j <= lb; j++) {
            int cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            int del = prev[j] + 1, ins = cur[j - 1] + 1, sub = prev[j - 1] + cost;
            int best = del < ins ? del : ins;
            cur[j] = best < sub ? best : sub;
        }
        for (j = 0; j <= lb; j++) prev[j] = cur[j];
    }
    return prev[lb];
}
static const char *rt_best_method(const char *m, const char *const *tbl) {
    const char *best = NULL;
    int bestd = 3;   /* 只接受 1~2 次编辑，远一点的宁可不猜 */
    int i;
    for (i = 0; tbl[i]; i++) {
        int d = rt_edit_distance(m, tbl[i]);
        if (d < bestd) { bestd = d; best = tbl[i]; }
    }
    return best;
}
static void rt_throw_unknown_method(const char *self_type, const char *m,
                                    const char *const *tbl, const char *catalog) {
    char buf[480];
    /* 变量名不能叫 near：老 MinGW 的 windef.h 里 near/far 是空宏，
       写 `const char *near = ...` 会被展开成 `const char * = ...`。 */
    const char *guess = rt_best_method(m, tbl);
    if (guess)
        snprintf(buf, sizeof(buf), "%s没有方法 %s，是不是想写 .%s？可用方法：%s",
                 self_type, m, guess, catalog);
    else
        snprintf(buf, sizeof(buf), "%s没有方法 %s。可用方法：%s", self_type, m, catalog);
    rt_throw("AttributeError", buf);
}

static Val rt_method(Val self, const char *name, Val *args, int n) {
    const char *m = name ? name : "";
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
            if (n < 1) return rt_split_ws(s);
            {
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
        /* ---- v5.23 补齐：以下 13 个方法此前只有解释器（借 Python）有 ---- */
        if (strcmp(m, "rsplit") == 0) {
            /* 从右往左切，最多切 maxsplit 次；不带分隔符时按空白切（与 Python 同义）。 */
            const char *sep;
            const char *p;
            size_t sl;
            long long maxs, caph = 8, nh = 0, k, first;
            const char **hits;
            Val r;
            if (n < 1) {
                Val ws = rt_split_ws(s);
                long long i2;
                for (i2 = 0; ws.a && i2 < ws.a->n / 2; i2++) {
                    Val t2 = ws.a->items[i2];
                    ws.a->items[i2] = ws.a->items[ws.a->n - 1 - i2];
                    ws.a->items[ws.a->n - 1 - i2] = t2;
                }
                return ws;
            }
            sep = rt_str_of(args[0]);
            sl = strlen(sep);
            if (sl == 0) { rt_throw("ValueError", "rsplit 的分隔符不能为空"); return v_null(); }
            maxs = (n >= 2) ? rt_int(args[1]) : -1;
            hits = (const char **)malloc(sizeof(const char *) * (size_t)caph);
            if (!hits) rt_abort("内存不足");
            p = s;
            while ((p = strstr(p, sep)) != NULL) {
                if (nh >= caph) {
                    caph *= 2;
                    hits = (const char **)realloc((void *)hits, sizeof(const char *) * (size_t)caph);
                    if (!hits) rt_abort("内存不足");
                }
                hits[nh++] = p;
                p += sl;
            }
            r = v_arr();
            r.a = arr_new(nh + 1);
            first = (maxs < 0 || nh <= maxs) ? 0 : (nh - maxs);
            if (first > 0) {
                const char *st = hits[first] + sl;
                arr_push(r.a, rt_vstr_range(s, (size_t)(hits[first] - s)));
                for (k = first; k < nh; k++) {
                    const char *en = (k + 1 < nh) ? hits[k + 1] : s + strlen(s);
                    arr_push(r.a, rt_vstr_range(st, (size_t)(en - st)));
                    st = en + sl;
                }
            } else {
                const char *st = s;
                for (k = 0; k < nh; k++) {
                    arr_push(r.a, rt_vstr_range(st, (size_t)(hits[k] - st)));
                    st = hits[k] + sl;
                }
                arr_push(r.a, rt_vstr_range(st, strlen(st)));
            }
            free((void *)hits);
            return r;
        }
        if (strcmp(m, "join") == 0) {
            /* 只接受字符串数组：元素不是字符串就明确报错，不把数字悄悄转文本。
               静默转换会让 "1"+"2" 和 1+2 的结果长得一样，读代码的人分不清。 */
            size_t sl = strlen(s), cap, used = 0, el;
            char *b;
            long long i2, cnt;
            if (n < 1) { rt_throw("TypeError", "join 需要 1 个参数：要拼接的数组"); return v_null(); }
            if (args[0].t != V_ARR || !args[0].a) {
                rt_throw("TypeError", "join 的参数必须是数组，例如 \",\".join([\"a\", \"b\"])");
                return v_null();
            }
            cnt = args[0].a->n;
            cap = sl * (size_t)(cnt > 0 ? cnt : 1) + 16;
            for (i2 = 0; i2 < cnt; i2++) {
                if (args[0].a->items[i2].t != V_STR) {
                    rt_throw("TypeError", "join 的数组元素必须是字符串；数字先用 str(n) 转一下");
                    return v_null();
                }
                cap += strlen(args[0].a->items[i2].s ? args[0].a->items[i2].s : "") * 2;
            }
            b = (char *)malloc(cap);
            if (!b) rt_abort("内存不足");
            b[0] = '\0';
            for (i2 = 0; i2 < cnt; i2++) {
                const char *e = args[0].a->items[i2].s ? args[0].a->items[i2].s : "";
                el = strlen(e);
                if (used + el + sl + 1 > cap) {
                    cap = (used + el + sl + 16) * 2;
                    b = (char *)realloc(b, cap);
                    if (!b) rt_abort("内存不足");
                }
                if (i2 > 0 && sl) { memcpy(b + used, s, sl); used += sl; }
                memcpy(b + used, e, el);
                used += el;
                b[used] = '\0';
            }
            return rt_str_own(b);
        }
        if (strcmp(m, "count") == 0) {
            /* 不重叠计数：与 Python 一致，"aaa".count("aa") == 1 */
            const char *sub, *p = s;
            size_t bl;
            long long cnt = 0;
            if (n < 1) { rt_throw("TypeError", "count 需要 1 个参数：要数的子串"); return v_null(); }
            sub = rt_str_of(args[0]);
            bl = strlen(sub);
            if (bl == 0) return v_int(rt_u8len(s) + 1);
            while ((p = strstr(p, sub)) != NULL) { cnt++; p += bl; }
            return v_int(cnt);
        }
        if (strcmp(m, "index") == 0) {
            const char *hit;
            if (n < 1) { rt_throw("TypeError", "index 需要 1 个参数：要找的子串"); return v_null(); }
            hit = strstr(s, rt_str_of(args[0]));
            if (!hit) {
                char buf[256];
                snprintf(buf, sizeof(buf), "字符串里没有 \"%s\"（要拿到 -1 而不是报错，请用 find）",
                         rt_str_of(args[0]));
                rt_throw("ValueError", buf);
                return v_int(-1);
            }
            return v_int(rt_u8len_prefix(s, hit));
        }
        if (strcmp(m, "rfind") == 0) {
            const char *sub, *p = s, *last = NULL, *h;
            if (n < 1) { rt_throw("TypeError", "rfind 需要 1 个参数：要找的子串"); return v_null(); }
            sub = rt_str_of(args[0]);
            if (!*sub) return v_int(rt_u8len(s));
            while ((h = strstr(p, sub)) != NULL) { last = h; p = h + 1; }
            return v_int(last ? rt_u8len_prefix(s, last) : -1);
        }
        if (strcmp(m, "lstrip") == 0 || strcmp(m, "rstrip") == 0) {
            const char *set = (n >= 1) ? rt_str_of(args[0]) : NULL;
            const char *p = s;
            if (m[0] == 'l') {
                while (*p) {
                    int cl = rt_u8_char_len((unsigned char)*p);
                    int drop = set ? rt_set_has_char(set, p, cl)
                                   : rt_is_space_byte((unsigned char)*p);
                    if (!drop) break;
                    p += cl;
                }
                return rt_vstr_range(p, strlen(p));
            } else {
                const char *cut = s;
                while (*p) {
                    int cl = rt_u8_char_len((unsigned char)*p);
                    int drop = set ? rt_set_has_char(set, p, cl)
                                   : rt_is_space_byte((unsigned char)*p);
                    p += cl;
                    if (!drop) cut = p;   /* 记住最后一个「不该剥」的字符之后 */
                }
                return rt_vstr_range(s, (size_t)(cut - s));
            }
        }
        if (strcmp(m, "isdigit") == 0 || strcmp(m, "isalpha") == 0
            || strcmp(m, "isspace") == 0) {
            /* ASCII 严格判定；非 ASCII 字节按「字母」对待（汉字不该被 isalpha 判假），
               isdigit 遇到非 ASCII 直接判假。这条口径写进 docs/errors.md 的说明里。 */
            const char *p = s;
            int want_digit = (m[2] == 'd');
            int want_space = (m[2] == 's');
            if (!*p) return v_bool(0);
            while (*p) {
                unsigned char c = (unsigned char)*p;
                if (c >= 0x80) {
                    if (want_digit || want_space) return v_bool(0);
                    p += rt_u8_char_len(c);
                    continue;
                }
                if (want_digit) {
                    if (!(c >= '0' && c <= '9')) return v_bool(0);
                } else if (want_space) {
                    if (!rt_is_space_byte(c)) return v_bool(0);
                } else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) {
                    return v_bool(0);
                }
                p++;
            }
            return v_bool(1);
        }
        if (strcmp(m, "title") == 0) {
            size_t len = strlen(s), i2 = 0;
            char *b = (char *)malloc(len + 1);
            int prev_alpha = 0;
            if (!b) rt_abort("内存不足");
            while (i2 < len) {
                unsigned char c = (unsigned char)s[i2];
                if (c >= 0x80) {
                    int cl = rt_u8_char_len(c);
                    memcpy(b + i2, s + i2, (size_t)cl);
                    i2 += (size_t)cl;
                    prev_alpha = 1;            /* 汉字算「词内」，后面继续小写 */
                    continue;
                }
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
                    b[i2] = (char)(prev_alpha ? tolower(c) : toupper(c));
                    prev_alpha = 1;
                } else {
                    b[i2] = (char)c;
                    prev_alpha = 0;
                }
                i2++;
            }
            b[len] = '\0';
            return rt_str_own(b);
        }
        if (strcmp(m, "zfill") == 0) {
            long long w = (n >= 1) ? rt_int(args[0]) : 0;
            long long cur = rt_u8len(s), pad, used = 0, skip = 0;
            size_t len = strlen(s);
            char *b;
            if (w <= cur) return v_str(s);
            pad = w - cur;
            b = (char *)malloc(len + (size_t)pad + 1);
            if (!b) rt_abort("内存不足");
            if (len > 0 && (s[0] == '-' || s[0] == '+')) { b[used++] = s[0]; skip = 1; }
            while (pad-- > 0) b[used++] = '0';
            memcpy(b + used, s + skip, len - (size_t)skip);
            used += (long long)(len - (size_t)skip);
            b[used] = '\0';
            return rt_str_own(b);
        }
        if (strcmp(m, "ljust") == 0 || strcmp(m, "rjust") == 0
            || strcmp(m, "center") == 0) {
            long long w = (n >= 1) ? rt_int(args[0]) : 0;
            const char *fill = (n >= 2) ? rt_str_of(args[1]) : " ";
            int mode = (m[0] == 'l') ? 0 : (m[0] == 'r' ? 1 : 2);
            if (!fill || !*fill) { rt_throw("ValueError", "填充字符不能为空"); return v_null(); }
            if (rt_u8len(fill) != 1) {
                rt_throw("ValueError", "填充只能是单个字符，例如 ljust(8, \".\")");
                return v_null();
            }
            return rt_pad_str(s, w, fill, mode);
        }
        if (strcmp(m, "format") == 0) {
            /* 支持 {} / {0} 与 {{ }} 转义。格式说明（{:.2f}）不做——
               看不懂的写法宁可报清楚，也不要偷偷输出一个错的数字。 */
            size_t len = strlen(s), cap = len + 64, used = 0, i2 = 0;
            long long auto_idx = 0;
            char *b = (char *)malloc(cap);
            if (!b) rt_abort("内存不足");
            while (i2 < len) {
                if (s[i2] == '{') {
                    size_t j, slen, k2;
                    char spec[24];
                    long long idx;
                    if (i2 + 1 < len && s[i2 + 1] == '{') { b[used++] = '{'; i2 += 2; continue; }
                    j = i2 + 1;
                    while (j < len && s[j] != '}') j++;
                    if (j >= len) {
                        free(b);
                        rt_throw("ValueError", "format 的占位符缺了右花括号 }");
                        return v_null();
                    }
                    slen = j - i2 - 1;
                    if (slen >= sizeof(spec) || slen > 0) {
                        if (slen >= sizeof(spec)) {
                            free(b);
                            rt_throw("ValueError", "format 的占位名太长");
                            return v_null();
                        }
                        memcpy(spec, s + i2 + 1, slen);
                        spec[slen] = '\0';
                        if (strchr(spec, ':')) {
                            free(b);
                            rt_throw("ValueError",
                                     "format 暂不支持格式说明（如 {:.2f}）：先 round() 再用 str() 拼");
                            return v_null();
                        }
                    } else {
                        spec[0] = '\0';
                    }
                    if (slen == 0) {
                        idx = auto_idx++;
                    } else {
                        const char *q = spec;
                        idx = 0;
                        while (*q >= '0' && *q <= '9') { idx = idx * 10 + (*q - '0'); q++; }
                        if (*q) {
                            free(b);
                            rt_throw("ValueError",
                                     "format 只认 {} 和 {0} 这种位置占位；命名占位请用字符串拼接");
                            return v_null();
                        }
                        if (idx + 1 > auto_idx) auto_idx = idx + 1;
                    }
                    if (idx < 0 || idx >= n) {
                        free(b);
                        rt_throw("IndexError", "format 里要的参数个数比传进来的多");
                        return v_null();
                    }
                    {
                        Val tv = rt_tostr(args[idx]);
                        const char *ts = tv.s ? tv.s : "";
                        size_t tl = strlen(ts);
                        if (used + tl + 1 > cap) {
                            cap = (used + tl + 32) * 2;
                            b = (char *)realloc(b, cap);
                            if (!b) rt_abort("内存不足");
                        }
                        memcpy(b + used, ts, tl);
                        used += tl;
                    }
                    i2 = j + 1;
                    continue;
                }
                if (s[i2] == '}') {
                    if (i2 + 1 < len && s[i2 + 1] == '}') { b[used++] = '}'; i2 += 2; continue; }
                    free(b);
                    rt_throw("ValueError", "format 里出现了落单的 }；要输出 } 请写 }}");
                    return v_null();
                }
                if (used + 2 > cap) {
                    cap = cap * 2 + 16;
                    b = (char *)realloc(b, cap);
                    if (!b) rt_abort("内存不足");
                }
                b[used++] = s[i2++];
            }
            b[used] = '\0';
            return rt_str_own(b);
        }
        {
            static const char *const str_methods[] = {
                "upper", "lower", "trim", "strip", "replace", "split", "rsplit", "join",
                "find", "rfind", "index", "count", "starts_with", "ends_with",
                "lstrip", "rstrip", "isdigit", "isalpha", "isspace",
                "title", "zfill", "ljust", "rjust", "center", "format", NULL
            };
            rt_throw_unknown_method(
                "字符串", m, str_methods,
                "upper lower trim/strip replace split rsplit join find rfind index count "
                "starts_with ends_with lstrip rstrip isdigit isalpha isspace title zfill "
                "ljust rjust center format");
        }
        return v_null();
    }
    if (self.t == V_ARR) {
        if (strcmp(m, "append") == 0 || strcmp(m, "push") == 0) {
            if (n < 1) rt_throw("TypeError", "append 需要 1 个参数");
            return rt_arrappend(self, args[0]);
        }
        if (strcmp(m, "pop") == 0) return rt_arrpop(self);
        if (strcmp(m, "len") == 0 || strcmp(m, "size") == 0) return rt_len(self);
        /* ---- v5.23 补齐：以下 7 个方法此前只有解释器（借 Python）有 ---- */
        if (strcmp(m, "count") == 0) {
            long long k, cnt = 0;
            if (n < 1) { rt_throw("TypeError", "count 需要 1 个参数：要数的值"); return v_null(); }
            for (k = 0; k < self.a->n; k++)
                if (rt_key_eq(self.a->items[k], args[0])) cnt++;
            return v_int(cnt);
        }
        if (strcmp(m, "index") == 0) {
            long long k;
            if (n < 1) { rt_throw("TypeError", "index 需要 1 个参数：要找的值"); return v_null(); }
            for (k = 0; k < self.a->n; k++)
                if (rt_key_eq(self.a->items[k], args[0])) return v_int(k);
            rt_throw("ValueError", "数组里没有这个值（要 -1 而不是报错，请用 arrfind）");
            return v_int(-1);
        }
        if (strcmp(m, "insert") == 0) {
            long long at, k;
            if (n < 2) { rt_throw("TypeError", "insert 需要 2 个参数：下标和值"); return v_null(); }
            at = rt_int(args[0]);
            if (at < 0) at = 0;                      /* 与 Python 一致：超界夹到两端 */
            if (at > self.a->n) at = self.a->n;
            arr_push(self.a, v_null());              /* 先占一格，再整体右移 */
            for (k = self.a->n - 1; k > at; k--) self.a->items[k] = self.a->items[k - 1];
            self.a->items[at] = rt_val_dup(args[1]);
            return v_null();          /* 与 Python 一致：insert 没有返回值 */
        }
        if (strcmp(m, "remove") == 0) {
            long long k, hit = -1;
            if (n < 1) { rt_throw("TypeError", "remove 需要 1 个参数：要删的值"); return v_null(); }
            for (k = 0; k < self.a->n; k++)
                if (rt_key_eq(self.a->items[k], args[0])) { hit = k; break; }
            if (hit < 0) { rt_throw("ValueError", "remove 要删的值不在数组里"); return v_null(); }
            for (k = hit; k + 1 < self.a->n; k++) self.a->items[k] = self.a->items[k + 1];
            self.a->n--;
            return v_null();
        }
        if (strcmp(m, "extend") == 0) {
            long long k, cnt;
            if (n < 1 || args[0].t != V_ARR || !args[0].a) {
                rt_throw("TypeError", "extend 需要 1 个数组参数");
                return v_null();
            }
            cnt = args[0].a->n;      /* 先记下来：a.extend(a) 时长度会边加边变 */
            for (k = 0; k < cnt; k++) arr_push(self.a, rt_val_dup(args[0].a->items[k]));
            return v_null();          /* 与 Python 一致：extend 没有返回值 */
        }
        if (strcmp(m, "clear") == 0) {
            self.a->n = 0;
            return v_null();
        }
        if (strcmp(m, "reverse") == 0) {
            long long k;
            for (k = 0; k < self.a->n / 2; k++) {
                Val t = self.a->items[k];
                self.a->items[k] = self.a->items[self.a->n - 1 - k];
                self.a->items[self.a->n - 1 - k] = t;
            }
            return v_null();          /* 与 Python 一致：reverse 就地改，不返回 */
        }
        if (strcmp(m, "sort") == 0) {
            long long k, nn = self.a->n;
            int all_num = 1, all_str = 1, rev = 0;
            if (n >= 1) rev = rt_truth(args[0]) ? 1 : 0;
            for (k = 0; k < nn; k++) {
                Val x = self.a->items[k];
                if (!rt_isnum(x)) all_num = 0;
                if (x.t != V_STR) all_str = 0;
            }
            if (nn > 1 && !all_num && !all_str) {
                rt_throw("TypeError", "sort 只能排纯数字数组或纯字符串数组；混排请自己给比较规则");
                return v_null();
            }
            if (nn > 1) {
                g_rt_sort_mode = all_str ? 1 : 0;
                qsort(self.a->items, (size_t)nn, sizeof(Val), rt_sort_cmp);
                if (rev) {
                    for (k = 0; k < nn / 2; k++) {
                        Val t = self.a->items[k];
                        self.a->items[k] = self.a->items[nn - 1 - k];
                        self.a->items[nn - 1 - k] = t;
                    }
                }
            }
            return v_null();          /* 与 Python 一致：sort 就地改，不返回 */
        }
        {
            static const char *const arr_methods[] = {
                "append", "push", "pop", "len", "size", "count", "index",
                "insert", "remove", "extend", "clear", "reverse", "sort", NULL
            };
            rt_throw_unknown_method(
                "数组", m, arr_methods,
                "append/push pop len/size count index insert remove extend clear reverse sort");
        }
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
    if (g_cls_tab[cid]->init_fields) g_cls_tab[cid]->init_fields(o);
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
    if (v.t == V_STR) return v_int(rt_u8len(v.s));   /* v3.3：按字符计数 */
    if (v.t == V_ARR) return v_int(v.a ? v.a->n : 0);
    if (v.t == V_DICT) return v_int(v.a ? v.a->n / 2 : 0);
    rt_abort("len 需要字符串、数组或字典");
    return v_int(0);
}

/* v3.3：统一下标访问——字符串取字符（UTF-8），数组取元素 */
static Val rt_index(Val c, Val i) {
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
    if (a.t == V_FLOAT || b.t == V_FLOAT) return v_float(rt_num(a) - rt_num(b));
    return v_int(rt_ck_sub(rt_int(a), rt_int(b)));
}
static Val rt_mul(Val a, Val b) {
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

static int rt_cmp_i(Val a, Val b) {
    /* -2 表示不可比较；-1/0/1 为比较结果 */
    if (a.t == V_STR && b.t == V_STR) {
        int c = strcmp(a.s ? a.s : "", b.s ? b.s : "");
        return c < 0 ? -1 : (c > 0 ? 1 : 0);
    }
    if (rt_isnum(a) && rt_isnum(b)) {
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
    if (rt_isnum(a) && rt_isnum(b)) return rt_num(a) == rt_num(b);
    if (a.t != b.t) return 0;
    if (a.t == V_NULL) return 1;
    if (a.t == V_STR) return strcmp(a.s ? a.s : "", b.s ? b.s : "") == 0;
    if (a.t == V_BOOL) return a.i == b.i;
    if (a.t == V_OBJ) return a.o == b.o;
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
    if (strcmp(op, "==") == 0) {
        if (a.t == V_NULL && b.t == V_NULL) return v_bool(1);
        if (a.t == V_STR && b.t == V_STR) return v_bool(strcmp(a.s, b.s) == 0);
        if (a.t == V_BOOL && b.t == V_BOOL) return v_bool(a.i == b.i);
        if (rt_isnum(a) && rt_isnum(b)) return v_bool(rt_num(a) == rt_num(b));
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

/* ---------- 打印 ---------- */
static void rt_pstr(const char *s) { printf("%s", s ? s : ""); fflush(stdout); }
static void rt_print_val(Val v) { Val s = rt_tostr(v); printf("%s", s.s); fflush(stdout); }
/* v5.20：纯整数模式下的打印。输出必须与 rt_print_val(v_int(x)) 逐字一致（十进制、无小数位、
 * 无千分位、负数带前导减号），否则同一份脚本在两种模式下 stdout 不同。 */
static void rt_print_i64(long long v) { printf("%lld", v); fflush(stdout); }

/* ============ v5.20：递归深度闸门（原生后端） ============
 * 以前无限递归在产物里会一路撞穿 C 栈，最后以 0xC00000FD 静默退出：
 * 没有错误码、没有位置、没有一句人话。解释器那边有 RecursionDeep[E1016]，
 * 原生这边必须给出同一个码，否则「同一份脚本换后端就换一种死法」。
 *
 * 不数调用次数，直接量栈：每进一个用户函数取一次栈上局部变量的地址，
 * 与第一次进入时的地址相减，用掉的字节数超过预算就报 E1016。
 *
 * v5.21 定稿：基准改成**线程局部**（放在 RtTls 里）。
 * 上一版把基准放在全局变量里，于是工作线程拿主线程的基准去减自己的帧地址：
 * 两个栈可能只隔 1MB，差不出 4MB，守卫就以为"快满了"，examples/threads.impor
 * 十次里九次要么误报 E1016、要么直接卡死——而那个程序和递归一点关系都没有。
 * 教训：任何"每个线程都该有自己一份"的状态，都不能放全局。 */
static unsigned long long g_stack_limit = 640ULL * 1024ULL;
static int g_stack_limit_ready = 0;
static long long g_depth_limit = 3200;      /* 与解释器 --max-depth 默认值对齐 */

/* v5.24：字节兜底不再拿固定的 640KB 去猜，改成问系统要「本线程栈还剩下多少」。
 * 640KB 是照 Windows 默认 1MB 栈算的，但产物经常用 -Wl,--stack 开到 8MB/64MB
 * （自举链就是这么编的），线程栈大小也各不相同。这时候 640KB 会在合法深度上
 * 误报 E1016：自举自检里 gen_block→gen_stmt 只有几十层，却因为 -O0 帧大被判
 * 「递归过深」，自举链当场断在第二代。改成量真实边界后，只要还剩 192KB 就放行，
 * 真正的无限递归照样会在撞穿栈（0xC00000FD）之前被抓住。 */
#define RT_STACK_HEADROOM (192ULL * 1024ULL)
#if defined(_WIN32)
typedef BOOL (WINAPI *RtStackLimitsFn)(PULONG_PTR, PULONG_PTR);
static RtStackLimitsFn g_stack_limits_fn;
static int g_stack_limits_ready = 0;
/* GetCurrentThreadStackLimits 是 Win8 才有的导出，用 GetProcAddress 动态取：
 * 老系统上取不到就一直是 NULL，guard 自动退回 v5.21 的 640KB 记账。 */
static void rt_stack_bounds(RtTls *t) {
    ULONG_PTR lo = 0, hi = 0;
    if (!g_stack_limits_ready) {
        HMODULE k = GetModuleHandleA("kernel32.dll");
        g_stack_limits_fn = (RtStackLimitsFn)(void *)GetProcAddress(k, "GetCurrentThreadStackLimits");
        if (!g_stack_limits_fn) {
            k = GetModuleHandleA("kernelbase.dll");
            if (k) g_stack_limits_fn = (RtStackLimitsFn)(void *)GetProcAddress(k, "GetCurrentThreadStackLimits");
        }
        g_stack_limits_ready = 1;
    }
    if (g_stack_limits_fn && g_stack_limits_fn(&lo, &hi) && hi > lo) {
        t->stack_lo = (char *)lo;
        t->stack_hi = (char *)hi;
    }
}
#endif

static void rt_enter_fn(void *frame) {
    RtTls *tls;
    if (!g_stack_limit_ready) {
        const char *e = getenv("IMPOR_MAX_STACK_KB");
        if (e && *e) {
            long long kb = atoll(e);
            g_stack_limit = kb > 0 ? (unsigned long long)kb * 1024ULL : 0ULL;
        }
        {
            const char *d = getenv("IMPOR_MAX_DEPTH");
            if (d && *d) {
                long long n = atoll(d);
                if (n > 0) g_depth_limit = n;
            }
        }
        g_stack_limit_ready = 1;
    }
    tls = rt_tls();
    /* 主判据：数层数，和解释器的 3200 层同一口径（v5.22）。
       rt_leave_fn 在每一处 return 前由编译器插入，try/catch 的 longjmp 由
       rt_depth_restore 还原，所以这个计数不会因为异常而漂。 */
    tls->fn_depth++;
    if (tls->fn_depth > g_depth_limit) {
        tls->fn_depth--;
        rt_throw("RecursionDeep",
                 "递归过深：Impor 函数嵌套超过 --max-depth 层（默认 3200 层，可用 IMPOR_MAX_DEPTH 调大）；"
                 "先检查递归的终止条件，或把递归改写成循环");
    }
    /* 兜底判据：层数还没超但栈真的快满了（比如某个函数局部变量特别大）。
       Windows 上先用真实的栈边界（v5.24）；拿不到边界才退回按 640KB 记账。 */
#if defined(_WIN32)
    if (!tls->stack_lo) rt_stack_bounds(tls);
    if (tls->stack_lo) {
        unsigned long long left = (unsigned long long)((char *)frame - tls->stack_lo);
        if (left < RT_STACK_HEADROOM) {
            tls->fn_depth--;
            snprintf(tls->stack_msg, sizeof(tls->stack_msg),
                     "递归过深：原生后端的调用栈快用完了（本线程栈 %llu KB，只剩 %llu KB）；"
                     "先检查递归的终止条件，或用 -Wl,--stack 给产物开更大的栈",
                     (unsigned long long)(tls->stack_hi - tls->stack_lo) / 1024ULL,
                     left / 1024ULL);
            rt_throw("RecursionDeep", tls->stack_msg);
        }
        return;
    }
#endif
    if (!g_stack_limit) return;
    if (!tls->stack_top) { tls->stack_top = (char *)frame; return; }
    {
        long long used = (long long)tls->stack_top - (long long)frame;
        if (used < 0) used = -used;
        if (used > 4LL * 1024 * 1024) { tls->stack_top = (char *)frame; return; }
        if ((unsigned long long)used > g_stack_limit) {
            tls->fn_depth--;
            rt_throw("RecursionDeep",
                     "递归过深：原生后端的调用栈已用满（默认 640KB，可用 IMPOR_MAX_STACK_KB 调大）；"
                     "先检查递归的终止条件，或把递归改写成循环");
        }
    }
}
static void rt_leave_fn(void) {
    RtTls *t = rt_tls();
    if (t->fn_depth > 0) t->fn_depth--;
}
/* try 块入口记下当前层数；longjmp 落到 catch 时用它把计数还原，
   否则「抛异常穿过的那些层」永远不会减回去，几次 catch 之后就会误报 E1016。 */
static void rt_depth_mark(void) {
    RtTls *t = rt_tls();
    /* 存的是「进入 try 时的层数」原值。mark 与 restore 必须用同一个 g_jmp_n
     * 下标，否则会读到另一层的快照（差一层）——以前写成 fn_depth-1 来错位补偿，
     * 那是把 off-by-one 藏在减法里，嵌套 try 会越错越多。 */
    if (t->jmp_n >= 0 && t->jmp_n < 65) t->depth_save[t->jmp_n] = t->fn_depth;
}
static void rt_depth_restore(void) {
    RtTls *t = rt_tls();
    if (t->jmp_n >= 0 && t->jmp_n < 65) t->fn_depth = t->depth_save[t->jmp_n];
}
static void rt_print_nl(void) { printf("\n"); fflush(stdout); }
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
        /* v5.17.3：与解释器对齐 —— type(null) 在解释器里是 "NoneType"，
           产物里以前返回 "null"，同一份脚本换后端就输出不同。 */
        case V_NULL: return v_str("NoneType");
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
static Val rt_strcut(Val v, Val st, Val ed) {
    const char *s = rt_str_of(v);
    long long a = rt_int(st), b = rt_int(ed);
    long long n = rt_u8c_n;             /* 缓存字符数，避免每次 O(len) 重扫 */
    size_t boff, eoff;
    char *buf;
    Val r;
    if (s != rt_u8c_s) {
        rt_u8c_reset(s);
        n = rt_u8c_n;
    }
    if (a < 0) a = 0;
    if (b > n) b = n;
    if (a >= b) return v_str("");
    boff = rt_u8c_at(s, a);
    eoff = rt_u8c_at(s, b);
    buf = (char *)malloc(eoff - boff + 1);
    if (!buf) rt_abort("内存不足");
    memcpy(buf, s + boff, eoff - boff);
    buf[eoff - boff] = '\0';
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
    return v_int((long long)(x < 0 ? -floor(-x + 0.5) : floor(x + 0.5)));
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
    if (s != rt_u8c_s) rt_u8c_reset(s);
    if (st < 0) st = 0;
    if (st > rt_u8c_n) return v_int(-1);
    off = rt_u8c_at(s, st);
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
        Val out = v_str(buf);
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
static Val rt_system(Val cmd) {
#ifdef _WIN32
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    wchar_t wcl[8192];
    wchar_t wsh[8192 + 64];
    const char *cs = rt_str_of(cmd);
    BOOL ok;
    DWORD code = 0;
    if (MultiByteToWideChar(CP_UTF8, 0, cs, -1, wcl, 8192) <= 0)
        return v_int(-1);
    /* 统一走 cmd.exe /c，与 POSIX system() 的语义对齐：
       - .bat/.cmd 不是 PE，CreateProcessW 直调必然失败（这就是自举链跑不动的原因）；
       - echo/cd/set 之类是 cmd 内建命令，根本不是可执行文件；
       - 单个 exe + 参数经 cmd 转发后行为不变，退出码也照样透传。
       以前这里直调 CreateProcessW，`system("build.bat")` 只能拿到 -1。 */
    if (swprintf(wsh, 8192 + 64, L"cmd.exe /c \"%ls\"", wcl) < 0)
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
    wchar_t wcl[8192];
    wchar_t wsh[8192 + 64];
    const char *cs = rt_str_of(cmd);
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    ZeroMemory(&pi, sizeof(pi));
    if (MultiByteToWideChar(CP_UTF8, 0, cs, -1, wcl, 8192) <= 0)
        return v_int(-1);
    if (swprintf(wsh, 8192 + 64, L"cmd.exe /c \"%ls\"", wcl) < 0)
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

static int rt_ffi_allowed(const char *path) {
    const char *base = rt_ffi_base(path);
    for (int i = 0; i < g_ffi_allow_n; i++) {
        if (g_ffi_allow[i] && rt_ffi_ieq(base, rt_ffi_base(g_ffi_allow[i])))
            return 1;
    }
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

/* v3.10：最小指针桥。只提供“分配一块输出缓冲区 / 读一个地址 / 读一个 C 字符串”，
   不提供结构体布局、指针运算或把任意对象暴露给原生侧。 */
static Val rt_ffi_alloc(Val size) {
    long long n = size.i;
    if (size.t != V_INT || n <= 0)
        rt_throw("FFIError", "ffi_alloc 大小必须是正整数");
    void *p = calloc(1, (size_t)n);
    if (!p)
        rt_throw("FFIError", "ffi_alloc 分配失败");
    return v_int((long long)(intptr_t)p);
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

/* 动态 argtypes 无法安全生成 C 调用；代码生成器会在编译期拦截并给出明确报错。 */
static Val rt_ffi_call(Val lib, Val func, Val args, Val ret, Val argtypes) {
    (void)lib; (void)func; (void)args; (void)ret; (void)argtypes;
    rt_throw("FFIError",
             "C 后端的 ffi_call 需要字面量参数数组与 argtypes，才能生成强类型原生调用");
    return v_null();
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

static RtThreadSlot *rt_thread_slot(Val h, const char *what) {
    long long i;
    if (h.t != V_INT) rt_abort(what);
    i = h.i - 1;
    if (i < 0 || i >= RT_MAX_THREADS || !g_threads[i].used) rt_abort(what);
    return &g_threads[i];
}

#if defined(_WIN32)
/* v5.21：改用 _beginthreadex。CreateThread 不会初始化 CRT 的每线程数据
   （errno / locale / malloc 锁 / stdio 锁），而线程里第一件事就是 getenv、
   fprintf、malloc——两个线程一起跑时就会卡在 CRT 的内部锁上：
   实测「两个线程各返回一个常数」都能永久挂住，join 第一个成功、join 第二个永远等不到。
   这不是 Impor 的锁的问题，是我们把线程建错了 API。 */
static unsigned __stdcall rt_thread_entry(void *arg)
#else
static void *rt_thread_entry(void *arg)
#endif
{
    RtThreadSlot *s = (RtThreadSlot *)arg;
    const char *dbg = getenv("IMPOR_LOCK_DEBUG");
    if (dbg && *dbg && *dbg != '0') fprintf(stderr, "[thread] 起点 %d\n", (int)(s - g_threads) + 1); fflush(stderr);
    rt_tls();                     /* 本线程独立的跳转栈 / 错误槽 */
    if (dbg && *dbg && *dbg != '0') fprintf(stderr, "[thread] 进入 %d\n", (int)(s - g_threads) + 1); fflush(stderr);
    s->result = s->fn ? rt_call(v_fn(s->fn), NULL, 0) : v_null();
    if (dbg && *dbg && *dbg != '0') fprintf(stderr, "[thread] 结束 %d\n", (int)(s - g_threads) + 1); fflush(stderr);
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
    s->th = (HANDLE)_beginthreadex(NULL, 0, rt_thread_entry, s, 0, NULL);
    if (!s->th) { s->used = 0; rt_abort("_beginthreadex 失败"); }
    {
        const char *dbg = getenv("IMPOR_LOCK_DEBUG");
        if (dbg && *dbg && *dbg != '0')
            fprintf(stderr, "[spawn] slot=%d handle=%p\n", i + 1, (void *)s->th); fflush(stderr);
    }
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
    {
        const char *dbg = getenv("IMPOR_LOCK_DEBUG");
        if (dbg && *dbg && *dbg != '0')
            fprintf(stderr, "[join] slot=%lld th=%p done=%d\n", (long long)h.i, (void *)s->th, s->done); fflush(stderr);
    }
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


/* ===== v5.19：C 后端补齐 assert / sum_arr / max_arr / min_arr =====
   assert 在主语言里是「语句」而不是函数（assert 条件, "说明"），
   所以这里只提供两个最小的支撑函数，语句本身由编译器生成。 */
static const char *rt_cstr(Val v) { return (v.t == V_STR && v.s) ? v.s : "断言失败"; }
static Val rt_sum_arr(Val a) {
    if (a.t != V_ARR || !a.a) rt_throw("TypeError", "sum_arr 需要数组");
    double f = 0.0; long long n = 0; int hasf = 0;
    for (long long i = 0; i < a.a->n; i++) {
        Val v = a.a->items[i];
        if (v.t == V_INT) { n += v.i; f += (double)v.i; }
        else if (v.t == V_FLOAT) { hasf = 1; f += v.f; }
        else rt_throw("TypeError", "sum_arr 只接受数字");
    }
    return hasf ? v_float(f) : v_int(n);
}
static Val rt_max_arr(Val a) {
    if (a.t != V_ARR || !a.a || a.a->n <= 0) rt_throw("ValueError", "max_arr 需要非空数组");
    Val best = a.a->items[0];
    for (long long i = 1; i < a.a->n; i++) {
        Val v = a.a->items[i];
        if (rt_num(v) > rt_num(best)) best = v;
    }
    return best;
}
static Val rt_min_arr(Val a) {
    if (a.t != V_ARR || !a.a || a.a->n <= 0) rt_throw("ValueError", "min_arr 需要非空数组");
    Val best = a.a->items[0];
    for (long long i = 1; i < a.a->n; i++) {
        Val v = a.a->items[i];
        if (rt_num(v) < rt_num(best)) best = v;
    }
    return best;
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
static Val c_strfind(Val, Val);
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
static Val c_out(Val);
static Val c_cap_index(Val);
static Val c_env_ptrs(Val);
static Val c_env_count(Val);
static Val c_mi_touch_global(Val);
static Val c_call_expr(Val, Val, Val);
static Val c_bi_expr(Val, Val, Val);
static Val c_var_ref(Val);
static Val c_list_at(Val, Val);
static Val c_mi_nl_count(Val);
static Val c_mi_rtrim(Val);
static Val c_mi_has_brace_style(Val);
static Val c_mi_lead(Val);
static Val c_mi_brace_to_indent(Val);
static Val c_scan();
static Val c_expect_op(Val);
static Val c_mi_skip_angle();
static Val c_mi_skip_annot();
static Val c_mi_skip_ret();
static Val c_esc_str(Val);
static Val c_mi_skip_layout();
static Val c_parse_postfix_chain(Val);
static Val c_parse_primary();
static Val c_parse_unary();
static Val c_parse_mul();
static Val c_parse_add();
static Val c_parse_cmp();
static Val c_parse_and();
static Val c_parse_or();
static Val c_parse_expr();
static Val c_add_var(Val);
static Val c_gen_block();
static Val c_gen_block2();
static Val c_gen_stmt();
static Val c_next_arg();
static Val c_mi_is_word(Val);
static Val c_mi_replace_word(Val, Val, Val);
static Val c_mi_trim(Val);
static Val c_mi_dir_of(Val);
static Val c_mi_sanitize(Val);
static Val c_mi_replace_dots(Val);
static Val c_mi_strip_header(Val);
static Val c_mi_int_kw_bad(Val);
static Val c_mi_int_only(Val);
static Val c_mi_strip_export(Val);
static Val c_mi_export_symbols(Val);
static Val c_mi_decl_symbols(Val);
static Val c_mi_mangle_symbols(Val, Val, Val);
static Val c_mi_attrs_of(Val, Val);
static Val c_mi_indent_of(Val);
static Val c_mi_split_import(Val);
static Val c_mi_line_at(Val);
static Val c_mi_col_at(Val);
static Val c_mi_atoi(Val);
static Val c_mi_modfile(Val);
static Val c_mi_file_id(Val);
static Val c_mi_filetab_def();
static Val c_mi_bias_at(Val);
static Val c_mi_seg_lookup(Val);
static Val c_mi_src_line(Val);
static Val c_mi_split_from(Val);
static Val c_mi_prefix_of(Val);
static Val c_mi_read_module(Val, Val);
static Val c_mi_bind_from(Val, Val, Val);
static Val c_mi_bind_module_imports(Val, Val);
static Val c_mi_expand_imports(Val, Val);
static Fn fob_c_strfind;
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
static Fn fob_c_out;
static Fn fob_c_cap_index;
static Fn fob_c_env_ptrs;
static Fn fob_c_env_count;
static Fn fob_c_mi_touch_global;
static Fn fob_c_call_expr;
static Fn fob_c_bi_expr;
static Fn fob_c_var_ref;
static Fn fob_c_list_at;
static Fn fob_c_mi_nl_count;
static Fn fob_c_mi_rtrim;
static Fn fob_c_mi_has_brace_style;
static Fn fob_c_mi_lead;
static Fn fob_c_mi_brace_to_indent;
static Fn fob_c_scan;
static Fn fob_c_expect_op;
static Fn fob_c_mi_skip_angle;
static Fn fob_c_mi_skip_annot;
static Fn fob_c_mi_skip_ret;
static Fn fob_c_esc_str;
static Fn fob_c_mi_skip_layout;
static Fn fob_c_parse_postfix_chain;
static Fn fob_c_parse_primary;
static Fn fob_c_parse_unary;
static Fn fob_c_parse_mul;
static Fn fob_c_parse_add;
static Fn fob_c_parse_cmp;
static Fn fob_c_parse_and;
static Fn fob_c_parse_or;
static Fn fob_c_parse_expr;
static Fn fob_c_add_var;
static Fn fob_c_gen_block;
static Fn fob_c_gen_block2;
static Fn fob_c_gen_stmt;
static Fn fob_c_next_arg;
static Fn fob_c_mi_is_word;
static Fn fob_c_mi_replace_word;
static Fn fob_c_mi_trim;
static Fn fob_c_mi_dir_of;
static Fn fob_c_mi_sanitize;
static Fn fob_c_mi_replace_dots;
static Fn fob_c_mi_strip_header;
static Fn fob_c_mi_int_kw_bad;
static Fn fob_c_mi_int_only;
static Fn fob_c_mi_strip_export;
static Fn fob_c_mi_export_symbols;
static Fn fob_c_mi_decl_symbols;
static Fn fob_c_mi_mangle_symbols;
static Fn fob_c_mi_attrs_of;
static Fn fob_c_mi_indent_of;
static Fn fob_c_mi_split_import;
static Fn fob_c_mi_line_at;
static Fn fob_c_mi_col_at;
static Fn fob_c_mi_atoi;
static Fn fob_c_mi_modfile;
static Fn fob_c_mi_file_id;
static Fn fob_c_mi_filetab_def;
static Fn fob_c_mi_bias_at;
static Fn fob_c_mi_seg_lookup;
static Fn fob_c_mi_src_line;
static Fn fob_c_mi_split_from;
static Fn fob_c_mi_prefix_of;
static Fn fob_c_mi_read_module;
static Fn fob_c_mi_bind_from;
static Fn fob_c_mi_bind_module_imports;
static Fn fob_c_mi_expand_imports;
Val g_gsrc;
Val g_gpos;
Val g_gname;
Val g_gtok;
Val g_gtype;
Val g_gvars;
Val g_gout;
Val g_gfuncs;
Val g_gfuncs2;
Val g_ginfunc;
Val g_glocals;
Val g_gindstack;
Val g_g_swinds;
Val g_gprev_nl;
Val g_gline_cpos;
Val g_gline_cline;
Val g_gln_shift;
Val g_gseg;
Val g_gcbias;
Val g_gfnames;
Val g_gfast;
Val g_gint;
Val g_gno_int;
Val g_gtstart;
Val g_gfail;
Val g_gded_pending;
Val g_gded_target;
Val g_gcur_cls;
Val g_gsuper_pending;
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
Val g_gcaps;
Val g_gclos_seq;
Val g_gclosure_depth;
Val g_gtmp;
Val g_gargs;
Val g_gt2;
Val g_gp2;
Val g_ghome;
Val g_gm;
Val g_cargs;
Val g_ca;
Val g_gmode;
Val g_gscript;
Val g_goutname;
Val g_gexedir;
Val g_gk;
Val g_gc;
Val g_glast;
Val g_src;
Val g_ghdr;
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
Val g_gtccout;
Val g_gccerr;
Val g_rc;
Val g_etxt;
Val g_ewhy;
Val g_rc2;
static Val c_strfind(Val p0, Val p1) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_hay = rt_box_new(p0);
Val *l_needle = rt_box_new(p1);
g_hot_pos = 116741;
Val *l_hl = rt_box_new(rt_len((*l_hay)));
g_hot_pos = 118789;
Val *l_nl = rt_box_new(rt_len((*l_needle)));
g_hot_pos = 120837;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 122885;
while (rt_truth(rt_cmp((*l_i), (*l_hl), "<"))) {
g_hot_pos = 124937;
if (rt_truth(rt_cmp(rt_strcut((*l_hay), (*l_i), rt_add((*l_i), (*l_nl))), (*l_needle), "=="))) {
g_hot_pos = 126989;
{ Val _imp_rv = (*l_i); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 129033;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 131077;
{ Val _imp_rv = rt_neg(v_int(1)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_strfind(void *env, Val *args) { (void)env; (void)args; return c_strfind(args[0], args[1]); }
static Fn fob_c_strfind = {wrap_c_strfind, 0, 0, 2, "strfind"};
static Val c_is_digit(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_c = rt_box_new(p0);
g_hot_pos = 137221;
if (rt_truth(rt_and(rt_cmp((*l_c), v_str_lit("0"), ">="), rt_cmp((*l_c), v_str_lit("9"), "<=")))) {
g_hot_pos = 139273;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 141317;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_is_digit(void *env, Val *args) { (void)env; (void)args; return c_is_digit(args[0]); }
static Fn fob_c_is_digit = {wrap_c_is_digit, 0, 0, 1, "is_digit"};
static Val c_is_alpha(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_c = rt_box_new(p0);
g_hot_pos = 147461;
if (rt_truth(rt_and(rt_cmp((*l_c), v_str_lit("a"), ">="), rt_cmp((*l_c), v_str_lit("z"), "<=")))) {
g_hot_pos = 149513;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 151557;
if (rt_truth(rt_and(rt_cmp((*l_c), v_str_lit("A"), ">="), rt_cmp((*l_c), v_str_lit("Z"), "<=")))) {
g_hot_pos = 153609;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 155653;
if (rt_truth(rt_cmp((*l_c), v_str_lit("_"), "=="))) {
g_hot_pos = 157705;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 159749;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_is_alpha(void *env, Val *args) { (void)env; (void)args; return c_is_alpha(args[0]); }
static Fn fob_c_is_alpha = {wrap_c_is_alpha, 0, 0, 1, "is_alpha"};
static Val c_top_ind() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 167941;
Val *l_s = rt_box_new(g_gindstack);
g_hot_pos = 169989;
Val *l_last = rt_box_new(rt_neg(v_int(1)));
g_hot_pos = 172037;
Val *l_prev = rt_box_new(rt_neg(v_int(1)));
g_hot_pos = 174085;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 176133;
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
g_hot_pos = 178185;
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
g_hot_pos = 180237;
(*l_prev) = (*l_last);
g_hot_pos = 182285;
(*l_last) = (*l_i);
}
g_hot_pos = 184329;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 186373;
if (rt_truth(rt_cmp((*l_prev), v_int(0), "<"))) {
g_hot_pos = 188425;
{ Val _imp_rv = v_int(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 190469;
{ Val _imp_rv = rt_to_num(rt_strcut((*l_s), rt_add((*l_prev), v_int(1)), (*l_last))); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_top_ind(void *env, Val *args) { (void)env; (void)args; return c_top_ind(); }
static Fn fob_c_top_ind = {wrap_c_top_ind, 0, 0, 0, "top_ind"};
static Val c_pop_ind() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 198661;
Val *l_s = rt_box_new(g_gindstack);
g_hot_pos = 200709;
Val *l_last = rt_box_new(rt_neg(v_int(1)));
g_hot_pos = 202757;
Val *l_prev = rt_box_new(rt_neg(v_int(1)));
g_hot_pos = 204805;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 206853;
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
g_hot_pos = 208905;
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
g_hot_pos = 210957;
(*l_prev) = (*l_last);
g_hot_pos = 213005;
(*l_last) = (*l_i);
}
g_hot_pos = 215049;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 217093;
if (rt_truth(rt_cmp((*l_last), v_int(0), "<"))) {
g_hot_pos = 219145;
g_gindstack = v_str_lit("");
}
else {
g_hot_pos = 223241;
if (rt_truth(rt_cmp((*l_prev), v_int(0), "<"))) {
g_hot_pos = 225293;
g_gindstack = v_str_lit("");
}
else {
g_hot_pos = 229389;
g_gindstack = rt_strcut((*l_s), v_int(0), rt_add((*l_prev), v_int(1)));
}
}
g_hot_pos = 231429;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_pop_ind(void *env, Val *args) { (void)env; (void)args; return c_pop_ind(); }
static Fn fob_c_pop_ind = {wrap_c_pop_ind, 0, 0, 0, "pop_ind"};
static Val c_push_ind(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_ind = rt_box_new(p0);
g_hot_pos = 237573;
g_gindstack = rt_add(rt_add(g_gindstack, rt_tostr((*l_ind))), v_str_lit("|"));
g_hot_pos = 239621;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_push_ind(void *env, Val *args) { (void)env; (void)args; return c_push_ind(args[0]); }
static Fn fob_c_push_ind = {wrap_c_push_ind, 0, 0, 1, "push_ind"};
static Val c_top_sw() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 247813;
Val *l_s = rt_box_new(g_g_swinds);
g_hot_pos = 249861;
Val *l_last = rt_box_new(rt_neg(v_int(1)));
g_hot_pos = 251909;
Val *l_prev = rt_box_new(rt_neg(v_int(1)));
g_hot_pos = 253957;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 256005;
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
g_hot_pos = 258057;
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
g_hot_pos = 260109;
(*l_prev) = (*l_last);
g_hot_pos = 262157;
(*l_last) = (*l_i);
}
g_hot_pos = 264201;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 266245;
if (rt_truth(rt_cmp((*l_last), v_int(0), "<"))) {
g_hot_pos = 268297;
{ Val _imp_rv = v_int(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 270341;
if (rt_truth(rt_cmp((*l_prev), v_int(0), "<"))) {
g_hot_pos = 272393;
{ Val _imp_rv = rt_to_num(rt_strcut((*l_s), v_int(0), (*l_last))); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 274437;
{ Val _imp_rv = rt_to_num(rt_strcut((*l_s), rt_add((*l_prev), v_int(1)), (*l_last))); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_top_sw(void *env, Val *args) { (void)env; (void)args; return c_top_sw(); }
static Fn fob_c_top_sw = {wrap_c_top_sw, 0, 0, 0, "top_sw"};
static Val c_push_sw(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_ind = rt_box_new(p0);
g_hot_pos = 280581;
g_g_swinds = rt_add(rt_add(g_g_swinds, rt_tostr((*l_ind))), v_str_lit("|"));
g_hot_pos = 282629;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_push_sw(void *env, Val *args) { (void)env; (void)args; return c_push_sw(args[0]); }
static Fn fob_c_push_sw = {wrap_c_push_sw, 0, 0, 1, "push_sw"};
static Val c_pop_sw() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 288773;
Val *l_v = rt_box_new(({ rt_trace_push("top_sw", 142); Val _tr = c_top_sw(); rt_trace_pop(); _tr; }));
g_hot_pos = 290821;
Val *l_s = rt_box_new(g_g_swinds);
g_hot_pos = 292869;
Val *l_last = rt_box_new(rt_neg(v_int(1)));
g_hot_pos = 294917;
Val *l_prev = rt_box_new(rt_neg(v_int(1)));
g_hot_pos = 296965;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 299013;
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
g_hot_pos = 301065;
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
g_hot_pos = 303117;
(*l_prev) = (*l_last);
g_hot_pos = 305165;
(*l_last) = (*l_i);
}
g_hot_pos = 307209;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 309253;
if (rt_truth(rt_cmp((*l_prev), v_int(0), "<"))) {
g_hot_pos = 311305;
g_g_swinds = v_str_lit("");
}
else {
g_hot_pos = 315401;
g_g_swinds = rt_strcut((*l_s), v_int(0), rt_add((*l_prev), v_int(1)));
}
g_hot_pos = 317445;
{ Val _imp_rv = (*l_v); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_pop_sw(void *env, Val *args) { (void)env; (void)args; return c_pop_sw(); }
static Fn fob_c_pop_sw = {wrap_c_pop_sw, 0, 0, 0, "pop_sw"};
static Val c_add_func(Val p0, Val p1) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_name = rt_box_new(p0);
Val *l_np = rt_box_new(p1);
g_hot_pos = 325637;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 159); Val _tr = c_strfind(rt_add(v_str_lit(";"), g_gfuncs2), rt_add(rt_add(v_str_lit(";"), (*l_name)), v_str_lit(";"))); rt_trace_pop(); _tr; }), v_int(0), "<"))) {
g_hot_pos = 327689;
g_gfuncs2 = rt_add(rt_add(rt_add(rt_add(g_gfuncs2, (*l_name)), v_str_lit(";")), rt_tostr((*l_np))), v_str_lit(";"));
}
g_hot_pos = 329733;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_add_func(void *env, Val *args) { (void)env; (void)args; return c_add_func(args[0], args[1]); }
static Fn fob_c_add_func = {wrap_c_add_func, 0, 0, 2, "add_func"};
static Val c_is_func(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_name = rt_box_new(p0);
g_hot_pos = 337925;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 165); Val _tr = c_strfind(rt_add(v_str_lit(";"), g_gfuncs2), rt_add(rt_add(v_str_lit(";"), (*l_name)), v_str_lit(";"))); rt_trace_pop(); _tr; }), v_int(0), ">="))) {
g_hot_pos = 339977;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 342021;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_is_func(void *env, Val *args) { (void)env; (void)args; return c_is_func(args[0]); }
static Fn fob_c_is_func = {wrap_c_is_func, 0, 0, 1, "is_func"};
static Val c_param_idx(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_t = rt_box_new(p0);
g_hot_pos = 350213;
Val *l_s = rt_box_new(g_gparams);
g_hot_pos = 352261;
Val *l_k = rt_box_new(v_int(0));
g_hot_pos = 354309;
Val *l_cur = rt_box_new(v_str_lit(""));
g_hot_pos = 356357;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 358405;
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
g_hot_pos = 360457;
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit(";"), "=="))) {
g_hot_pos = 362509;
if (rt_truth(rt_cmp((*l_cur), (*l_t), "=="))) {
g_hot_pos = 364561;
{ Val _imp_rv = (*l_k); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 366605;
(*l_k) = rt_add((*l_k), v_int(1));
g_hot_pos = 368653;
(*l_cur) = v_str_lit("");
}
else {
g_hot_pos = 372749;
(*l_cur) = rt_add((*l_cur), rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
}
g_hot_pos = 374793;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 376837;
{ Val _imp_rv = rt_neg(v_int(1)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_param_idx(void *env, Val *args) { (void)env; (void)args; return c_param_idx(args[0]); }
static Fn fob_c_param_idx = {wrap_c_param_idx, 0, 0, 1, "param_idx"};
static Val c_out(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
g_hot_pos = 385029;
if (rt_truth(g_ginfunc)) {
g_hot_pos = 387081;
g_gfuncs = rt_add(g_gfuncs, (*l_s));
}
else {
g_hot_pos = 391177;
g_gout = rt_add(g_gout, (*l_s));
}
g_hot_pos = 393221;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_out(void *env, Val *args) { (void)env; (void)args; return c_out(args[0]); }
static Fn fob_c_out = {wrap_c_out, 0, 0, 1, "out"};
static Val c_cap_index(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_name = rt_box_new(p0);
g_hot_pos = 401413;
Val *l_idx = rt_box_new(v_int(0));
g_hot_pos = 403461;
Val *l_cur = rt_box_new(v_str_lit(""));
g_hot_pos = 405509;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 407557;
while (rt_truth(rt_cmp((*l_i), rt_len(g_gcaps), "<"))) {
g_hot_pos = 409609;
if (rt_truth(rt_cmp(rt_strcut(g_gcaps, (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
g_hot_pos = 411661;
if (rt_truth(rt_cmp((*l_cur), (*l_name), "=="))) {
g_hot_pos = 413713;
{ Val _imp_rv = (*l_idx); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 415757;
(*l_idx) = rt_add((*l_idx), v_int(1));
g_hot_pos = 417805;
(*l_cur) = v_str_lit("");
}
else {
g_hot_pos = 421901;
(*l_cur) = rt_add((*l_cur), rt_strcut(g_gcaps, (*l_i), rt_add((*l_i), v_int(1))));
}
g_hot_pos = 423945;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 425989;
{ Val _imp_rv = rt_neg(v_int(1)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_cap_index(void *env, Val *args) { (void)env; (void)args; return c_cap_index(args[0]); }
static Fn fob_c_cap_index = {wrap_c_cap_index, 0, 0, 1, "cap_index"};
static Val c_env_ptrs(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_gl = rt_box_new(p0);
g_hot_pos = 434181;
Val *l_s = rt_box_new(v_str_lit(""));
g_hot_pos = 436229;
Val *l_cur = rt_box_new(v_str_lit(""));
g_hot_pos = 438277;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 440325;
while (rt_truth(rt_cmp((*l_i), rt_len((*l_gl)), "<"))) {
g_hot_pos = 442377;
if (rt_truth(rt_cmp(rt_strcut((*l_gl), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
g_hot_pos = 444429;
if (rt_truth(rt_cmp(rt_len((*l_cur)), v_int(0), ">"))) {
g_hot_pos = 446481;
(*l_s) = rt_add(rt_add(rt_add((*l_s), v_str_lit("l_")), (*l_cur)), v_str_lit(", "));
}
g_hot_pos = 448525;
(*l_cur) = v_str_lit("");
}
else {
g_hot_pos = 452621;
(*l_cur) = rt_add((*l_cur), rt_strcut((*l_gl), (*l_i), rt_add((*l_i), v_int(1))));
}
g_hot_pos = 454665;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 456709;
{ Val _imp_rv = (*l_s); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_env_ptrs(void *env, Val *args) { (void)env; (void)args; return c_env_ptrs(args[0]); }
static Fn fob_c_env_ptrs = {wrap_c_env_ptrs, 0, 0, 1, "env_ptrs"};
static Val c_env_count(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_gl = rt_box_new(p0);
g_hot_pos = 464901;
Val *l_n = rt_box_new(v_int(0));
g_hot_pos = 466949;
Val *l_cur = rt_box_new(v_str_lit(""));
g_hot_pos = 468997;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 471045;
while (rt_truth(rt_cmp((*l_i), rt_len((*l_gl)), "<"))) {
g_hot_pos = 473097;
if (rt_truth(rt_cmp(rt_strcut((*l_gl), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
g_hot_pos = 475149;
if (rt_truth(rt_cmp(rt_len((*l_cur)), v_int(0), ">"))) {
g_hot_pos = 477201;
(*l_n) = rt_add((*l_n), v_int(1));
}
g_hot_pos = 479245;
(*l_cur) = v_str_lit("");
}
else {
g_hot_pos = 483341;
(*l_cur) = rt_add((*l_cur), rt_strcut((*l_gl), (*l_i), rt_add((*l_i), v_int(1))));
}
g_hot_pos = 485385;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 487429;
{ Val _imp_rv = (*l_n); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_env_count(void *env, Val *args) { (void)env; (void)args; return c_env_count(args[0]); }
static Fn fob_c_env_count = {wrap_c_env_count, 0, 0, 1, "env_count"};
static Val c_mi_touch_global(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_name = rt_box_new(p0);
g_hot_pos = 501765;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 245); Val _tr = c_strfind(rt_add(v_str_lit("|"), g_gvars), rt_add(rt_add(v_str_lit("|"), (*l_name)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), "<"))) {
g_hot_pos = 503817;
g_gvars = rt_add(rt_add(g_gvars, (*l_name)), v_str_lit("|"));
}
g_hot_pos = 505861;
{ Val _imp_rv = rt_add(v_str_lit("g_"), (*l_name)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_touch_global(void *env, Val *args) { (void)env; (void)args; return c_mi_touch_global(args[0]); }
static Fn fob_c_mi_touch_global = {wrap_c_mi_touch_global, 0, 0, 1, "mi_touch_global"};
static Val c_call_expr(Val p0, Val p1, Val p2) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_target = rt_box_new(p0);
Val *l_args = rt_box_new(p1);
Val *l_narg = rt_box_new(p2);
g_hot_pos = 514053;
if (rt_truth(rt_cmp((*l_narg), v_int(0), ">"))) {
g_hot_pos = 516105;
g_gargseq = rt_add(g_gargseq, v_int(1));
g_hot_pos = 518153;
Val *l_an = rt_box_new(rt_add(v_str_lit("_ia"), rt_tostr(g_gargseq)));
g_hot_pos = 520201;
{ Val _imp_rv = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val "), (*l_an)), v_str_lit("[")), rt_tostr((*l_narg))), v_str_lit("] = {")), (*l_args)), v_str_lit("}; rt_call(")), (*l_target)), v_str_lit(", ")), (*l_an)), v_str_lit(", ")), rt_tostr((*l_narg))), v_str_lit("); })")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 522245;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_call("), (*l_target)), v_str_lit(", 0, 0)")); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_call_expr(void *env, Val *args) { (void)env; (void)args; return c_call_expr(args[0], args[1], args[2]); }
static Fn fob_c_call_expr = {wrap_c_call_expr, 0, 0, 3, "call_expr"};
static Val c_bi_expr(Val p0, Val p1, Val p2) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_t = rt_box_new(p0);
Val *l_args = rt_box_new(p1);
Val *l_narg = rt_box_new(p2);
g_hot_pos = 530437;
if (rt_truth(rt_cmp((*l_t), v_str_lit("mutex_new"), "=="))) {
g_hot_pos = 532489;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_mutex_new("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 534533;
if (rt_truth(rt_cmp((*l_t), v_str_lit("mutex_lock"), "=="))) {
g_hot_pos = 536585;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_mutex_lock("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 538629;
if (rt_truth(rt_cmp((*l_t), v_str_lit("mutex_unlock"), "=="))) {
g_hot_pos = 540681;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_mutex_unlock("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 542725;
if (rt_truth(rt_cmp((*l_t), v_str_lit("mutex_trylock"), "=="))) {
g_hot_pos = 544777;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_mutex_trylock("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 546821;
if (rt_truth(rt_cmp((*l_t), v_str_lit("cond_new"), "=="))) {
g_hot_pos = 548873;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_cond_new("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 550917;
if (rt_truth(rt_cmp((*l_t), v_str_lit("cond_wait"), "=="))) {
g_hot_pos = 552969;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_cond_wait("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 555013;
if (rt_truth(rt_cmp((*l_t), v_str_lit("cond_wait_ms"), "=="))) {
g_hot_pos = 557065;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_cond_wait_ms("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 559109;
if (rt_truth(rt_cmp((*l_t), v_str_lit("cond_notify"), "=="))) {
g_hot_pos = 561161;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_cond_notify("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 563205;
if (rt_truth(rt_cmp((*l_t), v_str_lit("cond_notify_all"), "=="))) {
g_hot_pos = 565257;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_cond_notify_all("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 567301;
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_new"), "=="))) {
g_hot_pos = 569353;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_atomic_new("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 571397;
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_load"), "=="))) {
g_hot_pos = 573449;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_atomic_load("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 575493;
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_store"), "=="))) {
g_hot_pos = 577545;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_atomic_store("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 579589;
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_add"), "=="))) {
g_hot_pos = 581641;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_atomic_add("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 583685;
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_sub"), "=="))) {
g_hot_pos = 585737;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_atomic_sub("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 587781;
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_exchange"), "=="))) {
g_hot_pos = 589833;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_atomic_exchange("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 591877;
if (rt_truth(rt_cmp((*l_t), v_str_lit("atomic_cas"), "=="))) {
g_hot_pos = 593929;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_atomic_cas("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 595973;
if (rt_truth(rt_cmp((*l_t), v_str_lit("thread_spawn"), "=="))) {
g_hot_pos = 598025;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_thread_spawn("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 600069;
if (rt_truth(rt_cmp((*l_t), v_str_lit("thread_join"), "=="))) {
g_hot_pos = 602121;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_thread_join("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 604165;
if (rt_truth(rt_cmp((*l_t), v_str_lit("thread_alive"), "=="))) {
g_hot_pos = 606217;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_thread_alive("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 608261;
if (rt_truth(rt_cmp((*l_t), v_str_lit("thread_id"), "=="))) {
g_hot_pos = 610313;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_thread_id("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 612357;
if (rt_truth(rt_cmp((*l_t), v_str_lit("arrappend"), "=="))) {
g_hot_pos = 614409;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_arrappend("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 616453;
if (rt_truth(rt_cmp((*l_t), v_str_lit("arrpop"), "=="))) {
g_hot_pos = 618505;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_arrpop("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 620549;
if (rt_truth(rt_cmp((*l_t), v_str_lit("arrfind"), "=="))) {
g_hot_pos = 622601;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_arrfind("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 624645;
if (rt_truth(rt_cmp((*l_t), v_str_lit("arrdup"), "=="))) {
g_hot_pos = 626697;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_arrdup("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 628741;
if (rt_truth(rt_cmp((*l_t), v_str_lit("arrrev"), "=="))) {
g_hot_pos = 630793;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_arrrev("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 632837;
if (rt_truth(rt_cmp((*l_t), v_str_lit("strfind"), "=="))) {
g_hot_pos = 634889;
if (rt_truth(rt_cmp((*l_narg), v_int(2), "=="))) {
g_hot_pos = 636941;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_strfind("), (*l_args)), v_str_lit(", v_int(0))")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 638985;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_strfind("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 641029;
if (rt_truth(rt_cmp((*l_t), v_str_lit("clock"), "=="))) {
g_hot_pos = 643081;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_clock("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 645125;
if (rt_truth(rt_cmp((*l_t), v_str_lit("now"), "=="))) {
g_hot_pos = 647177;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_now("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 649221;
if (rt_truth(rt_cmp((*l_t), v_str_lit("seed"), "=="))) {
g_hot_pos = 651273;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_seed("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 653317;
if (rt_truth(rt_cmp((*l_t), v_str_lit("randi"), "=="))) {
g_hot_pos = 655369;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_randi("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 657413;
if (rt_truth(rt_cmp((*l_t), v_str_lit("randstr"), "=="))) {
g_hot_pos = 659465;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_randstr("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 663557;
if (rt_truth(rt_cmp((*l_t), v_str_lit("arrfill"), "=="))) {
g_hot_pos = 665609;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_arrfill("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 667653;
if (rt_truth(rt_cmp((*l_t), v_str_lit("ceil"), "=="))) {
g_hot_pos = 669705;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_ceil("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 671749;
if (rt_truth(rt_cmp((*l_t), v_str_lit("chr"), "=="))) {
g_hot_pos = 673801;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_chr("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 675845;
if (rt_truth(rt_cmp((*l_t), v_str_lit("ffi_alloc"), "=="))) {
g_hot_pos = 677897;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_ffi_alloc("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 679941;
if (rt_truth(rt_cmp((*l_t), v_str_lit("ffi_open"), "=="))) {
g_hot_pos = 681993;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_ffi_open("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 684037;
if (rt_truth(rt_cmp((*l_t), v_str_lit("ffi_read_str_at"), "=="))) {
g_hot_pos = 686089;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_ffi_read_str_at("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 688133;
if (rt_truth(rt_cmp((*l_t), v_str_lit("filelines"), "=="))) {
g_hot_pos = 690185;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_filelines("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 692229;
if (rt_truth(rt_cmp((*l_t), v_str_lit("filelist"), "=="))) {
g_hot_pos = 694281;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_filelist("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 696325;
if (rt_truth(rt_cmp((*l_t), v_str_lit("filemkdir"), "=="))) {
g_hot_pos = 698377;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_filemkdir("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 700421;
if (rt_truth(rt_cmp((*l_t), v_str_lit("filesize"), "=="))) {
g_hot_pos = 702473;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_filesize("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 704517;
if (rt_truth(rt_cmp((*l_t), v_str_lit("filewritebytes"), "=="))) {
g_hot_pos = 706569;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_filewritebytes("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 708613;
if (rt_truth(rt_cmp((*l_t), v_str_lit("floor"), "=="))) {
g_hot_pos = 710665;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_floor("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 712709;
if (rt_truth(rt_cmp((*l_t), v_str_lit("input"), "=="))) {
g_hot_pos = 714761;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_input("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 716805;
if (rt_truth(rt_cmp((*l_t), v_str_lit("inputstr"), "=="))) {
g_hot_pos = 722953;
if (rt_truth(rt_cmp((*l_narg), v_int(0), "=="))) {
g_hot_pos = 725005;
{ Val _imp_rv = v_str_lit("rt_inputstr(v_str_lit(\"\"))"); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 727049;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_inputstr("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 729093;
if (rt_truth(rt_cmp((*l_t), v_str_lit("json_decode"), "=="))) {
g_hot_pos = 731145;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_json_decode("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 733189;
if (rt_truth(rt_cmp((*l_t), v_str_lit("json_encode"), "=="))) {
g_hot_pos = 735241;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_json_encode("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 737285;
if (rt_truth(rt_cmp((*l_t), v_str_lit("mem_get8"), "=="))) {
g_hot_pos = 739337;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_mem_get8("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 741381;
if (rt_truth(rt_cmp((*l_t), v_str_lit("ord"), "=="))) {
g_hot_pos = 743433;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_ord("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 745477;
if (rt_truth(rt_cmp((*l_t), v_str_lit("proc_kill"), "=="))) {
g_hot_pos = 747529;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_proc_kill("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 749573;
if (rt_truth(rt_cmp((*l_t), v_str_lit("proc_spawn"), "=="))) {
g_hot_pos = 751625;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_proc_spawn("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 753669;
if (rt_truth(rt_cmp((*l_t), v_str_lit("proc_wait"), "=="))) {
g_hot_pos = 755721;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_proc_wait("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 757765;
if (rt_truth(rt_cmp((*l_t), v_str_lit("regex_find"), "=="))) {
g_hot_pos = 759817;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_regex_find("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 761861;
if (rt_truth(rt_cmp((*l_t), v_str_lit("regex_match"), "=="))) {
g_hot_pos = 763913;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_regex_match("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 765957;
if (rt_truth(rt_cmp((*l_t), v_str_lit("regex_replace"), "=="))) {
g_hot_pos = 768009;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_regex_replace("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 770053;
if (rt_truth(rt_cmp((*l_t), v_str_lit("run_tasks"), "=="))) {
g_hot_pos = 772105;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_run_tasks("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 774149;
if (rt_truth(rt_cmp((*l_t), v_str_lit("shuffle"), "=="))) {
g_hot_pos = 776201;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_shuffle("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 778245;
if (rt_truth(rt_cmp((*l_t), v_str_lit("strend"), "=="))) {
g_hot_pos = 780297;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_strend("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 782341;
if (rt_truth(rt_cmp((*l_t), v_str_lit("strjoin"), "=="))) {
g_hot_pos = 784393;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_strjoin("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 786437;
if (rt_truth(rt_cmp((*l_t), v_str_lit("strlines"), "=="))) {
g_hot_pos = 788489;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_strlines("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 790533;
if (rt_truth(rt_cmp((*l_t), v_str_lit("strreplace"), "=="))) {
g_hot_pos = 792585;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_strreplace("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 794629;
if (rt_truth(rt_cmp((*l_t), v_str_lit("strstart"), "=="))) {
g_hot_pos = 796681;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_strstart("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 798725;
if (rt_truth(rt_cmp((*l_t), v_str_lit("task_status"), "=="))) {
g_hot_pos = 800777;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_task_status("), (*l_args)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 802821;
{ Val _imp_rv = v_str_lit(""); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_bi_expr(void *env, Val *args) { (void)env; (void)args; return c_bi_expr(args[0], args[1], args[2]); }
static Fn fob_c_bi_expr = {wrap_c_bi_expr, 0, 0, 3, "bi_expr"};
static Val c_var_ref(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_name = rt_box_new(p0);
g_hot_pos = 811013;
if (rt_truth(rt_and(g_ginfunc, rt_cmp(({ rt_trace_push("strfind", 396); Val _tr = c_strfind(rt_add(v_str_lit("|"), g_glocals), rt_add(rt_add(v_str_lit("|"), (*l_name)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), ">=")))) {
g_hot_pos = 813065;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("(*l_"), (*l_name)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 815109;
{ Val _imp_rv = rt_add(v_str_lit("g_"), (*l_name)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_var_ref(void *env, Val *args) { (void)env; (void)args; return c_var_ref(args[0]); }
static Fn fob_c_var_ref = {wrap_c_var_ref, 0, 0, 1, "var_ref"};
static Val c_list_at(Val p0, Val p1) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
Val *l_idx = rt_box_new(p1);
g_hot_pos = 823301;
Val *l_k = rt_box_new(v_int(0));
g_hot_pos = 825349;
Val *l_cur = rt_box_new(v_str_lit(""));
g_hot_pos = 827397;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 829445;
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
g_hot_pos = 831497;
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("|"), "=="))) {
g_hot_pos = 833549;
if (rt_truth(rt_cmp((*l_k), (*l_idx), "=="))) {
g_hot_pos = 835601;
{ Val _imp_rv = (*l_cur); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 837645;
(*l_k) = rt_add((*l_k), v_int(1));
g_hot_pos = 839693;
(*l_cur) = v_str_lit("");
}
else {
g_hot_pos = 843789;
(*l_cur) = rt_add((*l_cur), rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
}
g_hot_pos = 845833;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 847877;
{ Val _imp_rv = v_str_lit(""); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_list_at(void *env, Val *args) { (void)env; (void)args; return c_list_at(args[0], args[1]); }
static Fn fob_c_list_at = {wrap_c_list_at, 0, 0, 2, "list_at"};
static Val c_mi_nl_count(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
g_hot_pos = 868357;
Val *l_c = rt_box_new(v_int(0));
g_hot_pos = 870405;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 872453;
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
g_hot_pos = 874505;
if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("\n"), "=="))) {
g_hot_pos = 876557;
(*l_c) = rt_add((*l_c), v_int(1));
}
g_hot_pos = 878601;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 880645;
{ Val _imp_rv = (*l_c); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_nl_count(void *env, Val *args) { (void)env; (void)args; return c_mi_nl_count(args[0]); }
static Fn fob_c_mi_nl_count = {wrap_c_mi_nl_count, 0, 0, 1, "mi_nl_count"};
static Val c_mi_rtrim(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
g_hot_pos = 886789;
Val *l_e = rt_box_new(rt_len((*l_s)));
g_hot_pos = 888837;
while (rt_truth(rt_cmp((*l_e), v_int(0), ">"))) {
g_hot_pos = 890889;
Val *l_c = rt_box_new(rt_strcut((*l_s), rt_sub((*l_e), v_int(1)), (*l_e)));
g_hot_pos = 892937;
if (rt_truth(rt_or(rt_or(rt_cmp((*l_c), v_str_lit(" "), "=="), rt_cmp((*l_c), v_str_lit("\t"), "==")), rt_cmp((*l_c), v_str_lit("\r"), "==")))) {
g_hot_pos = 894989;
(*l_e) = rt_sub((*l_e), v_int(1));
}
else {
g_hot_pos = 899085;
break;
}
}
g_hot_pos = 901125;
{ Val _imp_rv = rt_strcut((*l_s), v_int(0), (*l_e)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_rtrim(void *env, Val *args) { (void)env; (void)args; return c_mi_rtrim(args[0]); }
static Fn fob_c_mi_rtrim = {wrap_c_mi_rtrim, 0, 0, 1, "mi_rtrim"};
static Val c_mi_has_brace_style(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
g_hot_pos = 907269;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 909317;
Val *l_n = rt_box_new(rt_len((*l_s)));
g_hot_pos = 911365;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_hot_pos = 913417;
Val *l_eol = rt_box_new((*l_i));
g_hot_pos = 915465;
while (rt_truth(rt_and(rt_cmp((*l_eol), (*l_n), "<"), rt_cmp(rt_strcut((*l_s), (*l_eol), rt_add((*l_eol), v_int(1))), v_str_lit("\n"), "!=")))) {
g_hot_pos = 917517;
(*l_eol) = rt_add((*l_eol), v_int(1));
}
g_hot_pos = 919561;
Val *l_line = rt_box_new(rt_strcut((*l_s), (*l_i), (*l_eol)));
g_hot_pos = 921609;
Val *l_t = rt_box_new(({ rt_trace_push("mi_rtrim", 451); Val _tr = c_mi_rtrim((*l_line)); rt_trace_pop(); _tr; }));
g_hot_pos = 923657;
if (rt_truth(rt_cmp(rt_len((*l_t)), v_int(0), ">"))) {
g_hot_pos = 925709;
if (rt_truth(rt_cmp(rt_strcut((*l_t), v_int(0), v_int(1)), v_str_lit("#"), "!="))) {
g_hot_pos = 927761;
if (rt_truth(rt_cmp(rt_strcut((*l_t), v_int(0), v_int(1)), v_str_lit("}"), "=="))) {
g_hot_pos = 929813;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 931857;
if (rt_truth(rt_cmp(rt_strcut((*l_t), rt_sub(rt_len((*l_t)), v_int(1)), rt_len((*l_t))), v_str_lit("{"), "=="))) {
g_hot_pos = 933909;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
}
}
g_hot_pos = 935945;
(*l_i) = rt_add((*l_eol), v_int(1));
}
g_hot_pos = 937989;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_has_brace_style(void *env, Val *args) { (void)env; (void)args; return c_mi_has_brace_style(args[0]); }
static Fn fob_c_mi_has_brace_style = {wrap_c_mi_has_brace_style, 0, 0, 1, "mi_has_brace_style"};
static Val c_mi_lead(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
g_hot_pos = 944133;
Val *l_p = rt_box_new(v_int(0));
g_hot_pos = 946181;
Val *l_n = rt_box_new(rt_len((*l_s)));
g_hot_pos = 948229;
while (rt_truth(rt_cmp((*l_p), (*l_n), "<"))) {
g_hot_pos = 950281;
Val *l_ch = rt_box_new(rt_strcut((*l_s), (*l_p), rt_add((*l_p), v_int(1))));
g_hot_pos = 952329;
if (rt_truth(rt_cmp((*l_ch), v_str_lit(" "), "=="))) {
g_hot_pos = 954381;
(*l_p) = rt_add((*l_p), v_int(1));
}
else {
g_hot_pos = 958477;
if (rt_truth(rt_cmp((*l_ch), v_str_lit("\t"), "=="))) {
g_hot_pos = 960529;
(*l_p) = rt_add((*l_p), v_int(4));
}
else {
g_hot_pos = 964625;
break;
}
}
}
g_hot_pos = 966661;
{ Val _imp_rv = (*l_p); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_lead(void *env, Val *args) { (void)env; (void)args; return c_mi_lead(args[0]); }
static Fn fob_c_mi_lead = {wrap_c_mi_lead, 0, 0, 1, "mi_lead"};
static Val c_mi_brace_to_indent(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
g_hot_pos = 972805;
if (rt_truth(rt_not(({ rt_trace_push("mi_has_brace_style", 476); Val _tr = c_mi_has_brace_style((*l_s)); rt_trace_pop(); _tr; })))) {
g_hot_pos = 974857;
{ Val _imp_rv = (*l_s); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 976901;
Val *l_out = rt_box_new(v_str_lit(""));
g_hot_pos = 978949;
Val *l_depth = rt_box_new(v_int(0));
g_hot_pos = 980997;
Val *l_lits = rt_box_new(v_int(0));
g_hot_pos = 983045;
Val *l_lno = rt_box_new(v_int(0));
g_hot_pos = 985093;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 987141;
Val *l_n = rt_box_new(rt_len((*l_s)));
g_hot_pos = 989189;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_hot_pos = 991241;
(*l_lno) = rt_add((*l_lno), v_int(1));
g_hot_pos = 993289;
Val *l_eol = rt_box_new((*l_i));
g_hot_pos = 995337;
while (rt_truth(rt_and(rt_cmp((*l_eol), (*l_n), "<"), rt_cmp(rt_strcut((*l_s), (*l_eol), rt_add((*l_eol), v_int(1))), v_str_lit("\n"), "!=")))) {
g_hot_pos = 997389;
(*l_eol) = rt_add((*l_eol), v_int(1));
}
g_hot_pos = 999433;
Val *l_line = rt_box_new(rt_strcut((*l_s), (*l_i), (*l_eol)));
g_hot_pos = 1001481;
Val *l_lead = rt_box_new(({ rt_trace_push("mi_lead", 491); Val _tr = c_mi_lead((*l_line)); rt_trace_pop(); _tr; }));
g_hot_pos = 1005577;
Val *l_body = rt_box_new(({ rt_trace_push("mi_rtrim", 493); Val _tr = c_mi_rtrim(rt_strcut((*l_line), (*l_lead), rt_len((*l_line)))); rt_trace_pop(); _tr; }));
g_hot_pos = 1009673;
Val *l_closes = rt_box_new(v_int(0));
g_hot_pos = 1011721;
Val *l_p = rt_box_new(v_int(0));
g_hot_pos = 1013769;
while (rt_truth(rt_cmp((*l_p), rt_len((*l_body)), "<"))) {
g_hot_pos = 1015821;
Val *l_ch = rt_box_new(rt_strcut((*l_body), (*l_p), rt_add((*l_p), v_int(1))));
g_hot_pos = 1017869;
if (rt_truth(rt_cmp((*l_ch), v_str_lit("}"), "=="))) {
g_hot_pos = 1019921;
(*l_closes) = rt_add((*l_closes), v_int(1));
g_hot_pos = 1021969;
(*l_p) = rt_add((*l_p), v_int(1));
}
else {
g_hot_pos = 1026065;
break;
}
}
g_hot_pos = 1028105;
Val *l_d = rt_box_new(v_int(0));
g_hot_pos = 1030153;
Val *l_removed = rt_box_new(v_int(0));
g_hot_pos = 1036297;
if (rt_truth(rt_and(rt_cmp((*l_lits), v_int(0), ">"), rt_cmp((*l_closes), v_int(0), ">")))) {
g_hot_pos = 1038349;
(*l_lits) = rt_sub((*l_lits), v_int(1));
g_hot_pos = 1040397;
(*l_removed) = v_int(0);
}
else {
g_hot_pos = 1044493;
while (rt_truth(rt_and(rt_cmp((*l_d), (*l_closes), "<"), rt_cmp((*l_depth), v_int(0), ">")))) {
g_hot_pos = 1046545;
(*l_depth) = rt_sub((*l_depth), v_int(1));
g_hot_pos = 1048593;
(*l_removed) = rt_add((*l_removed), v_int(1));
g_hot_pos = 1050641;
(*l_d) = rt_add((*l_d), v_int(1));
}
}
g_hot_pos = 1054729;
(*l_body) = ({ rt_trace_push("mi_rtrim", 518); Val _tr = c_mi_rtrim(rt_strcut((*l_body), (*l_removed), rt_len((*l_body)))); rt_trace_pop(); _tr; });
g_hot_pos = 1060873;
Val *l_bl = rt_box_new(({ rt_trace_push("mi_lead", 519); Val _tr = c_mi_lead((*l_body)); rt_trace_pop(); _tr; }));
g_hot_pos = 1062921;
if (rt_truth(rt_cmp((*l_bl), v_int(0), ">"))) {
g_hot_pos = 1064973;
(*l_body) = ({ rt_trace_push("mi_rtrim", 524); Val _tr = c_mi_rtrim(rt_strcut((*l_body), (*l_bl), rt_len((*l_body)))); rt_trace_pop(); _tr; });
}
g_hot_pos = 1073161;
Val *l_total = rt_box_new(rt_add((*l_lead), rt_mul(v_int(4), (*l_depth))));
g_hot_pos = 1075209;
Val *l_opens = rt_box_new(v_int(0));
g_hot_pos = 1077257;
if (rt_truth(rt_cmp(rt_len((*l_body)), v_int(0), ">"))) {
g_hot_pos = 1079309;
if (rt_truth(rt_cmp(rt_strcut((*l_body), rt_sub(rt_len((*l_body)), v_int(1)), rt_len((*l_body))), v_str_lit("{"), "=="))) {
g_hot_pos = 1085457;
Val *l_wend = rt_box_new(({ rt_trace_push("strfind", 531); Val _tr = c_strfind((*l_body), v_str_lit(" ")); rt_trace_pop(); _tr; }));
g_hot_pos = 1087505;
Val *l_w0 = rt_box_new((*l_body));
g_hot_pos = 1089553;
if (rt_truth(rt_cmp((*l_wend), v_int(0), ">="))) {
g_hot_pos = 1091605;
(*l_w0) = rt_strcut((*l_body), v_int(0), (*l_wend));
}
g_hot_pos = 1093649;
Val *l_is_block = rt_box_new(v_bool(0));
g_hot_pos = 1095697;
if (rt_truth(rt_or(rt_or(rt_or(rt_cmp((*l_w0), v_str_lit("if"), "=="), rt_cmp((*l_w0), v_str_lit("else"), "==")), rt_cmp((*l_w0), v_str_lit("elif"), "==")), rt_cmp((*l_w0), v_str_lit("while"), "==")))) {
g_hot_pos = 1097749;
(*l_is_block) = v_bool(1);
}
g_hot_pos = 1099793;
if (rt_truth(rt_or(rt_or(rt_or(rt_cmp((*l_w0), v_str_lit("for"), "=="), rt_cmp((*l_w0), v_str_lit("def"), "==")), rt_cmp((*l_w0), v_str_lit("class"), "==")), rt_cmp((*l_w0), v_str_lit("switch"), "==")))) {
g_hot_pos = 1101845;
(*l_is_block) = v_bool(1);
}
g_hot_pos = 1103889;
if (rt_truth(rt_or(rt_or(rt_or(rt_cmp((*l_w0), v_str_lit("try"), "=="), rt_cmp((*l_w0), v_str_lit("catch"), "==")), rt_cmp((*l_w0), v_str_lit("finally"), "==")), rt_cmp((*l_body), v_str_lit("{"), "==")))) {
g_hot_pos = 1105941;
(*l_is_block) = v_bool(1);
}
g_hot_pos = 1107985;
if (rt_truth((*l_is_block))) {
g_hot_pos = 1110037;
(*l_body) = ({ rt_trace_push("mi_rtrim", 543); Val _tr = c_mi_rtrim(rt_strcut((*l_body), v_int(0), rt_sub(rt_len((*l_body)), v_int(1)))); rt_trace_pop(); _tr; });
g_hot_pos = 1112085;
(*l_opens) = v_int(1);
}
else {
g_hot_pos = 1116181;
(*l_lits) = rt_add((*l_lits), v_int(1));
}
}
}
g_hot_pos = 1118217;
Val *l_ind = rt_box_new(v_str_lit(""));
g_hot_pos = 1120265;
Val *l_k = rt_box_new(v_int(0));
g_hot_pos = 1122313;
while (rt_truth(rt_cmp((*l_k), (*l_total), "<"))) {
g_hot_pos = 1124365;
(*l_ind) = rt_add((*l_ind), v_str_lit(" "));
g_hot_pos = 1126413;
(*l_k) = rt_add((*l_k), v_int(1));
}
g_hot_pos = 1128457;
if (rt_truth(rt_cmp(rt_len((*l_body)), v_int(0), ">"))) {
g_hot_pos = 1130509;
(*l_out) = rt_add(rt_add(rt_add((*l_out), (*l_ind)), (*l_body)), v_str_lit("\n"));
g_hot_pos = 1136653;
if (rt_truth(rt_cmp(rt_mul(v_int(4), (*l_depth)), v_int(0), ">"))) {
g_hot_pos = 1138705;
g_gcbias = rt_add(rt_add(rt_add(rt_add(g_gcbias, rt_tostr((*l_lno))), v_str_lit("|")), rt_tostr(rt_mul(v_int(4), (*l_depth)))), v_str_lit(";"));
}
}
else {
g_hot_pos = 1142797;
(*l_out) = rt_add((*l_out), v_str_lit("\n"));
}
g_hot_pos = 1144841;
(*l_depth) = rt_add((*l_depth), (*l_opens));
g_hot_pos = 1146889;
(*l_i) = rt_add((*l_eol), v_int(1));
}
g_hot_pos = 1148933;
{ Val _imp_rv = (*l_out); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_brace_to_indent(void *env, Val *args) { (void)env; (void)args; return c_mi_brace_to_indent(args[0]); }
static Fn fob_c_mi_brace_to_indent = {wrap_c_mi_brace_to_indent, 0, 0, 1, "mi_brace_to_indent"};
static Val c_scan() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 1159173;
if (rt_truth(g_gded_pending)) {
g_hot_pos = 1161225;
({ rt_trace_push("pop_ind", 568); Val _tr = c_pop_ind(); rt_trace_pop(); _tr; });
g_hot_pos = 1163273;
g_gtype = v_int(7);
g_hot_pos = 1165321;
g_gtok = v_str_lit("");
g_hot_pos = 1167369;
g_gprev_nl = v_bool(0);
g_hot_pos = 1169417;
if (rt_truth(rt_cmp(g_gded_target, ({ rt_trace_push("top_ind", 572); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }), "<"))) {
g_hot_pos = 1171469;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1173513;
g_gded_pending = v_bool(0);
g_hot_pos = 1175561;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1179653;
if (rt_truth(g_gprev_nl)) {
g_hot_pos = 1181705;
Val *l_n0 = rt_box_new(rt_len(g_gsrc));
g_hot_pos = 1185801;
Val *l_more = rt_box_new(v_bool(1));
g_hot_pos = 1187849;
while (rt_truth(rt_and(rt_cmp(g_gpos, (*l_n0), "<"), (*l_more)))) {
g_hot_pos = 1189901;
Val *l_c0 = rt_box_new(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))));
g_hot_pos = 1191949;
if (rt_truth(rt_or(rt_cmp((*l_c0), v_str_lit("\n"), "=="), rt_cmp((*l_c0), v_str_lit("\r"), "==")))) {
g_hot_pos = 1194001;
g_gpos = rt_add(g_gpos, v_int(1));
}
else {
g_hot_pos = 1198097;
(*l_more) = v_bool(0);
}
}
g_hot_pos = 1202185;
Val *l_ind = rt_box_new(v_int(0));
g_hot_pos = 1204233;
while (rt_truth(rt_cmp(g_gpos, (*l_n0), "<"))) {
g_hot_pos = 1206285;
Val *l_c1 = rt_box_new(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))));
g_hot_pos = 1208333;
if (rt_truth(rt_cmp((*l_c1), v_str_lit(" "), "=="))) {
g_hot_pos = 1210385;
(*l_ind) = rt_add((*l_ind), v_int(1));
g_hot_pos = 1212433;
g_gpos = rt_add(g_gpos, v_int(1));
}
else {
g_hot_pos = 1216529;
if (rt_truth(rt_cmp((*l_c1), v_str_lit("\t"), "=="))) {
g_hot_pos = 1218581;
(*l_ind) = rt_add((*l_ind), v_int(4));
g_hot_pos = 1220629;
g_gpos = rt_add(g_gpos, v_int(1));
}
else {
g_hot_pos = 1224725;
break;
}
}
}
g_hot_pos = 1226761;
if (rt_truth(rt_cmp(g_gpos, (*l_n0), ">="))) {
g_hot_pos = 1228813;
g_gtype = v_int(5);
g_hot_pos = 1230861;
g_gtok = v_str_lit("");
g_hot_pos = 1232909;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1234953;
Val *l_c2 = rt_box_new(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))));
g_hot_pos = 1237001;
if (rt_truth(rt_cmp((*l_c2), v_str_lit("#"), "=="))) {
g_hot_pos = 1241101;
while (rt_truth(rt_and(rt_cmp(g_gpos, (*l_n0), "<"), rt_cmp(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))), v_str_lit("\n"), "!=")))) {
g_hot_pos = 1243153;
g_gpos = rt_add(g_gpos, v_int(1));
}
g_hot_pos = 1245197;
({ rt_trace_push("scan", 609); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1247245;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1249289;
if (rt_truth(rt_and(rt_and(rt_cmp((*l_c2), v_str_lit("/"), "=="), rt_cmp(rt_add(g_gpos, v_int(1)), (*l_n0), "<")), rt_cmp(rt_strcut(g_gsrc, rt_add(g_gpos, v_int(1)), rt_add(g_gpos, v_int(2))), v_str_lit("/"), "==")))) {
g_hot_pos = 1253389;
while (rt_truth(rt_and(rt_cmp(g_gpos, (*l_n0), "<"), rt_cmp(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))), v_str_lit("\n"), "!=")))) {
g_hot_pos = 1255441;
g_gpos = rt_add(g_gpos, v_int(1));
}
g_hot_pos = 1257485;
({ rt_trace_push("scan", 615); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1259533;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1263625;
if (rt_truth(rt_cmp((*l_ind), ({ rt_trace_push("top_ind", 618); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }), ">"))) {
g_hot_pos = 1265677;
({ rt_trace_push("push_ind", 619); Val _tr = c_push_ind((*l_ind)); rt_trace_pop(); _tr; });
g_hot_pos = 1267725;
g_gtype = v_int(6);
g_hot_pos = 1269773;
g_gtok = v_str_lit("");
g_hot_pos = 1271821;
g_gprev_nl = v_bool(0);
g_hot_pos = 1273869;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1275913;
if (rt_truth(rt_cmp((*l_ind), ({ rt_trace_push("top_ind", 624); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }), "<"))) {
g_hot_pos = 1277965;
({ rt_trace_push("pop_ind", 625); Val _tr = c_pop_ind(); rt_trace_pop(); _tr; });
g_hot_pos = 1280013;
g_gtype = v_int(7);
g_hot_pos = 1282061;
g_gtok = v_str_lit("");
g_hot_pos = 1284109;
g_gprev_nl = v_bool(0);
g_hot_pos = 1286157;
if (rt_truth(rt_cmp((*l_ind), ({ rt_trace_push("top_ind", 629); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }), "<"))) {
g_hot_pos = 1288209;
g_gded_pending = v_bool(1);
g_hot_pos = 1290257;
g_gded_target = (*l_ind);
}
g_hot_pos = 1292301;
rt_leave_fn();
return v_null();
}
}
g_hot_pos = 1298437;
Val *l_n = rt_box_new(rt_len(g_gsrc));
g_hot_pos = 1300485;
while (rt_truth(rt_cmp(g_gpos, (*l_n), "<"))) {
g_hot_pos = 1302537;
Val *l_c = rt_box_new(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))));
g_hot_pos = 1304585;
if (rt_truth(rt_or(rt_cmp((*l_c), v_str_lit(" "), "=="), rt_cmp((*l_c), v_str_lit("\t"), "==")))) {
g_hot_pos = 1306637;
g_gpos = rt_add(g_gpos, v_int(1));
}
else {
g_hot_pos = 1310733;
if (rt_truth(rt_or(rt_cmp((*l_c), v_str_lit("\n"), "=="), rt_cmp((*l_c), v_str_lit("\r"), "==")))) {
g_hot_pos = 1312785;
g_gpos = rt_add(g_gpos, v_int(1));
g_hot_pos = 1314833;
g_gprev_nl = v_bool(1);
g_hot_pos = 1316881;
({ rt_trace_push("scan", 644); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1318929;
rt_leave_fn();
return v_null();
}
else {
g_hot_pos = 1323025;
break;
}
}
}
g_hot_pos = 1325061;
if (rt_truth(rt_cmp(g_gpos, (*l_n), ">="))) {
g_hot_pos = 1327113;
g_gtype = v_int(5);
g_hot_pos = 1329161;
g_gtok = v_str_lit("");
g_hot_pos = 1331209;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1333253;
g_gprev_nl = v_bool(0);
g_hot_pos = 1335301;
g_gtstart = g_gpos;
g_hot_pos = 1337349;
Val *l_c = rt_box_new(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))));
g_hot_pos = 1339397;
if (rt_truth(rt_cmp((*l_c), v_str_lit("#"), "=="))) {
g_hot_pos = 1341449;
while (rt_truth(rt_and(rt_cmp(g_gpos, (*l_n), "<"), rt_cmp(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))), v_str_lit("\n"), "!=")))) {
g_hot_pos = 1343501;
g_gpos = rt_add(g_gpos, v_int(1));
}
g_hot_pos = 1345545;
({ rt_trace_push("scan", 658); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1347593;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1349637;
if (rt_truth(rt_and(rt_and(rt_cmp((*l_c), v_str_lit("/"), "=="), rt_cmp(rt_add(g_gpos, v_int(1)), (*l_n), "<")), rt_cmp(rt_strcut(g_gsrc, rt_add(g_gpos, v_int(1)), rt_add(g_gpos, v_int(2))), v_str_lit("/"), "==")))) {
g_hot_pos = 1351689;
while (rt_truth(rt_and(rt_cmp(g_gpos, (*l_n), "<"), rt_cmp(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))), v_str_lit("\n"), "!=")))) {
g_hot_pos = 1353741;
g_gpos = rt_add(g_gpos, v_int(1));
}
g_hot_pos = 1355785;
({ rt_trace_push("scan", 663); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1357833;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1359877;
if (rt_truth(({ rt_trace_push("is_digit", 665); Val _tr = c_is_digit((*l_c)); rt_trace_pop(); _tr; }))) {
g_hot_pos = 1361929;
Val *l_st = rt_box_new(g_gpos);
g_hot_pos = 1363977;
while (rt_truth(rt_cmp(g_gpos, (*l_n), "<"))) {
g_hot_pos = 1366029;
Val *l_d = rt_box_new(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))));
g_hot_pos = 1368077;
if (rt_truth(rt_or(({ rt_trace_push("is_digit", 668); Val _tr = c_is_digit((*l_d)); rt_trace_pop(); _tr; }), rt_cmp((*l_d), v_str_lit("."), "==")))) {
g_hot_pos = 1370129;
g_gpos = rt_add(g_gpos, v_int(1));
}
else {
g_hot_pos = 1374225;
break;
}
}
g_hot_pos = 1376265;
g_gtok = rt_strcut(g_gsrc, (*l_st), g_gpos);
g_hot_pos = 1378313;
g_gtype = v_int(2);
g_hot_pos = 1380361;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1382405;
if (rt_truth(({ rt_trace_push("is_alpha", 676); Val _tr = c_is_alpha((*l_c)); rt_trace_pop(); _tr; }))) {
g_hot_pos = 1384457;
Val *l_st = rt_box_new(g_gpos);
g_hot_pos = 1386505;
while (rt_truth(rt_cmp(g_gpos, (*l_n), "<"))) {
g_hot_pos = 1388557;
Val *l_d = rt_box_new(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))));
g_hot_pos = 1390605;
if (rt_truth(rt_or(({ rt_trace_push("is_alpha", 679); Val _tr = c_is_alpha((*l_d)); rt_trace_pop(); _tr; }), ({ rt_trace_push("is_digit", 680); Val _tr = c_is_digit((*l_d)); rt_trace_pop(); _tr; })))) {
g_hot_pos = 1392657;
g_gpos = rt_add(g_gpos, v_int(1));
}
else {
g_hot_pos = 1396753;
break;
}
}
g_hot_pos = 1398793;
g_gtok = rt_strcut(g_gsrc, (*l_st), g_gpos);
g_hot_pos = 1400841;
g_gtype = v_int(1);
g_hot_pos = 1402889;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1404933;
if (rt_truth(rt_or(rt_cmp((*l_c), v_str_lit("\""), "=="), rt_cmp((*l_c), v_str_lit("'"), "==")))) {
g_hot_pos = 1406985;
Val *l_q = rt_box_new((*l_c));
g_hot_pos = 1409033;
Val *l_st = rt_box_new(g_gpos);
g_hot_pos = 1411081;
g_gpos = rt_add(g_gpos, v_int(1));
g_hot_pos = 1413129;
while (rt_truth(rt_cmp(g_gpos, (*l_n), "<"))) {
g_hot_pos = 1415181;
Val *l_d = rt_box_new(rt_strcut(g_gsrc, g_gpos, rt_add(g_gpos, v_int(1))));
g_hot_pos = 1417229;
if (rt_truth(rt_cmp((*l_d), v_str_lit("\\"), "=="))) {
g_hot_pos = 1419281;
g_gpos = rt_add(g_gpos, v_int(2));
}
else {
g_hot_pos = 1423377;
if (rt_truth(rt_cmp((*l_d), (*l_q), "=="))) {
g_hot_pos = 1425429;
g_gpos = rt_add(g_gpos, v_int(1));
g_hot_pos = 1427477;
break;
}
g_hot_pos = 1429521;
g_gpos = rt_add(g_gpos, v_int(1));
}
}
g_hot_pos = 1431561;
g_gtok = rt_strcut(g_gsrc, (*l_st), g_gpos);
g_hot_pos = 1433609;
g_gtype = v_int(3);
g_hot_pos = 1435657;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1439749;
Val *l_nx = rt_box_new(rt_add(g_gpos, v_int(1)));
g_hot_pos = 1441797;
if (rt_truth(rt_and(rt_and(rt_cmp((*l_c), v_str_lit("="), "=="), rt_cmp((*l_nx), (*l_n), "<")), rt_cmp(rt_strcut(g_gsrc, (*l_nx), rt_add((*l_nx), v_int(1))), v_str_lit("="), "==")))) {
g_hot_pos = 1443849;
g_gtok = v_str_lit("==");
g_hot_pos = 1445897;
g_gtype = v_int(4);
g_hot_pos = 1447945;
g_gpos = rt_add(g_gpos, v_int(2));
g_hot_pos = 1449993;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1452037;
if (rt_truth(rt_and(rt_and(rt_cmp((*l_c), v_str_lit("!"), "=="), rt_cmp((*l_nx), (*l_n), "<")), rt_cmp(rt_strcut(g_gsrc, (*l_nx), rt_add((*l_nx), v_int(1))), v_str_lit("="), "==")))) {
g_hot_pos = 1454089;
g_gtok = v_str_lit("!=");
g_hot_pos = 1456137;
g_gtype = v_int(4);
g_hot_pos = 1458185;
g_gpos = rt_add(g_gpos, v_int(2));
g_hot_pos = 1460233;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1462277;
if (rt_truth(rt_and(rt_and(rt_cmp((*l_c), v_str_lit("<"), "=="), rt_cmp((*l_nx), (*l_n), "<")), rt_cmp(rt_strcut(g_gsrc, (*l_nx), rt_add((*l_nx), v_int(1))), v_str_lit("="), "==")))) {
g_hot_pos = 1464329;
g_gtok = v_str_lit("<=");
g_hot_pos = 1466377;
g_gtype = v_int(4);
g_hot_pos = 1468425;
g_gpos = rt_add(g_gpos, v_int(2));
g_hot_pos = 1470473;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1472517;
if (rt_truth(rt_and(rt_and(rt_cmp((*l_c), v_str_lit(">"), "=="), rt_cmp((*l_nx), (*l_n), "<")), rt_cmp(rt_strcut(g_gsrc, (*l_nx), rt_add((*l_nx), v_int(1))), v_str_lit("="), "==")))) {
g_hot_pos = 1474569;
g_gtok = v_str_lit(">=");
g_hot_pos = 1476617;
g_gtype = v_int(4);
g_hot_pos = 1478665;
g_gpos = rt_add(g_gpos, v_int(2));
g_hot_pos = 1480713;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1484805;
if (rt_truth(rt_and(rt_and(rt_cmp((*l_c), v_str_lit("|"), "=="), rt_cmp((*l_nx), (*l_n), "<")), rt_cmp(rt_strcut(g_gsrc, (*l_nx), rt_add((*l_nx), v_int(1))), v_str_lit("|"), "==")))) {
g_hot_pos = 1486857;
g_gtok = v_str_lit("or");
g_hot_pos = 1488905;
g_gtype = v_int(4);
g_hot_pos = 1490953;
g_gpos = rt_add(g_gpos, v_int(2));
g_hot_pos = 1493001;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1495045;
if (rt_truth(rt_and(rt_and(rt_cmp((*l_c), v_str_lit("&"), "=="), rt_cmp((*l_nx), (*l_n), "<")), rt_cmp(rt_strcut(g_gsrc, (*l_nx), rt_add((*l_nx), v_int(1))), v_str_lit("&"), "==")))) {
g_hot_pos = 1497097;
g_gtok = v_str_lit("and");
g_hot_pos = 1499145;
g_gtype = v_int(4);
g_hot_pos = 1501193;
g_gpos = rt_add(g_gpos, v_int(2));
g_hot_pos = 1503241;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1507333;
if (rt_truth(rt_and(rt_cmp((*l_nx), (*l_n), "<"), rt_cmp(rt_strcut(g_gsrc, (*l_nx), rt_add((*l_nx), v_int(1))), v_str_lit("="), "==")))) {
g_hot_pos = 1509385;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_cmp((*l_c), v_str_lit("+"), "=="), rt_cmp((*l_c), v_str_lit("-"), "==")), rt_cmp((*l_c), v_str_lit("*"), "==")), rt_cmp((*l_c), v_str_lit("/"), "==")), rt_cmp((*l_c), v_str_lit("%"), "==")))) {
g_hot_pos = 1511437;
g_gtok = rt_add((*l_c), v_str_lit("="));
g_hot_pos = 1513485;
g_gtype = v_int(4);
g_hot_pos = 1515533;
g_gpos = rt_add(g_gpos, v_int(2));
g_hot_pos = 1517581;
rt_leave_fn();
return v_null();
}
}
g_hot_pos = 1521669;
if (rt_truth(rt_and(rt_and(rt_cmp((*l_c), v_str_lit("-"), "=="), rt_cmp((*l_nx), (*l_n), "<")), rt_cmp(rt_strcut(g_gsrc, (*l_nx), rt_add((*l_nx), v_int(1))), v_str_lit(">"), "==")))) {
g_hot_pos = 1523721;
g_gtok = v_str_lit("->");
g_hot_pos = 1525769;
g_gtype = v_int(4);
g_hot_pos = 1527817;
g_gpos = rt_add(g_gpos, v_int(2));
g_hot_pos = 1529865;
rt_leave_fn();
return v_null();
}
g_hot_pos = 1531909;
g_gtok = (*l_c);
g_hot_pos = 1533957;
g_gtype = v_int(4);
g_hot_pos = 1536005;
g_gpos = rt_add(g_gpos, v_int(1));
g_hot_pos = 1538053;
rt_leave_fn();
return v_null();
rt_leave_fn(); return v_null();
}
static Val wrap_c_scan(void *env, Val *args) { (void)env; (void)args; return c_scan(); }
static Fn fob_c_scan = {wrap_c_scan, 0, 0, 0, "scan"};
static Val c_expect_op(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_op = rt_box_new(p0);
g_hot_pos = 1544197;
if (rt_truth(rt_cmp(g_gtok, (*l_op), "!="))) {
g_hot_pos = 1546249;
{
Val _p1_0 = g_gname;
Val _p1_1 = v_str_lit(": 第");
Val _p1_2 = ({ rt_trace_push("mi_line_at", 755); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p1_3 = v_str_lit("行: 期望 ");
Val _p1_4 = (*l_op);
Val _p1_5 = v_str_lit(" 实际 ");
Val _p1_6 = g_gtok;
rt_print_val(_p1_0); rt_print_sep(); rt_print_val(_p1_1); rt_print_sep(); rt_print_val(_p1_2); rt_print_sep(); rt_print_val(_p1_3); rt_print_sep(); rt_print_val(_p1_4); rt_print_sep(); rt_print_val(_p1_5); rt_print_sep(); rt_print_val(_p1_6); rt_print_nl();
}
g_hot_pos = 1548297;
g_gfail = v_bool(1);
}
g_hot_pos = 1550341;
({ rt_trace_push("scan", 759); Val _tr = c_scan(); rt_trace_pop(); _tr; });
rt_leave_fn(); return v_null();
}
static Val wrap_c_expect_op(void *env, Val *args) { (void)env; (void)args; return c_expect_op(args[0]); }
static Fn fob_c_expect_op = {wrap_c_expect_op, 0, 0, 1, "expect_op"};
static Val c_mi_skip_angle() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 1558533;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("<"), "=="))) {
g_hot_pos = 1560585;
({ rt_trace_push("scan", 763); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1562633;
Val *l_dep = rt_box_new(v_int(1));
g_hot_pos = 1564681;
while (rt_truth(rt_and(rt_cmp((*l_dep), v_int(0), ">"), rt_cmp(g_gtype, v_int(5), "!=")))) {
g_hot_pos = 1566733;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("<"), "=="))) {
g_hot_pos = 1568785;
(*l_dep) = rt_add((*l_dep), v_int(1));
}
g_hot_pos = 1570829;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(">"), "=="))) {
g_hot_pos = 1572881;
(*l_dep) = rt_sub((*l_dep), v_int(1));
}
g_hot_pos = 1574925;
({ rt_trace_push("scan", 770); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 1576969;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_skip_angle(void *env, Val *args) { (void)env; (void)args; return c_mi_skip_angle(); }
static Fn fob_c_mi_skip_angle = {wrap_c_mi_skip_angle, 0, 0, 0, "mi_skip_angle"};
static Val c_mi_skip_annot() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 1585157;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
g_hot_pos = 1587209;
({ rt_trace_push("scan", 776); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1589257;
while (rt_truth(rt_and(rt_and(rt_and(rt_and(rt_and(rt_and(rt_cmp(g_gtype, v_int(5), "!="), rt_cmp(g_gtype, v_int(6), "!=")), rt_cmp(g_gtype, v_int(7), "!=")), rt_cmp(g_gtok, v_str_lit(","), "!=")), rt_cmp(g_gtok, v_str_lit(")"), "!=")), rt_cmp(g_gtok, v_str_lit("{"), "!=")), rt_cmp(g_gtok, v_str_lit("->"), "!=")))) {
g_hot_pos = 1591309;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("<"), "=="))) {
g_hot_pos = 1593361;
({ rt_trace_push("mi_skip_angle", 779); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 1597457;
({ rt_trace_push("scan", 781); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 1599497;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_skip_annot(void *env, Val *args) { (void)env; (void)args; return c_mi_skip_annot(); }
static Fn fob_c_mi_skip_annot = {wrap_c_mi_skip_annot, 0, 0, 0, "mi_skip_annot"};
static Val c_mi_skip_ret() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 1607685;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("->"), "=="))) {
g_hot_pos = 1609737;
({ rt_trace_push("scan", 787); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1611785;
while (rt_truth(rt_and(rt_and(rt_and(rt_cmp(g_gtype, v_int(5), "!="), rt_cmp(g_gtype, v_int(6), "!=")), rt_cmp(g_gtype, v_int(7), "!=")), rt_cmp(g_gtok, v_str_lit("{"), "!=")))) {
g_hot_pos = 1613837;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("<"), "=="))) {
g_hot_pos = 1615889;
({ rt_trace_push("mi_skip_angle", 790); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 1619985;
({ rt_trace_push("scan", 792); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 1622025;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_skip_ret(void *env, Val *args) { (void)env; (void)args; return c_mi_skip_ret(); }
static Fn fob_c_mi_skip_ret = {wrap_c_mi_skip_ret, 0, 0, 0, "mi_skip_ret"};
static Val c_esc_str(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
g_hot_pos = 1634309;
Val *l_n = rt_box_new(rt_len((*l_s)));
g_hot_pos = 1636357;
Val *l_inner = rt_box_new(rt_strcut((*l_s), v_int(1), rt_sub((*l_n), v_int(1))));
g_hot_pos = 1638405;
Val *l_out = rt_box_new(v_str_lit(""));
g_hot_pos = 1640453;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 1642501;
while (rt_truth(rt_cmp((*l_i), rt_len((*l_inner)), "<"))) {
g_hot_pos = 1644553;
Val *l_c = rt_box_new(rt_strcut((*l_inner), (*l_i), rt_add((*l_i), v_int(1))));
g_hot_pos = 1646601;
if (rt_truth(rt_cmp((*l_c), v_str_lit("\\"), "=="))) {
g_hot_pos = 1648653;
if (rt_truth(rt_cmp(rt_add((*l_i), v_int(1)), rt_len((*l_inner)), "<"))) {
g_hot_pos = 1650705;
Val *l_nxt = rt_box_new(rt_strcut((*l_inner), rt_add((*l_i), v_int(1)), rt_add((*l_i), v_int(2))));
g_hot_pos = 1652753;
(*l_out) = rt_add(rt_add((*l_out), v_str_lit("\\")), (*l_nxt));
g_hot_pos = 1654801;
(*l_i) = rt_add((*l_i), v_int(2));
}
else {
g_hot_pos = 1658897;
(*l_out) = rt_add((*l_out), v_str_lit("\\\\"));
g_hot_pos = 1660945;
(*l_i) = rt_add((*l_i), v_int(1));
}
}
else {
g_hot_pos = 1665037;
if (rt_truth(rt_cmp((*l_c), v_str_lit("\""), "=="))) {
g_hot_pos = 1667089;
(*l_out) = rt_add((*l_out), v_str_lit("\\\""));
}
else {
g_hot_pos = 1671185;
(*l_out) = rt_add((*l_out), (*l_c));
}
g_hot_pos = 1673229;
(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_hot_pos = 1675269;
{ Val _imp_rv = (*l_out); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_esc_str(void *env, Val *args) { (void)env; (void)args; return c_esc_str(args[0]); }
static Fn fob_c_esc_str = {wrap_c_esc_str, 0, 0, 1, "esc_str"};
static Val c_mi_skip_layout() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 1689605;
while (rt_truth(rt_or(rt_cmp(g_gtype, v_int(6), "=="), rt_cmp(g_gtype, v_int(7), "==")))) {
g_hot_pos = 1691657;
({ rt_trace_push("scan", 832); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_skip_layout(void *env, Val *args) { (void)env; (void)args; return c_mi_skip_layout(); }
static Fn fob_c_mi_skip_layout = {wrap_c_mi_skip_layout, 0, 0, 0, "mi_skip_layout"};
static Val c_parse_postfix_chain(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_base = rt_box_new(p0);
g_hot_pos = 1708037;
while (rt_truth(rt_or(rt_cmp(g_gtok, v_str_lit("."), "=="), rt_cmp(g_gtok, v_str_lit("["), "==")))) {
g_hot_pos = 1710089;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("."), "=="))) {
g_hot_pos = 1712141;
({ rt_trace_push("scan", 837); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1714189;
Val *l_mname = rt_box_new(g_gtok);
g_hot_pos = 1716237;
({ rt_trace_push("scan", 839); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1718285;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
g_hot_pos = 1720337;
({ rt_trace_push("scan", 841); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1722385;
Val *l_margs = rt_box_new(v_str_lit(""));
g_hot_pos = 1724433;
Val *l_mn = rt_box_new(v_int(0));
g_hot_pos = 1726481;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
g_hot_pos = 1728533;
while (rt_truth(v_int(1))) {
g_hot_pos = 1730585;
if (rt_truth(rt_cmp((*l_mn), v_int(0), ">"))) {
g_hot_pos = 1732637;
(*l_margs) = rt_add((*l_margs), v_str_lit(", "));
}
g_hot_pos = 1734681;
(*l_margs) = rt_add((*l_margs), ({ rt_trace_push("parse_expr", 848); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 1736729;
(*l_mn) = rt_add((*l_mn), v_int(1));
g_hot_pos = 1738777;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 1740829;
({ rt_trace_push("scan", 851); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 1744925;
break;
}
}
}
g_hot_pos = 1746961;
({ rt_trace_push("expect_op", 854); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 1749009;
g_gassign_kind = v_str_lit("");
g_hot_pos = 1751057;
if (rt_truth(g_gsuper_pending)) {
g_hot_pos = 1753109;
if (rt_truth(rt_cmp((*l_mn), v_int(0), ">"))) {
g_hot_pos = 1755161;
g_gargseq = rt_add(g_gargseq, v_int(1));
g_hot_pos = 1757209;
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val _ia"), rt_tostr(g_gargseq)), v_str_lit("[")), rt_tostr((*l_mn))), v_str_lit("] = {")), (*l_margs)), v_str_lit("}; rt_supercall(")), (*l_base)), v_str_lit(", \"")), g_gcur_cls), v_str_lit("\", \"")), (*l_mname)), v_str_lit("\", _ia")), rt_tostr(g_gargseq)), v_str_lit(", ")), rt_tostr((*l_mn))), v_str_lit("); })"));
}
else {
g_hot_pos = 1761305;
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_supercall("), (*l_base)), v_str_lit(", \"")), g_gcur_cls), v_str_lit("\", \"")), (*l_mname)), v_str_lit("\", 0, 0)"));
}
g_hot_pos = 1763349;
g_gsuper_pending = v_bool(0);
}
else {
g_hot_pos = 1767445;
if (rt_truth(rt_cmp((*l_mn), v_int(0), ">"))) {
g_hot_pos = 1769497;
g_gargseq = rt_add(g_gargseq, v_int(1));
g_hot_pos = 1771545;
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val _ia"), rt_tostr(g_gargseq)), v_str_lit("[")), rt_tostr((*l_mn))), v_str_lit("] = {")), (*l_margs)), v_str_lit("}; rt_method(")), (*l_base)), v_str_lit(", \"")), (*l_mname)), v_str_lit("\", _ia")), rt_tostr(g_gargseq)), v_str_lit(", ")), rt_tostr((*l_mn))), v_str_lit("); })"));
}
else {
g_hot_pos = 1775641;
(*l_base) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_method("), (*l_base)), v_str_lit(", \"")), (*l_mname)), v_str_lit("\", 0, 0)"));
}
}
}
else {
g_hot_pos = 1779729;
if (rt_truth(g_gsuper_pending)) {
g_hot_pos = 1781781;
{
Val _p2_0 = g_gname;
Val _p2_1 = v_str_lit(": 第");
Val _p2_2 = ({ rt_trace_push("mi_line_at", 870); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p2_3 = v_str_lit("行: super 后必须是方法调用");
rt_print_val(_p2_0); rt_print_sep(); rt_print_val(_p2_1); rt_print_sep(); rt_print_val(_p2_2); rt_print_sep(); rt_print_val(_p2_3); rt_print_nl();
}
g_hot_pos = 1783829;
g_gfail = v_bool(1);
g_hot_pos = 1785877;
{ Val _imp_rv = v_str_lit(""); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 1787921;
g_gassign_kind = v_str_lit("prop");
g_hot_pos = 1789969;
g_gassign_base = (*l_base);
g_hot_pos = 1792017;
g_gassign_prop = (*l_mname);
g_hot_pos = 1794065;
(*l_base) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_getattr("), (*l_base)), v_str_lit(", \"")), (*l_mname)), v_str_lit("\")"));
}
}
else {
g_hot_pos = 1798157;
({ rt_trace_push("scan", 880); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1802253;
Val *l_iold = rt_box_new((*l_base));
g_hot_pos = 1804301;
Val *l_start = rt_box_new(v_str_lit("v_null()"));
g_hot_pos = 1806349;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit(":"), "!="), rt_cmp(g_gtok, v_str_lit("]"), "!=")))) {
g_hot_pos = 1808401;
(*l_start) = ({ rt_trace_push("parse_expr", 884); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
g_hot_pos = 1810445;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
g_hot_pos = 1812497;
({ rt_trace_push("scan", 886); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1814545;
Val *l_send = rt_box_new(v_str_lit("v_null()"));
g_hot_pos = 1816593;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit(":"), "!="), rt_cmp(g_gtok, v_str_lit("]"), "!=")))) {
g_hot_pos = 1818645;
(*l_send) = ({ rt_trace_push("parse_expr", 889); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
g_hot_pos = 1820689;
Val *l_sstep = rt_box_new(v_str_lit("v_null()"));
g_hot_pos = 1822737;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
g_hot_pos = 1824789;
({ rt_trace_push("scan", 892); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1826837;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("]"), "!="))) {
g_hot_pos = 1828889;
(*l_sstep) = ({ rt_trace_push("parse_expr", 894); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 1830929;
({ rt_trace_push("expect_op", 895); Val _tr = c_expect_op(v_str_lit("]")); rt_trace_pop(); _tr; });
g_hot_pos = 1832977;
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_slice("), (*l_iold)), v_str_lit(", ")), (*l_start)), v_str_lit(", ")), (*l_send)), v_str_lit(", ")), (*l_sstep)), v_str_lit(")"));
g_hot_pos = 1835025;
g_gassign_kind = v_str_lit("");
}
else {
g_hot_pos = 1839121;
({ rt_trace_push("expect_op", 899); Val _tr = c_expect_op(v_str_lit("]")); rt_trace_pop(); _tr; });
g_hot_pos = 1841169;
(*l_base) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_index("), (*l_iold)), v_str_lit(", ")), (*l_start)), v_str_lit(")"));
g_hot_pos = 1843217;
g_gassign_kind = v_str_lit("idx");
g_hot_pos = 1845265;
g_gassign_base = (*l_iold);
g_hot_pos = 1847313;
g_gassign_idx = (*l_start);
}
}
}
g_hot_pos = 1849349;
{ Val _imp_rv = (*l_base); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_parse_postfix_chain(void *env, Val *args) { (void)env; (void)args; return c_parse_postfix_chain(args[0]); }
static Fn fob_c_parse_postfix_chain = {wrap_c_parse_postfix_chain, 0, 0, 1, "parse_postfix_chain"};
static Val c_parse_primary() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 1855493;
Val *l_t = rt_box_new(g_gtok);
g_hot_pos = 1857541;
if (rt_truth(rt_cmp((*l_t), v_str_lit("str"), "=="))) {
g_hot_pos = 1859593;
(*l_t) = v_str_lit("to_str");
}
g_hot_pos = 1861637;
if (rt_truth(rt_cmp((*l_t), v_str_lit("int"), "=="))) {
g_hot_pos = 1863689;
(*l_t) = v_str_lit("to_int");
}
g_hot_pos = 1865733;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("{"), "=="))) {
g_hot_pos = 1869833;
({ rt_trace_push("scan", 914); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1871881;
({ rt_trace_push("mi_skip_layout", 915); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
g_hot_pos = 1873929;
Val *l_ditems = rt_box_new(v_str_lit(""));
g_hot_pos = 1875977;
Val *l_dcnt = rt_box_new(v_int(0));
g_hot_pos = 1878025;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("}"), "!="))) {
g_hot_pos = 1880077;
while (rt_truth(v_int(1))) {
g_hot_pos = 1882129;
if (rt_truth(rt_cmp((*l_dcnt), v_int(0), ">"))) {
g_hot_pos = 1884181;
(*l_ditems) = rt_add((*l_ditems), v_str_lit(", "));
}
g_hot_pos = 1886225;
(*l_ditems) = rt_add((*l_ditems), ({ rt_trace_push("parse_expr", 922); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 1888273;
({ rt_trace_push("expect_op", 923); Val _tr = c_expect_op(v_str_lit(":")); rt_trace_pop(); _tr; });
g_hot_pos = 1890321;
({ rt_trace_push("mi_skip_layout", 924); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
g_hot_pos = 1892369;
(*l_ditems) = rt_add(rt_add((*l_ditems), v_str_lit(", ")), ({ rt_trace_push("parse_expr", 925); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 1894417;
(*l_dcnt) = rt_add((*l_dcnt), v_int(1));
g_hot_pos = 1896465;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 1898517;
({ rt_trace_push("scan", 928); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1900565;
({ rt_trace_push("mi_skip_layout", 929); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
g_hot_pos = 1902613;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("}"), "=="))) {
g_hot_pos = 1904665;
break;
}
}
else {
g_hot_pos = 1908757;
break;
}
}
}
g_hot_pos = 1910793;
({ rt_trace_push("mi_skip_layout", 934); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
g_hot_pos = 1912841;
({ rt_trace_push("expect_op", 935); Val _tr = c_expect_op(v_str_lit("}")); rt_trace_pop(); _tr; });
g_hot_pos = 1914889;
if (rt_truth(rt_cmp((*l_dcnt), v_int(0), ">"))) {
g_hot_pos = 1916941;
{ Val _imp_rv = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_dict_of("), rt_tostr((*l_dcnt))), v_str_lit(", ")), (*l_ditems)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 1918985;
{ Val _imp_rv = v_str_lit("rt_dict_of(0)"); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 1921029;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("["), "=="))) {
g_hot_pos = 1925129;
({ rt_trace_push("scan", 941); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1927177;
({ rt_trace_push("mi_skip_layout", 942); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
g_hot_pos = 1929225;
Val *l_items = rt_box_new(v_str_lit(""));
g_hot_pos = 1931273;
Val *l_cnt = rt_box_new(v_int(0));
g_hot_pos = 1933321;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("]"), "!="))) {
g_hot_pos = 1935373;
(*l_items) = ({ rt_trace_push("parse_expr", 946); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
g_hot_pos = 1937421;
(*l_cnt) = v_int(1);
g_hot_pos = 1939469;
while (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 1941521;
({ rt_trace_push("scan", 949); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1943569;
({ rt_trace_push("mi_skip_layout", 950); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
g_hot_pos = 1945617;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("]"), "=="))) {
g_hot_pos = 1947669;
break;
}
g_hot_pos = 1949713;
(*l_items) = rt_add(rt_add((*l_items), v_str_lit(", ")), ({ rt_trace_push("parse_expr", 953); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 1951761;
(*l_cnt) = rt_add((*l_cnt), v_int(1));
g_hot_pos = 1953809;
({ rt_trace_push("mi_skip_layout", 955); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 1955849;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("]"), "!="))) {
g_hot_pos = 1957901;
{
Val _p3_0 = g_gname;
Val _p3_1 = v_str_lit(": 第");
Val _p3_2 = ({ rt_trace_push("mi_line_at", 956); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p3_3 = v_str_lit("行: 数组字面量需要 ]");
rt_print_val(_p3_0); rt_print_sep(); rt_print_val(_p3_1); rt_print_sep(); rt_print_val(_p3_2); rt_print_sep(); rt_print_val(_p3_3); rt_print_nl();
}
g_hot_pos = 1959949;
g_gfail = v_bool(1);
g_hot_pos = 1961997;
{ Val _imp_rv = v_str_lit("0"); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 1964041;
({ rt_trace_push("scan", 960); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1966089;
if (rt_truth(rt_cmp((*l_cnt), v_int(0), ">"))) {
g_hot_pos = 1968141;
{ Val _imp_rv = ({ rt_trace_push("parse_postfix_chain", 962); Val _tr = c_parse_postfix_chain(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_arr_of("), rt_tostr((*l_cnt))), v_str_lit(", ")), (*l_items)), v_str_lit(")"))); rt_trace_pop(); _tr; }); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 1970185;
{ Val _imp_rv = ({ rt_trace_push("parse_postfix_chain", 963); Val _tr = c_parse_postfix_chain(v_str_lit("rt_arr_of(0)")); rt_trace_pop(); _tr; }); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 1972229;
if (rt_truth(rt_cmp(g_gtype, v_int(2), "=="))) {
g_hot_pos = 1974281;
({ rt_trace_push("scan", 965); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1976329;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 965); Val _tr = c_strfind((*l_t), v_str_lit(".")); rt_trace_pop(); _tr; }), v_int(0), ">="))) {
g_hot_pos = 1978381;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("v_float("), (*l_t)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 1980425;
if (rt_truth(g_gint)) {
g_hot_pos = 1982477;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("((long long)"), (*l_t)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 1984521;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("v_int("), (*l_t)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 1986565;
if (rt_truth(rt_cmp(g_gtype, v_int(3), "=="))) {
g_hot_pos = 1988617;
({ rt_trace_push("scan", 972); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1990665;
{ Val _imp_rv = ({ rt_trace_push("parse_postfix_chain", 973); Val _tr = c_parse_postfix_chain(rt_add(rt_add(v_str_lit("v_str_lit(\""), ({ rt_trace_push("esc_str", 972); Val _tr = c_esc_str((*l_t)); rt_trace_pop(); _tr; })), v_str_lit("\")"))); rt_trace_pop(); _tr; }); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 1992709;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
g_hot_pos = 1994761;
if (rt_truth(rt_cmp((*l_t), v_str_lit("range"), "=="))) {
g_hot_pos = 1996813;
({ rt_trace_push("scan", 976); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 1998861;
({ rt_trace_push("expect_op", 979); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
g_hot_pos = 2005005;
Val *l_rn = rt_box_new(({ rt_trace_push("parse_expr", 980); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 2007053;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 2009105;
({ rt_trace_push("scan", 982); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2011153;
Val *l_rn2 = rt_box_new(({ rt_trace_push("parse_expr", 983); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 2013201;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 2015253;
({ rt_trace_push("scan", 985); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2017301;
Val *l_rn3 = rt_box_new(({ rt_trace_push("parse_expr", 986); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 2019349;
({ rt_trace_push("expect_op", 987); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 2021397;
{ Val _imp_rv = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_range3("), (*l_rn)), v_str_lit(", ")), (*l_rn2)), v_str_lit(", ")), (*l_rn3)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2023441;
({ rt_trace_push("expect_op", 989); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 2025489;
{ Val _imp_rv = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_range3("), (*l_rn)), v_str_lit(", ")), (*l_rn2)), v_str_lit(", v_int(1))")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2027533;
({ rt_trace_push("expect_op", 991); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 2029581;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_range("), (*l_rn)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2031625;
if (rt_truth(rt_or(rt_or(rt_cmp((*l_t), v_str_lit("sum_arr"), "=="), rt_cmp((*l_t), v_str_lit("max_arr"), "==")), rt_cmp((*l_t), v_str_lit("min_arr"), "==")))) {
g_hot_pos = 2035725;
({ rt_trace_push("scan", 995); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2037773;
({ rt_trace_push("expect_op", 996); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
g_hot_pos = 2039821;
Val *l_av = rt_box_new(({ rt_trace_push("parse_expr", 997); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 2041869;
({ rt_trace_push("expect_op", 998); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 2043917;
{ Val _imp_rv = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_"), (*l_t)), v_str_lit("(")), (*l_av)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2045961;
if (rt_truth(rt_cmp((*l_t), v_str_lit("true"), "=="))) {
g_hot_pos = 2048013;
({ rt_trace_push("scan", 1001); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2050061;
{ Val _imp_rv = v_str_lit("v_bool(1)"); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2052105;
if (rt_truth(rt_cmp((*l_t), v_str_lit("false"), "=="))) {
g_hot_pos = 2054157;
({ rt_trace_push("scan", 1004); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2056205;
{ Val _imp_rv = v_str_lit("v_bool(0)"); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2058249;
if (rt_truth(rt_or(rt_cmp((*l_t), v_str_lit("nil"), "=="), rt_cmp((*l_t), v_str_lit("null"), "==")))) {
g_hot_pos = 2060301;
({ rt_trace_push("scan", 1007); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2062349;
{ Val _imp_rv = v_str_lit("v_null()"); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2064393;
if (rt_truth(rt_cmp((*l_t), v_str_lit("fileexists"), "=="))) {
g_hot_pos = 2068493;
({ rt_trace_push("scan", 1011); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2070541;
({ rt_trace_push("expect_op", 1012); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
g_hot_pos = 2072589;
Val *l_fep = rt_box_new(({ rt_trace_push("parse_expr", 1013); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 2074637;
({ rt_trace_push("expect_op", 1014); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 2076685;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_fileexists("), (*l_fep)), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2078729;
if (rt_truth(rt_cmp((*l_t), v_str_lit("not"), "=="))) {
g_hot_pos = 2080781;
({ rt_trace_push("scan", 1017); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2082829;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_not("), ({ rt_trace_push("parse_unary", 1017); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; })), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2086921;
({ rt_trace_push("scan", 1020); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2088969;
Val *l_base = rt_box_new(v_str_lit(""));
g_hot_pos = 2091017;
g_gassign_kind = v_str_lit("");
g_hot_pos = 2095113;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit("."), "=="), rt_cmp(({ rt_trace_push("strfind", 1023); Val _tr = c_strfind(rt_add(v_str_lit("|"), g_genum_types), rt_add(rt_add(v_str_lit("|"), (*l_t)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), ">=")))) {
g_hot_pos = 2097165;
({ rt_trace_push("scan", 1025); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2099213;
Val *l_emem = rt_box_new(g_gtok);
g_hot_pos = 2101261;
({ rt_trace_push("scan", 1027); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2103309;
(*l_t) = rt_add(rt_add(rt_add(v_str_lit("__enum_"), (*l_t)), v_str_lit("_")), (*l_emem));
}
g_hot_pos = 2105353;
if (rt_truth(rt_cmp((*l_t), v_str_lit("new"), "=="))) {
g_hot_pos = 2109453;
Val *l_clsname = rt_box_new(g_gtok);
g_hot_pos = 2111501;
({ rt_trace_push("scan", 1032); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2113549;
({ rt_trace_push("expect_op", 1033); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
g_hot_pos = 2115597;
({ rt_trace_push("mi_skip_layout", 1034); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
g_hot_pos = 2117645;
Val *l_cargs = rt_box_new(v_str_lit(""));
g_hot_pos = 2119693;
Val *l_cn = rt_box_new(v_int(0));
g_hot_pos = 2121741;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
g_hot_pos = 2123793;
while (rt_truth(v_int(1))) {
g_hot_pos = 2125845;
if (rt_truth(rt_cmp((*l_cn), v_int(0), ">"))) {
g_hot_pos = 2127897;
(*l_cargs) = rt_add((*l_cargs), v_str_lit(", "));
}
g_hot_pos = 2129941;
(*l_cargs) = rt_add((*l_cargs), ({ rt_trace_push("parse_expr", 1041); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 2131989;
(*l_cn) = rt_add((*l_cn), v_int(1));
g_hot_pos = 2134037;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 2136089;
({ rt_trace_push("scan", 1044); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2138137;
({ rt_trace_push("mi_skip_layout", 1045); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 2142233;
break;
}
}
}
g_hot_pos = 2144269;
({ rt_trace_push("mi_skip_layout", 1048); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
g_hot_pos = 2146317;
({ rt_trace_push("expect_op", 1049); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 2148365;
if (rt_truth(rt_cmp((*l_cn), v_int(0), ">"))) {
g_hot_pos = 2150417;
g_gargseq = rt_add(g_gargseq, v_int(1));
g_hot_pos = 2152465;
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ Val _ia"), rt_tostr(g_gargseq)), v_str_lit("[")), rt_tostr((*l_cn))), v_str_lit("] = {")), (*l_cargs)), v_str_lit("}; rt_new(\"")), (*l_clsname)), v_str_lit("\", _ia")), rt_tostr(g_gargseq)), v_str_lit(", ")), rt_tostr((*l_cn))), v_str_lit("); })"));
}
else {
g_hot_pos = 2156561;
(*l_base) = rt_add(rt_add(v_str_lit("rt_new(\""), (*l_clsname)), v_str_lit("\", 0, 0)"));
}
}
else {
g_hot_pos = 2160653;
if (rt_truth(rt_or(rt_cmp((*l_t), v_str_lit("self"), "=="), rt_cmp((*l_t), v_str_lit("this"), "==")))) {
g_hot_pos = 2162705;
(*l_base) = v_str_lit("v_obj(self)");
}
else {
g_hot_pos = 2166801;
if (rt_truth(rt_cmp((*l_t), v_str_lit("super"), "=="))) {
g_hot_pos = 2168853;
({ rt_trace_push("expect_op", 1060); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
g_hot_pos = 2170901;
({ rt_trace_push("expect_op", 1061); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 2172949;
g_gsuper_pending = v_bool(1);
g_hot_pos = 2174997;
(*l_base) = v_str_lit("self");
}
else {
g_hot_pos = 2179093;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
g_hot_pos = 2181145;
({ rt_trace_push("scan", 1066); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2183193;
({ rt_trace_push("mi_skip_layout", 1067); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
g_hot_pos = 2185241;
Val *l_args = rt_box_new(v_str_lit(""));
g_hot_pos = 2187289;
Val *l_narg = rt_box_new(v_int(0));
g_hot_pos = 2189337;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
g_hot_pos = 2191389;
while (rt_truth(v_int(1))) {
g_hot_pos = 2193441;
if (rt_truth(rt_cmp((*l_narg), v_int(0), ">"))) {
g_hot_pos = 2195493;
(*l_args) = rt_add((*l_args), v_str_lit(", "));
}
g_hot_pos = 2197537;
(*l_args) = rt_add((*l_args), ({ rt_trace_push("parse_expr", 1074); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 2199585;
(*l_narg) = rt_add((*l_narg), v_int(1));
g_hot_pos = 2201633;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 2203685;
({ rt_trace_push("scan", 1077); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2205733;
({ rt_trace_push("mi_skip_layout", 1078); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 2209829;
break;
}
}
}
g_hot_pos = 2211865;
({ rt_trace_push("mi_skip_layout", 1081); Val _tr = c_mi_skip_layout(); rt_trace_pop(); _tr; });
g_hot_pos = 2213913;
({ rt_trace_push("expect_op", 1082); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 2215961;
if (rt_truth(rt_cmp((*l_t), v_str_lit("len"), "=="))) {
g_hot_pos = 2218013;
(*l_base) = rt_add(rt_add(v_str_lit("rt_len("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2222109;
if (rt_truth(rt_cmp((*l_t), v_str_lit("strcut"), "=="))) {
g_hot_pos = 2224161;
(*l_base) = rt_add(rt_add(v_str_lit("rt_strcut("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2228257;
if (rt_truth(rt_cmp((*l_t), v_str_lit("strpad"), "=="))) {
g_hot_pos = 2230309;
(*l_base) = rt_add(rt_add(v_str_lit("rt_strpad("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2234405;
if (rt_truth(rt_cmp((*l_t), v_str_lit("to_num"), "=="))) {
g_hot_pos = 2236457;
(*l_base) = rt_add(rt_add(v_str_lit("rt_to_num("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2240553;
if (rt_truth(rt_or(rt_or(rt_cmp((*l_t), v_str_lit("to_str"), "=="), rt_cmp((*l_t), v_str_lit("str"), "==")), rt_cmp((*l_t), v_str_lit("to_int"), "==")))) {
g_hot_pos = 2242605;
if (rt_truth(rt_cmp((*l_t), v_str_lit("to_int"), "=="))) {
g_hot_pos = 2244657;
(*l_base) = rt_add(rt_add(v_str_lit("rt_to_int(rt_to_num("), (*l_args)), v_str_lit("))"));
}
else {
g_hot_pos = 2248753;
(*l_base) = rt_add(rt_add(v_str_lit("rt_tostr("), (*l_args)), v_str_lit(")"));
}
}
else {
g_hot_pos = 2252845;
if (rt_truth(rt_cmp((*l_t), v_str_lit("upper"), "=="))) {
g_hot_pos = 2254897;
(*l_base) = rt_add(rt_add(v_str_lit("rt_upper("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2258993;
if (rt_truth(rt_cmp((*l_t), v_str_lit("lower"), "=="))) {
g_hot_pos = 2261045;
(*l_base) = rt_add(rt_add(v_str_lit("rt_lower("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2265141;
if (rt_truth(rt_cmp((*l_t), v_str_lit("trim"), "=="))) {
g_hot_pos = 2267193;
(*l_base) = rt_add(rt_add(v_str_lit("rt_trim("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2271289;
if (rt_truth(rt_cmp((*l_t), v_str_lit("abs"), "=="))) {
g_hot_pos = 2273341;
(*l_base) = rt_add(rt_add(v_str_lit("rt_abs("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2277437;
if (rt_truth(rt_cmp((*l_t), v_str_lit("min"), "=="))) {
g_hot_pos = 2279489;
(*l_base) = rt_add(rt_add(v_str_lit("rt_min2("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2283585;
if (rt_truth(rt_cmp((*l_t), v_str_lit("max"), "=="))) {
g_hot_pos = 2285637;
(*l_base) = rt_add(rt_add(v_str_lit("rt_max2("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2289733;
if (rt_truth(rt_cmp((*l_t), v_str_lit("sign"), "=="))) {
g_hot_pos = 2291785;
(*l_base) = rt_add(rt_add(v_str_lit("rt_sign("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2295881;
if (rt_truth(rt_cmp((*l_t), v_str_lit("clamp"), "=="))) {
g_hot_pos = 2297933;
(*l_base) = rt_add(rt_add(v_str_lit("rt_clamp("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2302029;
if (rt_truth(rt_cmp((*l_t), v_str_lit("fileread"), "=="))) {
g_hot_pos = 2304081;
(*l_base) = rt_add(rt_add(v_str_lit("rt_fileread("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2308177;
if (rt_truth(rt_cmp((*l_t), v_str_lit("filewrite"), "=="))) {
g_hot_pos = 2310229;
(*l_base) = rt_add(rt_add(v_str_lit("rt_filewrite("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2314325;
if (rt_truth(rt_cmp((*l_t), v_str_lit("filemv"), "=="))) {
g_hot_pos = 2316377;
(*l_base) = rt_add(rt_add(v_str_lit("rt_filemv("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2320473;
if (rt_truth(rt_cmp((*l_t), v_str_lit("system"), "=="))) {
g_hot_pos = 2322525;
(*l_base) = rt_add(rt_add(v_str_lit("rt_system("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2326621;
if (rt_truth(rt_cmp((*l_t), v_str_lit("exit"), "=="))) {
g_hot_pos = 2328673;
(*l_base) = rt_add(rt_add(v_str_lit("rt_exit("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2332769;
if (rt_truth(rt_cmp((*l_t), v_str_lit("mem"), "=="))) {
g_hot_pos = 2334821;
(*l_base) = v_str_lit("rt_mem()");
}
else {
g_hot_pos = 2338917;
if (rt_truth(rt_cmp((*l_t), v_str_lit("gc"), "=="))) {
g_hot_pos = 2340969;
(*l_base) = v_str_lit("rt_gc()");
}
else {
g_hot_pos = 2345065;
if (rt_truth(rt_cmp((*l_t), v_str_lit("sleep"), "=="))) {
g_hot_pos = 2347117;
(*l_base) = rt_add(rt_add(v_str_lit("rt_sleep("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2351213;
if (rt_truth(rt_cmp((*l_t), v_str_lit("div"), "=="))) {
g_hot_pos = 2353265;
(*l_base) = rt_add(rt_add(v_str_lit("rt_idiv("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2357361;
if (rt_truth(rt_or(rt_cmp((*l_t), v_str_lit("type"), "=="), rt_cmp((*l_t), v_str_lit("type_of"), "==")))) {
g_hot_pos = 2359413;
(*l_base) = rt_add(rt_add(v_str_lit("rt_type("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2363509;
if (rt_truth(rt_cmp((*l_t), v_str_lit("args"), "=="))) {
g_hot_pos = 2365561;
(*l_base) = v_str_lit("rt_args()");
}
else {
g_hot_pos = 2369657;
if (rt_truth(rt_cmp((*l_t), v_str_lit("exedir"), "=="))) {
g_hot_pos = 2371709;
(*l_base) = v_str_lit("rt_exedir()");
}
else {
g_hot_pos = 2375805;
if (rt_truth(rt_and(g_ginfunc, rt_cmp(({ rt_trace_push("strfind", 1160); Val _tr = c_strfind(rt_add(v_str_lit("|"), g_glocals), rt_add(rt_add(v_str_lit("|"), (*l_t)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), ">=")))) {
g_hot_pos = 2377857;
(*l_base) = ({ rt_trace_push("call_expr", 1162); Val _tr = c_call_expr(({ rt_trace_push("var_ref", 1161); Val _tr = c_var_ref((*l_t)); rt_trace_pop(); _tr; }), (*l_args), (*l_narg)); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 2381953;
if (rt_truth(rt_and(g_ginfunc, rt_cmp(({ rt_trace_push("cap_index", 1163); Val _tr = c_cap_index((*l_t)); rt_trace_pop(); _tr; }), v_int(0), ">=")))) {
g_hot_pos = 2384005;
(*l_base) = ({ rt_trace_push("call_expr", 1165); Val _tr = c_call_expr(rt_add(rt_add(v_str_lit("(*c_"), (*l_t)), v_str_lit(")")), (*l_args), (*l_narg)); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 2388101;
if (rt_truth(({ rt_trace_push("is_func", 1167); Val _tr = c_is_func((*l_t)); rt_trace_pop(); _tr; }))) {
g_hot_pos = 2390153;
(*l_base) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("({ rt_trace_push(\""), (*l_t)), v_str_lit("\", ")), rt_tostr(({ rt_trace_push("mi_line_at", 1167); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; }))), v_str_lit("); Val _tr = c_")), (*l_t)), v_str_lit("(")), (*l_args)), v_str_lit("); rt_trace_pop(); _tr; })"));
}
else {
g_hot_pos = 2394249;
if (rt_truth(rt_cmp((*l_t), v_str_lit("expect"), "=="))) {
g_hot_pos = 2396301;
if (rt_truth(rt_cmp((*l_narg), v_int(2), "=="))) {
g_hot_pos = 2398353;
(*l_base) = rt_add(rt_add(v_str_lit("rt_expect("), (*l_args)), v_str_lit(", v_str(\"\"))"));
}
else {
g_hot_pos = 2402449;
(*l_base) = rt_add(rt_add(v_str_lit("rt_expect("), (*l_args)), v_str_lit(")"));
}
}
else {
g_hot_pos = 2406541;
if (rt_truth(rt_cmp((*l_t), v_str_lit("imporc_module"), "=="))) {
g_hot_pos = 2408593;
(*l_base) = rt_add(rt_add(v_str_lit("rt_module_new("), (*l_args)), v_str_lit(")"));
}
else {
g_hot_pos = 2412689;
Val *l_be = rt_box_new(({ rt_trace_push("bi_expr", 1179); Val _tr = c_bi_expr((*l_t), (*l_args), (*l_narg)); rt_trace_pop(); _tr; }));
g_hot_pos = 2414737;
if (rt_truth(rt_cmp((*l_be), v_str_lit(""), "!="))) {
g_hot_pos = 2416789;
(*l_base) = (*l_be);
}
else {
g_hot_pos = 2429077;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 1186); Val _tr = c_strfind(v_str_lit("|vec2|rgb|frame|fps|pause|watch|snapshot|lerp|remap|distance|angle|hash|breakpoint|import_path|reload|open|readln|writeln|filecat|"), rt_add(rt_add(v_str_lit("|"), (*l_t)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), ">="))) {
g_hot_pos = 2431129;
{
Val _p4_0 = g_gname;
Val _p4_1 = v_str_lit(": 第");
Val _p4_2 = ({ rt_trace_push("mi_line_at", 1187); Val _tr = c_mi_line_at(g_gtstart); rt_trace_pop(); _tr; });
Val _p4_3 = rt_add(rt_add(v_str_lit("行: 语法错误[E2099] "), (*l_t)), v_str_lit(" 是解释器专属内建，C 原生后端不实现"));
rt_print_val(_p4_0); rt_print_sep(); rt_print_val(_p4_1); rt_print_sep(); rt_print_val(_p4_2); rt_print_sep(); rt_print_val(_p4_3); rt_print_nl();
}
g_hot_pos = 2433177;
rt_print_val(rt_add(rt_add(v_str_lit("  为什么："), (*l_t)), v_str_lit(" 依赖宿主窗口 / 交互循环 / 宿主文件句柄，原生二进制里没有对应的东西；它不会「慢慢坏」，而是一开始就缺这个能力。"))); rt_print_nl();
g_hot_pos = 2435225;
rt_print_val(v_str_lit("  修复：改用 impor run 跑（解释器后端），或换成 std.* 里可静态翻译的等价函数。")); rt_print_nl();
g_hot_pos = 2437273;
rt_print_val(v_str_lit("  文档： docs/errors.md#E2099")); rt_print_nl();
g_hot_pos = 2439321;
g_gfail = v_bool(1);
g_hot_pos = 2441369;
(*l_base) = v_str_lit("v_null()");
}
else {
g_hot_pos = 2445465;
(*l_base) = ({ rt_trace_push("call_expr", 1196); Val _tr = c_call_expr(({ rt_trace_push("mi_touch_global", 1194); Val _tr = c_mi_touch_global((*l_t)); rt_trace_pop(); _tr; }), (*l_args), (*l_narg)); rt_trace_pop(); _tr; });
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
}
else {
g_hot_pos = 2451481;
if (rt_truth(g_gmethod)) {
g_hot_pos = 2453533;
Val *l_pidx = rt_box_new(({ rt_trace_push("param_idx", 1199); Val _tr = c_param_idx((*l_t)); rt_trace_pop(); _tr; }));
g_hot_pos = 2455581;
if (rt_truth(rt_cmp((*l_pidx), v_int(0), ">="))) {
g_hot_pos = 2457633;
(*l_base) = rt_add(rt_add(v_str_lit("args["), rt_tostr((*l_pidx))), v_str_lit("]"));
}
else {
g_hot_pos = 2461729;
if (rt_truth(rt_and(g_ginfunc, rt_cmp(({ rt_trace_push("strfind", 1202); Val _tr = c_strfind(rt_add(v_str_lit("|"), g_glocals), rt_add(rt_add(v_str_lit("|"), (*l_t)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), ">=")))) {
g_hot_pos = 2463781;
(*l_base) = ({ rt_trace_push("var_ref", 1204); Val _tr = c_var_ref((*l_t)); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 2467877;
if (rt_truth(rt_and(g_ginfunc, rt_cmp(({ rt_trace_push("cap_index", 1205); Val _tr = c_cap_index((*l_t)); rt_trace_pop(); _tr; }), v_int(0), ">=")))) {
g_hot_pos = 2469929;
(*l_base) = rt_add(rt_add(v_str_lit("(*c_"), (*l_t)), v_str_lit(")"));
}
else {
g_hot_pos = 2474025;
(*l_base) = ({ rt_trace_push("mi_touch_global", 1209); Val _tr = c_mi_touch_global((*l_t)); rt_trace_pop(); _tr; });
}
}
}
}
else {
g_hot_pos = 2478109;
if (rt_truth(rt_and(g_ginfunc, rt_cmp(({ rt_trace_push("strfind", 1210); Val _tr = c_strfind(rt_add(v_str_lit("|"), g_glocals), rt_add(rt_add(v_str_lit("|"), (*l_t)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), ">=")))) {
g_hot_pos = 2480161;
(*l_base) = ({ rt_trace_push("var_ref", 1212); Val _tr = c_var_ref((*l_t)); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 2484257;
if (rt_truth(rt_and(g_ginfunc, rt_cmp(({ rt_trace_push("cap_index", 1213); Val _tr = c_cap_index((*l_t)); rt_trace_pop(); _tr; }), v_int(0), ">=")))) {
g_hot_pos = 2486309;
(*l_base) = rt_add(rt_add(v_str_lit("(*c_"), (*l_t)), v_str_lit(")"));
}
else {
g_hot_pos = 2490405;
if (rt_truth(rt_and(rt_cmp(g_ginfunc, v_bool(0), "=="), ({ rt_trace_push("is_func", 1217); Val _tr = c_is_func((*l_t)); rt_trace_pop(); _tr; })))) {
g_hot_pos = 2492457;
(*l_base) = rt_add(rt_add(v_str_lit("v_fn(&fob_c_"), (*l_t)), v_str_lit(")"));
}
else {
g_hot_pos = 2496553;
(*l_base) = ({ rt_trace_push("mi_touch_global", 1220); Val _tr = c_mi_touch_global((*l_t)); rt_trace_pop(); _tr; });
}
}
}
}
g_hot_pos = 2498585;
g_gassign_kind = v_str_lit("var");
g_hot_pos = 2500633;
g_gassign_name = (*l_base);
g_hot_pos = 2502681;
g_gassign_raw = (*l_t);
}
}
}
}
g_hot_pos = 2504713;
(*l_base) = ({ rt_trace_push("parse_postfix_chain", 1224); Val _tr = c_parse_postfix_chain((*l_base)); rt_trace_pop(); _tr; });
g_hot_pos = 2506761;
{ Val _imp_rv = (*l_base); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2508805;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
g_hot_pos = 2510857;
({ rt_trace_push("scan", 1227); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2512905;
Val *l_e = rt_box_new(({ rt_trace_push("parse_expr", 1228); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 2514953;
({ rt_trace_push("expect_op", 1229); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 2517001;
{ Val _imp_rv = ({ rt_trace_push("parse_postfix_chain", 1230); Val _tr = c_parse_postfix_chain((*l_e)); rt_trace_pop(); _tr; }); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2519045;
{
Val _p5_0 = g_gname;
Val _p5_1 = v_str_lit(": 第");
Val _p5_2 = ({ rt_trace_push("mi_line_at", 1230); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p5_3 = v_str_lit("行: 表达式错误 token=");
Val _p5_4 = (*l_t);
rt_print_val(_p5_0); rt_print_sep(); rt_print_val(_p5_1); rt_print_sep(); rt_print_val(_p5_2); rt_print_sep(); rt_print_val(_p5_3); rt_print_sep(); rt_print_val(_p5_4); rt_print_nl();
}
g_hot_pos = 2521093;
g_gfail = v_bool(1);
g_hot_pos = 2523141;
{ Val _imp_rv = v_str_lit(""); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_parse_primary(void *env, Val *args) { (void)env; (void)args; return c_parse_primary(); }
static Fn fob_c_parse_primary = {wrap_c_parse_primary, 0, 0, 0, "parse_primary"};
static Val c_parse_unary() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 2529285;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("-"), "=="))) {
g_hot_pos = 2531337;
({ rt_trace_push("scan", 1237); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2533385;
if (rt_truth(g_gint)) {
g_hot_pos = 2535437;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_ineg("), ({ rt_trace_push("parse_unary", 1238); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; })), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2537481;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_neg("), ({ rt_trace_push("parse_unary", 1239); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; })), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2539525;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("!"), "=="))) {
g_hot_pos = 2541577;
({ rt_trace_push("scan", 1242); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2543625;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("rt_not("), ({ rt_trace_push("parse_unary", 1242); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; })), v_str_lit(")")); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2545669;
{ Val _imp_rv = ({ rt_trace_push("parse_primary", 1245); Val _tr = c_parse_primary(); rt_trace_pop(); _tr; }); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_parse_unary(void *env, Val *args) { (void)env; (void)args; return c_parse_unary(); }
static Fn fob_c_parse_unary = {wrap_c_parse_unary, 0, 0, 0, "parse_unary"};
static Val c_parse_mul() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 2551813;
Val *l_a = rt_box_new(({ rt_trace_push("parse_unary", 1247); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; }));
g_hot_pos = 2553861;
while (rt_truth(v_int(1))) {
g_hot_pos = 2555913;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("*"), "=="))) {
g_hot_pos = 2557965;
({ rt_trace_push("scan", 1250); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2560013;
if (rt_truth(g_gint)) {
g_hot_pos = 2562065;
(*l_a) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_imul("), (*l_a)), v_str_lit(", ")), ({ rt_trace_push("parse_unary", 1251); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
else {
g_hot_pos = 2566161;
(*l_a) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_mul("), (*l_a)), v_str_lit(", ")), ({ rt_trace_push("parse_unary", 1253); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
}
else {
g_hot_pos = 2570253;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("/"), "=="))) {
g_hot_pos = 2572305;
({ rt_trace_push("scan", 1257); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2574353;
(*l_a) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_div("), (*l_a)), v_str_lit(", ")), ({ rt_trace_push("parse_unary", 1257); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
else {
g_hot_pos = 2578449;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("%"), "=="))) {
g_hot_pos = 2580501;
({ rt_trace_push("scan", 1261); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2582549;
if (rt_truth(g_gint)) {
g_hot_pos = 2584601;
(*l_a) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_imod("), (*l_a)), v_str_lit(", ")), ({ rt_trace_push("parse_unary", 1262); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
else {
g_hot_pos = 2588697;
(*l_a) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_mod("), (*l_a)), v_str_lit(", ")), ({ rt_trace_push("parse_unary", 1264); Val _tr = c_parse_unary(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
}
else {
g_hot_pos = 2592789;
break;
}
}
}
}
g_hot_pos = 2594821;
{ Val _imp_rv = (*l_a); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_parse_mul(void *env, Val *args) { (void)env; (void)args; return c_parse_mul(); }
static Fn fob_c_parse_mul = {wrap_c_parse_mul, 0, 0, 0, "parse_mul"};
static Val c_parse_add() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 2600965;
Val *l_a = rt_box_new(({ rt_trace_push("parse_mul", 1271); Val _tr = c_parse_mul(); rt_trace_pop(); _tr; }));
g_hot_pos = 2603013;
while (rt_truth(v_int(1))) {
g_hot_pos = 2605065;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("+"), "=="))) {
g_hot_pos = 2607117;
({ rt_trace_push("scan", 1274); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2609165;
if (rt_truth(g_gint)) {
g_hot_pos = 2611217;
(*l_a) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_iadd("), (*l_a)), v_str_lit(", ")), ({ rt_trace_push("parse_mul", 1275); Val _tr = c_parse_mul(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
else {
g_hot_pos = 2615313;
(*l_a) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_add("), (*l_a)), v_str_lit(", ")), ({ rt_trace_push("parse_mul", 1277); Val _tr = c_parse_mul(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
}
else {
g_hot_pos = 2619405;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("-"), "=="))) {
g_hot_pos = 2621457;
({ rt_trace_push("scan", 1281); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2623505;
if (rt_truth(g_gint)) {
g_hot_pos = 2625557;
(*l_a) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_isub("), (*l_a)), v_str_lit(", ")), ({ rt_trace_push("parse_mul", 1282); Val _tr = c_parse_mul(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
else {
g_hot_pos = 2629653;
(*l_a) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_sub("), (*l_a)), v_str_lit(", ")), ({ rt_trace_push("parse_mul", 1284); Val _tr = c_parse_mul(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
}
else {
g_hot_pos = 2633745;
break;
}
}
}
g_hot_pos = 2635781;
{ Val _imp_rv = (*l_a); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_parse_add(void *env, Val *args) { (void)env; (void)args; return c_parse_add(); }
static Fn fob_c_parse_add = {wrap_c_parse_add, 0, 0, 0, "parse_add"};
static Val c_parse_cmp() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 2641925;
Val *l_a = rt_box_new(({ rt_trace_push("parse_add", 1291); Val _tr = c_parse_add(); rt_trace_pop(); _tr; }));
g_hot_pos = 2643973;
while (rt_truth(v_int(1))) {
g_hot_pos = 2646025;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_or(rt_cmp(g_gtok, v_str_lit("=="), "=="), rt_cmp(g_gtok, v_str_lit("!="), "==")), rt_cmp(g_gtok, v_str_lit("<"), "==")), rt_cmp(g_gtok, v_str_lit(">"), "==")), rt_cmp(g_gtok, v_str_lit("<="), "==")), rt_cmp(g_gtok, v_str_lit(">="), "==")))) {
g_hot_pos = 2648077;
Val *l_op = rt_box_new(g_gtok);
g_hot_pos = 2650125;
({ rt_trace_push("scan", 1295); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2652173;
if (rt_truth(g_gint)) {
g_hot_pos = 2654225;
(*l_a) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("(("), (*l_a)), v_str_lit(") ")), (*l_op)), v_str_lit(" (")), ({ rt_trace_push("parse_add", 1296); Val _tr = c_parse_add(); rt_trace_pop(); _tr; })), v_str_lit("))"));
}
else {
g_hot_pos = 2658321;
(*l_a) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_cmp("), (*l_a)), v_str_lit(", ")), ({ rt_trace_push("parse_add", 1298); Val _tr = c_parse_add(); rt_trace_pop(); _tr; })), v_str_lit(", \"")), (*l_op)), v_str_lit("\")"));
}
}
else {
g_hot_pos = 2662413;
break;
}
}
g_hot_pos = 2664453;
{ Val _imp_rv = (*l_a); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_parse_cmp(void *env, Val *args) { (void)env; (void)args; return c_parse_cmp(); }
static Fn fob_c_parse_cmp = {wrap_c_parse_cmp, 0, 0, 0, "parse_cmp"};
static Val c_parse_and() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 2670597;
Val *l_a = rt_box_new(({ rt_trace_push("parse_cmp", 1305); Val _tr = c_parse_cmp(); rt_trace_pop(); _tr; }));
g_hot_pos = 2672645;
while (rt_truth(rt_cmp(g_gtok, v_str_lit("and"), "=="))) {
g_hot_pos = 2674697;
({ rt_trace_push("scan", 1307); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2676745;
(*l_a) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_and("), (*l_a)), v_str_lit(", ")), ({ rt_trace_push("parse_cmp", 1307); Val _tr = c_parse_cmp(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
g_hot_pos = 2678789;
{ Val _imp_rv = (*l_a); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_parse_and(void *env, Val *args) { (void)env; (void)args; return c_parse_and(); }
static Fn fob_c_parse_and = {wrap_c_parse_and, 0, 0, 0, "parse_and"};
static Val c_parse_or() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 2684933;
Val *l_a = rt_box_new(({ rt_trace_push("parse_and", 1312); Val _tr = c_parse_and(); rt_trace_pop(); _tr; }));
g_hot_pos = 2686981;
while (rt_truth(rt_cmp(g_gtok, v_str_lit("or"), "=="))) {
g_hot_pos = 2689033;
({ rt_trace_push("scan", 1314); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2691081;
(*l_a) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_or("), (*l_a)), v_str_lit(", ")), ({ rt_trace_push("parse_and", 1314); Val _tr = c_parse_and(); rt_trace_pop(); _tr; })), v_str_lit(")"));
}
g_hot_pos = 2693125;
{ Val _imp_rv = (*l_a); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_parse_or(void *env, Val *args) { (void)env; (void)args; return c_parse_or(); }
static Fn fob_c_parse_or = {wrap_c_parse_or, 0, 0, 0, "parse_or"};
static Val c_parse_expr() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 2699269;
{ Val _imp_rv = ({ rt_trace_push("parse_or", 1321); Val _tr = c_parse_or(); rt_trace_pop(); _tr; }); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_parse_expr(void *env, Val *args) { (void)env; (void)args; return c_parse_expr(); }
static Fn fob_c_parse_expr = {wrap_c_parse_expr, 0, 0, 0, "parse_expr"};
static Val c_add_var(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_name = rt_box_new(p0);
g_hot_pos = 2709509;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 1323); Val _tr = c_strfind(rt_add(v_str_lit("|"), g_gvars), rt_add(rt_add(v_str_lit("|"), (*l_name)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), "<"))) {
g_hot_pos = 2711561;
g_gvars = rt_add(rt_add(g_gvars, (*l_name)), v_str_lit("|"));
}
g_hot_pos = 2713605;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_add_var(void *env, Val *args) { (void)env; (void)args; return c_add_var(args[0]); }
static Fn fob_c_add_var = {wrap_c_add_var, 0, 0, 1, "add_var"};
static Val c_gen_block() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 2723845;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit("{"), "=="), rt_cmp(g_gtype, v_int(4), "==")))) {
g_hot_pos = 2725897;
({ rt_trace_push("scan", 1332); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2727945;
while (rt_truth(rt_and(rt_and(rt_cmp(g_gtype, v_int(5), "!="), rt_not(g_gfail)), rt_not(rt_and(rt_cmp(g_gtok, v_str_lit("}"), "=="), rt_cmp(g_gtype, v_int(4), "==")))))) {
g_hot_pos = 2729997;
if (rt_truth(rt_or(rt_cmp(g_gtype, v_int(6), "=="), rt_cmp(g_gtype, v_int(7), "==")))) {
g_hot_pos = 2732049;
({ rt_trace_push("scan", 1335); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 2734093;
({ rt_trace_push("gen_stmt", 1336); Val _tr = c_gen_stmt(); rt_trace_pop(); _tr; });
}
g_hot_pos = 2736137;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit("}"), "=="), rt_cmp(g_gtype, v_int(4), "==")))) {
g_hot_pos = 2738189;
({ rt_trace_push("scan", 1338); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 2740233;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2742277;
if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
g_hot_pos = 2744329;
({ rt_trace_push("scan", 1341); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 2746373;
while (rt_truth(rt_and(rt_cmp(g_gtype, v_int(5), "!="), rt_not(g_gfail)))) {
g_hot_pos = 2748425;
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
g_hot_pos = 2750477;
({ rt_trace_push("scan", 1344); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2752525;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2754569;
({ rt_trace_push("gen_stmt", 1346); Val _tr = c_gen_stmt(); rt_trace_pop(); _tr; });
}
g_hot_pos = 2756613;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_gen_block(void *env, Val *args) { (void)env; (void)args; return c_gen_block(); }
static Fn fob_c_gen_block = {wrap_c_gen_block, 0, 0, 0, "gen_block"};
static Val c_gen_block2() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 2764805;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit("{"), "=="), rt_cmp(g_gtype, v_int(4), "==")))) {
g_hot_pos = 2766857;
({ rt_trace_push("scan", 1352); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2768905;
while (rt_truth(rt_and(rt_and(rt_cmp(g_gtype, v_int(5), "!="), rt_not(g_gfail)), rt_not(rt_and(rt_cmp(g_gtok, v_str_lit("}"), "=="), rt_cmp(g_gtype, v_int(4), "==")))))) {
g_hot_pos = 2770957;
if (rt_truth(rt_or(rt_cmp(g_gtype, v_int(6), "=="), rt_cmp(g_gtype, v_int(7), "==")))) {
g_hot_pos = 2773009;
({ rt_trace_push("scan", 1355); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 2775053;
({ rt_trace_push("gen_stmt", 1356); Val _tr = c_gen_stmt(); rt_trace_pop(); _tr; });
}
g_hot_pos = 2777097;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit("}"), "=="), rt_cmp(g_gtype, v_int(4), "==")))) {
g_hot_pos = 2779149;
({ rt_trace_push("scan", 1358); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
else {
g_hot_pos = 2783241;
({ rt_trace_push("gen_block", 1360); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
}
g_hot_pos = 2785285;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_gen_block2(void *env, Val *args) { (void)env; (void)args; return c_gen_block2(); }
static Fn fob_c_gen_block2 = {wrap_c_gen_block2, 0, 0, 0, "gen_block2"};
static Val c_gen_stmt() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 2793477;
Val *l_t = rt_box_new(g_gtok);
g_hot_pos = 2795525;
if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
g_hot_pos = 2797577;
{
Val _p6_0 = g_gname;
Val _p6_1 = v_str_lit(": 第");
Val _p6_2 = ({ rt_trace_push("mi_line_at", 1366); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p6_3 = v_str_lit("行: 意外的缩进开始 pos=");
Val _p6_4 = g_gpos;
Val _p6_5 = v_str_lit(" tok=[");
Val _p6_6 = g_gtok;
Val _p6_7 = v_str_lit("] type=");
Val _p6_8 = g_gtype;
Val _p6_9 = v_str_lit(" ind=");
Val _p6_10 = g_gindstack;
rt_print_val(_p6_0); rt_print_sep(); rt_print_val(_p6_1); rt_print_sep(); rt_print_val(_p6_2); rt_print_sep(); rt_print_val(_p6_3); rt_print_sep(); rt_print_val(_p6_4); rt_print_sep(); rt_print_val(_p6_5); rt_print_sep(); rt_print_val(_p6_6); rt_print_sep(); rt_print_val(_p6_7); rt_print_sep(); rt_print_val(_p6_8); rt_print_sep(); rt_print_val(_p6_9); rt_print_sep(); rt_print_val(_p6_10); rt_print_nl();
}
g_hot_pos = 2799625;
g_gfail = v_bool(1);
g_hot_pos = 2801673;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2803717;
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
g_hot_pos = 2805769;
{
Val _p7_0 = g_gname;
Val _p7_1 = v_str_lit(": 第");
Val _p7_2 = ({ rt_trace_push("mi_line_at", 1370); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p7_3 = v_str_lit("行: 意外的缩进结束 pos=");
Val _p7_4 = g_gpos;
Val _p7_5 = v_str_lit(" tok=[");
Val _p7_6 = g_gtok;
Val _p7_7 = v_str_lit("] type=");
Val _p7_8 = g_gtype;
rt_print_val(_p7_0); rt_print_sep(); rt_print_val(_p7_1); rt_print_sep(); rt_print_val(_p7_2); rt_print_sep(); rt_print_val(_p7_3); rt_print_sep(); rt_print_val(_p7_4); rt_print_sep(); rt_print_val(_p7_5); rt_print_sep(); rt_print_val(_p7_6); rt_print_sep(); rt_print_val(_p7_7); rt_print_sep(); rt_print_val(_p7_8); rt_print_nl();
}
g_hot_pos = 2807817;
g_gfail = v_bool(1);
g_hot_pos = 2809865;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2822149;
Val *l_lnnow = rt_box_new(rt_sub(({ rt_trace_push("mi_line_at", 1378); Val _tr = c_mi_line_at(g_gtstart); rt_trace_pop(); _tr; }), g_gln_shift));
g_hot_pos = 2824197;
Val *l_fnow = rt_box_new(v_str_lit(""));
g_hot_pos = 2826245;
if (rt_truth(rt_cmp((*l_lnnow), v_int(1), "<"))) {
g_hot_pos = 2830345;
Val *l_seg = rt_box_new(({ rt_trace_push("mi_seg_lookup", 1383); Val _tr = c_mi_seg_lookup(({ rt_trace_push("mi_line_at", 1382); Val _tr = c_mi_line_at(g_gtstart); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; }));
g_hot_pos = 2832393;
if (rt_truth(rt_cmp((*l_seg), v_str_lit(""), "!="))) {
g_hot_pos = 2834445;
Val *l_spb = rt_box_new(({ rt_trace_push("strfind", 1385); Val _tr = c_strfind((*l_seg), v_str_lit("|")); rt_trace_pop(); _tr; }));
g_hot_pos = 2836493;
(*l_fnow) = rt_strcut((*l_seg), v_int(0), (*l_spb));
g_hot_pos = 2838541;
(*l_lnnow) = ({ rt_trace_push("mi_atoi", 1387); Val _tr = c_mi_atoi(rt_strcut((*l_seg), rt_add((*l_spb), v_int(1)), rt_len((*l_seg)))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 2842637;
(*l_lnnow) = v_int(0);
}
}
g_hot_pos = 2844677;
if (rt_truth(rt_cmp((*l_lnnow), v_int(1), "<"))) {
g_hot_pos = 2846729;
(*l_lnnow) = v_int(0);
}
g_hot_pos = 2848773;
Val *l_clnow = rt_box_new(v_int(0));
g_hot_pos = 2850821;
if (rt_truth(rt_cmp((*l_lnnow), v_int(1), ">="))) {
g_hot_pos = 2852873;
(*l_clnow) = ({ rt_trace_push("mi_col_at", 1395); Val _tr = c_mi_col_at(g_gtstart); rt_trace_pop(); _tr; });
g_hot_pos = 2856969;
Val *l_cb = rt_box_new(({ rt_trace_push("mi_bias_at", 1396); Val _tr = c_mi_bias_at(({ rt_trace_push("mi_line_at", 1395); Val _tr = c_mi_line_at(g_gtstart); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; }));
g_hot_pos = 2859017;
if (rt_truth(rt_cmp((*l_cb), v_int(0), ">"))) {
g_hot_pos = 2861069;
(*l_clnow) = rt_sub((*l_clnow), (*l_cb));
g_hot_pos = 2863117;
if (rt_truth(rt_cmp((*l_clnow), v_int(1), "<"))) {
g_hot_pos = 2865169;
(*l_clnow) = v_int(1);
}
}
}
g_hot_pos = 2867205;
Val *l_gpos_now = rt_box_new(rt_add(rt_mul((*l_lnnow), v_int(2048)), (*l_clnow)));
g_hot_pos = 2869253;
if (rt_truth(rt_cmp((*l_fnow), v_str_lit(""), "!="))) {
g_hot_pos = 2875401;
(*l_gpos_now) = rt_add(rt_mul(({ rt_trace_push("mi_file_id", 1404); Val _tr = c_mi_file_id((*l_fnow)); rt_trace_pop(); _tr; }), v_int(4194304)), (*l_gpos_now));
}
g_hot_pos = 2877445;
if (rt_truth(rt_not(g_gfast))) {
g_hot_pos = 2879497;
({ rt_trace_push("out", 1410); Val _tr = c_out(rt_add(rt_add(v_str_lit("g_hot_pos = "), rt_tostr((*l_gpos_now))), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
g_hot_pos = 2887685;
if (rt_truth(rt_cmp((*l_t), v_str_lit("asm"), "=="))) {
g_hot_pos = 2889737;
{
Val _p8_0 = g_gname;
Val _p8_1 = v_str_lit(": 第");
Val _p8_2 = ({ rt_trace_push("mi_line_at", 1411); Val _tr = c_mi_line_at(g_gtstart); rt_trace_pop(); _tr; });
Val _p8_3 = v_str_lit("行: 语法错误[E2099] asm 汇编块只由 native64 后端（n64c）编译");
rt_print_val(_p8_0); rt_print_sep(); rt_print_val(_p8_1); rt_print_sep(); rt_print_val(_p8_2); rt_print_sep(); rt_print_val(_p8_3); rt_print_nl();
}
g_hot_pos = 2891785;
rt_print_val(v_str_lit("  为什么：asm 块直接对应机器指令，解释器和 C 后端都没有它的语义，")); rt_print_nl();
g_hot_pos = 2893833;
rt_print_val(v_str_lit("          所以不是「暂时不支持」，而是这一层不实现。")); rt_print_nl();
g_hot_pos = 2895881;
rt_print_val(v_str_lit("  修复：改用 python Impor.py build --backend=n64c，或把这段改写成普通 Impor 代码。")); rt_print_nl();
g_hot_pos = 2897929;
rt_print_val(v_str_lit("  文档： docs/errors.md#E2099")); rt_print_nl();
g_hot_pos = 2899977;
g_gfail = v_bool(1);
g_hot_pos = 2902025;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2904069;
if (rt_truth(rt_cmp((*l_t), v_str_lit("var"), "=="))) {
g_hot_pos = 2906121;
({ rt_trace_push("scan", 1420); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2908169;
Val *l_name = rt_box_new(g_gtok);
g_hot_pos = 2910217;
({ rt_trace_push("scan", 1425); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2918409;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit(":"), "=="), rt_not(g_gprev_nl)))) {
g_hot_pos = 2920461;
Val *l_skipg = rt_box_new(v_int(0));
g_hot_pos = 2922509;
while (rt_truth(rt_and(rt_and(rt_and(rt_and(rt_cmp(g_gtok, v_str_lit("="), "!="), rt_not(g_gprev_nl)), rt_cmp(g_gtype, v_int(7), "!=")), rt_cmp(g_gtype, v_int(5), "!=")), rt_cmp((*l_skipg), v_int(16), "<")))) {
g_hot_pos = 2924561;
({ rt_trace_push("scan", 1429); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2926609;
(*l_skipg) = rt_add((*l_skipg), v_int(1));
}
}
g_hot_pos = 2928649;
Val *l_val = rt_box_new(v_str_lit("v_null()"));
g_hot_pos = 2930697;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
g_hot_pos = 2942989;
Val *l_leq = rt_box_new(rt_sub(({ rt_trace_push("mi_line_at", 1437); Val _tr = c_mi_line_at(g_gtstart); rt_trace_pop(); _tr; }), g_gln_shift));
g_hot_pos = 2945037;
({ rt_trace_push("scan", 1439); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2947085;
Val *l_lfirst = rt_box_new(rt_sub(({ rt_trace_push("mi_line_at", 1439); Val _tr = c_mi_line_at(g_gtstart); rt_trace_pop(); _tr; }), g_gln_shift));
g_hot_pos = 2949133;
if (rt_truth(rt_or(rt_or(rt_or(rt_cmp(g_gtype, v_int(5), "=="), rt_cmp(g_gtype, v_int(6), "==")), rt_cmp(g_gtype, v_int(7), "==")), rt_cmp((*l_lfirst), (*l_leq), ">")))) {
g_hot_pos = 2951185;
if (rt_truth(rt_cmp((*l_lfirst), (*l_leq), ">"))) {
g_hot_pos = 2953237;
(*l_leq) = rt_sub((*l_lfirst), v_int(1));
}
g_hot_pos = 2955281;
{
Val _p9_0 = g_gname;
Val _p9_1 = v_str_lit(": 第");
Val _p9_2 = (*l_leq);
Val _p9_3 = rt_add(rt_add(v_str_lit("行: 语法错误[E2003] var "), (*l_name)), v_str_lit(" 的 = 后面没有初始值"));
rt_print_val(_p9_0); rt_print_sep(); rt_print_val(_p9_1); rt_print_sep(); rt_print_val(_p9_2); rt_print_sep(); rt_print_val(_p9_3); rt_print_nl();
}
g_hot_pos = 2957329;
rt_print_val(v_str_lit("  为什么：`var 名字 =` 只写了等号，后面没有表达式；")); rt_print_nl();
g_hot_pos = 2959377;
rt_print_val(v_str_lit("          上一版会把下一行的语句当成初始值吞掉，生成未初始化的变量。")); rt_print_nl();
g_hot_pos = 2961425;
rt_print_val(rt_add(rt_add(rt_add(rt_add(v_str_lit("  修复：补一个值（var "), (*l_name)), v_str_lit(" = 0），或改用 var ")), (*l_name)), v_str_lit(" 只声明不赋值。"))); rt_print_nl();
g_hot_pos = 2963473;
rt_print_val(v_str_lit("  文档： docs/errors.md#E2003")); rt_print_nl();
g_hot_pos = 2965521;
g_gfail = v_bool(1);
g_hot_pos = 2967569;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2969613;
(*l_val) = ({ rt_trace_push("parse_expr", 1451); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
g_hot_pos = 2971657;
if (rt_truth(g_ginfunc)) {
g_hot_pos = 2973709;
g_glocals = rt_add(rt_add(g_glocals, (*l_name)), v_str_lit("|"));
g_hot_pos = 2975757;
({ rt_trace_push("out", 1454); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val *l_"), (*l_name)), v_str_lit(" = rt_box_new(")), (*l_val)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 2979853;
({ rt_trace_push("add_var", 1456); Val _tr = c_add_var((*l_name)); rt_trace_pop(); _tr; });
g_hot_pos = 2981901;
({ rt_trace_push("out", 1457); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_name)), v_str_lit(" = ")), (*l_val)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
g_hot_pos = 2983945;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 2985989;
if (rt_truth(rt_cmp((*l_t), v_str_lit("set"), "=="))) {
g_hot_pos = 2988041;
({ rt_trace_push("scan", 1460); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2990089;
Val *l_name = rt_box_new(g_gtok);
g_hot_pos = 2992137;
({ rt_trace_push("scan", 1462); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 2994185;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("["), "=="))) {
g_hot_pos = 2998285;
({ rt_trace_push("scan", 1465); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3000333;
Val *l_sidx = rt_box_new(({ rt_trace_push("parse_expr", 1466); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 3002381;
({ rt_trace_push("expect_op", 1467); Val _tr = c_expect_op(v_str_lit("]")); rt_trace_pop(); _tr; });
g_hot_pos = 3004429;
({ rt_trace_push("expect_op", 1468); Val _tr = c_expect_op(v_str_lit("=")); rt_trace_pop(); _tr; });
g_hot_pos = 3006477;
Val *l_sval = rt_box_new(({ rt_trace_push("parse_expr", 1469); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 3008525;
Val *l_sexpr = rt_box_new(v_str_lit(""));
g_hot_pos = 3010573;
if (rt_truth(rt_or(rt_cmp((*l_name), v_str_lit("self"), "=="), rt_cmp((*l_name), v_str_lit("this"), "==")))) {
g_hot_pos = 3012625;
(*l_sexpr) = v_str_lit("self");
}
else {
g_hot_pos = 3016721;
if (rt_truth(rt_and(g_ginfunc, rt_cmp(({ rt_trace_push("strfind", 1473); Val _tr = c_strfind(rt_add(v_str_lit("|"), g_glocals), rt_add(rt_add(v_str_lit("|"), (*l_name)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), ">=")))) {
g_hot_pos = 3018773;
(*l_sexpr) = ({ rt_trace_push("var_ref", 1475); Val _tr = c_var_ref((*l_name)); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3022869;
if (rt_truth(rt_not(g_ginfunc))) {
g_hot_pos = 3024921;
({ rt_trace_push("add_var", 1478); Val _tr = c_add_var((*l_name)); rt_trace_pop(); _tr; });
}
g_hot_pos = 3026965;
(*l_sexpr) = rt_add(v_str_lit("g_"), (*l_name));
}
}
g_hot_pos = 3029005;
({ rt_trace_push("out", 1480); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_arr_set("), (*l_sexpr)), v_str_lit(", ")), (*l_sidx)), v_str_lit(", ")), (*l_sval)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3033101;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("."), "=="))) {
g_hot_pos = 3037201;
({ rt_trace_push("scan", 1484); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3039249;
Val *l_prop = rt_box_new(g_gtok);
g_hot_pos = 3041297;
({ rt_trace_push("scan", 1486); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3043345;
({ rt_trace_push("expect_op", 1487); Val _tr = c_expect_op(v_str_lit("=")); rt_trace_pop(); _tr; });
g_hot_pos = 3045393;
Val *l_pval = rt_box_new(({ rt_trace_push("parse_expr", 1488); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 3047441;
Val *l_oexpr = rt_box_new(v_str_lit(""));
g_hot_pos = 3049489;
if (rt_truth(rt_or(rt_cmp((*l_name), v_str_lit("self"), "=="), rt_cmp((*l_name), v_str_lit("this"), "==")))) {
g_hot_pos = 3051541;
(*l_oexpr) = v_str_lit("self");
}
else {
g_hot_pos = 3055637;
if (rt_truth(rt_and(g_ginfunc, rt_cmp(({ rt_trace_push("strfind", 1492); Val _tr = c_strfind(rt_add(v_str_lit("|"), g_glocals), rt_add(rt_add(v_str_lit("|"), (*l_name)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), ">=")))) {
g_hot_pos = 3057689;
(*l_oexpr) = rt_add(({ rt_trace_push("var_ref", 1493); Val _tr = c_var_ref((*l_name)); rt_trace_pop(); _tr; }), v_str_lit(".o"));
}
else {
g_hot_pos = 3061785;
if (rt_truth(rt_not(g_ginfunc))) {
g_hot_pos = 3063837;
({ rt_trace_push("add_var", 1497); Val _tr = c_add_var((*l_name)); rt_trace_pop(); _tr; });
}
g_hot_pos = 3065881;
(*l_oexpr) = rt_add(rt_add(v_str_lit("g_"), (*l_name)), v_str_lit(".o"));
}
}
g_hot_pos = 3067921;
({ rt_trace_push("out", 1499); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_objset("), (*l_oexpr)), v_str_lit(", \"")), (*l_prop)), v_str_lit("\", ")), (*l_pval)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3072017;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "!="))) {
g_hot_pos = 3074069;
{
Val _p10_0 = g_gname;
Val _p10_1 = v_str_lit(": 第");
Val _p10_2 = ({ rt_trace_push("mi_line_at", 1501); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p10_3 = v_str_lit("行: set 缺 =");
rt_print_val(_p10_0); rt_print_sep(); rt_print_val(_p10_1); rt_print_sep(); rt_print_val(_p10_2); rt_print_sep(); rt_print_val(_p10_3); rt_print_nl();
}
g_hot_pos = 3076117;
rt_exit(v_int(1));
}
g_hot_pos = 3078161;
({ rt_trace_push("scan", 1504); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3080209;
Val *l_val = rt_box_new(({ rt_trace_push("parse_expr", 1505); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 3082257;
if (rt_truth(rt_and(g_ginfunc, rt_cmp(({ rt_trace_push("strfind", 1505); Val _tr = c_strfind(rt_add(v_str_lit("|"), g_glocals), rt_add(rt_add(v_str_lit("|"), (*l_name)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), ">=")))) {
g_hot_pos = 3084309;
({ rt_trace_push("out", 1507); Val _tr = c_out(rt_add(rt_add(rt_add(({ rt_trace_push("var_ref", 1506); Val _tr = c_var_ref((*l_name)); rt_trace_pop(); _tr; }), v_str_lit(" = ")), (*l_val)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3088405;
if (rt_truth(rt_not(g_ginfunc))) {
g_hot_pos = 3090457;
({ rt_trace_push("add_var", 1510); Val _tr = c_add_var((*l_name)); rt_trace_pop(); _tr; });
}
g_hot_pos = 3092501;
({ rt_trace_push("out", 1511); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_name)), v_str_lit(" = ")), (*l_val)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
}
}
g_hot_pos = 3094537;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3096581;
if (rt_truth(rt_cmp((*l_t), v_str_lit("print"), "=="))) {
g_hot_pos = 3098633;
({ rt_trace_push("scan", 1514); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3100681;
({ rt_trace_push("expect_op", 1515); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
g_hot_pos = 3102729;
Val *l_narg = rt_box_new(v_int(0));
g_hot_pos = 3104777;
Val *l_jn = rt_box_new(v_str_lit(""));
g_hot_pos = 3106825;
Val *l_jsep = rt_box_new(v_str_lit("@#@"));
g_hot_pos = 3108873;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
g_hot_pos = 3110925;
while (rt_truth(v_int(1))) {
g_hot_pos = 3112977;
Val *l_e = rt_box_new(({ rt_trace_push("parse_expr", 1523); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 3119121;
Val *l_mark = rt_box_new(v_str_lit("0:"));
g_hot_pos = 3121169;
if (rt_truth(g_gint)) {
g_hot_pos = 3123221;
(*l_mark) = v_str_lit("1:");
}
g_hot_pos = 3125265;
if (rt_truth(rt_cmp((*l_narg), v_int(0), ">"))) {
g_hot_pos = 3127317;
(*l_jn) = rt_add((*l_jn), (*l_jsep));
}
g_hot_pos = 3129361;
(*l_jn) = rt_add(rt_add((*l_jn), (*l_mark)), (*l_e));
g_hot_pos = 3131409;
(*l_narg) = rt_add((*l_narg), v_int(1));
g_hot_pos = 3133457;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 3135509;
({ rt_trace_push("scan", 1532); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3139605;
break;
}
}
}
g_hot_pos = 3141641;
({ rt_trace_push("expect_op", 1535); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 3143689;
if (rt_truth(rt_cmp((*l_narg), v_int(1), ">"))) {
g_hot_pos = 3151885;
g_gtmp = rt_add(g_gtmp, v_int(1));
g_hot_pos = 3153933;
Val *l_ptg = rt_box_new(rt_tostr(g_gtmp));
g_hot_pos = 3155981;
({ rt_trace_push("out", 1542); Val _tr = c_out(v_str_lit("{\n")); rt_trace_pop(); _tr; });
g_hot_pos = 3158029;
Val *l_pi = rt_box_new(v_int(0));
g_hot_pos = 3160077;
Val *l_rest = rt_box_new((*l_jn));
g_hot_pos = 3162125;
Val *l_nint = rt_box_new(v_int(0));
g_hot_pos = 3164173;
while (rt_truth(v_int(1))) {
g_hot_pos = 3166225;
Val *l_p = rt_box_new(({ rt_trace_push("strfind", 1547); Val _tr = c_strfind((*l_rest), (*l_jsep)); rt_trace_pop(); _tr; }));
g_hot_pos = 3168273;
Val *l_piece = rt_box_new((*l_rest));
g_hot_pos = 3170321;
if (rt_truth(rt_cmp((*l_p), v_int(0), ">="))) {
g_hot_pos = 3172373;
(*l_piece) = rt_strcut((*l_rest), v_int(0), (*l_p));
g_hot_pos = 3174421;
(*l_rest) = rt_strcut((*l_rest), rt_add((*l_p), rt_len((*l_jsep))), rt_len((*l_rest)));
}
g_hot_pos = 3176465;
Val *l_isint = rt_box_new(v_bool(0));
g_hot_pos = 3178513;
if (rt_truth(rt_cmp(rt_strcut((*l_piece), v_int(0), v_int(1)), v_str_lit("1"), "=="))) {
g_hot_pos = 3180565;
(*l_isint) = v_bool(1);
}
g_hot_pos = 3182609;
(*l_piece) = rt_strcut((*l_piece), v_int(2), rt_len((*l_piece)));
g_hot_pos = 3184657;
if (rt_truth((*l_isint))) {
g_hot_pos = 3186709;
({ rt_trace_push("out", 1557); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("long long _p"), (*l_ptg)), v_str_lit("_")), rt_tostr((*l_pi))), v_str_lit(" = ")), (*l_piece)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3190805;
({ rt_trace_push("out", 1559); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val _p"), (*l_ptg)), v_str_lit("_")), rt_tostr((*l_pi))), v_str_lit(" = ")), (*l_piece)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
g_hot_pos = 3192849;
(*l_pi) = rt_add((*l_pi), v_int(1));
g_hot_pos = 3194897;
if (rt_truth(rt_cmp((*l_p), v_int(0), "<"))) {
g_hot_pos = 3196949;
break;
}
}
g_hot_pos = 3198989;
(*l_nint) = (*l_pi);
g_hot_pos = 3201037;
Val *l_pk = rt_box_new(v_int(0));
g_hot_pos = 3203085;
Val *l_rest2 = rt_box_new((*l_jn));
g_hot_pos = 3205133;
while (rt_truth(rt_cmp((*l_pk), (*l_nint), "<"))) {
g_hot_pos = 3207185;
Val *l_p2 = rt_box_new(({ rt_trace_push("strfind", 1567); Val _tr = c_strfind((*l_rest2), (*l_jsep)); rt_trace_pop(); _tr; }));
g_hot_pos = 3209233;
Val *l_pc = rt_box_new((*l_rest2));
g_hot_pos = 3211281;
if (rt_truth(rt_cmp((*l_p2), v_int(0), ">="))) {
g_hot_pos = 3213333;
(*l_pc) = rt_strcut((*l_rest2), v_int(0), (*l_p2));
g_hot_pos = 3215381;
(*l_rest2) = rt_strcut((*l_rest2), rt_add((*l_p2), rt_len((*l_jsep))), rt_len((*l_rest2)));
}
g_hot_pos = 3217425;
Val *l_isint2 = rt_box_new(v_bool(0));
g_hot_pos = 3219473;
if (rt_truth(rt_cmp(rt_strcut((*l_pc), v_int(0), v_int(1)), v_str_lit("1"), "=="))) {
g_hot_pos = 3221525;
(*l_isint2) = v_bool(1);
}
g_hot_pos = 3223569;
if (rt_truth(rt_cmp((*l_pk), v_int(0), ">"))) {
g_hot_pos = 3225621;
({ rt_trace_push("out", 1576); Val _tr = c_out(v_str_lit("rt_print_sep(); ")); rt_trace_pop(); _tr; });
}
g_hot_pos = 3227665;
if (rt_truth((*l_isint2))) {
g_hot_pos = 3229717;
({ rt_trace_push("out", 1578); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_print_i64(_p"), (*l_ptg)), v_str_lit("_")), rt_tostr((*l_pk))), v_str_lit("); "))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3233813;
({ rt_trace_push("out", 1580); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_print_val(_p"), (*l_ptg)), v_str_lit("_")), rt_tostr((*l_pk))), v_str_lit("); "))); rt_trace_pop(); _tr; });
}
g_hot_pos = 3235857;
(*l_pk) = rt_add((*l_pk), v_int(1));
g_hot_pos = 3237905;
if (rt_truth(rt_cmp((*l_p2), v_int(0), "<"))) {
g_hot_pos = 3239957;
break;
}
}
g_hot_pos = 3241997;
({ rt_trace_push("out", 1584); Val _tr = c_out(v_str_lit("rt_print_nl();\n")); rt_trace_pop(); _tr; });
g_hot_pos = 3244045;
({ rt_trace_push("out", 1585); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
g_hot_pos = 3246093;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3248137;
if (rt_truth(rt_cmp((*l_narg), v_int(1), "=="))) {
g_hot_pos = 3250189;
Val *l_s1 = rt_box_new((*l_jn));
g_hot_pos = 3252237;
Val *l_one = rt_box_new(rt_strcut((*l_s1), v_int(2), rt_len((*l_s1))));
g_hot_pos = 3254285;
if (rt_truth(rt_cmp(rt_strcut((*l_s1), v_int(0), v_int(1)), v_str_lit("1"), "=="))) {
g_hot_pos = 3256337;
({ rt_trace_push("out", 1591); Val _tr = c_out(rt_add(rt_add(v_str_lit("rt_print_i64("), (*l_one)), v_str_lit("); "))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3260433;
({ rt_trace_push("out", 1593); Val _tr = c_out(rt_add(rt_add(v_str_lit("rt_print_val("), (*l_one)), v_str_lit("); "))); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 3262473;
({ rt_trace_push("out", 1594); Val _tr = c_out(v_str_lit("rt_print_nl();\n")); rt_trace_pop(); _tr; });
g_hot_pos = 3264521;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3266565;
if (rt_truth(rt_cmp((*l_t), v_str_lit("enum"), "=="))) {
g_hot_pos = 3272713;
({ rt_trace_push("scan", 1599); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3274761;
Val *l_ename = rt_box_new(g_gtok);
g_hot_pos = 3276809;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 3278861;
{
Val _p11_0 = g_gname;
Val _p11_1 = v_str_lit(": 第");
Val _p11_2 = ({ rt_trace_push("mi_line_at", 1601); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p11_3 = v_str_lit("行: enum 后需要类型名");
rt_print_val(_p11_0); rt_print_sep(); rt_print_val(_p11_1); rt_print_sep(); rt_print_val(_p11_2); rt_print_sep(); rt_print_val(_p11_3); rt_print_nl();
}
g_hot_pos = 3280909;
g_gfail = v_bool(1);
g_hot_pos = 3282957;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3285001;
({ rt_trace_push("scan", 1605); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3287049;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
g_hot_pos = 3289101;
({ rt_trace_push("scan", 1607); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 3291145;
Val *l_ebrace = rt_box_new(v_bool(0));
g_hot_pos = 3293193;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("{"), "=="))) {
g_hot_pos = 3295245;
(*l_ebrace) = v_bool(1);
g_hot_pos = 3297293;
({ rt_trace_push("scan", 1611); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
g_hot_pos = 3301389;
({ rt_trace_push("scan", 1613); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3305485;
{
Val _p12_0 = g_gname;
Val _p12_1 = v_str_lit(": 第");
Val _p12_2 = ({ rt_trace_push("mi_line_at", 1614); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p12_3 = v_str_lit("行: enum 需要缩进块或大括号块");
rt_print_val(_p12_0); rt_print_sep(); rt_print_val(_p12_1); rt_print_sep(); rt_print_val(_p12_2); rt_print_sep(); rt_print_val(_p12_3); rt_print_nl();
}
g_hot_pos = 3307533;
g_gfail = v_bool(1);
g_hot_pos = 3309581;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3311625;
Val *l_edefault = rt_box_new(v_int(0));
g_hot_pos = 3313673;
Val *l_ecount = rt_box_new(v_int(0));
g_hot_pos = 3315721;
while (rt_truth(rt_not(g_gfail))) {
g_hot_pos = 3317773;
if (rt_truth(rt_and((*l_ebrace), rt_cmp(g_gtok, v_str_lit("}"), "==")))) {
g_hot_pos = 3319825;
break;
}
g_hot_pos = 3321869;
if (rt_truth(rt_and(rt_not((*l_ebrace)), rt_or(rt_cmp(g_gtype, v_int(7), "=="), rt_cmp(g_gtype, v_int(5), "=="))))) {
g_hot_pos = 3323921;
break;
}
g_hot_pos = 3325965;
if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
g_hot_pos = 3328017;
({ rt_trace_push("scan", 1626); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3332113;
if (rt_truth(rt_or(rt_cmp(g_gtok, v_str_lit(","), "=="), rt_cmp(g_gtok, v_str_lit(";"), "==")))) {
g_hot_pos = 3334165;
({ rt_trace_push("scan", 1629); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3338261;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 3340313;
{
Val _p13_0 = g_gname;
Val _p13_1 = v_str_lit(": 第");
Val _p13_2 = ({ rt_trace_push("mi_line_at", 1631); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p13_3 = v_str_lit("行: enum 成员名应为标识符");
rt_print_val(_p13_0); rt_print_sep(); rt_print_val(_p13_1); rt_print_sep(); rt_print_val(_p13_2); rt_print_sep(); rt_print_val(_p13_3); rt_print_nl();
}
g_hot_pos = 3342361;
g_gfail = v_bool(1);
g_hot_pos = 3344409;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3346453;
Val *l_emem = rt_box_new(g_gtok);
g_hot_pos = 3348501;
({ rt_trace_push("scan", 1636); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3350549;
Val *l_ev = rt_box_new((*l_edefault));
g_hot_pos = 3352597;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
g_hot_pos = 3354649;
({ rt_trace_push("scan", 1639); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3356697;
Val *l_eneg = rt_box_new(v_bool(0));
g_hot_pos = 3358745;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("-"), "=="))) {
g_hot_pos = 3360797;
(*l_eneg) = v_bool(1);
g_hot_pos = 3362845;
({ rt_trace_push("scan", 1643); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 3364889;
if (rt_truth(rt_cmp(g_gtype, v_int(2), "!="))) {
g_hot_pos = 3366941;
{
Val _p14_0 = g_gname;
Val _p14_1 = v_str_lit(": 第");
Val _p14_2 = ({ rt_trace_push("mi_line_at", 1644); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p14_3 = v_str_lit("行: enum 成员值必须是整数字面量");
rt_print_val(_p14_0); rt_print_sep(); rt_print_val(_p14_1); rt_print_sep(); rt_print_val(_p14_2); rt_print_sep(); rt_print_val(_p14_3); rt_print_nl();
}
g_hot_pos = 3368989;
g_gfail = v_bool(1);
g_hot_pos = 3371037;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3373081;
(*l_ev) = rt_to_num(g_gtok);
g_hot_pos = 3375129;
if (rt_truth((*l_eneg))) {
g_hot_pos = 3377181;
(*l_ev) = rt_sub(v_int(0), (*l_ev));
}
g_hot_pos = 3379225;
({ rt_trace_push("scan", 1651); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 3381269;
Val *l_evname = rt_box_new(rt_add(rt_add(rt_add(v_str_lit("__enum_"), (*l_ename)), v_str_lit("_")), (*l_emem)));
g_hot_pos = 3383317;
if (rt_truth(g_ginfunc)) {
g_hot_pos = 3385369;
g_glocals = rt_add(rt_add(g_glocals, (*l_evname)), v_str_lit("|"));
g_hot_pos = 3387417;
({ rt_trace_push("out", 1655); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val *l_"), (*l_evname)), v_str_lit(" = rt_box_new(v_int(")), rt_tostr((*l_ev))), v_str_lit("));\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3391513;
({ rt_trace_push("add_var", 1657); Val _tr = c_add_var((*l_evname)); rt_trace_pop(); _tr; });
g_hot_pos = 3393561;
({ rt_trace_push("out", 1658); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_evname)), v_str_lit(" = v_int(")), rt_tostr((*l_ev))), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
g_hot_pos = 3395605;
(*l_edefault) = rt_add((*l_ev), v_int(1));
g_hot_pos = 3397653;
(*l_ecount) = rt_add((*l_ecount), v_int(1));
}
}
}
g_hot_pos = 3399689;
if (rt_truth(rt_cmp((*l_ecount), v_int(0), "=="))) {
g_hot_pos = 3401741;
{
Val _p15_0 = g_gname;
Val _p15_1 = v_str_lit(": 第");
Val _p15_2 = ({ rt_trace_push("mi_line_at", 1661); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p15_3 = v_str_lit("行: enum 至少需要一个成员");
rt_print_val(_p15_0); rt_print_sep(); rt_print_val(_p15_1); rt_print_sep(); rt_print_val(_p15_2); rt_print_sep(); rt_print_val(_p15_3); rt_print_nl();
}
g_hot_pos = 3403789;
g_gfail = v_bool(1);
g_hot_pos = 3405837;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3407881;
g_genum_types = rt_add(rt_add(g_genum_types, (*l_ename)), v_str_lit("|"));
g_hot_pos = 3409929;
if (rt_truth((*l_ebrace))) {
g_hot_pos = 3411981;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("}"), "!="))) {
g_hot_pos = 3414033;
{
Val _p16_0 = g_gname;
Val _p16_1 = v_str_lit(": 第");
Val _p16_2 = ({ rt_trace_push("mi_line_at", 1667); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p16_3 = v_str_lit("行: enum 缺少 } 闭合");
rt_print_val(_p16_0); rt_print_sep(); rt_print_val(_p16_1); rt_print_sep(); rt_print_val(_p16_2); rt_print_sep(); rt_print_val(_p16_3); rt_print_nl();
}
g_hot_pos = 3416081;
g_gfail = v_bool(1);
g_hot_pos = 3418129;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3420173;
({ rt_trace_push("scan", 1671); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 3422217;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3424261;
if (rt_truth(rt_cmp((*l_t), v_str_lit("struct"), "=="))) {
g_hot_pos = 3430409;
({ rt_trace_push("scan", 1676); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3432457;
Val *l_stname = rt_box_new(g_gtok);
g_hot_pos = 3434505;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 3436557;
{
Val _p17_0 = g_gname;
Val _p17_1 = v_str_lit(": 第");
Val _p17_2 = ({ rt_trace_push("mi_line_at", 1678); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p17_3 = v_str_lit("行: struct 后需要结构体名");
rt_print_val(_p17_0); rt_print_sep(); rt_print_val(_p17_1); rt_print_sep(); rt_print_val(_p17_2); rt_print_sep(); rt_print_val(_p17_3); rt_print_nl();
}
g_hot_pos = 3438605;
g_gfail = v_bool(1);
g_hot_pos = 3440653;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3442697;
({ rt_trace_push("scan", 1682); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3444745;
Val *l_sbrace = rt_box_new(v_bool(0));
g_hot_pos = 3446793;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("{"), "=="))) {
g_hot_pos = 3448845;
(*l_sbrace) = v_bool(1);
g_hot_pos = 3450893;
({ rt_trace_push("scan", 1686); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
g_hot_pos = 3454989;
({ rt_trace_push("scan", 1688); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3459085;
{
Val _p18_0 = g_gname;
Val _p18_1 = v_str_lit(": 第");
Val _p18_2 = ({ rt_trace_push("mi_line_at", 1689); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p18_3 = v_str_lit("行: struct 需要缩进块或大括号块");
rt_print_val(_p18_0); rt_print_sep(); rt_print_val(_p18_1); rt_print_sep(); rt_print_val(_p18_2); rt_print_sep(); rt_print_val(_p18_3); rt_print_nl();
}
g_hot_pos = 3461133;
g_gfail = v_bool(1);
g_hot_pos = 3463181;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3465225;
Val *l_sfiedefs = rt_box_new(v_str_lit(""));
g_hot_pos = 3467273;
Val *l_sinit = rt_box_new(v_str_lit(""));
g_hot_pos = 3469321;
Val *l_snf = rt_box_new(v_int(0));
g_hot_pos = 3471369;
while (rt_truth(rt_not(g_gfail))) {
g_hot_pos = 3473421;
if (rt_truth(rt_and((*l_sbrace), rt_cmp(g_gtok, v_str_lit("}"), "==")))) {
g_hot_pos = 3475473;
break;
}
g_hot_pos = 3477517;
if (rt_truth(rt_and(rt_not((*l_sbrace)), rt_or(rt_cmp(g_gtype, v_int(7), "=="), rt_cmp(g_gtype, v_int(5), "=="))))) {
g_hot_pos = 3479569;
break;
}
g_hot_pos = 3481613;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(";"), "=="))) {
g_hot_pos = 3483665;
({ rt_trace_push("scan", 1702); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3487761;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("var"), "=="))) {
g_hot_pos = 3489813;
({ rt_trace_push("scan", 1705); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3491861;
Val *l_sfname = rt_box_new(g_gtok);
g_hot_pos = 3493909;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 3495961;
{
Val _p19_0 = g_gname;
Val _p19_1 = v_str_lit(": 第");
Val _p19_2 = ({ rt_trace_push("mi_line_at", 1707); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p19_3 = v_str_lit("行: struct 字段名应为标识符");
rt_print_val(_p19_0); rt_print_sep(); rt_print_val(_p19_1); rt_print_sep(); rt_print_val(_p19_2); rt_print_sep(); rt_print_val(_p19_3); rt_print_nl();
}
g_hot_pos = 3498009;
g_gfail = v_bool(1);
g_hot_pos = 3500057;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3502101;
({ rt_trace_push("scan", 1711); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3504149;
Val *l_sfval = rt_box_new(v_str_lit("v_null()"));
g_hot_pos = 3508245;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit(":"), "=="), rt_not(g_gprev_nl)))) {
g_hot_pos = 3510297;
Val *l_sfg = rt_box_new(v_int(0));
g_hot_pos = 3512345;
while (rt_truth(rt_and(rt_and(rt_and(rt_and(rt_cmp(g_gtok, v_str_lit("="), "!="), rt_not(g_gprev_nl)), rt_cmp(g_gtype, v_int(7), "!=")), rt_cmp(g_gtype, v_int(5), "!=")), rt_cmp((*l_sfg), v_int(16), "<")))) {
g_hot_pos = 3514397;
({ rt_trace_push("scan", 1717); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3516445;
(*l_sfg) = rt_add((*l_sfg), v_int(1));
}
}
g_hot_pos = 3518485;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
g_hot_pos = 3520537;
({ rt_trace_push("scan", 1720); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3522585;
(*l_sfval) = ({ rt_trace_push("parse_expr", 1721); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
g_hot_pos = 3524629;
(*l_sfiedefs) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_sfiedefs), v_str_lit("rt_objset(o, \"")), (*l_sfname)), v_str_lit("\", ")), (*l_sfval)), v_str_lit(");\n"));
g_hot_pos = 3526677;
(*l_sinit) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_sinit), v_str_lit("rt_objset(self, \"")), (*l_sfname)), v_str_lit("\", args[")), rt_tostr((*l_snf))), v_str_lit("]);\n"));
g_hot_pos = 3528725;
(*l_snf) = rt_add((*l_snf), v_int(1));
}
else {
g_hot_pos = 3532821;
{
Val _p20_0 = g_gname;
Val _p20_1 = v_str_lit(": 第");
Val _p20_2 = ({ rt_trace_push("mi_line_at", 1725); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p20_3 = v_str_lit("行: struct 体内只支持 var 字段 [");
Val _p20_4 = g_gtok;
Val _p20_5 = v_str_lit("]");
rt_print_val(_p20_0); rt_print_sep(); rt_print_val(_p20_1); rt_print_sep(); rt_print_val(_p20_2); rt_print_sep(); rt_print_val(_p20_3); rt_print_sep(); rt_print_val(_p20_4); rt_print_sep(); rt_print_val(_p20_5); rt_print_nl();
}
g_hot_pos = 3534869;
g_gfail = v_bool(1);
g_hot_pos = 3536917;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
}
}
g_hot_pos = 3538953;
if (rt_truth((*l_sbrace))) {
g_hot_pos = 3541005;
({ rt_trace_push("expect_op", 1730); Val _tr = c_expect_op(v_str_lit("}")); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3545101;
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
g_hot_pos = 3547153;
({ rt_trace_push("scan", 1733); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 3549193;
if (rt_truth(rt_cmp((*l_snf), v_int(0), "=="))) {
g_hot_pos = 3551245;
{
Val _p21_0 = g_gname;
Val _p21_1 = v_str_lit(": 第");
Val _p21_2 = ({ rt_trace_push("mi_line_at", 1734); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p21_3 = v_str_lit("行: struct 至少需要一个字段");
rt_print_val(_p21_0); rt_print_sep(); rt_print_val(_p21_1); rt_print_sep(); rt_print_val(_p21_2); rt_print_sep(); rt_print_val(_p21_3); rt_print_nl();
}
g_hot_pos = 3553293;
g_gfail = v_bool(1);
g_hot_pos = 3555341;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3557385;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("static Val m_")), (*l_stname)), v_str_lit("___init__(Obj *self, Val *args) {\n")), (*l_sinit)), v_str_lit("rt_leave_fn(); return v_null();\n}\n"));
g_hot_pos = 3559433;
Val *l_sfip = rt_box_new(v_str_lit("0"));
g_hot_pos = 3561481;
if (rt_truth(rt_cmp(rt_len((*l_sfiedefs)), v_int(0), ">"))) {
g_hot_pos = 3563533;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("static void fi_")), (*l_stname)), v_str_lit("(Obj *o) {\n")), (*l_sfiedefs)), v_str_lit("}\n"));
g_hot_pos = 3565581;
(*l_sfip) = rt_add(v_str_lit("fi_"), (*l_stname));
}
g_hot_pos = 3567625;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("static const Method mt_")), (*l_stname)), v_str_lit("[] = {{\"__init__\", m_")), (*l_stname)), v_str_lit("___init__}, {0, 0}};\n"));
g_hot_pos = 3569673;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("static ClassInfo ci_")), (*l_stname)), v_str_lit(" = {\"")), (*l_stname)), v_str_lit("\", \"")), (*l_stname)), v_str_lit("\", \"\", mt_")), (*l_stname)), v_str_lit(", ")), (*l_sfip)), v_str_lit("};\n"));
g_hot_pos = 3571721;
({ rt_trace_push("out", 1745); Val _tr = c_out(rt_add(rt_add(v_str_lit("reg_class(&ci_"), (*l_stname)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 3573769;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3575813;
if (rt_truth(rt_cmp((*l_t), v_str_lit("class"), "=="))) {
g_hot_pos = 3579913;
({ rt_trace_push("scan", 1749); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3581961;
Val *l_clsname = rt_box_new(g_gtok);
g_hot_pos = 3584009;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 3586061;
{
Val _p22_0 = g_gname;
Val _p22_1 = v_str_lit(": 第");
Val _p22_2 = ({ rt_trace_push("mi_line_at", 1751); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p22_3 = v_str_lit("行: class 后需要类名");
rt_print_val(_p22_0); rt_print_sep(); rt_print_val(_p22_1); rt_print_sep(); rt_print_val(_p22_2); rt_print_sep(); rt_print_val(_p22_3); rt_print_nl();
}
g_hot_pos = 3588109;
g_gfail = v_bool(1);
g_hot_pos = 3590157;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3592201;
({ rt_trace_push("scan", 1755); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3594249;
({ rt_trace_push("mi_skip_angle", 1756); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
g_hot_pos = 3596297;
Val *l_basename = rt_box_new(v_str_lit(""));
g_hot_pos = 3598345;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
g_hot_pos = 3600397;
({ rt_trace_push("scan", 1759); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3602445;
(*l_basename) = g_gtok;
g_hot_pos = 3604493;
({ rt_trace_push("scan", 1761); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3606541;
({ rt_trace_push("expect_op", 1762); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
}
g_hot_pos = 3608585;
if (rt_truth(rt_cmp(g_gtype, v_int(6), "!="))) {
g_hot_pos = 3610637;
{
Val _p23_0 = g_gname;
Val _p23_1 = v_str_lit(": 第");
Val _p23_2 = ({ rt_trace_push("mi_line_at", 1763); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p23_3 = v_str_lit("行: class 需要缩进块");
rt_print_val(_p23_0); rt_print_sep(); rt_print_val(_p23_1); rt_print_sep(); rt_print_val(_p23_2); rt_print_sep(); rt_print_val(_p23_3); rt_print_nl();
}
g_hot_pos = 3612685;
g_gfail = v_bool(1);
g_hot_pos = 3614733;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3616777;
({ rt_trace_push("scan", 1767); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3618825;
Val *l_mtlist = rt_box_new(v_str_lit(""));
g_hot_pos = 3620873;
Val *l_fiedefs = rt_box_new(v_str_lit(""));
g_hot_pos = 3622921;
g_gcur_cls = (*l_clsname);
g_hot_pos = 3624969;
while (rt_truth(rt_and(rt_and(rt_cmp(g_gtype, v_int(7), "!="), rt_cmp(g_gtype, v_int(5), "!=")), rt_not(g_gfail)))) {
g_hot_pos = 3627021;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("def"), "=="))) {
g_hot_pos = 3629073;
({ rt_trace_push("scan", 1773); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3631121;
Val *l_mname = rt_box_new(g_gtok);
g_hot_pos = 3633169;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 3635221;
{
Val _p24_0 = g_gname;
Val _p24_1 = v_str_lit(": 第");
Val _p24_2 = ({ rt_trace_push("mi_line_at", 1775); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p24_3 = v_str_lit("行: 方法名应为标识符");
rt_print_val(_p24_0); rt_print_sep(); rt_print_val(_p24_1); rt_print_sep(); rt_print_val(_p24_2); rt_print_sep(); rt_print_val(_p24_3); rt_print_nl();
}
g_hot_pos = 3637269;
g_gfail = v_bool(1);
g_hot_pos = 3639317;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3641361;
({ rt_trace_push("scan", 1779); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3643409;
({ rt_trace_push("mi_skip_angle", 1780); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
g_hot_pos = 3645457;
({ rt_trace_push("expect_op", 1781); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
g_hot_pos = 3647505;
Val *l_mplocals = rt_box_new(v_str_lit("self|"));
g_hot_pos = 3649553;
g_gparams = v_str_lit("");
g_hot_pos = 3651601;
Val *l_nparam = rt_box_new(v_int(0));
g_hot_pos = 3653649;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
g_hot_pos = 3655701;
while (rt_truth(v_int(1))) {
g_hot_pos = 3657753;
Val *l_pname = rt_box_new(g_gtok);
g_hot_pos = 3659801;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 3661853;
{
Val _p25_0 = g_gname;
Val _p25_1 = v_str_lit(": 第");
Val _p25_2 = ({ rt_trace_push("mi_line_at", 1788); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p25_3 = v_str_lit("行: 参数名应为标识符");
rt_print_val(_p25_0); rt_print_sep(); rt_print_val(_p25_1); rt_print_sep(); rt_print_val(_p25_2); rt_print_sep(); rt_print_val(_p25_3); rt_print_nl();
}
g_hot_pos = 3663901;
g_gfail = v_bool(1);
g_hot_pos = 3665949;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3667993;
g_gparams = rt_add(rt_add(g_gparams, (*l_pname)), v_str_lit(";"));
g_hot_pos = 3670041;
(*l_mplocals) = rt_add(rt_add((*l_mplocals), (*l_pname)), v_str_lit("|"));
g_hot_pos = 3672089;
(*l_nparam) = rt_add((*l_nparam), v_int(1));
g_hot_pos = 3674137;
({ rt_trace_push("scan", 1795); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3676185;
({ rt_trace_push("mi_skip_annot", 1796); Val _tr = c_mi_skip_annot(); rt_trace_pop(); _tr; });
g_hot_pos = 3678233;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 3680285;
({ rt_trace_push("scan", 1798); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3684381;
break;
}
}
}
g_hot_pos = 3686417;
({ rt_trace_push("expect_op", 1801); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 3688465;
({ rt_trace_push("mi_skip_ret", 1802); Val _tr = c_mi_skip_ret(); rt_trace_pop(); _tr; });
g_hot_pos = 3690513;
g_glocals = (*l_mplocals);
g_hot_pos = 3692561;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("static Val m_")), (*l_clsname)), v_str_lit("_")), (*l_mname)), v_str_lit("(Obj *self, Val *args) {\n"));
g_hot_pos = 3694609;
g_gmethod = v_bool(1);
g_hot_pos = 3696657;
g_ginfunc = v_bool(1);
g_hot_pos = 3698705;
({ rt_trace_push("gen_block", 1807); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
g_hot_pos = 3700753;
g_ginfunc = v_bool(0);
g_hot_pos = 3702801;
g_gmethod = v_bool(0);
g_hot_pos = 3704849;
g_gfuncs = rt_add(g_gfuncs, v_str_lit("rt_leave_fn(); return v_null();\n}\n"));
g_hot_pos = 3706897;
(*l_mtlist) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_mtlist), v_str_lit("{\"")), (*l_mname)), v_str_lit("\", m_")), (*l_clsname)), v_str_lit("_")), (*l_mname)), v_str_lit("}, "));
}
else {
g_hot_pos = 3710993;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("var"), "=="))) {
g_hot_pos = 3713045;
({ rt_trace_push("scan", 1814); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3715093;
Val *l_fname2 = rt_box_new(g_gtok);
g_hot_pos = 3717141;
({ rt_trace_push("scan", 1816); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3719189;
Val *l_fval = rt_box_new(v_str_lit("v_null()"));
g_hot_pos = 3723285;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit(":"), "=="), rt_not(g_gprev_nl)))) {
g_hot_pos = 3725337;
Val *l_cfg = rt_box_new(v_int(0));
g_hot_pos = 3727385;
while (rt_truth(rt_and(rt_and(rt_and(rt_and(rt_cmp(g_gtok, v_str_lit("="), "!="), rt_not(g_gprev_nl)), rt_cmp(g_gtype, v_int(7), "!=")), rt_cmp(g_gtype, v_int(5), "!=")), rt_cmp((*l_cfg), v_int(16), "<")))) {
g_hot_pos = 3729437;
({ rt_trace_push("scan", 1822); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3731485;
(*l_cfg) = rt_add((*l_cfg), v_int(1));
}
}
g_hot_pos = 3733525;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
g_hot_pos = 3735577;
({ rt_trace_push("scan", 1825); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3737625;
(*l_fval) = ({ rt_trace_push("parse_expr", 1826); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
g_hot_pos = 3739669;
(*l_fiedefs) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_fiedefs), v_str_lit("rt_objset(o, \"")), (*l_fname2)), v_str_lit("\", ")), (*l_fval)), v_str_lit(");\n"));
}
else {
g_hot_pos = 3743765;
{
Val _p26_0 = g_gname;
Val _p26_1 = v_str_lit(": 第");
Val _p26_2 = ({ rt_trace_push("mi_line_at", 1828); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p26_3 = v_str_lit("行: class 体内未知语句 [");
Val _p26_4 = g_gtok;
Val _p26_5 = v_str_lit("]");
rt_print_val(_p26_0); rt_print_sep(); rt_print_val(_p26_1); rt_print_sep(); rt_print_val(_p26_2); rt_print_sep(); rt_print_val(_p26_3); rt_print_sep(); rt_print_val(_p26_4); rt_print_sep(); rt_print_val(_p26_5); rt_print_nl();
}
g_hot_pos = 3745813;
g_gfail = v_bool(1);
g_hot_pos = 3747861;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
}
}
g_hot_pos = 3749897;
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
g_hot_pos = 3751949;
({ rt_trace_push("scan", 1833); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 3753993;
Val *l_fip = rt_box_new(v_str_lit("0"));
g_hot_pos = 3756041;
if (rt_truth(rt_cmp(rt_len((*l_fiedefs)), v_int(0), ">"))) {
g_hot_pos = 3758093;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("static void fi_")), (*l_clsname)), v_str_lit("(Obj *o) {\n")), (*l_fiedefs)), v_str_lit("}\n"));
g_hot_pos = 3760141;
(*l_fip) = rt_add(v_str_lit("fi_"), (*l_clsname));
}
g_hot_pos = 3762185;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("static const Method mt_")), (*l_clsname)), v_str_lit("[] = {")), (*l_mtlist)), v_str_lit("{0, 0}};\n"));
g_hot_pos = 3764233;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("static ClassInfo ci_")), (*l_clsname)), v_str_lit(" = {\"")), (*l_clsname)), v_str_lit("\", \"")), (*l_clsname)), v_str_lit("\", \"")), (*l_basename)), v_str_lit("\", mt_")), (*l_clsname)), v_str_lit(", ")), (*l_fip)), v_str_lit("};\n"));
g_hot_pos = 3766281;
({ rt_trace_push("out", 1840); Val _tr = c_out(rt_add(rt_add(v_str_lit("reg_class(&ci_"), (*l_clsname)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 3768329;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3772421;
if (rt_truth(rt_and(rt_cmp((*l_t), v_str_lit("def"), "=="), g_ginfunc))) {
g_hot_pos = 3774473;
if (rt_truth(g_gmethod)) {
g_hot_pos = 3776525;
{
Val _p27_0 = g_gname;
Val _p27_1 = v_str_lit(": 第");
Val _p27_2 = ({ rt_trace_push("mi_line_at", 1844); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p27_3 = v_str_lit("行: 方法内暂不支持嵌套函数");
rt_print_val(_p27_0); rt_print_sep(); rt_print_val(_p27_1); rt_print_sep(); rt_print_val(_p27_2); rt_print_sep(); rt_print_val(_p27_3); rt_print_nl();
}
g_hot_pos = 3778573;
g_gfail = v_bool(1);
g_hot_pos = 3780621;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3782665;
if (rt_truth(rt_cmp(g_gclosure_depth, v_int(0), ">"))) {
g_hot_pos = 3784717;
{
Val _p28_0 = g_gname;
Val _p28_1 = v_str_lit(": 第");
Val _p28_2 = ({ rt_trace_push("mi_line_at", 1848); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p28_3 = v_str_lit("行: 暂不支持两层以上嵌套函数");
rt_print_val(_p28_0); rt_print_sep(); rt_print_val(_p28_1); rt_print_sep(); rt_print_val(_p28_2); rt_print_sep(); rt_print_val(_p28_3); rt_print_nl();
}
g_hot_pos = 3786765;
g_gfail = v_bool(1);
g_hot_pos = 3788813;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3790857;
({ rt_trace_push("scan", 1852); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3792905;
Val *l_cfn = rt_box_new(g_gtok);
g_hot_pos = 3794953;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 3797005;
{
Val _p29_0 = g_gname;
Val _p29_1 = v_str_lit(": 第");
Val _p29_2 = ({ rt_trace_push("mi_line_at", 1854); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p29_3 = v_str_lit("行: def 后需要函数名");
rt_print_val(_p29_0); rt_print_sep(); rt_print_val(_p29_1); rt_print_sep(); rt_print_val(_p29_2); rt_print_sep(); rt_print_val(_p29_3); rt_print_nl();
}
g_hot_pos = 3799053;
g_gfail = v_bool(1);
g_hot_pos = 3801101;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3803145;
({ rt_trace_push("scan", 1858); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3805193;
({ rt_trace_push("mi_skip_angle", 1859); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
g_hot_pos = 3807241;
({ rt_trace_push("expect_op", 1860); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
g_hot_pos = 3809289;
Val *l_cparams = rt_box_new(v_str_lit(""));
g_hot_pos = 3811337;
Val *l_cplist = rt_box_new(v_str_lit(""));
g_hot_pos = 3813385;
Val *l_cnp = rt_box_new(v_int(0));
g_hot_pos = 3815433;
Val *l_outer_locals = rt_box_new(g_glocals);
g_hot_pos = 3817481;
g_glocals = v_str_lit("");
g_hot_pos = 3819529;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
g_hot_pos = 3821581;
while (rt_truth(v_int(1))) {
g_hot_pos = 3823633;
Val *l_cp = rt_box_new(g_gtok);
g_hot_pos = 3825681;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 3827733;
{
Val _p30_0 = g_gname;
Val _p30_1 = v_str_lit(": 第");
Val _p30_2 = ({ rt_trace_push("mi_line_at", 1869); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p30_3 = v_str_lit("行: 参数名应为标识符");
rt_print_val(_p30_0); rt_print_sep(); rt_print_val(_p30_1); rt_print_sep(); rt_print_val(_p30_2); rt_print_sep(); rt_print_val(_p30_3); rt_print_nl();
}
g_hot_pos = 3829781;
g_gfail = v_bool(1);
g_hot_pos = 3831829;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3833873;
if (rt_truth(rt_cmp((*l_cnp), v_int(0), ">"))) {
g_hot_pos = 3835925;
(*l_cparams) = rt_add((*l_cparams), v_str_lit(", "));
}
g_hot_pos = 3837969;
(*l_cparams) = rt_add(rt_add((*l_cparams), v_str_lit("Val l_")), (*l_cp));
g_hot_pos = 3840017;
(*l_cplist) = rt_add(rt_add((*l_cplist), (*l_cp)), v_str_lit("|"));
g_hot_pos = 3842065;
g_glocals = rt_add(rt_add(g_glocals, (*l_cp)), v_str_lit("|"));
g_hot_pos = 3844113;
(*l_cnp) = rt_add((*l_cnp), v_int(1));
g_hot_pos = 3846161;
({ rt_trace_push("scan", 1879); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3848209;
({ rt_trace_push("mi_skip_annot", 1880); Val _tr = c_mi_skip_annot(); rt_trace_pop(); _tr; });
g_hot_pos = 3850257;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 3852309;
({ rt_trace_push("scan", 1882); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3856405;
break;
}
}
}
g_hot_pos = 3858441;
({ rt_trace_push("expect_op", 1885); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 3860489;
({ rt_trace_push("mi_skip_ret", 1887); Val _tr = c_mi_skip_ret(); rt_trace_pop(); _tr; });
g_hot_pos = 3864585;
Val *l_caps = rt_box_new((*l_outer_locals));
g_hot_pos = 3866633;
Val *l_capn = rt_box_new(({ rt_trace_push("env_count", 1889); Val _tr = c_env_count((*l_caps)); rt_trace_pop(); _tr; }));
g_hot_pos = 3868681;
g_gclos_seq = rt_add(g_gclos_seq, v_int(1));
g_hot_pos = 3870729;
Val *l_cname = rt_box_new(rt_add(v_str_lit("clo"), rt_tostr(g_gclos_seq)));
g_hot_pos = 3872777;
g_gdecls = rt_add(rt_add(rt_add(g_gdecls, v_str_lit("static Val ")), (*l_cname)), v_str_lit("(void *_env, Val *_args);\n"));
g_hot_pos = 3874825;
Val *l_saved_funcs = rt_box_new(g_gfuncs);
g_hot_pos = 3876873;
Val *l_saved_caps = rt_box_new(g_gcaps);
g_hot_pos = 3878921;
Val *l_saved_method = rt_box_new(g_gmethod);
g_hot_pos = 3880969;
g_gfuncs = v_str_lit("");
g_hot_pos = 3883017;
g_gcaps = (*l_caps);
g_hot_pos = 3885065;
g_gmethod = v_bool(0);
g_hot_pos = 3887113;
g_gclosure_depth = rt_add(g_gclosure_depth, v_int(1));
g_hot_pos = 3889161;
g_gfuncs = rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("/* Impor 闭包：")), (*l_cfn)), v_str_lit(" */\n"));
g_hot_pos = 3891209;
g_gfuncs = rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("static Val ")), (*l_cname)), v_str_lit("(void *_env, Val *_args) {\n"));
g_hot_pos = 3893257;
Val *l_ci = rt_box_new(v_int(0));
g_hot_pos = 3895305;
Val *l_ccur = rt_box_new(v_str_lit(""));
g_hot_pos = 3897353;
Val *l_k = rt_box_new(v_int(0));
g_hot_pos = 3899401;
while (rt_truth(rt_cmp((*l_k), rt_len((*l_caps)), "<"))) {
g_hot_pos = 3901453;
if (rt_truth(rt_cmp(rt_strcut((*l_caps), (*l_k), rt_add((*l_k), v_int(1))), v_str_lit("|"), "=="))) {
g_hot_pos = 3903505;
if (rt_truth(rt_cmp(rt_len((*l_ccur)), v_int(0), ">"))) {
g_hot_pos = 3905557;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("Val *c_")), (*l_ccur)), v_str_lit(" = ((Val **)_env)[")), rt_tostr((*l_ci))), v_str_lit("];\n"));
g_hot_pos = 3907605;
(*l_ci) = rt_add((*l_ci), v_int(1));
}
g_hot_pos = 3909649;
(*l_ccur) = v_str_lit("");
}
else {
g_hot_pos = 3913745;
(*l_ccur) = rt_add((*l_ccur), rt_strcut((*l_caps), (*l_k), rt_add((*l_k), v_int(1))));
}
g_hot_pos = 3915789;
(*l_k) = rt_add((*l_k), v_int(1));
}
g_hot_pos = 3917833;
Val *l_pi = rt_box_new(v_int(0));
g_hot_pos = 3919881;
while (rt_truth(rt_cmp((*l_pi), (*l_cnp), "<"))) {
g_hot_pos = 3921933;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("Val *l_")), ({ rt_trace_push("list_at", 1915); Val _tr = c_list_at((*l_cplist), (*l_pi)); rt_trace_pop(); _tr; })), v_str_lit(" = rt_box_new(_args[")), rt_tostr((*l_pi))), v_str_lit("]);\n"));
g_hot_pos = 3923981;
(*l_pi) = rt_add((*l_pi), v_int(1));
}
g_hot_pos = 3926025;
({ rt_trace_push("gen_block", 1918); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
g_hot_pos = 3928073;
g_gfuncs = rt_add(g_gfuncs, v_str_lit("rt_leave_fn(); return v_null();\n}\n"));
g_hot_pos = 3930121;
g_gclosure = rt_add(g_gclosure, g_gfuncs);
g_hot_pos = 3932169;
g_gfuncs = (*l_saved_funcs);
g_hot_pos = 3934217;
g_gcaps = (*l_saved_caps);
g_hot_pos = 3936265;
g_gmethod = (*l_saved_method);
g_hot_pos = 3938313;
g_gclosure_depth = rt_sub(g_gclosure_depth, v_int(1));
g_hot_pos = 3940361;
g_glocals = rt_add(rt_add((*l_outer_locals), (*l_cfn)), v_str_lit("|"));
g_hot_pos = 3942409;
if (rt_truth(rt_cmp((*l_capn), v_int(0), ">"))) {
g_hot_pos = 3944461;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("Val *_env")), rt_tostr(g_gclos_seq)), v_str_lit("[")), rt_tostr((*l_capn))), v_str_lit("] = {")), ({ rt_trace_push("env_ptrs", 1926); Val _tr = c_env_ptrs((*l_caps)); rt_trace_pop(); _tr; })), v_str_lit("};\n"));
g_hot_pos = 3946509;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("Val l_")), (*l_cfn)), v_str_lit("_v = rt_fn_new(")), (*l_cname)), v_str_lit(", _env")), rt_tostr(g_gclos_seq)), v_str_lit(", ")), rt_tostr((*l_capn))), v_str_lit(", \"")), (*l_cfn)), v_str_lit("\", ")), rt_tostr((*l_cnp))), v_str_lit(");\n"));
}
else {
g_hot_pos = 3950605;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("Val l_")), (*l_cfn)), v_str_lit("_v = rt_fn_new(")), (*l_cname)), v_str_lit(", 0, 0, \"")), (*l_cfn)), v_str_lit("\", ")), rt_tostr((*l_cnp))), v_str_lit(");\n"));
}
g_hot_pos = 3952649;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("Val *l_")), (*l_cfn)), v_str_lit(" = rt_box_new(l_")), (*l_cfn)), v_str_lit("_v);\n"));
g_hot_pos = 3954697;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3956741;
if (rt_truth(rt_cmp((*l_t), v_str_lit("nonlocal"), "=="))) {
g_hot_pos = 3958793;
({ rt_trace_push("scan", 1934); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3960841;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("set"), "=="))) {
g_hot_pos = 3962893;
({ rt_trace_push("scan", 1936); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 3964937;
Val *l_nlname = rt_box_new(g_gtok);
g_hot_pos = 3966985;
({ rt_trace_push("scan", 1938); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3969033;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
g_hot_pos = 3971085;
({ rt_trace_push("scan", 1940); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3973133;
Val *l_nlval = rt_box_new(({ rt_trace_push("parse_expr", 1941); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 3975181;
if (rt_truth(rt_cmp(({ rt_trace_push("cap_index", 1941); Val _tr = c_cap_index((*l_nlname)); rt_trace_pop(); _tr; }), v_int(0), ">="))) {
g_hot_pos = 3977233;
({ rt_trace_push("out", 1943); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("(*c_"), (*l_nlname)), v_str_lit(") = ")), (*l_nlval)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 3981329;
{
Val _p31_0 = g_gname;
Val _p31_1 = v_str_lit(": 第");
Val _p31_2 = ({ rt_trace_push("mi_line_at", 1944); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p31_3 = v_str_lit("行: nonlocal 只能指向外层局部：");
Val _p31_4 = (*l_nlname);
rt_print_val(_p31_0); rt_print_sep(); rt_print_val(_p31_1); rt_print_sep(); rt_print_val(_p31_2); rt_print_sep(); rt_print_val(_p31_3); rt_print_sep(); rt_print_val(_p31_4); rt_print_nl();
}
g_hot_pos = 3983377;
g_gfail = v_bool(1);
g_hot_pos = 3985425;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
}
g_hot_pos = 3987465;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 3989509;
if (rt_truth(rt_cmp((*l_t), v_str_lit("global"), "=="))) {
g_hot_pos = 3991561;
({ rt_trace_push("scan", 1950); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 3993609;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("set"), "=="))) {
g_hot_pos = 3995661;
({ rt_trace_push("scan", 1952); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 3997705;
Val *l_glname = rt_box_new(g_gtok);
g_hot_pos = 3999753;
({ rt_trace_push("scan", 1954); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4001801;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("="), "=="))) {
g_hot_pos = 4003853;
({ rt_trace_push("scan", 1956); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4005901;
Val *l_glval = rt_box_new(({ rt_trace_push("parse_expr", 1957); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 4007949;
({ rt_trace_push("add_var", 1958); Val _tr = c_add_var((*l_glname)); rt_trace_pop(); _tr; });
g_hot_pos = 4009997;
({ rt_trace_push("out", 1959); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_glname)), v_str_lit(" = ")), (*l_glval)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
g_hot_pos = 4012041;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4014085;
if (rt_truth(rt_cmp((*l_t), v_str_lit("def"), "=="))) {
g_hot_pos = 4016137;
({ rt_trace_push("scan", 1962); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4018185;
Val *l_fname = rt_box_new(g_gtok);
g_hot_pos = 4020233;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 4022285;
{
Val _p32_0 = g_gname;
Val _p32_1 = v_str_lit(": 第");
Val _p32_2 = ({ rt_trace_push("mi_line_at", 1964); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p32_3 = v_str_lit("行: def 后需要函数名");
rt_print_val(_p32_0); rt_print_sep(); rt_print_val(_p32_1); rt_print_sep(); rt_print_val(_p32_2); rt_print_sep(); rt_print_val(_p32_3); rt_print_nl();
}
g_hot_pos = 4024333;
g_gfail = v_bool(1);
g_hot_pos = 4026381;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4028425;
({ rt_trace_push("scan", 1968); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4030473;
({ rt_trace_push("mi_skip_angle", 1969); Val _tr = c_mi_skip_angle(); rt_trace_pop(); _tr; });
g_hot_pos = 4032521;
({ rt_trace_push("expect_op", 1970); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
g_hot_pos = 4034569;
Val *l_params = rt_box_new(v_str_lit(""));
g_hot_pos = 4036617;
Val *l_fplist = rt_box_new(v_str_lit(""));
g_hot_pos = 4038665;
Val *l_nparam = rt_box_new(v_int(0));
g_hot_pos = 4040713;
g_glocals = v_str_lit("");
g_hot_pos = 4042761;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
g_hot_pos = 4044813;
while (rt_truth(v_int(1))) {
g_hot_pos = 4046865;
Val *l_pname = rt_box_new(g_gtok);
g_hot_pos = 4048913;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 4050965;
{
Val _p33_0 = g_gname;
Val _p33_1 = v_str_lit(": 第");
Val _p33_2 = ({ rt_trace_push("mi_line_at", 1978); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p33_3 = v_str_lit("行: 参数名应为标识符");
rt_print_val(_p33_0); rt_print_sep(); rt_print_val(_p33_1); rt_print_sep(); rt_print_val(_p33_2); rt_print_sep(); rt_print_val(_p33_3); rt_print_nl();
}
g_hot_pos = 4053013;
g_gfail = v_bool(1);
g_hot_pos = 4055061;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4057105;
if (rt_truth(rt_cmp((*l_nparam), v_int(0), ">"))) {
g_hot_pos = 4059157;
(*l_params) = rt_add((*l_params), v_str_lit(", "));
}
g_hot_pos = 4061201;
(*l_params) = rt_add(rt_add((*l_params), v_str_lit("Val p")), rt_tostr((*l_nparam)));
g_hot_pos = 4063249;
(*l_fplist) = rt_add(rt_add((*l_fplist), (*l_pname)), v_str_lit("|"));
g_hot_pos = 4065297;
g_glocals = rt_add(rt_add(g_glocals, (*l_pname)), v_str_lit("|"));
g_hot_pos = 4067345;
(*l_nparam) = rt_add((*l_nparam), v_int(1));
g_hot_pos = 4069393;
({ rt_trace_push("scan", 1988); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4071441;
({ rt_trace_push("mi_skip_annot", 1989); Val _tr = c_mi_skip_annot(); rt_trace_pop(); _tr; });
g_hot_pos = 4073489;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 4075541;
({ rt_trace_push("scan", 1991); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4079637;
break;
}
}
}
g_hot_pos = 4081673;
({ rt_trace_push("expect_op", 1994); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 4083721;
({ rt_trace_push("mi_skip_ret", 1995); Val _tr = c_mi_skip_ret(); rt_trace_pop(); _tr; });
g_hot_pos = 4085769;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("static Val c_")), (*l_fname)), v_str_lit("(")), (*l_params)), v_str_lit(") {\n"));
g_hot_pos = 4091913;
g_gfuncs = rt_add(g_gfuncs, v_str_lit("    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);\n"));
g_hot_pos = 4093961;
Val *l_fbi = rt_box_new(v_int(0));
g_hot_pos = 4096009;
while (rt_truth(rt_cmp((*l_fbi), (*l_nparam), "<"))) {
g_hot_pos = 4098061;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("Val *l_")), ({ rt_trace_push("list_at", 2001); Val _tr = c_list_at((*l_fplist), (*l_fbi)); rt_trace_pop(); _tr; })), v_str_lit(" = rt_box_new(p")), rt_tostr((*l_fbi))), v_str_lit(");\n"));
g_hot_pos = 4100109;
(*l_fbi) = rt_add((*l_fbi), v_int(1));
}
g_hot_pos = 4102153;
g_ginfunc = v_bool(1);
g_hot_pos = 4104201;
({ rt_trace_push("gen_block", 2005); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
g_hot_pos = 4106249;
g_ginfunc = v_bool(0);
g_hot_pos = 4108297;
g_gfuncs = rt_add(g_gfuncs, v_str_lit("rt_leave_fn(); return v_null();\n}\n"));
g_hot_pos = 4112393;
g_gdecls = rt_add(rt_add(rt_add(g_gdecls, v_str_lit("static Fn fob_c_")), (*l_fname)), v_str_lit(";\n"));
g_hot_pos = 4114441;
Val *l_argrefs = rt_box_new(v_str_lit(""));
g_hot_pos = 4116489;
Val *l_ai = rt_box_new(v_int(0));
g_hot_pos = 4118537;
while (rt_truth(rt_cmp((*l_ai), (*l_nparam), "<"))) {
g_hot_pos = 4120589;
if (rt_truth(rt_cmp((*l_ai), v_int(0), ">"))) {
g_hot_pos = 4122641;
(*l_argrefs) = rt_add((*l_argrefs), v_str_lit(", "));
}
g_hot_pos = 4124685;
(*l_argrefs) = rt_add(rt_add(rt_add((*l_argrefs), v_str_lit("args[")), rt_tostr((*l_ai))), v_str_lit("]"));
g_hot_pos = 4126733;
(*l_ai) = rt_add((*l_ai), v_int(1));
}
g_hot_pos = 4128777;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("static Val wrap_c_")), (*l_fname)), v_str_lit("(void *env, Val *args) { (void)env; (void)args; return c_")), (*l_fname)), v_str_lit("(")), (*l_argrefs)), v_str_lit("); }\n"));
g_hot_pos = 4130825;
g_gfuncs = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_gfuncs, v_str_lit("static Fn fob_c_")), (*l_fname)), v_str_lit(" = {wrap_c_")), (*l_fname)), v_str_lit(", 0, 0, ")), rt_tostr((*l_nparam))), v_str_lit(", \"")), (*l_fname)), v_str_lit("\"};\n"));
g_hot_pos = 4132873;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4134917;
if (rt_truth(rt_cmp((*l_t), v_str_lit("if"), "=="))) {
g_hot_pos = 4136969;
({ rt_trace_push("scan", 2021); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4139017;
Val *l_cond = rt_box_new(({ rt_trace_push("parse_expr", 2022); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 4141065;
if (rt_truth(g_gint)) {
g_hot_pos = 4143117;
({ rt_trace_push("out", 2024); Val _tr = c_out(rt_add(rt_add(v_str_lit("if ("), (*l_cond)), v_str_lit(") {\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4147213;
({ rt_trace_push("out", 2026); Val _tr = c_out(rt_add(rt_add(v_str_lit("if (rt_truth("), (*l_cond)), v_str_lit(")) {\n"))); rt_trace_pop(); _tr; });
}
g_hot_pos = 4149257;
({ rt_trace_push("gen_block", 2027); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
g_hot_pos = 4151305;
({ rt_trace_push("out", 2028); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4153353;
while (rt_truth(v_int(1))) {
g_hot_pos = 4155405;
if (rt_truth(rt_or(rt_cmp(g_gtok, v_str_lit("elif"), "=="), rt_cmp(g_gtok, v_str_lit("elseif"), "==")))) {
g_hot_pos = 4157457;
({ rt_trace_push("scan", 2031); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4159505;
Val *l_c2 = rt_box_new(({ rt_trace_push("parse_expr", 2032); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 4161553;
if (rt_truth(g_gint)) {
g_hot_pos = 4163605;
({ rt_trace_push("out", 2034); Val _tr = c_out(rt_add(rt_add(v_str_lit("else if ("), (*l_c2)), v_str_lit(") {\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4167701;
({ rt_trace_push("out", 2036); Val _tr = c_out(rt_add(rt_add(v_str_lit("else if (rt_truth("), (*l_c2)), v_str_lit(")) {\n"))); rt_trace_pop(); _tr; });
}
g_hot_pos = 4169745;
({ rt_trace_push("gen_block", 2037); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
g_hot_pos = 4171793;
({ rt_trace_push("out", 2038); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4175889;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("else"), "=="))) {
g_hot_pos = 4177941;
({ rt_trace_push("scan", 2041); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4179989;
({ rt_trace_push("out", 2042); Val _tr = c_out(v_str_lit("else {\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4182037;
({ rt_trace_push("gen_block", 2043); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
g_hot_pos = 4184085;
({ rt_trace_push("out", 2044); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4188181;
break;
}
}
}
g_hot_pos = 4190217;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4192261;
if (rt_truth(rt_cmp((*l_t), v_str_lit("while"), "=="))) {
g_hot_pos = 4194313;
({ rt_trace_push("scan", 2049); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4196361;
Val *l_cond = rt_box_new(({ rt_trace_push("parse_expr", 2050); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 4198409;
if (rt_truth(g_gint)) {
g_hot_pos = 4200461;
({ rt_trace_push("out", 2052); Val _tr = c_out(rt_add(rt_add(v_str_lit("while ("), (*l_cond)), v_str_lit(") {\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4204557;
({ rt_trace_push("out", 2054); Val _tr = c_out(rt_add(rt_add(v_str_lit("while (rt_truth("), (*l_cond)), v_str_lit(")) {\n"))); rt_trace_pop(); _tr; });
}
g_hot_pos = 4206601;
({ rt_trace_push("gen_block", 2055); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
g_hot_pos = 4208649;
({ rt_trace_push("out", 2056); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4210697;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4212741;
if (rt_truth(rt_cmp((*l_t), v_str_lit("return"), "=="))) {
g_hot_pos = 4214793;
({ rt_trace_push("scan", 2065); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4229129;
if (rt_truth(rt_or(rt_or(rt_cmp(g_gtype, v_int(5), "=="), rt_cmp(g_gtype, v_int(6), "==")), rt_cmp(g_gtype, v_int(7), "==")))) {
g_hot_pos = 4231181;
({ rt_trace_push("out", 2067); Val _tr = c_out(v_str_lit("rt_leave_fn();\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4233229;
({ rt_trace_push("out", 2068); Val _tr = c_out(v_str_lit("return v_null();\n")); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4237325;
({ rt_trace_push("out", 2070); Val _tr = c_out(rt_add(rt_add(v_str_lit("{ Val _imp_rv = "), ({ rt_trace_push("parse_expr", 2069); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; })), v_str_lit("; rt_leave_fn(); return _imp_rv; }\n"))); rt_trace_pop(); _tr; });
}
g_hot_pos = 4239369;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4241413;
if (rt_truth(rt_or(rt_or(rt_cmp((*l_t), v_str_lit("elif"), "=="), rt_cmp((*l_t), v_str_lit("elseif"), "==")), rt_cmp((*l_t), v_str_lit("else"), "==")))) {
g_hot_pos = 4243465;
{
Val _p34_0 = g_gname;
Val _p34_1 = v_str_lit(": 第");
Val _p34_2 = ({ rt_trace_push("mi_line_at", 2072); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p34_3 = v_str_lit("行: ");
Val _p34_4 = (*l_t);
Val _p34_5 = v_str_lit(" 需要紧跟在 if 块后");
rt_print_val(_p34_0); rt_print_sep(); rt_print_val(_p34_1); rt_print_sep(); rt_print_val(_p34_2); rt_print_sep(); rt_print_val(_p34_3); rt_print_sep(); rt_print_val(_p34_4); rt_print_sep(); rt_print_val(_p34_5); rt_print_nl();
}
g_hot_pos = 4245513;
g_gfail = v_bool(1);
g_hot_pos = 4247561;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4249605;
if (rt_truth(rt_cmp((*l_t), v_str_lit("break"), "=="))) {
g_hot_pos = 4251657;
({ rt_trace_push("scan", 2077); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4253705;
({ rt_trace_push("out", 2078); Val _tr = c_out(v_str_lit("break;\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4255753;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4257797;
if (rt_truth(rt_cmp((*l_t), v_str_lit("continue"), "=="))) {
g_hot_pos = 4259849;
({ rt_trace_push("scan", 2081); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4261897;
({ rt_trace_push("out", 2082); Val _tr = c_out(v_str_lit("continue;\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4263945;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4265989;
if (rt_truth(rt_or(rt_cmp((*l_t), v_str_lit("for"), "=="), rt_cmp((*l_t), v_str_lit("each"), "==")))) {
g_hot_pos = 4270089;
({ rt_trace_push("scan", 2086); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4272137;
Val *l_iv = rt_box_new(g_gtok);
g_hot_pos = 4274185;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 4276237;
{
Val _p35_0 = g_gname;
Val _p35_1 = v_str_lit(": 第");
Val _p35_2 = ({ rt_trace_push("mi_line_at", 2088); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p35_3 = v_str_lit("行: for/each 后需要迭代变量");
rt_print_val(_p35_0); rt_print_sep(); rt_print_val(_p35_1); rt_print_sep(); rt_print_val(_p35_2); rt_print_sep(); rt_print_val(_p35_3); rt_print_nl();
}
g_hot_pos = 4278285;
g_gfail = v_bool(1);
g_hot_pos = 4280333;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4282377;
({ rt_trace_push("scan", 2092); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4284425;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("in"), "!="))) {
g_hot_pos = 4286477;
{
Val _p36_0 = g_gname;
Val _p36_1 = v_str_lit(": 第");
Val _p36_2 = ({ rt_trace_push("mi_line_at", 2093); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p36_3 = v_str_lit("行: for/each 需要 in");
rt_print_val(_p36_0); rt_print_sep(); rt_print_val(_p36_1); rt_print_sep(); rt_print_val(_p36_2); rt_print_sep(); rt_print_val(_p36_3); rt_print_nl();
}
g_hot_pos = 4288525;
g_gfail = v_bool(1);
g_hot_pos = 4290573;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4292617;
({ rt_trace_push("scan", 2097); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4294665;
Val *l_ite = rt_box_new(v_str_lit(""));
g_hot_pos = 4296713;
Val *l_is_range = rt_box_new(v_bool(0));
g_hot_pos = 4298761;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("range"), "=="))) {
g_hot_pos = 4300813;
({ rt_trace_push("scan", 2101); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4302861;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "!="))) {
g_hot_pos = 4304913;
{
Val _p37_0 = g_gname;
Val _p37_1 = v_str_lit(": 第");
Val _p37_2 = ({ rt_trace_push("mi_line_at", 2102); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p37_3 = v_str_lit("行: range 需要 (");
rt_print_val(_p37_0); rt_print_sep(); rt_print_val(_p37_1); rt_print_sep(); rt_print_val(_p37_2); rt_print_sep(); rt_print_val(_p37_3); rt_print_nl();
}
g_hot_pos = 4306961;
g_gfail = v_bool(1);
g_hot_pos = 4309009;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4311053;
({ rt_trace_push("scan", 2108); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4317197;
Val *l_ra = rt_box_new(({ rt_trace_push("parse_expr", 2109); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 4319245;
Val *l_rb = rt_box_new(v_str_lit(""));
g_hot_pos = 4321293;
Val *l_rc = rt_box_new(v_str_lit(""));
g_hot_pos = 4323341;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 4325393;
({ rt_trace_push("scan", 2113); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4327441;
(*l_rb) = ({ rt_trace_push("parse_expr", 2114); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
g_hot_pos = 4329489;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 4331541;
({ rt_trace_push("scan", 2116); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4333589;
(*l_rc) = ({ rt_trace_push("parse_expr", 2117); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 4335629;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
g_hot_pos = 4337681;
{
Val _p38_0 = g_gname;
Val _p38_1 = v_str_lit(": 第");
Val _p38_2 = ({ rt_trace_push("mi_line_at", 2118); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p38_3 = v_str_lit("行: range 需要 )");
rt_print_val(_p38_0); rt_print_sep(); rt_print_val(_p38_1); rt_print_sep(); rt_print_val(_p38_2); rt_print_sep(); rt_print_val(_p38_3); rt_print_nl();
}
g_hot_pos = 4339729;
g_gfail = v_bool(1);
g_hot_pos = 4341777;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4343821;
({ rt_trace_push("scan", 2122); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4345869;
if (rt_truth(rt_cmp((*l_rb), v_str_lit(""), "=="))) {
g_hot_pos = 4352017;
(*l_ite) = rt_add(rt_add(v_str_lit("rt_range_count("), (*l_ra)), v_str_lit(")"));
g_hot_pos = 4354065;
(*l_is_range) = v_bool(1);
}
else {
g_hot_pos = 4358161;
if (rt_truth(rt_cmp((*l_rc), v_str_lit(""), "=="))) {
g_hot_pos = 4360213;
(*l_ite) = rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_range3("), (*l_ra)), v_str_lit(", ")), (*l_rb)), v_str_lit(", v_int(1))"));
}
else {
g_hot_pos = 4364309;
(*l_ite) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_range3("), (*l_ra)), v_str_lit(", ")), (*l_rb)), v_str_lit(", ")), (*l_rc)), v_str_lit(")"));
}
g_hot_pos = 4366353;
(*l_is_range) = v_bool(0);
}
}
else {
g_hot_pos = 4370445;
(*l_ite) = ({ rt_trace_push("parse_expr", 2135); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
g_hot_pos = 4372489;
g_gtmp = rt_add(g_gtmp, v_int(1));
g_hot_pos = 4374537;
Val *l_tag = rt_box_new(g_gtmp);
g_hot_pos = 4376585;
if (rt_truth(g_ginfunc)) {
g_hot_pos = 4382733;
({ rt_trace_push("out", 2141); Val _tr = c_out(v_str_lit("{\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4384781;
g_glocals = rt_add(rt_add(g_glocals, (*l_iv)), v_str_lit("|"));
g_hot_pos = 4386829;
({ rt_trace_push("out", 2143); Val _tr = c_out(rt_add(rt_add(v_str_lit("Val *l_"), (*l_iv)), v_str_lit(" = rt_box_new(v_null());\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4390925;
({ rt_trace_push("add_var", 2145); Val _tr = c_add_var((*l_iv)); rt_trace_pop(); _tr; });
}
g_hot_pos = 4392969;
if (rt_truth((*l_is_range))) {
g_hot_pos = 4395021;
({ rt_trace_push("out", 2147); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("long long _t"), rt_tostr((*l_tag))), v_str_lit("_n = ")), (*l_ite)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4397069;
({ rt_trace_push("out", 2148); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("for (long long _t"), rt_tostr((*l_tag))), v_str_lit("_i = 0; _t")), rt_tostr((*l_tag))), v_str_lit("_i < _t")), rt_tostr((*l_tag))), v_str_lit("_n; _t")), rt_tostr((*l_tag))), v_str_lit("_i++) {\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4399117;
if (rt_truth(g_ginfunc)) {
g_hot_pos = 4401169;
({ rt_trace_push("out", 2150); Val _tr = c_out(rt_add(rt_add(rt_add(({ rt_trace_push("var_ref", 2149); Val _tr = c_var_ref((*l_iv)); rt_trace_pop(); _tr; }), v_str_lit(" = v_int(_t")), rt_tostr((*l_tag))), v_str_lit("_i);\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4405265;
({ rt_trace_push("out", 2152); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_iv)), v_str_lit(" = v_int(_t")), rt_tostr((*l_tag))), v_str_lit("_i);\n"))); rt_trace_pop(); _tr; });
}
}
else {
g_hot_pos = 4409357;
({ rt_trace_push("out", 2154); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val _t"), rt_tostr((*l_tag))), v_str_lit("_a = ")), (*l_ite)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4411405;
({ rt_trace_push("out", 2155); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val _t"), rt_tostr((*l_tag))), v_str_lit("_k = (_t")), rt_tostr((*l_tag))), v_str_lit("_a.t == V_DICT) ? rt_dict_keys(_t")), rt_tostr((*l_tag))), v_str_lit("_a) : _t")), rt_tostr((*l_tag))), v_str_lit("_a;\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4413453;
({ rt_trace_push("out", 2156); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("for (long long _t"), rt_tostr((*l_tag))), v_str_lit("_i = 0; _t")), rt_tostr((*l_tag))), v_str_lit("_i < (_t")), rt_tostr((*l_tag))), v_str_lit("_k.t == V_ARR && _t")), rt_tostr((*l_tag))), v_str_lit("_k.a ? _t")), rt_tostr((*l_tag))), v_str_lit("_k.a->n : 0); _t")), rt_tostr((*l_tag))), v_str_lit("_i++) {\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4415501;
if (rt_truth(g_ginfunc)) {
g_hot_pos = 4417553;
({ rt_trace_push("out", 2158); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(({ rt_trace_push("var_ref", 2157); Val _tr = c_var_ref((*l_iv)); rt_trace_pop(); _tr; }), v_str_lit(" = rt_arr_get(_t")), rt_tostr((*l_tag))), v_str_lit("_k, v_int(_t")), rt_tostr((*l_tag))), v_str_lit("_i));\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4421649;
({ rt_trace_push("out", 2160); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_iv)), v_str_lit(" = rt_arr_get(_t")), rt_tostr((*l_tag))), v_str_lit("_k, v_int(_t")), rt_tostr((*l_tag))), v_str_lit("_i));\n"))); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 4423689;
({ rt_trace_push("gen_block2", 2161); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
g_hot_pos = 4425737;
({ rt_trace_push("out", 2162); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4427785;
if (rt_truth(g_ginfunc)) {
g_hot_pos = 4429837;
({ rt_trace_push("out", 2164); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
g_hot_pos = 4431881;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4433925;
if (rt_truth(rt_cmp((*l_t), v_str_lit("repeat"), "=="))) {
g_hot_pos = 4438025;
({ rt_trace_push("scan", 2168); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4440073;
Val *l_rn = rt_box_new(({ rt_trace_push("parse_expr", 2169); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 4442121;
g_gtmp = rt_add(g_gtmp, v_int(1));
g_hot_pos = 4444169;
Val *l_tag = rt_box_new(g_gtmp);
g_hot_pos = 4446217;
({ rt_trace_push("out", 2172); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val _t"), rt_tostr((*l_tag))), v_str_lit("_n = ")), (*l_rn)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4448265;
({ rt_trace_push("out", 2173); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("for (long long _t"), rt_tostr((*l_tag))), v_str_lit("_i = 0; _t")), rt_tostr((*l_tag))), v_str_lit("_i < _t")), rt_tostr((*l_tag))), v_str_lit("_n.i; _t")), rt_tostr((*l_tag))), v_str_lit("_i++) {\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4450313;
({ rt_trace_push("gen_block2", 2174); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
g_hot_pos = 4452361;
({ rt_trace_push("out", 2175); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4454409;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4458501;
if (rt_truth(rt_or(rt_cmp((*l_t), v_str_lit("match"), "=="), rt_cmp((*l_t), v_str_lit("switch"), "==")))) {
g_hot_pos = 4462601;
Val *l_sw_ind = rt_box_new(({ rt_trace_push("top_ind", 2180); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }));
g_hot_pos = 4464649;
({ rt_trace_push("push_sw", 2181); Val _tr = c_push_sw((*l_sw_ind)); rt_trace_pop(); _tr; });
g_hot_pos = 4466697;
({ rt_trace_push("scan", 2182); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4468745;
Val *l_msub = rt_box_new(({ rt_trace_push("parse_expr", 2183); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 4470793;
g_gtmp = rt_add(g_gtmp, v_int(1));
g_hot_pos = 4472841;
Val *l_tag = rt_box_new(g_gtmp);
g_hot_pos = 4474889;
Val *l_mbrace = rt_box_new(v_bool(0));
g_hot_pos = 4476937;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit("{"), "=="), rt_cmp(g_gtype, v_int(4), "==")))) {
g_hot_pos = 4478989;
({ rt_trace_push("scan", 2188); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4481037;
(*l_mbrace) = v_bool(1);
}
g_hot_pos = 4483081;
({ rt_trace_push("out", 2190); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val _m"), rt_tostr((*l_tag))), v_str_lit(" = ")), (*l_msub)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4485129;
({ rt_trace_push("out", 2191); Val _tr = c_out(rt_add(rt_add(v_str_lit("int _m"), rt_tostr((*l_tag))), v_str_lit("_done = 0;\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4487177;
while (rt_truth(rt_and(rt_and(rt_cmp(g_gtype, v_int(5), "!="), rt_not(g_gfail)), rt_not(rt_and(rt_and((*l_mbrace), rt_cmp(g_gtok, v_str_lit("}"), "==")), rt_cmp(g_gtype, v_int(4), "==")))))) {
g_hot_pos = 4489229;
if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
g_hot_pos = 4491281;
({ rt_trace_push("scan", 2194); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 4493325;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("case"), "=="))) {
g_hot_pos = 4495377;
({ rt_trace_push("scan", 2198); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4501521;
Val *l_cbind = rt_box_new(v_str_lit(""));
g_hot_pos = 4503569;
Val *l_cval = rt_box_new(v_str_lit("v_null()"));
g_hot_pos = 4505617;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
g_hot_pos = 4507669;
(*l_cbind) = g_gtok;
g_hot_pos = 4509717;
({ rt_trace_push("scan", 2203); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4511765;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit("."), "=="), rt_cmp(g_gtype, v_int(4), "==")))) {
g_hot_pos = 4513817;
Val *l_ctype = rt_box_new((*l_cbind));
g_hot_pos = 4515865;
({ rt_trace_push("scan", 2206); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4517913;
Val *l_cmem = rt_box_new(g_gtok);
g_hot_pos = 4519961;
({ rt_trace_push("scan", 2208); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4522009;
(*l_cval) = rt_add(rt_add(rt_add(v_str_lit("g___enum_"), (*l_ctype)), v_str_lit("_")), (*l_cmem));
g_hot_pos = 4524057;
(*l_cbind) = v_str_lit("");
}
else {
g_hot_pos = 4528153;
if (rt_truth(rt_cmp((*l_cbind), v_str_lit("_"), "=="))) {
g_hot_pos = 4530205;
(*l_cbind) = v_str_lit("");
}
}
}
else {
g_hot_pos = 4534293;
(*l_cval) = ({ rt_trace_push("parse_expr", 2215); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
g_hot_pos = 4536337;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
g_hot_pos = 4538389;
({ rt_trace_push("scan", 2217); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 4540433;
if (rt_truth(rt_cmp((*l_cbind), v_str_lit(""), "!="))) {
g_hot_pos = 4542485;
({ rt_trace_push("out", 2219); Val _tr = c_out(rt_add(rt_add(v_str_lit("if (_m"), rt_tostr((*l_tag))), v_str_lit("_done == 0) {\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4544533;
if (rt_truth(g_ginfunc)) {
g_hot_pos = 4546585;
g_glocals = rt_add(rt_add(g_glocals, (*l_cbind)), v_str_lit("|"));
g_hot_pos = 4548633;
({ rt_trace_push("out", 2222); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("Val *l_"), (*l_cbind)), v_str_lit(" = rt_box_new(_m")), rt_tostr((*l_tag))), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4552729;
({ rt_trace_push("add_var", 2224); Val _tr = c_add_var((*l_cbind)); rt_trace_pop(); _tr; });
g_hot_pos = 4554777;
({ rt_trace_push("out", 2225); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("g_"), (*l_cbind)), v_str_lit(" = _m")), rt_tostr((*l_tag))), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
g_hot_pos = 4556821;
({ rt_trace_push("out", 2226); Val _tr = c_out(rt_add(rt_add(v_str_lit("_m"), rt_tostr((*l_tag))), v_str_lit("_done = 1;\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4558869;
({ rt_trace_push("gen_block2", 2227); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
g_hot_pos = 4560917;
(*l_sw_ind) = ({ rt_trace_push("top_sw", 2228); Val _tr = c_top_sw(); rt_trace_pop(); _tr; });
g_hot_pos = 4562965;
({ rt_trace_push("out", 2229); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4567061;
({ rt_trace_push("out", 2231); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("if (_m"), rt_tostr((*l_tag))), v_str_lit("_done == 0 && rt_truth(rt_cmp(_m")), rt_tostr((*l_tag))), v_str_lit(", ")), (*l_cval)), v_str_lit(", \"==\"))) {\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4569109;
({ rt_trace_push("out", 2232); Val _tr = c_out(rt_add(rt_add(v_str_lit("_m"), rt_tostr((*l_tag))), v_str_lit("_done = 1;\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4571157;
({ rt_trace_push("gen_block2", 2233); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
g_hot_pos = 4573205;
(*l_sw_ind) = ({ rt_trace_push("top_sw", 2234); Val _tr = c_top_sw(); rt_trace_pop(); _tr; });
g_hot_pos = 4575253;
({ rt_trace_push("out", 2235); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
}
}
else {
g_hot_pos = 4579345;
if (rt_truth(rt_or(rt_cmp(g_gtok, v_str_lit("default"), "=="), rt_cmp(g_gtok, v_str_lit("else"), "==")))) {
g_hot_pos = 4581397;
({ rt_trace_push("scan", 2238); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4583445;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
g_hot_pos = 4585497;
({ rt_trace_push("scan", 2240); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 4587541;
({ rt_trace_push("out", 2241); Val _tr = c_out(rt_add(rt_add(v_str_lit("if (_m"), rt_tostr((*l_tag))), v_str_lit("_done == 0) {\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4589589;
({ rt_trace_push("gen_block2", 2242); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
g_hot_pos = 4591637;
(*l_sw_ind) = ({ rt_trace_push("top_sw", 2243); Val _tr = c_top_sw(); rt_trace_pop(); _tr; });
g_hot_pos = 4593685;
({ rt_trace_push("out", 2244); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4595733;
break;
}
else {
g_hot_pos = 4603925;
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
g_hot_pos = 4605977;
while (rt_truth(rt_and(rt_cmp(g_gtype, v_int(7), "=="), rt_cmp(({ rt_trace_push("top_ind", 2249); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }), (*l_sw_ind), ">")))) {
g_hot_pos = 4608029;
({ rt_trace_push("scan", 2251); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 4610073;
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
g_hot_pos = 4612125;
break;
}
g_hot_pos = 4614169;
if (rt_truth(rt_and(rt_and(rt_cmp(g_gtok, v_str_lit("case"), "!="), rt_cmp(g_gtok, v_str_lit("default"), "!=")), rt_cmp(g_gtok, v_str_lit("else"), "!=")))) {
g_hot_pos = 4616221;
break;
}
}
else {
g_hot_pos = 4620313;
break;
}
}
}
}
g_hot_pos = 4624393;
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
g_hot_pos = 4626445;
while (rt_truth(rt_and(rt_cmp(g_gtype, v_int(7), "=="), rt_cmp(({ rt_trace_push("top_ind", 2259); Val _tr = c_top_ind(); rt_trace_pop(); _tr; }), (*l_sw_ind), ">=")))) {
g_hot_pos = 4628497;
({ rt_trace_push("scan", 2261); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 4630537;
if (rt_truth((*l_mbrace))) {
g_hot_pos = 4632589;
if (rt_truth(rt_and(rt_cmp(g_gtok, v_str_lit("}"), "=="), rt_cmp(g_gtype, v_int(4), "==")))) {
g_hot_pos = 4634641;
({ rt_trace_push("scan", 2264); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 4636681;
({ rt_trace_push("pop_sw", 2265); Val _tr = c_pop_sw(); rt_trace_pop(); _tr; });
g_hot_pos = 4638729;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4640773;
if (rt_truth(rt_cmp((*l_t), v_str_lit("try"), "=="))) {
g_hot_pos = 4644873;
({ rt_trace_push("scan", 2269); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4646921;
g_gtmp = rt_add(g_gtmp, v_int(1));
g_hot_pos = 4648969;
Val *l_tag = rt_box_new(g_gtmp);
g_hot_pos = 4651017;
({ rt_trace_push("out", 2274); Val _tr = c_out(v_str_lit("if (setjmp(g_jmp_stack[g_jmp_n]) == 0) {\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4657161;
({ rt_trace_push("out", 2275); Val _tr = c_out(v_str_lit("rt_depth_mark();\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4659209;
({ rt_trace_push("out", 2276); Val _tr = c_out(v_str_lit("g_jmp_n++;\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4661257;
({ rt_trace_push("gen_block2", 2277); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
g_hot_pos = 4663305;
({ rt_trace_push("out", 2278); Val _tr = c_out(v_str_lit("g_jmp_n--;\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4665353;
({ rt_trace_push("out", 2279); Val _tr = c_out(v_str_lit("} else {\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4667401;
({ rt_trace_push("out", 2280); Val _tr = c_out(v_str_lit("g_jmp_n--;\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4669449;
({ rt_trace_push("out", 2281); Val _tr = c_out(v_str_lit("rt_depth_restore();\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4671497;
Val *l_hadc = rt_box_new(v_bool(0));
g_hot_pos = 4673545;
Val *l_bare = rt_box_new(v_bool(0));
g_hot_pos = 4675593;
while (rt_truth(rt_cmp(g_gtok, v_str_lit("catch"), "=="))) {
g_hot_pos = 4677645;
({ rt_trace_push("scan", 2285); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4679693;
Val *l_ctype = rt_box_new(v_str_lit(""));
g_hot_pos = 4681741;
Val *l_cvar = rt_box_new(v_str_lit(""));
g_hot_pos = 4683789;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
g_hot_pos = 4685841;
(*l_cvar) = g_gtok;
g_hot_pos = 4687889;
({ rt_trace_push("scan", 2290); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4689937;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
g_hot_pos = 4691989;
(*l_ctype) = (*l_cvar);
g_hot_pos = 4694037;
(*l_cvar) = g_gtok;
g_hot_pos = 4696085;
({ rt_trace_push("scan", 2294); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4698133;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 4700185;
({ rt_trace_push("scan", 2296); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
else {
g_hot_pos = 4704277;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 4706329;
({ rt_trace_push("scan", 2299); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
}
g_hot_pos = 4708365;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(":"), "=="))) {
g_hot_pos = 4710417;
({ rt_trace_push("scan", 2301); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 4712461;
if (rt_truth(rt_cmp((*l_ctype), v_str_lit(""), "=="))) {
g_hot_pos = 4714513;
(*l_bare) = v_bool(1);
g_hot_pos = 4716561;
if (rt_truth((*l_hadc))) {
g_hot_pos = 4718613;
({ rt_trace_push("out", 2305); Val _tr = c_out(v_str_lit("else {\n")); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4722709;
({ rt_trace_push("out", 2307); Val _tr = c_out(v_str_lit("{\n")); rt_trace_pop(); _tr; });
}
}
else {
g_hot_pos = 4726801;
if (rt_truth((*l_hadc))) {
g_hot_pos = 4728853;
({ rt_trace_push("out", 2310); Val _tr = c_out(rt_add(rt_add(v_str_lit("else if (strcmp(g_err_type, \""), (*l_ctype)), v_str_lit("\") == 0) {\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4732949;
({ rt_trace_push("out", 2312); Val _tr = c_out(rt_add(rt_add(v_str_lit("if (strcmp(g_err_type, \""), (*l_ctype)), v_str_lit("\") == 0) {\n"))); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 4734989;
(*l_hadc) = v_bool(1);
g_hot_pos = 4737037;
if (rt_truth(g_ginfunc)) {
g_hot_pos = 4739089;
g_glocals = rt_add(rt_add(g_glocals, (*l_cvar)), v_str_lit("|"));
g_hot_pos = 4741137;
({ rt_trace_push("out", 2316); Val _tr = c_out(rt_add(rt_add(v_str_lit("Val *l_"), (*l_cvar)), v_str_lit(" = rt_box_new(rt_err_obj());\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4745233;
({ rt_trace_push("add_var", 2318); Val _tr = c_add_var((*l_cvar)); rt_trace_pop(); _tr; });
g_hot_pos = 4747281;
({ rt_trace_push("out", 2319); Val _tr = c_out(rt_add(rt_add(v_str_lit("g_"), (*l_cvar)), v_str_lit(" = rt_err_obj();\n"))); rt_trace_pop(); _tr; });
}
g_hot_pos = 4749325;
({ rt_trace_push("gen_block2", 2320); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
g_hot_pos = 4751373;
({ rt_trace_push("out", 2321); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4753421;
if (rt_truth((*l_bare))) {
g_hot_pos = 4757521;
break;
}
}
g_hot_pos = 4759561;
if (rt_truth(rt_and(rt_not((*l_bare)), (*l_hadc)))) {
g_hot_pos = 4761613;
({ rt_trace_push("out", 2326); Val _tr = c_out(v_str_lit("else { rt_throw_again(); }\n")); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4765709;
if (rt_truth(rt_not((*l_bare)))) {
g_hot_pos = 4767761;
({ rt_trace_push("out", 2329); Val _tr = c_out(v_str_lit("rt_throw_again();\n")); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 4769801;
({ rt_trace_push("out", 2330); Val _tr = c_out(v_str_lit("}\n")); rt_trace_pop(); _tr; });
g_hot_pos = 4771849;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("finally"), "=="))) {
g_hot_pos = 4773901;
({ rt_trace_push("scan", 2332); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4775949;
({ rt_trace_push("gen_block2", 2333); Val _tr = c_gen_block2(); rt_trace_pop(); _tr; });
}
g_hot_pos = 4777993;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4782085;
if (rt_truth(rt_cmp((*l_t), v_str_lit("assert"), "=="))) {
g_hot_pos = 4786185;
({ rt_trace_push("scan", 2338); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4788233;
Val *l_acon = rt_box_new(({ rt_trace_push("parse_expr", 2339); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 4790281;
Val *l_amsg = rt_box_new(v_str_lit("v_str_lit(\"断言失败\")"));
g_hot_pos = 4792329;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 4794381;
({ rt_trace_push("scan", 2342); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4796429;
(*l_amsg) = ({ rt_trace_push("parse_expr", 2343); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; });
}
g_hot_pos = 4798473;
({ rt_trace_push("out", 2344); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("if (!rt_truth("), (*l_acon)), v_str_lit(")) rt_throw(\"AssertionError\", rt_cstr(")), (*l_amsg)), v_str_lit("));\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4800521;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4804613;
if (rt_truth(rt_cmp((*l_t), v_str_lit("exception"), "=="))) {
g_hot_pos = 4808713;
({ rt_trace_push("scan", 2349); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4810761;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
g_hot_pos = 4812813;
({ rt_trace_push("scan", 2351); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 4814857;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4816901;
if (rt_truth(rt_cmp((*l_t), v_str_lit("raise"), "=="))) {
g_hot_pos = 4818953;
({ rt_trace_push("scan", 2354); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4821001;
Val *l_ename = rt_box_new(g_gtok);
g_hot_pos = 4823049;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "!="))) {
g_hot_pos = 4825101;
{
Val _p39_0 = g_gname;
Val _p39_1 = v_str_lit(": 第");
Val _p39_2 = ({ rt_trace_push("mi_line_at", 2356); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p39_3 = v_str_lit("行: raise 后需要异常类型名");
rt_print_val(_p39_0); rt_print_sep(); rt_print_val(_p39_1); rt_print_sep(); rt_print_val(_p39_2); rt_print_sep(); rt_print_val(_p39_3); rt_print_nl();
}
g_hot_pos = 4827149;
g_gfail = v_bool(1);
g_hot_pos = 4829197;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4831241;
({ rt_trace_push("scan", 2360); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4833289;
({ rt_trace_push("expect_op", 2361); Val _tr = c_expect_op(v_str_lit("(")); rt_trace_pop(); _tr; });
g_hot_pos = 4835337;
Val *l_emsg = rt_box_new(({ rt_trace_push("parse_expr", 2362); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 4837385;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 4839437;
({ rt_trace_push("scan", 2364); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4841485;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("from"), "=="))) {
g_hot_pos = 4843537;
({ rt_trace_push("scan", 2366); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 4845581;
Val *l_cdummy = rt_box_new(({ rt_trace_push("parse_expr", 2367); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
}
g_hot_pos = 4847625;
({ rt_trace_push("expect_op", 2368); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
g_hot_pos = 4849673;
({ rt_trace_push("out", 2369); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_throw(\""), (*l_ename)), v_str_lit("\", rt_tostr(")), (*l_emsg)), v_str_lit(").s);\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4851721;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4855813;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
g_hot_pos = 4857865;
Val *l_e0 = rt_box_new(({ rt_trace_push("parse_expr", 2373); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 4859913;
Val *l_cop = rt_box_new(v_str_lit(""));
g_hot_pos = 4861961;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_cmp(g_gtok, v_str_lit("+="), "=="), rt_cmp(g_gtok, v_str_lit("-="), "==")), rt_cmp(g_gtok, v_str_lit("*="), "==")), rt_cmp(g_gtok, v_str_lit("/="), "==")), rt_cmp(g_gtok, v_str_lit("%="), "==")))) {
g_hot_pos = 4864013;
(*l_cop) = rt_strcut(g_gtok, v_int(0), v_int(1));
}
g_hot_pos = 4866057;
if (rt_truth(rt_or(rt_cmp(g_gtok, v_str_lit("="), "=="), rt_cmp((*l_cop), v_str_lit(""), "!=")))) {
g_hot_pos = 4870157;
Val *l_ak = rt_box_new(g_gassign_kind);
g_hot_pos = 4872205;
Val *l_an = rt_box_new(g_gassign_name);
g_hot_pos = 4874253;
Val *l_ar = rt_box_new(g_gassign_raw);
g_hot_pos = 4876301;
Val *l_ab = rt_box_new(g_gassign_base);
g_hot_pos = 4878349;
Val *l_ap = rt_box_new(g_gassign_prop);
g_hot_pos = 4880397;
Val *l_ai = rt_box_new(g_gassign_idx);
g_hot_pos = 4882445;
({ rt_trace_push("scan", 2385); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 4884493;
Val *l_ev = rt_box_new(({ rt_trace_push("parse_expr", 2386); Val _tr = c_parse_expr(); rt_trace_pop(); _tr; }));
g_hot_pos = 4886541;
Val *l_opfn = rt_box_new(v_str_lit("rt_add"));
g_hot_pos = 4888589;
if (rt_truth(rt_cmp((*l_cop), v_str_lit("-"), "=="))) {
g_hot_pos = 4890641;
(*l_opfn) = v_str_lit("rt_sub");
}
g_hot_pos = 4892685;
if (rt_truth(rt_cmp((*l_cop), v_str_lit("*"), "=="))) {
g_hot_pos = 4894737;
(*l_opfn) = v_str_lit("rt_mul");
}
g_hot_pos = 4896781;
if (rt_truth(rt_cmp((*l_cop), v_str_lit("/"), "=="))) {
g_hot_pos = 4898833;
(*l_opfn) = v_str_lit("rt_div");
}
g_hot_pos = 4900877;
if (rt_truth(rt_cmp((*l_cop), v_str_lit("%"), "=="))) {
g_hot_pos = 4902929;
(*l_opfn) = v_str_lit("rt_mod");
}
g_hot_pos = 4904973;
if (rt_truth(rt_cmp((*l_ak), v_str_lit("prop"), "=="))) {
g_hot_pos = 4907025;
Val *l_curp = rt_box_new(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_getattr("), (*l_ab)), v_str_lit(", \"")), (*l_ap)), v_str_lit("\")")));
g_hot_pos = 4909073;
if (rt_truth(rt_cmp((*l_cop), v_str_lit(""), "!="))) {
g_hot_pos = 4911125;
(*l_ev) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_opfn), v_str_lit("(")), (*l_curp)), v_str_lit(", ")), (*l_ev)), v_str_lit(")"));
}
g_hot_pos = 4913169;
({ rt_trace_push("out", 2400); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_objset("), (*l_ab)), v_str_lit(".o, \"")), (*l_ap)), v_str_lit("\", ")), (*l_ev)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4917265;
if (rt_truth(rt_cmp((*l_ak), v_str_lit("var"), "=="))) {
g_hot_pos = 4919317;
if (rt_truth(rt_not(g_ginfunc))) {
g_hot_pos = 4921369;
({ rt_trace_push("add_var", 2404); Val _tr = c_add_var((*l_ar)); rt_trace_pop(); _tr; });
}
g_hot_pos = 4923413;
if (rt_truth(rt_cmp((*l_cop), v_str_lit(""), "!="))) {
g_hot_pos = 4925465;
(*l_ev) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_opfn), v_str_lit("(")), (*l_an)), v_str_lit(", ")), (*l_ev)), v_str_lit(")"));
}
g_hot_pos = 4927509;
({ rt_trace_push("out", 2407); Val _tr = c_out(rt_add(rt_add(rt_add((*l_an), v_str_lit(" = ")), (*l_ev)), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4931605;
if (rt_truth(rt_cmp((*l_ak), v_str_lit("idx"), "=="))) {
g_hot_pos = 4933657;
if (rt_truth(rt_cmp((*l_cop), v_str_lit(""), "!="))) {
g_hot_pos = 4935709;
(*l_ev) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_opfn), v_str_lit("(rt_index(")), (*l_ab)), v_str_lit(", ")), (*l_ai)), v_str_lit("), ")), (*l_ev)), v_str_lit(")"));
}
g_hot_pos = 4937753;
({ rt_trace_push("out", 2412); Val _tr = c_out(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("rt_arr_set("), (*l_ab)), v_str_lit(", ")), (*l_ai)), v_str_lit(", ")), (*l_ev)), v_str_lit(");\n"))); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 4941849;
{
Val _p40_0 = g_gname;
Val _p40_1 = v_str_lit(": 第");
Val _p40_2 = ({ rt_trace_push("mi_line_at", 2413); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p40_3 = v_str_lit("行: 不能赋值的表达式");
rt_print_val(_p40_0); rt_print_sep(); rt_print_val(_p40_1); rt_print_sep(); rt_print_val(_p40_2); rt_print_sep(); rt_print_val(_p40_3); rt_print_nl();
}
g_hot_pos = 4943897;
g_gfail = v_bool(1);
}
}
}
g_hot_pos = 4945933;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4947977;
({ rt_trace_push("out", 2417); Val _tr = c_out(rt_add((*l_e0), v_str_lit(";\n"))); rt_trace_pop(); _tr; });
g_hot_pos = 4950025;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4956165;
if (rt_truth(rt_cmp((*l_t), v_str_lit("asm"), "=="))) {
g_hot_pos = 4958217;
{
Val _p41_0 = g_gname;
Val _p41_1 = v_str_lit(": 第");
Val _p41_2 = ({ rt_trace_push("mi_line_at", 2421); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p41_3 = v_str_lit("行: 语法错误[E2099] asm 汇编块只由 native64 后端（n64c）编译");
rt_print_val(_p41_0); rt_print_sep(); rt_print_val(_p41_1); rt_print_sep(); rt_print_val(_p41_2); rt_print_sep(); rt_print_val(_p41_3); rt_print_nl();
}
g_hot_pos = 4960265;
rt_print_val(v_str_lit("  为什么：asm 块直接对应机器指令，解释器与 C 后端都没有它的语义，")); rt_print_nl();
g_hot_pos = 4962313;
rt_print_val(v_str_lit("          所以不是「暂时不支持」而是「这层不实现」。")); rt_print_nl();
g_hot_pos = 4964361;
rt_print_val(v_str_lit("  修复：用 python Impor.py build --backend=n64c 编译，或把这部分改写成普通 Impor 代码。")); rt_print_nl();
g_hot_pos = 4966409;
rt_print_val(v_str_lit("  文档： docs/errors.md#E2099")); rt_print_nl();
g_hot_pos = 4968457;
g_gfail = v_bool(1);
g_hot_pos = 4970505;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 4972549;
{
Val _p42_0 = g_gname;
Val _p42_1 = v_str_lit(": 第");
Val _p42_2 = ({ rt_trace_push("mi_line_at", 2428); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p42_3 = v_str_lit("行: 无法识别的语句 [");
Val _p42_4 = (*l_t);
Val _p42_5 = v_str_lit("] type=");
Val _p42_6 = g_gtype;
Val _p42_7 = v_str_lit(" pos=");
Val _p42_8 = g_gpos;
rt_print_val(_p42_0); rt_print_sep(); rt_print_val(_p42_1); rt_print_sep(); rt_print_val(_p42_2); rt_print_sep(); rt_print_val(_p42_3); rt_print_sep(); rt_print_val(_p42_4); rt_print_sep(); rt_print_val(_p42_5); rt_print_sep(); rt_print_val(_p42_6); rt_print_sep(); rt_print_val(_p42_7); rt_print_sep(); rt_print_val(_p42_8); rt_print_nl();
}
g_hot_pos = 4974597;
g_gfail = v_bool(1);
g_hot_pos = 4976645;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_gen_stmt(void *env, Val *args) { (void)env; (void)args; return c_gen_stmt(); }
static Fn fob_c_gen_stmt = {wrap_c_gen_stmt, 0, 0, 0, "gen_stmt"};
static Val c_next_arg() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 4993029;
Val *l_n = rt_box_new(rt_len(g_gargs));
g_hot_pos = 4995077;
while (rt_truth(rt_cmp(g_gp2, (*l_n), "<"))) {
g_hot_pos = 4997129;
Val *l_c3 = rt_box_new(rt_strcut(g_gargs, g_gp2, rt_add(g_gp2, v_int(1))));
g_hot_pos = 4999177;
if (rt_truth(rt_or(rt_or(rt_or(rt_cmp((*l_c3), v_str_lit(" "), "=="), rt_cmp((*l_c3), v_str_lit("\t"), "==")), rt_cmp((*l_c3), v_str_lit("\r"), "==")), rt_cmp((*l_c3), v_str_lit("\n"), "==")))) {
g_hot_pos = 5001229;
g_gp2 = rt_add(g_gp2, v_int(1));
}
else {
g_hot_pos = 5005325;
break;
}
}
g_hot_pos = 5007365;
if (rt_truth(rt_cmp(g_gp2, (*l_n), ">="))) {
g_hot_pos = 5009417;
g_gt2 = v_str_lit("");
g_hot_pos = 5011465;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5015557;
if (rt_truth(rt_cmp(rt_strcut(g_gargs, g_gp2, rt_add(g_gp2, v_int(1))), v_str_lit("\""), "=="))) {
g_hot_pos = 5017609;
g_gp2 = rt_add(g_gp2, v_int(1));
g_hot_pos = 5019657;
Val *l_stq = rt_box_new(g_gp2);
g_hot_pos = 5021705;
while (rt_truth(rt_cmp(g_gp2, (*l_n), "<"))) {
g_hot_pos = 5023757;
if (rt_truth(rt_cmp(rt_strcut(g_gargs, g_gp2, rt_add(g_gp2, v_int(1))), v_str_lit("\""), "=="))) {
g_hot_pos = 5025809;
break;
}
g_hot_pos = 5027853;
g_gp2 = rt_add(g_gp2, v_int(1));
}
g_hot_pos = 5029897;
g_gt2 = rt_strcut(g_gargs, (*l_stq), g_gp2);
g_hot_pos = 5031945;
if (rt_truth(rt_cmp(g_gp2, (*l_n), "<"))) {
g_hot_pos = 5033997;
g_gp2 = rt_add(g_gp2, v_int(1));
}
g_hot_pos = 5036041;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5038085;
Val *l_st = rt_box_new(g_gp2);
g_hot_pos = 5040133;
while (rt_truth(rt_cmp(g_gp2, (*l_n), "<"))) {
g_hot_pos = 5042185;
Val *l_c3 = rt_box_new(rt_strcut(g_gargs, g_gp2, rt_add(g_gp2, v_int(1))));
g_hot_pos = 5044233;
if (rt_truth(rt_or(rt_or(rt_or(rt_cmp((*l_c3), v_str_lit(" "), "=="), rt_cmp((*l_c3), v_str_lit("\t"), "==")), rt_cmp((*l_c3), v_str_lit("\r"), "==")), rt_cmp((*l_c3), v_str_lit("\n"), "==")))) {
g_hot_pos = 5046285;
break;
}
g_hot_pos = 5048329;
g_gp2 = rt_add(g_gp2, v_int(1));
}
g_hot_pos = 5050373;
g_gt2 = rt_strcut(g_gargs, (*l_st), g_gp2);
g_hot_pos = 5052421;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_next_arg(void *env, Val *args) { (void)env; (void)args; return c_next_arg(); }
static Fn fob_c_next_arg = {wrap_c_next_arg, 0, 0, 0, "next_arg"};
static Val c_mi_is_word(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_c = rt_box_new(p0);
g_hot_pos = 5064709;
if (rt_truth(rt_cmp((*l_c), v_str_lit(""), "=="))) {
g_hot_pos = 5066761;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5068805;
if (rt_truth(rt_and(rt_cmp((*l_c), v_str_lit("a"), ">="), rt_cmp((*l_c), v_str_lit("z"), "<=")))) {
g_hot_pos = 5070857;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5072901;
if (rt_truth(rt_and(rt_cmp((*l_c), v_str_lit("A"), ">="), rt_cmp((*l_c), v_str_lit("Z"), "<=")))) {
g_hot_pos = 5074953;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5076997;
if (rt_truth(rt_and(rt_cmp((*l_c), v_str_lit("0"), ">="), rt_cmp((*l_c), v_str_lit("9"), "<=")))) {
g_hot_pos = 5079049;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5081093;
if (rt_truth(rt_cmp((*l_c), v_str_lit("_"), "=="))) {
g_hot_pos = 5083145;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5085189;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_is_word(void *env, Val *args) { (void)env; (void)args; return c_mi_is_word(args[0]); }
static Fn fob_c_mi_is_word = {wrap_c_mi_is_word, 0, 0, 1, "mi_is_word"};
static Val c_mi_replace_word(Val p0, Val p1, Val p2) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
Val *l_old = rt_box_new(p1);
Val *l_rep = rt_box_new(p2);
g_hot_pos = 5091333;
Val *l_n = rt_box_new(rt_len((*l_s)));
g_hot_pos = 5093381;
Val *l_m = rt_box_new(rt_len((*l_old)));
g_hot_pos = 5095429;
if (rt_truth(rt_cmp((*l_m), v_int(0), "=="))) {
g_hot_pos = 5097481;
{ Val _imp_rv = (*l_s); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5099525;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5101573;
Val *l_out = rt_box_new(v_str_lit(""));
g_hot_pos = 5103621;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_hot_pos = 5105673;
if (rt_truth(rt_and(rt_cmp(rt_add((*l_i), (*l_m)), (*l_n), "<="), rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), (*l_m))), (*l_old), "==")))) {
g_hot_pos = 5107725;
Val *l_prev = rt_box_new(v_str_lit(""));
g_hot_pos = 5109773;
if (rt_truth(rt_cmp((*l_i), v_int(0), ">"))) {
g_hot_pos = 5111825;
(*l_prev) = rt_strcut((*l_s), rt_sub((*l_i), v_int(1)), (*l_i));
}
g_hot_pos = 5113869;
Val *l_nxt = rt_box_new(v_str_lit(""));
g_hot_pos = 5115917;
if (rt_truth(rt_cmp(rt_add((*l_i), (*l_m)), (*l_n), "<"))) {
g_hot_pos = 5117969;
(*l_nxt) = rt_strcut((*l_s), rt_add((*l_i), (*l_m)), rt_add(rt_add((*l_i), (*l_m)), v_int(1)));
}
g_hot_pos = 5120013;
if (rt_truth(rt_and(rt_not(({ rt_trace_push("mi_is_word", 2500); Val _tr = c_mi_is_word((*l_prev)); rt_trace_pop(); _tr; })), rt_not(({ rt_trace_push("mi_is_word", 2501); Val _tr = c_mi_is_word((*l_nxt)); rt_trace_pop(); _tr; }))))) {
g_hot_pos = 5122065;
(*l_out) = rt_add((*l_out), (*l_rep));
g_hot_pos = 5124113;
(*l_i) = rt_add((*l_i), (*l_m));
}
else {
g_hot_pos = 5128209;
(*l_out) = rt_add((*l_out), rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
g_hot_pos = 5130257;
(*l_i) = rt_add((*l_i), v_int(1));
}
}
else {
g_hot_pos = 5134349;
(*l_out) = rt_add((*l_out), rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
g_hot_pos = 5136397;
(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_hot_pos = 5138437;
{ Val _imp_rv = (*l_out); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_replace_word(void *env, Val *args) { (void)env; (void)args; return c_mi_replace_word(args[0], args[1], args[2]); }
static Fn fob_c_mi_replace_word = {wrap_c_mi_replace_word, 0, 0, 3, "mi_replace_word"};
static Val c_mi_trim(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
g_hot_pos = 5144581;
Val *l_n = rt_box_new(rt_len((*l_s)));
g_hot_pos = 5146629;
Val *l_a = rt_box_new(v_int(0));
g_hot_pos = 5148677;
while (rt_truth(rt_cmp((*l_a), (*l_n), "<"))) {
g_hot_pos = 5150729;
Val *l_c = rt_box_new(rt_strcut((*l_s), (*l_a), rt_add((*l_a), v_int(1))));
g_hot_pos = 5152777;
if (rt_truth(rt_or(rt_or(rt_or(rt_cmp((*l_c), v_str_lit(" "), "=="), rt_cmp((*l_c), v_str_lit("\t"), "==")), rt_cmp((*l_c), v_str_lit("\r"), "==")), rt_cmp((*l_c), v_str_lit("\n"), "==")))) {
g_hot_pos = 5154829;
(*l_a) = rt_add((*l_a), v_int(1));
}
else {
g_hot_pos = 5158925;
break;
}
}
g_hot_pos = 5160965;
Val *l_b = rt_box_new((*l_n));
g_hot_pos = 5163013;
while (rt_truth(rt_cmp((*l_b), (*l_a), ">"))) {
g_hot_pos = 5165065;
Val *l_c2 = rt_box_new(rt_strcut((*l_s), rt_sub((*l_b), v_int(1)), (*l_b)));
g_hot_pos = 5167113;
if (rt_truth(rt_or(rt_or(rt_or(rt_cmp((*l_c2), v_str_lit(" "), "=="), rt_cmp((*l_c2), v_str_lit("\t"), "==")), rt_cmp((*l_c2), v_str_lit("\r"), "==")), rt_cmp((*l_c2), v_str_lit("\n"), "==")))) {
g_hot_pos = 5169165;
(*l_b) = rt_sub((*l_b), v_int(1));
}
else {
g_hot_pos = 5173261;
break;
}
}
g_hot_pos = 5175301;
{ Val _imp_rv = rt_strcut((*l_s), (*l_a), (*l_b)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_trim(void *env, Val *args) { (void)env; (void)args; return c_mi_trim(args[0]); }
static Fn fob_c_mi_trim = {wrap_c_mi_trim, 0, 0, 1, "mi_trim"};
static Val c_mi_dir_of(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_p = rt_box_new(p0);
g_hot_pos = 5181445;
Val *l_n = rt_box_new(rt_len((*l_p)));
g_hot_pos = 5183493;
Val *l_i = rt_box_new(rt_sub((*l_n), v_int(1)));
g_hot_pos = 5185541;
while (rt_truth(rt_cmp((*l_i), v_int(0), ">="))) {
g_hot_pos = 5187593;
Val *l_c = rt_box_new(rt_strcut((*l_p), (*l_i), rt_add((*l_i), v_int(1))));
g_hot_pos = 5189641;
if (rt_truth(rt_or(rt_cmp((*l_c), v_str_lit("/"), "=="), rt_cmp((*l_c), v_str_lit("\\"), "==")))) {
g_hot_pos = 5191693;
{ Val _imp_rv = rt_strcut((*l_p), v_int(0), rt_add((*l_i), v_int(1))); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5193737;
(*l_i) = rt_sub((*l_i), v_int(1));
}
g_hot_pos = 5195781;
{ Val _imp_rv = v_str_lit(""); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_dir_of(void *env, Val *args) { (void)env; (void)args; return c_mi_dir_of(args[0]); }
static Fn fob_c_mi_dir_of = {wrap_c_mi_dir_of, 0, 0, 1, "mi_dir_of"};
static Val c_mi_sanitize(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
g_hot_pos = 5201925;
Val *l_n = rt_box_new(rt_len((*l_s)));
g_hot_pos = 5203973;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5206021;
Val *l_out = rt_box_new(v_str_lit(""));
g_hot_pos = 5208069;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_hot_pos = 5210121;
Val *l_c = rt_box_new(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
g_hot_pos = 5212169;
if (rt_truth(({ rt_trace_push("mi_is_word", 2546); Val _tr = c_mi_is_word((*l_c)); rt_trace_pop(); _tr; }))) {
g_hot_pos = 5214221;
(*l_out) = rt_add((*l_out), (*l_c));
}
else {
g_hot_pos = 5218317;
(*l_out) = rt_add((*l_out), v_str_lit("_"));
}
g_hot_pos = 5220361;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 5222405;
{ Val _imp_rv = (*l_out); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_sanitize(void *env, Val *args) { (void)env; (void)args; return c_mi_sanitize(args[0]); }
static Fn fob_c_mi_sanitize = {wrap_c_mi_sanitize, 0, 0, 1, "mi_sanitize"};
static Val c_mi_replace_dots(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
g_hot_pos = 5228549;
Val *l_n = rt_box_new(rt_len((*l_s)));
g_hot_pos = 5230597;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5232645;
Val *l_out = rt_box_new(v_str_lit(""));
g_hot_pos = 5234693;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_hot_pos = 5236745;
Val *l_c = rt_box_new(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
g_hot_pos = 5238793;
if (rt_truth(rt_cmp((*l_c), v_str_lit("."), "=="))) {
g_hot_pos = 5240845;
(*l_out) = rt_add((*l_out), v_str_lit("/"));
}
else {
g_hot_pos = 5244941;
(*l_out) = rt_add((*l_out), (*l_c));
}
g_hot_pos = 5246985;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 5249029;
{ Val _imp_rv = (*l_out); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_replace_dots(void *env, Val *args) { (void)env; (void)args; return c_mi_replace_dots(args[0]); }
static Fn fob_c_mi_replace_dots = {wrap_c_mi_replace_dots, 0, 0, 1, "mi_replace_dots"};
static Val c_mi_strip_header(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_src = rt_box_new(p0);
g_hot_pos = 5255173;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 2566); Val _tr = c_strfind((*l_src), v_str_lit("important")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 5257225;
Val *l_nl = rt_box_new(({ rt_trace_push("strfind", 2568); Val _tr = c_strfind((*l_src), v_str_lit("\n")); rt_trace_pop(); _tr; }));
g_hot_pos = 5259273;
if (rt_truth(rt_cmp((*l_nl), v_int(0), ">="))) {
g_hot_pos = 5261325;
{ Val _imp_rv = rt_strcut((*l_src), rt_add((*l_nl), v_int(1)), rt_len((*l_src))); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5263369;
{ Val _imp_rv = v_str_lit(""); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5265413;
{ Val _imp_rv = (*l_src); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_strip_header(void *env, Val *args) { (void)env; (void)args; return c_mi_strip_header(args[0]); }
static Fn fob_c_mi_strip_header = {wrap_c_mi_strip_header, 0, 0, 1, "mi_strip_header"};
static Val c_mi_int_kw_bad(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_w = rt_box_new(p0);
g_hot_pos = 5275653;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_or(rt_cmp((*l_w), v_str_lit("def"), "=="), rt_cmp((*l_w), v_str_lit("return"), "==")), rt_cmp((*l_w), v_str_lit("class"), "==")), rt_cmp((*l_w), v_str_lit("import"), "==")), rt_cmp((*l_w), v_str_lit("use"), "==")), rt_cmp((*l_w), v_str_lit("from"), "==")))) {
g_hot_pos = 5277705;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5279749;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_or(rt_cmp((*l_w), v_str_lit("try"), "=="), rt_cmp((*l_w), v_str_lit("catch"), "==")), rt_cmp((*l_w), v_str_lit("finally"), "==")), rt_cmp((*l_w), v_str_lit("for"), "==")), rt_cmp((*l_w), v_str_lit("in"), "==")), rt_cmp((*l_w), v_str_lit("range"), "==")))) {
g_hot_pos = 5281801;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5283845;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_or(rt_cmp((*l_w), v_str_lit("assert"), "=="), rt_cmp((*l_w), v_str_lit("expect"), "==")), rt_cmp((*l_w), v_str_lit("asm"), "==")), rt_cmp((*l_w), v_str_lit("match"), "==")), rt_cmp((*l_w), v_str_lit("case"), "==")), rt_cmp((*l_w), v_str_lit("lambda"), "==")))) {
g_hot_pos = 5285897;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5287941;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_or(rt_or(rt_cmp((*l_w), v_str_lit("true"), "=="), rt_cmp((*l_w), v_str_lit("false"), "==")), rt_cmp((*l_w), v_str_lit("nil"), "==")), rt_cmp((*l_w), v_str_lit("null"), "==")), rt_cmp((*l_w), v_str_lit("and"), "==")), rt_cmp((*l_w), v_str_lit("or"), "==")), rt_cmp((*l_w), v_str_lit("not"), "==")))) {
g_hot_pos = 5289993;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5292037;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_or(rt_cmp((*l_w), v_str_lit("enum"), "=="), rt_cmp((*l_w), v_str_lit("interface"), "==")), rt_cmp((*l_w), v_str_lit("impl"), "==")), rt_cmp((*l_w), v_str_lit("public"), "==")), rt_cmp((*l_w), v_str_lit("private"), "==")), rt_cmp((*l_w), v_str_lit("defer"), "==")))) {
g_hot_pos = 5294089;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5296133;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_or(rt_cmp((*l_w), v_str_lit("type"), "=="), rt_cmp((*l_w), v_str_lit("struct"), "==")), rt_cmp((*l_w), v_str_lit("func"), "==")), rt_cmp((*l_w), v_str_lit("let"), "==")), rt_cmp((*l_w), v_str_lit("local"), "==")), rt_cmp((*l_w), v_str_lit("then"), "==")))) {
g_hot_pos = 5298185;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5300229;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_or(rt_cmp((*l_w), v_str_lit("unless"), "=="), rt_cmp((*l_w), v_str_lit("loop"), "==")), rt_cmp((*l_w), v_str_lit("super"), "==")), rt_cmp((*l_w), v_str_lit("self"), "==")), rt_cmp((*l_w), v_str_lit("this"), "==")), rt_cmp((*l_w), v_str_lit("new"), "==")))) {
g_hot_pos = 5302281;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5304325;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_or(rt_or(rt_cmp((*l_w), v_str_lit("while"), "=="), rt_cmp((*l_w), v_str_lit("if"), "==")), rt_cmp((*l_w), v_str_lit("elif"), "==")), rt_cmp((*l_w), v_str_lit("elseif"), "==")), rt_cmp((*l_w), v_str_lit("else"), "==")), rt_cmp((*l_w), v_str_lit("break"), "==")), rt_cmp((*l_w), v_str_lit("continue"), "==")))) {
g_hot_pos = 5306377;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5308421;
if (rt_truth(rt_or(rt_or(rt_or(rt_cmp((*l_w), v_str_lit("var"), "=="), rt_cmp((*l_w), v_str_lit("const"), "==")), rt_cmp((*l_w), v_str_lit("set"), "==")), rt_cmp((*l_w), v_str_lit("print"), "==")))) {
g_hot_pos = 5310473;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5312517;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_int_kw_bad(void *env, Val *args) { (void)env; (void)args; return c_mi_int_kw_bad(args[0]); }
static Fn fob_c_mi_int_kw_bad = {wrap_c_mi_int_kw_bad, 0, 0, 1, "mi_int_kw_bad"};
static Val c_mi_int_only(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_src = rt_box_new(p0);
g_hot_pos = 5324805;
Val *l_s = rt_box_new(({ rt_trace_push("mi_strip_header", 2601); Val _tr = c_mi_strip_header((*l_src)); rt_trace_pop(); _tr; }));
g_hot_pos = 5326853;
Val *l_n = rt_box_new(rt_len((*l_s)));
g_hot_pos = 5328901;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5330949;
Val *l_incomment = rt_box_new(v_bool(0));
g_hot_pos = 5332997;
Val *l_prev = rt_box_new(v_str_lit(""));
g_hot_pos = 5335045;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_hot_pos = 5337097;
Val *l_c = rt_box_new(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
g_hot_pos = 5339145;
if (rt_truth(rt_cmp((*l_c), v_str_lit("\n"), "=="))) {
g_hot_pos = 5341197;
(*l_incomment) = v_bool(0);
}
else {
g_hot_pos = 5345293;
if (rt_truth(rt_cmp((*l_c), v_str_lit("#"), "=="))) {
g_hot_pos = 5347345;
(*l_incomment) = v_bool(1);
}
else {
g_hot_pos = 5351441;
if (rt_truth(rt_not((*l_incomment)))) {
g_hot_pos = 5353493;
if (rt_truth(rt_or(rt_cmp((*l_c), v_str_lit("\""), "=="), rt_cmp((*l_c), v_str_lit("'"), "==")))) {
g_hot_pos = 5355545;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5357589;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_or(rt_or(rt_cmp((*l_c), v_str_lit("["), "=="), rt_cmp((*l_c), v_str_lit("]"), "==")), rt_cmp((*l_c), v_str_lit("{"), "==")), rt_cmp((*l_c), v_str_lit("}"), "==")), rt_cmp((*l_c), v_str_lit("."), "==")), rt_cmp((*l_c), v_str_lit(":"), "==")), rt_cmp((*l_c), v_str_lit(";"), "==")))) {
g_hot_pos = 5359641;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5361685;
if (rt_truth(rt_or(rt_or(rt_or(rt_or(rt_or(rt_or(rt_or(rt_or(rt_cmp((*l_c), v_str_lit("/"), "=="), rt_cmp((*l_c), v_str_lit("\\"), "==")), rt_cmp((*l_c), v_str_lit("@"), "==")), rt_cmp((*l_c), v_str_lit("$"), "==")), rt_cmp((*l_c), v_str_lit("?"), "==")), rt_cmp((*l_c), v_str_lit("~"), "==")), rt_cmp((*l_c), v_str_lit("&"), "==")), rt_cmp((*l_c), v_str_lit("|"), "==")), rt_cmp((*l_c), v_str_lit("^"), "==")))) {
g_hot_pos = 5363737;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5365781;
if (rt_truth(rt_and(rt_cmp((*l_c), v_str_lit("="), "=="), rt_or(rt_or(rt_or(rt_cmp((*l_prev), v_str_lit("+"), "=="), rt_cmp((*l_prev), v_str_lit("-"), "==")), rt_cmp((*l_prev), v_str_lit("*"), "==")), rt_cmp((*l_prev), v_str_lit("%"), "=="))))) {
g_hot_pos = 5367833;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
}
}
}
g_hot_pos = 5369865;
(*l_prev) = (*l_c);
g_hot_pos = 5371913;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 5376005;
Val *l_w = rt_box_new(v_str_lit(""));
g_hot_pos = 5378053;
Val *l_j = rt_box_new(v_int(0));
g_hot_pos = 5380101;
while (rt_truth(rt_cmp((*l_j), (*l_n), "<="))) {
g_hot_pos = 5382153;
Val *l_c2 = rt_box_new(v_str_lit(""));
g_hot_pos = 5384201;
if (rt_truth(rt_cmp((*l_j), (*l_n), "<"))) {
g_hot_pos = 5386253;
(*l_c2) = rt_strcut((*l_s), (*l_j), rt_add((*l_j), v_int(1)));
}
g_hot_pos = 5388297;
Val *l_isw = rt_box_new(v_bool(0));
g_hot_pos = 5390345;
if (rt_truth(rt_and(rt_cmp((*l_j), (*l_n), "<"), rt_or(({ rt_trace_push("is_digit", 2632); Val _tr = c_is_digit((*l_c2)); rt_trace_pop(); _tr; }), ({ rt_trace_push("is_alpha", 2632); Val _tr = c_is_alpha((*l_c2)); rt_trace_pop(); _tr; }))))) {
g_hot_pos = 5392397;
(*l_isw) = v_bool(1);
}
g_hot_pos = 5394441;
if (rt_truth((*l_isw))) {
g_hot_pos = 5396493;
(*l_w) = rt_add((*l_w), (*l_c2));
}
else {
g_hot_pos = 5400589;
if (rt_truth(rt_cmp(rt_len((*l_w)), v_int(0), ">"))) {
g_hot_pos = 5402641;
if (rt_truth(({ rt_trace_push("mi_int_kw_bad", 2639); Val _tr = c_mi_int_kw_bad((*l_w)); rt_trace_pop(); _tr; }))) {
g_hot_pos = 5404693;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5406737;
if (rt_truth(rt_not(({ rt_trace_push("is_digit", 2642); Val _tr = c_is_digit(rt_strcut((*l_w), v_int(0), v_int(1))); rt_trace_pop(); _tr; })))) {
g_hot_pos = 5410837;
Val *l_k = rt_box_new((*l_j));
g_hot_pos = 5412885;
while (rt_truth(rt_and(rt_cmp((*l_k), (*l_n), "<"), rt_or(rt_cmp(rt_strcut((*l_s), (*l_k), rt_add((*l_k), v_int(1))), v_str_lit(" "), "=="), rt_cmp(rt_strcut((*l_s), (*l_k), rt_add((*l_k), v_int(1))), v_str_lit("\t"), "=="))))) {
g_hot_pos = 5414937;
(*l_k) = rt_add((*l_k), v_int(1));
}
g_hot_pos = 5416981;
if (rt_truth(rt_and(rt_and(rt_cmp((*l_k), (*l_n), "<"), rt_cmp(rt_strcut((*l_s), (*l_k), rt_add((*l_k), v_int(1))), v_str_lit("("), "==")), rt_cmp((*l_w), v_str_lit("print"), "!=")))) {
g_hot_pos = 5419033;
{ Val _imp_rv = v_bool(0); rt_leave_fn(); return _imp_rv; }
}
}
g_hot_pos = 5421073;
(*l_w) = v_str_lit("");
}
}
g_hot_pos = 5423113;
(*l_j) = rt_add((*l_j), v_int(1));
}
g_hot_pos = 5425157;
{ Val _imp_rv = v_bool(1); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_int_only(void *env, Val *args) { (void)env; (void)args; return c_mi_int_only(args[0]); }
static Fn fob_c_mi_int_only = {wrap_c_mi_int_only, 0, 0, 1, "mi_int_only"};
static Val c_mi_strip_export(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_src = rt_box_new(p0);
g_hot_pos = 5431301;
Val *l_n = rt_box_new(rt_len((*l_src)));
g_hot_pos = 5433349;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5435397;
Val *l_out = rt_box_new(v_str_lit(""));
g_hot_pos = 5437445;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
g_hot_pos = 5439497;
Val *l_nl = rt_box_new(({ rt_trace_push("strfind", 2657); Val _tr = c_strfind(rt_strcut((*l_src), (*l_i), (*l_n)), v_str_lit("\n")); rt_trace_pop(); _tr; }));
g_hot_pos = 5441545;
Val *l_end = rt_box_new((*l_n));
g_hot_pos = 5443593;
Val *l_line = rt_box_new(rt_strcut((*l_src), (*l_i), (*l_n)));
g_hot_pos = 5445641;
if (rt_truth(rt_cmp((*l_nl), v_int(0), ">="))) {
g_hot_pos = 5447693;
(*l_end) = rt_add((*l_i), (*l_nl));
g_hot_pos = 5449741;
(*l_line) = rt_strcut((*l_src), (*l_i), (*l_end));
}
g_hot_pos = 5451785;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 2662); Val _tr = c_strfind(({ rt_trace_push("mi_trim", 2662); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }), v_str_lit("export ")); rt_trace_pop(); _tr; }), v_int(0), "!="))) {
g_hot_pos = 5453837;
(*l_out) = rt_add((*l_out), (*l_line));
g_hot_pos = 5455885;
if (rt_truth(rt_cmp((*l_end), (*l_n), "<"))) {
g_hot_pos = 5457937;
(*l_out) = rt_add((*l_out), v_str_lit("\n"));
}
}
g_hot_pos = 5459977;
(*l_i) = rt_add((*l_end), v_int(1));
g_hot_pos = 5462025;
if (rt_truth(rt_cmp((*l_end), (*l_n), ">="))) {
g_hot_pos = 5464077;
break;
}
}
g_hot_pos = 5466117;
{ Val _imp_rv = (*l_out); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_strip_export(void *env, Val *args) { (void)env; (void)args; return c_mi_strip_export(args[0]); }
static Fn fob_c_mi_strip_export = {wrap_c_mi_strip_export, 0, 0, 1, "mi_strip_export"};
static Val c_mi_export_symbols(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_src = rt_box_new(p0);
g_hot_pos = 5472261;
Val *l_n = rt_box_new(rt_len((*l_src)));
g_hot_pos = 5474309;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5476357;
Val *l_out = rt_box_new(v_str_lit("|"));
g_hot_pos = 5478405;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
g_hot_pos = 5480457;
Val *l_nl = rt_box_new(({ rt_trace_push("strfind", 2677); Val _tr = c_strfind(rt_strcut((*l_src), (*l_i), (*l_n)), v_str_lit("\n")); rt_trace_pop(); _tr; }));
g_hot_pos = 5482505;
Val *l_end = rt_box_new((*l_n));
g_hot_pos = 5484553;
Val *l_line = rt_box_new(rt_strcut((*l_src), (*l_i), (*l_n)));
g_hot_pos = 5486601;
if (rt_truth(rt_cmp((*l_nl), v_int(0), ">="))) {
g_hot_pos = 5488653;
(*l_end) = rt_add((*l_i), (*l_nl));
g_hot_pos = 5490701;
(*l_line) = rt_strcut((*l_src), (*l_i), (*l_end));
}
g_hot_pos = 5492745;
Val *l_t = rt_box_new(({ rt_trace_push("mi_trim", 2683); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }));
g_hot_pos = 5494793;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 2683); Val _tr = c_strfind((*l_t), v_str_lit("export ")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 5496845;
Val *l_rest = rt_box_new(({ rt_trace_push("mi_trim", 2685); Val _tr = c_mi_trim(rt_strcut((*l_t), v_int(7), rt_len((*l_t)))); rt_trace_pop(); _tr; }));
g_hot_pos = 5498893;
Val *l_j = rt_box_new(v_int(0));
g_hot_pos = 5500941;
Val *l_cur = rt_box_new(v_str_lit(""));
g_hot_pos = 5502989;
while (rt_truth(rt_cmp((*l_j), rt_len((*l_rest)), "<="))) {
g_hot_pos = 5505041;
Val *l_ch = rt_box_new(v_str_lit(""));
g_hot_pos = 5507089;
if (rt_truth(rt_cmp((*l_j), rt_len((*l_rest)), "<"))) {
g_hot_pos = 5509141;
(*l_ch) = rt_strcut((*l_rest), (*l_j), rt_add((*l_j), v_int(1)));
}
g_hot_pos = 5511185;
if (rt_truth(rt_or(rt_cmp((*l_ch), v_str_lit(","), "=="), rt_cmp((*l_j), rt_len((*l_rest)), ">=")))) {
g_hot_pos = 5513237;
Val *l_name2 = rt_box_new(({ rt_trace_push("mi_trim", 2693); Val _tr = c_mi_trim((*l_cur)); rt_trace_pop(); _tr; }));
g_hot_pos = 5515285;
if (rt_truth(rt_cmp(rt_len((*l_name2)), v_int(0), ">"))) {
g_hot_pos = 5517337;
(*l_out) = rt_add(rt_add((*l_out), (*l_name2)), v_str_lit("|"));
}
g_hot_pos = 5519381;
(*l_cur) = v_str_lit("");
}
else {
g_hot_pos = 5523477;
(*l_cur) = rt_add((*l_cur), (*l_ch));
}
g_hot_pos = 5525521;
(*l_j) = rt_add((*l_j), v_int(1));
}
}
g_hot_pos = 5527561;
(*l_i) = rt_add((*l_end), v_int(1));
g_hot_pos = 5529609;
if (rt_truth(rt_cmp((*l_end), (*l_n), ">="))) {
g_hot_pos = 5531661;
break;
}
}
g_hot_pos = 5533701;
{ Val _imp_rv = (*l_out); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_export_symbols(void *env, Val *args) { (void)env; (void)args; return c_mi_export_symbols(args[0]); }
static Fn fob_c_mi_export_symbols = {wrap_c_mi_export_symbols, 0, 0, 1, "mi_export_symbols"};
static Val c_mi_decl_symbols(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_src = rt_box_new(p0);
g_hot_pos = 5539845;
Val *l_n = rt_box_new(rt_len((*l_src)));
g_hot_pos = 5541893;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5543941;
Val *l_out = rt_box_new(v_str_lit("|"));
g_hot_pos = 5545989;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
g_hot_pos = 5548041;
Val *l_nl = rt_box_new(({ rt_trace_push("strfind", 2710); Val _tr = c_strfind(rt_strcut((*l_src), (*l_i), (*l_n)), v_str_lit("\n")); rt_trace_pop(); _tr; }));
g_hot_pos = 5550089;
Val *l_end = rt_box_new((*l_n));
g_hot_pos = 5552137;
Val *l_line = rt_box_new(rt_strcut((*l_src), (*l_i), (*l_n)));
g_hot_pos = 5554185;
if (rt_truth(rt_cmp((*l_nl), v_int(0), ">="))) {
g_hot_pos = 5556237;
(*l_end) = rt_add((*l_i), (*l_nl));
g_hot_pos = 5558285;
(*l_line) = rt_strcut((*l_src), (*l_i), (*l_end));
}
g_hot_pos = 5560329;
Val *l_t = rt_box_new(({ rt_trace_push("mi_trim", 2716); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }));
g_hot_pos = 5562377;
Val *l_head = rt_box_new(v_str_lit(""));
g_hot_pos = 5564425;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 2717); Val _tr = c_strfind((*l_t), v_str_lit("def ")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 5566477;
(*l_head) = rt_strcut((*l_t), v_int(4), rt_len((*l_t)));
}
else {
g_hot_pos = 5570573;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 2720); Val _tr = c_strfind((*l_t), v_str_lit("var ")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 5572625;
(*l_head) = rt_strcut((*l_t), v_int(4), rt_len((*l_t)));
}
}
g_hot_pos = 5574665;
if (rt_truth(rt_cmp(rt_len((*l_head)), v_int(0), ">"))) {
g_hot_pos = 5576717;
Val *l_name2 = rt_box_new(v_str_lit(""));
g_hot_pos = 5578765;
Val *l_j = rt_box_new(v_int(0));
g_hot_pos = 5580813;
while (rt_truth(rt_cmp((*l_j), rt_len((*l_head)), "<"))) {
g_hot_pos = 5582865;
Val *l_ch = rt_box_new(rt_strcut((*l_head), (*l_j), rt_add((*l_j), v_int(1))));
g_hot_pos = 5584913;
if (rt_truth(({ rt_trace_push("mi_is_word", 2728); Val _tr = c_mi_is_word((*l_ch)); rt_trace_pop(); _tr; }))) {
g_hot_pos = 5586965;
(*l_name2) = rt_add((*l_name2), (*l_ch));
g_hot_pos = 5589013;
(*l_j) = rt_add((*l_j), v_int(1));
}
else {
g_hot_pos = 5593109;
break;
}
}
g_hot_pos = 5595149;
if (rt_truth(rt_and(rt_cmp(rt_len((*l_name2)), v_int(0), ">"), rt_cmp(({ rt_trace_push("strfind", 2732); Val _tr = c_strfind((*l_out), rt_add(rt_add(v_str_lit("|"), (*l_name2)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), "<")))) {
g_hot_pos = 5597201;
(*l_out) = rt_add(rt_add((*l_out), (*l_name2)), v_str_lit("|"));
}
}
g_hot_pos = 5599241;
(*l_i) = rt_add((*l_end), v_int(1));
g_hot_pos = 5601289;
if (rt_truth(rt_cmp((*l_end), (*l_n), ">="))) {
g_hot_pos = 5603341;
break;
}
}
g_hot_pos = 5605381;
{ Val _imp_rv = (*l_out); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_decl_symbols(void *env, Val *args) { (void)env; (void)args; return c_mi_decl_symbols(args[0]); }
static Fn fob_c_mi_decl_symbols = {wrap_c_mi_decl_symbols, 0, 0, 1, "mi_decl_symbols"};
static Val c_mi_mangle_symbols(Val p0, Val p1, Val p2) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_src = rt_box_new(p0);
Val *l_syms = rt_box_new(p1);
Val *l_prefix = rt_box_new(p2);
g_hot_pos = 5611525;
Val *l_out = rt_box_new((*l_src));
g_hot_pos = 5613573;
Val *l_list = rt_box_new(rt_strcut((*l_syms), v_int(1), rt_len((*l_syms))));
g_hot_pos = 5615621;
Val *l_j = rt_box_new(v_int(0));
g_hot_pos = 5617669;
while (rt_truth(rt_cmp((*l_j), rt_len((*l_list)), "<"))) {
g_hot_pos = 5619721;
Val *l_bar = rt_box_new(({ rt_trace_push("strfind", 2745); Val _tr = c_strfind(rt_strcut((*l_list), (*l_j), rt_len((*l_list))), v_str_lit("|")); rt_trace_pop(); _tr; }));
g_hot_pos = 5621769;
if (rt_truth(rt_cmp((*l_bar), v_int(0), "<"))) {
g_hot_pos = 5623821;
break;
}
g_hot_pos = 5625865;
Val *l_name2 = rt_box_new(rt_strcut((*l_list), (*l_j), rt_add((*l_j), (*l_bar))));
g_hot_pos = 5627913;
(*l_out) = ({ rt_trace_push("mi_replace_word", 2749); Val _tr = c_mi_replace_word((*l_out), (*l_name2), rt_add((*l_prefix), (*l_name2))); rt_trace_pop(); _tr; });
g_hot_pos = 5629961;
(*l_j) = rt_add(rt_add((*l_j), (*l_bar)), v_int(1));
}
g_hot_pos = 5632005;
{ Val _imp_rv = (*l_out); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_mangle_symbols(void *env, Val *args) { (void)env; (void)args; return c_mi_mangle_symbols(args[0], args[1], args[2]); }
static Fn fob_c_mi_mangle_symbols = {wrap_c_mi_mangle_symbols, 0, 0, 3, "mi_mangle_symbols"};
static Val c_mi_attrs_of(Val p0, Val p1) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_syms = rt_box_new(p0);
Val *l_prefix = rt_box_new(p1);
g_hot_pos = 5638149;
Val *l_out = rt_box_new(v_str_lit("{"));
g_hot_pos = 5640197;
Val *l_list = rt_box_new(rt_strcut((*l_syms), v_int(1), rt_len((*l_syms))));
g_hot_pos = 5642245;
Val *l_j = rt_box_new(v_int(0));
g_hot_pos = 5644293;
Val *l_first = rt_box_new(v_bool(1));
g_hot_pos = 5646341;
while (rt_truth(rt_cmp((*l_j), rt_len((*l_list)), "<"))) {
g_hot_pos = 5648393;
Val *l_bar = rt_box_new(({ rt_trace_push("strfind", 2759); Val _tr = c_strfind(rt_strcut((*l_list), (*l_j), rt_len((*l_list))), v_str_lit("|")); rt_trace_pop(); _tr; }));
g_hot_pos = 5650441;
if (rt_truth(rt_cmp((*l_bar), v_int(0), "<"))) {
g_hot_pos = 5652493;
break;
}
g_hot_pos = 5654537;
Val *l_name2 = rt_box_new(rt_strcut((*l_list), (*l_j), rt_add((*l_j), (*l_bar))));
g_hot_pos = 5656585;
if (rt_truth(rt_not((*l_first)))) {
g_hot_pos = 5658637;
(*l_out) = rt_add((*l_out), v_str_lit(", "));
}
g_hot_pos = 5660681;
(*l_first) = v_bool(0);
g_hot_pos = 5662729;
(*l_out) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_out), v_str_lit("\"")), (*l_name2)), v_str_lit("\": ")), (*l_prefix)), (*l_name2));
g_hot_pos = 5664777;
(*l_j) = rt_add(rt_add((*l_j), (*l_bar)), v_int(1));
}
g_hot_pos = 5666821;
{ Val _imp_rv = rt_add((*l_out), v_str_lit("}")); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_attrs_of(void *env, Val *args) { (void)env; (void)args; return c_mi_attrs_of(args[0], args[1]); }
static Fn fob_c_mi_attrs_of = {wrap_c_mi_attrs_of, 0, 0, 2, "mi_attrs_of"};
static Val c_mi_indent_of(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
g_hot_pos = 5672965;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5675013;
while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
g_hot_pos = 5677065;
Val *l_c = rt_box_new(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
g_hot_pos = 5679113;
if (rt_truth(rt_or(rt_cmp((*l_c), v_str_lit(" "), "=="), rt_cmp((*l_c), v_str_lit("\t"), "==")))) {
g_hot_pos = 5681165;
(*l_i) = rt_add((*l_i), v_int(1));
}
else {
g_hot_pos = 5685261;
break;
}
}
g_hot_pos = 5687301;
{ Val _imp_rv = rt_strcut((*l_s), v_int(0), (*l_i)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_indent_of(void *env, Val *args) { (void)env; (void)args; return c_mi_indent_of(args[0]); }
static Fn fob_c_mi_indent_of = {wrap_c_mi_indent_of, 0, 0, 1, "mi_indent_of"};
static Val c_mi_split_import(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_rest = rt_box_new(p0);
g_hot_pos = 5695493;
Val *l_pos = rt_box_new(({ rt_trace_push("strfind", 2782); Val _tr = c_strfind((*l_rest), v_str_lit(" as ")); rt_trace_pop(); _tr; }));
g_hot_pos = 5697541;
if (rt_truth(rt_cmp((*l_pos), v_int(0), ">="))) {
g_hot_pos = 5699593;
Val *l_mod1 = rt_box_new(({ rt_trace_push("mi_trim", 2784); Val _tr = c_mi_trim(rt_strcut((*l_rest), v_int(0), (*l_pos))); rt_trace_pop(); _tr; }));
g_hot_pos = 5701641;
Val *l_alias1 = rt_box_new(({ rt_trace_push("mi_trim", 2785); Val _tr = c_mi_trim(rt_strcut((*l_rest), rt_add((*l_pos), v_int(4)), rt_len((*l_rest)))); rt_trace_pop(); _tr; }));
g_hot_pos = 5703689;
{ Val _imp_rv = rt_add(rt_add((*l_mod1), v_str_lit("|")), (*l_alias1)); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5705733;
Val *l_mod2 = rt_box_new(({ rt_trace_push("mi_trim", 2787); Val _tr = c_mi_trim((*l_rest)); rt_trace_pop(); _tr; }));
g_hot_pos = 5707781;
Val *l_alias2 = rt_box_new((*l_mod2));
g_hot_pos = 5709829;
Val *l_i = rt_box_new(rt_sub(rt_len((*l_mod2)), v_int(1)));
g_hot_pos = 5711877;
while (rt_truth(rt_cmp((*l_i), v_int(0), ">="))) {
g_hot_pos = 5713929;
Val *l_c = rt_box_new(rt_strcut((*l_mod2), (*l_i), rt_add((*l_i), v_int(1))));
g_hot_pos = 5715977;
if (rt_truth(rt_or(rt_or(rt_cmp((*l_c), v_str_lit("."), "=="), rt_cmp((*l_c), v_str_lit("/"), "==")), rt_cmp((*l_c), v_str_lit("\\"), "==")))) {
g_hot_pos = 5718029;
(*l_alias2) = rt_strcut((*l_mod2), rt_add((*l_i), v_int(1)), rt_len((*l_mod2)));
g_hot_pos = 5720077;
break;
}
g_hot_pos = 5722121;
(*l_i) = rt_sub((*l_i), v_int(1));
}
g_hot_pos = 5724165;
{ Val _imp_rv = rt_add(rt_add((*l_mod2), v_str_lit("|")), (*l_alias2)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_split_import(void *env, Val *args) { (void)env; (void)args; return c_mi_split_import(args[0]); }
static Fn fob_c_mi_split_import = {wrap_c_mi_split_import, 0, 0, 1, "mi_split_import"};
static Val c_mi_line_at(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_pos = rt_box_new(p0);
g_hot_pos = 5732357;
Val *l_n = rt_box_new(rt_len(g_gsrc));
g_hot_pos = 5734405;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5736453;
Val *l_line = rt_box_new(v_int(1));
g_hot_pos = 5738501;
if (rt_truth(rt_cmp((*l_pos), g_gline_cpos, ">="))) {
g_hot_pos = 5740553;
(*l_i) = g_gline_cpos;
g_hot_pos = 5742601;
(*l_line) = g_gline_cline;
}
g_hot_pos = 5744645;
while (rt_truth(rt_and(rt_cmp((*l_i), (*l_pos), "<"), rt_cmp((*l_i), (*l_n), "<")))) {
g_hot_pos = 5746697;
if (rt_truth(rt_cmp(rt_strcut(g_gsrc, (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("\n"), "=="))) {
g_hot_pos = 5748749;
(*l_line) = rt_add((*l_line), v_int(1));
}
g_hot_pos = 5750793;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 5752837;
if (rt_truth(rt_cmp((*l_i), g_gline_cpos, ">"))) {
g_hot_pos = 5754889;
g_gline_cpos = (*l_i);
g_hot_pos = 5756937;
g_gline_cline = (*l_line);
}
g_hot_pos = 5758981;
{ Val _imp_rv = (*l_line); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_line_at(void *env, Val *args) { (void)env; (void)args; return c_mi_line_at(args[0]); }
static Fn fob_c_mi_line_at = {wrap_c_mi_line_at, 0, 0, 1, "mi_line_at"};
static Val c_mi_col_at(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_pos = rt_box_new(p0);
g_hot_pos = 5767173;
Val *l_i = rt_box_new((*l_pos));
g_hot_pos = 5769221;
Val *l_n = rt_box_new(rt_len(g_gsrc));
g_hot_pos = 5771269;
if (rt_truth(rt_cmp((*l_i), (*l_n), ">"))) {
g_hot_pos = 5773321;
(*l_i) = (*l_n);
}
g_hot_pos = 5775365;
while (rt_truth(rt_cmp((*l_i), v_int(0), ">"))) {
g_hot_pos = 5777417;
if (rt_truth(rt_cmp(rt_strcut(g_gsrc, rt_sub((*l_i), v_int(1)), (*l_i)), v_str_lit("\n"), "=="))) {
g_hot_pos = 5779469;
break;
}
g_hot_pos = 5781513;
(*l_i) = rt_sub((*l_i), v_int(1));
}
g_hot_pos = 5783557;
{ Val _imp_rv = rt_add(rt_sub((*l_pos), (*l_i)), v_int(1)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_col_at(void *env, Val *args) { (void)env; (void)args; return c_mi_col_at(args[0]); }
static Fn fob_c_mi_col_at = {wrap_c_mi_col_at, 0, 0, 1, "mi_col_at"};
static Val c_mi_atoi(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_s = rt_box_new(p0);
g_hot_pos = 5791749;
Val *l_v = rt_box_new(v_int(0));
g_hot_pos = 5793797;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5795845;
Val *l_n = rt_box_new(rt_len((*l_s)));
g_hot_pos = 5797893;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_hot_pos = 5799945;
Val *l_c = rt_box_new(rt_ord(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1)))));
g_hot_pos = 5801993;
if (rt_truth(rt_or(rt_cmp((*l_c), v_int(48), "<"), rt_cmp((*l_c), v_int(57), ">")))) {
g_hot_pos = 5804045;
break;
}
g_hot_pos = 5806089;
(*l_v) = rt_add(rt_mul((*l_v), v_int(10)), rt_sub((*l_c), v_int(48)));
g_hot_pos = 5808137;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 5810181;
{ Val _imp_rv = (*l_v); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_atoi(void *env, Val *args) { (void)env; (void)args; return c_mi_atoi(args[0]); }
static Fn fob_c_mi_atoi = {wrap_c_mi_atoi, 0, 0, 1, "mi_atoi"};
static Val c_mi_modfile(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_name = rt_box_new(p0);
g_hot_pos = 5818373;
{ Val _imp_rv = rt_add(rt_strreplace((*l_name), v_str_lit("."), v_str_lit("/")), v_str_lit(".impor")); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_modfile(void *env, Val *args) { (void)env; (void)args; return c_mi_modfile(args[0]); }
static Fn fob_c_mi_modfile = {wrap_c_mi_modfile, 0, 0, 1, "mi_modfile"};
static Val c_mi_file_id(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_name = rt_box_new(p0);
g_hot_pos = 5826565;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5828613;
Val *l_idx = rt_box_new(v_int(1));
g_hot_pos = 5830661;
Val *l_cur = rt_box_new(v_str_lit(""));
g_hot_pos = 5832709;
Val *l_n = rt_box_new(rt_len(g_gfnames));
g_hot_pos = 5834757;
Val *l_started = rt_box_new(v_bool(0));
g_hot_pos = 5836805;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_hot_pos = 5838857;
Val *l_c = rt_box_new(rt_strcut(g_gfnames, (*l_i), rt_add((*l_i), v_int(1))));
g_hot_pos = 5840905;
if (rt_truth(rt_cmp((*l_c), v_str_lit("|"), "=="))) {
g_hot_pos = 5842957;
if (rt_truth((*l_started))) {
g_hot_pos = 5845009;
if (rt_truth(rt_cmp((*l_cur), (*l_name), "=="))) {
g_hot_pos = 5847061;
{ Val _imp_rv = (*l_idx); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5849105;
(*l_idx) = rt_add((*l_idx), v_int(1));
}
else {
g_hot_pos = 5853201;
(*l_started) = v_bool(1);
}
g_hot_pos = 5855245;
(*l_cur) = v_str_lit("");
}
else {
g_hot_pos = 5859341;
(*l_cur) = rt_add((*l_cur), (*l_c));
}
g_hot_pos = 5861385;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 5863429;
if (rt_truth(rt_and(rt_cmp(rt_len((*l_name)), v_int(0), ">"), rt_cmp((*l_idx), v_int(15), "<")))) {
g_hot_pos = 5865481;
g_gfnames = rt_add(rt_add(g_gfnames, (*l_name)), v_str_lit("|"));
g_hot_pos = 5867529;
{ Val _imp_rv = (*l_idx); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 5869573;
{ Val _imp_rv = v_int(0); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_file_id(void *env, Val *args) { (void)env; (void)args; return c_mi_file_id(args[0]); }
static Fn fob_c_mi_file_id = {wrap_c_mi_file_id, 0, 0, 1, "mi_file_id"};
static Val c_mi_filetab_def() {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
g_hot_pos = 5877765;
Val *l_s = rt_box_new(v_str_lit("static void mi_filetab_init(void) {\n    g_filetab[0] = \"\";\n"));
g_hot_pos = 5879813;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5881861;
Val *l_idx = rt_box_new(v_int(1));
g_hot_pos = 5883909;
Val *l_cur = rt_box_new(v_str_lit(""));
g_hot_pos = 5885957;
Val *l_n = rt_box_new(rt_len(g_gfnames));
g_hot_pos = 5888005;
Val *l_started = rt_box_new(v_bool(0));
g_hot_pos = 5890053;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_hot_pos = 5892105;
Val *l_c = rt_box_new(rt_strcut(g_gfnames, (*l_i), rt_add((*l_i), v_int(1))));
g_hot_pos = 5894153;
if (rt_truth(rt_cmp((*l_c), v_str_lit("|"), "=="))) {
g_hot_pos = 5896205;
if (rt_truth(rt_and((*l_started), rt_cmp(rt_len((*l_cur)), v_int(0), ">")))) {
g_hot_pos = 5898257;
(*l_s) = rt_add(rt_add(rt_add(rt_add(rt_add((*l_s), v_str_lit("    g_filetab[")), rt_tostr((*l_idx))), v_str_lit("] = \"")), (*l_cur)), v_str_lit("\";\n"));
g_hot_pos = 5900305;
(*l_idx) = rt_add((*l_idx), v_int(1));
}
else {
g_hot_pos = 5904401;
(*l_started) = v_bool(1);
}
g_hot_pos = 5906445;
(*l_cur) = v_str_lit("");
}
else {
g_hot_pos = 5910541;
(*l_cur) = rt_add((*l_cur), (*l_c));
}
g_hot_pos = 5912585;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 5914629;
{ Val _imp_rv = rt_add((*l_s), v_str_lit("}\n")); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_filetab_def(void *env, Val *args) { (void)env; (void)args; return c_mi_filetab_def(); }
static Fn fob_c_mi_filetab_def = {wrap_c_mi_filetab_def, 0, 0, 0, "mi_filetab_def"};
static Val c_mi_bias_at(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_lno = rt_box_new(p0);
g_hot_pos = 5922821;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5924869;
Val *l_n = rt_box_new(rt_len(g_gcbias));
g_hot_pos = 5926917;
Val *l_v = rt_box_new(v_int(0));
g_hot_pos = 5928965;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_hot_pos = 5931017;
Val *l_k = rt_box_new(({ rt_trace_push("strfind", 2897); Val _tr = c_strfind(rt_strcut(g_gcbias, (*l_i), (*l_n)), v_str_lit(";")); rt_trace_pop(); _tr; }));
g_hot_pos = 5933065;
Val *l_j = rt_box_new((*l_n));
g_hot_pos = 5935113;
if (rt_truth(rt_cmp((*l_k), v_int(0), ">="))) {
g_hot_pos = 5937165;
(*l_j) = rt_add((*l_i), (*l_k));
}
g_hot_pos = 5939209;
Val *l_rec = rt_box_new(rt_strcut(g_gcbias, (*l_i), (*l_j)));
g_hot_pos = 5941257;
Val *l_b1 = rt_box_new(({ rt_trace_push("strfind", 2902); Val _tr = c_strfind((*l_rec), v_str_lit("|")); rt_trace_pop(); _tr; }));
g_hot_pos = 5943305;
if (rt_truth(rt_cmp((*l_b1), v_int(0), ">"))) {
g_hot_pos = 5945357;
if (rt_truth(rt_cmp(({ rt_trace_push("mi_atoi", 2903); Val _tr = c_mi_atoi(rt_strcut((*l_rec), v_int(0), (*l_b1))); rt_trace_pop(); _tr; }), (*l_lno), "=="))) {
g_hot_pos = 5947409;
(*l_v) = ({ rt_trace_push("mi_atoi", 2905); Val _tr = c_mi_atoi(rt_strcut((*l_rec), rt_add((*l_b1), v_int(1)), rt_len((*l_rec)))); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 5949449;
(*l_i) = rt_add((*l_j), v_int(1));
}
g_hot_pos = 5951493;
{ Val _imp_rv = (*l_v); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_bias_at(void *env, Val *args) { (void)env; (void)args; return c_mi_bias_at(args[0]); }
static Fn fob_c_mi_bias_at = {wrap_c_mi_bias_at, 0, 0, 1, "mi_bias_at"};
static Val c_mi_seg_lookup(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_el = rt_box_new(p0);
g_hot_pos = 5961733;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 5963781;
Val *l_n = rt_box_new(rt_len(g_gseg));
g_hot_pos = 5965829;
Val *l_best = rt_box_new(v_str_lit(""));
g_hot_pos = 5967877;
Val *l_beststart = rt_box_new(v_int(0));
g_hot_pos = 5969925;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_hot_pos = 5971977;
Val *l_k = rt_box_new(({ rt_trace_push("strfind", 2917); Val _tr = c_strfind(rt_strcut(g_gseg, (*l_i), (*l_n)), v_str_lit(";")); rt_trace_pop(); _tr; }));
g_hot_pos = 5974025;
Val *l_j = rt_box_new((*l_n));
g_hot_pos = 5976073;
if (rt_truth(rt_cmp((*l_k), v_int(0), ">="))) {
g_hot_pos = 5978125;
(*l_j) = rt_add((*l_i), (*l_k));
}
g_hot_pos = 5980169;
Val *l_rec = rt_box_new(rt_strcut(g_gseg, (*l_i), (*l_j)));
g_hot_pos = 5982217;
Val *l_b1 = rt_box_new(({ rt_trace_push("strfind", 2922); Val _tr = c_strfind((*l_rec), v_str_lit("|")); rt_trace_pop(); _tr; }));
g_hot_pos = 5984265;
if (rt_truth(rt_cmp((*l_b1), v_int(0), ">"))) {
g_hot_pos = 5986317;
Val *l_st = rt_box_new(({ rt_trace_push("mi_atoi", 2924); Val _tr = c_mi_atoi(rt_strcut((*l_rec), v_int(0), (*l_b1))); rt_trace_pop(); _tr; }));
g_hot_pos = 5988365;
if (rt_truth(rt_and(rt_cmp((*l_el), (*l_st), ">="), rt_cmp((*l_st), (*l_beststart), ">=")))) {
g_hot_pos = 5990417;
Val *l_rest = rt_box_new(rt_strcut((*l_rec), rt_add((*l_b1), v_int(1)), rt_len((*l_rec))));
g_hot_pos = 5992465;
Val *l_b2 = rt_box_new(({ rt_trace_push("strfind", 2927); Val _tr = c_strfind((*l_rest), v_str_lit("|")); rt_trace_pop(); _tr; }));
g_hot_pos = 5994513;
Val *l_fn = rt_box_new((*l_rest));
g_hot_pos = 5996561;
Val *l_dl = rt_box_new(v_int(0));
g_hot_pos = 5998609;
if (rt_truth(rt_cmp((*l_b2), v_int(0), ">="))) {
g_hot_pos = 6000661;
(*l_fn) = rt_strcut((*l_rest), v_int(0), (*l_b2));
g_hot_pos = 6002709;
(*l_dl) = ({ rt_trace_push("mi_atoi", 2932); Val _tr = c_mi_atoi(rt_strcut((*l_rest), rt_add((*l_b2), v_int(1)), rt_len((*l_rest)))); rt_trace_pop(); _tr; });
}
g_hot_pos = 6004753;
(*l_best) = rt_add(rt_add((*l_fn), v_str_lit("|")), rt_tostr(rt_add(rt_add(rt_sub((*l_el), (*l_st)), v_int(1)), (*l_dl))));
g_hot_pos = 6006801;
(*l_beststart) = (*l_st);
}
}
g_hot_pos = 6008841;
(*l_i) = rt_add((*l_j), v_int(1));
}
g_hot_pos = 6010885;
{ Val _imp_rv = (*l_best); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_seg_lookup(void *env, Val *args) { (void)env; (void)args; return c_mi_seg_lookup(args[0]); }
static Fn fob_c_mi_seg_lookup = {wrap_c_mi_seg_lookup, 0, 0, 1, "mi_seg_lookup"};
static Val c_mi_src_line(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_no = rt_box_new(p0);
g_hot_pos = 6019077;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 6021125;
Val *l_line = rt_box_new(v_int(1));
g_hot_pos = 6023173;
Val *l_start = rt_box_new(v_int(0));
g_hot_pos = 6025221;
Val *l_n = rt_box_new(rt_len(g_gsrc));
g_hot_pos = 6027269;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
g_hot_pos = 6029321;
if (rt_truth(rt_or(rt_cmp((*l_i), (*l_n), "=="), rt_cmp(rt_strcut(g_gsrc, (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("\n"), "==")))) {
g_hot_pos = 6031373;
if (rt_truth(rt_cmp((*l_line), (*l_no), "=="))) {
g_hot_pos = 6033425;
{ Val _imp_rv = rt_strcut(g_gsrc, (*l_start), (*l_i)); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 6035469;
(*l_line) = rt_add((*l_line), v_int(1));
g_hot_pos = 6037517;
(*l_start) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 6039561;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 6041605;
{ Val _imp_rv = v_str_lit(""); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_src_line(void *env, Val *args) { (void)env; (void)args; return c_mi_src_line(args[0]); }
static Fn fob_c_mi_src_line = {wrap_c_mi_src_line, 0, 0, 1, "mi_src_line"};
static Val c_mi_split_from(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_rest = rt_box_new(p0);
g_hot_pos = 6049797;
Val *l_pos = rt_box_new(({ rt_trace_push("strfind", 2955); Val _tr = c_strfind((*l_rest), v_str_lit(" import ")); rt_trace_pop(); _tr; }));
g_hot_pos = 6051845;
if (rt_truth(rt_cmp((*l_pos), v_int(0), "<"))) {
g_hot_pos = 6053897;
{ Val _imp_rv = v_str_lit(""); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 6055941;
Val *l_mod1 = rt_box_new(({ rt_trace_push("mi_trim", 2958); Val _tr = c_mi_trim(rt_strcut((*l_rest), v_int(0), (*l_pos))); rt_trace_pop(); _tr; }));
g_hot_pos = 6057989;
Val *l_names1 = rt_box_new(({ rt_trace_push("mi_trim", 2959); Val _tr = c_mi_trim(rt_strcut((*l_rest), rt_add((*l_pos), v_int(8)), rt_len((*l_rest)))); rt_trace_pop(); _tr; }));
g_hot_pos = 6060037;
{ Val _imp_rv = rt_add(rt_add((*l_mod1), v_str_lit("|")), (*l_names1)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_split_from(void *env, Val *args) { (void)env; (void)args; return c_mi_split_from(args[0]); }
static Fn fob_c_mi_split_from = {wrap_c_mi_split_from, 0, 0, 1, "mi_split_from"};
static Val c_mi_prefix_of(Val p0) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_modname = rt_box_new(p0);
g_hot_pos = 6066181;
{ Val _imp_rv = rt_add(rt_add(v_str_lit("mi_"), ({ rt_trace_push("mi_sanitize", 2962); Val _tr = c_mi_sanitize((*l_modname)); rt_trace_pop(); _tr; })), v_str_lit("_")); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_prefix_of(void *env, Val *args) { (void)env; (void)args; return c_mi_prefix_of(args[0]); }
static Fn fob_c_mi_prefix_of = {wrap_c_mi_prefix_of, 0, 0, 1, "mi_prefix_of"};
static Val c_mi_read_module(Val p0, Val p1) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_modname = rt_box_new(p0);
Val *l_script = rt_box_new(p1);
g_hot_pos = 6072325;
Val *l_rel = rt_box_new(rt_add(({ rt_trace_push("mi_replace_dots", 2965); Val _tr = c_mi_replace_dots((*l_modname)); rt_trace_pop(); _tr; }), v_str_lit(".impor")));
g_hot_pos = 6074373;
Val *l_mpath = rt_box_new(rt_add(({ rt_trace_push("mi_dir_of", 2966); Val _tr = c_mi_dir_of((*l_script)); rt_trace_pop(); _tr; }), (*l_rel)));
g_hot_pos = 6076421;
Val *l_msrc = rt_box_new(v_str_lit(""));
g_hot_pos = 6078469;
if (rt_truth(rt_fileexists((*l_mpath)))) {
g_hot_pos = 6080521;
(*l_msrc) = rt_fileread((*l_mpath));
}
g_hot_pos = 6082565;
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), "=="))) {
g_hot_pos = 6084617;
(*l_mpath) = (*l_rel);
g_hot_pos = 6086665;
if (rt_truth(rt_fileexists((*l_mpath)))) {
g_hot_pos = 6088717;
(*l_msrc) = rt_fileread((*l_mpath));
}
}
g_hot_pos = 6090757;
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), "=="))) {
g_hot_pos = 6094857;
(*l_mpath) = rt_add(v_str_lit("impor/"), (*l_rel));
g_hot_pos = 6096905;
if (rt_truth(rt_fileexists((*l_mpath)))) {
g_hot_pos = 6098957;
(*l_msrc) = rt_fileread((*l_mpath));
}
}
g_hot_pos = 6100997;
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), "=="))) {
g_hot_pos = 6103049;
(*l_mpath) = rt_add(rt_add(({ rt_trace_push("mi_dir_of", 2980); Val _tr = c_mi_dir_of((*l_script)); rt_trace_pop(); _tr; }), v_str_lit("../impor/")), (*l_rel));
g_hot_pos = 6105097;
if (rt_truth(rt_fileexists((*l_mpath)))) {
g_hot_pos = 6107149;
(*l_msrc) = rt_fileread((*l_mpath));
}
}
g_hot_pos = 6109189;
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), "=="))) {
g_hot_pos = 6113289;
(*l_mpath) = rt_add(rt_add(g_ghome, v_str_lit("/impor/")), (*l_rel));
g_hot_pos = 6115337;
if (rt_truth(rt_fileexists((*l_mpath)))) {
g_hot_pos = 6117389;
(*l_msrc) = rt_fileread((*l_mpath));
}
}
g_hot_pos = 6119429;
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), "=="))) {
g_hot_pos = 6121481;
(*l_mpath) = rt_add(rt_add(g_ghome, v_str_lit("/")), (*l_rel));
g_hot_pos = 6123529;
if (rt_truth(rt_fileexists((*l_mpath)))) {
g_hot_pos = 6125581;
(*l_msrc) = rt_fileread((*l_mpath));
}
}
g_hot_pos = 6127621;
{ Val _imp_rv = (*l_msrc); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_read_module(void *env, Val *args) { (void)env; (void)args; return c_mi_read_module(args[0], args[1]); }
static Fn fob_c_mi_read_module = {wrap_c_mi_read_module, 0, 0, 2, "mi_read_module"};
static Val c_mi_bind_from(Val p0, Val p1, Val p2) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_names = rt_box_new(p0);
Val *l_syms = rt_box_new(p1);
Val *l_prefix = rt_box_new(p2);
g_hot_pos = 6135813;
Val *l_out = rt_box_new(v_str_lit(""));
g_hot_pos = 6137861;
if (rt_truth(rt_cmp((*l_names), v_str_lit("*"), "=="))) {
g_hot_pos = 6139913;
Val *l_list0 = rt_box_new(rt_strcut((*l_syms), v_int(1), rt_len((*l_syms))));
g_hot_pos = 6141961;
Val *l_j0 = rt_box_new(v_int(0));
g_hot_pos = 6144009;
while (rt_truth(rt_cmp((*l_j0), rt_len((*l_list0)), "<"))) {
g_hot_pos = 6146061;
Val *l_bar0 = rt_box_new(({ rt_trace_push("strfind", 3002); Val _tr = c_strfind(rt_strcut((*l_list0), (*l_j0), rt_len((*l_list0))), v_str_lit("|")); rt_trace_pop(); _tr; }));
g_hot_pos = 6148109;
if (rt_truth(rt_cmp((*l_bar0), v_int(0), "<"))) {
g_hot_pos = 6150161;
break;
}
g_hot_pos = 6152205;
Val *l_n0 = rt_box_new(rt_strcut((*l_list0), (*l_j0), rt_add((*l_j0), (*l_bar0))));
g_hot_pos = 6154253;
if (rt_truth(rt_cmp(rt_len((*l_n0)), v_int(0), ">"))) {
g_hot_pos = 6156305;
(*l_out) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_out), v_str_lit("var ")), (*l_n0)), v_str_lit(" = ")), (*l_prefix)), (*l_n0)), v_str_lit("\n"));
}
g_hot_pos = 6158349;
(*l_j0) = rt_add(rt_add((*l_j0), (*l_bar0)), v_int(1));
}
g_hot_pos = 6160393;
{ Val _imp_rv = (*l_out); rt_leave_fn(); return _imp_rv; }
}
g_hot_pos = 6162437;
Val *l_n = rt_box_new(rt_len((*l_names)));
g_hot_pos = 6164485;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 6166533;
Val *l_cur = rt_box_new(v_str_lit(""));
g_hot_pos = 6168581;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
g_hot_pos = 6170633;
Val *l_ch = rt_box_new(v_str_lit(""));
g_hot_pos = 6172681;
if (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_hot_pos = 6174733;
(*l_ch) = rt_strcut((*l_names), (*l_i), rt_add((*l_i), v_int(1)));
}
g_hot_pos = 6176777;
if (rt_truth(rt_or(rt_cmp((*l_ch), v_str_lit(","), "=="), rt_cmp((*l_i), (*l_n), ">=")))) {
g_hot_pos = 6178829;
Val *l_item = rt_box_new(({ rt_trace_push("mi_trim", 3018); Val _tr = c_mi_trim((*l_cur)); rt_trace_pop(); _tr; }));
g_hot_pos = 6180877;
if (rt_truth(rt_cmp(rt_len((*l_item)), v_int(0), ">"))) {
g_hot_pos = 6182929;
Val *l_apos = rt_box_new(({ rt_trace_push("strfind", 3020); Val _tr = c_strfind((*l_item), v_str_lit(" as ")); rt_trace_pop(); _tr; }));
g_hot_pos = 6184977;
if (rt_truth(rt_cmp((*l_apos), v_int(0), ">="))) {
g_hot_pos = 6187029;
Val *l_orig = rt_box_new(({ rt_trace_push("mi_trim", 3022); Val _tr = c_mi_trim(rt_strcut((*l_item), v_int(0), (*l_apos))); rt_trace_pop(); _tr; }));
g_hot_pos = 6189077;
Val *l_localname = rt_box_new(({ rt_trace_push("mi_trim", 3023); Val _tr = c_mi_trim(rt_strcut((*l_item), rt_add((*l_apos), v_int(4)), rt_len((*l_item)))); rt_trace_pop(); _tr; }));
g_hot_pos = 6191125;
(*l_out) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_out), v_str_lit("var ")), (*l_localname)), v_str_lit(" = ")), (*l_prefix)), (*l_orig)), v_str_lit("\n"));
}
else {
g_hot_pos = 6195221;
(*l_out) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_out), v_str_lit("var ")), (*l_item)), v_str_lit(" = ")), (*l_prefix)), (*l_item)), v_str_lit("\n"));
}
}
g_hot_pos = 6197261;
(*l_cur) = v_str_lit("");
}
else {
g_hot_pos = 6201357;
(*l_cur) = rt_add((*l_cur), (*l_ch));
}
g_hot_pos = 6203401;
(*l_i) = rt_add((*l_i), v_int(1));
}
g_hot_pos = 6205445;
{ Val _imp_rv = (*l_out); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_bind_from(void *env, Val *args) { (void)env; (void)args; return c_mi_bind_from(args[0], args[1], args[2]); }
static Fn fob_c_mi_bind_from = {wrap_c_mi_bind_from, 0, 0, 3, "mi_bind_from"};
static Val c_mi_bind_module_imports(Val p0, Val p1) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_body = rt_box_new(p0);
Val *l_script = rt_box_new(p1);
g_hot_pos = 6215685;
Val *l_out = rt_box_new(v_str_lit(""));
g_hot_pos = 6217733;
Val *l_pre = rt_box_new(v_str_lit(""));
g_hot_pos = 6219781;
Val *l_n = rt_box_new(rt_len((*l_body)));
g_hot_pos = 6221829;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 6223877;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
g_hot_pos = 6225929;
Val *l_nl = rt_box_new(({ rt_trace_push("strfind", 3041); Val _tr = c_strfind(rt_strcut((*l_body), (*l_i), (*l_n)), v_str_lit("\n")); rt_trace_pop(); _tr; }));
g_hot_pos = 6227977;
Val *l_end = rt_box_new((*l_n));
g_hot_pos = 6230025;
Val *l_line = rt_box_new(rt_strcut((*l_body), (*l_i), (*l_n)));
g_hot_pos = 6232073;
if (rt_truth(rt_cmp((*l_nl), v_int(0), ">="))) {
g_hot_pos = 6234125;
(*l_end) = rt_add((*l_i), (*l_nl));
g_hot_pos = 6236173;
(*l_line) = rt_strcut((*l_body), (*l_i), (*l_end));
}
g_hot_pos = 6238217;
Val *l_t = rt_box_new(({ rt_trace_push("mi_trim", 3047); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }));
g_hot_pos = 6240265;
Val *l_handled = rt_box_new(v_bool(0));
g_hot_pos = 6242313;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3048); Val _tr = c_strfind((*l_t), v_str_lit("import ")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 6244365;
(*l_handled) = v_bool(1);
g_hot_pos = 6246413;
Val *l_rest = rt_box_new(({ rt_trace_push("mi_trim", 3051); Val _tr = c_mi_trim(rt_strcut((*l_t), v_int(7), rt_len((*l_t)))); rt_trace_pop(); _tr; }));
g_hot_pos = 6248461;
Val *l_pair = rt_box_new(({ rt_trace_push("mi_split_import", 3052); Val _tr = c_mi_split_import((*l_rest)); rt_trace_pop(); _tr; }));
g_hot_pos = 6250509;
Val *l_bar = rt_box_new(({ rt_trace_push("strfind", 3053); Val _tr = c_strfind((*l_pair), v_str_lit("|")); rt_trace_pop(); _tr; }));
g_hot_pos = 6252557;
Val *l_modname = rt_box_new(rt_strcut((*l_pair), v_int(0), (*l_bar)));
g_hot_pos = 6254605;
Val *l_alias = rt_box_new(rt_strcut((*l_pair), rt_add((*l_bar), v_int(1)), rt_len((*l_pair))));
g_hot_pos = 6256653;
Val *l_prefix = rt_box_new(({ rt_trace_push("mi_prefix_of", 3056); Val _tr = c_mi_prefix_of((*l_modname)); rt_trace_pop(); _tr; }));
g_hot_pos = 6258701;
Val *l_msrc = rt_box_new(({ rt_trace_push("mi_read_module", 3057); Val _tr = c_mi_read_module((*l_modname), (*l_script)); rt_trace_pop(); _tr; }));
g_hot_pos = 6260749;
Val *l_syms = rt_box_new(v_str_lit("|"));
g_hot_pos = 6262797;
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), ">"))) {
g_hot_pos = 6264849;
Val *l_mbody = rt_box_new(({ rt_trace_push("mi_strip_header", 3060); Val _tr = c_mi_strip_header((*l_msrc)); rt_trace_pop(); _tr; }));
g_hot_pos = 6266897;
(*l_syms) = ({ rt_trace_push("mi_export_symbols", 3061); Val _tr = c_mi_export_symbols((*l_mbody)); rt_trace_pop(); _tr; });
g_hot_pos = 6268945;
if (rt_truth(rt_cmp((*l_syms), v_str_lit("|"), "=="))) {
g_hot_pos = 6270997;
(*l_syms) = ({ rt_trace_push("mi_decl_symbols", 3063); Val _tr = c_mi_decl_symbols((*l_mbody)); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 6273037;
(*l_pre) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_pre), v_str_lit("var ")), (*l_alias)), v_str_lit(" = imporc_module(\"")), (*l_modname)), v_str_lit("\", ")), ({ rt_trace_push("mi_attrs_of", 3063); Val _tr = c_mi_attrs_of((*l_syms), (*l_prefix)); rt_trace_pop(); _tr; })), v_str_lit(")\n"));
}
g_hot_pos = 6275081;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3064); Val _tr = c_strfind((*l_t), v_str_lit("from ")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 6277133;
(*l_handled) = v_bool(1);
}
g_hot_pos = 6279177;
if (rt_truth(rt_not((*l_handled)))) {
g_hot_pos = 6281229;
(*l_out) = rt_add((*l_out), (*l_line));
g_hot_pos = 6283277;
if (rt_truth(rt_cmp((*l_end), (*l_n), "<"))) {
g_hot_pos = 6285329;
(*l_out) = rt_add((*l_out), v_str_lit("\n"));
}
}
g_hot_pos = 6287369;
(*l_i) = rt_add((*l_end), v_int(1));
g_hot_pos = 6289417;
if (rt_truth(rt_cmp((*l_end), (*l_n), ">="))) {
g_hot_pos = 6291469;
break;
}
}
g_hot_pos = 6293509;
{ Val _imp_rv = rt_add((*l_pre), (*l_out)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_bind_module_imports(void *env, Val *args) { (void)env; (void)args; return c_mi_bind_module_imports(args[0], args[1]); }
static Fn fob_c_mi_bind_module_imports = {wrap_c_mi_bind_module_imports, 0, 0, 2, "mi_bind_module_imports"};
static Val c_mi_expand_imports(Val p0, Val p1) {
    char _imp_stack_mark; rt_enter_fn(&_imp_stack_mark);
Val *l_src = rt_box_new(p0);
Val *l_script = rt_box_new(p1);
g_hot_pos = 6299653;
Val *l_n = rt_box_new(rt_len((*l_src)));
g_hot_pos = 6301701;
Val *l_i = rt_box_new(v_int(0));
g_hot_pos = 6303749;
Val *l_out = rt_box_new(v_str_lit(""));
g_hot_pos = 6305797;
Val *l_head = rt_box_new(v_str_lit(""));
g_hot_pos = 6307845;
Val *l_seen = rt_box_new(v_str_lit("|"));
g_hot_pos = 6309893;
while (rt_truth(rt_cmp((*l_i), (*l_n), "<="))) {
g_hot_pos = 6311945;
Val *l_nl = rt_box_new(({ rt_trace_push("strfind", 3083); Val _tr = c_strfind(rt_strcut((*l_src), (*l_i), (*l_n)), v_str_lit("\n")); rt_trace_pop(); _tr; }));
g_hot_pos = 6313993;
Val *l_end = rt_box_new((*l_n));
g_hot_pos = 6316041;
Val *l_line = rt_box_new(rt_strcut((*l_src), (*l_i), (*l_n)));
g_hot_pos = 6318089;
if (rt_truth(rt_cmp((*l_nl), v_int(0), ">="))) {
g_hot_pos = 6320141;
(*l_end) = rt_add((*l_i), (*l_nl));
g_hot_pos = 6322189;
(*l_line) = rt_strcut((*l_src), (*l_i), (*l_end));
}
g_hot_pos = 6324233;
Val *l_t = rt_box_new(({ rt_trace_push("mi_trim", 3092); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; }));
g_hot_pos = 6332425;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3092); Val _tr = c_strfind((*l_t), v_str_lit("use ")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 6334477;
Val *l_urest = rt_box_new(({ rt_trace_push("mi_trim", 3094); Val _tr = c_mi_trim(rt_strcut((*l_t), v_int(4), rt_len((*l_t)))); rt_trace_pop(); _tr; }));
g_hot_pos = 6336525;
if (rt_truth(rt_and(rt_cmp(rt_len((*l_urest)), v_int(0), ">"), rt_cmp(({ rt_trace_push("strfind", 3094); Val _tr = c_strfind((*l_urest), v_str_lit(" as ")); rt_trace_pop(); _tr; }), v_int(0), "<")))) {
g_hot_pos = 6338577;
(*l_line) = rt_add(rt_add(rt_add(({ rt_trace_push("mi_indent_of", 3095); Val _tr = c_mi_indent_of((*l_line)); rt_trace_pop(); _tr; }), v_str_lit("from ")), (*l_urest)), v_str_lit(" import *"));
g_hot_pos = 6340625;
(*l_t) = ({ rt_trace_push("mi_trim", 3097); Val _tr = c_mi_trim((*l_line)); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 6342665;
Val *l_is_imp = rt_box_new(v_bool(0));
g_hot_pos = 6346761;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3099); Val _tr = c_strfind((*l_t), v_str_lit("from ")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 6348813;
(*l_is_imp) = v_bool(1);
g_hot_pos = 6350861;
Val *l_frest = rt_box_new(({ rt_trace_push("mi_trim", 3102); Val _tr = c_mi_trim(rt_strcut((*l_t), v_int(5), rt_len((*l_t)))); rt_trace_pop(); _tr; }));
g_hot_pos = 6352909;
Val *l_fparts = rt_box_new(({ rt_trace_push("mi_split_from", 3103); Val _tr = c_mi_split_from((*l_frest)); rt_trace_pop(); _tr; }));
g_hot_pos = 6354957;
if (rt_truth(rt_cmp((*l_fparts), v_str_lit(""), "=="))) {
g_hot_pos = 6357009;
(*l_out) = rt_add((*l_out), (*l_line));
g_hot_pos = 6359057;
if (rt_truth(rt_cmp((*l_end), (*l_n), "<"))) {
g_hot_pos = 6361109;
(*l_out) = rt_add((*l_out), v_str_lit("\n"));
}
}
else {
g_hot_pos = 6365201;
Val *l_fbar = rt_box_new(({ rt_trace_push("strfind", 3109); Val _tr = c_strfind((*l_fparts), v_str_lit("|")); rt_trace_pop(); _tr; }));
g_hot_pos = 6367249;
Val *l_fmod = rt_box_new(rt_strcut((*l_fparts), v_int(0), (*l_fbar)));
g_hot_pos = 6369297;
Val *l_fnames = rt_box_new(rt_strcut((*l_fparts), rt_add((*l_fbar), v_int(1)), rt_len((*l_fparts))));
g_hot_pos = 6371345;
Val *l_fsyms = rt_box_new(v_str_lit("|"));
g_hot_pos = 6373393;
Val *l_fprefix = rt_box_new(({ rt_trace_push("mi_prefix_of", 3113); Val _tr = c_mi_prefix_of((*l_fmod)); rt_trace_pop(); _tr; }));
g_hot_pos = 6375441;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3113); Val _tr = c_strfind((*l_seen), rt_add(rt_add(v_str_lit("|"), (*l_fmod)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), "<"))) {
g_hot_pos = 6377493;
Val *l_fsrc = rt_box_new(({ rt_trace_push("mi_read_module", 3115); Val _tr = c_mi_read_module((*l_fmod), (*l_script)); rt_trace_pop(); _tr; }));
g_hot_pos = 6379541;
if (rt_truth(rt_cmp(rt_len((*l_fsrc)), v_int(0), "=="))) {
g_hot_pos = 6381593;
g_gfail = v_bool(1);
g_hot_pos = 6383641;
{
Val _p43_0 = v_str_lit("imporc: 第");
Val _p43_1 = rt_add(({ rt_trace_push("mi_nl_count", 3117); Val _tr = c_mi_nl_count(rt_strcut((*l_src), v_int(0), (*l_i))); rt_trace_pop(); _tr; }), v_int(1));
Val _p43_2 = v_str_lit("行: ImportError[E2001] 找不到模块 ");
Val _p43_3 = (*l_fmod);
rt_print_val(_p43_0); rt_print_sep(); rt_print_val(_p43_1); rt_print_sep(); rt_print_val(_p43_2); rt_print_sep(); rt_print_val(_p43_3); rt_print_nl();
}
g_hot_pos = 6385689;
{
Val _p44_0 = v_str_lit("  为什么：C 原生后端只认 Impor 模块（std.*）与项目内 .impor 文件；");
Val _p44_1 = (*l_fmod);
Val _p44_2 = v_str_lit(" 属于 CPython 标准库，原生侧没有对应实现。");
rt_print_val(_p44_0); rt_print_sep(); rt_print_val(_p44_1); rt_print_sep(); rt_print_val(_p44_2); rt_print_nl();
}
g_hot_pos = 6387737;
rt_print_val(v_str_lit("  修复：改用 std.math / std.random / std.fs / std.json；确实要用 Python 模块请跑 impor run（解释器后端）。")); rt_print_nl();
g_hot_pos = 6389785;
rt_print_val(v_str_lit("  文档：docs/errors.md#E2001")); rt_print_nl();
}
else {
g_hot_pos = 6393881;
(*l_seen) = rt_add(rt_add((*l_seen), (*l_fmod)), v_str_lit("|"));
g_hot_pos = 6395929;
Val *l_fbody = rt_box_new(({ rt_trace_push("mi_strip_header", 3124); Val _tr = c_mi_strip_header((*l_fsrc)); rt_trace_pop(); _tr; }));
g_hot_pos = 6397977;
(*l_fsyms) = ({ rt_trace_push("mi_export_symbols", 3125); Val _tr = c_mi_export_symbols((*l_fbody)); rt_trace_pop(); _tr; });
g_hot_pos = 6400025;
if (rt_truth(rt_cmp((*l_fsyms), v_str_lit("|"), "=="))) {
g_hot_pos = 6402077;
(*l_fsyms) = ({ rt_trace_push("mi_decl_symbols", 3127); Val _tr = c_mi_decl_symbols((*l_fbody)); rt_trace_pop(); _tr; });
}
g_hot_pos = 6404121;
(*l_fbody) = ({ rt_trace_push("mi_strip_export", 3128); Val _tr = c_mi_strip_export((*l_fbody)); rt_trace_pop(); _tr; });
g_hot_pos = 6406169;
(*l_fbody) = ({ rt_trace_push("mi_mangle_symbols", 3130); Val _tr = c_mi_mangle_symbols((*l_fbody), (*l_fsyms), (*l_fprefix)); rt_trace_pop(); _tr; });
g_hot_pos = 6410265;
Val *l_fdl = rt_box_new(v_int(0));
g_hot_pos = 6412313;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3131); Val _tr = c_strfind((*l_fsrc), v_str_lit("important")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 6414365;
(*l_fdl) = v_int(1);
}
g_hot_pos = 6416409;
g_gseg = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_gseg, rt_tostr(rt_add(({ rt_trace_push("mi_nl_count", 3133); Val _tr = c_mi_nl_count((*l_head)); rt_trace_pop(); _tr; }), v_int(1)))), v_str_lit("|")), ({ rt_trace_push("mi_modfile", 3133); Val _tr = c_mi_modfile((*l_fmod)); rt_trace_pop(); _tr; })), v_str_lit("|")), rt_tostr((*l_fdl))), v_str_lit(";"));
g_hot_pos = 6418457;
(*l_head) = rt_add((*l_head), (*l_fbody));
g_hot_pos = 6420505;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3135); Val _tr = c_strfind((*l_fbody), v_str_lit("\n")); rt_trace_pop(); _tr; }), rt_sub(rt_len((*l_fbody)), v_int(1)), "!="))) {
g_hot_pos = 6422557;
(*l_head) = rt_add((*l_head), v_str_lit("\n"));
}
g_hot_pos = 6424601;
(*l_head) = rt_add((*l_head), ({ rt_trace_push("mi_bind_from", 3138); Val _tr = c_mi_bind_from((*l_fnames), (*l_fsyms), (*l_fprefix)); rt_trace_pop(); _tr; }));
}
}
else {
g_hot_pos = 6430741;
Val *l_fsrc2 = rt_box_new(({ rt_trace_push("mi_read_module", 3141); Val _tr = c_mi_read_module((*l_fmod), (*l_script)); rt_trace_pop(); _tr; }));
g_hot_pos = 6432789;
Val *l_fbody2 = rt_box_new(({ rt_trace_push("mi_strip_header", 3142); Val _tr = c_mi_strip_header((*l_fsrc2)); rt_trace_pop(); _tr; }));
g_hot_pos = 6434837;
(*l_fsyms) = ({ rt_trace_push("mi_export_symbols", 3143); Val _tr = c_mi_export_symbols((*l_fbody2)); rt_trace_pop(); _tr; });
g_hot_pos = 6436885;
if (rt_truth(rt_cmp((*l_fsyms), v_str_lit("|"), "=="))) {
g_hot_pos = 6438937;
(*l_fsyms) = ({ rt_trace_push("mi_decl_symbols", 3145); Val _tr = c_mi_decl_symbols((*l_fbody2)); rt_trace_pop(); _tr; });
}
g_hot_pos = 6440981;
(*l_head) = rt_add((*l_head), ({ rt_trace_push("mi_bind_from", 3146); Val _tr = c_mi_bind_from((*l_fnames), (*l_fsyms), (*l_fprefix)); rt_trace_pop(); _tr; }));
}
}
}
else {
g_hot_pos = 6445069;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3147); Val _tr = c_strfind((*l_t), v_str_lit("import ")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 6447121;
(*l_is_imp) = v_bool(1);
g_hot_pos = 6449169;
Val *l_rest = rt_box_new(({ rt_trace_push("mi_trim", 3150); Val _tr = c_mi_trim(rt_strcut((*l_t), v_int(7), rt_len((*l_t)))); rt_trace_pop(); _tr; }));
g_hot_pos = 6451217;
Val *l_pair = rt_box_new(({ rt_trace_push("mi_split_import", 3151); Val _tr = c_mi_split_import((*l_rest)); rt_trace_pop(); _tr; }));
g_hot_pos = 6453265;
Val *l_bar = rt_box_new(({ rt_trace_push("strfind", 3152); Val _tr = c_strfind((*l_pair), v_str_lit("|")); rt_trace_pop(); _tr; }));
g_hot_pos = 6455313;
Val *l_modname = rt_box_new(rt_strcut((*l_pair), v_int(0), (*l_bar)));
g_hot_pos = 6457361;
Val *l_alias = rt_box_new(rt_strcut((*l_pair), rt_add((*l_bar), v_int(1)), rt_len((*l_pair))));
g_hot_pos = 6459409;
Val *l_prefix = rt_box_new(({ rt_trace_push("mi_prefix_of", 3155); Val _tr = c_mi_prefix_of((*l_modname)); rt_trace_pop(); _tr; }));
g_hot_pos = 6461457;
Val *l_syms = rt_box_new(v_str_lit("|"));
g_hot_pos = 6463505;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3156); Val _tr = c_strfind((*l_seen), rt_add(rt_add(v_str_lit("|"), (*l_modname)), v_str_lit("|"))); rt_trace_pop(); _tr; }), v_int(0), "<"))) {
g_hot_pos = 6465557;
Val *l_msrc = rt_box_new(({ rt_trace_push("mi_read_module", 3158); Val _tr = c_mi_read_module((*l_modname), (*l_script)); rt_trace_pop(); _tr; }));
g_hot_pos = 6467605;
if (rt_truth(rt_cmp(rt_len((*l_msrc)), v_int(0), "=="))) {
g_hot_pos = 6477849;
g_gfail = v_bool(1);
g_hot_pos = 6479897;
{
Val _p45_0 = v_str_lit("imporc: 第");
Val _p45_1 = rt_add(({ rt_trace_push("mi_nl_count", 3164); Val _tr = c_mi_nl_count(rt_strcut((*l_src), v_int(0), (*l_i))); rt_trace_pop(); _tr; }), v_int(1));
Val _p45_2 = v_str_lit("行: ImportError[E2001] 找不到模块 ");
Val _p45_3 = (*l_modname);
rt_print_val(_p45_0); rt_print_sep(); rt_print_val(_p45_1); rt_print_sep(); rt_print_val(_p45_2); rt_print_sep(); rt_print_val(_p45_3); rt_print_nl();
}
g_hot_pos = 6481945;
{
Val _p46_0 = v_str_lit("  为什么：C 原生后端只认 Impor 模块（std.*）与项目内 .impor 文件；");
Val _p46_1 = (*l_modname);
Val _p46_2 = v_str_lit(" 属于 CPython 标准库，原生侧没有对应实现。");
rt_print_val(_p46_0); rt_print_sep(); rt_print_val(_p46_1); rt_print_sep(); rt_print_val(_p46_2); rt_print_nl();
}
g_hot_pos = 6483993;
rt_print_val(v_str_lit("  修复：改用 std.math / std.random / std.fs / std.json；确实要用 Python 模块请跑 impor run（解释器后端）。")); rt_print_nl();
g_hot_pos = 6486041;
rt_print_val(v_str_lit("  文档：docs/errors.md#E2001")); rt_print_nl();
}
else {
g_hot_pos = 6490137;
(*l_seen) = rt_add(rt_add((*l_seen), (*l_modname)), v_str_lit("|"));
g_hot_pos = 6492185;
Val *l_body = rt_box_new(({ rt_trace_push("mi_strip_header", 3171); Val _tr = c_mi_strip_header((*l_msrc)); rt_trace_pop(); _tr; }));
g_hot_pos = 6494233;
(*l_syms) = ({ rt_trace_push("mi_export_symbols", 3172); Val _tr = c_mi_export_symbols((*l_body)); rt_trace_pop(); _tr; });
g_hot_pos = 6496281;
if (rt_truth(rt_cmp((*l_syms), v_str_lit("|"), "=="))) {
g_hot_pos = 6498333;
(*l_syms) = ({ rt_trace_push("mi_decl_symbols", 3174); Val _tr = c_mi_decl_symbols((*l_body)); rt_trace_pop(); _tr; });
}
g_hot_pos = 6500377;
(*l_body) = ({ rt_trace_push("mi_strip_export", 3175); Val _tr = c_mi_strip_export((*l_body)); rt_trace_pop(); _tr; });
g_hot_pos = 6502425;
(*l_body) = ({ rt_trace_push("mi_mangle_symbols", 3176); Val _tr = c_mi_mangle_symbols((*l_body), (*l_syms), (*l_prefix)); rt_trace_pop(); _tr; });
g_hot_pos = 6504473;
(*l_body) = ({ rt_trace_push("mi_bind_module_imports", 3178); Val _tr = c_mi_bind_module_imports((*l_body), (*l_script)); rt_trace_pop(); _tr; });
g_hot_pos = 6508569;
Val *l_mdl = rt_box_new(v_int(0));
g_hot_pos = 6510617;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3179); Val _tr = c_strfind((*l_msrc), v_str_lit("important")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 6512669;
(*l_mdl) = v_int(1);
}
g_hot_pos = 6514713;
g_gseg = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(g_gseg, rt_tostr(rt_add(({ rt_trace_push("mi_nl_count", 3181); Val _tr = c_mi_nl_count((*l_head)); rt_trace_pop(); _tr; }), v_int(1)))), v_str_lit("|")), ({ rt_trace_push("mi_modfile", 3181); Val _tr = c_mi_modfile((*l_modname)); rt_trace_pop(); _tr; })), v_str_lit("|")), rt_tostr((*l_mdl))), v_str_lit(";"));
g_hot_pos = 6516761;
(*l_head) = rt_add((*l_head), (*l_body));
g_hot_pos = 6518809;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3183); Val _tr = c_strfind((*l_body), v_str_lit("\n")); rt_trace_pop(); _tr; }), rt_sub(rt_len((*l_body)), v_int(1)), "!="))) {
g_hot_pos = 6520861;
(*l_head) = rt_add((*l_head), v_str_lit("\n"));
}
g_hot_pos = 6522905;
(*l_head) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_head), v_str_lit("var ")), (*l_alias)), v_str_lit(" = imporc_module(\"")), (*l_modname)), v_str_lit("\", ")), ({ rt_trace_push("mi_attrs_of", 3185); Val _tr = c_mi_attrs_of((*l_syms), (*l_prefix)); rt_trace_pop(); _tr; })), v_str_lit(")\n"));
}
}
else {
g_hot_pos = 6526997;
Val *l_msrc2 = rt_box_new(({ rt_trace_push("mi_read_module", 3188); Val _tr = c_mi_read_module((*l_modname), (*l_script)); rt_trace_pop(); _tr; }));
g_hot_pos = 6529045;
Val *l_body2 = rt_box_new(({ rt_trace_push("mi_strip_header", 3189); Val _tr = c_mi_strip_header((*l_msrc2)); rt_trace_pop(); _tr; }));
g_hot_pos = 6531093;
(*l_syms) = ({ rt_trace_push("mi_export_symbols", 3190); Val _tr = c_mi_export_symbols((*l_body2)); rt_trace_pop(); _tr; });
g_hot_pos = 6533141;
if (rt_truth(rt_cmp((*l_syms), v_str_lit("|"), "=="))) {
g_hot_pos = 6535193;
(*l_syms) = ({ rt_trace_push("mi_decl_symbols", 3192); Val _tr = c_mi_decl_symbols((*l_body2)); rt_trace_pop(); _tr; });
}
g_hot_pos = 6537237;
(*l_head) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add((*l_head), v_str_lit("var ")), (*l_alias)), v_str_lit(" = imporc_module(\"")), (*l_modname)), v_str_lit("\", ")), ({ rt_trace_push("mi_attrs_of", 3192); Val _tr = c_mi_attrs_of((*l_syms), (*l_prefix)); rt_trace_pop(); _tr; })), v_str_lit(")\n"));
}
}
else {
g_hot_pos = 6541329;
(*l_out) = rt_add((*l_out), (*l_line));
g_hot_pos = 6543377;
if (rt_truth(rt_cmp((*l_end), (*l_n), "<"))) {
g_hot_pos = 6545429;
(*l_out) = rt_add((*l_out), v_str_lit("\n"));
}
}
}
g_hot_pos = 6547465;
if (rt_truth((*l_is_imp))) {
g_hot_pos = 6549517;
Val *l_ind = rt_box_new(({ rt_trace_push("mi_indent_of", 3199); Val _tr = c_mi_indent_of((*l_line)); rt_trace_pop(); _tr; }));
g_hot_pos = 6551565;
if (rt_truth(rt_cmp(rt_len((*l_ind)), v_int(0), ">"))) {
g_hot_pos = 6553617;
(*l_out) = rt_add(rt_add((*l_out), (*l_ind)), v_str_lit("var mi_import_dummy = 0\n"));
}
}
g_hot_pos = 6555657;
(*l_i) = rt_add((*l_end), v_int(1));
g_hot_pos = 6557705;
if (rt_truth(rt_cmp((*l_end), (*l_n), ">="))) {
g_hot_pos = 6559757;
break;
}
}
g_hot_pos = 6561797;
{ Val _imp_rv = rt_add((*l_head), (*l_out)); rt_leave_fn(); return _imp_rv; }
rt_leave_fn(); return v_null();
}
static Val wrap_c_mi_expand_imports(void *env, Val *args) { (void)env; (void)args; return c_mi_expand_imports(args[0], args[1]); }
static Fn fob_c_mi_expand_imports = {wrap_c_mi_expand_imports, 0, 0, 2, "mi_expand_imports"};
static void mi_filetab_init(void) {
    g_filetab[0] = "";
}
int main(int argc, char **argv) {
    rt_args_init(argc, argv);
    mi_filetab_init();
g_hot_pos = 20481;
g_gsrc = v_str_lit("");
g_hot_pos = 22529;
g_gpos = v_int(0);
g_hot_pos = 24577;
g_gname = v_str_lit("imporc.impor");
g_hot_pos = 26625;
g_gtok = v_str_lit("");
g_hot_pos = 28673;
g_gtype = v_int(0);
g_hot_pos = 30721;
g_gvars = v_str_lit("");
g_hot_pos = 32769;
g_gout = v_str_lit("");
g_hot_pos = 34817;
g_gfuncs = v_str_lit("");
g_hot_pos = 36865;
g_gfuncs2 = v_str_lit("");
g_hot_pos = 38913;
g_ginfunc = v_bool(0);
g_hot_pos = 40961;
g_glocals = v_str_lit("");
g_hot_pos = 43009;
g_gindstack = v_str_lit("0|");
g_hot_pos = 45057;
g_g_swinds = v_str_lit("");
g_hot_pos = 47105;
g_gprev_nl = v_bool(1);
g_hot_pos = 49153;
g_gline_cpos = v_int(0);
g_hot_pos = 51201;
g_gline_cline = v_int(1);
g_hot_pos = 53249;
g_gln_shift = v_int(0);
g_hot_pos = 55297;
g_gseg = v_str_lit("");
g_hot_pos = 57345;
g_gcbias = v_str_lit("");
g_hot_pos = 59393;
g_gfnames = v_str_lit("|");
g_hot_pos = 61441;
g_gfast = v_bool(0);
g_hot_pos = 63489;
g_gint = v_bool(0);
g_hot_pos = 65537;
g_gno_int = v_bool(0);
g_hot_pos = 67585;
g_gtstart = v_int(0);
g_hot_pos = 69633;
g_gfail = v_bool(0);
g_hot_pos = 71681;
g_gded_pending = v_bool(0);
g_hot_pos = 73729;
g_gded_target = v_int(0);
g_hot_pos = 75777;
g_gcur_cls = v_str_lit("");
g_hot_pos = 77825;
g_gsuper_pending = v_bool(0);
g_hot_pos = 79873;
g_gassign_kind = v_str_lit("");
g_hot_pos = 81921;
g_gassign_name = v_str_lit("");
g_hot_pos = 83969;
g_gassign_base = v_str_lit("");
g_hot_pos = 86017;
g_gargseq = v_int(0);
g_hot_pos = 88065;
g_gassign_prop = v_str_lit("");
g_hot_pos = 90113;
g_gassign_idx = v_str_lit("");
g_hot_pos = 92161;
g_gparams = v_str_lit("");
g_hot_pos = 94209;
g_gmethod = v_bool(0);
g_hot_pos = 96257;
g_gassign_raw = v_str_lit("");
g_hot_pos = 98305;
g_genum_types = v_str_lit("");
g_hot_pos = 100353;
g_gclosure = v_str_lit("");
g_hot_pos = 102401;
g_gdecls = v_str_lit("");
g_hot_pos = 104449;
g_gcaps = v_str_lit("");
g_hot_pos = 106497;
g_gclos_seq = v_int(0);
g_hot_pos = 108545;
g_gclosure_depth = v_int(0);
g_hot_pos = 114689;
g_hot_pos = 135169;
g_hot_pos = 145409;
g_hot_pos = 163841;
g_hot_pos = 194561;
g_hot_pos = 235521;
g_hot_pos = 243713;
g_hot_pos = 278529;
g_hot_pos = 286721;
g_hot_pos = 321537;
g_hot_pos = 333825;
g_hot_pos = 346113;
g_hot_pos = 380929;
g_hot_pos = 397313;
g_hot_pos = 430081;
g_hot_pos = 460801;
g_hot_pos = 491521;
g_hot_pos = 509953;
g_hot_pos = 526337;
g_hot_pos = 806913;
g_hot_pos = 819201;
g_hot_pos = 864257;
g_hot_pos = 884737;
g_hot_pos = 905217;
g_hot_pos = 942081;
g_hot_pos = 970753;
g_hot_pos = 1155073;
g_hot_pos = 1542145;
g_hot_pos = 1554433;
g_hot_pos = 1581057;
g_hot_pos = 1603585;
g_hot_pos = 1628161;
g_hot_pos = 1683457;
g_hot_pos = 1703937;
g_hot_pos = 1853441;
g_hot_pos = 2527233;
g_hot_pos = 2549761;
g_hot_pos = 2598913;
g_hot_pos = 2639873;
g_hot_pos = 2668545;
g_hot_pos = 2682881;
g_hot_pos = 2697217;
g_hot_pos = 2705409;
g_hot_pos = 2717697;
g_hot_pos = 2760705;
g_hot_pos = 2789377;
g_hot_pos = 4984833;
g_gargs = v_str_lit("");
g_hot_pos = 4986881;
g_gt2 = v_str_lit("");
g_hot_pos = 4988929;
g_gp2 = v_int(0);
g_hot_pos = 4990977;
g_hot_pos = 5062657;
g_hot_pos = 5089281;
g_hot_pos = 5142529;
g_hot_pos = 5179393;
g_hot_pos = 5199873;
g_hot_pos = 5226497;
g_hot_pos = 5253121;
g_hot_pos = 5269505;
g_hot_pos = 5316609;
g_hot_pos = 5429249;
g_hot_pos = 5470209;
g_hot_pos = 5537793;
g_hot_pos = 5609473;
g_hot_pos = 5636097;
g_hot_pos = 5670913;
g_hot_pos = 5691393;
g_hot_pos = 5728257;
g_hot_pos = 5763073;
g_hot_pos = 5787649;
g_hot_pos = 5814273;
g_hot_pos = 5822465;
g_hot_pos = 5873665;
g_hot_pos = 5918721;
g_hot_pos = 5955585;
g_hot_pos = 6014977;
g_hot_pos = 6045697;
g_hot_pos = 6064129;
g_hot_pos = 6070273;
g_hot_pos = 6131713;
g_hot_pos = 6209537;
g_hot_pos = 6297601;
g_hot_pos = 6565889;
g_gm = v_str_lit("");
g_hot_pos = 6572033;
g_cargs = rt_args();
g_hot_pos = 6574081;
if (rt_truth(rt_cmp(rt_len(g_cargs), v_int(0), ">"))) {
g_hot_pos = 6576133;
Val _t47_a = g_cargs;
Val _t47_k = (_t47_a.t == V_DICT) ? rt_dict_keys(_t47_a) : _t47_a;
for (long long _t47_i = 0; _t47_i < (_t47_k.t == V_ARR && _t47_k.a ? _t47_k.a->n : 0); _t47_i++) {
g_ca = rt_arr_get(_t47_k, v_int(_t47_i));
g_hot_pos = 6578185;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3212); Val _tr = c_strfind(g_ca, v_str_lit(" ")); rt_trace_pop(); _tr; }), v_int(0), ">="))) {
g_hot_pos = 6580237;
g_gm = rt_add(rt_add(rt_add(g_gm, v_str_lit("\"")), g_ca), v_str_lit("\" "));
}
else {
g_hot_pos = 6584333;
g_gm = rt_add(rt_add(g_gm, g_ca), v_str_lit(" "));
}
}
}
else {
g_hot_pos = 6588421;
g_gm = rt_fileread(v_str_lit("imporc_args.txt"));
}
g_hot_pos = 6590465;
g_gargs = g_gm;
g_hot_pos = 6592513;
g_gp2 = v_int(0);
g_hot_pos = 6594561;
g_gtmp = v_int(0);
g_hot_pos = 6596609;
({ rt_trace_push("next_arg", 3222); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
g_hot_pos = 6598657;
g_gmode = v_str_lit("build");
g_hot_pos = 6600705;
g_gscript = v_str_lit("arg_script.impor");
g_hot_pos = 6602753;
g_goutname = v_str_lit("out2.exe");
g_hot_pos = 6606849;
if (rt_truth(rt_cmp(rt_len(g_gt2), v_int(0), ">"))) {
g_hot_pos = 6608901;
g_gmode = g_gt2;
g_hot_pos = 6610949;
if (rt_truth(rt_or(rt_cmp(g_gmode, v_str_lit("version"), "=="), rt_cmp(g_gmode, v_str_lit("--version"), "==")))) {
g_hot_pos = 6613001;
rt_print_val(v_str_lit("imporc (Impor 自举编译器) v5.17 · 子集模式")); rt_print_nl();
g_hot_pos = 6615049;
rt_exit(v_int(0));
}
g_hot_pos = 6617093;
if (rt_truth(rt_or(rt_or(rt_cmp(g_gmode, v_str_lit(""), "=="), rt_cmp(g_gmode, v_str_lit("help"), "==")), rt_cmp(g_gmode, v_str_lit("--help"), "==")))) {
g_hot_pos = 6619145;
rt_print_val(v_str_lit("用法：imporc [run|build] <脚本> [-o 输出]  或  imporc version")); rt_print_nl();
g_hot_pos = 6621193;
rt_exit(v_int(0));
}
g_hot_pos = 6627333;
if (rt_truth(rt_or(rt_cmp(g_gmode, v_str_lit("run"), "=="), rt_cmp(g_gmode, v_str_lit("build"), "==")))) {
g_hot_pos = 6629385;
({ rt_trace_push("next_arg", 3238); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
g_hot_pos = 6631433;
if (rt_truth(rt_cmp(rt_len(g_gt2), v_int(0), "=="))) {
g_hot_pos = 6633485;
rt_print_val(v_str_lit("imporc: 缺少脚本文件")); rt_print_nl();
g_hot_pos = 6635533;
rt_exit(v_int(2));
}
g_hot_pos = 6637577;
g_gscript = g_gt2;
}
else {
g_hot_pos = 6641673;
g_gscript = g_gmode;
g_hot_pos = 6643721;
g_gmode = v_str_lit("build");
}
g_hot_pos = 6645765;
({ rt_trace_push("next_arg", 3246); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
g_hot_pos = 6647813;
if (rt_truth(rt_cmp(g_gt2, v_str_lit("-o"), "=="))) {
g_hot_pos = 6649865;
({ rt_trace_push("next_arg", 3248); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
g_hot_pos = 6651913;
if (rt_truth(rt_cmp(rt_len(g_gt2), v_int(0), "=="))) {
g_hot_pos = 6653965;
rt_print_val(v_str_lit("imporc: -o 缺少输出文件名")); rt_print_nl();
g_hot_pos = 6656013;
rt_exit(v_int(2));
}
g_hot_pos = 6658057;
g_goutname = g_gt2;
g_hot_pos = 6660105;
({ rt_trace_push("next_arg", 3256); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
}
g_hot_pos = 6668293;
while (rt_truth(rt_cmp(rt_len(g_gt2), v_int(0), ">"))) {
g_hot_pos = 6670345;
if (rt_truth(rt_cmp(g_gt2, v_str_lit("--fast"), "=="))) {
g_hot_pos = 6672397;
g_gfast = v_bool(1);
}
else {
g_hot_pos = 6676493;
if (rt_truth(rt_cmp(g_gt2, v_str_lit("--no-int"), "=="))) {
g_hot_pos = 6678545;
g_gno_int = v_bool(1);
}
else {
g_hot_pos = 6682641;
rt_print_val(rt_add(v_str_lit("imporc: 未知参数 "), g_gt2)); rt_print_nl();
g_hot_pos = 6684689;
rt_print_val(v_str_lit("用法：imporc [run|build] <脚本> [-o 输出] [--fast] [--no-int]  或  imporc version")); rt_print_nl();
g_hot_pos = 6686737;
rt_exit(v_int(2));
}
}
g_hot_pos = 6688777;
({ rt_trace_push("next_arg", 3269); Val _tr = c_next_arg(); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 6694913;
g_gexedir = rt_exedir();
g_hot_pos = 6696961;
g_gk = rt_sub(rt_len(g_gexedir), v_int(1));
g_hot_pos = 6699009;
while (rt_truth(rt_cmp(g_gk, v_int(0), ">"))) {
g_hot_pos = 6701061;
g_gc = rt_strcut(g_gexedir, g_gk, rt_add(g_gk, v_int(1)));
g_hot_pos = 6703109;
if (rt_truth(rt_or(rt_cmp(g_gc, v_str_lit("\\"), "=="), rt_cmp(g_gc, v_str_lit("/"), "==")))) {
g_hot_pos = 6705161;
break;
}
g_hot_pos = 6707205;
g_gk = rt_sub(g_gk, v_int(1));
}
g_hot_pos = 6709249;
g_glast = rt_strcut(g_gexedir, rt_add(g_gk, v_int(1)), rt_len(g_gexedir));
g_hot_pos = 6711297;
g_ghome = v_str_lit(".");
g_hot_pos = 6713345;
if (rt_truth(rt_cmp(g_glast, v_str_lit("impor"), "=="))) {
g_hot_pos = 6715397;
g_ghome = rt_strcut(g_gexedir, v_int(0), g_gk);
}
g_hot_pos = 6717441;
if (rt_truth(rt_cmp(rt_len(g_ghome), v_int(0), "=="))) {
g_hot_pos = 6719493;
g_ghome = v_str_lit(".");
}
g_hot_pos = 6723585;
g_src = rt_fileread(g_gscript);
g_hot_pos = 6725633;
g_gname = g_gscript;
g_hot_pos = 6733825;
g_ghdr = v_int(0);
g_hot_pos = 6735873;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3289); Val _tr = c_strfind(g_src, v_str_lit("important")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 6737925;
g_src = ({ rt_trace_push("mi_strip_header", 3291); Val _tr = c_mi_strip_header(g_src); rt_trace_pop(); _tr; });
g_hot_pos = 6739973;
g_ghdr = v_int(1);
}
g_hot_pos = 6742017;
g_src = ({ rt_trace_push("mi_expand_imports", 3294); Val _tr = c_mi_expand_imports(g_src, g_gscript); rt_trace_pop(); _tr; });
g_hot_pos = 6746113;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3294); Val _tr = c_strfind(g_src, v_str_lit("important")); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_hot_pos = 6748165;
g_nlpos = ({ rt_trace_push("strfind", 3296); Val _tr = c_strfind(g_src, v_str_lit("\n")); rt_trace_pop(); _tr; });
g_hot_pos = 6750213;
if (rt_truth(rt_cmp(g_nlpos, v_int(0), ">="))) {
g_hot_pos = 6752265;
g_src = rt_strcut(g_src, rt_add(g_nlpos, v_int(1)), rt_len(g_src));
}
else {
g_hot_pos = 6756361;
g_src = v_str_lit("");
}
}
g_hot_pos = 6760449;
g_src = ({ rt_trace_push("mi_brace_to_indent", 3304); Val _tr = c_mi_brace_to_indent(g_src); rt_trace_pop(); _tr; });
g_hot_pos = 6766593;
if (rt_truth(rt_not(g_gno_int))) {
g_hot_pos = 6768645;
g_gint = ({ rt_trace_push("mi_int_only", 3306); Val _tr = c_mi_int_only(g_src); rt_trace_pop(); _tr; });
}
g_hot_pos = 6770689;
g_gsrc = g_src;
g_hot_pos = 6772737;
g_gln_shift = rt_sub(({ rt_trace_push("mi_nl_count", 3307); Val _tr = c_mi_nl_count(g_gsrc); rt_trace_pop(); _tr; }), ({ rt_trace_push("mi_nl_count", 3313); Val _tr = c_mi_nl_count(rt_fileread(g_gscript)); rt_trace_pop(); _tr; }));
g_hot_pos = 6785025;
if (rt_truth(rt_cmp(g_gln_shift, rt_neg(v_int(2)), "<"))) {
g_hot_pos = 6787077;
g_gln_shift = v_int(0);
}
g_hot_pos = 6789121;
g_gline_cpos = v_int(0);
g_hot_pos = 6791169;
g_gline_cline = v_int(1);
g_hot_pos = 6795265;
g_gpos = v_int(0);
g_hot_pos = 6797313;
g_gprev_nl = v_bool(1);
g_hot_pos = 6799361;
({ rt_trace_push("scan", 3323); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 6805505;
while (rt_truth(rt_cmp(g_gtype, v_int(5), "!="))) {
g_hot_pos = 6807557;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("class"), "=="))) {
g_hot_pos = 6811657;
({ rt_trace_push("scan", 3327); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 6813705;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
g_hot_pos = 6815757;
({ rt_trace_push("scan", 3329); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
g_hot_pos = 6817801;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
g_hot_pos = 6819853;
({ rt_trace_push("scan", 3331); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 6821901;
({ rt_trace_push("scan", 3332); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 6823949;
({ rt_trace_push("expect_op", 3333); Val _tr = c_expect_op(v_str_lit(")")); rt_trace_pop(); _tr; });
}
g_hot_pos = 6825993;
g_cldepth = v_int(1);
g_hot_pos = 6828041;
while (rt_truth(rt_and(rt_cmp(g_cldepth, v_int(0), ">"), rt_cmp(g_gtype, v_int(5), "!=")))) {
g_hot_pos = 6830093;
if (rt_truth(rt_cmp(g_gtype, v_int(6), "=="))) {
g_hot_pos = 6832145;
g_cldepth = rt_add(g_cldepth, v_int(1));
}
else {
g_hot_pos = 6836241;
if (rt_truth(rt_cmp(g_gtype, v_int(7), "=="))) {
g_hot_pos = 6838293;
g_cldepth = rt_sub(g_cldepth, v_int(1));
}
}
g_hot_pos = 6840333;
({ rt_trace_push("scan", 3341); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
else {
g_hot_pos = 6844425;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("def"), "=="))) {
g_hot_pos = 6846477;
({ rt_trace_push("scan", 3344); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 6848525;
if (rt_truth(rt_cmp(g_gtype, v_int(1), "=="))) {
g_hot_pos = 6850577;
g_fname = g_gtok;
g_hot_pos = 6852625;
({ rt_trace_push("scan", 3347); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 6854673;
g_np = v_int(0);
g_hot_pos = 6856721;
if (rt_truth(rt_cmp(g_gtok, v_str_lit("("), "=="))) {
g_hot_pos = 6858773;
({ rt_trace_push("scan", 3350); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 6860821;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(")"), "!="))) {
g_hot_pos = 6862873;
while (rt_truth(v_int(1))) {
g_hot_pos = 6864925;
g_np = rt_add(g_np, v_int(1));
g_hot_pos = 6866973;
({ rt_trace_push("scan", 3357); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 6875165;
({ rt_trace_push("mi_skip_annot", 3358); Val _tr = c_mi_skip_annot(); rt_trace_pop(); _tr; });
g_hot_pos = 6877213;
if (rt_truth(rt_cmp(g_gtok, v_str_lit(","), "=="))) {
g_hot_pos = 6879265;
({ rt_trace_push("scan", 3360); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
else {
g_hot_pos = 6883361;
break;
}
}
}
}
g_hot_pos = 6885393;
({ rt_trace_push("add_func", 3363); Val _tr = c_add_func(g_fname, g_np); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 6887433;
({ rt_trace_push("scan", 3366); Val _tr = c_scan(); rt_trace_pop(); _tr; });
}
}
g_hot_pos = 6893569;
g_gpos = v_int(0);
g_hot_pos = 6895617;
g_gprev_nl = v_bool(1);
g_hot_pos = 6897665;
g_gindstack = v_str_lit("0|");
g_hot_pos = 6899713;
g_gvars = v_str_lit("");
g_hot_pos = 6901761;
g_gout = v_str_lit("");
g_hot_pos = 6903809;
g_gfuncs = v_str_lit("");
g_hot_pos = 6905857;
g_gclosure = v_str_lit("");
g_hot_pos = 6907905;
g_gdecls = v_str_lit("");
g_hot_pos = 6909953;
g_gcaps = v_str_lit("");
g_hot_pos = 6912001;
g_gclos_seq = v_int(0);
g_hot_pos = 6914049;
g_gclosure_depth = v_int(0);
g_hot_pos = 6916097;
({ rt_trace_push("scan", 3379); Val _tr = c_scan(); rt_trace_pop(); _tr; });
g_hot_pos = 6920193;
while (rt_truth(rt_and(rt_cmp(g_gtype, v_int(5), "!="), rt_not(g_gfail)))) {
g_hot_pos = 6922245;
({ rt_trace_push("gen_block", 3382); Val _tr = c_gen_block(); rt_trace_pop(); _tr; });
}
g_hot_pos = 6926337;
if (rt_truth(g_gfail)) {
g_hot_pos = 6928389;
{
Val _p48_0 = g_gname;
Val _p48_1 = v_str_lit(": 第");
Val _p48_2 = ({ rt_trace_push("mi_line_at", 3383); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p48_3 = v_str_lit("行: 编译失败，不生成产物");
rt_print_val(_p48_0); rt_print_sep(); rt_print_val(_p48_1); rt_print_sep(); rt_print_val(_p48_2); rt_print_sep(); rt_print_val(_p48_3); rt_print_nl();
}
g_hot_pos = 6930437;
rt_exit(v_int(1));
}
else {
g_hot_pos = 6936581;
g_rt = rt_fileread(rt_add(g_ghome, v_str_lit("\\impor\\c_runtime.c")));
g_hot_pos = 6938629;
g_ccode = rt_add(v_str_lit("/* by imporc.impor (self-hosted) */\n"), g_rt);
g_hot_pos = 6942725;
g_proto = v_str_lit("");
g_hot_pos = 6944773;
g_i2 = v_int(0);
g_hot_pos = 6946821;
g_f1 = v_str_lit("");
g_hot_pos = 6948869;
g_fcnt = v_int(0);
g_hot_pos = 6950917;
g_curname = v_str_lit("");
g_hot_pos = 6952965;
g_curnp = v_int(0);
g_hot_pos = 6955013;
while (rt_truth(rt_cmp(g_i2, rt_len(g_gfuncs2), "<"))) {
g_hot_pos = 6957065;
g_c2 = rt_strcut(g_gfuncs2, g_i2, rt_add(g_i2, v_int(1)));
g_hot_pos = 6959113;
if (rt_truth(rt_cmp(g_c2, v_str_lit(";"), "=="))) {
g_hot_pos = 6961165;
if (rt_truth(rt_cmp(g_fcnt, v_int(0), "=="))) {
g_hot_pos = 6963217;
g_curname = g_f1;
g_hot_pos = 6965265;
g_fcnt = v_int(1);
}
else {
g_hot_pos = 6969361;
g_curnp = rt_to_num(g_f1);
g_hot_pos = 6971409;
g_ps = v_str_lit("");
g_hot_pos = 6973457;
g_j2 = v_int(0);
g_hot_pos = 6975505;
while (rt_truth(rt_cmp(g_j2, g_curnp, "<"))) {
g_hot_pos = 6977557;
if (rt_truth(rt_cmp(g_j2, v_int(0), ">"))) {
g_hot_pos = 6979609;
g_ps = rt_add(g_ps, v_str_lit(", "));
}
g_hot_pos = 6981653;
g_ps = rt_add(g_ps, v_str_lit("Val"));
g_hot_pos = 6983701;
g_j2 = rt_add(g_j2, v_int(1));
}
g_hot_pos = 6985745;
g_proto = rt_add(rt_add(rt_add(rt_add(rt_add(g_proto, v_str_lit("static Val c_")), g_curname), v_str_lit("(")), g_ps), v_str_lit(");\n"));
g_hot_pos = 6987793;
g_fcnt = v_int(0);
}
g_hot_pos = 6989837;
g_f1 = v_str_lit("");
}
else {
g_hot_pos = 6993933;
g_f1 = rt_add(g_f1, g_c2);
}
g_hot_pos = 6995977;
g_i2 = rt_add(g_i2, v_int(1));
}
g_hot_pos = 6998021;
g_ccode = rt_add(g_ccode, g_proto);
g_hot_pos = 7000069;
g_ccode = rt_add(g_ccode, g_gdecls);
g_hot_pos = 7004165;
g_i = v_int(0);
g_hot_pos = 7006213;
g_vn = v_str_lit("");
g_hot_pos = 7008261;
while (rt_truth(rt_cmp(g_i, rt_len(g_gvars), "<"))) {
g_hot_pos = 7010313;
g_c = rt_strcut(g_gvars, g_i, rt_add(g_i, v_int(1)));
g_hot_pos = 7012361;
if (rt_truth(rt_cmp(g_c, v_str_lit("|"), "=="))) {
g_hot_pos = 7014413;
if (rt_truth(rt_cmp(rt_len(g_vn), v_int(0), ">"))) {
g_hot_pos = 7016465;
if (rt_truth(g_gint)) {
g_hot_pos = 7018517;
g_ccode = rt_add(rt_add(rt_add(g_ccode, v_str_lit("long long g_")), g_vn), v_str_lit(";\n"));
}
else {
g_hot_pos = 7022613;
g_ccode = rt_add(rt_add(rt_add(g_ccode, v_str_lit("Val g_")), g_vn), v_str_lit(";\n"));
}
g_hot_pos = 7024657;
g_vn = v_str_lit("");
}
}
else {
g_hot_pos = 7028749;
g_vn = rt_add(g_vn, g_c);
}
g_hot_pos = 7030793;
g_i = rt_add(g_i, v_int(1));
}
g_hot_pos = 7034885;
g_ccode = rt_add(g_ccode, g_gfuncs);
g_hot_pos = 7036933;
g_ccode = rt_add(g_ccode, g_gclosure);
g_hot_pos = 7041029;
g_ccode = rt_add(g_ccode, ({ rt_trace_push("mi_filetab_def", 3439); Val _tr = c_mi_filetab_def(); rt_trace_pop(); _tr; }));
g_hot_pos = 7043077;
g_ccode = rt_add(rt_add(rt_add(g_ccode, v_str_lit("int main(int argc, char **argv) {\n    rt_args_init(argc, argv);\n    mi_filetab_init();\n")), g_gout), v_str_lit("    return 0;\n}\n"));
g_hot_pos = 7047173;
rt_filewrite(v_str_lit("out2.c"), g_ccode);
g_hot_pos = 7057413;
g_gtccout = v_str_lit("out2_tcc.exe");
g_hot_pos = 7065605;
g_gccerr = v_str_lit("_ccerr.txt");
g_hot_pos = 7067653;
g_rc = rt_system(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("\""), g_ghome), v_str_lit("\\bootstrap\\cc64.bat\" out2.c -o \"")), g_gtccout), v_str_lit("\" 2> ")), g_gccerr));
g_hot_pos = 7069701;
if (rt_truth(rt_cmp(g_rc, v_int(0), "!="))) {
g_hot_pos = 7071753;
{
Val _p49_0 = g_gname;
Val _p49_1 = v_str_lit(": 第");
Val _p49_2 = ({ rt_trace_push("mi_line_at", 3453); Val _tr = c_mi_line_at(g_gpos); rt_trace_pop(); _tr; });
Val _p49_3 = v_str_lit("行: C 编译器失败 rc=");
Val _p49_4 = g_rc;
rt_print_val(_p49_0); rt_print_sep(); rt_print_val(_p49_1); rt_print_sep(); rt_print_val(_p49_2); rt_print_sep(); rt_print_val(_p49_3); rt_print_sep(); rt_print_val(_p49_4); rt_print_nl();
}
g_hot_pos = 7075849;
g_etxt = rt_fileread(g_gccerr);
g_hot_pos = 7077897;
g_ewhy = v_str_lit("");
g_hot_pos = 7079945;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3457); Val _tr = c_strfind(g_etxt, v_str_lit("implicit declaration of function")); rt_trace_pop(); _tr; }), v_int(0), ">="))) {
g_hot_pos = 7081997;
g_ewhy = v_str_lit("生成的原生代码用到了一个还没在 C 运行时里实现的函数（多半是内建或标准库函数）。");
}
else {
g_hot_pos = 7086093;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3460); Val _tr = c_strfind(g_etxt, v_str_lit("undeclared")); rt_trace_pop(); _tr; }), v_int(0), ">="))) {
g_hot_pos = 7088145;
g_ewhy = v_str_lit("生成的原生代码引用了一个没有定义的符号，通常是该名字在原生后端还不受支持。");
}
else {
g_hot_pos = 7092241;
if (rt_truth(rt_cmp(({ rt_trace_push("strfind", 3463); Val _tr = c_strfind(g_etxt, v_str_lit("too few arguments")); rt_trace_pop(); _tr; }), v_int(0), ">="))) {
g_hot_pos = 7094293;
g_ewhy = v_str_lit("某个内建被以错误的参数个数调用，原生侧的签名比解释器更严格。");
}
else {
g_hot_pos = 7098389;
g_ewhy = v_str_lit("生成的原生 C 代码无法通过 C 编译器，这属于编译器后端的缺陷。");
}
}
}
g_hot_pos = 7100425;
{
Val _p50_0 = v_str_lit("  [E2002] 原生后端不支持：");
Val _p50_1 = g_ewhy;
rt_print_val(_p50_0); rt_print_sep(); rt_print_val(_p50_1); rt_print_nl();
}
g_hot_pos = 7102473;
rt_print_val(v_str_lit("  为什么：imporc 把 Impor 翻成 C 再交给 C 编译器；这一段翻译出来是无效代码，所以没能生成产物。")); rt_print_nl();
g_hot_pos = 7104521;
rt_print_val(v_str_lit("  修复：改用 impor run 走解释器后端；如需原生产物，请把这段写法换成受支持的等价写法。")); rt_print_nl();
g_hot_pos = 7106569;
rt_print_val(v_str_lit("  文档：docs/errors.md#E2002")); rt_print_nl();
g_hot_pos = 7108617;
rt_print_val(v_str_lit("  C 编译器原始输出（截断到 400 字）：")); rt_print_nl();
g_hot_pos = 7110665;
{
Val _p51_0 = v_str_lit("  ");
Val _p51_1 = rt_strcut(g_etxt, v_int(0), v_int(400));
rt_print_val(_p51_0); rt_print_sep(); rt_print_val(_p51_1); rt_print_nl();
}
g_hot_pos = 7112713;
rt_exit(v_int(1));
}
else {
g_hot_pos = 7116809;
if (rt_truth(rt_cmp(g_goutname, g_gtccout, "!="))) {
g_hot_pos = 7118861;
rt_filemv(g_gtccout, g_goutname);
}
g_hot_pos = 7120905;
{
Val _p52_0 = g_gname;
Val _p52_1 = v_str_lit(": 已生成 ");
Val _p52_2 = g_goutname;
rt_print_val(_p52_0); rt_print_sep(); rt_print_val(_p52_1); rt_print_sep(); rt_print_val(_p52_2); rt_print_nl();
}
g_hot_pos = 7122953;
if (rt_truth(rt_cmp(g_gmode, v_str_lit("run"), "=="))) {
g_hot_pos = 7125005;
g_rc2 = rt_system(rt_add(rt_add(v_str_lit("\""), g_goutname), v_str_lit("\"")));
g_hot_pos = 7127053;
rt_exit(g_rc2);
}
}
}
    return 0;
}
