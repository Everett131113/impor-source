/* bench_vm.c —— 纯进程内计时，避开进程启动噪声
 *
 * 每组跑 3 遍取最小：第一遍会有页错误和指令缓存冷启动，取最小才是稳态。
 */
#include <stdio.h>
#include <string.h>

#include "imp_alloc.h"
#include "imp_code.h"
#include "imp_gc.h"
#include "imp_int.h"
#include "imp_obj.h"
#include "imp_parse.h"
#include "imp_set.h"
#include "imp_vm.h"
#include "imp_time.h"

static double now_ms(void)
{
    return imp_time_ms();
}

static double run_script_min(const char *src, int repeat, ImpV *out)
{
    char err[512];
    ImpFunc *f = imp_compile(src, strlen(src), err, sizeof(err));
    double best = 1e9;
    int i;
    if (!f) { printf("  编译失败：%s\n", err); return -1.0; }
    {
        ImpV fv = imp_func_value(f);
        imp_gc_push_temp(fv);
        for (i = 0; i < repeat; i++) {
            double t0, t1;
            t0 = now_ms();
            *out = imp_vm_run(f);
            t1 = now_ms();
            if (t1 - t0 < best) best = t1 - t0;
        }
        imp_gc_pop_temps(1);
    }
    return best;
}

int main(void)
{
    ImpV r;

    imp_alloc_init();
    imp_gc_init(8u * 1024u * 1024u);
    imp_obj_init();
    imp_int_init();
    imp_set_init();
    imp_vm_init();
    setvbuf(stdout, NULL, _IONBF, 0);

    {
        const char *fib_src =
            "def fib(n) {\n"
            "  if n < 2 { return n }\n"
            "  return fib(n-1) + fib(n-2)\n"
            "}\n"
            "var r = fib(25)\n";
        double ms = run_script_min(fib_src, 3, &r);
        printf("fib(25)        %8.1f ms   -> %d\n", ms,
               (int)imp_v_as_int(imp_vm_get_global("r", 1)));
    }
    {
        const char *loop_src =
            "def sumto(n) {\n"
            "  var i = 0\n"
            "  var s = 0\n"
            "  while i < n {\n"
            "    s = s + 1\n"
            "    i = i + 1\n"
            "  }\n"
            "  return i\n"
            "}\n"
            "var r = sumto(1000000)\n";
        double ms = run_script_min(loop_src, 3, &r);
        printf("sumto(1e6)     %8.1f ms   -> %d  (%.1f ns/轮)\n", ms,
               (int)imp_v_as_int(imp_vm_get_global("r", 1)), ms * 1000.0 / 1000000.0);
    }
    {
        const char *str_src =
            "def build(n) {\n"
            "  var s = \"\"\n"
            "  var i = 0\n"
            "  while i < n {\n"
            "    s = s + \"x\"\n"
            "    i = i + 1\n"
            "  }\n"
            "  return len(s)\n"
            "}\n"
            "var r = build(20000)\n";
        double ms = run_script_min(str_src, 3, &r);
        printf("拼 2 万个字符   %8.1f ms   -> %d\n", ms,
               (int)imp_v_as_int(imp_vm_get_global("r", 1)));
    }
    {
        const char *call_src =
            "def add(a, b) { return a + b }\n"
            "var s = 0\n"
            "var i = 0\n"
            "while i < 1000000 {\n"
            "  s = add(s, 1)\n"
            "  i = i + 1\n"
            "}\n";
        double ms = run_script_min(call_src, 3, &r);
        printf("100 万次函数调用 %8.1f ms   (%.1f ns/次)\n", ms, ms * 1000.0 / 1000000.0);
    }
    return 0;
}