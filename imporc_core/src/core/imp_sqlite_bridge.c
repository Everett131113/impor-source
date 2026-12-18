/* imp_sqlite_bridge.c —— 原生 VM 调 sqlite3 的一层窄桥（Windows / winsqlite3.dll）
 *
 * 出发点：std/db.impor 是 Impor 生态里第一个"必须和 C 世界说话"的模块。
 * 自举侧（生成 C）走 runtime 的通用 ffi_call；原生 VM 没有 FFI 层，于是
 * `db.Db(":memory:")` 在 VM 上第一行就 E1008 ffi_alloc —— 计分表最后一条缺口。
 *
 * 这里不实现通用 FFI，只实现 std/db 真正用到的那一小撮 sqlite3_*：
 *   名字白名单（见 k_allowed），参数上限 5 个，x64 Windows 一种调用约定，
 *   整数与指针同宽所以全按 int64 传；double 只做返回值（sqlite3_column_double）。
 *
 * 安全口径：白名单是编译期常量，运行时不能扩；不认识的名字报错而不是猜。
 */

#include "imp_sqlite_bridge.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#ifdef _WIN32
__declspec(dllimport) void *__stdcall LoadLibraryA(const char *name);
__declspec(dllimport) void *__stdcall GetProcAddress(void *mod, const char *name);
#endif

#define IMP_BR_SLOTS 128

static void *g_slot[IMP_BR_SLOTS + 1];
static void *g_lib = 0;
static int  g_lib_tried = 0;

/* 白名单：std/db 用到的 14 个，外加几个常用只读/绑定函数。
 * 加函数要同时确认参数布局，不许"反正名字对就调"。 */
static const char *const k_allowed[] = {
    "sqlite3_open",
    "sqlite3_open_v2",
    "sqlite3_close",
    "sqlite3_exec",
    "sqlite3_changes",
    "sqlite3_total_changes",
    "sqlite3_errmsg",
    "sqlite3_prepare_v2",
    "sqlite3_step",
    "sqlite3_finalize",
    "sqlite3_reset",
    "sqlite3_column_count",
    "sqlite3_column_name",
    "sqlite3_column_type",
    "sqlite3_column_int",
    "sqlite3_column_int64",
    "sqlite3_column_double",
    "sqlite3_column_text",
    "sqlite3_column_bytes",
    "sqlite3_last_insert_rowid",
    "sqlite3_bind_int",
    "sqlite3_bind_int64",
    "sqlite3_bind_text",
    "sqlite3_bind_null",
    0
};

int imp_bridge_ready(void)
{
    if (!g_lib_tried) {
        g_lib_tried = 1;
#ifdef _WIN32
        /* Windows 10 起系统自带 winsqlite3.dll；找不到再试独立版 sqlite3.dll */
        g_lib = LoadLibraryA("winsqlite3.dll");
        if (!g_lib) g_lib = LoadLibraryA("sqlite3.dll");
#endif
    }
    return g_lib != 0;
}

long long imp_bridge_alloc(long long bytes)
{
    long long i;
    if (bytes < 8) bytes = 8;
    for (i = 1; i <= IMP_BR_SLOTS; i++) {
        if (!g_slot[i]) {
            g_slot[i] = calloc(1, (size_t)bytes);
            if (!g_slot[i]) return 0;
            return i;
        }
    }
    return 0;
}

int imp_bridge_read_i64(long long slot, long long *out)
{
    if (slot < 1 || slot > IMP_BR_SLOTS || !g_slot[slot]) return 0;
    memcpy(out, g_slot[slot], 8);
    return 1;
}

/* 槽号 → 真地址；不认识的整数当原始地址用（sqlite 句柄就是这样传回来的）。 */
static void *resolve_addr(long long v)
{
    if (v > 0 && v <= IMP_BR_SLOTS && g_slot[v]) return g_slot[v];
    return (void *)(intptr_t)v;
}

/* x64 Windows：整数/指针全走同一个寄存器序列，所以一种签名够用。
 * 返回 double 的函数必须用 double 返回类型调，否则读到的 RAX 是垃圾。 */
typedef int64_t (*ImpFn5)(int64_t, int64_t, int64_t, int64_t, int64_t);
typedef double  (*ImpFn5d)(int64_t, int64_t, int64_t, int64_t, int64_t);

int imp_bridge_call(const char *fn, ImpBrArg *args, int argc, int ret_kind,
                    int64_t *ri, double *rd, const char **rs,
                    char *err, int errlen)
{
    int i, allowed = 0;
    int64_t a[5] = { 0, 0, 0, 0, 0 };
    void *p;

    if (!fn || !fn[0]) { snprintf(err, (size_t)errlen, "ffi_call 少了函数名"); return 0; }
    for (i = 0; k_allowed[i]; i++) {
        if (strcmp(k_allowed[i], fn) == 0) { allowed = 1; break; }
    }
    if (!allowed) {
        snprintf(err, (size_t)errlen,
                 "%s 不在窄桥白名单里（只支持 sqlite3_*，共 %d 个）", fn, (int)(sizeof(k_allowed) / sizeof(k_allowed[0])) - 1);
        return 0;
    }
    if (!imp_bridge_ready()) {
        snprintf(err, (size_t)errlen, "加载 winsqlite3.dll 失败：系统里没有这个库");
        return 0;
    }
    p = GetProcAddress(g_lib, fn);
    if (!p) {
        snprintf(err, (size_t)errlen, "winsqlite3.dll 里没有导出 %s（版本太老？）", fn);
        return 0;
    }
    if (argc > 5) argc = 5;
    for (i = 0; i < argc; i++) {
        if (args[i].kind == 1) {
            a[i] = (int64_t)(intptr_t)args[i].s;
        } else if (args[i].kind == 2) {
            double d = args[i].d;
            memcpy(&a[i], &d, 8);
        } else {
            a[i] = (int64_t)(intptr_t)resolve_addr(args[i].i);
        }
    }

    if (ret_kind == IMP_BR_DOUBLE) {
        ImpFn5d f = (ImpFn5d)p;
        *rd = f(a[0], a[1], a[2], a[3], a[4]);
        return 1;
    }
    {
        ImpFn5 f = (ImpFn5)p;
        int64_t r = f(a[0], a[1], a[2], a[3], a[4]);
        if (ret_kind == IMP_BR_INT) {
            *ri = (int64_t)(int32_t)(int)r;      /* int 返回：低 32 位符号扩展 */
        } else if (ret_kind == IMP_BR_I64) {
            *ri = r;
        } else {
            *rs = (const char *)(intptr_t)r;     /* cstr：指针交给调用方立即复制 */
        }
        return 1;
    }
}
