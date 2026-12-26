/* imp_value.h —— ImporC 核心 · 值的表示（NaN-boxing）
 *
 * 一个值永远是 8 字节（uint64_t）：
 *
 *   位 63..51 不是全 1  →  这是一个 double（原样存放 IEEE-754 位，
 *                          为了让「非 double」的判断只剩一次与运算）
 *   位 63..51 全 1 (0xFFF8) →  带标签的值：
 *                          位 49..47 = tag，位 46..47 = payload
 *
 *   tag 0 = 堆对象指针   1 = int32    2 = bool
 *   tag 3 = nil          4 = undefined
 *   tag 5 = 大整数指针（指向 ImpBig，tag 单独一个值是为了让判定只比一次）
 *
 * 为什么这么做：动态语言慢的两大来源是「每次运算都装箱」和「每个值都过堆」。
 * NaN-boxing 之后，`a + b` 在两边都是 int32/double 时完全不碰堆，
 * 值和指针传参都只占一个寄存器 —— 这是 LuaJIT、JavaScriptCore 的做法。
 *
 * 代价（必须写在这）：
 *   * 指针只能用 47 位，所以对象地址必须 < 2^47（用户态地址天然满足）。
 *   * 所有 NaN 必须归一成同一个静默 NaN 位型，否则会被误判成带标签的值。
 *   * 立即数整数只放得下 int32（47 位里要留 tag 与符号位，实测 int32 是最优
 *     平衡：99% 的循环变量和下标都在这个范围内，而超出就走大整数对象）。
 *
 * 大整数的接入方式：值层不 include imp_int.h（会循环依赖），而是通过
 * imp_num_hooks 里的函数指针向上询问。imp_int_init() 装上钩子之前，
 * 所有超出 int32 的整数退化成 double（P1 的旧行为）；装上之后是精确值。
 */
#ifndef IMP_VALUE_H
#define IMP_VALUE_H

#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t ImpV;

#define IMP_NAN_SPACE   0xFFF8000000000000ULL   /* 高 13 位全 1 */
#define IMP_TAG_SHIFT   47
#define IMP_TAG_BITS    0x7ULL
#define IMP_PAYLOAD     0x00007FFFFFFFFFFFULL   /* 47 位 */

/* 47 位全用上：1 位符号 + 46 位数值，范围 ±7.03e13
 * 以前只用了低 32 位，累加器一过 2^31 就升大整数（约 530 ns/次），
 * 而 payload 本来就摆得下 47 位，纯属浪费。 */
#define IMP_INT_MIN     (-70368744177664LL)               /* -2^46 */
#define IMP_INT_MAX     ( 70368744177663LL)               /*  2^46-1 */
#define IMP_INT_BIAS    ( 70368744177664LL)               /*  2^46：payload 存「值 + 偏置」 */
#define IMP_INT_BIAS2   (140737488355328LL)               /*  2^47 = 2×偏置，两个偏置相加后要减掉这么多 */
#define IMP_IVAL(v)     ((int64_t)((((ImpV)(v)) & IMP_PAYLOAD)) - IMP_INT_BIAS)

#define IMP_TAG_PTR     0u
#define IMP_TAG_INT     1u
#define IMP_TAG_BOOL    2u
#define IMP_TAG_NIL     3u
#define IMP_TAG_UNDEF   4u
#define IMP_TAG_BIG     5u

#define IMP_CANON_NAN   0x7FF8000000000000ULL   /* 所有 NaN 统一成这个位型 */

typedef union { ImpV v; double d; uint64_t u; } ImpVConv;

/* ---------------- 大整数钩子 ----------------
 * 这里只放函数指针声明，实现在 imp_int.c。少一次 include，
 * 运行时开销是一次全局结构体取址 + 一次间接调用，只在慢路径上花这笔钱。 */

typedef ImpV (*ImpVBinOp)(ImpV, ImpV);

