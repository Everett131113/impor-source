"""编辑区手感基准：首帧 / 滚动 / 真实按键 / 行号重绘。

用法：python tools/_scroll_bench.py [行数] [轮数]
所有数字取多轮最快值（机器负载高时中位会被后台进程带偏）。
配置隔离：复制用户配置到 %TEMP%，不写回 ~/.impor_studio.json
"""
import os
import shutil
import sys
import time
import tkinter as tk

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
os.chdir(ROOT)


def sample(lines, path):
    if not os.path.exists(path):
        with open(path, "w", encoding="utf-8") as fh:
            i = 0
            while i < lines:
                fh.write("def f_%d(a, b):\n    total = 0\n" % i)
                for j in range(8):
                    fh.write("    total = total + a * %d + b\n" % j)
                fh.write("    return total\n\n")
                i += 12
    return path


def main():
    lines = int(sys.argv[1]) if len(sys.argv) > 1 else 6000
    runs = int(sys.argv[2]) if len(sys.argv) > 2 else 3
    cfg = os.path.join(os.environ["TEMP"], "_scroll_bench_cfg.json")
    home = os.path.join(os.path.expanduser("~"), ".impor_studio.json")
    if os.path.exists(home):
        shutil.copy(home, cfg)
    from impor import editor as E
    E.CONFIG_PATH = cfg
    f = sample(lines, os.path.join(os.environ["TEMP"], "_scroll_bench_%d.impor" % lines))

    first, scroll, scroll_raw, key, ln = [], [], [], [], []
    for _ in range(runs):
        root = tk.Tk()
        app = E.App(root)
        root.geometry("1400x900+40+40")
        root.update()
        t0 = time.perf_counter()
        app.open_path(f)
        root.update_idletasks()
        first.append((time.perf_counter() - t0) * 1000)
        time.sleep(0.4)
        root.update()
        pane = app.current_pane()
        txt = pane.text
        txt.focus_force()
        root.update()
        # 纯重绘口径（只跑 idle 任务，不触发 after 定时器）——与旧基准可直接对比
        t0 = time.perf_counter()
        for i in range(60):
            txt.yview_scroll(3, "units")
            root.update_idletasks()
        scroll_raw.append((time.perf_counter() - t0) * 1000 / 60)
        t0 = time.perf_counter()
        for i in range(60):
            txt.yview_scroll(3, "units")
            root.update()
        scroll.append((time.perf_counter() - t0) * 1000 / 60)
        txt.mark_set("insert", "1.0")
        root.update()
        t0 = time.perf_counter()
        for i in range(60):
            txt.event_generate("<Key>", keysym="a")
            root.update()
        key.append((time.perf_counter() - t0) * 1000 / 60)
        t0 = time.perf_counter()
        pane.redraw_lineno()
        root.update_idletasks()
        ln.append((time.perf_counter() - t0) * 1000)
        root.destroy()
        time.sleep(0.2)
    print("样本 %d 行 / %d 轮（取最快）" % (lines, runs))
    print("  首帧            %6.0f ms" % min(first))
    print("  滚动(纯重绘)    %6.2f ms/步" % min(scroll_raw))
    print("  滚动(含定时器)  %6.2f ms/步" % min(scroll))
    print("  打字(真实按键)  %6.2f ms/键" % min(key))
    print("  行号重绘        %6.2f ms" % min(ln))


if __name__ == "__main__":
    main()