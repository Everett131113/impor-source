/* imp_vm.c —— 字节码虚拟机主循环
 *
 * 主循环的结构是「一个派发表 + 每条指令一个标号」，指令体只写一遍：
 * 有 computed goto 时 `goto *tab[op]` 直接跳标号；没有时退回到
 * `dispatch:` 处的 switch 跳表，再 goto 同一批标号。
 * 两条路共用指令体，不会出现「优化路径和兼容路径行为不一致」。
 */
#include "imp_parse.h"
#include "imp_vm.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#if defined(_WIN32)
#include <windows.h>   /* TlsAlloc / TlsGetValue：工作线程的 ImpVm 指针 */
#endif

#include "imp_obj.h"
#include "imp_cjson.h"
#include "imp_cregex.h"
#include "imp_thread.h"   /* 并发原语（thread / mutex / cond / atomic） */

/* imp_ctime.c：高精度计时 */
long long imp_now_us(void);
long long imp_now_ms(void);
double    imp_now_seconds(void);
double    imp_wall_seconds(void);
void      imp_sleep_ms(int ms);
#include "imp_set.h"
#include "imp_int.h"
#include "imp_ffi.h"             /* 通用 FFI：与自举侧 rt_ffi_* 同契约 */
#include "imp_bi_pack.h"         /* 内建扩展包：文件/字符串/数组/随机/时间五组 */   /* imp_int_to_str：大整数按十进制原样打印，不许借道 double */

#define VM_STACK_VALUES (1u << 20)     /* 8 MB 值栈：一次 malloc，永不搬家 */
#define VM_MAX_FRAMES   2048

typedef struct {
    ImpFunc *fn;
    uint32_t ip;
    ImpV    *base;      /* 局部槽位起点（= 形参第 0 个） */
} Frame;

static ImpV        g_globals = 0;

/* 异常处理器栈：每进一个 try 记一条（帧号、catch 起点、局部基址、栈深）。
 * 抛出时从这里回退——跨帧也是这么退的，所以函数里的 raise 能被调用方的 catch 接住 */
typedef struct {
    uint32_t fi;
    uint32_t ip;
    ImpV    *base;
    ImpV    *sp;
} TryFrame;

/* 2026-12-19：把 VM 的执行状态（栈 / 帧 / 错误 / 异常帧 / 退出码）收进一个 ImpVm。
 * 目的与 GC 那次相同：真并行需要「每线程一份执行状态」，现在只有一个静态实例
 * g_vm，行为与重构前等价（不改逻辑，只改数据的名字）。
 * 共享数据（g_globals 脚本全局、g_bi 内建值、g_mods 模块表）和进程配置
 * （钩子 / 限额 / 目录 / 预算）留在外面 —— 那些本来就该跨线程共享。 */
typedef struct {
    ImpV       *stack;
    Frame      *frames;
    ImpVmStats  stats;
    char        err[1024];   /* 六段式错误要装「原因+为什么+修复+文档」四段，256 字节不够 */
    int         err_reported;/* 这条错已经打印过：同一条错只印一次 */
    /* 2026-12-19：错误的结构化副本。宿主（imp_embed）不能靠正则去抠 err[]
     * 里的中文，那等于把文案当协议——文案一改，宿主静默失效。 */
    char        err_code[8];
    int         err_line;
    char        err_exc[24];
    char        err_why[288];
    char        err_fix[288];
    int         line;        /* 当前指令所在行：给下标的越界/缺键/缺属性报错定位 */
    ImpV        default_init;/* __init__ 默认实现；注册为 GC 根：imp_gc_add_root(&g_vm.default_init) */
    TryFrame    try_[128];   /* 异常处理器栈（原 g_vm.try_） */
    int         ntry;
    ImpV       *sp_top;      /* 重入支持：内置函数回头调 VM 函数时的栈顶 */
    Frame      *frame_top;
    int         exit_flag;
    int         exit_code;
} ImpVm;

static ImpVm g_main_vm;   /* 主线程的执行状态；工作线程经 TLS 拿自己的 */

#if defined(_WIN32)
static DWORD g_tls_impvm = TLS_OUT_OF_INDEXES;
static ImpVm *vm_self(void)
{
    ImpVm *p;
    if (g_tls_impvm == TLS_OUT_OF_INDEXES) return &g_main_vm;
    p = (ImpVm *)TlsGetValue(g_tls_impvm);
    return p ? p : &g_main_vm;
}
#else
static ImpVm *vm_self(void) { return &g_main_vm; }
#endif

/* 2026-12-19：g_vm 不再是变量，而是「当前线程的 ImpVm」。
 * 主线程 TlsGetValue 未设置 → 回退 g_main_vm；工作线程在 spawn 时把
 * 自己的 ImpVm 指针塞进 TLS。宏化的代价是每次访问一次 TlsGetValue（实测 2.77 ns），
 * 换来实现零改动的每线程状态 —— 全文件 160 多处 g_vm.xxx 一个字都不用改。 */
#define g_vm (*vm_self())

/* ---------------- 5.18 嵌入钩子 ----------------
 * 四个静态量，默认全关。不注册时主循环只多一条 `if (g_watch)`，
 * CLI/imporc 的行为与改动前逐字节一致（conformance 144 用例是对账口径）。 */
static ImpOutHook      g_out_hook  = NULL;
static void           *g_out_ud    = NULL;
static ImpErrHook      g_err_hook  = NULL;
static void           *g_err_ud    = NULL;
static ImpHostCallHook g_host_hook = NULL;
static void           *g_host_ud   = NULL;
static volatile long long g_budget = 0;   /* 剩余指令数；<=0 不限 */
static volatile long long g_deadline_us = 0;  /* 墙钟截止（绝对微秒）；0 不限 */
static long long g_mem_limit   = 0;  /* E1022：堆字节上限；0 不限 */
static long long g_alloc_limit = 0;  /* E1024：单次分配字节上限；0 不限 */
static long long g_out_limit   = 0;  /* E1023：输出字节上限；0 不限 */
static long long g_out_used    = 0;  /* 已经写出去的字节数 */
static long long       g_tick = 0;        /* 时间检查的节流计数器 */
static char            g_script_dir[400] = "";  /* 主脚本所在目录（带尾部斜杠），import 优先在这里找 */
/* 正在执行的模块所在目录（带尾斜杠）。包内多模块（lib/multi/multi.impor 里
 * import multi_util）靠它解析：搜索根再多也枚举不到「当前模块的邻居」，
 * 因为包的目录名是任意的。只在 import 搜索与模块执行期间生效，不动相对文件操作。 */
static char            g_mod_dir[400] = "";

/* 模块命名空间登记表：vm_subscr 靠它把「模块里没这个名字」（E1010）
 * 与「普通字典缺键」（E1004）分开报 —— 两者都是「键不存在」，
 * 但对用户来说是两种完全不同的错误，码不能混。 */
#define IMP_MAX_MODS 64
/* 存 ImpV 而不是 void*：每张模块表都要当 GC 根注册（见 mod_register）。
 * 以前这里是 void*，模块表除了自己没人引用 —— 主程序只把模块挂在某个全局名上，
 * 一旦那个名字被重新赋值或临时值出栈，整张模块表就成垃圾：GC 收掉之后
 * 模块函数里任何一次「读自己的全局」都是野指针，表现为进程段错误 0xC0000005
 * （httpdbin 的 serve 里 __fds/__mw 全在模块表上，第一次 gc() 之后必崩）。 */
static ImpV  g_mods[IMP_MAX_MODS];
static int   g_nmods = 0;

static int is_module_dict(ImpV v)
{
    int i;
    void *p;
    if (!imp_v_is_ptr(v)) return 0;
    p = imp_v_as_ptr(v);
    for (i = 0; i < g_nmods; i++) if (imp_v_as_ptr(g_mods[i]) == p) return 1;
    return 0;
}

static void mod_register(ImpV v)
{
    if (!imp_v_is_ptr(v)) return;
    if (g_nmods >= IMP_MAX_MODS) return;
    g_mods[g_nmods] = v;
    /* 模块表是长生命周期对象：语义上等同「进程级全局」，必须显式保根。
     * 返回 0 只代表根槽位满了（会打印诊断），并不代表模块不能用。 */
    imp_gc_add_root(&g_mods[g_nmods]);
    g_nmods++;
}
static volatile int    g_break    = 0;    /* 0 正常 / 1 预算用尽 / 2 宿主急停 */
static volatile int    g_watch    = 0;    /* 0 = 主循环不做任何嵌入检查 */

void imp_vm_set_out_hook(ImpOutHook fn, void *ud) { g_out_hook = fn; g_out_ud = ud; }
void imp_vm_set_err_hook(ImpErrHook fn, void *ud) { g_err_hook = fn; g_err_ud = ud; }
void imp_vm_set_host_hook(ImpHostCallHook fn, void *ud) { g_host_hook = fn; g_host_ud = ud; }

void imp_vm_set_budget(long long instructions)
{
    g_budget = instructions;
    g_watch = (instructions > 0 || g_deadline_us || g_break) ? 1 : 0;
}
long long imp_vm_budget_left(void) { return g_budget; }
void imp_vm_set_deadline_us(long long abs_us)
{
    g_deadline_us = abs_us > 0 ? abs_us : 0;
    g_watch = (g_budget > 0 || abs_us > 0 || g_break) ? 1 : 0;
}
static void vm_alloc_overflow(size_t want);   /* 定义在 set_rt_error 之后 */

/* 主脚本路径 → 目录（带尾部斜杠），让 import 先在同目录找。
 * 自举后端一直是「脚本目录优先」，VM 以前只认 cwd，同目录的模块会报 E1015。 */
void imp_vm_set_script_path(const char *path)
{
    const char *slash = NULL;
    const char *p;
    size_t n;
    if (!path) { g_script_dir[0] = 0; return; }
    for (p = path; *p; p++) if (*p == '/' || *p == '\\') slash = p;
    if (!slash) { g_script_dir[0] = 0; return; }
    n = (size_t)(slash - path) + 1;
    if (n >= sizeof(g_script_dir)) n = sizeof(g_script_dir) - 1;
    memcpy(g_script_dir, path, n);
    g_script_dir[n] = 0;
}

/* 内存/单次分配上限只靠主循环里的检查点兑现，所以顺手把 g_watch 打开：
 * 否则只给 --max-mem 不给 --max-steps 时 g_watch 一直是 0，检查点整块被跳过，
 * 预算等于没设（实测 268MB 也不报 E1022）。 */
void imp_vm_set_mem_limit(long long bytes)
{
    g_mem_limit = bytes > 0 ? bytes : 0;
    if (g_mem_limit) g_watch = 1;
}
void imp_vm_set_alloc_limit(long long bytes)
{
    g_alloc_limit = bytes > 0 ? bytes : 0;
    if (g_alloc_limit) {
        g_watch = 1;
        /* 主循环检查点不看单次尺寸之外的时序，真正的闸门在分配器里（见 imp_alloc.h） */
        imp_alloc_set_single_limit((size_t)g_alloc_limit);
        imp_alloc_set_overflow_fn(vm_alloc_overflow);
    } else {
        imp_alloc_set_single_limit(0);
        imp_alloc_set_overflow_fn(NULL);
    }
}
void imp_vm_set_out_limit(long long bytes) { g_out_limit = bytes > 0 ? bytes : 0; }
long long imp_vm_out_used(void) { return g_out_used; }
void imp_vm_request_break(int reason) { g_break = reason > 0 ? reason : 2; g_watch = 1; }
int  imp_vm_break_reason(void) { return g_break; }

void imp_vm_clear_break(void)
{
    g_break = 0;
    g_tick = 0;
    g_nmods = 0;
    g_watch = (g_budget > 0 || g_deadline_us) ? 1 : 0;
}

/* 错误出口：注册了钩子就交给宿主，否则保持原来的 stderr/stdout 打印。 */
static void report_err(const char *msg)
{
    if (g_vm.err_reported) return;            /* 内层 vm_execute 印过的错，外层收尾别再复读 */
    g_vm.err_reported = 1;
    if (g_err_hook) { g_err_hook(msg, g_err_ud); return; }
    printf("[VM 错误] %s\n", msg);
}

/* 热重载时清掉上一次的全局符号：脚本重新编译后，顶层 var/def 会重新写入。
 * 旧的 dict 直接换掉——里面的函数对象属于上一版编译产物，不会再被调用。 */
void imp_vm_reset_globals(void)
{
    if (!g_globals) return;
    imp_gc_remove_root(&g_globals);
    g_globals = imp_dict_obj_new();
    imp_gc_add_root(&g_globals);
    /* 嵌入式宿主会把同一个 VM 反复 run：上一次停在某个模块里留下的
     * 「当前模块目录」必须清掉，否则下一次 import 先去了一个无关的目录。 */
    g_mod_dir[0] = 0;
}

/* 嵌入层用：把返回值转成字符串。实现在 to_str 定义之后。 */
ImpV imp_vm_value_to_str(ImpV v);

enum { BI_PRINT = 0, BI_LEN, BI_STR, BI_INT, BI_FLOAT, BI_ABS, BI_TYPE, BI_RANGE, BI_TO_STR,
       BI_MAP, BI_FILTER, BI_IMPORT, BI_DICT, BI_LIST,
       BI_SQRT, BI_FLOOR, BI_CEIL, BI_ROUND, BI_SIN, BI_COS, BI_TAN,
       BI_ASIN, BI_ACOS, BI_ATAN, BI_ATAN2, BI_EXP, BI_LOG, BI_LOG2, BI_LOG10,
       BI_POW, BI_MIN, BI_MAX, BI_HYPOT, BI_CHR, BI_ORD,
       BI_BAND, BI_BOR, BI_BXOR, BI_BNOT, BI_SHL, BI_SHR, BI_U32HEX,
       BI_DWIDTH, BI_DPAD,
       BI_READ_FILE, BI_WRITE_FILE, BI_APPEND_FILE, BI_FILE_EXISTS,
       BI_REMOVE_FILE, BI_GETENV, BI_FILE_SIZE, BI_JSON_PARSE, BI_JSON_DUMP,
       BI_REGEX_FIND, BI_REGEX_MATCH, BI_REGEX_FIND_ALL, BI_REGEX_SPLIT, BI_REGEX_REPLACE,
       BI_REGEX_SPANS, BI_STR_IS_ASCII,
       BI_NOW_US, BI_NOW_MS, BI_NOW_S, BI_WALL_S, BI_SLEEP_MS,
       BI_GC_COLLECT, BI_GC_LIVE_OBJECTS, BI_GC_LIVE_BYTES, BI_GC_CHECK,
       BI_GC_DISABLE, BI_GC_ENABLE, BI_GC_PENDING,
       BI_HOST_CALL,
       BI_EXPECT,          /* expect(实际, 期望[, 标签])：表驱动断言，失败 E1007 */
       BI_STRCUT,          /* strcut(s, a, b)：按码位切 [a, b)，lib/std 的扫描器全靠它 */
       BI_STRBYTE,         /* strbyte(s, i)：第 i 个码位的首字节值，越界给 0 */
       BI_TO_NUM,          /* to_num(x)：数字原样返回；字符串按「有没有小数点/e」进 int 或 float */
       BI_NUM, BI_TO_FLOAT,/* 上面那条的同义名（两端都认，语义逐条相同） */
        BI_NOOP,
        BI_EXIT,            /* exit(n)：结束当前脚本，退出码交给 CLI/宿主；不碰宿主进程 */
        BI_COPY,            /* copy(x)：list/dict/set 浅拷贝；不可变值原样返回 */
        BI_ARGS,            /* args()：真实脚本参数（不含脚本路径与预算开关） */
    BI_STRBYTES,        /* strbytes(s)：整串 UTF-8 字节，给成整数列表 */
    /* 通用 FFI：与自举侧 impor/c_runtime.c 的 rt_ffi_* 同契约（类型名同表、整数与浮点不混用） */
    BI_FFI_ALLOC,        /* ffi_alloc(n) → 缓冲区地址（真地址，与自举侧一致） */
    BI_FFI_ALLOC_STR,    /* ffi_alloc_str(s) → 缓冲区地址（带结尾 0） */
    BI_FFI_BUFFER_SIZE,  /* ffi_buffer_size(tok) → 字节数 */
    BI_FFI_READ_I64,     /* ffi_read_i64(tok[,off]) */
    BI_FFI_WRITE_I64,    /* ffi_write_i64(tok,v[,off]) */
    BI_FFI_READ_F64,     /* ffi_read_f64(tok[,off]) */
    BI_FFI_WRITE_F64,    /* ffi_write_f64(tok,v[,off]) */
    BI_FFI_READ_STR,     /* ffi_read_str(tok[,off])：读到 0 或缓冲结尾 */
    BI_FFI_WRITE_STR,    /* ffi_write_str(tok,s[,off])：写入但不写结尾 0 */
    BI_FFI_READ_STR_AT,  /* ffi_read_str_at(addr)：把任意地址当 C 字符串读 */
    BI_FFI_BUFFERS,      /* ffi_buffers()：已登记的块数 */
    BI_FFI_CALL,         /* ffi_call(lib, fn, args, ret, types[, cc]) */
    BI_MEM_GET8,         /* mem_get8(addr)：std.mem 的单字节读 */
    BI_MEM_PUT8,         /* mem_put8(addr, v) */
    BI_FFI_OPEN,         /* ffi_open(path)：加载库，返回路径当句柄（与自举侧一致） */
    BI_FFI_FREE,         /* ffi_free(addr)：释放一块受控缓冲区 */
    BI_FFI_RESET,        /* ffi_reset()：释放全部，返回释放块数 */
    /* ---- 并发原语（2026-12-19）：thread / mutex / cond / atomic ---- */
    BI_THREAD_SPAWN, BI_THREAD_JOIN, BI_THREAD_ALIVE, BI_THREAD_ID,
    BI_MUTEX_NEW, BI_MUTEX_LOCK, BI_MUTEX_UNLOCK, BI_MUTEX_TRYLOCK,
    BI_COND_NEW, BI_COND_WAIT, BI_COND_WAIT_MS, BI_COND_NOTIFY, BI_COND_NOTIFY_ALL,
    BI_ATOMIC_NEW, BI_ATOMIC_LOAD, BI_ATOMIC_STORE, BI_ATOMIC_ADD, BI_ATOMIC_SUB,
    BI_ATOMIC_EXCHANGE, BI_ATOMIC_CAS,
    /* ---- 内建面补齐（2026-12-19）：Python 后端已有、VM 缺失的同名内建 ----
     * 选的都是纯值语义、不依赖图形/进程环境的那批：文件、数组、时间、数学。
     * 名字与语义都照 builtins.py，两后端同一份业务脚本能直接搬。 */
    BI_DIV, BI_REMAP, BI_ANGLE, BI_ZIP, BI_WAIT, BI_READLN, BI_WRITELN,
    BI_COUNT };

static const char *g_bi_names[BI_COUNT] = {
    "print", "len", "str", "int", "float", "abs", "type", "range", "to_str",
    "map", "filter", "__import__", "__dict__", "__list__",
    "sqrt", "floor", "ceil", "round", "sin", "cos", "tan",
    "asin", "acos", "atan", "atan2", "exp", "log", "log2", "log10",
    "pow", "min", "max", "hypot", "chr", "ord",
    "band", "bor", "bxor", "bnot", "shl", "shr", "u32hex",
    "dwidth", "dpad",
    "read_file", "write_file", "append_file", "file_exists",
    "remove_file", "getenv", "file_size", "json_parse", "json_dump",
    "regex_find", "regex_match", "regex_find_all", "regex_split", "regex_replace",
    "regex_spans", "str_is_ascii",
    "now_us", "now_ms", "now_s", "wall_s", "sleep_ms",
    "gc_collect", "gc_live_objects", "gc_live_bytes", "gc_check",
    "gc_disable", "gc_enable", "gc_pending",
    "host_call",
    "expect",
    "strcut", "strbyte", "to_num", "num", "to_float",
    "__init__",
    "exit", "copy", "args", "strbytes",
    "ffi_alloc", "ffi_alloc_str", "ffi_buffer_size", "ffi_read_i64", "ffi_write_i64",
    "ffi_read_f64", "ffi_write_f64", "ffi_read_str", "ffi_write_str", "ffi_read_str_at",
    "ffi_buffers", "ffi_call", "mem_get8", "mem_put8",
    "ffi_open", "ffi_free", "ffi_reset",
    "thread_spawn", "thread_join", "thread_alive", "thread_id",
    "mutex_new", "mutex_lock", "mutex_unlock", "mutex_trylock",
    "cond_new", "cond_wait", "cond_wait_ms", "cond_notify", "cond_notify_all",
    "atomic_new", "atomic_load", "atomic_store", "atomic_add", "atomic_sub",
    "atomic_exchange", "atomic_cas",
    "div", "remap", "angle", "zip", "wait", "readln", "writeln"
};

static ImpV g_bi[BI_COUNT];

/* ---------- 脚本参数：args() ----------
 * 与自举侧 rt_args 同一口径：argv[0] 是脚本/产物自己，预算开关已被 CLI 摘走，
 * 所以这里只收到「真正的脚本参数」。宿主嵌入时（imp_embed）由宿主决定传什么。 */
static char **g_sargv = NULL;
static int g_sargc = 0;
void imp_vm_set_args(int argc, char **argv)
{
    g_sargc = (argc > 0) ? argc : 0;
    g_sargv = argv;
}

/* Windows 的 CRT argv 是 ANSI 代码页字节，Impor 字符串一律 UTF-8：
 * 不转换的话中文参数到脚本里就是乱码（tcc 路径、文件名都受影响）。 */
static ImpV vm_arg_str(const char *s)
{
#ifdef _WIN32
    /* 这两个 API 在本文件靠后还有一处声明（那里归路径处理用）；
       这里先局部声明，避免依赖声明顺序。CP_ACP = 0，CP_UTF8 = 65001。 */
    __declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned int cp, unsigned long flags,
        const char *src, int src_len, wchar_t *dst, int dst_len);
    __declspec(dllimport) int __stdcall WideCharToMultiByte(unsigned int cp, unsigned long flags,
        const wchar_t *src, int src_len, char *dst, int dst_len, const char *def, int *used);
    wchar_t w[4096];
    char u[8192];
    if (MultiByteToWideChar(0u, 0, s, -1, w, 4096) > 0 &&
        WideCharToMultiByte(65001u, 0, w, -1, u, (int)sizeof(u), NULL, NULL) > 0)
        return imp_str_new(u, strlen(u));
#endif
    return imp_str_new(s, strlen(s));
}

/* ---------- 窄桥用的小工具 ---------- */

static int vm_streq(ImpV s, const char *lit)
{
    size_t n = strlen(lit);
    if (!imp_v_is_ptr(s) || imp_obj_type(s) != IMP_OT_STR) return 0;
    if (imp_str_bytes(s) != n) return 0;
    return memcmp(imp_str_data(s), lit, n) == 0;
}

/* 任意整数值（立即数或大整数）→ int64；bool 也认，非数字返回 0。 */
static int vm_to_i64(ImpV v, int64_t *out)
{
    if (imp_int_is_any(v)) return imp_int_fits_i64(v, out);
    if (imp_v_is_bool(v)) { *out = imp_v_truthy(v) ? 1 : 0; return 1; }
    return 0;
}

/* ---------------- 小工具 ---------------- */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

const char *imp_vm_last_error(void) { return g_vm.err; }
void imp_vm_clear_error(void) { g_vm.err[0] = 0; g_vm.err_reported = 0; g_vm.err_code[0] = 0; }
const char *imp_vm_error_code(void) { return g_vm.err_code; }
int         imp_vm_error_line(void) { return g_vm.err_line; }
const char *imp_vm_error_exc(void)  { return g_vm.err_exc; }
const char *imp_vm_error_why(void)  { return g_vm.err_why; }
const char *imp_vm_error_fix(void)  { return g_vm.err_fix; }

/* 跨线程错误注入（imp_thread.c 的 join 用）。
 * 子线程自己 vm_error 时已经 report_err 打印过一次，这里把 err_reported 置 1，
 * 主线程的 vm_error 收尾就不会把同一条错再印一遍。 */
void imp_vm_set_error(const char *msg)
{
    if (!msg || !msg[0]) return;
    g_vm.err[0] = 0;
    g_vm.err_code[0] = 0;   /* 注入的是纯文本，没有码可说 —— 别让上一条的码冒充这条 */
    snprintf(g_vm.err, sizeof(g_vm.err), "%s", msg);
    g_vm.err_reported = 1;
}

/* 把扫根区间重新指回当前线程的栈。
 * 背景：g_heap.range_lo/hi 是进程级的一份，描述「哪个栈要扫」。
 * 工作线程跑完 VM 后如果不让出，主线程下一次 GC 就会去扫 worker 的栈；
 * 而 worker 的栈随后就被 free 了 —— 扫已释放内存 = 野指针读。 */
void imp_vm_refresh_range(void)
{
    if (!g_vm.stack) return;
    imp_gc_set_range(g_vm.stack, g_vm.sp_top ? g_vm.sp_top : g_vm.stack);
}
/* 宿主/CLI 想知道这条错是不是已经打过了，免得收尾再刷一遍同样的四段 */
int imp_vm_error_reported(void) { return g_vm.err_reported; }

/* ---------------- exit(n)：脚本级退出 ----------------
 * 自举侧 exit(n) 是进程级 rt_exit：C 后端产物本来就独占一个进程，没问题。
 * VM 经常被宿主嵌进去跑，直接 exit(3) 会连宿主一起带走，所以这里只置标志，
 * 主循环在下一个指令边界干净收束，退出码由 imp_vm_exit_code() 报给调用方。
 */
/* exit_flag / exit_code 由 static ImpVm g_vm 零初始化（0 = 未退出）。 */
int imp_vm_exited(void)    { return g_vm.exit_flag; }
int imp_vm_exit_code(void) { return g_vm.exit_code; }

static void set_err(const char *fmt, ...)
{
    va_list ap;
    if (g_vm.err[0]) return;              /* 只留第一个错，后面的多半是它的连锁反应 */
    g_vm.err_reported = 0;
    va_start(ap, fmt);
    vsnprintf(g_vm.err, sizeof(g_vm.err), fmt, ap);
    va_end(ap);
}

/* 六段式运行期错误：阶段 · 行号 · 异常名 · 一句话原因 · E 码 · 为什么 · 修复 · 文档锚点。
 * 字段清单来自 docs/错误码契约-20261216.md §3 结论一，一个都不能少：
 * 少了「为什么/修复」，用户只知道错了，不知道该改哪里；少了 E 码，文档锚点就断了。 */
static void set_rt_error(int line, const char *exc, const char *code,
                         const char *why, const char *fix, const char *fmt, ...)
{
    char what[240];
    va_list ap;
    if (g_vm.err[0]) return;
    g_vm.err_reported = 0;
    va_start(ap, fmt);
    vsnprintf(what, sizeof(what), fmt, ap);
    va_end(ap);
    snprintf(g_vm.err, sizeof(g_vm.err),
             "运行错误: 第%d行: %s: %s [%s]\n"
             "  为什么： %s\n"
             "  修复： %s\n"
             "  文档： docs/errors.md#%s",
             line, exc, what, code, why, fix, code);
    /* 同一套字段再存一份结构化的：文本给人看，结构给宿主 / 给编辑器 */
    snprintf(g_vm.err_code, sizeof(g_vm.err_code), "%s", code ? code : "");
    g_vm.err_line = line;
    snprintf(g_vm.err_exc, sizeof(g_vm.err_exc), "%s", exc ? exc : "");
    snprintf(g_vm.err_why, sizeof(g_vm.err_why), "%s", why ? why : "");
    snprintf(g_vm.err_fix, sizeof(g_vm.err_fix), "%s", fix ? fix : "");
}

ImpV imp_vm_globals(void) { return g_globals; }

/* 分配器在真正要块之前回调进来：错误定在当前行，主循环下一拍就收尾。
 * set_rt_error 自己只留第一个错，所以这里不用额外去重。 */
static void vm_alloc_overflow(size_t want)
{
    set_rt_error(g_vm.line, "AllocLimit", "E1024",
        "单次分配超过上限：一次就要了比允许值更多的内存。",
        "分块构建，或把 --max-alloc 调大。",
        "单次分配 %lld 字节，超过上限 %lld",
        (long long)want, g_alloc_limit);
    g_break = 1;
}

/* 自举侧的内建名与原生 VM 的历史命名不完全一致（fileread vs read_file，
 * json_decode vs json_parse …）。同一份 impor/std/*.impor 要在两边都能跑，
 * 就必须让两边认识同一批名字 —— 这张表只是换名字，不新增任何语义。
 * 只收「语义完全等价」的那些；参数单位不同的（sleep 秒 vs sleep_ms 毫秒）
 * 与需要真实现的（线程/原子/进程）不进这张表，避免看起来能跑、结果算错。 */
static const struct { const char *alias; const char *target; } g_bi_alias[] = {
    { "fileexists",  "file_exists" },
    { "fileread",    "read_file"   },
    { "filewrite",   "write_file"  },
    { "filesize",    "file_size"   },
    { "json_decode", "json_parse"  },
    { "json_encode", "json_dump"   },
    { "type_of",     "type"        },
    { "remove",      "remove_file" },   /* 自举 h_os_remove 与 remove_file 同为删文件 */
    { "gc",          "gc_collect"  },
    { NULL, NULL }
};

/* ---------- 名字笔误提示（E1008） ----------
 * 原来只说「检查拼写」，可真正的答案常常是「这个能力在扩展包里、名字叫别的」：
 * keys() 不存在，list_has / arrfind 在。这里对主表、别名表、扩展包三处名字
 * 各做一次编辑距离匹配，命中就追加「相近的名字」，把猜变成看。
 * 与浏览器审计层 playground/audit.js 的 closest() 同一套口径：短名字只认 1 步。 */
static int hint_dist(const char *a, size_t n, const char *b, size_t m)
{
    int prev[48], cur[48];
    size_t i, j;
    if (n >= 48 || m >= 48) return 99;
    for (j = 0; j <= m; j++) prev[j] = (int)j;
    for (i = 1; i <= n; i++) {
        int d1, d2, d3, best;
        cur[0] = (int)i;
        for (j = 1; j <= m; j++) {
            int cost = (a[i - 1] == b[j - 1]) ? 0 : 1;
            d1 = prev[j] + 1;
            d2 = cur[j - 1] + 1;
            d3 = prev[j - 1] + cost;
            best = d1 < d2 ? d1 : d2;
            cur[j] = best < d3 ? best : d3;
        }
        for (j = 0; j <= m; j++) prev[j] = cur[j];
    }
    return prev[m];
}

typedef struct { const char *n; int d; } ImpHintHit;

static void hint_try(const char *cand, const char *name, size_t len, int limit,
                     ImpHintHit *hits, int *nh)
{
    int d, k;
    size_t cl;
    if (!cand || !cand[0]) return;
    cl = strlen(cand);
    if (cl == len && memcmp(cand, name, len) == 0) return;   /* 就是它自己 */
    d = hint_dist(name, len, cand, cl);
    if (d > limit) return;
    for (k = 0; k < *nh; k++)
        if (strcmp(hits[k].n, cand) == 0) return;            /* 同名（别名撞主表） */
    if (*nh < 8) { hits[*nh].n = cand; hits[*nh].d = d; (*nh)++; }
}

static void name_hint(const char *name, size_t len, char *buf, size_t cap)
{
    ImpHintHit hits[8];
    int nh = 0, i, j, k;
    int limit = (len >= 5) ? 2 : 1;
    size_t used;
    int pk = imp_bi_pack_count();

    for (i = 0; i < BI_COUNT; i++) hint_try(g_bi_names[i], name, len, limit, hits, &nh);
    for (i = 0; g_bi_alias[i].alias; i++) {
        hint_try(g_bi_alias[i].alias, name, len, limit, hits, &nh);
        hint_try(g_bi_alias[i].target, name, len, limit, hits, &nh);
    }
    for (i = 0; i < pk; i++) hint_try(imp_bi_pack_name(i), name, len, limit, hits, &nh);
    if (!nh) return;
    /* 按距离插排，最多列三个 */
    for (i = 1; i < nh; i++) {
        ImpHintHit t = hits[i];
        for (j = i - 1; j >= 0 && hits[j].d > t.d; j--) hits[j + 1] = hits[j];
        hits[j + 1] = t;
    }
    used = strlen(buf);
    if (used + 32 >= cap) return;
    snprintf(buf + used, cap - used, "\n  相近的名字：");
    for (k = 0; k < nh && k < 3; k++) {
        used = strlen(buf);
        if (used + 40 >= cap) break;
        snprintf(buf + used, cap - used, "%s%s", k ? "、" : "", hits[k].n);
    }
}
ImpV imp_builtin_lookup(const char *name, size_t len)
{
    int i;
    for (i = 0; i < BI_COUNT; i++) {
        size_t n = strlen(g_bi_names[i]);
        if (n == len && memcmp(g_bi_names[i], name, len) == 0) return g_bi[i];
    }
    for (i = 0; g_bi_alias[i].alias; i++) {
        if (strlen(g_bi_alias[i].alias) == len && memcmp(g_bi_alias[i].alias, name, len) == 0) {
            const char *t = g_bi_alias[i].target;
            int j;
            for (j = 0; j < BI_COUNT; j++)
                if (strcmp(g_bi_names[j], t) == 0) return g_bi[j];
        }
    }
    /* 扩展包：五组内建走 id 偏移，主表一行没动 */
    {
        int k = imp_bi_pack_lookup(name, len);
        if (k >= 0) return imp_bi_pack_value(k);
    }
    return imp_v_nil();
}

ImpV imp_vm_get_global(const char *name, size_t len)
{
    ImpV out = 0;
    if (!g_globals) return imp_v_nil();
    if (imp_dict_obj_get(g_globals, name, len, &out)) return out;
    return imp_builtin_lookup(name, len);
}

int imp_vm_set_global(const char *name, size_t len, ImpV v)
{
    if (!g_globals) return -1;
    return imp_dict_obj_set(g_globals, name, len, v);
}

void imp_vm_stats(ImpVmStats *out) { if (out) *out = g_vm.stats; }

/* ---------------- 值 → 字符串 ---------------- */

/* 浮点转字符串：取能 strtod 还原的最短位数。
 * %.17g 会把 0.1 打成 0.10000000000000001，print 出来极难看；
 * Python 的做法也是最短往返。 */