typedef struct {
    ImpVBinOp add, sub, mul, floordiv, mod, pow;
    ImpV (*neg)(ImpV);
    ImpV (*abs)(ImpV);
    int  (*cmp)(ImpV, ImpV);          /* -1/0/1；2 = 不可比 */
    double (*to_double)(ImpV);
    int  (*is_zero)(ImpV);
    int  (*to_i64)(ImpV, int64_t *out);
    uint32_t (*hash)(ImpV);           /* 数值哈希：1 和 1.0 必须同哈希 */
} ImpNumHooks;

extern ImpNumHooks imp_num_hooks;

/* ---------------- 构造 ---------------- */

static ImpV imp_v_double(double d)
{
    ImpVConv c;
    c.d = d;
    /* NaN 归一：不归一的话，一个负 NaN 会掉进标签空间，被当成指针 */
    if ((c.u & IMP_NAN_SPACE) == IMP_NAN_SPACE) c.u = IMP_CANON_NAN;
    return c.u;
}

static ImpV imp_v_int(int64_t i)
{
    return IMP_NAN_SPACE | ((ImpV)IMP_TAG_INT << IMP_TAG_SHIFT)
           | ((ImpV)(i + IMP_INT_BIAS) & IMP_PAYLOAD);
}

static ImpV imp_v_bool(int b)
{
    return IMP_NAN_SPACE | ((ImpV)IMP_TAG_BOOL << IMP_TAG_SHIFT) | (b ? 1u : 0u);
}

static ImpV imp_v_nil(void)   { return IMP_NAN_SPACE | ((ImpV)IMP_TAG_NIL << IMP_TAG_SHIFT); }
static ImpV imp_v_undef(void) { return IMP_NAN_SPACE | ((ImpV)IMP_TAG_UNDEF << IMP_TAG_SHIFT); }

static ImpV imp_v_ptr(const void *p)
{
    return IMP_NAN_SPACE | ((ImpV)IMP_TAG_PTR << IMP_TAG_SHIFT)
           | ((ImpV)(uintptr_t)p & IMP_PAYLOAD);
}

/* 大整数指针：和普通指针共用 47 位 payload，只是 tag 不同 */
static ImpV imp_v_big(const void *p)
{
    return IMP_NAN_SPACE | ((ImpV)IMP_TAG_BIG << IMP_TAG_SHIFT)
           | ((ImpV)(uintptr_t)p & IMP_PAYLOAD);
}

/* ---------------- 判定 ---------------- */

static int imp_v_is_double(ImpV v) { return (v & IMP_NAN_SPACE) != IMP_NAN_SPACE; }

static int imp_v_tag(ImpV v)
{
    if (imp_v_is_double(v)) return -1;
    return (int)((v >> IMP_TAG_SHIFT) & IMP_TAG_BITS);
}

static int imp_v_is_int(ImpV v)  { return imp_v_tag(v) == (int)IMP_TAG_INT; }
static int imp_v_is_ptr(ImpV v)  { return imp_v_tag(v) == (int)IMP_TAG_PTR; }
static int imp_v_is_big(ImpV v)  { return imp_v_tag(v) == (int)IMP_TAG_BIG; }
static int imp_v_is_nil(ImpV v)  { return imp_v_tag(v) == (int)IMP_TAG_NIL; }
static int imp_v_is_bool(ImpV v) { return imp_v_tag(v) == (int)IMP_TAG_BOOL; }

/* 任意带 tag 的指针值（普通对象或大整数） */
static int imp_v_is_obj(ImpV v)
{
    int t = imp_v_tag(v);
    return t == (int)IMP_TAG_PTR || t == (int)IMP_TAG_BIG;
}

static int imp_v_is_number(ImpV v)
{
    int t = imp_v_tag(v);
    return t == -1 || t == (int)IMP_TAG_INT || t == (int)IMP_TAG_BIG;
}

/* 整数语义（int32 或大整数，不含 double） */
static int imp_v_is_exact_int(ImpV v)
{
    int t = imp_v_tag(v);
    return t == (int)IMP_TAG_INT || t == (int)IMP_TAG_BIG;
}

