/* imp_ffi.c —— 原生 VM 的通用 FFI（见 imp_ffi.h 的口径说明）
 *
 * 设计原则，照抄自举侧的实测结论，不自己发明：
 *   1. 整数与浮点参数**不混用**。Windows x64 的第 i 个参数按位置决定走 RCX/RDX/R8/R9
 *      还是 XMM(i)，纯 C 没有"按掩码选寄存器"的手段，混用必须生成 trampoline。
 *      自举侧也是这个结论（rt_ffi_call 里直接抛 FFIError），两边口径必须一致，
 *      否则同一份源码在一边能跑、另一边报错。
 *   2. 返回值的位宽必须按名字分档。C 的 int 只写 EAX，按 64 位读会把 RAX 高位残留
 *      当结果（自举侧踩过：strlen("abc") 返回 0x7F62616000000003）。
 *   3. A → W：Windows 上名字以 A 结尾且同名的 W 版能解析到时，改用 W 版并把
 *      cstr 参数转成 UTF-16。不转换就会出现"中文路径打不开"。
 *   4. 白名单与自举侧同一份 .impor/ffi_allow.json；另外内置 sqlite3 三个名字。
 */

#include "imp_ffi.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>

#ifdef _WIN32
#  include <windows.h>
/* 内置 tcc 的 win32 头是精简版：这几个原型/常量要自己声明（imp_vm.c 同做法） */
#  ifndef CP_UTF8
#    define CP_UTF8 65001
#  endif
__declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned int cp, unsigned long flags,
                                                       const char *s, int n, wchar_t *out, int outn);
__declspec(dllimport) unsigned long __stdcall GetLastError(void);
#else
#  include <dlfcn.h>
#  include <wchar.h>
#endif

#define IMP_FFI_MAX_LIBS  32
#define IMP_FFI_MAX_BUFS  128
#define IMP_FFI_MAX_ARGS  6
#define IMP_FFI_MAX_ALLOW 64

/* ---------------- 白名单 ---------------- */

static char g_allow[IMP_FFI_MAX_ALLOW][64];
static int  g_allow_n = 0;
static int  g_allow_loaded = 0;

static const char *base_name(const char *path)
{
    const char *b = path ? path : "";
    const char *p = b;
    while (*p) {
        if (*p == '/' || *p == '\\') b = p + 1;
        p++;
    }
    return b;
}

static int ieq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static void allow_add(const char *name)
{
    int i;
    if (!name || !name[0] || g_allow_n >= IMP_FFI_MAX_ALLOW) return;
    if (strlen(name) >= sizeof(g_allow[0])) return;
    for (i = 0; i < g_allow_n; i++) if (ieq(g_allow[i], name)) return;
    strcpy(g_allow[g_allow_n], name);
    g_allow_n++;
}

/* 从一份 ffi_allow.json 里扫出所有 "...dll" / "...so" 的字符串字面量。
 * 不引入 JSON 解析器：这份文件的结构就一个 allow 数组，扫引号够了。 */
static void allow_scan_json(const char *text)
{
    const char *p = text;
    while (p && *p) {
        if (*p == '"') {
            const char *q = p + 1;
            char buf[64];
            size_t n = 0;
            while (*q && *q != '"' && n + 1 < sizeof(buf)) buf[n++] = *q++;
            buf[n] = '\0';
            if (n > 4) {
                const char *tail = buf + n - 4;
                if (ieq(tail, ".dll") || ieq(tail, ".so") ||
                    (n > 3 && ieq(buf + n - 3, ".so"))) allow_add(buf);
            }
            if (*q == '"') p = q + 1; else break;
        } else {
            p++;
        }
    }
}

