/* test_gc.c —— 值表示 / 对象层 / 标记清扫 GC 的验证与基准
 *
 * 正确性部分专打四个坑：
 *   1. 根保活（该活的不能死）
 *   2. 无根回收（该死的要死）
 *   3. 循环引用（引用计数回收不了的结构，标记清扫必须收到）
 *   4. 堆自洽（对象头被踩坏要立刻报）
 *
 * 基准部分回答「性能怎么快怎么来」到底快了多少：
 *   池化分配 vs malloc、NaN-boxing 算术 vs 装箱对象。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "imp_alloc.h"
#include "imp_dict.h"
#include "imp_gc.h"
#include "imp_obj.h"
#include "imp_value.h"

static int failures = 0;

static void ok(int cond, const char *what, long a, long b)
{
    if (cond) return;
    failures++;
    if (failures <= 25) printf("  [FAIL] %s (%ld vs %ld)\n", what, a, b);
}

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
static double now_ms(void)
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)f.QuadPart;
}

/* ---------------- 值表示 ---------------- */

static void test_value(void)
{
    ImpV a = imp_v_int(2), b = imp_v_int(3);
    ImpV d = imp_v_double(0.5);

    ok(sizeof(ImpV) == 8, "ImpV 必须是 8 字节", (long)sizeof(ImpV), 8);
    ok(imp_v_is_int(a), "int 标签", 0, 0);
    ok(imp_v_is_double(d), "double 标签", 0, 0);
    ok(imp_v_as_int(a) == 2, "int 取值", imp_v_as_int(a), 2);
    ok(imp_v_as_double(d) == 0.5, "double 取值", 0, 0);

    ok(imp_v_as_int(imp_v_add(a, b)) == 5, "int 加法走整数路径", imp_v_as_int(imp_v_add(a, b)), 5);
    ok(imp_v_as_int(imp_v_mul(a, b)) == 6, "int 乘法", imp_v_as_int(imp_v_mul(a, b)), 6);
    ok(imp_v_is_double(imp_v_div(imp_v_int(1), imp_v_int(2))), "除法出 double", 0, 0);

    /* 溢出必须升格、不能环绕。这个用例不装大整数钩子（没调 imp_int_init），
     * 所以升格目标是 double —— 值表示层的既定退化路径（imp_value.h 注释里写明）。
     * 立即数现在是 47 位，溢出点从 2^31 挪到 2^46。 */
    ok(!imp_v_is_double(imp_v_add(imp_v_int(2147483647), imp_v_int(1))),
       "2^31 不再是溢出点", 0, 0);
    ok(imp_v_is_double(imp_v_add(imp_v_int(70368744177663LL), imp_v_int(1))),
       "立即数溢出升格 double", 0, 0);
    ok(imp_v_as_double(imp_v_add(imp_v_int(70368744177663LL), imp_v_int(1))) == 70368744177664.0,
       "升格后的值精确", 0, 0);

    /* 负数与零 */
    ok(imp_v_as_int(imp_v_int(-7)) == -7, "负 int", imp_v_as_int(imp_v_int(-7)), -7);
    ok(imp_v_as_double(imp_v_double(-0.0)) == 0.0, "-0.0 仍是 double", 0, 0);

    /* NaN 必须被归一，否则会被误判成标签值 */
    {
        ImpV nan1 = imp_v_double(0.0 / 0.0);
        ImpV nan2 = imp_v_double(0.0 / 0.0);
        ok(imp_v_is_double(nan1), "NaN 仍是 double", 0, 0);
        ok(nan1 == nan2, "NaN 位型唯一", 0, 0);
    }

    /* 指针不能占用整数空间 */
    {
        int local;
        ImpV p = imp_v_ptr(&local);
        ok(imp_v_is_ptr(p), "指针标签", 0, 0);
        ok(imp_v_as_ptr(p) == &local, "指针还原", 0, 0);
    }

    /* Python 语义的整除/取模：向下取整，不是截断 */
    ok(imp_v_as_int(imp_v_floordiv(imp_v_int(-7), imp_v_int(2))) == -4, "-7 // 2 == -4",
       imp_v_as_int(imp_v_floordiv(imp_v_int(-7), imp_v_int(2))), -4);
    ok(imp_v_as_int(imp_v_mod(imp_v_int(-7), imp_v_int(3))) == 2, "-7 % 3 == 2",
       imp_v_as_int(imp_v_mod(imp_v_int(-7), imp_v_int(3))), 2);
    ok(imp_v_as_int(imp_v_mod(imp_v_int(7), imp_v_int(-3))) == -2, "7 % -3 == -2",
       imp_v_as_int(imp_v_mod(imp_v_int(7), imp_v_int(-3))), -2);

    /* 真值 */
    ok(!imp_v_truthy(imp_v_int(0)), "0 为假", 0, 0);
    ok(!imp_v_truthy(imp_v_nil()), "nil 为假", 0, 0);
    ok(imp_v_truthy(imp_v_int(-1)), "-1 为真", 0, 0);
    ok(imp_v_truthy(imp_v_bool(1)), "true 为真", 0, 0);
}