static int fmt_double_short(char *buf, size_t cap, double d)
{
    /* 与自举 rt_fmt_double（impor/c_runtime.c）同一算法、同一阈值。
     * 不肯用 %g 的原因：Windows CRT 把指数打成 e-016（三位）、Linux 打 e-16，
     * 同一份脚本在两个平台打出两种样子；这个实现自己组串，跨 CRT 一致。
     * 顺带保住 -0.0（%.17g 会给 0.0，自举给 -0.0）与 1e15 的定点形式
     * （自举阈值是 exp10 >= 16 才切科学计数法）。 */
    char full[96];
    char digits[28];
    char cand[64];
    int p, exp10 = 0, neg = 0, dlen = 0;
    size_t dn = 0, k = 0, i;
    if (d != d) { snprintf(buf, cap, "nan"); return 3; }
    if (d == 0.0) {
        const char *z = (1.0 / d < 0) ? "-0.0" : "0.0";
        snprintf(buf, cap, "%s", z);
        return (int)strlen(buf);
    }
    if (d > 1.7976931348623157e308) { snprintf(buf, cap, "inf"); return 3; }
    if (d < -1.7976931348623157e308) { snprintf(buf, cap, "-inf"); return 4; }
    if (d < 0) { neg = 1; d = -d; }
    snprintf(full, sizeof full, "%.20e", d);
    {
        char *e = strchr(full, 'e');
        exp10 = e ? (int)atoi(e + 1) : 0;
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
        if (carry) {
            tdig[0] = '1';
            for (j = 1; j < p; j++) tdig[j] = '0';
            exp10 += 1;
        }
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
            dn = (size_t)p;
            while (dn > 1 && tdig[dn - 1] == '0') dn--;
            memcpy(digits, tdig, dn);
            digits[dn] = 0;
            break;
        }
        if (carry) exp10 -= 1;
    }
    if (p > 17) { snprintf(buf, cap, "%.17e", neg ? -d : d); return (int)strlen(buf); }
    if (neg && k + 1 < cap) buf[k++] = '-';
    if (exp10 < -4 || exp10 >= 16) {
        if (k + 1 < cap) buf[k++] = digits[0];
        if (dn > 1) {
            if (k + 1 < cap) buf[k++] = '.';
            for (i = 1; i < dn; i++) if (k + 1 < cap) buf[k++] = digits[i];
        }
        if (k + 4 < cap)
            k += (size_t)snprintf(buf + k, cap - k, "e%c%02d", exp10 < 0 ? '-' : '+',
                                  exp10 < 0 ? -exp10 : exp10);
    } else if (exp10 >= 0) {
        size_t ip = (size_t)(exp10 + 1);
        for (i = 0; i < ip; i++) if (k + 1 < cap) buf[k++] = (i < dn) ? digits[i] : '0';
        if (k + 1 < cap) buf[k++] = '.';
        if (dn > ip) {
            for (i = ip; i < dn; i++) if (k + 1 < cap) buf[k++] = digits[i];
        } else {
            if (k + 1 < cap) buf[k++] = '0';
        }
    } else {
        if (k + 1 < cap) buf[k++] = '0';
        if (k + 1 < cap) buf[k++] = '.';
        for (i = 0; i < (size_t)(-exp10 - 1); i++) if (k + 1 < cap) buf[k++] = '0';
        for (i = 0; i < dn; i++) if (k + 1 < cap) buf[k++] = digits[i];
    }
    if (k >= cap) k = cap - 1;
    buf[k] = 0;
    if (!strchr(buf, 'e')) {
        char *dot = strchr(buf, '.');
        if (dot) {
            char *end = buf + strlen(buf) - 1;
            while (end > dot + 1 && *end == '0') *end-- = 0;
        } else {
            size_t m2 = strlen(buf);
            if (m2 + 2 < cap) { buf[m2] = '.'; buf[m2 + 1] = '0'; buf[m2 + 2] = 0; }
        }
    }
    return (int)strlen(buf);
}

static ImpV to_str(ImpV v);
static ImpV to_repr(ImpV v);   /* 容器元素用 repr，裸值用 str */

#if defined(_WIN32)
/* 只声明要用的那个 API，省得把整个 windows.h 拽进来跟 tcc 的其他声明打架 */
__declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned int cp, unsigned long flags,
                                                        const char *s, int cb, wchar_t *out, int cch);
#define IMP_CP_UTF8 65001
static FILE *open_utf8(const char *path, const char *mode)
{
    wchar_t wp[1024], wm[16];
    if (MultiByteToWideChar(IMP_CP_UTF8, 0, path, -1, wp, 1024) <= 0) return NULL;
    if (MultiByteToWideChar(IMP_CP_UTF8, 0, mode, -1, wm, 16) <= 0) return NULL;
    return _wfopen(wp, wm);
}
static int remove_utf8(const char *path)
{
    wchar_t wp[1024];
    if (MultiByteToWideChar(IMP_CP_UTF8, 0, path, -1, wp, 1024) <= 0) return -1;
    return _wremove(wp);
}
#else
static FILE *open_utf8(const char *path, const char *mode) { return fopen(path, mode); }
static int remove_utf8(const char *path) { return remove(path); }
#endif

/* 单个码点的终端列宽：0 = 组合符/零宽，2 = 东亚宽字，其余 1 */
static int g_stats_on = 0;

static int dwidth_cp(uint32_t cp)
{
    if (cp == 0) return 0;
    if (cp < 32) return 0;
    if (cp < 0x1100) return 1;
    if (cp <= 0x115F) return 2;
    if (cp >= 0x2E80 && cp <= 0x303E) return 2;
    if (cp >= 0x3041 && cp <= 0x33FF) return 2;
    if (cp >= 0x3400 && cp <= 0x4DBF) return 2;
    if (cp >= 0x4E00 && cp <= 0x9FFF) return 2;
    if (cp >= 0xA000 && cp <= 0xA4CF) return 2;
    if (cp >= 0xAC00 && cp <= 0xD7A3) return 2;
    if (cp >= 0xF900 && cp <= 0xFAFF) return 2;
    if (cp >= 0xFE30 && cp <= 0xFE6F) return 2;
    if (cp >= 0xFF00 && cp <= 0xFF60) return 2;
    if (cp >= 0xFFE0 && cp <= 0xFFE6) return 2;
    if (cp >= 0x1F300 && cp <= 0x1F64F) return 2;
    if (cp >= 0x1F900 && cp <= 0x1F9FF) return 2;
    if (cp >= 0x20000 && cp <= 0x3FFFD) return 2;
    if (cp >= 0x0300 && cp <= 0x036F) return 0;
    if (cp >= 0x200B && cp <= 0x200F) return 0;
    return 1;
}

/* 字符串累加器：repr 里到处要拼，先攒再一次性造字符串，避免 O(n^2) */
typedef struct { char *p; size_t len, cap; } SBuf;

static void sb_init(SBuf *b)
{
    b->cap = 64;
    b->len = 0;
    b->p = (char *)malloc(b->cap);
    if (b->p) b->p[0] = 0;
}

static void sb_need(SBuf *b, size_t extra)
{
    size_t need = b->len + extra + 1;
    if (!b->p) return;
    if (need <= b->cap) return;
    while (b->cap < need) b->cap *= 2;
    {
        char *np = (char *)realloc(b->p, b->cap);
        if (!np) { free(b->p); b->p = NULL; b->len = 0; return; }
        b->p = np;
    }
}

static void sb_add(SBuf *b, const char *s, size_t n)
{
    if (!b->p) return;
    sb_need(b, n);
    if (!b->p) return;
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = 0;
}

static void sb_ch(SBuf *b, char c) { sb_add(b, &c, 1); }

static void sb_str(SBuf *b, ImpV s)
{
    if (imp_v_is_ptr(s) && imp_obj_type(s) == IMP_OT_STR)
        sb_add(b, imp_str_data(s), imp_str_bytes(s));
}

/* 字典的 repr：{k: v, ...}。超过 8 项就折叠，避免一个大表把终端刷穿 */
/* 异常实例取字段：先看实例自己的字段（new 带实参按声明顺序填进去的），
 * 没有再退回类成员（默认值）。以前只看类成员，str(e) 永远是「类型: 」后面空着 */
static int inst_field(ImpV inst, const char *k, size_t kl, ImpV *out)
{
    ImpInstO *io;
    if (!imp_v_is_ptr(inst) || imp_obj_type(inst) != IMP_OT_INST) return 0;
    io = (ImpInstO *)imp_v_as_ptr(inst);
    if (imp_v_is_ptr(io->fields) && imp_obj_type(io->fields) == IMP_OT_DICT &&
        imp_dict_obj_get(io->fields, k, kl, out)) return 1;
    return imp_class_lookup(io->cls, k, kl, out);
}

static ImpV to_str_dict(ImpV v)
{
    ImpDictO *d = (ImpDictO *)imp_v_as_ptr(v);
    SBuf b;
    size_t cursor = 0, klen;
    const char *k;
    int64_t val;
    int first = 1, count = 0;
    ImpV out;
    if (!d) return imp_str_new("{}", 2);
    sb_init(&b);
    if (!b.p) return imp_str_new("{}", 2);
    sb_ch(&b, '{');
    while (imp_dict_iter(&d->d, &cursor, &k, &klen, &val)) {
        ImpV kv = (ImpV)(uint64_t)val;
        if (!first) { sb_add(&b, ", ", 2); }
        first = 0;
        if (count >= 8) { sb_add(&b, "...", 3); break; }
        /* 5.18.18: 键写成 'k' 带引号。以前这里是裸键名，于是同一份字典
           自举编译器打印 {'a': 1}、原生核心打印 {a: 1}，两套后端两个样子。
           取带引号的那种：它才是能粘回源码的 repr，也和自举侧 rt_repr 一致。 */
        {
            size_t ki, kn = klen < 64 ? klen : 64;
            sb_ch(&b, '\'');
            for (ki = 0; ki < kn; ki++) {
                char ch = k[ki];
                if (ch == '\'' || ch == '\\') sb_ch(&b, '\\');
                sb_ch(&b, ch);
            }
            sb_ch(&b, '\'');
        }
        sb_add(&b, ": ", 2);
        sb_str(&b, to_repr(kv));
        count++;
    }
    sb_ch(&b, '}');
    out = imp_str_new(b.p, b.len);
    free(b.p);
    return out;
}

/* 容器元素的 repr：字符串带单引号并转义（与自举 rt_repr 同一套转义）。
 * 裸字符串用 str()，容器里必须用 repr()：否则 print(["a"]) 原生核心给 [a]、
 * 自举给 ['a']，同一份脚本两套后端两个样子（还会让 golden 对不上）。 */
static ImpV to_repr(ImpV v)
{
    if (imp_v_is_ptr(v) && imp_obj_type(v) == IMP_OT_STR) {
        const char *s = imp_str_data(v);
        size_t n = imp_str_bytes(v), i, used = 0;
        char *b = (char *)malloc(n * 2 + 4);
        ImpV r;
        if (!b) return v;
        b[used++] = '\'';
        for (i = 0; i < n; i++) {
            char c = s[i];
            if (c == '\\' || c == '\'') { b[used++] = '\\'; b[used++] = c; }
            else if (c == '\n') { b[used++] = '\\'; b[used++] = 'n'; }
            else if (c == '\r') { b[used++] = '\\'; b[used++] = 'r'; }
            else if (c == '\t') { b[used++] = '\\'; b[used++] = 't'; }
            else b[used++] = c;
        }
        b[used++] = '\'';
        r = imp_str_new(b, used);
        free(b);
        return r;
    }
    return to_str(v);
}

/* 列表的 repr：手动攒缓冲，不依赖任何格式化库 */
static ImpV to_str_list(ImpV v)
{
    size_t cap = 64, len = 0, i, n = imp_list_obj_len(v);
    char *buf = (char *)malloc(cap);
    ImpV r;
    if (!buf) return imp_str_new("[]", 2);
    buf[len++] = '[';
    for (i = 0; i < n; i++) {
        ImpV s = to_repr(imp_list_obj_get(v, i));
        size_t sl = imp_str_bytes(s), need = len + sl + 4;
        if (i) {
            if (need > cap) { while (cap < need) cap *= 2; {
                char *nb = (char *)realloc(buf, cap);
                if (!nb) { free(buf); return imp_str_new("[]", 2); }
                buf = nb;
            } }
            buf[len++] = ',';
            buf[len++] = ' ';
        } else if (need > cap) {
            while (cap < need) cap *= 2;
            {
                char *nb = (char *)realloc(buf, cap);
                if (!nb) { free(buf); return imp_str_new("[]", 2); }
                buf = nb;
            }
        }
        memcpy(buf + len, imp_str_data(s), sl);
        len += sl;
    }
    if (len + 2 > cap) {
        char *nb = (char *)realloc(buf, len + 2);
        if (!nb) { free(buf); return imp_str_new("[]", 2); }
        buf = nb;
    }
    buf[len++] = ']';
    r = imp_str_new(buf, len);
    free(buf);
    return r;
}

static ImpV to_str(ImpV v)
{
    char tmp[80];
    int n;

    if (imp_v_is_ptr(v)) {
        int t = imp_obj_type(v);
        if (t == IMP_OT_STR) return v;
        if (t == IMP_OT_LIST) return to_str_list(v);
        if (t == IMP_OT_FUNC) {
            ImpFunc *f = imp_v_as_func(v);
            n = snprintf(tmp, sizeof(tmp), "<func %s>", (f && f->name) ? f->name : "?");
            return imp_str_new(tmp, (size_t)n);
        }
        if (t == IMP_OT_DICT) return to_str_dict(v);
        if (t == IMP_OT_INST) {
            ImpV c = ((ImpInstO *)imp_v_as_ptr(v))->cls;
            ImpV mark, msgo;
            /* 异常实例（成员表带 __exc__）按「类型: 消息」渲染，普通实例仍是 <obj>。
             * 自举侧 rt_err_obj 的 str 一直是「MyErr: boom」，catch 之后 print 两边要一致 */
            if (imp_v_is_ptr(c) && imp_obj_type(c) == IMP_OT_CLASS &&
                imp_class_lookup(c, "__exc__", 7, &mark)) {
                SBuf b;
                ImpV r;
                sb_init(&b);
                sb_str(&b, ((ImpClassO *)imp_v_as_ptr(c))->name);
                if (inst_field(v, "msg", 3, &msgo)) {
                    ImpV ms = to_str(msgo);
                    if (imp_v_is_ptr(ms) && imp_obj_type(ms) == IMP_OT_STR && imp_str_bytes(ms) > 0) {
                        sb_add(&b, ": ", 2);
                        sb_str(&b, ms);
                    }
                }
                r = imp_str_new(b.p ? b.p : "", b.p ? b.len : 0);
                free(b.p);
                return r;
            }
            return imp_str_new("<obj>", 5);
        }
        return imp_str_new("<obj>", 5);
    }
    if (imp_v_is_double(v)) {
        double d = imp_v_as_double(v);
        /* 整数值的 double 也带 .0（3.0 打 3.0，不打 3）—— 与 Python str() 同口径，
         * 也是 conformance golden 的口径；以前这里打成 3，两条后端各说各话。
         * d != 0.0 是给 -0.0 留的路：-0.0 == (long long)0 成立，走快路会打成
         * 0.0 把符号丢掉，而自举 rt_fmt_double 打 -0.0（copysign(1,-x) 能看出
         * 值确实带符号，所以这里丢的只是显示，但显示也得对）。 */
        if (d != 0.0 && d == (double)(long long)d && d < 1e15 && d > -1e15)
            n = snprintf(tmp, sizeof(tmp), "%lld.0", (long long)d);
        else
            n = fmt_double_short(tmp, sizeof(tmp), d);
        return imp_str_new(tmp, (size_t)n);
    }
    if (imp_v_is_int(v)) {
        n = snprintf(tmp, sizeof(tmp), "%lld", (long long)imp_v_as_int(v));
        return imp_str_new(tmp, (size_t)n);
    }
    if (imp_v_is_bool(v)) {
        /* 打印口径是 True / False（快速上手 §230、WASM 后端文档都这么写）；
           JSON 里的 true/false 由 imp_cjson.c 自己出，不走这里。 */
        int b = (int)(v & 1u);
        return imp_str_new(b ? "True" : "False", b ? 4 : 5);
    }
    if (imp_v_is_nil(v) || imp_v_tag(v) == (int)IMP_TAG_UNDEF) return imp_str_new("nil", 3);
    if (imp_v_is_big(v)) {
        /* 大整数必须按十进制原样打出来。以前这里走 fmt_double_short，
         * 于是 2147483647 * 2147483647 显示成 4.6116860141324206e+018 ——
         * 值是准的，打印是错的，而用户只看得到打印。 */
        char big[1024];
        size_t nb = imp_int_to_str(v, big, sizeof(big));
        return imp_str_new(big, nb);
    }
    return imp_str_new("?", 1);
}

/* 嵌入层入口：和 print 用的是同一套 repr，宿主拿到的字符串与脚本自己打印的一致 */
ImpV imp_vm_value_to_str(ImpV v)
{
    return to_str(v);
}

/* ---------------- 运算快路径 ---------------- */

static ImpV vm_add(ImpV a, ImpV b)
{
    int ta = imp_v_tag(a), tb = imp_v_tag(b);
    if (ta == (int)IMP_TAG_INT && tb == (int)IMP_TAG_INT) {
        int64_t r = IMP_IVAL(a) + IMP_IVAL(b);
        if (r >= IMP_INT_MIN && r <= IMP_INT_MAX) return imp_v_int(r);
    }
    if (ta == (int)IMP_TAG_PTR && tb == (int)IMP_TAG_PTR) {
        ImpObj *oa = imp_obj_of(imp_v_as_ptr(a));
        ImpObj *ob = imp_obj_of(imp_v_as_ptr(b));
        if (oa->type == IMP_OT_STR && ob->type == IMP_OT_STR) {
            size_t la = imp_str_bytes(a), lb = imp_str_bytes(b);
            char *buf = (char *)malloc(la + lb);
            ImpV r;
            if (!buf) return imp_v_nil();
            memcpy(buf, imp_str_data(a), la);
            memcpy(buf + la, imp_str_data(b), lb);
            r = imp_str_new(buf, la + lb);
            free(buf);
            return r;
        }
    }
    return imp_v_add(a, b);
}

/* 深比较的深度上限：容器可以自己装自己（a 里塞了 a），没有上限就是栈溢出。
 * 超过上限一律判"不等"——这是能写进文档的确定行为，不是随机的崩溃。 */
#define VM_EQ_MAX_DEPTH 32

static int vm_eq_d(ImpV a, ImpV b, int depth)
{
    if (a == b) return 1;
    if (imp_v_is_number(a) && imp_v_is_number(b)) return imp_v_cmp(a, b) == 0;
    if (!imp_v_is_ptr(a) || !imp_v_is_ptr(b)) return 0;
    {
        int ta = imp_obj_type(a);
        int tb = imp_obj_type(b);
        if (ta != tb) return 0;
        if (ta == IMP_OT_STR) return imp_str_equal(a, b);
        if (depth >= VM_EQ_MAX_DEPTH) return 0;
        if (ta == IMP_OT_LIST) {
            size_t i;
            size_t n = imp_list_obj_len(a);
            if (imp_list_obj_len(b) != n) return 0;
            for (i = 0; i < n; i++) {
                if (!vm_eq_d(imp_list_obj_get(a, i), imp_list_obj_get(b, i), depth + 1)) return 0;
            }
            return 1;
        }
        if (ta == IMP_OT_DICT) {
            size_t cur = 0;
            const char *k = NULL;
            size_t klen = 0;
            ImpV v;
            if (imp_dict_obj_len(b) != imp_dict_obj_len(a)) return 0;
            while (imp_dict_obj_key_at(a, &cur, &k, &klen, &v)) {
                ImpV w;
                if (!imp_dict_obj_get(b, k, klen, &w)) return 0;
                if (!vm_eq_d(v, w, depth + 1)) return 0;
            }
            return 1;
        }
    }
    return 0;
}

/* 相等就是"值相等"：同内容的两张表、两个列表算相等。
 * 之前这里只比字符串和数字，列表字典落到 return 0，于是 [1,2] == [1,2] 是 False，
 * 而解释器那边给 True —— 同一份源码两个后端两个答案，这比慢更严重。 */
static int vm_eq(ImpV a, ImpV b)
{
    return vm_eq_d(a, b, 0);
}

/* ---------------- 被检查的算术 ----------------
 * 值层（imp_value.h / imp_int.c）对不认识的组合统一返回 nil 或 double，
 * 这是「值层在任何初始化顺序下都能工作」的代价。到了 VM 这一层不能再兜底：
 * 兜底值会直接流进用户的计算，最后表现为「程序跑完了、答案是错的、退出码 0」。
 * 这里把三种情况拦下来，转成带 E 码的六段式：
 *   除/模 0            → E1001 ZeroDivisionError
 *   字符串与数字直接加  → E1002 TypeError
 *   结果超出 int64     → E1012 OverflowError（不许静默降级成浮点） */

static int vm_is_numlike(ImpV v) { return imp_v_is_number(v) || imp_v_is_bool(v); }

static int vm_is_str(ImpV v) { return imp_v_is_ptr(v) && imp_obj_type(v) == IMP_OT_STR; }
static int vm_is_list(ImpV v) { return imp_v_is_ptr(v) && imp_obj_type(v) == IMP_OT_LIST; }

static const char *vm_type_name(ImpV v)
{
    if (imp_v_is_nil(v)) return "nil";
    if (imp_v_is_bool(v)) return "bool";
    if (imp_v_is_int(v)) return "int";
    if (imp_v_is_double(v)) return "float";
    if (imp_v_is_big(v)) return "int";
    if (imp_v_is_ptr(v)) {
        int t = imp_obj_type(v);
        if (t == IMP_OT_STR) return "str";
        if (t == IMP_OT_LIST) return "list";
        if (t == IMP_OT_DICT) return "dict";
        if (t == IMP_OT_SET) return "set";
        if (t == IMP_OT_FUNC) return "func";
        if (t == IMP_OT_CLASS) return "class";
        if (t == IMP_OT_INST) return "object";
    }
    return "?";
}

static int vm_is_zero_num(ImpV v)
{
    if (imp_v_is_int(v) || imp_v_is_bool(v)) return imp_v_as_int(v) == 0;
    if (imp_v_is_double(v)) return imp_v_as_double(v) == 0.0;
    if (imp_v_is_big(v)) return imp_num_hooks.is_zero ? imp_num_hooks.is_zero(v) : 0;
    return 0;
}

/* 大整数装不进 int64 就是契约里的 E1012：参考实现到这里也是报错，不是给近似值 */
static int vm_over_i64(ImpV v)
{
    int64_t t;
    if (!imp_v_is_big(v)) return 0;
    if (imp_num_hooks.to_i64 && imp_num_hooks.to_i64(v, &t)) return 0;
    return 1;
}

static void vm_fail_overflow(int line, const char *op)
{
    set_rt_error(line, "OverflowError", "E1012",
                 "结果超出 64 位有符号整数的范围，再往下算只能给近似值，而近似值会悄悄污染后面的比较与判定。",
                 "确需超出范围时用 float() 显式转成浮点（接受精度损失），或把大数拆成几段分别累加。",
                 "整数溢出：超出 64 位有符号整数范围（%s）", op);
}

static void vm_fail_zero(int line, const char *opname, const char *what)
{
    set_rt_error(line, "ZeroDivisionError", "E1001",
                 "除数是 0，数学上没有定义，运行无法给出任何值；继续跑下去只会把无穷大当正常数字带进后续计算。",
                 "在除法/取模前判断除数（if b != 0 { ... }），或先检查数据来源是否可能为 0。",
                 "%s：%s", opname, what);
}

/* 递归/调用栈超限：契约要求两侧同一个码，而且上限必须是同一个数字 */
static void vm_fail_recursion(int depth)
{
    set_rt_error(g_vm.line, "RecursionError", "E1011",
                 "调用层数超过了 VM 的帧上限；再往上没有栈空间可用了，继续跑只会踩坏内存。",
                 "给递归加上终止条件，或把递归改成显式循环 + 自己维护的栈。",
                 "调用栈过深（%d 层，上限 %d）", depth, (int)VM_MAX_FRAMES);
}

/* 列表拼接：参考实现 [1] + [2] 给 [1, 2]，而值层的 imp_v_add 不认列表，
 * 以前在 VM 里会悄悄变成 0（把列表当数字用了）。 */
static ImpV vm_list_concat(ImpV a, ImpV b, int line)
{
    size_t i, n;
    ImpV r = imp_list_obj_new(imp_list_obj_len(a) + imp_list_obj_len(b));
    /* 判空必须用 imp_v_is_ptr：imp_v_nil() 是 NaN-box 的 NIL 位型（不是 0），
     * 写 if (!r) 永远为假 —— 分配失败的分支从来没跑过，失败被静默当成功，
     * 于是 concat 返回 nil、
il + [1] 算出 0、脚本照样退出 0。 */
    if (!imp_v_is_ptr(r)) {
        if (getenv("IMP_DBG_ALLOC")) {
            ImpAllocStats st;
            imp_alloc_stats(&st);
            fprintf(stderr, "[dbg] 列表拼接失败 左=%zu 右=%zu 存活=%zu 峰值=%zu\n",
                    imp_list_obj_len(a), imp_list_obj_len(b), st.live_bytes, st.peak_live_bytes);
            fflush(stderr);
        }
        /* 5.19 修（P0）：这里以前静默返回 nil，脚本接着算 
il + [i] 就变成 0， 从 list 悄悄变 int，exit 还是 0。
         * 实际触发条件：32 位进程堆到 1.4 GB 后 12 万字节的块拿不到（实测 16236 元素时爆）。
         * 拿不到内存必须显式报错，绝不能把「内存不够」伪装成「结果是空」。 */
        set_rt_error(line, "MemoryError", "E1013",
                     "列表拼接需要一块新内存来放两段合起来的内容，这一次没拿到。",
                     "把累加拆成两段（先写文件再读回），或减小单次拼接的规模；32 位解释器的堆上限约 2 GB。",
                     "列表拼接分配失败（左 %d 项 + 右 %d 项）", (int)imp_list_obj_len(a), (int)imp_list_obj_len(b));
        return imp_v_nil();
    }
    imp_gc_push_temp(r);
    for (i = 0, n = imp_list_obj_len(a); i < n; i++) imp_list_obj_push(r, imp_list_obj_get(a, i));
    for (i = 0, n = imp_list_obj_len(b); i < n; i++) imp_list_obj_push(r, imp_list_obj_get(b, i));
    imp_gc_pop_temps(1);
    return r;
}

/* 字符串重复："a" * 3 → aaa（参考实现如此；以前 VM 把它当数字乘，得 0） */
static ImpV vm_str_repeat(ImpV s, ImpV n, int line)
{
    int64_t k = 0;
    size_t lb = imp_str_bytes(s), i;
    SBuf b;
    if (imp_num_hooks.to_i64) imp_num_hooks.to_i64(n, &k);
    else k = (int64_t)imp_v_as_double(n);
    if (k <= 0) return imp_str_new("", 0);
    if (k > 0 && lb && (uint64_t)lb * (uint64_t)k > (uint64_t)(64u * 1024u * 1024u)) {
        set_rt_error(line, "MemoryError", "E1013",
                     "重复后的字符串超过 64 MB，这一句会把内存吃光。",
                     "减小重复次数，或改用循环逐段输出。",
                     "字符串重复结果过大：%s × %lld", "str", (long long)k);
        return imp_v_nil();
    }
    sb_init(&b);
    for (i = 0; i < (size_t)k; i++) sb_str(&b, s);
    {
        ImpV r = b.p ? imp_str_new(b.p, b.len) : imp_str_new("", 0);
        free(b.p);
        return r;
    }
}

/* 模块占位空表：磁盘上没有这个模块的文件，import 只给了一张空表。
 * 报错时要能把模块名说出来，否则用户看到的只是「dict 没有方法 'compress'」，
 * 真正的原因（模块根本不存在）被埋掉。 */
static int vm_missing_module_name(ImpV v, const char **nm)
{
    ImpV t = imp_v_nil();
    if (imp_v_is_ptr(v) && imp_obj_type(v) == IMP_OT_DICT &&
        imp_dict_obj_get(v, "__module_missing__", 18, &t) && imp_v_is_ptr(t)) {
        *nm = imp_str_data(t);
        return 1;
    }
    return 0;
}

/* bool 是独立类型（true == 1 判 False），因此不参与算术：要当 0/1 用就显式 int(x)。
 * 以前 VM 让 true + 1 得 2、true < 2 报 E1099，自举两个都给 2 与 True —— 两边都不是
 * 这门语言该有的口径。现在统一成「算术只认数字」，一处拒绝、两边一致。 */
static void vm_bool_arith_error(ImpV a, ImpV b, int line)
{
    set_rt_error(line, "TypeError", "E1002",
                 "bool 是独立类型，不参与算术（true/false 不是 1/0）。",
                 "要当 0/1 用请显式写 int(x)；要判断真假直接用 if / and / or / not。",
                 "算术运算不接受 bool 操作数（左边 %s，右边 %s）", vm_type_name(a), vm_type_name(b));
}

static ImpV vm_add_checked(ImpV a, ImpV b, int line)
{
    ImpV r;    if ((vm_is_str(a) && vm_is_numlike(b)) || (vm_is_numlike(a) && vm_is_str(b))) {
        set_rt_error(line, "TypeError", "E1002",
                     "字符串和数字没有共同的「相加」含义：一边要拼接、一边要算术，运行无法替你选。",
                     "想拼接就写成 to_str(数字) + 文本；想算术就写成 int(文本) + 数字。",
                     "不能将字符串与数字相加（左边 %s，右边 %s）", vm_type_name(a), vm_type_name(b));
        return imp_v_nil();
    }
    if (vm_is_list(a) && vm_is_list(b)) return vm_list_concat(a, b, line);

    r = vm_add(a, b);
    /* 5.19 修：两段字符串相加时，分配失败原本静默返回 nil，
     * 脚本只看到「结果变成空」，预算里也看不到任何错误（实测翻倍 40 次 -> len 打印 0、exit 0）。
     * 两个字符串相加的正确结果必然是字符串，拿不到就是内存问题，必须显式报 E1022。 */
    if (vm_is_str(a) && vm_is_str(b) && !vm_is_str(r)) {
        set_rt_error(line, "MemoryLimit", "E1022",
                     "字符串拼接分配失败：拼起来的那一段没能拿到内存，结果被丢弃。",
                     "分块处理（边读边写文件），或用 --max-alloc 提前挡住单次巨型分配。",
                     "拼接结果分配失败（左 %s + 右 %s）", vm_type_name(a), vm_type_name(b));
        return imp_v_nil();
    }
    if (vm_over_i64(r)) { vm_fail_overflow(line, "加法"); return imp_v_nil(); }
    return r;
}

/* 列表重复：[1,2] * 3 → [1,2,1,2,1,2]。
   以前这里没有分支，落到 imp_v_mul 的数字乘法上：列表被当成 0，`[1,2] * 2`
   静默得 0（不报错、退出码 0）。字符串重复早就有，列表照同一个口径补齐。 */
static ImpV vm_list_repeat(ImpV lst, ImpV n, int line)
{
    int64_t k = 0;
    size_t len = imp_list_obj_len(lst), i, j, total;
    ImpV r;
    if (imp_num_hooks.to_i64) imp_num_hooks.to_i64(n, &k);
    else k = (int64_t)imp_v_as_double(n);
    if (k <= 0) return imp_list_obj_new(0);
    len = imp_list_obj_len(lst);
    if (len && (uint64_t)len * (uint64_t)k > (uint64_t)100000000u) {
        set_rt_error(line, "MemoryError", "E1013",
                     "列表重复后的元素数超过 1 亿，这一句会把内存吃光。",
                     "减小重复次数，或用循环分批追加（a.append / a.extend）。",
                     "列表重复结果过大：%s × %lld", "list", (long long)k);
        return imp_v_nil();
    }
    total = len * (size_t)k;
    r = imp_list_obj_new(total ? total : 8);
    if (!imp_v_is_ptr(r)) {
        set_rt_error(line, "MemoryLimit", "E1013",
                     "列表重复结果没能拿到内存，结果被丢弃。",
                     "减小重复次数，或用 --max-alloc 提前挡住单次巨型分配。",
                     "列表重复分配失败：%s × %lld", "list", (long long)k);
        return imp_v_nil();
    }
    if (total) imp_list_obj_reserve(r, total);
    for (j = 0; j < (size_t)k; j++)
        for (i = 0; i < len; i++) {
            if (imp_list_obj_push(r, imp_list_obj_get(lst, i)) != 0) {
                set_rt_error(line, "MemoryLimit", "E1013",
                             "列表重复写到一半没内存了，结果被丢弃。",
                             "减小重复次数，或用循环分批追加。",
                             "列表重复中断：%s × %lld", "list", (long long)k);
                return imp_v_nil();
            }
        }
    return r;
}

static ImpV vm_mul_checked(ImpV a, ImpV b, int line)
{
    ImpV r;
    if (vm_is_str(a) && vm_is_numlike(b)) return vm_str_repeat(a, b, line);
    if (vm_is_numlike(a) && vm_is_str(b)) return vm_str_repeat(b, a, line);
    if (vm_is_list(a) && vm_is_numlike(b)) return vm_list_repeat(a, b, line);
    if (vm_is_numlike(a) && vm_is_list(b)) return vm_list_repeat(b, a, line);
    r = imp_v_mul(a, b);
    if (vm_over_i64(r)) { vm_fail_overflow(line, "乘法"); return imp_v_nil(); }
    return r;
}

static ImpV vm_div_checked(ImpV a, ImpV b, int line)
{
    if (vm_is_zero_num(b)) {
        vm_fail_zero(line, "division by zero", "除数是 0");
        return imp_v_nil();
    }
    return imp_v_div(a, b);
}

static ImpV vm_mod_checked(ImpV a, ImpV b, int line)
{
    if (vm_is_zero_num(b)) {
        vm_fail_zero(line, "integer modulo by zero", "取模的除数是 0");
        return imp_v_nil();
    }
    return imp_v_mod(a, b);
}

static ImpV vm_floordiv_checked(ImpV a, ImpV b, int line)
{
    if (vm_is_zero_num(b)) {
        vm_fail_zero(line, "integer division or modulo by zero", "整除的除数是 0");
        return imp_v_nil();
    }
    return imp_v_floordiv(a, b);
}

/* 成员判断 `x in 容器`。
 * 字符串特判成「子串」：现实中 for c in "abc" 之外的用法几乎都是查子串，
 * 这也是参考实现的口径。字典按「有没有这个键」判，集合按哈希表判。 */
static int vm_contains(ImpV cont, ImpV item)
{
    if (!imp_v_is_ptr(cont)) return 0;
    {
        ImpObj *o = imp_obj_of(imp_v_as_ptr(cont));
        if (o->type == IMP_OT_LIST) {
            size_t n = imp_list_obj_len(cont), i;
            for (i = 0; i < n; i++)
                if (vm_eq(imp_list_obj_get(cont, i), item)) return 1;
            return 0;
        }
        if (o->type == IMP_OT_SET) return imp_set_obj_has(cont, item);
        if (o->type == IMP_OT_DICT) {
            ImpV out;
            if (!imp_v_is_ptr(item)) return 0;
            if (imp_obj_of(imp_v_as_ptr(item))->type != IMP_OT_STR) return 0;
            return imp_dict_obj_get(cont, imp_str_data(item), imp_str_bytes(item), &out);
        }
        if (o->type == IMP_OT_STR) {
            /* 子串查找：needle 为空恒真 */
            size_t nb, hb, i;
            const char *h, *nd;
            if (!imp_v_is_ptr(item)) return 0;
            if (imp_obj_of(imp_v_as_ptr(item))->type != IMP_OT_STR) return 0;
            nb = imp_str_bytes(item);
            hb = imp_str_bytes(cont);
            if (nb == 0) return 1;
            if (nb > hb) return 0;
            h = imp_str_data(cont);
            nd = imp_str_data(item);
            for (i = 0; i + nb <= hb; i++)
                if (memcmp(h + i, nd, nb) == 0) return 1;
            return 0;
        }
    }
    return 0;
}