static void allow_load(void)
{
    static const char *cands[] = {
        ".impor/ffi_allow.json",
        "../.impor/ffi_allow.json",
        "../../.impor/ffi_allow.json",
        "../../../.impor/ffi_allow.json",
        NULL
    };
    int i;
    char *buf = NULL;
    size_t got = 0;

    if (g_allow_loaded) return;
    g_allow_loaded = 1;

    /* 内置：std.db 是发行自带的数据层，不该让用户先写清单才能连数据库 */
    allow_add("winsqlite3.dll");
    allow_add("sqlite3.dll");
    allow_add("libsqlite3.so");

    buf = (char *)malloc(65536);
    if (!buf) return;
    for (i = 0; cands[i]; i++) {
        FILE *f = fopen(cands[i], "rb");
        if (!f) continue;
        got = fread(buf, 1, 65535, f);
        fclose(f);
        buf[got] = '\0';
        if (got > 0) { allow_scan_json(buf); break; }
    }
    free(buf);
}

int imp_ffi_allowed(const char *lib)
{
    const char *b;
    int i;
    if (!lib || !lib[0]) return 0;
    allow_load();
    b = base_name(lib);
    for (i = 0; i < g_allow_n; i++)
        if (ieq(g_allow[i], b) || ieq(g_allow[i], lib)) return 1;
    return 0;
}

/* ---------------- 库与符号 ---------------- */

typedef struct {
    void *h;
    char  base[64];
} ImpFfiLib;

static ImpFfiLib g_libs[IMP_FFI_MAX_LIBS];
static int g_lib_n = 0;

static void *lib_open(const char *path, char *err, int errlen)
{
    const char *b = base_name(path);
    int i;
    for (i = 0; i < g_lib_n; i++)
        if (ieq(g_libs[i].base, b)) return g_libs[i].h;
    if (g_lib_n >= IMP_FFI_MAX_LIBS) {
        snprintf(err, (size_t)errlen, "同时打开的库超过 %d 个", IMP_FFI_MAX_LIBS);
        return NULL;
    }
#ifdef _WIN32
    {
        HMODULE h = LoadLibraryA(path);
        if (!h) h = LoadLibraryA(b);          /* 裸名交给系统搜索路径 */
        if (!h) {
            snprintf(err, (size_t)errlen,
                     "LoadLibrary(\"%s\") 失败，Windows 错误码 %lu", path, (unsigned long)GetLastError());
            return NULL;
        }
        g_libs[g_lib_n].h = (void *)h;
        strncpy(g_libs[g_lib_n].base, b, sizeof(g_libs[0].base) - 1);
        g_libs[g_lib_n].base[sizeof(g_libs[0].base) - 1] = '\0';
        g_lib_n++;
        return (void *)h;
    }
#else
    {
        void *h = dlopen(path, RTLD_NOW);
        if (!h) h = dlopen(b, RTLD_NOW);
        if (!h) {
            snprintf(err, (size_t)errlen, "dlopen(\"%s\") 失败：%s", path, dlerror());
            return NULL;
        }
        g_libs[g_lib_n].h = h;
        strncpy(g_libs[g_lib_n].base, b, sizeof(g_libs[0].base) - 1);
        g_libs[g_lib_n].base[sizeof(g_libs[0].base) - 1] = '\0';
        g_lib_n++;
        return h;
    }
#endif
}

/* 解析符号；*wide 置 1 表示用上了 W 版（cstr 参数要转 UTF-16）。 */
static void *sym_resolve(void *h, const char *fn, int *wide)
{
    size_t len = strlen(fn);
    if (wide) *wide = 0;
#ifdef _WIN32
    if (len >= 2 && len < 120 && fn[len - 1] == 'A') {
        char wname[128];
        void *q;
        memcpy(wname, fn, len - 1);
        wname[len - 1] = 'W';
        wname[len] = '\0';
        q = (void *)GetProcAddress((HMODULE)h, wname);
        if (q) { if (wide) *wide = 1; return q; }
    }
    {
        void *p = (void *)GetProcAddress((HMODULE)h, fn);
        if (p && wide && len >= 2 && fn[len - 1] == 'W') *wide = 1;
        return p;
    }
#else
    (void)wide;
    return dlsym(h, fn);
#endif
}

