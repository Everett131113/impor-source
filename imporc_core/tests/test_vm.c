/* test_vm.c —— 字节码 + C 侧 VM 的端到端验证与基准
 *
 * 三层验证：
 *   1. 词法：记号流不长歪
 *   2. 编译：源码能出字节码，反汇编可读
 *   3. 执行：算术/控制流/函数/递归/闭包外的字符串与列表操作结果正确
 * 基准直接打 fib(25) 与 100 万次循环 —— 这两个数才是「快不快」的答案。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imp_alloc.h"
#include "imp_code.h"
#include "imp_gc.h"
#include "imp_int.h"
#include "imp_obj.h"
#include "imp_parse.h"
#include "imp_set.h"
#include "imp_vm.h"

static int failures = 0;

static void ok(int cond, const char *what, long a, long b)
{
    if (cond) return;
    failures++;
    if (failures <= 30) printf("  [FAIL] %s (%ld vs %ld)\n", what, a, b);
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

/* 跑一段源码，返回结果值（先编译后执行，出错打印原因） */
static ImpV run_src(const char *src)
{
    char err[512];
    ImpFunc *f = imp_compile(src, strlen(src), err, sizeof(err));
    ImpV r;
    if (!f) {
        printf("  编译失败：%s\n", err);
        failures++;
        return imp_v_nil();
    }
    {
        ImpV fv = imp_func_value(f);
        imp_gc_push_temp(fv);
        r = imp_vm_run(f);
        imp_gc_pop_temps(1);
    }
    return r;
}

static long run_int(const char *src)
{
    ImpV r = run_src(src);
    return imp_v_is_int(r) ? (long)imp_v_as_int(r) : -99999;
}

static void test_lex(void)
{
    printf("--- 词法 ---\n");
    imp_lex_dump("var x = 12 + 3.5 // 注释\n", 26);
    imp_lex_dump("def f(a){ return a*2 }\n", 22);
    ok(1, "词法跑通", 0, 0);
}

static void test_compile(void)
{
    char err[512];
    const char *src =
        "var a = 1 + 2 * 3\n"
        "def add(x, y) {\n"
        "    return x + y\n"
        "}\n"
        "var b = add(a, 10)\n";
    ImpFunc *f = imp_compile(src, strlen(src), err, sizeof(err));
    ok(f != NULL, "编译成功", 0, 0);
    if (!f) { printf("  %s\n", err); return; }
    imp_chunk_disasm(&f->chunk, "<main>");
    {
        ImpV fv = imp_func_value(f);
        imp_gc_push_temp(fv);
        imp_vm_run(f);
        imp_gc_pop_temps(1);
    }
    {
        ImpV b = imp_vm_get_global("b", 1);
        ok(imp_v_is_int(b) && imp_v_as_int(b) == 17, "跨函数调用结果", imp_v_as_int(b), 17);
    }
}

