/* imp_ffi.h —— 原生 VM 的通用 FFI 层（Windows x64 / Linux x64）
 *
 * 与自举侧 impor/c_runtime.c 的 rt_ffi_call 同契约：
 *   类型名 → 参数类别（整数 / cstr / double），整数与浮点不可混用（同一口子两边都拒），
 *   参数上限 6，返回值按名字分档（int 32 位 / int64 宽 / double / void / bool / cstr）。
 *
 * 白名单不是"编译期常量"，而是与自举侧同一份 `.impor/ffi_allow.json`
 * （文件名子串/相等匹配），另外内置 sqlite3 三个名字：std.db 是发行自带的数据层，
 * 不该让用户为了跑数据库先写一份清单。
 *
 * 缓冲区：ffi_alloc 返回**真地址**（与自举侧一致，不是槽号），登记进 128 项表，
 * ffi_read_* / ffi_write_* 只接受登记过的地址 —— 任意地址读写留给 std.mem 的 mem_get8。
 */
#ifndef IMP_FFI_H
#define IMP_FFI_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 参数类别：与 rt_ffi_kind 一一对应 */
enum {
    IMP_FFI_ARG_INT    = 1,   /* int/int32/int64/bool/addr/ptr/void* … */
    IMP_FFI_ARG_CSTR   = 2,   /* cstr/str/string */
    IMP_FFI_ARG_DOUBLE = 3    /* float/double/f64 */
};

/* 返回类别 */
enum {
    IMP_FFI_RET_VOID   = 0,
    IMP_FFI_RET_INT    = 1,   /* C 的 int：32 位原型 */
    IMP_FFI_RET_I64    = 2,   /* int64/ptr/addr/long */
    IMP_FFI_RET_DOUBLE = 3,
    IMP_FFI_RET_CSTR   = 4,
    IMP_FFI_RET_BOOL   = 5
};

typedef struct {
    int         kind;   /* IMP_FFI_ARG_* */
    int64_t     i;      /* kind==INT：整数/地址 */
    double      d;      /* kind==DOUBLE */
    const char *s;      /* kind==CSTR：UTF-8 字符串 */
} ImpFfiArg;

/* 类型名解析（不认识返回 0） */
int imp_ffi_arg_kind(const char *tname);
int imp_ffi_ret_kind(const char *tname);

/* 是不是白名单里的库（按 basename 比对，大小写不敏感） */
int imp_ffi_allowed(const char *lib);

/* 调一次。成功返回 1；失败返回 0 并往 err 里写原因。*/
int imp_ffi_call(const char *lib, const char *fn,
                 const ImpFfiArg *args, int argc, int ret_kind,
                 int64_t *ri, double *rd, const char **rs,
                 char *err, int errlen);

/* 受控缓冲区（返回真地址；0 = 失败） */
int64_t imp_ffi_alloc(int64_t bytes);
int64_t imp_ffi_alloc_str(const char *s);
int     imp_ffi_buffer_size(int64_t addr, int64_t *out);
int     imp_ffi_read(int64_t addr, int64_t off, void *dst, int64_t n);
int     imp_ffi_write(int64_t addr, int64_t off, const void *src, int64_t n);
int     imp_ffi_count(void);

/* 打开库 / 释放缓冲区（与自举侧 ffi_open / ffi_free / ffi_reset 对齐）
 * imp_ffi_open 返回：1 已加载，0 不在白名单，-1 加载失败（err 里是系统原因） */
int     imp_ffi_open(const char *path, char *err, int errlen);
int     imp_ffi_free(int64_t addr);
int     imp_ffi_reset(void);

/* std/mem 用：任意已提交地址的单字节读写（不做表校验，addr==0 拒绝） */
int imp_ffi_mem_get8(int64_t addr, int *out);
int imp_ffi_mem_put8(int64_t addr, int v);

/* 把已提交地址当 C 字符串读（NULL → 空串） */
const char *imp_ffi_str_at(int64_t addr);

#ifdef __cplusplus
}
#endif

#endif /* IMP_FFI_H */