/* ---------------- 取值 ---------------- */

static double imp_v_as_double(ImpV v)
{
    ImpVConv c;
    if (imp_v_is_double(v)) { c.u = v; return c.d; }
    if (imp_v_is_int(v)) return (double)IMP_IVAL(v);
    if (imp_v_is_big(v)) return imp_num_hooks.to_double ? imp_num_hooks.to_double(v) : 0.0;
    if (imp_v_is_bool(v)) return (double)(v & 1u);
    return 0.0;
}

/* 现在返回 64 位：立即数本身就是 47 位，再截成 int32 会把大值悄悄改小。
 * 真的要 int32 时用 imp_int_fits_i32（它会明确回答「塞不下」）。 */
static int64_t imp_v_as_int(ImpV v)
{
    if (imp_v_is_int(v)) return IMP_IVAL(v);
    if (imp_v_is_double(v)) {
        ImpVConv c;
        double d;
        c.u = v;
        d = c.d;
        /* double -> int64 越界是未定义行为，先在边界上夹住 */
        if (d >= 9223372036854775808.0) return INT64_MAX;
        if (d <= -9223372036854775808.0) return INT64_MIN;
        return (int64_t)d;
    }
    if (imp_v_is_big(v)) {
        int64_t x = 0;
        if (imp_num_hooks.to_i64 && imp_num_hooks.to_i64(v, &x)) return x;
        return 0;
    }
    if (imp_v_is_bool(v)) return (int64_t)(v & 1u);
    return 0;
}

static void *imp_v_as_ptr(ImpV v)
{
    return (void *)(uintptr_t)(v & IMP_PAYLOAD);
}

/* 真值：false / nil / undefined / 0 / 0.0 / 空串（指针由调用方判断）为假 */
static int imp_v_truthy(ImpV v)
{
    if (imp_v_is_double(v)) { ImpVConv c; c.u = v; return c.d != 0.0; }
    switch (imp_v_tag(v)) {
    case (int)IMP_TAG_INT:   return (v & IMP_PAYLOAD) != (ImpV)IMP_INT_BIAS;
    case (int)IMP_TAG_BOOL:  return (v & 1u) != 0;
    case (int)IMP_TAG_NIL:
    case (int)IMP_TAG_UNDEF: return 0;
    case (int)IMP_TAG_BIG:   return imp_num_hooks.is_zero ? !imp_num_hooks.is_zero(v) : 1;
    default:                 return imp_v_as_ptr(v) != NULL;
    }
}

/* ---------------- 算术 ----------------
 * 快路径：两边 int32 走整数指令，两边 double 走浮点指令，都不查钩子。
 * 慢路径（int32 溢出、任一边是大整数、int 与 double 混算）走钩子，
 * 钩子没装就退化成 double —— 保证值层在任何初始化顺序下都能工作。 */

static ImpV imp_v_add(ImpV a, ImpV b)
{
    int ta = imp_v_tag(a), tb = imp_v_tag(b);
    if (ta == (int)IMP_TAG_INT && tb == (int)IMP_TAG_INT) {
        /* 两个操作数各带一个偏置，相加后要减掉 2×2^46；最大 2^48，int64 装得下 */
        int64_t r = (int64_t)(((ImpV)a & IMP_PAYLOAD) + ((ImpV)b & IMP_PAYLOAD)) - IMP_INT_BIAS2;
        if (r >= IMP_INT_MIN && r <= IMP_INT_MAX) return imp_v_int(r);
    } else if (ta == -1 && tb == -1) {
        return imp_v_double(imp_v_as_double(a) + imp_v_as_double(b));
    }
    if (imp_num_hooks.add) return imp_num_hooks.add(a, b);
    return imp_v_double(imp_v_as_double(a) + imp_v_as_double(b));
}