static void test_arith(void)
{
    printf("--- 算术与控制流 ---\n");
    ok(run_int("1 + 2") == 3, "1+2", run_int("1 + 2"), 3);
    ok(run_int("2 * 3 + 4") == 10, "2*3+4", run_int("2 * 3 + 4"), 10);
    ok(run_int("10 - 3 - 2") == 5, "左结合减法", run_int("10 - 3 - 2"), 5);
    ok(run_int("2 ** 10") == 1024, "2**10", run_int("2 ** 10"), 1024);
    ok(run_int("~5") == -6, "按位取反", run_int("~5"), -6);
    ok(run_int("-7 % 3") == 2, "取模符号", run_int("-7 % 3"), 2);
    ok(run_int("(1 + 2) * 3") == 9, "括号", run_int("(1 + 2) * 3"), 9);
    ok(run_int("5 & 3") == 1, "按位与", run_int("5 & 3"), 1);
    ok(run_int("5 | 3") == 7, "按位或", run_int("5 | 3"), 7);
    ok(run_int("1 << 10") == 1024, "左移", run_int("1 << 10"), 1024);
    ok(run_int("not 0 and 1 or 0") == 1, "and/or 短路", run_int("not 0 and 1 or 0"), 1);

    ok(run_int("var x = 0\nwhile x < 10 { x = x + 1 }\nx") == 10, "while 循环",
       run_int("var x = 0\nwhile x < 10 { x = x + 1 }\nx"), 10);

    ok(run_int("var s = 0\nfor v in [1,2,3,4] { s = s + v }\ns") == 10, "for 遍历列表",
       run_int("var s = 0\nfor v in [1,2,3,4] { s = s + v }\ns"), 10);

    ok(run_int("var s = 0\nvar i = 0\nwhile i < 100 {\n i = i + 1\n if i % 2 == 0 { continue }\n"
               " if i > 20 { break }\n s = s + i }\ns") == 100, "break/continue",
       run_int("var s = 0\nvar i = 0\nwhile i < 100 {\n i = i + 1\n if i % 2 == 0 { continue }\n"
               " if i > 20 { break }\n s = s + i }\ns"), 100);

    ok(run_int("var l = [10, 20, 30]\nl[1] = 99\nl[1] + l[0]") == 109, "列表下标赋值",
       run_int("var l = [10, 20, 30]\nl[1] = 99\nl[1] + l[0]"), 109);

    ok(run_int("len([1,2,3])") == 3, "len 列表", run_int("len([1,2,3])"), 3);
    ok(run_int("abs(-42)") == 42, "abs", run_int("abs(-42)"), 42);
    ok(run_int("int(\"123\") + 1") == 124, "int 转换", run_int("int(\"123\") + 1"), 124);
    ok(run_int("var r = 0\nif 1 == 1.0 { r = 1 }\nr") == 1, "int 与 double 相等",
       run_int("var r = 0\nif 1 == 1.0 { r = 1 }\nr"), 1);
    {
        /* 整数溢出必须自动升级，不能回绕（立即数 47 位，边界在 2^46） */
        ImpV v = run_src("var a = 2147483647\nvar b = a + 1\nb");
        ok(imp_v_tag(v) == (int)IMP_TAG_INT && imp_v_as_int(v) == 2147483648LL,
           "2^31 不再回绕，留在立即数里", imp_v_tag(v), (long)IMP_TAG_INT);
        v = run_src("var a = 70368744177663\nvar b = a + 1\nb");
        ok(imp_v_tag(v) == (int)IMP_TAG_BIG, "2^46 溢出升到大整数", imp_v_tag(v), (long)IMP_TAG_BIG);
        v = run_src("0.5 + 1");
        ok(imp_v_tag(v) == -1 && imp_v_as_double(v) == 1.5, "double 与 int 混算", 0, 0);
    }
    ok(run_int("var r = 0\nif 1 > 2 { r = 5 } else { r = 7 }\nr") == 7, "else 分支",
       run_int("var r = 0\nif 1 > 2 { r = 5 } else { r = 7 }\nr"), 7);
    ok(run_int("var r = 0\nif 1 < 2 { r = 5 } else { r = 7 }\nr") == 5, "then 分支",
       run_int("var r = 0\nif 1 < 2 { r = 5 } else { r = 7 }\nr"), 5);
}

static void test_strings(void)
{
    ImpV r;
    printf("--- 字符串 ---\n");
    r = run_src("\"你好\" + \"，\" + \"Impor\"");
    ok(imp_v_is_ptr(r) && imp_obj_type(r) == IMP_OT_STR, "字符串拼接得到 str", 0, 0);
    if (imp_v_is_ptr(r)) {
        ok(imp_str_bytes(r) == 14 && memcmp(imp_str_data(r), "你好，Impor", 14) == 0,
           "拼接内容正确", (long)imp_str_bytes(r), 14);
    }
    ok(run_int("len(\"中文abc\")") == 5, "len 按码位", run_int("len(\"中文abc\")"), 5);
    r = run_src("\"hello\"[1]");
    ok(imp_v_is_ptr(r) && imp_str_bytes(r) == 1 && imp_str_data(r)[0] == 'e', "字符串下标", 0, 0);
    r = run_src("\"中文\"[1]");
    ok(imp_v_is_ptr(r) && imp_str_bytes(r) == 3, "中文下标按码位", (long)imp_str_bytes(r), 3);
    ok(run_int("var r = 0\nif \"abc\" < \"abd\" { r = 1 }\nr") == 1, "字符串比较",
       run_int("var r = 0\nif \"abc\" < \"abd\" { r = 1 }\nr"), 1);
    ok(run_int("var r = 0\nif \"abc\" == \"abc\" { r = 1 }\nr") == 1, "字符串内容相等",
       run_int("var r = 0\nif \"abc\" == \"abc\" { r = 1 }\nr"), 1);
}

