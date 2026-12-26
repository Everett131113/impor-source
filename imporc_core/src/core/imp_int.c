/* imp_int.c —— ImporC 核心 · 任意精度整数实现
 *
 * 结构：符号 + 32 位 limb 幅值，小端序，规范化为最高 limb 非零。
 * 所有「幅值运算」都是纯函数式的：输入输出都是 uint32 数组，不碰 GC。
 * 只有最外层的 imp_int_* 负责开对象、装钩子、把结果尽量降回 int32 立即数。
 *
 * 算法清单（都写清楚用了哪个，避免以后自己看不懂）：
 *   加减   —— 逐 limb 带进位/借位
 *   乘法   —— 学校式竖式（O(n²)）；limb 是 32 位，中间量用 uint64 装得下，
 *             不需要 128 位类型，这是选 32 位 limb 而不是 64 位的主要原因
 *   除法   —— Knuth 算法 D（规范化 + 试商 + 修正 + 回加）
 *   幂     —— 平方-乘（binary exponentiation）
 *   位运算 —— 转成二补码 → 按位算 → 转回符号幅值（Python 的位运算语义是无限宽二补码）
 *   转字符串 —— 每次除 10^9 取 9 位十进制，避免逐位除法
 *
 * GC 注意：任何可能触发分配的路径里，输入对象都必须先入临时根 ——
 * 否则 imp_obj_new 内部的回收会把传进来的大整数扫掉。
 */
#include "imp_int.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 值层通过这个结构体找到我们；全零表示「还没初始化」 */
ImpNumHooks imp_num_hooks;

#define LIMB_BITS 32u
#define LIMB_MASK 0xFFFFFFFFULL

/* ================= 基础 ================= */

static ImpBig *big_new(size_t nlimbs)
{
    ImpBig *b;
    if (nlimbs > IMP_BIG_MAX_LIMBS) return NULL;
    b = (ImpBig *)imp_obj_new(IMP_OT_INT, IMP_BIG_HDR + nlimbs * sizeof(uint32_t));
    if (!b) return NULL;
    b->len = 0;
    b->sign = 0;
    return b;   /* payload 已被 imp_obj_new 清零 */
}

static void big_trim(ImpBig *b)
{
    while (b->len && b->limb[b->len - 1] == 0) b->len--;
    if (!b->len) b->sign = 0;
}

/* 规范化后如果塞得进 int32 就降回立即数（省堆、省 GC）
 * 注意：降级后那个 ImpBig 对象变成垃圾，等下次回收；这是有意的取舍，
 * 因为「先算出来再判断能不能省」比「先判断再决定怎么算」代码简单得多。 */
static ImpV big_wrap(ImpBig *b)
{
    if (!b) return imp_v_nil();
    big_trim(b);
    if (b->len == 0) return imp_v_int(0);
    if (b->len == 1) {
        uint32_t m = b->limb[0];
        if (!b->sign && (int64_t)m <= IMP_INT_MAX) return imp_v_int((int64_t)m);
        if (b->sign && (int64_t)m <= -IMP_INT_MIN) return imp_v_int(-(int64_t)m);
    } else if (b->len == 2) {
        uint64_t m = (uint64_t)b->limb[0] | ((uint64_t)b->limb[1] << 32);
        if (!b->sign && m <= (uint64_t)IMP_INT_MAX) return imp_v_int((int64_t)m);
        if (b->sign && m <= (uint64_t)(-IMP_INT_MIN)) return imp_v_int(-(int64_t)m);
    }
    return imp_v_big(b);
}

/* 视图：把任何整数型 ImpV 摊成「符号 + limb 数组」。
 * 立即数的 limb 数组放栈上的 tmp，寿命与视图一致。 */
typedef struct {
    const uint32_t *d;
    uint32_t        n;
    int             sign;    /* -1 或 +1 */
    uint32_t        tmp[2];
} BigView;

static void view_of(ImpV v, BigView *bv)
{
    if (imp_v_is_big(v)) {
        ImpBig *p = (ImpBig *)imp_v_as_ptr(v);
        bv->d = p->limb;
        bv->n = p->len;
        bv->sign = p->sign ? -1 : 1;
        return;
    }
    {
        int64_t x = imp_v_as_int(v);
        uint64_t m = x < 0 ? (uint64_t)(-(x + 1)) + 1u : (uint64_t)x;
        bv->sign = x < 0 ? -1 : 1;
        bv->tmp[0] = (uint32_t)m;
        bv->tmp[1] = (uint32_t)(m >> 32);
        bv->d = bv->tmp;
        bv->n = bv->tmp[1] ? 2u : (bv->tmp[0] ? 1u : 0u);
        if (bv->n == 0) bv->sign = 1;
    }
}

/* ================= 幅值运算 ================= */

static int mag_cmp(const uint32_t *a, uint32_t na, const uint32_t *b, uint32_t nb)
{
    if (na != nb) return na < nb ? -1 : 1;
    while (na--) {
        if (a[na] != b[na]) return a[na] < b[na] ? -1 : 1;
    }
    return 0;
}

/* r 需要 max(na,nb)+1 个 limb */
static void mag_add(const uint32_t *a, uint32_t na,
                    const uint32_t *b, uint32_t nb, uint32_t *r)
{
    uint32_t i, n = na > nb ? na : nb;
    uint64_t carry = 0;
    for (i = 0; i < n; i++) {
        uint64_t s = carry;
        if (i < na) s += a[i];
        if (i < nb) s += b[i];
        r[i] = (uint32_t)s;
        carry = s >> 32;
    }
    r[n] = (uint32_t)carry;
}

/* 要求 |a| >= |b|；r 需要 na 个 limb */
static void mag_sub(const uint32_t *a, uint32_t na,
                    const uint32_t *b, uint32_t nb, uint32_t *r)
{
    uint32_t i;
    int64_t borrow = 0;
    for (i = 0; i < na; i++) {
        int64_t d = (int64_t)a[i] - borrow - (i < nb ? (int64_t)b[i] : 0);
        if (d < 0) { d += 4294967296LL; borrow = 1; }
        else borrow = 0;
        r[i] = (uint32_t)d;
    }
}

/* r 需要 na+nb 个 limb（已清零） */
static void mag_mul(const uint32_t *a, uint32_t na,
                    const uint32_t *b, uint32_t nb, uint32_t *r)
{
    uint32_t i, j;
    for (i = 0; i < na; i++) {
        uint64_t carry = 0;
        uint32_t ai = a[i];
        if (!ai) continue;
        for (j = 0; j < nb; j++) {
            uint64_t cur = (uint64_t)ai * b[j] + r[i + j] + carry;
            r[i + j] = (uint32_t)cur;
            carry = cur >> 32;
        }
        j = i + nb;
        while (carry) {                     /* 进位可能连续传播好几格 */
            uint64_t cur = (uint64_t)r[j] + carry;
            r[j] = (uint32_t)cur;
            carry = cur >> 32;
            j++;
        }
    }
}

