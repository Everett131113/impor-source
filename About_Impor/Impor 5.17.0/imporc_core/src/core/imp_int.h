/* imp_int.h —— ImporC 核心 · 任意精度整数
 *
 * 为什么需要它：`2**64` 在 double 里是 18446744073709551616.0，看着对，
 * 但 `2**64 + 1 == 2**64` 就变成真的了；`(2**64) % 3` 直接错。Python 之所以
 * 能当脚本语言的「数值计算默认答案」，就是因为整数是无界的。这是个正确性
 * 问题，不是性能问题 —— 所以再快也得有。
 *
 * 表示：符号 + 幅值（sign-magnitude），limb 是 32 位，小端序。
 *   * 用 32 位而不是 64 位：乘法中间量 32×32 正好装进 uint64，不用 128 位类型；
 *     代价是 limb 数多一倍，但所有主流实现（包括 CPython 的 30 位方案）都在
 *     这个数量级上。
 *   * 规范化：最高位 limb 非零；零的 len=0、sign=0。任何比较、转字符串入口
 *     都假定输入已规范化 —— 我们所有构造函数都保证这一点。
 *   * 一次分配：limb 数组接在包头后面，跟字符串一样。大整数大多用完就死，
 *     分两次分配只会多一次 cache miss 和一次释放。
 *
 * 与值层的关系：值层（imp_value.h）不能 include 本文件（会循环依赖），
 * 所以它通过 imp_num_hooks 这组函数指针向上「问」大整数怎么算。
 * imp_int_init() 负责把钩子装上 —— 没装之前，溢出退化成 double（旧行为）。
 */
#ifndef IMP_INT_H
#define IMP_INT_H

#include <stddef.h>
#include <stdint.h>

#include "imp_gc.h"
#include "imp_value.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t len;     /* limb 个数，0 表示零 */
    uint32_t sign;    /* 0 = 非负，1 = 负；零的 sign 恒为 0 */
    uint32_t limb[1]; /* 紧跟其后，len 个 uint32，小端序 */
} ImpBig;

#define IMP_BIG_HDR ((size_t)offsetof(ImpBig, limb))
/* 单个大整数最多这么多个 limb（约 6400 万位十进制），防止构造式攻击吃满内存 */
#define IMP_BIG_MAX_LIMBS 2000000u

/* 注册 IMP_OT_INT 的 GC 回调并装上值层钩子；进程启动调用一次 */
void imp_int_init(void);

/* ---------------- 构造 ---------------- */

ImpV imp_int_from_i64(int64_t x);            /* 能塞立即数就塞，否则建对象 */
ImpV imp_int_from_u64(uint64_t x);
ImpV imp_int_from_double(double d);          /* 截断取整，与 Python int() 一致 */
ImpV imp_int_from_str(const char *s, size_t len, int base); /* 非法字符返回 nil */
ImpV imp_int_zero(void);

/* ---------------- 查询 ---------------- */

int      imp_int_is_big(ImpV v);             /* 是不是堆上的大整数 */
int      imp_int_is_any(ImpV v);             /* 是不是（立即数或大）整数 */
ImpBig  *imp_int_big(ImpV v);                /* 不是大整数返回 NULL */
int      imp_int_sign(ImpV v);               /* -1 / 0 / 1 */
int      imp_int_fits_i32(ImpV v, int32_t *out);
int      imp_int_fits_i64(ImpV v, int64_t *out);
double   imp_int_to_double(ImpV v);
uint32_t imp_int_bit_length(ImpV v);
/* Python int.bit_count() */
uint32_t imp_int_bit_count(ImpV v);

/* 转字符串。buf 不够时返回所需长度（含结尾 NUL），不写入 */
size_t imp_int_to_str(ImpV v, char *buf, size_t cap);
/* 分配一块字符串返回，调用方 free；失败返回 NULL */
char  *imp_int_strdup(ImpV v);

/* ---------------- 运算（全部返回新值） ---------------- */

ImpV imp_int_add(ImpV a, ImpV b);
ImpV imp_int_sub(ImpV a, ImpV b);
ImpV imp_int_mul(ImpV a, ImpV b);
ImpV imp_int_divmod(ImpV a, ImpV b, ImpV *rem);   /* 向下取整除法 + 余数 */
ImpV imp_int_floordiv(ImpV a, ImpV b);
ImpV imp_int_mod(ImpV a, ImpV b);
ImpV imp_int_truediv(ImpV a, ImpV b);             /* 总是 double */
ImpV imp_int_neg(ImpV a);
ImpV imp_int_abs(ImpV a);
ImpV imp_int_pow(ImpV a, ImpV b);                 /* 指数必须非负整数 */
ImpV imp_int_shl(ImpV a, ImpV b);
ImpV imp_int_shr(ImpV a, ImpV b);
ImpV imp_int_and(ImpV a, ImpV b);
ImpV imp_int_or(ImpV a, ImpV b);
ImpV imp_int_xor(ImpV a, ImpV b);
ImpV imp_int_invert(ImpV a);

/* 比较：返回 -1/0/1；任一操作数不是数时返回 2（不可比） */
int  imp_int_cmp(ImpV a, ImpV b);

/* 与 C 代码互操作：把大整数内容拷出来（cap 不足返回所需的 limb 数） */
size_t imp_int_export(ImpV v, uint32_t *dst, size_t cap, int *sign);

#ifdef __cplusplus
}
#endif
#endif /* IMP_INT_H */