/* 比较：数字按数值，字符串按字节序（UTF-8 字节序就是码位序），其余不可比 */
static int vm_cmp(ImpV a, ImpV b, int *ok)
{
    if (imp_v_is_number(a) && imp_v_is_number(b)) {
        int c = imp_v_cmp(a, b);
        *ok = (c != 2);
        return c;
    }
    if (imp_v_is_ptr(a) && imp_v_is_ptr(b)) {
        ImpObj *oa = imp_obj_of(imp_v_as_ptr(a));
        ImpObj *ob = imp_obj_of(imp_v_as_ptr(b));
        if (oa->type == IMP_OT_STR && ob->type == IMP_OT_STR) {
            size_t la = imp_str_bytes(a), lb = imp_str_bytes(b);
            size_t n = la < lb ? la : lb;
            int c = n ? memcmp(imp_str_data(a), imp_str_data(b), n) : 0;
            *ok = 1;
            if (c) return c < 0 ? -1 : 1;
            return la < lb ? -1 : (la > lb ? 1 : 0);
        }
    }
    *ok = 0;
    /* 不可比不是 false：`1 < "a"` 在参考实现里是 RuntimeError [E1099]，
     * 以前这里给 false，等于把类型错误当成「确实不成立」，判定逻辑会照着假结论走。 */
    set_rt_error(g_vm.line, "RuntimeError", "E1099",
                 "Impor 只定义了数字之间、字符串之间的比较。bool 是独立类型，不是数字，所以 bool 与 bool、bool 与数字都没有大小可言。",
                 "先把两边转成同一类型再比较，例如 int(a) < int(b) 或 str(a) < str(b)；真假之间要分先后，用 int(x) 显式转。",
                 "类型不可比较：%s 与 %s", vm_type_name(a), vm_type_name(b));
    return 0;
}

/* ASCII 单字符驻留表（2026-12-22）。
 * 字符串下标每取一次字符就新建一个字符串对象，逐字符解析时这是主要开销：
 * 实测 base[i % n] 一次 1.47 µs，等于 23 条普通指令。0x00–0x7F 只有 128 个
 * 可能值，做成常驻对象即可把这笔分配彻底消掉（GC 只认注册过的根）。 */
static ImpV g_ascii_char[128];
static int  g_ascii_char_ready = 0;

static ImpV ascii_char_value(unsigned char c)
{
    if (!g_ascii_char_ready) {
        int i;
        for (i = 0; i < 128; i++) {
            char b = (char)i;
            g_ascii_char[i] = imp_str_new(&b, 1);
            imp_gc_add_root(&g_ascii_char[i]);
        }
        g_ascii_char_ready = 1;
    }
    return g_ascii_char[c & 0x7F];
}
static ImpV vm_subscr(ImpV obj, ImpV key)
{
    if (imp_v_is_ptr(obj)) {
        ImpObj *o = imp_obj_of(imp_v_as_ptr(obj));
        if (o->type == IMP_OT_LIST) {
            long long i = (long long)imp_v_as_int(key);
            size_t n = imp_list_obj_len(obj);
            if (i < 0) i += (long)n;
            if (i < 0 || (size_t)i >= n) {
                set_rt_error(g_vm.line, "IndexError", "E1003",
                             "下标落在列表范围之外；Impor 不会用 nil 或 0 顶替一个不存在的元素，那样错误会一路传到结果里。",
                             "取值前先用 len() 检查下标，或改用 for x in 列表 遍历。",
                             "列表下标越界：%ld（长度 %u）", i, (unsigned)n);
                return imp_v_nil();
            }
            return imp_list_obj_get(obj, (size_t)i);
        }
        if (o->type == IMP_OT_STR) {
            long long i = (long long)imp_v_as_int(key);
            size_t n = imp_str_len_cp(obj);
            if (i < 0) i += (long)n;
            if (i < 0 || (size_t)i >= n) {
                set_rt_error(g_vm.line, "IndexError", "E1003",
                             "下标落在字符串长度之外（按码位计，一个汉字算一个）。",
                             "先用 len(s) 检查下标，或改用 for c in s 遍历。",
                             "字符串下标越界：%ld（长度 %u）", i, (unsigned)n);
                return imp_v_nil();
            }
            /* 纯 ASCII 串（字节数==码位数）直接用驻留表，省掉每次一次堆分配 */
            if (imp_str_bytes(obj) == n && (size_t)i < n) {
                const char *p = imp_str_data(obj);
                if (p && (unsigned char)p[i] < 0x80) return ascii_char_value((unsigned char)p[i]);
            }
            return imp_str_slice_cp(obj, i, i + 1);
        }
        if (o->type == IMP_OT_DICT) {
            ImpV out = 0;
            if (!imp_v_is_ptr(key)) return imp_v_nil();
            if (imp_dict_obj_get(obj, imp_str_data(key), imp_str_bytes(key), &out)) return out;
            /* 模块表缺名字是 import 写错，不是字典用法错：from m import nope
             * 编译成「import 模块 + 从表里取键」，共用 OP_SUBSCR，
             * 这里按「这张表是不是模块命名空间」把 E1010 / E1004 分开。 */
            if (is_module_dict(obj)) {
                set_rt_error(g_vm.line, "ImportError", "E1010",
                             "from 导入的名字必须在这个模块的导出名单（或顶层 def/var）里；"
                             "Impor 不会给一个不存在的名字塞 nil。",
                             "检查名字拼写，或改成该模块真正导出的名字。",
                             "模块里没有 %s", imp_str_data(key));
                return imp_v_nil();
            }
            /* d[k] 与 d.get(k) 必须分开：前者是「我确信有」，取不到就是 bug；
             * 以前这里给 nil，于是拼错的键名会安静地变成一个 nil 值。 */
            set_rt_error(g_vm.line, "KeyError", "E1004",
                         "字典里没有这个键。d[k] 的语义是「我确信它存在」，不存在就是程序的问题，不能悄悄给 nil。",
                         "不确定键是否存在时用 d.get(k, 默认值) 或先 if k in d 判断。",
                         "字典里没有键：'%s'", imp_v_is_ptr(key) ? imp_str_data(key) : "?");
            return imp_v_nil();
        }
    }
    set_err("不支持下标操作");
    return imp_v_nil();
}

/* ---------------- 切片 ---------------- */

/* 下标按「码位」算，越界的负数先回绕（s[-1] 是最后一个字符），
 * 再按方向夹到合法范围——与自举后端 rt_slice_start / rt_slice_end 逐条一致。
 * 两套后端在这里分叉过一次：同一份 s[1:3] 一边能跑一边编译不过。 */
static long long vm_slice_bound(long long n, ImpV v, long long step, int is_start)
{
    long long x;
    if (imp_v_is_nil(v) || imp_v_tag(v) == (int)IMP_TAG_UNDEF) {
        if (is_start) return step > 0 ? 0 : n - 1;
        return step > 0 ? n : -1;
    }
    if (imp_v_is_double(v)) x = (long long)imp_v_as_double(v);
    else if (imp_v_tag(v) == (int)IMP_TAG_BIG) {
        int64_t out;
        x = (imp_num_hooks.to_i64 && imp_num_hooks.to_i64(v, &out)) ? (long long)out : 0;
    } else x = (long long)imp_v_as_int(v);
    if (x < 0) x += n;
    if (step > 0) { if (x < 0) x = 0; if (x > n) x = n; }
    else { if (x < -1) x = -1; if (x > n - 1) x = n - 1; }
    return x;
}

static long long vm_slice_step(ImpV v)
{
    if (imp_v_is_nil(v) || imp_v_tag(v) == (int)IMP_TAG_UNDEF) return 1;
    if (imp_v_is_double(v)) return (long long)imp_v_as_double(v);
    return (long long)imp_v_as_int(v);
}

static ImpV vm_slice(ImpV obj, ImpV startv, ImpV endv, ImpV stepv)
{
    ImpObj *o;
    long long n, step, from, to, i;
    if (!imp_v_is_ptr(obj)) {
        set_rt_error(g_vm.line, "TypeError", "E1002",
                     "切片只能用在字符串和列表上；其他类型没有「一段区间」这个概念。",
                     "先确认操作数是字符串或列表，需要取子串用 strcut(s, a, b)。",
                     "切片需要字符串或列表，实际是 %s", vm_type_name(obj));
        return imp_v_nil();
    }
    o = imp_obj_of(imp_v_as_ptr(obj));
    if (o->type == IMP_OT_DICT) {
        set_rt_error(g_vm.line, "TypeError", "E1002",
                     "字典没有顺序，切出来的「一段」没有定义。",
                     "想按条件挑键用推导式，想拿前 n 个键先 list(d) 再切。",
                     "字典不支持切片");
        return imp_v_nil();
    }
    if (o->type != IMP_OT_STR && o->type != IMP_OT_LIST) {
        set_rt_error(g_vm.line, "TypeError", "E1002",
                     "切片只能用在字符串和列表上。",
                     "先确认操作数是字符串或列表。",
                     "切片需要字符串或列表，实际是 %s", vm_type_name(obj));
        return imp_v_nil();
    }
    step = vm_slice_step(stepv);
    if (step == 0) {
        set_rt_error(g_vm.line, "ValueError", "E1005",
                     "步长为 0 时切片既不会前进也不会后退，结果是无穷循环，语言层直接拒绝。",
                     "步长写 1 或 -1；只想倒序用 s[::-1]。",
                     "切片步长不能为 0");
        return imp_v_nil();
    }
    n = (long long)(o->type == IMP_OT_STR ? imp_str_len_cp(obj) : imp_list_obj_len(obj));
    from = vm_slice_bound(n, startv, step, 1);
    to = vm_slice_bound(n, endv, step, 0);

    if (o->type == IMP_OT_LIST) {
        long long cnt = 0;
        ImpV r;
        if (step > 0) for (i = from; i < to; i += step) cnt++;
        else for (i = from; i > to; i += step) cnt++;
        r = imp_list_obj_new((size_t)(cnt > 0 ? cnt : 1));
        if (step > 0) { for (i = from; i < to; i += step) imp_list_obj_push(r, imp_list_obj_get(obj, (size_t)i)); }
        else { for (i = from; i > to; i += step) imp_list_obj_push(r, imp_list_obj_get(obj, (size_t)i)); }
        return r;
    } else {
        char *buf;
        size_t cap = 16, used = 0;
        ImpV r;
        buf = (char *)malloc(cap);
        if (!buf) { set_err("内存不足：切片结果"); return imp_v_nil(); }
        buf[0] = 0;
        if (step > 0) {
            for (i = from; i < to; i += step) {
                ImpV ch = imp_str_slice_cp(obj, (long)i, (long)(i + 1));
                size_t w = imp_str_bytes(ch);
                const char *p = imp_str_data(ch);
                if (w == 0) break;
                if (used + w + 1 > cap) {
                    while (used + w + 1 > cap) cap *= 2;
                    buf = (char *)realloc(buf, cap);
                    if (!buf) { set_err("内存不足：切片结果"); return imp_v_nil(); }
                }
                memcpy(buf + used, p, w);
                used += w;
                buf[used] = 0;
            }
        } else {
            for (i = from; i > to; i += step) {
                ImpV ch = imp_str_slice_cp(obj, (long)i, (long)(i + 1));
                size_t w = imp_str_bytes(ch);
                const char *p = imp_str_data(ch);
                if (w == 0) break;
                if (used + w + 1 > cap) {
                    while (used + w + 1 > cap) cap *= 2;
                    buf = (char *)realloc(buf, cap);
                    if (!buf) { set_err("内存不足：切片结果"); return imp_v_nil(); }
                }
                memcpy(buf + used, p, w);
                used += w;
                buf[used] = 0;
            }
        }
        r = imp_str_new(buf, used);
        free(buf);
        return r;
    }
}

static int vm_store_subscr(ImpV obj, ImpV key, ImpV val)
{
    if (imp_v_is_ptr(obj)) {
        ImpObj *o = imp_obj_of(imp_v_as_ptr(obj));
        if (o->type == IMP_OT_LIST) {
            long long i = (long long)imp_v_as_int(key);
            size_t n = imp_list_obj_len(obj);
            if (i < 0) i += (long)n;
            if (i < 0 || (size_t)i >= n) {
                set_rt_error(g_vm.line, "IndexError", "E1003",
                             "赋值目标的下标落在列表范围之外；Impor 不会自动扩容，写进去也没人读得到。",
                             "用 append() 追加，或先用 len() 确认下标在范围内。",
                             "列表赋值下标越界：%ld（长度 %u）", i, (unsigned)n);
                return -1;
            }
            return imp_list_obj_set(obj, (size_t)i, val);
        }
        if (o->type == IMP_OT_DICT && imp_v_is_ptr(key))
            return imp_dict_obj_set(obj, imp_str_data(key), imp_str_bytes(key), val);
    }
    set_err("不支持下标赋值");
    return -1;
}

/* ---------------- 内置函数 ---------------- */

static ImpV vm_execute(ImpFunc *entry, ImpV *args, int argc);

/* ---------------- 内建方法：list / str / dict 上的 .xxx() ----------------
 * 没有方法表的好处是省内存，坏处是 xs.append(v) 这种写法得在这儿认一遍名字。
 * 认名字用长度+memcmp，全部是字面量常量，编译器会折成整数比较。 */

enum {
    M_NONE = 0,
    M_L_APPEND = 1, M_L_POP, M_L_LEN, M_L_REVERSE, M_L_CLEAR, M_L_EXTEND, M_L_INSERT, M_L_INDEX, M_L_CONTAINS,
    M_L_GET, M_L_SET, M_L_SUM, M_L_SORT, M_L_COPY, M_L_COUNT, M_L_FIRST, M_L_LAST, M_L_SLICE, M_L_REMOVE,
    M_S_UPPER, M_S_LOWER, M_S_STRIP, M_S_FIND, M_S_REPLACE, M_S_STARTSWITH, M_S_ENDSWITH, M_S_CONTAINS, M_S_SPLIT, M_S_JOIN,
    M_S_SLICE, M_S_CP_AT, M_S_REPEAT,
    M_S_RFIND, M_S_ZFILL, M_S_LJUST, M_S_RJUST, M_S_CENTER, M_S_LSTRIP, M_S_RSTRIP,
    M_S_ISDIGIT, M_S_ISALPHA, M_S_ISALNUM, M_S_ISSPACE, M_S_COUNT, M_S_CAPITALIZE, M_S_GET,
    M_D_KEYS, M_D_VALUES, M_D_ITEMS, M_D_GET, M_D_HAS, M_D_REMOVE, M_D_SET, M_D_LEN, M_D_CLEAR
};

/* 把任意键值归一化成字节串：字符串原样，数字转十进制，其余取类型名。
 * 没有它，d.set(k, v) 里的 k 只能当字符串用。 */
static const char *key_bytes(ImpV k, char *buf, size_t cap, size_t *len)
{
    if (imp_v_is_ptr(k) && imp_obj_type(k) == IMP_OT_STR) {
        *len = imp_str_bytes(k);
        return imp_str_data(k);
    }
    if (imp_v_is_int(k)) {
        int n = snprintf(buf, cap, "%lld", (long long)imp_v_as_int(k));
        *len = (size_t)n;
        return buf;
    }
    if (imp_v_is_number(k)) {
        int n = snprintf(buf, cap, "%g", imp_v_as_double(k));
        *len = (size_t)n;
        return buf;
    }
    if (imp_v_is_bool(k)) {
        const char *s = (k & 1u) ? "True" : "False";   /* 与 to_str 同一口径 */
        *len = strlen(s);
        memcpy(buf, s, *len + 1);
        return buf;
    }
    if (imp_v_is_nil(k)) { memcpy(buf, "nil", 4); *len = 3; return buf; }
    memcpy(buf, "?", 2);
    *len = 1;
    return buf;
}

static int sort_cmp(const void *pa, const void *pb)
{
    ImpV a = *(const ImpV *)pa, b = *(const ImpV *)pb;
    int an = imp_v_is_number(a), bn = imp_v_is_number(b);
    if (an && bn) {
        double x = imp_v_as_double(a), y = imp_v_as_double(b);
        return x < y ? -1 : (x > y ? 1 : 0);
    }
    if (an) return -1;
    if (bn) return 1;
    if (imp_v_is_ptr(a) && imp_v_is_ptr(b) &&
        imp_obj_type(a) == IMP_OT_STR && imp_obj_type(b) == IMP_OT_STR) {
        size_t la = imp_str_bytes(a), lb = imp_str_bytes(b);
        size_t m = la < lb ? la : lb;
        int c = memcmp(imp_str_data(a), imp_str_data(b), m);
        if (c) return c;
        return la < lb ? -1 : (la > lb ? 1 : 0);
    }
    return 0;
}

static void sort_vals(ImpV *items, size_t n)
{
    if (n > 1) qsort(items, n, sizeof(ImpV), sort_cmp);
}

static int method_id(ImpV obj, const char *name, size_t len)
{
    int t;
    if (!imp_v_is_ptr(obj)) return M_NONE;
    t = imp_obj_type(obj);
#define EQ(s) (len == sizeof(s) - 1 && memcmp(name, s, len) == 0)
    if (t == IMP_OT_LIST) {
        if (EQ("append")) return M_L_APPEND;
        if (EQ("pop")) return M_L_POP;
        if (EQ("len")) return M_L_LEN;
        if (EQ("reverse")) return M_L_REVERSE;
        if (EQ("clear")) return M_L_CLEAR;
        if (EQ("extend")) return M_L_EXTEND;
        if (EQ("insert")) return M_L_INSERT;
        if (EQ("index")) return M_L_INDEX;
        if (EQ("contains")) return M_L_CONTAINS;
        if (EQ("get")) return M_L_GET;
        if (EQ("set")) return M_L_SET;
        if (EQ("sum")) return M_L_SUM;
        if (EQ("sort")) return M_L_SORT;
        if (EQ("copy")) return M_L_COPY;
        if (EQ("count")) return M_L_COUNT;
        if (EQ("first")) return M_L_FIRST;
        if (EQ("last")) return M_L_LAST;
        if (EQ("slice")) return M_L_SLICE;
        if (EQ("remove")) return M_L_REMOVE;
        return M_NONE;
    }
    if (t == IMP_OT_STR) {
        if (EQ("upper")) return M_S_UPPER;
        if (EQ("lower")) return M_S_LOWER;
        if (EQ("strip")) return M_S_STRIP;
        if (EQ("find")) return M_S_FIND;
        if (EQ("replace")) return M_S_REPLACE;
        if (EQ("startswith")) return M_S_STARTSWITH;
        if (EQ("endswith")) return M_S_ENDSWITH;
        if (EQ("contains")) return M_S_CONTAINS;
        if (EQ("split")) return M_S_SPLIT;
        if (EQ("join")) return M_S_JOIN;
        if (EQ("slice")) return M_S_SLICE;
        if (EQ("cp_at")) return M_S_CP_AT;
        if (EQ("repeat")) return M_S_REPEAT;
        if (EQ("rfind")) return M_S_RFIND;
        if (EQ("zfill")) return M_S_ZFILL;
        if (EQ("ljust")) return M_S_LJUST;
        if (EQ("rjust")) return M_S_RJUST;
        if (EQ("center")) return M_S_CENTER;
        if (EQ("lstrip")) return M_S_LSTRIP;
        if (EQ("rstrip")) return M_S_RSTRIP;
        if (EQ("isdigit")) return M_S_ISDIGIT;
        if (EQ("isalpha")) return M_S_ISALPHA;
        if (EQ("isalnum")) return M_S_ISALNUM;
        if (EQ("isspace")) return M_S_ISSPACE;
        if (EQ("count")) return M_S_COUNT;
        if (EQ("capitalize")) return M_S_CAPITALIZE;
        if (EQ("get")) return M_S_GET;
        return M_NONE;
    }
    if (t == IMP_OT_DICT) {
        if (EQ("keys")) return M_D_KEYS;
        if (EQ("values")) return M_D_VALUES;
        if (EQ("items")) return M_D_ITEMS;
        if (EQ("get")) return M_D_GET;
        if (EQ("has")) return M_D_HAS;
        if (EQ("remove")) return M_D_REMOVE;
        if (EQ("set")) return M_D_SET;
        if (EQ("len")) return M_D_LEN;
        if (EQ("clear")) return M_D_CLEAR;
        return M_NONE;
    }
#undef EQ
    return M_NONE;
}

/* ASCII 范围内的字节级小写/大写；多字节字符原样保留（对标识符和中文都安全） */
static ImpV str_case(ImpV s, int upper)
{
    size_t n = imp_str_bytes(s);
    const char *d = imp_str_data(s);
    char *b = (char *)malloc(n + 1);
    size_t i;
    ImpV r;
    if (!b) return s;
    for (i = 0; i < n; i++) {
        char c = d[i];
        if (upper) { if (c >= 'a' && c <= 'z') c = (char)(c - 32); }
        else { if (c >= 'A' && c <= 'Z') c = (char)(c + 32); }
        b[i] = c;
    }
    b[n] = 0;
    r = imp_str_new(b, n);
    free(b);
    return r;
}

static ImpV str_strip(ImpV s)
{
    size_t n = imp_str_bytes(s);
    const char *d = imp_str_data(s);
    size_t a = 0, z = n;
    while (a < z && (d[a] == ' ' || d[a] == '\t' || d[a] == '\r' || d[a] == '\n')) a++;
    while (z > a && (d[z - 1] == ' ' || d[z - 1] == '\t' || d[z - 1] == '\r' || d[z - 1] == '\n')) z--;
    return imp_str_new(d + a, z - a);
}

/* 字节级查找，返回码位下标；找不到 -1 */
static int64_t str_find_cp(ImpV hay, ImpV needle)
{
    size_t hn = imp_str_bytes(hay), nn = imp_str_bytes(needle);
    const char *h = imp_str_data(hay), *nd = imp_str_data(needle);
    size_t i;
    if (nn == 0) return 0;
    if (nn > hn) return -1;
    for (i = 0; i + nn <= hn; i++) {
        if (memcmp(h + i, nd, nn) == 0) {
            /* 把字节偏移换成码位下标 */
            size_t k, cp = 0;
            for (k = 0; k < i; k++) if (((unsigned char)h[k] & 0xC0) != 0x80) cp++;
            return (int64_t)cp;
        }
    }
    return -1;
}

static ImpV str_replace(ImpV s, ImpV from, ImpV to)
{
    size_t sn = imp_str_bytes(s), fn = imp_str_bytes(from), tn = imp_str_bytes(to);
    const char *sd = imp_str_data(s), *fd = imp_str_data(from), *td = imp_str_data(to);
    size_t i, cap, len = 0, hits = 0;
    char *buf;
    ImpV r;
    if (fn == 0) return s;
    for (i = 0; i + fn <= sn; i++) if (memcmp(sd + i, fd, fn) == 0) { hits++; i += fn - 1; }
    cap = sn + hits * (tn > fn ? tn - fn : 0) + 1;
    buf = (char *)malloc(cap);
    if (!buf) return s;
    i = 0;
    while (i < sn) {
        if (i + fn <= sn && memcmp(sd + i, fd, fn) == 0) {
            if (tn) { memcpy(buf + len, td, tn); len += tn; }
            i += fn;
        } else {
            buf[len++] = sd[i++];
        }
    }
    buf[len] = 0;
    r = imp_str_new(buf, len);
    free(buf);
    return r;
}

static int str_starts_with(ImpV s, ImpV p)
{
    size_t sn = imp_str_bytes(s), pn = imp_str_bytes(p);
    if (pn > sn) return 0;
    return memcmp(imp_str_data(s), imp_str_data(p), pn) == 0;
}

static int str_ends_with(ImpV s, ImpV p)
{
    size_t sn = imp_str_bytes(s), pn = imp_str_bytes(p);
    if (pn > sn) return 0;
    return memcmp(imp_str_data(s) + (sn - pn), imp_str_data(p), pn) == 0;
}

/* 按分隔串切分；分隔串为空时按空白切，连续空白算一个 */
static ImpV str_split(ImpV s, ImpV sep)
{
    size_t sn = imp_str_bytes(s);
    const char *sd = imp_str_data(s);
    ImpV out = imp_list_obj_new(8);
    size_t start = 0, i = 0;
    size_t sepn = imp_str_bytes(sep);
    const char *sepd = imp_str_data(sep);
    if (sepn == 0) {
        while (i < sn) {
            while (i < sn && (sd[i] == ' ' || sd[i] == '\t' || sd[i] == '\r' || sd[i] == '\n')) i++;
            start = i;
            while (i < sn && !(sd[i] == ' ' || sd[i] == '\t' || sd[i] == '\r' || sd[i] == '\n')) i++;
            if (i > start) imp_list_obj_push(out, imp_str_new(sd + start, i - start));
        }
        return out;
    }
    while (i + sepn <= sn) {
        if (memcmp(sd + i, sepd, sepn) == 0) {
            imp_list_obj_push(out, imp_str_new(sd + start, i - start));
            i += sepn;
            start = i;
        } else {
            i++;
        }
    }
    imp_list_obj_push(out, imp_str_new(sd + start, sn - start));
    return out;
}

static ImpV str_join(ImpV sep, ImpV lst)
{
    size_t n, i, total = 0;
    size_t seplen = imp_str_bytes(sep);
    const char *sepd = imp_str_data(sep);
    char *buf;
    size_t pos = 0;
    ImpV r;
    if (!imp_v_is_ptr(lst) || imp_obj_type(lst) != IMP_OT_LIST) return imp_str_new("", 0);
    n = imp_list_obj_len(lst);
    for (i = 0; i < n; i++) {
        ImpV e = imp_list_obj_get(lst, i);
        total += imp_v_is_ptr(e) && imp_obj_type(e) == IMP_OT_STR ? imp_str_bytes(e) : imp_str_bytes(to_str(e));
    }
    total += (n > 0 ? n - 1 : 0) * seplen;
    buf = (char *)malloc(total + 1);
    if (!buf) return imp_str_new("", 0);
    for (i = 0; i < n; i++) {
        ImpV e = imp_list_obj_get(lst, i);
        ImpV sv = (imp_v_is_ptr(e) && imp_obj_type(e) == IMP_OT_STR) ? e : to_str(e);
        size_t bl = imp_str_bytes(sv);
        if (i && seplen) { memcpy(buf + pos, sepd, seplen); pos += seplen; }
        if (bl) { memcpy(buf + pos, imp_str_data(sv), bl); pos += bl; }
    }
    buf[pos] = 0;
    r = imp_str_new(buf, pos);
    free(buf);
    return r;
}

/* ---- 字符串补齐/判断类方法的小工具 ---- */

static ImpV str_repeat(ImpV s, long k)
{
    size_t n = imp_str_bytes(s);
    const char *d = imp_str_data(s);
    char *buf;
    ImpV r;
    long j;
    if (k <= 0 || n == 0) return imp_str_new("", 0);
    buf = (char *)malloc(n * (size_t)k + 1);
    if (!buf) return s;
    for (j = 0; j < k; j++) memcpy(buf + (size_t)j * n, d, n);
    buf[n * (size_t)k] = 0;
    r = imp_str_new(buf, n * (size_t)k);
    free(buf);
    return r;
}

/* 把 s 填到 width 个码位：pad 串在左边 left 个、右边 right 个 */
static ImpV str_pad(ImpV s, long width, ImpV pad, long left, long right)
{
    size_t n = imp_str_bytes(s);
    const char *d = imp_str_data(s);
    size_t plen = imp_str_bytes(pad);
    const char *pd = imp_str_data(pad);
    char *buf;
    size_t pos = 0, i;
    ImpV r;
    if (plen == 0) return s;
    /* zfill/ljust/rjust 会把「宽度 - 现有长度」直接当填充个数传进来，宽度比原串短时
     * 这个差是负数。以前这里不拦，负 long 转成 size_t 就成了天文数字，乘 plen 再加 n
     * 溢出成一个很小的 malloc，随后 memcpy 把堆写穿（实测 "123456".zfill(3) 直接崩进程）。
     * 差为负就等于不用填，返回原串。 */
    if (left < 0) left = 0;
    if (right < 0) right = 0;
    if (left == 0 && right == 0) return s;
    if ((size_t)(left + right) > (SIZE_MAX - n - 1) / plen) return s;
    buf = (char *)malloc((size_t)(left + right) * plen + n + 1);
    if (!buf) return s;
    for (i = 0; i < (size_t)left; i++) { memcpy(buf + pos, pd, plen); pos += plen; }
    memcpy(buf + pos, d, n); pos += n;
    for (i = 0; i < (size_t)right; i++) { memcpy(buf + pos, pd, plen); pos += plen; }
    buf[pos] = 0;
    r = imp_str_new(buf, pos);
    free(buf);
    return r;
}

static long str_rfind_cp(ImpV s, ImpV sub)
{
    size_t sn = imp_str_bytes(s), bn = imp_str_bytes(sub);
    const char *sd = imp_str_data(s), *bd = imp_str_data(sub);
    size_t i;
    if (bn == 0 || bn > sn) return -1;
    for (i = sn - bn + 1; i-- > 0;) {
        if (memcmp(sd + i, bd, bn) == 0) {
            /* 跟 str_find_cp 一样换成码位下标：以前直接返回字节偏移，
               中文串上的 rfind 和 find 给的不是同一个坐标系。 */
            size_t k, cp = 0;
            for (k = 0; k < i; k++) if (((unsigned char)sd[k] & 0xC0) != 0x80) cp++;
            return (long)cp;
        }
    }
    return -1;
}

static int str_all_kind(ImpV s, int kind)
{
    size_t n = imp_str_bytes(s);
    const char *d = imp_str_data(s);
    size_t i;
    if (n == 0) return 0;
    for (i = 0; i < n; i++) {
        unsigned char c = (unsigned char)d[i];
        int ok;
        if (c >= 0x80) { if (kind == 3) ok = 0; else ok = 1; }
        else if (kind == 0) ok = (c >= '0' && c <= '9');
        else if (kind == 1) ok = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'));
        else if (kind == 2) ok = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'));
        else ok = (c == ' ' || c == '\t' || c == '\n' || c == '\r');
        if (!ok) return 0;
    }
    return 1;
}

/* 新模块的全局表：先塞满内建，这样模块函数里的 print/len/str 直接查得到，
 * LOAD_GLOBAL 也就不需要为主程序全局留后门。 */
static ImpV new_module_dict(void)
{
    ImpV d = imp_dict_obj_new();
    int i;
    /* 内建不在 g_globals 里，而在 g_bi[] 内置表；直接抄进去最省事，
     * 模块函数的 LOAD_GLOBAL 就不必再为主程序全局开后门。 */
    for (i = 0; i < BI_COUNT; i++)
        imp_dict_obj_set(d, g_bi_names[i], strlen(g_bi_names[i]), g_bi[i]);
    /* 别名也要进模块表：模块函数里的 LOAD_GLOBAL 只认这张表（刻意不回退主程序全局），
     * 少这一步，std/image 里的 fileexists(path) 就是「名字未定义：fileexists」。 */
    for (i = 0; g_bi_alias[i].alias; i++) {
        const char *an = g_bi_alias[i].alias;
        ImpV v = imp_builtin_lookup(an, strlen(an));
        if (!imp_v_is_nil(v)) imp_dict_obj_set(d, an, strlen(an), v);
    }
    /* 扩展包的 46 个名字同样要进模块表，否则模块函数里 filelist() 之类会「名字未定义」 */
    for (i = 0; i < imp_bi_pack_count(); i++) {
        const char *pn = imp_bi_pack_name(i);
        ImpV pv = imp_bi_pack_value(i);
        if (pn && !imp_v_is_nil(pv)) imp_dict_obj_set(d, pn, strlen(pn), pv);
    }
    return d;
}

/* 把模块表里所有函数（含类的成员方法）的 mod 指向这张表。
 * 不做这一步，模块函数被外部调用时 LOAD_GLOBAL 会查到主程序的表上。 */
static void bind_module_funcs(ImpV tbl_owner, ImpV tbl)
{
    size_t cursor = 0, klen;
    const char *k;
    int64_t val;
    ImpDictO *D;
    if (!imp_v_is_ptr(tbl_owner)) return;
    if (imp_obj_type(tbl_owner) != IMP_OT_DICT) return;
    D = (ImpDictO *)imp_v_as_ptr(tbl_owner);
    if (!D) return;
    while (imp_dict_iter(&D->d, &cursor, &k, &klen, &val)) {
        ImpV v = (ImpV)(uint64_t)val;
        if (!imp_v_is_ptr(v)) continue;
        if (imp_obj_type(v) == IMP_OT_FUNC) {
            imp_v_as_func(v)->mod = tbl;
        } else if (imp_obj_type(v) == IMP_OT_CLASS) {
            ImpClassO *c = (ImpClassO *)imp_v_as_ptr(v);
            if (imp_v_is_ptr(c->members) && imp_obj_type(c->members) == IMP_OT_DICT)
                bind_module_funcs(c->members, tbl);
        }
    }
}