static uint32_t clz32(uint32_t x)
{
    uint32_t n = 0;
    if (!x) return 32;
    while (!(x & 0x80000000u)) { x <<= 1; n++; }
    return n;
}

/* 左移 bits 位；r 需要 na + bits/32 + 1 个 limb（已清零） */
static void mag_shl(const uint32_t *a, uint32_t na, uint32_t bits, uint32_t *r)
{
    uint32_t w = bits / 32, s = bits % 32, i;
    if (!s) {
        for (i = 0; i < na; i++) r[i + w] = a[i];
        return;
    }
    for (i = 0; i < na; i++) {
        r[i + w] |= a[i] << s;
        r[i + w + 1] |= (uint32_t)((uint64_t)a[i] >> (32 - s));
    }
}

/* 右移 bits 位；*dropped 记录是否丢掉了非零位（负数右移要据此向下取整） */
static uint32_t mag_shr(const uint32_t *a, uint32_t na, uint32_t bits,
                        uint32_t *r, int *dropped)
{
    uint32_t w = bits / 32, s = bits % 32, i, n = 0;
    if (dropped) *dropped = 0;
    if (w >= na) {
        for (i = 0; dropped && i < na; i++) if (a[i]) *dropped = 1;
        return 0;
    }
    if (dropped) {
        for (i = 0; i < w; i++) if (a[i]) *dropped = 1;
        if (s) for (i = 0; i < s; i++) if (a[w] & (1u << i)) *dropped = 1;
    }
    if (!s) {
        for (i = w; i < na; i++) r[n++] = a[i];
    } else {
        for (i = w; i < na; i++) {
            uint32_t v = a[i] >> s;
            if (i + 1 < na) v |= a[i + 1] << (32 - s);
            r[n++] = v;
        }
    }
    while (n && r[n - 1] == 0) n--;
    return n;
}

/* Knuth 算法 D。q 需要 na-nb+1 个 limb，rem 需要 nb 个 limb。
 * 返回 0 成功，-1 表示除数为 0。 */
static int mag_divmod(const uint32_t *a, uint32_t na,
                      const uint32_t *b, uint32_t nb,
                      uint32_t *q, uint32_t *qn,
                      uint32_t *rem, uint32_t *rn)
{
    uint32_t i, j;
    uint32_t *u, *v;
    uint32_t shift;

    while (na && a[na - 1] == 0) na--;
    while (nb && b[nb - 1] == 0) nb--;
    if (nb == 0) return -1;

    if (mag_cmp(a, na, b, nb) < 0) {      /* |a| < |b|：商 0，余数就是 a */
        for (i = 0; i < na; i++) rem[i] = a[i];
        *rn = na;
        *qn = 0;
        return 0;
    }
    if (nb == 1) {                        /* 单 limb 除数：一次除法指令搞定 */
        uint64_t d = b[0], r = 0;
        for (i = na; i-- > 0;) {
            uint64_t cur = (r << 32) | a[i];
            q[i] = (uint32_t)(cur / d);
            r = cur % d;
        }
        *qn = na;
        rem[0] = (uint32_t)r;
        *rn = 1;
        return 0;
    }

    /* 规范化：把除数最高位移到最高位，试商用除法才能估准 */
    shift = clz32(b[nb - 1]);
    u = (uint32_t *)calloc((size_t)na + 1 + nb, sizeof(uint32_t));
    if (!u) return -1;
    v = u + na + 1;

    if (shift) {
        /* u[i] = (a[i] << shift) | (a[i-1] >> (32-shift))，最高位溢到 u[na]。
         * 这里踩过一次坑：把 a[i]<<shift 写到 u[i+1] 会让整个被除数虚高一个 limb，
         * 试商直接变成 2^32，商全错。 */
        for (i = na; i-- > 0;)
            u[i] = (a[i] << shift) | (i ? (a[i - 1] >> (32 - shift)) : 0);
        u[na] = a[na - 1] >> (32 - shift);
        for (i = nb; i-- > 0;)
            v[i] = (b[i] << shift) | (i ? (b[i - 1] >> (32 - shift)) : 0);
    } else {
        for (i = 0; i < na; i++) u[i] = a[i];
        u[na] = 0;
        for (i = 0; i < nb; i++) v[i] = b[i];
    }

    for (j = na - nb + 1; j-- > 0;) {
        uint64_t num = ((uint64_t)u[j + nb] << 32) | u[j + nb - 1];
        uint64_t qhat = num / v[nb - 1];
        uint64_t rhat = num - qhat * v[nb - 1];

        /* 试商修正：估商最多偏大 2，用除数次高位再卡一次就只剩「最多偏大 1」。
         * 注意 (rhat << 32) 在 rhat >= 2^32 时会溢出，所以先判 rhat 范围；
         * qhat >= B 的情况直接走修正分支，不去做那个乘加比较。 */
        for (;;) {
            int fix = 0;
            if (qhat > LIMB_MASK) fix = 1;
            else if (rhat <= LIMB_MASK && nb >= 2 &&
                     qhat * v[nb - 2] > ((rhat << 32) | u[j + nb - 2])) fix = 1;
            if (!fix) break;
            qhat--;
            rhat += v[nb - 1];
            if (rhat > LIMB_MASK) break;      /* rhat 越界，说明再减就估小了 */
        }

        {   /* 乘减；万一还是负的（估大 1），把除数加回去、商减一就结束，
             * 不能减完再重来一次 —— 那样等于多减一遍，商和余数会一起错。 */
            uint64_t carry = 0;
            int64_t borrow = 0;
            int64_t t;
            for (i = 0; i < nb; i++) {
                uint64_t p = qhat * v[i] + carry;
                carry = p >> 32;
                t = (int64_t)u[i + j] - (int64_t)(uint32_t)p - borrow;
                if (t < 0) { t += 4294967296LL; borrow = 1; }
                else borrow = 0;
                u[i + j] = (uint32_t)t;
            }
            t = (int64_t)u[j + nb] - (int64_t)carry - borrow;
            if (t < 0) {
                uint64_t c = 0;
                uint32_t k;
                u[j + nb] = (uint32_t)(t + 4294967296LL);
                for (k = 0; k <= nb; k++) {   /* 把除数加回去（含最高位的进位） */
                    uint64_t s = (uint64_t)u[j + k] + (k < nb ? v[k] : 0) + c;
                    u[j + k] = (uint32_t)s;
                    c = s >> 32;
                }
                qhat--;
            } else {
                u[j + nb] = (uint32_t)t;
            }
        }
        q[j] = (uint32_t)qhat;
    }

    *qn = na - nb + 1;
    while (*qn && q[*qn - 1] == 0) (*qn)--;

    if (shift) {
        for (i = 0; i < nb; i++) {
            uint32_t hi = (i + 1 <= na) ? u[i + 1] : 0;
            rem[i] = (u[i] >> shift) | (hi << (32 - shift));
        }
    } else {
        for (i = 0; i < nb; i++) rem[i] = u[i];
    }
    *rn = nb;
    while (*rn && rem[*rn - 1] == 0) (*rn)--;

    free(u);
    return 0;
}