/* ---------------- 分配器 ---------------- */

static void test_alloc(void)
{
    ImpAllocStats st;
    void *a[10000];
    int i;
    size_t before;

    imp_alloc_init();
    imp_alloc_reset_peak();

    for (i = 0; i < 10000; i++) {
        a[i] = imp_alloc(48);
        ok(a[i] != NULL, "分配非空", i, 0);
        memset(a[i], 0xAB, 48);
    }
    imp_alloc_stats(&st);
    ok(st.live_blocks == 10000, "活块计数", (long)st.live_blocks, 10000);
    ok(st.live_bytes == 10000 * 48, "活字节计数", (long)st.live_bytes, 10000 * 48);

    /* 释放一半，再分配，应该复用而不是新切 chunk */
    before = st.os_bytes;
    for (i = 0; i < 5000; i++) imp_free(a[i]);
    for (i = 0; i < 5000; i++) a[i] = imp_alloc(48);
    imp_alloc_stats(&st);
    ok(st.os_bytes == before, "释放后复用空闲链，不再向系统要内存", (long)st.os_bytes, (long)before);

    for (i = 0; i < 10000; i++) imp_free(a[i]);
    imp_alloc_stats(&st);
    ok(st.live_blocks == 0, "全部释放后活块为 0", (long)st.live_blocks, 0);

    /* 超过最大档（1 MiB）走独占 chunk，账也要对得上。
     * 注意别用 5000 这种值：它在 8192 档里，根本走不到这个分支。 */
    {
        void *p = imp_alloc(1500000);
        imp_alloc_stats(&st);
        ok(st.large_allocs == 1, "超过 1 MiB 走独占 chunk", (long)st.large_allocs, 1);
        imp_free(p);
        imp_alloc_stats(&st);
        ok(st.live_blocks == 0 && st.live_bytes == 0, "大对象释放后账目归零",
           (long)st.live_bytes, 0);
    }

    /* 重复释放不能崩 */
    {
        void *p = imp_alloc(32);
        imp_free(p);
        imp_free(p);
        ok(1, "重复释放被挡住", 0, 0);
    }
}

/* ---------------- GC ---------------- */

static ImpV g_root = 0;