static ImpV method_call(int m, ImpV *a, int argc)
{
    ImpV self = argc > 0 ? a[0] : imp_v_nil();
    ImpV x1 = argc > 1 ? a[1] : imp_v_nil();
    ImpV x2 = argc > 2 ? a[2] : imp_v_nil();
    switch (m) {
    case M_L_APPEND:
        if (imp_v_is_ptr(self) && imp_obj_type(self) == IMP_OT_LIST) imp_list_obj_push(self, x1);
        return imp_v_nil();
    case M_L_POP: {
        /* pop() 弹末尾，pop(i) 弹第 i 个（i 是负数就从头走）。带下标那次要把尾巴整体左移。 */
        ImpListO *L = (ImpListO *)imp_v_as_ptr(self);
        if (!L || L->len == 0) return imp_v_nil();
        if (argc < 2 || !imp_v_is_int(x1)) return L->items[--L->len];
        {
            long long i = (long long)imp_v_as_int(x1);
            ImpV v;
            if (i < 0) i += (long)L->len;
            if (i < 0 || (size_t)i >= L->len) return imp_v_nil();
            v = L->items[i];
            if ((size_t)i + 1 < L->len) memmove(L->items + i, L->items + i + 1,
                                               sizeof(ImpV) * (L->len - (size_t)i - 1));
            L->len--;
            return v;
        }
    }
    case M_L_LEN:
        return imp_v_int((int32_t)imp_list_obj_len(self));
    case M_L_REVERSE: {
        ImpListO *L = (ImpListO *)imp_v_as_ptr(self);
        size_t i;
        if (!L) return imp_v_nil();
        for (i = 0; i < L->len / 2; i++) {
            ImpV t = L->items[i];
            L->items[i] = L->items[L->len - 1 - i];
            L->items[L->len - 1 - i] = t;
        }
        return imp_v_nil();
    }
    case M_L_CLEAR: {
        ImpListO *L = (ImpListO *)imp_v_as_ptr(self);
        if (L) L->len = 0;
        return imp_v_nil();
    }
    case M_L_EXTEND: {
        size_t i, n;
        if (!imp_v_is_ptr(x1) || imp_obj_type(x1) != IMP_OT_LIST) return imp_v_nil();
        n = imp_list_obj_len(x1);
        for (i = 0; i < n; i++) imp_list_obj_push(self, imp_list_obj_get(x1, i));
        return imp_v_nil();
    }
    case M_L_INSERT: {
        ImpListO *L = (ImpListO *)imp_v_as_ptr(self);
        long long idx = imp_v_is_int(x1) ? (long long)imp_v_as_int(x1) : 0;
        if (!L) return imp_v_nil();
        if (idx < 0) idx = 0;
        if ((size_t)idx > L->len) idx = (long)L->len;
        imp_list_obj_push(self, imp_v_nil());          /* 先长一格 */
        {
            size_t k = L->len - 1;
            while (k > (size_t)idx) { L->items[k] = L->items[k - 1]; k--; }
            L->items[idx] = x2;
        }
        return imp_v_nil();
    }
    case M_L_INDEX: {
        size_t i, n = imp_list_obj_len(self);
        for (i = 0; i < n; i++) if (imp_v_equal(imp_list_obj_get(self, i), x1)) return imp_v_int((int32_t)i);
        return imp_v_int(-1);
    }
    case M_L_GET: {
        ImpListO *l = (ImpListO *)imp_v_as_ptr(self);
        long long i = imp_v_is_int(x1) ? (long long)imp_v_as_int(x1) : 0;
        if (i < 0) i += (long)l->len;
        if (i < 0 || (size_t)i >= l->len) return imp_v_nil();
        return l->items[i];
    }
    case M_L_SET: {
        ImpListO *l = (ImpListO *)imp_v_as_ptr(self);
        long long i = imp_v_is_int(x1) ? (long long)imp_v_as_int(x1) : 0;
        if (i < 0) i += (long)l->len;
        if (i >= 0 && (size_t)i < l->len) l->items[i] = x2;
        return imp_v_nil();
    }
    case M_L_SUM: {
        ImpListO *l = (ImpListO *)imp_v_as_ptr(self);
        double s = 0.0;
        size_t i;
        for (i = 0; i < l->len; i++) {
            ImpV v = l->items[i];
            if (imp_v_is_int(v)) s += (double)imp_v_as_int(v);
            else if (imp_v_is_number(v)) s += imp_v_as_double(v);
        }
        if (s == (double)(long)s && s > -2147483648.0 && s < 2147483647.0)
            return imp_v_int((int32_t)s);
        return imp_v_double(s);
    }
    case M_L_SORT: {
        ImpListO *l = (ImpListO *)imp_v_as_ptr(self);
        sort_vals(l->items, l->len);
        return self;
    }
    case M_L_COPY: {
        ImpListO *l = (ImpListO *)imp_v_as_ptr(self);
        ImpV r = imp_list_obj_new(l->len + 1);
        size_t i;
        for (i = 0; i < l->len; i++) imp_list_obj_push(r, l->items[i]);
        return r;
    }
    case M_L_COUNT: {
        ImpListO *l = (ImpListO *)imp_v_as_ptr(self);
        size_t i;
        long n = 0;
        for (i = 0; i < l->len; i++) if (imp_v_equal(l->items[i], x1)) n++;
        return imp_v_int((int32_t)n);
    }
    case M_L_FIRST: {
        ImpListO *l = (ImpListO *)imp_v_as_ptr(self);
        return l->len ? l->items[0] : imp_v_nil();
    }
    case M_L_LAST: {
        ImpListO *l = (ImpListO *)imp_v_as_ptr(self);
        return l->len ? l->items[l->len - 1] : imp_v_nil();
    }
    case M_L_SLICE: {
        ImpListO *l = (ImpListO *)imp_v_as_ptr(self);
        long long a = imp_v_is_int(x1) ? (long long)imp_v_as_int(x1) : 0;
        long long b = (argc > 2 && imp_v_is_int(x2)) ? (long long)imp_v_as_int(x2) : (long)l->len;
        ImpV r;
        size_t i;
        if (a < 0) a += (long)l->len;
        if (b < 0) b += (long)l->len;
        if (a < 0) a = 0;
        if (b > (long)l->len) b = (long)l->len;
        r = imp_list_obj_new((size_t)(b > a ? b - a : 0) + 1);
        for (i = (size_t)a; i < (size_t)b; i++) imp_list_obj_push(r, l->items[i]);
        return r;
    }
    case M_L_REMOVE: {
        ImpListO *l = (ImpListO *)imp_v_as_ptr(self);
        size_t i, j;
        for (i = 0; i < l->len; i++) {
            if (imp_v_equal(l->items[i], x1)) {
                for (j = i; j + 1 < l->len; j++) l->items[j] = l->items[j + 1];
                l->len--;
                return imp_v_bool(1);
            }
        }
        return imp_v_bool(0);
    }
    case M_L_CONTAINS: {
        size_t i, n = imp_list_obj_len(self);
        for (i = 0; i < n; i++) if (imp_v_equal(imp_list_obj_get(self, i), x1)) return imp_v_bool(1);
        return imp_v_bool(0);
    }
    case M_S_UPPER: return str_case(self, 1);
    case M_S_LOWER: return str_case(self, 0);
    case M_S_STRIP: return str_strip(self);
    case M_S_FIND: return imp_v_int((int32_t)str_find_cp(self, x1));
    case M_S_REPLACE: return str_replace(self, x1, x2);
    case M_S_STARTSWITH: return str_starts_with(self, x1) ? imp_v_bool(1) : imp_v_bool(0);
    case M_S_ENDSWITH: return str_ends_with(self, x1) ? imp_v_bool(1) : imp_v_bool(0);
    case M_S_CONTAINS: return str_find_cp(self, x1) >= 0 ? imp_v_bool(1) : imp_v_bool(0);
    case M_S_SPLIT: return str_split(self, x1);
    case M_S_JOIN: return str_join(self, x1);
    case M_S_RFIND: return imp_v_int((int32_t)str_rfind_cp(self, x1));
    case M_S_GET: {
        long long i = imp_v_is_int(x1) ? (long long)imp_v_as_int(x1) : 0;
        /* 负下标要先回绕再取一位：以前直接把 i 和 i+1 交给 slice，
           i=-1 时上界成了 0，切片空掉，"abc".get(-1) 给出空串，和 slice(-1) 自相矛盾。 */
        if (i < 0) i += (long)imp_str_len_cp(self);
        if (i < 0) return imp_str_new("", 0);
        return imp_str_slice_cp(self, i, i + 1);
    }
    case M_S_ZFILL: {
        long long w = imp_v_is_int(x1) ? (long long)imp_v_as_int(x1) : 0;
        return str_pad(self, w, imp_str_new("0", 1), w - (long)imp_str_len_cp(self), 0);
    }
    case M_S_LJUST: {
        long long w = imp_v_is_int(x1) ? (long long)imp_v_as_int(x1) : 0;
        ImpV pd = (argc > 2 && imp_v_is_ptr(x2) && imp_obj_type(x2) == IMP_OT_STR) ? x2 : imp_str_new(" ", 1);
        return str_pad(self, w, pd, 0, w - (long)imp_str_len_cp(self));
    }
    case M_S_RJUST: {
        long long w = imp_v_is_int(x1) ? (long long)imp_v_as_int(x1) : 0;
        ImpV pd = (argc > 2 && imp_v_is_ptr(x2) && imp_obj_type(x2) == IMP_OT_STR) ? x2 : imp_str_new(" ", 1);
        return str_pad(self, w, pd, w - (long)imp_str_len_cp(self), 0);
    }
    case M_S_CENTER: {
        long long w = imp_v_is_int(x1) ? (long long)imp_v_as_int(x1) : 0;
        ImpV pd = (argc > 2 && imp_v_is_ptr(x2) && imp_obj_type(x2) == IMP_OT_STR) ? x2 : imp_str_new(" ", 1);
        {
            long total = w - (long)imp_str_len_cp(self);
            if (total <= 0) return self;
            return str_pad(self, w, pd, total / 2, total - total / 2);
        }
    }
    case M_S_LSTRIP: case M_S_RSTRIP: {
        size_t n = imp_str_bytes(self);
        const char *d = imp_str_data(self);
        size_t a0 = 0, b0 = n;
        if (m == M_S_LSTRIP) {
            while (a0 < b0) {
                char c = d[a0];
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') a0++; else break;
            }
        } else {
            while (b0 > a0) {
                char c = d[b0 - 1];
                if (c == ' ' || c == '\t' || c == '\n' || c == '\r') b0--; else break;
            }
        }
        return imp_str_new(d + a0, b0 - a0);
    }
    case M_S_ISDIGIT: return imp_v_bool(str_all_kind(self, 0));
    case M_S_ISALPHA: return imp_v_bool(str_all_kind(self, 1));
    case M_S_ISALNUM: return imp_v_bool(str_all_kind(self, 2));
    case M_S_ISSPACE: return imp_v_bool(str_all_kind(self, 3));
    case M_S_COUNT: {
        size_t sn = imp_str_bytes(self), bn = imp_str_bytes(x1);
        const char *sd = imp_str_data(self), *bd = imp_str_data(x1);
        size_t i, k = 0;
        if (bn == 0 || bn > sn) return imp_v_int(0);
        for (i = 0; i + bn <= sn; ) {
            if (memcmp(sd + i, bd, bn) == 0) { k++; i += bn; }
            else i++;
        }
        return imp_v_int((int32_t)k);
    }
    case M_S_CAPITALIZE: {
        /* 首字母大写、其余小写：先整串转小写，再把第 0 个码位单独大写后拼回去 */
        ImpV lo = str_case(self, 0);
        ImpV head = str_case(imp_str_slice_cp(lo, 0, 1), 1);
        ImpV tail;
        char *buf;
        ImpV r;
        size_t hn = imp_str_bytes(head), tn, tl;
        tail = imp_str_slice_cp(lo, 1, imp_str_len_cp(lo));
        tn = imp_str_bytes(tail);
        tl = 0;
        buf = (char *)malloc(hn + tn + 1);
        if (!buf) return lo;
        buf[tl] = 0;
        tl = 0;
        memcpy(buf + tl, imp_str_data(head), hn); tl += hn;
        memcpy(buf + tl, imp_str_data(tail), tn); tl += tn;
        buf[tl] = 0;
        r = imp_str_new(buf, tl);
        free(buf);
        return r;
    }
    case M_S_SLICE: {
        long long a = imp_v_is_int(x1) ? (long long)imp_v_as_int(x1) : 0;
        long long b = argc > 2 && imp_v_is_int(x2) ? (long long)imp_v_as_int(x2) : (long)imp_str_len_cp(self);
        return imp_str_slice_cp(self, a, b);
    }
    case M_S_CP_AT: {
        long long i = imp_v_is_int(x1) ? (long long)imp_v_as_int(x1) : 0;
        return imp_v_int((int32_t)imp_str_cp_at(self, (size_t)i));
    }
    case M_S_REPEAT: {
        long long k = imp_v_is_int(x1) ? (long long)imp_v_as_int(x1) : 0;
        size_t n = imp_str_bytes(self);
        const char *d = imp_str_data(self);
        char *buf;
        ImpV r;
        if (k <= 0 || n == 0) return imp_str_new("", 0);
        buf = (char *)malloc(n * (size_t)k + 1);
        if (!buf) return self;
        { long j; for (j = 0; j < k; j++) memcpy(buf + (size_t)j * n, d, n); }
        buf[n * (size_t)k] = 0;
        r = imp_str_new(buf, n * (size_t)k);
        free(buf);
        return r;
    }
    case M_D_KEYS: case M_D_VALUES: case M_D_ITEMS: {
        ImpV out = imp_list_obj_new(8);
        size_t cursor = 0, klen;
        const char *k;
        int64_t val;
        ImpDictO *D = (ImpDictO *)imp_v_as_ptr(self);
        if (!D) return out;
        while (imp_dict_iter(&D->d, &cursor, &k, &klen, &val)) {
            ImpV kv = imp_str_new(k, klen);
            if (m == M_D_KEYS) imp_list_obj_push(out, kv);
            else if (m == M_D_VALUES) imp_list_obj_push(out, (ImpV)(uint64_t)val);
            else {
                /* items()：以前这一支是三目表达式两边都写 imp_v_nil()，
                 * 于是 {"a":1,"b":2}.items() 恒等于 [nil, nil] —— 长度对、内容全空。
                 * 现在给 [键, 值] 两元素表，和解释器同一形态。 */
                ImpV pair = imp_list_obj_new(2);
                imp_list_obj_push(pair, kv);
                imp_list_obj_push(pair, (ImpV)(uint64_t)val);
                imp_list_obj_push(out, pair);
            }
        }
        return out;
    }
    case M_D_GET: {
        ImpV out;
        char kb[64];
        size_t kl;
        const char *kp = key_bytes(x1, kb, sizeof(kb), &kl);
        if (imp_dict_obj_get(self, kp, kl, &out)) return out;
        return argc > 2 ? x2 : imp_v_nil();
    }
    case M_D_HAS: {
        ImpV out;
        char kb[64];
        size_t kl;
        const char *kp = key_bytes(x1, kb, sizeof(kb), &kl);
        return imp_dict_obj_get(self, kp, kl, &out) ? imp_v_bool(1) : imp_v_bool(0);
    }
    case M_D_SET: {
        char kb[64];
        size_t kl;
        const char *kp = key_bytes(x1, kb, sizeof(kb), &kl);
        imp_dict_obj_set(self, kp, kl, x2);
        return self;
    }
    case M_D_LEN: return imp_v_int((int32_t)imp_dict_obj_len(self));
    case M_D_CLEAR: {
        ImpDictO *D = (ImpDictO *)imp_v_as_ptr(self);
        if (D) imp_dict_clear(&D->d);
        return imp_v_nil();
    }
    case M_D_REMOVE: {
        char kb[64];
        size_t kl;
        const char *kp = key_bytes(x1, kb, sizeof(kb), &kl);
        imp_dict_obj_del(self, kp, kl);
    }
        return imp_v_nil();
    default:
        return imp_v_nil();
    }
}

