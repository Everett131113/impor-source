# -*- coding: utf-8 -*-
"""手感基准（临时工具）：大纲刷新 / 内存定时器 / 输出刷屏 / 大目录展开 / 切标签。

用法：python tools\\_handfeel_bench.py
配置已隔离到临时文件，不会动用户的 ~/.impor_studio.json。
"""
import os
import shutil
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
os.chdir(ROOT)

import tkinter as tk
import impor.editor as ed

tmpcfg = os.path.join(tempfile.gettempdir(), "impor-handfeel.json")
try:
    shutil.copyfile(ed.CONFIG_PATH, tmpcfg)
except Exception:
    pass
ed.CONFIG_PATH = tmpcfg

BIG = "\n".join(
    "func fn_%d(a, b):\n    var x%d = a + b * %d\n    if x%d > 10:\n        return x%d\n" % (i, i, i, i, i)
    for i in range(400)
)   # 2000 行，800 个 func

root = tk.Tk()
app = ed.App(root)


def pump(n=1):
    for _ in range(n):
        root.update()


pane = app.open_new_tab(content=BIG, title="big.impor")
pump(3)


def bench(tag, fn, n=3):
    times = []
    for _ in range(n):
        t0 = time.perf_counter()
        fn()
        pump(1)
        times.append((time.perf_counter() - t0) * 1000)
    times.sort()
    print("%-26s 中位 %7.2f ms  最快 %7.2f  最慢 %7.2f" %
          (tag, times[len(times) // 2], times[0], times[-1]))
    return times[len(times) // 2]


# 1) 大纲刷新（切标签时每次都会跑）
bench("大纲刷新（2000行/800函数）", app._refresh_outline, 3)

# 2) 切标签：在两个标签间来回切
pane2 = app.open_new_tab(content="print(1)\n", title="small.impor")
pump(2)


def switch_loop():
    for _ in range(6):
        app.select_pane(pane)
        app.select_pane(pane2)


bench("切标签 6 个来回", switch_loop, 3)

# 3) 内存定时器一次
bench("_tick_memory 一次", lambda: app._tick_memory_once() if hasattr(app, "_tick_memory_once")
      else app._tick_memory(), 3)

# 4) 输出刷屏 500 行
def flood():
    for i in range(500):
        app._set_out("line %d\n" % i, "info")
    pump(1)


bench("输出 500 行", flood, 3)

app.clear_output()
pump(2)

# 5) 大目录展开（1000 个文件）
big_dir = os.path.join(tempfile.gettempdir(), "impor-bigdir")
if not os.path.isdir(big_dir):
    os.makedirs(big_dir)
    for i in range(1000):
        with open(os.path.join(big_dir, "f_%04d.impor" % i), "w", encoding="utf-8") as f:
            f.write("print(%d)\n" % i)
    os.makedirs(os.path.join(big_dir, "sub"), exist_ok=True)

node = app._tree_add_dir("", big_dir)
app.tree.item(node, open=True)


def expand():
    app.tree.focus(node)
    app.tree.selection_set(node)
    app._tree_expand()


bench("展开 1000 项目录", expand, 2)

print("done")
app._shutting_down = True
root.destroy()