static void test_gc_basic(void)
{
    size_t base;
    int i;

    imp_gc_collect();
    base = imp_gc_live_objects();

    /* 1. 无根对象必须被收掉 */
    for (i = 0; i < 10000; i++) imp_str_new("garbage", 7);
    ok(imp_gc_live_objects() > base, "分配后对象增加", 0, 0);
    imp_gc_collect();
    ok(imp_gc_live_objects() == base, "无根对象全部回收",
       (long)imp_gc_live_objects(), (long)base);

    /* 2. 有根对象必须活着 */
    g_root = 0;
    imp_gc_add_root(&g_root);
    g_root = imp_str_new("keep me", 7);
    for (i = 0; i < 5000; i++) imp_str_new("junk", 4);
    imp_gc_collect();
    ok(imp_gc_live_objects() == base + 1, "有根对象存活", (long)imp_gc_live_objects(), (long)(base + 1));
    ok(strcmp(imp_str_data(g_root), "keep me") == 0, "内容未被破坏", 0, 0);
    ok(imp_str_bytes(g_root) == 7, "长度正确", (long)imp_str_bytes(g_root), 7);

    /* 3. 临时根 */
    {
        ImpV *slot = imp_gc_push_temp(imp_str_new("temp", 4));
        ok(slot != NULL, "临时根入栈", 0, 0);
        for (i = 0; i < 3000; i++) imp_str_new("noise", 5);
        imp_gc_collect();
        ok(imp_gc_live_objects() == base + 2, "临时根保住对象",
           (long)imp_gc_live_objects(), (long)(base + 2));
        imp_gc_pop_temps(1);
        imp_gc_collect();
        ok(imp_gc_live_objects() == base + 1, "临时根出栈后可回收",
           (long)imp_gc_live_objects(), (long)(base + 1));
    }

    imp_gc_remove_root(&g_root);
    g_root = imp_v_nil();
    imp_gc_collect();
    ok(imp_gc_live_objects() == base, "移除根后回收", (long)imp_gc_live_objects(), (long)base);
}

static void test_gc_cycle(void)
{
    size_t base;
    ImpV a, b, d;

    imp_gc_collect();
    base = imp_gc_live_objects();

    /* 两个列表互相引用：引用计数会泄漏，标记清扫必须收回 */
    a = imp_list_obj_new(4);
    b = imp_list_obj_new(4);
    imp_gc_push_temp(a);
    imp_gc_push_temp(b);
    imp_list_obj_push(a, b);
    imp_list_obj_push(b, a);
    ok(imp_gc_live_objects() == base + 2, "环存在时对象活着", 0, 0);

    imp_gc_pop_temps(2);                 /* 丢掉外部引用，环自己指向自己 */
    imp_gc_collect();
    ok(imp_gc_live_objects() == base, "循环引用被回收",
       (long)imp_gc_live_objects(), (long)base);

    /* 字典里放列表，列表里放字典，同样要收 */
    d = imp_dict_obj_new();
    a = imp_list_obj_new(2);
    imp_gc_push_temp(d);
    imp_gc_push_temp(a);
    imp_dict_obj_set(d, "list", 4, a);
    imp_list_obj_push(a, d);
    ok(imp_dict_obj_len(d) == 1, "字典长度", (long)imp_dict_obj_len(d), 1);
    imp_gc_pop_temps(2);
    imp_gc_collect();
    ok(imp_gc_live_objects() == base, "字典-列表环被回收",
       (long)imp_gc_live_objects(), (long)base);
}