static ImpV call_builtin(int bi, ImpV *args, int argc)
{
    g_vm.stats.builtin_calls++;
    /* 内置函数体里会成批 new 对象（find_all 一次就能造几万个），这些对象只由 C 局部变量
     * 持有、不在 VM 值栈上。整个过程必须禁止自动回收，否则它们会被当成垃圾收掉：
     * 之后 push 进去的就是已释放内存，表现为列表长度神奇地少一大截。 */
    imp_gc_defer(1);
    /* 扩展包内建：bi 落在 PACK_BASE 之后的都分流过去，不参与下面这张 switch */
    if (bi >= IMP_BI_PACK_BASE) return imp_bi_pack_call(bi - IMP_BI_PACK_BASE, args, argc);
    switch (bi) {
    case BI_EXIT: {
        long long code = 0;
        if (argc > 0) {
            ImpV a = args[0];
            if (imp_v_is_int(a)) code = imp_v_as_int(a);
            else if (imp_v_is_double(a)) code = (long long)imp_v_as_double(a);
            else {
                set_rt_error(g_vm.line, "ValueError", "E1005",
                    "exit() 的退出码必须是整数，别的类型说不清是几号退出。",
                    "传 0-255 的整数，例如 exit(0) / exit(3)。",
                    "exit() 的退出码不是整数");
                return imp_v_nil();
            }
        }
        g_vm.exit_code = (int)(code & 0xFF);
        g_vm.exit_flag = 1;
        return imp_v_nil();
    }
    case BI_FFI_ALLOC: {
        int64_t want = 8;
        if (argc > 0) { int64_t x = 8; if (vm_to_i64(args[0], &x)) want = x; }
        {
            int64_t a = imp_ffi_alloc(want);
            if (!a) {
                set_rt_error(0, "FFIError", "E1099",
                    "ffi_alloc 失败：单次分配失败，或已登记的缓冲区到了 128 块上限（登记后不释放）。",
                    "复用同一块缓冲；确实要更多块就先停掉不用的模块（每进程上限 128）。",
                    "ffi_alloc(%lld) 返回 0", (long long)want);
                return imp_v_nil();
            }
            return imp_int_from_i64(a);
        }
    }
    case BI_FFI_ALLOC_STR: {
        ImpV s = (argc > 0) ? to_str(args[0]) : imp_str_new("", 0);
        int64_t a = imp_ffi_alloc_str(imp_str_data(s));
        if (!a) {
            set_rt_error(0, "FFIError", "E1099",
                "ffi_alloc_str 失败：已登记的缓冲区到了 128 块上限。",
                "复用缓冲；每进程上限 128 块且不释放。",
                "ffi_alloc_str 返回 0");
            return imp_v_nil();
        }
        return imp_int_from_i64(a);
    }
    case BI_FFI_BUFFER_SIZE: {
        int64_t addr = 0, sz = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (!imp_ffi_buffer_size(addr, &sz)) {
            set_rt_error(0, "FFIError", "E1099",
                "这个句柄不是 ffi_alloc / ffi_alloc_str 发出来的缓冲区地址。",
                "用 ffi_alloc 的返回值当句柄；想把任意地址当串读用 ffi_read_str_at。",
                "ffi_buffer_size：句柄无效");
            return imp_v_nil();
        }
        return imp_int_from_i64(sz);
    }
    case BI_FFI_READ_I64: case BI_FFI_READ_F64: {
        int64_t addr = 0, off = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (argc > 1) vm_to_i64(args[1], &off);
        if (bi == BI_FFI_READ_I64) {
            int64_t v = 0;
            if (!imp_ffi_read(addr, off, &v, 8)) {
                set_rt_error(0, "FFIError", "E1099",
                    "读越界或句柄无效：ffi_read_i64 只读 ffi_alloc 出来的块。",
                    "确认句柄来自 ffi_alloc，并让 offset + 8 不超过块大小（ffi_buffer_size 可查）。",
                    "ffi_read_i64：offset=%lld 越界", (long long)off);
                return imp_v_nil();
            }
            return imp_int_from_i64(v);
        } else {
            double dv = 0.0;
            if (!imp_ffi_read(addr, off, &dv, 8)) {
                set_rt_error(0, "FFIError", "E1099",
                    "读越界或句柄无效：ffi_read_f64 只读 ffi_alloc 出来的块。",
                    "确认句柄来自 ffi_alloc，并让 offset + 8 不超过块大小（ffi_buffer_size 可查）。",
                    "ffi_read_f64：offset=%lld 越界", (long long)off);
                return imp_v_nil();
            }
            return imp_v_double(dv);
        }
    }
    case BI_FFI_WRITE_I64: case BI_FFI_WRITE_F64: {
        int64_t addr = 0, off = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (argc > 2) vm_to_i64(args[2], &off);
        if (bi == BI_FFI_WRITE_I64) {
            int64_t v = 0;
            if (argc > 1) vm_to_i64(args[1], &v);
            if (!imp_ffi_write(addr, off, &v, 8)) {
                set_rt_error(0, "FFIError", "E1099",
                    "写越界或句柄无效：ffi_write_i64 只写 ffi_alloc 出来的块。",
                    "确认句柄来自 ffi_alloc，并让 offset + 8 不超过块大小。",
                    "ffi_write_i64：offset=%lld 越界", (long long)off);
                return imp_v_nil();
            }
            return imp_int_from_i64(v);
        } else {
            double dv = (argc > 1) ? imp_v_as_double(args[1]) : 0.0;
            if (!imp_ffi_write(addr, off, &dv, 8)) {
                set_rt_error(0, "FFIError", "E1099",
                    "写越界或句柄无效：ffi_write_f64 只写 ffi_alloc 出来的块。",
                    "确认句柄来自 ffi_alloc，并让 offset + 8 不超过块大小。",
                    "ffi_write_f64：offset=%lld 越界", (long long)off);
                return imp_v_nil();
            }
            return imp_v_double(dv);
        }
    }
    case BI_FFI_READ_STR: {
        int64_t addr = 0, off = 0, sz = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (argc > 1) vm_to_i64(args[1], &off);
        if (!imp_ffi_buffer_size(addr, &sz) || off < 0 || off >= sz) {
            set_rt_error(0, "FFIError", "E1099",
                "ffi_read_str 的句柄无效或 offset 超出块范围。",
                "句柄用 ffi_alloc / ffi_alloc_str 的返回值；offset 从 0 到 size-1。",
                "ffi_read_str：offset=%lld", (long long)off);
            return imp_v_nil();
        }
        {
            size_t room = (size_t)(sz - off);
            char *buf = (char *)malloc(room + 1);
            size_t n = 0;
            if (!buf) return imp_str_new("", 0);
            if (!imp_ffi_read(addr, off, buf, (int64_t)room)) { free(buf); return imp_str_new("", 0); }
            while (n < room && buf[n]) n++;
            {
                ImpV r = imp_str_new(buf, n);
                free(buf);
                return r;
            }
        }
    }
    case BI_FFI_WRITE_STR: {
        int64_t addr = 0, off = 0;
        ImpV s = (argc > 1) ? to_str(args[1]) : imp_str_new("", 0);
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (argc > 2) vm_to_i64(args[2], &off);
        if (!imp_ffi_write(addr, off, imp_str_data(s), (int64_t)imp_str_bytes(s))) {
            set_rt_error(0, "FFIError", "E1099",
                "字符串写越界或句柄无效（ffi_write_str 不写结尾 0，块里要自己留位置）。",
                "用 ffi_alloc_str 或把块开大一点，让 offset + 串长不超过块大小。",
                "ffi_write_str：offset=%lld 越界", (long long)off);
            return imp_v_nil();
        }
        return s;
    }
    case BI_FFI_READ_STR_AT: {
        int64_t addr = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        {
            const char *p = imp_ffi_str_at(addr);
            return imp_str_new(p, strlen(p));
        }
    }
    case BI_FFI_OPEN: {
        /* std/image、std/socket、std/ipc 都是「先 configure(path)，之后把同一个路径当句柄」。
         * 打开失败返回 nil 而不是报错：std/image 的 _maybe 就是靠 nil 判断「这台机器没有这个绑定」。
         * 不在白名单才报错 —— 那是配置问题，不该被静默忽略。 */
        char err[256];
        char path[512];
        size_t n = 0;
        int rc;
        if (argc > 0) {
            ImpV s = to_str(args[0]);
            n = imp_str_bytes(s);
            if (n >= sizeof(path)) n = sizeof(path) - 1;
            memcpy(path, imp_str_data(s), n);
        }
        path[n] = '\0';
        err[0] = '\0';
        rc = imp_ffi_open(path, err, (int)sizeof(err));
        if (rc == 0) {
            set_rt_error(0, "FFIError", "E1099",
                "库不在 FFI 白名单里（.impor/ffi_allow.json 的 allow 数组，按文件名匹配）。",
                "把库名写进清单；系统库（kernel32/msvcrt/ws2_32…）可以直接用。",
                "ffi_open：%s 不在 FFI 白名单里", path);
            return imp_v_nil();
        }
        if (rc < 0) return imp_v_nil();
        return imp_str_new(path, n);
    }
    case BI_FFI_FREE: {
        int64_t addr = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        return imp_int_from_i64((int64_t)imp_ffi_free(addr));
    }
    case BI_FFI_RESET:
        return imp_int_from_i64((int64_t)imp_ffi_reset());
    case BI_FFI_BUFFERS:
        return imp_int_from_i64((int64_t)imp_ffi_count());
    case BI_MEM_GET8: {
        int64_t addr = 0;
        int b = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (!imp_ffi_mem_get8(addr, &b)) {
            set_rt_error(0, "FFIError", "E1099",
                "mem_get8 的地址是 0：空指针不能解引用。",
                "先 mem.alloc 拿一个非零地址；释放后不要再读。",
                "mem_get8(0)");
            return imp_v_nil();
        }
        return imp_int_from_i64((int64_t)b);
    }
    case BI_MEM_PUT8: {
        int64_t addr = 0, v = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (argc > 1) vm_to_i64(args[1], &v);
        if (!imp_ffi_mem_put8(addr, (int)v)) {
            set_rt_error(0, "FFIError", "E1099",
                "mem_put8 的地址是 0：空指针不能写。",
                "先 mem.alloc 拿一个非零地址。",
                "mem_put8(0)");
            return imp_v_nil();
        }
        return imp_int_from_i64(addr);
    }
    case BI_FFI_CALL: {
        /* ffi_call(lib, fn, args, ret, argtypes[, cc])
         * 类型名表与自举侧 rt_ffi_kind 完全一致；整数与浮点混用两边都拒。 */
        ImpFfiArg br[6];
        char err[320];
        int n = 0, i, ret_kind;
        int64_t ri = 0;
        double rd = 0.0;
        const char *rs = 0;
        ImpV fnv, libv, plist, rt, tlist;

        if (argc < 2 || !imp_v_is_ptr(args[1]) || imp_obj_type(args[1]) != IMP_OT_STR) {
            set_rt_error(0, "FFIError", "E1099",
                "ffi_call 的第 2 个参数必须是函数名字符串。",
                "写成 ffi_call(lib, \"VirtualAlloc\", [0, size, 12288, 4], \"int\", [\"int\",\"int\",\"int\",\"int\"])。",
                "ffi_call 少了函数名");
            return imp_v_nil();
        }
        libv  = args[0];
        fnv   = args[1];
        plist = (argc > 2 && imp_v_is_ptr(args[2]) && imp_obj_type(args[2]) == IMP_OT_LIST) ? args[2] : imp_v_nil();
        rt    = (argc > 3 && imp_v_is_ptr(args[3]) && imp_obj_type(args[3]) == IMP_OT_STR) ? args[3] : imp_v_nil();
        tlist = (argc > 4 && imp_v_is_ptr(args[4]) && imp_obj_type(args[4]) == IMP_OT_LIST) ? args[4] : imp_v_nil();

        if (!imp_v_is_ptr(libv) || imp_obj_type(libv) != IMP_OT_STR) {
            set_rt_error(0, "FFIError", "E1099",
                "ffi_call 的第 1 个参数必须是库名字符串（可以是全路径，也可以是裸名）。",
                "写成 ffi_call(\"C:/Windows/System32/msvcrt.dll\", \"memset\", [...], \"int\", [...])。",
                "ffi_call 少了库名");
            return imp_v_nil();
        }
        if (!imp_v_is_nil(plist)) n = (int)imp_list_obj_len(plist);
        {
            int tn = imp_v_is_nil(tlist) ? 0 : (int)imp_list_obj_len(tlist);
            if (tn < n) n = tn;      /* 类型表比实参短：按自举侧口径取小 */
        }
        if (n > 6) n = 6;
        for (i = 0; i < n; i++) {
            ImpV v = imp_list_obj_get(plist, (size_t)i);
            ImpV tv = imp_list_obj_get(tlist, (size_t)i);
            char tname[32];
            const char *tp;
            br[i].kind = 0; br[i].i = 0; br[i].d = 0.0; br[i].s = 0;
            if (!imp_v_is_ptr(tv) || imp_obj_type(tv) != IMP_OT_STR) {
                set_rt_error(0, "FFIError", "E1099",
                    "参数类型表里每一项都必须是字符串（\"int\" / \"cstr\" / \"addr\" / \"float\"）。",
                    "第 5 个参数写成 [\"int\", \"cstr\"] 这样的列表，长度与实参一致。",
                    "ffi_call：第 %d 个类型不是字符串", i);
                return imp_v_nil();
            }
            {
                size_t tl = imp_str_bytes(tv);
                const char *td = imp_str_data(tv);
                if (tl >= sizeof(tname)) tl = sizeof(tname) - 1;
                memcpy(tname, td, tl);
                tname[tl] = '\0';
            }
            tp = tname;
            br[i].kind = imp_ffi_arg_kind(tp);
            if (!br[i].kind) {
                set_rt_error(0, "FFIError", "E1099",
                    "不认识的参数类型名。",
                    "只用 int / int32 / int64 / bool / addr / ptr / void* / cstr / str / float / double / f64。",
                    "ffi_call：不认识的参数类型 \"%s\"", tp);
                return imp_v_nil();
            }
            if (br[i].kind == IMP_FFI_ARG_CSTR) {
                ImpV sv = to_str(v);
                br[i].s = imp_str_data(sv);
            } else if (br[i].kind == IMP_FFI_ARG_DOUBLE) {
                br[i].d = imp_v_as_double(v);
            } else {
                int64_t x = 0;
                if (!vm_to_i64(v, &x)) {
                    set_rt_error(0, "FFIError", "E1099",
                        "这个位置要整数或地址：FFI 只按整数寄存器传参。",
                        "句柄/地址用整数一路传；字符串位置在类型表里写 \"cstr\"。",
                        "ffi_call：第 %d 个参数不可转成整数", i);
                    return imp_v_nil();
                }
                br[i].i = x;
            }
        }
        {
            char rname[32];
            const char *rp = "int";
            if (!imp_v_is_nil(rt)) {
                size_t rl = imp_str_bytes(rt);
                const char *rd2 = imp_str_data(rt);
                if (rl >= sizeof(rname)) rl = sizeof(rname) - 1;
                memcpy(rname, rd2, rl);
                rname[rl] = '\0';
                rp = rname;
            }
            ret_kind = imp_ffi_ret_kind(rp);
        }

        if (!imp_ffi_call(imp_str_data(libv), imp_str_data(fnv), br, n, ret_kind,
                          &ri, &rd, &rs, err, (int)sizeof(err))) {
            {
                /* rs 指向库自己的内存：立刻复制，别留指针 */
                ImpV why = imp_str_new(err, strlen(err));
                set_rt_error(0, "FFIError", "E1099",
                    "FFI 调用被拒绝或失败：库不在白名单 / 符号不存在 / 签名不支持（详见下面的原因）。",
                    "库名写进 .impor/ffi_allow.json 的 allow 数组（按文件名匹配）；"
                    "符号名核对导出表；整数与浮点参数不要混用。",
                    "%s", imp_str_data(why));
            }
            return imp_v_nil();
        }
        if (ret_kind == IMP_FFI_RET_DOUBLE) return imp_v_double(rd);
        if (ret_kind == IMP_FFI_RET_CSTR) {
            if (!rs) return imp_str_new("", 0);
            return imp_str_new(rs, strlen(rs));
        }
        return imp_int_from_i64(ri);
    }    case BI_ARGS: {
        ImpV r = imp_list_obj_new(g_sargc > 0 ? g_sargc : 8);
        int k;
        for (k = 0; k < g_sargc; k++) imp_list_obj_push(r, vm_arg_str(g_sargv[k]));
        return r;
    }
    case BI_STRBYTES: {
        /* strbytes(s)：整串的 UTF-8 字节，按顺序给成整数列表。
         * strbyte(s,i) 取的是「第 i 个码位的首字节」，跨不过多字节字符；
         * 摘要、编码、协议栈要的是字节流，所以另开这个入口。 */
        ImpV sv = argc > 0 ? args[0] : imp_v_int(0);
        const char *d;
        long n, i;
        ImpV r;
        if (!imp_v_is_ptr(sv) || imp_obj_type(sv) != IMP_OT_STR) return imp_list_obj_new(0);
        d = imp_str_data(sv);
        n = (long)imp_str_bytes(sv);
        r = imp_list_obj_new(n ? n : 8);
        for (i = 0; i < n; i++) imp_list_obj_push(r, imp_v_int((int32_t)(unsigned char)d[i]));
        return r;
    }
    case BI_COPY: {
        /* 浅拷贝：容器换一层新的，里面的元素仍是原来那些引用；str/数字/bool/nil
           不可变，本来就没有"另一份"的概念，原值返回（不报错，免得调用点到处写类型判断）。 */
        ImpV a;
        int t2;
        if (argc < 1) {
            set_rt_error(g_vm.line, "TypeError", "E1005",
                "copy() 需要一个实参。", "写成 copy(x)。", "copy() 少了参数");
            return imp_v_nil();
        }
        a = args[0];
        if (!imp_v_is_ptr(a)) return a;
        t2 = imp_obj_type(a);
        if (t2 == IMP_OT_LIST) {
            ImpListO *src = (ImpListO *)imp_v_as_ptr(a);
            ImpV dst = imp_list_obj_new(src->len ? src->len : 4);
            size_t i;
            if (!imp_v_is_ptr(dst)) { set_err("内存不足"); return imp_v_nil(); }
            for (i = 0; i < src->len; i++) imp_list_obj_push(dst, src->items[i]);
            return dst;
        }
        if (t2 == IMP_OT_DICT) {
            ImpDictO *src = (ImpDictO *)imp_v_as_ptr(a);
            ImpV dst = imp_dict_obj_new();
            size_t cur = 0, klen;
            const char *k;
            int64_t val;
            if (!imp_v_is_ptr(dst)) { set_err("内存不足"); return imp_v_nil(); }
            while (imp_dict_iter(&src->d, &cur, &k, &klen, &val))
                imp_dict_obj_set(dst, k, klen, (ImpV)(uint64_t)val);
            return dst;
        }
        if (t2 == IMP_OT_SET) {
            ImpV dst = imp_set_obj_new(imp_set_obj_len(a) * 2 + 8);
            size_t cur = 0;
            ImpV v;
            if (!imp_v_is_ptr(dst)) { set_err("内存不足"); return imp_v_nil(); }
            while (imp_set_obj_iter(a, &cur, &v)) imp_set_obj_add(dst, v);
            return dst;
        }
        return a;
    }
    case BI_PRINT: {
        int i;
        /* 嵌入模式：一次 print 拼成一整行交给宿主，不碰 stdout。
         * 逐参数回调会让宿主看到半行，还得自己判断换行，得不偿失。 */
        if (g_out_hook) {
            SBuf ob;
            sb_init(&ob);
            for (i = 0; i < argc; i++) {
                ImpV s = to_str(args[i]);
                if (i) sb_ch(&ob, ' ');
                sb_str(&ob, s);
            }
            sb_ch(&ob, '\n');
            if (ob.p) {
                g_out_used += (long long)ob.len;
                if (g_out_limit > 0 && g_out_used > g_out_limit) {
                    free(ob.p);
                    set_rt_error(g_vm.line, "OutputLimit", "E1023",
                        "输出量超过上限：脚本在刷屏，宿主会被拖死。",
                        "先确认是否有不该在循环里的 print；或把输出预算调大。",
                        "输出 %lld 字节，超过上限 %lld", g_out_used, g_out_limit);
                    return imp_v_nil();
                }
                g_out_hook(ob.p, ob.len, g_out_ud);
                free(ob.p);
            }
            return imp_v_nil();
        }
        {
            long long _chunk = 1;   /* 行尾的 \n 也算 */
            for (i = 0; i < argc; i++) _chunk += (long long)imp_str_bytes(to_str(args[i])) + (i ? 1 : 0);
            g_out_used += _chunk;
            if (g_out_limit > 0 && g_out_used > g_out_limit) {
                set_rt_error(g_vm.line, "OutputLimit", "E1023",
                    "输出量超过上限：脚本在刷屏，日志/终端会被拖死。",
                    "先确认是否有不该在循环里的 print；或把 --max-out 调大。",
                    "输出 %lld 字节，超过上限 %lld", g_out_used, g_out_limit);
                return imp_v_nil();
            }
        }
        for (i = 0; i < argc; i++) {
            ImpV s = to_str(args[i]);
            if (i) fputc(' ', stdout);
            fwrite(imp_str_data(s), 1, imp_str_bytes(s), stdout);
        }
        fputc('\n', stdout);
        return imp_v_nil();
    }
    case BI_EXPECT: {
        /* expect(实际, 期望[, 标签])：与参考实现同一份语义（相等则回显实际值） */
        ImpV actual = argc > 0 ? args[0] : imp_v_nil();
        ImpV want   = argc > 1 ? args[1] : imp_v_nil();
        if (!vm_eq(actual, want)) {
            ImpV lab = (argc > 2 && !imp_v_is_nil(args[2])) ? to_str(args[2]) : imp_str_new("expect", 6);
            ImpV ws  = to_str(want);
            ImpV as_ = to_str(actual);
            set_rt_error(g_vm.line, "AssertionError", "E1007",
                         "断言的实际值与期望值不相等：这是测试当场判定的失败，不是运行环境的问题。",
                         "从实际值往回追一步：先确认被测函数的入参，再看它是在哪一步开始偏的。",
                         "%s：期望 %s，实际 %s", imp_str_data(lab), imp_str_data(ws), imp_str_data(as_));
            return imp_v_nil();
        }
        return actual;
    }
    case BI_STRCUT: {
        /* strcut(s, a, b)：按码位切 [a, b)。越界一律夹紧，a >= b 给空串——
         * 与自举后端 rt_strcut 逐条一致（它是 lib/std 扫描器最热的调用）。 */
        long a, b, n;
        if (argc < 1) return imp_str_new("", 0);
        a = argc > 1 ? (long long)imp_v_as_int(args[1]) : 0;
        n = (long)imp_str_len_cp(args[0]);
        b = argc > 2 ? (long long)imp_v_as_int(args[2]) : n;
        if (a < 0) a = 0;
        if (b > n) b = n;
        if (a >= b) return imp_str_new("", 0);
        return imp_str_slice_cp(args[0], a, b);
    }
    case BI_STRBYTE: {
        /* strbyte(s, i)：第 i 个码位的首字节值（0..255），越界给 0。
         * 按码位而不是按字节算，才不会把多字节字符的续字节当成一个字符。 */
        long i, n;
        ImpV ch;
        if (argc < 2) return imp_v_int(0);
        n = (long)imp_str_len_cp(args[0]);
        i = (long long)imp_v_as_int(args[1]);
        if (i < 0 || i >= n) return imp_v_int(0);
        ch = imp_str_slice_cp(args[0], i, i + 1);
        return imp_v_int((int32_t)(unsigned char)imp_str_data(ch)[0]);
    }
    case BI_TO_NUM: case BI_NUM: case BI_TO_FLOAT: {
        /* 三个名字同一套语义：数字原样返回；字符串跳前导空白后，
         * 有 '.'/'e'/'E' 走 strtod 给浮点，否则给整数；空串给 0。
         * 与自举后端 rt_to_num 一致，也与 docs/semantics.md 的 to_num 条目一致。 */
        ImpV v = argc > 0 ? args[0] : imp_v_int(0);
        const char *s;
        char *endp = NULL;
        double dnum;
        if (imp_v_is_number(v)) return v;
        /* 5.19：契约 E1005——非数字字符串是 ValueError，不再静默给 0。 */
        if (!imp_v_is_ptr(v)) {
            set_rt_error(g_vm.line, "ValueError", "E1005",
                "只有数字和数字字符串能转成数字；nil/bool/容器都没有数值含义。",
                "先用 to_str() 看清值，再单独处理空值分支。",
                "只能把数字或数字字符串转成数字");
            return imp_v_nil();
        }
        if (imp_obj_type(v) != IMP_OT_STR) {
            set_rt_error(g_vm.line, "ValueError", "E1005",
                "只有数字和数字字符串能转成数字。",
                "先用 to_str() 看清值，再单独处理容器分支。",
                "只能把数字或数字字符串转成数字");
            return imp_v_nil();
        }
        s = imp_str_data(v);
        if (!s) s = "";
        while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
        if (!*s) {
            set_rt_error(g_vm.line, "ValueError", "E1005",
                "空字符串里没有任何数字字符。",
                "在转换前判空，或给一个默认值（num(s) if len(s) > 0 else 0）。",
                "空字符串里没有数字");
            return imp_v_nil();
        }
        dnum = strtod(s, &endp);
        while (endp && (*endp == ' ' || *endp == '\t' || *endp == '\n' || *endp == '\r')) endp++;
        if (!endp || endp == s || *endp) {
            set_rt_error(g_vm.line, "ValueError", "E1005",
                "这个字符串不是合法数字：num/to_num 不做部分解析，也不猜。",
                "检查字符串内容（多余字母、单位、千分位逗号都会失败）。",
                "字符串不是合法数字（num/to_num）：`%s`", s);
            return imp_v_nil();
        }
        if (strchr(s, '.') || strchr(s, 'e') || strchr(s, 'E')) return imp_v_double(dnum);
        {
            long long ll = atoll(s);
            if (ll >= IMP_INT_MIN && ll <= IMP_INT_MAX) return imp_v_int((int64_t)ll);
            return imp_int_from_i64((int64_t)ll);
        }
    }
    case BI_LEN: {
        if (argc < 1) return imp_v_int(0);
        if (imp_v_is_ptr(args[0])) {
            int t = imp_obj_type(args[0]);
            if (t == IMP_OT_STR) return imp_v_int((int32_t)imp_str_len_cp(args[0]));
            if (t == IMP_OT_LIST) return imp_v_int((int32_t)imp_list_obj_len(args[0]));
            if (t == IMP_OT_DICT) return imp_v_int((int32_t)imp_dict_obj_len(args[0]));
            if (t == IMP_OT_SET) return imp_v_int((int32_t)imp_set_obj_len(args[0]));
        }
        return imp_v_int(0);
    }
    case BI_STR: case BI_TO_STR: return argc ? to_str(args[0]) : imp_str_new("", 0);
    case BI_SQRT: return imp_v_double(argc ? sqrt(imp_v_as_double(args[0])) : 0.0);
    case BI_FLOOR: return imp_v_double(argc ? floor(imp_v_as_double(args[0])) : 0.0);
    case BI_CEIL: return imp_v_double(argc ? ceil(imp_v_as_double(args[0])) : 0.0);
    case BI_ROUND: {
        double x = argc ? imp_v_as_double(args[0]) : 0.0;
        if (argc > 1 && imp_v_is_int(args[1])) {
            /* round(x, n)：乘 10^n 取整再除回来，够用且不引第三方 */
            int n = (int)imp_v_as_int(args[1]);
            double m = 1.0;
            int i;
            if (n > 12) n = 12;
            if (n < -12) n = -12;
            for (i = 0; i < (n < 0 ? -n : n); i++) m *= 10.0;
            if (n >= 0) return imp_v_double(floor(x * m + 0.5) / m);
            return imp_v_double(floor(x / m + 0.5) * m);
        }
        return imp_v_double(floor(x + 0.5));
    }
    case BI_SIN: return imp_v_double(argc ? sin(imp_v_as_double(args[0])) : 0.0);
    case BI_COS: return imp_v_double(argc ? cos(imp_v_as_double(args[0])) : 0.0);
    case BI_TAN: return imp_v_double(argc ? tan(imp_v_as_double(args[0])) : 0.0);
    case BI_ASIN: return imp_v_double(argc ? asin(imp_v_as_double(args[0])) : 0.0);
    case BI_ACOS: return imp_v_double(argc ? acos(imp_v_as_double(args[0])) : 0.0);
    case BI_ATAN: return imp_v_double(argc ? atan(imp_v_as_double(args[0])) : 0.0);
    case BI_ATAN2: return imp_v_double(argc > 1 ? atan2(imp_v_as_double(args[0]), imp_v_as_double(args[1])) : 0.0);
    case BI_EXP: return imp_v_double(argc ? exp(imp_v_as_double(args[0])) : 0.0);
    case BI_LOG: return imp_v_double(argc ? log(imp_v_as_double(args[0])) : 0.0);
    case BI_LOG2: return imp_v_double(argc ? (log(imp_v_as_double(args[0])) / log(2.0)) : 0.0);
    case BI_LOG10: return imp_v_double(argc ? log10(imp_v_as_double(args[0])) : 0.0);
    case BI_POW: return imp_v_double(argc > 1 ? pow(imp_v_as_double(args[0]), imp_v_as_double(args[1])) : 0.0);
    case BI_HYPOT: return imp_v_double(argc > 1 ? sqrt(imp_v_as_double(args[0]) * imp_v_as_double(args[0]) +
                                                     imp_v_as_double(args[1]) * imp_v_as_double(args[1])) : 0.0);
    case BI_MIN: case BI_MAX: {
        /* min(1, 2, 3) 和 min([1,2,3]) 两种都给：写算法时两种都用得上 */
        ImpV best;
        int i;
        if (argc == 1 && imp_v_is_ptr(args[0]) && imp_obj_type(args[0]) == IMP_OT_LIST) {
            size_t n = imp_list_obj_len(args[0]);
            if (!n) return imp_v_nil();
            best = imp_list_obj_get(args[0], 0);
            for (i = 1; i < (int)n; i++) {
                ImpV v = imp_list_obj_get(args[0], (size_t)i);
                if (bi == BI_MIN ? imp_v_lt(v, best) : imp_v_lt(best, v)) best = v;
            }
            return best;
        }
        if (!argc) return imp_v_nil();
        best = args[0];
        for (i = 1; i < argc; i++)
            if (bi == BI_MIN ? imp_v_lt(args[i], best) : imp_v_lt(best, args[i])) best = args[i];
        return best;
    }
    case BI_CHR: {
        uint32_t cp;
        if (!argc) return imp_str_new("", 0);
        cp = (uint32_t)imp_v_as_int(args[0]);
        return imp_str_from_cps(&cp, 1);
    }
    case BI_ORD: {
        if (!argc) return imp_v_int(0);
        if (!imp_v_is_ptr(args[0]) || imp_obj_type(args[0]) != IMP_OT_STR) return imp_v_int(0);
        return imp_v_int((int32_t)imp_str_cp_at(args[0], 0));
    }
    /* 位运算按 int64 定义，与算术、比较、E1012 溢出检查同一口径（5.19.0 起）。
     * 旧实现按 int32 做：1 << 31 得 -2147483648、-1 & 4294967295 得 -1，掩码被截断，
     * 按 32 位无符号写的标准算法（SHA-256/MD5/CRC 链）全部算错；而同一份代码交给
     * 自举编译器（生成 C，long long）却是 64 位，一台机器两个答案。
     * 现在统一：& | ^ ~ 直接 int64；<< 在 uint64 上移（位数 & 63，避免 UB）；
     * >> 取算术右移（保号，与 Python/Java/Rust 一致）。要看 32 位位模式用 u32hex()。 */
    case BI_BAND: return imp_int_and(argc > 0 ? args[0] : imp_v_int(0),
                                     argc > 1 ? args[1] : imp_v_int(-1));
    case BI_BOR:  return imp_int_or(argc > 0 ? args[0] : imp_v_int(0),
                                    argc > 1 ? args[1] : imp_v_int(0));
    case BI_BXOR: return imp_int_xor(argc > 0 ? args[0] : imp_v_int(0),
                                     argc > 1 ? args[1] : imp_v_int(0));
    case BI_BNOT: return imp_int_invert(argc > 0 ? args[0] : imp_v_int(0));
    case BI_SHL:  return imp_int_shl(argc > 0 ? args[0] : imp_v_int(0),
                                     argc > 1 ? args[1] : imp_v_int(0));
    case BI_SHR:  return imp_int_shr(argc > 0 ? args[0] : imp_v_int(0),
                                     argc > 1 ? args[1] : imp_v_int(0));
    case BI_U32HEX: {
        static const char *hx = "0123456789abcdef";
        uint32_t v = (uint32_t)imp_v_as_int(argc > 0 ? args[0] : imp_v_int(0));
        char buf[8];
        int i;
        for (i = 7; i >= 0; i--) { buf[i] = hx[v & 15u]; v >>= 4; }
        return imp_str_new(buf, 8);
    }
    case BI_DWIDTH: {
        /* 终端显示宽度：东亚宽字算 2 列，组合字符算 0 列。
         * 表格/进度条/框线全靠这个数对齐，比按字节或按码点数都准 */
        ImpV s = argc ? args[0] : imp_v_nil();
        size_t i, n;
        const uint32_t *cps;
        int w = 0;
        if (!imp_v_is_ptr(s) || imp_obj_type(s) != IMP_OT_STR) return imp_v_int(0);
        cps = imp_str_cps(s, &n);           /* O(1) 拿整张码点表，逐点 cp_at 会退化成平方 */
        if (cps) { for (i = 0; i < n; i++) w += dwidth_cp(cps[i]); }
        else { w = (int)n; }                /* 纯 ASCII 串没有码点表，宽度就是长度 */
        return imp_v_int(w);
    }
    case BI_DPAD: {
        ImpV s = argc ? args[0] : imp_v_nil();
        int want = argc > 1 ? imp_v_as_int(args[1]) : 0;
        int have, fill;
        SBuf b;
        ImpV out;
        if (!imp_v_is_ptr(s) || imp_obj_type(s) != IMP_OT_STR) { s = imp_str_new("", 0); }
        have = 0;
        {
            size_t i, n;
            const uint32_t *cps = imp_str_cps(s, &n);
            if (cps) { for (i = 0; i < n; i++) have += dwidth_cp(cps[i]); }
            else { have = (int)n; }
        }
        if (have >= want) return s;
        fill = want - have;
        sb_init(&b);
        if (!b.p) return s;
        sb_add(&b, imp_str_data(s), imp_str_bytes(s));
        while (fill-- > 0) sb_ch(&b, ' ');
        out = imp_str_new(b.p, b.len);
        free(b.p);
        return out;
    }
    case BI_READ_FILE: {
        ImpV pv = argc ? args[0] : imp_v_nil();
        FILE *f;
        long n;
        char *buf;
        ImpV out;
        if (!imp_v_is_ptr(pv) || imp_obj_type(pv) != IMP_OT_STR) return imp_v_nil();
        f = open_utf8(imp_str_data(pv), "rb");
        if (!f) return imp_v_nil();
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        if (n < 0) { fclose(f); return imp_v_nil(); }
        fseek(f, 0, SEEK_SET);
        buf = (char *)malloc((size_t)n + 1);
        if (!buf) { fclose(f); return imp_v_nil(); }
        if (n > 0 && fread(buf, 1, (size_t)n, f) != (size_t)n) { /* 短读就按实际长度走 */ }
        buf[n] = 0;
        out = imp_str_new(buf, (size_t)n);
        free(buf);
        fclose(f);
        return out;
    }
    case BI_WRITE_FILE: case BI_APPEND_FILE: {
        ImpV pv = argc ? args[0] : imp_v_nil();
        ImpV cv = argc > 1 ? args[1] : imp_v_nil();
        FILE *f;
        int ok = 0;
        const char *mode = (bi == BI_APPEND_FILE) ? "ab" : "wb";
        if (!imp_v_is_ptr(pv) || imp_obj_type(pv) != IMP_OT_STR) return imp_v_bool(0);
        f = open_utf8(imp_str_data(pv), mode);
        if (!f) return imp_v_bool(0);
        if (imp_v_is_ptr(cv) && imp_obj_type(cv) == IMP_OT_STR)
            ok = fwrite(imp_str_data(cv), 1, imp_str_bytes(cv), f) == imp_str_bytes(cv);
        else {
            ImpV sv = to_str(cv);
            ok = fwrite(imp_str_data(sv), 1, imp_str_bytes(sv), f) == imp_str_bytes(sv);
        }
        fclose(f);
        return imp_v_bool(ok ? 1 : 0);
    }
    case BI_FILE_EXISTS: {
        ImpV pv = argc ? args[0] : imp_v_nil();
        FILE *f;
        if (!imp_v_is_ptr(pv) || imp_obj_type(pv) != IMP_OT_STR) return imp_v_bool(0);
        f = open_utf8(imp_str_data(pv), "rb");
        if (!f) return imp_v_bool(0);
        fclose(f);
        return imp_v_bool(1);
    }
    case BI_REMOVE_FILE: {
        ImpV pv = argc ? args[0] : imp_v_nil();
        if (!imp_v_is_ptr(pv) || imp_obj_type(pv) != IMP_OT_STR) return imp_v_bool(0);
        return imp_v_bool(remove_utf8(imp_str_data(pv)) == 0 ? 1 : 0);
    }
    case BI_FILE_SIZE: {
        ImpV pv = argc ? args[0] : imp_v_nil();
        FILE *f;
        long n;
        if (!imp_v_is_ptr(pv) || imp_obj_type(pv) != IMP_OT_STR) return imp_v_int(-1);
        f = open_utf8(imp_str_data(pv), "rb");
        if (!f) return imp_v_int(-1);
        fseek(f, 0, SEEK_END);
        n = ftell(f);
        fclose(f);
        return imp_v_int((int32_t)n);
    }
    case BI_GETENV: {
        ImpV pv = argc ? args[0] : imp_v_nil();
        const char *v;
        if (!imp_v_is_ptr(pv) || imp_obj_type(pv) != IMP_OT_STR) return imp_v_nil();
        v = getenv(imp_str_data(pv));
        if (!v) return imp_v_nil();
        return imp_str_new_cstr(v);
    }
    case BI_DICT:
        return imp_dict_obj_new();
    case BI_LIST:
        return imp_list_obj_new(4);
    case BI_IMPORT: {
        /* 名字可以是 "mathx"，也可以是 "std/mathx" 这种路径片段。
         * 找到文件 → 编成函数 → 换一张全新的全局表跑一遍，
         * 那张表就是模块命名空间（普通字典，mod.fn 直接按 key 取） */
        const char *nm;
        size_t nl;
        char path[512];
        char found[512];        /* 真正打开的那条路径，用来算模块目录 */
        char *src = NULL;
        size_t len = 0;
        ImpFunc *mf;
        ImpV saved, mod;
        char err[256];
        int std_ns_ok = 0;      /* 名字落在保留命名空间 std/ 里 */
        found[0] = 0;
        if (!argc || !imp_v_is_ptr(args[0])) { set_err("import 需要模块名"); return imp_v_nil(); }
        nm = imp_str_data(args[0]);
        nl = imp_str_bytes(args[0]);
        err[0] = 0;
        {
            /* 搜索根：脚本自己所在的目录放最前面，然后是 impor/std/。
             * 候选名三个：原样 / 点换斜杠 / 去掉 std/ 前缀——
             * std.math 与 std/math 都要能落到 impor/std/math.impor。
             * 以前只试原样，import std.math 会报 E1015「找不到模块」，
             * 而文件就在 impor/std/ 下：报错在撒谎，探针和用户都会被带跑。
             *
             * 顺序铁律：impor/std/ 必须排在 lib/std/ 前面。
             * 解释器（impor/clink.py 的 Linker.find）对 std.* 只认 impor/std/，
             * 而这里以前把 lib/std/ 排第一 —— 仓库里这两份同名文件内容完全不同
             * （json.impor：impor/std 1482 字节导出 parse/try_parse/get/merge 九个，
             * lib/std 8101 字节是 Parser 类版，没有 try_parse）。结果是同一句
             * import std.json as json 在 imp.exe 里拿到旧库、在解释器里拿到新库，
             * 应用层（apps/impor_registry/server.impor 的 json.try_parse）
             * 在 VM 上直接 E1006「dict 没有属性 try_parse」。lib/std/ 只作兜底，
             * 让只在旧库里存在的模块仍可 import，但不再抢占共同路径。 */
            static const char *dirs[] = { "", "impor/std/", "lib/std/", "impor/", "lib/",
                                       "../impor/std/", "../lib/std/", "../impor/", "../lib/" };
            static const char *exts[] = { "", ".impor" };
            char cands[3][220];
            int ncan = 0, ci, di, ei;
            size_t k;
            size_t lim = nl < 219 ? nl : 219;
            for (k = 0; k < 3; k++) cands[k][0] = 0;
            strncpy(cands[ncan], nm, lim); cands[ncan][lim] = 0; ncan++;
            /* 点换斜杠 */
            for (k = 0; k < lim; k++) { cands[ncan][k] = nm[k] == '.' ? '/' : nm[k]; }
            cands[ncan][lim] = 0;
            if (strcmp(cands[ncan], cands[0]) != 0) ncan++;
            /* 去掉 std/ 前缀（dirs 里已经有 lib/std/） */
            if (strncmp(cands[0], "std/", 4) == 0) {
                strncpy(cands[ncan], cands[0] + 4, 219); cands[ncan][219] = 0; ncan++;
            }
            /* 包搜索根：项目本地 impor_modules/ + 用户包缓存 ~/.impor/pkg/。
             * 后者是 `impor pkg install` 的落点（见 impor/pkgmgr.py），原生 VM 以前
             * 不认这两个根 —— 于是「装好的包」只有 Python 版 CLI 能用，imp.exe 找不到。
             * 这两个是绝对/特殊根，不并进 dirs[]，免得和相对根的语义混在一起。 */
            char pkgroot[420];
            pkgroot[0] = 0;
            {
                const char *up = getenv("USERPROFILE");
                if (!up || !up[0]) up = getenv("HOME");
                if (up && up[0]) snprintf(pkgroot, sizeof(pkgroot), "%s/.impor/pkg/", up);
            }
            for (ci = 0; ci < ncan && !src; ci++) {
                int have_script_dir = (g_script_dir[0] != 0);
                int have_mod_dir = (g_mod_dir[0] != 0);
                int ndirs = (int)(sizeof(dirs) / sizeof(dirs[0]));
                if (strncmp(cands[ci], "std/", 4) == 0) std_ns_ok = 1;
                for (di = -2; di < ndirs + 2 && !src; di++) {
                    const char *dir;
                    if (di == -2) {
                        if (!have_mod_dir) continue;
                        dir = g_mod_dir;          /* 当前模块的邻居优先 */
                    } else if (di < 0) {
                        if (!have_script_dir) continue;
                        dir = g_script_dir;
                    } else if (di < ndirs) {
                        dir = dirs[di];
                    } else if (di == ndirs) {
                        dir = "impor_modules/";
                    } else {
                        if (!pkgroot[0]) continue;
                        dir = pkgroot;
                    }
                    for (ei = 0; ei < 6 && !src; ei++) {
                        const char *ext = (ei & 1) ? ".impor" : "";
                        int form = ei >> 1;
                        FILE *fp;
                        long n;
                        int w;
                        /* 3 种入口形态 × 2 种扩展名：
                         *   0  <根><名><扩展>            单文件模块
                         *   1  <根><名>/<名><扩展>       包目录同名入口
                         *   2  <根><名>/__pkg__<扩展>    包目录 __pkg__.impor（与自举 clink.py、
                         *                                impor pkg 安装逻辑同一约定）
                         * 包安装后的真实落点是 lib/<name>/ 与 ~/.impor/pkg/<name>/，不认这两个
                         * 形态，装好的包就只有 Python 版 CLI 能用。 */
                        if (form == 0) w = snprintf(path, sizeof(path), "%s%s%s", dir, cands[ci], ext);
                        else if (form == 1) w = snprintf(path, sizeof(path), "%s%s/%s%s", dir, cands[ci], cands[ci], ext);
                        else w = snprintf(path, sizeof(path), "%s%s/__pkg__%s", dir, cands[ci], ext);
                        if (w < 0 || (size_t)w >= sizeof(path)) continue;
                        fp = fopen(path, "rb");
                        if (!fp) continue;
                        fseek(fp, 0, SEEK_END);
                        n = ftell(fp);
                        fseek(fp, 0, SEEK_SET);
                        if (n < 0) { fclose(fp); continue; }
                        src = (char *)malloc((size_t)n + 1);
                        if (!src) { fclose(fp); continue; }
                        if (n > 0 && fread(src, 1, (size_t)n, fp) != (size_t)n) { free(src); src = NULL; fclose(fp); continue; }
                        src[n] = 0;
                        len = (size_t)n;
                        memcpy(found, path, sizeof(found));
                        found[sizeof(found) - 1] = 0;
                        fclose(fp);
                    }
                }
            }
        }
        if (!src) {
            /* std/ 是保留命名空间：没有磁盘文件时，只有 math / str / os 这三个是真内建
             * （它们的成员就是内建函数本身，表里没有什么可加载的东西）。其余名字一律
             * 当拼错处理 —— 以前是「凡是 std. 开头就给一张空表」，于是
             * import std.zzz_nonexistent 静默成功，拿到一张塞满全部内建名的假模块，
             * 直到你访问 .parse 才报错。错字在 import 那一行就该被拦住。 */
            const char *tail = nm;
            size_t tlen = nl, q;
            int builtin_ns = 0;
            static const char *bi_ns[] = { "math", "str", "os" };
            for (q = 0; q < nl; q++) {
                if (nm[q] == '/' || nm[q] == '.') { tail = nm + q + 1; tlen = nl - q - 1; }
            }
            for (q = 0; q < sizeof(bi_ns) / sizeof(bi_ns[0]); q++) {
                if (strlen(bi_ns[q]) == tlen && memcmp(bi_ns[q], tail, tlen) == 0) { builtin_ns = 1; break; }
            }
            if (builtin_ns && (std_ns_ok || (nl >= 4 && strncmp(nm, "std/", 4) == 0))) {
                ImpV marker = imp_v_nil();
                mod = new_module_dict();
                /* 留个记号：以后谁访问这张空表的成员，报错就能说出模块名，
                 * 而不是只丢一句「dict 没有方法 xxx」。 */
                {
                    char mbuf[200];
                    size_t mlen = nl < sizeof(mbuf) - 1 ? nl : sizeof(mbuf) - 1;
                    memcpy(mbuf, nm, mlen);
                    mbuf[mlen] = 0;
                    marker = imp_str_new(mbuf, mlen);
                }
                if (imp_v_is_ptr(marker))
                    imp_dict_obj_set(mod, "__module_missing__", 18, marker);
                mod_register(mod);
                return mod;
            }
            set_rt_error(g_vm.line, "ModuleNotFound", "E1015",
            "import 的文件在所有搜索根里都不存在；模块名拼错或文件没放对位置。"
            "std. 前缀不会凭空造出模块 —— 只有 math / str / os 是内建命名空间，其余都得有 .impor 文件。",
            "检查模块名拼写，并确认 xxx.impor 在脚本目录、impor\\ 或 lib\\ 里；"
            "需要的模块装在包目录时，先 impor pkg install。",
            "找不到模块 %.*s", (int)nl, nm); return imp_v_nil();
        }
        mf = imp_compile(src, len, err, sizeof(err));
        free(src);
        if (!mf) { set_err("模块 %.*s 编译失败：%s", (int)nl, nm, err); return imp_v_nil(); }
        saved = g_globals;
        mod = new_module_dict();
        mod_register(mod);
        g_globals = mod;
        /* 模块主体自己也要认这张表：它是一段普通函数，mod 不设就还是写主程序全局 */
        mf->mod = mod;
        {
            /* 模块执行期间把「当前模块目录」切成它自己所在的目录，
             * 模块里 import 邻居模块（包内多文件）才找得到；
             * 嵌套 import 靠这层保存/恢复形成栈。 */
            char saved_mod[sizeof(g_mod_dir)];
            memcpy(saved_mod, g_mod_dir, sizeof(saved_mod));
            {
                const char *s2 = NULL, *pp;
                for (pp = found; pp && *pp; pp++) if (*pp == '/' || *pp == '\\') s2 = pp;
                if (s2) {
                    size_t dn = (size_t)(s2 - found) + 1;
                    if (dn >= sizeof(g_mod_dir)) dn = sizeof(g_mod_dir) - 1;
                    memcpy(g_mod_dir, found, dn);
                    g_mod_dir[dn] = 0;
                }
            }
            vm_execute(mf, NULL, 0);
            memcpy(g_mod_dir, saved_mod, sizeof(g_mod_dir));
        }
        g_globals = saved;
        bind_module_funcs(mod, mod);
        if (g_vm.err[0]) {
            /* 模块主体跑挂了：把原始错误原样抛出去。
               以前这里不看错误就返回半张空表 —— import 看起来成功，后面每个名字
               都变成 E1010「模块里没有 xxx」，真原因被埋掉（std/*.impor 全线踩过）。 */
            return imp_v_nil();
        }
        /* 顶层包名也挂一份。import std.json 之后 std.json.dumps(...) 在解释器上
         * 一直可用（它绑的是第一段），VM 以前只绑最后一段 json，于是同一份源码
         * 换个后端就要改写法：一个 E1008，一个正常。两个名字都留，谁都不用改代码。 */
        {
            const char *sl = NULL, *q2;
            for (q2 = nm; q2 < nm + nl; q2++) {
                if (*q2 == '/' || *q2 == '.') { sl = q2; break; }
            }
            if (sl && sl > nm && sl + 1 < nm + nl) {
                const char *rest = sl + 1;
                size_t plen = (size_t)(sl - nm);
                size_t rlen = (size_t)(nm + nl - rest);
                int nested = 0;
                size_t t;
                for (t = 0; t < rlen; t++) {
                    if (rest[t] == '/' || rest[t] == '.') { nested = 1; break; }
                }
                /* 只处理 a/b 这种两段名；更深的路径交给各自模块自己 import */
                if (!nested) {
                    ImpV pkg = imp_v_nil();
                    if (!imp_dict_obj_get(g_globals, nm, plen, &pkg) ||
                        !imp_v_is_ptr(pkg) || imp_obj_type(pkg) != IMP_OT_DICT) {
                        pkg = new_module_dict();
                        imp_dict_obj_set(g_globals, nm, plen, pkg);
                    }
                    imp_dict_obj_set(pkg, rest, rlen, mod);
                }
            }
        }
        return mod;
    }
    case BI_MAP:
    case BI_FILTER: {
        /* 闭包就是普通函数值，这里直接重入解释器跑它 —— 所以 map/filter 传 lambda 能直接用 */
        ImpV fv = argc > 0 ? args[0] : imp_v_nil();
        ImpV src = argc > 1 ? args[1] : imp_v_nil();
        ImpFunc *uf;
        ImpV out;
        size_t n, i;
        if (!imp_v_is_ptr(src) || imp_obj_type(src) != IMP_OT_LIST) return imp_v_nil();
        uf = imp_v_as_func(fv);
        if (!uf) return imp_v_nil();
        n = imp_list_obj_len(src);
        out = imp_list_obj_new(n ? n : 8);
        for (i = 0; i < n; i++) {
            ImpV item = imp_list_obj_get(src, i);
            ImpV r;
            r = vm_execute(uf, &item, 1);         /* 递归解释器跑这个函数 */
            /* 回调里 exit(n)：递归那层已经收束了，这一层不能再往下跑 */
            if (g_vm.exit_flag) return out;
            if (bi == BI_MAP) imp_list_obj_push(out, r);
            else if (imp_v_truthy(r)) imp_list_obj_push(out, item);
        }
        return out;
    }
    case BI_INT: {
        if (!argc) return imp_v_int(0);
        if (imp_v_is_ptr(args[0]) && imp_obj_type(args[0]) == IMP_OT_STR) {
            const char *s = imp_str_data(args[0]);
            char *endp = NULL;
            long long iv;
            if (!s) s = "";
            while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
            if (!*s) {
                set_rt_error(g_vm.line, "ValueError", "E1005",
                    "空字符串里没有任何数字字符。",
                    "在转换前判空，或给一个默认值。",
                    "空字符串里没有数字");
                return imp_v_nil();
            }
            /* tcc 没有 strtoll（i386 的 long 只有 32 位），所以用 atoll 取值、
               自己扫一遍字面形状：可选正负号 + 至少一位数字 + 只允许尾随空白。 */
            endp = (char *)s;
            if (*endp == '+' || *endp == '-') endp++;
            if (!isdigit((unsigned char)*endp)) {
                set_rt_error(g_vm.line, "ValueError", "E1005",
                    "int() 只接受十进制整数写法；小数、科学计数法和单位都会失败。",
                    "要取整先用 to_num() 再 int()，或去掉单位后缀。",
                    "字符串不是合法整数（int）：`%s`", s);
                return imp_v_nil();
            }
            while (isdigit((unsigned char)*endp)) endp++;
            while (*endp == ' ' || *endp == '\t' || *endp == '\n' || *endp == '\r') endp++;
            if (*endp) {
                set_rt_error(g_vm.line, "ValueError", "E1005",
                    "int() 只接受十进制整数写法；小数、科学计数法和单位都会失败。",
                    "要取整先用 to_num() 再 int()，或去掉单位后缀。",
                    "字符串不是合法整数（int）：`%s`", s);
                return imp_v_nil();
            }
            iv = atoll(s);
            if (iv >= IMP_INT_MIN && iv <= IMP_INT_MAX) return imp_v_int((int64_t)iv);
            return imp_int_from_i64((int64_t)iv);
        }
        return imp_v_int(imp_v_as_int(args[0]));
    }
    case BI_FLOAT: {
        if (!argc) return imp_v_double(0.0);
        if (imp_v_is_ptr(args[0]) && imp_obj_type(args[0]) == IMP_OT_STR)
            return imp_v_double(strtod(imp_str_data(args[0]), NULL));
        return imp_v_double(imp_v_as_double(args[0]));
    }
    case BI_ABS: {
        if (!argc) return imp_v_int(0);
        if (imp_v_is_int(args[0])) {
            int64_t x = imp_v_as_int(args[0]);
            if (x == IMP_INT_MIN) return imp_int_from_i64(-x);
            return imp_v_int(x < 0 ? -x : x);
        }
        {
            double d = imp_v_as_double(args[0]);
            return imp_v_double(d < 0 ? -d : d);
        }
    }
    case BI_TYPE: return imp_str_new_cstr(argc ? imp_obj_type_name(args[0]) : "nil");
    case BI_JSON_PARSE: {
        ImpV pv = argc ? args[0] : imp_v_nil();
        if (!imp_v_is_ptr(pv) || imp_obj_type(pv) != IMP_OT_STR) {
            set_rt_error(g_vm.line, "TypeError", "E1002",
                "json_decode 需要一段 JSON 文本。",
                "传字符串；其它类型先 to_str 再传，或检查上游是不是给了 nil。",
                "json_decode 收到 %s", argc ? imp_obj_type_name(args[0]) : "nil");
            return imp_v_nil();
        }
        {
            ImpV r = imp_cjson_parse(imp_str_data(pv), imp_str_bytes(pv));
            if (imp_cjson_last_error()) {
                /* 以前这里静默返回 nil，Python 后端的 json.loads 却抛错 ——
                 * 同一行代码在两端一个静默一个崩，属静默算错。 */
                set_rt_error(g_vm.line, "ValueError", "E1005",
                    "这段文本不是合法 JSON：括号、引号、逗号或转义有残缺。",
                    "先用 is_json 类判断，或检查上游有没有截断/拼接坏数据。",
                    "json_decode 解析失败");
            }
            return r;
        }
    }
    case BI_JSON_DUMP: {
        ImpV pv = argc ? args[0] : imp_v_nil();
        return imp_cjson_dump(pv);
    }
    case BI_REGEX_FIND: {
        ImpV t1, t2;
        if (argc < 2) return imp_v_int(-1);
        t1 = args[0]; t2 = args[1];
        if (!imp_v_is_ptr(t1) || imp_obj_type(t1) != IMP_OT_STR) return imp_v_int(-1);
        if (!imp_v_is_ptr(t2) || imp_obj_type(t2) != IMP_OT_STR) return imp_v_int(-1);
        return imp_v_int((int32_t)imp_cregex_find(imp_str_data(t1), imp_str_bytes(t1),
                                                  imp_str_data(t2), imp_str_bytes(t2)));
    }
    case BI_REGEX_MATCH: {
        ImpV t1, t2;
        if (argc < 2) return imp_v_bool(0);
        t1 = args[0]; t2 = args[1];
        if (!imp_v_is_ptr(t1) || imp_obj_type(t1) != IMP_OT_STR) return imp_v_bool(0);
        if (!imp_v_is_ptr(t2) || imp_obj_type(t2) != IMP_OT_STR) return imp_v_bool(0);
        return imp_v_bool(imp_cregex_match(imp_str_data(t1), imp_str_bytes(t1),
                                           imp_str_data(t2), imp_str_bytes(t2)));
    }
    case BI_REGEX_FIND_ALL:
    case BI_REGEX_SPLIT: {
        ImpV t1, t2;
        int limit = 0;
        if (argc < 2) return imp_list_obj_new(0);
        t1 = args[0]; t2 = args[1];
        if (!imp_v_is_ptr(t1) || imp_obj_type(t1) != IMP_OT_STR) return imp_list_obj_new(0);
        if (!imp_v_is_ptr(t2) || imp_obj_type(t2) != IMP_OT_STR) return imp_list_obj_new(0);
        if (argc > 2 && imp_v_is_number(args[2])) limit = imp_v_as_int(args[2]);
        if (bi == BI_REGEX_SPLIT)
            return imp_cregex_split(imp_str_data(t1), imp_str_bytes(t1),
                                    imp_str_data(t2), imp_str_bytes(t2), limit);
        return imp_cregex_find_all(imp_str_data(t1), imp_str_bytes(t1),
                                   imp_str_data(t2), imp_str_bytes(t2), limit);
    }
    case BI_REGEX_REPLACE: {
        ImpV t1, t2, t3;
        int limit = 0;
        if (argc < 3) return imp_v_nil();
        t1 = args[0]; t2 = args[1]; t3 = args[2];
        if (!imp_v_is_ptr(t1) || imp_obj_type(t1) != IMP_OT_STR) return imp_v_nil();
        if (!imp_v_is_ptr(t2) || imp_obj_type(t2) != IMP_OT_STR) return imp_v_nil();
        if (!imp_v_is_ptr(t3) || imp_obj_type(t3) != IMP_OT_STR) return imp_v_nil();
        if (argc > 3 && imp_v_is_number(args[3])) limit = imp_v_as_int(args[3]);
        return imp_cregex_replace(imp_str_data(t1), imp_str_bytes(t1),
                                  imp_str_data(t2), imp_str_bytes(t2),
                                  imp_str_data(t3), imp_str_bytes(t3), limit);
    }
    case BI_REGEX_SPANS: {
        ImpV t1, t2;
        int limit = 0;
        if (argc < 2) return imp_list_obj_new(0);
        t1 = args[0]; t2 = args[1];
        if (!imp_v_is_ptr(t1) || imp_obj_type(t1) != IMP_OT_STR) return imp_list_obj_new(0);
        if (!imp_v_is_ptr(t2) || imp_obj_type(t2) != IMP_OT_STR) return imp_list_obj_new(0);
        if (argc > 2 && imp_v_is_number(args[2])) limit = imp_v_as_int(args[2]);
        return imp_cregex_spans(imp_str_data(t1), imp_str_bytes(t1),
                                imp_str_data(t2), imp_str_bytes(t2), limit);
    }
    case BI_STR_IS_ASCII: {
        ImpV pv = argc ? args[0] : imp_v_nil();
        ImpStr *st;
        if (!imp_v_is_ptr(pv) || imp_obj_type(pv) != IMP_OT_STR) return imp_v_bool(0);
        st = (ImpStr *)imp_obj_payload(imp_obj_of(imp_v_as_ptr(pv)));
        /* ASCII 标记在建串时就算好了：不需要扫全文 */
        return imp_v_bool((st->flags & IMP_STR_ASCII) ? 1 : 0);
    }
    /* 计时器不该在跑一会儿之后变成负的：now_us 原本 int32，35 分钟就溢出；
       now_ms 满 24.8 天回绕。两个都改成 64 位整数（now_s/wall_s 是 double，本来没事）。 */
    case BI_NOW_US: return imp_int_from_i64((int64_t)imp_now_us());
    case BI_NOW_MS: return imp_int_from_i64((int64_t)imp_now_ms());
    case BI_NOW_S:  return imp_v_double(imp_now_seconds());
    case BI_WALL_S: return imp_v_double(imp_wall_seconds());
    case BI_SLEEP_MS: {
        if (argc > 0 && imp_v_is_number(args[0])) imp_sleep_ms(imp_v_as_int(args[0]));
        return imp_v_nil();
    }
    /* ---- 内建面补齐（2026-12-19）：语义与 Python 后端 builtins.py 逐条对齐 ---- */
    case BI_DIV: {
        /* div(a, b)：整除且向下取整（-7 div 2 = -4），大整数走 imp_int_floordiv；
           除零必须报 E1001，不许返回 nil 静默算错。 */
        if (argc < 2 || !imp_v_is_number(args[0]) || !imp_v_is_number(args[1])) {
            set_rt_error(g_vm.line, "TypeError", "E1002",
                "div 需要两个数值参数。", "写成 div(a, b)。", "div() 参数不是数值");
            return imp_v_nil();
        }
        if (imp_v_as_double(args[1]) == 0.0) {
            set_rt_error(g_vm.line, "ZeroDivisionError", "E1001",
                "div 的除数为 0。", "调用前先判断除数不为 0。", "div() 除零");
            return imp_v_nil();
        }
        return imp_int_floordiv(args[0], args[1]);
    }
    case BI_REMAP: {
        /* remap(v, in_min, in_max, out_min, out_max)：线性映射，量程为 0 时给 out_min */
        double v, ina, inb, outa, outb;
        if (argc < 5) {
            set_rt_error(g_vm.line, "TypeError", "E1002",
                "remap 需要 5 个参数。", "写成 remap(v, in_min, in_max, out_min, out_max)。", "remap() 参数不足");
            return imp_v_nil();
        }
        v = imp_v_as_double(args[0]); ina = imp_v_as_double(args[1]); inb = imp_v_as_double(args[2]);
        outa = imp_v_as_double(args[3]); outb = imp_v_as_double(args[4]);
        if (inb == ina) return imp_v_double(outa);
        return imp_v_double((v - ina) / (inb - ina) * (outb - outa) + outa);
    }
    case BI_ANGLE: {
        /* angle(x1, y1, x2, y2)：两点连线角度（度），与 Python math.degrees(atan2) 一致 */
        double x1, y1, x2, y2;
        if (argc < 4) {
            set_rt_error(g_vm.line, "TypeError", "E1002",
                "angle 需要 4 个参数。", "写成 angle(x1, y1, x2, y2)。", "angle() 参数不足");
            return imp_v_nil();
        }
        x1 = imp_v_as_double(args[0]); y1 = imp_v_as_double(args[1]);
        x2 = imp_v_as_double(args[2]); y2 = imp_v_as_double(args[3]);
        return imp_v_double(atan2(y2 - y1, x2 - x1) * 57.29577951308232087721);
    }
    case BI_ZIP: {
        /* zip(a, b, ...)：按位置组合，长度取最短；每组是一个新数组 */
        size_t min_len = (size_t)-1;
        size_t j;
        int i;
        ImpV out;
        if (argc < 1) return imp_list_obj_new(0);
        for (i = 0; i < argc; i++) {
            size_t n2;
            if (!imp_v_is_ptr(args[i]) || imp_obj_type(args[i]) != IMP_OT_LIST) {
                set_rt_error(g_vm.line, "TypeError", "E1002",
                    "zip 的参数必须是数组。", "先把参数收成数组再 zip。", "zip() 拿到非数组");
                return imp_v_nil();
            }
            n2 = imp_list_obj_len(args[i]);
            if (n2 < min_len) min_len = n2;
        }
        if (min_len == (size_t)-1) min_len = 0;
        out = imp_list_obj_new(min_len ? min_len : 1);
        if (!imp_v_is_ptr(out)) { set_err("内存不足"); return imp_v_nil(); }
        for (j = 0; j < min_len; j++) {
            ImpV row = imp_list_obj_new((size_t)argc);
            if (!imp_v_is_ptr(row)) { set_err("内存不足"); return imp_v_nil(); }
            for (i = 0; i < argc; i++) imp_list_obj_push(row, imp_list_obj_get(args[i], j));
            imp_list_obj_push(out, row);
        }
        return out;
    }
    case BI_WAIT: {
        /* wait(sec)：秒级等待，等价 sleep(sec)；与 sleep_ms 共用同一实现 */
        double sec;
        if (argc < 1) return imp_v_nil();
        sec = imp_v_as_double(args[0]);
        if (sec > 0) imp_sleep_ms((int64_t)(sec * 1000.0 + 0.5));
        return imp_v_nil();
    }
    case BI_READLN: {
        /* readln(path)：读文件第一行（去掉行尾 \\r\\n）。
           单行上限 4094 字节：超长行截断而不是崩，属既定边界。 */
        ImpV pv = argc ? args[0] : imp_v_nil();
        FILE *f;
        char buf[4096];
        size_t n = 0;
        int ch;
        if (!imp_v_is_ptr(pv) || imp_obj_type(pv) != IMP_OT_STR) {
            set_rt_error(g_vm.line, "TypeError", "E1002",
                "readln 需要文件路径字符串。", "写成 readln(\"文件路径\")。", "readln() 参数不是字符串");
            return imp_v_nil();
        }
        f = open_utf8(imp_str_data(pv), "rb");
        if (!f) {
            set_rt_error(g_vm.line, "IOError", "E1099",
                "readln 打不开文件。", "检查路径与权限。", "readln() 打开失败");
            return imp_v_nil();
        }
        while (n + 1 < sizeof(buf) && (ch = fgetc(f)) != EOF && ch != '\n') buf[n++] = (char)ch;
        fclose(f);
        if (n > 0 && buf[n - 1] == '\r') n--;
        return imp_str_new(buf, n);
    }
    case BI_WRITELN: {
        /* writeln(path, text)：追加一行（文本 + \\n），与 Python 侧 append 语义一致 */
        ImpV pv = argc ? args[0] : imp_v_nil();
        ImpV cv = argc > 1 ? args[1] : imp_v_nil();
        FILE *f;
        int ok = 0;
        if (!imp_v_is_ptr(pv) || imp_obj_type(pv) != IMP_OT_STR) return imp_v_bool(0);
        f = open_utf8(imp_str_data(pv), "ab");
        if (!f) return imp_v_bool(0);
        {
            ImpV sv = to_str(cv);
            ok = fwrite(imp_str_data(sv), 1, imp_str_bytes(sv), f) == imp_str_bytes(sv);
            if (ok) ok = fputc('\n', f) != EOF;
        }
        fclose(f);
        return imp_v_bool(ok ? 1 : 0);
    }
    case BI_GC_PENDING: return imp_v_int(g_gc_pending_flag);
    case BI_GC_DISABLE: {
        /* 调试用：把延迟回收钉死，分配只记账不回收 */
        imp_gc_defer(1);
        return imp_v_nil();
    }
    case BI_GC_ENABLE: {
        imp_gc_defer(0);
        return imp_v_nil();
    }
    case BI_GC_COLLECT: {
        /* 主动整堆回收：脚本里跑压力测试时用，顺便暴露悬空引用。
         * 铁律：进来先把根区间上界改成「此刻的栈顶」，再收。
         * 原因 —— 根区间（imp_gc_set_range）只在 vm_safepoint() 里更新，而 safepoint
         * 只在 g_gc_pending_flag 为真时被调用；脚本直接调 gc() 时 pending 是 0，
         * 于是 range_hi 还停在很久以前某次回收时的位置，比现在的 sp 低一大截。
         * 栈上「range_hi 之上」的所有帧局部变量因此不被当作根 → 被判成垃圾 →
         * 实测 deep(4) 里第 0 帧的 [1,2,3,4,5] 直接变成长度 0 的空表（E1003），
         * httpdbin 的 serve 主循环每 250ms 调一次 gc()，于是整个服务在第一次
         * 回收后段错误 0xC0000005 —— 看起来像网络层崩，实际是 GC 把栈扫漏了。
         * g_vm.sp_top 由 OP_CALL 在调内建前写入（含 callee 的 sp），够高、不会漏。 */
        imp_gc_set_range(g_vm.stack, g_vm.sp_top ? g_vm.sp_top : g_vm.stack);
        imp_gc_collect();
        return imp_v_nil();
    }
    case BI_GC_LIVE_OBJECTS: return imp_v_int((int32_t)imp_gc_live_objects());
    case BI_GC_LIVE_BYTES:   return imp_v_int((int32_t)imp_gc_live_bytes());
    case BI_GC_CHECK: {
        char msg[256];
        msg[0] = 0;
        /* 语义：imp_gc_check_heap 返回 0 表示健康。
         * 健康返回 true，不健康把原因作为字符串返回，方便脚本直接 print。 */
        if (imp_gc_check_heap(msg, sizeof(msg)) == 0) return imp_v_bool(1);
        if (!msg[0]) return imp_str_new_cstr("heap corrupt");
        return imp_str_new_cstr(msg);
    }
    case BI_HOST_CALL: {
        /* 5.18：脚本反向调宿主的 C 函数。
         *   host_call("名字") / host_call("名字", "参数字符串")
         * 没注册钩子时返回 nil —— 纯 CLI 里这个调用是安全的空操作，
         * 不会因为"宿主不存在"直接把脚本炸掉。 */
        const char *nm;
        const char *aa;
        const char *rv;
        if (argc < 1 || !g_host_hook) return imp_v_nil();
        nm = imp_str_data(to_str(args[0]));
        aa = (argc > 1) ? imp_str_data(to_str(args[1])) : "";
        rv = g_host_hook(g_host_ud, nm, aa);
        if (!rv) return imp_v_nil();
        return imp_str_new(rv, strlen(rv));
    }
    case BI_NOOP: return imp_v_nil();          /* 默认 __init__：什么都不做 */
    case BI_RANGE: {
        /* range(n) / range(a, b) / range(a, b, step)：直接建一个整数列表。
         * 这是全语言最高频的内置函数，做成连续内存一次填满。 */
        int32_t a = 0, b = 0, step = 1, i;
        ImpV lst;
        if (argc <= 0) return imp_list_obj_new(8);
        if (argc == 1) { b = imp_v_is_int(args[0]) ? imp_v_as_int(args[0]) : (int32_t)imp_v_as_double(args[0]); }
        else {
            a = imp_v_is_int(args[0]) ? imp_v_as_int(args[0]) : (int32_t)imp_v_as_double(args[0]);
            b = imp_v_is_int(args[1]) ? imp_v_as_int(args[1]) : (int32_t)imp_v_as_double(args[1]);
            if (argc >= 3) step = imp_v_is_int(args[2]) ? imp_v_as_int(args[2]) : (int32_t)imp_v_as_double(args[2]);
        }
        if (step == 0) return imp_list_obj_new(8);
        lst = imp_list_obj_new(8);
        if (lst == 0) return imp_v_nil();
        if (step > 0) { for (i = a; i < b; i += step) imp_list_obj_push(lst, imp_v_int(i)); }
        else { for (i = a; i > b; i += step) imp_list_obj_push(lst, imp_v_int(i)); }
        return lst;
    }
    /* ---- 并发原语（2026-12-19）：语义与自举侧 c_runtime.c 一致 ---- */
    case BI_THREAD_SPAWN: return imp_thread_spawn(argc > 0 ? args[0] : imp_v_nil());
    case BI_THREAD_JOIN:  return imp_thread_join(argc > 0 ? args[0] : imp_v_nil());
    case BI_THREAD_ALIVE: return imp_thread_alive(argc > 0 ? args[0] : imp_v_nil());
    case BI_THREAD_ID:    return imp_thread_id();
    case BI_MUTEX_NEW:     return imp_mutex_new();
    case BI_MUTEX_LOCK:    return imp_mutex_lock(argc > 0 ? args[0] : imp_v_nil());
    case BI_MUTEX_UNLOCK:  return imp_mutex_unlock(argc > 0 ? args[0] : imp_v_nil());
    case BI_MUTEX_TRYLOCK: return imp_mutex_trylock(argc > 0 ? args[0] : imp_v_nil());
    case BI_COND_NEW:        return imp_cond_new();
    case BI_COND_WAIT:       return imp_cond_wait(argc > 0 ? args[0] : imp_v_nil(), argc > 1 ? args[1] : imp_v_nil());
    case BI_COND_WAIT_MS:    return imp_cond_wait_ms(argc > 0 ? args[0] : imp_v_nil(), argc > 1 ? args[1] : imp_v_nil(), argc > 2 ? args[2] : imp_v_nil());
    case BI_COND_NOTIFY:     return imp_cond_notify(argc > 0 ? args[0] : imp_v_nil());
    case BI_COND_NOTIFY_ALL: return imp_cond_notify_all(argc > 0 ? args[0] : imp_v_nil());
    case BI_ATOMIC_NEW:      return imp_atomic_new(argc > 0 ? args[0] : imp_v_int(0));
    case BI_ATOMIC_LOAD:     return imp_atomic_load(argc > 0 ? args[0] : imp_v_int(0));
    case BI_ATOMIC_STORE:    return imp_atomic_store(argc > 0 ? args[0] : imp_v_int(0), argc > 1 ? args[1] : imp_v_int(0));
    case BI_ATOMIC_ADD:      return imp_atomic_add(argc > 0 ? args[0] : imp_v_int(0), argc > 1 ? args[1] : imp_v_int(0));
    case BI_ATOMIC_SUB:      return imp_atomic_sub(argc > 0 ? args[0] : imp_v_int(0), argc > 1 ? args[1] : imp_v_int(0));
    case BI_ATOMIC_EXCHANGE: return imp_atomic_exchange(argc > 0 ? args[0] : imp_v_int(0), argc > 1 ? args[1] : imp_v_int(0));
    case BI_ATOMIC_CAS:      return imp_atomic_cas(argc > 0 ? args[0] : imp_v_int(0), argc > 1 ? args[1] : imp_v_int(0), argc > 2 ? args[2] : imp_v_int(0));
    default: return imp_v_nil();
    }
}

