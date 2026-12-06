# -*- coding: utf-8 -*-
"""同进程 A/B：「运行首行」在 4ms 快速轮询窗口 vs 固定 20ms 轮询。

交替跑 A/B 各 N 次，避免这机器 1.6~1.8 倍的窗口噪声把结论带偏。

用法：python tools/_run_ab.py [每侧次数]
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

MARK = "IMPOR-RUN-AB-MARK"


def _cfg():
    src = os.path.join(os.path.expanduser("~"), ".impor_studio.json")
    dst = os.path.join(tempfile.gettempdir(), "_ab_cfg_run.json")
    try:
        shutil.copy(src, dst)
    except Exception:
        pass
    return dst


class _Old(object):
    """B 侧：把 5.17.7 的「运行中固定 20ms」还回来。"""

    def __get__(self, app, cls):
        orig = getattr(app, "_set_running_impl")

        def wrapper(flag):
            orig(flag)
            if flag:
                app._run_fast_until = 0.0
        return wrapper


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 8
    from impor import editor as E
    E.CONFIG_PATH = _cfg()
    target = os.path.join(tempfile.gettempdir(), "_bench_run_target.impor")
    with open(target, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("print(\"%s\")\nfor i in range(200) { print(i) }\n" % MARK)

    t = tk.Tk()
    app = E.App(t)
    t.geometry("1280x820+40+40")
    t.update()
    app.open_path(target)
    t.update()

    def once(fast):
        app.out.delete("1.0", tk.END)
        hits = []
        orig = app.append_out
        orig_set = app._set_running

        def hook(text, tag=None, _o=orig, _h=hits):
            _o(text, tag)
            if MARK in str(text):
                _h.append(time.perf_counter())
        app.append_out = hook

        def set_run(flag, _o=orig_set):
            _o(flag)
            if flag and not fast:
                app._run_fast_until = 0.0
        app._set_running = set_run
        t0 = time.perf_counter()
        app._task_run("run")
        deadline = time.time() + 30
        while time.time() < deadline:
            t.update()
            if hits and app.btn_run.label != "\u25cf 运行中":
                break
            time.sleep(0.002)
        app.append_out = orig
        app._set_running = orig_set
        return (hits[0] - t0) * 1000 if hits else None

    A, B = [], []
    for _ in range(n):
        a = once(True)
        b = once(False)
        if a:
            A.append(a)
        if b:
            B.append(b)
    t.destroy()

    def show(name, vals):
        if not vals:
            print("%s 无样本" % name)
            return
        print("%s  中位 %6.1f  最快 %6.1f  最慢 %6.1f  n=%d" % (
            name, statistics.median(vals), min(vals), max(vals), len(vals)))
    show("A 4ms 快窗 ", A)
    show("B 20ms 固定", B)
    if A and B:
        ma, mb = statistics.median(A), statistics.median(B)
        print("差值 %.1f ms（A 比 B %s %.0f%%）" % (ma - mb, "快" if ma < mb else "慢",
                                                abs(ma - mb) / mb * 100))
    return 0


if __name__ == "__main__":
    sys.exit(main())