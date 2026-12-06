# -*- coding: utf-8 -*-
"""编辑器「运行」链路基准（5.17.3）。

量的是用户真正感知的一段：按下运行 → 输出面板出现脚本的第一行输出。
走常驻执行器时这是几十毫秒；走老路径（新起进程 + import impor + 原生编译）
是几百毫秒到几秒，量级差两个数量级，所以它值得进回归。

用法：
    python tools/_run_bench.py [次数]
"""
import os
import shutil
import statistics
import sys
import tempfile
import time
import tkinter as tk

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
os.chdir(ROOT)
os.environ.setdefault("IMPOR_NO_SPLASH", "1")

MARK = "IMPOR-RUN-BENCH-MARK"


def _cfg():
    src = os.path.join(os.path.expanduser("~"), ".impor_studio.json")
    dst = os.path.join(tempfile.gettempdir(), "_bench_cfg_run.json")
    try:
        shutil.copy(src, dst)
    except Exception:
        pass
    return dst


def _script():
    path = os.path.join(tempfile.gettempdir(), "_bench_run_target.impor")
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("print(\"%s\")\nfor i in range(200) { print(i) }\n" % MARK)
    return path


def main():
    runs = int(sys.argv[1]) if len(sys.argv) > 1 else 3
    from impor import editor as E
    E.CONFIG_PATH = _cfg()
    target = _script()

    t = tk.Tk()
    app = E.App(t)
    t.geometry("1280x820+40+40")
    t.update()
    app.open_path(target)
    t.update()

    first, total = [], []
    for _ in range(runs):
        app.out.delete("1.0", tk.END)
        hits = []
        orig = app.append_out

        def hook(text, tag=None, _o=orig, _h=hits):
            _o(text, tag)
            if MARK in str(text):
                _h.append(time.perf_counter())
        app.append_out = hook
        t0 = time.perf_counter()
        app._task_run("run")
        deadline = time.time() + 30
        while time.time() < deadline:
            t.update()
            if hits and app.btn_run.label != "\u25cf 运行中":
                break
            time.sleep(0.004)
        app.append_out = orig
        if hits:
            first.append((hits[0] - t0) * 1000)
            total.append((time.perf_counter() - t0) * 1000)
    t.destroy()

    if not first:
        print("运行首行     未取到（面板里没有脚本输出）")
        return 1
    print("运行首行     中位 %6.1f ms  最快 %6.1f  最慢 %6.1f" % (
        statistics.median(first), min(first), max(first)))
    print("运行总计     中位 %6.1f ms  最快 %6.1f  最慢 %6.1f" % (
        statistics.median(total), min(total), max(total)))
    print("done")
    return 0


if __name__ == "__main__":
    sys.exit(main())