/* ---------------- 主循环 ---------------- */

#if defined(__GNUC__) || defined(__TINYC__) || defined(__clang__)
#define USE_COMPUTED_GOTO 1
#endif

/* 沿类链收集字段默认值（方法不进实例） */
static ImpV collect_defaults(ImpV cls)
{
    ImpV d = imp_dict_obj_new();
    ImpV chain[64];
    int n = 0, i;
    ImpV cur = cls;
    while (imp_v_is_ptr(cur) && imp_obj_type(cur) == IMP_OT_CLASS && n < 64) {
        chain[n++] = cur;
        cur = ((ImpClassO *)imp_v_as_ptr(cur))->parent;
    }
    for (i = n - 1; i >= 0; i--) {           /* 从根往下叠，子类覆盖父类 */
        ImpClassO *c = (ImpClassO *)imp_v_as_ptr(chain[i]);
        ImpDictO *md;
        size_t cursor = 0, klen;
        const char *k;
        int64_t val;
        if (!imp_v_is_ptr(c->members) || imp_obj_type(c->members) != IMP_OT_DICT) continue;
        md = (ImpDictO *)imp_v_as_ptr(c->members);
        while (imp_dict_iter(&md->d, &cursor, &k, &klen, &val)) {
            ImpV v = (ImpV)(uint64_t)val;
            if (imp_v_is_ptr(v) && imp_obj_type(v) == IMP_OT_FUNC) continue;
            imp_dict_obj_set(d, k, klen, v);
        }
    }
    return d;
}

/* 找方法。实例从自己的类往上找；from_parent 时从父类起步（super 用） */
static ImpFunc *find_method(ImpV obj, const char *name, size_t len, int from_parent)
{
    ImpV cls, fn;
    if (!imp_v_is_ptr(obj)) return NULL;
    if (imp_obj_type(obj) == IMP_OT_DICT) {
        /* 模块命名空间是普通字典：mod.fn(...) 就是按 key 取函数再调 */
        if (!imp_dict_obj_get(obj, name, len, &fn)) return NULL;
        if (!imp_v_is_ptr(fn) || imp_obj_type(fn) != IMP_OT_FUNC) return NULL;
        return imp_v_as_func(fn);
    }
    if (imp_obj_type(obj) == IMP_OT_INST) cls = ((ImpInstO *)imp_v_as_ptr(obj))->cls;
    else if (imp_obj_type(obj) == IMP_OT_CLASS) cls = obj;
    else return NULL;
    if (from_parent) {
        if (!imp_v_is_ptr(cls)) return NULL;
        cls = ((ImpClassO *)imp_v_as_ptr(cls))->parent;
    }
    if (!imp_class_lookup(cls, name, len, &fn)) return NULL;
    if (!imp_v_is_ptr(fn) || imp_obj_type(fn) != IMP_OT_FUNC) return NULL;
    return imp_v_as_func(fn);
}

/* 默认 __init__：必须是字节码函数而不是内置函数。
 * 内置函数走 CALL 的另一条分支（弹掉 callee 与实参、只压回返回值），
 * 而 new 之后紧跟的 CALL 依赖「self 占第 0 槽、返回值落在 callee 位」这套帧约定 */
/* default_init 由 static ImpVm g_vm 零初始化（ImpV 0 不是指针，需要时 make_default_init 会建）。 */

static void make_default_init(void)
{
    ImpFunc *f = imp_func_new("__init__", 0);
    if (!f) return;
    f->arity = 1;
    f->nlocals = 1;
    imp_emit(&f->chunk, OP_NIL, 0);
    imp_emit(&f->chunk, OP_RET, 0);
    g_vm.default_init = imp_func_value(f);
    imp_gc_add_root(&g_vm.default_init);
}

static void ensure_init(ImpV cls)
{
    ImpV tmp;
    if (imp_class_lookup(cls, "__init__", 8, &tmp)) return;
    if (!imp_v_is_ptr(g_vm.default_init)) make_default_init();
    imp_class_set_member(cls, "__init__", 8, g_vm.default_init);
}

/* TryFrame 定义与 g_vm（含 try_ / ntry / sp_top / frame_top / default_init）
 * 已在文件头定义，见「ImpVm」结构体。 */

/* 参数个数闸门：只有尾部带默认值的形参可以缺，其余多给少给都算错。
   L_CALL 那条路以前是缺的补 nil、多的直接丢，于是 f(1) 在原生里跑成 b=nil，
   同一个脚本换到解释器后端就报 E1099 —— 一份源码两个答案。 */
static int arity_ok(ImpFunc *f, int given, int self_off)
{
    int total = given + self_off;
    int need = (int)f->arity - (int)f->ndefs;
    if (need < 0) need = 0;
    return total >= need && total <= (int)f->arity;
}

static void arity_error(ImpFunc *f, int given, int self_off)
{
    set_rt_error(g_vm.line, "RuntimeError", "E1099",
                 "实参个数和形参表对不上。少给的形参不会自己变成 nil，多给的实参也不会被悄悄丢掉。",
                 "按形参表补齐实参；确实可以省的尾部形参，给它默认值：def f(a, b = 0)。",
                 "%s 需要 %d 个参数，实际 %d 个",
                 f->name ? f->name : "<匿名函数>",
                 (int)f->arity - self_off, given);
}

/* 全局名解析（超指令用）：模块自己的表 → 主程序 → 内建。找不到返回 0，不报错。 */
static int vm_global_find(ImpFunc *fn, ImpV name, ImpV *out)
{
    ImpV tbl = fn->mod;
    *out = imp_v_nil();
    if (imp_v_is_ptr(tbl) && imp_dict_obj_get(tbl, imp_str_data(name), imp_str_bytes(name), out)) return 1;
    if (imp_v_is_ptr(tbl) && imp_obj_type(tbl) == IMP_OT_DICT) return 0;
    if (g_globals && imp_dict_obj_get(g_globals, imp_str_data(name), imp_str_bytes(name), out)) return 1;
    {
        ImpV bi = imp_builtin_lookup(imp_str_data(name), imp_str_bytes(name));
        if (!imp_v_is_nil(bi)) { *out = bi; return 1; }
    }
    return 0;
}

/* 读未定义的名字给 nil，是「拼错了也照样跑」的根源：之后的比较、判断
 * 都会把 nil 当成"没有"继续走，错误点离真正的笔误可能隔几十行。
 * 单独抽出来供 LOAD_GLOBAL 和超指令共用，保证两边文案/错误码永远一致。 */
static void vm_global_undefined(ImpV name, int line)
{
    char hintbuf[384];
    g_vm.line = line;
    snprintf(hintbuf, sizeof hintbuf,
             "检查拼写，并确认赋值语句在读取之前已经执行过（顶层赋值要写在用它的代码上面）。");
    name_hint(imp_str_data(name), imp_str_bytes(name), hintbuf, sizeof hintbuf);
    set_rt_error(line, "NameError", "E1008",
                 "这个名字在当前位置没有任何定义（不是全局、不是内建、不是模块成员）。",
                 hintbuf,
                 "名字未定义：%s", imp_str_data(name));
}

static ImpV vm_execute(ImpFunc *entry, ImpV *args, int argc)
{
    ImpV *sp = g_vm.sp_top ? g_vm.sp_top : g_vm.stack;
    Frame *fr = g_vm.frames;    uint32_t fi = g_vm.frame_top ? (uint32_t)(g_vm.frame_top - g_vm.frames) : 0;
    uint32_t fi_base = fi;
    ImpV *saved_sp_top = g_vm.sp_top;
    Frame *saved_frame_top = g_vm.frame_top;
    int   saved_ntry = g_vm.ntry;         /* 重入边界：异常不跨这条线跑到调用者手里 */
    ImpV result = imp_v_nil();
    uint8_t op;
    const uint8_t *code;
    ImpV *base;
    uint32_t ip;
    ImpFunc *fn;
    uint16_t nargs;          /* OP_CALL 的实参个数；融合调用指令也用它传参 */
    int k;

#ifdef USE_COMPUTED_GOTO
    static void *tab[OP_COUNT];
    static int inited = 0;
#endif

#define PUSH(x)  (*sp++ = (x))
#define POP()    (*--sp)
#define TOP()    (sp[-1])
#define NEED(n)  do { if ((size_t)(sp - g_vm.stack) + (size_t)(n) >= VM_STACK_VALUES) { set_err("值栈溢出"); goto vm_error; } } while (0)
#ifdef USE_COMPUTED_GOTO
#define DISPATCH() goto *tab[op]
#else
#define DISPATCH() goto dispatch
#endif
#define NEXT() do { \
        /* exit(n) 一置位就要在**每一层**帧的指令边界收束，不能只在 OP_CALL 的
         * 内建分支里 goto vm_done —— 那条只收掉当前帧，外层帧接着往下跑。
         * 实测：bootstrap/imporc.impor 在 `check` 模式里 exit(0) 之后，外层继续
         * 执行到 system("tcc ...")，于是 VM 报 NameError: system，check 明明
         * 已经"检查通过"却以 exit=1 收场。 */ \
        if (g_vm.exit_flag) goto vm_done; \
        if (g_gc_pending_flag) vm_safepoint(); \
        if (g_watch) { \
            if (g_break) { \
                if (g_budget <= 0) \
                    set_rt_error(g_vm.line, "StepLimit", "E1020", \
                        "执行步数用完了：通常是死循环或无界循环。", \
                        "检查 while/for 的终止条件；给循环加计数上限。", \
                        "执行步数超过上限"); \
                else \
                    set_rt_error(g_vm.line, "RuntimeError", "E1099", \
                        "宿主主动中止了执行。", \
                        "这是嵌入方的决定，不是脚本错误。", \
                        "执行被中止（宿主请求）"); \
                goto vm_error; } \
            if (g_budget > 0 && --g_budget <= 0) { g_break = 1; \
                set_rt_error(g_vm.line, "StepLimit", "E1020", \
                    "执行步数用完了：通常是死循环或无界循环。", \
                    "检查 while/for 的终止条件；给循环加计数上限。", \
                    "执行步数超过上限"); \
                goto vm_error; } \
            ++g_tick; \
            ++g_vm.stats.instructions; /* 只在这一支里计：不开预算时主循环不多一次自增 */ \
            if (g_deadline_us && ((g_tick & 4095) == 0) && imp_now_us() >= g_deadline_us) { \
                g_break = 1; \
                set_rt_error(g_vm.line, "TimeLimit", "E1021", \
                    "墙钟时间用完了：脚本卡在等待或极慢的循环里。", \
                    "找出耗时那一段；把外部等待改成有超时的调用。", \
                    "运行时间超过上限"); \
                goto vm_error; } \
            if (g_alloc_limit && ((g_tick & 4095) == 0)) { \
                long long _single = (long long)imp_alloc_max_single(); \
                if (_single > g_alloc_limit) { \
                    set_rt_error(g_vm.line, "AllocLimit", "E1024", \
                        "单次分配超过上限：一次就要了比允许值更多的内存。", \
                        "分块构建，或把 --max-alloc 调大。", \
                        "单次分配 %lld 字节，超过上限 %lld", _single, g_alloc_limit); \
                    goto vm_error; } } \
            if (g_mem_limit && ((g_tick & 4095) == 0)) { \
                ImpAllocStats _st; imp_alloc_stats(&_st); \
                if ((long long)_st.live_bytes > g_mem_limit) { \
                    set_rt_error(g_vm.line, "MemoryLimit", "E1022", \
                        "堆用量超过上限：疑似泄漏或一次攥住太多数据。", \
                        "检查是否有不断增长的列表/字典，或把 --max-mem 调大。", \
                        "堆内存在用 %lld 字节，超过上限 %lld", (long long)_st.live_bytes, g_mem_limit); \
                    goto vm_error; } } \
        } \
        op = code[ip++]; DISPATCH(); } while (0)
#define BIN(expr) do { ImpV b = POP(); ImpV a = TOP(); TOP() = (expr); NEXT(); } while (0)

/* 当前指令的行号：chunk.lines 是「每字节一项」，ip 已越过操作码，所以取 ip-1。
 * 只在可能报错的指令里取，不进 NEXT()：NEXT() 每条指令都走，多一次加载就是全局降速。 */
#define VM_LINE() ((fn->chunk.lines && ip > 0 && (size_t)(ip - 1) < fn->chunk.len) ? (int)fn->chunk.lines[ip - 1] : 0)

/* ---- 整数特化快路径 ----
 * 这几个宏直接掰位运算，不经过 imp_v_tag()/imp_v_int() 的函数调用：
 * 解释器里 90% 的算术都是「两个小整数」，把它们从函数调用里救出来是最高性价比的一步。 */
#define IMP_INT_TAGBITS (IMP_NAN_SPACE | ((ImpV)IMP_TAG_INT << IMP_TAG_SHIFT))
#define VM_IS_INT(v)  (((v) & ~(ImpV)IMP_PAYLOAD) == IMP_INT_TAGBITS)
#define VM_IVAL(v)    IMP_IVAL(v)   /* 47 位符号扩展，别再用 int32 截 */
#define VM_MKINT(i)   (IMP_INT_TAGBITS | ((ImpV)((int64_t)(i) + IMP_INT_BIAS) & IMP_PAYLOAD))
#define VM_INT_FIT(r) ((r) >= IMP_INT_MIN && (r) <= IMP_INT_MAX)

/* 偏置立即数的两个热点组合：加法多一个减偏置，减法偏置自己抵消。
 * 都只碰 payload 位，不做符号扩展（符号扩展要两次移位，是这一刀最贵的开销）。 */
#define VM_UADD(a, b) ((int64_t)(((ImpV)(a) & IMP_PAYLOAD) + ((ImpV)(b) & IMP_PAYLOAD)) - IMP_INT_BIAS2)
#define VM_USUB(a, b) ((int64_t)(((ImpV)(a) & IMP_PAYLOAD) - ((ImpV)(b) & IMP_PAYLOAD)))
/* 47 位 × 47 位 = 94 位，int64 会溢出：用 128 位乘判范围，越界就给一个必然
 * 过不了 VM_INT_FIT 的哨兵，让调用点回落到通用函数（去升大整数）。 */
#if defined(__SIZEOF_INT128__)
#define VM_MULR(a, b) ({ __int128 _ip = (__int128)IMP_IVAL(a) * (__int128)IMP_IVAL(b); \
                         (_ip < (__int128)IMP_INT_MIN || _ip > (__int128)IMP_INT_MAX) \
                             ? (IMP_INT_MIN - 1) : (int64_t)_ip; })
#else
#define VM_MULR(a, b) (IMP_INT_MIN - 1)   /* 没有 128 位乘法就一律走慢路径 */
#endif

/* 加减乘：命中整数就现场算，溢出才回落到通用函数（去升级大整数） */
#define BIN_FAST(FASTR, expr) do {                                 \
        ImpV b = POP();                                            \
        ImpV a = TOP();                                            \
        if (imp_v_is_bool(a) || imp_v_is_bool(b)) {                \
            g_vm.line = VM_LINE();                                    \
            vm_bool_arith_error(a, b, g_vm.line);                     \
            goto vm_error;                                         \
        }                                                          \
        if (VM_IS_INT(a) && VM_IS_INT(b)) {                        \
            int64_t r = (FASTR);                                   \
            if (VM_INT_FIT(r)) { TOP() = VM_MKINT(r); NEXT(); } \
        }                                                          \
        TOP() = (expr);                                            \
        NEXT();                                                    \
    } while (0)

/* 比较：整数直接比大小，别的类型才走 vm_cmp（字符串、列表、double 都在里面） */
#define CMP_FAST(CMPOP, expr) do {                                 \
        ImpV b = POP();                                            \
        ImpV a = TOP();                                            \
        if (VM_IS_INT(a) && VM_IS_INT(b)) {                        \
            TOP() = imp_v_bool(((ImpV)a & IMP_PAYLOAD) CMPOP ((ImpV)b & IMP_PAYLOAD)); \
            NEXT();                                                \
        }                                                          \
        g_vm.line = VM_LINE();                                        \
        TOP() = (expr);                                            \
        if (g_vm.err[0]) goto vm_error;   /* 不可比的类型在这里就断掉 */ \
        NEXT();                                                    \
    } while (0)

/* 被检查的算术：返回 nil 且 g_vm.err 非空就是「这个计算不该有结果」，立刻停在这一行。
 * 不这么做的话，错误值会继续参与后续运算，最后给用户一个「跑完了但答案错」的结果。 */
#define ARITH(expr) do {                                           \
        ImpV b = POP();                                            \
        ImpV a = TOP();                                            \
        g_vm.line = VM_LINE();                                        \
        if (imp_v_is_bool(a) || imp_v_is_bool(b)) {                \
            vm_bool_arith_error(a, b, g_vm.line);                     \
            goto vm_error;                                         \
        }                                                          \
        TOP() = (expr);                                            \
        if (g_vm.err[0]) goto vm_error;                               \
        NEXT();                                                    \
    } while (0)

#define ARITH_FAST(FASTR, expr) do {                               \
        ImpV b = POP();                                            \
        ImpV a = TOP();                                            \
        if (imp_v_is_bool(a) || imp_v_is_bool(b)) {                \
            g_vm.line = VM_LINE();                                    \
            vm_bool_arith_error(a, b, g_vm.line);                     \
            goto vm_error;                                         \
        }                                                          \
        if (VM_IS_INT(a) && VM_IS_INT(b)) {                        \
            int64_t r = (FASTR);                                   \
            if (VM_INT_FIT(r)) { TOP() = VM_MKINT(r); NEXT(); } \
        }                                                          \
        g_vm.line = VM_LINE();                                        \
        TOP() = (expr);                                            \
        if (g_vm.err[0]) goto vm_error;                               \
        NEXT();                                                    \
    } while (0)

/* 指令边界上的回收点：此时 sp 才是可信的根上界 */
#define vm_safepoint() do { \
        /* 根区间上界就是当前 sp：sp 之上的格子是已经弹掉的死值，
         * 里面的老指针会指向上一轮的对象，扫到它们等于把垃圾重新标活。*/ \
        imp_gc_set_range(g_vm.stack, sp); imp_gc_run_pending(); } while (0)

    if (!g_vm.stack || !g_vm.frames || !entry) return imp_v_nil();
    imp_vm_clear_error();
    /* 运行期不直接回收，只在指令边界回收；入口函数本身不在值栈上，先当临时根压住 */
    imp_gc_defer(1);
    imp_gc_push_temp(imp_func_value(entry));
    imp_gc_set_range(g_vm.stack, g_vm.stack);

