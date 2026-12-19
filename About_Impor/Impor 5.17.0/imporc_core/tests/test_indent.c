/* test_indent.c —— 缩进块语法（Impor 的真实写法）端到端验证
 *
 * 语言里没有 { } 也没有冒号，块完全靠缩进：
 *     def f(x)
 *         return x
 * 这里验证：def / if-elif-else / while / for / 嵌套 / 空行与纯注释行 /
 * 文件末尾自动收尾 / 花括号老写法仍然兼容。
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
#include "imp_set.h"   /* imp_set_init()：tcc 允许隐式声明，clang（64 位构建）不允许 */
#include "imp_vm.h"

static int failures = 0;

static void ok(int cond, const char *what, long a, long b)
{
    if (cond) return;
    failures++;
    if (failures <= 30) printf("  [FAIL] %s (%ld vs %ld)\n", what, a, b);
}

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

static long run_int(const char *src) { return (long)imp_v_as_int(run_src(src)); }

static const char *run_str(const char *src)
{
    ImpV r = run_src(src);
    if (!imp_v_is_ptr(r)) return "<not-str>";
    return ((ImpStr *)imp_v_as_ptr(r))->data;
}

/* 递归 + 缩进 if */
static void test_recursion(void)
{
    const char *src =
        "def fib(n)\n"
        "    if n < 2\n"
        "        return n\n"
        "    return fib(n - 1) + fib(n - 2)\n"
        "fib(15)\n";
    printf("--- 缩进块：递归 ---\n");
    ok(run_int(src) == 610, "fib(15) == 610", 0, 0);
}

/* if / elif / else 全链 */
static void test_elif(void)
{
    const char *src =
        "def grade(s)\n"
        "    if s >= 90\n"
        "        return 4\n"
        "    elif s >= 80\n"
        "        return 3\n"
        "    elif s >= 60\n"
        "        return 2\n"
        "    else\n"
        "        return 1\n"
        "grade(85) * 100 + grade(95) * 10 + grade(30)\n";
    printf("--- 缩进块：elif ---\n");
    ok(run_int(src) == 341, "grade 链 341", 0, 0);
}

/* 嵌套 while + 空行 + 纯注释行 */
static void test_nested_while(void)
{
    const char *src =
        "var total = 0\n"
        "var i = 0\n"
        "while i < 10\n"
        "    var j = 0\n"
        "\n"
        "    // 注释行不影响缩进\n"
        "    while j < i\n"
        "        total = total + 1\n"
        "        j = j + 1\n"
        "    i = i + 1\n"
        "total\n";
    printf("--- 缩进块：嵌套 while ---\n");
    ok(run_int(src) == 45, "三角数 45", 0, 0);
}

/* for + continue + 缩进 if */
static void test_for(void)
{
    const char *src =
        "var acc = 0\n"
        "for k in [1, 2, 3, 4]\n"
        "    if k == 3\n"
        "        continue\n"
        "    acc = acc + k\n"
        "acc\n";
    printf("--- 缩进块：for/continue ---\n");
    ok(run_int(src) == 7, "跳 3 求和 7", 0, 0);
}

/* 块结束在文件末尾（EOF 自动补 DEDENT） */
static void test_eof_dedent(void)
{
    const char *src =
        "var s = 0\n"
        "var n = 1\n"
        "while n <= 5\n"
        "    s = s + n * n\n"
        "    n = n + 1\n"
        "s\n";
    printf("--- 缩进块：文件末尾 ---\n");
    ok(run_int(src) == 55, "平方和 55", 0, 0);
}

/* 字符串返回值 */
static void test_str(void)
{
    const char *src =
        "def tag(n)\n"
        "    if n > 0\n"
        "        return \"pos\"\n"
        "    return \"neg\"\n"
        "tag(1) + tag(0)\n";
    printf("--- 缩进块：字符串 ---\n");
    ok(strcmp(run_str(src), "posneg") == 0, "posneg", 0, 0);
}

/* 花括号老写法仍要能用，且两种写法能混在同一条语句链上 */
static void test_brace_still_works(void)
{
    const char *src =
        "def add(a, b) {\n"
        "    return a + b\n"
        "}\n"
        "var v = add(2, 3)\n"
        "if v == 5 { v = v * 2 }\n"
        "v\n";
    printf("--- 花括号兼容 ---\n");
    ok(run_int(src) == 10, "add + 花括号 if", 0, 0);
}

/* 缩进的 if 后面接 else，else 里再嵌套缩进块 */
static void test_else_nested(void)
{
    const char *src =
        "def pick(a)\n"
        "    if a > 10\n"
        "        return 1\n"
        "    else\n"
        "        var t = a * 2\n"
        "        if t > 10\n"
        "            return 2\n"
        "        return 3\n"
        "pick(20) * 100 + pick(6) * 10 + pick(1)\n";
    printf("--- 缩进块：else 内嵌套 ---\n");
    ok(run_int(src) == 123, "多层 else", 0, 0);
}

int main(void)
{
    imp_alloc_init();
    imp_gc_init(4u * 1024u * 1024u);
    imp_obj_init();
    imp_int_init();
    imp_set_init();
    imp_vm_init();

    test_recursion();
    test_elif();
    test_nested_while();
    test_for();
    test_eof_dedent();
    test_str();
    test_brace_still_works();
    test_else_nested();

    if (failures) printf("test_indent: %d 项失败\n", failures);
    else printf("test_indent: 全部通过\n");
    return failures ? 1 : 0;
}