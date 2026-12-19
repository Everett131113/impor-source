/* imp_bi_pack.c —— VM 内建扩展包：文件 / 字符串 / 数组 / 随机 / 时间
 *
 * 口径来源：impor/c_runtime.c 里同名 rt_* 的实现（自举侧是权威），逐条对齐。
 * 对不齐的地方在下面函数头注释里写明，并记进 docs/后端一致表。
 *
 * 三条硬规矩：
 *   1. 不猜。参数不对就报干净的错（exc + 错误码 + 为什么 + 修复），不返回 nil 混过去。
 *   2. 不在 C 局部变量里挂对象却不保根。进来先 imp_gc_defer_save，出去原样恢复。
 *   3. 不吵。主表 g_bi_names 一行不动，全部走 id 偏移分流。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <time.h>
#include <math.h>

#include "imp_bi_pack.h"
#include "imp_obj.h"
#include "imp_gc.h"
#include "imp_code.h"
#include "imp_int.h"
#include "imp_unicode.h"
#include "imp_time.h"

#if defined(_WIN32)
#include <windows.h>
/* tcc 的 windows.h 在某些 _WIN32_WINNT 组合下不声明这两个（它们其实是
 * kernel32 的 ANSI/Unicode 转换入口）。这里补声明，免得隐式声明把
 * 指针参数按 int 传 —— 那正是上一轮 ffi cstr 截断的同一类坑。 */
__declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned int cp, unsigned long flags,
                                                        const char *s, int cb, wchar_t *out, int cch);
__declspec(dllimport) int __stdcall WideCharToMultiByte(unsigned int cp, unsigned long flags,
                                                        const wchar_t *s, int cch, char *out, int cb,
                                                        const char *def, int *used);
#endif

/* ---------------- 名字表 ---------------- */

static const char *const g_pk_names[] = {
    /* 文件 9 */
    "exedir", "filecat", "filelines", "filelist", "filemkdir", "filemv",
    "filereadb", "filewriteb", "filewritebytes",
    /* 字符串 10 */
    "strcount", "strend", "strfind", "strftime", "strjoin",
    "strlines", "strpad", "strreplace", "strsplit", "strstart",
    /* 数组 10 */
    "arrappend", "arrcount", "arrdup", "arrfill", "arrfind",
    "arrinsert", "arrpop", "arrremove", "arrrev", "arrsort",
    /* 随机 11 */
    "choice", "choices", "gauss", "randi", "randint",
    "random", "randrange", "randstr", "sample", "seed", "shuffle",
    /* 时间 7 */
    "clock", "cpu_count", "ctime", "monotonic", "now", "sleep", "time",
    /* 数值 / 数学 42 */
    "fabs", "fmod", "trunc", "copysign", "degrees", "radians",
    "gcd", "lcm", "factorial", "comb", "perm", "isqrt",
    "prod", "fsum", "dist", "isclose", "isfinite", "isinf", "isnan",
    "sign", "clamp", "lerp", "distance",
    "modf", "frexp", "nextafter", "remainder", "ulp", "ldexp",
    "log1p", "expm1", "sinh", "cosh", "tanh", "asinh", "acosh", "atanh",
    "sum_arr", "max_arr", "min_arr", "max_index", "min_index",
    /* 字符串 / 序列 14 */
    "lower", "upper", "trim", "pad_left", "pad_right",
    "split", "split_lines", "count_sub", "list_has",
    "any", "all", "enumerate", "take", "drop",
    /* 排序 / 查找 / 摘要 4 */
    "sorted", "sorted_desc", "index_of", "hash",
    /* 输出段缓冲 7（5.19：自举编译器 bootstrap/imporc.impor 一进来就要，缺了直接 NameError） */
    "sbadd", "sblen", "sbtrunc", "sbcut", "sbins", "sbtext", "sbset",
    /* 进程 1（5.19：imporc build/run 的收尾三调用都靠它） */
    "system"
};

#define PK_COUNT ((int)(sizeof(g_pk_names) / sizeof(g_pk_names[0])))

static ImpV  g_pk_val[PK_COUNT];
static int   g_pk_ready;
static ImpBiPackErr g_pk_err;

/* ---------------- 报错 ---------------- */

static void pk_err(const char *exc, const char *code, const char *why,
                   const char *fix, const char *fmt, ...)
{
    char msg[240];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (g_pk_err) g_pk_err(exc, code, why, fix, msg);
}

#define PK_TYPE_ERR(why, fix, ...) pk_err("TypeError", "E1002", why, fix, __VA_ARGS__)
#define PK_VAL_ERR(why, fix, ...)  pk_err("ValueError", "E1005", why, fix, __VA_ARGS__)

/* ---------------- 取值辅助 ---------------- */

static int pk_is_str(ImpV v)  { return imp_v_is_ptr(v) && imp_obj_type(v) == IMP_OT_STR; }
static int pk_is_list(ImpV v) { return imp_v_is_ptr(v) && imp_obj_type(v) == IMP_OT_LIST; }

/* 取整数（int / double / bool 都收，与自举 rt_int 一致：bool 取 0/1） */
static long long pk_i64(ImpV v, const char *who)
{
    if (imp_v_is_int(v) || imp_v_is_double(v) || imp_v_is_bool(v))
        return (long long)imp_v_as_double(v);
    PK_TYPE_ERR("这个参数要整数。", "传整数，例如 0 / 10。", "%s() 的第 N 个参数不是整数", who);
    return 0;
}

static const char *pk_str(ImpV v, size_t *len, const char *who)
{
    if (!pk_is_str(v)) {
        PK_TYPE_ERR("这个参数要字符串。", "用引号写成字符串，或先 str(...)。", "%s() 拿到的是 %s，不是字符串", who, imp_obj_type_name(v));
        if (len) *len = 0;
        return "";
    }
    if (len) *len = imp_str_bytes(v);
    return imp_str_data(v);
}

/* ---------------- 文件 ---------------- */

#if defined(_WIN32)
static FILE *pk_fopen(const char *path, const char *mode)
{
    wchar_t wp[1024], wm[16];
    if (MultiByteToWideChar(65001, 0, path, -1, wp, 1024) <= 0) return NULL;
    if (MultiByteToWideChar(65001, 0, mode, -1, wm, 16) <= 0) return NULL;
    return _wfopen(wp, wm);
}
#else
static FILE *pk_fopen(const char *path, const char *mode) { return fopen(path, mode); }
#endif

/* 整文件读成字符串。失败返回 0，调用方决定报不报错。 */
static ImpV pk_slurp(const char *path, int *ok)
{
    /* "rt" 而不是 "rb"：自举侧 rt_filecat/rt_fileread 都用文本模式（Windows CRT 把 CRLF 归一到 LF）。* 用二进制读，filecat("a","b") 的结果会比自举多出 \r，print 出来就差一个空行。 */
    FILE *fp = pk_fopen(path, "rt");
    char *buf = NULL;
    size_t cap = 0, len = 0, n;
    ImpV out;
    *ok = 0;
    if (!fp) return imp_v_nil();
    for (;;) {
        if (len + 65536 + 1 > cap) {
            size_t nc = cap ? cap * 2 : 131072;
            char *nb;
            while (nc < len + 65536 + 1) nc *= 2;
            nb = (char *)realloc(buf, nc);
            if (!nb) { free(buf); fclose(fp); return imp_v_nil(); }
            buf = nb;
            cap = nc;
        }
        n = fread(buf + len, 1, 65536, fp);
        len += n;
        if (n < 65536) break;
    }
    fclose(fp);
    out = imp_str_new(buf ? buf : "", len);
    free(buf);
    *ok = 1;
    return out;
}

/* exedir()：可执行文件所在目录（不带结尾分隔符）。与 rt_exedir 同口径。 */
static ImpV pk_exedir(ImpV *a, int n)
{
    (void)a; (void)n;
#if defined(_WIN32)
    {
        wchar_t wbuf[1024];
        char buf[4096];
        int wl, i, cut = -1;
        wl = GetModuleFileNameW(NULL, wbuf, 1024);
        if (wl <= 0) return imp_str_new("", 0);
        for (i = wl - 1; i >= 0; i--) {
            if (wbuf[i] == L'\\' || wbuf[i] == L'/') { cut = i; break; }
        }
        if (cut < 0) return imp_str_new("", 0);
        /* 注意：cut 是「宽字符」个数，不能当字节数用。
         * 路径里有中文时宽字符数比 UTF-8 字节数少，拿 cut 当长度会截掉尾巴
         * （实测把 imporc_core\build 截成了 imporc_）。以转换返回值为准。 */
        wl = WideCharToMultiByte(65001, 0, wbuf, cut, buf, (int)sizeof(buf), NULL, NULL);
        if (wl <= 0) return imp_str_new("", 0);
        return imp_str_new(buf, (size_t)wl);
    }
#else
    {
        char buf[4096];
        ssize_t k;
        size_t i;
        if (readlink("/proc/self/exe", buf, sizeof(buf) - 1) <= 0) return imp_str_new("", 0);
        k = (ssize_t)strlen(buf);
        for (i = (size_t)k; i > 0; i--) if (buf[i - 1] == '/') { k = (ssize_t)(i - 1); break; }
        return imp_str_new(buf, (size_t)k);
    }
#endif
}

/* filecat(f1, f2)：两个文件内容直接拼接（都按二进制读，与自举一致） */
static ImpV pk_filecat(ImpV *a, int n)
{
    size_t l1, l2;
    const char *p1, *p2;
    int ok1 = 0, ok2 = 0;
    ImpV s1, s2, out;
    char *buf;
    if (n < 2) {
        PK_TYPE_ERR("filecat 要两个路径。", "filecat(\"a.txt\", \"b.txt\")", "filecat 只收到 %d 个参数", n);
        return imp_v_nil();
    }
    p1 = pk_str(a[0], &l1, "filecat");
    p2 = pk_str(a[1], &l2, "filecat");
    if (!g_pk_err) return imp_v_nil();
    s1 = pk_slurp(p1, &ok1);
    if (!ok1) {
        PK_VAL_ERR("文件打不开。", "先确认路径存在、且不是目录。", "filecat: 打不开 %s", p1);
        return imp_v_nil();
    }
    s2 = pk_slurp(p2, &ok2);
    if (!ok2) {
        PK_VAL_ERR("文件打不开。", "先确认路径存在、且不是目录。", "filecat: 打不开 %s", p2);
        return imp_v_nil();
    }
    l1 = imp_str_bytes(s1);
    l2 = imp_str_bytes(s2);
    buf = (char *)malloc(l1 + l2 + 1);
    if (!buf) {
        pk_err("MemoryError", "E1013", "内存不足。", "分块处理。", "filecat: 申请 %lld 字节失败", (long long)(l1 + l2 + 1));
        return imp_v_nil();
    }
    memcpy(buf, imp_str_data(s1), l1);
    memcpy(buf + l1, imp_str_data(s2), l2);
    out = imp_str_new(buf, l1 + l2);
    free(buf);
    return out;
}

/* filereadb(path)：按「原始字节」整文件读成字节串。
 *
 * 为什么单开一个：fileread 是**文本**口径（Windows CRT 文本模式把 CRLF 折成 LF，
 * 碰见 0x1A 当 EOF 停下，非法 UTF-8 按 U+FFFD 改写），拿它读 PNG/zip/exe 会静默
 * 得到一段残片 —— 实测 48923 字节的 PNG 只读出 6 字节，且不报错。
 *
 * 字节串的口径照 impor/std/bytes.impor：第 i 个字符的码点就是第 i 个字节（0..255），
 * 于是 len(s) == 文件字节数，s[i] 的 ord() == 该字节值，切片/拼接全部复用字符串能力。
 * 写回用 filewriteb，两者配对，不跟 fileread 混用。 */
static ImpV pk_filereadb(ImpV *a, int n)
{
    FILE *fp;
    const char *path;
    size_t plen = 0, cap = 0, len = 0, got;
    unsigned char *raw = NULL, *enc;
    size_t i, o = 0;
    ImpV s;
    if (n < 1) {
        PK_TYPE_ERR("filereadb 要一个路径。", "filereadb(\"a.bin\")", "filereadb 没收到参数");
        return imp_v_nil();
    }
    path = pk_str(a[0], &plen, "filereadb");
    fp = pk_fopen(path, "rb");
    if (!fp) {
        PK_VAL_ERR("文件打不开。", "先确认路径存在、且不是目录。", "filereadb: 打不开 %s", path);
        return imp_v_nil();
    }
    for (;;) {
        if (len + 65536 > cap) {
            size_t nc = cap ? cap * 2 : 131072;
            unsigned char *nb;
            while (nc < len + 65536) nc *= 2;
            nb = (unsigned char *)realloc(raw, nc);
            if (!nb) {
                free(raw);
                fclose(fp);
                pk_err("MemoryError", "E1013", "内存不足。", "分块读，或换 64 位发行物。",
                       "filereadb: 申请 %lld 字节失败", (long long)nc);
                return imp_v_nil();
            }
            raw = nb;
            cap = nc;
        }
        got = fread(raw + len, 1, 65536, fp);
        len += got;
        if (got < 65536) break;
    }
    fclose(fp);
    /* 每个字节编码成「码点 = 字节值」的 UTF-8：<0x80 一字节，其余两字节。
     * 不能把原始字节直接塞进 imp_str_new —— 0x80..0xFF 单独出现不是合法 UTF-8，
     * 会被按 U+FFFD 改写，字节就丢了。 */
    enc = (unsigned char *)malloc(len * 2 + 1);
    if (!enc) {
        free(raw);
        pk_err("MemoryError", "E1013", "内存不足。", "分块读，或换 64 位发行物。",
               "filereadb: 申请 %lld 字节失败", (long long)(len * 2 + 1));
        return imp_v_nil();
    }
    for (i = 0; i < len; i++) {
        unsigned b = raw[i];
        if (b < 0x80) {
            enc[o++] = (unsigned char)b;
        } else {
            enc[o++] = (unsigned char)(0xC0 | (b >> 6));
            enc[o++] = (unsigned char)(0x80 | (b & 0x3F));
        }
    }
    s = imp_str_new((const char *)enc, o);
    free(enc);
    free(raw);
    return s;
}