#ifdef USE_COMPUTED_GOTO
    if (!inited) {
        int i;
        for (i = 0; i < OP_COUNT; i++) tab[i] = &&L_unknown;
        tab[OP_NOP] = &&L_NOP;                  tab[OP_HALT] = &&L_HALT;
        tab[OP_CONST] = &&L_CONST;              tab[OP_INT] = &&L_INT;
        tab[OP_NIL] = &&L_NIL;                  tab[OP_TRUE] = &&L_TRUE;
        tab[OP_FALSE] = &&L_FALSE;
        tab[OP_LOAD_LOCAL] = &&L_LOAD_LOCAL;    tab[OP_STORE_LOCAL] = &&L_STORE_LOCAL;
        tab[OP_LOAD_GLOBAL] = &&L_LOAD_GLOBAL;  tab[OP_STORE_GLOBAL] = &&L_STORE_GLOBAL;
        tab[OP_POP] = &&L_POP;                  tab[OP_DUP] = &&L_DUP;
        tab[OP_SWAP] = &&L_SWAP;
        tab[OP_ADD] = &&L_ADD;                  tab[OP_SUB] = &&L_SUB;
        tab[OP_MUL] = &&L_MUL;                  tab[OP_DIV] = &&L_DIV;
        tab[OP_MOD] = &&L_MOD;                  tab[OP_FLOORDIV] = &&L_FLOORDIV;
        tab[OP_POW] = &&L_POW;                  tab[OP_NEG] = &&L_NEG;
        tab[OP_NOT] = &&L_NOT;
        tab[OP_BAND] = &&L_BAND;                tab[OP_BOR] = &&L_BOR;
        tab[OP_BXOR] = &&L_BXOR;                tab[OP_BNOT] = &&L_BNOT;
        tab[OP_SHL] = &&L_SHL;                  tab[OP_SHR] = &&L_SHR;
        tab[OP_EQ] = &&L_EQ;                    tab[OP_NE] = &&L_NE;
        tab[OP_LT] = &&L_LT;                    tab[OP_LE] = &&L_LE;
        tab[OP_GT] = &&L_GT;                    tab[OP_GE] = &&L_GE;
        tab[OP_JUMP] = &&L_JUMP;                tab[OP_JUMP_IF_FALSE] = &&L_JIF;
        tab[OP_JUMP_IF_FALSE_KEEP] = &&L_JIFK;   tab[OP_JUMP_IF_TRUE_KEEP] = &&L_JITK;
        tab[OP_BUILD_LIST] = &&L_BUILD_LIST;    tab[OP_SUBSCR] = &&L_SUBSCR;
        tab[OP_STORE_SUBSCR] = &&L_STORE_SUBSCR;
        tab[OP_BUILD_DICT] = &&L_BUILD_DICT;    tab[OP_BUILD_SET] = &&L_BUILD_SET;
        tab[OP_IN] = &&L_IN;
        tab[OP_BUILD_CLASS] = &&L_BUILD_CLASS;      tab[OP_BUILD_CLASS_EXT] = &&L_BUILD_CLASS_EXT;
        tab[OP_NEW] = &&L_NEW;
        tab[OP_GET_ATTR] = &&L_GET_ATTR;            tab[OP_SET_ATTR] = &&L_SET_ATTR;
        tab[OP_CALL_METHOD] = &&L_CALL_METHOD;      tab[OP_CALL_SUPER] = &&L_CALL_METHOD;
        tab[OP_LEN] = &&L_LEN;                  tab[OP_CALL] = &&L_CALL;
        tab[OP_RET] = &&L_RET;                  tab[OP_BUILD_FUNC] = &&L_BUILD_FUNC;
        tab[OP_LOAD_UPVAL] = &&L_LOAD_UPVAL;    tab[OP_STORE_UPVAL] = &&L_STORE_UPVAL;
        tab[OP_CLOSURE] = &&L_CLOSURE;
        tab[OP_TRY] = &&L_TRY;                  tab[OP_END_TRY] = &&L_END_TRY;
        tab[OP_THROW] = &&L_THROW;              tab[OP_INSTANCE_OF] = &&L_INSTANCE_OF;
        tab[OP_WITH_ENTER] = &&L_WITH_ENTER;    tab[OP_WITH_EXIT] = &&L_WITH_EXIT;
        tab[OP_SLICE] = &&L_SLICE;
        tab[OP_ITERKEYS] = &&L_ITERKEYS;
        tab[OP_SUPER_INC_G] = &&L_SINC_G;        tab[OP_SUPER_LT_JIF] = &&L_SLT_JIF;
        tab[OP_SUPER_INC_L] = &&L_SINC_L;
        tab[OP_SUPER_LCMP_JIF] = &&L_SLCMP_JIF;
        tab[OP_SUPER_CALLG_L1] = &&L_SCALLG_L1;
        tab[OP_SUPER_CALLG_LS1] = &&L_SCALLG_LS1;
        tab[OP_SUPER_RET_L] = &&L_SRET_L;
        tab[OP_SUPER_LCMPL_JIF] = &&L_SLCMPL_JIF;
        tab[OP_SUPER_LABIN_L] = &&L_SLABIN_L;
        inited = 1;
    }
#endif

    /* 顶层帧：形参就位，其余槽位填 nil */
    fr[fi].fn = entry;
    fr[fi].ip = 0;
    fr[fi].base = sp;
    base = sp;
    ip = 0;
    fn = entry;
    code = fn->chunk.code;
    for (k = 0; k < argc; k++) PUSH(args[k]);
    for (k = argc; k < fn->nlocals; k++) PUSH(imp_v_nil());
    /* 入口调用（OP_CALL_METHOD 的方法、宿主 imp_vm_call_value）不走 L_CALL 那条路，
       缺参同样要补默认值，否则 `b.scale()` 拿到的 k 是 nil —— 实测返回 0 而不是 20。 */
    if (argc < (int)fn->arity && fn->ndefs) {
        int first = (int)fn->arity - (int)fn->ndefs;
        if (first < argc) first = argc;
        for (k = first; k < (int)fn->arity; k++) {
            uint32_t ci = fn->defc[k - ((int)fn->arity - (int)fn->ndefs)];
            if (ci < fn->chunk.nconst) base[k] = fn->chunk.consts[ci];
        }
    }
    if (fi > g_vm.stats.max_depth) g_vm.stats.max_depth = fi;
    if (!code || fn->chunk.len == 0) { set_err("函数 %s 没有字节码", fn->name ? fn->name : "?"); goto vm_error; }
    op = code[ip++];
    DISPATCH();

#ifndef USE_COMPUTED_GOTO
dispatch:
    switch (op) {
    case OP_NOP: goto L_NOP;                case OP_HALT: goto L_HALT;
    case OP_CONST: goto L_CONST;            case OP_INT: goto L_INT;
    case OP_NIL: goto L_NIL;                case OP_TRUE: goto L_TRUE;
    case OP_FALSE: goto L_FALSE;
    case OP_LOAD_LOCAL: goto L_LOAD_LOCAL;  case OP_STORE_LOCAL: goto L_STORE_LOCAL;
    case OP_LOAD_GLOBAL: goto L_LOAD_GLOBAL; case OP_STORE_GLOBAL: goto L_STORE_GLOBAL;
    case OP_POP: goto L_POP;                case OP_DUP: goto L_DUP;
    case OP_SWAP: goto L_SWAP;
    case OP_ADD: goto L_ADD;                case OP_SUB: goto L_SUB;
    case OP_MUL: goto L_MUL;                case OP_DIV: goto L_DIV;
    case OP_MOD: goto L_MOD;                case OP_FLOORDIV: goto L_FLOORDIV;
    case OP_POW: goto L_POW;                case OP_NEG: goto L_NEG;
    case OP_NOT: goto L_NOT;
    case OP_BAND: goto L_BAND;              case OP_BOR: goto L_BOR;
    case OP_BXOR: goto L_BXOR;              case OP_BNOT: goto L_BNOT;
    case OP_SHL: goto L_SHL;                case OP_SHR: goto L_SHR;
    case OP_EQ: goto L_EQ;                  case OP_NE: goto L_NE;
    case OP_LT: goto L_LT;                  case OP_LE: goto L_LE;
    case OP_GT: goto L_GT;                  case OP_GE: goto L_GE;
    case OP_JUMP: goto L_JUMP;              case OP_JUMP_IF_FALSE: goto L_JIF;
    case OP_JUMP_IF_FALSE_KEEP: goto L_JIFK; case OP_JUMP_IF_TRUE_KEEP: goto L_JITK;
    case OP_BUILD_LIST: goto L_BUILD_LIST;  case OP_SUBSCR: goto L_SUBSCR;
    case OP_STORE_SUBSCR: goto L_STORE_SUBSCR;
    case OP_LEN: goto L_LEN;                case OP_CALL: goto L_CALL;
    case OP_RET: goto L_RET;                case OP_BUILD_FUNC: goto L_BUILD_FUNC;
    case OP_LOAD_UPVAL: goto L_LOAD_UPVAL;  case OP_STORE_UPVAL: goto L_STORE_UPVAL;
    case OP_CLOSURE: goto L_CLOSURE;
    case OP_TRY: goto L_TRY;                case OP_END_TRY: goto L_END_TRY;
    case OP_THROW: goto L_THROW;            case OP_INSTANCE_OF: goto L_INSTANCE_OF;
    case OP_WITH_ENTER: goto L_WITH_ENTER;  case OP_WITH_EXIT: goto L_WITH_EXIT;
    case OP_SLICE: goto L_SLICE;
    case OP_ITERKEYS: goto L_ITERKEYS;
    case OP_SUPER_INC_G: goto L_SINC_G;
    case OP_SUPER_LT_JIF: goto L_SLT_JIF;
    case OP_SUPER_INC_L: goto L_SINC_L;
    case OP_SUPER_LCMP_JIF: goto L_SLCMP_JIF;
    case OP_SUPER_CALLG_L1: goto L_SCALLG_L1;
    case OP_SUPER_CALLG_LS1: goto L_SCALLG_LS1;
    case OP_SUPER_RET_L: goto L_SRET_L;
    case OP_SUPER_LCMPL_JIF: goto L_SLCMPL_JIF;
    case OP_SUPER_LABIN_L: goto L_SLABIN_L;
    default: goto L_unknown;
    }
#endif

L_NOP:   NEXT();
L_CONST: PUSH(fn->chunk.consts[rd32(code + ip)]); ip += 4; NEXT();
L_INT:   PUSH(imp_v_int((int32_t)rd32(code + ip))); ip += 4; NEXT();
L_NIL:   PUSH(imp_v_nil());  NEXT();
L_TRUE:  PUSH(imp_v_bool(1)); NEXT();
L_FALSE: PUSH(imp_v_bool(0)); NEXT();

/* 第六刀：累加融合。布局与原序列逐字节一致：
 *   [op][d2][LOAD_LOCAL][s2][ADD|SUB][STORE_LOCAL][d2] = 10 字节
 * 快路径只碰 payload 位；类型不对或越界才走通用函数。*/
L_SLABIN_L: {
    uint16_t d = rd16(code + ip);
    uint16_t s = rd16(code + ip + 3);
    uint8_t bop = code[ip + 5];
    ImpV x = base[d];
    ImpV y = base[s];
    ip += 9;
    if (VM_IS_INT(x) && VM_IS_INT(y)) {
        int64_t r = (bop == OP_ADD) ? VM_UADD(x, y) : VM_USUB(x, y);
        if (VM_INT_FIT(r)) { base[d] = VM_MKINT(r); NEXT(); }
    }
    {
        /* 慢路径的行号：整条融合指令的行号取第一个字节那一行 */
        int line = (fn->chunk.lines && ip > 10 && (size_t)(ip - 10) < fn->chunk.len)
                   ? (int)fn->chunk.lines[ip - 10] : 0;
        ImpV nv;
        g_vm.line = line;
        if (imp_v_is_bool(x) || imp_v_is_bool(y)) { vm_bool_arith_error(x, y, line); goto vm_error; }
        nv = (bop == OP_ADD) ? vm_add_checked(x, y, line) : imp_v_sub(x, y);
        base[d] = nv;
        if (g_vm.err[0]) goto vm_error;
    }
    NEXT();
}

L_LOAD_LOCAL:  PUSH(base[rd16(code + ip)]); ip += 2; NEXT();
L_STORE_LOCAL: base[rd16(code + ip)] = TOP(); sp--; ip += 2; NEXT();

/* ---- 超指令（见 imp_code.c 的 imp_chunk_superopt）----
 * 布局与原来那几条序列逐字节一致，只是操作码换成了融合版：
 *   INC_G   [op][name4][INT][imm4][ADD|SUB][STORE_GLOBAL][name4]  = 16 字节
 *   LT_JIF  [op][name4][INT][imm4][LT][JUMP_IF_FALSE][rel4]       = 16 字节
 *   INC_L   [op][slot2][INT][imm4][ADD|SUB][STORE_LOCAL][slot2]   = 12 字节
 * 所以跳转偏移、TRY 的绝对位置、-s 的偏移表都不用改。 */
L_SINC_G: {
    int32_t imm = (int32_t)rd32(code + ip + 5);
    ImpV name = fn->chunk.consts[rd32(code + ip)];
    ImpV tbl = fn->mod;
    ImpV cur = imp_v_nil();
    ImpV nv;
    int line = VM_LINE();
    if (!vm_global_find(fn, name, &cur)) { vm_global_undefined(name, line); goto vm_error; }
    ip += 15;
    if (imp_v_is_bool(cur)) { vm_bool_arith_error(cur, imp_v_int(imm), line); goto vm_error; }
    if (VM_IS_INT(cur)) {
        /* 偏置存储：加常数就是 payload 直接加，值和偏置都不用还原 */
        int64_t np = (int64_t)((ImpV)cur & IMP_PAYLOAD) + (int64_t)imm;
        if (np >= 0 && np <= (int64_t)IMP_PAYLOAD) nv = IMP_INT_TAGBITS | (ImpV)np;
        else { g_vm.line = line; nv = vm_add_checked(cur, imp_v_int(imm), line); if (g_vm.err[0]) goto vm_error; }
    } else {
        g_vm.line = line;
        nv = vm_add_checked(cur, imp_v_int(imm), line);
        if (g_vm.err[0]) goto vm_error;
    }
    if (!imp_v_is_nil(tbl) && imp_v_is_ptr(tbl) && imp_obj_type(tbl) == IMP_OT_DICT)
        imp_dict_obj_set(tbl, imp_str_data(name), imp_str_bytes(name), nv);
    else
        imp_vm_set_global(imp_str_data(name), imp_str_bytes(name), nv);
    NEXT();
}

L_SLT_JIF: {
    int32_t imm = (int32_t)rd32(code + ip + 5);
    int32_t rel = (int32_t)rd32(code + ip + 11);
    ImpV name = fn->chunk.consts[rd32(code + ip)];
    ImpV cur = imp_v_nil();
    int truth = 0;
    int line = VM_LINE();
    if (!vm_global_find(fn, name, &cur)) { vm_global_undefined(name, line); goto vm_error; }
    ip += 15;
    if (VM_IS_INT(cur)) truth = (VM_IVAL(cur) < imm) ? 1 : 0;
    else {
        int ok = 0, cc;
        g_vm.line = line;
        cc = vm_cmp(cur, imp_v_int(imm), &ok);
        if (g_vm.err[0]) goto vm_error;
        truth = (ok && cc < 0) ? 1 : 0;
    }
    if (!truth) ip = (uint32_t)((int64_t)ip + rel);
    NEXT();
}

L_SINC_L: {
    uint16_t slot = rd16(code + ip);
    int32_t imm = (int32_t)rd32(code + ip + 3);
    ImpV cur = (slot < fn->nlocals) ? base[slot] : imp_v_nil();
    ImpV nv;
    int line = VM_LINE();
    ip += 11;
    if (imp_v_is_bool(cur)) { vm_bool_arith_error(cur, imp_v_int(imm), line); goto vm_error; }
    if (VM_IS_INT(cur)) {
        /* 偏置存储：加常数就是 payload 直接加，值和偏置都不用还原 */
        int64_t np = (int64_t)((ImpV)cur & IMP_PAYLOAD) + (int64_t)imm;
        if (np >= 0 && np <= (int64_t)IMP_PAYLOAD) nv = IMP_INT_TAGBITS | (ImpV)np;
        else { g_vm.line = line; nv = vm_add_checked(cur, imp_v_int(imm), line); if (g_vm.err[0]) goto vm_error; }
    } else {
        g_vm.line = line;
        nv = vm_add_checked(cur, imp_v_int(imm), line);
        if (g_vm.err[0]) goto vm_error;
    }
    if (slot < fn->nlocals) base[slot] = nv;
    NEXT();
}

/* ---- 调用点融合（2026-12-22）----
 * 布局同样与原来那几条序列逐字节一致：
 *   LCMP_JIF  [op][slot2][INT][imm4][CMP][JUMP_IF_FALSE][rel4]              = 14 字节
 *   CALLG_L1  [op][name4][LOAD_LOCAL][slot2][CALL][n2]                      = 11 字节
 *   CALLG_LS1 [op][name4][LOAD_LOCAL][slot2][INT][imm4][SUB][CALL][n2]      = 17 字节
 *   RET_L     [op][slot2][RET]                                              = 4 字节
 * 规则：不给任何路径留「另一份实现」——实参摆好、ip 指到 CALL 之后，直接跳进
 * L_CALL_DISPATCH，类构造、内建、参数个数检查、默认值补全都走同一段代码。 */
L_SLCMP_JIF: {
    uint16_t slot = rd16(code + ip);
    int32_t imm = (int32_t)rd32(code + ip + 3);
    uint8_t cmpop = code[ip + 7];
    int32_t rel = (int32_t)rd32(code + ip + 9);
    ImpV cur = (slot < fn->nlocals) ? base[slot] : imp_v_nil();
    int truth = 0;
    int line = VM_LINE();
    ip += 13;
    if (VM_IS_INT(cur)) {
        int64_t a = VM_IVAL(cur);
        truth = (cmpop == OP_LT) ? (a < imm)
              : (cmpop == OP_LE) ? (a <= imm)
              : (cmpop == OP_GT) ? (a > imm) : (a >= imm);
    } else {
        int ok = 0, cc;
        g_vm.line = line;
        cc = vm_cmp(cur, imp_v_int(imm), &ok);
        if (g_vm.err[0]) goto vm_error;
        truth = ok ? ((cmpop == OP_LT) ? (cc < 0)
                    : (cmpop == OP_LE) ? (cc <= 0)
                    : (cmpop == OP_GT) ? (cc > 0) : (cc >= 0)) : 0;
    }
    if (!truth) ip = (uint32_t)((int64_t)ip + (int64_t)rel);
    NEXT();
}

L_SCALLG_L1: {
    ImpV name = fn->chunk.consts[rd32(code + ip)];
    uint16_t slot = rd16(code + ip + 5);
    ImpV fv = imp_v_nil();
    ImpV av;
    int line = VM_LINE();
    ip += 10;
    if (!vm_global_find(fn, name, &fv)) { vm_global_undefined(name, line); goto vm_error; }
    av = (slot < fn->nlocals) ? base[slot] : imp_v_nil();
    PUSH(fv);
    PUSH(av);
    nargs = 1;
    g_vm.line = line;
    goto L_CALL_DISPATCH;
}

L_SCALLG_LS1: {
    ImpV name = fn->chunk.consts[rd32(code + ip)];
    uint16_t slot = rd16(code + ip + 5);
    int32_t imm = (int32_t)rd32(code + ip + 8);
    ImpV fv = imp_v_nil();
    ImpV xv, av;
    int line = VM_LINE();
    ip += 16;
    if (!vm_global_find(fn, name, &fv)) { vm_global_undefined(name, line); goto vm_error; }
    xv = (slot < fn->nlocals) ? base[slot] : imp_v_nil();
    if (imp_v_is_bool(xv)) { g_vm.line = line; vm_bool_arith_error(xv, imp_v_int(imm), line); goto vm_error; }
    if (VM_IS_INT(xv)) {
        int64_t np = (int64_t)((ImpV)xv & IMP_PAYLOAD) - (int64_t)imm;
        av = (np >= 0 && np <= (int64_t)IMP_PAYLOAD) ? (IMP_INT_TAGBITS | (ImpV)np)
                                                     : imp_v_sub(xv, imp_v_int(imm));
    } else {
        av = imp_v_sub(xv, imp_v_int(imm));
    }
    PUSH(fv);
    PUSH(av);
    nargs = 1;
    g_vm.line = line;
    goto L_CALL_DISPATCH;
}

L_SRET_L: {
    uint16_t slot = rd16(code + ip);
    ImpV r = (slot < fn->nlocals) ? base[slot] : imp_v_nil();
    ip += 3;
    PUSH(r);
    goto L_RET;
}

/* [op][a2][LOAD_LOCAL][b2][CMP][JUMP_IF_FALSE][rel4] = 12 字节 —— `while i < n` 的循环头 */
L_SLCMPL_JIF: {
    uint16_t sa = rd16(code + ip);
    uint16_t sb = rd16(code + ip + 3);
    uint8_t cmpop = code[ip + 5];
    int32_t rel = (int32_t)rd32(code + ip + 7);   /* JUMP_IF_FALSE 的操作数在 p+8，ip 已越过操作码 */
    ImpV a = (sa < fn->nlocals) ? base[sa] : imp_v_nil();
    ImpV b = (sb < fn->nlocals) ? base[sb] : imp_v_nil();
    int truth = 0;
    int line = VM_LINE();
    ip += 11;
    if (VM_IS_INT(a) && VM_IS_INT(b)) {
        int64_t x = VM_IVAL(a), y = VM_IVAL(b);
        truth = (cmpop == OP_LT) ? (x < y)
              : (cmpop == OP_LE) ? (x <= y)
              : (cmpop == OP_GT) ? (x > y) : (x >= y);
    } else {
        int ok = 0, cc;
        g_vm.line = line;
        cc = vm_cmp(a, b, &ok);
        if (g_vm.err[0]) goto vm_error;
        truth = ok ? ((cmpop == OP_LT) ? (cc < 0)
                    : (cmpop == OP_LE) ? (cc <= 0)
                    : (cmpop == OP_GT) ? (cc > 0) : (cc >= 0)) : 0;
    }
    if (!truth) ip = (uint32_t)((int64_t)ip + (int64_t)rel);
    NEXT();
}

L_LOAD_UPVAL: {
    uint16_t k = rd16(code + ip);
    ip += 2;
    PUSH((fn->upvals && k < fn->nupvals) ? fn->upvals[k] : imp_v_nil());
    NEXT();
}
L_STORE_UPVAL: {
    uint16_t k = rd16(code + ip);
    ip += 2;
    if (fn->upvals && k < fn->nupvals) fn->upvals[k] = TOP();
    sp--;
    NEXT();
}

/* 闭包：把模板函数的字节码拷一份（常量池共享同一批值），
 * 再把「源槽位表」里指到的当前帧值拷进 upvals —— 按值捕获，
 * 所以外层返回后闭包依然可用，也不需要 cycle collector 之外的东西 */
L_CLOSURE: {
    ImpV fv = fn->chunk.consts[rd32(code + ip)];
    ImpV cv = fn->chunk.consts[rd32(code + ip + 4)];
    ImpFunc *src = imp_v_as_func(fv);
    ImpFunc *nf;
    uint16_t ncaps = 0, i;
    ip += 8;
    if (!src) { set_err("闭包模板不是函数"); PUSH(imp_v_nil()); NEXT(); }
    if (imp_v_is_ptr(cv) && imp_obj_type(cv) == IMP_OT_STR)
        ncaps = (uint16_t)(imp_str_bytes(cv) / 2);
    if (ncaps > 64) ncaps = 64;
    nf = imp_func_new(src->name ? src->name : "lambda", src->arity);
    if (!nf) { set_err("内存不足"); PUSH(imp_v_nil()); NEXT(); }
    nf->nlocals = src->nlocals;
    nf->ndefs = src->ndefs;                 /* 默认值下标跟着常量池一起拷 */
    memcpy(nf->defc, src->defc, sizeof(nf->defc));
    nf->bi = -1;
    {
        ImpChunk *sc = &src->chunk, *dc = &nf->chunk;
        if (sc->len) {
            dc->code = (uint8_t *)malloc(sc->len);
            dc->lines = (uint32_t *)malloc((size_t)sc->len * sizeof(uint32_t));
            if (!dc->code || !dc->lines) { set_err("内存不足"); PUSH(imp_v_nil()); NEXT(); }
            memcpy(dc->code, sc->code, sc->len);
            memcpy(dc->lines, sc->lines, (size_t)sc->len * sizeof(uint32_t));
            dc->len = dc->cap = sc->len;
        }
        if (sc->nconst) {
            dc->consts = (ImpV *)malloc((size_t)sc->nconst * sizeof(ImpV));
            if (!dc->consts) { set_err("内存不足"); PUSH(imp_v_nil()); NEXT(); }
            memcpy(dc->consts, sc->consts, (size_t)sc->nconst * sizeof(ImpV));
            dc->nconst = dc->cconst = sc->nconst;
        }
    }
    if (ncaps) {
        const uint8_t *cb = (const uint8_t *)imp_str_data(cv);
        nf->upvals = (ImpV *)malloc((size_t)ncaps * sizeof(ImpV));
        nf->nupvals = ncaps;
        for (i = 0; i < ncaps; i++) {
            uint16_t srcslot = (uint16_t)(cb[i * 2] | (cb[i * 2 + 1] << 8));
            /* 捕获表 sq 的编码只有两种（见 imp_parse.c 的 capture_get）：
             *   < 0x1000  → 父帧的物理局部槽，直接取 base[slot]
             *   >= 0x1000 → 父帧自己的第 k 个捕获，0x1000 + k
             * 5.19 之前这里把后一种当成「父帧的局部槽 = srcslot - nlocals」来解，
             * 于是三层嵌套 def 里最内层抓到的 a 变成 nil —— 静默算错：
             * outer(1) → mid(20) → inner(2) 算出 22 而不是 23，没有任何报错。
             * 一层嵌套看不出问题（第二层只走 base[] 那条路），所以一直没被发现。 */
            if (srcslot < 0x1000) {
                nf->upvals[i] = (srcslot < fn->nlocals) ? base[srcslot] : imp_v_nil();
            } else {
                uint16_t k = (uint16_t)(srcslot - 0x1000);
                nf->upvals[i] = (fn->upvals && k < fn->nupvals) ? fn->upvals[k] : imp_v_nil();
            }
        }
    }
    PUSH(imp_func_value(nf));
    NEXT();
}

L_LOAD_GLOBAL: {
    ImpV name = fn->chunk.consts[rd32(code + ip)];
    ImpV tbl = fn->mod;
    ImpV out = imp_v_nil();
    int found = 0;
    ip += 4;
    if (imp_v_is_ptr(tbl) && imp_dict_obj_get(tbl, imp_str_data(name), imp_str_bytes(name), &out)) {
        found = 1;
    } else if (imp_v_is_ptr(tbl) && imp_obj_type(tbl) == IMP_OT_DICT) {
        /* 模块自己的表里没有就是真的没有：别掉进主程序的同名变量，
         * 否则模块里一个笔误就会悄悄读到用户脚本的变量。 */
        found = 0;
    } else if (g_globals && imp_dict_obj_get(g_globals, imp_str_data(name), imp_str_bytes(name), &out)) {
        found = 1;
    } else {
        ImpV bi = imp_builtin_lookup(imp_str_data(name), imp_str_bytes(name));
        if (!imp_v_is_nil(bi)) { out = bi; found = 1; }
    }
    if (!found) {
        vm_global_undefined(name, VM_LINE());
        goto vm_error;
    }
    PUSH(out);
    NEXT();
}

L_STORE_GLOBAL: {
    ImpV name = fn->chunk.consts[rd32(code + ip)];
    ImpV tbl = fn->mod;
    ip += 4;
    if (!imp_v_is_nil(tbl) && imp_v_is_ptr(tbl) && imp_obj_type(tbl) == IMP_OT_DICT)
        imp_dict_obj_set(tbl, imp_str_data(name), imp_str_bytes(name), TOP());
    else
        imp_vm_set_global(imp_str_data(name), imp_str_bytes(name), TOP());
    sp--;
    NEXT();
}

L_POP:  sp--; NEXT();
L_DUP:  { ImpV t = TOP(); PUSH(t); NEXT(); }   /* 不能写 PUSH(TOP())：tcc 会先自增 sp 再取值 */
L_SWAP: { ImpV t = TOP(); TOP() = sp[-2]; sp[-2] = t; } NEXT();

L_ADD: ARITH_FAST(VM_UADD(a, b), vm_add_checked(a, b, g_vm.line));
L_SUB: BIN_FAST(VM_USUB(a, b), imp_v_sub(a, b));
L_MUL: ARITH_FAST(VM_MULR(a, b), vm_mul_checked(a, b, g_vm.line));
L_DIV: ARITH(vm_div_checked(a, b, g_vm.line));
L_MOD: ARITH(vm_mod_checked(a, b, g_vm.line));
L_FLOORDIV: ARITH(vm_floordiv_checked(a, b, g_vm.line));
L_POW: BIN(imp_v_pow(a, b));

L_NEG: {
    ImpV a = TOP();
    TOP() = imp_v_is_int(a) ? imp_v_int(-imp_v_as_int(a)) : imp_v_neg(a);
    NEXT();
}

L_NOT: TOP() = imp_v_bool(!imp_v_truthy(TOP())); NEXT();

/* 位运算：小整数走立即数，超出 int32 的交给大整数模块（5.19.0 起）。
 * 旧实现强制 int32：1 << 31 得 -2147483648、-1 & 4294967295 得 -1，掩码被截断，
 * 按 32 位无符号写的标准算法（SHA-256/MD5/CRC 链）全错；而同一份代码交给自举
 * 编译器（生成 C，long long）是 64 位 —— 一台机器两个答案。 */
#define BITOP(NAME, BIGOP) do {                                            \
        ImpV b = POP();                                                    \
        ImpV a = TOP();                                                    \
        if (imp_int_is_any(a) && imp_int_is_any(b)) { TOP() = BIGOP(a, b); NEXT(); } \
        g_vm.line = VM_LINE();                                                \
        set_rt_error(g_vm.line, "TypeError", "E1002",                         \
            "位运算只对整数有定义；浮点、字符串、nil 没有可以按位对齐的比特。", \
            "先转成整数：int(x) & 255；要看 32 位位模式用 u32hex(int(x))。", \
            "位运算符 " NAME " 的操作数不是整数");                        \
        goto vm_error;                                                     \
    } while (0)

L_BAND: BITOP("&", imp_int_and);
L_BOR:  BITOP("|", imp_int_or);
L_BXOR: BITOP("^", imp_int_xor);
L_SHL:  BITOP("<<", imp_int_shl);
L_SHR:  BITOP(">>", imp_int_shr);   /* 算术右移，保号 */
L_BNOT: { ImpV a = TOP(); if (!imp_int_is_any(a)) { g_vm.line = VM_LINE(); set_rt_error(g_vm.line, "TypeError", "E1002", "按位取反只对整数有定义。", "先转成整数：~int(x)。", "~ 的操作数不是整数"); goto vm_error; } TOP() = imp_int_invert(a); NEXT(); }

L_EQ: BIN(a == b ? imp_v_bool(1) : imp_v_bool(vm_eq(a, b)));   /* 同一份比特必然相等：整数和同对象直接命中 */
L_NE: BIN(a == b ? imp_v_bool(0) : imp_v_bool(!vm_eq(a, b)));
L_LT: CMP_FAST(<, ({ int ok; int c = vm_cmp(a, b, &ok); imp_v_bool(ok && c < 0); }));
L_LE: CMP_FAST(<=, ({ int ok; int c = vm_cmp(a, b, &ok); imp_v_bool(ok && c <= 0); }));
L_GT: CMP_FAST(>, ({ int ok; int c = vm_cmp(a, b, &ok); imp_v_bool(ok && c > 0); }));
L_GE: CMP_FAST(>=, ({ int ok; int c = vm_cmp(a, b, &ok); imp_v_bool(ok && c >= 0); }));

L_JUMP: ip = (uint32_t)((int64_t)ip + 4 + (int32_t)rd32(code + ip)); NEXT();

L_JIF: {
    ImpV v = POP();
    if (!imp_v_truthy(v)) ip = (uint32_t)((int64_t)ip + 4 + (int32_t)rd32(code + ip));
    else ip += 4;
    NEXT();
}

L_JIFK: {
    if (!imp_v_truthy(TOP())) ip = (uint32_t)((int64_t)ip + 4 + (int32_t)rd32(code + ip));
    else { sp--; ip += 4; }
    NEXT();
}

L_JITK: {
    if (imp_v_truthy(TOP())) ip = (uint32_t)((int64_t)ip + 4 + (int32_t)rd32(code + ip));
    else { sp--; ip += 4; }
    NEXT();
}

L_BUILD_LIST: {
    uint16_t n = rd16(code + ip);
    ImpV l;
    int j;
    ip += 2;
    NEED(1);
    l = imp_list_obj_new(n);
    for (j = 0; j < n; j++) imp_list_obj_push(l, sp[-(int)n + j]);
    sp -= n;
    PUSH(l);
    NEXT();
}

L_SUBSCR: { ImpV key = POP(); ImpV obj = TOP(); g_vm.line = VM_LINE(); TOP() = vm_subscr(obj, key); if (g_vm.err[0]) goto vm_error; NEXT(); }

L_SLICE: {
    ImpV stepv = POP(), endv = POP(), startv = POP();
    ImpV obj = TOP();
    g_vm.line = VM_LINE();
    TOP() = vm_slice(obj, startv, endv, stepv);
    if (g_vm.err[0]) goto vm_error;
    NEXT();
}

L_ITERKEYS: {
    /* for-in 的取元素源。字典 → 键列表（插入顺序，与自举侧 rt_iter_keys 一致）；
     * 列表 / 字符串 / 集合原样交给后面的长度与下标。 */
    ImpV c = TOP();
    if (imp_v_is_ptr(c) && imp_obj_type(c) == IMP_OT_DICT) {
        ImpDictO *D = (ImpDictO *)imp_v_as_ptr(c);
        ImpV out = imp_list_obj_new(8);
        size_t cursor = 0, klen;
        const char *k;
        int64_t val;
        if (D) {
            while (imp_dict_iter(&D->d, &cursor, &k, &klen, &val))
                imp_list_obj_push(out, imp_str_new(k, klen));
        }
        TOP() = out;
    }
    NEXT();
}
L_STORE_SUBSCR: {
    ImpV val = POP(), key = POP(), obj = POP();
    g_vm.line = VM_LINE();
    vm_store_subscr(obj, key, val);
    if (g_vm.err[0]) goto vm_error;
    NEXT();
}

L_BUILD_CLASS: {
    uint32_t ki = rd32(code + ip);
    ImpV members = POP();
    ImpV namev = fn->chunk.consts[ki];
    ImpV c;
    ip += 4;
    c = imp_class_obj_new(namev, imp_v_nil());
    PUSH(c);
    if (imp_v_is_ptr(members) && imp_obj_type(members) == IMP_OT_DICT) {
        ImpClassO *cc = (ImpClassO *)imp_v_as_ptr(c);
        ImpDictO *src = (ImpDictO *)imp_v_as_ptr(members);
        size_t cursor = 0, klen;
        const char *k;
        int64_t val;
        while (imp_dict_iter(&src->d, &cursor, &k, &klen, &val))
            imp_dict_obj_set(cc->members, k, klen, (ImpV)(uint64_t)val);
    }
    ensure_init(c);
    NEXT();
}

L_BUILD_CLASS_EXT: {
    uint32_t ki = rd32(code + ip);
    ImpV members = POP();
    ImpV parent = POP();
    ImpV namev = fn->chunk.consts[ki];
    ImpV c;
    ip += 4;
    c = imp_class_obj_new(namev, parent);
    PUSH(c);
    if (imp_v_is_ptr(members) && imp_obj_type(members) == IMP_OT_DICT) {
        ImpClassO *cc = (ImpClassO *)imp_v_as_ptr(c);
        ImpDictO *src = (ImpDictO *)imp_v_as_ptr(members);
        size_t cursor = 0, klen;
        const char *k;
        int64_t val;
        while (imp_dict_iter(&src->d, &cursor, &k, &klen, &val))
            imp_dict_obj_set(cc->members, k, klen, (ImpV)(uint64_t)val);
    }
    ensure_init(c);
    NEXT();
}