static void test_obj_api(void)
{
    ImpV s1, s2, l, d, out = 0;
    char msg[256] = {0};

    s1 = imp_str_new("Impor", 5);
    s2 = imp_str_new("Impor", 5);
    imp_gc_push_temp(s1);
    imp_gc_push_temp(s2);
    ok(imp_str_equal(s1, s2), "字符串内容相等", 0, 0);
    ok(imp_str_hash(s1) == imp_str_hash(s2), "哈希一致", 0, 0);
    ok(strcmp(imp_obj_type_name(s1), "str") == 0, "类型名 str", 0, 0);

    /* 中文切片：按码位算，不能切出半个字符 */
    {
        ImpV cn = imp_str_new("中文测试", 12);
        ImpV sub;
        imp_gc_push_temp(cn);
        sub = imp_str_slice_cp(cn, 1, 3);
        ok(imp_str_bytes(sub) == 6 && memcmp(imp_str_data(sub), "文测", 6) == 0,
           "中文按码位切片", (long)imp_str_bytes(sub), 6);
        imp_gc_pop_temps(1);
    }

    l = imp_list_obj_new(2);
    imp_gc_push_temp(l);
    {
        int i;
        for (i = 0; i < 1000; i++) imp_list_obj_push(l, imp_v_int(i));
    }
    ok(imp_list_obj_len(l) == 1000, "列表扩到 1000", (long)imp_list_obj_len(l), 1000);
    ok(imp_v_as_int(imp_list_obj_get(l, 999)) == 999, "末元素", imp_v_as_int(imp_list_obj_get(l, 999)), 999);

    d = imp_dict_obj_new();
    imp_gc_push_temp(d);
    imp_dict_obj_set(d, "n", 1, imp_v_int(42));
    imp_dict_obj_set(d, "s", 1, s1);
    ok(imp_dict_obj_get(d, "n", 1, &out) && imp_v_as_int(out) == 42, "字典取 int", 0, 0);
    ok(imp_dict_obj_get(d, "s", 1, &out) && imp_str_equal(out, s1), "字典取 str", 0, 0);
    ok(!imp_dict_obj_get(d, "zz", 2, &out), "不存在的键", 0, 0);
    imp_dict_obj_del(d, "n", 1);
    ok(imp_dict_obj_len(d) == 1, "删除后长度", (long)imp_dict_obj_len(d), 1);

    ok(imp_gc_check_heap(msg, sizeof(msg)) == 0, msg[0] ? msg : "堆自洽", 0, 0);

    imp_gc_pop_temps(3);
}

/* 分代：老对象持有年轻对象，靠写屏障跨多轮年轻代回收活下来 */
static void test_gc_generational(void)
{
    ImpGcStats st;
    char msg[256] = {0};
    ImpV L;
    int i, bad = 0;

    imp_gc_collect();
    L = imp_list_obj_new(4);
    imp_gc_push_temp(L);

    /* 一边往里塞、一边造垃圾，逼出很多次年轻代回收 */
    for (i = 0; i < 20000; i++) {
        imp_list_obj_push(L, imp_str_new("young", 5));
        imp_str_new("trash trash trash", 17);
        if ((i & 1023) == 0) imp_gc_collect_minor();
    }
    ok(imp_list_obj_len(L) == 20000, "多轮年轻代回收后列表长度不变",
       (long)imp_list_obj_len(L), 20000);

    /* 再推几轮，把列表熬进老年代 */
    for (i = 0; i < 6; i++) imp_gc_collect_minor();
    imp_gc_stats(&st);
    ok(st.promoted > 0, "对象被晋升进老年代", (long)st.promoted, 0);
    ok(st.minor_collections > 0, "发生过年轻代回收", (long)st.minor_collections, 0);
    ok(st.old_bytes > 0, "老年代有字节", (long)st.old_bytes, 0);

    /* 关键用例：列表已经是老对象了，再往里塞年轻字符串 */
    for (i = 0; i < 200; i++) imp_list_obj_push(L, imp_str_new("fresh", 5));
    for (i = 0; i < 4; i++) imp_gc_collect_minor();

    ok(imp_list_obj_len(L) == 20200, "写入老列表后长度正确",
       (long)imp_list_obj_len(L), 20200);
    for (i = 20000; i < 20200; i++) {
        ImpV v = imp_list_obj_get(L, i);
        if (!imp_v_is_ptr(v) || imp_str_bytes(v) != 5 || memcmp(imp_str_data(v), "fresh", 5) != 0) bad++;
    }
    ok(bad == 0, "老列表里的年轻字符串经多轮回收仍在", bad, 0);

    /* 整堆回收之后一切都还在 */
    imp_gc_collect();
    ok(imp_list_obj_len(L) == 20200, "整堆回收后长度正确",
       (long)imp_list_obj_len(L), 20200);
    ok(imp_gc_check_heap(msg, sizeof(msg)) == 0, msg[0] ? msg : "分代后堆自洽", 0, 0);

    imp_gc_pop_temps(1);
    imp_gc_collect();
    ok(imp_gc_live_objects() < 100, "丢掉根之后整堆能收干净",
       (long)imp_gc_live_objects(), 100);
}