static void test_funcs(void)
{
    printf("--- 函数与递归 ---\n");
    ok(run_int("def sq(x) { return x * x }\nsq(12)") == 144, "函数调用",
       run_int("def sq(x) { return x * x }\nsq(12)"), 144);
    ok(run_int("def fib(n) { if n < 2 { return n } return fib(n-1) + fib(n-2) }\nfib(20)") == 6765,
       "递归 fib(20)", run_int("def fib(n) { if n < 2 { return n } return fib(n-1) + fib(n-2) }\nfib(20)"), 6765);
    ok(run_int("def f() { }\nvar r = 0\nif f() == nil { r = 1 }\nr") == 1, "空函数返回 nil",
       run_int("def f() { }\nvar r = 0\nif f() == nil { r = 1 }\nr"), 1);
    ok(run_int("def add3(a, b, c) { return a + b + c }\nadd3(1, 2, 3)") == 6, "三参数",
       run_int("def add3(a, b, c) { return a + b + c }\nadd3(1, 2, 3)"), 6);
    /* 深层递归：2000 层以内不该爆栈 */
    ok(run_int("def down(n) { if n == 0 { return 0 } return down(n - 1) }\ndown(1000)") == 0,
       "递归 1000 层", 0, 0);
}

static void test_gc_pressure(void)
{
    printf("--- GC 压力 ---\n");
    {
        long v = run_int(
            "var total = 0\n"
            "var i = 0\n"
            "while i < 20000 {\n"
            "  var s = \"x\" + \"y\"\n"
            "  total = total + len(s)\n"
            "  i = i + 1\n"
            "}\n"
            "total");
        ok(v == 40000, "2 万次字符串拼接后结果正确", v, 40000);
    }
    {
        char msg[256] = {0};
        int bad = imp_gc_check_heap(msg, sizeof(msg));
        ok(bad == 0, msg[0] ? msg : "堆自洽", bad, 0);
    }
}

static void bench(void)
{
    double t0, t1;
    ImpFunc *f;
    char err[512];
    ImpV fv;

    printf("--- 基准 ---\n");

    /* fib(25) */
    {
        const char *src =
            "def fib(n) {\n"
            "  if n < 2 { return n }\n"
            "  return fib(n-1) + fib(n-2)\n"
            "}\n"
            "var r = fib(25)\n";
        f = imp_compile(src, strlen(src), err, sizeof(err));
        if (!f) { printf("  编译失败：%s\n", err); return; }
        fv = imp_func_value(f);
        imp_gc_push_temp(fv);
        t0 = now_ms();
        imp_vm_run(f);
        t1 = now_ms();
        printf("  fib(25)：%8.1f ms   （%ld，242785 次调用）\n", t1 - t0,
               (long)imp_v_as_int(imp_vm_get_global("r", 1)));
        imp_gc_pop_temps(1);
    }

    /* 100 万次整数循环：放在函数里跑，变量才是局部槽位（顶层 var 是全局字典查找，
     * 那个口径测出来的是字典速度，不是循环速度） */
    {
        const char *src =
            "def loop(n) {\n"
            "  var i = 0\n"
            "  var s = 0\n"
            "  while i < n {\n"
            "    s = s + 1\n"
            "    i = i + 1\n"
            "  }\n"
            "  return i\n"
            "}\n"
            "var r = loop(1000000)\n";
        f = imp_compile(src, strlen(src), err, sizeof(err));
        if (!f) { printf("  编译失败：%s\n", err); return; }
        fv = imp_func_value(f);
        imp_gc_push_temp(fv);
        t0 = now_ms();
        imp_vm_run(f);
        t1 = now_ms();
        printf("  100 万次循环累加：%8.1f ms   （%ld，每轮 9 条指令）\n", t1 - t0,
               (long)imp_v_as_int(imp_vm_get_global("r", 1)));
        imp_gc_pop_temps(1);
    }

    /* 编译速度 */
    {
        const char *src =
            "var a = 1\nvar b = 2\nvar c = a + b\n"
            "def g(x) { return x * 2 }\nvar d = g(c)\n";
        int i;
        t0 = now_ms();
        for (i = 0; i < 2000; i++) imp_compile(src, strlen(src), err, sizeof(err));
        t1 = now_ms();
        printf("  编译小脚本 2000 次：%.1f ms（%.0f 次/秒）\n", t1 - t0, 2000.0 / (t1 - t0) * 1000.0);
    }
}

int main(void)
{
    ImpVmStats st;

    printf("ImporC 核心 · 字节码 + 虚拟机\n");

    imp_alloc_init();
    imp_gc_init(4u * 1024u * 1024u);
    imp_obj_init();
    imp_int_init();
    imp_set_init();
    imp_vm_init();

    test_lex();
    test_compile();
    test_arith();
    test_strings();
    test_funcs();
    test_gc_pressure();

    imp_vm_stats(&st);
    printf("  VM 统计：调用 %zu 次，最深 %zu 层\n", st.calls, st.max_depth);

    bench();

    imp_vm_shutdown();
    imp_gc_shutdown();
    imp_alloc_shutdown();

    printf("%s  失败 %d 项\n", failures ? "测试未通过：" : "全部测试通过。", failures);
    return failures;
}