/* ================= 对象级构造 ================= */

ImpV imp_int_zero(void) { return imp_v_int(0); }

ImpV imp_int_from_u64(uint64_t x)
{
    uint32_t tmp[2];
    ImpBig *r;
    if (x <= (uint64_t)IMP_INT_MAX) return imp_v_int((int64_t)x);
    tmp[0] = (uint32_t)x;
    tmp[1] = (uint32_t)(x >> 32);
    r = big_new(2);
    if (!r) return imp_v_nil();
    r->len = 2;
    r->sign = 0;
    r->limb[0] = tmp[0];
    r->limb[1] = tmp[1];
    return big_wrap(r);
}

ImpV imp_int_from_i64(int64_t x)
{
    if (x >= IMP_INT_MIN && x <= IMP_INT_MAX) return imp_v_int(x);
    {
        uint64_t mag = x < 0 ? (uint64_t)(-(x + 1)) + 1 : (uint64_t)x;
        ImpV v = imp_int_from_u64(mag);
        if (x < 0) {
            ImpV neg = imp_int_neg(v);
            return neg;
        }
        return v;
    }
}

/* 把 double 精确拆成「整数部分 + 是否有小数」。用于 int() 截断和精确比较。 */
static ImpV big_from_double_parts(double d, int *has_frac)
{
    ImpVConv c;
    uint64_t bits, frac;
    int exp;
    uint32_t sign;
    uint64_t mant;
    int k;

    if (has_frac) *has_frac = 0;
    c.d = d;
    bits = c.u;
    sign = (uint32_t)(bits >> 63);
    exp = (int)((bits >> 52) & 0x7FF);
    frac = bits & 0xFFFFFFFFFFFFFULL;

    if (exp == 0x7FF) return imp_v_nil();          /* inf / nan */
    if (exp == 0) {
        if (frac == 0) return imp_v_int(0);        /* ±0 */
        mant = frac;                               /* 次正规数 */
        k = -1074;
    } else {
        mant = frac | 0x10000000000000ULL;
        k = exp - 1075;
    }

    if (k >= 0) {                                  /* 整数值：mant << k */
        uint32_t tmp[3];
        uint32_t n, sh;
        ImpBig *r;
        size_t want;
        tmp[0] = (uint32_t)mant;
        tmp[1] = (uint32_t)(mant >> 32);
        tmp[2] = 0;
        n = 2;
        sh = (uint32_t)k;
        want = (size_t)n + sh / 32 + 1;
        r = big_new(want);
        if (!r) return imp_v_nil();
        mag_shl(tmp, n, sh, r->limb);
        r->len = (uint32_t)want;
        r->sign = sign;
        big_trim(r);
        if (!r->len) return imp_v_int(0);
        return imp_v_big(r);
    } else {
        uint32_t shift = (uint32_t)(-k);
        uint32_t tmp[2];
        uint32_t out[2];
        uint32_t n;
        ImpBig *r;
        tmp[0] = (uint32_t)mant;
        tmp[1] = (uint32_t)(mant >> 32);
        if (has_frac) {
            uint32_t i;
            for (i = 0; i < shift && i < 64; i++)
                if (mant & (1ULL << i)) { *has_frac = 1; break; }
        }
        n = mag_shr(tmp, 2, shift, out, NULL);
        r = big_new(2);
        if (!r) return imp_v_nil();
        r->limb[0] = out[0];
        r->limb[1] = out[1];
        r->len = n;
        r->sign = sign;
        big_trim(r);
        if (!r->len) return imp_v_int(0);
        return imp_v_big(r);
    }
}

ImpV imp_int_from_double(double d)
{
    int frac = 0;
    ImpV v = big_from_double_parts(d, &frac);
    (void)frac;
    return v;
}

/* ================= 转字符串 ================= */

static char *big_to_cstr(ImpBig *b, int base)
{
    size_t cap, used = 0;
    uint32_t *work;
    uint32_t *chunks = NULL;
    size_t nchunks = 0, ccap = 0;
    char *out;
    size_t i;
    uint32_t bpow = 1, per = 0;   /* 每块装 base^per */

    if (base < 2 || base > 36) base = 10;
    while (bpow <= 1000000000u / (uint32_t)base) { bpow *= (uint32_t)base; per++; }

    cap = (size_t)b->len * 11 + 4;
    out = (char *)malloc(cap);
    if (!out) return NULL;
    if (b->len == 0) { strcpy(out, "0"); return out; }

    work = (uint32_t *)malloc((size_t)b->len * sizeof(uint32_t) + 4);
    if (!work) { free(out); return NULL; }
    memcpy(work, b->limb, (size_t)b->len * sizeof(uint32_t));

    {   /* 反复除以 base^per，把余数一块块收集起来（低位在前） */
        uint32_t n = b->len;
        while (n) {
            uint64_t rem = 0;
            uint32_t i2;
            for (i2 = n; i2-- > 0;) {
                uint64_t cur = (rem << 32) | work[i2];
                work[i2] = (uint32_t)(cur / bpow);
                rem = cur % bpow;
            }
            while (n && work[n - 1] == 0) n--;
            if (nchunks == ccap) {
                size_t nc = ccap ? ccap * 2 : 8;
                uint32_t *np = (uint32_t *)realloc(chunks, nc * sizeof(uint32_t));
                if (!np) { free(work); free(chunks); free(out); return NULL; }
                chunks = np;
                ccap = nc;
            }
            chunks[nchunks++] = (uint32_t)rem;
        }
    }

    if (b->sign) out[used++] = '-';
    if (!nchunks) { out[used++] = '0'; out[used] = '\0'; free(work); free(chunks); return out; }
    for (i = nchunks; i-- > 0;) {
        uint32_t v = chunks[i];
        uint32_t digits[16];
        uint32_t nd = 0, d;
        while (v) { digits[nd++] = v % (uint32_t)base; v /= (uint32_t)base; }
        if (nd == 0) digits[nd++] = 0;
        if (i + 1 != nchunks) {              /* 非最高块要补前导零 */
            while (nd < per) digits[nd++] = 0;
        }
        while (nd--) {
            uint32_t dig = digits[nd];
            out[used++] = (char)(dig < 10 ? '0' + dig : 'a' + (dig - 10));
        }
    }
    out[used] = '\0';
    free(work);
    free(chunks);
    return out;
}

