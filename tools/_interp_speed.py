#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""解释器速度基准（5.17.6）：同一份三段脚本，报整份与分节耗时。

用法：
    python tools/_interp_speed.py            # 默认 9 轮，取中位/最快
    python tools/_interp_speed.py 15         # 指定轮数
    python tools/_interp_speed.py 9 --cold   # 连一次性 import/内置表开销一起报

口径说明：热态（默认）是「进程已经 import 过 Impor、内置表已建好」之后跑一次脚本的时间，
这也是编辑器常驻 worker 的实际口径；--cold 才把 Python 侧一次性开销算进去。
"""
import os
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)
os.chdir(ROOT)

from impor.interpreter import parse_source, strip_header, Interpreter  # noqa: E402

WHOLE = """var s = 0
var i = 0
while i < 200000 {
    s = s + i * 2
    i = i + 1
}
print(s)

def add(a, b) { return a + b }
var t = 0
var k = 0
while k < 50000 {
    t = add(t, k)
    k = k + 1
}
print(t)

var txt = ""
var j = 0
while j < 5000 {
    txt = txt + "x"
    j = j + 1
}
print(len(txt))
"""

PARTS = [
    ("算术循环 20万", "var s = 0\nvar i = 0\nwhile i < 200000 {\n    s = s + i * 2\n    i = i + 1\n}\nprint(s)\n"),
    ("函数调用 5万", "def add(a, b) { return a + b }\nvar t = 0\nvar k = 0\nwhile k < 50000 {\n    t = add(t, k)\n    k = k + 1\n}\nprint(t)\n"),
    ("字符串 5千", 'var txt = ""\nvar j = 0\nwhile j < 5000 {\n    txt = txt + "x"\n    j = j + 1\n}\nprint(len(txt))\n'),
]


def once(ast, filename):
    out = []
    it = Interpreter(log_cb=lambda s="", **k: out.append(str(s)), argv=[],
                     filename=filename, fast_mode=True, int64_mode=True)
    t0 = time.perf_counter()
    it.run(ast)
    return (time.perf_counter() - t0) * 1000, out


def main():
    rounds = 9
    for a in sys.argv[1:]:
        if a.isdigit():
            rounds = max(3, int(a))
    ast = parse_source(strip_header(WHOLE), filename="<bench>")
    if "--cold" in sys.argv:
        t0 = time.perf_counter()
        once(ast, "<bench>")
        print("冷启动（含 import 与内置表）: %.0f ms" % ((time.perf_counter() - t0) * 1000))
    once(ast, "<bench>")  # 预热
    ts, last = [], None
    for _ in range(rounds):
        ms, last = once(ast, "<bench>")
        ts.append(ms)
    ts.sort()
    print("整份基准（三段）: 中位 %.1f ms   最快 %.1f ms   最慢 %.1f ms"
          % (ts[len(ts) // 2], ts[0], ts[-1]))
    print("输出:", last)
    for name, code in PARTS:
        a = parse_source(strip_header(code), filename="<part>")
        r = [once(a, "<part>")[0] for _ in range(5)]
        r.sort()
        print("%-14s 中位 %6.1f ms" % (name, r[len(r) // 2]))


if __name__ == "__main__":
    main()