/* new：栈 [类, 实参...] → [实例(结果), 实例(self), 实参...]，再接 CALL nargs+1 与 POP */
L_NEW: {
    uint16_t nargs = rd16(code + ip);
    ImpV cls, inst, defaults;
    ip += 2;
    cls = sp[-(int)nargs - 1];
    if (!imp_v_is_ptr(cls) || imp_obj_type(cls) != IMP_OT_CLASS) {
        set_err("new 后面不是类（%s）", imp_obj_type_name(cls));
        sp -= (int)nargs + 1;
        PUSH(imp_v_nil());
        NEXT();
    }
    NEED(16);
    defaults = collect_defaults(cls);
    inst = imp_inst_obj_new(cls, defaults);
    {
        /* struct 语义：类里没有真正的 __init__ 时，new Point(3, 4) 按字段声明顺序
         * 依次填进实例字段。有 __init__ 就完全交给它，这里一个字都不碰。 */
        ImpFunc *initf = find_method(cls, "__init__", 8, 0);
        int real_init = !(initf && imp_v_is_ptr(g_vm.default_init) && initf == imp_v_as_func(g_vm.default_init));
        if (!real_init && nargs > 0 && imp_v_is_ptr(defaults) && imp_obj_type(defaults) == IMP_OT_DICT) {
            ImpDictO *dd = (ImpDictO *)imp_v_as_ptr(defaults);
            ImpInstO *ii = (ImpInstO *)imp_v_as_ptr(inst);
            size_t cur = 0, kl;
            const char *kk;
            int64_t vv;
            int used = 0;
            while (used < (int)nargs && imp_dict_iter(&dd->d, &cur, &kk, &kl, &vv)) {
                imp_dict_obj_set(ii->fields, kk, kl, sp[-(int)nargs + used]);
                used++;
            }
        }
    }
    {
        /* 布局：[类, 实参...] → [实例(结果), __init__ 函数, 实例(self), 实参...]
         * 类名那格直接变成「结果位」（EPL 之后 POP 掉 __init__ 的返回值就露出它），
         * 后面依次是 callee 与 self，实参整体上移两格。
         * 顺序不能反：memmove 的目的段起点就是 self 位，先写会被实参盖掉 */
        ImpFunc *cf = find_method(cls, "__init__", 8, 0);
        ImpV *ob = sp - nargs;
        if (nargs) memmove(ob + 2, ob, sizeof(ImpV) * nargs);
        ob[-1] = inst;                                   /* 结果位 */
        ob[0] = cf ? imp_func_value(cf) : imp_v_nil();   /* callee */
        ob[1] = inst;                                    /* self */
        sp += 2;
    }
    NEXT();
}

L_GET_ATTR: {
    uint32_t ki = rd32(code + ip);
    ImpV objv = POP();
    ImpV namev = fn->chunk.consts[ki];
    ImpV out;
    int found = 0;
    ip += 4;
    if (imp_v_is_ptr(objv) && imp_obj_type(objv) == IMP_OT_INST) {
        ImpInstO *in = (ImpInstO *)imp_v_as_ptr(objv);
        found = imp_dict_obj_get(in->fields, imp_str_data(namev), imp_str_bytes(namev), &out);
        if (!found) found = imp_class_lookup(in->cls, imp_str_data(namev), imp_str_bytes(namev), &out);
    } else if (imp_v_is_ptr(objv) && imp_obj_type(objv) == IMP_OT_CLASS) {
        ImpClassO *c = (ImpClassO *)imp_v_as_ptr(objv);
        found = imp_dict_obj_get(c->members, imp_str_data(namev), imp_str_bytes(namev), &out);
    } else if (imp_v_is_ptr(objv) && imp_obj_type(objv) == IMP_OT_DICT) {
        /* 模块命名空间就是普通字典，mod.fn 直接按 key 取 */
        found = imp_dict_obj_get(objv, imp_str_data(namev), imp_str_bytes(namev), &out);
    }
    PUSH(found ? out : imp_v_nil());
    if (!found) {
        /* x.nope 给 nil 是「属性可以不存在」的错语义：拼错字段名以后，nil 会一路传到
         * 判定逻辑里当假值用，报错点离 bug 点可能隔几十行。 */
        g_vm.line = VM_LINE();
        {
            const char *mn = 0;
            if (vm_missing_module_name(objv, &mn)) {
                /* 空表不是模块，是「没找到文件」：把真原因摆在第一句。 */
                set_rt_error(g_vm.line, "ModuleNotFound", "E1015",
                             "这个模块只是占位空表：磁盘上找不到对应的 .impor 文件，所以它没有任何成员。",
                             "检查模块名拼写；模块文件要放在脚本目录、impor\\ 或 lib\\ 下。",
                             "模块 '%s' 没有文件，因此没有成员 '%s'", mn, imp_str_data(namev));
            } else {
                set_rt_error(g_vm.line, "AttributeError", "E1006",
                             "访问了对象上不存在的属性或方法；Impor 不会为不存在的成员造一个 nil。",
                             "检查拼写，或在访问前用 if x has 属性 之类的判断（或先 print(type(x)) 看清对象）。",
                             "%s 没有属性 '%s'", vm_type_name(objv), imp_str_data(namev));
            }
        }
        if (g_vm.err[0]) goto vm_error;
    }
    NEXT();
}

L_SET_ATTR: {
    uint32_t ki = rd32(code + ip);
    ImpV val = POP();
    ImpV objv = POP();
    ImpV namev = fn->chunk.consts[ki];
    ip += 4;
    if (imp_v_is_ptr(objv) && imp_obj_type(objv) == IMP_OT_INST) {
        ImpInstO *in = (ImpInstO *)imp_v_as_ptr(objv);
        imp_dict_obj_set(in->fields, imp_str_data(namev), imp_str_bytes(namev), val);
    } else if (imp_v_is_ptr(objv) && imp_obj_type(objv) == IMP_OT_CLASS) {
        imp_class_set_member(objv, imp_str_data(namev), imp_str_bytes(namev), val);
    }
    NEXT();
}

/* 方法调用的公共尾巴：self 已经在栈上（第 0 个实参），这里只负责开新帧 */
L_CALL_METHOD: {
    uint16_t ki = rd16(code + ip);
    uint16_t nargs = rd16(code + ip + 2);
    ImpV namev = fn->chunk.consts[ki];
    ImpV objv = sp[-(int)nargs - 1];
    ImpFunc *cf;
    int from_parent = (op == OP_CALL_SUPER);
    ip += 4;
    cf = find_method(objv, imp_str_data(namev), imp_str_bytes(namev), from_parent);
    if (g_stats_on) g_vm.stats.calls++;
    if (!cf && imp_v_is_ptr(objv) && imp_obj_type(objv) == IMP_OT_DICT) {
        /* mod.名字(...)：模块字典不是实例，先按字典成员查。
         * 命中类：就地造一个实例，把「对象」那格换成实例，再按普通方法调用
         * 跑 __init__——帧布局与 obj.method(...) 完全一致，不递归、不动 sp。 */
        ImpV mv;
        if (imp_dict_obj_get(objv, imp_str_data(namev), imp_str_bytes(namev), &mv)) {
            if (imp_v_is_ptr(mv) && imp_obj_type(mv) == IMP_OT_CLASS) {
                /* mod.Cls(实参…)：造实例 → 跑 __init__ → 返回实例。
                 * 全程三件东西必须待在值栈上：类、默认值表、实例（外加 __init__ 函数），
                 * 否则递归调用里的 GC 会把它们当垃圾收走。 */
                ImpV inst, dd;
                ImpV *ob = sp - (int)nargs;
                ImpFunc *icf;
                NEED((int)nargs + 20);
                ob = sp - (int)nargs;
                ob[-1] = mv;                   /* 类占住 obj 槽 */
                g_vm.sp_top = sp;
                dd = collect_defaults(mv);
                PUSH(dd);                      /* 默认表上栈 */
                inst = imp_inst_obj_new(mv, dd);
                POP();
                ob = sp - (int)nargs;
                PUSH(inst);                    /* 实例上栈：既是保护，也是递归的起点 */
                icf = find_method(mv, "__init__", 8, 0);
                if (icf && icf->bi < 0) {
                    ImpV *argv2 = (ImpV *)malloc(sizeof(ImpV) * (size_t)((int)nargs + 1));
                    if (argv2) {
                        int j;
                        argv2[0] = inst;
                        for (j = 0; j < (int)nargs; j++) argv2[j + 1] = ob[j];
                        g_vm.sp_top = sp;
                        g_vm.frame_top = fr + fi + 1;
                        imp_vm_call_value(imp_func_value(icf), argv2, (int)nargs + 1);
                        free(argv2);
                    }
                }
                POP();
                ob = sp - (int)nargs;
                sp = ob - 1;
                PUSH(inst);
                NEXT();
            } else if (imp_v_is_ptr(mv) && imp_obj_type(mv) == IMP_OT_FUNC) {
                cf = imp_v_as_func(mv);
            }
        }
    }
    if (!cf) {
        int mi = method_id(objv, imp_str_data(namev), imp_str_bytes(namev));
        if (mi) {
            ImpV r = method_call(mi, sp - (int)nargs - 1, (int)nargs + 1);
            sp -= (int)nargs + 1;
            PUSH(r);
            NEXT();
        }
        g_vm.line = VM_LINE();
        {
            const char *mn = 0;
            if (vm_missing_module_name(objv, &mn)) {
                set_rt_error(g_vm.line, "ModuleNotFound", "E1015",
                             "这个模块只是占位空表：磁盘上找不到对应的 .impor 文件，所以它没有任何方法。",
                             "检查模块名拼写；模块文件要放在脚本目录、impor\\ 或 lib\\ 下。",
                             "模块 '%s' 没有文件，因此没有方法 '%s'", mn, imp_str_data(namev));
            } else {
                set_rt_error(g_vm.line, "AttributeError", "E1006",
                             "在这个对象上找不到所调用的方法；继续往下走只能拿 nil 当返回值糊过去。",
                             "检查方法名拼写，或查一下对象类型支持哪些方法（print(type(x))）。",
                             "%s 没有方法 '%s'", vm_type_name(objv), imp_str_data(namev));
            }
        }
        goto vm_error;
    }
    if (cf->bi >= 0) {
        ImpV r;
        g_vm.sp_top = sp;                       /* 重入起点：map/filter 回调从这里开帧 */
        g_vm.frame_top = fr + fi + 1;
        r = call_builtin(cf->bi, sp - nargs, (int)nargs);
        sp -= (int)nargs + 1;
        if (g_vm.err[0]) goto vm_error;         /* expect() 这类"会判定"的内建会在这里报错 */
        if (g_vm.exit_flag) goto vm_done;       /* exit(n)：内建刚置的标志，立刻收束 */
        PUSH(r);
        NEXT();
    }
    if (imp_v_is_ptr(objv) && imp_obj_type(objv) == IMP_OT_DICT) {
        /* mod.fn(...)：模块命名空间不是实例，没有 self 可传。
         * 直接把「对象」那一格换成函数，实参原地不动当普通调用跑 */
        ImpV *ob = sp - nargs;
        int j;
        if (!arity_ok(cf, (int)nargs, 0)) { arity_error(cf, (int)nargs, 0); goto vm_error; }
        if (fi + 2 >= VM_MAX_FRAMES) { vm_fail_recursion((int)fi); goto vm_error; }
        ob[-1] = imp_func_value(cf);
        fr[fi].ip = ip;
        NEED(cf->nlocals - (int)nargs + 8);
        for (j = nargs; j < cf->nlocals; j++) ob[j] = imp_v_nil();
        if ((int)nargs < (int)cf->arity && cf->ndefs) {   /* 同 L_CALL：模块函数也补默认值 */
            int first = (int)cf->arity - (int)cf->ndefs;
            if (first < (int)nargs) first = (int)nargs;
            for (j = first; j < (int)cf->arity; j++) {
                uint32_t ci = cf->defc[j - ((int)cf->arity - (int)cf->ndefs)];
                if (ci < cf->chunk.nconst) ob[j] = cf->chunk.consts[ci];
            }
        }
        sp = ob + cf->nlocals;
        fi++;
        fr[fi].fn = cf;
        fr[fi].ip = 0;
        fr[fi].base = ob;
        base = ob;
        fn = cf;
        code = cf->chunk.code;
        ip = 0;
        if (fi > g_vm.stats.max_depth) g_vm.stats.max_depth = fi;
        NEXT();
    }
    {   /* 栈 [对象, 实参...] → [方法函数, 对象(self), 实参...]。
         * 跟普通 CALL 保持同一套帧约定：callee 在 base 前面一格，
         * 于是返回值正好落在原来「对象」那一格里，谁也不用额外腾位置 */
        ImpV *ob = sp - nargs;
        ImpV *nb;
        int j;
        if (!arity_ok(cf, (int)nargs, 1)) { arity_error(cf, (int)nargs, 1); goto vm_error; }
        if (fi + 2 >= VM_MAX_FRAMES) { vm_fail_recursion((int)fi); goto vm_error; }
        NEED(16);
        memmove(ob + 1, ob, sizeof(ImpV) * nargs);
        ob[-1] = imp_func_value(cf);     /* callee 位 */
        ob[0] = objv;                    /* self 位 */
        sp += 1;
        fr[fi].ip = ip;
        NEED(cf->nlocals - nargs + 8);
        nb = sp - nargs - 1;             /* 指向 self，就是 base（callee 在它前一格） */
        for (j = nargs + 1; j < cf->nlocals; j++) nb[j] = imp_v_nil();
        /* 方法调用的缺参同样补默认值：这条路的实参是 self + nargs，
           偏移跟 L_CALL 差一个（少写这块就是 `b.scale()` 拿到 nil 返回 0 的原因） */
        if ((int)nargs + 1 < (int)cf->arity && cf->ndefs) {
            int first = (int)cf->arity - (int)cf->ndefs;
            if (first < (int)nargs + 1) first = (int)nargs + 1;
            for (j = first; j < (int)cf->arity; j++) {
                uint32_t ci = cf->defc[j - ((int)cf->arity - (int)cf->ndefs)];
                if (ci < cf->chunk.nconst) nb[j] = cf->chunk.consts[ci];
            }
        }
        sp = nb + cf->nlocals;
        fi++;
        fr[fi].fn = cf;
        fr[fi].ip = 0;
        fr[fi].base = nb;
        base = nb;
        fn = cf;
        code = cf->chunk.code;
        ip = 0;
        if (fi > g_vm.stats.max_depth) g_vm.stats.max_depth = fi;
    }
    NEXT();
}

/* with 协议的收尾：__exit__(nil,nil,nil) 优先，其次 close()。
 * 两条指令都自己搭帧，前端只负责压对象、最后 POP 掉返回值。
 * 返回值统一落在「对象」那一格里，所以前端看到的栈深度不变 */
L_WITH_ENTER: {
    ImpV objv = TOP();
    ImpFunc *cf = find_method(objv, "__enter__", 9, 0);
    if (!cf) { NEXT(); }                       /* 没有 __enter__：对象自己当上下文 */
    if (cf->bi >= 0) {                         /* 内置函数没法当方法用，直接跳过 */
        NEXT();
    }
    {
        ImpV *ob = sp - 1;                     /* ob[-1] 就是对象那一格 */
        int j;
        if (fi + 2 >= VM_MAX_FRAMES) { vm_fail_recursion((int)fi); goto vm_error; }
        NEED(16);
        ob[0] = objv;                          /* self 位（对象本来就在这儿，写一遍更省心） */
        ob[-1] = imp_func_value(cf);           /* callee 位 */
        sp += 1;
        fr[fi].ip = ip;
        {
            ImpV *nb = sp - 0 - 1;             /* 指向 self */
            for (j = 1; j < cf->nlocals; j++) nb[j] = imp_v_nil();
            sp = nb + cf->nlocals;
        }
        /* 注意：这里绝对不能写 fr[fi].base（fi 还是调用者），否则 RET 复位就错位 */
        fi++;
        fr[fi].fn = cf;
        fr[fi].ip = 0;
        fr[fi].base = sp - cf->nlocals;
        base = fr[fi].base;
        fn = cf;
        code = cf->chunk.code;
        ip = 0;
        if (fi > g_vm.stats.max_depth) g_vm.stats.max_depth = fi;
    }
    NEXT();
}

L_WITH_EXIT: {
    ImpV objv = POP();
    ImpFunc *cf = find_method(objv, "__exit__", 8, 0);
    int nargs = 3;                             /* __exit__(self, nil, nil, nil) */
    if (!cf) {
        cf = find_method(objv, "close", 5, 0);
        nargs = 0;                             /* close(self) */
    }
    if (!cf || cf->bi >= 0) {
        PUSH(imp_v_nil());                     /* 什么都不用收尾 */
        NEXT();
    }
    {
        int j;
        if (fi + 2 >= VM_MAX_FRAMES) { vm_fail_recursion((int)fi); goto vm_error; }
        NEED(16);
        PUSH(imp_func_value(cf));              /* callee */
        PUSH(objv);                            /* self */
        for (j = 0; j < nargs; j++) PUSH(imp_v_nil());
        fr[fi].ip = ip;
        {
            ImpV *nb = sp - nargs - 1;         /* 指向 self */
            for (j = nargs + 1; j < cf->nlocals; j++) nb[j] = imp_v_nil();
            sp = nb + cf->nlocals;
            base = nb;                          /* 只给新帧用，调用者帧的 base 不能碰 */
        }
        fi++;
        fr[fi].fn = cf;
        fr[fi].ip = 0;
        fr[fi].base = base;
        fn = cf;
        code = cf->chunk.code;
        ip = 0;
        if (fi > g_vm.stats.max_depth) g_vm.stats.max_depth = fi;
    }
    NEXT();
}

L_BUILD_DICT: {
    uint16_t n = rd16(code + ip);
    ImpV d;
    int j;
    ip += 2;
    d = imp_dict_obj_new();
    sp -= (int)n * 2;
    for (j = 0; j < (int)n; j++) {
        ImpV k = sp[j * 2], v = sp[j * 2 + 1];
        if (imp_v_is_ptr(k) && imp_obj_of(imp_v_as_ptr(k))->type == IMP_OT_STR)
            imp_dict_obj_set(d, imp_str_data(k), imp_str_bytes(k), v);
    }
    PUSH(d);                            /* sp 已经降过 2n，这里只补字典本身 */
    NEXT();
}

L_BUILD_SET: {
    uint16_t n = rd16(code + ip);
    ImpV s;
    int j;
    ip += 2;
    s = imp_set_obj_new((size_t)(n ? n * 2 : 8));
    sp -= n;
    for (j = 0; j < (int)n; j++) imp_set_obj_add(s, sp[j]);
    sp += n;
    PUSH(s);
    NEXT();
}

L_IN: {
    ImpV cont = POP();          /* 栈顶是容器（编译顺序：先元素后容器） */
    ImpV item = POP();
    PUSH(imp_v_bool(vm_contains(cont, item)));
    NEXT();
}

L_LEN: TOP() = call_builtin(BI_LEN, &TOP(), 1); NEXT();

L_BUILD_FUNC: PUSH(fn->chunk.consts[rd32(code + ip)]); ip += 4; NEXT();

L_CALL:
    /* 融合指令（SUPER_CALLG_*）把「取函数名 + 摆实参」在一条指令里做完，然后把 ip
     * 直接指到调用之后、跳到这里接手 —— 从 CALL 操作数之后开始的部分两边共用。 */
    g_vm.line = VM_LINE();       /* 参数个数报错要指到调用那一行，读操作数之前先取 */
    nargs = rd16(code + ip);
    ip += 2;
L_CALL_DISPATCH:
    {
    ImpV callee;
    ImpFunc *cf;
    callee = sp[-(int)nargs - 1];
    if (imp_v_is_ptr(callee) && imp_obj_type(callee) == IMP_OT_CLASS) {
        /* 类名直接当构造器：B(...) 等价于 new B(...)。
         * 不能摆栈再落到普通调用路径——那条路的返回值是 __init__ 的返回值，
         * 而构造表达式的值必须是实例本身。所以这里同步跑一遍 __init__，然后推实例。 */
        ImpV cls2 = callee;
        ImpV inst;
        ImpFunc *icf;
        ImpV *args = sp - (int)nargs;
        NEED(16);
        sp = args;
        sp[-1] = imp_v_nil();                       /* 类名那格先清空，别让 GC 误留 */
        inst = imp_inst_obj_new(cls2, collect_defaults(cls2));
        args[-1] = inst;                            /* 实例挂到结果格，保证它是 GC 根 */
        icf = find_method(cls2, "__init__", 8, 0);
        if (icf) {
            ImpV *argv = (ImpV *)malloc(sizeof(ImpV) * (size_t)(nargs + 1));
            if (argv) {
                argv[0] = inst;
                if (nargs) memcpy(argv + 1, args, sizeof(ImpV) * (size_t)nargs);
                g_vm.sp_top = sp;
                g_vm.frame_top = fr + fi + 1;
                imp_vm_call_value(imp_func_value(icf), argv, (int)nargs + 1);
                free(argv);
            }
        }
        sp = args;
        PUSH(inst);
        NEXT();
    }
    cf = imp_v_as_func(callee);
    if (g_stats_on) g_vm.stats.calls++;
    if (!cf) {
        set_err("调用了不可调用的值（%s）", imp_obj_type_name(callee));
        sp -= (int)nargs + 1;
        PUSH(imp_v_nil());
        NEXT();
    }
    if (cf->bi >= 0) {
        ImpV r;
        g_vm.sp_top = sp;
        g_vm.frame_top = fr + fi + 1;
        r = call_builtin(cf->bi, sp - nargs, (int)nargs);
        sp -= (int)nargs + 1;
        PUSH(r);
        /* 内建报错后当场停下，别把它当正常值继续算（try/catch 走 OP_THROW，不看 g_vm.err，抢不走）。
           另一条 CALL 路径早就有这道检查，这条一直没有 —— 走这条的调用点会把错误静默吞掉。 */
        if (g_vm.err[0]) goto vm_error;
    } else {
        ImpV *nb;
        if (!arity_ok(cf, (int)nargs, 0)) { arity_error(cf, (int)nargs, 0); goto vm_error; }
        nb = sp - nargs;            /* 形参原位当局部变量，一次拷贝都没有 */
        int j;
        if (fi + 2 >= VM_MAX_FRAMES) { vm_fail_recursion((int)fi); goto vm_error; }
        fr[fi].ip = ip;
        NEED(cf->nlocals - nargs + 8);
        for (j = nargs; j < cf->nlocals; j++) nb[j] = imp_v_nil();
        /* 缺的实参用函数自带的默认值补（常量池里的常量，不在这里求值） */
        if (nargs < (int)cf->arity && cf->ndefs) {
            int first = (int)cf->arity - (int)cf->ndefs;
            int k;
            if (first < (int)nargs) first = (int)nargs;
            for (k = first; k < (int)cf->arity; k++) {
                uint32_t ci = cf->defc[k - ((int)cf->arity - (int)cf->ndefs)];
                if (ci < cf->chunk.nconst) nb[k] = cf->chunk.consts[ci];
            }
        }
        sp = nb + cf->nlocals;
        fi++;
        fr[fi].fn = cf;
        fr[fi].ip = 0;
        fr[fi].base = nb;
        base = nb;
        fn = cf;
        code = cf->chunk.code;
        ip = 0;
        if (fi > g_vm.stats.max_depth) g_vm.stats.max_depth = fi;
    }
    NEXT();
}

L_TRY: {
    uint32_t off = rd32(code + ip);
    if (g_vm.ntry < 128) {
        g_vm.try_[g_vm.ntry].fi = fi;
        g_vm.try_[g_vm.ntry].ip = (uint32_t)((int64_t)ip + 4 + (int32_t)off);
        g_vm.try_[g_vm.ntry].base = base;
        g_vm.try_[g_vm.ntry].sp = sp;
        g_vm.ntry++;
    }
    ip += 4;
    NEXT();
}

L_END_TRY: if (g_vm.ntry > saved_ntry) g_vm.ntry--; ip += 0; NEXT();

L_THROW: {
    /* 抛出的行号：NEXT() 不刷新 g_vm.line（每指令多一次加载就是全局降速），
     * 走到这里必须自己取一次，否则未捕获异常会报 第0行 */
    g_vm.line = VM_LINE();
    ImpV exc = POP();
    if (g_vm.ntry > saved_ntry) {
        TryFrame *tf = &g_vm.try_[--g_vm.ntry];
        fi = tf->fi;
        fn = fr[fi].fn;
        code = fn->chunk.code;
        base = tf->base;
        sp = tf->sp;
        ip = tf->ip;
        PUSH(exc);
        NEXT();
    }
    {
        /* 未捕获：把异常说清楚（类型 + 消息 + 行号）。以前这里只有一句
         * 「未捕获的异常」，类型和消息全丢，接进宿主错误回调等于没信息 */
        const char *ename = "Exception";
        ImpV msg = imp_v_nil();
        int has_msg = 0;
        char nbuf[80];
        if (imp_v_is_ptr(exc) && imp_obj_type(exc) == IMP_OT_INST) {
            ImpInstO *io = (ImpInstO *)imp_v_as_ptr(exc);
            ImpV c = io->cls;
            if (imp_v_is_ptr(c) && imp_obj_type(c) == IMP_OT_CLASS) {
                ImpV cn = ((ImpClassO *)imp_v_as_ptr(c))->name;
                if (imp_v_is_ptr(cn) && imp_obj_type(cn) == IMP_OT_STR) {
                    size_t l = imp_str_bytes(cn);
                    if (l >= sizeof(nbuf)) l = sizeof(nbuf) - 1;
                    memcpy(nbuf, imp_str_data(cn), l);
                    nbuf[l] = 0;
                    ename = nbuf;
                }
                if (inst_field(exc, "msg", 3, &msg)) has_msg = 1;
            }
        } else if (imp_v_is_ptr(exc) && imp_obj_type(exc) == IMP_OT_STR) {
            ename = "RuntimeError";
            msg = exc;
            has_msg = 1;
        }
        if (has_msg)
            set_rt_error(g_vm.line, ename, "E1099",
                "异常一路抛到了最外层，没有任何 catch 接住它。",
                "在调用处加 try/catch，或把触发条件消掉（上面这行就是抛出点）。",
                "%s", imp_str_data(to_str(msg)));
        else
            set_rt_error(g_vm.line, ename, "E1099",
                "异常一路抛到了最外层，没有任何 catch 接住它。",
                "在调用处加 try/catch，或把触发条件消掉（上面这行就是抛出点）。",
                "（没有消息）");
    }
    goto vm_error;
}

L_INSTANCE_OF: {
    ImpV cls = POP();
    ImpV v = POP();
    int r = 0;
    if (imp_v_is_ptr(v) && imp_obj_type(v) == IMP_OT_INST &&
        imp_v_is_ptr(cls) && imp_obj_type(cls) == IMP_OT_CLASS) {
        ImpV c = ((ImpInstO *)imp_v_as_ptr(v))->cls;
        int guard = 0;
        while (imp_v_is_ptr(c) && imp_obj_type(c) == IMP_OT_CLASS && guard++ < 64) {
            if (c == cls) { r = 1; break; }
            c = ((ImpClassO *)imp_v_as_ptr(c))->parent;
        }
    }
    PUSH(imp_v_bool(r));
    NEXT();
}

L_RET: {
    ImpV r = POP();
    if (fi == fi_base) { result = r; sp = base; goto vm_done; }
    /* 回收被调函数的槽位时，连「函数本身那一格」一起丢：
     * 返回值正好落在函数原来占的位置上。少减这一格，表达式的左操作数就会被后来的
     * 调用结果顶掉 —— f(7) + f(1) 会算成 1，是这套 VM 最容易写错的一处 */
    sp = base - 1;
    fi--;
    fn = fr[fi].fn;
    ip = fr[fi].ip;
    base = fr[fi].base;
    code = fn->chunk.code;
    PUSH(r);
    NEXT();
}

L_HALT:
    if (fi == fi_base) goto vm_done;
    NEXT();

L_unknown:
    set_err("非法指令 %u", (unsigned)op);
    goto vm_error;

vm_error:
    /* 运行期错误（除零、越界、类型错……）原先直接收尾，try 帧形同虚设：
     * `try 10/0 catch e ...` 在 VM 上照崩，而 Python 后端能接住。
     * 既然这里还有本帧内建立的 try 帧，就把已格式化的原因当异常值送进 catch，
     * 继续执行；没有帧才按未捕获上报。 */
    if (g_vm.ntry > saved_ntry) {
        TryFrame *tf = &g_vm.try_[--g_vm.ntry];
        size_t el = strlen(g_vm.err);
        ImpV exc = imp_str_new(g_vm.err, el ? el : 1);
        g_vm.err[0] = 0;
        g_vm.err_reported = 1;
        fi = tf->fi;
        fn = fr[fi].fn;
        code = fn->chunk.code;
        base = tf->base;
        sp = tf->sp;
        ip = tf->ip;
        PUSH(exc);
        op = code[ip++];
        DISPATCH();
    }
    report_err(g_vm.err);
    g_vm.ntry = saved_ntry;
    g_vm.sp_top = saved_sp_top;
    g_vm.frame_top = saved_frame_top;
    imp_gc_set_range(g_vm.stack, saved_sp_top ? saved_sp_top : g_vm.stack);
    imp_gc_defer(0);
    imp_gc_pop_temps(1);
    return imp_v_nil();

vm_done:
    g_vm.ntry = saved_ntry;
    g_vm.sp_top = saved_sp_top;
    g_vm.frame_top = saved_frame_top;
    imp_gc_set_range(g_vm.stack, saved_sp_top ? saved_sp_top : g_vm.stack);
    imp_gc_defer(0);
    imp_gc_pop_temps(1);
    return result;

#undef PUSH
#undef POP
#undef TOP
#undef NEED
#undef DISPATCH
#undef NEXT
#undef BIN
}

ImpV imp_vm_run(ImpFunc *fn)
{
    /* 每次顶层运行都从「没退出」开始：同一个 VM 里连跑两段脚本，
     * 上一段的 exit(3) 不能把这一段也判成已退出 */
    g_vm.exit_flag = 0;
    g_vm.exit_code = 0;
    return vm_execute(fn, NULL, 0);
}

ImpV imp_vm_call_value(ImpV fnv, ImpV *args, int argc)
{
    ImpFunc *fan = imp_v_as_func(fnv);
    if (!fan) return imp_v_nil();
    if (fan->bi >= 0) return call_builtin(fan->bi, args, argc);
    if (!g_vm.stack) return imp_v_nil();
    /* 从栈底重新起一次执行（C 侧调用不会和 VM 正在跑的帧重叠） */
    return vm_execute(fan, args, argc);
}

/* ---------------- 生命周期 ---------------- */

/* 扩展包报错桥：pack 里不知道「第几行」，行号只能由这里补。
 * 输出格式与 set_rt_error 一字不差，工具链只认一种形状。 */
static void bi_pack_err_bridge(const char *exc, const char *code,
                               const char *why, const char *fix, const char *msg)
{
    if (g_vm.err[0]) return;
    g_vm.err_reported = 0;
    snprintf(g_vm.err, sizeof(g_vm.err),
             "运行错误: 第%d行: %s: %s [%s]\n"
             "  为什么： %s\n"
             "  修复： %s\n"
             "  文档： docs/errors.md#%s",
             g_vm.line, exc, msg, code, why, fix, code);
}

void imp_vm_init(void)
{
    int i;
#if defined(_WIN32)
    if (g_tls_impvm == TLS_OUT_OF_INDEXES) g_tls_impvm = TlsAlloc();
#endif
    if (g_vm.stack) return;
    g_vm.stack = (ImpV *)malloc(sizeof(ImpV) * VM_STACK_VALUES);
    g_vm.frames = (Frame *)calloc(VM_MAX_FRAMES, sizeof(Frame));
    memset(&g_vm.stats, 0, sizeof(g_vm.stats));
    g_vm.err[0] = 0;
    imp_func_register();
    g_globals = imp_dict_obj_new();
    imp_gc_add_root(&g_globals);
    for (i = 0; i < BI_COUNT; i++) {
        ImpFunc *f = imp_func_new(g_bi_names[i], 0);
        if (f) {
            f->bi = (int16_t)i;
            g_bi[i] = imp_func_value(f);
            imp_gc_add_root(&g_bi[i]);
        }
    }
    /* 扩展包：再造 46 个函数对象，bi 从 IMP_BI_PACK_BASE 起编号 */
    imp_bi_pack_set_err(bi_pack_err_bridge);
    imp_bi_pack_init();
    /* 内建异常类型。自举侧 C 后端只拿名字做字符串比较（rt_throw / g_err_type），
     * 所以 raise ValueError("x") / catch ValueError 一直能用；VM 里异常是类实例，
     * 少了这些类就是 NameError。统一挂在 Exception 下面，catch Exception 能兜底。
     * __exc__ 标记让 str(e) 打成「类型: 消息」，与 rt_err_obj 一致。 */
    {
        static const char *be[] = { "RuntimeError", "ValueError", "TypeError",
                                    "ImportError", "IndexError", "KeyError",
                                    "ZeroDivisionError", "AssertionError",
                                    "NameError", "AttributeError" };
        ImpV base = imp_class_obj_new(imp_str_new_cstr("Exception"), imp_v_nil());
        int k;
        imp_gc_push_temp(base);
        imp_class_set_member(base, "msg", 3, imp_str_new("", 0));
        imp_class_set_member(base, "__exc__", 7, imp_v_bool(1));
        ensure_init(base);
        imp_dict_obj_set(g_globals, "Exception", 9, base);
        for (k = 0; k < (int)(sizeof(be) / sizeof(be[0])); k++) {
            ImpV c = imp_class_obj_new(imp_str_new_cstr(be[k]), base);
            imp_gc_push_temp(c);
            imp_class_set_member(c, "msg", 3, imp_str_new("", 0));
            imp_class_set_member(c, "__exc__", 7, imp_v_bool(1));
            ensure_init(c);
            imp_dict_obj_set(g_globals, be[k], strlen(be[k]), c);
            imp_gc_pop_temps(1);
        }
        imp_gc_pop_temps(1);
    }
}

void imp_vm_shutdown(void)
{
    int i;
    for (i = 0; i < BI_COUNT; i++) imp_gc_remove_root(&g_bi[i]);
    if (g_globals) imp_gc_remove_root(&g_globals);
    g_globals = 0;
    free(g_vm.stack);
    g_vm.stack = NULL;
    free(g_vm.frames);
    g_vm.frames = NULL;
#if defined(_WIN32)
    if (g_tls_impvm != TLS_OUT_OF_INDEXES) { TlsFree(g_tls_impvm); g_tls_impvm = TLS_OUT_OF_INDEXES; }
#endif
}

/* ---------------- 线程支持：独立执行状态（2026-12-19） ----------------
 * 每个工作线程一份，与主线程的 g_main_vm 完全隔离。
 * 栈大小与主线程一致（1M 个 ImpV = 8 MB 虚拟地址，按需提交）。
 * g_globals / g_bi / 内建表是共享的 —— 那是语言语义：线程之间靠 mutex 保护共享数据。 */
void *imp_vm_thread_state_new(void)
{
    ImpVm *vm = (ImpVm *)calloc(1, sizeof(ImpVm));
    if (!vm) return NULL;
    vm->stack = (ImpV *)malloc(sizeof(ImpV) * VM_STACK_VALUES);
    vm->frames = (Frame *)calloc(VM_MAX_FRAMES, sizeof(Frame));
    if (!vm->stack || !vm->frames) {
        free(vm->stack);
        free(vm->frames);
        free(vm);
        return NULL;
    }
    vm->err[0] = 0;
    return vm;
}

void imp_vm_thread_state_bind(void *state)
{
#if defined(_WIN32)
    if (g_tls_impvm == TLS_OUT_OF_INDEXES) g_tls_impvm = TlsAlloc();
    TlsSetValue(g_tls_impvm, state);
#else
    (void)state;
#endif
}

void imp_vm_thread_state_free(void *state)
{
    ImpVm *vm = (ImpVm *)state;
    if (!vm) return;
    free(vm->stack);
    free(vm->frames);
    free(vm);
}

/* 给扩展包复用的 str / repr 口径：就是 print 用的那两个函数，
 * 不另复制一套 —— 否则浮点格式和容器引号会第二次漂移。 */
ImpV imp_vm_str_of(ImpV v)  { return to_str(v); }
ImpV imp_vm_repr_of(ImpV v) { return to_repr(v); }
