"""5.17.9 内置进快速计划的基准（扣固定开销版）。

总时间 = 固定开销（解析 + 建解释器 + 打印，实测 2~3 ms）+ 圈数 × 单圈成本。
所以每次都在同一个进程里先测一遍「不循环的同形程序」拿到这圈的固定开销，
再从总时间里减掉它，剩下的除以圈数就是单圈成本。
计划版跑 20 万圈、树遍历版跑 2 万圈（树遍历单圈十几 µs，再多就等太久），
每个形状取 3 次最小值。
"""
import os
import sys
import time

root = r"C:\Users\41482\Desktop\总Impor文件\关于Impor\Impor 5.17.0"
sys.path.insert(0, root)
os.chdir(root)
from impor import interpreter as I

N_FAST = 200000
N_SLOW = 20000

OVERHEAD_CODE = 'var s = "abcdefgh"\nvar i = 0\nvar n = 0\nprint(n, s, i)\n'

SHAPES = [
    ("n = n + 8（基线）", 'var s = "abcdefgh"\nvar i = 0\nvar n = 0\nwhile i < %d { n = n + 8\n i = i + 1 }\nprint(n)\n'),
    ("n = n + len(s)", 'var s = "abcdefgh"\nvar i = 0\nvar n = 0\nwhile i < %d { n = n + len(s)\n i = i + 1 }\nprint(n)\n'),
    ("t = str(i)", 'var t = ""\nvar i = 0\nwhile i < %d { t = str(i)\n i = i + 1 }\nprint(len(t))\n'),
    ('s = s + str(i)', 'var s = ""\nvar i = 0\nwhile i < %d { s = s + str(i)\n i = i + 1 }\nprint(len(s))\n'),
    ('n = n + int("12")', 'var i = 0\nvar n = 0\nwhile i < %d { n = n + int("12")\n i = i + 1 }\nprint(n)\n'),
    ("n = n + abs(0 - 3)", 'var i = 0\nvar n = 0\nwhile i < %d { n = n + abs(0 - 3)\n i = i + 1 }\nprint(n)\n'),
    ('n = n + ord("A")', 'var i = 0\nvar n = 0\nwhile i < %d { n = n + ord("A")\n i = i + 1 }\nprint(n)\n'),
    ('n = n + len(chr(65))', 'var i = 0\nvar n = 0\nwhile i < %d { n = n + len(chr(65))\n i = i + 1 }\nprint(n)\n'),
    ("嵌套 len(str(n))", 'var i = 0\nvar n = 0\nwhile i < %d { n = n + len(str(n))\n i = i + 1 }\nprint(n)\n'),
    ("for 基线", 'var n = 0\nfor i in range(%d) { n = n + 8 }\nprint(n)\n'),
    ("for t = str(i)", 'var t = ""\nfor i in range(%d) { t = str(i) }\nprint(len(t))\n'),
    ("for n = n + len(s)", 'var s = "abcdefgh"\nvar n = 0\nfor i in range(%d) { n = n + len(s) }\nprint(n)\n'),
    ("for s = s + str(i)", 'var s = ""\nfor i in range(%d) { s = s + str(i) }\nprint(len(s))\n'),
]


def once(code, fast=True):
    ast = I.parse_source(I.strip_header(code), filename="c.impor")
    it = I.Interpreter(log_cb=lambda s="", **k: None, argv=[], filename="c.impor",
                        fast_mode=True, int64_mode=True)
    if not fast:
        it._fast_while = lambda n: None
        it._fast_for = lambda n: None
        it._fast_def = lambda f: None
        it._vm_try = lambda n: False
        it._vm_try_for = lambda n: False
    t = time.perf_counter()
    it.run(ast)
    return time.perf_counter() - t


def per_op(tpl, n, fast):
    best = None
    for _ in range(3):
        overhead = min(once(OVERHEAD_CODE, fast) for _ in range(2))
        total = min(once(tpl % n, fast) for _ in range(2))
        ns = (total - overhead) / n * 1e9
        if best is None or ns < best:
            best = ns
    return best


print("%-22s %14s %14s %8s" % ("形状", "计划版 ns/圈", "树遍历 ns/圈", "加速"))
base_fast = None
for label, tpl in SHAPES:
    fast = per_op(tpl, N_FAST, True)
    slow = per_op(tpl, N_SLOW, False)
    if label.startswith("n = n + 8"):
        base_fast = fast
    print("%-22s %14.0f %14.0f %7.0f×" % (label, fast, slow, slow / fast))
print("\n纯算术基线 %.0f ns/圈（计划版）" % base_fast)