# -*- coding: utf-8 -*-
"""临时实验：窗口改尺寸时，哪些子树的隐藏最省时间（用完可删）。"""
import os
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
os.chdir(ROOT)

import tkinter as tk
import impor.editor as ed
import shutil
import tempfile

tmp = os.path.join(tempfile.gettempdir(), "impor-rs-experiment.json")
try:
    shutil.copyfile(ed.CONFIG_PATH, tmp)
except Exception:
    pass
ed.CONFIG_PATH = tmp

root = tk.Tk()
app = ed.App(root)


def pump(n=1):
    for _ in range(n):
        root.update()


def measure(tag, steps=12):
    app.open_new_tab(content="\n".join("print(%d)" % i for i in range(400)),
                     title="rs.impor")
    pump(3)
    times = []
    for i in range(steps):
        w = 1200 + (i % 6) * 40
        h = 760 + (i % 4) * 20
        t0 = time.perf_counter()
        root.geometry("%dx%d+60+60" % (w, h))
        pump(1)
        times.append((time.perf_counter() - t0) * 1000)
    times.sort()
    print("%-22s 中位 %6.1f ms  最快 %6.1f  最慢 %6.1f" %
          (tag, times[len(times) // 2], times[0], times[-1]))
    return times[len(times) // 2]


# 1) 全可见
measure("全部可见")


def all_widgets(w):
    yield w
    for c in w.winfo_children():
        yield from all_widgets(c)


# 1b) 把所有 <Configure> 绑定解掉，看 Python 侧回调占多少
for w in all_widgets(root):
    try:
        w.unbind("<Configure>")
    except Exception:
        pass
pump(2)
measure("解绑 Configure 回调")

# 2) 隐藏大纲
try:
    app.paned.forget(app.outline_panel)
except Exception as exc:
    print("outline forget failed:", exc)
pump(2)
measure("隐藏大纲")

# 3) 再隐藏底部面板
try:
    app.center.forget(app.bottom)
except Exception as exc:
    print("bottom forget failed:", exc)
pump(2)
measure("隐藏大纲+底部")

# 4) 再隐藏缩略图
try:
    app.current_pane().minimap.pack_forget()
except Exception:
    pass
pump(2)
measure("再隐藏缩略图")

print("done")
app._shutting_down = True
root.destroy()