/* filewriteb(path, bytes)：把字节串按原始字节写回文件，返回写入的字节数。
 * 码点必须都在 0..255 里 —— 越界直接报错，不截低 8 位（std.bytes.from_ints 那边
 * 才是显式取模的地方，这里默默截断就等于静默算错）。 */
static ImpV pk_filewriteb(ImpV *a, int n)
{
    FILE *fp;
    const char *path, *s;
    size_t plen = 0, slen = 0;
    char pbuf[1024];
    unsigned char *out;
    size_t i = 0, o = 0, used;
    if (n < 2) {
        PK_TYPE_ERR("filewriteb 要路径和字节串两个参数。", "filewriteb(\"a.bin\", b)",
                    "filewriteb 只收到 %d 个参数", n);
        return imp_v_nil();
    }
    path = pk_str(a[0], &plen, "filewriteb");
    s = pk_str(a[1], &slen, "filewriteb");
    if (plen >= sizeof(pbuf)) {
        PK_VAL_ERR("路径太长。", "Windows 下超过 1000 字节的路径这里不支持。",
                   "filewriteb: 路径长 %lld 字节，上限 %d", (long long)plen, (int)sizeof(pbuf) - 1);
        return imp_v_nil();
    }
    memcpy(pbuf, path, plen);
    pbuf[plen] = '\0';
    out = (unsigned char *)malloc(slen + 1);
    if (!out) {
        pk_err("MemoryError", "E1013", "内存不足。", "分块写，或换 64 位发行物。",
               "filewriteb: 申请 %lld 字节失败", (long long)(slen + 1));
        return imp_v_nil();
    }
    while (i < slen) {
        ImpRune cp = imp_u8_decode(s + i, slen - i, &used);
        if (!used) {
            free(out);
            PK_VAL_ERR("字节串里有非法编码。", "字节串应来自 filereadb 或 std.bytes.from_ints。",
                       "filewriteb: 第 %lld 字节处无法解码", (long long)i);
            return imp_v_nil();
        }
        if (cp > 255) {
            free(out);
            PK_VAL_ERR("字节串里有大于 255 的字符。", "要写文本请用 filewrite；要写字节请用 ord() 0..255。",
                       "filewriteb: 第 %lld 字节处码点是 %lld", (long long)i, (long long)cp);
            return imp_v_nil();
        }
        out[o++] = (unsigned char)cp;
        i += used;
    }
    fp = pk_fopen(pbuf, "wb");
    if (!fp) {
        free(out);
        PK_VAL_ERR("文件写不了。", "确认目录存在、且没有别的程序占着这个文件。",
                   "filewriteb: 打不开 %s", pbuf);
        return imp_v_nil();
    }
    if (o && fwrite(out, 1, o, fp) != o) {
        fclose(fp);
        free(out);
        PK_VAL_ERR("没写完。", "检查磁盘空间和权限。", "filewriteb: %s 只写入部分字节", pbuf);
        return imp_v_nil();
    }
    fclose(fp);
    free(out);
    return imp_int_from_i64((int64_t)o);
}

/* filewritebytes(path, 表)：把 0..255 的整数表按字节写文件，返回 true。
 *
 * 这是原生工具链的老接口（汇编器/PE 写出器只能拿整数表），口径照
 * impor/builtins.py 的 builtin_filewritebytes：越界直接报错，不做取模。
 * 有字节串（filereadb 读出来的那种）就优先用 filewriteb，少一层转换。 */
static ImpV pk_filewritebytes(ImpV *a, int n)
{
    FILE *fp;
    const char *path;
    size_t plen = 0, cnt, i;
    char pbuf[1024];
    unsigned char *out;
    if (n < 2) {
        PK_TYPE_ERR("filewritebytes 要路径和整数数组两个参数。", "filewritebytes(\"a.bin\", [80, 78, 71])",
                    "filewritebytes 只收到 %d 个参数", n);
        return imp_v_nil();
    }
    path = pk_str(a[0], &plen, "filewritebytes");
    if (!pk_is_list(a[1])) {
        PK_TYPE_ERR("第二个参数要整数数组。", "filewritebytes(\"a.bin\", [80, 78, 71])",
                    "filewritebytes() 拿到的是 %s，不是数组", imp_obj_type_name(a[1]));
        return imp_v_nil();
    }
    if (plen >= sizeof(pbuf)) {
        PK_VAL_ERR("路径太长。", "Windows 下超过 1000 字节的路径这里不支持。",
                   "filewritebytes: 路径长 %lld 字节，上限 %d", (long long)plen, (int)sizeof(pbuf) - 1);
        return imp_v_nil();
    }
    memcpy(pbuf, path, plen);
    pbuf[plen] = '\0';
    cnt = imp_list_obj_len(a[1]);
    out = (unsigned char *)malloc(cnt ? cnt : 1);
    if (!out) {
        pk_err("MemoryError", "E1013", "内存不足。", "分块写，或换 64 位发行物。",
               "filewritebytes: 申请 %lld 字节失败", (long long)(cnt ? cnt : 1));
        return imp_v_nil();
    }
    for (i = 0; i < cnt; i++) {
        ImpV v = imp_list_obj_get(a[1], i);
        long long b = pk_i64(v, "filewritebytes");
        if (b < 0 || b > 255) {
            free(out);
            PK_VAL_ERR("字节值必须在 0..255。", "先按 256 取模再写，或检查数据来源。",
                       "filewritebytes: 第 %lld 个元素是 %lld", (long long)i, b);
            return imp_v_nil();
        }
        out[i] = (unsigned char)b;
    }
    fp = pk_fopen(pbuf, "wb");
    if (!fp) {
        free(out);
        PK_VAL_ERR("文件写不了。", "确认目录存在、且没有别的程序占着这个文件。",
                   "filewritebytes: 打不开 %s", pbuf);
        return imp_v_nil();
    }
    if (cnt && fwrite(out, 1, cnt, fp) != cnt) {
        fclose(fp);
        free(out);
        PK_VAL_ERR("没写完。", "检查磁盘空间和权限。", "filewritebytes: %s 只写入部分字节", pbuf);
        return imp_v_nil();
    }
    fclose(fp);
    free(out);
    return imp_v_bool(1);
}

/* strlines 的前置：按 \n 切、去行尾 \r。空串给空数组（与 rt_strlines 一致）。 */
static ImpV pk_split_lines(const char *s, size_t len)
{
    ImpV out = imp_list_obj_new(8);
    size_t i = 0, start = 0;
    for (i = 0; i <= len; i++) {
        if (i == len || s[i] == '\n') {
            size_t e = i;
            if (e > start && s[e - 1] == '\r') e--;
            if (i == len && i == start) break;   /* 末尾换行不额外产空行 */
            imp_list_obj_push(out, imp_str_new(s + start, e - start));
            start = i + 1;
        }
    }
    return out;
}

static ImpV pk_filelines(ImpV *a, int n)
{
    size_t len;
    const char *p;
    int ok = 0;
    ImpV s;
    if (n < 1) {
        PK_TYPE_ERR("filelines 要一个路径。", "filelines(\"a.txt\")", "filelines 没收到参数");
        return imp_v_nil();
    }
    p = pk_str(a[0], &len, "filelines");
    s = pk_slurp(p, &ok);
    if (!ok) {
        PK_VAL_ERR("文件打不开。", "先确认路径存在、且不是目录。", "filelines: 打不开 %s", p);
        return imp_v_nil();
    }
    return pk_split_lines(imp_str_data(s), imp_str_bytes(s));
}