size_t imp_int_to_str(ImpV v, char *buf, size_t cap)
{
    char tmp[32];
    const char *s;
    char *heap = NULL;
    size_t len;

    if (imp_v_is_big(v)) {
        heap = big_to_cstr((ImpBig *)imp_v_as_ptr(v), 10);
        if (!heap) return 0;
        s = heap;
    } else {
        snprintf(tmp, sizeof(tmp), "%lld", (long long)imp_v_as_int(v));
        s = tmp;
    }
    len = strlen(s);
    if (buf && cap > len) {
        memcpy(buf, s, len + 1);
        free(heap);
        return len;
    }
    free(heap);
    return len + 1;      /* 调用方需要 len+1 字节（含 NUL） */
}

char *imp_int_strdup(ImpV v)
{
    char tmp[32];
    if (imp_v_is_big(v)) return big_to_cstr((ImpBig *)imp_v_as_ptr(v), 10);
    snprintf(tmp, sizeof(tmp), "%lld", (long long)imp_v_as_int(v));
    {
        size_t n = strlen(tmp) + 1;
        char *p = (char *)malloc(n);
        if (p) memcpy(p, tmp, n);
        return p;
    }
}

/* ================= 字符串解析 ================= */

static ImpBig *big_from_ascii(const char *s, size_t len, int base, int *ok)
{
    size_t i = 0;
    int sign = 0;
    uint32_t bpow = 1, per = 0, nb = 0;
    size_t chunks = 0;
    ImpBig *acc;

    *ok = 0;
    if (!s || !len) return NULL;
    if (base == 0) {
        base = 10;
        if (len > 2 && s[0] == '0') {
            char c = s[1];
            if (c == 'x' || c == 'X') { base = 16; i = 2; }
            else if (c == 'o' || c == 'O') { base = 8; i = 2; }
            else if (c == 'b' || c == 'B') { base = 2; i = 2; }
        }
    } else if (len > 2 && s[0] == '0') {
        char c = s[1];
        if ((base == 16 && (c == 'x' || c == 'X')) ||
            (base == 8 && (c == 'o' || c == 'O')) ||
            (base == 2 && (c == 'b' || c == 'B'))) i = 2;
    }
    if (base < 2 || base > 36) return NULL;
    if (i < len && (s[i] == '+' || s[i] == '-')) { sign = (s[i] == '-'); i++; }

    /* 每块装 base^per 个数字，减少乘法次数（十进制一次 9 位） */
    while (bpow <= 1000000000u / (uint32_t)base) { bpow *= (uint32_t)base; per++; }
    if (!per) { per = 1; bpow = (uint32_t)base; }

    acc = big_new(len / 3 + 4);
    if (!acc) return NULL;

    for (; i < len; i++) {
        char c = s[i];
        uint32_t d;
        if (c == '_') continue;              /* Python 允许数字间下划线 */
        if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'z') d = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'Z') d = (uint32_t)(c - 'A' + 10);
        else return NULL;
        if (d >= (uint32_t)base) return NULL;
        nb = nb * (uint32_t)base + d;
        if (++chunks == per) {
            /* acc = acc * bpow + nb */
            uint64_t carry = nb;
            uint32_t j;
            for (j = 0; j < acc->len; j++) {
                uint64_t cur = (uint64_t)acc->limb[j] * bpow + carry;
                acc->limb[j] = (uint32_t)cur;
                carry = cur >> 32;
            }
            while (carry) {
                if (acc->len >= IMP_BIG_MAX_LIMBS) return NULL;
                acc->limb[acc->len++] = (uint32_t)carry;
                carry >>= 32;
            }
            chunks = 0;
            nb = 0;
        }
    }
    if (chunks) {
        uint32_t mul = 1, j;
        for (j = 0; j < chunks; j++) mul *= (uint32_t)base;
        {
            uint64_t carry = nb;
            uint32_t k;
            for (k = 0; k < acc->len; k++) {
                uint64_t cur = (uint64_t)acc->limb[k] * mul + carry;
                acc->limb[k] = (uint32_t)cur;
                carry = cur >> 32;
            }
            while (carry) {
                if (acc->len >= IMP_BIG_MAX_LIMBS) return NULL;
                acc->limb[acc->len++] = (uint32_t)carry;
                carry >>= 32;
            }
        }
    }
    big_trim(acc);
    acc->sign = (acc->len && sign) ? 1 : 0;
    *ok = 1;
    return acc;
}

ImpV imp_int_from_str(const char *s, size_t len, int base)
{
    int ok = 0;
    ImpBig *b = big_from_ascii(s, len, base, &ok);
    if (!ok) return imp_v_nil();
    return big_wrap(b);
}

/* ================= 查询 ================= */

int imp_int_is_big(ImpV v) { return imp_v_is_big(v); }
int imp_int_is_any(ImpV v) { return imp_v_is_int(v) || imp_v_is_big(v); }
ImpBig *imp_int_big(ImpV v) { return imp_v_is_big(v) ? (ImpBig *)imp_v_as_ptr(v) : NULL; }

int imp_int_sign(ImpV v)
{
    if (imp_v_is_big(v)) {
        ImpBig *b = (ImpBig *)imp_v_as_ptr(v);
        if (!b->len) return 0;
        return b->sign ? -1 : 1;
    }
    {
        int64_t x = imp_v_as_int(v);
        return x < 0 ? -1 : (x > 0 ? 1 : 0);
    }
}

int imp_int_fits_i32(ImpV v, int32_t *out)
{
    if (imp_v_is_int(v)) {
        int64_t x = IMP_IVAL(v);
        if (x < -2147483648LL || x > 2147483647LL) return 0;
        if (out) *out = (int32_t)x;
        return 1;
    }
    if (imp_v_is_big(v)) {
        ImpBig *b = (ImpBig *)imp_v_as_ptr(v);
        if (!b->len) { if (out) *out = 0; return 1; }
        if (b->len > 1) return 0;
        if (!b->sign && b->limb[0] <= 2147483647u) { if (out) *out = (int32_t)b->limb[0]; return 1; }
        if (b->sign && b->limb[0] <= 2147483648u) { if (out) *out = (int32_t)(-(int64_t)b->limb[0]); return 1; }
        return 0;
    }
    return 0;
}

int imp_int_fits_i64(ImpV v, int64_t *out)
{
    if (imp_v_is_int(v) || imp_v_is_bool(v)) {
        if (out) *out = imp_v_as_int(v);
        return 1;
    }
    if (imp_v_is_big(v)) {
        ImpBig *b = (ImpBig *)imp_v_as_ptr(v);
        uint64_t mag = 0;
        if (!b->len) { if (out) *out = 0; return 1; }
        if (b->len > 2) return 0;
        if (b->len >= 1) mag = b->limb[0];
        if (b->len == 2) mag |= (uint64_t)b->limb[1] << 32;
        if (!b->sign) {
            if (mag > 0x7FFFFFFFFFFFFFFFULL) return 0;
            if (out) *out = (int64_t)mag;
            return 1;
        }
        if (mag > 0x8000000000000000ULL) return 0;
        if (out) *out = (int64_t)(0 - mag);
        return 1;
    }
    return 0;
}