/* ---------------- 受控缓冲区 ---------------- */

typedef struct {
    void  *p;
    size_t n;
} ImpFfiBuf;

static ImpFfiBuf g_buf[IMP_FFI_MAX_BUFS];
static int g_buf_n = 0;

int64_t imp_ffi_alloc(int64_t bytes)
{
    void *p;
    if (bytes <= 0) bytes = 8;
    if (g_buf_n >= IMP_FFI_MAX_BUFS) return 0;
    p = calloc(1, (size_t)bytes);
    if (!p) return 0;
    g_buf[g_buf_n].p = p;
    g_buf[g_buf_n].n = (size_t)bytes;
    g_buf_n++;
    return (int64_t)(intptr_t)p;
}

int64_t imp_ffi_alloc_str(const char *s)
{
    size_t n = s ? strlen(s) : 0;
    char *p;
    if (g_buf_n >= IMP_FFI_MAX_BUFS) return 0;
    p = (char *)calloc(1, n + 1);
    if (!p) return 0;
    if (n) memcpy(p, s, n);
    p[n] = '\0';
    g_buf[g_buf_n].p = p;
    g_buf[g_buf_n].n = n + 1;
    g_buf_n++;
    return (int64_t)(intptr_t)p;
}

static ImpFfiBuf *buf_find(int64_t addr)
{
    int i;
    void *p = (void *)(intptr_t)addr;
    if (!p) return NULL;
    for (i = g_buf_n - 1; i >= 0; i--)
        if (g_buf[i].p == p) return &g_buf[i];
    return NULL;
}

int imp_ffi_buffer_size(int64_t addr, int64_t *out)
{
    ImpFfiBuf *b = buf_find(addr);
    if (!b) return 0;
    if (out) *out = (int64_t)b->n;
    return 1;
}

int imp_ffi_read(int64_t addr, int64_t off, void *dst, int64_t n)
{
    ImpFfiBuf *b = buf_find(addr);
    if (!b || off < 0 || n < 0) return 0;
    if ((size_t)off + (size_t)n > b->n) return 0;
    memcpy(dst, (char *)b->p + (size_t)off, (size_t)n);
    return 1;
}

int imp_ffi_write(int64_t addr, int64_t off, const void *src, int64_t n)
{
    ImpFfiBuf *b = buf_find(addr);
    if (!b || off < 0 || n < 0) return 0;
    if ((size_t)off + (size_t)n > b->n) return 0;
    memcpy((char *)b->p + (size_t)off, src, (size_t)n);
    return 1;
}

int imp_ffi_count(void) { return g_buf_n; }

/* 释放一块受控缓冲区。表是线性表、顺序无关（查找按地址），
 * 所以直接用最后一项补位，O(1)。未登记返回 0，不当成功糊过去。 */
int imp_ffi_free(int64_t addr)
{
    ImpFfiBuf *b = buf_find(addr);
    if (!b) return 0;
    free(b->p);
    *b = g_buf[--g_buf_n];
    memset(&g_buf[g_buf_n], 0, sizeof(g_buf[0]));
    return 1;
}

/* 全释放：长跑场景（服务端每个请求开一块）必须能回收，否则 128 块用完就再也申请不到。
 * 返回释放的块数。 */
int imp_ffi_reset(void)
{
    int i, n = g_buf_n;
    for (i = 0; i < g_buf_n; i++) free(g_buf[i].p);
    memset(g_buf, 0, sizeof(g_buf));
    g_buf_n = 0;
    return n;
}

/* 打开库（std/image、std/socket、std/ipc 都是这条线：先 configure(path)，之后一路传路径当句柄）。
 * 返回 1 = 已加载，0 = 不在白名单，-1 = 加载失败（err 带系统原因）。
 * 句柄就是路径字符串本身 —— 自举侧 rt_ffi_open 就是这么做的，两边因此能共用同一份 std 源码。 */
