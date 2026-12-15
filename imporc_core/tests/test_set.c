/* test_set.c —— ImporC 核心 · 集合
 *
 * 重点打三件事：
 *   1. 值语义：{1, 1.0, True} 只能有一个元素，字符串按内容去重；
 *   2. 扩容与墓碑：大量增删后所有元素仍可查到（探测链不能断）；
 *   3. GC：集合里装着字符串，回收后不能变野指针。
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <string.h>

#include "imp_alloc.h"
#include "imp_gc.h"
#include "imp_int.h"
#include "imp_obj.h"
#include "imp_set.h"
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
    printf("ImporC 核心 · 集合\n");

    imp_alloc_init();
    imp_gc_init(4u * 1024u * 1024u);
    imp_obj_init();
    imp_int_init();
    imp_set_init();

    ImpV st = imp_set_obj_new(8);
    imp_gc_add_root(&st);

    /* ---- 1. 基本增删查 ---- */
    {
        int i, added = 0;
        for (i = 0; i < 1000; i++)
            if (imp_set_obj_add(st, imp_v_int(i)) == 1) added++;
        ok(added == 1000, "1000 个整数全部加入");
        ok(imp_set_obj_len(st) == 1000, "长度 1000");
        ok(imp_set_obj_add(st, imp_v_int(500)) == 0, "重复加入返回 0");
        ok(imp_set_obj_len(st) == 1000, "重复加入不改变长度");
        ok(imp_set_obj_has(st, imp_v_int(0)) == 1, "含 0");
        ok(imp_set_obj_has(st, imp_v_int(999)) == 1, "含 999");
        ok(imp_set_obj_has(st, imp_v_int(1000)) == 0, "不含 1000");
        ok(imp_set_obj_del(st, imp_v_int(500)) == 1, "删除 500 成功");
        ok(imp_set_obj_del(st, imp_v_int(500)) == 0, "再删返回 0");
        ok(imp_set_obj_has(st, imp_v_int(500)) == 0, "删掉后查不到");
        ok(imp_set_obj_len(st) == 999, "长度变 999");
        /* 墓碑不能把探测链挖断：删掉 500 之后 500+k 的邻居还查得到 */
        ok(imp_set_obj_has(st, imp_v_int(501)) == 1, "墓碑不影响邻近键");
    }

    /* ---- 2. 字符串按内容去重 ---- */
    {
        ImpV s1 = imp_str_new_cstr("同一个内容");
        ImpV s2 = imp_str_new_cstr("同一个内容");
        ImpV s3 = imp_str_new_cstr("另一个内容");
        imp_gc_push_temp(s1); imp_gc_push_temp(s2); imp_gc_push_temp(s3);
        ok(s1 != s2, "两个字符串是不同对象");
        ok(imp_v_equal(s1, s2), "但按内容相等");
        ok(imp_v_hash(s1) == imp_v_hash(s2), "同内容同哈希");
        ok(imp_set_obj_add(st, s1) == 1, "加入第一个字符串");
        ok(imp_set_obj_add(st, s2) == 0, "同内容的第二个视为重复");
        ok(imp_set_obj_add(st, s3) == 1, "不同内容正常加入");
        ok(imp_set_obj_has(st, s2) == 1, "用另一个对象查询也命中");
        imp_gc_pop_temps(3);
    }

    /* ---- 3. 跨类型数值相等 ---- */
    {
        ImpV si = imp_set_obj_new(4);
        imp_gc_add_root(&si);
        ok(imp_set_obj_add(si, imp_v_int(1)) == 1, "{1}");
        ok(imp_set_obj_add(si, imp_v_double(1.0)) == 0, "1.0 与 1 视为同一个");
        ok(imp_set_obj_add(si, imp_v_bool(1)) == 0, "True 与 1 视为同一个");
        ok(imp_set_obj_len(si) == 1, "只有一个元素");
        /* 大整数与 double 的同一数值 */
        {
            ImpV big = imp_int_pow(imp_int_from_i64(2), imp_int_from_i64(40));  /* 2^40 */
            imp_set_obj_add(si, big);
            ok(imp_set_obj_len(si) == 2, "加入 2^40");
            ok(imp_set_obj_add(si, imp_v_double(1099511627776.0)) == 0,
               "2^40 与对应 double 视为同一个");
            ok(imp_set_obj_len(si) == 2, "长度不变");
            ok(imp_set_obj_has(si, imp_int_pow(imp_int_from_i64(2), imp_int_from_i64(40))) == 1,
               "换一个新算出来的 2^40 也能查到");
            /* 负数与非整数 */
            ok(imp_set_obj_add(si, imp_v_double(-0.5)) == 1, "加入 -0.5");
            ok(imp_set_obj_add(si, imp_v_double(-0.5)) == 0, "-0.5 重复");
            ok(imp_set_obj_add(si, imp_v_double(0.5)) == 1, "0.5 与 -0.5 不同");
        }
        imp_gc_remove_root(&si);
    }

    /* ---- 4. 大规模增删（扩容 + 墓碑重排） ---- */
    {
        ImpV big = imp_set_obj_new(1024);
        int i, bad = 0;
        imp_gc_add_root(&big);
        for (i = 0; i < 200000; i++) imp_set_obj_add(big, imp_v_int(i));
        ok(imp_set_obj_len(big) == 200000, "20 万个整数加入");
        for (i = 0; i < 200000; i += 2) imp_set_obj_del(big, imp_v_int(i));
        ok(imp_set_obj_len(big) == 100000, "删掉一半剩 10 万");
        for (i = 0; i < 200000; i++) {
            int has = imp_set_obj_has(big, imp_v_int(i));
            int want = (i % 2) ? 1 : 0;
            if (has != want) bad++;
        }
        ok(bad == 0, "20 万次查询结果全部正确");
        for (i = 200000; i < 300000; i++) imp_set_obj_add(big, imp_v_int(i));
        ok(imp_set_obj_len(big) == 200000, "再补 10 万回到 20 万");
        {
            size_t cur = 0, cnt = 0;
            ImpV v;
            while (imp_set_obj_iter(big, &cur, &v)) cnt++;
            ok(cnt == 200000, "迭代器数出 20 万个元素");
        }
        imp_gc_remove_root(&big);
    }

    /* ---- 5. GC：集合持有字符串 ---- */
    {
        ImpV s = imp_set_obj_new(8);
        int i, bad = 0;
        imp_gc_add_root(&s);
        for (i = 0; i < 500; i++) {
            char buf[32];
            snprintf(buf, sizeof(buf), "元素-%d", i);
            imp_set_obj_add(s, imp_str_new_cstr(buf));
        }
        imp_gc_collect();
        imp_gc_collect();
        ok(imp_set_obj_len(s) == 500, "回收后长度仍是 500");
        for (i = 0; i < 500; i++) {
            char buf[32];
            snprintf(buf, sizeof(buf), "元素-%d", i);
            if (!imp_set_obj_has(s, imp_str_new_cstr(buf))) bad++;
        }
        ok(bad == 0, "回收后每个字符串仍可查到（内容没被清掉）");
        imp_gc_remove_root(&s);
    }

    /* ---- 6. 性能：集合查询 vs 列表线性查找 ---- */
    {
        ImpV big = imp_set_obj_new(1024);
        int i;
        size_t hit = 0;
        double t0;
        imp_gc_add_root(&big);
        for (i = 0; i < 100000; i++) imp_set_obj_add(big, imp_v_int(i));
        t0 = now_ms();
        for (i = 0; i < 1000000; i++) hit += (size_t)imp_set_obj_has(big, imp_v_int(i % 100000));
        {
            double dt = now_ms() - t0;
            printf("  集合查询 100 万次（10 万元素）：%.1f ms（%.1f M 次/秒）命中 %zu\n",
                   dt, 1000.0 / (dt > 0 ? dt : 0.001), hit);
        }
        /* 对照：在 10 万元素的列表里线性找 1 万次（O(n) 每次，只测 1 万次免得等太久） */
        {
            ImpV list = imp_list_obj_new(1024);
            size_t found = 0;
            imp_gc_add_root(&list);
            for (i = 0; i < 100000; i++) imp_list_obj_push(list, imp_v_int(i));
            t0 = now_ms();
            for (i = 0; i < 10000; i++) {
                ImpV key = imp_v_int(i);
                size_t k;
                for (k = 0; k < imp_list_obj_len(list); k++) {
                    if (imp_v_equal(imp_list_obj_get(list, k), key)) { found++; break; }
                }
            }
            {
                double dt = now_ms() - t0;
                printf("  列表线性查找 1 万次（10 万元素）：%.1f ms（%.3f M 次/秒）命中 %zu\n",
                       dt, 10.0 / (dt > 0 ? dt : 0.001), found);
            }
            imp_gc_remove_root(&list);
        }
        imp_gc_remove_root(&big);
    }

    /* ---- 7. 堆自洽 ---- */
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