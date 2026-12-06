"""打开大文件的「首帧」与「完全画完」基准。

用法：
    python tools/_open_bench.py            # 默认 6000 行样本，跑 3 轮取最快
    python tools/_open_bench.py 12000 5

指标：
    首帧  —— open_path 返回 + 一次 update_idletasks 的墙钟时间（用户看到文字的时刻）
    完成  —— 再跑 400ms 让所有 after 任务落地后的总时间
配置隔离：复制一份用户配置到 %TEMP%，不写回 ~/.impor_studio.json
"""
import os
import shutil
import sys
import time
import tkinter as tk

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
os.chdir(ROOT)


def make_sample(lines, path):
    if os.path.exists(path) and os.path.getsize(path) > 0:
        try:
            with open(path, "r", encoding="utf-8") as fh:
                if fh.read().count("\n") >= lines - 2:
                    return path
        except Exception:
            pass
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

    tmp_cfg = os.path.join(os.environ["TEMP"], "_open_bench_cfg.json")
    home_cfg = os.path.join(os.path.expanduser("~"), ".impor_studio.json")
    if os.path.exists(home_cfg):
        shutil.copy(home_cfg, tmp_cfg)

    from impor import editor as E
    E.CONFIG_PATH = tmp_cfg

    sample = make_sample(lines, os.path.join(os.environ["TEMP"], "_open_bench_%d.impor" % lines))
    firsts, totals = [], []
    for i in range(runs):
        root = tk.Tk()
        app = E.App(root)
        root.geometry("1400x900+40+40")
        root.update()
        t0 = time.perf_counter()
        app.open_path(sample)
        root.update_idletasks()
        t1 = time.perf_counter()          # 首帧：文字已经画出来
        time.sleep(0.4)
        root.update()
        t2 = time.perf_counter()          # 全部 after 任务落地
        firsts.append((t1 - t0) * 1000)
        totals.append((t2 - t0) * 1000)
        try:
            root.destroy()
        except Exception:
            pass
        time.sleep(0.2)
    print("样本 %d 行 / %d 轮" % (lines, runs))
    print("首帧  最快 %.0f ms   中位 %.0f ms" % (min(firsts), sorted(firsts)[len(firsts) // 2]))
    print("完成  最快 %.0f ms   中位 %.0f ms" % (min(totals), sorted(totals)[len(totals) // 2]))


if __name__ == "__main__":
    main()