double imp_int_to_double(ImpV v)
{
    if (imp_v_is_big(v)) {
        ImpBig *b = (ImpBig *)imp_v_as_ptr(v);
        double r = 0.0;
        uint32_t i = b->len;
        while (i-- > 0) r = r * 4294967296.0 + (double)b->limb[i];
        return b->sign ? -r : r;
    }
    return (double)imp_v_as_int(v);
}

uint32_t imp_int_bit_length(ImpV v)
{
    if (imp_v_is_big(v)) {
        ImpBig *b = (ImpBig *)imp_v_as_ptr(v);
        if (!b->len) return 0;
        return (b->len - 1) * 32 + (32 - clz32(b->limb[b->len - 1]));
    }
    {
        int64_t x = imp_v_as_int(v);
        uint64_t u = x < 0 ? (uint64_t)(-(x + 1)) + 1u : (uint64_t)x;
        uint32_t n = 0;
        while (u) { u >>= 1; n++; }
        return n;
    }
}

uint32_t imp_int_bit_count(ImpV v)
{
    uint32_t total = 0, i;
    if (imp_v_is_big(v)) {
        ImpBig *b = (ImpBig *)imp_v_as_ptr(v);
        for (i = 0; i < b->len; i++) {
            uint32_t x = b->limb[i];
            while (x) { x &= x - 1; total++; }
        }
        return total;
    }
    {
        int64_t x = imp_v_as_int(v);
        uint64_t u = x < 0 ? (uint64_t)(-(x + 1)) + 1u : (uint64_t)x;
        while (u) { u &= u - 1; total++; }
        return total;
    }
}

size_t imp_int_export(ImpV v, uint32_t *dst, size_t cap, int *sign)
{
    BigView bv;
    view_of(v, &bv);
    if (sign) *sign = bv.sign;
    if (dst && cap >= bv.n) {
        size_t i;
        for (i = 0; i < bv.n; i++) dst[i] = bv.d[i];
    }
    return bv.n;
}

/* ================= 加减乘除 ================= */

static ImpV big_add_view(const BigView *A, const BigView *B)
{
    if (A->n == 0) {
        ImpBig *r = big_new(B->n ? B->n : 1);
        if (!r) return imp_v_nil();
        memcpy(r->limb, B->d, (size_t)B->n * sizeof(uint32_t));
        r->len = B->n;
        r->sign = B->sign < 0 ? 1 : 0;
        return big_wrap(r);
    }
    if (B->n == 0) {
        ImpBig *r = big_new(A->n);
        if (!r) return imp_v_nil();
        memcpy(r->limb, A->d, (size_t)A->n * sizeof(uint32_t));
        r->len = A->n;
        r->sign = A->sign < 0 ? 1 : 0;
        return big_wrap(r);
    }
    if (A->sign == B->sign) {
        uint32_t n = (A->n > B->n ? A->n : B->n) + 1;
        ImpBig *r = big_new(n);
        if (!r) return imp_v_nil();
        mag_add(A->d, A->n, B->d, B->n, r->limb);
        r->len = n;
        r->sign = A->sign < 0 ? 1 : 0;
        return big_wrap(r);
    }
    {
        int c = mag_cmp(A->d, A->n, B->d, B->n);
        const BigView *big = A, *small = B;
        int sign = A->sign;
        ImpBig *r;
        if (c == 0) return imp_v_int(0);
        if (c < 0) { big = B; small = A; sign = B->sign; }
        r = big_new(big->n);
        if (!r) return imp_v_nil();
        mag_sub(big->d, big->n, small->d, small->n, r->limb);
        r->len = big->n;
        r->sign = sign < 0 ? 1 : 0;
        return big_wrap(r);
    }
}

ImpV imp_int_add(ImpV a, ImpV b)
{
    BigView A, B;
    ImpV r;
    imp_gc_push_temp(a);
    imp_gc_push_temp(b);
    view_of(a, &A);
    view_of(b, &B);
    r = big_add_view(&A, &B);
    imp_gc_pop_temps(2);
    return r;
}

ImpV imp_int_sub(ImpV a, ImpV b)
{
    BigView A, B;
    ImpV r;
    imp_gc_push_temp(a);
    imp_gc_push_temp(b);
    view_of(a, &A);
    view_of(b, &B);
    B.sign = -B.sign;
    r = big_add_view(&A, &B);
    imp_gc_pop_temps(2);
    return r;
}

ImpV imp_int_mul(ImpV a, ImpV b)
{
    BigView A, B;
    ImpBig *r;
    ImpV out;
    imp_gc_push_temp(a);
    imp_gc_push_temp(b);
    view_of(a, &A);
    view_of(b, &B);
    if (!A.n || !B.n) { imp_gc_pop_temps(2); return imp_v_int(0); }
    if ((size_t)A.n + B.n > IMP_BIG_MAX_LIMBS) { imp_gc_pop_temps(2); return imp_v_nil(); }
    r = big_new((size_t)A.n + B.n);
    if (!r) { imp_gc_pop_temps(2); return imp_v_nil(); }
    mag_mul(A.d, A.n, B.d, B.n, r->limb);
    r->len = A.n + B.n;
    r->sign = (A.sign != B.sign) ? 1 : 0;
    out = big_wrap(r);
    imp_gc_pop_temps(2);
    return out;
}

/* 有符号除法：返回截断商（C 语义），并给出余数 */
static int big_divmod_trunc(ImpV a, ImpV b, ImpV *qout, ImpV *rout)
{
    BigView A, B;
    uint32_t *qbuf = NULL, *rbuf = NULL;
    uint32_t qn = 0, rn = 0;
    ImpBig *q, *r;
    size_t qcap, rcap;
    int rc;

    imp_gc_push_temp(a);
    imp_gc_push_temp(b);
    view_of(a, &A);
    view_of(b, &B);
    if (!B.n) { imp_gc_pop_temps(2); return -1; }

    qcap = (size_t)A.n + 1;
    rcap = (size_t)B.n + 1;
    qbuf = (uint32_t *)calloc(qcap, sizeof(uint32_t));
    rbuf = (uint32_t *)calloc(rcap, sizeof(uint32_t));
    if (!qbuf || !rbuf) { free(qbuf); free(rbuf); imp_gc_pop_temps(2); return -2; }

    rc = mag_divmod(A.d, A.n, B.d, B.n, qbuf, &qn, rbuf, &rn);
    if (rc == 0) {
        q = big_new(qcap);
        r = big_new(rcap);
        if (!q || !r) { rc = -2; }
        else {
            memcpy(q->limb, qbuf, qcap * sizeof(uint32_t));
            memcpy(r->limb, rbuf, rcap * sizeof(uint32_t));
            q->len = qn;
            q->sign = (qn && (A.sign != B.sign)) ? 1 : 0;
            r->len = rn;
            r->sign = (rn && A.sign < 0) ? 1 : 0;
            if (qout) *qout = big_wrap(q);
            if (rout) *rout = big_wrap(r);
        }
    }
    free(qbuf);
    free(rbuf);
    imp_gc_pop_temps(2);
    return rc;
}

