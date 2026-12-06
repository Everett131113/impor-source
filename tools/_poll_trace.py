# -*- coding: utf-8 -*-
"""量 _poll_queue 到底多久被调一次（判断延迟是「轮询间隔」还是「主线程忙」）。

用法：python tools/_poll_trace.py [次数]
"""
import os
import shutil
import sys
import tempfile
import time
import tkinter as tk

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
os.chdir(ROOT)
os.environ.setdefault("IMPOR_NO_SPLASH", "1")

MARK = "IMPOR-POLL-MARK"


def main():
    n = int(sys.argv[1]) if len(sys.argv) > 1 else 5
    from impor import editor as E
    src = os.path.join(os.path.expanduser("~"), ".impor_studio.json")
    dst = os.path.join(tempfile.gettempdir(), "_poll_cfg.json")
    try:
        shutil.copy(src, dst)
    except Exception:
        pass
    E.CONFIG_PATH = dst
    target = os.path.join(tempfile.gettempdir(), "_poll_target.impor")
    with open(target, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("print(\"%s\")\nfor i in range(200) { print(i) }\n" % MARK)

    t = tk.Tk()
    app = E.App(t)
    t.geometry("1280x820+40+40")
    t.update()
    app.open_path(target)
    t.update()

    calls = []
    orig_poll = app._poll_queue
    orig_after = app.root.after

    def poll():
        calls.append(time.perf_counter())
        return orig_poll()
    app._poll_queue = poll

    def after(ms, func=None, *a):
        if func is None:
            return orig_after(ms, func, *a)

        def wrapped(*x):
            calls.append(time.perf_counter())
            return func(*x)
        return orig_after(ms, wrapped, *a)
    app.root.after = after

    orig_put = app._queue.put
    marks = {}

    def put(item, *a, **k):
        if "queued" not in marks and isinstance(item, tuple) and item and item[0] == "outbatch":
            marks["queued"] = time.perf_counter()
        return orig_put(item, *a, **k)
    app._queue.put = put

    for _ in range(n):
        app.out.delete("1.0", tk.END)
        marks.clear()
        calls[:] = []
        hits = []
        orig = app.append_out

        def hook(text, tag=None, _o=orig):
            if MARK in str(text) and "ui" not in marks:
                marks["ui"] = time.perf_counter()
            _o(text, tag)
        app.append_out = hook
        t0 = time.perf_counter()
        app._task_run("run")
        deadline = time.time() + 30
        while time.time() < deadline:
            t.update()
            if "ui" in marks and app.btn_run.label != "\u25cf 运行中":
                break
            time.sleep(0.001)
        app.append_out = orig
        if "queued" in marks and "ui" in marks:
            q = (marks["queued"] - t0) * 1000
            u = (marks["ui"] - t0) * 1000
            after = [(c - t0) * 1000 for c in calls if (c - t0) * 1000 > q - 1]
            gaps = ["%.1f" % (b - a) for a, b in zip(after, after[1:])][:6]
            print("队列 %5.1f  面板 %5.1f  差 %5.1f | 之后几次轮询: %s" % (
                q, u, u - q, " ".join(gaps) if gaps else "无"))
    t.destroy()
    return 0


if __name__ == "__main__":
    sys.exit(main())