int imp_ffi_open(const char *path, char *err, int errlen)
{
    if (!path || !path[0]) {
        if (err) snprintf(err, (size_t)errlen, "ffi_open 需要非空路径");
        return -1;
    }
    if (!imp_ffi_allowed(path)) return 0;
    if (err && errlen > 0) err[0] = '\0';
    return lib_open(path, err, errlen) ? 1 : -1;
}

int imp_ffi_mem_get8(int64_t addr, int *out)
{
    if (!addr) return 0;
    if (out) *out = (int)(*(const unsigned char *)(intptr_t)addr);
    return 1;
}

int imp_ffi_mem_put8(int64_t addr, int v)
{
    if (!addr) return 0;
    *(unsigned char *)(intptr_t)addr = (unsigned char)(v & 0xFF);
    return 1;
}

const char *imp_ffi_str_at(int64_t addr)
{
    const char *p;
    if (!addr) return "";
    p = (const char *)(intptr_t)addr;
    return p ? p : "";
}

/* ---------------- 类型名 ---------------- */

int imp_ffi_arg_kind(const char *t)
{
    if (!t) return 0;
    if (!strcmp(t, "int") || !strcmp(t, "i32") || !strcmp(t, "int32") ||
        !strcmp(t, "i64") || !strcmp(t, "int64") ||
        !strcmp(t, "bool") || !strcmp(t, "bool32") ||
        !strcmp(t, "addr") || !strcmp(t, "address") || !strcmp(t, "uintptr") ||
        !strcmp(t, "ptr") || !strcmp(t, "pointer") || !strcmp(t, "void*"))
        return IMP_FFI_ARG_INT;
    if (!strcmp(t, "cstr") || !strcmp(t, "str") || !strcmp(t, "string"))
        return IMP_FFI_ARG_CSTR;
    if (!strcmp(t, "float") || !strcmp(t, "double") || !strcmp(t, "f64"))
        return IMP_FFI_ARG_DOUBLE;
    return 0;
}

int imp_ffi_ret_kind(const char *t)
{
    if (!t || !t[0]) return IMP_FFI_RET_INT;
    if (!strcmp(t, "void") || !strcmp(t, "none") || !strcmp(t, "null")) return IMP_FFI_RET_VOID;
    if (!strcmp(t, "bool")) return IMP_FFI_RET_BOOL;
    if (!strcmp(t, "cstr") || !strcmp(t, "str") || !strcmp(t, "string")) return IMP_FFI_RET_CSTR;
    if (!strcmp(t, "float") || !strcmp(t, "double") || !strcmp(t, "f64")) return IMP_FFI_RET_DOUBLE;
    if (!strcmp(t, "int64") || !strcmp(t, "i64") || !strcmp(t, "long") ||
        !strcmp(t, "ptr") || !strcmp(t, "pointer") || !strcmp(t, "void*") ||
        !strcmp(t, "addr") || !strcmp(t, "address") || !strcmp(t, "uintptr"))
        return IMP_FFI_RET_I64;
    return IMP_FFI_RET_INT;
}

/* ---------------- 调用 ---------------- */

/* 整数原型的 6 档；返回值由外面用宏展开分档（与自举侧 RT_FFI_CALL_N 同一思路） */
typedef int64_t (*ImpFnI)(int64_t, int64_t, int64_t, int64_t, int64_t, int64_t);
typedef double  (*ImpFnD)(double, double, double, double, double, double);

