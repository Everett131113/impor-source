/* test_int.c —— ImporC 核心 · 大整数测试
 *
 * 大整数最容易错的三处，这里各打一组：
 *   1. 除法（Knuth D 的试商修正、回加）—— 用乘回去的方式验证；
 *   2. 负数语义（// 和 % 向下取整、右移向下取整、位运算是无限宽二补码）；
 *   3. 精度（2**64 附近 double 已经分不清相邻整数，必须精确）。
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imp_alloc.h"
#include "imp_gc.h"
#include "imp_int.h"
#include "imp_obj.h"
#include "imp_value.h"

static int g_pass = 0, g_fail = 0;

/* clock() 在 Windows 上只有 1ms 精度，量微基准不够，用 QPC */
static double now_ms(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

static void ok(int cond, const char *what)
{
    if (cond) g_pass++;
    else { g_fail++; printf("  [失败] %s\n", what); }
}

/* 把值转成字符串比较，出错时能直接看见实际值 */
static void expect_str(ImpV v, const char *want, const char *what)
{
    char buf[4096];
    size_t need = imp_int_to_str(v, buf, sizeof(buf));
    if (need == 0 || need > sizeof(buf) || strcmp(buf, want) != 0) {
        g_fail++;
        printf("  [失败] %s：期望 %s，实际 %s\n", what, want,
               (need && need <= sizeof(buf)) ? buf : "(过长/空)");
    } else g_pass++;
}

static ImpV I(int64_t x) { return imp_int_from_i64(x); }

int main(void)
{
    printf("ImporC 核心 · 大整数\n");

    imp_alloc_init();
    imp_gc_init(4u * 1024u * 1024u);
    imp_obj_init();
    imp_int_init();

    /* ---- 1. 立即数与对象的边界（立即数 47 位：±2^46） ---- */
    {
        ImpV a = I(2147483647);
        ImpV b = imp_v_add(a, I(1));
        expect_str(b, "2147483648", "2^31 不再升格，留在立即数里");
        ok(!imp_int_is_big(b) && imp_v_is_int(b), "2147483648 仍是立即数");
        ok(imp_int_fits_i64(b, NULL), "2147483648 装得进 i64");
        expect_str(imp_v_sub(b, I(1)), "2147483647", "减回去");
        expect_str(I(-2147483648LL), "-2147483648", "int32 下界仍是立即数");

        /* 真正的上界：2^46-1 是最后一个立即数，再加 1 才升格 */
        expect_str(I(70368744177663LL), "70368744177663", "2^46-1 是立即数");
        expect_str(imp_v_add(I(70368744177663LL), I(1)), "70368744177664", "2^46 升格大整数");
        ok(imp_int_is_big(imp_v_add(I(70368744177663LL), I(1))), "2^46 是堆上的大整数");
        expect_str(I(-70368744177664LL), "-70368744177664", "2^46 下界是立即数");
        expect_str(imp_v_neg(I(-70368744177664LL)), "70368744177664", "取反越界升格");
        ok(imp_int_is_big(imp_v_neg(I(-70368744177664LL))), "取反后是堆上的大整数");
        /* 47 位乘法：2^23 × 2^23 = 2^46 正好越界 */
        expect_str(imp_v_mul(I(8388608), I(8388608)), "70368744177664", "乘法越界不环绕");
        expect_str(imp_v_mul(I(8388607), I(8388608)), "70368735789056", "乘法仍在立即数里");
    }

    /* ---- 2. 精度：2**64 一带 double 已经分不清相邻整数 ---- */
    {
        ImpV p = imp_int_pow(I(2), I(64));
        expect_str(p, "18446744073709551616", "2**64 精确");
        expect_str(imp_v_add(p, I(1)), "18446744073709551617", "2**64 + 1 不丢");
        ok(!imp_v_num_eq(p, imp_v_add(p, I(1))), "2**64 != 2**64+1");
        ok(imp_int_bit_length(p) == 65, "2**64 的 bit_length = 65");
        /* double 侧 2**64 是精确的，比较应当相等 */
        {
            double d = 18446744073709551616.0;
            ok(imp_int_cmp(p, imp_v_double(d)) == 0, "2**64 与对应 double 相等");
            ok(imp_int_cmp(imp_v_add(p, I(1)), imp_v_double(d)) == 1, "2**64+1 > 2**64(double)");
            ok(imp_int_cmp(imp_v_double(d), imp_v_add(p, I(1))) == -1, "反向也成立");
        }
    }

    /* ---- 3. 100! ---- */
    {
        ImpV f = I(1);
        int i;
        imp_gc_add_root(&f);
        for (i = 2; i <= 100; i++) f = imp_int_mul(f, I(i));
        expect_str(f, "9332621544394415268169923885626670049071596826438162146859296389"
                      "5217599993229915608941463976156518286253697920827223758251185210"
                      "916864000000000000000000000000",
                   "100! 精确");
        ok(imp_int_bit_length(f) == 525, "100! 的 bit_length = 525");
        /* 100! / 99! == 100 */
        {
            ImpV g = I(1);
            imp_gc_add_root(&g);
            for (i = 2; i <= 99; i++) g = imp_int_mul(g, I(i));
            {
                ImpV q = imp_int_floordiv(f, g);
                expect_str(q, "100", "100! / 99!");
            }
            imp_gc_remove_root(&g);
        }
    }

    /* ---- 4. 2**1000 ---- */
    {
        ImpV p = imp_int_pow(I(2), I(1000));
        ok(imp_int_bit_length(p) == 1001, "2**1000 有 1001 位");
        char *s = imp_int_strdup(p);
        ok(s && strlen(s) == 302, "2**1000 十进制 302 位");
        expect_str(imp_int_shr(p, I(1000)), "1", "2**1000 >> 1000 = 1");
        if (s) { expect_str(imp_int_shl(I(1), I(1000)), s, "1 << 1000 = 2**1000"); free(s); }
    }

    /* ---- 5. 负数语义 ---- */
    {
        ImpV r;
        expect_str(imp_v_floordiv(I(-7), I(2)), "-4", "-7 // 2 = -4");
        expect_str(imp_v_mod(I(-7), I(2)), "1", "-7 % 2 = 1");
        expect_str(imp_v_floordiv(I(7), I(-2)), "-4", "7 // -2 = -4");
        expect_str(imp_v_mod(I(7), I(-2)), "-1", "7 % -2 = -1");
        (void)r;
        /* 大数上的同一组语义 */
        {
            ImpV big = imp_int_pow(I(2), I(100));      /* 正数 */
            ImpV neg = imp_int_neg(big);
            ImpV q = imp_int_divmod(neg, I(3), &r);
            ImpV chk = imp_int_add(imp_int_mul(q, I(3)), r);
            ok(imp_int_cmp(chk, neg) == 0, "除法恒等式 q*3 + r = -2**100");
            ok(imp_int_sign(r) == 1, "余数与除数同号（3 → r>0）");
            ok(imp_int_cmp(r, I(3)) == -1, "0 <= r < 3");
        }
        expect_str(imp_v_neg(I(0)), "0", "-0 = 0");
        expect_str(imp_int_shr(I(-1), I(10)), "-1", "-1 >> 10 = -1");
        expect_str(imp_int_shr(I(-5), I(1)), "-3", "-5 >> 1 = -3（向下取整）");
        expect_str(imp_int_shr(I(5), I(1)), "2", "5 >> 1 = 2");
    }

    /* ---- 6. 位运算（无限宽二补码） ---- */
    {
        expect_str(imp_int_invert(I(0)), "-1", "~0 = -1");
        expect_str(imp_int_invert(I(5)), "-6", "~5 = -6");
        expect_str(imp_int_invert(I(-1)), "0", "~(-1) = 0");
        expect_str(imp_int_and(I(-1), I(255)), "255", "-1 & 255 = 255");
        expect_str(imp_int_or(I(0xF0), I(0x0F)), "255", "0xF0 | 0x0F = 255");
        expect_str(imp_int_xor(I(0xFF), I(0x0F)), "240", "0xFF ^ 0x0F = 240");
        expect_str(imp_int_and(I(-6), I(-3)), "-8", "-6 & -3 = -8");
        ok(imp_int_bit_count(I(0xFF)) == 8, "255 有 8 个 1");
        ok(imp_int_bit_count(imp_int_invert(I(0))) == 1, "-1 的幅值有 1 个 1");
    }

    /* ---- 7. 除法/乘法的随机对拍：把商乘回去必须还原 ---- */
    {
        uint64_t seed = 0x12345678ULL;
        int i, bad = 0;
        ImpV a = I(0), b = I(0), q = I(0), r = I(0), chk = I(0);
        /* 局部变量必须入根：否则下一次分配触发的 GC 会把还在用的数扫掉，
         * 表现就是「除法偶尔算错」——这类 bug 最难查，测试里必须自己做对。 */
        imp_gc_add_root(&a); imp_gc_add_root(&b); imp_gc_add_root(&q);
        imp_gc_add_root(&r); imp_gc_add_root(&chk);
        for (i = 0; i < 3000; i++) {
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            a = imp_int_from_u64(seed | 1u);
            seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
            b = imp_int_from_u64((seed >> (seed % 40)) | 1u);
            q = imp_int_divmod(a, b, &r);
            chk = imp_int_add(imp_int_mul(q, b), r);
            if (imp_int_cmp(chk, a) != 0) bad++;
            if (imp_int_sign(r) < 0 || imp_int_cmp(r, b) >= 0) bad++;
        }
        imp_gc_remove_root(&a); imp_gc_remove_root(&b); imp_gc_remove_root(&q);
        imp_gc_remove_root(&r); imp_gc_remove_root(&chk);
        ok(bad == 0, "3000 组随机 divmod 满足 a = b*q + r, 0 <= r < b");
    }

    /* ---- 8. 十进制解析与回写 ---- */
    {
        const char *s = "123456789012345678901234567890123456789012345678901234567890";
        ImpV v = imp_int_from_str(s, strlen(s), 10);
        expect_str(v, s, "60 位十进制往返");
        ok(imp_v_is_nil(imp_int_from_str("12a", 3, 10)), "非法数字返回 nil");
        expect_str(imp_int_from_str("0xFF", 4, 0), "255", "0xFF 自动识别");
        expect_str(imp_int_from_str("0b1010", 6, 2), "10", "0b1010");
        expect_str(imp_int_from_str("-42", 3, 10), "-42", "带负号解析");
        expect_str(imp_int_from_str("1_000_000", 9, 10), "1000000", "下划线分隔");
    }

    /* ---- 9. GC：大整数进出容器不能丢 ---- */
    {
        ImpV list = imp_list_obj_new(8);
        ImpV keep;
        int i;
        imp_gc_add_root(&list);
        for (i = 0; i < 32; i++) {
            ImpV p = imp_int_pow(I(2), I(64 + i));
            imp_list_obj_push(list, p);
        }
        imp_gc_collect();
        imp_gc_collect();
        keep = imp_list_obj_get(list, 31);
        expect_str(keep, "39614081257132168796771975168", "2**95 经过两轮 GC 仍在列表里");
        ok(imp_int_fits_i64(imp_list_obj_get(list, 0), NULL) == 0, "2**64 装不进 i64");
        imp_gc_remove_root(&list);
    }

    /* ---- 10. 性能 ---- */
    {
        int i;
        double t0, t1;
        double c0;
        ImpV acc = imp_v_int(0);
        for (i = 0; i < 1000000; i++) acc = imp_v_add(acc, imp_v_int(1));
        ok(imp_v_as_int(acc) == 1000000, "100 万次 int32 加法累加正确");

        c0 = now_ms();
        {   /* 1000 位整数加法，10 万次 */
            ImpV a = imp_int_pow(I(2), I(1000));
            ImpV b = imp_int_pow(I(3), I(600));
            for (i = 0; i < 100000; i++) { ImpV c = imp_v_add(a, b); (void)c; }
            t0 = now_ms() - c0;
            t1 = 100000.0 / (t0 > 0 ? t0 : 0.001) / 1000.0;
            printf("  大整数 1000 位加法 10 万次：%.1f ms（%.2f M 次/秒）\n", t0, t1);
        }
        c0 = now_ms();
        {   /* 1000 位 × 1000 位乘法 */
            ImpV a = imp_int_pow(I(2), I(1000));
            for (i = 0; i < 20000; i++) { ImpV c = imp_int_mul(a, a); (void)c; }
            t0 = now_ms() - c0;
            printf("  大整数 1000×1000 位乘法 2 万次：%.1f ms（%.0f 次/秒）\n",
                   t0, 20000.0 / (t0 > 0 ? t0 : 0.001) * 1000.0);
        }
        c0 = now_ms();
        {   /* 除法：2000 位除 1000 位 */
            ImpV a = imp_int_pow(I(3), I(1300));
            ImpV b = imp_int_pow(I(2), I(1000));
            for (i = 0; i < 10000; i++) { ImpV c = imp_int_floordiv(a, b); (void)c; }
            t0 = now_ms() - c0;
            printf("  大整数 2000÷1000 位除法 1 万次：%.1f ms（%.0f 次/秒）\n",
                   t0, 10000.0 / (t0 > 0 ? t0 : 0.001) * 1000.0);
        }
    }

    /* ---- 11. 堆自洽 ---- */
    {
        char msg[256];
        int rc = imp_gc_check_heap(msg, sizeof(msg));
        ok(rc == 0, rc ? msg : "堆链表自洽");
    }

    imp_gc_shutdown();
    imp_alloc_shutdown();

    printf("通过 %d 项，失败 %d 项\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}