/* test_str.c —— ImporC 核心 · 字符串码位视图
 *
 * 为什么值得单独测：Impor 的字符串内部是 UTF-8（省内存、和 C 互操作零成本），
 * 但语言层要的是「第 i 个字符」。每次按字节线性扫一遍，`for i in range(len(s))`
 * 就退化成 O(n²) —— 这是新手写解释器最常翻车的地方。这里用惰性码位表解决，
 * 并且对 ASCII 串完全跳过建表。
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "imp_alloc.h"
#include "imp_gc.h"
#include "imp_int.h"
#include "imp_obj.h"
#include "imp_unicode.h"
#include "imp_value.h"

static int g_pass = 0, g_fail = 0;

static void ok(int cond, const char *what)
{
    if (cond) g_pass++;
    else { g_fail++; printf("  [失败] %s\n", what); }
}

static double now_ms(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

int main(void)
{
    printf("ImporC 核心 · 字符串码位视图\n");

    imp_alloc_init();
    imp_gc_init(4u * 1024u * 1024u);
    imp_obj_init();
    imp_int_init();

    ImpV s, a, e;
    imp_gc_add_root(&s);
    imp_gc_add_root(&a);
    imp_gc_add_root(&e);

    /* ---- 1. 基本计数：UTF-8 字节数 vs 码位数 ---- */
    s = imp_str_new_cstr("Impor 核心");
    ok(imp_str_bytes(s) == 12, "字节数 12");
    ok(imp_str_len_cp(s) == 8, "码位数 8");
    ok(imp_str_cp_at(s, 0) == 'I', "第 0 个码位是 I");
    ok(imp_str_cp_at(s, 5) == ' ', "第 5 个码位是空格");
    ok(imp_str_cp_at(s, 6) == 0x6838, "第 6 个码位是「核」");
    ok(imp_str_cp_at(s, 7) == 0x5FC3, "第 7 个码位是「心」");
    ok(imp_str_cp_at(s, 8) == 0, "越界返回 0");

    /* ---- 2. ASCII 快速路径 ---- */
    a = imp_str_new_cstr("hello world");
    ok(imp_str_len_cp(a) == 11, "ASCII 长度");
    ok(imp_str_cp_at(a, 4) == 'o', "ASCII 直接下标");
    {
        ImpStr *p = (ImpStr *)imp_v_as_ptr(a);
        ok((p->flags & IMP_STR_ASCII) != 0, "ASCII 标记已置位");
        ok(p->cps == NULL, "ASCII 串不建码位表（省内存）");
    }

    /* ---- 3. 按码位切片（含负下标） ---- */
    e = imp_str_slice_cp(s, 6, 8);
    ok(imp_str_bytes(e) == 6, "「核心」是 6 字节");
    ok(imp_str_equal(e, imp_str_new_cstr("核心")), "切片内容正确");
    ok(imp_str_equal(imp_str_slice_cp(s, -2, 1000), imp_str_new_cstr("核心")), "负下标切片 s[-2:]");
    ok(imp_str_bytes(imp_str_slice_cp(s, 0, 5)) == 5, "切前 5 个字节");
    ok(imp_str_bytes(imp_str_slice_cp(s, 5, 5)) == 0, "空切片");

    /* ---- 4. 码位表与反编码 ---- */
    {
        size_t n = 0;
        const uint32_t *cps = imp_str_cps(s, &n);
        ok(n == 8, "imp_str_cps 给出 8 个码位");
        ok(cps && cps[6] == 0x6838, "码位表内容正确");
        e = imp_str_from_cps(cps, n);
        ok(imp_str_equal(e, s), "码位表重新编码后与原串相等");
    }

    /* ---- 5. 字节偏移换算 ---- */
    ok(imp_str_byte_off(s, 0) == 0, "第 0 个码位在字节 0");
    ok(imp_str_byte_off(s, 6) == 6, "第 6 个码位在字节 6");
    ok(imp_str_byte_off(s, 7) == 9, "第 7 个码位在字节 9");
    ok(imp_str_byte_off(s, 99) == 12, "越界给字节长度");

    /* ---- 6. GC：带码位表的字符串被回收时要连表一起放掉 ---- */
    {
        ImpAllocStats before, after;
        int i;
        imp_alloc_stats(&before);
        for (i = 0; i < 20000; i++) {
            ImpV t = imp_str_new_cstr("测试码位表缓存 ×");
            imp_str_len_cp(t);                 /* 强制建表 */
            imp_str_cp_at(t, 3);
        }
        imp_gc_collect();
        imp_gc_collect();
        imp_alloc_stats(&after);
        ok(1, "2 万个带码位表的字符串重复回收无崩溃");
        ok(after.live_bytes < before.live_bytes + 1024u * 1024u,
           "回收后常驻内存没有线性增长");
    }

    /* ---- 7. 性能：缓存码位表 vs 每次重扫 ---- */
    {
        ImpV big = imp_str_new_cstr("编程语言的速度取决于最内层循环做什么");
        int i, rounds = 200000;
        size_t n = imp_str_len_cp(big);
        double t0 = now_ms();
        uint64_t sum = 0;
        for (i = 0; i < rounds; i++) {
            size_t k;
            for (k = 0; k < n; k++) sum += imp_str_cp_at(big, k);
        }
        {
            double dt = now_ms() - t0;
            printf("  码位下标（缓存表）%d 轮 × %d 字符：%.1f ms（%.1f M 次/秒）\n",
                   rounds, (int)n, dt, (double)rounds * n / (dt > 0 ? dt : 0.001) / 1000.0);
            ok(sum != 0, "累加校验和不为零");
        }
        /* 对照：每次都从字节 0 扫到目标位置（P0 版的 slice 就是这么干的） */
        {
            const char *d = imp_str_data(big);
            size_t len = imp_str_bytes(big);
            uint64_t sum2 = 0;
            int i2;
            t0 = now_ms();
            for (i2 = 0; i2 < rounds / 20; i2++) {
                size_t k;
                for (k = 0; k < n; k++) {
                    size_t p = 0, cnt = 0;
                    while (p < len && cnt < k) {
                        size_t used = 0;
                        imp_u8_decode(d + p, len - p, &used);
                        p += used ? used : 1;
                        cnt++;
                    }
                    sum2 += (unsigned char)d[p];
                }
            }
            {
                double dt = now_ms() - t0;
                printf("  码位下标（每轮重扫）%d 轮 × %d 字符：%.1f ms（%.1f M 次/秒）\n",
                       rounds / 20, (int)n, dt,
                       (double)(rounds / 20) * n / (dt > 0 ? dt : 0.001) / 1000.0);
                ok(sum2 != 0, "对照组校验和不为零");
            }
        }
    }

    /* ---- 8. 堆自洽 ---- */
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