static ImpV imp_v_sub(ImpV a, ImpV b)
{
    int ta = imp_v_tag(a), tb = imp_v_tag(b);
    if (ta == (int)IMP_TAG_INT && tb == (int)IMP_TAG_INT) {
        /* 两个偏置相减，偏置自己抵消，不用修正 */
        int64_t r = (int64_t)(((ImpV)a & IMP_PAYLOAD) - ((ImpV)b & IMP_PAYLOAD));
        if (r >= IMP_INT_MIN && r <= IMP_INT_MAX) return imp_v_int(r);
    } else if (ta == -1 && tb == -1) {
        return imp_v_double(imp_v_as_double(a) - imp_v_as_double(b));
    }
    if (imp_num_hooks.sub) return imp_num_hooks.sub(a, b);
    return imp_v_double(imp_v_as_double(a) - imp_v_as_double(b));
}

static ImpV imp_v_mul(ImpV a, ImpV b)
{
    int ta = imp_v_tag(a), tb = imp_v_tag(b);
    if (ta == (int)IMP_TAG_INT && tb == (int)IMP_TAG_INT) {
        int64_t x = IMP_IVAL(a), y = IMP_IVAL(b);
#if defined(__SIZEOF_INT128__)
        {
            __int128 r = (__int128)x * (__int128)y;   /* 47 位 × 47 位 = 94 位，int64 装不下 */
            if (r >= (__int128)IMP_INT_MIN && r <= (__int128)IMP_INT_MAX) return imp_v_int((int64_t)r);
        }
#else
        if (x == 0 || y == 0) return imp_v_int(0);
        if (x == 1) return imp_v_int(y);
        if (y == 1) return imp_v_int(x);
        if (x == -1) { if (y != IMP_INT_MIN) return imp_v_int(-y); }
        else if (y == -1) { if (x != IMP_INT_MIN) return imp_v_int(-x); }
        else {
            int64_t ax = x < 0 ? -x : x, ay = y < 0 ? -y : y;
            if (ax <= IMP_INT_MAX / ay) {
                int64_t r2 = x * y;
                if (r2 >= IMP_INT_MIN && r2 <= IMP_INT_MAX) return imp_v_int(r2);
            }
        }
#endif
    } else if (ta == -1 && tb == -1) {
        return imp_v_double(imp_v_as_double(a) * imp_v_as_double(b));
    }
    if (imp_num_hooks.mul) return imp_num_hooks.mul(a, b);
    return imp_v_double(imp_v_as_double(a) * imp_v_as_double(b));
}

/* 除法永远给 double（与 Python 的 / 一致） */
static ImpV imp_v_div(ImpV a, ImpV b)
{
    return imp_v_double(imp_v_as_double(a) / imp_v_as_double(b));
}

/* 整除：向下取整（Python 的 // 语义，不是 C 的截断） */
static ImpV imp_v_floordiv(ImpV a, ImpV b)
{
    if (imp_v_tag(a) == (int)IMP_TAG_INT && imp_v_tag(b) == (int)IMP_TAG_INT) {
        int64_t x = imp_v_as_int(a), y = imp_v_as_int(b);
        int64_t q;
        if (y == 0) return imp_v_nil();          /* 调用方应抛异常 */
        q = x / y;
        if ((x % y) != 0 && ((x < 0) != (y < 0))) q--;
        return imp_v_int(q);
    }
    if (imp_v_tag(a) == -1 || imp_v_tag(b) == -1) {
        double x = imp_v_as_double(a), y = imp_v_as_double(b);
        double q;
        if (y == 0.0) return imp_v_nil();
        q = x / y;
        {
            double f = (double)(int64_t)q;       /* 先截断再修方向 */
            if (q < 0.0 && (double)f != q) f -= 1.0;
            return imp_v_double(f);
        }
    }
    if (imp_num_hooks.floordiv) return imp_num_hooks.floordiv(a, b);
    return imp_v_nil();
}