#define IMP_FFI_INVOKE_I(RETT, DST)                                        \
    do {                                                                   \
        ImpFnI f = (ImpFnI)fnp;                                            \
        switch (argc) {                                                    \
        case 0: DST = (RETT)((int64_t (*)(void))f)(); break;               \
        case 1: DST = (RETT)((int64_t (*)(int64_t))f)(a[0]); break;        \
        case 2: DST = (RETT)((int64_t (*)(int64_t, int64_t))f)(a[0], a[1]); break; \
        case 3: DST = (RETT)((int64_t (*)(int64_t, int64_t, int64_t))f)(a[0], a[1], a[2]); break; \
        case 4: DST = (RETT)((int64_t (*)(int64_t, int64_t, int64_t, int64_t))f)(a[0], a[1], a[2], a[3]); break; \
        case 5: DST = (RETT)((int64_t (*)(int64_t, int64_t, int64_t, int64_t, int64_t))f)(a[0], a[1], a[2], a[3], a[4]); break; \
        default: DST = (RETT)(f)(a[0], a[1], a[2], a[3], a[4], a[5]); break; \
        }                                                                  \
    } while (0)

#define IMP_FFI_INVOKE_D(RETT, DST)                                        \
    do {                                                                   \
        ImpFnD f = (ImpFnD)fnp;                                            \
        switch (argc) {                                                    \
        case 0: DST = (RETT)((double (*)(void))f)(); break;                \
        case 1: DST = (RETT)((double (*)(double))f)(d[0]); break;          \
        case 2: DST = (RETT)((double (*)(double, double))f)(d[0], d[1]); break; \
        case 3: DST = (RETT)((double (*)(double, double, double))f)(d[0], d[1], d[2]); break; \
        case 4: DST = (RETT)((double (*)(double, double, double, double))f)(d[0], d[1], d[2], d[3]); break; \
        case 5: DST = (RETT)((double (*)(double, double, double, double, double))f)(d[0], d[1], d[2], d[3], d[4]); break; \
        default: DST = (RETT)(f)(d[0], d[1], d[2], d[3], d[4], d[5]); break; \
        }                                                                  \
    } while (0)