ImpV imp_int_divmod(ImpV a, ImpV b, ImpV *rem)
{
    ImpV q = imp_v_nil(), r = imp_v_nil();
    if (big_divmod_trunc(a, b, &q, &r) != 0) {
        if (rem) *rem = imp_v_nil();
        return imp_v_nil();
    }
    /* 修正成向下取整：余数非零且符号与除数相反时，商减一、余数加除数 */
    if (imp_int_sign(r) != 0 &&
        (imp_int_sign(r) < 0) != (imp_int_sign(b) < 0)) {
        q = imp_int_sub(q, imp_v_int(1));
        r = imp_int_add(r, b);
    }
    if (rem) *rem = r;
    return q;
}

ImpV imp_int_floordiv(ImpV a, ImpV b)
{
    ImpV r;
    ImpV q = imp_int_divmod(a, b, &r);
    return q;
}

ImpV imp_int_mod(ImpV a, ImpV b)
{
    ImpV r = imp_v_nil();
    imp_int_divmod(a, b, &r);
    return r;
}

ImpV imp_int_truediv(ImpV a, ImpV b)
{
    return imp_v_double(imp_int_to_double(a) / imp_int_to_double(b));
}

ImpV imp_int_neg(ImpV a)
{
    BigView A;
    ImpBig *r;
    if (imp_v_is_int(a)) {
        int64_t x = imp_v_as_int(a);
        if (x != IMP_INT_MIN) return imp_v_int(-x);
    }
    imp_gc_push_temp(a);
    view_of(a, &A);
    if (!A.n) { imp_gc_pop_temps(1); return imp_v_int(0); }
    r = big_new(A.n);
    if (!r) { imp_gc_pop_temps(1); return imp_v_nil(); }
    memcpy(r->limb, A.d, (size_t)A.n * sizeof(uint32_t));
    r->len = A.n;
    r->sign = A.sign > 0 ? 1 : 0;
    {
        ImpV out = big_wrap(r);
        imp_gc_pop_temps(1);
        return out;
    }
}

ImpV imp_int_abs(ImpV a)
{
    if (imp_v_is_big(a)) {
        ImpBig *b = (ImpBig *)imp_v_as_ptr(a);
        if (!b->sign) return a;
    }
    return imp_int_neg(a);
}

ImpV imp_int_pow(ImpV a, ImpV b)
{
    int64_t e = 0;
    ImpV result, base;
    ImpV t1, t2;

    imp_gc_push_temp(a);
    imp_gc_push_temp(b);
    if (!imp_int_fits_i64(b, &e) || e < 0) { imp_gc_pop_temps(2); return imp_v_nil(); }
    if (e > 1000000) { imp_gc_pop_temps(2); return imp_v_nil(); }   /* 拒绝把内存吃光 */

    result = imp_v_int(1);
    base = a;
    imp_gc_push_temp(result);
    imp_gc_push_temp(base);
    while (e > 0) {
        if (e & 1) {
            t1 = imp_int_mul(result, base);
            imp_gc_pop_temps(2);
            result = t1;
            imp_gc_push_temp(result);
            imp_gc_push_temp(base);
            if (imp_v_is_nil(result)) { imp_gc_pop_temps(4); return imp_v_nil(); }
        }
        e >>= 1;
        if (e) {
            t2 = imp_int_mul(base, base);
            imp_gc_pop_temps(2);
            base = t2;
            imp_gc_push_temp(result);
            imp_gc_push_temp(base);
            if (imp_v_is_nil(base)) { imp_gc_pop_temps(4); return imp_v_nil(); }
        }
    }
    imp_gc_pop_temps(4);
    return result;
}

ImpV imp_int_shl(ImpV a, ImpV b)
{
    BigView A;
    int64_t sh = 0;
    ImpBig *r;
    size_t need;

    if (!imp_int_fits_i64(b, &sh)) return imp_v_nil();
    if (sh < 0) {
        ImpV nb = imp_int_neg(b);
        return imp_int_shr(a, nb);
    }
    if (sh > (int64_t)(IMP_BIG_MAX_LIMBS * 32u)) return imp_v_nil();

    imp_gc_push_temp(a);
    view_of(a, &A);
    if (!A.n || sh == 0) { ImpV out = a; imp_gc_pop_temps(1); return out; }
    need = (size_t)A.n + (size_t)sh / 32 + 2;
    r = big_new(need);
    if (!r) { imp_gc_pop_temps(1); return imp_v_nil(); }
    mag_shl(A.d, A.n, (uint32_t)sh, r->limb);
    r->len = (uint32_t)need;
    r->sign = A.sign < 0 ? 1 : 0;
    {
        ImpV out = big_wrap(r);
        imp_gc_pop_temps(1);
        return out;
    }
}

ImpV imp_int_shr(ImpV a, ImpV b)
{
    BigView A;
    int64_t sh = 0;
    uint32_t *buf;
    uint32_t n;
    int dropped = 0;
    ImpBig *r;

    if (!imp_int_fits_i64(b, &sh)) return imp_v_nil();
    if (sh < 0) {
        ImpV nb = imp_int_neg(b);
        return imp_int_shl(a, nb);
    }

    imp_gc_push_temp(a);
    view_of(a, &A);
    if (!A.n) { imp_gc_pop_temps(1); return imp_v_int(0); }
    buf = (uint32_t *)calloc((size_t)A.n + 1, sizeof(uint32_t));
    if (!buf) { imp_gc_pop_temps(1); return imp_v_nil(); }
    n = mag_shr(A.d, A.n, (uint32_t)(sh > 0x7FFFFFFF ? 0x7FFFFFFF : sh), buf, &dropped);
    r = big_new(n ? n : 1);
    if (!r) { free(buf); imp_gc_pop_temps(1); return imp_v_nil(); }
    memcpy(r->limb, buf, (size_t)n * sizeof(uint32_t));
    r->len = n;
    r->sign = (n && A.sign < 0) ? 1 : 0;
    free(buf);
    {
        ImpV out = big_wrap(r);
        if (A.sign < 0 && dropped)          /* 负数右移向下取整 → 再减一 */
            out = imp_int_sub(out, imp_v_int(1));
        imp_gc_pop_temps(1);
        return out;
    }
}

/* ================= 位运算（无限宽二补码语义） ================= */

