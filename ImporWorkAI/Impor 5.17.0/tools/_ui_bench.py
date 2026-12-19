# -*- coding: utf-8 -*-
"""图形界面渲染 / 响应速度基准（临时工具）。

用法：pythonw tools\\_ui_bench.py     或   python tools\\_ui_bench.py
输出：控制台 + %TEMP%\\impor-ui-bench.txt

测四项：
  1) 打字延迟：连续插入 40 个字符，统计每次“插入 + 界面刷新”耗时
  2) 滚动延迟：连续滚动 20 次，统计每次耗时
  3) 缩放延迟：连续改窗口尺寸 12 次（真实拖动会连发几十次 Configure）
  4) 缩略图重绘：直接调 minimap.redraw_map() 的单次耗时
"""
import cProfile
import io
import os
import pstats
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
os.chdir(ROOT)

OUT = io.StringIO()


def log(text=""):
    print(text)
    OUT.write(text + "\n")


SAMPLE = "\n".join(
    "def func_%d(arg%d):\n    # 注释 %d\n    value = arg%d * %d\n    if value > 10:\n        return value\n    return lambda x: x + value\n" % (i, i, i, i, i)
    for i in range(400)
)


def pump(root, n=1):
    for _ in range(n):
        root.update()


def measure(label, fn, root, repeats):
    times = []
    for _ in range(repeats):
        t = time.perf_counter()
        fn()
        pump(root)
        times.append((time.perf_counter() - t) * 1000)
    times.sort()
    mid = times[len(times) // 2]
    log("%-14s 中位 %6.2f ms   最快 %6.2f   最慢 %6.2f   (n=%d)"
        % (label, mid, times[0], times[-1], repeats))
    return mid


def top_profile(label, fn, root, repeats, limit=12):
    pr = cProfile.Profile()
    pr.enable()
    for _ in range(repeats):
        fn()
        pump(root)
    pr.disable()
    stats = pstats.Stats(pr)
    stats.sort_stats("tottime")
    buf = io.StringIO()
    stats.stream = buf
    stats.print_stats(limit)
    log("\n--- %s 热点 ---" % label)
    for line in buf.getvalue().splitlines():
        if line.strip():
            log(line)


def main():
    import tkinter as tk
    from impor import editor

    # 基准绝不能碰用户真实配置：先指到临时文件，再建 App
    tmp_cfg = os.path.join(os.environ.get("TEMP", "."), "impor-ui-bench-config.json")
    try:
        import shutil
        shutil.copyfile(editor.CONFIG_PATH, tmp_cfg)
    except Exception:
        pass
    editor.CONFIG_PATH = tmp_cfg

    root = tk.Tk()
    root.geometry("1400x880+80+40")
    app = editor.App(root)
    pump(root, 3)

    pane = app.active_pane
    log("活动标签：%r   文本端口：%s" % (getattr(pane, "path", "?"), pane is not None))
    pane.text.delete("1.0", "end")
    pane.text.insert("1.0", SAMPLE)
    pane.highlight()
    pump(root, 2)

    state = {"i": 0}

    def type_one():
        state["i"] += 1
        pane.text.insert("insert", "x")

    def scroll_once():
        pane.text.yview_scroll(3, "units")

    sizes = [(1300, 820), (1410, 890), (1250, 760), (1450, 900), (1350, 840)]
    state["r"] = 0

    def resize_once():
        state["r"] += 1
        w, h = sizes[state["r"] % len(sizes)]
        root.geometry("%dx%d" % (w, h))

    minimap = getattr(pane, "minimap", None)
    log("缩略图对象：%s" % ("有" if minimap is not None else "无"))

    measure("打字（每字符）", type_one, root, 40)
    measure("滚动（每次）", scroll_once, root, 20)
    measure("改窗口尺寸", resize_once, root, 12)
    if minimap is not None:
        measure("缩略图重绘", minimap.redraw_map, root, 6)

    top_profile("打字", type_one, root, 30)
    top_profile("滚动", scroll_once, root, 15)
    top_profile("缩放", resize_once, root, 6)

    path = os.path.join(os.environ.get("TEMP", "."), "impor-ui-bench.txt")
    with open(path, "w", encoding="utf-8") as f:
        f.write(OUT.getvalue())
    log("\n结果已写入 %s" % path)
    try:
        root.destroy()
    except Exception:
        pass


if __name__ == "__main__":
    main()