int imp_ffi_call(const char *lib, const char *fn,
                 const ImpFfiArg *args, int argc, int ret_kind,
                 int64_t *ri, double *rd, const char **rs,
                 char *err, int errlen)
{
    void *h, *fnp;
    int wide = 0;
    int i, nint = 0, nflt = 0;
    int64_t a[IMP_FFI_MAX_ARGS];
    double  d[IMP_FFI_MAX_ARGS];
    int kinds[IMP_FFI_MAX_ARGS];
#ifdef _WIN32
    wchar_t *wbuf[IMP_FFI_MAX_ARGS];
#endif

    if (!lib || !lib[0]) { snprintf(err, (size_t)errlen, "ffi_call 没给库名"); return 0; }
    if (!fn || !fn[0])   { snprintf(err, (size_t)errlen, "ffi_call 没给函数名"); return 0; }
    if (argc < 0) argc = 0;
    if (argc > IMP_FFI_MAX_ARGS) {
        snprintf(err, (size_t)errlen, "动态 ffi_call 最多 %d 个参数，这里给了 %d", IMP_FFI_MAX_ARGS, argc);
        return 0;
    }
    if (!imp_ffi_allowed(lib)) {
        snprintf(err, (size_t)errlen,
                 "%s 不在 FFI 白名单里（.impor/ffi_allow.json 的 allow 数组，按文件名匹配）",
                 base_name(lib));
        return 0;
    }
    h = lib_open(lib, err, errlen);
    if (!h) return 0;
    fnp = sym_resolve(h, fn, &wide);
    if (!fnp) {
        snprintf(err, (size_t)errlen, "%s 里没有导出 %s", base_name(lib), fn);
        return 0;
    }

    for (i = 0; i < argc; i++) {
        kinds[i] = args[i].kind;
        if (kinds[i] == IMP_FFI_ARG_DOUBLE) nflt++;
        else nint++;
    }
    if (nflt && nint) {
        snprintf(err, (size_t)errlen,
                 "整数与浮点参数混用的动态签名不支持（x64 下第 i 个参数走哪个寄存器由类型决定）；"
                 "把浮点参数改成整数位模式传，或直接用自举编译器生成强类型包装");
        return 0;
    }

    if (nflt) {
        for (i = 0; i < argc; i++) d[i] = args[i].d;
        if (ret_kind == IMP_FFI_RET_DOUBLE) {
            double r = 0.0;
            IMP_FFI_INVOKE_D(double, r);
            if (rd) *rd = r;
            return 1;
        }
        {
            int64_t r = 0;
            IMP_FFI_INVOKE_D(double, r);
            if (ri) *ri = r;
            return 1;
        }
    }

    /* 纯整数 / cstr 参数 */
#ifdef _WIN32
    for (i = 0; i < IMP_FFI_MAX_ARGS; i++) wbuf[i] = 0;
#endif
    for (i = 0; i < IMP_FFI_MAX_ARGS; i++) a[i] = 0;
    for (i = 0; i < argc; i++) {
        if (kinds[i] == IMP_FFI_ARG_CSTR) {
#ifdef _WIN32
            if (wide) {
                const char *s8 = args[i].s ? args[i].s : "";
                int wl = MultiByteToWideChar(CP_UTF8, 0, s8, -1, NULL, 0);
                wchar_t *w = (wchar_t *)malloc(sizeof(wchar_t) * (size_t)(wl > 0 ? wl : 1));
                if (!w) { snprintf(err, (size_t)errlen, "内存不足（UTF-16 参数转换）"); return 0; }
                if (wl > 0) MultiByteToWideChar(CP_UTF8, 0, s8, -1, w, wl);
                else w[0] = 0;
                wbuf[i] = w;
                a[i] = (int64_t)(intptr_t)w;
                continue;
            }
#endif
            a[i] = (int64_t)(intptr_t)(args[i].s ? args[i].s : "");
        } else {
            a[i] = args[i].i;
        }
    }

    if (ret_kind == IMP_FFI_RET_DOUBLE) {
        double r = 0.0;
        IMP_FFI_INVOKE_I(double, r);
#ifdef _WIN32
        for (i = 0; i < IMP_FFI_MAX_ARGS; i++) if (wbuf[i]) free(wbuf[i]);
#endif
        if (rd) *rd = r;
        return 1;
    }
    if (ret_kind == IMP_FFI_RET_I64) {
        int64_t r = 0;
        IMP_FFI_INVOKE_I(int64_t, r);
#ifdef _WIN32
        for (i = 0; i < IMP_FFI_MAX_ARGS; i++) if (wbuf[i]) free(wbuf[i]);
#endif
        if (ri) *ri = r;
        return 1;
    }
    if (ret_kind == IMP_FFI_RET_VOID) {
        int r = 0;
        IMP_FFI_INVOKE_I(int, r);
#ifdef _WIN32
        for (i = 0; i < IMP_FFI_MAX_ARGS; i++) if (wbuf[i]) free(wbuf[i]);
#endif
        if (ri) *ri = 0;
        return 1;
    }
    if (ret_kind == IMP_FFI_RET_CSTR) {
        /* 返回值是指针：必须按 64 位原型读回来。
         * 以前这里先用 int 原型调用、再把 int 强转成指针 —— RAX 的高 32 位被
         * 截掉，返回的 cstr 就成了高位为 0 的坏地址：有时候恰好还能读（堆地址
         * 低 32 位可比），有时候直接 0xC0000005。zlibVersion() 就是当场崩的。 */
        const char *r = 0;
        IMP_FFI_INVOKE_I(const char *, r);
#ifdef _WIN32
        for (i = 0; i < IMP_FFI_MAX_ARGS; i++) if (wbuf[i]) free(wbuf[i]);
#endif
        if (rs) *rs = r ? r : "";
        return 1;
    }
    {
        /* C 的 int：必须按 int 原型读，否则 RAX 高位残留会混进结果 */
        int r = 0;
        IMP_FFI_INVOKE_I(int, r);
#ifdef _WIN32
        for (i = 0; i < IMP_FFI_MAX_ARGS; i++) if (wbuf[i]) free(wbuf[i]);
#endif
        if (ri) *ri = (int64_t)r;
        return 1;
    }
}