static void to_tc(const BigView *v, uint32_t *out, uint32_t n)
{
    uint32_t i;
    if (v->sign > 0) {
        for (i = 0; i < n; i++) out[i] = i < v->n ? v->d[i] : 0;
        return;
    }
    {   /* -x 的二补码 = ~(x-1) */
        uint64_t borrow = 1;
        for (i = 0; i < n; i++) {
            uint64_t cur = (i < v->n ? v->d[i] : 0);
            uint64_t res = cur - borrow;
            borrow = (cur < borrow) ? 1 : 0;
            out[i] = (uint32_t)(~res);
        }
    }
}

static ImpV from_tc(uint32_t *t, uint32_t n)
{
    ImpBig *r;
    uint32_t i, m;
    int neg;
    if (n == 0) return imp_v_int(0);
    /* 符号位在容器的最高位，必须在裁零之前看。
     * 旧实现先裁掉高位零再判 t[n-1] 的 bit31，于是 0xFFFFFFFF 这种
     * 「小于 2^32 但 bit31 为 1」的正数被当成 -1：4294967295 & 4294967295
     * 得到 -1，SHA-256 一类按 32 位无符号写的算法全线算错。 */
    neg = (t[n - 1] & 0x80000000u) ? 1 : 0;
    m = n;
    while (m && t[m - 1] == 0) m--;
    if (!neg) {
        r = big_new(m ? m : 1);
        if (!r) return imp_v_nil();
        for (i = 0; i < m; i++) r->limb[i] = t[i];
        r->len = m;
        r->sign = 0;
        return big_wrap(r);
    }
    {   /* 负数：幅值 = ~t + 1（在裁零后的 m 个 limb 上算） */
        uint64_t carry = 1;
        r = big_new(m + 1);
        if (!r) return imp_v_nil();
        for (i = 0; i < m; i++) {
            uint64_t s = (uint64_t)(~t[i]) + carry;
            r->limb[i] = (uint32_t)s;
            carry = s >> 32;
        }
        r->len = m;
        if (carry) r->limb[r->len++] = (uint32_t)carry;
        while (r->len > 1 && r->limb[r->len - 1] == 0) r->len--;
        r->sign = 1;
        return big_wrap(r);
    }
}
typedef enum { OP_AND, OP_OR, OP_XOR } BitOp;

static ImpV big_bitop(ImpV a, ImpV b, BitOp op)
{
    BigView A, B;
    uint32_t n, i;
    uint32_t *ta, *tb;
    ImpV out;

    imp_gc_push_temp(a);
    imp_gc_push_temp(b);
    view_of(a, &A);
    view_of(b, &B);
    n = (A.n > B.n ? A.n : B.n) + 2;
    ta = (uint32_t *)calloc(n, sizeof(uint32_t));
    tb = (uint32_t *)calloc(n, sizeof(uint32_t));
    if (!ta || !tb) { free(ta); free(tb); imp_gc_pop_temps(2); return imp_v_nil(); }
    to_tc(&A, ta, n);
    to_tc(&B, tb, n);
    for (i = 0; i < n; i++) {
        if (op == OP_AND) ta[i] &= tb[i];
        else if (op == OP_OR) ta[i] |= tb[i];
        else ta[i] ^= tb[i];
    }
    free(tb);
    out = from_tc(ta, n);
    free(ta);
    imp_gc_pop_temps(2);
    return out;
}

ImpV imp_int_and(ImpV a, ImpV b) { return big_bitop(a, b, OP_AND); }
ImpV imp_int_or(ImpV a, ImpV b)  { return big_bitop(a, b, OP_OR); }
ImpV imp_int_xor(ImpV a, ImpV b) { return big_bitop(a, b, OP_XOR); }

ImpV imp_int_invert(ImpV a)
{
    /* ~x = -x - 1 */
    ImpV neg = imp_int_neg(a);
    return imp_int_sub(neg, imp_v_int(1));
}

/* ================= 比较 ================= */

static int cmp_big_double(ImpV bigv, double d)
{
    ImpV ip;
    int frac = 0;
    int c;

    if (d != d) return 2;                    /* NaN 不可比 */
    ip = big_from_double_parts(d, &frac);    /* 整数部分（向零截断） */
    if (imp_v_is_nil(ip)) {                  /* ±inf */
        return d > 0 ? -1 : 1;
    }
    c = imp_int_cmp(bigv, ip);
    if (c == 0 && frac) return d > 0 ? -1 : 1;
    return c;
}

int imp_int_cmp(ImpV a, ImpV b)
{
    int ta = imp_v_tag(a), tb = imp_v_tag(b);
    if (!imp_v_is_number(a) || !imp_v_is_number(b)) return 2;
    if (ta == -1 || tb == -1) {
        /* 有一边是 double：整数侧若很大，不能直接转 double（会丢精度） */
        if (ta == -1 && tb == -1) {
            double x = imp_v_as_double(a), y = imp_v_as_double(b);
            if (x < y) return -1;
            if (x > y) return 1;
            return 0;
        }
        if (ta == -1) {                       /* double vs 整数 */
            int c = cmp_big_double(b, imp_v_as_double(a));
            return c == 2 ? 2 : -c;
        }
        return cmp_big_double(a, imp_v_as_double(b));
    }
    {
        BigView A, B;
        view_of(a, &A);
        view_of(b, &B);
        if (A.sign != B.sign) return A.sign < 0 ? -1 : 1;
        {
            int c = mag_cmp(A.d, A.n, B.d, B.n);
            return A.sign < 0 ? -c : c;
        }
    }
}

/* ================= 值层钩子 ================= */

static int is_double_operand(ImpV a, ImpV b)
{
    return imp_v_tag(a) == -1 || imp_v_tag(b) == -1;
}

static ImpV hook_add(ImpV a, ImpV b)
{
    if (is_double_operand(a, b)) return imp_v_double(imp_v_as_double(a) + imp_v_as_double(b));
    return imp_int_add(a, b);
}

static ImpV hook_sub(ImpV a, ImpV b)
{
    if (is_double_operand(a, b)) return imp_v_double(imp_v_as_double(a) - imp_v_as_double(b));
    return imp_int_sub(a, b);
}

static ImpV hook_mul(ImpV a, ImpV b)
{
    if (is_double_operand(a, b)) return imp_v_double(imp_v_as_double(a) * imp_v_as_double(b));
    return imp_int_mul(a, b);
}

static ImpV hook_floordiv(ImpV a, ImpV b)
{
    if (is_double_operand(a, b)) {
        double x = imp_v_as_double(a), y = imp_v_as_double(b), q;
        if (y == 0.0) return imp_v_nil();
        q = x / y;
        {
            double f = (double)(int64_t)q;
            if (q < 0.0 && f != q) f -= 1.0;
            return imp_v_double(f);
        }
    }
    return imp_int_floordiv(a, b);
}

