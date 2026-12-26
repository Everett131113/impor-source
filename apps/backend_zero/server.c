/* by imporc.impor (self-hosted) */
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

/* 平台归一：精简或交叉工具链有时候只定义 __WIN32__ / _WIN64 / __NT__，不定义
   _WIN32。不归一的话，头文件分支会去挑 POSIX 版（找 sys/mman.h），下面 rt_asm_run
   的实现分支也跟着错到 mmap，两边一起炸。在这里统一一次，之后本文件只认 _WIN32。 */
#if !defined(_WIN32) && (defined(_WIN64) || defined(__WIN32__) || defined(__NT__) \
                        || defined(WIN32) || defined(__MINGW32__))
#define _WIN32 1
#endif

/* 5.30 修：runtime 裁剪器会把 CPython 桥里的函数搬到 rt_tostr 旁边输出，
   而那里 py 段的全局定义还没出现，编译就报 g_py_ready 未声明。
   这里先做前置声明（static 的 tentative definition，与后面的定义同类型，不算重定义），
   这样无论函数被搬到哪儿都能解析。 */
#ifdef _WIN32
static int g_py_ready;
static void *(*p_py_Object_Repr)(void *);
static const char *(*p_py_Unicode_AsUTF8)(void *);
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

/* GC 的第二个触发条件：字节水位。
   以前只数"分配次数"（rt_note_alloc 里 ++），可那条记账只盖住字符串和数组的
   一部分路径。实测 5000 次迭代造了 2 万个字符串，计数器才走 5018 步，连 2 万
   的门槛都摸不到，GC 一次没跑，峰值 181MB 全是没人引用的死字符串。
   现在把记账挪到最底层的 malloc（所有对象和 buffer 都过它），按"上次回收以来
   分配了多少字节"触发。这样不管对象是大是小、走哪条构造路径，内存都有上界。 */
static long long g_rt_alloc_since = 0;

/* 当前源行号。提到这么靠前，是因为下面的预算闸门（E1020–E1024）也要报行号，
   文案里写死"第0行"等于把行号修复白送掉一半。
   以前用 rt_tls()->cur_line，每次都要 TlsGetValue / pthread_getspecific；代码
   生成器改成每条语句都发一次行号之后，那条路径就成了热循环上的固定税
   （实测 500 万次循环、1000 万条语句：74ms → 161ms）。换成线程局部变量后直接
   寻址，tcc 下跟普通全局同价（2000 万次 89ms vs 87ms），多线程也各管各的。 */
#if defined(_WIN32)
#define RT_TLSINT __declspec(thread)
#else
#define RT_TLSINT __thread
#endif
static RT_TLSINT int rt_curline = 0;
#define g_cur_line (rt_curline)

/* ===== 原生后端的预算开关（和 VM 的 E1020–E1024 同码）=====
   imporc 生成的 main 只调 rt_args_init()，开关解析就放在那儿；这里存状态，
   外加三个闸门：单次分配（E1024）、堆在用（E1022）、输出量（E1023），
   还有一个看门狗线程管墙钟上限（E1021）。
   为什么不数执行步：原生后端把程序编成机器码，没有"指令分派"那一层可数。
   要数只能往每个循环回边插检查，等于拿运行速度换一个产物用不上的保护。
   当时决定不插，--max-steps 打一行提示后忽略，口径写进 docs/后端一致表。 */
static long long g_bg_alloc = -1;
static long long g_bg_mem = -1;
static long long g_bg_out = -1;
static long long g_bg_out_n = 0;
static long long g_bg_ms = -1;
/* 执行步（E1020）后来补上了。上面说"数不了"，那是代码生成器一条语句都不报告
   的时候才成立。行号修复之后，imporc 已经在每条语句开头打一次记号；同一个记号
   顺手把计数加一，成本就是"读上限 + 比较 + 分支"，没给上限时分支恒不跳。
   实测 4000 万条语句的紧循环：205ms → 209ms，2%。 */
static long long g_bg_steps = -1;
static long long g_steps_n = 0;

static void rt_bg_die(const char *code, const char *type, const char *fmt, ...) {
    va_list ap;
    fflush(stdout);
    fprintf(stderr, "运行错误: 第%d行: %s: ", g_cur_line, type);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fprintf(stderr, " [%s]\n", code);
    /* 5.19.2：预算类错误原来共用一句「资源用量超过预算」，读者看不出是哪一类、
       下一步该动哪里。按码分开写——每一种闸门都有自己的触发条件和标准改法。 */
    if (strcmp(code, "E1020") == 0) {
        fprintf(stderr, "  为什么： 这段程序跑到了第 %lld 条语句还没结束，超过 --steps 给的语句预算"
                        "（多半是死循环，或者循环次数估小了）。\n", g_steps_n);
        fprintf(stderr, "  修复： 先看循环的退出条件是否真的会变成 false；确认没写错就把 --steps 调大。"
                        "想知道是「转圈」还是「只是慢」，改用 --ms 掐时间更直观。\n");
    } else if (strcmp(code, "E1021") == 0) {
        fprintf(stderr, "  为什么： 这段程序跑的时间超过了 --max-ms 给的墙钟预算（语句数可能不多，"
                        "但每句都慢，例如大循环里拼字符串）。\n");
        fprintf(stderr, "  修复： 把 --max-ms 调大；若怀疑死循环，用 --steps 能在语句数上确定地切断。\n");
    } else if (strcmp(code, "E1022") == 0) {
        fprintf(stderr, "  为什么： 堆上活着的对象占用超过了 --max-mem（多半是列表/字符串在循环里只加不减）。\n");
        fprintf(stderr, "  修复： 检查循环里是否每轮都往同一个容器里塞东西；不需要的历史数据及时清掉，或把 --max-mem 调大。\n");
    } else if (strcmp(code, "E1023") == 0) {
        fprintf(stderr, "  为什么： 输出总量超过了 --max-out（死循环里的 print 最常触发）。\n");
        fprintf(stderr, "  修复： 把循环里的打印挪到循环外，或限定只打印前几条；确认要全量输出再把 --max-out 调大。\n");
    } else if (strcmp(code, "E1024") == 0) {
        fprintf(stderr, "  为什么： 单次分配就超过了 --max-alloc（一次要了超大列表或超大字符串）。\n");
        fprintf(stderr, "  修复： 分批构造，别一次性申请；确实需要大块内存就调大 --max-alloc。\n");
    } else {
        fprintf(stderr, "  为什么： 这次运行的资源用量超过了命令行给的预算。\n");
        fprintf(stderr, "  修复： 把对应上限调大（同名的 --max-* 开关），或减少这次运行的开销。\n");
    }
    fprintf(stderr, "  文档： docs/errors.md#%s\n", code);
    exit(1);
}
static void rt_bg_check_alloc(long long n) {
    if (g_bg_alloc >= 0 && n > g_bg_alloc)
        rt_bg_die("E1024", "MemoryError", "单次分配 %lld 字节，超过上限 %lld", n, g_bg_alloc);
}
static void rt_bg_check_mem(long long used) {
    if (g_bg_mem >= 0 && used > g_bg_mem)
        rt_bg_die("E1022", "MemoryError", "堆内存在用 %lld 字节，超过上限 %lld", used, g_bg_mem);
}
/* 执行步的记账。代码生成器在每条语句开头写一次 RT_TICK()；没开 RT_STEPS 时
   宏展开成空语句，热循环一分钱不付——实测 2000 万次循环，带计数 110ms、不带 54ms，
   那 56ms 全是"每句读一次全局再分支"的价。
   只有 `impor run --steps N` 会把产物重编成带计数版（-DRT_STEPS，见 imporc 的 --sandbox）。
   换来的能力：纯算术死循环第一次能在步数上被确定地切断，不用靠墙钟线程。 */
#ifdef RT_STEPS
static void rt_bg_step(void) {
    g_steps_n++;
    if (g_steps_n > g_bg_steps)
        rt_bg_die("E1020", "RuntimeError", "执行步数超过上限：已跑 %lld 条语句，上限 %lld",
                  g_steps_n, g_bg_steps);
}
#define RT_TICK() do { if (g_bg_steps > 0) rt_bg_step(); } while (0)
#else
#define RT_TICK() ((void)0)
#endif
static void rt_bg_out(long long n) {
    if (g_bg_out < 0) return;
    g_bg_out_n += n;
    if (g_bg_out_n > g_bg_out)
        rt_bg_die("E1023", "RuntimeError", "输出量超过上限：已写 %lld 字节，上限 %lld", g_bg_out_n, g_bg_out);
}
/* 墙钟：只给看门狗用，精度毫秒。QPC / CLOCK_MONOTONIC 都单调，不受系统改时间影响。 */
static long long rt_bg_now_ms(void) {
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    if (f.QuadPart <= 0) return 0;
    return (long long)((double)c.QuadPart * 1000.0 / (double)f.QuadPart);
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + (long long)ts.tv_nsec / 1000000LL;
#endif
}
/* 超时线程：原生程序没有可插入的检查点，唯一能打断"纯算术死循环"的办法是
   另起一个线程盯墙钟。到点直接 exit(1)，退出码与 VM 的 E1021 一致。 */
static void rt_bg_watch(void) {
    long long t0 = rt_bg_now_ms();
    while (1) {
        long long el = rt_bg_now_ms() - t0;
        if (el >= g_bg_ms) {
            fflush(stdout);
            fprintf(stderr, "运行错误: 第0行: RuntimeError: 墙钟时间用完了：已跑 %lld 毫秒，上限 %lld [E1021]\n",
                    el, g_bg_ms);
            fprintf(stderr, "  为什么： 这段程序跑的时间超过了 --max-ms 给的预算。\n");
            fprintf(stderr, "  修复： 把上限调大，或先确认那段循环是不是写成了死循环。\n");
            fprintf(stderr, "  文档： docs/errors.md#E1021\n");
            exit(1);
        }
#ifdef _WIN32
        Sleep(2);
#else
        { struct timespec rq; rq.tv_sec = 0; rq.tv_nsec = 2000000L; nanosleep(&rq, NULL); }
#endif
    }
}
static long long rt_bg_num(const char *s) {
    long long v = 0;
    int neg = 0, any = 0;
    if (!s) return -1;
    while (*s == ' ') s++;
    if (*s == '-') { neg = 1; s++; }
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; any = 1; }
    if (!any) return -1;
    return neg ? -v : v;
}
/* 把 --max-* 从 argv 里摘掉（原地压实）：args() 是给脚本看参数的，不该看到预算开关。
   两种写法都认："--max-mem 1048576" 与 "--max-mem=1048576"。 */
static int rt_bg_parse(int argc, char **argv) {
    int i, w = 1;
    if (argc < 1 || !argv) return argc;
    for (i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *eq = a ? strchr(a, '=') : NULL;
        long long v = -1;
        int matched = 0;
        size_t nl = eq ? (size_t)(eq - a) : (a ? strlen(a) : 0);
        if (a && nl > 6 && strncmp(a, "--max-", 6) == 0) {
            if (eq) v = rt_bg_num(eq + 1);
            else if (i + 1 < argc) { v = rt_bg_num(argv[i + 1]); if (v >= 0) i++; }
            matched = 1;
            /* 名字按"到 = 为止"的长度比，别手写数字（第一版把 --max-out 写成 10，
               比实际多一位，开关静默失效，实测才抓到）。 */
            if (nl == strlen("--max-steps") && strncmp(a, "--max-steps", nl) == 0) {
                /* 5.17.12：从「忽略并提示」改成真生效——代码生成器现在每条语句都打点，
                   能数了。上限 <= 0 一律算没给（与其它 --max-* 同口径）。 */
                g_bg_steps = v;
            } else if (nl == strlen("--max-ms") && strncmp(a, "--max-ms", nl) == 0) g_bg_ms = v;
            else if (nl == strlen("--max-mem") && strncmp(a, "--max-mem", nl) == 0) g_bg_mem = v;
            else if (nl == strlen("--max-out") && strncmp(a, "--max-out", nl) == 0) g_bg_out = v;
            else if (nl == strlen("--max-alloc") && strncmp(a, "--max-alloc", nl) == 0) g_bg_alloc = v;
            else {
                /* 认不出名字的 --max-* 原样留给脚本，避免误吞 */
                matched = 0;
            }
        }
        if (matched) continue;
        argv[w++] = argv[i];
    }
    argv[w] = NULL;
    /* 预算的语义是"给了就要生效"：负数/缺失一律当没给。 */
    if (g_bg_alloc < 0) g_bg_alloc = -1;
    if (g_bg_mem < 0) g_bg_mem = -1;
    if (g_bg_out < 0) g_bg_out = -1;
    if (g_bg_steps <= 0) { g_bg_steps = -1; }
    if (g_bg_ms <= 0) { g_bg_ms = -1; }
#if !defined(IMPOR_BUILD_DLL)
    if (g_bg_ms > 0) {
#ifdef _WIN32
        CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)rt_bg_watch, NULL, 0, NULL);
#else
        { pthread_t th; pthread_create(&th, NULL, (void *(*)(void *))rt_bg_watch, NULL); pthread_detach(th); }
#endif
    }
#endif
    return w;
}
/* ===== v4.1 DLL 模式：绕开 CRT 堆，改用进程堆 =====
   背景：tcc 生成的 DLL 第一次走 CRT malloc 时，会往 msvcrt.dll 的共享退出表登记
   堆清理钩子；宿主 FreeLibrary 卸载 DLL 后，进程退出仍会调到已卸载代码，触发
   0xC0000005。改用 GetProcessHeap() 分配后，DLL 不再登记该钩子，
   “加载 → 调用 → 卸载 → 退出”全程退出码为 0（2026-11-21 实测）。 */
#if defined(IMPOR_BUILD_DLL) && defined(_WIN32)
static void *rtd_alloc(size_t n) {
    rt_bg_check_alloc((long long)(n ? n : 1));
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
    rt_bg_check_alloc((long long)(n ? n : 1));
    g_rt_alloc_since += (long long)(n ? n : 1);
    return (malloc)(n ? n : (size_t)1);
}
#define malloc(n) rt_counted_alloc((size_t)(n))
#endif

typedef enum { V_NULL, V_INT, V_FLOAT, V_STR, V_BOOL, V_ARR, V_OBJ, V_DICT, V_FUNC, V_MODULE, V_BIG, V_PY } VType;
typedef struct Arr Arr;
typedef struct Big Big;   /* 5.27：任意精度整数 */
static int big_is_zero(Big *b);
static double big_double(Big *b);
static long long big_ll(Big *b);
static char *big_str(Big *b);
typedef struct Obj Obj;
typedef struct Fn Fn;
/* v4.7.2：Val 收紧为 tagged union（56 字节 -> 16 字节）。
   6 个指针槽天然互斥（一个 Val 只有一个类型），合并成匿名 union 后语义等价：
   生产端（v_null/v_int/v_float/...）一律最后写目标字段，前面的清零不会污染 payload。 */
typedef struct { VType t; union { long long i; double f; char *s; Arr *a; Obj *o; Fn *fn; Big *bg; }; } Val;
/* 4.7.2 硬门禁：Val 必须是 16 字节（tag 4 + payload 8 + 对齐）。谁加字段谁编译失败。 */
typedef char val_size_must_be_16[(sizeof(Val) == 16) ? 1 : -1];
struct Arr { Val *items; long long n, cap; int mark; struct Arr *rp_prev, *rp_next; };
/* v4.2：一等函数 / 闭包。code 统一为 (env, args)，env 是捕获变量指针数组 */
typedef Val (*FnCode)(void *env, Val *args);
struct Fn { FnCode code; void *env; int ncap; int arity; int min_arity; const char *name;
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
    int depth;              /* 5.19：真实调用深度，E1011 的判据（显示只留 128 层） */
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
/* v5.22：自举编译器（bootstrap/imporc.impor）把本文件整段拼进生成代码，没法像
 * ctrans 那样另外生成一个静态根数组（同名会重定义）。改成由生成的 main() 开头
 * 逐条调用 rt_gc_add_root(&g_xxx) 现场注册。少了这一步，gc() 跑完顶层模块字典
 * 就是野指针：原生产物上表现为 access violation，或者更阴的「模块没有属性 xxx」。 */
#define RT_GC_MAX_ROOTS 16384
static Val *g_rt_gc_root_buf[RT_GC_MAX_ROOTS];
static void rt_gc_add_root(Val *slot) {
    if (!slot) return;
    if (g_rt_gc_roots_n >= RT_GC_MAX_ROOTS) return;
    if (g_rt_gc_roots_n == 0) g_rt_gc_roots = g_rt_gc_root_buf;
    g_rt_gc_root_buf[g_rt_gc_roots_n++] = slot;
}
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
    rt_bg_check_mem(g_rt_bytes);   /* v5.20：--max-mem（E1022），g_rt_bytes 就是"在用" */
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
/* 5.17.11：当前源行号的定义在文件上方（预算闸门也要用）。这里只留写入入口，
   Python 侧 ctrans.py 生成的代码调的就是它，语义未变。 */
static void rt_set_line(int n) { rt_curline = n; }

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
        /* 5.19.3：这里原来自己打一行纯文本就 exit，绕过了统一错误出口——
           没有「为什么/修复/文档」，也没有调用栈，和 E1011 是同一个病却两套出口。
           现在走 rt_report_abort，与 trace_push 的 2048 层上限同一条路。 */
        rt_report_abort("RecursionError: 递归过深：超出解释器栈上限"
                        "（默认约 3200 层，可用 --max-depth 调整）");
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
    if (strcmp(t, "TypeError") == 0) return "用 str() / int() / to_num() 显式转换后再运算，或修正其中一个操作数。";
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

/* 5.19.3：递归上限的出口。栈里只留 128 帧（除了内存），所以「省略 N 层」里的 N
   是相对 128 算的；真实深度得单独报出来，否则读者会以为只递归了 128 层。 */
static void rt_depth_die(int depth) {
    char buf[160];
    snprintf(buf, sizeof(buf), "RecursionError: 调用栈过深（实际 %d 层，上限 2048）", depth);
    rt_report_abort(buf);
    fflush(stderr);
    exit(1);
}
static void rt_trace_push(const char *name, int line) {
    RtTls *_tt = rt_tls();
    if (++_tt->depth > 2048)
        rt_depth_die(_tt->depth);
    if (_tt->trace_n < 128) {
        _tt->trace[_tt->trace_n] = name ? name : "?";
        _tt->trace_line[_tt->trace_n] = line;
        _tt->trace_n++;
    }
}
static void rt_trace_pop(void) {
    RtTls *_tt = rt_tls();
    if (_tt->depth > 0) _tt->depth--;
    if (_tt->trace_n > 0) _tt->trace_n--;
}
/* 5.18.2：调用点内联。原来 g_trace / g_trace_line / g_trace_n 三个宏各自展开成
   一次 rt_tls()，push 一趟要取 4 次、pop 取 2 次，1M 次函数调用光栈帧就 46ns/次。
   改成各取一次（内联到调用点，连函数调用也省掉），行为完全一样。 */
#define rt_trace_push(nm, ln) do { RtTls *_tt = rt_tls(); \
    if (++_tt->depth > 2048) \
        rt_depth_die(_tt->depth); \
    if (_tt->trace_n < 128) { _tt->trace[_tt->trace_n] = (nm) ? (nm) : "?"; \
        _tt->trace_line[_tt->trace_n] = (ln); _tt->trace_n++; } } while (0)
#define rt_trace_pop() do { RtTls *_tt = rt_tls(); if (_tt->depth > 0) _tt->depth--; if (_tt->trace_n > 0) _tt->trace_n--; } while (0)
static void rt_trace_print(void) {
    int i;
    fprintf(stderr, "调用栈（自顶向下）:\n");
    if (g_trace_n == 0) { fprintf(stderr, "  <main>\n"); return; }
    /* 5.19.2：递归一深，栈里全是同名同行的复读（实测 60 层 down（第6行）连刷 60 行），
       信息量为零。超过 12 层就掐中间：顶部 8 层 + 省略行 + 栈底 2 层。
       掐掉的是「递归在转圈」这个事实自身，所以省略行必须写出省了几层。 */
    if (g_trace_n > 12) {
        int keep_top = 8, keep_bot = 2, om = g_trace_n - keep_top - keep_bot;
        for (i = g_trace_n - 1; i >= g_trace_n - keep_top; i--) {
            if (g_trace_line[i] > 0)
                fprintf(stderr, "%s %s（第%d行）\n", i == g_trace_n - 1 ? " ->" : "   ",
                        g_trace[i], g_trace_line[i]);
            else
                fprintf(stderr, "%s %s\n", i == g_trace_n - 1 ? " ->" : "   ", g_trace[i]);
        }
        fprintf(stderr, "   ... 中间省略 %d 层（多为同名递归）...\n", om);
        for (i = keep_bot - 1; i >= 0; i--) {
            if (g_trace_line[i] > 0)
                fprintf(stderr, "    %s（第%d行）\n", g_trace[i], g_trace_line[i]);
            else
                fprintf(stderr, "    %s\n", g_trace[i]);
        }
        fprintf(stderr, "  <main>\n");
        return;
    }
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
    if (strcmp(t, "ContractError") == 0) return "E1014";
    if (strcmp(t, "ModuleNotFound") == 0) return "E1015";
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
    /* 5.19：调用点显式写了「ValueError: ...」这类类型前缀时直接采信，
       不必再靠中文关键词猜——猜错的代价是用户拿到 E1099 而不是真码。 */
    if (m) {
        static const char *tys[] = {
            "ZeroDivisionError", "TypeError", "IndexError", "KeyError", "ValueError",
            "AttributeError", "AssertionError", "NameError", "ConstError", "ImportError",
            "RecursionError", "OverflowError", "MemoryError", "ContractError",
            "ModuleNotFound", "RuntimeError"
        };
        size_t k;
        for (k = 0; k < sizeof(tys) / sizeof(tys[0]); k++) {
            size_t tl = strlen(tys[k]);
            if (strncmp(m, tys[k], tl) == 0 && (m[tl] == 0 || m[tl] == ':'))
                return tys[k];
        }
    }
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
    const char *m = msg ? msg : "";
    /* 5.18.17：调用点有的会手写「TypeError: xxx」这样带类型前缀的消息，因为
       rt_abort_type 正是靠这个串判类型的；但打印时又会在前面加一次类型名，
       于是输出成了「TypeError: TypeError: xxx」。类型判定继续吃原串，只在
       打印前把与 t 相同的前缀剥掉。 */
    {
        size_t tl = strlen(t);
        if (strncmp(m, t, tl) == 0 && m[tl] == ':' && m[tl + 1] == ' ') m += tl + 2;
    }
    if (g_cur_line < 1 && g_trace_n > 0) g_cur_line = g_trace_line[g_trace_n - 1];
    fprintf(stderr, "运行错误: 第%d行: %s: %s [%s]\n", g_cur_line, t, m, c);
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
    f->name = name ? name : "<函数>"; f->arity = arity; f->min_arity = arity;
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
static Val rt_new(const char *clsname, Val *args, int n);
/* 5.21：可选形参（默认值）的运行时支撑。
   rt_argc   = 本次调用真实传了几个实参，被调函数序言据它决定补哪些默认值；
   rt_fn_min = 把函数值的最低实参数降到 m（只有带默认值的函数才降）。
   默认值本身落在各函数序言里：if (rt_argc <= k) args[k] = <字面量>;
   于是调用点不必知道被调者是谁——方法、super、回调、函数值一律覆盖。 */
static int rt_argc = 0;
static Val rt_fn_min(Val v, int m) {
    if (v.t == V_FUNC && v.fn && m >= 0 && m < v.fn->arity) v.fn->min_arity = m;
    return v;
}
static Val rt_call(Val fv, Val *args, int n) {
    if (fv.t == V_MODULE) {
        /* v5.18.17：类引用（rt_cls_ref 造的值带 "@cls:" 前缀）被调用 = 构造实例。 */
        Mod *mm = (Mod *)fv.o;
        if (mm && mm->name && strncmp(mm->name, "@cls:", 5) == 0)
            return rt_new(mm->name + 5, args, n);
        rt_throw("TypeError", "模块不是函数，不能调用");
        return v_null();
    }
    if (fv.t != V_FUNC || !fv.fn)
        rt_throw("TypeError", "这个值不是函数，不能调用");
    if (n < fv.fn->min_arity || n > fv.fn->arity)
        rt_throw("TypeError", "函数参数个数不匹配");
    if (n < fv.fn->arity) {
        /* 5.21：缺的尾参先补 nil 占位，实参数照实记进 rt_argc，
           序言据此填默认值。形参上限 16 个。 */
        Val buf[16];
        int i, need = fv.fn->arity;
        if (need > 16) rt_throw("TypeError", "函数参数个数不匹配");
        for (i = 0; i < need; i++) buf[i] = (i < n) ? args[i] : v_null();
        rt_argc = n;
        return fv.fn->code(fv.fn->env, buf);
    }
    rt_argc = n;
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
        case V_BIG: return !big_is_zero(v.bg);
    }
    return 0;
}

/* ============ 5.27：任意精度整数 ============
   Python 的 int 没有上限。约定：
   - int64 装得下还是 V_INT（快路径一行不变）；
   - 装不下时自动升成 V_BIG，payload 是 Big*：base 1e9 的 limb 数组，低位在前；
   - Big 一律 malloc、从不释放（和 V_STR 同一个生命周期口径，不参与 GC 标记）；
   - 四则 / 比较 / 取负 / 幂 / 取模在两种表示之间自动转换。 */
struct Big { int neg; int n; unsigned int *d; };
/* 这几个的正式定义在本文件后面，大整数块要用，先声明 */
static long long rt_int(Val v);
static double rt_num(Val v);
static double rt_fmod_py(double a, double b);
static char *big_cstr_dup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (!p) rt_abort("内存不足");
    memcpy(p, s, n);
    return p;
}
static Big *big_alloc(int n) {
    Big *b = (Big *)calloc(1, sizeof(Big));
    if (!b) rt_abort("大整数分配失败：内存不足");
    b->d = (unsigned int *)calloc((size_t)(n > 0 ? n : 1), sizeof(unsigned int));
    if (!b->d) rt_abort("大整数分配失败：内存不足");
    b->n = n > 0 ? n : 1;
    b->neg = 0;
    return b;
}
static int big_is_zero(Big *b) { return b && b->n == 1 && b->d[0] == 0; }
static Big *big_trim(Big *b) {
    while (b->n > 1 && b->d[b->n - 1] == 0) b->n--;
    if (b->n == 1 && b->d[0] == 0) b->neg = 0;
    return b;
}
static Big *big_from_ll(long long v) {
    Big *b = big_alloc(3);
    int neg = v < 0, k = 0;
    unsigned long long u = neg ? (unsigned long long)(-(v + 1)) + 1ULL : (unsigned long long)v;
    while (u) { b->d[k++] = (unsigned int)(u % 1000000000ULL); u /= 1000000000ULL; }
    b->n = k > 0 ? k : 1;
    b->neg = neg && !(b->n == 1 && b->d[0] == 0);
    return b;
}
static Big *big_from_str(const char *s) {
    const char *p = s;
    int neg = 0, n, i = 0;
    size_t L, end;
    Big *b;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '-') { neg = 1; p++; }
    else if (*p == '+') p++;
    while (*p == '0') p++;
    L = strlen(p);
    if (L == 0) return big_alloc(1);
    n = (int)((L + 8) / 9);
    b = big_alloc(n);
    end = L;
    while (end > 0) {
        size_t start = (end >= 9) ? end - 9 : 0, j;
        unsigned int v = 0;
        for (j = start; j < end; j++) v = v * 10u + (unsigned int)(p[j] - '0');
        b->d[i++] = v;
        end = start;
    }
    b->n = i;
    b->neg = neg;
    return big_trim(b);
}
static Val v_big(Big *b) {
    Val v;
    memset(&v, 0, sizeof(v));
    v.t = V_BIG;
    v.bg = b;
    return v;
}
static Val rt_big_of_str(const char *s) { return v_big(big_from_str(s)); }
static char *big_str(Big *b) {
    size_t cap;
    char *out;
    int pos = 0, k;
    if (!b) return big_cstr_dup("0");
    cap = (size_t)b->n * 9 + 4;
    out = (char *)malloc(cap);
    if (!out) rt_abort("大整数转字符串失败：内存不足");
    if (b->neg) out[pos++] = '-';
    pos += snprintf(out + pos, cap - (size_t)pos, "%u", b->d[b->n - 1]);
    for (k = b->n - 2; k >= 0; k--)
        pos += snprintf(out + pos, cap - (size_t)pos, "%09u", b->d[k]);
    out[pos] = '\0';
    return out;
}
static double big_double(Big *b) {
    double r = 0.0;
    int k;
    if (!b) return 0.0;
    for (k = b->n - 1; k >= 0; k--) r = r * 1e9 + (double)b->d[k];
    return b->neg ? -r : r;
}
/* 转回 int64：装不下就饱和（只用在 rt_int / 取模的小整数快路径上） */
static long long big_ll(Big *b) {
    unsigned long long u = 0;
    int k;
    if (!b) return 0;
    for (k = b->n - 1; k >= 0; k--) {
        if (u > 922337203685477580ULL) return b->neg ? (-9223372036854775807LL - 1) : 9223372036854775807LL;
        u = u * 1000000000ULL + (unsigned long long)b->d[k];
        if (u > 9223372036854775807ULL) return b->neg ? (-9223372036854775807LL - 1) : 9223372036854775807LL;
    }
    return b->neg ? -(long long)u : (long long)u;
}
static int big_cmp_abs(Big *a, Big *b) {
    int k;
    if (a->n != b->n) return a->n < b->n ? -1 : 1;
    for (k = a->n - 1; k >= 0; k--) {
        if (a->d[k] != b->d[k]) return a->d[k] < b->d[k] ? -1 : 1;
    }
    return 0;
}
static int big_cmp(Big *a, Big *b) {
    int az = big_is_zero(a), bz = big_is_zero(b), c;
    if (az && bz) return 0;
    if (a->neg != b->neg) return a->neg ? -1 : 1;
    c = big_cmp_abs(a, b);
    return a->neg ? -c : c;
}
static Big *big_add_abs(Big *a, Big *b) {
    int n = (a->n > b->n ? a->n : b->n) + 1, k;
    unsigned int carry = 0;
    Big *r = big_alloc(n);
    for (k = 0; k < n; k++) {
        unsigned long long s = (unsigned long long)carry;
        if (k < a->n) s += a->d[k];
        if (k < b->n) s += b->d[k];
        r->d[k] = (unsigned int)(s % 1000000000ULL);
        carry = (unsigned int)(s / 1000000000ULL);
    }
    r->n = n;
    return big_trim(r);
}
/* |a| >= |b| 前提下的减法 */
static Big *big_sub_abs(Big *a, Big *b) {
    int k;
    long long borrow = 0;
    Big *r = big_alloc(a->n);
    for (k = 0; k < a->n; k++) {
        long long v = (long long)a->d[k] - borrow - (k < b->n ? (long long)b->d[k] : 0);
        if (v < 0) { v += 1000000000LL; borrow = 1; } else borrow = 0;
        r->d[k] = (unsigned int)v;
    }
    r->n = a->n;
    return big_trim(r);
}
static Big *big_copy(Big *a) {
    Big *r = big_alloc(a->n);
    int k;
    for (k = 0; k < a->n; k++) r->d[k] = a->d[k];
    r->n = a->n;
    r->neg = a->neg;
    return r;
}
static Big *big_negv(Big *a) {
    Big *r = big_copy(a);
    if (!big_is_zero(r)) r->neg = !r->neg;
    return r;
}
static Big *big_add(Big *a, Big *b) {
    Big *r;
    if (a->neg == b->neg) {
        r = big_add_abs(a, b);
        r->neg = a->neg;
        return r;
    }
    if (big_cmp_abs(a, b) >= 0) {
        r = big_sub_abs(a, b);
        r->neg = a->neg;
    } else {
        r = big_sub_abs(b, a);
        r->neg = b->neg;
    }
    return r;
}
static Big *big_sub(Big *a, Big *b) { return big_add(a, big_negv(b)); }
static Big *big_mul(Big *a, Big *b) {
    int n = a->n + b->n + 1, i, j;
    Big *r = big_alloc(n);
    if (big_is_zero(a) || big_is_zero(b)) return r;
    for (i = 0; i < a->n; i++) {
        unsigned long long carry = 0;
        for (j = 0; j < b->n; j++) {
            unsigned long long cur = (unsigned long long)r->d[i + j] + (unsigned long long)a->d[i] * b->d[j] + carry;
            r->d[i + j] = (unsigned int)(cur % 1000000000ULL);
            carry = cur / 1000000000ULL;
        }
        {
            int k = i + b->n;
            while (carry) {
                unsigned long long cur = (unsigned long long)r->d[k] + carry;
                r->d[k] = (unsigned int)(cur % 1000000000ULL);
                carry = cur / 1000000000ULL;
                k++;
            }
        }
    }
    r->n = n;
    r->neg = (a->neg != b->neg);
    return big_trim(r);
}
/* 十进制长除：a / b 向零取整。用十进制数字数组做，估商靠逐次相减（最多 9 次），
   长度都很小，够用且没有 128 位寄存器的依赖。 */
static int big_digits(Big *a, unsigned char **out) {
    char *t = big_str(a);
    const char *p = t;
    int neg = 0, n = 0, i;
    unsigned char *d;
    if (*p == '-') { neg = 1; p++; }
    n = (int)strlen(p);
    d = (unsigned char *)calloc((size_t)n + 1, 1);
    if (!d) rt_abort("大整数除法失败：内存不足");
    for (i = 0; i < n; i++) d[i] = (unsigned char)(p[i] - '0');
    free(t);
    while (n > 1 && d[0] == 0) {
        for (i = 1; i < n; i++) d[i - 1] = d[i];
        n--;
    }
    *out = d;
    return n * (neg ? -1 : 1);
}
static int dcmp(unsigned char *a, int na, unsigned char *b, int nb) {
    int i;
    if (na != nb) return na < nb ? -1 : 1;
    for (i = 0; i < na; i++) if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}
static void dsub(unsigned char *a, int *na, unsigned char *b, int nb) {
    int i, borrow = 0;
    int pad = *na - nb;
    for (i = *na - 1; i >= 0; i--) {
        int bd = (i - pad >= 0) ? b[i - pad] : 0;
        int v = (int)a[i] - borrow - bd;
        if (v < 0) { v += 10; borrow = 1; } else borrow = 0;
        a[i] = (unsigned char)v;
    }
    while (*na > 1 && a[0] == 0) {
        for (i = 1; i < *na; i++) a[i - 1] = a[i];
        (*na)--;
    }
}
static void big_divmod(Big *A, Big *B, Big **Qout, Big **Rout) {
    unsigned char *da, *db, *r, *q;
    int na, nb, arn, brn, i, rn = 1, k;
    Big *Q, *R;
    if (big_is_zero(B)) rt_throw("ZeroDivisionError", "integer division or modulo by zero");
    arn = big_digits(A, &da); na = arn < 0 ? -arn : arn;
    brn = big_digits(B, &db); nb = brn < 0 ? -brn : brn;
    q = (unsigned char *)calloc((size_t)na + 1, 1);
    r = (unsigned char *)calloc((size_t)nb + 2, 1);
    if (!q || !r) rt_abort("大整数除法失败：内存不足");
    for (i = 0; i < na; i++) {
        /* r = r * 10 + da[i] */
        /* 注意方向：r 是「高位在前」，把下一位接到末位（r*10+digit），
           不是插到开头。插错方向会让 3217 变成 7321，商和余数全错。 */
        if (rn == 1 && r[0] == 0) {
            r[0] = da[i];
            rn = 1;
        } else {
            r[rn] = da[i];
            rn++;
        }
        while (rn > 1 && r[0] == 0) {
            for (k = 1; k < rn; k++) r[k - 1] = r[k];
            rn--;
        }
        {
            int d = 0;
            while (dcmp(r, rn, db, nb) >= 0) { dsub(r, &rn, db, nb); d++; }
            q[i] = (unsigned char)d;
        }
    }
    while (na > 1 && q[0] == 0) {
        for (k = 1; k < na; k++) q[k - 1] = q[k];
        na--;
    }
    {
        char *qs = (char *)malloc((size_t)na + 3);
        char *rs = (char *)malloc((size_t)rn + 3);
        int pos;
        if (!qs || !rs) rt_abort("大整数除法失败：内存不足");
        pos = 0;
        if (A->neg != B->neg && !(na == 1 && q[0] == 0)) qs[pos++] = '-';
        for (k = 0; k < na; k++) qs[pos++] = (char)('0' + q[k]);
        qs[pos] = '\0';
        pos = 0;
        if (A->neg && !(rn == 1 && r[0] == 0)) rs[pos++] = '-';
        for (k = 0; k < rn; k++) rs[pos++] = (char)('0' + r[k]);
        rs[pos] = '\0';
        Q = big_from_str(qs);
        R = big_from_str(rs);
        free(qs);
        free(rs);
    }
    free(da);
    free(db);
    free(q);
    free(r);
    *Qout = Q;
    *Rout = R;
}
/* Python 取模：符号跟随除数 */
static Big *big_mod(Big *a, Big *b) {
    Big *q, *r;
    big_divmod(a, b, &q, &r);
    if (!big_is_zero(r) && (r->neg != b->neg)) r = big_add(r, b);
    return r;
}
static Big *big_pow_ll(Big *base, long long e) {
    Big *acc = big_from_ll(1);
    Big *b = big_copy(base);
    if (e < 0) rt_throw("DivisionByZero", "大整数的负数次幂未定义");
    while (e > 0) {
        if (e & 1) acc = big_mul(acc, b);
        e >>= 1;
        if (e > 0) b = big_mul(b, b);
    }
    return acc;
}
/* 左移 bits 位（乘 2^bits），limb 逐个翻倍，容量先按 bits/29 预留 */
static Big *big_shl(Big *a, int bits) {
    int cap = a->n + bits / 29 + 3, k, i;
    Big *r = big_alloc(cap);
    for (i = 0; i < a->n; i++) r->d[i] = a->d[i];
    r->n = a->n;
    for (k = 0; k < bits; k++) {
        unsigned long long carry = 0;
        for (i = 0; i < r->n; i++) {
            unsigned long long v = (unsigned long long)r->d[i] * 2ULL + carry;
            r->d[i] = (unsigned int)(v % 1000000000ULL);
            carry = v / 1000000000ULL;
        }
        if (carry) { r->d[r->n] = (unsigned int)carry; r->n++; }
    }
    r->neg = a->neg;
    return big_trim(r);
}
/* double → Big。只在 |x| 超出 int64 时用：此时 double 一定是精确整数，
   用 frexp 拆成 (t*2^53) * 2^(e-53)，再左移，结果精确。 */
static Big *big_from_double(double x) {
    int neg = x < 0, e = 0;
    double a = neg ? -x : x, t;
    long long mi;
    Big *r;
    if (a < 9223372036854775807.0) return big_from_ll((long long)a);
    t = frexp(a, &e);
    mi = (long long)ldexp(t, 53);
    e -= 53;
    r = big_from_ll(mi);
    if (e > 0) r = big_shl(r, e);
    r->neg = neg && !big_is_zero(r);
    return r;
}
/* int64 的溢出安全加法/减法/乘法：溢出就升成大整数 */
static Val rt_int_add2(long long a, long long b) {
    if (!((b > 0 && a > 9223372036854775807LL - b) || (b < 0 && a < (-9223372036854775807LL - 1) - b)))
        return v_int(a + b);
    return v_big(big_add(big_from_ll(a), big_from_ll(b)));
}
static Val rt_int_sub2(long long a, long long b) {
    if (!((b < 0 && a > 9223372036854775807LL + b) || (b > 0 && a < (-9223372036854775807LL - 1) + b)))
        return v_int(a - b);
    return v_big(big_sub(big_from_ll(a), big_from_ll(b)));
}
static Val rt_int_mul2(long long a, long long b) {
    long long r;
    if (a == 0 || b == 0) return v_int(0);
    if ((a == -1 && b == (-9223372036854775807LL - 1)) || (b == -1 && a == (-9223372036854775807LL - 1)))
        return v_big(big_mul(big_from_ll(a), big_from_ll(b)));
    r = a * b;
    /* gcc 会依据「有符号溢出是 UB」把 r / b != a 直接折叠成假，溢出就检不出来。
       改成无符号回乘：模 2^64 的乘积再除回去不等于原数，才是真溢出。 */
    if ((unsigned long long)r / (unsigned long long)b != (unsigned long long)a)
        return v_big(big_mul(big_from_ll(a), big_from_ll(b)));
    return v_int(r);
}
static Big *big_of_val(Val v) {
    if (v.t == V_BIG) return v.bg;
    if (v.t == V_BOOL) return big_from_ll(v.i ? 1 : 0);
    if (v.t == V_INT) return big_from_ll(v.i);
    return big_from_ll(rt_int(v));
}
static Val rt_big_binop(Val a, Val b, char op) {
    Big *x, *y;
    if (a.t == V_FLOAT || b.t == V_FLOAT) {
        double da = rt_num(a), db = rt_num(b);
        if (op == '+') return v_float(da + db);
        if (op == '-') return v_float(da - db);
        if (op == '*') return v_float(da * db);
        if (op == '%') { if (db == 0) rt_throw("ZeroDivisionError", "integer division or modulo by zero"); return v_float(rt_fmod_py(da, db)); }
        rt_abort("大整数不支持这个运算符");
    }
    x = big_of_val(a);
    y = big_of_val(b);
    if (op == '+') return v_big(big_add(x, y));
    if (op == '-') return v_big(big_sub(x, y));
    if (op == '*') return v_big(big_mul(x, y));
    if (op == '%') return v_big(big_mod(x, y));
    rt_abort("大整数不支持这个运算符");
    return v_int(0);
}
static int rt_big_cmp_int(Val a, Val b) {
    if (a.t == V_FLOAT || b.t == V_FLOAT) {
        double da = rt_num(a), db = rt_num(b);
        return da < db ? -1 : (da > db ? 1 : 0);
    }
    return big_cmp(big_of_val(a), big_of_val(b));
}
static int rt_isnum(Val v) { return v.t == V_INT || v.t == V_FLOAT || v.t == V_BOOL; }
static double rt_num(Val v) {
    if (v.t == V_INT) return (double)v.i;
    if (v.t == V_FLOAT) return v.f;
    if (v.t == V_BOOL) return (double)v.i;
    if (v.t == V_BIG) return big_double(v.bg);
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
    if (v.t == V_BIG) return big_ll(v.bg);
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
    if (v.t == V_BIG) {
        char *bs = big_str(v.bg);
        snprintf(buf, n, "%s", bs);
        free(bs);
        return;
    }
    if (v.t == V_FLOAT) {
        rt_fmt_double(v.f, buf, n);
    } else {
        snprintf(buf, n, "%lld", v.i);
    }
}

/* 嵌套容器里的字符串需要 repr（带引号），顶层 print 仍用 tostr */
static Val rt_repr(Val v);

/* 5.30：CPython 句柄的打印交给生态桥自己（能连上就让 CPython 做 repr） */
static Val rt_py_tostr_val(Val v);

static Val rt_tostr(Val v) {
    char buf[80];    switch (v.t) {
        case V_NULL: return v_str("nil");
        case V_INT: snprintf(buf, sizeof(buf), "%lld", v.i); return v_str(buf);
        case V_BIG: { char *bs = big_str(v.bg); Val r = v_str(bs); free(bs); return r; }
        case V_FLOAT: rt_fmt_num(v, buf, sizeof(buf)); return v_str(buf);
        case V_STR: return v_str(v.s ? v.s : "");
        case V_BOOL: return v_str(v.i ? "True" : "False");
        case V_FUNC: return v_str(v.fn && v.fn->name ? v.fn->name : "<函数>");        case V_PY: return rt_py_tostr_val(v);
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
    /* bool 是独立类型（true == 1 判 False），不参与算术：要当 0/1 用写 int(x)。
     * 与原生 VM 侧同一条口径：true + 1 两边都必须报 E1002，而不是悄悄得 2。 */
    if (a.t == V_BOOL || b.t == V_BOOL)
        rt_abort("TypeError: bool 是独立类型，不参与算术（true/false 不是 1/0；要当 0/1 用请写 int(x)）");
    /* 5.17.13：整数直判（最常见的加法），跳过对象/数组/字符串三组分支 */
    if (a.t == V_BIG || b.t == V_BIG) return rt_big_binop(a, b, '+');
    if (a.t == V_INT && b.t == V_INT) return rt_int_add2(a.i, b.i);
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
    return rt_int_add2(rt_int(a), rt_int(b));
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
        /* v5.20：扩容差额必须记账。realloc 不经 malloc 宏，以前这段是记账黑洞：
           200 万个整数的数组（约 32MB）在 g_rt_bytes 里几乎为 0，--max-mem 永远不触发。 */
        long long ncap = a->cap * 2;
        a->items = (Val *)realloc(a->items, sizeof(Val) * (size_t)ncap);
        if (!a->items) rt_abort("内存不足");
        rt_note_alloc((long long)(sizeof(Val) * (size_t)(ncap - a->cap)));
        a->cap = ncap;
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
/* copy(x)：浅拷贝。容器换一层新的，元素/键值仍是原来那些引用（与 VM 侧同一口径）；
   字符串按值（本来就不可变，看不出来），其它值原样返回。 */
static Val rt_copy(Val v) {
    if (v.t == V_ARR && v.a) {
        Val r = v_arr();
        r.a = arr_new(v.a->n);
        for (long long k = 0; k < v.a->n; k++) arr_push(r.a, v.a->items[k]);
        return r;
    }
    if (v.t == V_DICT && v.a) {
        Val r = v_dict();
        r.a = arr_new(v.a->n);
        for (long long k = 0; k < v.a->n; k++) arr_push(r.a, v.a->items[k]);
        return r;
    }
    if (v.t == V_STR && v.s) return v_str(v.s);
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
static Val rt_arr_rest(Val *a, long long n, long long k) {
    /* 5.34：方法内 *args —— args 是 Val* 缓冲，从第 k 个切到 n 个。 */
    Val r = v_arr();
    r.a = arr_new(0);
    if (!a) return r;
    for (long long i = k; i < n; i++) arr_push(r.a, rt_val_dup(a[i]));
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
    /* 5.17.19（语义规范 V2/V7）：存引用，不复制、不释放旧值。
       以前这里是"dup 一份再 free 旧值"，造成两个后果：
         ① var t = a[i]; a[i] = 别的 → t 悬垂（旧值被就地 free）；
         ② a[i] = 某个数组 → 存进去的是副本，改原数组容器里不跟着变，
            与 rt_arr_get 返回裸指针（引用）合起来就是半引用半值。
       谁负责回收：GC（rt_gc_impl 保守扫 C 栈 + 根表），见 docs/semantics.md V7。 */
    a.a->items[i] = c;
    return c;
}

/* ================= v4.2 字典 =================
   存储：Arr->items 成对排列，n 为元素个数（2 倍键值对数）。
   键比较：数字（含 bool）按数值，字符串按内容，其余按类型 + 指针。 */
static int rt_key_eq(Val a, Val b) {
    /* 5.22：bool 不是数值类型。true == 1 必须是 False（与 VM 一致：bool 有自己的
       tag，imp_v_is_number 不含它）。以前 rt_isnum 把 V_BOOL 也算数值，
       于是 true == 1 得 True、字典里 1 与 true 当同一个键。 */
    if (a.t == V_BOOL || b.t == V_BOOL)
        return (a.t == V_BOOL && b.t == V_BOOL) ? ((a.i != 0) == (b.i != 0)) : 0;
    if (rt_isnum(a) && rt_isnum(b)) return rt_num_eq_exact(a, b);
    /* 5.27：大整数与 int/big 做键比较要走数值，不能按指针比 */
    if (a.t == V_BIG || b.t == V_BIG) return rt_big_cmp_int(a, b) == 0;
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
            /* 5.17.19（语义规范 V2/V7）：存引用，不复制、不释放旧值。
               旧写法 dup + free 是 bst 崩掉的根因：
                 var t = x.get("r")   → t 与槽里同一份
                 x.set("r", y)        → 旧值被 free，t 变悬垂
                 y.set("l", t)        → 对已释放内存深拷贝，读出碎片
               以及 AVL 旋转写出共享图（keys_of 出现重复节点）。
               回收交给 GC，见 docs/semantics.md。 */
            d.a->items[i + 1] = v;
            return v;
        }
    }
    /* 键仍然 dup（键要独立稳定，且字符串 dup 本来就是同指针、数组键罕见）；
       值存引用。 */
    arr_push(d.a, rt_val_dup(k));
    arr_push(d.a, v);
    return v;
}
static Val rt_dict_get(Val d, Val k) {
    if (d.t != V_DICT || !d.a) rt_throw("TypeError", "下标访问需要字典");
    for (long long i = 0; i + 1 < d.a->n; i += 2)
        if (rt_key_eq(d.a->items[i], k)) return d.a->items[i + 1];
    rt_throw("KeyError", "字典键不存在");
    return v_null();
}
/* 5.18.18：补 dict.remove。lib/std/lru 与 lib/std/state 都在用它，
   以前落到「字典无此方法」，两个模块的 demo 一跑就死。
   删不存在的键静默返回。这里只做截断、不逐个 free —— 被摘掉的槽可能仍被某个
   C 局部变量持有（var t = d.get(k); d.remove(k)），就地 free 会变成悬垂指针；
   那些值随字典整体回收，或进程退出回收。 */
static Val rt_dict_remove(Val d, Val k) {
    long long i, j = 0;
    if (d.t != V_DICT || !d.a) rt_throw("TypeError", "dict.remove 需要字典");
    for (i = 0; i + 1 < d.a->n; i += 2) {
        if (rt_key_eq(d.a->items[i], k)) continue;
        if (j != i) {
            d.a->items[j] = d.a->items[i];
            d.a->items[j + 1] = d.a->items[i + 1];
        }
        j += 2;
    }
    d.a->n = j;
    return d;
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
/* 2026-12-19：字典的运行时一直都在（V_DICT + set/get/has/keys/values/items/remove
   全齐），唯独缺一个能从 Impor 里造出空字典的门——`dict()` 以前直接落 E1099，
   于是"字典不存在"成了纸上事实。这里补门：dict() 空字典，dict(k, v, k, v, ...)
   依次装入。存引用、键独立，语义与 rt_dict_set 一致。 */
static Val rt_dict_from_args(Val *a, long long n) {
    Val r = rt_dict_new();
    if (n == 0) return r;
    if (n % 2 != 0) rt_throw("TypeError", "dict(...) 需要成对的键值参数，例如 dict(\"a\", 1)");
    for (long long i = 0; i + 1 < n; i += 2) rt_dict_set(r, a[i], a[i + 1]);
    return r;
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
        /* 5.17.19（V7）：不 free 旧字段值 —— 它可能正被别的变量/参数引用。
           也不 dup：对象字段同样是引用语义，改原值字段跟着变。 */
        o->fs[k].v = v;
        return v;
    }
    if (o->n >= o->cap) {
        long long ncap = o->cap * 2;   /* v5.20：同 arr_push，差额记账 */
        o->fs = (Field *)realloc(o->fs, sizeof(Field) * (size_t)ncap);
        if (!o->fs) rt_abort("内存不足");
        rt_note_alloc((long long)(sizeof(Field) * (size_t)(ncap - o->cap)));
        o->cap = ncap;
    }
    o->fs[o->n].name = strdup(name);
    o->fs[o->n].v = v;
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
static int mod_find(Mod *m, const char *name, Val *out) {    if (!m || m->attrs.t != V_DICT || !m->attrs.a) return 0;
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
    if (!o) rt_abort("空对象调用方法");
    int cid = o->cls_id;
    while (cid >= 0) {
        const Method *ms = cls_methods(cid);
        for (const Method *m = ms; m && m->name; m++)
            if (strcmp(m->name, name) == 0) {
                Val r;
                rt_trace_push(m->name, 0);
                /* 5.21：实参先补齐到 16 槽再进方法体。方法拿不到实参数，序言里要按
                   rt_argc 填默认值；顺带把「读缺省尾参 = 越界读栈」这个老问题一起消掉。 */
                if (n <= 16) {
                    Val mab[16];
                    int mi;
                    for (mi = 0; mi < 16; mi++) mab[mi] = (mi < n) ? args[mi] : v_null();
                    rt_argc = n;
                    r = m->fn(o, mab);
                } else {
                    rt_argc = n;
                    r = m->fn(o, args);
                }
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
            /* v5.18.17：模块导出表里的类写成 rt_cls_ref 造的 V_MODULE，
               m.Foo(...) 要先放行到 rt_call，再由那边识别 "@cls:" 前缀转 rt_new。 */
            if (fn.t == V_FUNC || fn.t == V_MODULE) return rt_call(fn, args, n);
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
        /* 5.18.18：补 set。lib/std 里 graph / game / table 全写成 d.set(k, v)，
           以前这里直接落到「字典无此方法」，模块一跑就死；而 d[k] = v 一直是好的。
           两种写法等价，补上这一个就不必把几个模块的几十处都改掉。 */
        if (strcmp(m, "set") == 0) {
            if (n < 2) rt_throw("TypeError", "dict.set 需要 2 个参数");
            rt_dict_set(self, args[0], args[1]);
            return self;
        }
        /* 5.18.18：lib/std/lru、lib/std/state 全用 d.remove(k)，以前报
           「字典无此方法」。原生核心本来就有 M_D_REMOVE，这里补齐。 */
        if (strcmp(m, "remove") == 0 || strcmp(m, "pop") == 0) {
            if (n < 1) rt_throw("TypeError", "dict.remove 需要 1 个参数");
            return rt_dict_remove(self, args[0]);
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
        /* v5.18.17：补 get / set。原生核心（imp.exe）早就有这两个方法，
           自举后端一直没有，导致 lib/std 里 77 处 list.get() 在自举侧
           一跑到就抛 "数组无此方法"。语义严格对齐原生核心：
           负索引从尾部数；get 越界返回 nil；set 越界静默忽略。 */
        if (strcmp(m, "get") == 0) {
            long long i3;
            if (n < 1) rt_throw("TypeError", "get 需要 1 个参数");
            i3 = rt_int(args[0]);
            if (i3 < 0) i3 += self.a->n;
            if (i3 < 0 || i3 >= self.a->n) return v_null();
            return rt_val_dup(self.a->items[i3]);
        }
        if (strcmp(m, "set") == 0) {
            long long i3;
            if (n < 2) rt_throw("TypeError", "set 需要 2 个参数");
            i3 = rt_int(args[0]);
            if (i3 < 0) i3 += self.a->n;
            if (i3 < 0 || i3 >= self.a->n) return v_null();
            self.a->items[i3] = rt_val_dup(args[1]);
            return v_null();
        }
        rt_throw("AttributeError", "数组无此方法");
        return v_null();
    }
    rt_throw("AttributeError", "该类型不支持方法调用");
    return v_null();
}
static Val rt_supercall(Obj *o, const char *from_cls, const char *name, Val *args, int n) {
    if (!o) rt_abort("空对象 super");
    int cid = from_cls ? cls_id_of(from_cls) : -1;
    if (cid >= 0 && g_cls_tab[cid]->base)
        cid = cls_id_of(g_cls_tab[cid]->base);
    else
        cid = -1;
    while (cid >= 0) {
        const Method *ms = cls_methods(cid);
        for (const Method *m = ms; m && m->name; m++)
            if (strcmp(m->name, name) == 0) {
                /* 5.21：super 调用也必须补齐实参并刷新 rt_argc，否则父类方法
                   序言读到的是外层的旧实参数，会把调用方显式传的值盖成默认值。 */
                if (n <= 16) {
                    Val sab[16];
                    int si;
                    for (si = 0; si < 16; si++) sab[si] = (si < n) ? args[si] : v_null();
                    rt_argc = n;
                    return m->fn(o, sab);
                }
                rt_argc = n;
                return m->fn(o, args);
            }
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
    if (found) {
        /* 5.21：__init__ 的默认值同样靠序言 + rt_argc 落地 */
        if (n <= 16) {
            Val iab[16];
            int ii;
            for (ii = 0; ii < 16; ii++) iab[ii] = (ii < n) ? args[ii] : v_null();
            rt_argc = n;
            found->fn(o, iab);
        } else {
            rt_argc = n;
            found->fn(o, args);
        }
    }
    return v_obj(o);
}

/* v5.18.17：类引用值。
   模块导出表以前只收 def / var，类完全不出现在模块对象上——
   于是 `import mylib` 之后写 mylib.Foo("x") 直接报「模块没有属性 Foo」，
   lib/std 里 lexer / rand / bst / table / vmsim 全都卡在这里。
   现在导出表里一个类写成 rt_cls_ref("类名")：造一个 V_MODULE 值，
   名字带 "@cls:" 前缀当标记；之后 m.Foo(...) 由 rt_call 识别这个标记，
   转成 rt_new("类名", args, n)。 */
static Val rt_cls_ref(Val namev) {
    const char *clsname = (namev.t == V_STR && namev.s) ? namev.s : "";
    Mod *m = (Mod *)malloc(sizeof(Mod));
    size_t bl;
    char *tag;
    if (!m) rt_abort("内存不足");
    bl = strlen(clsname);
    tag = (char *)malloc(bl + 6);
    if (!tag) rt_abort("内存不足");
    memcpy(tag, "@cls:", 5);
    if (bl) memcpy(tag + 5, clsname, bl);
    tag[5 + bl] = '\0';    m->name = tag;
    m->attrs = rt_dict_new();
    rt_mod_reg(m);
    return v_mod(m);
}

/* ---------- 命令行参数（imporc 生成的 main 传入） ---------- */
static int g_argc = 0;
static char **g_argv = NULL;
static char g_exedir[4096] = ".";
static void rt_args_init(int argc, char **argv) {
    /* v5.20：预算开关先摘掉再交给脚本；args() 只看得到真正的脚本参数 */
    argc = rt_bg_parse(argc, argv);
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
/* 列表重复：[1,2] * 3 → [1,2,1,2,1,2]。
   与解释器（imporc_core 的 vm_list_repeat）同一个口径：以前两边都没有这条，
   `[1,2] * 2` 会掉到数字乘法上静默得 0，不报错、退出码还是 0。 */
static Val rt_arr_repeat(Val lv, long long n) {
    Val r = v_arr();
    long long len = lv.a ? lv.a->n : 0, k, i;
    if (n <= 0 || len <= 0) { r.a = arr_new(0); return r; }
    if ((double)len * (double)n > 100000000.0) rt_abort("内存不足：列表重复结果过大");
    r.a = arr_new(len * n);
    for (k = 0; k < n; k++)
        for (i = 0; i < len; i++) arr_push(r.a, lv.a->items[i]);
    return r;
}
static Val rt_sub(Val a, Val b) {
    if (a.t == V_BOOL || b.t == V_BOOL)
        rt_abort("TypeError: bool 是独立类型，不参与算术（true/false 不是 1/0；要当 0/1 用请写 int(x)）");
    /* 5.17.13：整数直判，避开下面的对象/浮点/字符串分支 */
    if (a.t == V_BIG || b.t == V_BIG) return rt_big_binop(a, b, '-');
    if (a.t == V_INT && b.t == V_INT) return rt_int_sub2(a.i, b.i);
    if (a.t == V_OBJ || b.t == V_OBJ) {
        Val r;
        if (rt_obj_binop(a, b, "-", &r)) return r;
    }
    if (a.t == V_FLOAT || b.t == V_FLOAT) return v_float(rt_num(a) - rt_num(b));
    return rt_int_sub2(rt_int(a), rt_int(b));
}
static Val rt_mul(Val a, Val b) {
    if (a.t == V_BOOL || b.t == V_BOOL)
        rt_abort("TypeError: bool 是独立类型，不参与算术（true/false 不是 1/0；要当 0/1 用请写 int(x)）");
    /* 5.17.13：整数直判，跳过对象/字符串/浮点分支 */
    if (a.t == V_BIG || b.t == V_BIG) return rt_big_binop(a, b, '*');
    if (a.t == V_INT && b.t == V_INT) return rt_int_mul2(a.i, b.i);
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
    /* 对齐解释器：列表 * 整数 = 重复；列表 * 浮点报 TypeError */
    if (a.t == V_ARR) {
        if (b.t == V_FLOAT) rt_abort("TypeError: 列表只能与整数相乘");
        return rt_arr_repeat(a, rt_int(b));
    }
    if (b.t == V_ARR) {
        if (a.t == V_FLOAT) rt_abort("TypeError: 列表只能与整数相乘");
        return rt_arr_repeat(b, rt_int(a));
    }
    if (a.t == V_FLOAT || b.t == V_FLOAT) return v_float(rt_num(a) * rt_num(b));
    return rt_int_mul2(rt_int(a), rt_int(b));
}
static Val rt_div(Val a, Val b) {
    if (a.t == V_BOOL || b.t == V_BOOL)
        rt_abort("TypeError: bool 是独立类型，不参与算术（true/false 不是 1/0；要当 0/1 用请写 int(x)）");
    double d = rt_num(b);
    if (d == 0) rt_throw("ZeroDivisionError", "division by zero");
    return v_float(rt_num(a) / d);
}
static Val rt_mod(Val a, Val b) {
    if (a.t == V_BOOL || b.t == V_BOOL)
        rt_abort("TypeError: bool 是独立类型，不参与算术（true/false 不是 1/0；要当 0/1 用请写 int(x)）");
    if (a.t == V_FLOAT || b.t == V_FLOAT) {
        double d = rt_num(b);
        if (d == 0) rt_throw("ZeroDivisionError", "integer division or modulo by zero");
        return v_float(rt_fmod_py(rt_num(a), d));
    }
    if (a.t == V_BIG || b.t == V_BIG) return rt_big_binop(a, b, '%');
    long long d = rt_int(b);
    if (d == 0) rt_throw("ZeroDivisionError", "integer modulo by zero");
    long long r = rt_int(a) % d;
    if (r != 0 && ((r < 0) != (d < 0))) r += d;  /* Python 取正模语义 */
    return v_int(r);
}
static Val rt_neg(Val a) {
    if (a.t == V_BOOL)
        rt_abort("TypeError: bool 是独立类型，不参与算术（true/false 不是 1/0；要当 0/1 用请写 int(x)）");
    if (a.t == V_FLOAT) return v_float(-a.f);
    if (a.t == V_BIG) return v_big(big_negv(a.bg));
    if (rt_int(a) == LLONG_MIN) return v_big(big_negv(big_from_ll(rt_int(a))));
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
    /* bool 只和自己比：true < false 在语言层没有意义，bool 与数字更不能比。
     * 与原生 VM 对齐（那边一律 E1099「类型不可比较：bool 与 int」）。 */
    if (a.t == V_BOOL || b.t == V_BOOL) return -2;
    /* -2 表示不可比较；-1/0/1 为比较结果 */
    if (a.t == V_BIG || b.t == V_BIG) return rt_big_cmp_int(a, b);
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
    /* 5.22：bool 不参与数值比较，见 rt_key_eq 的说明 */
    if (a.t == V_BOOL || b.t == V_BOOL)
        return (a.t == V_BOOL && b.t == V_BOOL) ? ((a.i != 0) == (b.i != 0)) : 0;
    if (rt_isnum(a) && rt_isnum(b)) return rt_num_eq_exact(a, b);
    if (a.t == V_BIG || b.t == V_BIG) return rt_big_cmp_int(a, b) == 0;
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
    if (a.t == V_BIG || b.t == V_BIG) {
        int bc = rt_big_cmp_int(a, b);
        if (!strcmp(op, "==")) return v_bool(bc == 0);
        if (!strcmp(op, "!=")) return v_bool(bc != 0);
        if (!strcmp(op, "<")) return v_bool(bc < 0);
        if (!strcmp(op, ">")) return v_bool(bc > 0);
        if (!strcmp(op, "<=")) return v_bool(bc <= 0);
        if (!strcmp(op, ">=")) return v_bool(bc >= 0);
    }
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
        if (a.t == V_BOOL || b.t == V_BOOL)
            return v_bool((a.t == V_BOOL && b.t == V_BOOL) ? (a.i == b.i) : 0);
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
/* 5.28：把三个最热的「返回 Val」的运行时函数改成内联宏。
   实测（fib(27) 消融，同一份生成代码只改这一处）：
     原样 67.8ms → 去掉 rt_cmp+rt_truth 的调用 28.6ms。
   一个 rt_cmp(a,b,"<") 要走 strcmp 认运算符 + 类型分派 + 16 字节结构体返回，
   在 tcc 下约 40ns；而整数比较本身是 1 条 cpu 指令。
   宏里只对整数做原地比较，其它类型一律回落真函数（rt_cmp_fn / rt_truth 本体）。 */

/* 编译器发的是 rt_cmp(a, b, "op") 三参形式，且后续改写器靠这段文本做条件化简，
   所以名字和参数形式都不能动，只能在宏里把整数路径提速。 */
#define rt_cmp(A, B, OP) ({ Val _ca = (A), _cb = (B); Val _cr; \
    if (_ca.t == V_INT && _cb.t == V_INT) { \
        const char *_op = (OP); int _r; \
        if (_op[1] == 0) { \
            switch (_op[0]) { case '<': _r = _ca.i < _cb.i; break; case '>': _r = _ca.i > _cb.i; break; case '=': _r = _ca.i == _cb.i; break; default: _r = 0; } \
        } else if (_op[1] == '=') { \
            switch (_op[0]) { case '<': _r = _ca.i <= _cb.i; break; case '>': _r = _ca.i >= _cb.i; break; case '=': _r = _ca.i == _cb.i; break; case '!': _r = _ca.i != _cb.i; break; default: _r = 0; } \
        } else _r = 0; \
        _cr.t = V_BOOL; _cr.i = _r; \
    } else _cr = rt_cmp_fn(_ca, _cb, (OP)); \
    _cr; })

/* rt_truth 同理：真值判断就是几个字段读取，没必要一次函数调用。 */
#define rt_truth(V) ({ Val _tv = (V); int _tb; \
    switch (_tv.t) { \
        case V_NULL: _tb = 0; break; \
        case V_INT: _tb = _tv.i != 0; break; \
        case V_FLOAT: _tb = _tv.f != 0.0; break; \
        case V_STR: _tb = _tv.s != NULL && _tv.s[0] != '\0'; break; \
        case V_BOOL: _tb = _tv.i != 0; break; \
        case V_ARR: _tb = _tv.a != NULL && _tv.a->n > 0; break; \
        case V_OBJ: _tb = _tv.o != NULL; break; \
        case V_DICT: _tb = _tv.a != NULL && _tv.a->n > 0; break; \
        case V_FUNC: _tb = _tv.fn != NULL; break; \
        case V_MODULE: _tb = _tv.o != NULL; break; \
        case V_BIG: _tb = !big_is_zero(_tv.bg); break; \
        case V_PY: _tb = _tv.a != NULL; break; \
        default: _tb = 0; break; \
    } _tb; })

/* 编译器给每个整数字面量都发一次 v_int(2) 这种调用，一次 16 字节返回；
   fib(27) 里有 60 多万次。改成宏后是两条赋值。 */
#define v_int(X) ({ Val _vi; _vi.t = V_INT; _vi.i = (long long)(X); _vi; })
#define v_bool(X) ({ Val _vb; _vb.t = V_BOOL; _vb.i = (X) ? 1 : 0; _vb; })
/* 5.28：运算符宏改成「整数路径零函数调用」。
   tcc 不做内联：原来的 rt_int_add2 / v_bool / rt_cmp_fn 每个都是真实函数调用，
   且返回 16 字节 Val（隐藏返回指针 + 内存拷贝），单次 10~20ns。
   fib(27) 有 63 万次调用、每帧 4~5 个运算，光这些 helper 就吃掉 30ms 以上。
   这里把整数分支直接内联成赋值，只有溢出 / 浮点 / 字符串 / 类型错误才落回 *_fn。 */
/* 乘法溢出检测：有符号乘法溢出是 UB，gcc 会据此把 a*b/b!=a 折叠成假，
   所以这里在无符号域里回乘。做成函数而不是宏，纯粹是为了不再数括号。 */
static int mi_mul_ovf(long long x, long long y) {
    if (x == 0 || y == 0) return 0;
    return (unsigned long long)((unsigned long long)x * (unsigned long long)y) / (unsigned long long)y != (unsigned long long)x;
}

#define MI_VINT(x) ({ Val _mq; _mq.t = V_INT; _mq.i = (x); _mq; })
#define MI_VBOOL(b) ({ Val _mq; _mq.t = V_BOOL; _mq.i = (b) ? 1 : 0; _mq; })
#define MI_ADD_OVF(x, y) ((y) > 0 ? ((x) > 9223372036854775807LL - (y)) : ((y) < 0 ? ((x) < (-9223372036854775807LL - 1) - (y)) : 0))
#define MI_SUB_OVF(x, y) ((y) < 0 ? ((x) > 9223372036854775807LL + (y)) : ((y) > 0 ? ((x) < (-9223372036854775807LL - 1) + (y)) : 0))
#define rt_add(A, B) ({ Val _ra = (A), _rb = (B); Val _rr; \
    if (_ra.t == V_INT && _rb.t == V_INT) { long long _x = _ra.i, _y = _rb.i; \
        if (!MI_ADD_OVF(_x, _y)) { _rr.t = V_INT; _rr.i = _x + _y; } else _rr = rt_int_add2(_x, _y); } \
    else _rr = rt_add_fn(_ra, _rb); _rr; })
#define rt_sub(A, B) ({ Val _ra = (A), _rb = (B); Val _rr; \
    if (_ra.t == V_INT && _rb.t == V_INT) { long long _x = _ra.i, _y = _rb.i; \
        if (!MI_SUB_OVF(_x, _y)) { _rr.t = V_INT; _rr.i = _x - _y; } else _rr = rt_int_sub2(_x, _y); } \
    else _rr = rt_sub_fn(_ra, _rb); _rr; })
#define rt_mul(A, B) ({ Val _ra = (A), _rb = (B); Val _rr; \
    if (_ra.t == V_INT && _rb.t == V_INT) { long long _x = _ra.i, _y = _rb.i; \
        if (!mi_mul_ovf(_x, _y)) { _rr.t = V_INT; _rr.i = _x * _y; } else _rr = rt_int_mul2(_x, _y); } \
    else _rr = rt_mul_fn(_ra, _rb); _rr; })

/* 5.18.1：给编译器直接发出的 RT_ADD / RT_CMP_* 等大写名字补定义。
   必须放在 rt_add_fn/rt_sub_fn/rt_mul_fn 之后，且回退时用 *_fn 别名 ——
   否则宏体里的 rt_add(...) 会被上面的 rt_add 宏再次展开，变成自引用初始化。 */
#define RT_ADD(A, B) rt_add(A, B)
#define RT_SUB(A, B) rt_sub(A, B)
#define RT_MUL(A, B) rt_mul(A, B)
#define RT_CMP_LT(A, B) ({ Val _ra = (A), _rb = (B); Val _rr; \
    if (_ra.t == V_INT && _rb.t == V_INT) { _rr.t = V_BOOL; _rr.i = _ra.i < _rb.i; } \
    else _rr = rt_cmp_fn(_ra, _rb, "<"); _rr; })
#define RT_CMP_LE(A, B) ({ Val _ra = (A), _rb = (B); Val _rr; \
    if (_ra.t == V_INT && _rb.t == V_INT) { _rr.t = V_BOOL; _rr.i = _ra.i <= _rb.i; } \
    else _rr = rt_cmp_fn(_ra, _rb, "<="); _rr; })
#define RT_CMP_GT(A, B) ({ Val _ra = (A), _rb = (B); Val _rr; \
    if (_ra.t == V_INT && _rb.t == V_INT) { _rr.t = V_BOOL; _rr.i = _ra.i > _rb.i; } \
    else _rr = rt_cmp_fn(_ra, _rb, ">"); _rr; })
#define RT_CMP_GE(A, B) ({ Val _ra = (A), _rb = (B); Val _rr; \
    if (_ra.t == V_INT && _rb.t == V_INT) { _rr.t = V_BOOL; _rr.i = _ra.i >= _rb.i; } \
    else _rr = rt_cmp_fn(_ra, _rb, ">="); _rr; })
#define RT_CMP_EQ(A, B) ({ Val _ra = (A), _rb = (B); Val _rr; \
    if (_ra.t == V_INT && _rb.t == V_INT) { _rr.t = V_BOOL; _rr.i = _ra.i == _rb.i; } \
    else _rr = rt_cmp_fn(_ra, _rb, "=="); _rr; })
#define RT_CMP_NE(A, B) ({ Val _ra = (A), _rb = (B); Val _rr; \
    if (_ra.t == V_INT && _rb.t == V_INT) { _rr.t = V_BOOL; _rr.i = _ra.i != _rb.i; } \
    else _rr = rt_cmp_fn(_ra, _rb, "!="); _rr; })

/* ---------- 打印 ---------- */
static void rt_pstr(const char *s) { rt_bg_out((long long)strlen(s ? s : "")); printf("%s", s ? s : ""); fflush(stdout); }
static void rt_print_val(Val v) { Val s = rt_tostr(v); rt_bg_out((long long)strlen(s.s ? s.s : "")); printf("%s", s.s); fflush(stdout); }
static void rt_print_nl(void) { rt_bg_out(1); printf("\n"); fflush(stdout); }
/* 5.17.12: write(x) -- 原样写出，不加分隔符也不加换行。
   给 LSP / DAP 这类要按字节控制 stdout 的程序用（Content-Length 头不能多一个 \n）。 */
static void rt_write_val(Val v) { Val s = rt_tostr(v); rt_bg_out((long long)strlen(s.s ? s.s : "")); printf("%s", s.s); fflush(stdout); }
static void rt_print_sep(void) { rt_bg_out(1); printf(" "); fflush(stdout); }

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
    /* 5.19：契约 E1005——字符串里没有数是 ValueError，不是静默 0。
       以前 num("abc") 给 0，调用方拿着 0 继续算，错得更远。 */
    if (rt_isnum(v)) return v;
    if (v.t == V_BIG) return v;   /* 5.27：大整数本身就是数字 */
    if (v.t == V_BOOL) return v_int(v.i ? 1 : 0);
    if (v.t == V_STR && v.s) {
        /* 5.27：纯十进制长数字串直接升大整数，别被 atoll 截成 int64 */
        const char *q = v.s, *d0;
        int nd = 0, isint = 1;
        while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
        d0 = (*q == '+' || *q == '-') ? q + 1 : q;
        q = d0;
        while (isdigit((unsigned char)*q)) { q++; nd++; }
        while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
        if (*q) isint = 0;
        if (nd > 18 && isint) {
            char *buf = (char *)malloc((size_t)nd + 2);
            int bi = 0;
            if (!buf) rt_abort("内存不足");
            if (d0 > v.s && d0[-1] == '-') buf[bi++] = '-';
            memcpy(buf + bi, d0, (size_t)nd);
            buf[bi + nd] = '\0';
            {
                Val rr = rt_big_of_str(buf);
                free(buf);
                return rr;
            }
        }
    }
    if (v.t != V_STR) {
        rt_throw("ValueError", "只能把数字或数字字符串转成数字");
        return v_null();
    }
    {
        const char *s = v.s ? v.s : "";
        const char *e = NULL;
        double d;
        while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
        if (!*s) {
            rt_throw("ValueError", "空字符串里没有数字");
            return v_null();
        }
        d = strtod(s, (char **)&e);
        if (e == s) {
            rt_throw("ValueError", "字符串不是合法数字（num/to_num）");
            return v_null();
        }
        while (*e == ' ' || *e == '\t' || *e == '\n' || *e == '\r') e++;
        if (*e) {
            rt_throw("ValueError", "字符串不是合法数字（num/to_num）");
            return v_null();
        }
        if (strchr(s, '.') || strchr(s, 'e') || strchr(s, 'E')) return v_float(d);
        if (d >= 9223372036854775807.0 || d <= -9223372036854775808.0) return v_big(big_from_double(d));
        return v_int(atoll(s));
    }
}
static Val rt_to_int(Val v) {
    /* 5.19：同 E1005——int("x") 是 ValueError，不是 0。 */
    if (v.t == V_INT) return v;
    if (v.t == V_BIG) return v;   /* 5.27：codegen 是 int(x)=rt_to_int(rt_to_num(x))，大整数要原样过 */
    if (v.t == V_FLOAT) {
        if (v.f >= 9223372036854775807.0 || v.f <= -9223372036854775808.0)
            return v_big(big_from_double(v.f));
        return v_int((long long)v.f);
    }
    if (v.t == V_BOOL) return v_int(v.i ? 1 : 0);
    if (v.t == V_STR) {
        const char *s = v.s ? v.s : "";
        const char *e = NULL;
        long long iv;
        while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
        if (!*s) {
            rt_throw("ValueError", "空字符串里没有数字");
            return v_null();
        }
        iv = atoll(s);
        e = s;
        if (*e == '+' || *e == '-') e++;
        if (!isdigit((unsigned char)*e)) {
            rt_throw("ValueError", "字符串不是合法整数（int）");
            return v_null();
        }
        while (isdigit((unsigned char)*e)) e++;
        while (*e == ' ' || *e == '\t' || *e == '\n' || *e == '\r') e++;
        if (*e) {
            rt_throw("ValueError", "字符串不是合法整数（int）");
            return v_null();
        }
        /* 5.27：超过 18 位数字的串走大整数，int("999…9") 不再截成 int64 */
        {
            const char *q = v.s ? v.s : "";
            const char *d0;
            int nd = 0;
            while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
            d0 = (*q == '+' || *q == '-') ? q + 1 : q;
            q = d0;
            while (isdigit((unsigned char)*q)) { q++; nd++; }
            if (nd > 18) {
                char *buf = (char *)malloc((size_t)nd + 2);
                int bi = 0;
                if (!buf) rt_abort("内存不足");
                if (d0 > (v.s ? v.s : "") && d0[-1] == '-') buf[bi++] = '-';
                memcpy(buf + bi, d0, (size_t)nd);
                buf[bi + nd] = '\0';
                {
                    Val rr = rt_big_of_str(buf);
                    free(buf);
                    return rr;
                }
            }
        }
        return v_int(iv);
    }
    rt_throw("ValueError", "只能把数字或数字字符串转成整数");
    return v_null();
}
static Val rt_type(Val v) {
    switch (v.t) {
        case V_NULL: return v_str("nil");
        case V_INT: return v_str("int");
        case V_BIG: return v_str("int");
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
/* strbytes(s)：整串的 UTF-8 字节，按顺序给成整数列表。
   strbyte 取的是第 i 个码位的首字节，跨不过多字节字符：
   "中文" 只有 2 个码位却有 6 个字节，摘要类算法必须走这里。 */
static Val rt_strbytes(Val v) {
    const char *s = rt_str_of(v);
    size_t n, i;
    Val r;
    if (!s) return v_arr();
    n = strlen(s);
    r = v_arr(); r.a = arr_new(n ? (long)n : 8);
    for (i = 0; i < n; i++) arr_push(r.a, v_int((long long)(unsigned char)s[i]));
    return r;
}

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
    /* 四舍五入，正好 .5 一律进位（与解释器一致）：round(2.5)=3、round(-2.5)=-2 */
    return v_int((long long)floor(x + 0.5));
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
    if (v.t == V_BIG) return v.bg->neg ? v_big(big_negv(v.bg)) : v;
    return v_int(v.i < 0 ? -v.i : v.i);
}
static Val rt_idiv(Val a, Val b) {
    long long x = rt_int(a), y = rt_int(b);
    if (a.t == V_BIG || b.t == V_BIG) {
        Big *q, *r;
        if (big_is_zero(big_of_val(b))) rt_throw("ZeroDivisionError", "division by zero");
        big_divmod(big_of_val(a), big_of_val(b), &q, &r);
        if (!big_is_zero(r) && (r->neg != big_of_val(b)->neg)) q = big_sub(q, big_from_ll(1));
        return v_big(q);
    }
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
/* v5.17.1：文件类报错必须说清「哪个文件、相对哪个目录、为什么」。
   原先只有一句「fileread: 无法打开文件」，把四种完全不同的故障
   ——文件不存在 / 相对路径算错 / 是个目录 / 没权限——压成同一行，
   使用者无法自助定位。imporc 自身就靠相对路径读 impor\c_runtime.c，
   被搬到仓库外只会吐这一句，连它想读什么都问不出来。 */
static char _rt_fio_msg[4600];
static void rt_fio_cwd(char *out, size_t cap) {
    out[0] = '\0';
#ifdef _WIN32
    {
        wchar_t w[2048];
        if (_wgetcwd(w, sizeof(w) / sizeof(w[0]))) {
            if (WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL) <= 0)
                out[0] = '\0';
        }
    }
#else
    if (!getcwd(out, cap)) out[0] = '\0';
#endif
}
static const char *rt_fio_why(int e) {
    switch (e) {
        case ENOENT: return "文件或目录不存在";
        case EACCES: return "没有权限，或被别的程序占用";
        case EISDIR: return "这是个目录，不是文件";
        case EMFILE: return "打开的文件过多";
        case ENOSPC: return "磁盘空间不足";
        case EINVAL: return "路径含非法字符";
        case EROFS:  return "文件系统只读";
        default:     return "未知原因";
    }
}
/* Windows 上 fopen 一个目录返回 EACCES(13)，看上去像"没权限"，
   其实原因是"这是个目录"。errno 分不出来，只能自己查属性。 */
static int rt_fio_is_dir(const char *path) {
#ifdef _WIN32
    wchar_t w[4096];
    DWORD a;
    if (MultiByteToWideChar(CP_UTF8, 0, path, -1, w, (int)(sizeof(w) / sizeof(w[0]))) > 0) {
        a = GetFileAttributesW(w);
        if (a != INVALID_FILE_ATTRIBUTES) return (a & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    return 0;
#else
    struct stat st;
    if (stat(path, &st) == 0) return S_ISDIR(st.st_mode) ? 1 : 0;
    return 0;
#endif
}
/* op 是内建名（fileread），verb 是动作（打开 / 写入） */
static const char *rt_fio_msgf(const char *op, const char *verb, const char *path) {
    int e = errno;
    char cwdbuf[2048];
    int is_abs;
    const char *why;
    if (!path || !path[0]) path = "(空路径)";
    why = rt_fio_is_dir(path) ? "这是个目录，不是文件" : rt_fio_why(e);
    is_abs = (path[0] == '/' || path[0] == '\\') ||
             (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) &&
              path[1] == ':');
    if (is_abs) {
        snprintf(_rt_fio_msg, sizeof(_rt_fio_msg),
                 "%s: 无法%s文件 [路径: %s] [原因: %s, errno=%d]",
                 op, verb, path, why, e);
    } else {
        rt_fio_cwd(cwdbuf, sizeof(cwdbuf));
        snprintf(_rt_fio_msg, sizeof(_rt_fio_msg),
                 "%s: 无法%s文件 [路径: %s] [相对此目录: %s] [原因: %s, errno=%d]",
                 op, verb, path, cwdbuf[0] ? cwdbuf : "(取不到当前目录)",
                 why, e);
    }
    return _rt_fio_msg;
}
static Val rt_fileread(Val path) {
    FILE *fp = rt_fopen_utf8(rt_str_of(path), "rb");
    if (!fp) rt_abort(rt_fio_msgf("fileread", "打开", rt_str_of(path)));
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
/* 把整个文件按字节读进调用方给的原生内存（跟 mem_get8 / mem_set8 配套）。
   为什么必须有它：fileread 返回字符串，而字符串在第一个 0x00 处就断了 ——
   zip、png、任何二进制都读不进来。这一层只做 fread，不经过字符串。
   返回：写入的字节数；-1 = 地址/容量非法、打开失败、或文件比容量大。 */
static Val rt_mem_load_file(Val path, Val addr, Val cap) {
    FILE *fp;
    long n;
    size_t got;
    if (addr.t != V_INT || addr.i == 0) return v_int(-1);
    if (cap.t != V_INT || cap.i <= 0) return v_int(-1);
    fp = rt_fopen_utf8(rt_str_of(path), "rb");
    if (!fp) return v_int(-1);
    fseek(fp, 0, SEEK_END);
    n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (n < 0 || (long long)n > cap.i) { fclose(fp); return v_int(-1); }
    got = fread((void *)(intptr_t)addr.i, 1, (size_t)n, fp);
    fclose(fp);
    return v_int((long long)got);
}
static Val rt_filelines(Val path) {
    Val text = rt_fileread(path);
    Val lines = rt_strlines(text);
    if (text.s) { rt_str_unreg(text.s); free(text.s); }
    return lines;
}
static Val rt_filewrite(Val path, Val content) {
    FILE *fp = rt_fopen_utf8(rt_str_of(path), "wb");
    if (!fp) rt_abort(rt_fio_msgf("filewrite", "写入", rt_str_of(path)));
    Val cs = rt_tostr(content);
    fwrite(cs.s, 1, strlen(cs.s), fp);
    fclose(fp);
    return v_bool(1);
}
static Val rt_fileappend(Val path, Val content) {
    FILE *fp = rt_fopen_utf8(rt_str_of(path), "ab");
    if (!fp) rt_abort(rt_fio_msgf("fileappend", "追加", rt_str_of(path)));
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
    if (!fp) rt_abort(rt_fio_msgf("filewritebytes", "写入", rt_str_of(path)));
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
        case V_BIG: { char *bs = big_str(v.bg); rt_buf_add(b, bs); free(bs); break; }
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
        case V_BIG: { char *bs = big_str(v.bg); rt_buf_add(b, bs); free(bs); break; }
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
static int rt_ffi_load_json(const char *path) {
    static char buf[8192];
    FILE *f = fopen(path, "rb");
    size_t got;
    if (!f) return 0;
    got = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[got] = '\0';
    return got > 0;
}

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
        /* v5.18：前三层没找到就继续上溯到 8 层。test / conformance 会在
           _run_conformance\xxx 这类工作目录里编译用例，清单在仓库根，
           原来 3 层够不到。只读不扩：找到后仍按"文件名出现过"匹配。 */
        if (!buf[0]) {
            char path[512];
            int k;
            for (k = 4; k <= 8 && !buf[0]; k++) {
                int j;
                path[0] = '\0';
                for (j = 0; j < k; j++) strcat(path, "../");
                strcat(path, ".impor/ffi_allow.json");
                if (rt_ffi_load_json(path)) break;
            }
        }
    }
    if (!buf[0] || !base || !*base) return 0;
    return strstr(buf, base) != NULL;
}

/* v5.18：IMPOR_FFI_ALLOW 环境变量（分号/逗号分隔的库文件名）。
   E1099 的文案一直宣称"清单来自 .impor/ffi_allow.json 与 IMPOR_FFI_ALLOW"，
   但此前只实现了前者；宿主进程想临时授权一个库没有任何办法。
   这里补上，语义与清单一致：只按文件名匹配，不做通配。 */
static int rt_ffi_env_allows(const char *base) {
    const char *env = getenv("IMPOR_FFI_ALLOW");
    const char *p;
    if (!env || !*env || !base || !*base) return 0;
    p = env;
    while (*p) {
        char item[256];
        int n = 0;
        while (*p && *p != ';' && *p != ',' && n < 255) item[n++] = *p++;
        item[n] = '\0';
        while (*p == ';' || *p == ',' || *p == ' ') p++;
        if (n > 0 && rt_ffi_ieq(item, base)) return 1;
    }
    return 0;
}
#endif

static int rt_ffi_allowed(const char *path) {
    const char *base = rt_ffi_base(path);
    for (int i = 0; i < g_ffi_allow_n; i++) {
        if (g_ffi_allow[i] && rt_ffi_ieq(base, rt_ffi_base(g_ffi_allow[i])))
            return 1;
    }
#ifndef IMPOR_FFI_ALLOW_BAKED
    if (g_ffi_allow_n == 0 && rt_ffi_env_allows(base)) return 1;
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
    /* v5.23：缓存命中就直接返回。允许清单与 PE 位宽探针只对「首次加载」做一次。
       旧顺序是「先查清单、再 fopen 读 PE 头、最后才查缓存」，等于每次 ffi_call
       都打开一次库文件（winsqlite3.dll 这种 1MB 级 + Defender 扫描 ⇒ 实测 ~3 ms/次），
       是 DB / HTTP 这类高频 FFI 场景的主要瓶颈。 */
    for (int i = 0; i < g_ffi_lib_n; i++) {
        if (g_ffi_libs[i].path && strcmp(g_ffi_libs[i].path, path) == 0)
            return g_ffi_libs[i].handle;
    }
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

/* v5.25：ffi_free / ffi_reset —— 与原生 VM 侧同名同义。
 * 受控缓冲区以前只增不减，长跑（HTTP/图像批处理）会把 128 格用光后直接抛错。
 * ffi_free 尾部补位是 O(1)；ffi_reset 一次性清空并返回释放的块数。 */
static Val rt_ffi_free(Val tok) {
    if (tok.t == V_INT && tok.i != 0) {
        int i;
        for (i = g_ffi_buf_n - 1; i >= 0; i--) {
            if ((long long)(intptr_t)g_ffi_bufs[i].ptr == tok.i) {
                free(g_ffi_bufs[i].ptr);
                g_ffi_buf_n--;
                if (i != g_ffi_buf_n) g_ffi_bufs[i] = g_ffi_bufs[g_ffi_buf_n];
                return v_int(1);
            }
        }
    }
    return v_int(0);
}

static Val rt_ffi_reset(void) {
    int i, n = g_ffi_buf_n;
    for (i = 0; i < n; i++) free(g_ffi_bufs[i].ptr);
    g_ffi_buf_n = 0;
    return v_int(n);
}

static long long rt_off_of(Val v) {
    if (v.t == V_INT) return v.i;    if (v.t == V_FLOAT) return (long long)v.f;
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
    if (n > 8) {
        rt_throw("FFIError", "动态 ffi_call 最多 8 个参数（编译期包装同样到 8 个）");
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
        case 6: rd = ((double (*)(double, double, double, double, double, double))fn)(
                    d[0], d[1], d[2], d[3], d[4], d[5]); break;
        case 7: rd = ((double (*)(double, double, double, double, double, double, double))fn)(
                    d[0], d[1], d[2], d[3], d[4], d[5], d[6]); break;
        default: rd = ((double (*)(double, double, double, double, double, double, double, double))fn)(
                    d[0], d[1], d[2], d[3], d[4], d[5], d[6], d[7]); break;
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
        case 6: DST = ((RETT (*)(long long, long long, long long, long long, long long, long long))fn)( \
                    a[0], a[1], a[2], a[3], a[4], a[5]); break; \
        case 7: DST = ((RETT (*)(long long, long long, long long, long long, long long, long long, long long))fn)( \
                    a[0], a[1], a[2], a[3], a[4], a[5], a[6]); break; \
        default: DST = ((RETT (*)(long long, long long, long long, long long, long long, long long, long long, long long))fn)( \
                    a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]); break; \
        }
        if (rt_ffi_ret_is_wide(rt)) {
            RT_FFI_CALL_N(long long, r)
        } else if (!strcmp(rt, "float") || !strcmp(rt, "double") || !strcmp(rt, "f64")) {
            /* v5.23：整数参数 + 浮点返回值。C 的 double 走 XMM0，必须按 double 原型调用；
               旧实现落到 int 原型再 (double) 强转，读的是 RAX 残留，恒为 0.0
               （sqlite3_column_double 曾因此全部返回 0.0）。 */
            double rd = 0.0;
            RT_FFI_CALL_N(double, rd)
            return v_float(rd);
        } else {
            int ri = 0;
            RT_FFI_CALL_N(int, ri)
            r = (long long)ri;
        }
#undef RT_FFI_CALL_N
        if (!strcmp(rt, "void") || !strcmp(rt, "none") || !strcmp(rt, "null"))
            return v_null();
        if (!strcmp(rt, "bool")) return v_bool((int)r);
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
    if (a.t == V_BIG || b.t == V_BIG) {
        long long e2;
        if (b.t == V_BIG) rt_throw("OverflowError", "大整数的指数太大");
        e2 = rt_int(b);
        if (e2 < 0) {
            if (big_is_zero(big_of_val(a))) rt_throw("DivisionByZero", "0 的负数次幂未定义");
            return v_float(pow(big_double(big_of_val(a)), (double)e2));
        }
        return v_big(big_pow_ll(big_of_val(a), e2));
    }
    long long base = rt_int(a), e = rt_int(b);
    if (e < 0) {
        if (base == 0) rt_throw("DivisionByZero", "0 的负数次幂未定义");
        return v_float(pow((double)base, (double)e));
    }
    {
        Val acc = v_int(1), bs = v_int(base);
        while (e > 0) {
            if (e & 1) acc = rt_mul(acc, bs);
            e >>= 1;
            if (e > 0) bs = rt_mul(bs, bs);
        }
        return acc;
    }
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

/* arrsort(arr[, reverse])：原地排序，返回 none（与解释器、规范一致） */
static Val rt_arrsort_inplace(Val a, Val rev) {
    long long n, k;
    Val *tmp;
    if (a.t != V_ARR || !a.a) rt_abort("arrsort 需要数组");
    n = a.a->n;
    if (n <= 1) return v_null();
    tmp = (Val *)malloc(sizeof(Val) * (size_t)n);
    if (!tmp) rt_abort("内存不足");
    rt_msort(a.a->items, tmp, 0, n);
    free(tmp);
    if (rt_truth(rev)) {
        for (k = 0; k < n / 2; k++) {
            Val t = a.a->items[k];
            a.a->items[k] = a.a->items[n - 1 - k];
            a.a->items[n - 1 - k] = t;
        }
    }
    return v_null();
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
    /* 5.19：原来直接 rt_str_of(v)，非字符串拿到的是 NULL，于是 hash(123) /
     * hash(nil) / hash(true) 全都变成 MD5("") = d41d8cd9…，是静默算错。
     * 改成先 rt_tostr：hash 对任何值都有意义，VM 侧同口径。 */
    Val sv = rt_tostr(v);
    const unsigned char *p = (const unsigned char *)(sv.s ? sv.s : "");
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
    rt_val_free(sv);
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

/* ---------- round(x, n)：两参数形式（2026-12-19 重写，以解释器为准对拍） ----------
   实测解释器（tools/impor_eval.exe）给的答案：
     round(2.567, 2) = 2.57    round(1.005, 2) = 1.0    round(2.675, 2) = 2.68
     round(2.5, 0)   = 3.0     round(2, 2)     = 2.0    round(1234.5678, 3) = 1234.568
   也就是：先按 10^n 放大到十进制位，再 floor(x + 0.5)——正好 .5 一律向上（朝 +∞），
   与单参数 round(2.5)=3、round(-2.5)=-2 同一把尺子；结果**一律是 float**。
   旧实现按 Python 的"二进制真值 + 取偶"算（2.675 → 2.67、2.5 → 2.0、2 → 2 的 int），
   与解释器早已分叉；那版注释里"结果与解释器一致"是过期结论，本次改齐并写清依据。 */
static Val rt_round_nd(Val x, Val n) {
    double v = rt_num(x);
    long long nd = rt_int(n);
    double scale, scaled;
    if (nd > 15) return v_float(v);
    if (nd < -300) return v_float(0.0);
    scale = pow(10.0, (double)nd);
    scaled = v * scale;
    scaled = floor(scaled + 0.5);
    return v_float(scaled / scale);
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
    if (!strcmp(name, "mem_load_file")) { *out = rt_mem_load_file(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1), rt_ex_arg(a, n, 2)); return 1; }
    if (!strcmp(name, "machine_run")) { *out = rt_low_machine_run(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1)); return 1; }
    if (!strcmp(name, "phys_read")) { *out = rt_low_phys_read(rt_ex_arg(a, n, 0), rt_ex_arg(a, n, 1), rt_ex_arg(a, n, 2)); return 1; }
    if (!strcmp(name, "is_admin"))  { *out = rt_low_is_admin(); return 1; }
    if (!strcmp(name, "sys_ssn"))   { *out = v_int(rt_low_ntdll_ssn(rt_str_of(rt_ex_arg(a, n, 0)))); return 1; }
    return 0;
}

/* list() → 空表；list(n) 数字 → n 个 0；list(arr) → 复制一份；list(a, b, …) → 依次装入。
   与解释器 tools/impor_eval.c 的同名内建对齐（2026-12-14，盲测里千问两次都用 list()，
   C 后端此前根本没登记这个名字，直接 E1099 判死）。 */
static Val rt_bi_list(Val *a, int n) {
    Val r = v_arr();
    long long k;
    r.a = arr_new(n > 0 ? n : 4);
    if (n <= 0) return r;
    if (n == 1) {
        Val x = a[0];
        if (x.t == V_ARR && x.a) {
            for (k = 0; k < x.a->n; k++) arr_push(r.a, rt_val_dup(x.a->items[k]));
            return r;
        }
        if (rt_isnum(x)) {
            for (k = 0; k < (long long)rt_num(x); k++) arr_push(r.a, v_int(0));
            return r;
        }
        /* 5.26：生成器要给「它产出的值」，不是它自己 */
        { long long gk = 0; if (rt_gen_vals_len(x, &gk)) return rt_gen_rest_array(rt_gen_of(x)); }
        arr_push(r.a, rt_val_dup(x));
        return r;
    }
    for (k = 0; k < n; k++) arr_push(r.a, rt_val_dup(a[k]));
    return r;
}

static int rt_std_extra(const char *name, Val *a, int n, Val *out) {
    if (rt_low_builtin(name, a, n, out)) return 1;   /* v5.17.7：底层层内建（内存/机器码/磁盘） */
    if (rt_ai_builtin(name, a, n, out)) return 1;   /* v5.17.6：imporai 张量/自动微分 */
    if (!strcmp(name, "sorted") || !strcmp(name, "sorted_desc")) {
        /* 字典一律按 key 排序（与 VM 一致）；数组/其它原样交给 arrsort 判型 */
        Val v0 = rt_ex_arg(a, n, 0);
        if (v0.t == V_DICT) v0 = rt_dict_keys(v0);
        *out = rt_arrsort(v0, v_bool(!strcmp(name, "sorted_desc")));
        return 1;
    }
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
    /* list：生成区里没有这个名字（BUILTINS 表漏登记），在钩子区补上，重新生成也不会丢 */
    if (!strcmp(name, "list")) { *out = rt_bi_list(a, n); return 1; }
    /* dict：运行时一直有 V_DICT，只是没登记名字。构造器补在这里，同 list 的理由。 */
    if (!strcmp(name, "dict")) { *out = rt_dict_from_args(a, n); return 1; }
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


/* ============ 5.30：CPython 生态桥 ============
   这一段的立场：不假装「语法兼容 Python」，而是把 CPython 当成一个可选后端接进来。
   py_open() 加载 python3xx.dll，之后 py_import / py_attr / py_call 走的是真 CPython，
   所以 numpy 这种 C-ABI 扩展、以及任何 pip 装好的包，都是原样的东西，不是仿制。
   句柄统一是 V_PY（payload 存 PyObject*），不进 GC 标记，生命周期交给 CPython 自己管。 */
#ifdef _WIN32
typedef void PyObj;
static HMODULE g_pydll = NULL;
static int g_py_ready = 0;
static void     (*p_py_Initialize)(void);
static PyObj *  (*p_py_ImportModule)(const char *);
static PyObj *  (*p_py_GetAttrString)(PyObj *, const char *);
static PyObj *  (*p_py_Call)(PyObj *, PyObj *, PyObj *);
static PyObj *  (*p_py_Tuple_New)(long long);
static int      (*p_py_Tuple_SetItem)(PyObj *, long long, PyObj *);
static PyObj *  (*p_py_Long_FromLongLong)(long long);
static long long(*p_py_Long_AsLongLong)(PyObj *);
static int      (*p_py_Long_Check)(PyObj *);
static PyObj *  (*p_py_Float_FromDouble)(double);
static double   (*p_py_Float_AsDouble)(PyObj *);
static PyObj *  (*p_py_Unicode_FromString)(const char *);
static const char *(*p_py_Unicode_AsUTF8)(PyObj *);
static PyObj *  (*p_py_List_New)(long long);
static int      (*p_py_List_SetItem)(PyObj *, long long, PyObj *);
static long long(*p_py_List_Size)(PyObj *);
static PyObj *  (*p_py_List_GetItem)(PyObj *, long long);
static PyObj *  (*p_py_Number_Index)(PyObj *);
static PyObj *  (*p_py_Object_Repr)(PyObj *);
static PyObj *  (*p_py_Object_Str)(PyObj *);
static int      (*p_py_Err_Occurred)(void);
static void     (*p_py_Err_Clear)(void);
static void     (*p_py_Err_Print)(void);
static PyObj *  (*p_py_Run_String)(const char *, int, PyObj *, PyObj *);
static PyObj *  (*p_py_Module_GetDict)(PyObj *);
static void     (*p_py_DecRef)(PyObj *);
/* 3.13 起 Py_None / Py_True / Py_False 是宏（&_Py_NoneStruct 之类），dll 里没有
   叫 Py_None 的导出，只有 _Py_NoneStruct 这个对象本体，所以这里存的是对象地址。 */
static void *p_Py_None_obj = NULL;
static void *p_Py_True_obj = NULL;
static void *p_Py_False_obj = NULL;
static void *p_PyLong_Type_obj = NULL;
static void *p_PyFloat_Type_obj = NULL;
static void *p_PyUnicode_Type_obj = NULL;
static void *p_PyList_Type_obj = NULL;
static void *p_PyTuple_Type_obj = NULL;
static void *p_PyBool_Type_obj = NULL;
static void *p_PyDict_Type_obj = NULL;

static void *rt_py_sym(const char *n) {
    void *v = (void *)GetProcAddress(g_pydll, n);
    if (!v) {
        char m[256];
        snprintf(m, sizeof(m), "python3xx.dll 里找不到符号 %s（版本不匹配？）", n);
        rt_throw("PyError", m);
    }
    return v;
}
static void *rt_py_typeof(PyObj *o) { return *(void **)((char *)o + sizeof(long long)); }
static PyObj *rt_py_none(void) { return (PyObj *)p_Py_None_obj; }
static PyObj *rt_py_bool_obj(int b) { return (PyObj *)(b ? p_Py_True_obj : p_Py_False_obj); }

static void rt_py_need(void) {
    if (!g_py_ready) rt_throw("PyError", "还没 py_open()：先让 Impor 接上本机的 CPython");
}
static Val rt_py_handle(PyObj *o) { Val v; memset(&v, 0, sizeof(v)); v.t = V_PY; v.a = (Arr *)o; return v; }

static void rt_py_check_error(const char *what) {
    if (p_py_Err_Occurred && p_py_Err_Occurred()) {
        /* 先把 CPython 自己的 traceback 打到 stderr，再抛 Impor 错误：
           省得为了取异常文本去接 PyErr_Fetch / PyObject_Str 一整套。 */
        if (p_py_Err_Print) p_py_Err_Print();
        else p_py_Err_Clear();
        char m[256];
        snprintf(m, sizeof(m), "CPython 在 %s 里报异常了（完整 traceback 已打到 stderr）", what);
        rt_throw("PyError", m);
    }
}

/* Val -> PyObject*：只搬能一一对应的类型，其它（对象/模块）直接把句柄递过去 */
static PyObj *rt_py_from_val(Val v) {
    switch (v.t) {
        case V_NULL: return rt_py_none();
        case V_INT: return p_py_Long_FromLongLong(v.i);
        case V_BOOL: return rt_py_bool_obj(v.i != 0);
        case V_FLOAT: return p_py_Float_FromDouble(v.f);
        case V_STR: return p_py_Unicode_FromString(v.s ? v.s : "");
        case V_PY: return (PyObj *)v.a;
        case V_ARR: {
            long long i, k = 0;
            PyObj *lst = p_py_List_New(v.a ? v.a->n : 0);
            for (i = 0; v.a && i < v.a->n; i++) p_py_List_SetItem(lst, k++, rt_py_from_val(v.a->items[i]));
            return lst;
        }
        default: break;
    }
    rt_throw("PyError", "这个值暂时没法交给 CPython（支持 nil/int/float/str/bool/list）");
    return NULL;
}

/* PyObject* -> Val：认识的类型就地转回来，不认识的把句柄交回去继续用 */
static Val rt_py_to_val(PyObj *o) {
    void *t;
    if (!o) { rt_py_check_error("转换"); return v_null(); }
    if (o == rt_py_none()) return v_null();
    if (o == rt_py_bool_obj(1)) return v_bool(1);
    if (o == rt_py_bool_obj(0)) return v_bool(0);
    t = rt_py_typeof(o);
    if (t == p_PyLong_Type_obj) return v_int(p_py_Long_AsLongLong(o));
    if (t == p_PyFloat_Type_obj) return v_float(p_py_Float_AsDouble(o));
    if (t == p_PyUnicode_Type_obj) {
        const char *u = p_py_Unicode_AsUTF8(o);
        return v_str(u ? u : "");
    }
    if (t == p_PyList_Type_obj || t == p_PyTuple_Type_obj) {
        long long i, n = p_py_List_Size(o);
        Arr *a = arr_new(n > 0 ? n : 1);
        for (i = 0; i < n; i++) arr_push(a, rt_py_to_val(p_py_List_GetItem(o, i)));
        { Val r; r.t = V_ARR; r.a = a; return r; }
    }
    /* numpy 的 int64 / float64 不是内置类型，但都实现了 __index__ / __float__。
       先试着变成 Impor 的 int / float，变不成就把句柄交回去继续用。 */
    {
        PyObj *idx = p_py_Number_Index ? p_py_Number_Index(o) : NULL;
        if (idx) return v_int(p_py_Long_AsLongLong(idx));
        if (p_py_Err_Clear) p_py_Err_Clear();
    }
    {
        double d = p_py_Float_AsDouble(o);
        if (!(p_py_Err_Occurred && p_py_Err_Occurred())) return v_float(d);
        if (p_py_Err_Clear) p_py_Err_Clear();
    }
    return rt_py_handle(o);
}

static Val rt_py_tostr_val(Val v) {
    if (g_py_ready && p_py_Object_Repr && p_py_Unicode_AsUTF8 && v.a) {
        PyObj *r = p_py_Object_Repr((PyObj *)v.a);
        const char *u = r ? p_py_Unicode_AsUTF8(r) : NULL;
        if (u) return v_str(u);
    }
    { char pb[96]; snprintf(pb, sizeof(pb), "<CPython 对象 %p>", (void *)v.a); return v_str(pb); }
}

static PyObj *rt_py_repr_obj(PyObj *o) {
    return p_py_Object_Repr(o);
}
static Val rt_py_str_of(PyObj *o) {
    const char *u;
    if (!o) { rt_py_check_error("repr"); return v_str(""); }
    u = p_py_Unicode_AsUTF8(o);
    return v_str(u ? u : "");
}

static Val rt_py_open(Val path) {
    char dll[1024];
    const char *want = NULL;
    if (g_py_ready) return v_bool(1);
    if (path.t == V_STR && path.s && path.s[0]) want = path.s;
    if (!want) want = getenv("IMPOR_PYTHON_DLL");
    if (want && want[0]) {
        snprintf(dll, sizeof(dll), "%s", want);
    } else {
        /* 没指定就现问一次 python 装在哪。只在这一步起一次子进程，不进热路径。 */
        FILE *pp = _popen("python -c \"import sys,os;print(os.path.join(sys.base_prefix,'python%d%d.dll'%sys.version_info[:2]))\"", "r");
        if (!pp) rt_throw("PyError", "找不到 python（请设 IMPOR_PYTHON_DLL 或把 python 放进 PATH）");
        dll[0] = 0;
        if (!fgets(dll, sizeof(dll), pp)) { _pclose(pp); rt_throw("PyError", "python 没有回报自己的安装目录"); }
        _pclose(pp);
        { size_t L = strlen(dll); while (L && (dll[L-1] == '\n' || dll[L-1] == '\r' || dll[L-1] == ' ')) dll[--L] = 0; }
    }
    g_pydll = LoadLibraryA(dll);
    if (!g_pydll) {
        char m[1200];
        snprintf(m, sizeof(m), "加载 %s 失败（错误码 %lu）", dll, (unsigned long)GetLastError());
        rt_throw("PyError", m);
    }
    p_py_Initialize            = (void (*)(void))rt_py_sym("Py_Initialize");
    p_py_ImportModule          = (PyObj *(*)(const char *))rt_py_sym("PyImport_ImportModule");
    p_py_GetAttrString         = (PyObj *(*)(PyObj *, const char *))rt_py_sym("PyObject_GetAttrString");
    p_py_Call                  = (PyObj *(*)(PyObj *, PyObj *, PyObj *))rt_py_sym("PyObject_Call");
    p_py_Tuple_New             = (PyObj *(*)(long long))rt_py_sym("PyTuple_New");
    p_py_Tuple_SetItem         = (int (*)(PyObj *, long long, PyObj *))rt_py_sym("PyTuple_SetItem");
    p_py_Long_FromLongLong     = (PyObj *(*)(long long))rt_py_sym("PyLong_FromLongLong");
    p_py_Long_AsLongLong       = (long long (*)(PyObj *))rt_py_sym("PyLong_AsLongLong");
    p_py_Float_FromDouble      = (PyObj *(*)(double))rt_py_sym("PyFloat_FromDouble");
    p_py_Float_AsDouble        = (double (*)(PyObj *))rt_py_sym("PyFloat_AsDouble");
    p_py_Unicode_FromString    = (PyObj *(*)(const char *))rt_py_sym("PyUnicode_FromString");
    p_py_Unicode_AsUTF8        = (const char *(*)(PyObj *))rt_py_sym("PyUnicode_AsUTF8");
    p_py_List_New              = (PyObj *(*)(long long))rt_py_sym("PyList_New");
    p_py_List_SetItem          = (int (*)(PyObj *, long long, PyObj *))rt_py_sym("PyList_SetItem");
    p_py_List_Size             = (long long (*)(PyObj *))rt_py_sym("PyList_Size");
    p_py_List_GetItem          = (PyObj *(*)(PyObj *, long long))rt_py_sym("PyList_GetItem");
    p_py_Number_Index          = (PyObj *(*)(PyObj *))rt_py_sym("PyNumber_Index");
    p_py_Object_Repr           = (PyObj *(*)(PyObj *))rt_py_sym("PyObject_Repr");
    p_py_Object_Str            = (PyObj *(*)(PyObj *))rt_py_sym("PyObject_Str");
    p_py_Err_Occurred          = (int (*)(void))rt_py_sym("PyErr_Occurred");
    p_py_Err_Clear             = (void (*)(void))rt_py_sym("PyErr_Clear");
    p_py_Err_Print             = (void (*)(void))rt_py_sym("PyErr_Print");
    p_py_Run_String            = (PyObj *(*)(const char *, int, PyObj *, PyObj *))rt_py_sym("PyRun_String");
    p_py_Module_GetDict        = (PyObj *(*)(PyObj *))rt_py_sym("PyModule_GetDict");
    p_py_DecRef                = (void (*)(PyObj *))rt_py_sym("Py_DecRef");
    /* None / True / False 在 3.13 里既是宏又是对象，导出的 _Py_NoneStruct 直接当地址用
       会拿到错的东西（实测把它是 kwargs 会得到 MemoryError）。最稳的办法是初始化完
       之后让 CPython 自己求值一次 "None"，拿回来的就是真对象。 */
    p_Py_None_obj = NULL;
    p_Py_True_obj = NULL;
    p_Py_False_obj = NULL;
    p_PyLong_Type_obj    = (void *)rt_py_sym("PyLong_Type");
    p_PyFloat_Type_obj   = (void *)rt_py_sym("PyFloat_Type");
    p_PyUnicode_Type_obj = (void *)rt_py_sym("PyUnicode_Type");
    p_PyList_Type_obj    = (void *)rt_py_sym("PyList_Type");
    p_PyTuple_Type_obj   = (void *)rt_py_sym("PyTuple_Type");
    p_PyBool_Type_obj    = (void *)rt_py_sym("PyBool_Type");
    p_PyDict_Type_obj    = (void *)rt_py_sym("PyDict_Type");
    p_py_Initialize();
    {
        PyObj *mm = p_py_ImportModule("__main__");
        PyObj *dd = mm ? p_py_Module_GetDict(mm) : NULL;
        if (dd) {
            p_Py_None_obj  = (void *)p_py_Run_String("None", 258, dd, dd);
            p_Py_True_obj  = (void *)p_py_Run_String("True", 258, dd, dd);
            p_Py_False_obj = (void *)p_py_Run_String("False", 258, dd, dd);
        }
    }
    if (!p_Py_None_obj || !p_Py_True_obj || !p_Py_False_obj)
        rt_throw("PyError", "CPython 初始化后拿不到 None/True/False");
    g_py_ready = 1;
    return v_bool(1);
}
#endif /* _WIN32 */

/* 内建入口：rt_builtin_call 里的钩子会先问这里一遍 */
static int rt_py_builtin(const char *name, Val *a, int n, Val *out) {
#ifndef _WIN32
    (void)name; (void)a; (void)n; (void)out;
    return 0;
#else
    if (!strcmp(name, "py_open")) { *out = rt_py_open(n > 0 ? a[0] : v_null()); return 1; }
    if (!strcmp(name, "py_import")) {
        PyObj *m;
        rt_py_need();
        if (n < 1 || a[0].t != V_STR) rt_throw("PyError", "py_import 需要模块名字符串");
        m = p_py_ImportModule(a[0].s);
        rt_py_check_error("py_import");
        if (!m) rt_throw("PyError", "CPython 里没有这个模块（先 pip install）");
        *out = rt_py_handle(m);
        return 1;
    }
    if (!strcmp(name, "py_attr")) {
        PyObj *o;
        rt_py_need();
        if (n < 2 || a[1].t != V_STR) rt_throw("PyError", "py_attr(对象, \"名字\")");
        o = p_py_GetAttrString(rt_py_from_val(a[0]), a[1].s);
        rt_py_check_error("py_attr");
        *out = o ? rt_py_handle(o) : v_null();
        return 1;
    }
    if (!strcmp(name, "py_call")) {
        PyObj *fn, *args, *res;
        long long i, k;
        rt_py_need();
        if (n < 1) rt_throw("PyError", "py_call(可调用对象, 参数列表?)");
        fn = rt_py_from_val(a[0]);
        /* 参数就是 py_call 的第 2、3、4… 个实参本身，不再用「列表当参数包」——
           否则 py_call(numpy.array, [[1,2,3],[4,5,6]]) 会被当成两个参数。
           要传一个列表，就把列表当成一个实参传进去。 */
        args = p_py_Tuple_New(n - 1);
        for (i = 1, k = 0; i < n; i++, k++)
            p_py_Tuple_SetItem(args, k, rt_py_from_val(a[i]));
        res = p_py_Call(fn, args, NULL);   /* CPython 的 PyObject_Call 是三参：callable, args, kwargs */
        rt_py_check_error("py_call");
        *out = rt_py_to_val(res);
        return 1;
    }
    if (!strcmp(name, "py_repr")) {
        rt_py_need();
        if (n < 1) rt_throw("PyError", "py_repr(值)");
        *out = rt_py_str_of(rt_py_repr_obj(rt_py_from_val(a[0])));
        return 1;
    }
    if (!strcmp(name, "py_str")) {
        rt_py_need();
        if (n < 1) rt_throw("PyError", "py_str(值)");
        *out = rt_py_str_of(p_py_Object_Str(rt_py_from_val(a[0])));
        return 1;
    }
    if (!strcmp(name, "py_exec")) {
        PyObj *m, *d, *r;
        rt_py_need();
        if (n < 1 || a[0].t != V_STR) rt_throw("PyError", "py_exec(\"python 代码\")");
        m = p_py_ImportModule("__main__");
        if (!m) rt_throw("PyError", "拿不到 __main__ 模块");
        d = p_py_Module_GetDict(m);
        r = p_py_Run_String(a[0].s, 257, d, d);
        rt_py_check_error("py_exec");
        *out = rt_py_to_val(r);
        return 1;
    }
    if (!strcmp(name, "py_can_import")) {
        PyObj *m;
        rt_py_need();
        if (n < 1 || a[0].t != V_STR) rt_throw("PyError", "py_can_import(\"模块名\")");
        m = p_py_ImportModule(a[0].s);
        if (p_py_Err_Occurred && p_py_Err_Occurred()) { p_py_Err_Clear(); *out = v_bool(0); return 1; }
        *out = v_bool(m != NULL);
        return 1;
    }
    return 0;
#endif
}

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
    }    /* 5.30：CPython 生态桥的钩子。和上面两段一样必须在标记之外。 */
    {
        Val py_out;
        if (rt_py_builtin(name, a, n, &py_out)) return py_out;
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
    if (!strcmp(name, "arrsort")) return rt_arrsort_inplace(rt_ba(a, n, 0), rt_ba(a, n, 1));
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
    if (!strcmp(name, "ffi_free")) return rt_ffi_free(rt_ba(a, n, 0));
    if (!strcmp(name, "ffi_reset")) return rt_ffi_reset();
    if (!strcmp(name, "fileappend")) return rt_fileappend(rt_ba(a, n, 0), rt_ba(a, n, 1));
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
    if (!strcmp(name, "pid")) return v_int((long long)GetCurrentProcessId());
    if (!strcmp(name, "open")) return rt_file_open(rt_ba(a, n, 0), rt_ba(a, n, 1));
    if (!strcmp(name, "ord")) return rt_ord(rt_ba(a, n, 0));
    if (!strcmp(name, "copy")) return rt_copy(rt_ba(a, n, 0));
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
    /* 2026-12-19：round(x, n) 的两参数形式 5.18 就写好了（rt_round_nd），但这里一直
       只发单参数版，第二个参数被静默吃掉——round(2.567, 2) 返回 3，不报错也不算对。
       静默算错比报错更贵，这里按参数个数分流。 */
    if (!strcmp(name, "round")) return n >= 2 ? rt_round_nd(rt_ba(a, n, 0), rt_ba(a, n, 1)) : rt_round(rt_ba(a, n, 0));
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
    if (!strcmp(name, "strbytes")) return rt_strbytes(rt_ba(a, n, 0));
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
    if (!strcmp(name, "num")) return rt_to_num(rt_ba(a, n, 0));
    if (!strcmp(name, "to_num")) return rt_to_num(rt_ba(a, n, 0));
    if (!strcmp(name, "to_float")) return rt_to_num(rt_ba(a, n, 0));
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
    /* 二进制读写（filereadb / filewriteb）：这里必须给一条能照着办的错，不能留
       "C 后端不认识这个内建函数"。原因是硬约束不是遗漏 —— 自举编译产物把字符串
       存成 C 字符串（char *s + strlen），遇到 0x00 就断，装不下原始字节；
       VM 与解释器的字符串是带长度的，才能做字节串。读方向没有等价替代，
       写方向可以退回 filewritebytes(路径, 0..255 的整数数组)。 */
    if (!strcmp(name, "filereadb") || !strcmp(name, "filewriteb")) {
        rt_abort("filereadb / filewriteb 只能在 VM（imporc_core\\build\\imp.exe）或解释器里用："
                 "自举编译产物把字符串存成 C 字符串，遇到 0x00 就断，装不下原始字节。"
                 "要按字节处理文件，请用 imp.exe 跑脚本；只写不读的话可以改用 "
                 "filewritebytes(路径, 0..255 的整数数组)。");
    }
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
    out.a = arr_new(0);   /* v_arr() 只造头，a 是 NULL：不补这一行，下面 rt_arrappend 直接 abort */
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
    out.a = arr_new(0);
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
static Val c_imx_std_netzero__alloc(Val);
static Val c_imx_std_netzero__free(Val);
static Val c_imx_std_netzero__r8(Val);
static Val c_imx_std_netzero__w8(Val, Val);
static Val c_imx_std_netzero__w32(Val, Val);
static Val c_imx_std_netzero__split(Val, Val);
static Val c_imx_std_netzero_byte_len(Val);
static Val c_imx_std_netzero_put_str(Val, Val);
static Val c_imx_std_netzero_startup();
static Val c_imx_std_netzero_cleanup();
static Val c_imx_std_netzero_ready();
static Val c_imx_std_netzero_last_error();
static Val c_imx_std_netzero_total_sent();
static Val c_imx_std_netzero_total_recvd();
static Val c_imx_std_netzero__ip_parts(Val);
static Val c_imx_std_netzero__digits_only(Val);
static Val c_imx_std_netzero_is_ipv4(Val);
static Val c_imx_std_netzero__r64(Val);
static Val c_imx_std_netzero_resolve4(Val);
static Val c_imx_std_netzero_listen4(Val, Val, Val);
static Val c_imx_std_netzero_bound_port(Val);
static Val c_imx_std_netzero_accept_conn(Val);
static Val c_imx_std_netzero_close_conn(Val);
static Val c_imx_std_netzero_close_srv(Val);
static Val c_imx_std_netzero_connect4(Val, Val);
static Val c_imx_std_netzero__r32(Val);
static Val c_imx_std_netzero_connect4_nb(Val, Val);
static Val c_imx_std_netzero_so_error(Val);
static Val c_imx_std_netzero_set_timeout_ms(Val, Val);
static Val c_imx_std_netzero__no_delay(Val);
static Val c_imx_std_netzero_recv_str(Val, Val);
static Val c_imx_std_netzero_recv_at(Val, Val, Val);
static Val c_imx_std_netzero_buf_new(Val);
static Val c_imx_std_netzero_buf_free(Val);
static Val c_imx_std_netzero_buf_copy(Val, Val, Val);
static Val c_imx_std_netzero_buf_put(Val, Val, Val);
static Val c_imx_std_netzero_buf_send(Val, Val, Val);
static Val c_imx_std_netzero_send_str(Val, Val);
static Val c_imx_std_netzero_peer_ip(Val);
static Val c_imx_std_netzero_tune(Val);
static Val c_imx_std_netzero_set_block(Val);
static Val c_imx_std_netzero_alive(Val);
static Val c_imx_std_netzero_set_nonblock(Val);
static Val c_imx_std_netzero_poll_open(Val);
static Val c_imx_std_netzero_poll_close(Val);
static Val c_imx_std_netzero_poll_put(Val, Val, Val, Val);
static Val c_imx_std_netzero_poll_wait(Val, Val, Val);
static Val c_imx_std_netzero_poll_events(Val, Val);
static Val c_imx_std_json_has_key(Val, Val);
static Val c_imx_std_json_parse(Val);
static Val c_imx_std_json_stringify(Val);
static Val c_imx_std_json_try_parse(Val);
static Val c_imx_std_json_is_valid(Val);
static Val c_imx_std_json_get(Val, Val, Val);
static Val c_imx_std_json_keys_of(Val);
static Val c_imx_std_json_has(Val, Val);
static Val c_imx_std_json_array_len(Val);
static Val c_imx_std_json_merge(Val, Val);
static Val c_imx_std_json_quote(Val);
static Val c_imx_std_json_dumps(Val);
static Val c_imx_std_json_compact(Val);
static Val c_imx_std_json_pad_of(Val);
static Val c_imx_std_json_dump_level(Val, Val, Val);
static Val c_imx_std_json_dump(Val, Val);
static Val c_imx_std_webzero__jg(Val, Val, Val);
static Val c_imx_std_webzero__split(Val, Val);
static Val c_imx_std_webzero__hexval(Val);
static Val c_imx_std_webzero__pct_byte(Val, Val);
static Val c_imx_std_webzero__decode(Val, Val);
static Val c_imx_std_webzero__char_width(Val);
static Val c_imx_std_webzero__cut_bytes(Val, Val);
static Val c_imx_std_webzero__drop_bytes(Val, Val);
static Val c_imx_std_webzero_escape(Val);
static Val c_imx_std_webzero__status_text(Val);
static Val c_imx_std_webzero__ext_of(Val);
static Val c_imx_std_webzero__mime_of(Val);
static Val c_imx_std_webzero_resp(Val, Val, Val);
static Val c_imx_std_webzero_text(Val, Val);
static Val c_imx_std_webzero_html(Val, Val);
static Val c_imx_std_webzero_json_resp(Val, Val);
static Val c_imx_std_webzero_redirect(Val, Val);
static Val c_imx_std_webzero_no_content();
static Val c_imx_std_webzero_header(Val, Val, Val);
static Val c_imx_std_webzero_set_cookie(Val, Val, Val, Val);
static Val c_imx_std_webzero_error(Val, Val, Val, Val);
static Val c_imx_std_webzero_query(Val, Val, Val);
static Val c_imx_std_webzero_form_get(Val, Val, Val);
static Val c_imx_std_webzero_param(Val, Val, Val);
static Val c_imx_std_webzero_cookie(Val, Val, Val);
static Val c_imx_std_webzero_header_of(Val, Val, Val);
static Val c_imx_std_webzero_bearer(Val);
static Val c_imx_std_webzero_json_body(Val);
static Val c_imx_std_webzero_require(Val, Val);
static Val c_imx_std_webzero_app();
static Val c_imx_std_webzero_route(Val, Val, Val, Val);
static Val c_imx_std_webzero_get(Val, Val, Val);
static Val c_imx_std_webzero_post(Val, Val, Val);
static Val c_imx_std_webzero_put(Val, Val, Val);
static Val c_imx_std_webzero_patch(Val, Val, Val);
static Val c_imx_std_webzero_delete(Val, Val, Val);
static Val c_imx_std_webzero_options(Val, Val, Val);
static Val c_imx_std_webzero_use(Val, Val);
static Val c_imx_std_webzero_mount(Val, Val, Val);
static Val c_imx_std_webzero__chain(Val, Val, Val);
static Val c_imx_std_webzero__match(Val, Val);
static Val c_imx_std_webzero__try_static(Val, Val);
static Val c_imx_std_webzero__builtin(Val, Val);
static Val c_imx_std_webzero__dispatch(Val, Val);
static Val c_imx_std_webzero__parse_query(Val);
static Val c_imx_std_webzero__parse_cookies(Val);
static Val c_imx_std_webzero__parse_form(Val, Val);
static Val c_imx_std_webzero__trim_fast(Val);
static Val c_imx_std_webzero__split_first(Val);
static Val c_imx_std_webzero__read_request(Val, Val);
static Val c_imx_std_webzero__render_response(Val, Val);
static Val c_imx_std_webzero__count_response(Val);
static Val c_imx_std_webzero__write_response(Val, Val, Val);
static Val c_imx_std_webzero__keep_alive(Val, Val);
static Val c_imx_std_webzero__serve_conn(Val, Val);
static Val c_imx_std_webzero__parse_buf(Val, Val, Val);
static Val c_imx_std_webzero__drain(Val, Val);
static Val c_imx_std_webzero_serve_ev(Val, Val, Val, Val);
static Val c_imx_std_webzero_serve_blocking(Val, Val, Val);
static Val c_imx_std_webzero__mk_worker(Val, Val);
static Val c_imx_std_webzero_serve(Val, Val, Val, Val);
static Val c_imx_std_webzero_listen_only(Val, Val);
static Val c_imx_std_webzero_stats();
static Val c_imx_std_webzero_logger();
static Val c_imx_std_webzero_cors(Val);
static Val c_imx_std_webzero_ratelimit(Val, Val);
static Val c_imx_std_storezero_mutex();
static Val c_imx_std_storezero__split(Val, Val);
static Val c_imx_std_storezero_open_store(Val);
static Val c_imx_std_storezero__path(Val, Val);
static Val c_imx_std_storezero__maxid(Val);
static Val c_imx_std_storezero__load(Val, Val);
static Val c_imx_std_storezero__save(Val, Val);
static Val c_imx_std_storezero__copy(Val);
static Val c_imx_std_storezero_insert(Val, Val, Val);
static Val c_imx_std_storezero_all(Val, Val);
static Val c_imx_std_storezero_count(Val, Val);
static Val c_imx_std_storezero_get(Val, Val, Val);
static Val c_imx_std_storezero_find(Val, Val, Val);
static Val c_imx_std_storezero_page(Val, Val, Val, Val);
static Val c_imx_std_storezero_update(Val, Val, Val, Val);
static Val c_imx_std_storezero_remove(Val, Val, Val);
static Val c_imx_std_storezero_compact(Val, Val);
static Val c_imx_std_storezero_stats(Val);
static Val c_imx_std_authzero__u32(Val);
static Val c_imx_std_authzero__p2(Val);
static Val c_imx_std_authzero__rotr(Val, Val);
static Val c_imx_std_authzero__utf8_bytes(Val);
static Val c_imx_std_authzero__utf8_str(Val);
static Val c_imx_std_authzero__cat(Val, Val);
static Val c_imx_std_authzero__hexd(Val);
static Val c_imx_std_authzero__hex_of(Val);
static Val c_imx_std_authzero__hv(Val);
static Val c_imx_std_authzero__bytes_of_hex(Val);
static Val c_imx_std_authzero__pad(Val);
static Val c_imx_std_authzero_sha256_bytes(Val);
static Val c_imx_std_authzero_sha256_hex(Val);
static Val c_imx_std_authzero_sha256_hex_bytes(Val);
static Val c_imx_std_authzero_hmac_bytes(Val, Val);
static Val c_imx_std_authzero_hmac_hex(Val, Val);
static Val c_imx_std_authzero_hmac_hex_bytes(Val, Val);
static Val c_imx_std_authzero_pbkdf2_bytes(Val, Val, Val);
static Val c_imx_std_authzero_pbkdf2_hex(Val, Val, Val);
static Val c_imx_std_authzero_password_hash(Val);
static Val c_imx_std_authzero_password_check(Val, Val);
static Val c_imx_std_authzero__split(Val, Val);
static Val c_imx_std_authzero_const_eq(Val, Val);
static Val c_imx_std_authzero_rand_str(Val);
static Val c_imx_std_authzero_rand_hex(Val);
static Val c_imx_std_authzero_rand_secret(Val);
static Val c_imx_std_authzero_b64url_encode_bytes(Val);
static Val c_imx_std_authzero_b64url_encode(Val);
static Val c_imx_std_authzero__b64v(Val);
static Val c_imx_std_authzero_b64url_decode_bytes(Val);
static Val c_imx_std_authzero_b64url_decode(Val);
static Val c_imx_std_authzero__unix_now();
static Val c_imx_std_authzero_token_sign(Val, Val, Val);
static Val c_imx_std_authzero_token_verify(Val, Val);
static Val c_env_str(Val, Val);
static Val c_env_num(Val, Val);
static Val c_current_uid(Val);
static Val c_need_login(Val);
static Val c__user_by_name(Val);
static Val c_h_register(Val);
static Val c_h_login(Val);
static Val c_h_me(Val);
static Val c_h_list(Val);
static Val c_h_create(Val);
static Val c__own_note(Val, Val);
static Val c_h_get_note(Val);
static Val c_h_update_note(Val);
static Val c_h_delete_note(Val);
static Val c_h_index(Val);
static Val c_h_stats(Val);
static Val c_h_ping(Val);
static Val c_h_mem(Val);
static Val c_h_gc(Val);
static Val c_wrapped(Val);
static Val c_job();
static Val c_mw(Val, Val);
static Fn fob_c_imx_std_netzero__alloc;
static Fn fob_c_imx_std_netzero__free;
static Fn fob_c_imx_std_netzero__r8;
static Fn fob_c_imx_std_netzero__w8;
static Fn fob_c_imx_std_netzero__w32;
static Fn fob_c_imx_std_netzero__split;
static Fn fob_c_imx_std_netzero_byte_len;
static Fn fob_c_imx_std_netzero_put_str;
static Fn fob_c_imx_std_netzero_startup;
static Fn fob_c_imx_std_netzero_cleanup;
static Fn fob_c_imx_std_netzero_ready;
static Fn fob_c_imx_std_netzero_last_error;
static Fn fob_c_imx_std_netzero_total_sent;
static Fn fob_c_imx_std_netzero_total_recvd;
static Fn fob_c_imx_std_netzero__ip_parts;
static Fn fob_c_imx_std_netzero__digits_only;
static Fn fob_c_imx_std_netzero_is_ipv4;
static Fn fob_c_imx_std_netzero__r64;
static Fn fob_c_imx_std_netzero_resolve4;
static Fn fob_c_imx_std_netzero_listen4;
static Fn fob_c_imx_std_netzero_bound_port;
static Fn fob_c_imx_std_netzero_accept_conn;
static Fn fob_c_imx_std_netzero_close_conn;
static Fn fob_c_imx_std_netzero_close_srv;
static Fn fob_c_imx_std_netzero_connect4;
static Fn fob_c_imx_std_netzero__r32;
static Fn fob_c_imx_std_netzero_connect4_nb;
static Fn fob_c_imx_std_netzero_so_error;
static Fn fob_c_imx_std_netzero_set_timeout_ms;
static Fn fob_c_imx_std_netzero__no_delay;
static Fn fob_c_imx_std_netzero_recv_str;
static Fn fob_c_imx_std_netzero_recv_at;
static Fn fob_c_imx_std_netzero_buf_new;
static Fn fob_c_imx_std_netzero_buf_free;
static Fn fob_c_imx_std_netzero_buf_copy;
static Fn fob_c_imx_std_netzero_buf_put;
static Fn fob_c_imx_std_netzero_buf_send;
static Fn fob_c_imx_std_netzero_send_str;
static Fn fob_c_imx_std_netzero_peer_ip;
static Fn fob_c_imx_std_netzero_tune;
static Fn fob_c_imx_std_netzero_set_block;
static Fn fob_c_imx_std_netzero_alive;
static Fn fob_c_imx_std_netzero_set_nonblock;
static Fn fob_c_imx_std_netzero_poll_open;
static Fn fob_c_imx_std_netzero_poll_close;
static Fn fob_c_imx_std_netzero_poll_put;
static Fn fob_c_imx_std_netzero_poll_wait;
static Fn fob_c_imx_std_netzero_poll_events;
static Fn fob_c_imx_std_json_has_key;
static Fn fob_c_imx_std_json_parse;
static Fn fob_c_imx_std_json_stringify;
static Fn fob_c_imx_std_json_try_parse;
static Fn fob_c_imx_std_json_is_valid;
static Fn fob_c_imx_std_json_get;
static Fn fob_c_imx_std_json_keys_of;
static Fn fob_c_imx_std_json_has;
static Fn fob_c_imx_std_json_array_len;
static Fn fob_c_imx_std_json_merge;
static Fn fob_c_imx_std_json_quote;
static Fn fob_c_imx_std_json_dumps;
static Fn fob_c_imx_std_json_compact;
static Fn fob_c_imx_std_json_pad_of;
static Fn fob_c_imx_std_json_dump_level;
static Fn fob_c_imx_std_json_dump;
static Fn fob_c_imx_std_webzero__jg;
static Fn fob_c_imx_std_webzero__split;
static Fn fob_c_imx_std_webzero__hexval;
static Fn fob_c_imx_std_webzero__pct_byte;
static Fn fob_c_imx_std_webzero__decode;
static Fn fob_c_imx_std_webzero__char_width;
static Fn fob_c_imx_std_webzero__cut_bytes;
static Fn fob_c_imx_std_webzero__drop_bytes;
static Fn fob_c_imx_std_webzero_escape;
static Fn fob_c_imx_std_webzero__status_text;
static Fn fob_c_imx_std_webzero__ext_of;
static Fn fob_c_imx_std_webzero__mime_of;
static Fn fob_c_imx_std_webzero_resp;
static Fn fob_c_imx_std_webzero_text;
static Fn fob_c_imx_std_webzero_html;
static Fn fob_c_imx_std_webzero_json_resp;
static Fn fob_c_imx_std_webzero_redirect;
static Fn fob_c_imx_std_webzero_no_content;
static Fn fob_c_imx_std_webzero_header;
static Fn fob_c_imx_std_webzero_set_cookie;
static Fn fob_c_imx_std_webzero_error;
static Fn fob_c_imx_std_webzero_query;
static Fn fob_c_imx_std_webzero_form_get;
static Fn fob_c_imx_std_webzero_param;
static Fn fob_c_imx_std_webzero_cookie;
static Fn fob_c_imx_std_webzero_header_of;
static Fn fob_c_imx_std_webzero_bearer;
static Fn fob_c_imx_std_webzero_json_body;
static Fn fob_c_imx_std_webzero_require;
static Fn fob_c_imx_std_webzero_app;
static Fn fob_c_imx_std_webzero_route;
static Fn fob_c_imx_std_webzero_get;
static Fn fob_c_imx_std_webzero_post;
static Fn fob_c_imx_std_webzero_put;
static Fn fob_c_imx_std_webzero_patch;
static Fn fob_c_imx_std_webzero_delete;
static Fn fob_c_imx_std_webzero_options;
static Fn fob_c_imx_std_webzero_use;
static Fn fob_c_imx_std_webzero_mount;
static Val clo1(void *_env, Val *_args);
static Fn fob_c_imx_std_webzero__chain;
static Fn fob_c_imx_std_webzero__match;
static Fn fob_c_imx_std_webzero__try_static;
static Fn fob_c_imx_std_webzero__builtin;
static Fn fob_c_imx_std_webzero__dispatch;
static Fn fob_c_imx_std_webzero__parse_query;
static Fn fob_c_imx_std_webzero__parse_cookies;
static Fn fob_c_imx_std_webzero__parse_form;
static Fn fob_c_imx_std_webzero__trim_fast;
static Fn fob_c_imx_std_webzero__split_first;
static Fn fob_c_imx_std_webzero__read_request;
static Fn fob_c_imx_std_webzero__render_response;
static Fn fob_c_imx_std_webzero__count_response;
static Fn fob_c_imx_std_webzero__write_response;
static Fn fob_c_imx_std_webzero__keep_alive;
static Fn fob_c_imx_std_webzero__serve_conn;
static Fn fob_c_imx_std_webzero__parse_buf;
static Fn fob_c_imx_std_webzero__drain;
static Fn fob_c_imx_std_webzero_serve_ev;
static Fn fob_c_imx_std_webzero_serve_blocking;
static Val clo2(void *_env, Val *_args);
static Fn fob_c_imx_std_webzero__mk_worker;
static Fn fob_c_imx_std_webzero_serve;
static Fn fob_c_imx_std_webzero_listen_only;
static Fn fob_c_imx_std_webzero_stats;
static Val clo3(void *_env, Val *_args);
static Fn fob_c_imx_std_webzero_logger;
static Val clo4(void *_env, Val *_args);
static Fn fob_c_imx_std_webzero_cors;
static Val clo5(void *_env, Val *_args);
static Fn fob_c_imx_std_webzero_ratelimit;
static Fn fob_c_imx_std_storezero_mutex;
static Fn fob_c_imx_std_storezero__split;
static Fn fob_c_imx_std_storezero_open_store;
static Fn fob_c_imx_std_storezero__path;
static Fn fob_c_imx_std_storezero__maxid;
static Fn fob_c_imx_std_storezero__load;
static Fn fob_c_imx_std_storezero__save;
static Fn fob_c_imx_std_storezero__copy;
static Fn fob_c_imx_std_storezero_insert;
static Fn fob_c_imx_std_storezero_all;
static Fn fob_c_imx_std_storezero_count;
static Fn fob_c_imx_std_storezero_get;
static Fn fob_c_imx_std_storezero_find;
static Fn fob_c_imx_std_storezero_page;
static Fn fob_c_imx_std_storezero_update;
static Fn fob_c_imx_std_storezero_remove;
static Fn fob_c_imx_std_storezero_compact;
static Fn fob_c_imx_std_storezero_stats;
static Fn fob_c_imx_std_authzero__u32;
static Fn fob_c_imx_std_authzero__p2;
static Fn fob_c_imx_std_authzero__rotr;
static Fn fob_c_imx_std_authzero__utf8_bytes;
static Fn fob_c_imx_std_authzero__utf8_str;
static Fn fob_c_imx_std_authzero__cat;
static Fn fob_c_imx_std_authzero__hexd;
static Fn fob_c_imx_std_authzero__hex_of;
static Fn fob_c_imx_std_authzero__hv;
static Fn fob_c_imx_std_authzero__bytes_of_hex;
static Fn fob_c_imx_std_authzero__pad;
static Fn fob_c_imx_std_authzero_sha256_bytes;
static Fn fob_c_imx_std_authzero_sha256_hex;
static Fn fob_c_imx_std_authzero_sha256_hex_bytes;
static Fn fob_c_imx_std_authzero_hmac_bytes;
static Fn fob_c_imx_std_authzero_hmac_hex;
static Fn fob_c_imx_std_authzero_hmac_hex_bytes;
static Fn fob_c_imx_std_authzero_pbkdf2_bytes;
static Fn fob_c_imx_std_authzero_pbkdf2_hex;
static Fn fob_c_imx_std_authzero_password_hash;
static Fn fob_c_imx_std_authzero_password_check;
static Fn fob_c_imx_std_authzero__split;
static Fn fob_c_imx_std_authzero_const_eq;
static Fn fob_c_imx_std_authzero_rand_str;
static Fn fob_c_imx_std_authzero_rand_hex;
static Fn fob_c_imx_std_authzero_rand_secret;
static Fn fob_c_imx_std_authzero_b64url_encode_bytes;
static Fn fob_c_imx_std_authzero_b64url_encode;
static Fn fob_c_imx_std_authzero__b64v;
static Fn fob_c_imx_std_authzero_b64url_decode_bytes;
static Fn fob_c_imx_std_authzero_b64url_decode;
static Fn fob_c_imx_std_authzero__unix_now;
static Fn fob_c_imx_std_authzero_token_sign;
static Fn fob_c_imx_std_authzero_token_verify;
static Fn fob_c_env_str;
static Fn fob_c_env_num;
static Fn fob_c_current_uid;
static Fn fob_c_need_login;
static Fn fob_c__user_by_name;
static Fn fob_c_h_register;
static Fn fob_c_h_login;
static Fn fob_c_h_me;
static Fn fob_c_h_list;
static Fn fob_c_h_create;
static Fn fob_c__own_note;
static Fn fob_c_h_get_note;
static Fn fob_c_h_update_note;
static Fn fob_c_h_delete_note;
static Fn fob_c_h_index;
static Fn fob_c_h_stats;
static Fn fob_c_h_ping;
static Fn fob_c_h_mem;
static Fn fob_c_h_gc;
Val g_imx_std_netzero_W32;
Val g_imx_std_netzero_K32;
Val g_imx_std_netzero_MSV;
Val g_imx_std_netzero___up;
Val g_imx_std_netzero___err;
Val g_imx_std_netzero___sent;
Val g_imx_std_netzero___recvd;
Val g_nz;
Val g_json;
Val g_imx_std_webzero_VERSION;
Val g_imx_std_webzero_STATUS_TEXT;
Val g_imx_std_webzero_MIME;
Val g_imx_std_webzero___seq;
Val g_imx_std_webzero___boot;
Val g_imx_std_webzero___rt;
Val g_imx_std_webzero___gc_every;
Val g_imx_std_webzero___since_gc;
Val g_imx_std_webzero___stats;
Val g_imx_std_webzero___prof;
Val g_web;
Val g_imx_std_storezero___noop;
Val g_db0;
Val g_imx_std_authzero_K256;
Val g_imx_std_authzero_B64;
Val g_imx_std_authzero_MIME_LIB;
Val g_az;
Val g_BASE;
Val g_DATA;
Val g_PORT;
Val g_WORKERS;
Val g_RATE;
Val g_MODE;
Val g_DB;
Val g_SECRET;
Val g_sf;
Val g_app;
Val g_GC_EVERY;
static Val c_imx_std_netzero__alloc(Val p0) {
Val *l_n = rt_box_new(p0);
Val *l_size = rt_box_new(v_null());
g_cur_line = 28;l_size = rt_box_new(rt_to_int(rt_to_num((*l_n))));
g_cur_line = 29;if (rt_truth(rt_cmp((*l_size), v_int(4096), "<"))) {
g_cur_line = 30;(*l_size) = v_int(4096);
}
g_cur_line = 32;return rt_to_int(rt_to_num(({ Val _ib1[5] = {g_imx_std_netzero_K32, v_str_lit("VirtualAlloc"), rt_arr_of(4, v_int(0), (*l_size), v_int(12288), v_int(4)), v_str_lit("int64"), rt_arr_of(4, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib1, 5); })));
return v_null();
}
static Val wrap_c_imx_std_netzero__alloc(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero__alloc(args[0]); }
static Fn fob_c_imx_std_netzero__alloc = {wrap_c_imx_std_netzero__alloc, 0, 0, 1, 1, "imx_std_netzero__alloc"};
static Val c_imx_std_netzero__free(Val p0) {
Val *l_a = rt_box_new(p0);
g_cur_line = 36;if (rt_truth(rt_cmp(rt_to_int(rt_to_num((*l_a))), v_int(0), "=="))) {
g_cur_line = 37;return v_int(0);
}
g_cur_line = 39;return rt_to_int(rt_to_num(({ Val _ib2[5] = {g_imx_std_netzero_K32, v_str_lit("VirtualFree"), rt_arr_of(3, rt_to_int(rt_to_num((*l_a))), v_int(0), v_int(32768)), v_str_lit("int64"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib2, 5); })));
return v_null();
}
static Val wrap_c_imx_std_netzero__free(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero__free(args[0]); }
static Fn fob_c_imx_std_netzero__free = {wrap_c_imx_std_netzero__free, 0, 0, 1, 1, "imx_std_netzero__free"};
static Val c_imx_std_netzero__r8(Val p0) {
Val *l_a = rt_box_new(p0);
g_cur_line = 43;return ({ Val _ib3[1] = {rt_to_int(rt_to_num((*l_a)))}; rt_builtin_call("mem_get8", _ib3, 1); });
return v_null();
}
static Val wrap_c_imx_std_netzero__r8(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero__r8(args[0]); }
static Fn fob_c_imx_std_netzero__r8 = {wrap_c_imx_std_netzero__r8, 0, 0, 1, 1, "imx_std_netzero__r8"};
static Val c_imx_std_netzero__w8(Val p0, Val p1) {
Val *l_a = rt_box_new(p0);
Val *l_b = rt_box_new(p1);
Val *l_v = rt_box_new(v_null());
g_cur_line = 53;l_v = rt_box_new(rt_mod(rt_to_int(rt_to_num((*l_b))), v_int(256)));
g_cur_line = 54;if (rt_truth(rt_cmp((*l_v), v_int(0), "<"))) {
g_cur_line = 55;(*l_v) = rt_add((*l_v), v_int(256));
}
g_cur_line = 57;({ Val _ib4[2] = {rt_to_int(rt_to_num((*l_a))), (*l_v)}; rt_builtin_call("mem_set8", _ib4, 2); });
g_cur_line = 58;return rt_to_int(rt_to_num((*l_a)));
return v_null();
}
static Val wrap_c_imx_std_netzero__w8(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero__w8(args[0], args[1]); }
static Fn fob_c_imx_std_netzero__w8 = {wrap_c_imx_std_netzero__w8, 0, 0, 2, 2, "imx_std_netzero__w8"};
static Val c_imx_std_netzero__w32(Val p0, Val p1) {
Val *l_a = rt_box_new(p0);
Val *l_v = rt_box_new(p1);
Val *l_x = rt_box_new(v_null());
g_cur_line = 62;l_x = rt_box_new(rt_to_int(rt_to_num((*l_v))));
g_cur_line = 63;if (rt_truth(rt_cmp((*l_x), v_int(0), "<"))) {
g_cur_line = 64;(*l_x) = rt_add((*l_x), v_int(4294967296));
}
g_cur_line = 66;({ rt_trace_push("imx_std_netzero__w8", 67); Val _tr = c_imx_std_netzero__w8((*l_a), rt_mod((*l_x), v_int(256))); rt_trace_pop(); _tr; });
g_cur_line = 67;({ rt_trace_push("imx_std_netzero__w8", 68); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_a))), v_int(1)), rt_idiv(rt_mod((*l_x), v_int(65536)), v_int(256))); rt_trace_pop(); _tr; });
g_cur_line = 68;({ rt_trace_push("imx_std_netzero__w8", 69); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_a))), v_int(2)), rt_idiv(rt_mod((*l_x), v_int(16777216)), v_int(65536))); rt_trace_pop(); _tr; });
g_cur_line = 69;({ rt_trace_push("imx_std_netzero__w8", 70); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_a))), v_int(3)), rt_idiv((*l_x), v_int(16777216))); rt_trace_pop(); _tr; });
g_cur_line = 70;return rt_add(rt_to_int(rt_to_num((*l_a))), v_int(4));
return v_null();
}
static Val wrap_c_imx_std_netzero__w32(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero__w32(args[0], args[1]); }
static Fn fob_c_imx_std_netzero__w32 = {wrap_c_imx_std_netzero__w32, 0, 0, 2, 2, "imx_std_netzero__w32"};
static Val c_imx_std_netzero__split(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_sep = rt_box_new(p1);
Val *l_out = rt_box_new(v_null());
Val *l_m = rt_box_new(v_null());
Val *l_start = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 76;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 77;l_m = rt_box_new(rt_len((*l_sep)));
g_cur_line = 78;if (rt_truth(rt_cmp((*l_m), v_int(0), "=="))) {
g_cur_line = 79;return (*l_out);
}
g_cur_line = 81;l_start = rt_box_new(v_int(0));
g_cur_line = 82;l_i = rt_box_new(v_int(0));
g_cur_line = 83;while (rt_truth(rt_cmp((*l_i), rt_sub(rt_len((*l_s)), (*l_m)), "<="))) {
g_cur_line = 84;if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), (*l_m))), (*l_sep), "=="))) {
g_cur_line = 85;rt_arrappend((*l_out), rt_strcut((*l_s), (*l_start), (*l_i)));
g_cur_line = 86;(*l_start) = rt_add((*l_i), (*l_m));
g_cur_line = 87;(*l_i) = (*l_start);
}
else {
g_cur_line = 89;(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_cur_line = 92;rt_arrappend((*l_out), rt_strcut((*l_s), (*l_start), rt_len((*l_s))));
g_cur_line = 93;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_netzero__split(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero__split(args[0], args[1]); }
static Fn fob_c_imx_std_netzero__split = {wrap_c_imx_std_netzero__split, 0, 0, 2, 2, "imx_std_netzero__split"};
static Val c_imx_std_netzero_byte_len(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_t = rt_box_new(v_null());
g_cur_line = 102;l_t = rt_box_new(rt_tostr((*l_s)));
g_cur_line = 103;if (rt_truth(rt_cmp(rt_len((*l_t)), v_int(0), "=="))) {
g_cur_line = 104;return v_int(0);
}
g_cur_line = 106;return rt_to_int(rt_to_num(({ Val _ib5[5] = {g_imx_std_netzero_MSV, v_str_lit("strlen"), rt_arr_of(1, (*l_t)), v_str_lit("int64"), rt_arr_of(1, v_str_lit("cstr"))}; rt_builtin_call("ffi_call", _ib5, 5); })));
return v_null();
}
static Val wrap_c_imx_std_netzero_byte_len(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_byte_len(args[0]); }
static Fn fob_c_imx_std_netzero_byte_len = {wrap_c_imx_std_netzero_byte_len, 0, 0, 1, 1, "imx_std_netzero_byte_len"};
static Val c_imx_std_netzero_put_str(Val p0, Val p1) {
Val *l_addr = rt_box_new(p0);
Val *l_s = rt_box_new(p1);
Val *l_t = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
Val *l_c = rt_box_new(v_null());
g_cur_line = 111;l_t = rt_box_new(rt_tostr((*l_s)));
g_cur_line = 112;l_i = rt_box_new(v_int(0));
g_cur_line = 113;l_n = rt_box_new(v_int(0));
g_cur_line = 114;while (rt_truth(rt_cmp((*l_i), rt_len((*l_t)), "<"))) {
g_cur_line = 115;l_c = rt_box_new(({ Val _ib6[1] = {rt_index((*l_t), (*l_i))}; rt_builtin_call("ord", _ib6, 1); }));
g_cur_line = 116;if (rt_truth(rt_cmp((*l_c), v_int(128), "<"))) {
g_cur_line = 117;({ rt_trace_push("imx_std_netzero__w8", 118); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_addr))), (*l_n)), (*l_c)); rt_trace_pop(); _tr; });
g_cur_line = 118;(*l_n) = rt_add((*l_n), v_int(1));
}
else {
g_cur_line = 120;if (rt_truth(rt_cmp((*l_c), v_int(2048), "<"))) {
g_cur_line = 121;({ rt_trace_push("imx_std_netzero__w8", 122); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_addr))), (*l_n)), rt_add(v_int(192), rt_idiv((*l_c), v_int(64)))); rt_trace_pop(); _tr; });
g_cur_line = 122;({ rt_trace_push("imx_std_netzero__w8", 123); Val _tr = c_imx_std_netzero__w8(rt_add(rt_add(rt_to_int(rt_to_num((*l_addr))), (*l_n)), v_int(1)), rt_add(v_int(128), rt_mod((*l_c), v_int(64)))); rt_trace_pop(); _tr; });
g_cur_line = 123;(*l_n) = rt_add((*l_n), v_int(2));
}
else {
g_cur_line = 125;if (rt_truth(rt_cmp((*l_c), v_int(65536), "<"))) {
g_cur_line = 126;({ rt_trace_push("imx_std_netzero__w8", 127); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_addr))), (*l_n)), rt_add(v_int(224), rt_idiv((*l_c), v_int(4096)))); rt_trace_pop(); _tr; });
g_cur_line = 127;({ rt_trace_push("imx_std_netzero__w8", 128); Val _tr = c_imx_std_netzero__w8(rt_add(rt_add(rt_to_int(rt_to_num((*l_addr))), (*l_n)), v_int(1)), rt_add(v_int(128), rt_idiv(rt_mod((*l_c), v_int(4096)), v_int(64)))); rt_trace_pop(); _tr; });
g_cur_line = 128;({ rt_trace_push("imx_std_netzero__w8", 129); Val _tr = c_imx_std_netzero__w8(rt_add(rt_add(rt_to_int(rt_to_num((*l_addr))), (*l_n)), v_int(2)), rt_add(v_int(128), rt_mod((*l_c), v_int(64)))); rt_trace_pop(); _tr; });
g_cur_line = 129;(*l_n) = rt_add((*l_n), v_int(3));
}
else {
g_cur_line = 131;({ rt_trace_push("imx_std_netzero__w8", 132); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_addr))), (*l_n)), rt_add(v_int(240), rt_idiv((*l_c), v_int(262144)))); rt_trace_pop(); _tr; });
g_cur_line = 132;({ rt_trace_push("imx_std_netzero__w8", 133); Val _tr = c_imx_std_netzero__w8(rt_add(rt_add(rt_to_int(rt_to_num((*l_addr))), (*l_n)), v_int(1)), rt_add(v_int(128), rt_idiv(rt_mod((*l_c), v_int(262144)), v_int(4096)))); rt_trace_pop(); _tr; });
g_cur_line = 133;({ rt_trace_push("imx_std_netzero__w8", 134); Val _tr = c_imx_std_netzero__w8(rt_add(rt_add(rt_to_int(rt_to_num((*l_addr))), (*l_n)), v_int(2)), rt_add(v_int(128), rt_idiv(rt_mod((*l_c), v_int(4096)), v_int(64)))); rt_trace_pop(); _tr; });
g_cur_line = 134;({ rt_trace_push("imx_std_netzero__w8", 135); Val _tr = c_imx_std_netzero__w8(rt_add(rt_add(rt_to_int(rt_to_num((*l_addr))), (*l_n)), v_int(3)), rt_add(v_int(128), rt_mod((*l_c), v_int(64)))); rt_trace_pop(); _tr; });
g_cur_line = 135;(*l_n) = rt_add((*l_n), v_int(4));
}
}
}
g_cur_line = 139;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 141;return (*l_n);
return v_null();
}
static Val wrap_c_imx_std_netzero_put_str(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_put_str(args[0], args[1]); }
static Fn fob_c_imx_std_netzero_put_str = {wrap_c_imx_std_netzero_put_str, 0, 0, 2, 2, "imx_std_netzero_put_str"};
static Val c_imx_std_netzero_startup() {
Val *l_b = rt_box_new(v_null());
Val *l_r = rt_box_new(v_null());
g_cur_line = 147;if (rt_truth(g_imx_std_netzero___up)) {
g_cur_line = 148;return v_int(0);
}
g_cur_line = 150;l_b = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 151); Val _tr = c_imx_std_netzero__alloc(v_int(512)); rt_trace_pop(); _tr; }));
g_cur_line = 151;l_r = rt_box_new(rt_to_int(rt_to_num(({ Val _ib7[5] = {g_imx_std_netzero_W32, v_str_lit("WSAStartup"), rt_arr_of(2, v_int(514), rt_to_int(rt_to_num((*l_b)))), v_str_lit("int32"), rt_arr_of(2, v_str_lit("int32"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib7, 5); }))));
g_cur_line = 152;({ rt_trace_push("imx_std_netzero__free", 153); Val _tr = c_imx_std_netzero__free((*l_b)); rt_trace_pop(); _tr; });
g_cur_line = 153;g_imx_std_netzero___err = (*l_r);
g_cur_line = 154;if (rt_truth(rt_cmp((*l_r), v_int(0), "=="))) {
g_cur_line = 155;g_imx_std_netzero___up = v_bool(1);
}
g_cur_line = 157;return (*l_r);
return v_null();
}
static Val wrap_c_imx_std_netzero_startup(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_startup(); }
static Fn fob_c_imx_std_netzero_startup = {wrap_c_imx_std_netzero_startup, 0, 0, 0, 0, "imx_std_netzero_startup"};
static Val c_imx_std_netzero_cleanup() {
g_cur_line = 161;if (rt_truth(g_imx_std_netzero___up)) {
g_cur_line = 162;({ Val _ib8[5] = {g_imx_std_netzero_W32, v_str_lit("WSACleanup"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib8, 5); });
g_cur_line = 163;g_imx_std_netzero___up = v_bool(0);
}
g_cur_line = 165;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_netzero_cleanup(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_cleanup(); }
static Fn fob_c_imx_std_netzero_cleanup = {wrap_c_imx_std_netzero_cleanup, 0, 0, 0, 0, "imx_std_netzero_cleanup"};
static Val c_imx_std_netzero_ready() {
g_cur_line = 169;return g_imx_std_netzero___up;
return v_null();
}
static Val wrap_c_imx_std_netzero_ready(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_ready(); }
static Fn fob_c_imx_std_netzero_ready = {wrap_c_imx_std_netzero_ready, 0, 0, 0, 0, "imx_std_netzero_ready"};
static Val c_imx_std_netzero_last_error() {
g_cur_line = 173;return g_imx_std_netzero___err;
return v_null();
}
static Val wrap_c_imx_std_netzero_last_error(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_last_error(); }
static Fn fob_c_imx_std_netzero_last_error = {wrap_c_imx_std_netzero_last_error, 0, 0, 0, 0, "imx_std_netzero_last_error"};
static Val c_imx_std_netzero_total_sent() {
g_cur_line = 177;return g_imx_std_netzero___sent;
return v_null();
}
static Val wrap_c_imx_std_netzero_total_sent(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_total_sent(); }
static Fn fob_c_imx_std_netzero_total_sent = {wrap_c_imx_std_netzero_total_sent, 0, 0, 0, 0, "imx_std_netzero_total_sent"};
static Val c_imx_std_netzero_total_recvd() {
g_cur_line = 181;return g_imx_std_netzero___recvd;
return v_null();
}
static Val wrap_c_imx_std_netzero_total_recvd(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_total_recvd(); }
static Fn fob_c_imx_std_netzero_total_recvd = {wrap_c_imx_std_netzero_total_recvd, 0, 0, 0, 0, "imx_std_netzero_total_recvd"};
static Val c_imx_std_netzero__ip_parts(Val p0) {
Val *l_host = rt_box_new(p0);
Val *l_h = rt_box_new(v_null());
Val *l_ps = rt_box_new(v_null());
g_cur_line = 187;l_h = rt_box_new(rt_tostr((*l_host)));
g_cur_line = 188;if (rt_truth(rt_cmp(rt_len((*l_h)), v_int(0), "=="))) {
g_cur_line = 189;return rt_arr_of(4, v_int(127), v_int(0), v_int(0), v_int(1));
}
g_cur_line = 191;l_ps = rt_box_new(({ rt_trace_push("imx_std_netzero__split", 192); Val _tr = c_imx_std_netzero__split((*l_h), v_str_lit(".")); rt_trace_pop(); _tr; }));
g_cur_line = 192;if (rt_truth(rt_cmp(rt_len((*l_ps)), v_int(4), "!="))) {
g_cur_line = 193;return rt_arr_of(4, v_int(127), v_int(0), v_int(0), v_int(1));
}
g_cur_line = 195;return rt_arr_of(4, rt_to_int(rt_to_num(rt_index((*l_ps), v_int(0)))), rt_to_int(rt_to_num(rt_index((*l_ps), v_int(1)))), rt_to_int(rt_to_num(rt_index((*l_ps), v_int(2)))), rt_to_int(rt_to_num(rt_index((*l_ps), v_int(3)))));
return v_null();
}
static Val wrap_c_imx_std_netzero__ip_parts(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero__ip_parts(args[0]); }
static Fn fob_c_imx_std_netzero__ip_parts = {wrap_c_imx_std_netzero__ip_parts, 0, 0, 1, 1, "imx_std_netzero__ip_parts"};
static Val c_imx_std_netzero__digits_only(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_t = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_c = rt_box_new(v_null());
g_cur_line = 211;l_t = rt_box_new(rt_tostr((*l_s)));
g_cur_line = 212;if (rt_truth(rt_cmp(rt_len((*l_t)), v_int(0), "=="))) {
g_cur_line = 213;return v_bool(0);
}
g_cur_line = 215;l_i = rt_box_new(v_int(0));
g_cur_line = 216;while (rt_truth(rt_cmp((*l_i), rt_len((*l_t)), "<"))) {
g_cur_line = 217;l_c = rt_box_new(({ Val _ib9[1] = {rt_strcut((*l_t), (*l_i), rt_add((*l_i), v_int(1)))}; rt_builtin_call("ord", _ib9, 1); }));
g_cur_line = 218;if (rt_truth(({ Val _or1 = (rt_cmp((*l_c), v_int(48), "<")); rt_truth(_or1) ? _or1 : (rt_cmp((*l_c), v_int(57), ">")); }))) {
g_cur_line = 219;return v_bool(0);
}
g_cur_line = 221;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 223;return v_bool(1);
return v_null();
}
static Val wrap_c_imx_std_netzero__digits_only(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero__digits_only(args[0]); }
static Fn fob_c_imx_std_netzero__digits_only = {wrap_c_imx_std_netzero__digits_only, 0, 0, 1, 1, "imx_std_netzero__digits_only"};
static Val c_imx_std_netzero_is_ipv4(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_ps = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 227;l_ps = rt_box_new(({ rt_trace_push("imx_std_netzero__split", 228); Val _tr = c_imx_std_netzero__split(rt_tostr((*l_s)), v_str_lit(".")); rt_trace_pop(); _tr; }));
g_cur_line = 228;if (rt_truth(rt_cmp(rt_len((*l_ps)), v_int(4), "!="))) {
g_cur_line = 229;return v_bool(0);
}
g_cur_line = 231;l_i = rt_box_new(v_int(0));
g_cur_line = 232;while (rt_truth(rt_cmp((*l_i), v_int(4), "<"))) {
g_cur_line = 233;if (rt_truth(rt_not(({ rt_trace_push("imx_std_netzero__digits_only", 234); Val _tr = c_imx_std_netzero__digits_only(rt_index((*l_ps), (*l_i))); rt_trace_pop(); _tr; })))) {
g_cur_line = 234;return v_bool(0);
}
g_cur_line = 236;if (rt_truth(rt_cmp(rt_to_int(rt_to_num(rt_index((*l_ps), (*l_i)))), v_int(255), ">"))) {
g_cur_line = 237;return v_bool(0);
}
g_cur_line = 239;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 241;return v_bool(1);
return v_null();
}
static Val wrap_c_imx_std_netzero_is_ipv4(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_is_ipv4(args[0]); }
static Fn fob_c_imx_std_netzero_is_ipv4 = {wrap_c_imx_std_netzero_is_ipv4, 0, 0, 1, 1, "imx_std_netzero_is_ipv4"};
static Val c_imx_std_netzero__r64(Val p0) {
Val *l_a = rt_box_new(p0);
Val *l_v = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 246;l_v = rt_box_new(v_int(0));
g_cur_line = 247;l_i = rt_box_new(v_int(7));
g_cur_line = 248;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_i != NULL && (*l_i).t == V_INT) {
long long _f_i = (*l_i).i;
while ((_f_i >= 0LL)) {
(*l_i) = v_int(_f_i);
g_cur_line = 249;
(*l_v) = rt_add(rt_mul((*l_v), v_int(256)), ({ rt_trace_push("imx_std_netzero__r8", 250); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_a))), (*l_i))); rt_trace_pop(); _tr; }));
g_cur_line = 250;
{ long long _a = _f_i, _b = 1LL; unsigned long long _w = (unsigned long long)_a - (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _b) & (_a ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（减法）"); _f_i = _r; }
}
if (_fdv == 0) {
(*l_i) = v_int(_f_i);
}
}
while (rt_truth(rt_cmp((*l_i), v_int(0), ">="))) {
g_cur_line = 249;(*l_v) = rt_add(rt_mul((*l_v), v_int(256)), ({ rt_trace_push("imx_std_netzero__r8", 250); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_a))), (*l_i))); rt_trace_pop(); _tr; }));
g_cur_line = 250;(*l_i) = rt_sub((*l_i), v_int(1));
}
}
g_cur_line = 252;return (*l_v);
return v_null();
}
static Val wrap_c_imx_std_netzero__r64(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero__r64(args[0]); }
static Fn fob_c_imx_std_netzero__r64 = {wrap_c_imx_std_netzero__r64, 0, 0, 1, 1, "imx_std_netzero__r64"};
static Val c_imx_std_netzero_resolve4(Val p0) {
Val *l_host = rt_box_new(p0);
Val *l_h = rt_box_new(v_null());
Val *l_hints = rt_box_new(v_null());
Val *l_slot = rt_box_new(v_null());
Val *l_r = rt_box_new(v_null());
Val *l_first = rt_box_new(v_null());
Val *l_text = rt_box_new(v_null());
Val *l_sa = rt_box_new(v_null());
g_cur_line = 258;l_h = rt_box_new(rt_tostr((*l_host)));
g_cur_line = 259;if (rt_truth(rt_cmp(rt_len((*l_h)), v_int(0), "=="))) {
g_cur_line = 260;return v_str_lit("127.0.0.1");
}
g_cur_line = 262;if (rt_truth(({ rt_trace_push("imx_std_netzero_is_ipv4", 263); Val _tr = c_imx_std_netzero_is_ipv4((*l_h)); rt_trace_pop(); _tr; }))) {
g_cur_line = 263;return (*l_h);
}
g_cur_line = 265;({ rt_trace_push("imx_std_netzero_startup", 266); Val _tr = c_imx_std_netzero_startup(); rt_trace_pop(); _tr; });
g_cur_line = 266;l_hints = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 267); Val _tr = c_imx_std_netzero__alloc(v_int(64)); rt_trace_pop(); _tr; }));
g_cur_line = 267;({ rt_trace_push("imx_std_netzero__w32", 268); Val _tr = c_imx_std_netzero__w32(rt_add(rt_to_int(rt_to_num((*l_hints))), v_int(0)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 268;({ rt_trace_push("imx_std_netzero__w32", 269); Val _tr = c_imx_std_netzero__w32(rt_add(rt_to_int(rt_to_num((*l_hints))), v_int(4)), v_int(2)); rt_trace_pop(); _tr; });
g_cur_line = 269;({ rt_trace_push("imx_std_netzero__w32", 270); Val _tr = c_imx_std_netzero__w32(rt_add(rt_to_int(rt_to_num((*l_hints))), v_int(8)), v_int(1)); rt_trace_pop(); _tr; });
g_cur_line = 270;({ rt_trace_push("imx_std_netzero__w32", 271); Val _tr = c_imx_std_netzero__w32(rt_add(rt_to_int(rt_to_num((*l_hints))), v_int(12)), v_int(6)); rt_trace_pop(); _tr; });
g_cur_line = 271;({ rt_trace_push("imx_std_netzero__w32", 272); Val _tr = c_imx_std_netzero__w32(rt_add(rt_to_int(rt_to_num((*l_hints))), v_int(16)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 272;({ rt_trace_push("imx_std_netzero__w32", 273); Val _tr = c_imx_std_netzero__w32(rt_add(rt_to_int(rt_to_num((*l_hints))), v_int(20)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 273;l_slot = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 274); Val _tr = c_imx_std_netzero__alloc(v_int(16)); rt_trace_pop(); _tr; }));
g_cur_line = 274;({ rt_trace_push("imx_std_netzero__w32", 275); Val _tr = c_imx_std_netzero__w32(rt_to_int(rt_to_num((*l_slot))), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 275;({ rt_trace_push("imx_std_netzero__w32", 276); Val _tr = c_imx_std_netzero__w32(rt_add(rt_to_int(rt_to_num((*l_slot))), v_int(4)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 276;l_r = rt_box_new(rt_to_int(rt_to_num(({ Val _ib10[5] = {g_imx_std_netzero_W32, v_str_lit("getaddrinfo"), rt_arr_of(4, (*l_h), v_str_lit("0"), rt_to_int(rt_to_num((*l_hints))), rt_to_int(rt_to_num((*l_slot)))), v_str_lit("int32"), rt_arr_of(4, v_str_lit("cstr"), v_str_lit("cstr"), v_str_lit("int64"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib10, 5); }))));
g_cur_line = 277;if (rt_truth(rt_cmp((*l_r), v_int(0), "!="))) {
g_cur_line = 278;g_imx_std_netzero___err = (*l_r);
g_cur_line = 279;({ rt_trace_push("imx_std_netzero__free", 280); Val _tr = c_imx_std_netzero__free((*l_hints)); rt_trace_pop(); _tr; });
g_cur_line = 280;({ rt_trace_push("imx_std_netzero__free", 281); Val _tr = c_imx_std_netzero__free((*l_slot)); rt_trace_pop(); _tr; });
g_cur_line = 281;return v_str_lit("");
}
g_cur_line = 283;l_first = rt_box_new(({ rt_trace_push("imx_std_netzero__r64", 284); Val _tr = c_imx_std_netzero__r64((*l_slot)); rt_trace_pop(); _tr; }));
g_cur_line = 284;l_text = rt_box_new(v_str_lit(""));
g_cur_line = 285;if (rt_truth(rt_cmp((*l_first), v_int(0), ">"))) {
g_cur_line = 286;l_sa = rt_box_new(({ rt_trace_push("imx_std_netzero__r64", 287); Val _tr = c_imx_std_netzero__r64(rt_add(rt_to_int(rt_to_num((*l_first))), v_int(32))); rt_trace_pop(); _tr; }));
g_cur_line = 287;if (rt_truth(rt_cmp((*l_sa), v_int(0), ">"))) {
g_cur_line = 288;(*l_text) = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_tostr(({ rt_trace_push("imx_std_netzero__r8", 288); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(4))); rt_trace_pop(); _tr; })), v_str_lit(".")), rt_tostr(({ rt_trace_push("imx_std_netzero__r8", 288); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(5))); rt_trace_pop(); _tr; }))), v_str_lit(".")), rt_tostr(({ rt_trace_push("imx_std_netzero__r8", 288); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(6))); rt_trace_pop(); _tr; }))), v_str_lit(".")), rt_tostr(({ rt_trace_push("imx_std_netzero__r8", 288); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(7))); rt_trace_pop(); _tr; })));
}
g_cur_line = 290;({ Val _ib11[5] = {g_imx_std_netzero_W32, v_str_lit("freeaddrinfo"), rt_arr_of(1, rt_to_int(rt_to_num((*l_first)))), v_str_lit("void"), rt_arr_of(1, v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib11, 5); });
}
g_cur_line = 292;({ rt_trace_push("imx_std_netzero__free", 293); Val _tr = c_imx_std_netzero__free((*l_hints)); rt_trace_pop(); _tr; });
g_cur_line = 293;({ rt_trace_push("imx_std_netzero__free", 294); Val _tr = c_imx_std_netzero__free((*l_slot)); rt_trace_pop(); _tr; });
g_cur_line = 294;return (*l_text);
return v_null();
}
static Val wrap_c_imx_std_netzero_resolve4(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_resolve4(args[0]); }
static Fn fob_c_imx_std_netzero_resolve4 = {wrap_c_imx_std_netzero_resolve4, 0, 0, 1, 1, "imx_std_netzero_resolve4"};
static Val c_imx_std_netzero_listen4(Val p0, Val p1, Val p2) {
Val *l_host = rt_box_new(p0);
Val *l_port = rt_box_new(p1);
Val *l_backlog = rt_box_new(p2);
Val *l_ip = rt_box_new(v_null());
Val *l_s = rt_box_new(v_null());
Val *l_one = rt_box_new(v_null());
Val *l_sa = rt_box_new(v_null());
Val *l_br = rt_box_new(v_null());
Val *l_bl = rt_box_new(v_null());
Val *l_lr = rt_box_new(v_null());
g_cur_line = 299;({ rt_trace_push("imx_std_netzero_startup", 300); Val _tr = c_imx_std_netzero_startup(); rt_trace_pop(); _tr; });
g_cur_line = 300;l_ip = rt_box_new(({ rt_trace_push("imx_std_netzero__ip_parts", 301); Val _tr = c_imx_std_netzero__ip_parts((*l_host)); rt_trace_pop(); _tr; }));
g_cur_line = 301;l_s = rt_box_new(rt_to_int(rt_to_num(({ Val _ib12[5] = {g_imx_std_netzero_W32, v_str_lit("socket"), rt_arr_of(3, v_int(2), v_int(1), v_int(6)), v_str_lit("int64"), rt_arr_of(3, v_str_lit("int32"), v_str_lit("int32"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib12, 5); }))));
g_cur_line = 302;if (rt_truth(rt_cmp((*l_s), v_int(0), "<"))) {
g_cur_line = 303;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib13[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib13, 5); })));
g_cur_line = 304;return rt_neg(v_int(1));
}
g_cur_line = 306;l_one = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 307); Val _tr = c_imx_std_netzero__alloc(v_int(16)); rt_trace_pop(); _tr; }));
g_cur_line = 307;({ rt_trace_push("imx_std_netzero__w8", 308); Val _tr = c_imx_std_netzero__w8((*l_one), v_int(1)); rt_trace_pop(); _tr; });
g_cur_line = 308;({ rt_trace_push("imx_std_netzero__w8", 309); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_one))), v_int(1)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 309;({ rt_trace_push("imx_std_netzero__w8", 310); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_one))), v_int(2)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 310;({ rt_trace_push("imx_std_netzero__w8", 311); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_one))), v_int(3)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 311;({ Val _ib14[5] = {g_imx_std_netzero_W32, v_str_lit("setsockopt"), rt_arr_of(5, rt_to_int(rt_to_num((*l_s))), v_int(65535), v_int(4), rt_to_int(rt_to_num((*l_one))), v_int(4)), v_str_lit("int32"), rt_arr_of(5, v_str_lit("int64"), v_str_lit("int32"), v_str_lit("int32"), v_str_lit("int64"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib14, 5); });
g_cur_line = 312;({ rt_trace_push("imx_std_netzero__free", 313); Val _tr = c_imx_std_netzero__free((*l_one)); rt_trace_pop(); _tr; });
g_cur_line = 313;l_sa = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 314); Val _tr = c_imx_std_netzero__alloc(v_int(16)); rt_trace_pop(); _tr; }));
g_cur_line = 314;({ rt_trace_push("imx_std_netzero__w8", 315); Val _tr = c_imx_std_netzero__w8((*l_sa), v_int(2)); rt_trace_pop(); _tr; });
g_cur_line = 315;({ rt_trace_push("imx_std_netzero__w8", 316); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(1)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 316;({ rt_trace_push("imx_std_netzero__w8", 317); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(2)), rt_mod(rt_idiv(rt_to_int(rt_to_num((*l_port))), v_int(256)), v_int(256))); rt_trace_pop(); _tr; });
g_cur_line = 317;({ rt_trace_push("imx_std_netzero__w8", 318); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(3)), rt_mod(rt_to_int(rt_to_num((*l_port))), v_int(256))); rt_trace_pop(); _tr; });
g_cur_line = 318;({ rt_trace_push("imx_std_netzero__w8", 319); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(4)), rt_index((*l_ip), v_int(0))); rt_trace_pop(); _tr; });
g_cur_line = 319;({ rt_trace_push("imx_std_netzero__w8", 320); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(5)), rt_index((*l_ip), v_int(1))); rt_trace_pop(); _tr; });
g_cur_line = 320;({ rt_trace_push("imx_std_netzero__w8", 321); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(6)), rt_index((*l_ip), v_int(2))); rt_trace_pop(); _tr; });
g_cur_line = 321;({ rt_trace_push("imx_std_netzero__w8", 322); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(7)), rt_index((*l_ip), v_int(3))); rt_trace_pop(); _tr; });
g_cur_line = 322;({ rt_trace_push("imx_std_netzero__w8", 323); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(8)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 323;({ rt_trace_push("imx_std_netzero__w8", 324); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(9)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 324;({ rt_trace_push("imx_std_netzero__w8", 325); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(10)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 325;({ rt_trace_push("imx_std_netzero__w8", 326); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(11)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 326;l_br = rt_box_new(rt_to_int(rt_to_num(({ Val _ib15[5] = {g_imx_std_netzero_W32, v_str_lit("bind"), rt_arr_of(3, rt_to_int(rt_to_num((*l_s))), rt_to_int(rt_to_num((*l_sa))), v_int(16)), v_str_lit("int32"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib15, 5); }))));
g_cur_line = 327;({ rt_trace_push("imx_std_netzero__free", 328); Val _tr = c_imx_std_netzero__free((*l_sa)); rt_trace_pop(); _tr; });
g_cur_line = 328;if (rt_truth(rt_cmp((*l_br), v_int(0), "!="))) {
g_cur_line = 329;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib16[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib16, 5); })));
g_cur_line = 330;({ Val _ib17[5] = {g_imx_std_netzero_W32, v_str_lit("closesocket"), rt_arr_of(1, rt_to_int(rt_to_num((*l_s)))), v_str_lit("int32"), rt_arr_of(1, v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib17, 5); });
g_cur_line = 331;return rt_neg(v_int(1));
}
g_cur_line = 333;l_bl = rt_box_new(rt_to_int(rt_to_num((*l_backlog))));
g_cur_line = 334;if (rt_truth(rt_cmp((*l_bl), v_int(0), "<="))) {
g_cur_line = 335;(*l_bl) = v_int(128);
}
g_cur_line = 337;l_lr = rt_box_new(rt_to_int(rt_to_num(({ Val _ib18[5] = {g_imx_std_netzero_W32, v_str_lit("listen"), rt_arr_of(2, rt_to_int(rt_to_num((*l_s))), (*l_bl)), v_str_lit("int32"), rt_arr_of(2, v_str_lit("int64"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib18, 5); }))));
g_cur_line = 338;if (rt_truth(rt_cmp((*l_lr), v_int(0), "!="))) {
g_cur_line = 339;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib19[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib19, 5); })));
g_cur_line = 340;({ Val _ib20[5] = {g_imx_std_netzero_W32, v_str_lit("closesocket"), rt_arr_of(1, rt_to_int(rt_to_num((*l_s)))), v_str_lit("int32"), rt_arr_of(1, v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib20, 5); });
g_cur_line = 341;return rt_neg(v_int(1));
}
g_cur_line = 343;return (*l_s);
return v_null();
}
static Val wrap_c_imx_std_netzero_listen4(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_listen4(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_netzero_listen4 = {wrap_c_imx_std_netzero_listen4, 0, 0, 3, 3, "imx_std_netzero_listen4"};
static Val c_imx_std_netzero_bound_port(Val p0) {
Val *l_srv = rt_box_new(p0);
Val *l_sa = rt_box_new(v_null());
Val *l_p = rt_box_new(v_null());
g_cur_line = 348;l_sa = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 349); Val _tr = c_imx_std_netzero__alloc(v_int(16)); rt_trace_pop(); _tr; }));
g_cur_line = 349;({ rt_trace_push("imx_std_netzero__w32", 350); Val _tr = c_imx_std_netzero__w32(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(12)), v_int(16)); rt_trace_pop(); _tr; });
g_cur_line = 350;({ Val _ib21[5] = {g_imx_std_netzero_W32, v_str_lit("getsockname"), rt_arr_of(3, rt_to_int(rt_to_num((*l_srv))), rt_to_int(rt_to_num((*l_sa))), rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(12))), v_str_lit("int32"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib21, 5); });
g_cur_line = 351;l_p = rt_box_new(rt_add(rt_mul(({ rt_trace_push("imx_std_netzero__r8", 351); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(2))); rt_trace_pop(); _tr; }), v_int(256)), ({ rt_trace_push("imx_std_netzero__r8", 352); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(3))); rt_trace_pop(); _tr; })));
g_cur_line = 352;({ rt_trace_push("imx_std_netzero__free", 353); Val _tr = c_imx_std_netzero__free((*l_sa)); rt_trace_pop(); _tr; });
g_cur_line = 353;return (*l_p);
return v_null();
}
static Val wrap_c_imx_std_netzero_bound_port(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_bound_port(args[0]); }
static Fn fob_c_imx_std_netzero_bound_port = {wrap_c_imx_std_netzero_bound_port, 0, 0, 1, 1, "imx_std_netzero_bound_port"};
static Val c_imx_std_netzero_accept_conn(Val p0) {
Val *l_srv = rt_box_new(p0);
Val *l_c = rt_box_new(v_null());
g_cur_line = 358;l_c = rt_box_new(rt_to_int(rt_to_num(({ Val _ib22[5] = {g_imx_std_netzero_W32, v_str_lit("accept"), rt_arr_of(3, rt_to_int(rt_to_num((*l_srv))), v_int(0), v_int(0)), v_str_lit("int64"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib22, 5); }))));
g_cur_line = 359;if (rt_truth(rt_cmp((*l_c), v_int(0), "<"))) {
g_cur_line = 360;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib23[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib23, 5); })));
}
g_cur_line = 362;return (*l_c);
return v_null();
}
static Val wrap_c_imx_std_netzero_accept_conn(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_accept_conn(args[0]); }
static Fn fob_c_imx_std_netzero_accept_conn = {wrap_c_imx_std_netzero_accept_conn, 0, 0, 1, 1, "imx_std_netzero_accept_conn"};
static Val c_imx_std_netzero_close_conn(Val p0) {
Val *l_c = rt_box_new(p0);
g_cur_line = 366;if (rt_truth(rt_cmp(rt_to_int(rt_to_num((*l_c))), v_int(0), ">="))) {
g_cur_line = 367;({ Val _ib24[5] = {g_imx_std_netzero_W32, v_str_lit("closesocket"), rt_arr_of(1, rt_to_int(rt_to_num((*l_c)))), v_str_lit("int32"), rt_arr_of(1, v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib24, 5); });
}
g_cur_line = 369;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_netzero_close_conn(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_close_conn(args[0]); }
static Fn fob_c_imx_std_netzero_close_conn = {wrap_c_imx_std_netzero_close_conn, 0, 0, 1, 1, "imx_std_netzero_close_conn"};
static Val c_imx_std_netzero_close_srv(Val p0) {
Val *l_s = rt_box_new(p0);
g_cur_line = 373;return ({ rt_trace_push("imx_std_netzero_close_conn", 381); Val _tr = c_imx_std_netzero_close_conn((*l_s)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_netzero_close_srv(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_close_srv(args[0]); }
static Fn fob_c_imx_std_netzero_close_srv = {wrap_c_imx_std_netzero_close_srv, 0, 0, 1, 1, "imx_std_netzero_close_srv"};
static Val c_imx_std_netzero_connect4(Val p0, Val p1) {
Val *l_host = rt_box_new(p0);
Val *l_port = rt_box_new(p1);
Val *l_ipText = rt_box_new(v_null());
Val *l_ip = rt_box_new(v_null());
Val *l_s = rt_box_new(v_null());
Val *l_sa = rt_box_new(v_null());
Val *l_br = rt_box_new(v_null());
g_cur_line = 382;({ rt_trace_push("imx_std_netzero_startup", 383); Val _tr = c_imx_std_netzero_startup(); rt_trace_pop(); _tr; });
g_cur_line = 383;l_ipText = rt_box_new(({ rt_trace_push("imx_std_netzero_resolve4", 384); Val _tr = c_imx_std_netzero_resolve4((*l_host)); rt_trace_pop(); _tr; }));
g_cur_line = 384;if (rt_truth(rt_cmp(rt_len((*l_ipText)), v_int(0), "=="))) {
g_cur_line = 385;return rt_neg(v_int(1));
}
g_cur_line = 387;l_ip = rt_box_new(({ rt_trace_push("imx_std_netzero__ip_parts", 388); Val _tr = c_imx_std_netzero__ip_parts((*l_ipText)); rt_trace_pop(); _tr; }));
g_cur_line = 388;l_s = rt_box_new(rt_to_int(rt_to_num(({ Val _ib25[5] = {g_imx_std_netzero_W32, v_str_lit("socket"), rt_arr_of(3, v_int(2), v_int(1), v_int(6)), v_str_lit("int64"), rt_arr_of(3, v_str_lit("int32"), v_str_lit("int32"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib25, 5); }))));
g_cur_line = 389;if (rt_truth(rt_cmp((*l_s), v_int(0), "<"))) {
g_cur_line = 390;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib26[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib26, 5); })));
g_cur_line = 391;return rt_neg(v_int(1));
}
g_cur_line = 393;l_sa = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 394); Val _tr = c_imx_std_netzero__alloc(v_int(16)); rt_trace_pop(); _tr; }));
g_cur_line = 394;({ rt_trace_push("imx_std_netzero__w8", 395); Val _tr = c_imx_std_netzero__w8((*l_sa), v_int(2)); rt_trace_pop(); _tr; });
g_cur_line = 395;({ rt_trace_push("imx_std_netzero__w8", 396); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(1)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 396;({ rt_trace_push("imx_std_netzero__w8", 397); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(2)), rt_mod(rt_idiv(rt_to_int(rt_to_num((*l_port))), v_int(256)), v_int(256))); rt_trace_pop(); _tr; });
g_cur_line = 397;({ rt_trace_push("imx_std_netzero__w8", 398); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(3)), rt_mod(rt_to_int(rt_to_num((*l_port))), v_int(256))); rt_trace_pop(); _tr; });
g_cur_line = 398;({ rt_trace_push("imx_std_netzero__w8", 399); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(4)), rt_index((*l_ip), v_int(0))); rt_trace_pop(); _tr; });
g_cur_line = 399;({ rt_trace_push("imx_std_netzero__w8", 400); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(5)), rt_index((*l_ip), v_int(1))); rt_trace_pop(); _tr; });
g_cur_line = 400;({ rt_trace_push("imx_std_netzero__w8", 401); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(6)), rt_index((*l_ip), v_int(2))); rt_trace_pop(); _tr; });
g_cur_line = 401;({ rt_trace_push("imx_std_netzero__w8", 402); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(7)), rt_index((*l_ip), v_int(3))); rt_trace_pop(); _tr; });
g_cur_line = 402;({ rt_trace_push("imx_std_netzero__w8", 403); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(8)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 403;({ rt_trace_push("imx_std_netzero__w8", 404); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(9)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 404;({ rt_trace_push("imx_std_netzero__w8", 405); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(10)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 405;({ rt_trace_push("imx_std_netzero__w8", 406); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(11)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 406;l_br = rt_box_new(rt_to_int(rt_to_num(({ Val _ib27[5] = {g_imx_std_netzero_W32, v_str_lit("connect"), rt_arr_of(3, rt_to_int(rt_to_num((*l_s))), rt_to_int(rt_to_num((*l_sa))), v_int(16)), v_str_lit("int32"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib27, 5); }))));
g_cur_line = 407;({ rt_trace_push("imx_std_netzero__free", 408); Val _tr = c_imx_std_netzero__free((*l_sa)); rt_trace_pop(); _tr; });
g_cur_line = 408;if (rt_truth(rt_cmp((*l_br), v_int(0), "!="))) {
g_cur_line = 409;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib28[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib28, 5); })));
g_cur_line = 410;({ Val _ib29[5] = {g_imx_std_netzero_W32, v_str_lit("closesocket"), rt_arr_of(1, rt_to_int(rt_to_num((*l_s)))), v_str_lit("int32"), rt_arr_of(1, v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib29, 5); });
g_cur_line = 411;return rt_neg(v_int(1));
}
g_cur_line = 413;return (*l_s);
return v_null();
}
static Val wrap_c_imx_std_netzero_connect4(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_connect4(args[0], args[1]); }
static Fn fob_c_imx_std_netzero_connect4 = {wrap_c_imx_std_netzero_connect4, 0, 0, 2, 2, "imx_std_netzero_connect4"};
static Val c_imx_std_netzero__r32(Val p0) {
Val *l_a = rt_box_new(p0);
g_cur_line = 418;return rt_add(rt_add(rt_add(({ rt_trace_push("imx_std_netzero__r8", 418); Val _tr = c_imx_std_netzero__r8(rt_to_int(rt_to_num((*l_a)))); rt_trace_pop(); _tr; }), rt_mul(({ rt_trace_push("imx_std_netzero__r8", 418); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_a))), v_int(1))); rt_trace_pop(); _tr; }), v_int(256))), rt_mul(({ rt_trace_push("imx_std_netzero__r8", 418); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_a))), v_int(2))); rt_trace_pop(); _tr; }), v_int(65536))), rt_mul(({ rt_trace_push("imx_std_netzero__r8", 418); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_a))), v_int(3))); rt_trace_pop(); _tr; }), v_int(16777216)));
return v_null();
}
static Val wrap_c_imx_std_netzero__r32(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero__r32(args[0]); }
static Fn fob_c_imx_std_netzero__r32 = {wrap_c_imx_std_netzero__r32, 0, 0, 1, 1, "imx_std_netzero__r32"};
static Val c_imx_std_netzero_connect4_nb(Val p0, Val p1) {
Val *l_host = rt_box_new(p0);
Val *l_port = rt_box_new(p1);
Val *l_out = rt_box_new(v_null());
Val *l_ipText = rt_box_new(v_null());
Val *l_ip = rt_box_new(v_null());
Val *l_s = rt_box_new(v_null());
Val *l_sa = rt_box_new(v_null());
Val *l_br = rt_box_new(v_null());
Val *l_e = rt_box_new(v_null());
g_cur_line = 431;l_out = rt_box_new(rt_dict_of(3, v_str_lit("fd"), rt_neg(v_int(1)), v_str_lit("pending"), v_bool(0), v_str_lit("err"), v_int(0)));
g_cur_line = 432;({ rt_trace_push("imx_std_netzero_startup", 433); Val _tr = c_imx_std_netzero_startup(); rt_trace_pop(); _tr; });
g_cur_line = 433;l_ipText = rt_box_new(({ rt_trace_push("imx_std_netzero_resolve4", 434); Val _tr = c_imx_std_netzero_resolve4((*l_host)); rt_trace_pop(); _tr; }));
g_cur_line = 434;if (rt_truth(rt_cmp(rt_len((*l_ipText)), v_int(0), "=="))) {
g_cur_line = 435;rt_arr_set((*l_out), v_str_lit("err"), g_imx_std_netzero___err);
g_cur_line = 436;return (*l_out);
}
g_cur_line = 438;l_ip = rt_box_new(({ rt_trace_push("imx_std_netzero__ip_parts", 439); Val _tr = c_imx_std_netzero__ip_parts((*l_ipText)); rt_trace_pop(); _tr; }));
g_cur_line = 439;l_s = rt_box_new(rt_to_int(rt_to_num(({ Val _ib30[5] = {g_imx_std_netzero_W32, v_str_lit("socket"), rt_arr_of(3, v_int(2), v_int(1), v_int(6)), v_str_lit("int64"), rt_arr_of(3, v_str_lit("int32"), v_str_lit("int32"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib30, 5); }))));
g_cur_line = 440;if (rt_truth(rt_cmp((*l_s), v_int(0), "<"))) {
g_cur_line = 441;rt_arr_set((*l_out), v_str_lit("err"), rt_to_int(rt_to_num(({ Val _ib31[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib31, 5); }))));
g_cur_line = 442;return (*l_out);
}
g_cur_line = 444;({ rt_trace_push("imx_std_netzero_set_nonblock", 445); Val _tr = c_imx_std_netzero_set_nonblock((*l_s)); rt_trace_pop(); _tr; });
g_cur_line = 445;l_sa = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 446); Val _tr = c_imx_std_netzero__alloc(v_int(16)); rt_trace_pop(); _tr; }));
g_cur_line = 446;({ rt_trace_push("imx_std_netzero__w8", 447); Val _tr = c_imx_std_netzero__w8((*l_sa), v_int(2)); rt_trace_pop(); _tr; });
g_cur_line = 447;({ rt_trace_push("imx_std_netzero__w8", 448); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(1)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 448;({ rt_trace_push("imx_std_netzero__w8", 449); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(2)), rt_mod(rt_idiv(rt_to_int(rt_to_num((*l_port))), v_int(256)), v_int(256))); rt_trace_pop(); _tr; });
g_cur_line = 449;({ rt_trace_push("imx_std_netzero__w8", 450); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(3)), rt_mod(rt_to_int(rt_to_num((*l_port))), v_int(256))); rt_trace_pop(); _tr; });
g_cur_line = 450;({ rt_trace_push("imx_std_netzero__w8", 451); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(4)), rt_index((*l_ip), v_int(0))); rt_trace_pop(); _tr; });
g_cur_line = 451;({ rt_trace_push("imx_std_netzero__w8", 452); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(5)), rt_index((*l_ip), v_int(1))); rt_trace_pop(); _tr; });
g_cur_line = 452;({ rt_trace_push("imx_std_netzero__w8", 453); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(6)), rt_index((*l_ip), v_int(2))); rt_trace_pop(); _tr; });
g_cur_line = 453;({ rt_trace_push("imx_std_netzero__w8", 454); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(7)), rt_index((*l_ip), v_int(3))); rt_trace_pop(); _tr; });
g_cur_line = 454;({ rt_trace_push("imx_std_netzero__w8", 455); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(8)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 455;({ rt_trace_push("imx_std_netzero__w8", 456); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(9)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 456;({ rt_trace_push("imx_std_netzero__w8", 457); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(10)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 457;({ rt_trace_push("imx_std_netzero__w8", 458); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(11)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 458;l_br = rt_box_new(rt_to_int(rt_to_num(({ Val _ib32[5] = {g_imx_std_netzero_W32, v_str_lit("connect"), rt_arr_of(3, rt_to_int(rt_to_num((*l_s))), rt_to_int(rt_to_num((*l_sa))), v_int(16)), v_str_lit("int32"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib32, 5); }))));
g_cur_line = 461;l_e = rt_box_new(v_int(0));
g_cur_line = 462;if (rt_truth(rt_cmp((*l_br), v_int(0), "!="))) {
g_cur_line = 463;(*l_e) = rt_to_int(rt_to_num(({ Val _ib33[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib33, 5); })));
}
g_cur_line = 465;({ rt_trace_push("imx_std_netzero__free", 466); Val _tr = c_imx_std_netzero__free((*l_sa)); rt_trace_pop(); _tr; });
g_cur_line = 466;if (rt_truth(rt_cmp((*l_br), v_int(0), "!="))) {
g_cur_line = 468;if (rt_truth(({ Val _or3 = (({ Val _or2 = (rt_cmp((*l_e), v_int(10035), "==")); rt_truth(_or2) ? _or2 : (rt_cmp((*l_e), v_int(10036), "==")); })); rt_truth(_or3) ? _or3 : (rt_cmp((*l_e), v_int(10037), "==")); }))) {
g_cur_line = 469;rt_arr_set((*l_out), v_str_lit("fd"), (*l_s));
g_cur_line = 470;rt_arr_set((*l_out), v_str_lit("pending"), v_bool(1));
g_cur_line = 471;return (*l_out);
}
g_cur_line = 473;({ Val _ib34[5] = {g_imx_std_netzero_W32, v_str_lit("closesocket"), rt_arr_of(1, rt_to_int(rt_to_num((*l_s)))), v_str_lit("int32"), rt_arr_of(1, v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib34, 5); });
g_cur_line = 474;rt_arr_set((*l_out), v_str_lit("err"), (*l_e));
g_cur_line = 475;return (*l_out);
}
g_cur_line = 477;rt_arr_set((*l_out), v_str_lit("fd"), (*l_s));
g_cur_line = 478;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_netzero_connect4_nb(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_connect4_nb(args[0], args[1]); }
static Fn fob_c_imx_std_netzero_connect4_nb = {wrap_c_imx_std_netzero_connect4_nb, 0, 0, 2, 2, "imx_std_netzero_connect4_nb"};
static Val c_imx_std_netzero_so_error(Val p0) {
Val *l_c = rt_box_new(p0);
Val *l_b = rt_box_new(v_null());
Val *l_lb = rt_box_new(v_null());
Val *l_e = rt_box_new(v_null());
g_cur_line = 483;l_b = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 484); Val _tr = c_imx_std_netzero__alloc(v_int(8)); rt_trace_pop(); _tr; }));
g_cur_line = 484;({ rt_trace_push("imx_std_netzero__w32", 485); Val _tr = c_imx_std_netzero__w32((*l_b), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 485;l_lb = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 486); Val _tr = c_imx_std_netzero__alloc(v_int(8)); rt_trace_pop(); _tr; }));
g_cur_line = 486;({ rt_trace_push("imx_std_netzero__w32", 487); Val _tr = c_imx_std_netzero__w32((*l_lb), v_int(4)); rt_trace_pop(); _tr; });
g_cur_line = 487;({ Val _ib35[5] = {g_imx_std_netzero_W32, v_str_lit("getsockopt"), rt_arr_of(5, rt_to_int(rt_to_num((*l_c))), v_int(65535), v_int(4103), rt_to_int(rt_to_num((*l_b))), rt_to_int(rt_to_num((*l_lb)))), v_str_lit("int32"), rt_arr_of(5, v_str_lit("int64"), v_str_lit("int32"), v_str_lit("int32"), v_str_lit("int64"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib35, 5); });
g_cur_line = 488;l_e = rt_box_new(({ rt_trace_push("imx_std_netzero__r32", 489); Val _tr = c_imx_std_netzero__r32((*l_b)); rt_trace_pop(); _tr; }));
g_cur_line = 489;({ rt_trace_push("imx_std_netzero__free", 490); Val _tr = c_imx_std_netzero__free((*l_b)); rt_trace_pop(); _tr; });
g_cur_line = 490;({ rt_trace_push("imx_std_netzero__free", 491); Val _tr = c_imx_std_netzero__free((*l_lb)); rt_trace_pop(); _tr; });
g_cur_line = 491;return (*l_e);
return v_null();
}
static Val wrap_c_imx_std_netzero_so_error(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_so_error(args[0]); }
static Fn fob_c_imx_std_netzero_so_error = {wrap_c_imx_std_netzero_so_error, 0, 0, 1, 1, "imx_std_netzero_so_error"};
static Val c_imx_std_netzero_set_timeout_ms(Val p0, Val p1) {
Val *l_c = rt_box_new(p0);
Val *l_ms = rt_box_new(p1);
Val *l_t = rt_box_new(v_null());
g_cur_line = 494;l_t = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 495); Val _tr = c_imx_std_netzero__alloc(v_int(16)); rt_trace_pop(); _tr; }));
g_cur_line = 495;({ rt_trace_push("imx_std_netzero__w32", 496); Val _tr = c_imx_std_netzero__w32((*l_t), rt_to_int(rt_to_num((*l_ms)))); rt_trace_pop(); _tr; });
g_cur_line = 496;({ Val _ib36[5] = {g_imx_std_netzero_W32, v_str_lit("setsockopt"), rt_arr_of(5, rt_to_int(rt_to_num((*l_c))), v_int(65535), v_int(4102), rt_to_int(rt_to_num((*l_t))), v_int(4)), v_str_lit("int32"), rt_arr_of(5, v_str_lit("int64"), v_str_lit("int32"), v_str_lit("int32"), v_str_lit("int64"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib36, 5); });
g_cur_line = 497;({ rt_trace_push("imx_std_netzero__free", 498); Val _tr = c_imx_std_netzero__free((*l_t)); rt_trace_pop(); _tr; });
g_cur_line = 498;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_netzero_set_timeout_ms(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_set_timeout_ms(args[0], args[1]); }
static Fn fob_c_imx_std_netzero_set_timeout_ms = {wrap_c_imx_std_netzero_set_timeout_ms, 0, 0, 2, 2, "imx_std_netzero_set_timeout_ms"};
static Val c_imx_std_netzero__no_delay(Val p0) {
Val *l_c = rt_box_new(p0);
Val *l_one = rt_box_new(v_null());
g_cur_line = 502;l_one = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 503); Val _tr = c_imx_std_netzero__alloc(v_int(16)); rt_trace_pop(); _tr; }));
g_cur_line = 503;({ rt_trace_push("imx_std_netzero__w32", 504); Val _tr = c_imx_std_netzero__w32((*l_one), v_int(1)); rt_trace_pop(); _tr; });
g_cur_line = 504;({ Val _ib37[5] = {g_imx_std_netzero_W32, v_str_lit("setsockopt"), rt_arr_of(5, rt_to_int(rt_to_num((*l_c))), v_int(6), v_int(1), rt_to_int(rt_to_num((*l_one))), v_int(4)), v_str_lit("int32"), rt_arr_of(5, v_str_lit("int64"), v_str_lit("int32"), v_str_lit("int32"), v_str_lit("int64"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib37, 5); });
g_cur_line = 505;({ rt_trace_push("imx_std_netzero__free", 506); Val _tr = c_imx_std_netzero__free((*l_one)); rt_trace_pop(); _tr; });
g_cur_line = 506;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_netzero__no_delay(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero__no_delay(args[0]); }
static Fn fob_c_imx_std_netzero__no_delay = {wrap_c_imx_std_netzero__no_delay, 0, 0, 1, 1, "imx_std_netzero__no_delay"};
static Val c_imx_std_netzero_recv_str(Val p0, Val p1) {
Val *l_c = rt_box_new(p0);
Val *l_max = rt_box_new(p1);
Val *l_cap = rt_box_new(v_null());
Val *l_b = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
Val *l_s = rt_box_new(v_null());
g_cur_line = 513;l_cap = rt_box_new(rt_to_int(rt_to_num((*l_max))));
g_cur_line = 514;if (rt_truth(rt_cmp((*l_cap), v_int(0), "<="))) {
g_cur_line = 515;(*l_cap) = v_int(65536);
}
g_cur_line = 517;l_b = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 518); Val _tr = c_imx_std_netzero__alloc(rt_add((*l_cap), v_int(8))); rt_trace_pop(); _tr; }));
g_cur_line = 518;l_n = rt_box_new(rt_to_int(rt_to_num(({ Val _ib38[5] = {g_imx_std_netzero_W32, v_str_lit("recv"), rt_arr_of(4, rt_to_int(rt_to_num((*l_c))), rt_to_int(rt_to_num((*l_b))), (*l_cap), v_int(0)), v_str_lit("int32"), rt_arr_of(4, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int32"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib38, 5); }))));
g_cur_line = 519;if (rt_truth(rt_cmp((*l_n), v_int(0), "<="))) {
g_cur_line = 520;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib39[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib39, 5); })));
g_cur_line = 521;({ rt_trace_push("imx_std_netzero__free", 522); Val _tr = c_imx_std_netzero__free((*l_b)); rt_trace_pop(); _tr; });
g_cur_line = 522;return v_str_lit("");
}
g_cur_line = 524;({ rt_trace_push("imx_std_netzero__w8", 525); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_b))), (*l_n)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 525;l_s = rt_box_new(({ Val _ib40[1] = {(*l_b)}; rt_builtin_call("ffi_read_str_at", _ib40, 1); }));
g_cur_line = 526;({ rt_trace_push("imx_std_netzero__free", 527); Val _tr = c_imx_std_netzero__free((*l_b)); rt_trace_pop(); _tr; });
g_cur_line = 527;g_imx_std_netzero___recvd = rt_add(g_imx_std_netzero___recvd, (*l_n));
g_cur_line = 528;return (*l_s);
return v_null();
}
static Val wrap_c_imx_std_netzero_recv_str(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_recv_str(args[0], args[1]); }
static Fn fob_c_imx_std_netzero_recv_str = {wrap_c_imx_std_netzero_recv_str, 0, 0, 2, 2, "imx_std_netzero_recv_str"};
static Val c_imx_std_netzero_recv_at(Val p0, Val p1, Val p2) {
Val *l_c = rt_box_new(p0);
Val *l_addr = rt_box_new(p1);
Val *l_cap = rt_box_new(p2);
Val *l_n = rt_box_new(v_null());
g_cur_line = 534;l_n = rt_box_new(rt_to_int(rt_to_num(({ Val _ib41[5] = {g_imx_std_netzero_W32, v_str_lit("recv"), rt_arr_of(4, rt_to_int(rt_to_num((*l_c))), rt_to_int(rt_to_num((*l_addr))), rt_to_int(rt_to_num((*l_cap))), v_int(0)), v_str_lit("int32"), rt_arr_of(4, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int32"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib41, 5); }))));
g_cur_line = 535;if (rt_truth(rt_cmp((*l_n), v_int(0), ">"))) {
g_cur_line = 536;({ rt_trace_push("imx_std_netzero__w8", 537); Val _tr = c_imx_std_netzero__w8(rt_add(rt_to_int(rt_to_num((*l_addr))), (*l_n)), v_int(0)); rt_trace_pop(); _tr; });
}
else {
g_cur_line = 538;if (rt_truth(rt_cmp((*l_n), v_int(0), "<"))) {
g_cur_line = 539;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib42[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib42, 5); })));
}
}
g_cur_line = 542;return (*l_n);
return v_null();
}
static Val wrap_c_imx_std_netzero_recv_at(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_recv_at(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_netzero_recv_at = {wrap_c_imx_std_netzero_recv_at, 0, 0, 3, 3, "imx_std_netzero_recv_at"};
static Val c_imx_std_netzero_buf_new(Val p0) {
Val *l_n = rt_box_new(p0);
g_cur_line = 546;return ({ rt_trace_push("imx_std_netzero__alloc", 549); Val _tr = c_imx_std_netzero__alloc(rt_to_int(rt_to_num((*l_n)))); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_netzero_buf_new(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_buf_new(args[0]); }
static Fn fob_c_imx_std_netzero_buf_new = {wrap_c_imx_std_netzero_buf_new, 0, 0, 1, 1, "imx_std_netzero_buf_new"};
static Val c_imx_std_netzero_buf_free(Val p0) {
Val *l_p = rt_box_new(p0);
g_cur_line = 550;({ rt_trace_push("imx_std_netzero__free", 551); Val _tr = c_imx_std_netzero__free(rt_to_int(rt_to_num((*l_p)))); rt_trace_pop(); _tr; });
g_cur_line = 551;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_netzero_buf_free(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_buf_free(args[0]); }
static Fn fob_c_imx_std_netzero_buf_free = {wrap_c_imx_std_netzero_buf_free, 0, 0, 1, 1, "imx_std_netzero_buf_free"};
static Val c_imx_std_netzero_buf_copy(Val p0, Val p1, Val p2) {
Val *l_dst = rt_box_new(p0);
Val *l_src = rt_box_new(p1);
Val *l_n = rt_box_new(p2);
g_cur_line = 556;if (rt_truth(rt_cmp(rt_to_int(rt_to_num((*l_n))), v_int(0), ">"))) {
g_cur_line = 557;({ Val _ib43[5] = {g_imx_std_netzero_MSV, v_str_lit("memcpy"), rt_arr_of(3, rt_to_int(rt_to_num((*l_dst))), rt_to_int(rt_to_num((*l_src))), rt_to_int(rt_to_num((*l_n)))), v_str_lit("int64"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib43, 5); });
}
g_cur_line = 559;return rt_to_int(rt_to_num((*l_dst)));
return v_null();
}
static Val wrap_c_imx_std_netzero_buf_copy(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_buf_copy(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_netzero_buf_copy = {wrap_c_imx_std_netzero_buf_copy, 0, 0, 3, 3, "imx_std_netzero_buf_copy"};
static Val c_imx_std_netzero_buf_put(Val p0, Val p1, Val p2) {
Val *l_addr = rt_box_new(p0);
Val *l_off = rt_box_new(p1);
Val *l_s = rt_box_new(p2);
Val *l_t = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
g_cur_line = 565;l_t = rt_box_new(rt_tostr((*l_s)));
g_cur_line = 566;l_n = rt_box_new(({ rt_trace_push("imx_std_netzero_byte_len", 567); Val _tr = c_imx_std_netzero_byte_len((*l_t)); rt_trace_pop(); _tr; }));
g_cur_line = 567;({ Val _ib44[5] = {g_imx_std_netzero_MSV, v_str_lit("memcpy"), rt_arr_of(3, rt_add(rt_to_int(rt_to_num((*l_addr))), rt_to_int(rt_to_num((*l_off)))), (*l_t), (*l_n)), v_str_lit("int64"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("cstr"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib44, 5); });
g_cur_line = 568;return rt_add(rt_to_int(rt_to_num((*l_off))), (*l_n));
return v_null();
}
static Val wrap_c_imx_std_netzero_buf_put(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_buf_put(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_netzero_buf_put = {wrap_c_imx_std_netzero_buf_put, 0, 0, 3, 3, "imx_std_netzero_buf_put"};
static Val c_imx_std_netzero_buf_send(Val p0, Val p1, Val p2) {
Val *l_c = rt_box_new(p0);
Val *l_addr = rt_box_new(p1);
Val *l_n = rt_box_new(p2);
Val *l_total = rt_box_new(v_null());
Val *l_done = rt_box_new(v_null());
Val *l_k = rt_box_new(v_null());
g_cur_line = 573;l_total = rt_box_new(rt_to_int(rt_to_num((*l_n))));
g_cur_line = 574;l_done = rt_box_new(v_int(0));
g_cur_line = 575;while (rt_truth(rt_cmp((*l_done), (*l_total), "<"))) {
g_cur_line = 576;l_k = rt_box_new(rt_to_int(rt_to_num(({ Val _ib45[5] = {g_imx_std_netzero_W32, v_str_lit("send"), rt_arr_of(4, rt_to_int(rt_to_num((*l_c))), rt_add(rt_to_int(rt_to_num((*l_addr))), (*l_done)), rt_sub((*l_total), (*l_done)), v_int(0)), v_str_lit("int32"), rt_arr_of(4, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int32"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib45, 5); }))));
g_cur_line = 577;if (rt_truth(rt_cmp((*l_k), v_int(0), "<="))) {
g_cur_line = 578;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib46[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib46, 5); })));
g_cur_line = 579;return rt_neg(v_int(1));
}
g_cur_line = 581;(*l_done) = rt_add((*l_done), (*l_k));
}
g_cur_line = 583;g_imx_std_netzero___sent = rt_add(g_imx_std_netzero___sent, (*l_done));
g_cur_line = 584;return (*l_done);
return v_null();
}
static Val wrap_c_imx_std_netzero_buf_send(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_buf_send(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_netzero_buf_send = {wrap_c_imx_std_netzero_buf_send, 0, 0, 3, 3, "imx_std_netzero_buf_send"};
static Val c_imx_std_netzero_send_str(Val p0, Val p1) {
Val *l_c = rt_box_new(p0);
Val *l_s = rt_box_new(p1);
Val *l_t = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
Val *l_k = rt_box_new(v_null());
Val *l_b = rt_box_new(v_null());
Val *l_done = rt_box_new(v_null());
Val *l_m = rt_box_new(v_null());
g_cur_line = 594;l_t = rt_box_new(rt_tostr((*l_s)));
g_cur_line = 595;l_n = rt_box_new(({ rt_trace_push("imx_std_netzero_byte_len", 596); Val _tr = c_imx_std_netzero_byte_len((*l_t)); rt_trace_pop(); _tr; }));
g_cur_line = 596;if (rt_truth(rt_cmp((*l_n), v_int(0), "=="))) {
g_cur_line = 597;return v_int(0);
}
g_cur_line = 599;l_k = rt_box_new(rt_to_int(rt_to_num(({ Val _ib47[5] = {g_imx_std_netzero_W32, v_str_lit("send"), rt_arr_of(4, rt_to_int(rt_to_num((*l_c))), (*l_t), (*l_n), v_int(0)), v_str_lit("int32"), rt_arr_of(4, v_str_lit("int64"), v_str_lit("cstr"), v_str_lit("int32"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib47, 5); }))));
g_cur_line = 600;if (rt_truth(rt_cmp((*l_k), (*l_n), "=="))) {
g_cur_line = 601;g_imx_std_netzero___sent = rt_add(g_imx_std_netzero___sent, (*l_k));
g_cur_line = 602;return (*l_k);
}
g_cur_line = 604;if (rt_truth(rt_cmp((*l_k), v_int(0), "<="))) {
g_cur_line = 605;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib48[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib48, 5); })));
g_cur_line = 606;return rt_neg(v_int(1));
}
g_cur_line = 609;l_b = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 610); Val _tr = c_imx_std_netzero__alloc(rt_add((*l_n), v_int(8))); rt_trace_pop(); _tr; }));
g_cur_line = 610;({ rt_trace_push("imx_std_netzero_put_str", 611); Val _tr = c_imx_std_netzero_put_str((*l_b), (*l_t)); rt_trace_pop(); _tr; });
g_cur_line = 611;l_done = rt_box_new((*l_k));
g_cur_line = 612;while (rt_truth(rt_cmp((*l_done), (*l_n), "<"))) {
g_cur_line = 613;l_m = rt_box_new(rt_to_int(rt_to_num(({ Val _ib49[5] = {g_imx_std_netzero_W32, v_str_lit("send"), rt_arr_of(4, rt_to_int(rt_to_num((*l_c))), rt_add(rt_to_int(rt_to_num((*l_b))), (*l_done)), rt_sub((*l_n), (*l_done)), v_int(0)), v_str_lit("int32"), rt_arr_of(4, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int32"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib49, 5); }))));
g_cur_line = 614;if (rt_truth(rt_cmp((*l_m), v_int(0), "<="))) {
g_cur_line = 615;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib50[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib50, 5); })));
g_cur_line = 616;({ rt_trace_push("imx_std_netzero__free", 617); Val _tr = c_imx_std_netzero__free((*l_b)); rt_trace_pop(); _tr; });
g_cur_line = 617;return rt_neg(v_int(1));
}
g_cur_line = 619;(*l_done) = rt_add((*l_done), (*l_m));
}
g_cur_line = 621;({ rt_trace_push("imx_std_netzero__free", 622); Val _tr = c_imx_std_netzero__free((*l_b)); rt_trace_pop(); _tr; });
g_cur_line = 622;g_imx_std_netzero___sent = rt_add(g_imx_std_netzero___sent, (*l_done));
g_cur_line = 623;return (*l_done);
return v_null();
}
static Val wrap_c_imx_std_netzero_send_str(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_send_str(args[0], args[1]); }
static Fn fob_c_imx_std_netzero_send_str = {wrap_c_imx_std_netzero_send_str, 0, 0, 2, 2, "imx_std_netzero_send_str"};
static Val c_imx_std_netzero_peer_ip(Val p0) {
Val *l_c = rt_box_new(p0);
Val *l_sa = rt_box_new(v_null());
Val *l_r = rt_box_new(v_null());
Val *l_ip = rt_box_new(v_null());
g_cur_line = 627;l_sa = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 628); Val _tr = c_imx_std_netzero__alloc(v_int(16)); rt_trace_pop(); _tr; }));
g_cur_line = 628;({ rt_trace_push("imx_std_netzero__w32", 629); Val _tr = c_imx_std_netzero__w32(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(12)), v_int(16)); rt_trace_pop(); _tr; });
g_cur_line = 629;l_r = rt_box_new(rt_to_int(rt_to_num(({ Val _ib51[5] = {g_imx_std_netzero_W32, v_str_lit("getpeername"), rt_arr_of(3, rt_to_int(rt_to_num((*l_c))), rt_to_int(rt_to_num((*l_sa))), rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(12))), v_str_lit("int32"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib51, 5); }))));
g_cur_line = 630;if (rt_truth(rt_cmp((*l_r), v_int(0), "!="))) {
g_cur_line = 631;({ rt_trace_push("imx_std_netzero__free", 632); Val _tr = c_imx_std_netzero__free((*l_sa)); rt_trace_pop(); _tr; });
g_cur_line = 632;return v_str_lit("?");
}
g_cur_line = 634;l_ip = rt_box_new(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_tostr(({ rt_trace_push("imx_std_netzero__r8", 634); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(4))); rt_trace_pop(); _tr; })), v_str_lit(".")), rt_tostr(({ rt_trace_push("imx_std_netzero__r8", 634); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(5))); rt_trace_pop(); _tr; }))), v_str_lit(".")), rt_tostr(({ rt_trace_push("imx_std_netzero__r8", 634); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(6))); rt_trace_pop(); _tr; }))), v_str_lit(".")), rt_tostr(({ rt_trace_push("imx_std_netzero__r8", 634); Val _tr = c_imx_std_netzero__r8(rt_add(rt_to_int(rt_to_num((*l_sa))), v_int(7))); rt_trace_pop(); _tr; }))));
g_cur_line = 635;({ rt_trace_push("imx_std_netzero__free", 636); Val _tr = c_imx_std_netzero__free((*l_sa)); rt_trace_pop(); _tr; });
g_cur_line = 636;return (*l_ip);
return v_null();
}
static Val wrap_c_imx_std_netzero_peer_ip(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_peer_ip(args[0]); }
static Fn fob_c_imx_std_netzero_peer_ip = {wrap_c_imx_std_netzero_peer_ip, 0, 0, 1, 1, "imx_std_netzero_peer_ip"};
static Val c_imx_std_netzero_tune(Val p0) {
Val *l_c = rt_box_new(p0);
g_cur_line = 640;({ rt_trace_push("imx_std_netzero__no_delay", 641); Val _tr = c_imx_std_netzero__no_delay((*l_c)); rt_trace_pop(); _tr; });
g_cur_line = 641;({ rt_trace_push("imx_std_netzero_set_timeout_ms", 642); Val _tr = c_imx_std_netzero_set_timeout_ms((*l_c), v_int(15000)); rt_trace_pop(); _tr; });
g_cur_line = 642;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_netzero_tune(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_tune(args[0]); }
static Fn fob_c_imx_std_netzero_tune = {wrap_c_imx_std_netzero_tune, 0, 0, 1, 1, "imx_std_netzero_tune"};
static Val c_imx_std_netzero_set_block(Val p0) {
Val *l_c = rt_box_new(p0);
Val *l_m = rt_box_new(v_null());
Val *l_r = rt_box_new(v_null());
g_cur_line = 659;l_m = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 660); Val _tr = c_imx_std_netzero__alloc(v_int(8)); rt_trace_pop(); _tr; }));
g_cur_line = 660;({ rt_trace_push("imx_std_netzero__w32", 661); Val _tr = c_imx_std_netzero__w32((*l_m), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 661;l_r = rt_box_new(rt_to_int(rt_to_num(({ Val _ib52[5] = {g_imx_std_netzero_W32, v_str_lit("ioctlsocket"), rt_arr_of(3, rt_to_int(rt_to_num((*l_c))), v_int(2147772030), rt_to_int(rt_to_num((*l_m)))), v_str_lit("int32"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib52, 5); }))));
g_cur_line = 662;({ rt_trace_push("imx_std_netzero__free", 663); Val _tr = c_imx_std_netzero__free((*l_m)); rt_trace_pop(); _tr; });
g_cur_line = 663;if (rt_truth(rt_cmp((*l_r), v_int(0), "!="))) {
g_cur_line = 664;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib53[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib53, 5); })));
}
g_cur_line = 666;return (*l_r);
return v_null();
}
static Val wrap_c_imx_std_netzero_set_block(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_set_block(args[0]); }
static Fn fob_c_imx_std_netzero_set_block = {wrap_c_imx_std_netzero_set_block, 0, 0, 1, 1, "imx_std_netzero_set_block"};
static Val c_imx_std_netzero_alive(Val p0) {
Val *l_c = rt_box_new(p0);
Val *l_b = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
Val *l_e = rt_box_new(v_null());
g_cur_line = 670;({ rt_trace_push("imx_std_netzero_set_nonblock", 671); Val _tr = c_imx_std_netzero_set_nonblock((*l_c)); rt_trace_pop(); _tr; });
g_cur_line = 671;l_b = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 672); Val _tr = c_imx_std_netzero__alloc(v_int(8)); rt_trace_pop(); _tr; }));
g_cur_line = 672;l_n = rt_box_new(rt_to_int(rt_to_num(({ Val _ib54[5] = {g_imx_std_netzero_W32, v_str_lit("recv"), rt_arr_of(4, rt_to_int(rt_to_num((*l_c))), rt_to_int(rt_to_num((*l_b))), v_int(1), v_int(2)), v_str_lit("int32"), rt_arr_of(4, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int32"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib54, 5); }))));
g_cur_line = 675;l_e = rt_box_new(v_int(0));
g_cur_line = 676;if (rt_truth(rt_cmp((*l_n), v_int(0), "<"))) {
g_cur_line = 677;(*l_e) = rt_to_int(rt_to_num(({ Val _ib55[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib55, 5); })));
}
g_cur_line = 679;({ rt_trace_push("imx_std_netzero__free", 680); Val _tr = c_imx_std_netzero__free((*l_b)); rt_trace_pop(); _tr; });
g_cur_line = 680;({ rt_trace_push("imx_std_netzero_set_block", 681); Val _tr = c_imx_std_netzero_set_block((*l_c)); rt_trace_pop(); _tr; });
g_cur_line = 681;g_imx_std_netzero___err = (*l_e);
g_cur_line = 682;if (rt_truth(rt_cmp((*l_n), v_int(0), "=="))) {
g_cur_line = 683;return v_bool(0);
}
g_cur_line = 685;if (rt_truth(rt_cmp((*l_n), v_int(0), ">"))) {
g_cur_line = 686;return v_bool(1);
}
g_cur_line = 688;return rt_cmp((*l_e), v_int(10035), "==");
return v_null();
}
static Val wrap_c_imx_std_netzero_alive(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_alive(args[0]); }
static Fn fob_c_imx_std_netzero_alive = {wrap_c_imx_std_netzero_alive, 0, 0, 1, 1, "imx_std_netzero_alive"};
static Val c_imx_std_netzero_set_nonblock(Val p0) {
Val *l_c = rt_box_new(p0);
Val *l_m = rt_box_new(v_null());
Val *l_r = rt_box_new(v_null());
g_cur_line = 703;l_m = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 704); Val _tr = c_imx_std_netzero__alloc(v_int(8)); rt_trace_pop(); _tr; }));
g_cur_line = 704;({ rt_trace_push("imx_std_netzero__w32", 705); Val _tr = c_imx_std_netzero__w32((*l_m), v_int(1)); rt_trace_pop(); _tr; });
g_cur_line = 705;l_r = rt_box_new(rt_to_int(rt_to_num(({ Val _ib56[5] = {g_imx_std_netzero_W32, v_str_lit("ioctlsocket"), rt_arr_of(3, rt_to_int(rt_to_num((*l_c))), v_int(2147772030), rt_to_int(rt_to_num((*l_m)))), v_str_lit("int32"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib56, 5); }))));
g_cur_line = 706;({ rt_trace_push("imx_std_netzero__free", 707); Val _tr = c_imx_std_netzero__free((*l_m)); rt_trace_pop(); _tr; });
g_cur_line = 707;if (rt_truth(rt_cmp((*l_r), v_int(0), "!="))) {
g_cur_line = 708;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib57[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib57, 5); })));
}
g_cur_line = 710;return (*l_r);
return v_null();
}
static Val wrap_c_imx_std_netzero_set_nonblock(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_set_nonblock(args[0]); }
static Fn fob_c_imx_std_netzero_set_nonblock = {wrap_c_imx_std_netzero_set_nonblock, 0, 0, 1, 1, "imx_std_netzero_set_nonblock"};
static Val c_imx_std_netzero_poll_open(Val p0) {
Val *l_n = rt_box_new(p0);
Val *l_k = rt_box_new(v_null());
Val *l_b = rt_box_new(v_null());
g_cur_line = 715;l_k = rt_box_new(rt_to_int(rt_to_num((*l_n))));
g_cur_line = 716;if (rt_truth(rt_cmp((*l_k), v_int(8), "<"))) {
g_cur_line = 717;(*l_k) = v_int(8);
}
g_cur_line = 719;l_b = rt_box_new(({ rt_trace_push("imx_std_netzero__alloc", 720); Val _tr = c_imx_std_netzero__alloc(rt_add(rt_mul((*l_k), v_int(16)), v_int(64))); rt_trace_pop(); _tr; }));
g_cur_line = 720;({ Val _ib58[5] = {g_imx_std_netzero_MSV, v_str_lit("memset"), rt_arr_of(3, rt_to_int(rt_to_num((*l_b))), v_int(0), rt_mul((*l_k), v_int(16))), v_str_lit("int64"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("int64"), v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib58, 5); });
g_cur_line = 721;return (*l_b);
return v_null();
}
static Val wrap_c_imx_std_netzero_poll_open(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_poll_open(args[0]); }
static Fn fob_c_imx_std_netzero_poll_open = {wrap_c_imx_std_netzero_poll_open, 0, 0, 1, 1, "imx_std_netzero_poll_open"};
static Val c_imx_std_netzero_poll_close(Val p0) {
Val *l_buf = rt_box_new(p0);
g_cur_line = 725;return ({ rt_trace_push("imx_std_netzero__free", 729); Val _tr = c_imx_std_netzero__free((*l_buf)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_netzero_poll_close(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_poll_close(args[0]); }
static Fn fob_c_imx_std_netzero_poll_close = {wrap_c_imx_std_netzero_poll_close, 0, 0, 1, 1, "imx_std_netzero_poll_close"};
static Val c_imx_std_netzero_poll_put(Val p0, Val p1, Val p2, Val p3) {
Val *l_buf = rt_box_new(p0);
Val *l_i = rt_box_new(p1);
Val *l_s = rt_box_new(p2);
Val *l_want = rt_box_new(p3);
Val *l_base = rt_box_new(v_null());
Val *l_ev = rt_box_new(v_null());
g_cur_line = 730;l_base = rt_box_new(rt_add(rt_to_int(rt_to_num((*l_buf))), rt_mul(rt_to_int(rt_to_num((*l_i))), v_int(16))));
g_cur_line = 731;({ rt_trace_push("imx_std_netzero__w32", 732); Val _tr = c_imx_std_netzero__w32((*l_base), rt_mod(rt_to_int(rt_to_num((*l_s))), v_int(4294967296))); rt_trace_pop(); _tr; });
g_cur_line = 732;({ rt_trace_push("imx_std_netzero__w32", 733); Val _tr = c_imx_std_netzero__w32(rt_add((*l_base), v_int(4)), rt_idiv(rt_to_int(rt_to_num((*l_s))), v_int(4294967296))); rt_trace_pop(); _tr; });
g_cur_line = 733;l_ev = rt_box_new(v_int(768));
g_cur_line = 734;if (rt_truth(rt_cmp(rt_to_int(rt_to_num((*l_want))), v_int(2), "=="))) {
g_cur_line = 735;(*l_ev) = v_int(16);
}
else {
g_cur_line = 737;if (rt_truth(rt_cmp(rt_to_int(rt_to_num((*l_want))), v_int(3), "=="))) {
g_cur_line = 738;(*l_ev) = v_int(784);
}
}
g_cur_line = 741;({ rt_trace_push("imx_std_netzero__w8", 742); Val _tr = c_imx_std_netzero__w8(rt_add((*l_base), v_int(8)), rt_mod((*l_ev), v_int(256))); rt_trace_pop(); _tr; });
g_cur_line = 742;({ rt_trace_push("imx_std_netzero__w8", 743); Val _tr = c_imx_std_netzero__w8(rt_add((*l_base), v_int(9)), rt_idiv((*l_ev), v_int(256))); rt_trace_pop(); _tr; });
g_cur_line = 743;({ rt_trace_push("imx_std_netzero__w8", 744); Val _tr = c_imx_std_netzero__w8(rt_add((*l_base), v_int(10)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 744;({ rt_trace_push("imx_std_netzero__w8", 745); Val _tr = c_imx_std_netzero__w8(rt_add((*l_base), v_int(11)), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 745;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_netzero_poll_put(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_poll_put(args[0], args[1], args[2], args[3]); }
static Fn fob_c_imx_std_netzero_poll_put = {wrap_c_imx_std_netzero_poll_put, 0, 0, 4, 4, "imx_std_netzero_poll_put"};
static Val c_imx_std_netzero_poll_wait(Val p0, Val p1, Val p2) {
Val *l_buf = rt_box_new(p0);
Val *l_n = rt_box_new(p1);
Val *l_timeout_ms = rt_box_new(p2);
Val *l_r = rt_box_new(v_null());
g_cur_line = 750;l_r = rt_box_new(rt_to_int(rt_to_num(({ Val _ib59[5] = {g_imx_std_netzero_W32, v_str_lit("WSAPoll"), rt_arr_of(3, rt_to_int(rt_to_num((*l_buf))), rt_to_int(rt_to_num((*l_n))), rt_to_int(rt_to_num((*l_timeout_ms)))), v_str_lit("int32"), rt_arr_of(3, v_str_lit("int64"), v_str_lit("int32"), v_str_lit("int32"))}; rt_builtin_call("ffi_call", _ib59, 5); }))));
g_cur_line = 751;if (rt_truth(rt_cmp((*l_r), v_int(0), "<"))) {
g_cur_line = 752;g_imx_std_netzero___err = rt_to_int(rt_to_num(({ Val _ib60[5] = {g_imx_std_netzero_W32, v_str_lit("WSAGetLastError"), rt_arr_of(0), v_str_lit("int32"), rt_arr_of(0)}; rt_builtin_call("ffi_call", _ib60, 5); })));
}
g_cur_line = 754;return (*l_r);
return v_null();
}
static Val wrap_c_imx_std_netzero_poll_wait(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_poll_wait(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_netzero_poll_wait = {wrap_c_imx_std_netzero_poll_wait, 0, 0, 3, 3, "imx_std_netzero_poll_wait"};
static Val c_imx_std_netzero_poll_events(Val p0, Val p1) {
Val *l_buf = rt_box_new(p0);
Val *l_i = rt_box_new(p1);
Val *l_base = rt_box_new(v_null());
g_cur_line = 759;l_base = rt_box_new(rt_add(rt_to_int(rt_to_num((*l_buf))), rt_mul(rt_to_int(rt_to_num((*l_i))), v_int(16))));
g_cur_line = 760;return rt_add(({ rt_trace_push("imx_std_netzero__r8", 760); Val _tr = c_imx_std_netzero__r8(rt_add((*l_base), v_int(10))); rt_trace_pop(); _tr; }), rt_mul(({ rt_trace_push("imx_std_netzero__r8", 760); Val _tr = c_imx_std_netzero__r8(rt_add((*l_base), v_int(11))); rt_trace_pop(); _tr; }), v_int(256)));
return v_null();
}
static Val wrap_c_imx_std_netzero_poll_events(void *env, Val *args) {
    (void)env;
    return c_imx_std_netzero_poll_events(args[0], args[1]); }
static Fn fob_c_imx_std_netzero_poll_events = {wrap_c_imx_std_netzero_poll_events, 0, 0, 2, 2, "imx_std_netzero_poll_events"};
static Val c_imx_std_json_has_key(Val p0, Val p1) {
Val *l_d = rt_box_new(p0);
Val *l_k = rt_box_new(p1);
Val *l_x = rt_box_new(v_null());
g_cur_line = 769;l_x = rt_box_new(v_null());
{
Val _t4_a = (*l_d);
Val _t4_k = rt_iter_list(_t4_a);
for (long long _t4_i = 0; _t4_i < rt_iter_n(_t4_k); _t4_i++) {
(*l_x) = rt_iter_at(_t4_k, _t4_i);
g_cur_line = 770;if (rt_truth(rt_cmp((*l_x), (*l_k), "=="))) {
g_cur_line = 771;return v_bool(1);
}
}
}
g_cur_line = 774;return v_bool(0);
return v_null();
}
static Val wrap_c_imx_std_json_has_key(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_has_key(args[0], args[1]); }
static Fn fob_c_imx_std_json_has_key = {wrap_c_imx_std_json_has_key, 0, 0, 2, 2, "imx_std_json_has_key"};
static Val c_imx_std_json_parse(Val p0) {
Val *l_text = rt_box_new(p0);
g_cur_line = 778;return ({ Val _ib61[1] = {(*l_text)}; rt_builtin_call("json_decode", _ib61, 1); });
return v_null();
}
static Val wrap_c_imx_std_json_parse(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_parse(args[0]); }
static Fn fob_c_imx_std_json_parse = {wrap_c_imx_std_json_parse, 0, 0, 1, 1, "imx_std_json_parse"};
static Val c_imx_std_json_stringify(Val p0) {
Val *l_value = rt_box_new(p0);
g_cur_line = 782;return ({ Val _ib62[1] = {(*l_value)}; rt_builtin_call("json_encode", _ib62, 1); });
return v_null();
}
static Val wrap_c_imx_std_json_stringify(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_stringify(args[0]); }
static Fn fob_c_imx_std_json_stringify = {wrap_c_imx_std_json_stringify, 0, 0, 1, 1, "imx_std_json_stringify"};
static Val c_imx_std_json_try_parse(Val p0) {
Val *l_text = rt_box_new(p0);
Val *l_v = rt_box_new(v_null());
Val *l_e = rt_box_new(v_null());
g_cur_line = 790;l_v = rt_box_new(v_null());
g_cur_line = 791;if (setjmp(g_jmp_stack[g_jmp_n]) == 0) {
g_jmp_n++;
g_cur_line = 792;(*l_v) = ({ Val _ib63[1] = {(*l_text)}; rt_builtin_call("json_decode", _ib63, 1); });
g_jmp_n--;
} else {
g_jmp_n--;
{
l_e = rt_box_new(rt_err_obj());
g_cur_line = 794;return v_null();
}
}
g_cur_line = 796;return (*l_v);
return v_null();
}
static Val wrap_c_imx_std_json_try_parse(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_try_parse(args[0]); }
static Fn fob_c_imx_std_json_try_parse = {wrap_c_imx_std_json_try_parse, 0, 0, 1, 1, "imx_std_json_try_parse"};
static Val c_imx_std_json_is_valid(Val p0) {
Val *l_text = rt_box_new(p0);
Val *l_v = rt_box_new(v_null());
g_cur_line = 800;l_v = rt_box_new(({ rt_trace_push("imx_std_json_try_parse", 801); Val _tr = c_imx_std_json_try_parse((*l_text)); rt_trace_pop(); _tr; }));
g_cur_line = 801;return rt_cmp((*l_v), v_null(), "!=");
return v_null();
}
static Val wrap_c_imx_std_json_is_valid(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_is_valid(args[0]); }
static Fn fob_c_imx_std_json_is_valid = {wrap_c_imx_std_json_is_valid, 0, 0, 1, 1, "imx_std_json_is_valid"};
static Val c_imx_std_json_get(Val p0, Val p1, Val p2) {
Val *l_obj = rt_box_new(p0);
Val *l_key = rt_box_new(p1);
Val *l_fallback = rt_box_new(p2);
g_cur_line = 805;if (rt_truth(rt_cmp(rt_type((*l_obj)), v_str_lit("dict"), "=="))) {
g_cur_line = 806;if (rt_truth(({ rt_trace_push("imx_std_json_has_key", 807); Val _tr = c_imx_std_json_has_key((*l_obj), (*l_key)); rt_trace_pop(); _tr; }))) {
g_cur_line = 807;return rt_index((*l_obj), (*l_key));
}
}
g_cur_line = 810;return (*l_fallback);
return v_null();
}
static Val wrap_c_imx_std_json_get(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_get(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_json_get = {wrap_c_imx_std_json_get, 0, 0, 3, 3, "imx_std_json_get"};
static Val c_imx_std_json_keys_of(Val p0) {
Val *l_obj = rt_box_new(p0);
Val *l_out = rt_box_new(v_null());
Val *l_k = rt_box_new(v_null());
g_cur_line = 814;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 815;if (rt_truth(rt_cmp(rt_type((*l_obj)), v_str_lit("dict"), "!="))) {
g_cur_line = 816;return (*l_out);
}
g_cur_line = 818;l_k = rt_box_new(v_null());
{
Val _t6_a = (*l_obj);
Val _t6_k = rt_iter_list(_t6_a);
for (long long _t6_i = 0; _t6_i < rt_iter_n(_t6_k); _t6_i++) {
(*l_k) = rt_iter_at(_t6_k, _t6_i);
g_cur_line = 819;rt_arrappend((*l_out), (*l_k));
}
}
g_cur_line = 821;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_json_keys_of(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_keys_of(args[0]); }
static Fn fob_c_imx_std_json_keys_of = {wrap_c_imx_std_json_keys_of, 0, 0, 1, 1, "imx_std_json_keys_of"};
static Val c_imx_std_json_has(Val p0, Val p1) {
Val *l_obj = rt_box_new(p0);
Val *l_key = rt_box_new(p1);
g_cur_line = 825;if (rt_truth(rt_cmp(rt_type((*l_obj)), v_str_lit("dict"), "!="))) {
g_cur_line = 826;return v_bool(0);
}
g_cur_line = 828;return ({ rt_trace_push("imx_std_json_has_key", 831); Val _tr = c_imx_std_json_has_key((*l_obj), (*l_key)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_json_has(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_has(args[0], args[1]); }
static Fn fob_c_imx_std_json_has = {wrap_c_imx_std_json_has, 0, 0, 2, 2, "imx_std_json_has"};
static Val c_imx_std_json_array_len(Val p0) {
Val *l_obj = rt_box_new(p0);
g_cur_line = 832;if (rt_truth(rt_cmp(rt_type((*l_obj)), v_str_lit("list"), "=="))) {
g_cur_line = 833;return rt_len((*l_obj));
}
g_cur_line = 835;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_json_array_len(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_array_len(args[0]); }
static Fn fob_c_imx_std_json_array_len = {wrap_c_imx_std_json_array_len, 0, 0, 1, 1, "imx_std_json_array_len"};
static Val c_imx_std_json_merge(Val p0, Val p1) {
Val *l_a = rt_box_new(p0);
Val *l_b = rt_box_new(p1);
Val *l_out = rt_box_new(v_null());
Val *l_k = rt_box_new(v_null());
g_cur_line = 839;l_out = rt_box_new(rt_dict_of(0));
g_cur_line = 840;l_k = rt_box_new(v_null());
{
Val _t7_a = (*l_a);
Val _t7_k = rt_iter_list(_t7_a);
for (long long _t7_i = 0; _t7_i < rt_iter_n(_t7_k); _t7_i++) {
(*l_k) = rt_iter_at(_t7_k, _t7_i);
g_cur_line = 841;rt_arr_set((*l_out), (*l_k), rt_index((*l_a), (*l_k)));
}
}
g_cur_line = 843;l_k = rt_box_new(v_null());
{
Val _t8_a = (*l_b);
Val _t8_k = rt_iter_list(_t8_a);
for (long long _t8_i = 0; _t8_i < rt_iter_n(_t8_k); _t8_i++) {
(*l_k) = rt_iter_at(_t8_k, _t8_i);
g_cur_line = 844;rt_arr_set((*l_out), (*l_k), rt_index((*l_b), (*l_k)));
}
}
g_cur_line = 846;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_json_merge(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_merge(args[0], args[1]); }
static Fn fob_c_imx_std_json_merge = {wrap_c_imx_std_json_merge, 0, 0, 2, 2, "imx_std_json_merge"};
static Val c_imx_std_json_quote(Val p0) {
Val *l_s = rt_box_new(p0);
g_cur_line = 853;return ({ Val _ib64[1] = {(*l_s)}; rt_builtin_call("json_encode", _ib64, 1); });
return v_null();
}
static Val wrap_c_imx_std_json_quote(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_quote(args[0]); }
static Fn fob_c_imx_std_json_quote = {wrap_c_imx_std_json_quote, 0, 0, 1, 1, "imx_std_json_quote"};
static Val c_imx_std_json_dumps(Val p0) {
Val *l_v = rt_box_new(p0);
g_cur_line = 857;return ({ Val _ib65[1] = {(*l_v)}; rt_builtin_call("json_encode", _ib65, 1); });
return v_null();
}
static Val wrap_c_imx_std_json_dumps(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_dumps(args[0]); }
static Fn fob_c_imx_std_json_dumps = {wrap_c_imx_std_json_dumps, 0, 0, 1, 1, "imx_std_json_dumps"};
static Val c_imx_std_json_compact(Val p0) {
Val *l_v = rt_box_new(p0);
g_cur_line = 861;return ({ Val _ib66[1] = {(*l_v)}; rt_builtin_call("json_encode", _ib66, 1); });
return v_null();
}
static Val wrap_c_imx_std_json_compact(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_compact(args[0]); }
static Fn fob_c_imx_std_json_compact = {wrap_c_imx_std_json_compact, 0, 0, 1, 1, "imx_std_json_compact"};
static Val c_imx_std_json_pad_of(Val p0) {
Val *l_n = rt_box_new(p0);
Val *l_p = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 865;l_p = rt_box_new(v_str_lit(""));
g_cur_line = 866;l_i = rt_box_new(v_int(0));
g_cur_line = 867;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_i != NULL && (*l_i).t == V_INT && l_n != NULL && (*l_n).t == V_INT) {
long long _f_i = (*l_i).i;
long long _f_n = (*l_n).i;
while ((_f_i < _f_n)) {
(*l_i) = v_int(_f_i);
(*l_n) = v_int(_f_n);
g_cur_line = 868;
(*l_p) = rt_add((*l_p), v_str_lit("  "));
g_cur_line = 869;
{ long long _a = _f_i, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_i = _r; }
}
if (_fdv == 0) {
(*l_i) = v_int(_f_i);
(*l_n) = v_int(_f_n);
}
}
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_cur_line = 868;(*l_p) = rt_add((*l_p), v_str_lit("  "));
g_cur_line = 869;(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_cur_line = 871;return (*l_p);
return v_null();
}
static Val wrap_c_imx_std_json_pad_of(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_pad_of(args[0]); }
static Fn fob_c_imx_std_json_pad_of = {wrap_c_imx_std_json_pad_of, 0, 0, 1, 1, "imx_std_json_pad_of"};
static Val c_imx_std_json_dump_level(Val p0, Val p1, Val p2) {
Val *l_v = rt_box_new(p0);
Val *l_indent = rt_box_new(p1);
Val *l_level = rt_box_new(p2);
Val *l_t = rt_box_new(v_null());
Val *l_pad = rt_box_new(v_null());
Val *l_out = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
Val *l_x = rt_box_new(v_null());
Val *l_ks = rt_box_new(v_null());
Val *l_pad2 = rt_box_new(v_null());
Val *l_out2 = rt_box_new(v_null());
Val *l_m = rt_box_new(v_null());
Val *l_k = rt_box_new(v_null());
g_cur_line = 875;l_t = rt_box_new(rt_type((*l_v)));
g_cur_line = 876;if (rt_truth(rt_cmp((*l_t), v_str_lit("list"), "=="))) {
g_cur_line = 877;if (rt_truth(rt_cmp(rt_len((*l_v)), v_int(0), "=="))) {
g_cur_line = 878;return v_str_lit("[]");
}
g_cur_line = 880;l_pad = rt_box_new(({ rt_trace_push("imx_std_json_pad_of", 881); Val _tr = c_imx_std_json_pad_of(rt_add((*l_level), v_int(1))); rt_trace_pop(); _tr; }));
g_cur_line = 881;l_out = rt_box_new(v_str_lit("[\n"));
g_cur_line = 882;l_n = rt_box_new(v_int(0));
g_cur_line = 883;l_x = rt_box_new(v_null());
{
Val _t9_a = (*l_v);
Val _t9_k = rt_iter_list(_t9_a);
for (long long _t9_i = 0; _t9_i < rt_iter_n(_t9_k); _t9_i++) {
(*l_x) = rt_iter_at(_t9_k, _t9_i);
g_cur_line = 884;if (rt_truth(rt_cmp((*l_n), v_int(0), ">"))) {
g_cur_line = 885;(*l_out) = rt_add((*l_out), v_str_lit(",\n"));
}
g_cur_line = 887;(*l_out) = rt_add(rt_add((*l_out), (*l_pad)), ({ rt_trace_push("imx_std_json_dump_level", 888); Val _tr = c_imx_std_json_dump_level((*l_x), (*l_indent), rt_add((*l_level), v_int(1))); rt_trace_pop(); _tr; }));
g_cur_line = 888;(*l_n) = rt_add((*l_n), v_int(1));
}
}
g_cur_line = 890;return rt_add(rt_add(rt_add((*l_out), v_str_lit("\n")), ({ rt_trace_push("imx_std_json_pad_of", 890); Val _tr = c_imx_std_json_pad_of((*l_level)); rt_trace_pop(); _tr; })), v_str_lit("]"));
}
g_cur_line = 892;if (rt_truth(rt_cmp((*l_t), v_str_lit("dict"), "=="))) {
g_cur_line = 893;l_ks = rt_box_new(({ rt_trace_push("imx_std_json_keys_of", 894); Val _tr = c_imx_std_json_keys_of((*l_v)); rt_trace_pop(); _tr; }));
g_cur_line = 894;if (rt_truth(rt_cmp(rt_len((*l_ks)), v_int(0), "=="))) {
g_cur_line = 895;return v_str_lit("{}");
}
g_cur_line = 897;l_pad2 = rt_box_new(({ rt_trace_push("imx_std_json_pad_of", 898); Val _tr = c_imx_std_json_pad_of(rt_add((*l_level), v_int(1))); rt_trace_pop(); _tr; }));
g_cur_line = 898;l_out2 = rt_box_new(v_str_lit("{\n"));
g_cur_line = 899;l_m = rt_box_new(v_int(0));
g_cur_line = 900;l_k = rt_box_new(v_null());
{
Val _t10_a = (*l_ks);
Val _t10_k = rt_iter_list(_t10_a);
for (long long _t10_i = 0; _t10_i < rt_iter_n(_t10_k); _t10_i++) {
(*l_k) = rt_iter_at(_t10_k, _t10_i);
g_cur_line = 901;if (rt_truth(rt_cmp((*l_m), v_int(0), ">"))) {
g_cur_line = 902;(*l_out2) = rt_add((*l_out2), v_str_lit(",\n"));
}
g_cur_line = 904;(*l_out2) = ({ Val _bo5 = ({ Val _bo3 = ({ Val _bo1 = rt_add((*l_out2), (*l_pad2)); Val _bo2 = ({ Val _ib67[1] = {(*l_k)}; rt_builtin_call("json_encode", _ib67, 1); }); rt_add(_bo1, _bo2); }); Val _bo4 = v_str_lit(": "); rt_add(_bo3, _bo4); }); Val _bo6 = ({ rt_trace_push("imx_std_json_dump_level", 905); Val _tr = c_imx_std_json_dump_level(rt_index((*l_v), (*l_k)), (*l_indent), rt_add((*l_level), v_int(1))); rt_trace_pop(); _tr; }); rt_add(_bo5, _bo6); });
g_cur_line = 905;(*l_m) = rt_add((*l_m), v_int(1));
}
}
g_cur_line = 907;return rt_add(rt_add(rt_add((*l_out2), v_str_lit("\n")), ({ rt_trace_push("imx_std_json_pad_of", 907); Val _tr = c_imx_std_json_pad_of((*l_level)); rt_trace_pop(); _tr; })), v_str_lit("}"));
}
g_cur_line = 909;return ({ Val _ib68[1] = {(*l_v)}; rt_builtin_call("json_encode", _ib68, 1); });
return v_null();
}
static Val wrap_c_imx_std_json_dump_level(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_dump_level(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_json_dump_level = {wrap_c_imx_std_json_dump_level, 0, 0, 3, 3, "imx_std_json_dump_level"};
static Val c_imx_std_json_dump(Val p0, Val p1) {
Val *l_v = rt_box_new(p0);
Val *l_indent = rt_box_new(p1);
g_cur_line = 913;if (rt_truth(rt_cmp((*l_indent), v_int(1), "<"))) {
g_cur_line = 914;return ({ Val _ib69[1] = {(*l_v)}; rt_builtin_call("json_encode", _ib69, 1); });
}
g_cur_line = 916;return ({ rt_trace_push("imx_std_json_dump_level", 921); Val _tr = c_imx_std_json_dump_level((*l_v), (*l_indent), v_int(0)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_json_dump(void *env, Val *args) {
    (void)env;
    return c_imx_std_json_dump(args[0], args[1]); }
static Fn fob_c_imx_std_json_dump = {wrap_c_imx_std_json_dump, 0, 0, 2, 2, "imx_std_json_dump"};
static Val c_imx_std_webzero__jg(Val p0, Val p1, Val p2) {
Val *l_d = rt_box_new(p0);
Val *l_k = rt_box_new(p1);
Val *l_dflt = rt_box_new(p2);
g_cur_line = 999;if (rt_truth(rt_cmp((*l_d), v_null(), "=="))) {
g_cur_line = 1000;return (*l_dflt);
}
g_cur_line = 1002;if (rt_truth(({ Val _ia70[2] = {(*l_d), rt_tostr((*l_k))}; rt_method(g_json, "has", _ia70, 2); }))) {
g_cur_line = 1003;return rt_index((*l_d), rt_tostr((*l_k)));
}
g_cur_line = 1005;return (*l_dflt);
return v_null();
}
static Val wrap_c_imx_std_webzero__jg(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__jg(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero__jg = {wrap_c_imx_std_webzero__jg, 0, 0, 3, 3, "imx_std_webzero__jg"};
static Val c_imx_std_webzero__split(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_sep = rt_box_new(p1);
Val *l_out = rt_box_new(v_null());
Val *l_m = rt_box_new(v_null());
Val *l_start = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 1009;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 1010;l_m = rt_box_new(rt_len((*l_sep)));
g_cur_line = 1011;if (rt_truth(rt_cmp((*l_m), v_int(0), "=="))) {
g_cur_line = 1012;return (*l_out);
}
g_cur_line = 1014;l_start = rt_box_new(v_int(0));
g_cur_line = 1015;l_i = rt_box_new(v_int(0));
g_cur_line = 1016;while (rt_truth(rt_cmp((*l_i), rt_sub(rt_len((*l_s)), (*l_m)), "<="))) {
g_cur_line = 1017;if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), (*l_m))), (*l_sep), "=="))) {
g_cur_line = 1018;rt_arrappend((*l_out), rt_strcut((*l_s), (*l_start), (*l_i)));
g_cur_line = 1019;(*l_start) = rt_add((*l_i), (*l_m));
g_cur_line = 1020;(*l_i) = (*l_start);
}
else {
g_cur_line = 1022;(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_cur_line = 1025;rt_arrappend((*l_out), rt_strcut((*l_s), (*l_start), rt_len((*l_s))));
g_cur_line = 1026;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_webzero__split(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__split(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__split = {wrap_c_imx_std_webzero__split, 0, 0, 2, 2, "imx_std_webzero__split"};
static Val c_imx_std_webzero__hexval(Val p0) {
Val *l_ch = rt_box_new(p0);
Val *l_c = rt_box_new(v_null());
g_cur_line = 1030;l_c = rt_box_new(({ Val _ib71[1] = {(*l_ch)}; rt_builtin_call("ord", _ib71, 1); }));
g_cur_line = 1031;if (rt_truth(({ Val _an11 = (rt_cmp((*l_c), v_int(48), ">=")); rt_truth(_an11) ? (rt_cmp((*l_c), v_int(57), "<=")) : _an11; }))) {
g_cur_line = 1032;return rt_sub((*l_c), v_int(48));
}
g_cur_line = 1034;if (rt_truth(({ Val _an12 = (rt_cmp((*l_c), v_int(97), ">=")); rt_truth(_an12) ? (rt_cmp((*l_c), v_int(102), "<=")) : _an12; }))) {
g_cur_line = 1035;return rt_sub((*l_c), v_int(87));
}
g_cur_line = 1037;if (rt_truth(({ Val _an13 = (rt_cmp((*l_c), v_int(65), ">=")); rt_truth(_an13) ? (rt_cmp((*l_c), v_int(70), "<=")) : _an13; }))) {
g_cur_line = 1038;return rt_sub((*l_c), v_int(55));
}
g_cur_line = 1040;return rt_neg(v_int(1));
return v_null();
}
static Val wrap_c_imx_std_webzero__hexval(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__hexval(args[0]); }
static Fn fob_c_imx_std_webzero__hexval = {wrap_c_imx_std_webzero__hexval, 0, 0, 1, 1, "imx_std_webzero__hexval"};
static Val c_imx_std_webzero__pct_byte(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_i = rt_box_new(p1);
Val *l_h = rt_box_new(v_null());
Val *l_l = rt_box_new(v_null());
g_cur_line = 1044;if (rt_truth(rt_cmp(rt_add((*l_i), v_int(2)), rt_len((*l_s)), ">="))) {
g_cur_line = 1045;return rt_neg(v_int(1));
}
g_cur_line = 1047;if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("%"), "!="))) {
g_cur_line = 1048;return rt_neg(v_int(1));
}
g_cur_line = 1050;l_h = rt_box_new(({ rt_trace_push("imx_std_webzero__hexval", 1051); Val _tr = c_imx_std_webzero__hexval(rt_strcut((*l_s), rt_add((*l_i), v_int(1)), rt_add((*l_i), v_int(2)))); rt_trace_pop(); _tr; }));
g_cur_line = 1051;l_l = rt_box_new(({ rt_trace_push("imx_std_webzero__hexval", 1052); Val _tr = c_imx_std_webzero__hexval(rt_strcut((*l_s), rt_add((*l_i), v_int(2)), rt_add((*l_i), v_int(3)))); rt_trace_pop(); _tr; }));
g_cur_line = 1052;if (rt_truth(({ Val _or14 = (rt_cmp((*l_h), v_int(0), "<")); rt_truth(_or14) ? _or14 : (rt_cmp((*l_l), v_int(0), "<")); }))) {
g_cur_line = 1053;return rt_neg(v_int(1));
}
g_cur_line = 1055;return rt_add(rt_mul((*l_h), v_int(16)), (*l_l));
return v_null();
}
static Val wrap_c_imx_std_webzero__pct_byte(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__pct_byte(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__pct_byte = {wrap_c_imx_std_webzero__pct_byte, 0, 0, 2, 2, "imx_std_webzero__pct_byte"};
static Val c_imx_std_webzero__decode(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_plus = rt_box_new(p1);
Val *l_out = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_ch = rt_box_new(v_null());
Val *l_b0 = rt_box_new(v_null());
Val *l_b1 = rt_box_new(v_null());
Val *l_b2 = rt_box_new(v_null());
Val *l_b3 = rt_box_new(v_null());
Val *l_c1 = rt_box_new(v_null());
Val *l_c2 = rt_box_new(v_null());
Val *l_d1 = rt_box_new(v_null());
g_cur_line = 1063;if (rt_truth(({ Val _bo7 = rt_strfind((*l_s), v_str_lit("%"), v_int(0)); Val _bo8 = v_int(0); rt_cmp(_bo7, _bo8, "<"); }))) {
g_cur_line = 1064;if (rt_truth(({ Val _or15 = (rt_not((*l_plus))); rt_truth(_or15) ? _or15 : (({ Val _bo9 = rt_strfind((*l_s), v_str_lit("+"), v_int(0)); Val _bo10 = v_int(0); rt_cmp(_bo9, _bo10, "<"); })); }))) {
g_cur_line = 1065;return rt_tostr((*l_s));
}
}
g_cur_line = 1068;l_out = rt_box_new(v_str_lit(""));
g_cur_line = 1069;l_i = rt_box_new(v_int(0));
g_cur_line = 1070;while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
g_cur_line = 1071;l_ch = rt_box_new(rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1))));
g_cur_line = 1072;if (rt_truth(rt_cmp((*l_ch), v_str_lit("%"), "=="))) {
g_cur_line = 1073;l_b0 = rt_box_new(({ rt_trace_push("imx_std_webzero__pct_byte", 1074); Val _tr = c_imx_std_webzero__pct_byte((*l_s), (*l_i)); rt_trace_pop(); _tr; }));
g_cur_line = 1074;if (rt_truth(rt_cmp((*l_b0), v_int(0), "<"))) {
g_cur_line = 1075;(*l_out) = rt_add((*l_out), (*l_ch));
g_cur_line = 1076;(*l_i) = rt_add((*l_i), v_int(1));
}
else {
g_cur_line = 1078;if (rt_truth(rt_cmp((*l_b0), v_int(240), ">="))) {
g_cur_line = 1079;l_b1 = rt_box_new(({ rt_trace_push("imx_std_webzero__pct_byte", 1080); Val _tr = c_imx_std_webzero__pct_byte((*l_s), rt_add((*l_i), v_int(3))); rt_trace_pop(); _tr; }));
g_cur_line = 1080;l_b2 = rt_box_new(({ rt_trace_push("imx_std_webzero__pct_byte", 1081); Val _tr = c_imx_std_webzero__pct_byte((*l_s), rt_add((*l_i), v_int(6))); rt_trace_pop(); _tr; }));
g_cur_line = 1081;l_b3 = rt_box_new(({ rt_trace_push("imx_std_webzero__pct_byte", 1082); Val _tr = c_imx_std_webzero__pct_byte((*l_s), rt_add((*l_i), v_int(9))); rt_trace_pop(); _tr; }));
g_cur_line = 1082;if (rt_truth(({ Val _an20 = (({ Val _an19 = (({ Val _an18 = (({ Val _an17 = (({ Val _an16 = (rt_cmp((*l_b1), v_int(128), ">=")); rt_truth(_an16) ? (rt_cmp((*l_b1), v_int(192), "<")) : _an16; })); rt_truth(_an17) ? (rt_cmp((*l_b2), v_int(128), ">=")) : _an17; })); rt_truth(_an18) ? (rt_cmp((*l_b2), v_int(192), "<")) : _an18; })); rt_truth(_an19) ? (rt_cmp((*l_b3), v_int(128), ">=")) : _an19; })); rt_truth(_an20) ? (rt_cmp((*l_b3), v_int(192), "<")) : _an20; }))) {
g_cur_line = 1083;(*l_out) = rt_add((*l_out), ({ Val _ib72[1] = {rt_add(rt_add(rt_add(rt_mul(rt_sub((*l_b0), v_int(240)), v_int(262144)), rt_mul(rt_sub((*l_b1), v_int(128)), v_int(4096))), rt_mul(rt_sub((*l_b2), v_int(128)), v_int(64))), rt_sub((*l_b3), v_int(128)))}; rt_builtin_call("chr", _ib72, 1); }));
g_cur_line = 1084;(*l_i) = rt_add((*l_i), v_int(12));
}
else {
g_cur_line = 1086;(*l_out) = rt_add((*l_out), (*l_ch));
g_cur_line = 1087;(*l_i) = rt_add((*l_i), v_int(1));
}
}
else {
g_cur_line = 1090;if (rt_truth(rt_cmp((*l_b0), v_int(224), ">="))) {
g_cur_line = 1091;l_c1 = rt_box_new(({ rt_trace_push("imx_std_webzero__pct_byte", 1092); Val _tr = c_imx_std_webzero__pct_byte((*l_s), rt_add((*l_i), v_int(3))); rt_trace_pop(); _tr; }));
g_cur_line = 1092;l_c2 = rt_box_new(({ rt_trace_push("imx_std_webzero__pct_byte", 1093); Val _tr = c_imx_std_webzero__pct_byte((*l_s), rt_add((*l_i), v_int(6))); rt_trace_pop(); _tr; }));
g_cur_line = 1093;if (rt_truth(({ Val _an23 = (({ Val _an22 = (({ Val _an21 = (rt_cmp((*l_c1), v_int(128), ">=")); rt_truth(_an21) ? (rt_cmp((*l_c1), v_int(192), "<")) : _an21; })); rt_truth(_an22) ? (rt_cmp((*l_c2), v_int(128), ">=")) : _an22; })); rt_truth(_an23) ? (rt_cmp((*l_c2), v_int(192), "<")) : _an23; }))) {
g_cur_line = 1094;(*l_out) = rt_add((*l_out), ({ Val _ib73[1] = {rt_add(rt_add(rt_mul(rt_sub((*l_b0), v_int(224)), v_int(4096)), rt_mul(rt_sub((*l_c1), v_int(128)), v_int(64))), rt_sub((*l_c2), v_int(128)))}; rt_builtin_call("chr", _ib73, 1); }));
g_cur_line = 1095;(*l_i) = rt_add((*l_i), v_int(9));
}
else {
g_cur_line = 1097;(*l_out) = rt_add((*l_out), (*l_ch));
g_cur_line = 1098;(*l_i) = rt_add((*l_i), v_int(1));
}
}
else {
g_cur_line = 1101;if (rt_truth(rt_cmp((*l_b0), v_int(192), ">="))) {
g_cur_line = 1102;l_d1 = rt_box_new(({ rt_trace_push("imx_std_webzero__pct_byte", 1103); Val _tr = c_imx_std_webzero__pct_byte((*l_s), rt_add((*l_i), v_int(3))); rt_trace_pop(); _tr; }));
g_cur_line = 1103;if (rt_truth(({ Val _an24 = (rt_cmp((*l_d1), v_int(128), ">=")); rt_truth(_an24) ? (rt_cmp((*l_d1), v_int(192), "<")) : _an24; }))) {
g_cur_line = 1104;(*l_out) = rt_add((*l_out), ({ Val _ib74[1] = {rt_add(rt_mul(rt_sub((*l_b0), v_int(192)), v_int(64)), rt_sub((*l_d1), v_int(128)))}; rt_builtin_call("chr", _ib74, 1); }));
g_cur_line = 1105;(*l_i) = rt_add((*l_i), v_int(6));
}
else {
g_cur_line = 1107;(*l_out) = rt_add((*l_out), (*l_ch));
g_cur_line = 1108;(*l_i) = rt_add((*l_i), v_int(1));
}
}
else {
g_cur_line = 1111;(*l_out) = rt_add((*l_out), ({ Val _ib75[1] = {(*l_b0)}; rt_builtin_call("chr", _ib75, 1); }));
g_cur_line = 1112;(*l_i) = rt_add((*l_i), v_int(3));
}
}
}
}
}
else {
g_cur_line = 1118;if (rt_truth(({ Val _an25 = ((*l_plus)); rt_truth(_an25) ? (rt_cmp((*l_ch), v_str_lit("+"), "==")) : _an25; }))) {
g_cur_line = 1119;(*l_out) = rt_add((*l_out), v_str_lit(" "));
}
else {
g_cur_line = 1121;(*l_out) = rt_add((*l_out), (*l_ch));
}
g_cur_line = 1123;(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_cur_line = 1126;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_webzero__decode(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__decode(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__decode = {wrap_c_imx_std_webzero__decode, 0, 0, 2, 2, "imx_std_webzero__decode"};
static Val c_imx_std_webzero__char_width(Val p0) {
Val *l_c = rt_box_new(p0);
g_cur_line = 1130;if (rt_truth(rt_cmp((*l_c), v_int(65536), ">="))) {
g_cur_line = 1131;return v_int(4);
}
g_cur_line = 1133;if (rt_truth(rt_cmp((*l_c), v_int(2048), ">="))) {
g_cur_line = 1134;return v_int(3);
}
g_cur_line = 1136;if (rt_truth(rt_cmp((*l_c), v_int(128), ">="))) {
g_cur_line = 1137;return v_int(2);
}
g_cur_line = 1139;return v_int(1);
return v_null();
}
static Val wrap_c_imx_std_webzero__char_width(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__char_width(args[0]); }
static Fn fob_c_imx_std_webzero__char_width = {wrap_c_imx_std_webzero__char_width, 0, 0, 1, 1, "imx_std_webzero__char_width"};
static Val c_imx_std_webzero__cut_bytes(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_nbytes = rt_box_new(p1);
Val *l_i = rt_box_new(v_null());
Val *l_acc = rt_box_new(v_null());
Val *l_c = rt_box_new(v_null());
Val *l_w = rt_box_new(v_null());
g_cur_line = 1143;l_i = rt_box_new(v_int(0));
g_cur_line = 1144;l_acc = rt_box_new(v_int(0));
g_cur_line = 1145;while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
g_cur_line = 1146;l_c = rt_box_new(({ Val _ib76[1] = {rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1)))}; rt_builtin_call("ord", _ib76, 1); }));
g_cur_line = 1147;l_w = rt_box_new(({ rt_trace_push("imx_std_webzero__char_width", 1148); Val _tr = c_imx_std_webzero__char_width((*l_c)); rt_trace_pop(); _tr; }));
g_cur_line = 1148;if (rt_truth(rt_cmp(rt_add((*l_acc), (*l_w)), (*l_nbytes), ">"))) {
g_cur_line = 1149;return rt_strcut((*l_s), v_int(0), (*l_i));
}
g_cur_line = 1151;(*l_acc) = rt_add((*l_acc), (*l_w));
g_cur_line = 1152;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 1154;return (*l_s);
return v_null();
}
static Val wrap_c_imx_std_webzero__cut_bytes(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__cut_bytes(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__cut_bytes = {wrap_c_imx_std_webzero__cut_bytes, 0, 0, 2, 2, "imx_std_webzero__cut_bytes"};
static Val c_imx_std_webzero__drop_bytes(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_nbytes = rt_box_new(p1);
Val *l_i = rt_box_new(v_null());
Val *l_acc = rt_box_new(v_null());
Val *l_L = rt_box_new(v_null());
Val *l_c = rt_box_new(v_null());
Val *l_w = rt_box_new(v_null());
g_cur_line = 1158;l_i = rt_box_new(v_int(0));
g_cur_line = 1159;l_acc = rt_box_new(v_int(0));
g_cur_line = 1160;l_L = rt_box_new(rt_len((*l_s)));
g_cur_line = 1161;while (rt_truth(rt_cmp((*l_i), (*l_L), "<"))) {
g_cur_line = 1162;l_c = rt_box_new(({ Val _ib77[1] = {rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1)))}; rt_builtin_call("ord", _ib77, 1); }));
g_cur_line = 1163;l_w = rt_box_new(({ rt_trace_push("imx_std_webzero__char_width", 1164); Val _tr = c_imx_std_webzero__char_width((*l_c)); rt_trace_pop(); _tr; }));
g_cur_line = 1164;if (rt_truth(rt_cmp(rt_add((*l_acc), (*l_w)), (*l_nbytes), ">"))) {
g_cur_line = 1165;break;
}
g_cur_line = 1167;(*l_acc) = rt_add((*l_acc), (*l_w));
g_cur_line = 1168;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 1170;return rt_strcut((*l_s), (*l_i), (*l_L));
return v_null();
}
static Val wrap_c_imx_std_webzero__drop_bytes(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__drop_bytes(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__drop_bytes = {wrap_c_imx_std_webzero__drop_bytes, 0, 0, 2, 2, "imx_std_webzero__drop_bytes"};
static Val c_imx_std_webzero_escape(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_t = rt_box_new(v_null());
g_cur_line = 1174;l_t = rt_box_new(({ Val _ib78[3] = {rt_tostr((*l_s)), v_str_lit("&"), v_str_lit("&amp;")}; rt_builtin_call("strreplace", _ib78, 3); }));
g_cur_line = 1175;(*l_t) = ({ Val _ib79[3] = {(*l_t), v_str_lit("<"), v_str_lit("&lt;")}; rt_builtin_call("strreplace", _ib79, 3); });
g_cur_line = 1176;(*l_t) = ({ Val _ib80[3] = {(*l_t), v_str_lit(">"), v_str_lit("&gt;")}; rt_builtin_call("strreplace", _ib80, 3); });
g_cur_line = 1177;(*l_t) = ({ Val _ib81[3] = {(*l_t), v_str_lit("\""), v_str_lit("&quot;")}; rt_builtin_call("strreplace", _ib81, 3); });
g_cur_line = 1178;return (*l_t);
return v_null();
}
static Val wrap_c_imx_std_webzero_escape(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_escape(args[0]); }
static Fn fob_c_imx_std_webzero_escape = {wrap_c_imx_std_webzero_escape, 0, 0, 1, 1, "imx_std_webzero_escape"};
static Val c_imx_std_webzero__status_text(Val p0) {
Val *l_code = rt_box_new(p0);
g_cur_line = 1182;return rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1182); Val _tr = c_imx_std_webzero__jg(g_imx_std_webzero_STATUS_TEXT, rt_tostr(rt_to_int(rt_to_num((*l_code)))), v_str_lit("Status")); rt_trace_pop(); _tr; }));
return v_null();
}
static Val wrap_c_imx_std_webzero__status_text(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__status_text(args[0]); }
static Fn fob_c_imx_std_webzero__status_text = {wrap_c_imx_std_webzero__status_text, 0, 0, 1, 1, "imx_std_webzero__status_text"};
static Val c_imx_std_webzero__ext_of(Val p0) {
Val *l_path = rt_box_new(p0);
Val *l_i = rt_box_new(v_null());
Val *l_ch = rt_box_new(v_null());
g_cur_line = 1186;l_i = rt_box_new(rt_sub(rt_len((*l_path)), v_int(1)));
g_cur_line = 1187;while (rt_truth(rt_cmp((*l_i), v_int(0), ">="))) {
g_cur_line = 1188;l_ch = rt_box_new(rt_strcut((*l_path), (*l_i), rt_add((*l_i), v_int(1))));
g_cur_line = 1189;if (rt_truth(rt_cmp((*l_ch), v_str_lit("."), "=="))) {
g_cur_line = 1190;return rt_lower(rt_strcut((*l_path), rt_add((*l_i), v_int(1)), rt_len((*l_path))));
}
g_cur_line = 1192;if (rt_truth(({ Val _or26 = (rt_cmp((*l_ch), v_str_lit("/"), "==")); rt_truth(_or26) ? _or26 : (rt_cmp((*l_ch), v_str_lit("\\"), "==")); }))) {
g_cur_line = 1193;return v_str_lit("");
}
g_cur_line = 1195;(*l_i) = rt_sub((*l_i), v_int(1));
}
g_cur_line = 1197;return v_str_lit("");
return v_null();
}
static Val wrap_c_imx_std_webzero__ext_of(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__ext_of(args[0]); }
static Fn fob_c_imx_std_webzero__ext_of = {wrap_c_imx_std_webzero__ext_of, 0, 0, 1, 1, "imx_std_webzero__ext_of"};
static Val c_imx_std_webzero__mime_of(Val p0) {
Val *l_path = rt_box_new(p0);
g_cur_line = 1201;return rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1201); Val _tr = c_imx_std_webzero__jg(g_imx_std_webzero_MIME, ({ rt_trace_push("imx_std_webzero__ext_of", 1201); Val _tr = c_imx_std_webzero__ext_of((*l_path)); rt_trace_pop(); _tr; }), v_str_lit("application/octet-stream")); rt_trace_pop(); _tr; }));
return v_null();
}
static Val wrap_c_imx_std_webzero__mime_of(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__mime_of(args[0]); }
static Fn fob_c_imx_std_webzero__mime_of = {wrap_c_imx_std_webzero__mime_of, 0, 0, 1, 1, "imx_std_webzero__mime_of"};
static Val c_imx_std_webzero_resp(Val p0, Val p1, Val p2) {
Val *l_status = rt_box_new(p0);
Val *l_ctype = rt_box_new(p1);
Val *l_body = rt_box_new(p2);
g_cur_line = 1207;return rt_dict_of(3, v_str_lit("status"), rt_to_int(rt_to_num((*l_status))), v_str_lit("headers"), rt_dict_of(1, v_str_lit("Content-Type"), rt_tostr((*l_ctype))), v_str_lit("body"), rt_tostr((*l_body)));
return v_null();
}
static Val wrap_c_imx_std_webzero_resp(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_resp(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_resp = {wrap_c_imx_std_webzero_resp, 0, 0, 3, 3, "imx_std_webzero_resp"};
static Val c_imx_std_webzero_text(Val p0, Val p1) {
Val *l_status = rt_box_new(p0);
Val *l_body = rt_box_new(p1);
g_cur_line = 1211;return ({ rt_trace_push("imx_std_webzero_resp", 1214); Val _tr = c_imx_std_webzero_resp((*l_status), v_str_lit("text/plain; charset=utf-8"), (*l_body)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_webzero_text(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_text(args[0], args[1]); }
static Fn fob_c_imx_std_webzero_text = {wrap_c_imx_std_webzero_text, 0, 0, 2, 2, "imx_std_webzero_text"};
static Val c_imx_std_webzero_html(Val p0, Val p1) {
Val *l_status = rt_box_new(p0);
Val *l_body = rt_box_new(p1);
g_cur_line = 1215;return ({ rt_trace_push("imx_std_webzero_resp", 1218); Val _tr = c_imx_std_webzero_resp((*l_status), v_str_lit("text/html; charset=utf-8"), (*l_body)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_webzero_html(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_html(args[0], args[1]); }
static Fn fob_c_imx_std_webzero_html = {wrap_c_imx_std_webzero_html, 0, 0, 2, 2, "imx_std_webzero_html"};
static Val c_imx_std_webzero_json_resp(Val p0, Val p1) {
Val *l_status = rt_box_new(p0);
Val *l_value = rt_box_new(p1);
g_cur_line = 1219;return ({ rt_trace_push("imx_std_webzero_resp", 1222); Val _tr = c_imx_std_webzero_resp((*l_status), v_str_lit("application/json; charset=utf-8"), ({ Val _ia82[1] = {(*l_value)}; rt_method(g_json, "stringify", _ia82, 1); })); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_webzero_json_resp(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_json_resp(args[0], args[1]); }
static Fn fob_c_imx_std_webzero_json_resp = {wrap_c_imx_std_webzero_json_resp, 0, 0, 2, 2, "imx_std_webzero_json_resp"};
static Val c_imx_std_webzero_redirect(Val p0, Val p1) {
Val *l_status = rt_box_new(p0);
Val *l_location = rt_box_new(p1);
g_cur_line = 1223;return rt_dict_of(3, v_str_lit("status"), rt_to_int(rt_to_num((*l_status))), v_str_lit("headers"), rt_dict_of(1, v_str_lit("Location"), rt_tostr((*l_location))), v_str_lit("body"), v_str_lit(""));
return v_null();
}
static Val wrap_c_imx_std_webzero_redirect(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_redirect(args[0], args[1]); }
static Fn fob_c_imx_std_webzero_redirect = {wrap_c_imx_std_webzero_redirect, 0, 0, 2, 2, "imx_std_webzero_redirect"};
static Val c_imx_std_webzero_no_content() {
g_cur_line = 1227;return rt_dict_of(3, v_str_lit("status"), v_int(204), v_str_lit("headers"), rt_dict_of(0), v_str_lit("body"), v_str_lit(""));
return v_null();
}
static Val wrap_c_imx_std_webzero_no_content(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_no_content(); }
static Fn fob_c_imx_std_webzero_no_content = {wrap_c_imx_std_webzero_no_content, 0, 0, 0, 0, "imx_std_webzero_no_content"};
static Val c_imx_std_webzero_header(Val p0, Val p1, Val p2) {
Val *l_r = rt_box_new(p0);
Val *l_name = rt_box_new(p1);
Val *l_value = rt_box_new(p2);
Val *l_h = rt_box_new(v_null());
g_cur_line = 1231;l_h = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 1232); Val _tr = c_imx_std_webzero__jg((*l_r), v_str_lit("headers"), v_null()); rt_trace_pop(); _tr; }));
g_cur_line = 1232;if (rt_truth(rt_cmp((*l_h), v_null(), "=="))) {
g_cur_line = 1233;(*l_h) = rt_dict_of(0);
}
g_cur_line = 1235;rt_arr_set((*l_h), rt_tostr((*l_name)), rt_tostr((*l_value)));
g_cur_line = 1236;rt_arr_set((*l_r), v_str_lit("headers"), (*l_h));
g_cur_line = 1237;return (*l_r);
return v_null();
}
static Val wrap_c_imx_std_webzero_header(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_header(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_header = {wrap_c_imx_std_webzero_header, 0, 0, 3, 3, "imx_std_webzero_header"};
static Val c_imx_std_webzero_set_cookie(Val p0, Val p1, Val p2, Val p3) {
Val *l_r = rt_box_new(p0);
Val *l_name = rt_box_new(p1);
Val *l_value = rt_box_new(p2);
Val *l_opts = rt_box_new(p3);
Val *l_jar = rt_box_new(v_null());
Val *l_line = rt_box_new(v_null());
Val *l_path = rt_box_new(v_null());
Val *l_age = rt_box_new(v_null());
Val *l_ss = rt_box_new(v_null());
g_cur_line = 1241;l_jar = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 1242); Val _tr = c_imx_std_webzero__jg((*l_r), v_str_lit("set_cookies"), v_null()); rt_trace_pop(); _tr; }));
g_cur_line = 1242;if (rt_truth(rt_cmp((*l_jar), v_null(), "=="))) {
g_cur_line = 1243;(*l_jar) = rt_arr_of(0);
}
g_cur_line = 1245;l_line = rt_box_new(rt_add(rt_add(rt_tostr((*l_name)), v_str_lit("=")), rt_tostr((*l_value))));
g_cur_line = 1246;l_path = rt_box_new(v_str_lit("/"));
g_cur_line = 1247;if (rt_truth(rt_cmp((*l_opts), v_null(), "!="))) {
g_cur_line = 1248;(*l_path) = rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1248); Val _tr = c_imx_std_webzero__jg((*l_opts), v_str_lit("path"), v_str_lit("/")); rt_trace_pop(); _tr; }));
g_cur_line = 1249;l_age = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 1250); Val _tr = c_imx_std_webzero__jg((*l_opts), v_str_lit("max_age"), rt_neg(v_int(1))); rt_trace_pop(); _tr; }));
g_cur_line = 1250;if (rt_truth(rt_cmp((*l_age), rt_neg(v_int(1)), "!="))) {
g_cur_line = 1251;(*l_line) = rt_add((*l_line), rt_add(v_str_lit("; Max-Age="), rt_tostr((*l_age))));
}
g_cur_line = 1253;if (rt_truth(({ rt_trace_push("imx_std_webzero__jg", 1254); Val _tr = c_imx_std_webzero__jg((*l_opts), v_str_lit("http_only"), v_bool(0)); rt_trace_pop(); _tr; }))) {
g_cur_line = 1254;(*l_line) = rt_add((*l_line), v_str_lit("; HttpOnly"));
}
g_cur_line = 1256;l_ss = rt_box_new(rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1256); Val _tr = c_imx_std_webzero__jg((*l_opts), v_str_lit("same_site"), v_str_lit("")); rt_trace_pop(); _tr; })));
g_cur_line = 1257;if (rt_truth(rt_cmp(rt_len((*l_ss)), v_int(0), ">"))) {
g_cur_line = 1258;(*l_line) = rt_add((*l_line), rt_add(v_str_lit("; SameSite="), (*l_ss)));
}
g_cur_line = 1260;if (rt_truth(({ rt_trace_push("imx_std_webzero__jg", 1261); Val _tr = c_imx_std_webzero__jg((*l_opts), v_str_lit("secure"), v_bool(0)); rt_trace_pop(); _tr; }))) {
g_cur_line = 1261;(*l_line) = rt_add((*l_line), v_str_lit("; Secure"));
}
}
g_cur_line = 1264;(*l_line) = rt_add((*l_line), rt_add(v_str_lit("; Path="), (*l_path)));
g_cur_line = 1265;rt_arrappend((*l_jar), (*l_line));
g_cur_line = 1266;rt_arr_set((*l_r), v_str_lit("set_cookies"), (*l_jar));
g_cur_line = 1267;return (*l_r);
return v_null();
}
static Val wrap_c_imx_std_webzero_set_cookie(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_set_cookie(args[0], args[1], args[2], args[3]); }
static Fn fob_c_imx_std_webzero_set_cookie = {wrap_c_imx_std_webzero_set_cookie, 0, 0, 4, 4, "imx_std_webzero_set_cookie"};
static Val c_imx_std_webzero_error(Val p0, Val p1, Val p2, Val p3) {
Val *l_status = rt_box_new(p0);
Val *l_code = rt_box_new(p1);
Val *l_message = rt_box_new(p2);
Val *l_req = rt_box_new(p3);
Val *l_rid = rt_box_new(v_null());
Val *l_payload = rt_box_new(v_null());
Val *l_r = rt_box_new(v_null());
g_cur_line = 1272;l_rid = rt_box_new(v_str_lit(""));
g_cur_line = 1273;if (rt_truth(rt_cmp((*l_req), v_null(), "!="))) {
g_cur_line = 1274;(*l_rid) = rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1274); Val _tr = c_imx_std_webzero__jg((*l_req), v_str_lit("id"), v_str_lit("")); rt_trace_pop(); _tr; }));
}
g_cur_line = 1276;l_payload = rt_box_new(rt_dict_of(2, v_str_lit("error"), rt_dict_of(2, v_str_lit("code"), rt_tostr((*l_code)), v_str_lit("message"), rt_tostr((*l_message))), v_str_lit("request_id"), (*l_rid)));
g_cur_line = 1277;l_r = rt_box_new(({ rt_trace_push("imx_std_webzero_json_resp", 1278); Val _tr = c_imx_std_webzero_json_resp((*l_status), (*l_payload)); rt_trace_pop(); _tr; }));
g_cur_line = 1278;if (rt_truth(rt_cmp((*l_req), v_null(), "!="))) {
g_cur_line = 1279;({ rt_trace_push("imx_std_webzero_header", 1281); Val _tr = c_imx_std_webzero_header((*l_r), v_str_lit("X-Request-Id"), (*l_rid)); rt_trace_pop(); _tr; });
}
g_cur_line = 1281;return (*l_r);
return v_null();
}
static Val wrap_c_imx_std_webzero_error(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_error(args[0], args[1], args[2], args[3]); }
static Fn fob_c_imx_std_webzero_error = {wrap_c_imx_std_webzero_error, 0, 0, 4, 4, "imx_std_webzero_error"};
static Val c_imx_std_webzero_query(Val p0, Val p1, Val p2) {
Val *l_req = rt_box_new(p0);
Val *l_name = rt_box_new(p1);
Val *l_dflt = rt_box_new(p2);
Val *l_q = rt_box_new(v_null());
g_cur_line = 1287;l_q = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 1288); Val _tr = c_imx_std_webzero__jg((*l_req), v_str_lit("query"), rt_dict_of(0)); rt_trace_pop(); _tr; }));
g_cur_line = 1288;if (rt_truth(({ Val _ia83[2] = {(*l_q), rt_tostr((*l_name))}; rt_method(g_json, "has", _ia83, 2); }))) {
g_cur_line = 1289;return rt_index((*l_q), rt_tostr((*l_name)));
}
g_cur_line = 1291;return (*l_dflt);
return v_null();
}
static Val wrap_c_imx_std_webzero_query(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_query(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_query = {wrap_c_imx_std_webzero_query, 0, 0, 3, 3, "imx_std_webzero_query"};
static Val c_imx_std_webzero_form_get(Val p0, Val p1, Val p2) {
Val *l_req = rt_box_new(p0);
Val *l_name = rt_box_new(p1);
Val *l_dflt = rt_box_new(p2);
Val *l_f = rt_box_new(v_null());
g_cur_line = 1295;l_f = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 1296); Val _tr = c_imx_std_webzero__jg((*l_req), v_str_lit("form"), rt_dict_of(0)); rt_trace_pop(); _tr; }));
g_cur_line = 1296;if (rt_truth(({ Val _ia84[2] = {(*l_f), rt_tostr((*l_name))}; rt_method(g_json, "has", _ia84, 2); }))) {
g_cur_line = 1297;return rt_index((*l_f), rt_tostr((*l_name)));
}
g_cur_line = 1299;return (*l_dflt);
return v_null();
}
static Val wrap_c_imx_std_webzero_form_get(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_form_get(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_form_get = {wrap_c_imx_std_webzero_form_get, 0, 0, 3, 3, "imx_std_webzero_form_get"};
static Val c_imx_std_webzero_param(Val p0, Val p1, Val p2) {
Val *l_req = rt_box_new(p0);
Val *l_name = rt_box_new(p1);
Val *l_dflt = rt_box_new(p2);
Val *l_p = rt_box_new(v_null());
g_cur_line = 1303;l_p = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 1304); Val _tr = c_imx_std_webzero__jg((*l_req), v_str_lit("params"), rt_dict_of(0)); rt_trace_pop(); _tr; }));
g_cur_line = 1304;if (rt_truth(({ Val _ia85[2] = {(*l_p), rt_tostr((*l_name))}; rt_method(g_json, "has", _ia85, 2); }))) {
g_cur_line = 1305;return rt_index((*l_p), rt_tostr((*l_name)));
}
g_cur_line = 1307;return (*l_dflt);
return v_null();
}
static Val wrap_c_imx_std_webzero_param(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_param(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_param = {wrap_c_imx_std_webzero_param, 0, 0, 3, 3, "imx_std_webzero_param"};
static Val c_imx_std_webzero_cookie(Val p0, Val p1, Val p2) {
Val *l_req = rt_box_new(p0);
Val *l_name = rt_box_new(p1);
Val *l_dflt = rt_box_new(p2);
Val *l_ck = rt_box_new(v_null());
g_cur_line = 1311;l_ck = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 1312); Val _tr = c_imx_std_webzero__jg((*l_req), v_str_lit("cookies"), rt_dict_of(0)); rt_trace_pop(); _tr; }));
g_cur_line = 1312;if (rt_truth(({ Val _ia86[2] = {(*l_ck), rt_tostr((*l_name))}; rt_method(g_json, "has", _ia86, 2); }))) {
g_cur_line = 1313;return rt_index((*l_ck), rt_tostr((*l_name)));
}
g_cur_line = 1315;return (*l_dflt);
return v_null();
}
static Val wrap_c_imx_std_webzero_cookie(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_cookie(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_cookie = {wrap_c_imx_std_webzero_cookie, 0, 0, 3, 3, "imx_std_webzero_cookie"};
static Val c_imx_std_webzero_header_of(Val p0, Val p1, Val p2) {
Val *l_req = rt_box_new(p0);
Val *l_name = rt_box_new(p1);
Val *l_dflt = rt_box_new(p2);
Val *l_hs = rt_box_new(v_null());
Val *l_k = rt_box_new(v_null());
g_cur_line = 1319;l_hs = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 1320); Val _tr = c_imx_std_webzero__jg((*l_req), v_str_lit("headers"), rt_dict_of(0)); rt_trace_pop(); _tr; }));
g_cur_line = 1320;l_k = rt_box_new(rt_lower(rt_tostr((*l_name))));
g_cur_line = 1321;if (rt_truth(({ Val _ia87[2] = {(*l_hs), (*l_k)}; rt_method(g_json, "has", _ia87, 2); }))) {
g_cur_line = 1322;return rt_index((*l_hs), (*l_k));
}
g_cur_line = 1324;return (*l_dflt);
return v_null();
}
static Val wrap_c_imx_std_webzero_header_of(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_header_of(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_header_of = {wrap_c_imx_std_webzero_header_of, 0, 0, 3, 3, "imx_std_webzero_header_of"};
static Val c_imx_std_webzero_bearer(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_a = rt_box_new(v_null());
g_cur_line = 1328;l_a = rt_box_new(rt_tostr(({ rt_trace_push("imx_std_webzero_header_of", 1328); Val _tr = c_imx_std_webzero_header_of((*l_req), v_str_lit("authorization"), v_str_lit("")); rt_trace_pop(); _tr; })));
g_cur_line = 1329;if (rt_truth(({ Val _ib88[2] = {(*l_a), v_str_lit("Bearer ")}; rt_builtin_call("strstart", _ib88, 2); }))) {
g_cur_line = 1330;return rt_strcut((*l_a), v_int(7), rt_len((*l_a)));
}
g_cur_line = 1332;return v_str_lit("");
return v_null();
}
static Val wrap_c_imx_std_webzero_bearer(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_bearer(args[0]); }
static Fn fob_c_imx_std_webzero_bearer = {wrap_c_imx_std_webzero_bearer, 0, 0, 1, 1, "imx_std_webzero_bearer"};
static Val c_imx_std_webzero_json_body(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_b = rt_box_new(v_null());
Val *l_v = rt_box_new(v_null());
Val *l_e = rt_box_new(v_null());
g_cur_line = 1339;l_b = rt_box_new(rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1339); Val _tr = c_imx_std_webzero__jg((*l_req), v_str_lit("body"), v_str_lit("")); rt_trace_pop(); _tr; })));
g_cur_line = 1340;if (rt_truth(rt_cmp(rt_len(rt_trim((*l_b))), v_int(0), "=="))) {
g_cur_line = 1341;return v_null();
}
g_cur_line = 1343;l_v = rt_box_new(v_null());
g_cur_line = 1344;if (setjmp(g_jmp_stack[g_jmp_n]) == 0) {
g_jmp_n++;
g_cur_line = 1345;(*l_v) = ({ Val _ia89[1] = {(*l_b)}; rt_method(g_json, "parse", _ia89, 1); });
g_jmp_n--;
} else {
g_jmp_n--;
{
l_e = rt_box_new(rt_err_obj());
g_cur_line = 1347;return v_null();
}
}
g_cur_line = 1349;return (*l_v);
return v_null();
}
static Val wrap_c_imx_std_webzero_json_body(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_json_body(args[0]); }
static Fn fob_c_imx_std_webzero_json_body = {wrap_c_imx_std_webzero_json_body, 0, 0, 1, 1, "imx_std_webzero_json_body"};
static Val c_imx_std_webzero_require(Val p0, Val p1) {
Val *l_req = rt_box_new(p0);
Val *l_names = rt_box_new(p1);
Val *l_src = rt_box_new(v_null());
Val *l_form = rt_box_new(v_null());
Val *l_qry = rt_box_new(v_null());
Val *l_body = rt_box_new(v_null());
Val *l_nm = rt_box_new(v_null());
Val *l_missing = rt_box_new(v_null());
g_cur_line = 1354;l_src = rt_box_new(rt_dict_of(0));
g_cur_line = 1355;l_form = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 1356); Val _tr = c_imx_std_webzero__jg((*l_req), v_str_lit("form"), rt_dict_of(0)); rt_trace_pop(); _tr; }));
g_cur_line = 1356;l_qry = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 1357); Val _tr = c_imx_std_webzero__jg((*l_req), v_str_lit("query"), rt_dict_of(0)); rt_trace_pop(); _tr; }));
g_cur_line = 1357;l_body = rt_box_new(({ rt_trace_push("imx_std_webzero_json_body", 1358); Val _tr = c_imx_std_webzero_json_body((*l_req)); rt_trace_pop(); _tr; }));
g_cur_line = 1358;l_nm = rt_box_new(v_null());
{
Val _t28_a = (*l_names);
Val _t28_k = rt_iter_list(_t28_a);
for (long long _t28_i = 0; _t28_i < rt_iter_n(_t28_k); _t28_i++) {
(*l_nm) = rt_iter_at(_t28_k, _t28_i);
g_cur_line = 1359;rt_arr_set((*l_src), rt_tostr((*l_nm)), v_str_lit(""));
}
}
g_cur_line = 1361;if (rt_truth(rt_cmp((*l_body), v_null(), "!="))) {
g_cur_line = 1362;l_nm = rt_box_new(v_null());
{
Val _t29_a = (*l_names);
Val _t29_k = rt_iter_list(_t29_a);
for (long long _t29_i = 0; _t29_i < rt_iter_n(_t29_k); _t29_i++) {
(*l_nm) = rt_iter_at(_t29_k, _t29_i);
g_cur_line = 1363;if (rt_truth(({ Val _ia90[2] = {(*l_body), rt_tostr((*l_nm))}; rt_method(g_json, "has", _ia90, 2); }))) {
g_cur_line = 1364;rt_arr_set((*l_src), rt_tostr((*l_nm)), rt_index((*l_body), rt_tostr((*l_nm))));
}
}
}
}
g_cur_line = 1368;l_nm = rt_box_new(v_null());
{
Val _t30_a = (*l_names);
Val _t30_k = rt_iter_list(_t30_a);
for (long long _t30_i = 0; _t30_i < rt_iter_n(_t30_k); _t30_i++) {
(*l_nm) = rt_iter_at(_t30_k, _t30_i);
g_cur_line = 1369;if (rt_truth(({ Val _ia91[2] = {(*l_form), rt_tostr((*l_nm))}; rt_method(g_json, "has", _ia91, 2); }))) {
g_cur_line = 1370;rt_arr_set((*l_src), rt_tostr((*l_nm)), rt_index((*l_form), rt_tostr((*l_nm))));
}
g_cur_line = 1372;if (rt_truth(({ Val _ia92[2] = {(*l_qry), rt_tostr((*l_nm))}; rt_method(g_json, "has", _ia92, 2); }))) {
g_cur_line = 1373;rt_arr_set((*l_src), rt_tostr((*l_nm)), rt_index((*l_qry), rt_tostr((*l_nm))));
}
}
}
g_cur_line = 1376;l_missing = rt_box_new(rt_arr_of(0));
g_cur_line = 1377;l_nm = rt_box_new(v_null());
{
Val _t31_a = (*l_names);
Val _t31_k = rt_iter_list(_t31_a);
for (long long _t31_i = 0; _t31_i < rt_iter_n(_t31_k); _t31_i++) {
(*l_nm) = rt_iter_at(_t31_k, _t31_i);
g_cur_line = 1378;if (rt_truth(rt_cmp(rt_len(rt_tostr(rt_index((*l_src), rt_tostr((*l_nm))))), v_int(0), "=="))) {
g_cur_line = 1379;rt_arrappend((*l_missing), rt_tostr((*l_nm)));
}
}
}
g_cur_line = 1382;return rt_dict_of(3, v_str_lit("ok"), rt_cmp(rt_len((*l_missing)), v_int(0), "=="), v_str_lit("values"), (*l_src), v_str_lit("missing"), (*l_missing));
return v_null();
}
static Val wrap_c_imx_std_webzero_require(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_require(args[0], args[1]); }
static Fn fob_c_imx_std_webzero_require = {wrap_c_imx_std_webzero_require, 0, 0, 2, 2, "imx_std_webzero_require"};
static Val c_imx_std_webzero_app() {
g_cur_line = 1388;return rt_dict_of(7, v_str_lit("routes"), rt_arr_of(0), v_str_lit("mws"), rt_arr_of(0), v_str_lit("mounts"), rt_arr_of(0), v_str_lit("healthz"), v_bool(1), v_str_lit("metrics"), v_bool(1), v_str_lit("log"), v_bool(1), v_str_lit("name"), v_str_lit("impor"));
return v_null();
}
static Val wrap_c_imx_std_webzero_app(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_app(); }
static Fn fob_c_imx_std_webzero_app = {wrap_c_imx_std_webzero_app, 0, 0, 0, 0, "imx_std_webzero_app"};
static Val c_imx_std_webzero_route(Val p0, Val p1, Val p2, Val p3) {
Val *l_a = rt_box_new(p0);
Val *l_method = rt_box_new(p1);
Val *l_pattern = rt_box_new(p2);
Val *l_handler = rt_box_new(p3);
Val *l_rs = rt_box_new(v_null());
g_cur_line = 1392;l_rs = rt_box_new(rt_index((*l_a), v_str_lit("routes")));
g_cur_line = 1393;rt_arrappend((*l_rs), rt_dict_of(5, v_str_lit("m"), rt_upper(rt_tostr((*l_method))), v_str_lit("p"), rt_tostr((*l_pattern)), v_str_lit("h"), (*l_handler), v_str_lit("chain"), v_null(), v_str_lit("mwv"), rt_neg(v_int(1))));
g_cur_line = 1394;rt_arr_set((*l_a), v_str_lit("routes"), (*l_rs));
g_cur_line = 1395;return (*l_a);
return v_null();
}
static Val wrap_c_imx_std_webzero_route(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_route(args[0], args[1], args[2], args[3]); }
static Fn fob_c_imx_std_webzero_route = {wrap_c_imx_std_webzero_route, 0, 0, 4, 4, "imx_std_webzero_route"};
static Val c_imx_std_webzero_get(Val p0, Val p1, Val p2) {
Val *l_a = rt_box_new(p0);
Val *l_pattern = rt_box_new(p1);
Val *l_handler = rt_box_new(p2);
g_cur_line = 1399;return ({ rt_trace_push("imx_std_webzero_route", 1402); Val _tr = c_imx_std_webzero_route((*l_a), v_str_lit("GET"), (*l_pattern), (*l_handler)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_webzero_get(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_get(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_get = {wrap_c_imx_std_webzero_get, 0, 0, 3, 3, "imx_std_webzero_get"};
static Val c_imx_std_webzero_post(Val p0, Val p1, Val p2) {
Val *l_a = rt_box_new(p0);
Val *l_pattern = rt_box_new(p1);
Val *l_handler = rt_box_new(p2);
g_cur_line = 1403;return ({ rt_trace_push("imx_std_webzero_route", 1406); Val _tr = c_imx_std_webzero_route((*l_a), v_str_lit("POST"), (*l_pattern), (*l_handler)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_webzero_post(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_post(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_post = {wrap_c_imx_std_webzero_post, 0, 0, 3, 3, "imx_std_webzero_post"};
static Val c_imx_std_webzero_put(Val p0, Val p1, Val p2) {
Val *l_a = rt_box_new(p0);
Val *l_pattern = rt_box_new(p1);
Val *l_handler = rt_box_new(p2);
g_cur_line = 1407;return ({ rt_trace_push("imx_std_webzero_route", 1410); Val _tr = c_imx_std_webzero_route((*l_a), v_str_lit("PUT"), (*l_pattern), (*l_handler)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_webzero_put(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_put(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_put = {wrap_c_imx_std_webzero_put, 0, 0, 3, 3, "imx_std_webzero_put"};
static Val c_imx_std_webzero_patch(Val p0, Val p1, Val p2) {
Val *l_a = rt_box_new(p0);
Val *l_pattern = rt_box_new(p1);
Val *l_handler = rt_box_new(p2);
g_cur_line = 1411;return ({ rt_trace_push("imx_std_webzero_route", 1414); Val _tr = c_imx_std_webzero_route((*l_a), v_str_lit("PATCH"), (*l_pattern), (*l_handler)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_webzero_patch(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_patch(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_patch = {wrap_c_imx_std_webzero_patch, 0, 0, 3, 3, "imx_std_webzero_patch"};
static Val c_imx_std_webzero_delete(Val p0, Val p1, Val p2) {
Val *l_a = rt_box_new(p0);
Val *l_pattern = rt_box_new(p1);
Val *l_handler = rt_box_new(p2);
g_cur_line = 1415;return ({ rt_trace_push("imx_std_webzero_route", 1418); Val _tr = c_imx_std_webzero_route((*l_a), v_str_lit("DELETE"), (*l_pattern), (*l_handler)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_webzero_delete(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_delete(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_delete = {wrap_c_imx_std_webzero_delete, 0, 0, 3, 3, "imx_std_webzero_delete"};
static Val c_imx_std_webzero_options(Val p0, Val p1, Val p2) {
Val *l_a = rt_box_new(p0);
Val *l_pattern = rt_box_new(p1);
Val *l_handler = rt_box_new(p2);
g_cur_line = 1419;return ({ rt_trace_push("imx_std_webzero_route", 1422); Val _tr = c_imx_std_webzero_route((*l_a), v_str_lit("OPTIONS"), (*l_pattern), (*l_handler)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_webzero_options(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_options(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_options = {wrap_c_imx_std_webzero_options, 0, 0, 3, 3, "imx_std_webzero_options"};
static Val c_imx_std_webzero_use(Val p0, Val p1) {
Val *l_a = rt_box_new(p0);
Val *l_mw = rt_box_new(p1);
Val *l_ms = rt_box_new(v_null());
g_cur_line = 1423;l_ms = rt_box_new(rt_index((*l_a), v_str_lit("mws")));
g_cur_line = 1424;rt_arrappend((*l_ms), (*l_mw));
g_cur_line = 1425;rt_arr_set((*l_a), v_str_lit("mws"), (*l_ms));
g_cur_line = 1426;return (*l_a);
return v_null();
}
static Val wrap_c_imx_std_webzero_use(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_use(args[0], args[1]); }
static Fn fob_c_imx_std_webzero_use = {wrap_c_imx_std_webzero_use, 0, 0, 2, 2, "imx_std_webzero_use"};
static Val c_imx_std_webzero_mount(Val p0, Val p1, Val p2) {
Val *l_a = rt_box_new(p0);
Val *l_prefix = rt_box_new(p1);
Val *l_rootdir = rt_box_new(p2);
Val *l_ms = rt_box_new(v_null());
g_cur_line = 1430;l_ms = rt_box_new(rt_index((*l_a), v_str_lit("mounts")));
g_cur_line = 1431;rt_arrappend((*l_ms), rt_dict_of(2, v_str_lit("prefix"), rt_tostr((*l_prefix)), v_str_lit("root"), rt_tostr((*l_rootdir))));
g_cur_line = 1432;rt_arr_set((*l_a), v_str_lit("mounts"), (*l_ms));
g_cur_line = 1433;return (*l_a);
return v_null();
}
static Val wrap_c_imx_std_webzero_mount(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_mount(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_mount = {wrap_c_imx_std_webzero_mount, 0, 0, 3, 3, "imx_std_webzero_mount"};
static Val c_imx_std_webzero__chain(Val p0, Val p1, Val p2) {
Val *l_handler = rt_box_new(p0);
Val *l_mws = rt_box_new(p1);
Val *l_idx = rt_box_new(p2);
Val *l_outer = rt_box_new(v_null());
Val *l_inner = rt_box_new(v_null());
g_cur_line = 1437;if (rt_truth(rt_cmp((*l_idx), rt_len((*l_mws)), ">="))) {
g_cur_line = 1438;return (*l_handler);
}
g_cur_line = 1440;l_outer = rt_box_new(rt_index((*l_mws), (*l_idx)));
g_cur_line = 1441;l_inner = rt_box_new(({ rt_trace_push("imx_std_webzero__chain", 1442); Val _tr = c_imx_std_webzero__chain((*l_handler), (*l_mws), rt_add((*l_idx), v_int(1))); rt_trace_pop(); _tr; }));
g_cur_line = 1442;Val *_env1[5] = {l_handler, l_mws, l_idx, l_outer, l_inner, };
Val l_wrapped_v = rt_fn_min(rt_fn_new(clo1, _env1, 5, "wrapped", 1), 0);
Val *l_wrapped = rt_box_new(l_wrapped_v);
g_cur_line = 1445;return (*l_wrapped);
return v_null();
}
static Val wrap_c_imx_std_webzero__chain(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__chain(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero__chain = {wrap_c_imx_std_webzero__chain, 0, 0, 3, 3, "imx_std_webzero__chain"};
static Val c_imx_std_webzero__match(Val p0, Val p1) {
Val *l_pattern = rt_box_new(p0);
Val *l_path = rt_box_new(p1);
Val *l_ps = rt_box_new(v_null());
Val *l_xs = rt_box_new(v_null());
Val *l_out = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_seg = rt_box_new(v_null());
Val *l_tail = rt_box_new(v_null());
Val *l_j = rt_box_new(v_null());
g_cur_line = 1452;if (rt_truth(({ Val _an32 = (({ Val _bo11 = rt_strfind((*l_pattern), v_str_lit(":"), v_int(0)); Val _bo12 = v_int(0); rt_cmp(_bo11, _bo12, "<"); })); rt_truth(_an32) ? (({ Val _bo13 = rt_strfind((*l_pattern), v_str_lit("*"), v_int(0)); Val _bo14 = v_int(0); rt_cmp(_bo13, _bo14, "<"); })) : _an32; }))) {
g_cur_line = 1453;if (rt_truth(rt_cmp((*l_pattern), (*l_path), "=="))) {
g_cur_line = 1457;return rt_dict_of(0);
}
g_cur_line = 1459;return v_null();
}
g_cur_line = 1461;l_ps = rt_box_new(({ rt_trace_push("imx_std_webzero__split", 1462); Val _tr = c_imx_std_webzero__split((*l_pattern), v_str_lit("/")); rt_trace_pop(); _tr; }));
g_cur_line = 1462;l_xs = rt_box_new(({ rt_trace_push("imx_std_webzero__split", 1463); Val _tr = c_imx_std_webzero__split((*l_path), v_str_lit("/")); rt_trace_pop(); _tr; }));
g_cur_line = 1463;l_out = rt_box_new(rt_dict_of(0));
g_cur_line = 1464;l_i = rt_box_new(v_int(0));
g_cur_line = 1465;while (rt_truth(rt_cmp((*l_i), rt_len((*l_ps)), "<"))) {
g_cur_line = 1466;if (rt_truth(rt_cmp((*l_i), rt_len((*l_xs)), ">="))) {
g_cur_line = 1467;return v_null();
}
g_cur_line = 1469;l_seg = rt_box_new(rt_index((*l_ps), (*l_i)));
g_cur_line = 1470;if (rt_truth(rt_cmp((*l_seg), v_str_lit("*"), "=="))) {
g_cur_line = 1471;l_tail = rt_box_new(v_str_lit(""));
g_cur_line = 1472;l_j = rt_box_new((*l_i));
g_cur_line = 1473;while (rt_truth(rt_cmp((*l_j), rt_len((*l_xs)), "<"))) {
g_cur_line = 1474;if (rt_truth(rt_cmp((*l_j), (*l_i), ">"))) {
g_cur_line = 1475;(*l_tail) = rt_add((*l_tail), v_str_lit("/"));
}
g_cur_line = 1477;(*l_tail) = rt_add((*l_tail), rt_tostr(rt_index((*l_xs), (*l_j))));
g_cur_line = 1478;(*l_j) = rt_add((*l_j), v_int(1));
}
g_cur_line = 1480;rt_arr_set((*l_out), v_str_lit("*"), (*l_tail));
g_cur_line = 1481;return (*l_out);
}
g_cur_line = 1483;if (rt_truth(({ Val _ib94[2] = {(*l_seg), v_str_lit(":")}; rt_builtin_call("strstart", _ib94, 2); }))) {
g_cur_line = 1484;rt_arr_set((*l_out), rt_strcut((*l_seg), v_int(1), rt_len((*l_seg))), rt_index((*l_xs), (*l_i)));
}
else {
g_cur_line = 1486;if (rt_truth(rt_cmp((*l_seg), rt_index((*l_xs), (*l_i)), "!="))) {
g_cur_line = 1487;return v_null();
}
}
g_cur_line = 1490;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 1492;if (rt_truth(rt_cmp(rt_len((*l_xs)), rt_len((*l_ps)), "!="))) {
g_cur_line = 1493;return v_null();
}
g_cur_line = 1495;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_webzero__match(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__match(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__match = {wrap_c_imx_std_webzero__match, 0, 0, 2, 2, "imx_std_webzero__match"};
static Val c_imx_std_webzero__try_static(Val p0, Val p1) {
Val *l_a = rt_box_new(p0);
Val *l_path = rt_box_new(p1);
Val *l_m = rt_box_new(v_null());
Val *l_prefix = rt_box_new(v_null());
Val *l_rel = rt_box_new(v_null());
Val *l_full = rt_box_new(v_null());
g_cur_line = 1499;l_m = rt_box_new(v_null());
{
Val _t33_a = rt_index((*l_a), v_str_lit("mounts"));
Val _t33_k = rt_iter_list(_t33_a);
for (long long _t33_i = 0; _t33_i < rt_iter_n(_t33_k); _t33_i++) {
(*l_m) = rt_iter_at(_t33_k, _t33_i);
g_cur_line = 1500;l_prefix = rt_box_new(rt_tostr(rt_index((*l_m), v_str_lit("prefix"))));
g_cur_line = 1501;if (rt_truth(({ Val _ib95[2] = {(*l_path), (*l_prefix)}; rt_builtin_call("strstart", _ib95, 2); }))) {
g_cur_line = 1502;l_rel = rt_box_new(rt_strcut((*l_path), rt_len((*l_prefix)), rt_len((*l_path))));
g_cur_line = 1503;if (rt_truth(({ Val _or34 = (rt_cmp(rt_len((*l_rel)), v_int(0), "==")); rt_truth(_or34) ? _or34 : (rt_cmp(rt_strcut((*l_rel), rt_sub(rt_len((*l_rel)), v_int(1)), rt_len((*l_rel))), v_str_lit("/"), "==")); }))) {
g_cur_line = 1504;(*l_rel) = rt_add((*l_rel), v_str_lit("index.html"));
}
g_cur_line = 1506;if (rt_truth(({ Val _bo15 = rt_strfind((*l_rel), v_str_lit(".."), v_int(0)); Val _bo16 = v_int(0); rt_cmp(_bo15, _bo16, ">="); }))) {
g_cur_line = 1507;return ({ rt_trace_push("imx_std_webzero_text", 1509); Val _tr = c_imx_std_webzero_text(v_int(403), v_str_lit("403 Forbidden：路径里不允许 ..")); rt_trace_pop(); _tr; });
}
g_cur_line = 1509;l_full = rt_box_new(rt_add(rt_add(rt_tostr(rt_index((*l_m), v_str_lit("root"))), v_str_lit("/")), (*l_rel)));
g_cur_line = 1510;if (rt_truth(rt_not(rt_fileexists((*l_full))))) {
g_cur_line = 1511;return v_null();
}
g_cur_line = 1513;return ({ rt_trace_push("imx_std_webzero_resp", 1516); Val _tr = c_imx_std_webzero_resp(v_int(200), ({ rt_trace_push("imx_std_webzero__mime_of", 1513); Val _tr = c_imx_std_webzero__mime_of((*l_full)); rt_trace_pop(); _tr; }), rt_fileread((*l_full))); rt_trace_pop(); _tr; });
}
}
}
g_cur_line = 1516;return v_null();
return v_null();
}
static Val wrap_c_imx_std_webzero__try_static(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__try_static(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__try_static = {wrap_c_imx_std_webzero__try_static, 0, 0, 2, 2, "imx_std_webzero__try_static"};
static Val c_imx_std_webzero__builtin(Val p0, Val p1) {
Val *l_a = rt_box_new(p0);
Val *l_req = rt_box_new(p1);
Val *l_p = rt_box_new(v_null());
Val *l_lines = rt_box_new(v_null());
Val *l_n_req = rt_box_new(v_null());
g_cur_line = 1520;l_p = rt_box_new(rt_tostr(rt_index((*l_req), v_str_lit("path"))));
g_cur_line = 1521;if (rt_truth(({ Val _an35 = (rt_index((*l_a), v_str_lit("healthz"))); rt_truth(_an35) ? (({ Val _or36 = (rt_cmp((*l_p), v_str_lit("/healthz"), "==")); rt_truth(_or36) ? _or36 : (rt_cmp((*l_p), v_str_lit("/health"), "==")); })) : _an35; }))) {
g_cur_line = 1522;return ({ rt_trace_push("imx_std_webzero_json_resp", 1524); Val _tr = c_imx_std_webzero_json_resp(v_int(200), rt_dict_of(4, v_str_lit("ok"), v_bool(1), v_str_lit("service"), rt_tostr(rt_index((*l_a), v_str_lit("name"))), v_str_lit("version"), g_imx_std_webzero_VERSION, v_str_lit("uptime_s"), ({ Val _ib96[1] = {({ Val _bo17 = rt_clock(); Val _bo18 = g_imx_std_webzero___boot; rt_sub(_bo17, _bo18); })}; rt_builtin_call("floor", _ib96, 1); }))); rt_trace_pop(); _tr; });
}
g_cur_line = 1524;if (rt_truth(({ Val _an37 = (rt_index((*l_a), v_str_lit("metrics"))); rt_truth(_an37) ? (rt_cmp((*l_p), v_str_lit("/metrics"), "==")) : _an37; }))) {
g_cur_line = 1525;l_lines = rt_box_new(v_str_lit("# impor webzero metrics"));
g_cur_line = 1526;(*l_lines) = rt_add((*l_lines), rt_add(v_str_lit("\nrequests_total "), rt_tostr(rt_index(g_imx_std_webzero___stats, v_str_lit("requests")))));
g_cur_line = 1527;(*l_lines) = rt_add((*l_lines), rt_add(v_str_lit("\nerrors_total "), rt_tostr(rt_index(g_imx_std_webzero___stats, v_str_lit("errors")))));
g_cur_line = 1528;(*l_lines) = rt_add((*l_lines), rt_add(v_str_lit("\nbytes_out_total "), rt_tostr(rt_index(g_imx_std_webzero___stats, v_str_lit("bytes_out")))));
g_cur_line = 1529;(*l_lines) = rt_add((*l_lines), rt_add(v_str_lit("\nstatus_2xx "), rt_tostr(rt_index(g_imx_std_webzero___stats, v_str_lit("s2xx")))));
g_cur_line = 1530;(*l_lines) = rt_add((*l_lines), rt_add(v_str_lit("\nstatus_4xx "), rt_tostr(rt_index(g_imx_std_webzero___stats, v_str_lit("s4xx")))));
g_cur_line = 1531;(*l_lines) = rt_add((*l_lines), rt_add(v_str_lit("\nstatus_5xx "), rt_tostr(rt_index(g_imx_std_webzero___stats, v_str_lit("s5xx")))));
g_cur_line = 1532;l_n_req = rt_box_new(rt_to_int(rt_to_num(rt_index(g_imx_std_webzero___stats, v_str_lit("requests")))));
g_cur_line = 1533;if (rt_truth(rt_cmp((*l_n_req), v_int(0), ">"))) {
g_cur_line = 1534;(*l_lines) = rt_add((*l_lines), ({ Val _bo21 = v_str_lit("\nprof_ms_per_req{stage=\"parse\"} "); Val _bo22 = rt_tostr(({ Val _bo19 = ({ Val _ib97[1] = {rt_mul(rt_div(rt_index(g_imx_std_webzero___prof, v_str_lit("parse")), (*l_n_req)), v_int(1000))}; rt_builtin_call("floor", _ib97, 1); }); Val _bo20 = v_int(1000); rt_div(_bo19, _bo20); })); rt_add(_bo21, _bo22); }));
g_cur_line = 1535;(*l_lines) = rt_add((*l_lines), ({ Val _bo25 = v_str_lit("\nprof_ms_per_req{stage=\"dispatch\"} "); Val _bo26 = rt_tostr(({ Val _bo23 = ({ Val _ib98[1] = {rt_mul(rt_div(rt_index(g_imx_std_webzero___prof, v_str_lit("dispatch")), (*l_n_req)), v_int(1000))}; rt_builtin_call("floor", _ib98, 1); }); Val _bo24 = v_int(1000); rt_div(_bo23, _bo24); })); rt_add(_bo25, _bo26); }));
g_cur_line = 1536;(*l_lines) = rt_add((*l_lines), ({ Val _bo29 = v_str_lit("\nprof_ms_per_req{stage=\"render\"} "); Val _bo30 = rt_tostr(({ Val _bo27 = ({ Val _ib99[1] = {rt_mul(rt_div(rt_index(g_imx_std_webzero___prof, v_str_lit("render")), (*l_n_req)), v_int(1000))}; rt_builtin_call("floor", _ib99, 1); }); Val _bo28 = v_int(1000); rt_div(_bo27, _bo28); })); rt_add(_bo29, _bo30); }));
g_cur_line = 1537;(*l_lines) = rt_add((*l_lines), ({ Val _bo33 = v_str_lit("\nprof_ms_per_req{stage=\"send\"} "); Val _bo34 = rt_tostr(({ Val _bo31 = ({ Val _ib100[1] = {rt_mul(rt_div(rt_index(g_imx_std_webzero___prof, v_str_lit("send")), (*l_n_req)), v_int(1000))}; rt_builtin_call("floor", _ib100, 1); }); Val _bo32 = v_int(1000); rt_div(_bo31, _bo32); })); rt_add(_bo33, _bo34); }));
}
g_cur_line = 1539;return ({ rt_trace_push("imx_std_webzero_resp", 1541); Val _tr = c_imx_std_webzero_resp(v_int(200), v_str_lit("text/plain; charset=utf-8"), (*l_lines)); rt_trace_pop(); _tr; });
}
g_cur_line = 1541;return v_null();
return v_null();
}
static Val wrap_c_imx_std_webzero__builtin(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__builtin(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__builtin = {wrap_c_imx_std_webzero__builtin, 0, 0, 2, 2, "imx_std_webzero__builtin"};
static Val c_imx_std_webzero__dispatch(Val p0, Val p1) {
Val *l_a = rt_box_new(p0);
Val *l_req = rt_box_new(p1);
Val *l_b = rt_box_new(v_null());
Val *l_path = rt_box_new(v_null());
Val *l_want = rt_box_new(v_null());
Val *l_allowed = rt_box_new(v_null());
Val *l_rt = rt_box_new(v_null());
Val *l_params = rt_box_new(v_null());
Val *l_m = rt_box_new(v_null());
Val *l_h = rt_box_new(v_null());
Val *l_nw = rt_box_new(v_null());
Val *l_hr = rt_box_new(v_null());
Val *l_herr = rt_box_new(v_null());
Val *l_e = rt_box_new(v_null());
Val *l_st = rt_box_new(v_null());
Val *l_r405 = rt_box_new(v_null());
g_cur_line = 1545;l_b = rt_box_new(({ rt_trace_push("imx_std_webzero__builtin", 1546); Val _tr = c_imx_std_webzero__builtin((*l_a), (*l_req)); rt_trace_pop(); _tr; }));
g_cur_line = 1546;if (rt_truth(rt_cmp((*l_b), v_null(), "!="))) {
g_cur_line = 1547;return (*l_b);
}
g_cur_line = 1549;l_path = rt_box_new(rt_tostr(rt_index((*l_req), v_str_lit("path"))));
g_cur_line = 1550;l_want = rt_box_new(rt_tostr(rt_index((*l_req), v_str_lit("method"))));
g_cur_line = 1551;if (rt_truth(rt_cmp((*l_want), v_str_lit("HEAD"), "=="))) {
g_cur_line = 1552;(*l_want) = v_str_lit("GET");
}
g_cur_line = 1554;l_allowed = rt_box_new(rt_arr_of(0));
g_cur_line = 1555;l_rt = rt_box_new(v_null());
{
Val _t38_a = rt_index((*l_a), v_str_lit("routes"));
Val _t38_k = rt_iter_list(_t38_a);
for (long long _t38_i = 0; _t38_i < rt_iter_n(_t38_k); _t38_i++) {
(*l_rt) = rt_iter_at(_t38_k, _t38_i);
g_cur_line = 1556;l_params = rt_box_new(({ rt_trace_push("imx_std_webzero__match", 1557); Val _tr = c_imx_std_webzero__match(rt_tostr(rt_index((*l_rt), v_str_lit("p"))), (*l_path)); rt_trace_pop(); _tr; }));
g_cur_line = 1557;if (rt_truth(rt_cmp((*l_params), v_null(), "!="))) {
g_cur_line = 1558;l_m = rt_box_new(rt_tostr(rt_index((*l_rt), v_str_lit("m"))));
g_cur_line = 1559;if (rt_truth(({ Val _an39 = (rt_cmp((*l_m), (*l_want), "!=")); rt_truth(_an39) ? (rt_cmp((*l_m), v_str_lit("*"), "!=")) : _an39; }))) {
g_cur_line = 1560;rt_arrappend((*l_allowed), (*l_m));
}
else {
g_cur_line = 1562;rt_arr_set((*l_req), v_str_lit("params"), (*l_params));
g_cur_line = 1565;l_h = rt_box_new(rt_index((*l_rt), v_str_lit("chain")));
g_cur_line = 1566;l_nw = rt_box_new(rt_len(rt_index((*l_a), v_str_lit("mws"))));
g_cur_line = 1567;if (rt_truth(({ Val _or40 = (rt_cmp((*l_h), v_null(), "==")); rt_truth(_or40) ? _or40 : (rt_cmp(rt_to_int(rt_to_num(rt_index((*l_rt), v_str_lit("mwv")))), (*l_nw), "!=")); }))) {
g_cur_line = 1568;(*l_h) = ({ rt_trace_push("imx_std_webzero__chain", 1569); Val _tr = c_imx_std_webzero__chain(rt_index((*l_rt), v_str_lit("h")), rt_index((*l_a), v_str_lit("mws")), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 1569;rt_arr_set((*l_rt), v_str_lit("chain"), (*l_h));
g_cur_line = 1570;rt_arr_set((*l_rt), v_str_lit("mwv"), (*l_nw));
}
g_cur_line = 1577;l_hr = rt_box_new(v_null());
g_cur_line = 1578;l_herr = rt_box_new(v_null());
g_cur_line = 1579;if (setjmp(g_jmp_stack[g_jmp_n]) == 0) {
g_jmp_n++;
g_cur_line = 1580;(*l_hr) = ({ Val _ia101[1] = {(*l_req)}; rt_call((*l_h), _ia101, 1); });
g_jmp_n--;
} else {
g_jmp_n--;
{
l_e = rt_box_new(rt_err_obj());
g_cur_line = 1582;(*l_herr) = rt_tostr(rt_getattr((*l_e), "msg"));
}
}
g_cur_line = 1584;if (rt_truth(rt_cmp((*l_herr), v_null(), "!="))) {
g_cur_line = 1585;rt_arr_set(g_imx_std_webzero___stats, v_str_lit("errors"), rt_add(rt_to_int(rt_to_num(rt_index(g_imx_std_webzero___stats, v_str_lit("errors")))), v_int(1)));
g_cur_line = 1586;return ({ rt_trace_push("imx_std_webzero_error", 1588); Val _tr = c_imx_std_webzero_error(v_int(500), v_str_lit("handler_error"), (*l_herr), (*l_req)); rt_trace_pop(); _tr; });
}
g_cur_line = 1588;if (rt_truth(rt_cmp((*l_hr), v_null(), "=="))) {
g_cur_line = 1589;return ({ rt_trace_push("imx_std_webzero_error", 1591); Val _tr = c_imx_std_webzero_error(v_int(500), v_str_lit("handler_nil"), v_str_lit("处理器返回了 nil"), (*l_req)); rt_trace_pop(); _tr; });
}
g_cur_line = 1591;return (*l_hr);
}
}
}
}
g_cur_line = 1595;l_st = rt_box_new(({ rt_trace_push("imx_std_webzero__try_static", 1596); Val _tr = c_imx_std_webzero__try_static((*l_a), (*l_path)); rt_trace_pop(); _tr; }));
g_cur_line = 1596;if (rt_truth(rt_cmp((*l_st), v_null(), "!="))) {
g_cur_line = 1597;return (*l_st);
}
g_cur_line = 1599;if (rt_truth(rt_cmp(rt_len((*l_allowed)), v_int(0), ">"))) {
g_cur_line = 1600;l_r405 = rt_box_new(({ rt_trace_push("imx_std_webzero_error", 1601); Val _tr = c_imx_std_webzero_error(v_int(405), v_str_lit("method_not_allowed"), ({ Val _bo35 = v_str_lit("只允许 "); Val _bo36 = ({ Val _ib102[2] = {(*l_allowed), v_str_lit(", ")}; rt_builtin_call("strjoin", _ib102, 2); }); rt_add(_bo35, _bo36); }), (*l_req)); rt_trace_pop(); _tr; }));
g_cur_line = 1601;({ rt_trace_push("imx_std_webzero_header", 1602); Val _tr = c_imx_std_webzero_header((*l_r405), v_str_lit("Allow"), ({ Val _ib103[2] = {(*l_allowed), v_str_lit(", ")}; rt_builtin_call("strjoin", _ib103, 2); })); rt_trace_pop(); _tr; });
g_cur_line = 1602;return (*l_r405);
}
g_cur_line = 1604;return ({ rt_trace_push("imx_std_webzero_error", 1609); Val _tr = c_imx_std_webzero_error(v_int(404), v_str_lit("not_found"), rt_add(v_str_lit("没有这个路由："), (*l_path)), (*l_req)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_webzero__dispatch(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__dispatch(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__dispatch = {wrap_c_imx_std_webzero__dispatch, 0, 0, 2, 2, "imx_std_webzero__dispatch"};
static Val c_imx_std_webzero__parse_query(Val p0) {
Val *l_qs = rt_box_new(p0);
Val *l_out = rt_box_new(v_null());
Val *l_pair = rt_box_new(v_null());
Val *l_eq = rt_box_new(v_null());
g_cur_line = 1610;if (rt_truth(rt_cmp(rt_len((*l_qs)), v_int(0), "=="))) {
g_cur_line = 1611;return rt_dict_of(0);
}
g_cur_line = 1613;l_out = rt_box_new(rt_dict_of(0));
g_cur_line = 1614;l_pair = rt_box_new(v_null());
{
Val _t42_a = ({ rt_trace_push("imx_std_webzero__split", 1615); Val _tr = c_imx_std_webzero__split((*l_qs), v_str_lit("&")); rt_trace_pop(); _tr; });
Val _t42_k = rt_iter_list(_t42_a);
for (long long _t42_i = 0; _t42_i < rt_iter_n(_t42_k); _t42_i++) {
(*l_pair) = rt_iter_at(_t42_k, _t42_i);
g_cur_line = 1615;if (rt_truth(rt_cmp(rt_len((*l_pair)), v_int(0), ">"))) {
g_cur_line = 1616;l_eq = rt_box_new(rt_strfind((*l_pair), v_str_lit("="), v_int(0)));
g_cur_line = 1617;if (rt_truth(rt_cmp((*l_eq), v_int(0), "<"))) {
g_cur_line = 1618;rt_arr_set((*l_out), ({ rt_trace_push("imx_std_webzero__decode", 1618); Val _tr = c_imx_std_webzero__decode((*l_pair), v_bool(1)); rt_trace_pop(); _tr; }), v_str_lit(""));
}
else {
g_cur_line = 1620;rt_arr_set((*l_out), ({ rt_trace_push("imx_std_webzero__decode", 1620); Val _tr = c_imx_std_webzero__decode(rt_strcut((*l_pair), v_int(0), (*l_eq)), v_bool(1)); rt_trace_pop(); _tr; }), ({ rt_trace_push("imx_std_webzero__decode", 1624); Val _tr = c_imx_std_webzero__decode(rt_strcut((*l_pair), rt_add((*l_eq), v_int(1)), rt_len((*l_pair))), v_bool(1)); rt_trace_pop(); _tr; }));
}
}
}
}
g_cur_line = 1624;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_webzero__parse_query(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__parse_query(args[0]); }
static Fn fob_c_imx_std_webzero__parse_query = {wrap_c_imx_std_webzero__parse_query, 0, 0, 1, 1, "imx_std_webzero__parse_query"};
static Val c_imx_std_webzero__parse_cookies(Val p0) {
Val *l_raw = rt_box_new(p0);
Val *l_r = rt_box_new(v_null());
Val *l_out = rt_box_new(v_null());
Val *l_pair = rt_box_new(v_null());
Val *l_p = rt_box_new(v_null());
Val *l_eq = rt_box_new(v_null());
g_cur_line = 1628;l_r = rt_box_new(rt_tostr((*l_raw)));
g_cur_line = 1629;if (rt_truth(rt_cmp(rt_len((*l_r)), v_int(0), "=="))) {
g_cur_line = 1630;return rt_dict_of(0);
}
g_cur_line = 1632;l_out = rt_box_new(rt_dict_of(0));
g_cur_line = 1633;l_pair = rt_box_new(v_null());
{
Val _t43_a = ({ rt_trace_push("imx_std_webzero__split", 1634); Val _tr = c_imx_std_webzero__split((*l_r), v_str_lit(";")); rt_trace_pop(); _tr; });
Val _t43_k = rt_iter_list(_t43_a);
for (long long _t43_i = 0; _t43_i < rt_iter_n(_t43_k); _t43_i++) {
(*l_pair) = rt_iter_at(_t43_k, _t43_i);
g_cur_line = 1634;l_p = rt_box_new(rt_trim((*l_pair)));
g_cur_line = 1635;if (rt_truth(rt_cmp(rt_len((*l_p)), v_int(0), ">"))) {
g_cur_line = 1636;l_eq = rt_box_new(rt_strfind((*l_p), v_str_lit("="), v_int(0)));
g_cur_line = 1637;if (rt_truth(rt_cmp((*l_eq), v_int(0), "<"))) {
g_cur_line = 1638;rt_arr_set((*l_out), ({ rt_trace_push("imx_std_webzero__decode", 1638); Val _tr = c_imx_std_webzero__decode((*l_p), v_bool(1)); rt_trace_pop(); _tr; }), v_str_lit(""));
}
else {
g_cur_line = 1640;rt_arr_set((*l_out), ({ rt_trace_push("imx_std_webzero__decode", 1640); Val _tr = c_imx_std_webzero__decode(rt_trim(rt_strcut((*l_p), v_int(0), (*l_eq))), v_bool(1)); rt_trace_pop(); _tr; }), ({ rt_trace_push("imx_std_webzero__decode", 1644); Val _tr = c_imx_std_webzero__decode(rt_trim(rt_strcut((*l_p), rt_add((*l_eq), v_int(1)), rt_len((*l_p)))), v_bool(1)); rt_trace_pop(); _tr; }));
}
}
}
}
g_cur_line = 1644;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_webzero__parse_cookies(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__parse_cookies(args[0]); }
static Fn fob_c_imx_std_webzero__parse_cookies = {wrap_c_imx_std_webzero__parse_cookies, 0, 0, 1, 1, "imx_std_webzero__parse_cookies"};
static Val c_imx_std_webzero__parse_form(Val p0, Val p1) {
Val *l_headers = rt_box_new(p0);
Val *l_body = rt_box_new(p1);
Val *l_ct = rt_box_new(v_null());
g_cur_line = 1648;l_ct = rt_box_new(rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1648); Val _tr = c_imx_std_webzero__jg((*l_headers), v_str_lit("content-type"), v_str_lit("")); rt_trace_pop(); _tr; })));
g_cur_line = 1649;if (rt_truth(rt_cmp(rt_len((*l_ct)), v_int(0), "=="))) {
g_cur_line = 1650;return rt_dict_of(0);
}
g_cur_line = 1652;if (rt_truth(({ Val _bo37 = rt_strfind(rt_lower((*l_ct)), v_str_lit("application/x-www-form-urlencoded"), v_int(0)); Val _bo38 = v_int(0); rt_cmp(_bo37, _bo38, ">="); }))) {
g_cur_line = 1653;return ({ rt_trace_push("imx_std_webzero__parse_query", 1655); Val _tr = c_imx_std_webzero__parse_query(rt_tostr((*l_body))); rt_trace_pop(); _tr; });
}
g_cur_line = 1655;return rt_dict_of(0);
return v_null();
}
static Val wrap_c_imx_std_webzero__parse_form(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__parse_form(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__parse_form = {wrap_c_imx_std_webzero__parse_form, 0, 0, 2, 2, "imx_std_webzero__parse_form"};
static Val c_imx_std_webzero__trim_fast(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_n = rt_box_new(v_null());
Val *l_f = rt_box_new(v_null());
Val *l_l = rt_box_new(v_null());
g_cur_line = 1661;l_n = rt_box_new(rt_len((*l_s)));
g_cur_line = 1662;if (rt_truth(rt_cmp((*l_n), v_int(0), "=="))) {
g_cur_line = 1663;return (*l_s);
}
g_cur_line = 1665;l_f = rt_box_new(({ Val _ib104[1] = {rt_strcut((*l_s), v_int(0), v_int(1))}; rt_builtin_call("ord", _ib104, 1); }));
g_cur_line = 1666;l_l = rt_box_new(({ Val _ib105[1] = {rt_strcut((*l_s), rt_sub((*l_n), v_int(1)), (*l_n))}; rt_builtin_call("ord", _ib105, 1); }));
g_cur_line = 1667;if (rt_truth(({ Val _or46 = (({ Val _or45 = (({ Val _or44 = (rt_cmp((*l_f), v_int(32), "==")); rt_truth(_or44) ? _or44 : (rt_cmp((*l_f), v_int(9), "==")); })); rt_truth(_or45) ? _or45 : (rt_cmp((*l_l), v_int(32), "==")); })); rt_truth(_or46) ? _or46 : (rt_cmp((*l_l), v_int(9), "==")); }))) {
g_cur_line = 1668;return rt_trim((*l_s));
}
g_cur_line = 1670;return (*l_s);
return v_null();
}
static Val wrap_c_imx_std_webzero__trim_fast(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__trim_fast(args[0]); }
static Fn fob_c_imx_std_webzero__trim_fast = {wrap_c_imx_std_webzero__trim_fast, 0, 0, 1, 1, "imx_std_webzero__trim_fast"};
static Val c_imx_std_webzero__split_first(Val p0) {
Val *l_line = rt_box_new(p0);
Val *l_s = rt_box_new(v_null());
Val *l_a = rt_box_new(v_null());
Val *l_head = rt_box_new(v_null());
Val *l_rest = rt_box_new(v_null());
Val *l_b = rt_box_new(v_null());
Val *l_c = rt_box_new(v_null());
g_cur_line = 1679;l_s = rt_box_new(rt_tostr((*l_line)));
g_cur_line = 1680;l_a = rt_box_new(rt_strfind((*l_s), v_str_lit(" "), v_int(0)));
g_cur_line = 1681;if (rt_truth(rt_cmp((*l_a), v_int(0), "<"))) {
g_cur_line = 1682;return rt_arr_of(1, (*l_s));
}
g_cur_line = 1684;l_head = rt_box_new(rt_strcut((*l_s), v_int(0), (*l_a)));
g_cur_line = 1685;l_rest = rt_box_new(rt_strcut((*l_s), rt_add((*l_a), v_int(1)), rt_len((*l_s))));
g_cur_line = 1686;l_b = rt_box_new(v_int(0));
g_cur_line = 1687;while (rt_truth(({ Val _an47 = (rt_cmp((*l_b), rt_len((*l_rest)), "<")); rt_truth(_an47) ? (rt_cmp(rt_strcut((*l_rest), (*l_b), rt_add((*l_b), v_int(1))), v_str_lit(" "), "==")) : _an47; }))) {
g_cur_line = 1688;(*l_b) = rt_add((*l_b), v_int(1));
}
g_cur_line = 1690;if (rt_truth(rt_cmp((*l_b), v_int(0), ">"))) {
g_cur_line = 1691;(*l_rest) = rt_strcut((*l_rest), (*l_b), rt_len((*l_rest)));
}
g_cur_line = 1693;l_c = rt_box_new(rt_strfind((*l_rest), v_str_lit(" "), v_int(0)));
g_cur_line = 1694;if (rt_truth(rt_cmp((*l_c), v_int(0), "<"))) {
g_cur_line = 1695;return rt_arr_of(2, (*l_head), (*l_rest));
}
g_cur_line = 1697;return rt_arr_of(3, (*l_head), rt_strcut((*l_rest), v_int(0), (*l_c)), rt_strcut((*l_rest), rt_add((*l_c), v_int(1)), rt_len((*l_rest))));
return v_null();
}
static Val wrap_c_imx_std_webzero__split_first(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__split_first(args[0]); }
static Fn fob_c_imx_std_webzero__split_first = {wrap_c_imx_std_webzero__split_first, 0, 0, 1, 1, "imx_std_webzero__split_first"};
static Val c_imx_std_webzero__read_request(Val p0, Val p1) {
Val *l_c = rt_box_new(p0);
Val *l_buf = rt_box_new(p1);
Val *l_data = rt_box_new(v_null());
Val *l_ip = rt_box_new(v_null());
Val *l_guard = rt_box_new(v_null());
Val *l_p = rt_box_new(v_null());
Val *l_chunk = rt_box_new(v_null());
g_cur_line = 1705;l_data = rt_box_new(rt_tostr((*l_buf)));
g_cur_line = 1706;l_ip = rt_box_new(({ Val _ia106[1] = {(*l_c)}; rt_method(g_nz, "peer_ip", _ia106, 1); }));
g_cur_line = 1707;l_guard = rt_box_new(v_int(0));
g_cur_line = 1708;while (rt_truth(rt_cmp((*l_guard), v_int(1000), "<"))) {
g_cur_line = 1709;l_p = rt_box_new(({ rt_trace_push("imx_std_webzero__parse_buf", 1710); Val _tr = c_imx_std_webzero__parse_buf((*l_c), (*l_data), (*l_ip)); rt_trace_pop(); _tr; }));
g_cur_line = 1710;if (rt_truth(rt_cmp(rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 1710); Val _tr = c_imx_std_webzero__jg((*l_p), v_str_lit("reject"), v_int(0)); rt_trace_pop(); _tr; }))), rt_neg(v_int(1)), "!="))) {
g_cur_line = 1711;return (*l_p);
}
g_cur_line = 1713;l_chunk = rt_box_new(({ Val _ia107[2] = {(*l_c), v_int(65536)}; rt_method(g_nz, "recv_str", _ia107, 2); }));
g_cur_line = 1714;if (rt_truth(rt_cmp(rt_len((*l_chunk)), v_int(0), "=="))) {
g_cur_line = 1715;return v_null();
}
g_cur_line = 1717;(*l_data) = rt_add((*l_data), (*l_chunk));
g_cur_line = 1718;(*l_guard) = rt_add((*l_guard), v_int(1));
}
g_cur_line = 1720;return v_null();
return v_null();
}
static Val wrap_c_imx_std_webzero__read_request(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__read_request(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__read_request = {wrap_c_imx_std_webzero__read_request, 0, 0, 2, 2, "imx_std_webzero__read_request"};
static Val c_imx_std_webzero__render_response(Val p0, Val p1) {
Val *l_req = rt_box_new(p0);
Val *l_r = rt_box_new(p1);
Val *l_status = rt_box_new(v_null());
Val *l_body = rt_box_new(v_null());
Val *l_hs = rt_box_new(v_null());
Val *l_parts = rt_box_new(v_null());
Val *l_k = rt_box_new(v_null());
Val *l_jar = rt_box_new(v_null());
Val *l_line = rt_box_new(v_null());
g_cur_line = 1726;l_status = rt_box_new(rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 1726); Val _tr = c_imx_std_webzero__jg((*l_r), v_str_lit("status"), v_int(200)); rt_trace_pop(); _tr; }))));
g_cur_line = 1727;l_body = rt_box_new(rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1727); Val _tr = c_imx_std_webzero__jg((*l_r), v_str_lit("body"), v_str_lit("")); rt_trace_pop(); _tr; })));
g_cur_line = 1728;l_hs = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 1731); Val _tr = c_imx_std_webzero__jg((*l_r), v_str_lit("headers"), rt_dict_of(0)); rt_trace_pop(); _tr; }));
g_cur_line = 1731;l_parts = rt_box_new(rt_arr_of(0));
g_cur_line = 1732;rt_arrappend((*l_parts), v_str_lit("HTTP/1.1 "));
g_cur_line = 1733;rt_arrappend((*l_parts), rt_tostr((*l_status)));
g_cur_line = 1734;rt_arrappend((*l_parts), v_str_lit(" "));
g_cur_line = 1735;rt_arrappend((*l_parts), ({ rt_trace_push("imx_std_webzero__status_text", 1735); Val _tr = c_imx_std_webzero__status_text((*l_status)); rt_trace_pop(); _tr; }));
g_cur_line = 1736;rt_arrappend((*l_parts), v_str_lit("\r\n"));
g_cur_line = 1737;if (rt_truth(rt_not(({ Val _ia108[2] = {(*l_hs), v_str_lit("Server")}; rt_method(g_json, "has", _ia108, 2); })))) {
g_cur_line = 1738;rt_arrappend((*l_parts), v_str_lit("Server: impor-webzero/"));
g_cur_line = 1739;rt_arrappend((*l_parts), g_imx_std_webzero_VERSION);
g_cur_line = 1740;rt_arrappend((*l_parts), v_str_lit("\r\n"));
}
g_cur_line = 1742;if (rt_truth(rt_not(({ Val _ia109[2] = {(*l_hs), v_str_lit("Content-Type")}; rt_method(g_json, "has", _ia109, 2); })))) {
g_cur_line = 1743;rt_arrappend((*l_parts), v_str_lit("Content-Type: text/plain; charset=utf-8\r\n"));
}
g_cur_line = 1745;l_k = rt_box_new(v_null());
{
Val _t48_a = rt_method((*l_hs), "keys", 0, 0);
Val _t48_k = rt_iter_list(_t48_a);
for (long long _t48_i = 0; _t48_i < rt_iter_n(_t48_k); _t48_i++) {
(*l_k) = rt_iter_at(_t48_k, _t48_i);
g_cur_line = 1746;rt_arrappend((*l_parts), rt_tostr((*l_k)));
g_cur_line = 1747;rt_arrappend((*l_parts), v_str_lit(": "));
g_cur_line = 1748;rt_arrappend((*l_parts), rt_tostr(rt_index((*l_hs), (*l_k))));
g_cur_line = 1749;rt_arrappend((*l_parts), v_str_lit("\r\n"));
}
}
g_cur_line = 1751;l_jar = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 1752); Val _tr = c_imx_std_webzero__jg((*l_r), v_str_lit("set_cookies"), v_null()); rt_trace_pop(); _tr; }));
g_cur_line = 1752;if (rt_truth(rt_cmp((*l_jar), v_null(), "!="))) {
g_cur_line = 1753;l_line = rt_box_new(v_null());
{
Val _t49_a = (*l_jar);
Val _t49_k = rt_iter_list(_t49_a);
for (long long _t49_i = 0; _t49_i < rt_iter_n(_t49_k); _t49_i++) {
(*l_line) = rt_iter_at(_t49_k, _t49_i);
g_cur_line = 1754;rt_arrappend((*l_parts), v_str_lit("Set-Cookie: "));
g_cur_line = 1755;rt_arrappend((*l_parts), rt_tostr((*l_line)));
g_cur_line = 1756;rt_arrappend((*l_parts), v_str_lit("\r\n"));
}
}
}
g_cur_line = 1759;rt_arrappend((*l_parts), v_str_lit("Content-Length: "));
g_cur_line = 1760;rt_arrappend((*l_parts), rt_tostr(({ Val _ia110[1] = {(*l_body)}; rt_method(g_nz, "byte_len", _ia110, 1); })));
g_cur_line = 1761;if (rt_truth(({ rt_trace_push("imx_std_webzero__jg", 1762); Val _tr = c_imx_std_webzero__jg((*l_r), v_str_lit("close"), v_bool(0)); rt_trace_pop(); _tr; }))) {
g_cur_line = 1762;rt_arrappend((*l_parts), v_str_lit("\r\nConnection: close\r\n\r\n"));
}
else {
g_cur_line = 1764;rt_arrappend((*l_parts), v_str_lit("\r\nConnection: keep-alive\r\n\r\n"));
}
g_cur_line = 1766;rt_arrappend((*l_parts), (*l_body));
g_cur_line = 1767;return ({ Val _ib111[2] = {(*l_parts), v_str_lit("")}; rt_builtin_call("strjoin", _ib111, 2); });
return v_null();
}
static Val wrap_c_imx_std_webzero__render_response(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__render_response(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__render_response = {wrap_c_imx_std_webzero__render_response, 0, 0, 2, 2, "imx_std_webzero__render_response"};
static Val c_imx_std_webzero__count_response(Val p0) {
Val *l_r = rt_box_new(p0);
Val *l_status = rt_box_new(v_null());
g_cur_line = 1771;l_status = rt_box_new(rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 1771); Val _tr = c_imx_std_webzero__jg((*l_r), v_str_lit("status"), v_int(200)); rt_trace_pop(); _tr; }))));
g_cur_line = 1772;if (rt_truth(rt_cmp((*l_status), v_int(500), ">="))) {
g_cur_line = 1773;rt_arr_set(g_imx_std_webzero___stats, v_str_lit("s5xx"), rt_add(rt_to_int(rt_to_num(rt_index(g_imx_std_webzero___stats, v_str_lit("s5xx")))), v_int(1)));
}
else {
g_cur_line = 1775;if (rt_truth(rt_cmp((*l_status), v_int(400), ">="))) {
g_cur_line = 1776;rt_arr_set(g_imx_std_webzero___stats, v_str_lit("s4xx"), rt_add(rt_to_int(rt_to_num(rt_index(g_imx_std_webzero___stats, v_str_lit("s4xx")))), v_int(1)));
}
else {
g_cur_line = 1778;rt_arr_set(g_imx_std_webzero___stats, v_str_lit("s2xx"), rt_add(rt_to_int(rt_to_num(rt_index(g_imx_std_webzero___stats, v_str_lit("s2xx")))), v_int(1)));
}
}
g_cur_line = 1781;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_webzero__count_response(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__count_response(args[0]); }
static Fn fob_c_imx_std_webzero__count_response = {wrap_c_imx_std_webzero__count_response, 0, 0, 1, 1, "imx_std_webzero__count_response"};
static Val c_imx_std_webzero__write_response(Val p0, Val p1, Val p2) {
Val *l_c = rt_box_new(p0);
Val *l_req = rt_box_new(p1);
Val *l_r = rt_box_new(p2);
Val *l_t0 = rt_box_new(v_null());
Val *l_s = rt_box_new(v_null());
Val *l_t1 = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
Val *l_t2 = rt_box_new(v_null());
g_cur_line = 1785;l_t0 = rt_box_new(rt_clock());
g_cur_line = 1786;l_s = rt_box_new(({ rt_trace_push("imx_std_webzero__render_response", 1787); Val _tr = c_imx_std_webzero__render_response((*l_req), (*l_r)); rt_trace_pop(); _tr; }));
g_cur_line = 1787;l_t1 = rt_box_new(rt_clock());
g_cur_line = 1788;l_n = rt_box_new(({ Val _ia112[2] = {(*l_c), (*l_s)}; rt_method(g_nz, "send_str", _ia112, 2); }));
g_cur_line = 1789;l_t2 = rt_box_new(rt_clock());
g_cur_line = 1790;rt_arr_set(g_imx_std_webzero___prof, v_str_lit("render"), rt_add(rt_index(g_imx_std_webzero___prof, v_str_lit("render")), rt_mul(rt_sub((*l_t1), (*l_t0)), v_int(1000))));
g_cur_line = 1791;rt_arr_set(g_imx_std_webzero___prof, v_str_lit("send"), rt_add(rt_index(g_imx_std_webzero___prof, v_str_lit("send")), rt_mul(rt_sub((*l_t2), (*l_t1)), v_int(1000))));
g_cur_line = 1792;if (rt_truth(rt_cmp((*l_n), v_int(0), ">"))) {
g_cur_line = 1793;rt_arr_set(g_imx_std_webzero___stats, v_str_lit("bytes_out"), rt_add(rt_to_int(rt_to_num(rt_index(g_imx_std_webzero___stats, v_str_lit("bytes_out")))), (*l_n)));
}
g_cur_line = 1795;({ rt_trace_push("imx_std_webzero__count_response", 1796); Val _tr = c_imx_std_webzero__count_response((*l_r)); rt_trace_pop(); _tr; });
g_cur_line = 1796;return (*l_n);
return v_null();
}
static Val wrap_c_imx_std_webzero__write_response(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__write_response(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero__write_response = {wrap_c_imx_std_webzero__write_response, 0, 0, 3, 3, "imx_std_webzero__write_response"};
static Val c_imx_std_webzero__keep_alive(Val p0, Val p1) {
Val *l_req = rt_box_new(p0);
Val *l_r = rt_box_new(p1);
Val *l_conn = rt_box_new(v_null());
g_cur_line = 1800;if (rt_truth(({ rt_trace_push("imx_std_webzero__jg", 1801); Val _tr = c_imx_std_webzero__jg((*l_r), v_str_lit("close"), v_bool(0)); rt_trace_pop(); _tr; }))) {
g_cur_line = 1801;return v_bool(0);
}
g_cur_line = 1803;l_conn = rt_box_new(rt_lower(rt_tostr(({ rt_trace_push("imx_std_webzero_header_of", 1803); Val _tr = c_imx_std_webzero_header_of((*l_req), v_str_lit("connection"), v_str_lit("")); rt_trace_pop(); _tr; }))));
g_cur_line = 1804;if (rt_truth(rt_cmp((*l_conn), v_str_lit("close"), "=="))) {
g_cur_line = 1805;return v_bool(0);
}
g_cur_line = 1807;if (rt_truth(({ Val _an50 = (rt_cmp(rt_tostr(rt_index((*l_req), v_str_lit("proto"))), v_str_lit("HTTP/1.0"), "==")); rt_truth(_an50) ? (rt_cmp((*l_conn), v_str_lit("keep-alive"), "!=")) : _an50; }))) {
g_cur_line = 1808;return v_bool(0);
}
g_cur_line = 1810;return v_bool(1);
return v_null();
}
static Val wrap_c_imx_std_webzero__keep_alive(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__keep_alive(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__keep_alive = {wrap_c_imx_std_webzero__keep_alive, 0, 0, 2, 2, "imx_std_webzero__keep_alive"};
static Val c_imx_std_webzero__serve_conn(Val p0, Val p1) {
Val *l_c = rt_box_new(p0);
Val *l_a = rt_box_new(p1);
Val *l_buf = rt_box_new(v_null());
Val *l_served = rt_box_new(v_null());
Val *l_parsed = rt_box_new(v_null());
Val *l_req = rt_box_new(v_null());
Val *l_t0 = rt_box_new(v_null());
Val *l_r = rt_box_new(v_null());
Val *l_e = rt_box_new(v_null());
Val *l_ka = rt_box_new(v_null());
Val *l_ms = rt_box_new(v_null());
g_cur_line = 1816;l_buf = rt_box_new(v_str_lit(""));
g_cur_line = 1817;l_served = rt_box_new(v_int(0));
g_cur_line = 1818;while (rt_truth(rt_cmp((*l_served), v_int(100), "<"))) {
g_cur_line = 1819;l_parsed = rt_box_new(({ rt_trace_push("imx_std_webzero__read_request", 1820); Val _tr = c_imx_std_webzero__read_request((*l_c), (*l_buf)); rt_trace_pop(); _tr; }));
g_cur_line = 1820;if (rt_truth(rt_cmp((*l_parsed), v_null(), "=="))) {
g_cur_line = 1821;break;
}
g_cur_line = 1823;if (rt_truth(rt_cmp(rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 1823); Val _tr = c_imx_std_webzero__jg((*l_parsed), v_str_lit("reject"), v_int(0)); rt_trace_pop(); _tr; }))), v_int(0), "!="))) {
g_cur_line = 1824;({ rt_trace_push("imx_std_webzero__write_response", 1825); Val _tr = c_imx_std_webzero__write_response((*l_c), v_null(), ({ rt_trace_push("imx_std_webzero_error", 1824); Val _tr = c_imx_std_webzero_error(v_int(411), v_str_lit("length_required"), v_str_lit("不支持 chunked 请求体，请带 Content-Length"), v_null()); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
g_cur_line = 1825;break;
}
g_cur_line = 1827;l_req = rt_box_new(rt_index((*l_parsed), v_str_lit("req")));
g_cur_line = 1828;(*l_buf) = rt_tostr(rt_index((*l_parsed), v_str_lit("rest")));
g_cur_line = 1829;rt_arr_set(g_imx_std_webzero___stats, v_str_lit("requests"), rt_add(rt_to_int(rt_to_num(rt_index(g_imx_std_webzero___stats, v_str_lit("requests")))), v_int(1)));
g_cur_line = 1830;g_imx_std_webzero___since_gc = rt_add(g_imx_std_webzero___since_gc, v_int(1));
g_cur_line = 1831;l_t0 = rt_box_new(rt_clock());
g_cur_line = 1832;l_r = rt_box_new(v_null());
g_cur_line = 1833;if (setjmp(g_jmp_stack[g_jmp_n]) == 0) {
g_jmp_n++;
g_cur_line = 1834;(*l_r) = ({ rt_trace_push("imx_std_webzero__dispatch", 1835); Val _tr = c_imx_std_webzero__dispatch((*l_a), (*l_req)); rt_trace_pop(); _tr; });
g_jmp_n--;
} else {
g_jmp_n--;
{
l_e = rt_box_new(rt_err_obj());
g_cur_line = 1836;rt_arr_set(g_imx_std_webzero___stats, v_str_lit("errors"), rt_add(rt_to_int(rt_to_num(rt_index(g_imx_std_webzero___stats, v_str_lit("errors")))), v_int(1)));
g_cur_line = 1837;(*l_r) = ({ rt_trace_push("imx_std_webzero_error", 1839); Val _tr = c_imx_std_webzero_error(v_int(500), v_str_lit("dispatch_error"), rt_tostr(rt_getattr((*l_e), "msg")), (*l_req)); rt_trace_pop(); _tr; });
}
}
g_cur_line = 1839;if (rt_truth(rt_cmp((*l_r), v_null(), "=="))) {
g_cur_line = 1840;(*l_r) = ({ rt_trace_push("imx_std_webzero_error", 1842); Val _tr = c_imx_std_webzero_error(v_int(500), v_str_lit("empty_response"), v_str_lit("处理器没有返回响应"), (*l_req)); rt_trace_pop(); _tr; });
}
g_cur_line = 1842;rt_arr_set(g_imx_std_webzero___prof, v_str_lit("dispatch"), ({ Val _bo43 = rt_index(g_imx_std_webzero___prof, v_str_lit("dispatch")); Val _bo44 = ({ Val _bo41 = ({ Val _bo39 = rt_clock(); Val _bo40 = (*l_t0); rt_sub(_bo39, _bo40); }); Val _bo42 = v_int(1000); rt_mul(_bo41, _bo42); }); rt_add(_bo43, _bo44); }));
g_cur_line = 1843;l_ka = rt_box_new(({ rt_trace_push("imx_std_webzero__keep_alive", 1844); Val _tr = c_imx_std_webzero__keep_alive((*l_req), (*l_r)); rt_trace_pop(); _tr; }));
g_cur_line = 1844;if (rt_truth(rt_not((*l_ka)))) {
g_cur_line = 1845;rt_arr_set((*l_r), v_str_lit("close"), v_bool(1));
}
g_cur_line = 1847;({ rt_trace_push("imx_std_webzero_header", 1848); Val _tr = c_imx_std_webzero_header((*l_r), v_str_lit("X-Request-Id"), rt_tostr(rt_index((*l_req), v_str_lit("id")))); rt_trace_pop(); _tr; });
g_cur_line = 1848;({ rt_trace_push("imx_std_webzero__write_response", 1849); Val _tr = c_imx_std_webzero__write_response((*l_c), (*l_req), (*l_r)); rt_trace_pop(); _tr; });
g_cur_line = 1849;if (rt_truth(rt_index((*l_a), v_str_lit("log")))) {
g_cur_line = 1850;l_ms = rt_box_new(({ Val _ib113[1] = {({ Val _bo47 = ({ Val _bo45 = rt_clock(); Val _bo46 = (*l_t0); rt_sub(_bo45, _bo46); }); Val _bo48 = v_int(1000); rt_mul(_bo47, _bo48); })}; rt_builtin_call("floor", _ib113, 1); }));
g_cur_line = 1851;Val _pv52 = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_tostr(rt_index((*l_req), v_str_lit("ip"))), v_str_lit(" ")), rt_tostr(rt_index((*l_req), v_str_lit("method")))), v_str_lit(" ")), rt_tostr(rt_index((*l_req), v_str_lit("path")))), v_str_lit(" → ")), rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1851); Val _tr = c_imx_std_webzero__jg((*l_r), v_str_lit("status"), v_int(0)); rt_trace_pop(); _tr; }))), v_str_lit(" (")), rt_tostr((*l_ms))), v_str_lit("ms)"));
rt_print_val(_pv52); rt_print_nl();
}
g_cur_line = 1853;(*l_served) = rt_add((*l_served), v_int(1));
g_cur_line = 1854;if (rt_truth(rt_not((*l_ka)))) {
g_cur_line = 1855;break;
}
}
g_cur_line = 1858;return ({ Val _ia114[1] = {(*l_c)}; rt_method(g_nz, "close_conn", _ia114, 1); });
return v_null();
}
static Val wrap_c_imx_std_webzero__serve_conn(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__serve_conn(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__serve_conn = {wrap_c_imx_std_webzero__serve_conn, 0, 0, 2, 2, "imx_std_webzero__serve_conn"};
static Val c_imx_std_webzero__parse_buf(Val p0, Val p1, Val p2) {
Val *l_c = rt_box_new(p0);
Val *l_buf = rt_box_new(p1);
Val *l_ip = rt_box_new(p2);
Val *l_data = rt_box_new(v_null());
Val *l_idx = rt_box_new(v_null());
Val *l_head = rt_box_new(v_null());
Val *l_rest = rt_box_new(v_null());
Val *l_eol = rt_box_new(v_null());
Val *l_a = rt_box_new(v_null());
Val *l_method = rt_box_new(v_null());
Val *l_ms = rt_box_new(v_null());
Val *l_b = rt_box_new(v_null());
Val *l_target = rt_box_new(v_null());
Val *l_proto = rt_box_new(v_null());
Val *l_headers = rt_box_new(v_null());
Val *l_pos = rt_box_new(v_null());
Val *l_e = rt_box_new(v_null());
Val *l_ci = rt_box_new(v_null());
Val *l_k = rt_box_new(v_null());
Val *l_path = rt_box_new(v_null());
Val *l_qs = rt_box_new(v_null());
Val *l_qpos = rt_box_new(v_null());
Val *l_cl = rt_box_new(v_null());
Val *l_cls = rt_box_new(v_null());
Val *l_realbody = rt_box_new(v_null());
Val *l_leftover = rt_box_new(v_null());
Val *l_rid = rt_box_new(v_null());
Val *l_peer = rt_box_new(v_null());
Val *l_now = rt_box_new(v_null());
Val *l_req = rt_box_new(v_null());
g_cur_line = 1876;l_data = rt_box_new(rt_tostr((*l_buf)));
g_cur_line = 1877;l_idx = rt_box_new(rt_strfind((*l_data), v_str_lit("\r\n\r\n"), v_int(0)));
g_cur_line = 1878;if (rt_truth(rt_cmp((*l_idx), v_int(0), "<"))) {
g_cur_line = 1879;return rt_dict_of(3, v_str_lit("req"), v_null(), v_str_lit("rest"), (*l_data), v_str_lit("reject"), rt_neg(v_int(1)));
}
g_cur_line = 1881;l_head = rt_box_new(rt_strcut((*l_data), v_int(0), (*l_idx)));
g_cur_line = 1882;l_rest = rt_box_new(rt_strcut((*l_data), rt_add((*l_idx), v_int(4)), rt_len((*l_data))));
g_cur_line = 1884;l_eol = rt_box_new(rt_strfind((*l_head), v_str_lit("\r\n"), v_int(0)));
g_cur_line = 1885;if (rt_truth(rt_cmp((*l_eol), v_int(0), "<"))) {
g_cur_line = 1886;(*l_eol) = (*l_idx);
}
g_cur_line = 1888;l_a = rt_box_new(rt_strfind((*l_head), v_str_lit(" "), v_int(0)));
g_cur_line = 1889;if (rt_truth(({ Val _or53 = (rt_cmp((*l_a), v_int(0), "<")); rt_truth(_or53) ? _or53 : (rt_cmp((*l_a), (*l_eol), ">=")); }))) {
g_cur_line = 1890;return rt_dict_of(3, v_str_lit("req"), v_null(), v_str_lit("rest"), (*l_data), v_str_lit("reject"), v_int(400));
}
g_cur_line = 1892;l_method = rt_box_new(rt_upper(rt_strcut((*l_head), v_int(0), (*l_a))));
g_cur_line = 1893;l_ms = rt_box_new(rt_add((*l_a), v_int(1)));
g_cur_line = 1894;while (rt_truth(({ Val _an54 = (rt_cmp((*l_ms), (*l_eol), "<")); rt_truth(_an54) ? (rt_cmp(rt_strcut((*l_head), (*l_ms), rt_add((*l_ms), v_int(1))), v_str_lit(" "), "==")) : _an54; }))) {
g_cur_line = 1895;(*l_ms) = rt_add((*l_ms), v_int(1));
}
g_cur_line = 1897;l_b = rt_box_new(rt_strfind((*l_head), v_str_lit(" "), (*l_ms)));
g_cur_line = 1898;l_target = rt_box_new(v_str_lit(""));
g_cur_line = 1899;l_proto = rt_box_new(v_str_lit("HTTP/1.1"));
g_cur_line = 1900;if (rt_truth(({ Val _or55 = (rt_cmp((*l_b), v_int(0), "<")); rt_truth(_or55) ? _or55 : (rt_cmp((*l_b), (*l_eol), ">=")); }))) {
g_cur_line = 1901;(*l_target) = rt_strcut((*l_head), (*l_ms), (*l_eol));
}
else {
g_cur_line = 1903;(*l_target) = rt_strcut((*l_head), (*l_ms), (*l_b));
g_cur_line = 1904;if (rt_truth(rt_cmp(rt_add((*l_b), v_int(1)), (*l_eol), "<"))) {
g_cur_line = 1905;(*l_proto) = rt_strcut((*l_head), rt_add((*l_b), v_int(1)), (*l_eol));
}
}
g_cur_line = 1908;if (rt_truth(rt_cmp(rt_len((*l_target)), v_int(0), "=="))) {
g_cur_line = 1909;return rt_dict_of(3, v_str_lit("req"), v_null(), v_str_lit("rest"), (*l_data), v_str_lit("reject"), v_int(400));
}
g_cur_line = 1914;l_headers = rt_box_new(rt_dict_of(0));
g_cur_line = 1915;l_pos = rt_box_new(rt_add((*l_eol), v_int(2)));
g_cur_line = 1916;while (rt_truth(rt_cmp((*l_pos), (*l_idx), "<"))) {
g_cur_line = 1917;l_e = rt_box_new(rt_strfind((*l_head), v_str_lit("\r\n"), (*l_pos)));
g_cur_line = 1918;if (rt_truth(({ Val _or56 = (rt_cmp((*l_e), v_int(0), "<")); rt_truth(_or56) ? _or56 : (rt_cmp((*l_e), (*l_idx), ">")); }))) {
g_cur_line = 1919;(*l_e) = (*l_idx);
}
g_cur_line = 1921;l_ci = rt_box_new(rt_strfind((*l_head), v_str_lit(":"), (*l_pos)));
g_cur_line = 1922;if (rt_truth(({ Val _an57 = (rt_cmp((*l_ci), (*l_pos), ">")); rt_truth(_an57) ? (rt_cmp((*l_ci), (*l_e), "<")) : _an57; }))) {
g_cur_line = 1923;l_k = rt_box_new(rt_strcut((*l_head), (*l_pos), (*l_ci)));
g_cur_line = 1924;if (rt_truth(({ Val _bo49 = rt_strfind((*l_k), v_str_lit(" "), v_int(0)); Val _bo50 = v_int(0); rt_cmp(_bo49, _bo50, ">="); }))) {
g_cur_line = 1925;(*l_k) = ({ rt_trace_push("imx_std_webzero__trim_fast", 1927); Val _tr = c_imx_std_webzero__trim_fast((*l_k)); rt_trace_pop(); _tr; });
}
g_cur_line = 1927;rt_arr_set((*l_headers), rt_lower((*l_k)), ({ rt_trace_push("imx_std_webzero__trim_fast", 1929); Val _tr = c_imx_std_webzero__trim_fast(rt_strcut((*l_head), rt_add((*l_ci), v_int(1)), (*l_e))); rt_trace_pop(); _tr; }));
}
g_cur_line = 1929;(*l_pos) = rt_add((*l_e), v_int(2));
}
g_cur_line = 1931;if (rt_truth(rt_cmp(rt_lower(rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1931); Val _tr = c_imx_std_webzero__jg((*l_headers), v_str_lit("transfer-encoding"), v_str_lit("")); rt_trace_pop(); _tr; }))), v_str_lit("chunked"), "=="))) {
g_cur_line = 1932;return rt_dict_of(3, v_str_lit("req"), v_null(), v_str_lit("rest"), (*l_data), v_str_lit("reject"), v_int(411));
}
g_cur_line = 1934;l_path = rt_box_new((*l_target));
g_cur_line = 1935;l_qs = rt_box_new(v_str_lit(""));
g_cur_line = 1936;l_qpos = rt_box_new(rt_strfind((*l_target), v_str_lit("?"), v_int(0)));
g_cur_line = 1937;if (rt_truth(rt_cmp((*l_qpos), v_int(0), ">="))) {
g_cur_line = 1938;(*l_path) = rt_strcut((*l_target), v_int(0), (*l_qpos));
g_cur_line = 1939;(*l_qs) = rt_strcut((*l_target), rt_add((*l_qpos), v_int(1)), rt_len((*l_target)));
}
g_cur_line = 1941;(*l_path) = ({ rt_trace_push("imx_std_webzero__decode", 1942); Val _tr = c_imx_std_webzero__decode((*l_path), v_bool(0)); rt_trace_pop(); _tr; });
g_cur_line = 1942;l_cl = rt_box_new(v_int(0));
g_cur_line = 1943;l_cls = rt_box_new(rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1943); Val _tr = c_imx_std_webzero__jg((*l_headers), v_str_lit("content-length"), v_str_lit("0")); rt_trace_pop(); _tr; })));
g_cur_line = 1944;if (rt_truth(rt_cmp(rt_len((*l_cls)), v_int(0), ">"))) {
g_cur_line = 1945;(*l_cl) = rt_to_int(rt_to_num((*l_cls)));
}
g_cur_line = 1948;l_realbody = rt_box_new(v_str_lit(""));
g_cur_line = 1949;l_leftover = rt_box_new((*l_rest));
g_cur_line = 1950;if (rt_truth(rt_cmp((*l_cl), v_int(0), ">"))) {
g_cur_line = 1951;if (rt_truth(({ Val _bo51 = ({ Val _ia115[1] = {(*l_rest)}; rt_method(g_nz, "byte_len", _ia115, 1); }); Val _bo52 = (*l_cl); rt_cmp(_bo51, _bo52, "<"); }))) {
g_cur_line = 1952;return rt_dict_of(3, v_str_lit("req"), v_null(), v_str_lit("rest"), (*l_data), v_str_lit("reject"), rt_neg(v_int(1)));
}
g_cur_line = 1954;(*l_realbody) = ({ rt_trace_push("imx_std_webzero__cut_bytes", 1955); Val _tr = c_imx_std_webzero__cut_bytes((*l_rest), (*l_cl)); rt_trace_pop(); _tr; });
g_cur_line = 1955;(*l_leftover) = ({ rt_trace_push("imx_std_webzero__drop_bytes", 1957); Val _tr = c_imx_std_webzero__drop_bytes((*l_rest), (*l_cl)); rt_trace_pop(); _tr; });
}
g_cur_line = 1957;g_imx_std_webzero___seq = rt_add(g_imx_std_webzero___seq, v_int(1));
g_cur_line = 1958;l_rid = rt_box_new(({ Val _bo57 = rt_add(rt_tostr(g_imx_std_webzero___seq), v_str_lit("-")); Val _bo58 = rt_tostr(({ Val _bo55 = rt_to_int(rt_to_num(({ Val _bo53 = rt_clock(); Val _bo54 = v_int(1000); rt_mul(_bo53, _bo54); }))); Val _bo56 = v_int(100000); rt_mod(_bo55, _bo56); })); rt_add(_bo57, _bo58); }));
g_cur_line = 1959;l_peer = rt_box_new(rt_tostr((*l_ip)));
g_cur_line = 1960;if (rt_truth(rt_cmp(rt_len((*l_peer)), v_int(0), "=="))) {
g_cur_line = 1961;(*l_peer) = ({ Val _ia116[1] = {(*l_c)}; rt_method(g_nz, "peer_ip", _ia116, 1); });
}
g_cur_line = 1963;l_now = rt_box_new(rt_clock());
g_cur_line = 1964;l_req = rt_box_new(rt_dict_of(15, v_str_lit("method"), (*l_method), v_str_lit("path"), (*l_path), v_str_lit("raw_target"), (*l_target), v_str_lit("query"), ({ rt_trace_push("imx_std_webzero__parse_query", 1966); Val _tr = c_imx_std_webzero__parse_query((*l_qs)); rt_trace_pop(); _tr; }), v_str_lit("raw_query"), (*l_qs), v_str_lit("headers"), (*l_headers), v_str_lit("body"), (*l_realbody), v_str_lit("form"), ({ rt_trace_push("imx_std_webzero__parse_form", 1967); Val _tr = c_imx_std_webzero__parse_form((*l_headers), (*l_realbody)); rt_trace_pop(); _tr; }), v_str_lit("cookies"), ({ rt_trace_push("imx_std_webzero__parse_cookies", 1968); Val _tr = c_imx_std_webzero__parse_cookies(rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1968); Val _tr = c_imx_std_webzero__jg((*l_headers), v_str_lit("cookie"), v_str_lit("")); rt_trace_pop(); _tr; }))); rt_trace_pop(); _tr; }), v_str_lit("params"), rt_dict_of(0), v_str_lit("ip"), (*l_peer), v_str_lit("id"), (*l_rid), v_str_lit("proto"), (*l_proto), v_str_lit("started"), (*l_now), v_str_lit("boot"), (*l_now)));
g_cur_line = 1972;return rt_dict_of(3, v_str_lit("req"), (*l_req), v_str_lit("rest"), (*l_leftover), v_str_lit("reject"), v_int(0));
return v_null();
}
static Val wrap_c_imx_std_webzero__parse_buf(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__parse_buf(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero__parse_buf = {wrap_c_imx_std_webzero__parse_buf, 0, 0, 3, 3, "imx_std_webzero__parse_buf"};
static Val c_imx_std_webzero__drain(Val p0, Val p1) {
Val *l_st = rt_box_new(p0);
Val *l_a = rt_box_new(p1);
Val *l_c = rt_box_new(v_null());
Val *l_peer = rt_box_new(v_null());
Val *l_guard = rt_box_new(v_null());
Val *l_tp = rt_box_new(v_null());
Val *l_p = rt_box_new(v_null());
Val *l_rj = rt_box_new(v_null());
Val *l_req = rt_box_new(v_null());
Val *l_t0 = rt_box_new(v_null());
Val *l_r = rt_box_new(v_null());
Val *l_e = rt_box_new(v_null());
Val *l_ka = rt_box_new(v_null());
Val *l_ms = rt_box_new(v_null());
g_cur_line = 1981;l_c = rt_box_new(rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 1981); Val _tr = c_imx_std_webzero__jg((*l_st), v_str_lit("s"), rt_neg(v_int(1))); rt_trace_pop(); _tr; }))));
g_cur_line = 1982;l_peer = rt_box_new(rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1982); Val _tr = c_imx_std_webzero__jg((*l_st), v_str_lit("ip"), v_str_lit("")); rt_trace_pop(); _tr; })));
g_cur_line = 1983;l_guard = rt_box_new(v_int(0));
g_cur_line = 1984;while (rt_truth(rt_cmp((*l_guard), v_int(100), "<"))) {
g_cur_line = 1985;l_tp = rt_box_new(rt_clock());
g_cur_line = 1986;l_p = rt_box_new(({ rt_trace_push("imx_std_webzero__parse_buf", 1987); Val _tr = c_imx_std_webzero__parse_buf((*l_c), rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 1986); Val _tr = c_imx_std_webzero__jg((*l_st), v_str_lit("buf"), v_str_lit("")); rt_trace_pop(); _tr; })), (*l_peer)); rt_trace_pop(); _tr; }));
g_cur_line = 1987;rt_arr_set(g_imx_std_webzero___prof, v_str_lit("parse"), ({ Val _bo63 = rt_index(g_imx_std_webzero___prof, v_str_lit("parse")); Val _bo64 = ({ Val _bo61 = ({ Val _bo59 = rt_clock(); Val _bo60 = (*l_tp); rt_sub(_bo59, _bo60); }); Val _bo62 = v_int(1000); rt_mul(_bo61, _bo62); }); rt_add(_bo63, _bo64); }));
g_cur_line = 1988;l_rj = rt_box_new(rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 1988); Val _tr = c_imx_std_webzero__jg((*l_p), v_str_lit("reject"), v_int(0)); rt_trace_pop(); _tr; }))));
g_cur_line = 1989;if (rt_truth(rt_cmp((*l_rj), rt_neg(v_int(1)), "=="))) {
g_cur_line = 1990;return v_bool(1);
}
g_cur_line = 1992;if (rt_truth(rt_cmp((*l_rj), v_int(0), "!="))) {
g_cur_line = 1993;if (rt_truth(rt_cmp((*l_rj), v_int(411), "=="))) {
g_cur_line = 1994;({ rt_trace_push("imx_std_webzero__write_response", 1995); Val _tr = c_imx_std_webzero__write_response((*l_c), v_null(), ({ rt_trace_push("imx_std_webzero_error", 1994); Val _tr = c_imx_std_webzero_error(v_int(411), v_str_lit("length_required"), v_str_lit("不支持 chunked 请求体，请带 Content-Length"), v_null()); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
}
else {
g_cur_line = 1996;({ rt_trace_push("imx_std_webzero__write_response", 1998); Val _tr = c_imx_std_webzero__write_response((*l_c), v_null(), ({ rt_trace_push("imx_std_webzero_error", 1996); Val _tr = c_imx_std_webzero_error(v_int(400), v_str_lit("bad_request"), v_str_lit("请求行不合法"), v_null()); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
}
g_cur_line = 1998;return v_bool(0);
}
g_cur_line = 2000;l_req = rt_box_new(({ rt_trace_push("imx_std_webzero__jg", 2001); Val _tr = c_imx_std_webzero__jg((*l_p), v_str_lit("req"), v_null()); rt_trace_pop(); _tr; }));
g_cur_line = 2001;if (rt_truth(rt_cmp((*l_req), v_null(), "=="))) {
g_cur_line = 2002;return v_bool(1);
}
g_cur_line = 2004;rt_arr_set((*l_st), v_str_lit("buf"), rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 2004); Val _tr = c_imx_std_webzero__jg((*l_p), v_str_lit("rest"), v_str_lit("")); rt_trace_pop(); _tr; })));
g_cur_line = 2005;rt_arr_set(g_imx_std_webzero___stats, v_str_lit("requests"), rt_add(rt_to_int(rt_to_num(rt_index(g_imx_std_webzero___stats, v_str_lit("requests")))), v_int(1)));
g_cur_line = 2006;g_imx_std_webzero___since_gc = rt_add(g_imx_std_webzero___since_gc, v_int(1));
g_cur_line = 2007;l_t0 = rt_box_new(rt_clock());
g_cur_line = 2008;l_r = rt_box_new(v_null());
g_cur_line = 2009;if (setjmp(g_jmp_stack[g_jmp_n]) == 0) {
g_jmp_n++;
g_cur_line = 2010;(*l_r) = ({ rt_trace_push("imx_std_webzero__dispatch", 2011); Val _tr = c_imx_std_webzero__dispatch((*l_a), (*l_req)); rt_trace_pop(); _tr; });
g_jmp_n--;
} else {
g_jmp_n--;
{
l_e = rt_box_new(rt_err_obj());
g_cur_line = 2012;rt_arr_set(g_imx_std_webzero___stats, v_str_lit("errors"), rt_add(rt_to_int(rt_to_num(rt_index(g_imx_std_webzero___stats, v_str_lit("errors")))), v_int(1)));
g_cur_line = 2013;(*l_r) = ({ rt_trace_push("imx_std_webzero_error", 2015); Val _tr = c_imx_std_webzero_error(v_int(500), v_str_lit("dispatch_error"), rt_tostr(rt_getattr((*l_e), "msg")), (*l_req)); rt_trace_pop(); _tr; });
}
}
g_cur_line = 2015;if (rt_truth(rt_cmp((*l_r), v_null(), "=="))) {
g_cur_line = 2016;(*l_r) = ({ rt_trace_push("imx_std_webzero_error", 2018); Val _tr = c_imx_std_webzero_error(v_int(500), v_str_lit("empty_response"), v_str_lit("处理器没有返回响应"), (*l_req)); rt_trace_pop(); _tr; });
}
g_cur_line = 2018;rt_arr_set(g_imx_std_webzero___prof, v_str_lit("dispatch"), ({ Val _bo69 = rt_index(g_imx_std_webzero___prof, v_str_lit("dispatch")); Val _bo70 = ({ Val _bo67 = ({ Val _bo65 = rt_clock(); Val _bo66 = (*l_t0); rt_sub(_bo65, _bo66); }); Val _bo68 = v_int(1000); rt_mul(_bo67, _bo68); }); rt_add(_bo69, _bo70); }));
g_cur_line = 2019;l_ka = rt_box_new(({ rt_trace_push("imx_std_webzero__keep_alive", 2020); Val _tr = c_imx_std_webzero__keep_alive((*l_req), (*l_r)); rt_trace_pop(); _tr; }));
g_cur_line = 2020;if (rt_truth(rt_not((*l_ka)))) {
g_cur_line = 2021;rt_arr_set((*l_r), v_str_lit("close"), v_bool(1));
}
g_cur_line = 2023;({ rt_trace_push("imx_std_webzero_header", 2024); Val _tr = c_imx_std_webzero_header((*l_r), v_str_lit("X-Request-Id"), rt_tostr(rt_index((*l_req), v_str_lit("id")))); rt_trace_pop(); _tr; });
g_cur_line = 2024;({ rt_trace_push("imx_std_webzero__write_response", 2025); Val _tr = c_imx_std_webzero__write_response((*l_c), (*l_req), (*l_r)); rt_trace_pop(); _tr; });
g_cur_line = 2025;if (rt_truth(rt_index((*l_a), v_str_lit("log")))) {
g_cur_line = 2026;l_ms = rt_box_new(({ Val _ib117[1] = {({ Val _bo73 = ({ Val _bo71 = rt_clock(); Val _bo72 = (*l_t0); rt_sub(_bo71, _bo72); }); Val _bo74 = v_int(1000); rt_mul(_bo73, _bo74); })}; rt_builtin_call("floor", _ib117, 1); }));
g_cur_line = 2027;Val _pv59 = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_tostr(rt_index((*l_req), v_str_lit("ip"))), v_str_lit(" ")), rt_tostr(rt_index((*l_req), v_str_lit("method")))), v_str_lit(" ")), rt_tostr(rt_index((*l_req), v_str_lit("path")))), v_str_lit(" → ")), rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 2027); Val _tr = c_imx_std_webzero__jg((*l_r), v_str_lit("status"), v_int(0)); rt_trace_pop(); _tr; }))), v_str_lit(" (")), rt_tostr((*l_ms))), v_str_lit("ms)"));
rt_print_val(_pv59); rt_print_nl();
}
g_cur_line = 2029;rt_arr_set((*l_st), v_str_lit("served"), rt_add(rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 2029); Val _tr = c_imx_std_webzero__jg((*l_st), v_str_lit("served"), v_int(0)); rt_trace_pop(); _tr; }))), v_int(1)));
g_cur_line = 2030;rt_arr_set((*l_st), v_str_lit("last"), rt_clock());
g_cur_line = 2031;if (rt_truth(rt_not((*l_ka)))) {
g_cur_line = 2032;return v_bool(0);
}
g_cur_line = 2034;if (rt_truth(rt_cmp(rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 2034); Val _tr = c_imx_std_webzero__jg((*l_st), v_str_lit("served"), v_int(0)); rt_trace_pop(); _tr; }))), v_int(100), ">="))) {
g_cur_line = 2035;return v_bool(0);
}
g_cur_line = 2037;(*l_guard) = rt_add((*l_guard), v_int(1));
}
g_cur_line = 2039;return v_bool(0);
return v_null();
}
static Val wrap_c_imx_std_webzero__drain(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__drain(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__drain = {wrap_c_imx_std_webzero__drain, 0, 0, 2, 2, "imx_std_webzero__drain"};
static Val c_imx_std_webzero_serve_ev(Val p0, Val p1, Val p2, Val p3) {
Val *l_a = rt_box_new(p0);
Val *l_host = rt_box_new(p1);
Val *l_port = rt_box_new(p2);
Val *l_opts = rt_box_new(p3);
Val *l_mx = rt_box_new(v_null());
Val *l_idle = rt_box_new(v_null());
Val *l_tmo = rt_box_new(v_null());
Val *l_srv = rt_box_new(v_null());
Val *l_real = rt_box_new(v_null());
Val *l_pbuf = rt_box_new(v_null());
Val *l_rbuf = rt_box_new(v_null());
Val *l_conns = rt_box_new(v_null());
Val *l_cnt = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_ready = rt_box_new(v_null());
Val *l_nc = rt_box_new(v_null());
Val *l_keep = rt_box_new(v_null());
Val *l_j = rt_box_new(v_null());
Val *l_st = rt_box_new(v_null());
Val *l_sd = rt_box_new(v_null());
Val *l_alive = rt_box_new(v_null());
Val *l_got = rt_box_new(v_null());
Val *l_k2 = rt_box_new(v_null());
Val *l_keep2 = rt_box_new(v_null());
Val *l_m = rt_box_new(v_null());
Val *l_st2 = rt_box_new(v_null());
Val *l_ok2 = rt_box_new(v_null());
g_cur_line = 2044;l_mx = rt_box_new(v_int(256));
g_cur_line = 2045;l_idle = rt_box_new(v_int(30000));
g_cur_line = 2046;l_tmo = rt_box_new(v_int(200));
g_cur_line = 2047;if (rt_truth(rt_cmp((*l_opts), v_null(), "!="))) {
g_cur_line = 2048;(*l_mx) = rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 2048); Val _tr = c_imx_std_webzero__jg((*l_opts), v_str_lit("max_conns"), v_int(256)); rt_trace_pop(); _tr; })));
g_cur_line = 2049;(*l_idle) = rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 2049); Val _tr = c_imx_std_webzero__jg((*l_opts), v_str_lit("idle_ms"), v_int(30000)); rt_trace_pop(); _tr; })));
g_cur_line = 2050;(*l_tmo) = rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 2050); Val _tr = c_imx_std_webzero__jg((*l_opts), v_str_lit("poll_ms"), v_int(200)); rt_trace_pop(); _tr; })));
g_cur_line = 2051;g_imx_std_webzero___gc_every = rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 2051); Val _tr = c_imx_std_webzero__jg((*l_opts), v_str_lit("gc_every"), v_int(0)); rt_trace_pop(); _tr; })));
}
g_cur_line = 2053;if (rt_truth(rt_cmp((*l_mx), v_int(8), "<"))) {
g_cur_line = 2054;(*l_mx) = v_int(8);
}
g_cur_line = 2056;l_srv = rt_box_new(({ Val _ia118[3] = {(*l_host), (*l_port), rt_add((*l_mx), v_int(16))}; rt_method(g_nz, "listen4", _ia118, 3); }));
g_cur_line = 2057;if (rt_truth(rt_cmp((*l_srv), v_int(0), "<"))) {
g_cur_line = 2058;Val _pv60 = ({ Val _bo75 = rt_add(rt_add(rt_add(rt_add(v_str_lit("绑定失败："), rt_tostr((*l_host))), v_str_lit(":")), rt_tostr((*l_port))), v_str_lit(" err=")); Val _bo76 = rt_tostr(rt_method(g_nz, "last_error", 0, 0)); rt_add(_bo75, _bo76); });
rt_print_val(_pv60); rt_print_nl();
g_cur_line = 2059;return rt_neg(v_int(1));
}
g_cur_line = 2061;l_real = rt_box_new(({ Val _ia119[1] = {(*l_srv)}; rt_method(g_nz, "bound_port", _ia119, 1); }));
g_cur_line = 2062;l_pbuf = rt_box_new(({ Val _ia120[1] = {rt_add((*l_mx), v_int(2))}; rt_method(g_nz, "poll_open", _ia120, 1); }));
g_cur_line = 2063;l_rbuf = rt_box_new(({ Val _ia121[1] = {v_int(65536)}; rt_method(g_nz, "buf_new", _ia121, 1); }));
g_cur_line = 2064;l_conns = rt_box_new(rt_arr_of(0));
g_cur_line = 2065;rt_arr_set(g_imx_std_webzero___rt, v_str_lit("app"), (*l_a));
g_cur_line = 2066;rt_arr_set(g_imx_std_webzero___rt, v_str_lit("conns"), (*l_conns));
g_cur_line = 2067;Val _pv61 = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("Impor webzero "), g_imx_std_webzero_VERSION), v_str_lit(" 已启动：http://")), rt_tostr((*l_host))), v_str_lit(":")), rt_tostr((*l_real))), v_str_lit("/ （事件循环，最多 ")), rt_tostr((*l_mx))), v_str_lit(" 条连接）"));
rt_print_val(_pv61); rt_print_nl();
g_cur_line = 2068;if (rt_truth(rt_cmp(g_imx_std_webzero___gc_every, v_int(0), ">"))) {
g_cur_line = 2069;Val _pv62 = rt_add(rt_add(v_str_lit("每 "), rt_tostr(g_imx_std_webzero___gc_every)), v_str_lit(" 个请求回收一次垃圾 —— **实验性**：实测会丢在途应答（20 条连接各 50 个流水线请求，有连接只回了 37 个）"));
rt_print_val(_pv62); rt_print_nl();
}
g_cur_line = 2071;while (rt_truth(v_bool(1))) {
g_cur_line = 2073;if (rt_truth(rt_cmp(g_imx_std_webzero___gc_every, v_int(0), ">"))) {
g_cur_line = 2074;if (rt_truth(rt_cmp(g_imx_std_webzero___since_gc, g_imx_std_webzero___gc_every, ">="))) {
g_cur_line = 2075;g_imx_std_webzero___since_gc = v_int(0);
g_cur_line = 2076;rt_gc();
}
}
g_cur_line = 2079;l_cnt = rt_box_new(rt_len((*l_conns)));
g_cur_line = 2080;({ Val _ia122[4] = {(*l_pbuf), v_int(0), (*l_srv), v_int(1)}; rt_method(g_nz, "poll_put", _ia122, 4); });
g_cur_line = 2081;l_i = rt_box_new(v_int(0));
g_cur_line = 2082;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_i != NULL && (*l_i).t == V_INT && l_cnt != NULL && (*l_cnt).t == V_INT) {
long long _f_i = (*l_i).i;
long long _f_cnt = (*l_cnt).i;
while ((_f_i < _f_cnt)) {
(*l_i) = v_int(_f_i);
(*l_cnt) = v_int(_f_cnt);
g_cur_line = 2083;
({ Val _ia123[4] = {(*l_pbuf), rt_add((*l_i), v_int(1)), rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 2083); Val _tr = c_imx_std_webzero__jg(rt_index((*l_conns), (*l_i)), v_str_lit("s"), rt_neg(v_int(1))); rt_trace_pop(); _tr; }))), v_int(1)}; rt_method(g_nz, "poll_put", _ia123, 4); });
g_cur_line = 2084;
{ long long _a = _f_i, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_i = _r; }
}
if (_fdv == 0) {
(*l_i) = v_int(_f_i);
(*l_cnt) = v_int(_f_cnt);
}
}
while (rt_truth(rt_cmp((*l_i), (*l_cnt), "<"))) {
g_cur_line = 2083;({ Val _ia123[4] = {(*l_pbuf), rt_add((*l_i), v_int(1)), rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 2083); Val _tr = c_imx_std_webzero__jg(rt_index((*l_conns), (*l_i)), v_str_lit("s"), rt_neg(v_int(1))); rt_trace_pop(); _tr; }))), v_int(1)}; rt_method(g_nz, "poll_put", _ia123, 4); });
g_cur_line = 2084;(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_cur_line = 2086;l_ready = rt_box_new(({ Val _ia124[3] = {(*l_pbuf), rt_add((*l_cnt), v_int(1)), (*l_tmo)}; rt_method(g_nz, "poll_wait", _ia124, 3); }));
g_cur_line = 2087;if (rt_truth(rt_cmp((*l_ready), v_int(0), ">"))) {
g_cur_line = 2088;if (rt_truth(({ Val _bo77 = ({ Val _ia125[2] = {(*l_pbuf), v_int(0)}; rt_method(g_nz, "poll_events", _ia125, 2); }); Val _bo78 = v_int(0); rt_cmp(_bo77, _bo78, "!="); }))) {
g_cur_line = 2089;l_nc = rt_box_new(({ Val _ia126[1] = {(*l_srv)}; rt_method(g_nz, "accept_conn", _ia126, 1); }));
g_cur_line = 2090;if (rt_truth(rt_cmp((*l_nc), v_int(0), ">="))) {
g_cur_line = 2091;({ Val _ia127[1] = {(*l_nc)}; rt_method(g_nz, "tune", _ia127, 1); });
g_cur_line = 2092;if (rt_truth(rt_cmp(rt_len((*l_conns)), (*l_mx), "<"))) {
g_cur_line = 2093;rt_arrappend((*l_conns), rt_dict_of(5, v_str_lit("s"), (*l_nc), v_str_lit("buf"), v_str_lit(""), v_str_lit("served"), v_int(0), v_str_lit("last"), rt_clock(), v_str_lit("ip"), ({ Val _ia128[1] = {(*l_nc)}; rt_method(g_nz, "peer_ip", _ia128, 1); })));
}
else {
g_cur_line = 2095;({ Val _ia129[1] = {(*l_nc)}; rt_method(g_nz, "close_conn", _ia129, 1); });
}
}
}
g_cur_line = 2099;l_keep = rt_box_new(rt_arr_of(0));
g_cur_line = 2100;l_j = rt_box_new(v_int(0));
g_cur_line = 2101;while (rt_truth(rt_cmp((*l_j), (*l_cnt), "<"))) {
g_cur_line = 2102;l_st = rt_box_new(rt_index((*l_conns), (*l_j)));
g_cur_line = 2103;l_sd = rt_box_new(rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 2103); Val _tr = c_imx_std_webzero__jg((*l_st), v_str_lit("s"), rt_neg(v_int(1))); rt_trace_pop(); _tr; }))));
g_cur_line = 2104;l_alive = rt_box_new(v_bool(1));
g_cur_line = 2105;if (rt_truth(({ Val _bo79 = ({ Val _ia130[2] = {(*l_pbuf), rt_add((*l_j), v_int(1))}; rt_method(g_nz, "poll_events", _ia130, 2); }); Val _bo80 = v_int(0); rt_cmp(_bo79, _bo80, "!="); }))) {
g_cur_line = 2106;l_got = rt_box_new(({ Val _ia131[3] = {(*l_sd), (*l_rbuf), v_int(65536)}; rt_method(g_nz, "recv_at", _ia131, 3); }));
g_cur_line = 2107;if (rt_truth(rt_cmp((*l_got), v_int(0), "<="))) {
g_cur_line = 2108;(*l_alive) = v_bool(0);
}
else {
g_cur_line = 2110;rt_arr_set((*l_st), v_str_lit("buf"), ({ Val _bo81 = rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 2110); Val _tr = c_imx_std_webzero__jg((*l_st), v_str_lit("buf"), v_str_lit("")); rt_trace_pop(); _tr; })); Val _bo82 = ({ Val _ib132[1] = {(*l_rbuf)}; rt_builtin_call("ffi_read_str_at", _ib132, 1); }); rt_add(_bo81, _bo82); }));
g_cur_line = 2111;rt_arr_set((*l_st), v_str_lit("last"), rt_clock());
}
}
g_cur_line = 2114;if (rt_truth((*l_alive))) {
g_cur_line = 2115;(*l_alive) = ({ rt_trace_push("imx_std_webzero__drain", 2117); Val _tr = c_imx_std_webzero__drain((*l_st), (*l_a)); rt_trace_pop(); _tr; });
}
g_cur_line = 2117;if (rt_truth((*l_alive))) {
g_cur_line = 2118;if (rt_truth(({ Val _bo87 = ({ Val _bo85 = ({ Val _bo83 = rt_clock(); Val _bo84 = rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 2118); Val _tr = c_imx_std_webzero__jg((*l_st), v_str_lit("last"), v_int(0)); rt_trace_pop(); _tr; }))); rt_sub(_bo83, _bo84); }); Val _bo86 = v_int(1000); rt_mul(_bo85, _bo86); }); Val _bo88 = (*l_idle); rt_cmp(_bo87, _bo88, ">"); }))) {
g_cur_line = 2119;(*l_alive) = v_bool(0);
}
}
g_cur_line = 2122;if (rt_truth((*l_alive))) {
g_cur_line = 2123;rt_arrappend((*l_keep), (*l_st));
}
else {
g_cur_line = 2125;({ Val _ia133[1] = {(*l_sd)}; rt_method(g_nz, "close_conn", _ia133, 1); });
}
g_cur_line = 2127;(*l_j) = rt_add((*l_j), v_int(1));
}
g_cur_line = 2129;l_k2 = rt_box_new((*l_cnt));
g_cur_line = 2130;while (rt_truth(rt_cmp((*l_k2), rt_len((*l_conns)), "<"))) {
g_cur_line = 2131;rt_arrappend((*l_keep), rt_index((*l_conns), (*l_k2)));
g_cur_line = 2132;(*l_k2) = rt_add((*l_k2), v_int(1));
}
g_cur_line = 2134;(*l_conns) = (*l_keep);
g_cur_line = 2135;rt_arr_set(g_imx_std_webzero___rt, v_str_lit("conns"), (*l_conns));
}
else {
g_cur_line = 2137;if (rt_truth(rt_cmp((*l_ready), v_int(0), "<"))) {
g_cur_line = 2138;Val _pv63 = ({ Val _bo89 = v_str_lit("poll 出错："); Val _bo90 = rt_tostr(rt_method(g_nz, "last_error", 0, 0)); rt_add(_bo89, _bo90); });
rt_print_val(_pv63); rt_print_nl();
}
g_cur_line = 2140;l_keep2 = rt_box_new(rt_arr_of(0));
g_cur_line = 2141;l_m = rt_box_new(v_int(0));
g_cur_line = 2142;while (rt_truth(rt_cmp((*l_m), rt_len((*l_conns)), "<"))) {
g_cur_line = 2143;l_st2 = rt_box_new(rt_index((*l_conns), (*l_m)));
g_cur_line = 2144;l_ok2 = rt_box_new(v_bool(1));
g_cur_line = 2145;if (rt_truth(({ Val _bo95 = ({ Val _bo93 = ({ Val _bo91 = rt_clock(); Val _bo92 = rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 2145); Val _tr = c_imx_std_webzero__jg((*l_st2), v_str_lit("last"), v_int(0)); rt_trace_pop(); _tr; }))); rt_sub(_bo91, _bo92); }); Val _bo94 = v_int(1000); rt_mul(_bo93, _bo94); }); Val _bo96 = (*l_idle); rt_cmp(_bo95, _bo96, ">"); }))) {
g_cur_line = 2146;(*l_ok2) = v_bool(0);
}
g_cur_line = 2148;if (rt_truth((*l_ok2))) {
g_cur_line = 2149;rt_arrappend((*l_keep2), (*l_st2));
}
else {
g_cur_line = 2151;({ Val _ia134[1] = {rt_to_int(rt_to_num(({ rt_trace_push("imx_std_webzero__jg", 2151); Val _tr = c_imx_std_webzero__jg((*l_st2), v_str_lit("s"), rt_neg(v_int(1))); rt_trace_pop(); _tr; })))}; rt_method(g_nz, "close_conn", _ia134, 1); });
}
g_cur_line = 2153;(*l_m) = rt_add((*l_m), v_int(1));
}
g_cur_line = 2155;(*l_conns) = (*l_keep2);
g_cur_line = 2156;rt_arr_set(g_imx_std_webzero___rt, v_str_lit("conns"), (*l_conns));
}
}
g_cur_line = 2159;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_webzero_serve_ev(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_serve_ev(args[0], args[1], args[2], args[3]); }
static Fn fob_c_imx_std_webzero_serve_ev = {wrap_c_imx_std_webzero_serve_ev, 0, 0, 4, 4, "imx_std_webzero_serve_ev"};
static Val c_imx_std_webzero_serve_blocking(Val p0, Val p1, Val p2) {
Val *l_a = rt_box_new(p0);
Val *l_host = rt_box_new(p1);
Val *l_port = rt_box_new(p2);
Val *l_srv = rt_box_new(v_null());
Val *l_c = rt_box_new(v_null());
g_cur_line = 2165;l_srv = rt_box_new(({ Val _ia135[3] = {(*l_host), (*l_port), v_int(512)}; rt_method(g_nz, "listen4", _ia135, 3); }));
g_cur_line = 2166;if (rt_truth(rt_cmp((*l_srv), v_int(0), "<"))) {
g_cur_line = 2167;Val _pv64 = ({ Val _bo97 = rt_add(rt_add(rt_add(rt_add(v_str_lit("绑定失败："), rt_tostr((*l_host))), v_str_lit(":")), rt_tostr((*l_port))), v_str_lit(" err=")); Val _bo98 = rt_tostr(rt_method(g_nz, "last_error", 0, 0)); rt_add(_bo97, _bo98); });
rt_print_val(_pv64); rt_print_nl();
g_cur_line = 2168;return rt_neg(v_int(1));
}
g_cur_line = 2170;Val _pv65 = ({ Val _bo101 = ({ Val _bo99 = rt_add(rt_add(rt_add(rt_add(v_str_lit("Impor webzero "), g_imx_std_webzero_VERSION), v_str_lit(" 已启动：http://")), rt_tostr((*l_host))), v_str_lit(":")); Val _bo100 = rt_tostr(({ Val _ia136[1] = {(*l_srv)}; rt_method(g_nz, "bound_port", _ia136, 1); })); rt_add(_bo99, _bo100); }); Val _bo102 = v_str_lit("/ （单线程阻塞）"); rt_add(_bo101, _bo102); });
rt_print_val(_pv65); rt_print_nl();
g_cur_line = 2171;while (rt_truth(v_bool(1))) {
g_cur_line = 2172;l_c = rt_box_new(({ Val _ia137[1] = {(*l_srv)}; rt_method(g_nz, "accept_conn", _ia137, 1); }));
g_cur_line = 2173;if (rt_truth(rt_cmp((*l_c), v_int(0), ">="))) {
g_cur_line = 2174;({ Val _ia138[1] = {(*l_c)}; rt_method(g_nz, "tune", _ia138, 1); });
g_cur_line = 2175;({ rt_trace_push("imx_std_webzero__serve_conn", 2178); Val _tr = c_imx_std_webzero__serve_conn((*l_c), (*l_a)); rt_trace_pop(); _tr; });
}
}
g_cur_line = 2178;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_webzero_serve_blocking(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_serve_blocking(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_webzero_serve_blocking = {wrap_c_imx_std_webzero_serve_blocking, 0, 0, 3, 3, "imx_std_webzero_serve_blocking"};
static Val c_imx_std_webzero__mk_worker(Val p0, Val p1) {
Val *l_srv = rt_box_new(p0);
Val *l_a = rt_box_new(p1);
g_cur_line = 2181;Val *_env2[2] = {l_srv, l_a, };
Val l_job_v = rt_fn_new(clo2, _env2, 2, "job", 0);
Val *l_job = rt_box_new(l_job_v);
g_cur_line = 2191;return (*l_job);
return v_null();
}
static Val wrap_c_imx_std_webzero__mk_worker(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero__mk_worker(args[0], args[1]); }
static Fn fob_c_imx_std_webzero__mk_worker = {wrap_c_imx_std_webzero__mk_worker, 0, 0, 2, 2, "imx_std_webzero__mk_worker"};
static Val c_imx_std_webzero_serve(Val p0, Val p1, Val p2, Val p3) {
Val *l_a = rt_box_new(p0);
Val *l_host = rt_box_new(p1);
Val *l_port = rt_box_new(p2);
Val *l_workers = rt_box_new(p3);
Val *l_n = rt_box_new(v_null());
Val *l_srv = rt_box_new(v_null());
Val *l_real = rt_box_new(v_null());
Val *l_loop = rt_box_new(v_null());
Val *l_hs = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_h = rt_box_new(v_null());
g_cur_line = 2201;l_n = rt_box_new(rt_to_int(rt_to_num((*l_workers))));
g_cur_line = 2202;if (rt_truth(rt_cmp((*l_n), v_int(1), "<="))) {
g_cur_line = 2203;return ({ rt_trace_push("imx_std_webzero_serve_ev", 2205); Val _tr = c_imx_std_webzero_serve_ev((*l_a), (*l_host), (*l_port), v_null()); rt_trace_pop(); _tr; });
}
g_cur_line = 2205;l_srv = rt_box_new(({ Val _ia141[3] = {(*l_host), (*l_port), v_int(128)}; rt_method(g_nz, "listen4", _ia141, 3); }));
g_cur_line = 2206;if (rt_truth(rt_cmp((*l_srv), v_int(0), "<"))) {
g_cur_line = 2207;Val _pv66 = ({ Val _bo103 = rt_add(rt_add(rt_add(rt_add(v_str_lit("绑定失败："), rt_tostr((*l_host))), v_str_lit(":")), rt_tostr((*l_port))), v_str_lit(" err=")); Val _bo104 = rt_tostr(rt_method(g_nz, "last_error", 0, 0)); rt_add(_bo103, _bo104); });
rt_print_val(_pv66); rt_print_nl();
g_cur_line = 2208;return rt_neg(v_int(1));
}
g_cur_line = 2210;l_real = rt_box_new(({ Val _ia142[1] = {(*l_srv)}; rt_method(g_nz, "bound_port", _ia142, 1); }));
g_cur_line = 2211;l_n = rt_box_new(rt_to_int(rt_to_num((*l_workers))));
g_cur_line = 2212;if (rt_truth(rt_cmp((*l_n), v_int(0), "<="))) {
g_cur_line = 2213;(*l_n) = v_int(1);
}
g_cur_line = 2215;Val _pv67 = rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(rt_add(v_str_lit("Impor webzero "), g_imx_std_webzero_VERSION), v_str_lit(" 已启动：http://")), rt_tostr((*l_host))), v_str_lit(":")), rt_tostr((*l_real))), v_str_lit("/ （")), rt_tostr((*l_n))), v_str_lit(" 个工作线程）"));
rt_print_val(_pv67); rt_print_nl();
g_cur_line = 2216;if (rt_truth(rt_cmp((*l_n), v_int(1), ">"))) {
g_cur_line = 2217;Val _pv68 = v_str_lit("注意：多线程模式是实验性的，ffi 调用在并发下不稳定；生产请用 1。");
rt_print_val(_pv68); rt_print_nl();
}
g_cur_line = 2219;if (rt_truth(rt_cmp((*l_n), v_int(1), "=="))) {
g_cur_line = 2220;l_loop = rt_box_new(({ rt_trace_push("imx_std_webzero__mk_worker", 2221); Val _tr = c_imx_std_webzero__mk_worker((*l_srv), (*l_a)); rt_trace_pop(); _tr; }));
g_cur_line = 2221;rt_call((*l_loop), 0, 0);
}
else {
g_cur_line = 2223;l_hs = rt_box_new(rt_arr_of(0));
g_cur_line = 2224;l_i = rt_box_new(v_int(0));
g_cur_line = 2225;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_i != NULL && (*l_i).t == V_INT && l_n != NULL && (*l_n).t == V_INT) {
long long _f_i = (*l_i).i;
long long _f_n = (*l_n).i;
while ((_f_i < _f_n)) {
(*l_i) = v_int(_f_i);
(*l_n) = v_int(_f_n);
g_cur_line = 2226;
rt_arrappend((*l_hs), rt_thread_spawn(({ rt_trace_push("imx_std_webzero__mk_worker", 2226); Val _tr = c_imx_std_webzero__mk_worker((*l_srv), (*l_a)); rt_trace_pop(); _tr; })));
g_cur_line = 2227;
{ long long _a = _f_i, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_i = _r; }
}
if (_fdv == 0) {
(*l_i) = v_int(_f_i);
(*l_n) = v_int(_f_n);
}
}
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_cur_line = 2226;rt_arrappend((*l_hs), rt_thread_spawn(({ rt_trace_push("imx_std_webzero__mk_worker", 2226); Val _tr = c_imx_std_webzero__mk_worker((*l_srv), (*l_a)); rt_trace_pop(); _tr; })));
g_cur_line = 2227;(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_cur_line = 2229;l_h = rt_box_new(v_null());
{
Val _t69_a = (*l_hs);
Val _t69_k = rt_iter_list(_t69_a);
for (long long _t69_i = 0; _t69_i < rt_iter_n(_t69_k); _t69_i++) {
(*l_h) = rt_iter_at(_t69_k, _t69_i);
g_cur_line = 2230;rt_thread_join((*l_h));
}
}
}
g_cur_line = 2233;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_webzero_serve(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_serve(args[0], args[1], args[2], args[3]); }
static Fn fob_c_imx_std_webzero_serve = {wrap_c_imx_std_webzero_serve, 0, 0, 4, 4, "imx_std_webzero_serve"};
static Val c_imx_std_webzero_listen_only(Val p0, Val p1) {
Val *l_host = rt_box_new(p0);
Val *l_port = rt_box_new(p1);
g_cur_line = 2238;return ({ Val _ia143[3] = {(*l_host), (*l_port), v_int(128)}; rt_method(g_nz, "listen4", _ia143, 3); });
return v_null();
}
static Val wrap_c_imx_std_webzero_listen_only(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_listen_only(args[0], args[1]); }
static Fn fob_c_imx_std_webzero_listen_only = {wrap_c_imx_std_webzero_listen_only, 0, 0, 2, 2, "imx_std_webzero_listen_only"};
static Val c_imx_std_webzero_stats() {
g_cur_line = 2242;return g_imx_std_webzero___stats;
return v_null();
}
static Val wrap_c_imx_std_webzero_stats(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_stats(); }
static Fn fob_c_imx_std_webzero_stats = {wrap_c_imx_std_webzero_stats, 0, 0, 0, 0, "imx_std_webzero_stats"};
static Val c_imx_std_webzero_logger() {
g_cur_line = 2249;Val l_mw_v = rt_fn_min(rt_fn_new(clo3, 0, 0, "mw", 2), 0);
Val *l_mw = rt_box_new(l_mw_v);
g_cur_line = 2254;return (*l_mw);
return v_null();
}
static Val wrap_c_imx_std_webzero_logger(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_logger(); }
static Fn fob_c_imx_std_webzero_logger = {wrap_c_imx_std_webzero_logger, 0, 0, 0, 0, "imx_std_webzero_logger"};
static Val c_imx_std_webzero_cors(Val p0) {
Val *l_origin = rt_box_new(p0);
Val *l_o = rt_box_new(v_null());
g_cur_line = 2259;l_o = rt_box_new(rt_tostr((*l_origin)));
g_cur_line = 2260;if (rt_truth(rt_cmp(rt_len((*l_o)), v_int(0), "=="))) {
g_cur_line = 2261;(*l_o) = v_str_lit("*");
}
g_cur_line = 2263;Val *_env4[2] = {l_origin, l_o, };
Val l_mw_v = rt_fn_min(rt_fn_new(clo4, _env4, 2, "mw", 2), 0);
Val *l_mw = rt_box_new(l_mw_v);
g_cur_line = 2277;return (*l_mw);
return v_null();
}
static Val wrap_c_imx_std_webzero_cors(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_cors(args[0]); }
static Fn fob_c_imx_std_webzero_cors = {wrap_c_imx_std_webzero_cors, 0, 0, 1, 1, "imx_std_webzero_cors"};
static Val c_imx_std_webzero_ratelimit(Val p0, Val p1) {
Val *l_max = rt_box_new(p0);
Val *l_window_ms = rt_box_new(p1);
Val *l_buckets = rt_box_new(v_null());
g_cur_line = 2282;l_buckets = rt_box_new(rt_dict_of(0));
g_cur_line = 2283;Val *_env5[3] = {l_max, l_window_ms, l_buckets, };
Val l_mw_v = rt_fn_min(rt_fn_new(clo5, _env5, 3, "mw", 2), 0);
Val *l_mw = rt_box_new(l_mw_v);
g_cur_line = 2300;return (*l_mw);
return v_null();
}
static Val wrap_c_imx_std_webzero_ratelimit(void *env, Val *args) {
    (void)env;
    return c_imx_std_webzero_ratelimit(args[0], args[1]); }
static Fn fob_c_imx_std_webzero_ratelimit = {wrap_c_imx_std_webzero_ratelimit, 0, 0, 2, 2, "imx_std_webzero_ratelimit"};
static Val c_imx_std_storezero_mutex() {
g_cur_line = 2328;return rt_mutex_new();
return v_null();
}
static Val wrap_c_imx_std_storezero_mutex(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero_mutex(); }
static Fn fob_c_imx_std_storezero_mutex = {wrap_c_imx_std_storezero_mutex, 0, 0, 0, 0, "imx_std_storezero_mutex"};
static Val c_imx_std_storezero__split(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_sep = rt_box_new(p1);
Val *l_out = rt_box_new(v_null());
Val *l_m = rt_box_new(v_null());
Val *l_start = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 2332;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 2333;l_m = rt_box_new(rt_len((*l_sep)));
g_cur_line = 2334;if (rt_truth(rt_cmp((*l_m), v_int(0), "=="))) {
g_cur_line = 2335;return (*l_out);
}
g_cur_line = 2337;l_start = rt_box_new(v_int(0));
g_cur_line = 2338;l_i = rt_box_new(v_int(0));
g_cur_line = 2339;while (rt_truth(rt_cmp((*l_i), rt_sub(rt_len((*l_s)), (*l_m)), "<="))) {
g_cur_line = 2340;if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), (*l_m))), (*l_sep), "=="))) {
g_cur_line = 2341;rt_arrappend((*l_out), rt_strcut((*l_s), (*l_start), (*l_i)));
g_cur_line = 2342;(*l_start) = rt_add((*l_i), (*l_m));
g_cur_line = 2343;(*l_i) = (*l_start);
}
else {
g_cur_line = 2345;(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_cur_line = 2348;rt_arrappend((*l_out), rt_strcut((*l_s), (*l_start), rt_len((*l_s))));
g_cur_line = 2349;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_storezero__split(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero__split(args[0], args[1]); }
static Fn fob_c_imx_std_storezero__split = {wrap_c_imx_std_storezero__split, 0, 0, 2, 2, "imx_std_storezero__split"};
static Val c_imx_std_storezero_open_store(Val p0) {
Val *l_dir = rt_box_new(p0);
Val *l_d = rt_box_new(v_null());
g_cur_line = 2353;l_d = rt_box_new(rt_tostr((*l_dir)));
g_cur_line = 2354;if (rt_truth(rt_not(rt_fileexists((*l_d))))) {
g_cur_line = 2355;({ Val _ib148[1] = {(*l_d)}; rt_builtin_call("filemkdir", _ib148, 1); });
}
g_cur_line = 2357;return rt_dict_of(4, v_str_lit("dir"), (*l_d), v_str_lit("tables"), rt_dict_of(0), v_str_lit("lock"), rt_mutex_new(), v_str_lit("writes"), v_int(0));
return v_null();
}
static Val wrap_c_imx_std_storezero_open_store(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero_open_store(args[0]); }
static Fn fob_c_imx_std_storezero_open_store = {wrap_c_imx_std_storezero_open_store, 0, 0, 1, 1, "imx_std_storezero_open_store"};
static Val c_imx_std_storezero__path(Val p0, Val p1) {
Val *l_db = rt_box_new(p0);
Val *l_table = rt_box_new(p1);
g_cur_line = 2361;return rt_add(rt_add(rt_add(rt_tostr(rt_index((*l_db), v_str_lit("dir"))), v_str_lit("/")), rt_tostr((*l_table))), v_str_lit(".jsonl"));
return v_null();
}
static Val wrap_c_imx_std_storezero__path(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero__path(args[0], args[1]); }
static Fn fob_c_imx_std_storezero__path = {wrap_c_imx_std_storezero__path, 0, 0, 2, 2, "imx_std_storezero__path"};
static Val c_imx_std_storezero__maxid(Val p0) {
Val *l_rows = rt_box_new(p0);
Val *l_best = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_r = rt_box_new(v_null());
Val *l_v = rt_box_new(v_null());
g_cur_line = 2365;l_best = rt_box_new(v_int(0));
g_cur_line = 2366;l_i = rt_box_new(v_int(0));
g_cur_line = 2367;while (rt_truth(rt_cmp((*l_i), rt_len((*l_rows)), "<"))) {
g_cur_line = 2368;l_r = rt_box_new(rt_index((*l_rows), (*l_i)));
g_cur_line = 2369;if (rt_truth(({ Val _ia149[2] = {(*l_r), v_str_lit("id")}; rt_method(g_json, "has", _ia149, 2); }))) {
g_cur_line = 2370;l_v = rt_box_new(rt_to_int(rt_to_num(rt_index((*l_r), v_str_lit("id")))));
g_cur_line = 2371;if (rt_truth(rt_cmp((*l_v), (*l_best), ">"))) {
g_cur_line = 2372;(*l_best) = (*l_v);
}
}
g_cur_line = 2375;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2377;return (*l_best);
return v_null();
}
static Val wrap_c_imx_std_storezero__maxid(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero__maxid(args[0]); }
static Fn fob_c_imx_std_storezero__maxid = {wrap_c_imx_std_storezero__maxid, 0, 0, 1, 1, "imx_std_storezero__maxid"};
static Val c_imx_std_storezero__load(Val p0, Val p1) {
Val *l_db = rt_box_new(p0);
Val *l_table = rt_box_new(p1);
Val *l_ts = rt_box_new(v_null());
Val *l_key = rt_box_new(v_null());
Val *l_rows = rt_box_new(v_null());
Val *l_p = rt_box_new(v_null());
Val *l_txt = rt_box_new(v_null());
Val *l_lines = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_ln = rt_box_new(v_null());
Val *l_row = rt_box_new(v_null());
Val *l_e = rt_box_new(v_null());
Val *l_t = rt_box_new(v_null());
g_cur_line = 2381;l_ts = rt_box_new(rt_index((*l_db), v_str_lit("tables")));
g_cur_line = 2382;l_key = rt_box_new(rt_tostr((*l_table)));
g_cur_line = 2383;if (rt_truth(({ Val _ia150[2] = {(*l_ts), (*l_key)}; rt_method(g_json, "has", _ia150, 2); }))) {
g_cur_line = 2384;return rt_index((*l_ts), (*l_key));
}
g_cur_line = 2386;l_rows = rt_box_new(rt_arr_of(0));
g_cur_line = 2387;l_p = rt_box_new(({ rt_trace_push("imx_std_storezero__path", 2388); Val _tr = c_imx_std_storezero__path((*l_db), (*l_key)); rt_trace_pop(); _tr; }));
g_cur_line = 2388;if (rt_truth(rt_fileexists((*l_p)))) {
g_cur_line = 2389;l_txt = rt_box_new(rt_fileread((*l_p)));
g_cur_line = 2390;l_lines = rt_box_new(({ rt_trace_push("imx_std_storezero__split", 2391); Val _tr = c_imx_std_storezero__split((*l_txt), v_str_lit("\n")); rt_trace_pop(); _tr; }));
g_cur_line = 2391;l_i = rt_box_new(v_int(0));
g_cur_line = 2392;while (rt_truth(rt_cmp((*l_i), rt_len((*l_lines)), "<"))) {
g_cur_line = 2393;l_ln = rt_box_new(rt_trim(rt_index((*l_lines), (*l_i))));
g_cur_line = 2394;if (rt_truth(rt_cmp(rt_len((*l_ln)), v_int(0), ">"))) {
g_cur_line = 2395;l_row = rt_box_new(v_null());
g_cur_line = 2396;if (setjmp(g_jmp_stack[g_jmp_n]) == 0) {
g_jmp_n++;
g_cur_line = 2397;(*l_row) = ({ Val _ia151[1] = {(*l_ln)}; rt_method(g_json, "parse", _ia151, 1); });
g_jmp_n--;
} else {
g_jmp_n--;
{
l_e = rt_box_new(rt_err_obj());
g_cur_line = 2399;(*l_row) = v_null();
}
}
g_cur_line = 2401;if (rt_truth(rt_cmp((*l_row), v_null(), "!="))) {
g_cur_line = 2402;rt_arrappend((*l_rows), (*l_row));
}
}
g_cur_line = 2405;(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_cur_line = 2408;l_t = rt_box_new(rt_dict_of(2, v_str_lit("rows"), (*l_rows), v_str_lit("seq"), ({ rt_trace_push("imx_std_storezero__maxid", 2408); Val _tr = c_imx_std_storezero__maxid((*l_rows)); rt_trace_pop(); _tr; })));
g_cur_line = 2409;rt_arr_set((*l_ts), (*l_key), (*l_t));
g_cur_line = 2410;rt_arr_set((*l_db), v_str_lit("tables"), (*l_ts));
g_cur_line = 2411;return (*l_t);
return v_null();
}
static Val wrap_c_imx_std_storezero__load(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero__load(args[0], args[1]); }
static Fn fob_c_imx_std_storezero__load = {wrap_c_imx_std_storezero__load, 0, 0, 2, 2, "imx_std_storezero__load"};
static Val c_imx_std_storezero__save(Val p0, Val p1) {
Val *l_db = rt_box_new(p0);
Val *l_table = rt_box_new(p1);
Val *l_t = rt_box_new(v_null());
Val *l_rows = rt_box_new(v_null());
Val *l_out = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 2415;l_t = rt_box_new(({ rt_trace_push("imx_std_storezero__load", 2416); Val _tr = c_imx_std_storezero__load((*l_db), (*l_table)); rt_trace_pop(); _tr; }));
g_cur_line = 2416;l_rows = rt_box_new(rt_index((*l_t), v_str_lit("rows")));
g_cur_line = 2417;l_out = rt_box_new(v_str_lit(""));
g_cur_line = 2418;l_i = rt_box_new(v_int(0));
g_cur_line = 2419;while (rt_truth(rt_cmp((*l_i), rt_len((*l_rows)), "<"))) {
g_cur_line = 2420;(*l_out) = rt_add((*l_out), ({ Val _bo105 = ({ Val _ia152[1] = {rt_index((*l_rows), (*l_i))}; rt_method(g_json, "stringify", _ia152, 1); }); Val _bo106 = v_str_lit("\n"); rt_add(_bo105, _bo106); }));
g_cur_line = 2421;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2423;rt_filewrite(({ rt_trace_push("imx_std_storezero__path", 2423); Val _tr = c_imx_std_storezero__path((*l_db), (*l_table)); rt_trace_pop(); _tr; }), (*l_out));
g_cur_line = 2424;rt_arr_set((*l_db), v_str_lit("writes"), rt_add(rt_to_int(rt_to_num(rt_index((*l_db), v_str_lit("writes")))), v_int(1)));
g_cur_line = 2425;return rt_len((*l_rows));
return v_null();
}
static Val wrap_c_imx_std_storezero__save(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero__save(args[0], args[1]); }
static Fn fob_c_imx_std_storezero__save = {wrap_c_imx_std_storezero__save, 0, 0, 2, 2, "imx_std_storezero__save"};
static Val c_imx_std_storezero__copy(Val p0) {
Val *l_rec = rt_box_new(p0);
Val *l_out = rt_box_new(v_null());
Val *l_ks = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 2429;l_out = rt_box_new(rt_dict_of(0));
g_cur_line = 2430;if (rt_truth(rt_cmp((*l_rec), v_null(), "=="))) {
g_cur_line = 2431;return (*l_out);
}
g_cur_line = 2433;l_ks = rt_box_new(rt_method((*l_rec), "keys", 0, 0));
g_cur_line = 2434;l_i = rt_box_new(v_int(0));
g_cur_line = 2435;while (rt_truth(rt_cmp((*l_i), rt_len((*l_ks)), "<"))) {
g_cur_line = 2436;rt_arr_set((*l_out), rt_tostr(rt_index((*l_ks), (*l_i))), rt_index((*l_rec), rt_index((*l_ks), (*l_i))));
g_cur_line = 2437;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2439;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_storezero__copy(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero__copy(args[0]); }
static Fn fob_c_imx_std_storezero__copy = {wrap_c_imx_std_storezero__copy, 0, 0, 1, 1, "imx_std_storezero__copy"};
static Val c_imx_std_storezero_insert(Val p0, Val p1, Val p2) {
Val *l_db = rt_box_new(p0);
Val *l_table = rt_box_new(p1);
Val *l_rec = rt_box_new(p2);
Val *l_t = rt_box_new(v_null());
Val *l_rows = rt_box_new(v_null());
Val *l_seq = rt_box_new(v_null());
Val *l_row = rt_box_new(v_null());
g_cur_line = 2443;rt_mutex_lock(rt_index((*l_db), v_str_lit("lock")));
g_cur_line = 2444;l_t = rt_box_new(({ rt_trace_push("imx_std_storezero__load", 2445); Val _tr = c_imx_std_storezero__load((*l_db), (*l_table)); rt_trace_pop(); _tr; }));
g_cur_line = 2445;l_rows = rt_box_new(rt_index((*l_t), v_str_lit("rows")));
g_cur_line = 2446;l_seq = rt_box_new(rt_add(rt_to_int(rt_to_num(rt_index((*l_t), v_str_lit("seq")))), v_int(1)));
g_cur_line = 2447;l_row = rt_box_new(({ rt_trace_push("imx_std_storezero__copy", 2448); Val _tr = c_imx_std_storezero__copy((*l_rec)); rt_trace_pop(); _tr; }));
g_cur_line = 2448;rt_arr_set((*l_row), v_str_lit("id"), (*l_seq));
g_cur_line = 2449;rt_arr_set((*l_row), v_str_lit("_rev"), v_int(1));
g_cur_line = 2450;rt_arr_set((*l_row), v_str_lit("_created"), rt_now());
g_cur_line = 2451;rt_arr_set((*l_row), v_str_lit("_updated"), rt_now());
g_cur_line = 2452;rt_arrappend((*l_rows), (*l_row));
g_cur_line = 2453;rt_arr_set((*l_t), v_str_lit("seq"), (*l_seq));
g_cur_line = 2454;({ rt_trace_push("imx_std_storezero__save", 2455); Val _tr = c_imx_std_storezero__save((*l_db), (*l_table)); rt_trace_pop(); _tr; });
g_cur_line = 2455;rt_mutex_unlock(rt_index((*l_db), v_str_lit("lock")));
g_cur_line = 2456;return (*l_row);
return v_null();
}
static Val wrap_c_imx_std_storezero_insert(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero_insert(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_storezero_insert = {wrap_c_imx_std_storezero_insert, 0, 0, 3, 3, "imx_std_storezero_insert"};
static Val c_imx_std_storezero_all(Val p0, Val p1) {
Val *l_db = rt_box_new(p0);
Val *l_table = rt_box_new(p1);
Val *l_t = rt_box_new(v_null());
g_cur_line = 2460;l_t = rt_box_new(({ rt_trace_push("imx_std_storezero__load", 2461); Val _tr = c_imx_std_storezero__load((*l_db), (*l_table)); rt_trace_pop(); _tr; }));
g_cur_line = 2461;return rt_index((*l_t), v_str_lit("rows"));
return v_null();
}
static Val wrap_c_imx_std_storezero_all(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero_all(args[0], args[1]); }
static Fn fob_c_imx_std_storezero_all = {wrap_c_imx_std_storezero_all, 0, 0, 2, 2, "imx_std_storezero_all"};
static Val c_imx_std_storezero_count(Val p0, Val p1) {
Val *l_db = rt_box_new(p0);
Val *l_table = rt_box_new(p1);
g_cur_line = 2465;return rt_len(rt_index(({ rt_trace_push("imx_std_storezero__load", 2465); Val _tr = c_imx_std_storezero__load((*l_db), (*l_table)); rt_trace_pop(); _tr; }), v_str_lit("rows")));
return v_null();
}
static Val wrap_c_imx_std_storezero_count(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero_count(args[0], args[1]); }
static Fn fob_c_imx_std_storezero_count = {wrap_c_imx_std_storezero_count, 0, 0, 2, 2, "imx_std_storezero_count"};
static Val c_imx_std_storezero_get(Val p0, Val p1, Val p2) {
Val *l_db = rt_box_new(p0);
Val *l_table = rt_box_new(p1);
Val *l_id = rt_box_new(p2);
Val *l_rows = rt_box_new(v_null());
Val *l_want = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 2469;l_rows = rt_box_new(rt_index(({ rt_trace_push("imx_std_storezero__load", 2469); Val _tr = c_imx_std_storezero__load((*l_db), (*l_table)); rt_trace_pop(); _tr; }), v_str_lit("rows")));
g_cur_line = 2470;l_want = rt_box_new(rt_to_int(rt_to_num((*l_id))));
g_cur_line = 2471;l_i = rt_box_new(v_int(0));
g_cur_line = 2472;while (rt_truth(rt_cmp((*l_i), rt_len((*l_rows)), "<"))) {
g_cur_line = 2473;if (rt_truth(rt_cmp(rt_to_int(rt_to_num(rt_index(rt_index((*l_rows), (*l_i)), v_str_lit("id")))), (*l_want), "=="))) {
g_cur_line = 2474;return rt_index((*l_rows), (*l_i));
}
g_cur_line = 2476;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2478;return v_null();
return v_null();
}
static Val wrap_c_imx_std_storezero_get(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero_get(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_storezero_get = {wrap_c_imx_std_storezero_get, 0, 0, 3, 3, "imx_std_storezero_get"};
static Val c_imx_std_storezero_find(Val p0, Val p1, Val p2) {
Val *l_db = rt_box_new(p0);
Val *l_table = rt_box_new(p1);
Val *l_filters = rt_box_new(p2);
Val *l_rows = rt_box_new(v_null());
Val *l_keys = rt_box_new(v_null());
Val *l_out = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_ok = rt_box_new(v_null());
Val *l_k = rt_box_new(v_null());
Val *l_fk = rt_box_new(v_null());
g_cur_line = 2483;l_rows = rt_box_new(rt_index(({ rt_trace_push("imx_std_storezero__load", 2483); Val _tr = c_imx_std_storezero__load((*l_db), (*l_table)); rt_trace_pop(); _tr; }), v_str_lit("rows")));
g_cur_line = 2484;l_keys = rt_box_new(rt_arr_of(0));
g_cur_line = 2485;if (rt_truth(rt_cmp((*l_filters), v_null(), "!="))) {
g_cur_line = 2486;(*l_keys) = rt_method((*l_filters), "keys", 0, 0);
}
g_cur_line = 2488;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 2489;l_i = rt_box_new(v_int(0));
g_cur_line = 2490;while (rt_truth(rt_cmp((*l_i), rt_len((*l_rows)), "<"))) {
g_cur_line = 2491;l_ok = rt_box_new(v_bool(1));
g_cur_line = 2492;l_k = rt_box_new(v_int(0));
g_cur_line = 2493;while (rt_truth(rt_cmp((*l_k), rt_len((*l_keys)), "<"))) {
g_cur_line = 2494;l_fk = rt_box_new(rt_tostr(rt_index((*l_keys), (*l_k))));
g_cur_line = 2495;if (rt_truth(rt_not(({ Val _ia153[2] = {rt_index((*l_rows), (*l_i)), (*l_fk)}; rt_method(g_json, "has", _ia153, 2); })))) {
g_cur_line = 2496;(*l_ok) = v_bool(0);
}
else {
g_cur_line = 2498;if (rt_truth(rt_cmp(rt_tostr(rt_index(rt_index((*l_rows), (*l_i)), (*l_fk))), rt_tostr(rt_index((*l_filters), (*l_fk))), "!="))) {
g_cur_line = 2499;(*l_ok) = v_bool(0);
}
}
g_cur_line = 2502;(*l_k) = rt_add((*l_k), v_int(1));
}
g_cur_line = 2504;if (rt_truth((*l_ok))) {
g_cur_line = 2505;rt_arrappend((*l_out), rt_index((*l_rows), (*l_i)));
}
g_cur_line = 2507;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2509;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_storezero_find(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero_find(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_storezero_find = {wrap_c_imx_std_storezero_find, 0, 0, 3, 3, "imx_std_storezero_find"};
static Val c_imx_std_storezero_page(Val p0, Val p1, Val p2, Val p3) {
Val *l_db = rt_box_new(p0);
Val *l_table = rt_box_new(p1);
Val *l_offset = rt_box_new(p2);
Val *l_limit = rt_box_new(p3);
Val *l_rows = rt_box_new(v_null());
Val *l_out = rt_box_new(v_null());
Val *l_start = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_taken = rt_box_new(v_null());
g_cur_line = 2513;l_rows = rt_box_new(rt_index(({ rt_trace_push("imx_std_storezero__load", 2513); Val _tr = c_imx_std_storezero__load((*l_db), (*l_table)); rt_trace_pop(); _tr; }), v_str_lit("rows")));
g_cur_line = 2514;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 2515;l_start = rt_box_new(rt_to_int(rt_to_num((*l_offset))));
g_cur_line = 2516;if (rt_truth(rt_cmp((*l_start), v_int(0), "<"))) {
g_cur_line = 2517;(*l_start) = v_int(0);
}
g_cur_line = 2519;l_n = rt_box_new(rt_to_int(rt_to_num((*l_limit))));
g_cur_line = 2520;l_i = rt_box_new((*l_start));
g_cur_line = 2521;l_taken = rt_box_new(v_int(0));
g_cur_line = 2522;while (rt_truth(({ Val _an72 = (rt_cmp((*l_i), rt_len((*l_rows)), "<")); rt_truth(_an72) ? (rt_cmp((*l_taken), (*l_n), "<")) : _an72; }))) {
g_cur_line = 2523;rt_arrappend((*l_out), rt_index((*l_rows), (*l_i)));
g_cur_line = 2524;(*l_i) = rt_add((*l_i), v_int(1));
g_cur_line = 2525;(*l_taken) = rt_add((*l_taken), v_int(1));
}
g_cur_line = 2527;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_storezero_page(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero_page(args[0], args[1], args[2], args[3]); }
static Fn fob_c_imx_std_storezero_page = {wrap_c_imx_std_storezero_page, 0, 0, 4, 4, "imx_std_storezero_page"};
static Val c_imx_std_storezero_update(Val p0, Val p1, Val p2, Val p3) {
Val *l_db = rt_box_new(p0);
Val *l_table = rt_box_new(p1);
Val *l_id = rt_box_new(p2);
Val *l_patch = rt_box_new(p3);
Val *l_rows = rt_box_new(v_null());
Val *l_want = rt_box_new(v_null());
Val *l_found = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_ks = rt_box_new(v_null());
Val *l_k = rt_box_new(v_null());
Val *l_fk = rt_box_new(v_null());
g_cur_line = 2531;rt_mutex_lock(rt_index((*l_db), v_str_lit("lock")));
g_cur_line = 2532;l_rows = rt_box_new(rt_index(({ rt_trace_push("imx_std_storezero__load", 2532); Val _tr = c_imx_std_storezero__load((*l_db), (*l_table)); rt_trace_pop(); _tr; }), v_str_lit("rows")));
g_cur_line = 2533;l_want = rt_box_new(rt_to_int(rt_to_num((*l_id))));
g_cur_line = 2534;l_found = rt_box_new(v_null());
g_cur_line = 2535;l_i = rt_box_new(v_int(0));
g_cur_line = 2536;while (rt_truth(rt_cmp((*l_i), rt_len((*l_rows)), "<"))) {
g_cur_line = 2537;if (rt_truth(rt_cmp(rt_to_int(rt_to_num(rt_index(rt_index((*l_rows), (*l_i)), v_str_lit("id")))), (*l_want), "=="))) {
g_cur_line = 2538;l_ks = rt_box_new(rt_arr_of(0));
g_cur_line = 2539;if (rt_truth(rt_cmp((*l_patch), v_null(), "!="))) {
g_cur_line = 2540;(*l_ks) = rt_method((*l_patch), "keys", 0, 0);
}
g_cur_line = 2542;l_k = rt_box_new(v_int(0));
g_cur_line = 2543;while (rt_truth(rt_cmp((*l_k), rt_len((*l_ks)), "<"))) {
g_cur_line = 2544;l_fk = rt_box_new(rt_tostr(rt_index((*l_ks), (*l_k))));
g_cur_line = 2545;if (rt_truth(({ Val _an73 = (rt_cmp((*l_fk), v_str_lit("id"), "!=")); rt_truth(_an73) ? (rt_cmp((*l_fk), v_str_lit("_created"), "!=")) : _an73; }))) {
g_cur_line = 2546;rt_arr_set(rt_index((*l_rows), (*l_i)), (*l_fk), rt_index((*l_patch), (*l_fk)));
}
g_cur_line = 2548;(*l_k) = rt_add((*l_k), v_int(1));
}
g_cur_line = 2550;rt_arr_set(rt_index((*l_rows), (*l_i)), v_str_lit("_rev"), rt_add(rt_to_int(rt_to_num(rt_index(rt_index((*l_rows), (*l_i)), v_str_lit("_rev")))), v_int(1)));
g_cur_line = 2551;rt_arr_set(rt_index((*l_rows), (*l_i)), v_str_lit("_updated"), rt_now());
g_cur_line = 2552;(*l_found) = rt_index((*l_rows), (*l_i));
}
g_cur_line = 2554;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2556;if (rt_truth(rt_cmp((*l_found), v_null(), "!="))) {
g_cur_line = 2557;({ rt_trace_push("imx_std_storezero__save", 2559); Val _tr = c_imx_std_storezero__save((*l_db), (*l_table)); rt_trace_pop(); _tr; });
}
g_cur_line = 2559;rt_mutex_unlock(rt_index((*l_db), v_str_lit("lock")));
g_cur_line = 2560;return (*l_found);
return v_null();
}
static Val wrap_c_imx_std_storezero_update(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero_update(args[0], args[1], args[2], args[3]); }
static Fn fob_c_imx_std_storezero_update = {wrap_c_imx_std_storezero_update, 0, 0, 4, 4, "imx_std_storezero_update"};
static Val c_imx_std_storezero_remove(Val p0, Val p1, Val p2) {
Val *l_db = rt_box_new(p0);
Val *l_table = rt_box_new(p1);
Val *l_id = rt_box_new(p2);
Val *l_t = rt_box_new(v_null());
Val *l_rows = rt_box_new(v_null());
Val *l_want = rt_box_new(v_null());
Val *l_kept = rt_box_new(v_null());
Val *l_hit = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 2564;rt_mutex_lock(rt_index((*l_db), v_str_lit("lock")));
g_cur_line = 2565;l_t = rt_box_new(({ rt_trace_push("imx_std_storezero__load", 2566); Val _tr = c_imx_std_storezero__load((*l_db), (*l_table)); rt_trace_pop(); _tr; }));
g_cur_line = 2566;l_rows = rt_box_new(rt_index((*l_t), v_str_lit("rows")));
g_cur_line = 2567;l_want = rt_box_new(rt_to_int(rt_to_num((*l_id))));
g_cur_line = 2568;l_kept = rt_box_new(rt_arr_of(0));
g_cur_line = 2569;l_hit = rt_box_new(v_bool(0));
g_cur_line = 2570;l_i = rt_box_new(v_int(0));
g_cur_line = 2571;while (rt_truth(rt_cmp((*l_i), rt_len((*l_rows)), "<"))) {
g_cur_line = 2572;if (rt_truth(rt_cmp(rt_to_int(rt_to_num(rt_index(rt_index((*l_rows), (*l_i)), v_str_lit("id")))), (*l_want), "=="))) {
g_cur_line = 2573;(*l_hit) = v_bool(1);
}
else {
g_cur_line = 2575;rt_arrappend((*l_kept), rt_index((*l_rows), (*l_i)));
}
g_cur_line = 2577;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2579;if (rt_truth((*l_hit))) {
g_cur_line = 2580;rt_arr_set((*l_t), v_str_lit("rows"), (*l_kept));
g_cur_line = 2581;({ rt_trace_push("imx_std_storezero__save", 2583); Val _tr = c_imx_std_storezero__save((*l_db), (*l_table)); rt_trace_pop(); _tr; });
}
g_cur_line = 2583;rt_mutex_unlock(rt_index((*l_db), v_str_lit("lock")));
g_cur_line = 2584;return (*l_hit);
return v_null();
}
static Val wrap_c_imx_std_storezero_remove(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero_remove(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_storezero_remove = {wrap_c_imx_std_storezero_remove, 0, 0, 3, 3, "imx_std_storezero_remove"};
static Val c_imx_std_storezero_compact(Val p0, Val p1) {
Val *l_db = rt_box_new(p0);
Val *l_table = rt_box_new(p1);
Val *l_n = rt_box_new(v_null());
g_cur_line = 2589;rt_mutex_lock(rt_index((*l_db), v_str_lit("lock")));
g_cur_line = 2590;l_n = rt_box_new(({ rt_trace_push("imx_std_storezero__save", 2591); Val _tr = c_imx_std_storezero__save((*l_db), (*l_table)); rt_trace_pop(); _tr; }));
g_cur_line = 2591;rt_mutex_unlock(rt_index((*l_db), v_str_lit("lock")));
g_cur_line = 2592;return (*l_n);
return v_null();
}
static Val wrap_c_imx_std_storezero_compact(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero_compact(args[0], args[1]); }
static Fn fob_c_imx_std_storezero_compact = {wrap_c_imx_std_storezero_compact, 0, 0, 2, 2, "imx_std_storezero_compact"};
static Val c_imx_std_storezero_stats(Val p0) {
Val *l_db = rt_box_new(p0);
Val *l_ts = rt_box_new(v_null());
Val *l_keys = rt_box_new(v_null());
Val *l_out = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 2596;l_ts = rt_box_new(rt_index((*l_db), v_str_lit("tables")));
g_cur_line = 2597;l_keys = rt_box_new(rt_method((*l_ts), "keys", 0, 0));
g_cur_line = 2598;l_out = rt_box_new(rt_dict_of(0));
g_cur_line = 2599;l_i = rt_box_new(v_int(0));
g_cur_line = 2600;while (rt_truth(rt_cmp((*l_i), rt_len((*l_keys)), "<"))) {
g_cur_line = 2601;rt_arr_set((*l_out), rt_tostr(rt_index((*l_keys), (*l_i))), rt_len(rt_index(rt_index((*l_ts), rt_index((*l_keys), (*l_i))), v_str_lit("rows"))));
g_cur_line = 2602;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2604;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_storezero_stats(void *env, Val *args) {
    (void)env;
    return c_imx_std_storezero_stats(args[0]); }
static Fn fob_c_imx_std_storezero_stats = {wrap_c_imx_std_storezero_stats, 0, 0, 1, 1, "imx_std_storezero_stats"};
static Val c_imx_std_authzero__u32(Val p0) {
Val *l_x = rt_box_new(p0);
g_cur_line = 2649;return rt_bit_and(rt_to_int(rt_to_num((*l_x))), v_int(0xFFFFFFFF));
return v_null();
}
static Val wrap_c_imx_std_authzero__u32(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__u32(args[0]); }
static Fn fob_c_imx_std_authzero__u32 = {wrap_c_imx_std_authzero__u32, 0, 0, 1, 1, "imx_std_authzero__u32"};
static Val c_imx_std_authzero__p2(Val p0) {
Val *l_n = rt_box_new(p0);
Val *l_v = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 2653;l_v = rt_box_new(v_int(1));
g_cur_line = 2654;l_i = rt_box_new(v_int(0));
g_cur_line = 2655;while (rt_truth(rt_cmp((*l_i), rt_to_int(rt_to_num((*l_n))), "<"))) {
g_cur_line = 2656;(*l_v) = rt_mul((*l_v), v_int(2));
g_cur_line = 2657;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2659;return (*l_v);
return v_null();
}
static Val wrap_c_imx_std_authzero__p2(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__p2(args[0]); }
static Fn fob_c_imx_std_authzero__p2 = {wrap_c_imx_std_authzero__p2, 0, 0, 1, 1, "imx_std_authzero__p2"};
static Val c_imx_std_authzero__rotr(Val p0, Val p1) {
Val *l_x = rt_box_new(p0);
Val *l_n = rt_box_new(p1);
Val *l_a = rt_box_new(v_null());
g_cur_line = 2663;l_a = rt_box_new(({ rt_trace_push("imx_std_authzero__u32", 2664); Val _tr = c_imx_std_authzero__u32((*l_x)); rt_trace_pop(); _tr; }));
g_cur_line = 2664;return ({ rt_trace_push("imx_std_authzero__u32", 2669); Val _tr = c_imx_std_authzero__u32(rt_bit_or(rt_bit_shr((*l_a), rt_to_int(rt_to_num((*l_n)))), rt_bit_shl((*l_a), rt_sub(v_int(32), rt_to_int(rt_to_num((*l_n))))))); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_authzero__rotr(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__rotr(args[0], args[1]); }
static Fn fob_c_imx_std_authzero__rotr = {wrap_c_imx_std_authzero__rotr, 0, 0, 2, 2, "imx_std_authzero__rotr"};
static Val c_imx_std_authzero__utf8_bytes(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_t = rt_box_new(v_null());
Val *l_out = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_c = rt_box_new(v_null());
g_cur_line = 2670;l_t = rt_box_new(rt_tostr((*l_s)));
g_cur_line = 2671;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 2672;l_i = rt_box_new(v_int(0));
g_cur_line = 2673;while (rt_truth(rt_cmp((*l_i), rt_len((*l_t)), "<"))) {
g_cur_line = 2674;l_c = rt_box_new(({ Val _ib154[1] = {rt_index((*l_t), (*l_i))}; rt_builtin_call("ord", _ib154, 1); }));
g_cur_line = 2675;if (rt_truth(rt_cmp((*l_c), v_int(128), "<"))) {
g_cur_line = 2676;rt_arrappend((*l_out), (*l_c));
}
else {
g_cur_line = 2678;if (rt_truth(rt_cmp((*l_c), v_int(2048), "<"))) {
g_cur_line = 2679;rt_arrappend((*l_out), rt_add(v_int(192), rt_idiv((*l_c), v_int(64))));
g_cur_line = 2680;rt_arrappend((*l_out), rt_add(v_int(128), rt_mod((*l_c), v_int(64))));
}
else {
g_cur_line = 2682;if (rt_truth(rt_cmp((*l_c), v_int(65536), "<"))) {
g_cur_line = 2683;rt_arrappend((*l_out), rt_add(v_int(224), rt_idiv((*l_c), v_int(4096))));
g_cur_line = 2684;rt_arrappend((*l_out), rt_add(v_int(128), rt_idiv(rt_mod((*l_c), v_int(4096)), v_int(64))));
g_cur_line = 2685;rt_arrappend((*l_out), rt_add(v_int(128), rt_mod((*l_c), v_int(64))));
}
else {
g_cur_line = 2687;rt_arrappend((*l_out), rt_add(v_int(240), rt_idiv((*l_c), v_int(262144))));
g_cur_line = 2688;rt_arrappend((*l_out), rt_add(v_int(128), rt_idiv(rt_mod((*l_c), v_int(262144)), v_int(4096))));
g_cur_line = 2689;rt_arrappend((*l_out), rt_add(v_int(128), rt_idiv(rt_mod((*l_c), v_int(4096)), v_int(64))));
g_cur_line = 2690;rt_arrappend((*l_out), rt_add(v_int(128), rt_mod((*l_c), v_int(64))));
}
}
}
g_cur_line = 2694;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2696;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_authzero__utf8_bytes(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__utf8_bytes(args[0]); }
static Fn fob_c_imx_std_authzero__utf8_bytes = {wrap_c_imx_std_authzero__utf8_bytes, 0, 0, 1, 1, "imx_std_authzero__utf8_bytes"};
static Val c_imx_std_authzero__utf8_str(Val p0) {
Val *l_bs = rt_box_new(p0);
Val *l_out = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
Val *l_b0 = rt_box_new(v_null());
g_cur_line = 2700;l_out = rt_box_new(v_str_lit(""));
g_cur_line = 2701;l_i = rt_box_new(v_int(0));
g_cur_line = 2702;l_n = rt_box_new(rt_len((*l_bs)));
g_cur_line = 2703;while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_cur_line = 2704;l_b0 = rt_box_new(rt_to_int(rt_to_num(rt_index((*l_bs), (*l_i)))));
g_cur_line = 2705;if (rt_truth(rt_cmp((*l_b0), v_int(128), "<"))) {
g_cur_line = 2706;(*l_out) = rt_add((*l_out), ({ Val _ib155[1] = {(*l_b0)}; rt_builtin_call("chr", _ib155, 1); }));
g_cur_line = 2707;(*l_i) = rt_add((*l_i), v_int(1));
}
else {
g_cur_line = 2709;if (rt_truth(({ Val _an74 = (rt_cmp((*l_b0), v_int(240), ">=")); rt_truth(_an74) ? (rt_cmp(rt_add((*l_i), v_int(3)), (*l_n), "<")) : _an74; }))) {
g_cur_line = 2710;(*l_out) = rt_add((*l_out), ({ Val _ib156[1] = {rt_add(rt_add(rt_add(rt_mul(rt_sub((*l_b0), v_int(240)), v_int(262144)), rt_mul(rt_sub(rt_to_int(rt_to_num(rt_index((*l_bs), rt_add((*l_i), v_int(1))))), v_int(128)), v_int(4096))), rt_mul(rt_sub(rt_to_int(rt_to_num(rt_index((*l_bs), rt_add((*l_i), v_int(2))))), v_int(128)), v_int(64))), rt_sub(rt_to_int(rt_to_num(rt_index((*l_bs), rt_add((*l_i), v_int(3))))), v_int(128)))}; rt_builtin_call("chr", _ib156, 1); }));
g_cur_line = 2711;(*l_i) = rt_add((*l_i), v_int(4));
}
else {
g_cur_line = 2713;if (rt_truth(({ Val _an75 = (rt_cmp((*l_b0), v_int(224), ">=")); rt_truth(_an75) ? (rt_cmp(rt_add((*l_i), v_int(2)), (*l_n), "<")) : _an75; }))) {
g_cur_line = 2714;(*l_out) = rt_add((*l_out), ({ Val _ib157[1] = {rt_add(rt_add(rt_mul(rt_sub((*l_b0), v_int(224)), v_int(4096)), rt_mul(rt_sub(rt_to_int(rt_to_num(rt_index((*l_bs), rt_add((*l_i), v_int(1))))), v_int(128)), v_int(64))), rt_sub(rt_to_int(rt_to_num(rt_index((*l_bs), rt_add((*l_i), v_int(2))))), v_int(128)))}; rt_builtin_call("chr", _ib157, 1); }));
g_cur_line = 2715;(*l_i) = rt_add((*l_i), v_int(3));
}
else {
g_cur_line = 2717;if (rt_truth(({ Val _an76 = (rt_cmp((*l_b0), v_int(192), ">=")); rt_truth(_an76) ? (rt_cmp(rt_add((*l_i), v_int(1)), (*l_n), "<")) : _an76; }))) {
g_cur_line = 2718;(*l_out) = rt_add((*l_out), ({ Val _ib158[1] = {rt_add(rt_mul(rt_sub((*l_b0), v_int(192)), v_int(64)), rt_sub(rt_to_int(rt_to_num(rt_index((*l_bs), rt_add((*l_i), v_int(1))))), v_int(128)))}; rt_builtin_call("chr", _ib158, 1); }));
g_cur_line = 2719;(*l_i) = rt_add((*l_i), v_int(2));
}
else {
g_cur_line = 2721;(*l_out) = rt_add((*l_out), ({ Val _ib159[1] = {(*l_b0)}; rt_builtin_call("chr", _ib159, 1); }));
g_cur_line = 2722;(*l_i) = rt_add((*l_i), v_int(1));
}
}
}
}
}
g_cur_line = 2728;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_authzero__utf8_str(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__utf8_str(args[0]); }
static Fn fob_c_imx_std_authzero__utf8_str = {wrap_c_imx_std_authzero__utf8_str, 0, 0, 1, 1, "imx_std_authzero__utf8_str"};
static Val c_imx_std_authzero__cat(Val p0, Val p1) {
Val *l_a = rt_box_new(p0);
Val *l_b = rt_box_new(p1);
Val *l_out = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 2732;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 2733;l_i = rt_box_new(v_int(0));
g_cur_line = 2734;while (rt_truth(rt_cmp((*l_i), rt_len((*l_a)), "<"))) {
g_cur_line = 2735;rt_arrappend((*l_out), rt_index((*l_a), (*l_i)));
g_cur_line = 2736;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2738;(*l_i) = v_int(0);
g_cur_line = 2739;while (rt_truth(rt_cmp((*l_i), rt_len((*l_b)), "<"))) {
g_cur_line = 2740;rt_arrappend((*l_out), rt_index((*l_b), (*l_i)));
g_cur_line = 2741;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2743;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_authzero__cat(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__cat(args[0], args[1]); }
static Fn fob_c_imx_std_authzero__cat = {wrap_c_imx_std_authzero__cat, 0, 0, 2, 2, "imx_std_authzero__cat"};
static Val c_imx_std_authzero__hexd(Val p0) {
Val *l_n = rt_box_new(p0);
Val *l_d = rt_box_new(v_null());
g_cur_line = 2747;l_d = rt_box_new(v_str_lit("0123456789abcdef"));
g_cur_line = 2748;return rt_strcut((*l_d), rt_mod(rt_to_int(rt_to_num((*l_n))), v_int(16)), rt_add(rt_mod(rt_to_int(rt_to_num((*l_n))), v_int(16)), v_int(1)));
return v_null();
}
static Val wrap_c_imx_std_authzero__hexd(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__hexd(args[0]); }
static Fn fob_c_imx_std_authzero__hexd = {wrap_c_imx_std_authzero__hexd, 0, 0, 1, 1, "imx_std_authzero__hexd"};
static Val c_imx_std_authzero__hex_of(Val p0) {
Val *l_bs = rt_box_new(p0);
Val *l_out = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 2752;l_out = rt_box_new(v_str_lit(""));
g_cur_line = 2753;l_i = rt_box_new(v_int(0));
g_cur_line = 2754;while (rt_truth(rt_cmp((*l_i), rt_len((*l_bs)), "<"))) {
g_cur_line = 2755;(*l_out) = rt_add((*l_out), rt_add(({ rt_trace_push("imx_std_authzero__hexd", 2755); Val _tr = c_imx_std_authzero__hexd(rt_idiv(rt_to_int(rt_to_num(rt_index((*l_bs), (*l_i)))), v_int(16))); rt_trace_pop(); _tr; }), ({ rt_trace_push("imx_std_authzero__hexd", 2756); Val _tr = c_imx_std_authzero__hexd(rt_to_int(rt_to_num(rt_index((*l_bs), (*l_i))))); rt_trace_pop(); _tr; })));
g_cur_line = 2756;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 2758;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_authzero__hex_of(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__hex_of(args[0]); }
static Fn fob_c_imx_std_authzero__hex_of = {wrap_c_imx_std_authzero__hex_of, 0, 0, 1, 1, "imx_std_authzero__hex_of"};
static Val c_imx_std_authzero__hv(Val p0) {
Val *l_ch = rt_box_new(p0);
Val *l_c = rt_box_new(v_null());
g_cur_line = 2762;l_c = rt_box_new(({ Val _ib160[1] = {(*l_ch)}; rt_builtin_call("ord", _ib160, 1); }));
g_cur_line = 2763;if (rt_truth(({ Val _an77 = (rt_cmp((*l_c), v_int(48), ">=")); rt_truth(_an77) ? (rt_cmp((*l_c), v_int(57), "<=")) : _an77; }))) {
g_cur_line = 2764;return rt_sub((*l_c), v_int(48));
}
g_cur_line = 2766;if (rt_truth(({ Val _an78 = (rt_cmp((*l_c), v_int(97), ">=")); rt_truth(_an78) ? (rt_cmp((*l_c), v_int(102), "<=")) : _an78; }))) {
g_cur_line = 2767;return rt_sub((*l_c), v_int(87));
}
g_cur_line = 2769;if (rt_truth(({ Val _an79 = (rt_cmp((*l_c), v_int(65), ">=")); rt_truth(_an79) ? (rt_cmp((*l_c), v_int(70), "<=")) : _an79; }))) {
g_cur_line = 2770;return rt_sub((*l_c), v_int(55));
}
g_cur_line = 2772;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_authzero__hv(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__hv(args[0]); }
static Fn fob_c_imx_std_authzero__hv = {wrap_c_imx_std_authzero__hv, 0, 0, 1, 1, "imx_std_authzero__hv"};
static Val c_imx_std_authzero__bytes_of_hex(Val p0) {
Val *l_h = rt_box_new(p0);
Val *l_out = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 2776;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 2777;l_i = rt_box_new(v_int(0));
g_cur_line = 2778;while (rt_truth(rt_cmp(rt_add((*l_i), v_int(1)), rt_len((*l_h)), "<"))) {
g_cur_line = 2779;rt_arrappend((*l_out), rt_add(rt_mul(({ rt_trace_push("imx_std_authzero__hv", 2779); Val _tr = c_imx_std_authzero__hv(rt_strcut((*l_h), (*l_i), rt_add((*l_i), v_int(1)))); rt_trace_pop(); _tr; }), v_int(16)), ({ rt_trace_push("imx_std_authzero__hv", 2779); Val _tr = c_imx_std_authzero__hv(rt_strcut((*l_h), rt_add((*l_i), v_int(1)), rt_add((*l_i), v_int(2)))); rt_trace_pop(); _tr; })));
g_cur_line = 2780;(*l_i) = rt_add((*l_i), v_int(2));
}
g_cur_line = 2782;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_authzero__bytes_of_hex(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__bytes_of_hex(args[0]); }
static Fn fob_c_imx_std_authzero__bytes_of_hex = {wrap_c_imx_std_authzero__bytes_of_hex, 0, 0, 1, 1, "imx_std_authzero__bytes_of_hex"};
static Val c_imx_std_authzero__pad(Val p0) {
Val *l_bs = rt_box_new(p0);
Val *l_out = rt_box_new(v_null());
Val *l_i0 = rt_box_new(v_null());
Val *l_bits = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 2788;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 2789;l_i0 = rt_box_new(v_int(0));
g_cur_line = 2790;while (rt_truth(rt_cmp((*l_i0), rt_len((*l_bs)), "<"))) {
g_cur_line = 2791;rt_arrappend((*l_out), rt_mod(rt_to_int(rt_to_num(rt_index((*l_bs), (*l_i0)))), v_int(256)));
g_cur_line = 2792;(*l_i0) = rt_add((*l_i0), v_int(1));
}
g_cur_line = 2794;rt_arrappend((*l_out), v_int(128));
g_cur_line = 2795;while (rt_truth(rt_cmp(rt_mod(rt_len((*l_out)), v_int(64)), v_int(56), "!="))) {
g_cur_line = 2796;rt_arrappend((*l_out), v_int(0));
}
g_cur_line = 2798;l_bits = rt_box_new(rt_mul(rt_len((*l_bs)), v_int(8)));
g_cur_line = 2799;l_i = rt_box_new(v_int(7));
g_cur_line = 2800;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_i != NULL && (*l_i).t == V_INT) {
long long _f_i = (*l_i).i;
while ((_f_i >= 0LL)) {
(*l_i) = v_int(_f_i);
g_cur_line = 2801;
rt_arrappend((*l_out), rt_mod(rt_idiv((*l_bits), ({ rt_trace_push("imx_std_authzero__p2", 2801); Val _tr = c_imx_std_authzero__p2(rt_mul(v_int(8), (*l_i))); rt_trace_pop(); _tr; })), v_int(256)));
g_cur_line = 2802;
{ long long _a = _f_i, _b = 1LL; unsigned long long _w = (unsigned long long)_a - (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _b) & (_a ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（减法）"); _f_i = _r; }
}
if (_fdv == 0) {
(*l_i) = v_int(_f_i);
}
}
while (rt_truth(rt_cmp((*l_i), v_int(0), ">="))) {
g_cur_line = 2801;rt_arrappend((*l_out), rt_mod(rt_idiv((*l_bits), ({ rt_trace_push("imx_std_authzero__p2", 2801); Val _tr = c_imx_std_authzero__p2(rt_mul(v_int(8), (*l_i))); rt_trace_pop(); _tr; })), v_int(256)));
g_cur_line = 2802;(*l_i) = rt_sub((*l_i), v_int(1));
}
}
g_cur_line = 2804;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_authzero__pad(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__pad(args[0]); }
static Fn fob_c_imx_std_authzero__pad = {wrap_c_imx_std_authzero__pad, 0, 0, 1, 1, "imx_std_authzero__pad"};
static Val c_imx_std_authzero_sha256_bytes(Val p0) {
Val *l_bs = rt_box_new(p0);
Val *l_H = rt_box_new(v_null());
Val *l_data = rt_box_new(v_null());
Val *l_W = rt_box_new(v_null());
Val *l_k = rt_box_new(v_null());
Val *l_V = rt_box_new(v_null());
Val *l_off = rt_box_new(v_null());
Val *l_t = rt_box_new(v_null());
Val *l_bp = rt_box_new(v_null());
Val *l_y15 = rt_box_new(v_null());
Val *l_y2 = rt_box_new(v_null());
Val *l_ws0 = rt_box_new(v_null());
Val *l_ws1 = rt_box_new(v_null());
Val *l_i8 = rt_box_new(v_null());
Val *l_j = rt_box_new(v_null());
Val *l_v0 = rt_box_new(v_null());
Val *l_v1 = rt_box_new(v_null());
Val *l_v2 = rt_box_new(v_null());
Val *l_v3 = rt_box_new(v_null());
Val *l_v4 = rt_box_new(v_null());
Val *l_v5 = rt_box_new(v_null());
Val *l_v6 = rt_box_new(v_null());
Val *l_v7 = rt_box_new(v_null());
Val *l_rs1 = rt_box_new(v_null());
Val *l_chv = rt_box_new(v_null());
Val *l_rt1 = rt_box_new(v_null());
Val *l_rs0 = rt_box_new(v_null());
Val *l_mjv = rt_box_new(v_null());
Val *l_rt2 = rt_box_new(v_null());
Val *l_out = rt_box_new(v_null());
Val *l_q = rt_box_new(v_null());
Val *l_hv = rt_box_new(v_null());
g_cur_line = 2808;l_H = rt_box_new(rt_arr_of(8, v_int(0x6a09e667), v_int(0xbb67ae85), v_int(0x3c6ef372), v_int(0xa54ff53a), v_int(0x510e527f), v_int(0x9b05688c), v_int(0x1f83d9ab), v_int(0x5be0cd19)));
g_cur_line = 2809;l_data = rt_box_new(({ rt_trace_push("imx_std_authzero__pad", 2810); Val _tr = c_imx_std_authzero__pad((*l_bs)); rt_trace_pop(); _tr; }));
g_cur_line = 2810;l_W = rt_box_new(rt_arr_of(0));
g_cur_line = 2811;l_k = rt_box_new(v_int(0));
g_cur_line = 2812;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_k != NULL && (*l_k).t == V_INT) {
long long _f_k = (*l_k).i;
while ((_f_k < 64LL)) {
(*l_k) = v_int(_f_k);
g_cur_line = 2813;
rt_arrappend((*l_W), v_int(0));
g_cur_line = 2814;
{ long long _a = _f_k, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_k = _r; }
}
if (_fdv == 0) {
(*l_k) = v_int(_f_k);
}
}
while (rt_truth(rt_cmp((*l_k), v_int(64), "<"))) {
g_cur_line = 2813;rt_arrappend((*l_W), v_int(0));
g_cur_line = 2814;(*l_k) = rt_add((*l_k), v_int(1));
}
}
g_cur_line = 2816;l_V = rt_box_new(rt_arr_of(8, v_int(0), v_int(0), v_int(0), v_int(0), v_int(0), v_int(0), v_int(0), v_int(0)));
g_cur_line = 2817;l_off = rt_box_new(v_int(0));
g_cur_line = 2818;while (rt_truth(rt_cmp((*l_off), rt_len((*l_data)), "<"))) {
g_cur_line = 2819;l_t = rt_box_new(v_int(0));
g_cur_line = 2820;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_t != NULL && (*l_t).t == V_INT) {
long long _f_t = (*l_t).i;
while ((_f_t < 16LL)) {
(*l_t) = v_int(_f_t);
g_cur_line = 2821;
(*l_t) = v_int(_f_t);
l_bp = rt_box_new(rt_add((*l_off), rt_mul((*l_t), v_int(4))));
g_cur_line = 2822;
rt_arr_set((*l_W), (*l_t), ({ rt_trace_push("imx_std_authzero__u32", 2823); Val _tr = c_imx_std_authzero__u32(rt_add(rt_add(rt_add(rt_mul(rt_to_int(rt_to_num(rt_index((*l_data), (*l_bp)))), v_int(16777216)), rt_mul(rt_to_int(rt_to_num(rt_index((*l_data), rt_add((*l_bp), v_int(1))))), v_int(65536))), rt_mul(rt_to_int(rt_to_num(rt_index((*l_data), rt_add((*l_bp), v_int(2))))), v_int(256))), rt_to_int(rt_to_num(rt_index((*l_data), rt_add((*l_bp), v_int(3))))))); rt_trace_pop(); _tr; }));
g_cur_line = 2823;
{ long long _a = _f_t, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_t = _r; }
}
if (_fdv == 0) {
(*l_t) = v_int(_f_t);
}
}
while (rt_truth(rt_cmp((*l_t), v_int(16), "<"))) {
g_cur_line = 2821;l_bp = rt_box_new(rt_add((*l_off), rt_mul((*l_t), v_int(4))));
g_cur_line = 2822;rt_arr_set((*l_W), (*l_t), ({ rt_trace_push("imx_std_authzero__u32", 2823); Val _tr = c_imx_std_authzero__u32(rt_add(rt_add(rt_add(rt_mul(rt_to_int(rt_to_num(rt_index((*l_data), (*l_bp)))), v_int(16777216)), rt_mul(rt_to_int(rt_to_num(rt_index((*l_data), rt_add((*l_bp), v_int(1))))), v_int(65536))), rt_mul(rt_to_int(rt_to_num(rt_index((*l_data), rt_add((*l_bp), v_int(2))))), v_int(256))), rt_to_int(rt_to_num(rt_index((*l_data), rt_add((*l_bp), v_int(3))))))); rt_trace_pop(); _tr; }));
g_cur_line = 2823;(*l_t) = rt_add((*l_t), v_int(1));
}
}
g_cur_line = 2825;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_t != NULL && (*l_t).t == V_INT) {
long long _f_t = (*l_t).i;
while ((_f_t < 64LL)) {
(*l_t) = v_int(_f_t);
g_cur_line = 2826;
(*l_t) = v_int(_f_t);
l_y15 = rt_box_new(rt_index((*l_W), rt_sub((*l_t), v_int(15))));
g_cur_line = 2827;
(*l_t) = v_int(_f_t);
l_y2 = rt_box_new(rt_index((*l_W), rt_sub((*l_t), v_int(2))));
g_cur_line = 2828;
l_ws0 = rt_box_new(rt_bit_and(rt_bit_xor(rt_bit_xor(({ rt_trace_push("imx_std_authzero__rotr", 2828); Val _tr = c_imx_std_authzero__rotr((*l_y15), v_int(7)); rt_trace_pop(); _tr; }), ({ rt_trace_push("imx_std_authzero__rotr", 2828); Val _tr = c_imx_std_authzero__rotr((*l_y15), v_int(18)); rt_trace_pop(); _tr; })), rt_bit_shr((*l_y15), v_int(3))), v_int(0xFFFFFFFF)));
g_cur_line = 2829;
l_ws1 = rt_box_new(rt_bit_and(rt_bit_xor(rt_bit_xor(({ rt_trace_push("imx_std_authzero__rotr", 2829); Val _tr = c_imx_std_authzero__rotr((*l_y2), v_int(17)); rt_trace_pop(); _tr; }), ({ rt_trace_push("imx_std_authzero__rotr", 2829); Val _tr = c_imx_std_authzero__rotr((*l_y2), v_int(19)); rt_trace_pop(); _tr; })), rt_bit_shr((*l_y2), v_int(10))), v_int(0xFFFFFFFF)));
g_cur_line = 2830;
rt_arr_set((*l_W), (*l_t), ({ rt_trace_push("imx_std_authzero__u32", 2831); Val _tr = c_imx_std_authzero__u32(rt_add(rt_add(rt_add(rt_index((*l_W), rt_sub((*l_t), v_int(16))), (*l_ws0)), rt_index((*l_W), rt_sub((*l_t), v_int(7)))), (*l_ws1))); rt_trace_pop(); _tr; }));
g_cur_line = 2831;
{ long long _a = _f_t, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_t = _r; }
}
if (_fdv == 0) {
(*l_t) = v_int(_f_t);
}
}
while (rt_truth(rt_cmp((*l_t), v_int(64), "<"))) {
g_cur_line = 2826;l_y15 = rt_box_new(rt_index((*l_W), rt_sub((*l_t), v_int(15))));
g_cur_line = 2827;l_y2 = rt_box_new(rt_index((*l_W), rt_sub((*l_t), v_int(2))));
g_cur_line = 2828;l_ws0 = rt_box_new(rt_bit_and(rt_bit_xor(rt_bit_xor(({ rt_trace_push("imx_std_authzero__rotr", 2828); Val _tr = c_imx_std_authzero__rotr((*l_y15), v_int(7)); rt_trace_pop(); _tr; }), ({ rt_trace_push("imx_std_authzero__rotr", 2828); Val _tr = c_imx_std_authzero__rotr((*l_y15), v_int(18)); rt_trace_pop(); _tr; })), rt_bit_shr((*l_y15), v_int(3))), v_int(0xFFFFFFFF)));
g_cur_line = 2829;l_ws1 = rt_box_new(rt_bit_and(rt_bit_xor(rt_bit_xor(({ rt_trace_push("imx_std_authzero__rotr", 2829); Val _tr = c_imx_std_authzero__rotr((*l_y2), v_int(17)); rt_trace_pop(); _tr; }), ({ rt_trace_push("imx_std_authzero__rotr", 2829); Val _tr = c_imx_std_authzero__rotr((*l_y2), v_int(19)); rt_trace_pop(); _tr; })), rt_bit_shr((*l_y2), v_int(10))), v_int(0xFFFFFFFF)));
g_cur_line = 2830;rt_arr_set((*l_W), (*l_t), ({ rt_trace_push("imx_std_authzero__u32", 2831); Val _tr = c_imx_std_authzero__u32(rt_add(rt_add(rt_add(rt_index((*l_W), rt_sub((*l_t), v_int(16))), (*l_ws0)), rt_index((*l_W), rt_sub((*l_t), v_int(7)))), (*l_ws1))); rt_trace_pop(); _tr; }));
g_cur_line = 2831;(*l_t) = rt_add((*l_t), v_int(1));
}
}
g_cur_line = 2833;l_i8 = rt_box_new(v_int(0));
g_cur_line = 2834;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_i8 != NULL && (*l_i8).t == V_INT) {
long long _f_i8 = (*l_i8).i;
while ((_f_i8 < 8LL)) {
(*l_i8) = v_int(_f_i8);
g_cur_line = 2835;
(*l_i8) = v_int(_f_i8);
rt_arr_set((*l_V), (*l_i8), rt_index((*l_H), (*l_i8)));
g_cur_line = 2836;
{ long long _a = _f_i8, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_i8 = _r; }
}
if (_fdv == 0) {
(*l_i8) = v_int(_f_i8);
}
}
while (rt_truth(rt_cmp((*l_i8), v_int(8), "<"))) {
g_cur_line = 2835;rt_arr_set((*l_V), (*l_i8), rt_index((*l_H), (*l_i8)));
g_cur_line = 2836;(*l_i8) = rt_add((*l_i8), v_int(1));
}
}
g_cur_line = 2838;l_j = rt_box_new(v_int(0));
g_cur_line = 2839;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_j != NULL && (*l_j).t == V_INT) {
long long _f_j = (*l_j).i;
while ((_f_j < 64LL)) {
(*l_j) = v_int(_f_j);
g_cur_line = 2840;
l_v0 = rt_box_new(rt_index((*l_V), v_int(0)));
g_cur_line = 2841;
l_v1 = rt_box_new(rt_index((*l_V), v_int(1)));
g_cur_line = 2842;
l_v2 = rt_box_new(rt_index((*l_V), v_int(2)));
g_cur_line = 2843;
l_v3 = rt_box_new(rt_index((*l_V), v_int(3)));
g_cur_line = 2844;
l_v4 = rt_box_new(rt_index((*l_V), v_int(4)));
g_cur_line = 2845;
l_v5 = rt_box_new(rt_index((*l_V), v_int(5)));
g_cur_line = 2846;
l_v6 = rt_box_new(rt_index((*l_V), v_int(6)));
g_cur_line = 2847;
l_v7 = rt_box_new(rt_index((*l_V), v_int(7)));
g_cur_line = 2848;
l_rs1 = rt_box_new(rt_bit_and(rt_bit_xor(rt_bit_xor(({ rt_trace_push("imx_std_authzero__rotr", 2848); Val _tr = c_imx_std_authzero__rotr((*l_v4), v_int(6)); rt_trace_pop(); _tr; }), ({ rt_trace_push("imx_std_authzero__rotr", 2848); Val _tr = c_imx_std_authzero__rotr((*l_v4), v_int(11)); rt_trace_pop(); _tr; })), ({ rt_trace_push("imx_std_authzero__rotr", 2848); Val _tr = c_imx_std_authzero__rotr((*l_v4), v_int(25)); rt_trace_pop(); _tr; })), v_int(0xFFFFFFFF)));
g_cur_line = 2849;
l_chv = rt_box_new(rt_bit_and(rt_bit_xor(rt_bit_and((*l_v4), (*l_v5)), rt_bit_and(rt_bit_and(rt_bit_not((*l_v4)), v_int(0xFFFFFFFF)), (*l_v6))), v_int(0xFFFFFFFF)));
g_cur_line = 2850;
l_rt1 = rt_box_new(({ rt_trace_push("imx_std_authzero__u32", 2851); Val _tr = c_imx_std_authzero__u32(rt_add(rt_add(rt_add(rt_add((*l_v7), (*l_rs1)), (*l_chv)), rt_index(g_imx_std_authzero_K256, (*l_j))), rt_index((*l_W), (*l_j)))); rt_trace_pop(); _tr; }));
g_cur_line = 2851;
l_rs0 = rt_box_new(rt_bit_and(rt_bit_xor(rt_bit_xor(({ rt_trace_push("imx_std_authzero__rotr", 2851); Val _tr = c_imx_std_authzero__rotr((*l_v0), v_int(2)); rt_trace_pop(); _tr; }), ({ rt_trace_push("imx_std_authzero__rotr", 2851); Val _tr = c_imx_std_authzero__rotr((*l_v0), v_int(13)); rt_trace_pop(); _tr; })), ({ rt_trace_push("imx_std_authzero__rotr", 2851); Val _tr = c_imx_std_authzero__rotr((*l_v0), v_int(22)); rt_trace_pop(); _tr; })), v_int(0xFFFFFFFF)));
g_cur_line = 2852;
l_mjv = rt_box_new(rt_bit_and(rt_bit_xor(rt_bit_xor(rt_bit_and((*l_v0), (*l_v1)), rt_bit_and((*l_v0), (*l_v2))), rt_bit_and((*l_v1), (*l_v2))), v_int(0xFFFFFFFF)));
g_cur_line = 2853;
l_rt2 = rt_box_new(({ rt_trace_push("imx_std_authzero__u32", 2854); Val _tr = c_imx_std_authzero__u32(rt_add((*l_rs0), (*l_mjv))); rt_trace_pop(); _tr; }));
g_cur_line = 2854;
rt_arr_set((*l_V), v_int(7), (*l_v6));
g_cur_line = 2855;
rt_arr_set((*l_V), v_int(6), (*l_v5));
g_cur_line = 2856;
rt_arr_set((*l_V), v_int(5), (*l_v4));
g_cur_line = 2857;
rt_arr_set((*l_V), v_int(4), ({ rt_trace_push("imx_std_authzero__u32", 2858); Val _tr = c_imx_std_authzero__u32(rt_add((*l_v3), (*l_rt1))); rt_trace_pop(); _tr; }));
g_cur_line = 2858;
rt_arr_set((*l_V), v_int(3), (*l_v2));
g_cur_line = 2859;
rt_arr_set((*l_V), v_int(2), (*l_v1));
g_cur_line = 2860;
rt_arr_set((*l_V), v_int(1), (*l_v0));
g_cur_line = 2861;
rt_arr_set((*l_V), v_int(0), ({ rt_trace_push("imx_std_authzero__u32", 2862); Val _tr = c_imx_std_authzero__u32(rt_add((*l_rt1), (*l_rt2))); rt_trace_pop(); _tr; }));
g_cur_line = 2862;
{ long long _a = _f_j, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_j = _r; }
}
if (_fdv == 0) {
(*l_j) = v_int(_f_j);
}
}
while (rt_truth(rt_cmp((*l_j), v_int(64), "<"))) {
g_cur_line = 2840;l_v0 = rt_box_new(rt_index((*l_V), v_int(0)));
g_cur_line = 2841;l_v1 = rt_box_new(rt_index((*l_V), v_int(1)));
g_cur_line = 2842;l_v2 = rt_box_new(rt_index((*l_V), v_int(2)));
g_cur_line = 2843;l_v3 = rt_box_new(rt_index((*l_V), v_int(3)));
g_cur_line = 2844;l_v4 = rt_box_new(rt_index((*l_V), v_int(4)));
g_cur_line = 2845;l_v5 = rt_box_new(rt_index((*l_V), v_int(5)));
g_cur_line = 2846;l_v6 = rt_box_new(rt_index((*l_V), v_int(6)));
g_cur_line = 2847;l_v7 = rt_box_new(rt_index((*l_V), v_int(7)));
g_cur_line = 2848;l_rs1 = rt_box_new(rt_bit_and(rt_bit_xor(rt_bit_xor(({ rt_trace_push("imx_std_authzero__rotr", 2848); Val _tr = c_imx_std_authzero__rotr((*l_v4), v_int(6)); rt_trace_pop(); _tr; }), ({ rt_trace_push("imx_std_authzero__rotr", 2848); Val _tr = c_imx_std_authzero__rotr((*l_v4), v_int(11)); rt_trace_pop(); _tr; })), ({ rt_trace_push("imx_std_authzero__rotr", 2848); Val _tr = c_imx_std_authzero__rotr((*l_v4), v_int(25)); rt_trace_pop(); _tr; })), v_int(0xFFFFFFFF)));
g_cur_line = 2849;l_chv = rt_box_new(rt_bit_and(rt_bit_xor(rt_bit_and((*l_v4), (*l_v5)), rt_bit_and(rt_bit_and(rt_bit_not((*l_v4)), v_int(0xFFFFFFFF)), (*l_v6))), v_int(0xFFFFFFFF)));
g_cur_line = 2850;l_rt1 = rt_box_new(({ rt_trace_push("imx_std_authzero__u32", 2851); Val _tr = c_imx_std_authzero__u32(rt_add(rt_add(rt_add(rt_add((*l_v7), (*l_rs1)), (*l_chv)), rt_index(g_imx_std_authzero_K256, (*l_j))), rt_index((*l_W), (*l_j)))); rt_trace_pop(); _tr; }));
g_cur_line = 2851;l_rs0 = rt_box_new(rt_bit_and(rt_bit_xor(rt_bit_xor(({ rt_trace_push("imx_std_authzero__rotr", 2851); Val _tr = c_imx_std_authzero__rotr((*l_v0), v_int(2)); rt_trace_pop(); _tr; }), ({ rt_trace_push("imx_std_authzero__rotr", 2851); Val _tr = c_imx_std_authzero__rotr((*l_v0), v_int(13)); rt_trace_pop(); _tr; })), ({ rt_trace_push("imx_std_authzero__rotr", 2851); Val _tr = c_imx_std_authzero__rotr((*l_v0), v_int(22)); rt_trace_pop(); _tr; })), v_int(0xFFFFFFFF)));
g_cur_line = 2852;l_mjv = rt_box_new(rt_bit_and(rt_bit_xor(rt_bit_xor(rt_bit_and((*l_v0), (*l_v1)), rt_bit_and((*l_v0), (*l_v2))), rt_bit_and((*l_v1), (*l_v2))), v_int(0xFFFFFFFF)));
g_cur_line = 2853;l_rt2 = rt_box_new(({ rt_trace_push("imx_std_authzero__u32", 2854); Val _tr = c_imx_std_authzero__u32(rt_add((*l_rs0), (*l_mjv))); rt_trace_pop(); _tr; }));
g_cur_line = 2854;rt_arr_set((*l_V), v_int(7), (*l_v6));
g_cur_line = 2855;rt_arr_set((*l_V), v_int(6), (*l_v5));
g_cur_line = 2856;rt_arr_set((*l_V), v_int(5), (*l_v4));
g_cur_line = 2857;rt_arr_set((*l_V), v_int(4), ({ rt_trace_push("imx_std_authzero__u32", 2858); Val _tr = c_imx_std_authzero__u32(rt_add((*l_v3), (*l_rt1))); rt_trace_pop(); _tr; }));
g_cur_line = 2858;rt_arr_set((*l_V), v_int(3), (*l_v2));
g_cur_line = 2859;rt_arr_set((*l_V), v_int(2), (*l_v1));
g_cur_line = 2860;rt_arr_set((*l_V), v_int(1), (*l_v0));
g_cur_line = 2861;rt_arr_set((*l_V), v_int(0), ({ rt_trace_push("imx_std_authzero__u32", 2862); Val _tr = c_imx_std_authzero__u32(rt_add((*l_rt1), (*l_rt2))); rt_trace_pop(); _tr; }));
g_cur_line = 2862;(*l_j) = rt_add((*l_j), v_int(1));
}
}
g_cur_line = 2864;(*l_i8) = v_int(0);
g_cur_line = 2865;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_i8 != NULL && (*l_i8).t == V_INT) {
long long _f_i8 = (*l_i8).i;
while ((_f_i8 < 8LL)) {
(*l_i8) = v_int(_f_i8);
g_cur_line = 2866;
rt_arr_set((*l_H), (*l_i8), ({ rt_trace_push("imx_std_authzero__u32", 2867); Val _tr = c_imx_std_authzero__u32(rt_add(rt_index((*l_H), (*l_i8)), rt_index((*l_V), (*l_i8)))); rt_trace_pop(); _tr; }));
g_cur_line = 2867;
{ long long _a = _f_i8, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_i8 = _r; }
}
if (_fdv == 0) {
(*l_i8) = v_int(_f_i8);
}
}
while (rt_truth(rt_cmp((*l_i8), v_int(8), "<"))) {
g_cur_line = 2866;rt_arr_set((*l_H), (*l_i8), ({ rt_trace_push("imx_std_authzero__u32", 2867); Val _tr = c_imx_std_authzero__u32(rt_add(rt_index((*l_H), (*l_i8)), rt_index((*l_V), (*l_i8)))); rt_trace_pop(); _tr; }));
g_cur_line = 2867;(*l_i8) = rt_add((*l_i8), v_int(1));
}
}
g_cur_line = 2869;(*l_off) = rt_add((*l_off), v_int(64));
}
g_cur_line = 2871;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 2872;l_q = rt_box_new(v_int(0));
g_cur_line = 2873;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_q != NULL && (*l_q).t == V_INT) {
long long _f_q = (*l_q).i;
while ((_f_q < 8LL)) {
(*l_q) = v_int(_f_q);
g_cur_line = 2874;
(*l_q) = v_int(_f_q);
l_hv = rt_box_new(rt_to_int(rt_to_num(rt_index((*l_H), (*l_q)))));
g_cur_line = 2875;
rt_arrappend((*l_out), rt_mod(rt_idiv((*l_hv), v_int(16777216)), v_int(256)));
g_cur_line = 2876;
rt_arrappend((*l_out), rt_mod(rt_idiv((*l_hv), v_int(65536)), v_int(256)));
g_cur_line = 2877;
rt_arrappend((*l_out), rt_mod(rt_idiv((*l_hv), v_int(256)), v_int(256)));
g_cur_line = 2878;
rt_arrappend((*l_out), rt_mod((*l_hv), v_int(256)));
g_cur_line = 2879;
{ long long _a = _f_q, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_q = _r; }
}
if (_fdv == 0) {
(*l_q) = v_int(_f_q);
}
}
while (rt_truth(rt_cmp((*l_q), v_int(8), "<"))) {
g_cur_line = 2874;l_hv = rt_box_new(rt_to_int(rt_to_num(rt_index((*l_H), (*l_q)))));
g_cur_line = 2875;rt_arrappend((*l_out), rt_mod(rt_idiv((*l_hv), v_int(16777216)), v_int(256)));
g_cur_line = 2876;rt_arrappend((*l_out), rt_mod(rt_idiv((*l_hv), v_int(65536)), v_int(256)));
g_cur_line = 2877;rt_arrappend((*l_out), rt_mod(rt_idiv((*l_hv), v_int(256)), v_int(256)));
g_cur_line = 2878;rt_arrappend((*l_out), rt_mod((*l_hv), v_int(256)));
g_cur_line = 2879;(*l_q) = rt_add((*l_q), v_int(1));
}
}
g_cur_line = 2881;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_authzero_sha256_bytes(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_sha256_bytes(args[0]); }
static Fn fob_c_imx_std_authzero_sha256_bytes = {wrap_c_imx_std_authzero_sha256_bytes, 0, 0, 1, 1, "imx_std_authzero_sha256_bytes"};
static Val c_imx_std_authzero_sha256_hex(Val p0) {
Val *l_s = rt_box_new(p0);
g_cur_line = 2885;return ({ rt_trace_push("imx_std_authzero__hex_of", 2888); Val _tr = c_imx_std_authzero__hex_of(({ rt_trace_push("imx_std_authzero_sha256_bytes", 2885); Val _tr = c_imx_std_authzero_sha256_bytes(({ rt_trace_push("imx_std_authzero__utf8_bytes", 2885); Val _tr = c_imx_std_authzero__utf8_bytes(rt_tostr((*l_s))); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_authzero_sha256_hex(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_sha256_hex(args[0]); }
static Fn fob_c_imx_std_authzero_sha256_hex = {wrap_c_imx_std_authzero_sha256_hex, 0, 0, 1, 1, "imx_std_authzero_sha256_hex"};
static Val c_imx_std_authzero_sha256_hex_bytes(Val p0) {
Val *l_bs = rt_box_new(p0);
g_cur_line = 2889;return ({ rt_trace_push("imx_std_authzero__hex_of", 2894); Val _tr = c_imx_std_authzero__hex_of(({ rt_trace_push("imx_std_authzero_sha256_bytes", 2889); Val _tr = c_imx_std_authzero_sha256_bytes((*l_bs)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_authzero_sha256_hex_bytes(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_sha256_hex_bytes(args[0]); }
static Fn fob_c_imx_std_authzero_sha256_hex_bytes = {wrap_c_imx_std_authzero_sha256_hex_bytes, 0, 0, 1, 1, "imx_std_authzero_sha256_hex_bytes"};
static Val c_imx_std_authzero_hmac_bytes(Val p0, Val p1) {
Val *l_key_bytes = rt_box_new(p0);
Val *l_msg_bytes = rt_box_new(p1);
Val *l_kb = rt_box_new(v_null());
Val *l_c = rt_box_new(v_null());
Val *l_ipad = rt_box_new(v_null());
Val *l_opad = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_inner = rt_box_new(v_null());
g_cur_line = 2898;l_kb = rt_box_new(rt_arr_of(0));
g_cur_line = 2899;l_c = rt_box_new(v_int(0));
g_cur_line = 2900;while (rt_truth(rt_cmp((*l_c), rt_len((*l_key_bytes)), "<"))) {
g_cur_line = 2901;rt_arrappend((*l_kb), rt_mod(rt_to_int(rt_to_num(rt_index((*l_key_bytes), (*l_c)))), v_int(256)));
g_cur_line = 2902;(*l_c) = rt_add((*l_c), v_int(1));
}
g_cur_line = 2904;if (rt_truth(rt_cmp(rt_len((*l_kb)), v_int(64), ">"))) {
g_cur_line = 2905;(*l_kb) = ({ rt_trace_push("imx_std_authzero_sha256_bytes", 2907); Val _tr = c_imx_std_authzero_sha256_bytes((*l_kb)); rt_trace_pop(); _tr; });
}
g_cur_line = 2907;while (rt_truth(rt_cmp(rt_len((*l_kb)), v_int(64), "<"))) {
g_cur_line = 2908;rt_arrappend((*l_kb), v_int(0));
}
g_cur_line = 2910;l_ipad = rt_box_new(rt_arr_of(0));
g_cur_line = 2911;l_opad = rt_box_new(rt_arr_of(0));
g_cur_line = 2912;l_i = rt_box_new(v_int(0));
g_cur_line = 2913;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_i != NULL && (*l_i).t == V_INT) {
long long _f_i = (*l_i).i;
while ((_f_i < 64LL)) {
(*l_i) = v_int(_f_i);
g_cur_line = 2914;
(*l_i) = v_int(_f_i);
rt_arrappend((*l_ipad), rt_bit_xor(rt_to_int(rt_to_num(rt_index((*l_kb), (*l_i)))), v_int(54)));
g_cur_line = 2915;
(*l_i) = v_int(_f_i);
rt_arrappend((*l_opad), rt_bit_xor(rt_to_int(rt_to_num(rt_index((*l_kb), (*l_i)))), v_int(92)));
g_cur_line = 2916;
{ long long _a = _f_i, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_i = _r; }
}
if (_fdv == 0) {
(*l_i) = v_int(_f_i);
}
}
while (rt_truth(rt_cmp((*l_i), v_int(64), "<"))) {
g_cur_line = 2914;rt_arrappend((*l_ipad), rt_bit_xor(rt_to_int(rt_to_num(rt_index((*l_kb), (*l_i)))), v_int(54)));
g_cur_line = 2915;rt_arrappend((*l_opad), rt_bit_xor(rt_to_int(rt_to_num(rt_index((*l_kb), (*l_i)))), v_int(92)));
g_cur_line = 2916;(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_cur_line = 2918;l_inner = rt_box_new(({ rt_trace_push("imx_std_authzero_sha256_bytes", 2919); Val _tr = c_imx_std_authzero_sha256_bytes(({ rt_trace_push("imx_std_authzero__cat", 2918); Val _tr = c_imx_std_authzero__cat((*l_ipad), (*l_msg_bytes)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; }));
g_cur_line = 2919;return ({ rt_trace_push("imx_std_authzero_sha256_bytes", 2922); Val _tr = c_imx_std_authzero_sha256_bytes(({ rt_trace_push("imx_std_authzero__cat", 2919); Val _tr = c_imx_std_authzero__cat((*l_opad), (*l_inner)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_authzero_hmac_bytes(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_hmac_bytes(args[0], args[1]); }
static Fn fob_c_imx_std_authzero_hmac_bytes = {wrap_c_imx_std_authzero_hmac_bytes, 0, 0, 2, 2, "imx_std_authzero_hmac_bytes"};
static Val c_imx_std_authzero_hmac_hex(Val p0, Val p1) {
Val *l_key = rt_box_new(p0);
Val *l_msg = rt_box_new(p1);
g_cur_line = 2923;return ({ rt_trace_push("imx_std_authzero__hex_of", 2926); Val _tr = c_imx_std_authzero__hex_of(({ rt_trace_push("imx_std_authzero_hmac_bytes", 2923); Val _tr = c_imx_std_authzero_hmac_bytes(({ rt_trace_push("imx_std_authzero__utf8_bytes", 2923); Val _tr = c_imx_std_authzero__utf8_bytes(rt_tostr((*l_key))); rt_trace_pop(); _tr; }), ({ rt_trace_push("imx_std_authzero__utf8_bytes", 2923); Val _tr = c_imx_std_authzero__utf8_bytes(rt_tostr((*l_msg))); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_authzero_hmac_hex(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_hmac_hex(args[0], args[1]); }
static Fn fob_c_imx_std_authzero_hmac_hex = {wrap_c_imx_std_authzero_hmac_hex, 0, 0, 2, 2, "imx_std_authzero_hmac_hex"};
static Val c_imx_std_authzero_hmac_hex_bytes(Val p0, Val p1) {
Val *l_key = rt_box_new(p0);
Val *l_msg_bytes = rt_box_new(p1);
g_cur_line = 2927;return ({ rt_trace_push("imx_std_authzero__hex_of", 2932); Val _tr = c_imx_std_authzero__hex_of(({ rt_trace_push("imx_std_authzero_hmac_bytes", 2927); Val _tr = c_imx_std_authzero_hmac_bytes((*l_key), (*l_msg_bytes)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_authzero_hmac_hex_bytes(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_hmac_hex_bytes(args[0], args[1]); }
static Fn fob_c_imx_std_authzero_hmac_hex_bytes = {wrap_c_imx_std_authzero_hmac_hex_bytes, 0, 0, 2, 2, "imx_std_authzero_hmac_hex_bytes"};
static Val c_imx_std_authzero_pbkdf2_bytes(Val p0, Val p1, Val p2) {
Val *l_pw = rt_box_new(p0);
Val *l_salt = rt_box_new(p1);
Val *l_iters = rt_box_new(p2);
Val *l_base = rt_box_new(v_null());
Val *l_u = rt_box_new(v_null());
Val *l_acc = rt_box_new(v_null());
Val *l_i0 = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_j = rt_box_new(v_null());
g_cur_line = 2933;l_base = rt_box_new(({ rt_trace_push("imx_std_authzero__cat", 2934); Val _tr = c_imx_std_authzero__cat(({ rt_trace_push("imx_std_authzero__utf8_bytes", 2933); Val _tr = c_imx_std_authzero__utf8_bytes(rt_tostr((*l_salt))); rt_trace_pop(); _tr; }), rt_arr_of(4, v_int(0), v_int(0), v_int(0), v_int(1))); rt_trace_pop(); _tr; }));
g_cur_line = 2934;l_u = rt_box_new(({ rt_trace_push("imx_std_authzero_hmac_bytes", 2935); Val _tr = c_imx_std_authzero_hmac_bytes(({ rt_trace_push("imx_std_authzero__utf8_bytes", 2934); Val _tr = c_imx_std_authzero__utf8_bytes(rt_tostr((*l_pw))); rt_trace_pop(); _tr; }), (*l_base)); rt_trace_pop(); _tr; }));
g_cur_line = 2935;l_acc = rt_box_new(rt_arr_of(0));
g_cur_line = 2936;l_i0 = rt_box_new(v_int(0));
g_cur_line = 2937;while (rt_truth(rt_cmp((*l_i0), rt_len((*l_u)), "<"))) {
g_cur_line = 2938;rt_arrappend((*l_acc), rt_to_int(rt_to_num(rt_index((*l_u), (*l_i0)))));
g_cur_line = 2939;(*l_i0) = rt_add((*l_i0), v_int(1));
}
g_cur_line = 2941;l_n = rt_box_new(rt_to_int(rt_to_num((*l_iters))));
g_cur_line = 2942;if (rt_truth(rt_cmp((*l_n), v_int(1), "<"))) {
g_cur_line = 2943;(*l_n) = v_int(1);
}
g_cur_line = 2945;l_i = rt_box_new(v_int(1));
g_cur_line = 2946;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_i != NULL && (*l_i).t == V_INT && l_n != NULL && (*l_n).t == V_INT) {
long long _f_i = (*l_i).i;
long long _f_n = (*l_n).i;
while ((_f_i < _f_n)) {
(*l_i) = v_int(_f_i);
(*l_n) = v_int(_f_n);
g_cur_line = 2947;
(*l_u) = ({ rt_trace_push("imx_std_authzero_hmac_bytes", 2948); Val _tr = c_imx_std_authzero_hmac_bytes(({ rt_trace_push("imx_std_authzero__utf8_bytes", 2947); Val _tr = c_imx_std_authzero__utf8_bytes(rt_tostr((*l_pw))); rt_trace_pop(); _tr; }), (*l_u)); rt_trace_pop(); _tr; });
g_cur_line = 2948;
l_j = rt_box_new(v_int(0));
g_cur_line = 2949;
while (1) {
if (!(rt_truth(rt_cmp((*l_j), rt_len((*l_acc)), "<")))) break;
g_cur_line = 2950;
rt_arr_set((*l_acc), (*l_j), rt_bit_xor(rt_to_int(rt_to_num(rt_index((*l_acc), (*l_j)))), rt_to_int(rt_to_num(rt_index((*l_u), (*l_j))))));
g_cur_line = 2951;
(*l_j) = rt_add((*l_j), v_int(1));
}
g_cur_line = 2953;
{ long long _a = _f_i, _b = 1LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_i = _r; }
}
if (_fdv == 0) {
(*l_i) = v_int(_f_i);
(*l_n) = v_int(_f_n);
}
}
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_cur_line = 2947;(*l_u) = ({ rt_trace_push("imx_std_authzero_hmac_bytes", 2948); Val _tr = c_imx_std_authzero_hmac_bytes(({ rt_trace_push("imx_std_authzero__utf8_bytes", 2947); Val _tr = c_imx_std_authzero__utf8_bytes(rt_tostr((*l_pw))); rt_trace_pop(); _tr; }), (*l_u)); rt_trace_pop(); _tr; });
g_cur_line = 2948;l_j = rt_box_new(v_int(0));
g_cur_line = 2949;while (rt_truth(rt_cmp((*l_j), rt_len((*l_acc)), "<"))) {
g_cur_line = 2950;rt_arr_set((*l_acc), (*l_j), rt_bit_xor(rt_to_int(rt_to_num(rt_index((*l_acc), (*l_j)))), rt_to_int(rt_to_num(rt_index((*l_u), (*l_j))))));
g_cur_line = 2951;(*l_j) = rt_add((*l_j), v_int(1));
}
g_cur_line = 2953;(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_cur_line = 2955;return (*l_acc);
return v_null();
}
static Val wrap_c_imx_std_authzero_pbkdf2_bytes(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_pbkdf2_bytes(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_authzero_pbkdf2_bytes = {wrap_c_imx_std_authzero_pbkdf2_bytes, 0, 0, 3, 3, "imx_std_authzero_pbkdf2_bytes"};
static Val c_imx_std_authzero_pbkdf2_hex(Val p0, Val p1, Val p2) {
Val *l_pw = rt_box_new(p0);
Val *l_salt = rt_box_new(p1);
Val *l_iters = rt_box_new(p2);
g_cur_line = 2959;return ({ rt_trace_push("imx_std_authzero__hex_of", 2964); Val _tr = c_imx_std_authzero__hex_of(({ rt_trace_push("imx_std_authzero_pbkdf2_bytes", 2959); Val _tr = c_imx_std_authzero_pbkdf2_bytes((*l_pw), (*l_salt), (*l_iters)); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_authzero_pbkdf2_hex(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_pbkdf2_hex(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_authzero_pbkdf2_hex = {wrap_c_imx_std_authzero_pbkdf2_hex, 0, 0, 3, 3, "imx_std_authzero_pbkdf2_hex"};
static Val c_imx_std_authzero_password_hash(Val p0) {
Val *l_pw = rt_box_new(p0);
Val *l_salt = rt_box_new(v_null());
g_cur_line = 2965;l_salt = rt_box_new(({ rt_trace_push("imx_std_authzero_rand_str", 2966); Val _tr = c_imx_std_authzero_rand_str(v_int(16)); rt_trace_pop(); _tr; }));
g_cur_line = 2966;return rt_add(rt_add(rt_add(v_str_lit("pbkdf2$1000$"), (*l_salt)), v_str_lit("$")), ({ rt_trace_push("imx_std_authzero_pbkdf2_hex", 2969); Val _tr = c_imx_std_authzero_pbkdf2_hex((*l_pw), (*l_salt), v_int(1000)); rt_trace_pop(); _tr; }));
return v_null();
}
static Val wrap_c_imx_std_authzero_password_hash(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_password_hash(args[0]); }
static Fn fob_c_imx_std_authzero_password_hash = {wrap_c_imx_std_authzero_password_hash, 0, 0, 1, 1, "imx_std_authzero_password_hash"};
static Val c_imx_std_authzero_password_check(Val p0, Val p1) {
Val *l_pw = rt_box_new(p0);
Val *l_stored = rt_box_new(p1);
Val *l_parts = rt_box_new(v_null());
Val *l_iters = rt_box_new(v_null());
Val *l_salt = rt_box_new(v_null());
Val *l_want = rt_box_new(v_null());
Val *l_got = rt_box_new(v_null());
g_cur_line = 2970;l_parts = rt_box_new(({ rt_trace_push("imx_std_authzero__split", 2971); Val _tr = c_imx_std_authzero__split(rt_tostr((*l_stored)), v_str_lit("$")); rt_trace_pop(); _tr; }));
g_cur_line = 2971;if (rt_truth(rt_cmp(rt_len((*l_parts)), v_int(4), "!="))) {
g_cur_line = 2972;return v_bool(0);
}
g_cur_line = 2974;l_iters = rt_box_new(rt_to_int(rt_to_num(rt_index((*l_parts), v_int(1)))));
g_cur_line = 2975;l_salt = rt_box_new(rt_tostr(rt_index((*l_parts), v_int(2))));
g_cur_line = 2976;l_want = rt_box_new(rt_tostr(rt_index((*l_parts), v_int(3))));
g_cur_line = 2977;l_got = rt_box_new(({ rt_trace_push("imx_std_authzero_pbkdf2_hex", 2978); Val _tr = c_imx_std_authzero_pbkdf2_hex((*l_pw), (*l_salt), (*l_iters)); rt_trace_pop(); _tr; }));
g_cur_line = 2978;return ({ rt_trace_push("imx_std_authzero_const_eq", 2983); Val _tr = c_imx_std_authzero_const_eq((*l_got), (*l_want)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_authzero_password_check(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_password_check(args[0], args[1]); }
static Fn fob_c_imx_std_authzero_password_check = {wrap_c_imx_std_authzero_password_check, 0, 0, 2, 2, "imx_std_authzero_password_check"};
static Val c_imx_std_authzero__split(Val p0, Val p1) {
Val *l_s = rt_box_new(p0);
Val *l_sep = rt_box_new(p1);
Val *l_out = rt_box_new(v_null());
Val *l_m = rt_box_new(v_null());
Val *l_start = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 2984;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 2985;l_m = rt_box_new(rt_len((*l_sep)));
g_cur_line = 2986;if (rt_truth(rt_cmp((*l_m), v_int(0), "=="))) {
g_cur_line = 2987;return (*l_out);
}
g_cur_line = 2989;l_start = rt_box_new(v_int(0));
g_cur_line = 2990;l_i = rt_box_new(v_int(0));
g_cur_line = 2991;while (rt_truth(rt_cmp((*l_i), rt_sub(rt_len((*l_s)), (*l_m)), "<="))) {
g_cur_line = 2992;if (rt_truth(rt_cmp(rt_strcut((*l_s), (*l_i), rt_add((*l_i), (*l_m))), (*l_sep), "=="))) {
g_cur_line = 2993;rt_arrappend((*l_out), rt_strcut((*l_s), (*l_start), (*l_i)));
g_cur_line = 2994;(*l_start) = rt_add((*l_i), (*l_m));
g_cur_line = 2995;(*l_i) = (*l_start);
}
else {
g_cur_line = 2997;(*l_i) = rt_add((*l_i), v_int(1));
}
}
g_cur_line = 3000;rt_arrappend((*l_out), rt_strcut((*l_s), (*l_start), rt_len((*l_s))));
g_cur_line = 3001;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_authzero__split(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__split(args[0], args[1]); }
static Fn fob_c_imx_std_authzero__split = {wrap_c_imx_std_authzero__split, 0, 0, 2, 2, "imx_std_authzero__split"};
static Val c_imx_std_authzero_const_eq(Val p0, Val p1) {
Val *l_a = rt_box_new(p0);
Val *l_b = rt_box_new(p1);
Val *l_x = rt_box_new(v_null());
Val *l_y = rt_box_new(v_null());
Val *l_diff = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 3006;l_x = rt_box_new(rt_tostr((*l_a)));
g_cur_line = 3007;l_y = rt_box_new(rt_tostr((*l_b)));
g_cur_line = 3008;if (rt_truth(rt_cmp(rt_len((*l_x)), rt_len((*l_y)), "!="))) {
g_cur_line = 3009;return v_bool(0);
}
g_cur_line = 3011;l_diff = rt_box_new(v_int(0));
g_cur_line = 3012;l_i = rt_box_new(v_int(0));
g_cur_line = 3013;while (rt_truth(rt_cmp((*l_i), rt_len((*l_x)), "<"))) {
g_cur_line = 3014;(*l_diff) = ({ Val _bo109 = (*l_diff); Val _bo110 = ({ Val _bo107 = ({ Val _ib161[1] = {rt_index((*l_x), (*l_i))}; rt_builtin_call("ord", _ib161, 1); }); Val _bo108 = ({ Val _ib162[1] = {rt_index((*l_y), (*l_i))}; rt_builtin_call("ord", _ib162, 1); }); rt_bit_xor(_bo107, _bo108); }); rt_bit_or(_bo109, _bo110); });
g_cur_line = 3015;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 3017;return rt_cmp((*l_diff), v_int(0), "==");
return v_null();
}
static Val wrap_c_imx_std_authzero_const_eq(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_const_eq(args[0], args[1]); }
static Fn fob_c_imx_std_authzero_const_eq = {wrap_c_imx_std_authzero_const_eq, 0, 0, 2, 2, "imx_std_authzero_const_eq"};
static Val c_imx_std_authzero_rand_str(Val p0) {
Val *l_n = rt_box_new(p0);
Val *l_k = rt_box_new(v_null());
Val *l_out = rt_box_new(v_null());
g_cur_line = 3021;l_k = rt_box_new(rt_to_int(rt_to_num((*l_n))));
g_cur_line = 3022;if (rt_truth(rt_cmp((*l_k), v_int(0), "<="))) {
g_cur_line = 3023;(*l_k) = v_int(16);
}
g_cur_line = 3025;l_out = rt_box_new(v_str_lit(""));
g_cur_line = 3026;while (rt_truth(rt_cmp(rt_len((*l_out)), (*l_k), "<"))) {
g_cur_line = 3027;(*l_out) = ({ Val _bo111 = (*l_out); Val _bo112 = rt_randstr(v_int(8)); rt_add(_bo111, _bo112); });
}
g_cur_line = 3029;return rt_strcut((*l_out), v_int(0), (*l_k));
return v_null();
}
static Val wrap_c_imx_std_authzero_rand_str(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_rand_str(args[0]); }
static Fn fob_c_imx_std_authzero_rand_str = {wrap_c_imx_std_authzero_rand_str, 0, 0, 1, 1, "imx_std_authzero_rand_str"};
static Val c_imx_std_authzero_rand_hex(Val p0) {
Val *l_n = rt_box_new(p0);
Val *l_k = rt_box_new(v_null());
g_cur_line = 3033;l_k = rt_box_new(rt_to_int(rt_to_num((*l_n))));
g_cur_line = 3034;if (rt_truth(rt_cmp((*l_k), v_int(0), "<="))) {
g_cur_line = 3035;(*l_k) = v_int(16);
}
g_cur_line = 3037;return rt_strcut(({ rt_trace_push("imx_std_authzero_sha256_hex", 3037); Val _tr = c_imx_std_authzero_sha256_hex(({ Val _bo117 = ({ Val _bo115 = ({ Val _bo113 = rt_add(({ rt_trace_push("imx_std_authzero_rand_str", 3037); Val _tr = c_imx_std_authzero_rand_str(v_int(16)); rt_trace_pop(); _tr; }), v_str_lit("-")); Val _bo114 = rt_tostr(rt_randi(v_int(1), v_int(1000000))); rt_add(_bo113, _bo114); }); Val _bo116 = v_str_lit("-"); rt_add(_bo115, _bo116); }); Val _bo118 = rt_tostr(rt_clock()); rt_add(_bo117, _bo118); })); rt_trace_pop(); _tr; }), v_int(0), (*l_k));
return v_null();
}
static Val wrap_c_imx_std_authzero_rand_hex(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_rand_hex(args[0]); }
static Fn fob_c_imx_std_authzero_rand_hex = {wrap_c_imx_std_authzero_rand_hex, 0, 0, 1, 1, "imx_std_authzero_rand_hex"};
static Val c_imx_std_authzero_rand_secret(Val p0) {
Val *l_n = rt_box_new(p0);
g_cur_line = 3041;return ({ rt_trace_push("imx_std_authzero_rand_hex", 3046); Val _tr = c_imx_std_authzero_rand_hex((*l_n)); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_authzero_rand_secret(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_rand_secret(args[0]); }
static Fn fob_c_imx_std_authzero_rand_secret = {wrap_c_imx_std_authzero_rand_secret, 0, 0, 1, 1, "imx_std_authzero_rand_secret"};
static Val c_imx_std_authzero_b64url_encode_bytes(Val p0) {
Val *l_bs = rt_box_new(p0);
Val *l_out = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
Val *l_b0 = rt_box_new(v_null());
Val *l_b1 = rt_box_new(v_null());
Val *l_b2 = rt_box_new(v_null());
Val *l_triple = rt_box_new(v_null());
g_cur_line = 3047;l_out = rt_box_new(v_str_lit(""));
g_cur_line = 3048;l_i = rt_box_new(v_int(0));
g_cur_line = 3049;l_n = rt_box_new(rt_len((*l_bs)));
g_cur_line = 3050;/* 5.18 整数快循环（带 if） */
{
int _fdv = 0;
if (l_i != NULL && (*l_i).t == V_INT && l_n != NULL && (*l_n).t == V_INT) {
long long _f_i = (*l_i).i;
long long _f_n = (*l_n).i;
while ((_f_i < _f_n)) {
(*l_i) = v_int(_f_i);
(*l_n) = v_int(_f_n);
g_cur_line = 3051;
(*l_i) = v_int(_f_i);
l_b0 = rt_box_new(rt_to_int(rt_to_num(rt_index((*l_bs), (*l_i)))));
g_cur_line = 3052;
l_b1 = rt_box_new(v_int(0));
g_cur_line = 3053;
l_b2 = rt_box_new(v_int(0));
g_cur_line = 3054;
if (({ long long _ra = (_f_i), _rb = (1LL); unsigned long long _rw = (unsigned long long)_ra + (unsigned long long)_rb; long long _rr = (long long)_rw; if (((_ra ^ _rr) & (_rb ^ _rr)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _rr; }) < _f_n) {
g_cur_line = 3055;
(*l_i) = v_int(_f_i);
(*l_b1) = rt_to_int(rt_to_num(rt_index((*l_bs), rt_add((*l_i), v_int(1)))));
}
g_cur_line = 3057;
if (({ long long _ra = (_f_i), _rb = (2LL); unsigned long long _rw = (unsigned long long)_ra + (unsigned long long)_rb; long long _rr = (long long)_rw; if (((_ra ^ _rr) & (_rb ^ _rr)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _rr; }) < _f_n) {
g_cur_line = 3058;
(*l_i) = v_int(_f_i);
(*l_b2) = rt_to_int(rt_to_num(rt_index((*l_bs), rt_add((*l_i), v_int(2)))));
}
g_cur_line = 3060;
l_triple = rt_box_new(rt_add(rt_add(rt_mul((*l_b0), v_int(65536)), rt_mul((*l_b1), v_int(256))), (*l_b2)));
g_cur_line = 3061;
(*l_out) = rt_add((*l_out), rt_strcut(g_imx_std_authzero_B64, rt_mod(rt_idiv((*l_triple), v_int(262144)), v_int(64)), rt_add(rt_mod(rt_idiv((*l_triple), v_int(262144)), v_int(64)), v_int(1))));
g_cur_line = 3062;
(*l_out) = rt_add((*l_out), rt_strcut(g_imx_std_authzero_B64, rt_mod(rt_idiv((*l_triple), v_int(4096)), v_int(64)), rt_add(rt_mod(rt_idiv((*l_triple), v_int(4096)), v_int(64)), v_int(1))));
g_cur_line = 3063;
if (({ long long _ra = (_f_i), _rb = (1LL); unsigned long long _rw = (unsigned long long)_ra + (unsigned long long)_rb; long long _rr = (long long)_rw; if (((_ra ^ _rr) & (_rb ^ _rr)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _rr; }) < _f_n) {
g_cur_line = 3064;
(*l_out) = rt_add((*l_out), rt_strcut(g_imx_std_authzero_B64, rt_mod(rt_idiv((*l_triple), v_int(64)), v_int(64)), rt_add(rt_mod(rt_idiv((*l_triple), v_int(64)), v_int(64)), v_int(1))));
}
g_cur_line = 3066;
if (({ long long _ra = (_f_i), _rb = (2LL); unsigned long long _rw = (unsigned long long)_ra + (unsigned long long)_rb; long long _rr = (long long)_rw; if (((_ra ^ _rr) & (_rb ^ _rr)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _rr; }) < _f_n) {
g_cur_line = 3067;
(*l_out) = rt_add((*l_out), rt_strcut(g_imx_std_authzero_B64, rt_mod((*l_triple), v_int(64)), rt_add(rt_mod((*l_triple), v_int(64)), v_int(1))));
}
g_cur_line = 3069;
{ long long _a = _f_i, _b = 3LL; unsigned long long _w = (unsigned long long)_a + (unsigned long long)_b; long long _r = (long long)_w; if (((_a ^ _r) & (_b ^ _r)) < 0) rt_abort("整数溢出：超出 64 位有符号整数范围（加法）"); _f_i = _r; }
}
if (_fdv == 0) {
(*l_i) = v_int(_f_i);
(*l_n) = v_int(_f_n);
}
}
while (rt_truth(rt_cmp((*l_i), (*l_n), "<"))) {
g_cur_line = 3051;l_b0 = rt_box_new(rt_to_int(rt_to_num(rt_index((*l_bs), (*l_i)))));
g_cur_line = 3052;l_b1 = rt_box_new(v_int(0));
g_cur_line = 3053;l_b2 = rt_box_new(v_int(0));
g_cur_line = 3054;if (rt_truth(rt_cmp(rt_add((*l_i), v_int(1)), (*l_n), "<"))) {
g_cur_line = 3055;(*l_b1) = rt_to_int(rt_to_num(rt_index((*l_bs), rt_add((*l_i), v_int(1)))));
}
g_cur_line = 3057;if (rt_truth(rt_cmp(rt_add((*l_i), v_int(2)), (*l_n), "<"))) {
g_cur_line = 3058;(*l_b2) = rt_to_int(rt_to_num(rt_index((*l_bs), rt_add((*l_i), v_int(2)))));
}
g_cur_line = 3060;l_triple = rt_box_new(rt_add(rt_add(rt_mul((*l_b0), v_int(65536)), rt_mul((*l_b1), v_int(256))), (*l_b2)));
g_cur_line = 3061;(*l_out) = rt_add((*l_out), rt_strcut(g_imx_std_authzero_B64, rt_mod(rt_idiv((*l_triple), v_int(262144)), v_int(64)), rt_add(rt_mod(rt_idiv((*l_triple), v_int(262144)), v_int(64)), v_int(1))));
g_cur_line = 3062;(*l_out) = rt_add((*l_out), rt_strcut(g_imx_std_authzero_B64, rt_mod(rt_idiv((*l_triple), v_int(4096)), v_int(64)), rt_add(rt_mod(rt_idiv((*l_triple), v_int(4096)), v_int(64)), v_int(1))));
g_cur_line = 3063;if (rt_truth(rt_cmp(rt_add((*l_i), v_int(1)), (*l_n), "<"))) {
g_cur_line = 3064;(*l_out) = rt_add((*l_out), rt_strcut(g_imx_std_authzero_B64, rt_mod(rt_idiv((*l_triple), v_int(64)), v_int(64)), rt_add(rt_mod(rt_idiv((*l_triple), v_int(64)), v_int(64)), v_int(1))));
}
g_cur_line = 3066;if (rt_truth(rt_cmp(rt_add((*l_i), v_int(2)), (*l_n), "<"))) {
g_cur_line = 3067;(*l_out) = rt_add((*l_out), rt_strcut(g_imx_std_authzero_B64, rt_mod((*l_triple), v_int(64)), rt_add(rt_mod((*l_triple), v_int(64)), v_int(1))));
}
g_cur_line = 3069;(*l_i) = rt_add((*l_i), v_int(3));
}
}
g_cur_line = 3071;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_authzero_b64url_encode_bytes(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_b64url_encode_bytes(args[0]); }
static Fn fob_c_imx_std_authzero_b64url_encode_bytes = {wrap_c_imx_std_authzero_b64url_encode_bytes, 0, 0, 1, 1, "imx_std_authzero_b64url_encode_bytes"};
static Val c_imx_std_authzero_b64url_encode(Val p0) {
Val *l_s = rt_box_new(p0);
g_cur_line = 3075;return ({ rt_trace_push("imx_std_authzero_b64url_encode_bytes", 3078); Val _tr = c_imx_std_authzero_b64url_encode_bytes(({ rt_trace_push("imx_std_authzero__utf8_bytes", 3075); Val _tr = c_imx_std_authzero__utf8_bytes(rt_tostr((*l_s))); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_authzero_b64url_encode(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_b64url_encode(args[0]); }
static Fn fob_c_imx_std_authzero_b64url_encode = {wrap_c_imx_std_authzero_b64url_encode, 0, 0, 1, 1, "imx_std_authzero_b64url_encode"};
static Val c_imx_std_authzero__b64v(Val p0) {
Val *l_ch = rt_box_new(p0);
Val *l_c = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
g_cur_line = 3079;l_c = rt_box_new(({ Val _ib163[1] = {(*l_ch)}; rt_builtin_call("ord", _ib163, 1); }));
g_cur_line = 3080;l_i = rt_box_new(v_int(0));
g_cur_line = 3081;while (rt_truth(rt_cmp((*l_i), v_int(64), "<"))) {
g_cur_line = 3082;if (rt_truth(({ Val _bo119 = ({ Val _ib164[1] = {rt_strcut(g_imx_std_authzero_B64, (*l_i), rt_add((*l_i), v_int(1)))}; rt_builtin_call("ord", _ib164, 1); }); Val _bo120 = (*l_c); rt_cmp(_bo119, _bo120, "=="); }))) {
g_cur_line = 3083;return (*l_i);
}
g_cur_line = 3085;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 3087;return v_int(0);
return v_null();
}
static Val wrap_c_imx_std_authzero__b64v(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__b64v(args[0]); }
static Fn fob_c_imx_std_authzero__b64v = {wrap_c_imx_std_authzero__b64v, 0, 0, 1, 1, "imx_std_authzero__b64v"};
static Val c_imx_std_authzero_b64url_decode_bytes(Val p0) {
Val *l_s = rt_box_new(p0);
Val *l_t = rt_box_new(v_null());
Val *l_out = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
Val *l_c0 = rt_box_new(v_null());
Val *l_c1 = rt_box_new(v_null());
Val *l_c2 = rt_box_new(v_null());
Val *l_c3 = rt_box_new(v_null());
Val *l_has2 = rt_box_new(v_null());
Val *l_has3 = rt_box_new(v_null());
Val *l_triple = rt_box_new(v_null());
g_cur_line = 3091;l_t = rt_box_new(rt_tostr((*l_s)));
g_cur_line = 3092;l_out = rt_box_new(rt_arr_of(0));
g_cur_line = 3093;l_i = rt_box_new(v_int(0));
g_cur_line = 3094;l_n = rt_box_new(rt_len((*l_t)));
g_cur_line = 3095;while (rt_truth(rt_cmp(rt_add((*l_i), v_int(1)), (*l_n), "<"))) {
g_cur_line = 3096;l_c0 = rt_box_new(({ rt_trace_push("imx_std_authzero__b64v", 3097); Val _tr = c_imx_std_authzero__b64v(rt_strcut((*l_t), (*l_i), rt_add((*l_i), v_int(1)))); rt_trace_pop(); _tr; }));
g_cur_line = 3097;l_c1 = rt_box_new(({ rt_trace_push("imx_std_authzero__b64v", 3098); Val _tr = c_imx_std_authzero__b64v(rt_strcut((*l_t), rt_add((*l_i), v_int(1)), rt_add((*l_i), v_int(2)))); rt_trace_pop(); _tr; }));
g_cur_line = 3098;l_c2 = rt_box_new(v_int(0));
g_cur_line = 3099;l_c3 = rt_box_new(v_int(0));
g_cur_line = 3100;l_has2 = rt_box_new(v_bool(0));
g_cur_line = 3101;l_has3 = rt_box_new(v_bool(0));
g_cur_line = 3102;if (rt_truth(rt_cmp(rt_add((*l_i), v_int(2)), (*l_n), "<"))) {
g_cur_line = 3103;(*l_c2) = ({ rt_trace_push("imx_std_authzero__b64v", 3104); Val _tr = c_imx_std_authzero__b64v(rt_strcut((*l_t), rt_add((*l_i), v_int(2)), rt_add((*l_i), v_int(3)))); rt_trace_pop(); _tr; });
g_cur_line = 3104;(*l_has2) = v_bool(1);
}
g_cur_line = 3106;if (rt_truth(rt_cmp(rt_add((*l_i), v_int(3)), (*l_n), "<"))) {
g_cur_line = 3107;(*l_c3) = ({ rt_trace_push("imx_std_authzero__b64v", 3108); Val _tr = c_imx_std_authzero__b64v(rt_strcut((*l_t), rt_add((*l_i), v_int(3)), rt_add((*l_i), v_int(4)))); rt_trace_pop(); _tr; });
g_cur_line = 3108;(*l_has3) = v_bool(1);
}
g_cur_line = 3110;l_triple = rt_box_new(rt_add(rt_add(rt_add(rt_mul((*l_c0), v_int(262144)), rt_mul((*l_c1), v_int(4096))), rt_mul((*l_c2), v_int(64))), (*l_c3)));
g_cur_line = 3111;rt_arrappend((*l_out), rt_mod(rt_idiv((*l_triple), v_int(65536)), v_int(256)));
g_cur_line = 3112;if (rt_truth((*l_has2))) {
g_cur_line = 3113;rt_arrappend((*l_out), rt_mod(rt_idiv((*l_triple), v_int(256)), v_int(256)));
}
g_cur_line = 3115;if (rt_truth((*l_has3))) {
g_cur_line = 3116;rt_arrappend((*l_out), rt_mod((*l_triple), v_int(256)));
}
g_cur_line = 3118;(*l_i) = rt_add((*l_i), v_int(4));
}
g_cur_line = 3120;return (*l_out);
return v_null();
}
static Val wrap_c_imx_std_authzero_b64url_decode_bytes(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_b64url_decode_bytes(args[0]); }
static Fn fob_c_imx_std_authzero_b64url_decode_bytes = {wrap_c_imx_std_authzero_b64url_decode_bytes, 0, 0, 1, 1, "imx_std_authzero_b64url_decode_bytes"};
static Val c_imx_std_authzero_b64url_decode(Val p0) {
Val *l_s = rt_box_new(p0);
g_cur_line = 3124;return ({ rt_trace_push("imx_std_authzero__utf8_str", 3129); Val _tr = c_imx_std_authzero__utf8_str(({ rt_trace_push("imx_std_authzero_b64url_decode_bytes", 3124); Val _tr = c_imx_std_authzero_b64url_decode_bytes(rt_tostr((*l_s))); rt_trace_pop(); _tr; })); rt_trace_pop(); _tr; });
return v_null();
}
static Val wrap_c_imx_std_authzero_b64url_decode(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_b64url_decode(args[0]); }
static Fn fob_c_imx_std_authzero_b64url_decode = {wrap_c_imx_std_authzero_b64url_decode, 0, 0, 1, 1, "imx_std_authzero_b64url_decode"};
static Val c_imx_std_authzero__unix_now() {
g_cur_line = 3130;return rt_to_int(rt_to_num(({ Val _ib165[5] = {g_imx_std_authzero_MIME_LIB, v_str_lit("time"), rt_arr_of(1, v_int(0)), v_str_lit("int64"), rt_arr_of(1, v_str_lit("int64"))}; rt_builtin_call("ffi_call", _ib165, 5); })));
return v_null();
}
static Val wrap_c_imx_std_authzero__unix_now(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero__unix_now(); }
static Fn fob_c_imx_std_authzero__unix_now = {wrap_c_imx_std_authzero__unix_now, 0, 0, 0, 0, "imx_std_authzero__unix_now"};
static Val c_imx_std_authzero_token_sign(Val p0, Val p1, Val p2) {
Val *l_payload = rt_box_new(p0);
Val *l_secret = rt_box_new(p1);
Val *l_ttl = rt_box_new(p2);
Val *l_p = rt_box_new(v_null());
Val *l_ks = rt_box_new(v_null());
Val *l_ki = rt_box_new(v_null());
Val *l_exp = rt_box_new(v_null());
Val *l_body = rt_box_new(v_null());
Val *l_sig = rt_box_new(v_null());
g_cur_line = 3135;l_p = rt_box_new(rt_dict_of(0));
g_cur_line = 3136;if (rt_truth(rt_cmp((*l_payload), v_null(), "!="))) {
g_cur_line = 3137;l_ks = rt_box_new(rt_method((*l_payload), "keys", 0, 0));
g_cur_line = 3138;l_ki = rt_box_new(v_int(0));
g_cur_line = 3139;while (rt_truth(rt_cmp((*l_ki), rt_len((*l_ks)), "<"))) {
g_cur_line = 3140;rt_arr_set((*l_p), rt_tostr(rt_index((*l_ks), (*l_ki))), rt_index((*l_payload), rt_index((*l_ks), (*l_ki))));
g_cur_line = 3141;(*l_ki) = rt_add((*l_ki), v_int(1));
}
}
g_cur_line = 3144;rt_arr_set((*l_p), v_str_lit("iat"), ({ rt_trace_push("imx_std_authzero__unix_now", 3145); Val _tr = c_imx_std_authzero__unix_now(); rt_trace_pop(); _tr; }));
g_cur_line = 3145;l_exp = rt_box_new(rt_to_int(rt_to_num((*l_ttl))));
g_cur_line = 3146;if (rt_truth(rt_cmp((*l_exp), v_int(0), ">"))) {
g_cur_line = 3147;rt_arr_set((*l_p), v_str_lit("exp"), rt_add(({ rt_trace_push("imx_std_authzero__unix_now", 3147); Val _tr = c_imx_std_authzero__unix_now(); rt_trace_pop(); _tr; }), (*l_exp)));
}
g_cur_line = 3149;l_body = rt_box_new(({ rt_trace_push("imx_std_authzero_b64url_encode", 3150); Val _tr = c_imx_std_authzero_b64url_encode(({ Val _ia166[1] = {(*l_p)}; rt_method(g_json, "stringify", _ia166, 1); })); rt_trace_pop(); _tr; }));
g_cur_line = 3150;l_sig = rt_box_new(({ rt_trace_push("imx_std_authzero_hmac_hex", 3151); Val _tr = c_imx_std_authzero_hmac_hex(rt_tostr((*l_secret)), (*l_body)); rt_trace_pop(); _tr; }));
g_cur_line = 3151;return rt_add(rt_add((*l_body), v_str_lit(".")), (*l_sig));
return v_null();
}
static Val wrap_c_imx_std_authzero_token_sign(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_token_sign(args[0], args[1], args[2]); }
static Fn fob_c_imx_std_authzero_token_sign = {wrap_c_imx_std_authzero_token_sign, 0, 0, 3, 3, "imx_std_authzero_token_sign"};
static Val c_imx_std_authzero_token_verify(Val p0, Val p1) {
Val *l_token = rt_box_new(p0);
Val *l_secret = rt_box_new(p1);
Val *l_t = rt_box_new(v_null());
Val *l_dot = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_body = rt_box_new(v_null());
Val *l_sig = rt_box_new(v_null());
Val *l_want = rt_box_new(v_null());
Val *l_p = rt_box_new(v_null());
Val *l_e = rt_box_new(v_null());
g_cur_line = 3156;l_t = rt_box_new(rt_tostr((*l_token)));
g_cur_line = 3157;l_dot = rt_box_new(rt_neg(v_int(1)));
g_cur_line = 3158;l_i = rt_box_new(rt_sub(rt_len((*l_t)), v_int(1)));
g_cur_line = 3159;while (rt_truth(rt_cmp((*l_i), v_int(0), ">="))) {
g_cur_line = 3160;if (rt_truth(rt_cmp(rt_strcut((*l_t), (*l_i), rt_add((*l_i), v_int(1))), v_str_lit("."), "=="))) {
g_cur_line = 3161;(*l_dot) = (*l_i);
g_cur_line = 3162;break;
}
g_cur_line = 3164;(*l_i) = rt_sub((*l_i), v_int(1));
}
g_cur_line = 3166;if (rt_truth(rt_cmp((*l_dot), v_int(0), "<="))) {
g_cur_line = 3167;return v_null();
}
g_cur_line = 3169;l_body = rt_box_new(rt_strcut((*l_t), v_int(0), (*l_dot)));
g_cur_line = 3170;l_sig = rt_box_new(rt_strcut((*l_t), rt_add((*l_dot), v_int(1)), rt_len((*l_t))));
g_cur_line = 3171;l_want = rt_box_new(({ rt_trace_push("imx_std_authzero_hmac_hex", 3172); Val _tr = c_imx_std_authzero_hmac_hex(rt_tostr((*l_secret)), (*l_body)); rt_trace_pop(); _tr; }));
g_cur_line = 3172;if (rt_truth(rt_not(({ rt_trace_push("imx_std_authzero_const_eq", 3173); Val _tr = c_imx_std_authzero_const_eq((*l_sig), (*l_want)); rt_trace_pop(); _tr; })))) {
g_cur_line = 3173;return v_null();
}
g_cur_line = 3175;l_p = rt_box_new(v_null());
g_cur_line = 3176;if (setjmp(g_jmp_stack[g_jmp_n]) == 0) {
g_jmp_n++;
g_cur_line = 3177;(*l_p) = ({ Val _ia167[1] = {({ rt_trace_push("imx_std_authzero_b64url_decode", 3177); Val _tr = c_imx_std_authzero_b64url_decode((*l_body)); rt_trace_pop(); _tr; })}; rt_method(g_json, "parse", _ia167, 1); });
g_jmp_n--;
} else {
g_jmp_n--;
{
l_e = rt_box_new(rt_err_obj());
g_cur_line = 3179;return v_null();
}
}
g_cur_line = 3181;if (rt_truth(rt_cmp((*l_p), v_null(), "=="))) {
g_cur_line = 3182;return v_null();
}
g_cur_line = 3184;if (rt_truth(({ Val _ia168[2] = {(*l_p), v_str_lit("exp")}; rt_method(g_json, "has", _ia168, 2); }))) {
g_cur_line = 3185;if (rt_truth(rt_cmp(({ rt_trace_push("imx_std_authzero__unix_now", 3185); Val _tr = c_imx_std_authzero__unix_now(); rt_trace_pop(); _tr; }), rt_to_int(rt_to_num(rt_index((*l_p), v_str_lit("exp")))), ">"))) {
g_cur_line = 3186;return v_null();
}
}
g_cur_line = 3189;return (*l_p);
return v_null();
}
static Val wrap_c_imx_std_authzero_token_verify(void *env, Val *args) {
    (void)env;
    return c_imx_std_authzero_token_verify(args[0], args[1]); }
static Fn fob_c_imx_std_authzero_token_verify = {wrap_c_imx_std_authzero_token_verify, 0, 0, 2, 2, "imx_std_authzero_token_verify"};
static Val c_env_str(Val p0, Val p1) {
Val *l_name = rt_box_new(p0);
Val *l_dflt = rt_box_new(p1);
Val *l_v = rt_box_new(v_null());
Val *l_s = rt_box_new(v_null());
g_cur_line = 3240;l_v = rt_box_new(({ Val _ib169[1] = {rt_tostr((*l_name))}; rt_builtin_call("getenv", _ib169, 1); }));
g_cur_line = 3241;if (rt_truth(rt_cmp((*l_v), v_null(), "=="))) {
g_cur_line = 3242;return rt_tostr((*l_dflt));
}
g_cur_line = 3244;l_s = rt_box_new(rt_trim(rt_tostr((*l_v))));
g_cur_line = 3245;if (rt_truth(rt_cmp(rt_len((*l_s)), v_int(0), "=="))) {
g_cur_line = 3246;return rt_tostr((*l_dflt));
}
g_cur_line = 3248;return (*l_s);
return v_null();
}
static Val wrap_c_env_str(void *env, Val *args) {
    (void)env;
    return c_env_str(args[0], args[1]); }
static Fn fob_c_env_str = {wrap_c_env_str, 0, 0, 2, 2, "env_str"};
static Val c_env_num(Val p0, Val p1) {
Val *l_name = rt_box_new(p0);
Val *l_dflt = rt_box_new(p1);
Val *l_v = rt_box_new(v_null());
Val *l_s = rt_box_new(v_null());
Val *l_ok = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_ch = rt_box_new(v_null());
g_cur_line = 3252;l_v = rt_box_new(({ Val _ib170[1] = {rt_tostr((*l_name))}; rt_builtin_call("getenv", _ib170, 1); }));
g_cur_line = 3253;if (rt_truth(rt_cmp((*l_v), v_null(), "=="))) {
g_cur_line = 3254;return rt_to_int(rt_to_num((*l_dflt)));
}
g_cur_line = 3256;l_s = rt_box_new(rt_trim(rt_tostr((*l_v))));
g_cur_line = 3257;if (rt_truth(rt_cmp(rt_len((*l_s)), v_int(0), "=="))) {
g_cur_line = 3258;return rt_to_int(rt_to_num((*l_dflt)));
}
g_cur_line = 3260;l_ok = rt_box_new(v_bool(1));
g_cur_line = 3261;l_i = rt_box_new(v_int(0));
g_cur_line = 3262;while (rt_truth(rt_cmp((*l_i), rt_len((*l_s)), "<"))) {
g_cur_line = 3263;l_ch = rt_box_new(({ Val _ib171[1] = {rt_strcut((*l_s), (*l_i), rt_add((*l_i), v_int(1)))}; rt_builtin_call("ord", _ib171, 1); }));
g_cur_line = 3264;if (rt_truth(({ Val _or81 = (rt_cmp((*l_ch), v_int(48), "<")); rt_truth(_or81) ? _or81 : (rt_cmp((*l_ch), v_int(57), ">")); }))) {
g_cur_line = 3265;(*l_ok) = v_bool(0);
}
g_cur_line = 3267;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 3269;if (rt_truth(rt_not((*l_ok)))) {
g_cur_line = 3270;return rt_to_int(rt_to_num((*l_dflt)));
}
g_cur_line = 3272;return rt_to_int(rt_to_num((*l_s)));
return v_null();
}
static Val wrap_c_env_num(void *env, Val *args) {
    (void)env;
    return c_env_num(args[0], args[1]); }
static Fn fob_c_env_num = {wrap_c_env_num, 0, 0, 2, 2, "env_num"};
static Val c_current_uid(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_tk = rt_box_new(v_null());
Val *l_p = rt_box_new(v_null());
g_cur_line = 3298;l_tk = rt_box_new(({ Val _ia174[1] = {(*l_req)}; rt_method(g_web, "bearer", _ia174, 1); }));
g_cur_line = 3299;if (rt_truth(rt_cmp(rt_len((*l_tk)), v_int(0), "=="))) {
g_cur_line = 3300;return v_int(0);
}
g_cur_line = 3302;l_p = rt_box_new(({ Val _ia175[2] = {(*l_tk), g_SECRET}; rt_method(g_az, "token_verify", _ia175, 2); }));
g_cur_line = 3303;if (rt_truth(rt_cmp((*l_p), v_null(), "=="))) {
g_cur_line = 3304;return v_int(0);
}
g_cur_line = 3306;return rt_to_int(rt_to_num(rt_index((*l_p), v_str_lit("uid"))));
return v_null();
}
static Val wrap_c_current_uid(void *env, Val *args) {
    (void)env;
    return c_current_uid(args[0]); }
static Fn fob_c_current_uid = {wrap_c_current_uid, 0, 0, 1, 1, "current_uid"};
static Val c_need_login(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_uid = rt_box_new(v_null());
g_cur_line = 3310;l_uid = rt_box_new(({ rt_trace_push("current_uid", 3311); Val _tr = c_current_uid((*l_req)); rt_trace_pop(); _tr; }));
g_cur_line = 3311;if (rt_truth(rt_cmp((*l_uid), v_int(0), "=="))) {
g_cur_line = 3312;return ({ Val _ia176[4] = {v_int(401), v_str_lit("unauthorized"), v_str_lit("请先登录：Authorization: Bearer <token>"), (*l_req)}; rt_method(g_web, "error", _ia176, 4); });
}
g_cur_line = 3314;return v_null();
return v_null();
}
static Val wrap_c_need_login(void *env, Val *args) {
    (void)env;
    return c_need_login(args[0]); }
static Fn fob_c_need_login = {wrap_c_need_login, 0, 0, 1, 1, "need_login"};
static Val c__user_by_name(Val p0) {
Val *l_name = rt_box_new(p0);
Val *l_hits = rt_box_new(v_null());
g_cur_line = 3318;l_hits = rt_box_new(({ Val _ia177[3] = {g_DB, v_str_lit("users"), rt_dict_of(1, v_str_lit("username"), rt_tostr((*l_name)))}; rt_method(g_db0, "find", _ia177, 3); }));
g_cur_line = 3319;if (rt_truth(rt_cmp(rt_len((*l_hits)), v_int(0), "=="))) {
g_cur_line = 3320;return v_null();
}
g_cur_line = 3322;return rt_index((*l_hits), v_int(0));
return v_null();
}
static Val wrap_c__user_by_name(void *env, Val *args) {
    (void)env;
    return c__user_by_name(args[0]); }
static Fn fob_c__user_by_name = {wrap_c__user_by_name, 0, 0, 1, 1, "_user_by_name"};
static Val c_h_register(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_b = rt_box_new(v_null());
Val *l_name = rt_box_new(v_null());
Val *l_pw = rt_box_new(v_null());
Val *l_row = rt_box_new(v_null());
g_cur_line = 3328;l_b = rt_box_new(({ Val _ia178[1] = {(*l_req)}; rt_method(g_web, "json_body", _ia178, 1); }));
g_cur_line = 3329;if (rt_truth(rt_cmp((*l_b), v_null(), "=="))) {
g_cur_line = 3330;return ({ Val _ia179[4] = {v_int(400), v_str_lit("bad_json"), v_str_lit("请求体必须是 JSON"), (*l_req)}; rt_method(g_web, "error", _ia179, 4); });
}
g_cur_line = 3332;l_name = rt_box_new(rt_trim(rt_tostr(({ Val _ia180[3] = {(*l_b), v_str_lit("username"), v_str_lit("")}; rt_method(g_json, "get", _ia180, 3); }))));
g_cur_line = 3333;l_pw = rt_box_new(rt_tostr(({ Val _ia181[3] = {(*l_b), v_str_lit("password"), v_str_lit("")}; rt_method(g_json, "get", _ia181, 3); })));
g_cur_line = 3334;if (rt_truth(rt_cmp(rt_len((*l_name)), v_int(3), "<"))) {
g_cur_line = 3335;return ({ Val _ia182[4] = {v_int(422), v_str_lit("weak_username"), v_str_lit("用户名至少 3 个字符"), (*l_req)}; rt_method(g_web, "error", _ia182, 4); });
}
g_cur_line = 3337;if (rt_truth(rt_cmp(rt_len((*l_pw)), v_int(6), "<"))) {
g_cur_line = 3338;return ({ Val _ia183[4] = {v_int(422), v_str_lit("weak_password"), v_str_lit("口令至少 6 位"), (*l_req)}; rt_method(g_web, "error", _ia183, 4); });
}
g_cur_line = 3340;if (rt_truth(rt_cmp(({ rt_trace_push("_user_by_name", 3340); Val _tr = c__user_by_name((*l_name)); rt_trace_pop(); _tr; }), v_null(), "!="))) {
g_cur_line = 3341;return ({ Val _ia184[4] = {v_int(409), v_str_lit("user_exists"), rt_add(v_str_lit("用户名已被占用："), (*l_name)), (*l_req)}; rt_method(g_web, "error", _ia184, 4); });
}
g_cur_line = 3343;l_row = rt_box_new(({ Val _ia186[3] = {g_DB, v_str_lit("users"), rt_dict_of(3, v_str_lit("username"), (*l_name), v_str_lit("pw"), ({ Val _ia185[1] = {(*l_pw)}; rt_method(g_az, "password_hash", _ia185, 1); }), v_str_lit("role"), v_str_lit("user"))}; rt_method(g_db0, "insert", _ia186, 3); }));
g_cur_line = 3344;return ({ Val _ia187[2] = {v_int(201), rt_dict_of(2, v_str_lit("id"), rt_index((*l_row), v_str_lit("id")), v_str_lit("username"), (*l_name))}; rt_method(g_web, "json_resp", _ia187, 2); });
return v_null();
}
static Val wrap_c_h_register(void *env, Val *args) {
    (void)env;
    return c_h_register(args[0]); }
static Fn fob_c_h_register = {wrap_c_h_register, 0, 0, 1, 1, "h_register"};
static Val c_h_login(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_b = rt_box_new(v_null());
Val *l_name = rt_box_new(v_null());
Val *l_pw = rt_box_new(v_null());
Val *l_u = rt_box_new(v_null());
Val *l_ttl = rt_box_new(v_null());
Val *l_tk = rt_box_new(v_null());
Val *l_r = rt_box_new(v_null());
g_cur_line = 3348;l_b = rt_box_new(({ Val _ia188[1] = {(*l_req)}; rt_method(g_web, "json_body", _ia188, 1); }));
g_cur_line = 3349;if (rt_truth(rt_cmp((*l_b), v_null(), "=="))) {
g_cur_line = 3350;return ({ Val _ia189[4] = {v_int(400), v_str_lit("bad_json"), v_str_lit("请求体必须是 JSON"), (*l_req)}; rt_method(g_web, "error", _ia189, 4); });
}
g_cur_line = 3352;l_name = rt_box_new(rt_trim(rt_tostr(({ Val _ia190[3] = {(*l_b), v_str_lit("username"), v_str_lit("")}; rt_method(g_json, "get", _ia190, 3); }))));
g_cur_line = 3353;l_pw = rt_box_new(rt_tostr(({ Val _ia191[3] = {(*l_b), v_str_lit("password"), v_str_lit("")}; rt_method(g_json, "get", _ia191, 3); })));
g_cur_line = 3354;l_u = rt_box_new(({ rt_trace_push("_user_by_name", 3355); Val _tr = c__user_by_name((*l_name)); rt_trace_pop(); _tr; }));
g_cur_line = 3355;if (rt_truth(rt_cmp((*l_u), v_null(), "=="))) {
g_cur_line = 3356;return ({ Val _ia192[4] = {v_int(401), v_str_lit("bad_credentials"), v_str_lit("用户名或口令不对"), (*l_req)}; rt_method(g_web, "error", _ia192, 4); });
}
g_cur_line = 3358;if (rt_truth(rt_not(({ Val _ia193[2] = {(*l_pw), rt_tostr(rt_index((*l_u), v_str_lit("pw")))}; rt_method(g_az, "password_check", _ia193, 2); })))) {
g_cur_line = 3359;return ({ Val _ia194[4] = {v_int(401), v_str_lit("bad_credentials"), v_str_lit("用户名或口令不对"), (*l_req)}; rt_method(g_web, "error", _ia194, 4); });
}
g_cur_line = 3361;l_ttl = rt_box_new(v_int(7200));
g_cur_line = 3362;l_tk = rt_box_new(({ Val _ia195[3] = {rt_dict_of(2, v_str_lit("uid"), rt_index((*l_u), v_str_lit("id")), v_str_lit("role"), rt_index((*l_u), v_str_lit("role"))), g_SECRET, (*l_ttl)}; rt_method(g_az, "token_sign", _ia195, 3); }));
g_cur_line = 3363;l_r = rt_box_new(({ Val _ia196[2] = {v_int(200), rt_dict_of(4, v_str_lit("token"), (*l_tk), v_str_lit("token_type"), v_str_lit("Bearer"), v_str_lit("expires_in"), (*l_ttl), v_str_lit("uid"), rt_index((*l_u), v_str_lit("id")))}; rt_method(g_web, "json_resp", _ia196, 2); }));
g_cur_line = 3364;({ Val _ia197[4] = {(*l_r), v_str_lit("impor_token"), (*l_tk), rt_dict_of(3, v_str_lit("max_age"), (*l_ttl), v_str_lit("http_only"), v_bool(1), v_str_lit("same_site"), v_str_lit("Lax"))}; rt_method(g_web, "set_cookie", _ia197, 4); });
g_cur_line = 3365;return (*l_r);
return v_null();
}
static Val wrap_c_h_login(void *env, Val *args) {
    (void)env;
    return c_h_login(args[0]); }
static Fn fob_c_h_login = {wrap_c_h_login, 0, 0, 1, 1, "h_login"};
static Val c_h_me(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_gate = rt_box_new(v_null());
Val *l_u = rt_box_new(v_null());
g_cur_line = 3369;l_gate = rt_box_new(({ rt_trace_push("need_login", 3370); Val _tr = c_need_login((*l_req)); rt_trace_pop(); _tr; }));
g_cur_line = 3370;if (rt_truth(rt_cmp((*l_gate), v_null(), "!="))) {
g_cur_line = 3371;return (*l_gate);
}
g_cur_line = 3373;l_u = rt_box_new(({ Val _ia198[3] = {g_DB, v_str_lit("users"), ({ rt_trace_push("current_uid", 3373); Val _tr = c_current_uid((*l_req)); rt_trace_pop(); _tr; })}; rt_method(g_db0, "get", _ia198, 3); }));
g_cur_line = 3374;if (rt_truth(rt_cmp((*l_u), v_null(), "=="))) {
g_cur_line = 3375;return ({ Val _ia199[4] = {v_int(404), v_str_lit("user_gone"), v_str_lit("这个用户已经不在了"), (*l_req)}; rt_method(g_web, "error", _ia199, 4); });
}
g_cur_line = 3377;return ({ Val _ia200[2] = {v_int(200), rt_dict_of(4, v_str_lit("id"), rt_index((*l_u), v_str_lit("id")), v_str_lit("username"), rt_index((*l_u), v_str_lit("username")), v_str_lit("role"), rt_index((*l_u), v_str_lit("role")), v_str_lit("created"), rt_index((*l_u), v_str_lit("_created")))}; rt_method(g_web, "json_resp", _ia200, 2); });
return v_null();
}
static Val wrap_c_h_me(void *env, Val *args) {
    (void)env;
    return c_h_me(args[0]); }
static Fn fob_c_h_me = {wrap_c_h_me, 0, 0, 1, 1, "h_me"};
static Val c_h_list(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_gate = rt_box_new(v_null());
Val *l_uid = rt_box_new(v_null());
Val *l_limit = rt_box_new(v_null());
Val *l_offset = rt_box_new(v_null());
Val *l_mine = rt_box_new(v_null());
Val *l_items = rt_box_new(v_null());
Val *l_i = rt_box_new(v_null());
Val *l_taken = rt_box_new(v_null());
g_cur_line = 3383;l_gate = rt_box_new(({ rt_trace_push("need_login", 3384); Val _tr = c_need_login((*l_req)); rt_trace_pop(); _tr; }));
g_cur_line = 3384;if (rt_truth(rt_cmp((*l_gate), v_null(), "!="))) {
g_cur_line = 3385;return (*l_gate);
}
g_cur_line = 3387;l_uid = rt_box_new(({ rt_trace_push("current_uid", 3388); Val _tr = c_current_uid((*l_req)); rt_trace_pop(); _tr; }));
g_cur_line = 3388;l_limit = rt_box_new(rt_to_int(rt_to_num(({ Val _ia201[3] = {(*l_req), v_str_lit("limit"), v_int(20)}; rt_method(g_web, "query", _ia201, 3); }))));
g_cur_line = 3389;l_offset = rt_box_new(rt_to_int(rt_to_num(({ Val _ia202[3] = {(*l_req), v_str_lit("offset"), v_int(0)}; rt_method(g_web, "query", _ia202, 3); }))));
g_cur_line = 3390;if (rt_truth(({ Val _or82 = (rt_cmp((*l_limit), v_int(0), "<=")); rt_truth(_or82) ? _or82 : (rt_cmp((*l_limit), v_int(100), ">")); }))) {
g_cur_line = 3391;(*l_limit) = v_int(20);
}
g_cur_line = 3393;if (rt_truth(rt_cmp((*l_offset), v_int(0), "<"))) {
g_cur_line = 3394;(*l_offset) = v_int(0);
}
g_cur_line = 3396;l_mine = rt_box_new(({ Val _ia203[3] = {g_DB, v_str_lit("notes"), rt_dict_of(1, v_str_lit("uid"), (*l_uid))}; rt_method(g_db0, "find", _ia203, 3); }));
g_cur_line = 3397;l_items = rt_box_new(rt_arr_of(0));
g_cur_line = 3398;l_i = rt_box_new((*l_offset));
g_cur_line = 3399;l_taken = rt_box_new(v_int(0));
g_cur_line = 3400;while (rt_truth(rt_cmp((*l_i), rt_len((*l_mine)), "<"))) {
g_cur_line = 3401;if (rt_truth(rt_cmp((*l_taken), (*l_limit), "<"))) {
g_cur_line = 3402;rt_arrappend((*l_items), rt_index((*l_mine), (*l_i)));
g_cur_line = 3403;(*l_taken) = rt_add((*l_taken), v_int(1));
}
g_cur_line = 3405;(*l_i) = rt_add((*l_i), v_int(1));
}
g_cur_line = 3407;return ({ Val _ia204[2] = {v_int(200), rt_dict_of(4, v_str_lit("total"), rt_len((*l_mine)), v_str_lit("offset"), (*l_offset), v_str_lit("limit"), (*l_limit), v_str_lit("items"), (*l_items))}; rt_method(g_web, "json_resp", _ia204, 2); });
return v_null();
}
static Val wrap_c_h_list(void *env, Val *args) {
    (void)env;
    return c_h_list(args[0]); }
static Fn fob_c_h_list = {wrap_c_h_list, 0, 0, 1, 1, "h_list"};
static Val c_h_create(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_gate = rt_box_new(v_null());
Val *l_b = rt_box_new(v_null());
Val *l_title = rt_box_new(v_null());
Val *l_body = rt_box_new(v_null());
Val *l_row = rt_box_new(v_null());
Val *l_r = rt_box_new(v_null());
g_cur_line = 3411;l_gate = rt_box_new(({ rt_trace_push("need_login", 3412); Val _tr = c_need_login((*l_req)); rt_trace_pop(); _tr; }));
g_cur_line = 3412;if (rt_truth(rt_cmp((*l_gate), v_null(), "!="))) {
g_cur_line = 3413;return (*l_gate);
}
g_cur_line = 3415;l_b = rt_box_new(({ Val _ia205[1] = {(*l_req)}; rt_method(g_web, "json_body", _ia205, 1); }));
g_cur_line = 3416;if (rt_truth(rt_cmp((*l_b), v_null(), "=="))) {
g_cur_line = 3417;return ({ Val _ia206[4] = {v_int(400), v_str_lit("bad_json"), v_str_lit("请求体必须是 JSON"), (*l_req)}; rt_method(g_web, "error", _ia206, 4); });
}
g_cur_line = 3419;l_title = rt_box_new(rt_trim(rt_tostr(({ Val _ia207[3] = {(*l_b), v_str_lit("title"), v_str_lit("")}; rt_method(g_json, "get", _ia207, 3); }))));
g_cur_line = 3420;if (rt_truth(rt_cmp(rt_len((*l_title)), v_int(0), "=="))) {
g_cur_line = 3421;return ({ Val _ia208[4] = {v_int(422), v_str_lit("missing_title"), v_str_lit("title 不能为空"), (*l_req)}; rt_method(g_web, "error", _ia208, 4); });
}
g_cur_line = 3423;l_body = rt_box_new(rt_tostr(({ Val _ia209[3] = {(*l_b), v_str_lit("body"), v_str_lit("")}; rt_method(g_json, "get", _ia209, 3); })));
g_cur_line = 3424;if (rt_truth(rt_cmp(rt_len((*l_body)), v_int(4000), ">"))) {
g_cur_line = 3425;return ({ Val _ia210[4] = {v_int(413), v_str_lit("too_long"), v_str_lit("正文最多 4000 字"), (*l_req)}; rt_method(g_web, "error", _ia210, 4); });
}
g_cur_line = 3427;l_row = rt_box_new(({ Val _ia211[3] = {g_DB, v_str_lit("notes"), rt_dict_of(3, v_str_lit("uid"), ({ rt_trace_push("current_uid", 3427); Val _tr = c_current_uid((*l_req)); rt_trace_pop(); _tr; }), v_str_lit("title"), (*l_title), v_str_lit("body"), (*l_body))}; rt_method(g_db0, "insert", _ia211, 3); }));
g_cur_line = 3428;l_r = rt_box_new(({ Val _ia212[2] = {v_int(201), (*l_row)}; rt_method(g_web, "json_resp", _ia212, 2); }));
g_cur_line = 3429;({ Val _ia213[3] = {(*l_r), v_str_lit("Location"), rt_add(v_str_lit("/api/notes/"), rt_tostr(rt_index((*l_row), v_str_lit("id"))))}; rt_method(g_web, "header", _ia213, 3); });
g_cur_line = 3430;return (*l_r);
return v_null();
}
static Val wrap_c_h_create(void *env, Val *args) {
    (void)env;
    return c_h_create(args[0]); }
static Fn fob_c_h_create = {wrap_c_h_create, 0, 0, 1, 1, "h_create"};
static Val c__own_note(Val p0, Val p1) {
Val *l_req = rt_box_new(p0);
Val *l_id = rt_box_new(p1);
Val *l_n = rt_box_new(v_null());
g_cur_line = 3435;l_n = rt_box_new(({ Val _ia214[3] = {g_DB, v_str_lit("notes"), (*l_id)}; rt_method(g_db0, "get", _ia214, 3); }));
g_cur_line = 3436;if (rt_truth(rt_cmp((*l_n), v_null(), "=="))) {
g_cur_line = 3437;return v_null();
}
g_cur_line = 3439;if (rt_truth(rt_cmp(rt_to_int(rt_to_num(rt_index((*l_n), v_str_lit("uid")))), ({ rt_trace_push("current_uid", 3440); Val _tr = c_current_uid((*l_req)); rt_trace_pop(); _tr; }), "!="))) {
g_cur_line = 3440;return v_null();
}
g_cur_line = 3442;return (*l_n);
return v_null();
}
static Val wrap_c__own_note(void *env, Val *args) {
    (void)env;
    return c__own_note(args[0], args[1]); }
static Fn fob_c__own_note = {wrap_c__own_note, 0, 0, 2, 2, "_own_note"};
static Val c_h_get_note(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_gate = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
g_cur_line = 3446;l_gate = rt_box_new(({ rt_trace_push("need_login", 3447); Val _tr = c_need_login((*l_req)); rt_trace_pop(); _tr; }));
g_cur_line = 3447;if (rt_truth(rt_cmp((*l_gate), v_null(), "!="))) {
g_cur_line = 3448;return (*l_gate);
}
g_cur_line = 3450;l_n = rt_box_new(({ rt_trace_push("_own_note", 3451); Val _tr = c__own_note((*l_req), ({ Val _ia215[3] = {(*l_req), v_str_lit("id"), v_int(0)}; rt_method(g_web, "param", _ia215, 3); })); rt_trace_pop(); _tr; }));
g_cur_line = 3451;if (rt_truth(rt_cmp((*l_n), v_null(), "=="))) {
g_cur_line = 3452;return ({ Val _ia216[4] = {v_int(404), v_str_lit("note_not_found"), v_str_lit("没有这条笔记（或者不是你的）"), (*l_req)}; rt_method(g_web, "error", _ia216, 4); });
}
g_cur_line = 3454;return ({ Val _ia217[2] = {v_int(200), (*l_n)}; rt_method(g_web, "json_resp", _ia217, 2); });
return v_null();
}
static Val wrap_c_h_get_note(void *env, Val *args) {
    (void)env;
    return c_h_get_note(args[0]); }
static Fn fob_c_h_get_note = {wrap_c_h_get_note, 0, 0, 1, 1, "h_get_note"};
static Val c_h_update_note(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_gate = rt_box_new(v_null());
Val *l_id = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
Val *l_b = rt_box_new(v_null());
Val *l_patch = rt_box_new(v_null());
Val *l_row = rt_box_new(v_null());
g_cur_line = 3458;l_gate = rt_box_new(({ rt_trace_push("need_login", 3459); Val _tr = c_need_login((*l_req)); rt_trace_pop(); _tr; }));
g_cur_line = 3459;if (rt_truth(rt_cmp((*l_gate), v_null(), "!="))) {
g_cur_line = 3460;return (*l_gate);
}
g_cur_line = 3462;l_id = rt_box_new(rt_to_int(rt_to_num(({ Val _ia218[3] = {(*l_req), v_str_lit("id"), v_int(0)}; rt_method(g_web, "param", _ia218, 3); }))));
g_cur_line = 3463;l_n = rt_box_new(({ rt_trace_push("_own_note", 3464); Val _tr = c__own_note((*l_req), (*l_id)); rt_trace_pop(); _tr; }));
g_cur_line = 3464;if (rt_truth(rt_cmp((*l_n), v_null(), "=="))) {
g_cur_line = 3465;return ({ Val _ia219[4] = {v_int(404), v_str_lit("note_not_found"), v_str_lit("没有这条笔记（或者不是你的）"), (*l_req)}; rt_method(g_web, "error", _ia219, 4); });
}
g_cur_line = 3467;l_b = rt_box_new(({ Val _ia220[1] = {(*l_req)}; rt_method(g_web, "json_body", _ia220, 1); }));
g_cur_line = 3468;if (rt_truth(rt_cmp((*l_b), v_null(), "=="))) {
g_cur_line = 3469;return ({ Val _ia221[4] = {v_int(400), v_str_lit("bad_json"), v_str_lit("请求体必须是 JSON"), (*l_req)}; rt_method(g_web, "error", _ia221, 4); });
}
g_cur_line = 3471;l_patch = rt_box_new(rt_dict_of(0));
g_cur_line = 3472;if (rt_truth(({ Val _ia222[2] = {(*l_b), v_str_lit("title")}; rt_method(g_json, "has", _ia222, 2); }))) {
g_cur_line = 3473;rt_arr_set((*l_patch), v_str_lit("title"), rt_trim(rt_tostr(rt_index((*l_b), v_str_lit("title")))));
}
g_cur_line = 3475;if (rt_truth(({ Val _ia223[2] = {(*l_b), v_str_lit("body")}; rt_method(g_json, "has", _ia223, 2); }))) {
g_cur_line = 3476;rt_arr_set((*l_patch), v_str_lit("body"), rt_tostr(rt_index((*l_b), v_str_lit("body"))));
}
g_cur_line = 3478;if (rt_truth(({ Val _bo121 = rt_len(rt_method((*l_patch), "keys", 0, 0)); Val _bo122 = v_int(0); rt_cmp(_bo121, _bo122, "=="); }))) {
g_cur_line = 3479;return ({ Val _ia224[4] = {v_int(422), v_str_lit("nothing_to_update"), v_str_lit("只接受 title / body"), (*l_req)}; rt_method(g_web, "error", _ia224, 4); });
}
g_cur_line = 3481;l_row = rt_box_new(({ Val _ia225[4] = {g_DB, v_str_lit("notes"), (*l_id), (*l_patch)}; rt_method(g_db0, "update", _ia225, 4); }));
g_cur_line = 3482;return ({ Val _ia226[2] = {v_int(200), (*l_row)}; rt_method(g_web, "json_resp", _ia226, 2); });
return v_null();
}
static Val wrap_c_h_update_note(void *env, Val *args) {
    (void)env;
    return c_h_update_note(args[0]); }
static Fn fob_c_h_update_note = {wrap_c_h_update_note, 0, 0, 1, 1, "h_update_note"};
static Val c_h_delete_note(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_gate = rt_box_new(v_null());
Val *l_id = rt_box_new(v_null());
Val *l_n = rt_box_new(v_null());
g_cur_line = 3486;l_gate = rt_box_new(({ rt_trace_push("need_login", 3487); Val _tr = c_need_login((*l_req)); rt_trace_pop(); _tr; }));
g_cur_line = 3487;if (rt_truth(rt_cmp((*l_gate), v_null(), "!="))) {
g_cur_line = 3488;return (*l_gate);
}
g_cur_line = 3490;l_id = rt_box_new(rt_to_int(rt_to_num(({ Val _ia227[3] = {(*l_req), v_str_lit("id"), v_int(0)}; rt_method(g_web, "param", _ia227, 3); }))));
g_cur_line = 3491;l_n = rt_box_new(({ rt_trace_push("_own_note", 3492); Val _tr = c__own_note((*l_req), (*l_id)); rt_trace_pop(); _tr; }));
g_cur_line = 3492;if (rt_truth(rt_cmp((*l_n), v_null(), "=="))) {
g_cur_line = 3493;return ({ Val _ia228[4] = {v_int(404), v_str_lit("note_not_found"), v_str_lit("没有这条笔记（或者不是你的）"), (*l_req)}; rt_method(g_web, "error", _ia228, 4); });
}
g_cur_line = 3495;({ Val _ia229[3] = {g_DB, v_str_lit("notes"), (*l_id)}; rt_method(g_db0, "remove", _ia229, 3); });
g_cur_line = 3496;return rt_method(g_web, "no_content", 0, 0);
return v_null();
}
static Val wrap_c_h_delete_note(void *env, Val *args) {
    (void)env;
    return c_h_delete_note(args[0]); }
static Fn fob_c_h_delete_note = {wrap_c_h_delete_note, 0, 0, 1, 1, "h_delete_note"};
static Val c_h_index(Val p0) {
Val *l_req = rt_box_new(p0);
g_cur_line = 3500;return ({ Val _ia230[2] = {v_int(302), v_str_lit("/static/index.html")}; rt_method(g_web, "redirect", _ia230, 2); });
return v_null();
}
static Val wrap_c_h_index(void *env, Val *args) {
    (void)env;
    return c_h_index(args[0]); }
static Fn fob_c_h_index = {wrap_c_h_index, 0, 0, 1, 1, "h_index"};
static Val c_h_stats(Val p0) {
Val *l_req = rt_box_new(p0);
Val *l_s = rt_box_new(v_null());
g_cur_line = 3504;l_s = rt_box_new(({ Val _ia231[1] = {g_DB}; rt_method(g_db0, "stats", _ia231, 1); }));
g_cur_line = 3505;return ({ Val _ia232[2] = {v_int(200), rt_dict_of(5, v_str_lit("tables"), (*l_s), v_str_lit("writes"), rt_index(g_DB, v_str_lit("writes")), v_str_lit("workers"), g_WORKERS, v_str_lit("mode"), g_MODE, v_str_lit("frames"), rt_method(g_web, "stats", 0, 0))}; rt_method(g_web, "json_resp", _ia232, 2); });
return v_null();
}
static Val wrap_c_h_stats(void *env, Val *args) {
    (void)env;
    return c_h_stats(args[0]); }
static Fn fob_c_h_stats = {wrap_c_h_stats, 0, 0, 1, 1, "h_stats"};
static Val c_h_ping(Val p0) {
Val *l_req = rt_box_new(p0);
g_cur_line = 3533;return ({ Val _ia248[2] = {v_int(200), v_str_lit("ok")}; rt_method(g_web, "text", _ia248, 2); });
return v_null();
}
static Val wrap_c_h_ping(void *env, Val *args) {
    (void)env;
    return c_h_ping(args[0]); }
static Fn fob_c_h_ping = {wrap_c_h_ping, 0, 0, 1, 1, "h_ping"};
static Val c_h_mem(Val p0) {
Val *l_req = rt_box_new(p0);
g_cur_line = 3536;return ({ Val _ia249[2] = {v_int(200), rt_tostr(rt_mem())}; rt_method(g_web, "text", _ia249, 2); });
return v_null();
}
static Val wrap_c_h_mem(void *env, Val *args) {
    (void)env;
    return c_h_mem(args[0]); }
static Fn fob_c_h_mem = {wrap_c_h_mem, 0, 0, 1, 1, "h_mem"};
static Val c_h_gc(Val p0) {
Val *l_req = rt_box_new(p0);
g_cur_line = 3539;rt_gc();
g_cur_line = 3540;return ({ Val _ia250[2] = {v_int(200), rt_tostr(rt_mem())}; rt_method(g_web, "text", _ia250, 2); });
return v_null();
}
static Val wrap_c_h_gc(void *env, Val *args) {
    (void)env;
    return c_h_gc(args[0]); }
static Fn fob_c_h_gc = {wrap_c_h_gc, 0, 0, 1, 1, "h_gc"};
/* Impor 闭包：wrapped */
static Val clo1(void *_env, Val *_args) {
Val *c_handler = ((Val **)_env)[0];
Val *c_mws = ((Val **)_env)[1];
Val *c_idx = ((Val **)_env)[2];
Val *c_outer = ((Val **)_env)[3];
Val *c_inner = ((Val **)_env)[4];
Val *l_req = rt_box_new(_args[0]);
g_cur_line = 1443;return ({ Val _ia93[2] = {(*l_req), (*c_inner)}; rt_call((*c_outer), _ia93, 2); });
return v_null();
}
/* Impor 闭包：job */
static Val clo2(void *_env, Val *_args) {
Val *c_srv = ((Val **)_env)[0];
Val *c_a = ((Val **)_env)[1];
Val *l_c = rt_box_new(v_null());
g_cur_line = 2182;while (rt_truth(v_bool(1))) {
g_cur_line = 2183;l_c = rt_box_new(({ Val _ia139[1] = {(*c_srv)}; rt_method(g_nz, "accept_conn", _ia139, 1); }));
g_cur_line = 2184;if (rt_truth(rt_cmp((*l_c), v_int(0), ">="))) {
g_cur_line = 2185;({ Val _ia140[1] = {(*l_c)}; rt_method(g_nz, "tune", _ia140, 1); });
g_cur_line = 2186;({ rt_trace_push("imx_std_webzero__serve_conn", 2189); Val _tr = c_imx_std_webzero__serve_conn((*l_c), (*c_a)); rt_trace_pop(); _tr; });
}
}
g_cur_line = 2189;return v_int(0);
return v_null();
}
/* Impor 闭包：mw */
static Val clo3(void *_env, Val *_args) {
Val *l_req = rt_box_new(_args[0]);
Val *l_nxt = rt_box_new(_args[1]);
Val *l_r = rt_box_new(v_null());
g_cur_line = 2250;l_r = rt_box_new(({ Val _ia144[1] = {(*l_req)}; rt_call((*l_nxt), _ia144, 1); }));
g_cur_line = 2251;Val _pv70 = rt_add(rt_add(rt_add(rt_add(rt_tostr(rt_index((*l_req), v_str_lit("method"))), v_str_lit(" ")), rt_tostr(rt_index((*l_req), v_str_lit("path")))), v_str_lit(" → ")), rt_tostr(({ rt_trace_push("imx_std_webzero__jg", 2251); Val _tr = c_imx_std_webzero__jg((*l_r), v_str_lit("status"), v_int(0)); rt_trace_pop(); _tr; })));
rt_print_val(_pv70); rt_print_nl();
g_cur_line = 2252;return (*l_r);
return v_null();
}
/* Impor 闭包：mw */
static Val clo4(void *_env, Val *_args) {
Val *c_origin = ((Val **)_env)[0];
Val *c_o = ((Val **)_env)[1];
Val *l_req = rt_box_new(_args[0]);
Val *l_nxt = rt_box_new(_args[1]);
Val *l_r = rt_box_new(v_null());
Val *l_resp2 = rt_box_new(v_null());
g_cur_line = 2264;if (rt_truth(rt_cmp(rt_tostr(rt_index((*l_req), v_str_lit("method"))), v_str_lit("OPTIONS"), "=="))) {
g_cur_line = 2265;l_r = rt_box_new(({ rt_trace_push("imx_std_webzero_no_content", 2266); Val _tr = c_imx_std_webzero_no_content(); rt_trace_pop(); _tr; }));
g_cur_line = 2266;({ rt_trace_push("imx_std_webzero_header", 2267); Val _tr = c_imx_std_webzero_header((*l_r), v_str_lit("Access-Control-Allow-Origin"), (*c_o)); rt_trace_pop(); _tr; });
g_cur_line = 2267;({ rt_trace_push("imx_std_webzero_header", 2268); Val _tr = c_imx_std_webzero_header((*l_r), v_str_lit("Access-Control-Allow-Methods"), v_str_lit("GET, POST, PUT, PATCH, DELETE, OPTIONS")); rt_trace_pop(); _tr; });
g_cur_line = 2268;({ rt_trace_push("imx_std_webzero_header", 2269); Val _tr = c_imx_std_webzero_header((*l_r), v_str_lit("Access-Control-Allow-Headers"), v_str_lit("Content-Type, Authorization")); rt_trace_pop(); _tr; });
g_cur_line = 2269;({ rt_trace_push("imx_std_webzero_header", 2270); Val _tr = c_imx_std_webzero_header((*l_r), v_str_lit("Access-Control-Max-Age"), v_str_lit("600")); rt_trace_pop(); _tr; });
g_cur_line = 2270;return (*l_r);
}
g_cur_line = 2272;l_resp2 = rt_box_new(({ Val _ia145[1] = {(*l_req)}; rt_call((*l_nxt), _ia145, 1); }));
g_cur_line = 2273;({ rt_trace_push("imx_std_webzero_header", 2274); Val _tr = c_imx_std_webzero_header((*l_resp2), v_str_lit("Access-Control-Allow-Origin"), (*c_o)); rt_trace_pop(); _tr; });
g_cur_line = 2274;({ rt_trace_push("imx_std_webzero_header", 2275); Val _tr = c_imx_std_webzero_header((*l_resp2), v_str_lit("Access-Control-Allow-Headers"), v_str_lit("Content-Type, Authorization")); rt_trace_pop(); _tr; });
g_cur_line = 2275;return (*l_resp2);
return v_null();
}
/* Impor 闭包：mw */
static Val clo5(void *_env, Val *_args) {
Val *c_max = ((Val **)_env)[0];
Val *c_window_ms = ((Val **)_env)[1];
Val *c_buckets = ((Val **)_env)[2];
Val *l_req = rt_box_new(_args[0]);
Val *l_nxt = rt_box_new(_args[1]);
Val *l_now = rt_box_new(v_null());
Val *l_ip = rt_box_new(v_null());
Val *l_b = rt_box_new(v_null());
g_cur_line = 2284;l_now = rt_box_new(rt_clock());
g_cur_line = 2285;l_ip = rt_box_new(rt_tostr(rt_index((*l_req), v_str_lit("ip"))));
g_cur_line = 2286;l_b = rt_box_new(rt_dict_of(2, v_str_lit("n"), v_int(0), v_str_lit("t"), (*l_now)));
g_cur_line = 2287;if (rt_truth(({ Val _ia146[2] = {(*c_buckets), (*l_ip)}; rt_method(g_json, "has", _ia146, 2); }))) {
g_cur_line = 2288;(*l_b) = rt_index((*c_buckets), (*l_ip));
}
g_cur_line = 2290;if (rt_truth(rt_cmp(rt_mul(rt_sub((*l_now), rt_index((*l_b), v_str_lit("t"))), v_int(1000)), rt_to_int(rt_to_num((*c_window_ms))), ">"))) {
g_cur_line = 2291;(*l_b) = rt_dict_of(2, v_str_lit("n"), v_int(0), v_str_lit("t"), (*l_now));
}
g_cur_line = 2293;rt_arr_set((*l_b), v_str_lit("n"), rt_add(rt_to_int(rt_to_num(rt_index((*l_b), v_str_lit("n")))), v_int(1)));
g_cur_line = 2294;rt_arr_set((*c_buckets), (*l_ip), (*l_b));
g_cur_line = 2295;if (rt_truth(rt_cmp(rt_to_int(rt_to_num(rt_index((*l_b), v_str_lit("n")))), rt_to_int(rt_to_num((*c_max))), ">"))) {
g_cur_line = 2296;return ({ rt_trace_push("imx_std_webzero_error", 2298); Val _tr = c_imx_std_webzero_error(v_int(429), v_str_lit("too_many_requests"), v_str_lit("请求过于频繁"), (*l_req)); rt_trace_pop(); _tr; });
}
g_cur_line = 2298;return ({ Val _ia147[1] = {(*l_req)}; rt_call((*l_nxt), _ia147, 1); });
return v_null();
}
int main(int argc, char **argv) {
    rt_args_init(argc, argv);
    rt_gc_add_root(&g_imx_std_netzero_W32);
    rt_gc_add_root(&g_imx_std_netzero_K32);
    rt_gc_add_root(&g_imx_std_netzero_MSV);
    rt_gc_add_root(&g_imx_std_netzero___up);
    rt_gc_add_root(&g_imx_std_netzero___err);
    rt_gc_add_root(&g_imx_std_netzero___sent);
    rt_gc_add_root(&g_imx_std_netzero___recvd);
    rt_gc_add_root(&g_nz);
    rt_gc_add_root(&g_json);
    rt_gc_add_root(&g_imx_std_webzero_VERSION);
    rt_gc_add_root(&g_imx_std_webzero_STATUS_TEXT);
    rt_gc_add_root(&g_imx_std_webzero_MIME);
    rt_gc_add_root(&g_imx_std_webzero___seq);
    rt_gc_add_root(&g_imx_std_webzero___boot);
    rt_gc_add_root(&g_imx_std_webzero___rt);
    rt_gc_add_root(&g_imx_std_webzero___gc_every);
    rt_gc_add_root(&g_imx_std_webzero___since_gc);
    rt_gc_add_root(&g_imx_std_webzero___stats);
    rt_gc_add_root(&g_imx_std_webzero___prof);
    rt_gc_add_root(&g_web);
    rt_gc_add_root(&g_imx_std_storezero___noop);
    rt_gc_add_root(&g_db0);
    rt_gc_add_root(&g_imx_std_authzero_K256);
    rt_gc_add_root(&g_imx_std_authzero_B64);
    rt_gc_add_root(&g_imx_std_authzero_MIME_LIB);
    rt_gc_add_root(&g_az);
    rt_gc_add_root(&g_BASE);
    rt_gc_add_root(&g_DATA);
    rt_gc_add_root(&g_PORT);
    rt_gc_add_root(&g_WORKERS);
    rt_gc_add_root(&g_RATE);
    rt_gc_add_root(&g_MODE);
    rt_gc_add_root(&g_DB);
    rt_gc_add_root(&g_SECRET);
    rt_gc_add_root(&g_sf);
    rt_gc_add_root(&g_app);
    rt_gc_add_root(&g_GC_EVERY);
g_cur_line = 16;g_imx_std_netzero_W32 = v_str_lit("C:/Windows/System32/ws2_32.dll");
g_cur_line = 17;g_imx_std_netzero_K32 = v_str_lit("C:/Windows/System32/kernel32.dll");
g_cur_line = 18;g_imx_std_netzero_MSV = v_str_lit("C:/Windows/System32/msvcrt.dll");
g_cur_line = 20;g_imx_std_netzero___up = v_bool(0);
g_cur_line = 21;g_imx_std_netzero___err = v_int(0);
g_cur_line = 22;g_imx_std_netzero___sent = v_int(0);
g_cur_line = 23;g_imx_std_netzero___recvd = v_int(0);
g_cur_line = 27;g_cur_line = 35;g_cur_line = 42;g_cur_line = 52;g_cur_line = 61;g_cur_line = 75;g_cur_line = 101;g_cur_line = 110;g_cur_line = 146;g_cur_line = 160;g_cur_line = 168;g_cur_line = 172;g_cur_line = 176;g_cur_line = 180;g_cur_line = 186;g_cur_line = 210;g_cur_line = 226;g_cur_line = 245;g_cur_line = 257;g_cur_line = 298;g_cur_line = 347;g_cur_line = 357;g_cur_line = 365;g_cur_line = 372;g_cur_line = 381;g_cur_line = 417;g_cur_line = 430;g_cur_line = 482;g_cur_line = 493;g_cur_line = 501;g_cur_line = 512;g_cur_line = 533;g_cur_line = 545;g_cur_line = 549;g_cur_line = 555;g_cur_line = 564;g_cur_line = 572;g_cur_line = 593;g_cur_line = 626;g_cur_line = 639;g_cur_line = 658;g_cur_line = 669;g_cur_line = 702;g_cur_line = 714;g_cur_line = 724;g_cur_line = 729;g_cur_line = 749;g_cur_line = 758;g_cur_line = 764;g_nz = rt_module_new(v_str_lit("std.netzero"), rt_dict_of(55, v_str_lit("startup"), v_fn(&fob_c_imx_std_netzero_startup), v_str_lit("cleanup"), v_fn(&fob_c_imx_std_netzero_cleanup), v_str_lit("ready"), v_fn(&fob_c_imx_std_netzero_ready), v_str_lit("last_error"), v_fn(&fob_c_imx_std_netzero_last_error), v_str_lit("total_sent"), v_fn(&fob_c_imx_std_netzero_total_sent), v_str_lit("total_recvd"), v_fn(&fob_c_imx_std_netzero_total_recvd), v_str_lit("listen4"), v_fn(&fob_c_imx_std_netzero_listen4), v_str_lit("bound_port"), v_fn(&fob_c_imx_std_netzero_bound_port), v_str_lit("accept_conn"), v_fn(&fob_c_imx_std_netzero_accept_conn), v_str_lit("close_conn"), v_fn(&fob_c_imx_std_netzero_close_conn), v_str_lit("close_srv"), v_fn(&fob_c_imx_std_netzero_close_srv), v_str_lit("connect4"), v_fn(&fob_c_imx_std_netzero_connect4), v_str_lit("connect4_nb"), v_fn(&fob_c_imx_std_netzero_connect4_nb), v_str_lit("so_error"), v_fn(&fob_c_imx_std_netzero_so_error), v_str_lit("resolve4"), v_fn(&fob_c_imx_std_netzero_resolve4), v_str_lit("is_ipv4"), v_fn(&fob_c_imx_std_netzero_is_ipv4), v_str_lit("alive"), v_fn(&fob_c_imx_std_netzero_alive), v_str_lit("set_block"), v_fn(&fob_c_imx_std_netzero_set_block), v_str_lit("set_timeout_ms"), v_fn(&fob_c_imx_std_netzero_set_timeout_ms), v_str_lit("recv_str"), v_fn(&fob_c_imx_std_netzero_recv_str), v_str_lit("recv_at"), v_fn(&fob_c_imx_std_netzero_recv_at), v_str_lit("buf_new"), v_fn(&fob_c_imx_std_netzero_buf_new), v_str_lit("buf_free"), v_fn(&fob_c_imx_std_netzero_buf_free), v_str_lit("buf_copy"), v_fn(&fob_c_imx_std_netzero_buf_copy), v_str_lit("buf_put"), v_fn(&fob_c_imx_std_netzero_buf_put), v_str_lit("buf_send"), v_fn(&fob_c_imx_std_netzero_buf_send), v_str_lit("send_str"), v_fn(&fob_c_imx_std_netzero_send_str), v_str_lit("peer_ip"), v_fn(&fob_c_imx_std_netzero_peer_ip), v_str_lit("tune"), v_fn(&fob_c_imx_std_netzero_tune), v_str_lit("byte_len"), v_fn(&fob_c_imx_std_netzero_byte_len), v_str_lit("put_str"), v_fn(&fob_c_imx_std_netzero_put_str), v_str_lit("set_nonblock"), v_fn(&fob_c_imx_std_netzero_set_nonblock), v_str_lit("poll_open"), v_fn(&fob_c_imx_std_netzero_poll_open), v_str_lit("poll_close"), v_fn(&fob_c_imx_std_netzero_poll_close), v_str_lit("poll_put"), v_fn(&fob_c_imx_std_netzero_poll_put), v_str_lit("poll_wait"), v_fn(&fob_c_imx_std_netzero_poll_wait), v_str_lit("poll_events"), v_fn(&fob_c_imx_std_netzero_poll_events), v_str_lit("W32"), g_imx_std_netzero_W32, v_str_lit("K32"), g_imx_std_netzero_K32, v_str_lit("MSV"), g_imx_std_netzero_MSV, v_str_lit("__up"), g_imx_std_netzero___up, v_str_lit("__err"), g_imx_std_netzero___err, v_str_lit("__sent"), g_imx_std_netzero___sent, v_str_lit("__recvd"), g_imx_std_netzero___recvd, v_str_lit("_alloc"), v_fn(&fob_c_imx_std_netzero__alloc), v_str_lit("_free"), v_fn(&fob_c_imx_std_netzero__free), v_str_lit("_r8"), v_fn(&fob_c_imx_std_netzero__r8), v_str_lit("_w8"), v_fn(&fob_c_imx_std_netzero__w8), v_str_lit("_w32"), v_fn(&fob_c_imx_std_netzero__w32), v_str_lit("_split"), v_fn(&fob_c_imx_std_netzero__split), v_str_lit("_ip_parts"), v_fn(&fob_c_imx_std_netzero__ip_parts), v_str_lit("_digits_only"), v_fn(&fob_c_imx_std_netzero__digits_only), v_str_lit("_r64"), v_fn(&fob_c_imx_std_netzero__r64), v_str_lit("_r32"), v_fn(&fob_c_imx_std_netzero__r32), v_str_lit("_no_delay"), v_fn(&fob_c_imx_std_netzero__no_delay)));
g_cur_line = 768;g_cur_line = 777;g_cur_line = 781;g_cur_line = 785;g_cur_line = 799;g_cur_line = 804;g_cur_line = 813;g_cur_line = 824;g_cur_line = 831;g_cur_line = 838;g_cur_line = 852;g_cur_line = 856;g_cur_line = 860;g_cur_line = 864;g_cur_line = 874;g_cur_line = 912;g_cur_line = 921;g_json = rt_module_new(v_str_lit("std.json"), rt_dict_of(16, v_str_lit("parse"), v_fn(&fob_c_imx_std_json_parse), v_str_lit("stringify"), v_fn(&fob_c_imx_std_json_stringify), v_str_lit("try_parse"), v_fn(&fob_c_imx_std_json_try_parse), v_str_lit("is_valid"), v_fn(&fob_c_imx_std_json_is_valid), v_str_lit("get"), v_fn(&fob_c_imx_std_json_get), v_str_lit("keys_of"), v_fn(&fob_c_imx_std_json_keys_of), v_str_lit("has"), v_fn(&fob_c_imx_std_json_has), v_str_lit("array_len"), v_fn(&fob_c_imx_std_json_array_len), v_str_lit("merge"), v_fn(&fob_c_imx_std_json_merge), v_str_lit("quote"), v_fn(&fob_c_imx_std_json_quote), v_str_lit("dumps"), v_fn(&fob_c_imx_std_json_dumps), v_str_lit("compact"), v_fn(&fob_c_imx_std_json_compact), v_str_lit("dump"), v_fn(&fob_c_imx_std_json_dump), v_str_lit("has_key"), v_fn(&fob_c_imx_std_json_has_key), v_str_lit("pad_of"), v_fn(&fob_c_imx_std_json_pad_of), v_str_lit("dump_level"), v_fn(&fob_c_imx_std_json_dump_level)));
g_cur_line = 951;g_imx_std_webzero_VERSION = v_str_lit("0.1.0");
g_cur_line = 952;g_imx_std_webzero_STATUS_TEXT = rt_dict_of(25, v_str_lit("200"), v_str_lit("OK"), v_str_lit("201"), v_str_lit("Created"), v_str_lit("202"), v_str_lit("Accepted"), v_str_lit("204"), v_str_lit("No Content"), v_str_lit("206"), v_str_lit("Partial Content"), v_str_lit("301"), v_str_lit("Moved Permanently"), v_str_lit("302"), v_str_lit("Found"), v_str_lit("304"), v_str_lit("Not Modified"), v_str_lit("307"), v_str_lit("Temporary Redirect"), v_str_lit("308"), v_str_lit("Permanent Redirect"), v_str_lit("400"), v_str_lit("Bad Request"), v_str_lit("401"), v_str_lit("Unauthorized"), v_str_lit("403"), v_str_lit("Forbidden"), v_str_lit("404"), v_str_lit("Not Found"), v_str_lit("405"), v_str_lit("Method Not Allowed"), v_str_lit("408"), v_str_lit("Request Timeout"), v_str_lit("409"), v_str_lit("Conflict"), v_str_lit("411"), v_str_lit("Length Required"), v_str_lit("413"), v_str_lit("Payload Too Large"), v_str_lit("415"), v_str_lit("Unsupported Media Type"), v_str_lit("422"), v_str_lit("Unprocessable Entity"), v_str_lit("429"), v_str_lit("Too Many Requests"), v_str_lit("500"), v_str_lit("Internal Server Error"), v_str_lit("501"), v_str_lit("Not Implemented"), v_str_lit("503"), v_str_lit("Service Unavailable"));
g_cur_line = 964;g_imx_std_webzero_MIME = rt_dict_of(21, v_str_lit("html"), v_str_lit("text/html; charset=utf-8"), v_str_lit("htm"), v_str_lit("text/html; charset=utf-8"), v_str_lit("css"), v_str_lit("text/css; charset=utf-8"), v_str_lit("js"), v_str_lit("application/javascript; charset=utf-8"), v_str_lit("json"), v_str_lit("application/json; charset=utf-8"), v_str_lit("txt"), v_str_lit("text/plain; charset=utf-8"), v_str_lit("md"), v_str_lit("text/markdown; charset=utf-8"), v_str_lit("csv"), v_str_lit("text/csv; charset=utf-8"), v_str_lit("svg"), v_str_lit("image/svg+xml"), v_str_lit("xml"), v_str_lit("application/xml; charset=utf-8"), v_str_lit("ico"), v_str_lit("image/x-icon"), v_str_lit("png"), v_str_lit("image/png"), v_str_lit("jpg"), v_str_lit("image/jpeg"), v_str_lit("jpeg"), v_str_lit("image/jpeg"), v_str_lit("gif"), v_str_lit("image/gif"), v_str_lit("webp"), v_str_lit("image/webp"), v_str_lit("woff2"), v_str_lit("font/woff2"), v_str_lit("pdf"), v_str_lit("application/pdf"), v_str_lit("zip"), v_str_lit("application/zip"), v_str_lit("wasm"), v_str_lit("application/wasm"), v_str_lit("map"), v_str_lit("application/json; charset=utf-8"));
g_cur_line = 976;g_imx_std_webzero___seq = v_int(0);
g_cur_line = 977;g_imx_std_webzero___boot = rt_clock();
g_cur_line = 982;g_imx_std_webzero___rt = rt_dict_of(2, v_str_lit("app"), rt_dict_of(0), v_str_lit("conns"), rt_arr_of(0));
g_cur_line = 987;g_imx_std_webzero___gc_every = v_int(0);
g_cur_line = 988;g_imx_std_webzero___since_gc = v_int(0);
g_cur_line = 989;g_imx_std_webzero___stats = rt_dict_of(6, v_str_lit("requests"), v_int(0), v_str_lit("errors"), v_int(0), v_str_lit("bytes_out"), v_int(0), v_str_lit("s2xx"), v_int(0), v_str_lit("s4xx"), v_int(0), v_str_lit("s5xx"), v_int(0));
g_cur_line = 991;g_imx_std_webzero___prof = rt_dict_of(4, v_str_lit("parse"), v_float(0.0), v_str_lit("dispatch"), v_float(0.0), v_str_lit("render"), v_float(0.0), v_str_lit("send"), v_float(0.0));
g_cur_line = 998;g_cur_line = 1008;g_cur_line = 1029;g_cur_line = 1043;g_cur_line = 1062;g_cur_line = 1129;g_cur_line = 1142;g_cur_line = 1157;g_cur_line = 1173;g_cur_line = 1181;g_cur_line = 1185;g_cur_line = 1200;g_cur_line = 1206;g_cur_line = 1210;g_cur_line = 1214;g_cur_line = 1218;g_cur_line = 1222;g_cur_line = 1226;g_cur_line = 1230;g_cur_line = 1240;g_cur_line = 1271;g_cur_line = 1286;g_cur_line = 1294;g_cur_line = 1302;g_cur_line = 1310;g_cur_line = 1318;g_cur_line = 1327;g_cur_line = 1338;g_cur_line = 1353;g_cur_line = 1387;g_cur_line = 1391;g_cur_line = 1398;g_cur_line = 1402;g_cur_line = 1406;g_cur_line = 1410;g_cur_line = 1414;g_cur_line = 1418;g_cur_line = 1422;g_cur_line = 1429;g_cur_line = 1436;g_cur_line = 1449;g_cur_line = 1498;g_cur_line = 1519;g_cur_line = 1544;g_cur_line = 1609;g_cur_line = 1627;g_cur_line = 1647;g_cur_line = 1660;g_cur_line = 1678;g_cur_line = 1704;g_cur_line = 1725;g_cur_line = 1770;g_cur_line = 1784;g_cur_line = 1799;g_cur_line = 1815;g_cur_line = 1875;g_cur_line = 1980;g_cur_line = 2043;g_cur_line = 2164;g_cur_line = 2180;g_cur_line = 2200;g_cur_line = 2237;g_cur_line = 2241;g_cur_line = 2248;g_cur_line = 2258;g_cur_line = 2281;g_cur_line = 2304;g_web = rt_module_new(v_str_lit("std.webzero"), rt_dict_of(76, v_str_lit("VERSION"), g_imx_std_webzero_VERSION, v_str_lit("app"), v_fn(&fob_c_imx_std_webzero_app), v_str_lit("route"), v_fn(&fob_c_imx_std_webzero_route), v_str_lit("get"), v_fn(&fob_c_imx_std_webzero_get), v_str_lit("post"), v_fn(&fob_c_imx_std_webzero_post), v_str_lit("put"), v_fn(&fob_c_imx_std_webzero_put), v_str_lit("patch"), v_fn(&fob_c_imx_std_webzero_patch), v_str_lit("delete"), v_fn(&fob_c_imx_std_webzero_delete), v_str_lit("options"), v_fn(&fob_c_imx_std_webzero_options), v_str_lit("use"), v_fn(&fob_c_imx_std_webzero_use), v_str_lit("mount"), v_fn(&fob_c_imx_std_webzero_mount), v_str_lit("resp"), v_fn(&fob_c_imx_std_webzero_resp), v_str_lit("text"), v_fn(&fob_c_imx_std_webzero_text), v_str_lit("html"), v_fn(&fob_c_imx_std_webzero_html), v_str_lit("json_resp"), v_fn(&fob_c_imx_std_webzero_json_resp), v_str_lit("redirect"), v_fn(&fob_c_imx_std_webzero_redirect), v_str_lit("no_content"), v_fn(&fob_c_imx_std_webzero_no_content), v_str_lit("header"), v_fn(&fob_c_imx_std_webzero_header), v_str_lit("set_cookie"), v_fn(&fob_c_imx_std_webzero_set_cookie), v_str_lit("error"), v_fn(&fob_c_imx_std_webzero_error), v_str_lit("escape"), v_fn(&fob_c_imx_std_webzero_escape), v_str_lit("query"), v_fn(&fob_c_imx_std_webzero_query), v_str_lit("form_get"), v_fn(&fob_c_imx_std_webzero_form_get), v_str_lit("param"), v_fn(&fob_c_imx_std_webzero_param), v_str_lit("cookie"), v_fn(&fob_c_imx_std_webzero_cookie), v_str_lit("header_of"), v_fn(&fob_c_imx_std_webzero_header_of), v_str_lit("bearer"), v_fn(&fob_c_imx_std_webzero_bearer), v_str_lit("json_body"), v_fn(&fob_c_imx_std_webzero_json_body), v_str_lit("require"), v_fn(&fob_c_imx_std_webzero_require), v_str_lit("serve"), v_fn(&fob_c_imx_std_webzero_serve), v_str_lit("serve_ev"), v_fn(&fob_c_imx_std_webzero_serve_ev), v_str_lit("serve_blocking"), v_fn(&fob_c_imx_std_webzero_serve_blocking), v_str_lit("listen_only"), v_fn(&fob_c_imx_std_webzero_listen_only), v_str_lit("stats"), v_fn(&fob_c_imx_std_webzero_stats), v_str_lit("logger"), v_fn(&fob_c_imx_std_webzero_logger), v_str_lit("cors"), v_fn(&fob_c_imx_std_webzero_cors), v_str_lit("ratelimit"), v_fn(&fob_c_imx_std_webzero_ratelimit), v_str_lit("STATUS_TEXT"), g_imx_std_webzero_STATUS_TEXT, v_str_lit("MIME"), g_imx_std_webzero_MIME, v_str_lit("__seq"), g_imx_std_webzero___seq, v_str_lit("__boot"), g_imx_std_webzero___boot, v_str_lit("__rt"), g_imx_std_webzero___rt, v_str_lit("__gc_every"), g_imx_std_webzero___gc_every, v_str_lit("__since_gc"), g_imx_std_webzero___since_gc, v_str_lit("__stats"), g_imx_std_webzero___stats, v_str_lit("__prof"), g_imx_std_webzero___prof, v_str_lit("_jg"), v_fn(&fob_c_imx_std_webzero__jg), v_str_lit("_split"), v_fn(&fob_c_imx_std_webzero__split), v_str_lit("_hexval"), v_fn(&fob_c_imx_std_webzero__hexval), v_str_lit("_pct_byte"), v_fn(&fob_c_imx_std_webzero__pct_byte), v_str_lit("_decode"), v_fn(&fob_c_imx_std_webzero__decode), v_str_lit("_char_width"), v_fn(&fob_c_imx_std_webzero__char_width), v_str_lit("_cut_bytes"), v_fn(&fob_c_imx_std_webzero__cut_bytes), v_str_lit("_drop_bytes"), v_fn(&fob_c_imx_std_webzero__drop_bytes), v_str_lit("_status_text"), v_fn(&fob_c_imx_std_webzero__status_text), v_str_lit("_ext_of"), v_fn(&fob_c_imx_std_webzero__ext_of), v_str_lit("_mime_of"), v_fn(&fob_c_imx_std_webzero__mime_of), v_str_lit("_chain"), v_fn(&fob_c_imx_std_webzero__chain), v_str_lit("_match"), v_fn(&fob_c_imx_std_webzero__match), v_str_lit("_try_static"), v_fn(&fob_c_imx_std_webzero__try_static), v_str_lit("_builtin"), v_fn(&fob_c_imx_std_webzero__builtin), v_str_lit("_dispatch"), v_fn(&fob_c_imx_std_webzero__dispatch), v_str_lit("_parse_query"), v_fn(&fob_c_imx_std_webzero__parse_query), v_str_lit("_parse_cookies"), v_fn(&fob_c_imx_std_webzero__parse_cookies), v_str_lit("_parse_form"), v_fn(&fob_c_imx_std_webzero__parse_form), v_str_lit("_trim_fast"), v_fn(&fob_c_imx_std_webzero__trim_fast), v_str_lit("_split_first"), v_fn(&fob_c_imx_std_webzero__split_first), v_str_lit("_read_request"), v_fn(&fob_c_imx_std_webzero__read_request), v_str_lit("_render_response"), v_fn(&fob_c_imx_std_webzero__render_response), v_str_lit("_count_response"), v_fn(&fob_c_imx_std_webzero__count_response), v_str_lit("_write_response"), v_fn(&fob_c_imx_std_webzero__write_response), v_str_lit("_keep_alive"), v_fn(&fob_c_imx_std_webzero__keep_alive), v_str_lit("_serve_conn"), v_fn(&fob_c_imx_std_webzero__serve_conn), v_str_lit("_parse_buf"), v_fn(&fob_c_imx_std_webzero__parse_buf), v_str_lit("_drain"), v_fn(&fob_c_imx_std_webzero__drain), v_str_lit("_mk_worker"), v_fn(&fob_c_imx_std_webzero__mk_worker)));
g_cur_line = 2305;g_json = rt_module_new(v_str_lit("std.json"), rt_dict_of(16, v_str_lit("parse"), v_fn(&fob_c_imx_std_json_parse), v_str_lit("stringify"), v_fn(&fob_c_imx_std_json_stringify), v_str_lit("try_parse"), v_fn(&fob_c_imx_std_json_try_parse), v_str_lit("is_valid"), v_fn(&fob_c_imx_std_json_is_valid), v_str_lit("get"), v_fn(&fob_c_imx_std_json_get), v_str_lit("keys_of"), v_fn(&fob_c_imx_std_json_keys_of), v_str_lit("has"), v_fn(&fob_c_imx_std_json_has), v_str_lit("array_len"), v_fn(&fob_c_imx_std_json_array_len), v_str_lit("merge"), v_fn(&fob_c_imx_std_json_merge), v_str_lit("quote"), v_fn(&fob_c_imx_std_json_quote), v_str_lit("dumps"), v_fn(&fob_c_imx_std_json_dumps), v_str_lit("compact"), v_fn(&fob_c_imx_std_json_compact), v_str_lit("dump"), v_fn(&fob_c_imx_std_json_dump), v_str_lit("has_key"), v_fn(&fob_c_imx_std_json_has_key), v_str_lit("pad_of"), v_fn(&fob_c_imx_std_json_pad_of), v_str_lit("dump_level"), v_fn(&fob_c_imx_std_json_dump_level)));
g_cur_line = 2325;g_imx_std_storezero___noop = v_int(0);
g_cur_line = 2327;g_cur_line = 2331;g_cur_line = 2352;g_cur_line = 2360;g_cur_line = 2364;g_cur_line = 2380;g_cur_line = 2414;g_cur_line = 2428;g_cur_line = 2442;g_cur_line = 2459;g_cur_line = 2464;g_cur_line = 2468;g_cur_line = 2482;g_cur_line = 2512;g_cur_line = 2530;g_cur_line = 2563;g_cur_line = 2588;g_cur_line = 2595;g_cur_line = 2608;g_db0 = rt_module_new(v_str_lit("std.storezero"), rt_dict_of(19, v_str_lit("open_store"), v_fn(&fob_c_imx_std_storezero_open_store), v_str_lit("insert"), v_fn(&fob_c_imx_std_storezero_insert), v_str_lit("all"), v_fn(&fob_c_imx_std_storezero_all), v_str_lit("count"), v_fn(&fob_c_imx_std_storezero_count), v_str_lit("get"), v_fn(&fob_c_imx_std_storezero_get), v_str_lit("find"), v_fn(&fob_c_imx_std_storezero_find), v_str_lit("page"), v_fn(&fob_c_imx_std_storezero_page), v_str_lit("update"), v_fn(&fob_c_imx_std_storezero_update), v_str_lit("remove"), v_fn(&fob_c_imx_std_storezero_remove), v_str_lit("compact"), v_fn(&fob_c_imx_std_storezero_compact), v_str_lit("stats"), v_fn(&fob_c_imx_std_storezero_stats), v_str_lit("__noop"), g_imx_std_storezero___noop, v_str_lit("mutex"), v_fn(&fob_c_imx_std_storezero_mutex), v_str_lit("_split"), v_fn(&fob_c_imx_std_storezero__split), v_str_lit("_path"), v_fn(&fob_c_imx_std_storezero__path), v_str_lit("_maxid"), v_fn(&fob_c_imx_std_storezero__maxid), v_str_lit("_load"), v_fn(&fob_c_imx_std_storezero__load), v_str_lit("_save"), v_fn(&fob_c_imx_std_storezero__save), v_str_lit("_copy"), v_fn(&fob_c_imx_std_storezero__copy)));
g_cur_line = 2609;g_json = rt_module_new(v_str_lit("std.json"), rt_dict_of(16, v_str_lit("parse"), v_fn(&fob_c_imx_std_json_parse), v_str_lit("stringify"), v_fn(&fob_c_imx_std_json_stringify), v_str_lit("try_parse"), v_fn(&fob_c_imx_std_json_try_parse), v_str_lit("is_valid"), v_fn(&fob_c_imx_std_json_is_valid), v_str_lit("get"), v_fn(&fob_c_imx_std_json_get), v_str_lit("keys_of"), v_fn(&fob_c_imx_std_json_keys_of), v_str_lit("has"), v_fn(&fob_c_imx_std_json_has), v_str_lit("array_len"), v_fn(&fob_c_imx_std_json_array_len), v_str_lit("merge"), v_fn(&fob_c_imx_std_json_merge), v_str_lit("quote"), v_fn(&fob_c_imx_std_json_quote), v_str_lit("dumps"), v_fn(&fob_c_imx_std_json_dumps), v_str_lit("compact"), v_fn(&fob_c_imx_std_json_compact), v_str_lit("dump"), v_fn(&fob_c_imx_std_json_dump), v_str_lit("has_key"), v_fn(&fob_c_imx_std_json_has_key), v_str_lit("pad_of"), v_fn(&fob_c_imx_std_json_pad_of), v_str_lit("dump_level"), v_fn(&fob_c_imx_std_json_dump_level)));
g_cur_line = 2632;g_imx_std_authzero_K256 = rt_arr_of(64, v_int(0x428a2f98), v_int(0x71374491), v_int(0xb5c0fbcf), v_int(0xe9b5dba5), v_int(0x3956c25b), v_int(0x59f111f1), v_int(0x923f82a4), v_int(0xab1c5ed5), v_int(0xd807aa98), v_int(0x12835b01), v_int(0x243185be), v_int(0x550c7dc3), v_int(0x72be5d74), v_int(0x80deb1fe), v_int(0x9bdc06a7), v_int(0xc19bf174), v_int(0xe49b69c1), v_int(0xefbe4786), v_int(0x0fc19dc6), v_int(0x240ca1cc), v_int(0x2de92c6f), v_int(0x4a7484aa), v_int(0x5cb0a9dc), v_int(0x76f988da), v_int(0x983e5152), v_int(0xa831c66d), v_int(0xb00327c8), v_int(0xbf597fc7), v_int(0xc6e00bf3), v_int(0xd5a79147), v_int(0x06ca6351), v_int(0x14292967), v_int(0x27b70a85), v_int(0x2e1b2138), v_int(0x4d2c6dfc), v_int(0x53380d13), v_int(0x650a7354), v_int(0x766a0abb), v_int(0x81c2c92e), v_int(0x92722c85), v_int(0xa2bfe8a1), v_int(0xa81a664b), v_int(0xc24b8b70), v_int(0xc76c51a3), v_int(0xd192e819), v_int(0xd6990624), v_int(0xf40e3585), v_int(0x106aa070), v_int(0x19a4c116), v_int(0x1e376c08), v_int(0x2748774c), v_int(0x34b0bcb5), v_int(0x391c0cb3), v_int(0x4ed8aa4a), v_int(0x5b9cca4f), v_int(0x682e6ff3), v_int(0x748f82ee), v_int(0x78a5636f), v_int(0x84c87814), v_int(0x8cc70208), v_int(0x90befffa), v_int(0xa4506ceb), v_int(0xbef9a3f7), v_int(0xc67178f2));
g_cur_line = 2643;g_imx_std_authzero_B64 = v_str_lit("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_");
g_cur_line = 2644;g_imx_std_authzero_MIME_LIB = v_str_lit("C:/Windows/System32/msvcrt.dll");
g_cur_line = 2648;g_cur_line = 2652;g_cur_line = 2662;g_cur_line = 2669;g_cur_line = 2699;g_cur_line = 2731;g_cur_line = 2746;g_cur_line = 2751;g_cur_line = 2761;g_cur_line = 2775;g_cur_line = 2787;g_cur_line = 2807;g_cur_line = 2884;g_cur_line = 2888;g_cur_line = 2894;g_cur_line = 2922;g_cur_line = 2926;g_cur_line = 2932;g_cur_line = 2958;g_cur_line = 2964;g_cur_line = 2969;g_cur_line = 2983;g_cur_line = 3005;g_cur_line = 3020;g_cur_line = 3032;g_cur_line = 3040;g_cur_line = 3046;g_cur_line = 3074;g_cur_line = 3078;g_cur_line = 3090;g_cur_line = 3123;g_cur_line = 3129;g_cur_line = 3134;g_cur_line = 3155;g_cur_line = 3193;g_az = rt_module_new(v_str_lit("std.authzero"), rt_dict_of(37, v_str_lit("sha256_hex"), v_fn(&fob_c_imx_std_authzero_sha256_hex), v_str_lit("sha256_hex_bytes"), v_fn(&fob_c_imx_std_authzero_sha256_hex_bytes), v_str_lit("sha256_bytes"), v_fn(&fob_c_imx_std_authzero_sha256_bytes), v_str_lit("hmac_hex"), v_fn(&fob_c_imx_std_authzero_hmac_hex), v_str_lit("hmac_hex_bytes"), v_fn(&fob_c_imx_std_authzero_hmac_hex_bytes), v_str_lit("hmac_bytes"), v_fn(&fob_c_imx_std_authzero_hmac_bytes), v_str_lit("pbkdf2_hex"), v_fn(&fob_c_imx_std_authzero_pbkdf2_hex), v_str_lit("pbkdf2_bytes"), v_fn(&fob_c_imx_std_authzero_pbkdf2_bytes), v_str_lit("password_hash"), v_fn(&fob_c_imx_std_authzero_password_hash), v_str_lit("password_check"), v_fn(&fob_c_imx_std_authzero_password_check), v_str_lit("const_eq"), v_fn(&fob_c_imx_std_authzero_const_eq), v_str_lit("rand_str"), v_fn(&fob_c_imx_std_authzero_rand_str), v_str_lit("rand_hex"), v_fn(&fob_c_imx_std_authzero_rand_hex), v_str_lit("rand_secret"), v_fn(&fob_c_imx_std_authzero_rand_secret), v_str_lit("b64url_encode"), v_fn(&fob_c_imx_std_authzero_b64url_encode), v_str_lit("b64url_decode"), v_fn(&fob_c_imx_std_authzero_b64url_decode), v_str_lit("b64url_encode_bytes"), v_fn(&fob_c_imx_std_authzero_b64url_encode_bytes), v_str_lit("b64url_decode_bytes"), v_fn(&fob_c_imx_std_authzero_b64url_decode_bytes), v_str_lit("token_sign"), v_fn(&fob_c_imx_std_authzero_token_sign), v_str_lit("token_verify"), v_fn(&fob_c_imx_std_authzero_token_verify), v_str_lit("K256"), g_imx_std_authzero_K256, v_str_lit("B64"), g_imx_std_authzero_B64, v_str_lit("MIME_LIB"), g_imx_std_authzero_MIME_LIB, v_str_lit("_u32"), v_fn(&fob_c_imx_std_authzero__u32), v_str_lit("_p2"), v_fn(&fob_c_imx_std_authzero__p2), v_str_lit("_rotr"), v_fn(&fob_c_imx_std_authzero__rotr), v_str_lit("_utf8_bytes"), v_fn(&fob_c_imx_std_authzero__utf8_bytes), v_str_lit("_utf8_str"), v_fn(&fob_c_imx_std_authzero__utf8_str), v_str_lit("_cat"), v_fn(&fob_c_imx_std_authzero__cat), v_str_lit("_hexd"), v_fn(&fob_c_imx_std_authzero__hexd), v_str_lit("_hex_of"), v_fn(&fob_c_imx_std_authzero__hex_of), v_str_lit("_hv"), v_fn(&fob_c_imx_std_authzero__hv), v_str_lit("_bytes_of_hex"), v_fn(&fob_c_imx_std_authzero__bytes_of_hex), v_str_lit("_pad"), v_fn(&fob_c_imx_std_authzero__pad), v_str_lit("_split"), v_fn(&fob_c_imx_std_authzero__split), v_str_lit("_b64v"), v_fn(&fob_c_imx_std_authzero__b64v), v_str_lit("_unix_now"), v_fn(&fob_c_imx_std_authzero__unix_now)));
g_cur_line = 3218;g_json = rt_module_new(v_str_lit("std.json"), rt_dict_of(16, v_str_lit("parse"), v_fn(&fob_c_imx_std_json_parse), v_str_lit("stringify"), v_fn(&fob_c_imx_std_json_stringify), v_str_lit("try_parse"), v_fn(&fob_c_imx_std_json_try_parse), v_str_lit("is_valid"), v_fn(&fob_c_imx_std_json_is_valid), v_str_lit("get"), v_fn(&fob_c_imx_std_json_get), v_str_lit("keys_of"), v_fn(&fob_c_imx_std_json_keys_of), v_str_lit("has"), v_fn(&fob_c_imx_std_json_has), v_str_lit("array_len"), v_fn(&fob_c_imx_std_json_array_len), v_str_lit("merge"), v_fn(&fob_c_imx_std_json_merge), v_str_lit("quote"), v_fn(&fob_c_imx_std_json_quote), v_str_lit("dumps"), v_fn(&fob_c_imx_std_json_dumps), v_str_lit("compact"), v_fn(&fob_c_imx_std_json_compact), v_str_lit("dump"), v_fn(&fob_c_imx_std_json_dump), v_str_lit("has_key"), v_fn(&fob_c_imx_std_json_has_key), v_str_lit("pad_of"), v_fn(&fob_c_imx_std_json_pad_of), v_str_lit("dump_level"), v_fn(&fob_c_imx_std_json_dump_level)));
g_cur_line = 3239;g_cur_line = 3251;g_cur_line = 3275;g_BASE = rt_exedir();
g_cur_line = 3276;g_DATA = ({ rt_trace_push("env_str", 3277); Val _tr = c_env_str(v_str_lit("IMPOR_DATA"), rt_add(g_BASE, v_str_lit("/data"))); rt_trace_pop(); _tr; });
g_cur_line = 3277;g_PORT = ({ rt_trace_push("env_num", 3278); Val _tr = c_env_num(v_str_lit("IMPOR_PORT"), v_int(8090)); rt_trace_pop(); _tr; });
g_cur_line = 3278;g_WORKERS = ({ rt_trace_push("env_num", 3279); Val _tr = c_env_num(v_str_lit("IMPOR_WORKERS"), v_int(1)); rt_trace_pop(); _tr; });
g_cur_line = 3279;g_RATE = ({ rt_trace_push("env_num", 3280); Val _tr = c_env_num(v_str_lit("IMPOR_RATE"), v_int(600)); rt_trace_pop(); _tr; });
g_cur_line = 3280;g_MODE = ({ rt_trace_push("env_str", 3282); Val _tr = c_env_str(v_str_lit("IMPOR_MODE"), v_str_lit("ev")); rt_trace_pop(); _tr; });
g_cur_line = 3282;g_DB = ({ Val _ia172[1] = {g_DATA}; rt_method(g_db0, "open_store", _ia172, 1); });
g_cur_line = 3284;g_SECRET = ({ rt_trace_push("env_str", 3285); Val _tr = c_env_str(v_str_lit("IMPOR_SECRET"), v_str_lit("")); rt_trace_pop(); _tr; });
g_cur_line = 3285;if (rt_truth(rt_cmp(rt_len(g_SECRET), v_int(0), "=="))) {
g_cur_line = 3286;g_sf = rt_add(g_DATA, v_str_lit("/secret.txt"));
g_cur_line = 3287;if (rt_truth(rt_fileexists(g_sf))) {
g_cur_line = 3288;g_SECRET = rt_trim(rt_fileread(g_sf));
}
else {
g_cur_line = 3290;g_SECRET = ({ Val _ia173[1] = {v_int(48)}; rt_method(g_az, "rand_secret", _ia173, 1); });
g_cur_line = 3291;rt_filewrite(g_sf, g_SECRET);
}
}
g_cur_line = 3297;g_cur_line = 3309;g_cur_line = 3317;g_cur_line = 3327;g_cur_line = 3347;g_cur_line = 3368;g_cur_line = 3382;g_cur_line = 3410;g_cur_line = 3434;g_cur_line = 3445;g_cur_line = 3457;g_cur_line = 3485;g_cur_line = 3499;g_cur_line = 3503;g_cur_line = 3510;g_app = rt_method(g_web, "app", 0, 0);
g_cur_line = 3511;rt_arr_set(g_app, v_str_lit("name"), v_str_lit("backend-zero"));
g_cur_line = 3513;({ Val _ia234[2] = {g_app, ({ Val _ia233[1] = {v_str_lit("")}; rt_method(g_web, "cors", _ia233, 1); })}; rt_method(g_web, "use", _ia234, 2); });
g_cur_line = 3514;({ Val _ia236[2] = {g_app, ({ Val _ia235[2] = {g_RATE, v_int(60000)}; rt_method(g_web, "ratelimit", _ia235, 2); })}; rt_method(g_web, "use", _ia236, 2); });
g_cur_line = 3516;({ Val _ia237[3] = {g_app, v_str_lit("/"), v_fn(&fob_c_h_index)}; rt_method(g_web, "get", _ia237, 3); });
g_cur_line = 3517;({ Val _ia238[3] = {g_app, v_str_lit("/api/stats"), v_fn(&fob_c_h_stats)}; rt_method(g_web, "get", _ia238, 3); });
g_cur_line = 3518;({ Val _ia239[3] = {g_app, v_str_lit("/api/register"), v_fn(&fob_c_h_register)}; rt_method(g_web, "post", _ia239, 3); });
g_cur_line = 3519;({ Val _ia240[3] = {g_app, v_str_lit("/api/login"), v_fn(&fob_c_h_login)}; rt_method(g_web, "post", _ia240, 3); });
g_cur_line = 3520;({ Val _ia241[3] = {g_app, v_str_lit("/api/me"), v_fn(&fob_c_h_me)}; rt_method(g_web, "get", _ia241, 3); });
g_cur_line = 3521;({ Val _ia242[3] = {g_app, v_str_lit("/api/notes"), v_fn(&fob_c_h_list)}; rt_method(g_web, "get", _ia242, 3); });
g_cur_line = 3522;({ Val _ia243[3] = {g_app, v_str_lit("/api/notes"), v_fn(&fob_c_h_create)}; rt_method(g_web, "post", _ia243, 3); });
g_cur_line = 3523;({ Val _ia244[3] = {g_app, v_str_lit("/api/notes/:id"), v_fn(&fob_c_h_get_note)}; rt_method(g_web, "get", _ia244, 3); });
g_cur_line = 3524;({ Val _ia245[3] = {g_app, v_str_lit("/api/notes/:id"), v_fn(&fob_c_h_update_note)}; rt_method(g_web, "put", _ia245, 3); });
g_cur_line = 3525;({ Val _ia246[3] = {g_app, v_str_lit("/api/notes/:id"), v_fn(&fob_c_h_delete_note)}; rt_method(g_web, "delete", _ia246, 3); });
g_cur_line = 3527;({ Val _ia247[3] = {g_app, v_str_lit("/static"), rt_add(g_BASE, v_str_lit("/public"))}; rt_method(g_web, "mount", _ia247, 3); });
g_cur_line = 3532;g_cur_line = 3535;g_cur_line = 3538;g_cur_line = 3542;if (rt_truth(rt_cmp(({ rt_trace_push("env_num", 3542); Val _tr = c_env_num(v_str_lit("IMPOR_DEBUG"), v_int(0)); rt_trace_pop(); _tr; }), v_int(1), "=="))) {
g_cur_line = 3543;({ Val _ia251[3] = {g_app, v_str_lit("/__ping"), v_fn(&fob_c_h_ping)}; rt_method(g_web, "get", _ia251, 3); });
g_cur_line = 3544;({ Val _ia252[3] = {g_app, v_str_lit("/__mem"), v_fn(&fob_c_h_mem)}; rt_method(g_web, "get", _ia252, 3); });
g_cur_line = 3545;({ Val _ia253[3] = {g_app, v_str_lit("/__gc"), v_fn(&fob_c_h_gc)}; rt_method(g_web, "get", _ia253, 3); });
g_cur_line = 3546;Val _pv83 = v_str_lit("诊断路由已开启：/__ping /__mem /__gc");
rt_print_val(_pv83); rt_print_nl();
}
g_cur_line = 3551;if (rt_truth(rt_cmp(({ rt_trace_push("env_num", 3551); Val _tr = c_env_num(v_str_lit("IMPOR_LOG"), v_int(1)); rt_trace_pop(); _tr; }), v_int(0), "=="))) {
g_cur_line = 3552;rt_arr_set(g_app, v_str_lit("log"), v_bool(0));
}
g_cur_line = 3555;Val _pv84 = rt_add(v_str_lit("数据目录："), g_DATA);
rt_print_val(_pv84); rt_print_nl();
g_cur_line = 3565;g_GC_EVERY = ({ rt_trace_push("env_num", 3566); Val _tr = c_env_num(v_str_lit("IMPOR_GC_EVERY"), v_int(0)); rt_trace_pop(); _tr; });
g_cur_line = 3566;if (rt_truth(rt_cmp(g_GC_EVERY, v_int(0), ">"))) {
g_cur_line = 3567;Val _pv85 = rt_add(rt_add(v_str_lit("注意：IMPOR_GC_EVERY="), rt_tostr(g_GC_EVERY)), v_str_lit(" 是实验性的，实测会丢在途应答（见 README「内存与 GC」）"));
rt_print_val(_pv85); rt_print_nl();
}
g_cur_line = 3569;if (rt_truth(rt_cmp(g_MODE, v_str_lit("blocking"), "=="))) {
g_cur_line = 3571;({ Val _ia254[3] = {g_app, v_str_lit("127.0.0.1"), g_PORT}; rt_method(g_web, "serve_blocking", _ia254, 3); });
}
else {
g_cur_line = 3573;({ Val _ia255[4] = {g_app, v_str_lit("127.0.0.1"), g_PORT, rt_dict_of(3, v_str_lit("max_conns"), v_int(256), v_str_lit("idle_ms"), v_int(60000), v_str_lit("gc_every"), g_GC_EVERY)}; rt_method(g_web, "serve_ev", _ia255, 4); });
}
    return 0;
}