static ImpV imp_v_mod(ImpV a, ImpV b)
{
    if (imp_v_tag(a) == (int)IMP_TAG_INT && imp_v_tag(b) == (int)IMP_TAG_INT) {
        int64_t x = imp_v_as_int(a), y = imp_v_as_int(b);
        int64_t r;
        if (y == 0) return imp_v_nil();
        r = x % y;
        if (r != 0 && ((r < 0) != (y < 0))) r += y;
        return imp_v_int(r);
    }
    if (imp_v_tag(a) == -1 || imp_v_tag(b) == -1) {
        double x = imp_v_as_double(a), y = imp_v_as_double(b);
        double r;
        if (y == 0.0) return imp_v_nil();
        r = x - y * (double)(int64_t)(x / y);
        if (r != 0.0 && ((r < 0.0) != (y < 0.0))) r += y;
        return imp_v_double(r);
    }
    if (imp_num_hooks.mod) return imp_num_hooks.mod(a, b);
    return imp_v_nil();
}

static ImpV imp_v_neg(ImpV a)
{
    if (imp_v_tag(a) == (int)IMP_TAG_INT) {
        int64_t x = imp_v_as_int(a);
        if (x != IMP_INT_MIN) return imp_v_int(-x);
    } else if (imp_v_tag(a) == -1) {
        return imp_v_double(-imp_v_as_double(a));
    }
    if (imp_num_hooks.neg) return imp_num_hooks.neg(a);
    return imp_v_double(-imp_v_as_double(a));
}

/* 幂运算：整数指数走精确路径（大整数），负指数退化成 double */
static ImpV imp_v_pow(ImpV a, ImpV b)
{
    if (imp_num_hooks.pow && imp_v_is_exact_int(b)) {
        int64_t e = 0;
        if (imp_num_hooks.to_i64 && imp_num_hooks.to_i64(b, &e) && e >= 0)
            return imp_num_hooks.pow(a, b);
    }
    return imp_v_nil();   /* 不支持的情况（负指数等）由调用方转成浮点 */
}

/* ---------------- 比较 ----------------
 * 返回 -1/0/1；任一操作数不是数时返回 2（不可比，调用方决定报错还是继续）。 */

static int imp_v_cmp(ImpV a, ImpV b)
{
    int ta = imp_v_tag(a), tb = imp_v_tag(b);
    if (ta == (int)IMP_TAG_INT && tb == (int)IMP_TAG_INT) {
        /* 偏置是无符号单调映射，直接比 payload 就是比大小 */
        ImpV x = (ImpV)a & IMP_PAYLOAD;
        ImpV y = (ImpV)b & IMP_PAYLOAD;
        return x < y ? -1 : (x > y ? 1 : 0);
    }
    if (ta == -1 && tb == -1) {
        double x, y;
        ImpVConv cx, cy;
        cx.u = a; cy.u = b;
        x = cx.d; y = cy.d;
        if (x < y) return -1;
        if (x > y) return 1;
        return 0;
    }
    if (!imp_v_is_number(a) || !imp_v_is_number(b)) return 2;
    if (imp_num_hooks.cmp) return imp_num_hooks.cmp(a, b);
    {
        double x = imp_v_as_double(a), y = imp_v_as_double(b);
        return x < y ? -1 : (x > y ? 1 : 0);
    }
}

static int imp_v_lt(ImpV a, ImpV b) { return imp_v_cmp(a, b) == -1; }
static int imp_v_le(ImpV a, ImpV b) { int c = imp_v_cmp(a, b); return c == -1 || c == 0; }
static int imp_v_gt(ImpV a, ImpV b) { return imp_v_cmp(a, b) == 1; }
static int imp_v_ge(ImpV a, ImpV b) { int c = imp_v_cmp(a, b); return c == 1 || c == 0; }

/* 数值相等（不含跨类型语义） */
static int imp_v_num_eq(ImpV a, ImpV b)
{
    if (!imp_v_is_number(a) || !imp_v_is_number(b)) return 0;
    return imp_v_cmp(a, b) == 0;
}

/* 位级相等（同一对象/同一 nil 才相等），供 GC 与集合用 */
static int imp_v_bit_eq(ImpV a, ImpV b) { return a == b; }

#ifdef __cplusplus
}
#endif
#endif /* IMP_VALUE_H */