/* 分代到底省了多少停顿：同一堆，比「只扫年轻代」和「整堆扫」 */
static void bench_gc_pause(void)
{
    ImpGcStats st;
    ImpV keep;
    double t0, t1, minor_us, major_us;
    int i, round;

    imp_gc_collect();
    keep = imp_list_obj_new(4);
    imp_gc_push_temp(keep);
    for (i = 0; i < 40000; i++) imp_list_obj_push(keep, imp_str_new("live", 4));
    for (i = 0; i < 6; i++) imp_gc_collect_minor();     /* 先把它们熬成老年代 */
    imp_gc_stats(&st);
    printf("  分代基准：老年代 %zu 个对象 / %.1f MB\n",
           st.live_objects, st.old_bytes / 1048576.0);

    imp_gc_set_minor_threshold(64u * 1024u * 1024u);    /* 手动控制，不让它自己触发 */
    t0 = now_ms();
    for (round = 0; round < 100; round++) {
        for (i = 0; i < 2000; i++) imp_str_new("garbage", 7);
        imp_gc_collect_minor();
    }
    t1 = now_ms();
    minor_us = (t1 - t0) * 1000.0 / 100.0;

    t0 = now_ms();
    imp_gc_collect();
    t1 = now_ms();
    major_us = (t1 - t0) * 1000.0;

    printf("  年轻代回收 %6.1f us/次   整堆回收 %6.1f us/次   （快 %.1f 倍）\n",
           minor_us, major_us, major_us / (minor_us > 0 ? minor_us : 1));
    (void)st.pause_minor_max;

    imp_gc_pop_temps(1);
    imp_gc_collect();
}

/* 自动回收：分配量超过水位必须自己触发，内存有上界 */
static void test_gc_auto(void)
{
    int i;
    size_t peak_before;
    ImpGcStats st;

    imp_gc_collect();
    peak_before = imp_gc_live_bytes();

    for (i = 0; i < 300000; i++) {
        ImpV s = imp_str_new("temp", 4);
        (void)s;                          /* 故意不留根 */
    }
    imp_gc_stats(&st);
    ok(st.collections > 0, "水位触发过 GC", (long)st.collections, 0);
    ok(imp_gc_live_bytes() < 4u * 1024u * 1024u, "内存没有无界增长",
       (long)imp_gc_live_bytes(), 4 * 1024 * 1024);
    printf("  30 万临时字符串：GC %zu 次，峰值 %.1f MB，当前存活 %zu 个\n",
           st.collections, st.peak_bytes / 1048576.0, imp_gc_live_objects());
    (void)peak_before;
}

/* ---------------- 基准 ---------------- */

static void bench_alloc(void)
{
    const int N = 1000000;
    int i;
    double t0, t1;
    void *p;
    ImpAllocStats st;

    /* 池化分配器 */
    imp_alloc_reset_peak();
    t0 = now_ms();
    for (i = 0; i < N; i++) {
        p = imp_alloc(48);
        *(volatile long long *)p = i;
        imp_free(p);
    }
    t1 = now_ms();
    printf("  分配器  1e6 次 alloc+free(48B)：%6.1f ms  (%5.1f M 次/秒)\n",
           t1 - t0, N / (t1 - t0) / 1000.0);

    /* 对照：malloc/free */
    t0 = now_ms();
    for (i = 0; i < N; i++) {
        p = malloc(48);
        *(volatile long long *)p = i;
        free(p);
    }
    t1 = now_ms();
    printf("  malloc  1e6 次 alloc+free(48B)：%6.1f ms  (%5.1f M 次/秒)\n",
           t1 - t0, N / (t1 - t0) / 1000.0);

    imp_alloc_stats(&st);
    printf("  分配器累计：向系统要了 %.1f MB，%zu 个 chunk\n",
           st.os_bytes / 1048576.0, st.chunks);
}