/* filelist(dir)：目录下一层的文件名（不含 . / ..），打不开给空数组（与自举一致，不抛错） */
static ImpV pk_filelist(ImpV *a, int n)
{
    ImpV out = imp_list_obj_new(16);
    size_t len;
    const char *dir;
    char pat[1024];
    if (n < 1) return out;
    dir = pk_str(a[0], &len, "filelist");
#if defined(_WIN32)
    {
        wchar_t wpat[1024];
        WIN32_FIND_DATAW fd;
        HANDLE h;
        size_t dl = strlen(dir);
        if (dl > 1000) return out;
        memcpy(pat, dir, dl);
        pat[dl] = '\\'; pat[dl + 1] = '*'; pat[dl + 2] = 0;
        if (MultiByteToWideChar(65001, 0, pat, -1, wpat, 1024) <= 0) return out;
        h = FindFirstFileW(wpat, &fd);
        if (h == INVALID_HANDLE_VALUE) return out;
        do {
            char name[1024];
            int k;
            if (fd.cFileName[0] == L'.' &&
                (fd.cFileName[1] == 0 || (fd.cFileName[1] == L'.' && fd.cFileName[2] == 0)))
                continue;
            k = WideCharToMultiByte(65001, 0, fd.cFileName, -1, name, (int)sizeof(name) - 1, NULL, NULL);
            if (k > 0) imp_list_obj_push(out, imp_str_new(name, (size_t)(k - 1)));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
#else
    {
        DIR *d;
        struct dirent *e;
        (void)pat;
        d = opendir(dir);
        if (!d) return out;
        while ((e = readdir(d))) {
            if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
            imp_list_obj_push(out, imp_str_new_cstr(e->d_name));
        }
        closedir(d);
    }
#endif
    return out;
}

/* filemkdir(path)：已存在也算成功，返回 true（与自举 ERROR_ALREADY_EXISTS 口径一致） */
static ImpV pk_filemkdir(ImpV *a, int n)
{
    size_t len;
    const char *p;
    if (n < 1) return imp_v_bool(0);
    p = pk_str(a[0], &len, "filemkdir");
#if defined(_WIN32)
    {
        wchar_t wp[1024];
        if (MultiByteToWideChar(65001, 0, p, -1, wp, 1024) <= 0) return imp_v_bool(0);
        if (CreateDirectoryW(wp, NULL)) return imp_v_bool(1);
        if (GetLastError() == ERROR_ALREADY_EXISTS) return imp_v_bool(1);
        return imp_v_bool(0);
    }
#else
    {
        if (mkdir(p, 0777) == 0) return imp_v_bool(1);
        return imp_v_bool(0);
    }
#endif
}

/* filemv(old, new)：改名。失败先复制再删（与自举三段式一致），都失败就报错。 */
static ImpV pk_filemv(ImpV *a, int n)
{
    size_t l1, l2;
    const char *p1, *p2;
    if (n < 2) {
        PK_TYPE_ERR("filemv 要两个路径。", "filemv(\"old.txt\", \"new.txt\")", "filemv 只收到 %d 个参数", n);
        return imp_v_nil();
    }
    p1 = pk_str(a[0], &l1, "filemv");
    p2 = pk_str(a[1], &l2, "filemv");
#if defined(_WIN32)
    {
        wchar_t w1[1024], w2[1024];
        if (MultiByteToWideChar(65001, 0, p1, -1, w1, 1024) <= 0 ||
            MultiByteToWideChar(65001, 0, p2, -1, w2, 1024) <= 0) {
            PK_VAL_ERR("路径不是合法 UTF-8。", "检查路径字符串。", "filemv: 路径编码非法");
            return imp_v_nil();
        }
        if (MoveFileExW(w1, w2, MOVEFILE_REPLACE_EXISTING)) return imp_v_bool(1);
        if (CopyFileW(w1, w2, FALSE)) {
            DeleteFileW(w1);
            return imp_v_bool(1);
        }
        PK_VAL_ERR("移动失败：源不存在、目标被占用，或跨盘且复制也失败。",
                   "先确认源文件存在、目标没被别的程序打开。", "filemv: %s → %s 失败", p1, p2);
        return imp_v_nil();
    }
#else
    {
        if (rename(p1, p2) == 0) return imp_v_bool(1);
        PK_VAL_ERR("移动失败。", "确认源存在、目标可写。", "filemv: %s → %s 失败", p1, p2);
        return imp_v_nil();
    }
#endif
}

/* ---------------- 字符串 ---------------- */

/* strcount(s, sub)：不重叠计数；sub 为空返回 strlen+1（与自举一致） */
static ImpV pk_strcount(ImpV *a, int n)
{
    size_t ls, lp;
    const char *s, *p;
    long long c = 0;
    if (n < 2) return imp_v_int(0);
    s = pk_str(a[0], &ls, "strcount");
    p = pk_str(a[1], &lp, "strcount");
    if (lp == 0) return imp_int_from_i64((long long)ls + 1);
    {
        const char *cur = s;
        const char *end = s + ls;
        while (cur < end) {
            const char *hit = strstr(cur, p);
            if (!hit) break;
            c++;
            cur = hit + lp;
        }
    }
    return imp_int_from_i64(c);
}

static ImpV pk_strstart(ImpV *a, int n)
{
    size_t ls, lp;
    const char *s, *p;
    if (n < 2) return imp_v_bool(0);
    s = pk_str(a[0], &ls, "strstart");
    p = pk_str(a[1], &lp, "strstart");
    if (lp > ls) return imp_v_bool(0);
    return imp_v_bool(memcmp(s, p, lp) == 0);
}

static ImpV pk_strend(ImpV *a, int n)
{
    size_t ls, lp;
    const char *s, *p;
    if (n < 2) return imp_v_bool(0);
    s = pk_str(a[0], &ls, "strend");
    p = pk_str(a[1], &lp, "strend");
    if (lp > ls) return imp_v_bool(0);
    return imp_v_bool(memcmp(s + ls - lp, p, lp) == 0);
}

/* strfind(s, sub[, start])：返回「字符」下标，找不到 -1。
 * start 是字符下标（与自举 rt_strfind 的 u8 槽位口径一致），不是字节。 */
static ImpV pk_strfind(ImpV *a, int n)
{
    size_t ls, lp, off;
    const char *s, *p;
    long long start = 0;
    const char *hit;
    ImpV sv;
    if (n < 2) return imp_v_int(-1);
    sv = a[0];
    s = pk_str(sv, &ls, "strfind");
    p = pk_str(a[1], &lp, "strfind");
    if (n > 2 && !imp_v_is_nil(a[2])) start = pk_i64(a[2], "strfind");
    if (start < 0) start = 0;
    if ((size_t)start > imp_str_len_cp(sv)) return imp_v_int(-1);
    off = imp_str_byte_off(sv, (size_t)start);
    if (lp == 0) return imp_v_int((long long)start);
    hit = strstr(s + off, p);
    if (!hit) return imp_v_int(-1);
    return imp_v_int((long long)imp_u8_len(s, (size_t)(hit - s)));
}

/* strftime(fmt[, ts])：ts 缺省用当前时间，秒级浮点（与自举 h_time_strftime 一致） */
static ImpV pk_strftime(ImpV *a, int n)
{
    size_t lf;
    const char *fmt;
    time_t t;
    struct tm *lt;
    char buf[512];
    size_t k;
    if (n < 1) return imp_str_new("", 0);
    fmt = pk_str(a[0], &lf, "strftime");
    if (n > 1 && !imp_v_is_nil(a[1])) t = (time_t)pk_i64(a[1], "strftime");
    else t = time(NULL);
    lt = localtime(&t);
    if (!lt) return imp_str_new("", 0);
    k = strftime(buf, sizeof(buf), fmt, lt);
    return imp_str_new(buf, k);
}

/* strjoin(arr, sep)：数组元素转字符串后拼接。非字符串元素按 VM 的 to_str 口径会不一致，
 * 这里要求全字符串，避免两条后端拼出两种样子。 */
static ImpV pk_strjoin(ImpV *a, int n)
{
    size_t cnt, k, total = 0, seplen = 0;
    const char *sep;
    ImpV out;
    char *buf, *w;
    if (n < 1 || !pk_is_list(a[0])) {
        PK_TYPE_ERR("strjoin 的第一个参数要数组。", "strjoin([\"a\",\"b\"], \"-\")", "strjoin: 第一参不是数组");
        return imp_v_nil();
    }
    sep = (n > 1) ? pk_str(a[1], &seplen, "strjoin") : "";
    cnt = imp_list_obj_len(a[0]);
    for (k = 0; k < cnt; k++) {
        ImpV it = imp_list_obj_get(a[0], k);
        if (!pk_is_str(it)) {
            PK_TYPE_ERR("strjoin 只接字符串元素。", "先把元素 str(...) 一遍。", "strjoin: 第 %lld 项不是字符串", (long long)k);
            return imp_v_nil();
        }
        total += imp_str_bytes(it);
    }
    if (cnt > 1) total += seplen * (cnt - 1);
    buf = (char *)malloc(total + 1);
    if (!buf) {
        pk_err("MemoryError", "E1013", "内存不足。", "分块拼接。", "strjoin: 申请 %lld 字节失败", (long long)(total + 1));
        return imp_v_nil();
    }
    w = buf;
    for (k = 0; k < cnt; k++) {
        ImpV it = imp_list_obj_get(a[0], k);
        size_t l = imp_str_bytes(it);
        if (k && seplen) { memcpy(w, sep, seplen); w += seplen; }
        memcpy(w, imp_str_data(it), l);
        w += l;
    }
    *w = 0;
    out = imp_str_new(buf, total);
    free(buf);
    return out;
}

static ImpV pk_strlines(ImpV *a, int n)
{
    size_t len;
    const char *s;
    if (n < 1) return imp_list_obj_new(0);
    s = pk_str(a[0], &len, "strlines");
    return pk_split_lines(s, len);
}

/* strpad(s, width[, ch])：按「字符数」左填充到 width（与自举只左填充一致） */
static ImpV pk_strpad(ImpV *a, int n)
{
    size_t ls, lch = 1, need, k, cur;
    const char *s, *ch = " ";
    ImpV out;
    char *buf;
    long long want;
    if (n < 2) return (n >= 1) ? a[0] : imp_str_new("", 0);
    s = pk_str(a[0], &ls, "strpad");
    want = pk_i64(a[1], "strpad");
    if (n > 2) ch = pk_str(a[2], &lch, "strpad");
    if (lch == 0) { ch = " "; lch = 1; }
    cur = imp_str_len_cp(a[0]);
    if (want <= (long long)cur) return a[0];
    need = (size_t)want - cur;
    buf = (char *)malloc(need * lch + ls + 1);
    if (!buf) {
        pk_err("MemoryError", "E1013", "内存不足。", "减小宽度。", "strpad: 申请 %lld 字节失败", (long long)(need * lch + ls + 1));
        return imp_v_nil();
    }
    for (k = 0; k < need; k++) memcpy(buf + k * lch, ch, lch);
    memcpy(buf + need * lch, s, ls);
    out = imp_str_new(buf, need * lch + ls);
    free(buf);
    return out;
}

/* strreplace(s, old, new)：old 为空时原样返回（与自举一致） */
static ImpV pk_strreplace(ImpV *a, int n)
{
    size_t ls, lo, ln, cnt = 0, i, outlen;
    const char *s, *o, *nw;
    const char *cur, *end;
    char *buf, *w;
    ImpV out;
    if (n < 3) return (n >= 1) ? a[0] : imp_str_new("", 0);
    s = pk_str(a[0], &ls, "strreplace");
    o = pk_str(a[1], &lo, "strreplace");
    nw = pk_str(a[2], &ln, "strreplace");
    if (lo == 0) return a[0];
    cur = s; end = s + ls;
    while (cur < end) {
        const char *hit = strstr(cur, o);
        if (!hit) break;
        cnt++;
        cur = hit + lo;
    }
    if (cnt == 0) return a[0];
    outlen = ls + cnt * ln - cnt * lo;
    buf = (char *)malloc(outlen + 1);
    if (!buf) {
        pk_err("MemoryError", "E1013", "内存不足。", "分块替换。", "strreplace: 申请 %lld 字节失败", (long long)(outlen + 1));
        return imp_v_nil();
    }
    w = buf; cur = s;
    while (cur < end) {
        const char *hit = strstr(cur, o);
        if (!hit) break;
        i = (size_t)(hit - cur);
        memcpy(w, cur, i); w += i;
        memcpy(w, nw, ln); w += ln;
        cur = hit + lo;
    }
    memcpy(w, cur, (size_t)(end - cur)); w += (size_t)(end - cur);
    *w = 0;
    out = imp_str_new(buf, outlen);
    free(buf);
    return out;
}

static int pk_isspace_ch(unsigned char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

/* strsplit(s, sep[, maxsplit])
 *   sep 为 nil → 按连续空白切，且丢弃空段（与自举 rt_strsplit 的 null 分支一致）
 *   sep 为空串 → 报 ValueError（自举是 abort，这里是干净报错）
 *   maxsplit 为 nil → 不限 */
static ImpV pk_strsplit(ImpV *a, int n)
{
    ImpV out = imp_list_obj_new(8);
    size_t ls, lsep = 0;
    const char *s, *sep = NULL;
    long long maxsp = -1, done = 0;
    int by_space;
    if (n < 1) return out;
    s = pk_str(a[0], &ls, "strsplit");
    if (n > 1 && !imp_v_is_nil(a[1])) sep = pk_str(a[1], &lsep, "strsplit");
    if (n > 2 && !imp_v_is_nil(a[2])) maxsp = pk_i64(a[2], "strsplit");
    by_space = (sep == NULL);
    if (!by_space && lsep == 0) {
        PK_VAL_ERR("分隔符不能是空串。", "要用空白切分就传 nil。", "strsplit: sep 是空串");
        return out;
    }
    if (ls == 0) return out;
    if (by_space) {
        size_t i = 0;
        while (i < ls) {
            size_t st;
            while (i < ls && pk_isspace_ch((unsigned char)s[i])) i++;
            if (i >= ls) break;
            st = i;
            while (i < ls && !pk_isspace_ch((unsigned char)s[i])) i++;
            if (maxsp >= 0 && done >= maxsp) {
                imp_list_obj_push(out, imp_str_new(s + st, ls - st));
                break;
            }
            imp_list_obj_push(out, imp_str_new(s + st, i - st));
            done++;
        }
        return out;
    }
    {
        size_t start = 0, i = 0;
        while (i + lsep <= ls) {
            if (memcmp(s + i, sep, lsep) == 0) {
                if (maxsp >= 0 && done >= maxsp) break;
                imp_list_obj_push(out, imp_str_new(s + start, i - start));
                i += lsep;
                start = i;
                done++;
            } else i++;
        }
        imp_list_obj_push(out, imp_str_new(s + start, ls - start));
    }
    return out;
}

/* ---------------- 数组 ---------------- */

/* arrappend(arr, v)：原地追加，返回数组本身（与自举 rt_arrappend 一致） */
static ImpV pk_arrappend(ImpV *a, int n)
{
    if (n < 1 || !pk_is_list(a[0])) {
        PK_TYPE_ERR("arrappend 的第一参要数组。", "arr = []; arrappend(arr, 1)", "arrappend: 第一参不是数组");
        return imp_v_nil();
    }
    if (n > 1) imp_list_obj_push(a[0], a[1]);
    return a[0];
}

static ImpV pk_arrcount(ImpV *a, int n)
{
    size_t cnt, k;
    long long c = 0;
    if (n < 1 || !pk_is_list(a[0])) return imp_v_int(0);
    cnt = imp_list_obj_len(a[0]);
    for (k = 0; k < cnt; k++)
        if (imp_v_equal(imp_list_obj_get(a[0], k), (n > 1) ? a[1] : imp_v_nil())) c++;
    return imp_int_from_i64(c);
}

static ImpV pk_arrdup(ImpV *a, int n)
{
    ImpV out;
    size_t cnt, k;
    if (n < 1 || !pk_is_list(a[0])) return imp_list_obj_new(0);
    cnt = imp_list_obj_len(a[0]);
    out = imp_list_obj_new(cnt);
    for (k = 0; k < cnt; k++) imp_list_obj_push(out, imp_list_obj_get(a[0], k));
    return out;
}

static ImpV pk_arrfill(ImpV *a, int n)
{
    long long cnt;
    ImpV out, v = (n > 1) ? a[1] : imp_v_nil();
    if (n < 1) return imp_list_obj_new(0);
    cnt = pk_i64(a[0], "arrfill");
    if (cnt < 0) {
        PK_VAL_ERR("arrfill 的个数不能是负数。", "传 >= 0 的整数。", "arrfill(%lld, ...)", cnt);
        return imp_v_nil();
    }
    out = imp_list_obj_new((size_t)cnt);
    while (cnt-- > 0) imp_list_obj_push(out, v);
    return out;
}

static ImpV pk_arrfind(ImpV *a, int n)
{
    size_t cnt, k;
    if (n < 1 || !pk_is_list(a[0])) return imp_v_int(-1);
    cnt = imp_list_obj_len(a[0]);
    for (k = 0; k < cnt; k++)
        if (imp_v_equal(imp_list_obj_get(a[0], k), (n > 1) ? a[1] : imp_v_nil()))
            return imp_int_from_i64((long long)k);
    return imp_v_int(-1);
}

/* arrinsert(arr, idx, v)：返回新数组；负下标 +n 并夹到 [0, n]（与自举一致） */
static ImpV pk_arrinsert(ImpV *a, int n)
{
    size_t cnt, k;
    long long at;
    ImpV out;
    if (n < 2 || !pk_is_list(a[0])) {
        PK_TYPE_ERR("arrinsert 要 (数组, 下标, 值)。", "arrinsert(a, 0, 1)", "arrinsert: 参数不对");
        return imp_v_nil();
    }
    cnt = imp_list_obj_len(a[0]);
    at = (n > 1) ? pk_i64(a[1], "arrinsert") : 0;
    if (at < 0) at += (long long)cnt;
    if (at < 0) at = 0;
    if (at > (long long)cnt) at = (long long)cnt;
    out = imp_list_obj_new(cnt + 1);
    for (k = 0; k < (size_t)at; k++) imp_list_obj_push(out, imp_list_obj_get(a[0], k));
    imp_list_obj_push(out, (n > 2) ? a[2] : imp_v_nil());
    for (k = (size_t)at; k < cnt; k++) imp_list_obj_push(out, imp_list_obj_get(a[0], k));
    return out;
}

/* arrpop(arr)：原地弹出末尾并返回；空数组返回 nil（与自举一致） */
static ImpV pk_arrpop(ImpV *a, int n)
{
    size_t cnt;
    ImpV out;
    if (n < 1 || !pk_is_list(a[0])) return imp_v_nil();
    cnt = imp_list_obj_len(a[0]);
    if (cnt == 0) return imp_v_nil();
    out = imp_list_obj_get(a[0], cnt - 1);
    /* 截断：把长度写回对象头，元素仍被引用但不参与 len/get */
    {
        ImpV lst = a[0];
        ImpListO *lo = (ImpListO *)imp_obj_payload(imp_obj_of(imp_v_as_ptr(lst)));
        if (lo) lo->len = cnt - 1;
    }
    return out;
}

/* arrremove(arr, v)：返回去掉第一个相等元素的新数组；找不到报 ValueError（与自举一致） */
static ImpV pk_arrremove(ImpV *a, int n)
{
    size_t cnt, k, hit = (size_t)-1;
    ImpV out;
    if (n < 2 || !pk_is_list(a[0])) return imp_list_obj_new(0);
    cnt = imp_list_obj_len(a[0]);
    for (k = 0; k < cnt; k++) {
        if (imp_v_equal(imp_list_obj_get(a[0], k), a[1])) { hit = k; break; }
    }
    if (hit == (size_t)-1) {
        PK_VAL_ERR("arrremove 要求元素在数组里，一个都没找到。", "先用 arrfind 确认下标，或用数组推导过滤。",
                   "arrremove: 没找到该元素");
        return imp_v_nil();
    }
    out = imp_list_obj_new(cnt);
    for (k = 0; k < cnt; k++) if (k != hit) imp_list_obj_push(out, imp_list_obj_get(a[0], k));
    return out;
}

static ImpV pk_arrrev(ImpV *a, int n)
{
    ImpV out;
    size_t cnt, k;
    if (n < 1 || !pk_is_list(a[0])) return imp_list_obj_new(0);
    cnt = imp_list_obj_len(a[0]);
    out = imp_list_obj_new(cnt);
    for (k = cnt; k > 0; k--) imp_list_obj_push(out, imp_list_obj_get(a[0], k - 1));
    return out;
}

/* 排序用的比较：数字按数值，字符串按字节序，bool 当 0/1，其余按类型名兜底 */
static int pk_cmp(ImpV x, ImpV y)
{
    if (imp_v_is_number(x) && imp_v_is_number(y)) {
        double a = imp_v_as_double(x), b = imp_v_as_double(y);
        return (a < b) ? -1 : (a > b ? 1 : 0);
    }
    if (pk_is_str(x) && pk_is_str(y)) {
        size_t lx = imp_str_bytes(x), ly = imp_str_bytes(y);
        size_t m = lx < ly ? lx : ly;
        int c = memcmp(imp_str_data(x), imp_str_data(y), m);
        if (c) return c < 0 ? -1 : 1;
        return (lx < ly) ? -1 : (lx > ly ? 1 : 0);
    }
    {
        const char *tx = imp_obj_type_name(x), *ty = imp_obj_type_name(y);
        int c = strcmp(tx, ty);
        return c < 0 ? -1 : (c > 0 ? 1 : 0);
    }
}

/* 归并排序：稳定，最坏 O(n log n)，不递归太深 */
static void pk_msort(ImpV *buf, ImpV *tmp, size_t lo, size_t hi)
{
    size_t mid, i, j, k;
    if (hi - lo < 2) return;
    mid = lo + (hi - lo) / 2;
    pk_msort(buf, tmp, lo, mid);
    pk_msort(buf, tmp, mid, hi);
    i = lo; j = mid; k = lo;
    while (i < mid && j < hi) {
        if (pk_cmp(buf[j], buf[i]) < 0) tmp[k++] = buf[j++];
        else tmp[k++] = buf[i++];
    }
    while (i < mid) tmp[k++] = buf[i++];
    while (j < hi) tmp[k++] = buf[j++];
    for (k = lo; k < hi; k++) buf[k] = tmp[k];
}

/* arrsort(arr[, reverse])：原地排序，返回 none。
 * 口径以自举侧派发为准：自举把 arrsort 接到 rt_arrsort_inplace，返回 none；
 * 这里最初照 rt_arrsort（返回新数组）写，实测两边答案不一样 —— 按原地改。
 * 想要新数组就先 arrdup。 */
static ImpV pk_arrsort(ImpV *a, int n)
{
    size_t cnt, k;
    ImpV *buf, *tmp;
    int rev;
    if (n < 1 || !pk_is_list(a[0])) return imp_v_nil();
    cnt = imp_list_obj_len(a[0]);
    if (cnt <= 1) return imp_v_nil();
    buf = (ImpV *)malloc(sizeof(ImpV) * cnt);
    tmp = (ImpV *)malloc(sizeof(ImpV) * cnt);
    if (!buf || !tmp) {
        free(buf); free(tmp);
        pk_err("MemoryError", "E1013", "内存不足。", "分块排序。", "arrsort: 申请 %lld 字节失败", (long long)(sizeof(ImpV) * cnt * 2));
        return imp_v_nil();
    }
    for (k = 0; k < cnt; k++) buf[k] = imp_list_obj_get(a[0], k);
    pk_msort(buf, tmp, 0, cnt);
    rev = (n > 1) ? imp_v_truthy(a[1]) : 0;
    if (rev) {
        for (k = 0; k < cnt; k++) imp_list_obj_set(a[0], k, buf[cnt - 1 - k]);
    } else {
        for (k = 0; k < cnt; k++) imp_list_obj_set(a[0], k, buf[k]);
    }
    free(buf);
    free(tmp);
    return imp_v_nil();
}

/* ---------------- 数值 / 数学（42 个） ----------------
 *
 * 全部对齐 impor/c_runtime.c 的 rt_host_std 与 h_math_* 实现：同一套公式、
 * 同一套边界。tcc 的 math.h 缺 acosh / asinh / atanh / log1p / expm1 /
 * remainder / nextafter，这里照抄自举侧的手写实现，不指望编译器补符号。
 *
 * 两条容易做错的边界，按自举抄：
 *   sum_arr 结果恰好是整数 → 返回 int（不是 6.0 那种 float）
 *   prod(arr, start) 只有出现浮点才变 float，否则一路是 int
 */

static double pk_num(ImpV v, const char *who)
{
    if (imp_v_is_number(v) || imp_v_is_bool(v)) return imp_v_as_double(v);
    PK_TYPE_ERR("这个参数要数值。", "传数字，例如 1 / 2.5。",
                "%s() 拿到的是 %s，不是数值", who, imp_obj_type_name(v));
    return 0.0;
}

static long long pk_lli(ImpV v, const char *who) { return (long long)pk_num(v, who); }

static double pk_nanv(void)
{
    union { double d; unsigned long long u; } v;
    v.u = 0x7FF8000000000000ULL;
    return v.d;
}

static double pk_log1p(double x)
{
    if (x > -1e-4 && x < 1e-4) {          /* 小量用级数，避免 log(1+x) 相消 */
        double x2 = x * x;
        return x - x2 / 2.0 + x2 * x / 3.0 - x2 * x2 / 4.0;
    }
    return log(1.0 + x);
}

static double pk_expm1(double x)
{
    if (x > -1e-5 && x < 1e-5) {
        double x2 = x * x;
        return x + x2 / 2.0 + x2 * x / 6.0 + x2 * x2 / 24.0;
    }
    return exp(x) - 1.0;
}

static double pk_sinh(double x) { return (exp(x) - exp(-x)) / 2.0; }
static double pk_cosh(double x) { return (exp(x) + exp(-x)) / 2.0; }

static double pk_tanh(double x)
{
    double e;
    if (x > 20.0) return 1.0;
    if (x < -20.0) return -1.0;
    e = exp(2.0 * x);
    return (e - 1.0) / (e + 1.0);
}

static double pk_asinh(double x)
{
    double ax = fabs(x);
    if (ax > 1e8) return x > 0 ? log(x) + 0.6931471805599453 : -(log(-x) + 0.6931471805599453);
    return x < 0 ? -log(ax + sqrt(ax * ax + 1.0)) : log(ax + sqrt(ax * ax + 1.0));
}

static double pk_acosh(double x)
{
    if (x < 1.0) return 0.0;
    return log(x + sqrt(x * x - 1.0));
}

static double pk_atanh(double x)
{
    if (x <= -1.0 || x >= 1.0) return x > 0 ? HUGE_VAL : -HUGE_VAL;
    return 0.5 * log((1.0 + x) / (1.0 - x));
}

/* IEEE remainder：先 fmod，再按「就近取偶」修正 */
static double pk_remainder(double x, double y)
{
    double r;
    if (y == 0.0) return pk_nanv();
    r = fmod(x, y);
    if (fabs(r) * 2.0 > fabs(y)) r -= (r > 0 ? fabs(y) : -fabs(y));
    else if (fabs(r) * 2.0 == fabs(y)) {
        double q = (x - r) / y;
        if (fmod(q, 2.0) != 0.0) r -= (r > 0 ? fabs(y) : -fabs(y));
    }
    return r;
}

static double pk_nextafter(double x, double y)
{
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

static long long pk_gcd2(long long a, long long b)
{
    if (a < 0) a = -a;
    if (b < 0) b = -b;
    while (b) { long long t = a % b; a = b; b = t; }
    return a;
}

static ImpV pk_m_fabs(ImpV *a, int n)
{
    if (n < 1) return imp_v_nil();
    return imp_v_double(fabs(pk_num(a[0], "fabs")));
}

static ImpV pk_m_fmod(ImpV *a, int n)
{
    if (n < 2) return imp_v_nil();
    return imp_v_double(fmod(pk_num(a[0], "fmod"), pk_num(a[1], "fmod")));
}

static ImpV pk_m_trunc(ImpV *a, int n)
{
    if (n < 1) return imp_v_nil();
    return imp_int_from_i64((long long)trunc(pk_num(a[0], "trunc")));
}

static ImpV pk_m_copysign(ImpV *a, int n)
{
    if (n < 2) return imp_v_nil();
    return imp_v_double(copysign(pk_num(a[0], "copysign"), pk_num(a[1], "copysign")));
}

static ImpV pk_m_degrees(ImpV *a, int n)
{
    if (n < 1) return imp_v_nil();
    return imp_v_double(pk_num(a[0], "degrees") * 180.0 / 3.14159265358979323846);
}

static ImpV pk_m_radians(ImpV *a, int n)
{
    if (n < 1) return imp_v_nil();
    return imp_v_double(pk_num(a[0], "radians") * 3.14159265358979323846 / 180.0);
}

static ImpV pk_m_gcd(ImpV *a, int n)
{
    long long g = n > 0 ? pk_lli(a[0], "gcd") : 0;
    int i;
    for (i = 1; i < n; i++) g = pk_gcd2(g, pk_lli(a[i], "gcd"));
    return imp_int_from_i64(g);
}

static ImpV pk_m_lcm(ImpV *a, int n)
{
    long long x, y, g, r;
    if (n < 2) return imp_v_nil();
    x = pk_lli(a[0], "lcm");
    y = pk_lli(a[1], "lcm");
    if (x == 0 || y == 0) return imp_int_from_i64(0);
    g = pk_gcd2(x, y);
    r = (x / g) * y;
    if (r < 0) r = -r;
    return imp_int_from_i64(r);
}

static ImpV pk_m_factorial(ImpV *a, int n)
{
    long long k, r = 1, i;
    if (n < 1) return imp_v_nil();
    k = pk_lli(a[0], "factorial");
    if (k < 0) {
        PK_VAL_ERR("factorial 只对非负整数有定义。", "先判断 n >= 0，或改用 gamma 类近似。",
                   "factorial() not defined for negative values");
        return imp_v_nil();
    }
    for (i = 2; i <= k; i++) r *= i;
    return imp_int_from_i64(r);
}

static ImpV pk_m_comb(ImpV *a, int n)
{
    long long nn, k, r = 1, i;
    if (n < 2) return imp_v_nil();
    nn = pk_lli(a[0], "comb");
    k = pk_lli(a[1], "comb");
    if (nn < 0 || k < 0) {
        PK_VAL_ERR("comb 只对非负整数有定义。", "先判断两个参数都 >= 0。", "comb() 参数为负");
        return imp_v_nil();
    }
    if (k > nn) return imp_int_from_i64(0);
    if (k > nn - k) k = nn - k;
    for (i = 1; i <= k; i++) r = r * (nn - k + i) / i;
    return imp_int_from_i64(r);
}

static ImpV pk_m_perm(ImpV *a, int n)
{
    long long nn, k, r = 1, i;
    if (n < 1) return imp_v_nil();
    nn = pk_lli(a[0], "perm");
    k = (n > 1 && !imp_v_is_nil(a[1])) ? pk_lli(a[1], "perm") : nn;
    if (nn < 0 || k < 0) {
        PK_VAL_ERR("perm 只对非负整数有定义。", "先判断两个参数都 >= 0。", "perm() 参数为负");
        return imp_v_nil();
    }
    if (k > nn) return imp_int_from_i64(0);
    for (i = 0; i < k; i++) r *= (nn - i);
    return imp_int_from_i64(r);
}

static ImpV pk_m_isqrt(ImpV *a, int n)
{
    long long v, x, y;
    if (n < 1) return imp_v_nil();
    v = pk_lli(a[0], "isqrt");
    if (v < 0) {
        PK_VAL_ERR("isqrt 只对非负整数有定义。", "先判断 n >= 0。", "isqrt() 参数为负");
        return imp_v_nil();
    }
    if (v < 2) return imp_int_from_i64(v);
    x = v;
    y = (x + 1) / 2;
    while (y < x) { x = y; y = (x + v / x) / 2; }
    return imp_int_from_i64(x);
}

/* prod(arr[, start])：全整数就一路整数；出现浮点才转浮点 */
static ImpV pk_m_prod(ImpV *a, int n)
{
    long long i, ip = 1;
    double fp = 1.0;
    int allint = 1;
    size_t cnt;
    ImpV start = (n > 1) ? a[1] : imp_v_nil();
    if (imp_v_is_int(start)) ip = (long long)imp_v_as_double(start);
    else if (imp_v_is_double(start)) { allint = 0; fp = imp_v_as_double(start); }
    if (n < 1 || !pk_is_list(a[0]))
        return imp_v_is_nil(start) ? imp_int_from_i64(1) : start;
    cnt = imp_list_obj_len(a[0]);
    for (i = 0; i < (long long)cnt; i++) {
        ImpV e = imp_list_obj_get(a[0], (size_t)i);
        if (imp_v_is_int(e)) { ip *= (long long)imp_v_as_double(e); fp *= imp_v_as_double(e); }
        else if (imp_v_is_double(e)) { allint = 0; fp *= imp_v_as_double(e); }
        else { allint = 0; fp *= pk_num(e, "prod"); }
    }
    return allint ? imp_int_from_i64(ip) : imp_v_double(fp);
}

/* fsum：Neumaier 补偿求和，与自举同一算法（不是 Shewchuk 精确求和） */
static ImpV pk_m_fsum(ImpV *a, int n)
{
    double s = 0.0, c = 0.0;
    size_t i, cnt;
    if (n < 1 || !pk_is_list(a[0])) return imp_v_double(0.0);
    cnt = imp_list_obj_len(a[0]);
    for (i = 0; i < cnt; i++) {
        double x = pk_num(imp_list_obj_get(a[0], i), "fsum");
        double t = s + x;
        if (fabs(s) >= fabs(x)) c += (s - t) + x;
        else c += (x - t) + s;
        s = t;
    }
    return imp_v_double(s + c);
}

/* dist(p, q)：两个序列的欧氏距离，长度取较短者 */
static ImpV pk_m_dist(ImpV *a, int n)
{
    double s = 0.0;
    size_t i, cnt;
    if (n < 2 || !pk_is_list(a[0]) || !pk_is_list(a[1])) {
        PK_TYPE_ERR("dist 需要两个序列。", "dist([0,0],[3,4])", "dist: 参数不是数组");
        return imp_v_nil();
    }
    cnt = imp_list_obj_len(a[0]);
    if (imp_list_obj_len(a[1]) < cnt) cnt = imp_list_obj_len(a[1]);
    for (i = 0; i < cnt; i++) {
        double d = pk_num(imp_list_obj_get(a[0], i), "dist")
                 - pk_num(imp_list_obj_get(a[1], i), "dist");
        s += d * d;
    }
    return imp_v_double(sqrt(s));
}

static ImpV pk_m_isclose(ImpV *a, int n)
{
    double x, y, rel = 1e-09, ab = 0.0, d;
    if (n < 2) return imp_v_bool(0);
    x = pk_num(a[0], "isclose");
    y = pk_num(a[1], "isclose");
    if (n > 2 && !imp_v_is_nil(a[2])) rel = pk_num(a[2], "isclose");
    if (n > 3 && !imp_v_is_nil(a[3])) ab = pk_num(a[3], "isclose");
    if (x == y) return imp_v_bool(1);
    if (isinf(x) || isinf(y)) return imp_v_bool(0);
    d = fabs(x - y);
    if (d <= fabs(rel * y)) return imp_v_bool(1);
    if (d <= fabs(rel * x)) return imp_v_bool(1);
    return imp_v_bool(d <= ab);
}

static ImpV pk_m_isfinite(ImpV *a, int n) { return imp_v_bool(n > 0 && isfinite(pk_num(a[0], "isfinite"))); }
static ImpV pk_m_isinf(ImpV *a, int n)    { return imp_v_bool(n > 0 && isinf(pk_num(a[0], "isinf"))); }
static ImpV pk_m_isnan(ImpV *a, int n)    { return imp_v_bool(n > 0 && isnan(pk_num(a[0], "isnan"))); }

static ImpV pk_m_sign(ImpV *a, int n)
{
    double x = n > 0 ? pk_num(a[0], "sign") : 0.0;
    return imp_int_from_i64(x < 0 ? -1 : (x > 0 ? 1 : 0));
}

/* clamp(v, lo, hi)：全整数输入保持整数，有浮点才返回浮点 */
static ImpV pk_m_clamp(ImpV *a, int n)
{
    double x, l, h;
    if (n < 3) return imp_v_nil();
    x = pk_num(a[0], "clamp");
    l = pk_num(a[1], "clamp");
    h = pk_num(a[2], "clamp");
    if (x < l) x = l;
    if (x > h) x = h;
    if (!imp_v_is_double(a[0]) && !imp_v_is_double(a[1]) && !imp_v_is_double(a[2]))
        return imp_int_from_i64((long long)x);
    return imp_v_double(x);
}

static ImpV pk_m_lerp(ImpV *a, int n)
{
    double x, y, t;
    if (n < 3) return imp_v_nil();
    x = pk_num(a[0], "lerp");
    y = pk_num(a[1], "lerp");
    t = pk_num(a[2], "lerp");
    return imp_v_double(x + (y - x) * t);
}

/* distance(x1,y1,x2,y2)：两点直线距离（lerp / distance 是画布与地图那批脚本在用的） */
static ImpV pk_m_distance(ImpV *a, int n)
{
    double dx, dy;
    if (n < 4) return imp_v_nil();
    dx = pk_num(a[2], "distance") - pk_num(a[0], "distance");
    dy = pk_num(a[3], "distance") - pk_num(a[1], "distance");
    return imp_v_double(sqrt(dx * dx + dy * dy));
}

static ImpV pk_m_modf(ImpV *a, int n)
{
    double ip = 0.0, fp;
    ImpV r;
    if (n < 1) return imp_v_nil();
    fp = modf(pk_num(a[0], "modf"), &ip);
    r = imp_list_obj_new(2);
    imp_list_obj_push(r, imp_v_double(fp));
    imp_list_obj_push(r, imp_v_double(ip));
    return r;
}

static ImpV pk_m_frexp(ImpV *a, int n)
{
    int e = 0;
    double m;
    ImpV r;
    if (n < 1) return imp_v_nil();
    m = frexp(pk_num(a[0], "frexp"), &e);
    r = imp_list_obj_new(2);
    imp_list_obj_push(r, imp_v_double(m));
    imp_list_obj_push(r, imp_int_from_i64((long long)e));
    return r;
}

static ImpV pk_m_nextafter(ImpV *a, int n)
{
    if (n < 2) return imp_v_nil();
    return imp_v_double(pk_nextafter(pk_num(a[0], "nextafter"), pk_num(a[1], "nextafter")));
}

static ImpV pk_m_remainder(ImpV *a, int n)
{
    if (n < 2) return imp_v_nil();
    return imp_v_double(pk_remainder(pk_num(a[0], "remainder"), pk_num(a[1], "remainder")));
}

/* ulp：0 的 ulp 定义为最小次正规数（与自举同一常量） */
static ImpV pk_m_ulp(ImpV *a, int n)
{
    double v;
    if (n < 1) return imp_v_nil();
    v = fabs(pk_num(a[0], "ulp"));
    return imp_v_double(v == 0.0 ? 4.9406564584124654e-324 : pk_nextafter(v, 1e308) - v);
}

static ImpV pk_m_ldexp(ImpV *a, int n)
{
    if (n < 2) return imp_v_nil();
    return imp_v_double(ldexp(pk_num(a[0], "ldexp"), (int)pk_lli(a[1], "ldexp")));
}

static ImpV pk_m_log1p(ImpV *a, int n) { return n > 0 ? imp_v_double(pk_log1p(pk_num(a[0], "log1p"))) : imp_v_nil(); }
static ImpV pk_m_expm1(ImpV *a, int n) { return n > 0 ? imp_v_double(pk_expm1(pk_num(a[0], "expm1"))) : imp_v_nil(); }
static ImpV pk_m_sinh(ImpV *a, int n)  { return n > 0 ? imp_v_double(pk_sinh(pk_num(a[0], "sinh"))) : imp_v_nil(); }
static ImpV pk_m_cosh(ImpV *a, int n)  { return n > 0 ? imp_v_double(pk_cosh(pk_num(a[0], "cosh"))) : imp_v_nil(); }
static ImpV pk_m_tanh(ImpV *a, int n)  { return n > 0 ? imp_v_double(pk_tanh(pk_num(a[0], "tanh"))) : imp_v_nil(); }
static ImpV pk_m_asinh(ImpV *a, int n) { return n > 0 ? imp_v_double(pk_asinh(pk_num(a[0], "asinh"))) : imp_v_nil(); }
static ImpV pk_m_acosh(ImpV *a, int n) { return n > 0 ? imp_v_double(pk_acosh(pk_num(a[0], "acosh"))) : imp_v_nil(); }
static ImpV pk_m_atanh(ImpV *a, int n) { return n > 0 ? imp_v_double(pk_atanh(pk_num(a[0], "atanh"))) : imp_v_nil(); }

/* sum_arr：结果恰好是整数就返回 int */
static ImpV pk_m_sum_arr(ImpV *a, int n)
{
    double s = 0.0;
    size_t i, cnt;
    if (n < 1 || !pk_is_list(a[0])) {
        PK_TYPE_ERR("sum_arr 需要数组。", "sum_arr([1, 2, 3])", "sum_arr: 参数不是数组");
        return imp_v_nil();
    }
    cnt = imp_list_obj_len(a[0]);
    for (i = 0; i < cnt; i++) s += pk_num(imp_list_obj_get(a[0], i), "sum_arr");
    return (s == (double)(long long)s) ? imp_int_from_i64((long long)s) : imp_v_double(s);
}

static ImpV pk_m_max_arr(ImpV *a, int n)
{
    ImpV m;
    size_t i, cnt;
    if (n < 1 || !pk_is_list(a[0]) || imp_list_obj_len(a[0]) == 0) {
        PK_VAL_ERR("max_arr 需要非空数组。", "先判断 len(arr) > 0。", "max_arr 需要非空数组");
        return imp_v_nil();
    }
    cnt = imp_list_obj_len(a[0]);
    m = imp_list_obj_get(a[0], 0);
    for (i = 1; i < cnt; i++) {
        ImpV e = imp_list_obj_get(a[0], i);
        if (pk_num(e, "max_arr") > pk_num(m, "max_arr")) m = e;
    }
    return m;
}

static ImpV pk_m_min_arr(ImpV *a, int n)
{
    ImpV m;
    size_t i, cnt;
    if (n < 1 || !pk_is_list(a[0]) || imp_list_obj_len(a[0]) == 0) {
        PK_VAL_ERR("min_arr 需要非空数组。", "先判断 len(arr) > 0。", "min_arr 需要非空数组");
        return imp_v_nil();
    }
    cnt = imp_list_obj_len(a[0]);
    m = imp_list_obj_get(a[0], 0);
    for (i = 1; i < cnt; i++) {
        ImpV e = imp_list_obj_get(a[0], i);
        if (pk_num(e, "min_arr") < pk_num(m, "min_arr")) m = e;
    }
    return m;
}

/* max_index / min_index：空数组返回 -1（与自举一致），比较用排序口径 */
static ImpV pk_minmax_index(ImpV *a, int n, int want_max)
{
    size_t i, cnt, k = 0;
    if (n < 1 || !pk_is_list(a[0])) return imp_int_from_i64(-1);
    cnt = imp_list_obj_len(a[0]);
    if (cnt == 0) return imp_int_from_i64(-1);
    for (i = 1; i < cnt; i++) {
        int c = pk_cmp(imp_list_obj_get(a[0], i), imp_list_obj_get(a[0], k));
        if (want_max ? (c > 0) : (c < 0)) k = i;
    }
    return imp_int_from_i64((long long)k);
}

static ImpV pk_m_max_index(ImpV *a, int n) { return pk_minmax_index(a, n, 1); }
static ImpV pk_m_min_index(ImpV *a, int n) { return pk_minmax_index(a, n, 0); }

/* ---------------- 字符串 / 序列（14 个） ----------------
 *
 * 对齐 impor/c_runtime.c：rt_lower/rt_upper 走 imp_u8_lower/upper（Unicode 简单映射），
 * trim 只裁 ASCII 空白（中文原样保留），count_sub 是非重叠计数。
 *
 * 三条容易做错的：
 *   list_has 收的是「竖线分隔的一串」，不是数组：list_has("a|b|c", "b") -> 1
 *   take/drop 返回新数组，不动入参
 *   split_lines 对 "" 返回空数组，对 "\n" 返回一个空串（与 rt_strlines 一致）
 */

static ImpV pk_s_lower(ImpV *a, int n)
{
    size_t ls, ol = 0;
    const char *s;
    char *r;
    ImpV out;
    if (n < 1) return imp_v_nil();
    s = pk_str(a[0], &ls, "lower");
    r = imp_u8_lower(s, ls, &ol);
    if (!r) {
        pk_err("MemoryError", "E1013", "内存不足。", "分块处理。", "lower: 转换失败");
        return imp_v_nil();
    }
    out = imp_str_new(r, ol);
    free(r);
    return out;
}

static ImpV pk_s_upper(ImpV *a, int n)
{
    size_t ls, ol = 0;
    const char *s;
    char *r;
    ImpV out;
    if (n < 1) return imp_v_nil();
    s = pk_str(a[0], &ls, "upper");
    r = imp_u8_upper(s, ls, &ol);
    if (!r) {
        pk_err("MemoryError", "E1013", "内存不足。", "分块处理。", "upper: 转换失败");
        return imp_v_nil();
    }
    out = imp_str_new(r, ol);
    free(r);
    return out;
}

static int pk_ws_ch(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

static ImpV pk_s_trim(ImpV *a, int n)
{
    size_t ls, st = 0, en;
    const char *s;
    if (n < 1) return imp_v_nil();
    s = pk_str(a[0], &ls, "trim");
    en = ls;
    while (st < ls && pk_ws_ch(s[st])) st++;
    while (en > st && pk_ws_ch(s[en - 1])) en--;
    return imp_str_new(s + st, en - st);
}

/* pad_left：按字符数右对齐、左边补 pad（转调 strpad，同一实现） */
static ImpV pk_s_pad_left(ImpV *a, int n) { return pk_strpad(a, n); }

/* pad_right：右边补 pad，按字符数算宽度（多字节 pad 也照原样重复） */
static ImpV pk_s_pad_right(ImpV *a, int n)
{
    size_t ls, lch = 1, need, k, cur;
    const char *s, *ch = " ";
    char *buf;
    long long want;
    ImpV out;
    if (n < 2) return (n >= 1) ? a[0] : imp_str_new("", 0);
    s = pk_str(a[0], &ls, "pad_right");
    want = pk_i64(a[1], "pad_right");
    if (n > 2) ch = pk_str(a[2], &lch, "pad_right");
    if (lch == 0) { ch = " "; lch = 1; }
    cur = imp_str_len_cp(a[0]);
    if (want <= (long long)cur) return a[0];
    need = (size_t)want - cur;
    buf = (char *)malloc(ls + need * lch + 1);
    if (!buf) {
        pk_err("MemoryError", "E1013", "内存不足。", "减小宽度。", "pad_right: 申请 %lld 字节失败", (long long)(ls + need * lch + 1));
        return imp_v_nil();
    }
    memcpy(buf, s, ls);
    for (k = 0; k < need; k++) memcpy(buf + ls + k * lch, ch, lch);
    out = imp_str_new(buf, ls + need * lch);
    free(buf);
    return out;
}

/* split：同 strsplit（自举 rt_strsplit 与 python 的 split 是同一份实现） */
static ImpV pk_s_split(ImpV *a, int n) { return pk_strsplit(a, n); }

/* split_lines：按 \n 切、顺手去掉行尾 \r；"" → []，"a\n" → ["a"] */
static ImpV pk_s_split_lines(ImpV *a, int n)
{
    size_t ls, i = 0, st = 0;
    const char *s;
    ImpV out;
    if (n < 1) return imp_list_obj_new(0);
    s = pk_str(a[0], &ls, "split_lines");
    out = imp_list_obj_new(8);
    for (;;) {
        if (i == ls || s[i] == '\n') {
            size_t en = i;
            if (en > st && s[en - 1] == '\r') en--;
            if (i == ls && st == ls) break;
            imp_list_obj_push(out, imp_str_new(s + st, en - st));
            if (i == ls) break;
            st = i + 1;
        }
        i++;
    }
    return out;
}

/* count_sub：非重叠计数；空子串 → 0（与 rt_ex_count_sub 一致） */
static ImpV pk_s_count_sub(ImpV *a, int n)
{
    size_t ls, lu, i = 0;
    long long k = 0;
    const char *s, *u;
    if (n < 2) return imp_int_from_i64(0);
    s = pk_str(a[0], &ls, "count_sub");
    u = pk_str(a[1], &lu, "count_sub");
    if (lu == 0) return imp_int_from_i64(0);
    while (i + lu <= ls) {
        if (memcmp(s + i, u, lu) == 0) { k++; i += lu; }
        else i++;
    }
    return imp_int_from_i64(k);
}

/* list_has("a|b|c", "b")：竖线分隔的成员测试，返回 int 0/1 */
static ImpV pk_s_list_has(ImpV *a, int n)
{
    size_t ln, sn, i = 0;
    const char *l, *s;
    if (n < 2) return imp_int_from_i64(0);
    l = pk_str(a[0], &ln, "list_has");
    s = pk_str(a[1], &sn, "list_has");
    if (sn == 0) return imp_int_from_i64((ln == 0 || l[0] == 0x7c) ? 1 : 0);
    while (i < ln) {
        size_t st;
        while (i < ln && l[i] == 0x7c) i++;
        st = i;
        while (i < ln && l[i] != 0x7c) i++;
        if (i - st == sn && memcmp(l + st, s, sn) == 0) return imp_int_from_i64(1);
    }
    return imp_int_from_i64(0);
}

static ImpV pk_s_any(ImpV *a, int n)
{
    size_t i, cnt;
    if (n < 1 || !pk_is_list(a[0])) {
        PK_TYPE_ERR("any 需要数组。", "any([0, 1])", "any: 参数不是数组");
        return imp_v_nil();
    }
    cnt = imp_list_obj_len(a[0]);
    for (i = 0; i < cnt; i++) if (imp_v_truthy(imp_list_obj_get(a[0], i))) return imp_v_bool(1);
    return imp_v_bool(0);
}

static ImpV pk_s_all(ImpV *a, int n)
{
    size_t i, cnt;
    if (n < 1 || !pk_is_list(a[0])) {
        PK_TYPE_ERR("all 需要数组。", "all([1, 2])", "all: 参数不是数组");
        return imp_v_nil();
    }
    cnt = imp_list_obj_len(a[0]);
    for (i = 0; i < cnt; i++) if (!imp_v_truthy(imp_list_obj_get(a[0], i))) return imp_v_bool(0);
    return imp_v_bool(1);
}

/* enumerate(arr) → [[0, x0], [1, x1], …] */
static ImpV pk_s_enumerate(ImpV *a, int n)
{
    size_t i, cnt;
    ImpV out;
    if (n < 1 || !pk_is_list(a[0])) {
        PK_TYPE_ERR("enumerate 需要数组。", "enumerate([7, 8])", "enumerate: 参数不是数组");
        return imp_v_nil();
    }
    cnt = imp_list_obj_len(a[0]);
    out = imp_list_obj_new(cnt + 1);
    for (i = 0; i < cnt; i++) {
        ImpV row = imp_list_obj_new(2);
        imp_list_obj_push(row, imp_int_from_i64((long long)i));
        imp_list_obj_push(row, imp_list_obj_get(a[0], i));
        imp_list_obj_push(out, row);
    }
    return out;
}

/* take / drop：返回新数组，不动入参（自举 rt_ex_take / rt_ex_drop 同） */
static ImpV pk_s_take(ImpV *a, int n)
{
    long long lim = (n > 1) ? pk_lli(a[1], "take") : 0;
    size_t i, cnt;
    ImpV out;
    if (n < 1 || !pk_is_list(a[0])) return imp_list_obj_new(0);
    cnt = imp_list_obj_len(a[0]);
    out = imp_list_obj_new((size_t)(lim > 0 ? lim : 0) + 1);
    for (i = 0; i < cnt && (long long)i < lim; i++)
        imp_list_obj_push(out, imp_list_obj_get(a[0], i));
    return out;
}

static ImpV pk_s_drop(ImpV *a, int n)
{
    long long k = (n > 1) ? pk_lli(a[1], "drop") : 0;
    size_t i, cnt;
    ImpV out;
    if (n < 1 || !pk_is_list(a[0])) return imp_list_obj_new(0);
    if (k < 0) k = 0;
    cnt = imp_list_obj_len(a[0]);
    out = imp_list_obj_new(cnt + 1);
    for (i = (size_t)k; i < cnt; i++) imp_list_obj_push(out, imp_list_obj_get(a[0], i));
    return out;
}

/* ---------------- 随机 ---------------- */

/* 与自举同一套 rand()（MSVCRT 的 LCG）。序列不同，只保证同分布；
 * 对拍只看范围，不比具体数字（docs/后端一致表 已记）。 */
static int g_pk_seeded;

static void pk_seed_once(void)
{
    if (!g_pk_seeded) { srand((unsigned)time(NULL)); g_pk_seeded = 1; }
}

static double pk_rand01(void)
{
    pk_seed_once();
    return (double)rand() / ((double)RAND_MAX + 1.0);
}

static ImpV pk_seed(ImpV *a, int n)
{
    long long s = (n > 0) ? pk_i64(a[0], "seed") : 0;
    srand((unsigned)s);
    g_pk_seeded = 1;
    return imp_v_nil();
}

/* randi(lo, hi)：闭区间，两参数顺序反了自动换（与 rt_randi 一致） */
static ImpV pk_randi(ImpV *a, int n)
{
    long long lo, hi, range;
    if (n < 2) return imp_v_int(0);
    lo = pk_i64(a[0], "randi");
    hi = pk_i64(a[1], "randi");
    pk_seed_once();
    if (lo > hi) { long long t = lo; lo = hi; hi = t; }
    range = hi - lo + 1;
    if (range <= 0) return imp_int_from_i64(lo);
    return imp_int_from_i64(lo + (long long)(rand() % (unsigned long long)range));
}

/* randint(lo, hi)：同 randi（闭区间）。两个名字都留，因为两种写法脚本里都有。 */
static ImpV pk_randint(ImpV *a, int n)
{
    if (n < 2) return imp_v_int(0);
    return pk_randi(a, n);
}

/* randrange(start[, stop[, step]])：左闭右开，支持负 step（与 h_rand_range 一致） */
static ImpV pk_randrange(ImpV *a, int n)
{
    long long lo, hi, step, cnt, pick;
    if (n < 1) return imp_v_int(0);
    if (n == 1 || imp_v_is_nil(a[1])) { lo = 0; hi = pk_i64(a[0], "randrange"); step = 1; }
    else {
        lo = pk_i64(a[0], "randrange");
        hi = pk_i64(a[1], "randrange");
        step = (n > 2 && !imp_v_is_nil(a[2])) ? pk_i64(a[2], "randrange") : 1;
    }
    if (step == 0) {
        PK_VAL_ERR("randrange 的步长不能为 0。", "step 用 1 或 -1 这类非零整数。", "randrange: step = 0");
        return imp_v_nil();
    }
    if (step > 0) { if (hi <= lo) { PK_VAL_ERR("randrange 区间为空。", "让 stop > start。", "randrange(%lld, %lld, %lld): 空区间", lo, hi, step); return imp_v_nil(); } }
    else { if (hi >= lo) { PK_VAL_ERR("randrange 区间为空。", "负步长时让 stop < start。", "randrange(%lld, %lld, %lld): 空区间", lo, hi, step); return imp_v_nil(); } }
    cnt = step > 0 ? (hi - lo + step - 1) / step : (lo - hi + (-step) - 1) / (-step);
    if (cnt <= 0) {
        PK_VAL_ERR("randrange 区间为空。", "检查 start / stop / step。", "randrange: 可取值个数为 0");
        return imp_v_nil();
    }
    pick = (long long)(pk_rand01() * (double)cnt);
    if (pick >= cnt) pick = cnt - 1;
    return imp_int_from_i64(lo + pick * step);
}

/* random()：[0.0, 1.0) */
static ImpV pk_random(ImpV *a, int n) { (void)a; (void)n; return imp_v_double(pk_rand01()); }

/* gauss(mu, sigma)：Box-Muller。mu 缺省 0、sigma 缺省 1。 */
static ImpV pk_gauss(ImpV *a, int n)
{
    double mu = 0.0, sigma = 1.0, u1, u2;
    if (n > 0 && !imp_v_is_nil(a[0])) mu = (double)pk_i64(a[0], "gauss");
    if (n > 1 && !imp_v_is_nil(a[1])) sigma = (double)pk_i64(a[1], "gauss");
    u1 = pk_rand01();
    u2 = pk_rand01();
    if (u1 < 1e-12) u1 = 1e-12;
    return imp_v_double(mu + sigma * sqrt(-2.0 * log(u1)) * cos(6.283185307179586 * u2));
}

/* randstr(n)：字母数字池里取 n 个（与 rt_randstr 同一字符集） */
static ImpV pk_randstr(ImpV *a, int n)
{
    static const char pool[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    long long cnt;
    char *buf;
    long long k;
    ImpV out;
    if (n < 1) return imp_str_new("", 0);
    cnt = pk_i64(a[0], "randstr");
    if (cnt < 0) cnt = 0;
    buf = (char *)malloc((size_t)cnt + 1);
    if (!buf) {
        pk_err("MemoryError", "E1013", "内存不足。", "减小长度。", "randstr(%lld) 申请失败", cnt);
        return imp_v_nil();
    }
    pk_seed_once();
    for (k = 0; k < cnt; k++) buf[k] = pool[rand() % (sizeof(pool) - 1)];
    buf[cnt] = 0;
    out = imp_str_new(buf, (size_t)cnt);
    free(buf);
    return out;
}

/* choice(arr)：随机取一个；空数组返回 nil（与 rt_bi_choice 一致） */
static ImpV pk_choice(ImpV *a, int n)
{
    size_t cnt;
    if (n < 1 || !pk_is_list(a[0])) return imp_v_nil();
    cnt = imp_list_obj_len(a[0]);
    if (cnt == 0) return imp_v_nil();
    return imp_list_obj_get(a[0], (size_t)(pk_rand01() * (double)cnt));
}

/* choices(arr, k)：可重复抽 k 个，返回新数组 */
static ImpV pk_choices(ImpV *a, int n)
{
    long long k, i;
    size_t cnt;
    ImpV out;
    if (n < 1 || !pk_is_list(a[0]) || imp_list_obj_len(a[0]) == 0) {
        if (n >= 1 && pk_is_list(a[0]) && imp_list_obj_len(a[0]) == 0)
            PK_VAL_ERR("choices 的数组是空的。", "先放点元素。", "choices: 空数组");
        return imp_list_obj_new(0);
    }
    cnt = imp_list_obj_len(a[0]);
    k = (n > 1 && !imp_v_is_nil(a[1])) ? pk_i64(a[1], "choices") : 1;
    if (k < 0) k = 0;
    out = imp_list_obj_new((size_t)k);
    for (i = 0; i < k; i++)
        imp_list_obj_push(out, imp_list_obj_get(a[0], (size_t)(pk_rand01() * (double)cnt)));
    return out;
}

/* sample(arr, k)：不放回抽 k 个（部分 Fisher-Yates，不动原数组） */
static ImpV pk_sample(ImpV *a, int n)
{
    long long k, i;
    size_t cnt;
    ImpV out, work;
    if (n < 2 || !pk_is_list(a[0])) {
        PK_TYPE_ERR("sample 要 (数组, k)。", "sample([1,2,3], 2)", "sample: 参数不对");
        return imp_v_nil();
    }
    cnt = imp_list_obj_len(a[0]);
    k = pk_i64(a[1], "sample");
    if (k < 0 || k > (long long)cnt) {
        PK_VAL_ERR("sample 的 k 超出范围。", "让 0 <= k <= 数组长度。", "sample: k=%lld, len=%lld", k, (long long)cnt);
        return imp_v_nil();
    }
    work = pk_arrdup(a, 2);
    for (i = 0; i < k; i++) {
        size_t j = (size_t)i + (size_t)(pk_rand01() * (double)(cnt - (size_t)i));
        ImpV t;
        if (j >= cnt) j = cnt - 1;
        t = imp_list_obj_get(work, (size_t)i);
        imp_list_obj_set(work, (size_t)i, imp_list_obj_get(work, j));
        imp_list_obj_set(work, j, t);
    }
    out = imp_list_obj_new((size_t)k);
    for (i = 0; i < k; i++) imp_list_obj_push(out, imp_list_obj_get(work, (size_t)i));
    return out;
}

/* shuffle(arr)：原地洗牌，返回 none。
 * 自举侧这个名字走 random 模块派发（*out = v_null()），不是 rt_shuffle 的「返回自身」。
 * 两边以派发为准。 */
static ImpV pk_shuffle(ImpV *a, int n)
{
    size_t cnt, i;
    if (n < 1 || !pk_is_list(a[0])) return imp_v_nil();
    cnt = imp_list_obj_len(a[0]);
    for (i = cnt; i > 1; i--) {
        size_t j = (size_t)(pk_rand01() * (double)i);
        ImpV t;
        if (j >= i) j = i - 1;
        t = imp_list_obj_get(a[0], i - 1);
        imp_list_obj_set(a[0], i - 1, imp_list_obj_get(a[0], j));
        imp_list_obj_set(a[0], j, t);
    }
    return imp_v_nil();
}

/* ---------------- 时间 ---------------- */

/* now()：本地时间，格式与自举 rt_now 一字不差 */
static ImpV pk_now(ImpV *a, int n)
{
    time_t t = time(NULL);
    struct tm *lt = localtime(&t);
    char buf[64];
    (void)a; (void)n;
    if (!lt) return imp_str_new("", 0);
    strftime(buf, sizeof(buf), "%a %b %d %H:%M:%S %Y", lt);
    return imp_str_new_cstr(buf);
}

/* clock()：进程 CPU 秒（与自举 rt_clock 同口径，别拿它测墙钟） */
static ImpV pk_clock(ImpV *a, int n) { (void)a; (void)n; return imp_v_double((double)clock() / (double)CLOCKS_PER_SEC); }

/* monotonic()：单调墙钟秒，不受系统时间调整影响 */
static ImpV pk_monotonic(ImpV *a, int n) { (void)a; (void)n; return imp_v_double(imp_time_ms() / 1000.0); }

/* time()：Unix 秒（浮点，与自举一致） */
static ImpV pk_time(ImpV *a, int n) { (void)a; (void)n; return imp_v_double((double)time(NULL)); }

/* ctime([ts])：本地时间字符串，去掉尾部换行（与 h_time_ctime 一致） */
static ImpV pk_ctime(ImpV *a, int n)
{
    time_t t = (n > 0 && !imp_v_is_nil(a[0])) ? (time_t)pk_i64(a[0], "ctime") : time(NULL);
    const char *s = ctime(&t);
    size_t len;
    if (!s) return imp_str_new("", 0);
    len = strlen(s);
    if (len > 0 && s[len - 1] == '\n') len--;
    return imp_str_new(s, len);
}

/* sleep(sec)：秒（可小数）。与主表 sleep_ms 单位不同，这两个名字刻意分开。 */
static ImpV pk_sleep(ImpV *a, int n)
{
    double sec = (n > 0) ? (double)pk_i64(a[0], "sleep") : 0.0;
    if (sec > 0) {
#if defined(_WIN32)
        Sleep((DWORD)(sec * 1000.0));
#else
        struct timespec ts;
        ts.tv_sec = (time_t)sec;
        ts.tv_nsec = (long)((sec - (double)ts.tv_sec) * 1e9);
        nanosleep(&ts, NULL);
#endif
    }
    return imp_v_nil();
}

/* cpu_count()：逻辑核数 */
static ImpV pk_cpu_count(ImpV *a, int n)
{
    (void)a; (void)n;
#if defined(_WIN32)
    {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        return imp_v_int((int32_t)si.dwNumberOfProcessors);
    }
#else
    {
        long k = sysconf(_SC_NPROCESSORS_ONLN);
        return imp_v_int(k > 0 ? (int32_t)k : 0);
    }
#endif
}

/* ---------------- 派发表 ---------------- */

/* 排序 / 查找 / 摘要的实现放在「对外」段之前，派发表在它上面，先声明一下 */
static ImpV pk_sorted(ImpV *a, int n);
static ImpV pk_sorted_desc(ImpV *a, int n);
static ImpV pk_index_of(ImpV *a, int n);
static ImpV pk_hash(ImpV *a, int n);

/* ---------------- 输出段缓冲 sb*（7 个） ----------------
 *
 * 口径来源：impor/c_runtime.c 的 rt_sbadd / rt_sblen / rt_sbtrunc / rt_sbcut /
 * rt_sbins / rt_sbtext / rt_sbset，逐条对齐。
 *
 * 为什么必须有：bootstrap/imporc.impor 用 sb* 攒 C 源码段（追加摊还 O(1)、
 * 截断只改长度），代替 `s = s + x` 那种在几十万字符上退化成 O(n²) 的写法。
 * 这组内建原来只存在于**自举产物的 C 运行时**里，VM 侧一个都没有 ——
 * 于是自举编译器在 VM 上第 8204 行就 `NameError: sbtrunc`，永远跑不到后面。
 *
 * 口径细节：
 *   - 下标一律**字节偏移**，和 sblen 返回的字节数同一套（不是 strcut 的字符下标）。
 *   - 缓冲号只认 0/1，其它一律当 0（与 rt_sb_get 一致，不报错）。
 *   - 缓冲在 C 侧 malloc，不进 GC 堆：它是编译器自己的状态，不该被 gc() 收走。
 */
typedef struct { char *buf; size_t len; size_t cap; } PkSb;
static PkSb g_pk_sb[2];

static PkSb *pk_sb_of(ImpV v)
{
    long long k = pk_i64(v, "sb");
    if (k < 0 || k > 1) k = 0;
    return &g_pk_sb[k];
}

static int pk_sb_grow(PkSb *b, size_t need)
{
    size_t nc;
    char *nb;
    if (b->cap >= need) return 0;
    nc = b->cap ? b->cap : 16384;
    while (nc < need) nc *= 2;
    nb = (char *)realloc(b->buf, nc);
    if (!nb) return -1;
    b->buf = nb;
    b->cap = nc;
    return 0;
}

static ImpV pk_sbadd(ImpV *a, int n)
{
    PkSb *b;
    const char *s;
    size_t len;
    if (n < 2) {
        PK_VAL_ERR("sbadd 要 (缓冲号, 字符串) 两个参数。", "写成 sbadd(0, \"x\")。", "sbadd() 参数不足");
        return imp_v_nil();
    }
    b = pk_sb_of(a[0]);
    s = pk_str(a[1], &len, "sbadd");
    if (len == 0) return imp_v_int((int32_t)b->len);
    if (pk_sb_grow(b, b->len + len + 1)) {
        PK_VAL_ERR("缓冲扩容失败：内存不够。", "把大段文本分多次 flush 出去。", "sbadd() realloc 失败");
        return imp_v_nil();
    }
    memcpy(b->buf + b->len, s, len);
    b->len += len;
    b->buf[b->len] = '\0';
    return imp_v_int((int32_t)b->len);
}

static ImpV pk_sblen(ImpV *a, int n)
{
    (void)n;
    if (n < 1) return imp_v_int(0);
    return imp_v_int((int32_t)pk_sb_of(a[0])->len);
}

static ImpV pk_sbtrunc(ImpV *a, int n)
{
    PkSb *b;
    long long k;
    if (n < 2) {
        PK_VAL_ERR("sbtrunc 要 (缓冲号, 长度) 两个参数。", "写成 sbtrunc(0, 0) 清空。", "sbtrunc() 参数不足");
        return imp_v_nil();
    }
    b = pk_sb_of(a[0]);
    k = pk_i64(a[1], "sbtrunc");
    if (k < 0) k = 0;
    if ((size_t)k < b->len) {
        b->len = (size_t)k;
        if (b->buf) b->buf[b->len] = '\0';
    }
    return imp_v_int((int32_t)b->len);
}

static ImpV pk_sbcut(ImpV *a, int n)
{
    PkSb *b;
    long long x, y;
    if (n < 3) {
        PK_VAL_ERR("sbcut 要 (缓冲号, 起, 止) 三个参数。", "写成 sbcut(0, 0, sblen(0)) 取全文。", "sbcut() 参数不足");
        return imp_str_new("", 0);
    }
    b = pk_sb_of(a[0]);
    x = pk_i64(a[1], "sbcut");
    y = pk_i64(a[2], "sbcut");
    if (x < 0) x = 0;
    if (y > (long long)b->len) y = (long long)b->len;
    if (x >= y) return imp_str_new("", 0);
    return imp_str_new(b->buf + x, (size_t)(y - x));
}

static ImpV pk_sbins(ImpV *a, int n)
{
    PkSb *b;
    long long p;
    const char *s;
    size_t len;
    if (n < 3) {
        PK_VAL_ERR("sbins 要 (缓冲号, 位置, 字符串) 三个参数。", "写成 sbins(0, sblen(0), \"x\")。", "sbins() 参数不足");
        return imp_v_nil();
    }
    b = pk_sb_of(a[0]);
    p = pk_i64(a[1], "sbins");
    s = pk_str(a[2], &len, "sbins");
    if (len == 0) return imp_v_int((int32_t)b->len);
    if (p < 0) p = 0;
    if ((size_t)p > b->len) p = (long long)b->len;
    if (pk_sb_grow(b, b->len + len + 1)) {
        PK_VAL_ERR("缓冲扩容失败：内存不够。", "分段插入，别一次性插很大的串。", "sbins() realloc 失败");
        return imp_v_nil();
    }
    memmove(b->buf + p + len, b->buf + p, b->len - (size_t)p);
    memcpy(b->buf + p, s, len);
    b->len += len;
    b->buf[b->len] = '\0';
    return imp_v_int((int32_t)b->len);
}

static ImpV pk_sbtext(ImpV *a, int n)
{
    PkSb *b;
    if (n < 1) return imp_str_new("", 0);
    b = pk_sb_of(a[0]);
    if (b->len == 0 || !b->buf) return imp_str_new("", 0);
    return imp_str_new(b->buf, b->len);
}

static ImpV pk_sbset(ImpV *a, int n)
{
    PkSb *b;
    const char *s;
    size_t len;
    if (n < 2) {
        PK_VAL_ERR("sbset 要 (缓冲号, 字符串) 两个参数。", "写成 sbset(0, \"abc\")。", "sbset() 参数不足");
        return imp_v_nil();
    }
    b = pk_sb_of(a[0]);
    s = pk_str(a[1], &len, "sbset");
    if (pk_sb_grow(b, len + 1)) {
        PK_VAL_ERR("缓冲扩容失败：内存不够。", "别一次性塞过大的串。", "sbset() realloc 失败");
        return imp_v_nil();
    }
    if (len) memcpy(b->buf, s, len);
    b->len = len;
    if (b->buf) b->buf[b->len] = '\0';
    return imp_v_int((int32_t)b->len);
}

/* ---------------- 进程（1 个） ----------------
 *
 * system(cmd)：起一个子进程、等它跑完、返回退出码。语义对齐 impor/c_runtime.c 的
 * rt_system —— 统一经 cmd.exe /c 转发，于是 .bat/.cmd 和 echo/cd/set 这类 cmd 内建
 * 命令都能跑（CreateProcessW 直调只能跑 PE，自举链当年就是卡在这）。
 *
 * 谁在依赖它：bootstrap/imporc.impor 的 build / run / --lib 三条收尾路全压在这一个
 * 内建上。5.19 之前 VM 没有它，`imp.exe imporc.impor build x.impor` 一定在
 * 「第 8442 行: NameError: system [E1008]」停下 —— 自举编译器改用 VM 跑的那天起，
 * 这条链就是断的，只是 check 模式提前 exit(0) 掩盖了它。
 *
 * 能力档位：这是「能起任意进程」的口子，和 filewrite 同属高危。CLI 里默认给；
 * imp_embed 的宿主若要跑不可信 AST，应在沙箱策略里把它关掉（见 imp_embed.h）。
 */
static ImpV pk_system(ImpV *a, int n)
{
    const char *cmd;
    if (n < 1 || !pk_is_str(a[0])) {
        PK_TYPE_ERR("system() 要一个命令行字符串。", "写成 system(\"dir\") 这样。",
                    "system() 的第 1 个参数不是字符串");
        return imp_v_int(-1);
    }
    cmd = pk_str(a[0], NULL, "system");
    if (!cmd || !cmd[0]) return imp_v_int(0);
    fflush(stdout);
    fflush(stderr);
#if defined(_WIN32)
    {
        wchar_t w[8192];
        int need = MultiByteToWideChar(65001 /* CP_UTF8；tcc 的精简 windows.h 没有这个宏 */, 0, cmd, -1, NULL, 0);
        if (need <= 0) return imp_v_int(-1);
        /* 超长宁可失败也不截断执行：截断后的命令行可能语义完全不同。 */
        if (need > (int)(sizeof(w) / sizeof(w[0]))) return imp_v_int(-1);
        MultiByteToWideChar(65001, 0, cmd, -1, w, need);
        return imp_v_int((int32_t)_wsystem(w));
    }
#else
    return imp_v_int((int32_t)system(cmd));
#endif
}

typedef ImpV (*PkFn)(ImpV *, int);

static const PkFn g_pk_fn[] = {
    pk_exedir, pk_filecat, pk_filelines, pk_filelist, pk_filemkdir, pk_filemv,
    pk_filereadb, pk_filewriteb, pk_filewritebytes,
    pk_strcount, pk_strend, pk_strfind, pk_strftime, pk_strjoin,
    pk_strlines, pk_strpad, pk_strreplace, pk_strsplit, pk_strstart,
    pk_arrappend, pk_arrcount, pk_arrdup, pk_arrfill, pk_arrfind,
    pk_arrinsert, pk_arrpop, pk_arrremove, pk_arrrev, pk_arrsort,
    pk_choice, pk_choices, pk_gauss, pk_randi, pk_randint,
    pk_random, pk_randrange, pk_randstr, pk_sample, pk_seed, pk_shuffle,
    pk_clock, pk_cpu_count, pk_ctime, pk_monotonic, pk_now, pk_sleep, pk_time,
    pk_m_fabs, pk_m_fmod, pk_m_trunc, pk_m_copysign, pk_m_degrees, pk_m_radians,
    pk_m_gcd, pk_m_lcm, pk_m_factorial, pk_m_comb, pk_m_perm, pk_m_isqrt,
    pk_m_prod, pk_m_fsum, pk_m_dist, pk_m_isclose, pk_m_isfinite, pk_m_isinf, pk_m_isnan,
    pk_m_sign, pk_m_clamp, pk_m_lerp, pk_m_distance,
    pk_m_modf, pk_m_frexp, pk_m_nextafter, pk_m_remainder, pk_m_ulp, pk_m_ldexp,
    pk_m_log1p, pk_m_expm1, pk_m_sinh, pk_m_cosh, pk_m_tanh, pk_m_asinh, pk_m_acosh, pk_m_atanh,
    pk_m_sum_arr, pk_m_max_arr, pk_m_min_arr, pk_m_max_index, pk_m_min_index,
    pk_s_lower, pk_s_upper, pk_s_trim, pk_s_pad_left, pk_s_pad_right,
    pk_s_split, pk_s_split_lines, pk_s_count_sub, pk_s_list_has,
    pk_s_any, pk_s_all, pk_s_enumerate, pk_s_take, pk_s_drop,
    pk_sorted, pk_sorted_desc, pk_index_of, pk_hash,
    pk_sbadd, pk_sblen, pk_sbtrunc, pk_sbcut, pk_sbins, pk_sbtext, pk_sbset,
    pk_system
};

/* 两张表必须一样长：错位一项就等于把 filemv 当 strcount 跑，且不报错。
 * 用 sizeof 比，编译期就能拦住。 */
typedef char g_pk_fn_count_check[(sizeof(g_pk_fn) / sizeof(g_pk_fn[0]) ==
                                  sizeof(g_pk_names) / sizeof(g_pk_names[0])) ? 1 : -1];

/* ---------------- 排序 / 查找 / 摘要（4 个） ----------------
 *
 * 对齐 impor/c_runtime.c：
 *   sorted / sorted_desc → rt_arrsort（返回**新数组**，稳定归并，不动入参）
 *   index_of             → rt_ex_index_of（字符串给码点索引，数组给值相等索引，找不到 -1）
 *   hash                 → rt_hash（MD5(str(v)) 的小写十六进制 32 位）
 *
 * 比较口径照 rt_cmp_sort，不用本地 pk_cmp：
 *   自举的 rt_cmp_i 里 bool 一律不可比（连两个 bool 都不可比），落到
 *   to_str 之后按字节比 —— 也就是 sorted([true, 1]) 里 true 当成 "true"。
 *   pk_cmp 是「bool 当 0/1」，两者对混排数组给出不同顺序，所以另写一份。
 */

static int pk_cmp_sort(ImpV x, ImpV y)
{
    /* 1. 自举 rt_cmp_i 能直接比的三类：str/str、num/num、nil/nil（其余都不可比） */
    if (!imp_v_is_bool(x) && !imp_v_is_bool(y)) {
        if (pk_is_str(x) && pk_is_str(y)) {
            size_t lx = imp_str_bytes(x), ly = imp_str_bytes(y);
            size_t m = lx < ly ? lx : ly;
            int c = m ? memcmp(imp_str_data(x), imp_str_data(y), m) : 0;
            if (c) return c < 0 ? -1 : 1;
            return (lx < ly) ? -1 : (lx > ly ? 1 : 0);
        }
        if (imp_v_is_number(x) && imp_v_is_number(y)) {
            int64_t a = 0, b = 0;
            if (imp_int_fits_i64(x, &a) && imp_int_fits_i64(y, &b))
                return a < b ? -1 : (a > b ? 1 : 0);
            {
                double da = imp_v_as_double(x), db = imp_v_as_double(y);
                return da < db ? -1 : (da > db ? 1 : 0);
            }
        }
        if (imp_v_is_nil(x) && imp_v_is_nil(y)) return 0;
    }
    /* 2. 兜底：rt_cmp_sort 的 strcmp(rt_tostr(a), rt_tostr(b)) */
    {
        ImpV sx = imp_vm_str_of(x), sy = imp_vm_str_of(y);
        const char *sa = imp_str_data(sx), *sb = imp_str_data(sy);
        int d = strcmp(sa ? sa : "", sb ? sb : "");
        return d < 0 ? -1 : (d > 0 ? 1 : 0);
    }
}

static void pk_msort2(ImpV *buf, ImpV *tmp, size_t lo, size_t hi)
{
    size_t mid, i, j, k;
    if (hi - lo < 2) return;
    mid = lo + (hi - lo) / 2;
    pk_msort2(buf, tmp, lo, mid);
    pk_msort2(buf, tmp, mid, hi);
    i = lo; j = mid; k = lo;
    while (i < mid && j < hi) {
        if (pk_cmp_sort(buf[j], buf[i]) < 0) tmp[k++] = buf[j++];
        else tmp[k++] = buf[i++];
    }
    while (i < mid) tmp[k++] = buf[i++];
    while (j < hi) tmp[k++] = buf[j++];
    for (k = lo; k < hi; k++) buf[k] = tmp[k];
}

static ImpV pk_sorted_impl(ImpV *a, int n, int desc)
{
    size_t cnt, k;
    ImpV out;
    ImpV *buf, *tmp;
    ImpV src;
    if (n < 1) return imp_list_obj_new(0);
    src = a[0];
    /* 字典按 key 排序（与自举后端 c_runtime.c 的 rt_std_extra("sorted") 同口径）：
       调用方常写 sorted(pk) 直接拿字典，手写 .keys() 不该是必须的 */
    if (imp_v_is_ptr(src) && imp_obj_type(src) == IMP_OT_DICT) {
        ImpDictO *D = (ImpDictO *)imp_v_as_ptr(src);
        ImpV keys = imp_list_obj_new(8);
        size_t cursor = 0, klen;
        const char *kk;
        int64_t val;
        if (D) {
            while (imp_dict_iter(&D->d, &cursor, &kk, &klen, &val))
                imp_list_obj_push(keys, imp_str_new(kk, klen));
        }
        src = keys;
    }
    if (!pk_is_list(src)) {
        PK_TYPE_ERR("sorted 要一个数组。", "传数组，例如 sorted([3, 1, 2])。",
                    "sorted() 拿到的是 %s，不是数组", imp_obj_type_name(src));
        return imp_v_nil();
    }
    cnt = imp_list_obj_len(src);
    out = imp_list_obj_new(cnt);
    if (cnt == 0) return out;
    buf = (ImpV *)malloc(sizeof(ImpV) * cnt);
    tmp = (ImpV *)malloc(sizeof(ImpV) * cnt);
    if (!buf || !tmp) {
        free(buf); free(tmp);
        pk_err("MemoryError", "E1013", "内存不足。", "分块排序，或把 --max-alloc 调大。",
               "sorted: 申请 %lld 字节失败", (long long)(sizeof(ImpV) * cnt * 2));
        return imp_v_nil();
    }
    for (k = 0; k < cnt; k++) buf[k] = imp_list_obj_get(src, k);
    pk_msort2(buf, tmp, 0, cnt);
    if (desc) for (k = cnt; k > 0; k--) imp_list_obj_push(out, buf[k - 1]);
    else      for (k = 0; k < cnt; k++) imp_list_obj_push(out, buf[k]);
    free(buf);
    free(tmp);
    return out;
}

static ImpV pk_sorted(ImpV *a, int n)      { return pk_sorted_impl(a, n, 0); }
static ImpV pk_sorted_desc(ImpV *a, int n) { return pk_sorted_impl(a, n, 1); }

/* index_of(a, x)：字符串给**码点**索引（不是字节），数组给值相等索引，找不到 -1 */
static ImpV pk_index_of(ImpV *a, int n)
{
    if (n < 2) return imp_int_from_i64(-1);
    if (pk_is_str(a[0])) {
        size_t lc, nl, k, bl;
        const char *nd, *body;
        if (!pk_is_str(a[1])) return imp_int_from_i64(-1);
        lc = imp_str_len_cp(a[0]);
        nl = imp_str_bytes(a[1]);
        bl = imp_str_bytes(a[0]);
        nd = imp_str_data(a[1]);
        body = imp_str_data(a[0]);
        if (nl == 0) return imp_int_from_i64(0);   /* strstr("") 返回串首 */
        for (k = 0; k < lc; k++) {
            size_t off = imp_str_byte_off(a[0], k);
            if (off + nl > bl) break;
            if (memcmp(body + off, nd, nl) == 0) return imp_int_from_i64((long long)k);
        }
        return imp_int_from_i64(-1);
    }
    if (pk_is_list(a[0])) {
        size_t cnt = imp_list_obj_len(a[0]), k;
        for (k = 0; k < cnt; k++)
            if (imp_v_equal(imp_list_obj_get(a[0], k), a[1]))
                return imp_int_from_i64((long long)k);
    }
    return imp_int_from_i64(-1);
}

/* hash(v)：MD5(str(v)) 的 32 位小写十六进制，与自举 rt_hash / hashlib.md5 一致。
 * K 表现算（floor(|sin(i+1)| * 2^32)），不手抄常量。 */
typedef struct { unsigned int st[4]; unsigned long long len; } PkMd5;
static unsigned int pk_md5_K[64];
static int pk_md5_K_ready = 0;

static unsigned int pk_md5_rotl(unsigned int x, int c)
{
    return (unsigned int)((x << c) | (x >> (32 - c)));
}

static void pk_md5_block(PkMd5 *m, const unsigned char *p)
{
    static const int S[64] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20, 5,  9, 14, 20,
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
        if (i < 16)      { f = (b & c) | (~b & d);           g = i; }
        else if (i < 32) { f = (d & b) | (~d & c);           g = (5 * i + 1) % 16; }
        else if (i < 48) { f = b ^ c ^ d;                    g = (3 * i + 5) % 16; }
        else             { f = c ^ (b | ~d);                 g = (7 * i) % 16; }
        {
            unsigned int t = d;
            d = c; c = b;
            b = b + pk_md5_rotl(a + f + pk_md5_K[i] + M[g], S[i]);
            a = t;
        }
    }
    m->st[0] += a; m->st[1] += b; m->st[2] += c; m->st[3] += d;
}

static ImpV pk_hash(ImpV *a, int n)
{
    const unsigned char *p;
    unsigned long long total, remain, bits;
    PkMd5 m;
    unsigned char pad[128];
    size_t rest, padlen, off;
    char out[33];
    static const char *hexd = "0123456789abcdef";
    int i, j;
    ImpV sv;
    if (n < 1) return imp_str_new("", 0);
    sv = imp_vm_str_of(a[0]);
    p = (const unsigned char *)imp_str_data(sv);
    if (!p) p = (const unsigned char *)"";
    /* 与自举 rt_hash 同一口径：按 C 串长度算（遇到 \0 就截断） */
    total = (unsigned long long)strlen((const char *)p);
    if (!pk_md5_K_ready) {
        for (i = 0; i < 64; i++)
            pk_md5_K[i] = (unsigned int)(4294967296.0 * fabs(sin((double)(i + 1))));
        pk_md5_K_ready = 1;
    }
    m.st[0] = 0x67452301u; m.st[1] = 0xefcdab89u;
    m.st[2] = 0x98badcfeu; m.st[3] = 0x10325476u;
    m.len = total;
    remain = total;
    while (remain >= 64) { pk_md5_block(&m, p); p += 64; remain -= 64; }
    rest = (size_t)remain;
    memset(pad, 0, sizeof(pad));
    memcpy(pad, p, rest);
    pad[rest] = 0x80;
    padlen = (rest + 9 <= 64) ? 64 : 128;
    bits = total * 8ULL;
    for (j = 0; j < 8; j++) pad[padlen - 8 + j] = (unsigned char)((bits >> (8 * j)) & 0xFF);
    for (off = 0; off < padlen; off += 64) pk_md5_block(&m, pad + off);
    for (i = 0; i < 4; i++)
        for (j = 0; j < 4; j++) {
            unsigned char byte = (unsigned char)((m.st[i] >> (8 * j)) & 0xFF);
            out[i * 8 + j * 2] = hexd[byte >> 4];
            out[i * 8 + j * 2 + 1] = hexd[byte & 15];
        }
    out[32] = '\0';
    return imp_str_new(out, 32);
}

/* ---------------- 对外 ---------------- */

void imp_bi_pack_set_err(ImpBiPackErr fn) { g_pk_err = fn; }

void imp_bi_pack_init(void)
{
    int i;
    if (g_pk_ready) return;
    for (i = 0; i < PK_COUNT; i++) {
        ImpFunc *f;
        g_pk_val[i] = imp_v_nil();
        imp_gc_add_root(&g_pk_val[i]);
        f = imp_func_new(g_pk_names[i], 0);
        if (!f) continue;
        f->bi = (int16_t)(IMP_BI_PACK_BASE + i);
        g_pk_val[i] = imp_func_value(f);
    }
    g_pk_ready = 1;
}

int imp_bi_pack_lookup(const char *name, size_t len)
{
    int i;
    for (i = 0; i < PK_COUNT; i++) {
        size_t n = strlen(g_pk_names[i]);
        if (n == len && memcmp(g_pk_names[i], name, len) == 0) return i;
    }
    return -1;
}

ImpV imp_bi_pack_value(int id)
{
    if (id < 0 || id >= PK_COUNT) return imp_v_nil();
    return g_pk_val[id];
}

ImpV imp_bi_pack_call(int id, ImpV *args, int argc)
{
    int save;
    ImpV r;
    if (id < 0 || id >= PK_COUNT) return imp_v_nil();
    save = imp_gc_defer_save();
    r = g_pk_fn[id](args, argc);
    imp_gc_defer_restore(save);
    return r;
}

const char *imp_bi_pack_name(int id)
{
    if (id < 0 || id >= PK_COUNT) return NULL;
    return g_pk_names[id];
}

int imp_bi_pack_count(void) { return PK_COUNT; }