static ImpV hook_mod(ImpV a, ImpV b)
{
    if (is_double_operand(a, b)) {
        double x = imp_v_as_double(a), y = imp_v_as_double(b), r;
        if (y == 0.0) return imp_v_nil();
        r = x - y * (double)(int64_t)(x / y);
        if (r != 0.0 && ((r < 0.0) != (y < 0.0))) r += y;
        return imp_v_double(r);
    }
    return imp_int_mod(a, b);
}

static ImpV hook_pow(ImpV a, ImpV b)
{
    if (is_double_operand(a, b)) return imp_v_nil();
    return imp_int_pow(a, b);
}

static ImpV hook_neg(ImpV a)
{
    if (imp_v_tag(a) == -1) return imp_v_double(-imp_v_as_double(a));
    return imp_int_neg(a);
}

static ImpV hook_abs(ImpV a) { return imp_int_abs(a); }

static int hook_cmp(ImpV a, ImpV b) { return imp_int_cmp(a, b); }
static double hook_to_double(ImpV a) { return imp_int_to_double(a); }

static int hook_is_zero(ImpV a)
{
    if (imp_v_is_big(a)) return ((ImpBig *)imp_v_as_ptr(a))->len == 0;
    return imp_v_as_int(a) == 0;
}

static int hook_to_i64(ImpV a, int64_t *out) { return imp_int_fits_i64(a, out); }

/* ---------------- 数值哈希 ----------------
 * 要求：相等的值必须同哈希。`1`、`1.0`、`bigint(1)` 在 Impor 里是同一个键，
 * 所以哈希不能直接拿位型去混 —— 必须先归一到「数值本身」。
 * 做法：把数值当无符号整数算 mod HP（HP 是小于 2^32 的最大质数），
 * 负号单独混进去。double 若是非整数，就退回去混位型。 */
#define HP 4294967291u

static uint32_t hash_limbs(const uint32_t *d, uint32_t n, int sign)
{
    uint32_t h = 0;
    uint32_t i = n;
    while (i-- > 0) h = (uint32_t)(((uint64_t)h * 5u + d[i]) % HP);  /* 2^32 ≡ 5 (mod HP) */
    return sign < 0 ? (h ^ 0x9E3779B9u) : h;
}

static uint32_t hash_double(double d)
{
    ImpVConv c;
    uint64_t bits, mant;
    int exp, k;
    uint32_t sign;

    c.d = d;
    bits = c.u;
    sign = (uint32_t)(bits >> 63);
    if (d != d) return 0x7FC00000u;                 /* NaN 统一 */
    exp = (int)((bits >> 52) & 0x7FF);
    mant = bits & 0xFFFFFFFFFFFFFULL;
    if (exp == 0x7FF) return sign ? 0x11111111u : 0x22222222u;  /* ±inf */

    if (exp == 0) {
        if (!mant) return 0;                        /* ±0 与整数 0 同哈希 */
        k = -1074;
    } else {
        mant |= 0x10000000000000ULL;
        k = exp - 1075;
    }
    /* 非整数：无法和整数对齐，直接混位型 */
    if (k < 0) {
        uint32_t neg_bits = (uint32_t)(-k);
        if (neg_bits < 64 && (mant & ((1ULL << neg_bits) - 1)) != 0) {
            uint32_t h = (uint32_t)(mant ^ (mant >> 32)) ^ (uint32_t)(k * 2654435761u);
            return sign ? (h ^ 0x9E3779B9u) : h;
        }
    }
    {
        uint32_t hm = (uint32_t)(mant % HP);
        if (k >= 0) {                               /* 乘 2^k：模乘用快速幂 */
            uint32_t base = 2, e = (uint32_t)k;     /* 2^32 mod HP == 5 */
            uint64_t acc = 1;
            while (e) {
                if (e & 1) acc = (acc * base) % HP;
                base = (uint32_t)(((uint64_t)base * base) % HP);
                e >>= 1;
            }
            hm = (uint32_t)(((uint64_t)hm * acc) % HP);
        } else {                                    /* 整除过，右移 2^(-k) */
            uint32_t sh = (uint32_t)(-k);
            if (sh < 64) hm = (uint32_t)((mant >> sh) % HP);
            else hm = 0;
        }
        return sign ? (hm ^ 0x9E3779B9u) : hm;
    }
}

/* 尾混（splitmix32 变体）。hash_limbs 对「只有一个 limb」的数其实是恒等映射
   —— 小整数 i 的哈希就是 i 本身。线性探测表按 hash & mask 落槽，于是 1..N 的
   连续键依次排成一条长链：一旦删掉其中一半（全是墓碑），落在这条链中间的查询
   就要一路走到链尾才见到空槽，单次从 O(1) 退化成 O(N)。
   实测：20 万元素删掉一半后，20 万次查询要 346 秒（1.73 ms/次）。
   这里打散一次，键的次序就和槽位无关了；整数与 double 走同一处，1 与 1.0
   仍然同哈希，值语义不变。 */
static uint32_t mix_hash(uint32_t h)
{
    h ^= h >> 16;
    h *= 0x7FEB352Du;
    h ^= h >> 15;
    h *= 0x846CA68Bu;
    h ^= h >> 16;
    return h;
}

static uint32_t hook_hash(ImpV v)
{
    if (imp_v_is_big(v)) {
        ImpBig *b = (ImpBig *)imp_v_as_ptr(v);
        return mix_hash(hash_limbs(b->limb, b->len, b->sign ? -1 : 1));
    }
    if (imp_v_is_double(v)) {
        ImpVConv c;
        c.u = v;
        return mix_hash(hash_double(c.d));
    }
    {
        int64_t x = imp_v_as_int(v);
        uint64_t m = x < 0 ? (uint64_t)(-(x + 1)) + 1u : (uint64_t)x;
        uint32_t mag[2];
        mag[0] = (uint32_t)m;
        mag[1] = (uint32_t)(m >> 32);
        return mix_hash(hash_limbs(mag, mag[1] ? 2u : (mag[0] ? 1u : 0u), x < 0 ? -1 : 1));
    }
}

/* ================= 初始化 ================= */

void imp_int_init(void)
{
    imp_gc_register_type(IMP_OT_INT, NULL, NULL);
    imp_num_hooks.add = hook_add;
    imp_num_hooks.sub = hook_sub;
    imp_num_hooks.mul = hook_mul;
    imp_num_hooks.floordiv = hook_floordiv;
    imp_num_hooks.mod = hook_mod;
    imp_num_hooks.pow = hook_pow;
    imp_num_hooks.neg = hook_neg;
    imp_num_hooks.abs = hook_abs;
    imp_num_hooks.cmp = hook_cmp;
    imp_num_hooks.to_double = hook_to_double;
    imp_num_hooks.is_zero = hook_is_zero;
    imp_num_hooks.to_i64 = hook_to_i64;
    imp_num_hooks.hash = hook_hash;
}