static void bench_value(void)
{
    const int N = 10000000;
    int i;
    double t0, t1;
    ImpV acc = imp_v_int(0);
    volatile int sink = 0;

    /* NaN-boxing：纯整数运算，不碰堆 */
    t0 = now_ms();
    for (i = 0; i < N; i++) {
        acc = imp_v_add(acc, imp_v_int(i & 7));
        if (imp_v_as_int(acc) > 1000000) acc = imp_v_int(0);
    }
    t1 = now_ms();
    sink = imp_v_as_int(acc);
    printf("  NaN-box  1e7 次整数加法：%6.1f ms  (%5.1f M 次/秒)\n",
           t1 - t0, N / (t1 - t0) / 1000.0);

    /* double 路径 */
    t0 = now_ms();
    {
        ImpV d = imp_v_double(0.0);
        for (i = 0; i < N; i++) d = imp_v_add(d, imp_v_double(0.5));
        sink += (int)imp_v_as_double(d);
    }
    t1 = now_ms();
    printf("  NaN-box  1e7 次 double 加法：%6.1f ms  (%5.1f M 次/秒)\n",
           t1 - t0, N / (t1 - t0) / 1000.0);

    /* 对照：每次运算都装箱到堆上（模拟「最朴素的实现」） */
    t0 = now_ms();
    {
        long long boxed = 0;
        for (i = 0; i < N; i++) {
            long long *cell = (long long *)malloc(sizeof(long long));
            *cell = boxed + (i & 7);
            boxed = *cell;
            free(cell);
            if (boxed > 1000000) boxed = 0;
        }
        sink += (int)boxed;
    }
    t1 = now_ms();
    printf("  装箱堆  1e7 次整数加法：%6.1f ms  (%5.1f M 次/秒)\n",
           t1 - t0, N / (t1 - t0) / 1000.0);
    (void)sink;
}

static void bench_string(void)
{
    const int N = 200000;
    int i;
    double t0, t1;
    ImpV s;

    imp_gc_set_threshold(64u * 1024u * 1024u);
    t0 = now_ms();
    s = imp_str_new("", 0);
    {
        ImpV *slot = imp_gc_push_temp(s);
        for (i = 0; i < 2000; i++) {
            ImpV t = imp_str_new("abcdefghijklmnop", 16);   /* 16 字节 */
            imp_list_obj_push(imp_list_obj_new(1), t);      /* 顺手产点垃圾 */
        }
        (void)slot;
        imp_gc_pop_temps(1);
    }
    t1 = now_ms();
    printf("  字符串  2000 次创建（16B）+ 列表垃圾：%.1f ms\n", t1 - t0);

    imp_gc_collect();
    t0 = now_ms();
    for (i = 0; i < N; i++) {
        ImpV t = imp_str_new("x", 1);
        (void)t;
    }
    t1 = now_ms();
    printf("  字符串  20 万次创建：%6.1f ms  (%5.1f M 次/秒)\n",
           t1 - t0, N / (t1 - t0) / 1000.0);
}

int main(void)
{
    ImpGcStats st;

    printf("ImporC 核心 · 值表示 / 对象层 / GC\n");

    imp_alloc_init();
    imp_gc_init(1u * 1024u * 1024u);
    imp_obj_init();

    test_value();
    test_alloc();
    test_gc_basic();
    test_gc_cycle();
    test_obj_api();
    test_gc_generational();
    test_gc_auto();

    imp_gc_stats(&st);
    printf("  GC 统计：回收 %zu 次（年轻代 %zu / 整堆 %zu），晋升 %zu 个，峰值 %.1f MB\n",
           st.collections, st.minor_collections, st.major_collections, st.promoted,
           st.peak_bytes / 1048576.0);
    printf("  停顿：年轻代最长 %.1f us，整堆最长 %.1f us\n",
           st.pause_minor_max, st.pause_major_max);

    printf("--- 基准 ---\n");
    bench_alloc();
    bench_value();
    bench_string();
    bench_gc_pause();

    imp_gc_shutdown();
    imp_alloc_shutdown();

    printf("%s  失败 %d 项\n", failures ? "测试未通过：" : "全部测试通过。", failures);
    return failures;
}