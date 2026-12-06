# -*- coding: utf-8 -*-
"""把「运行首行」拆成四段：点运行 → 请求发出 → 执行器首批输出进队列 → 首行进面板。

只在不碰 socket 的两个 Python 点上打时间戳，避免干扰 select/recv 本身。

用法：python tools/_run_split.py [次数]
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

import impor.editor_runtime as ER  # noqa: E402

MARK = "IMPOR-RUN-SPLIT-MARK"
STAMPS = {}

_real_dumps = ER.json.dumps


def _dumps(obj, *a, **k):
    try:
        if isinstance(obj, dict) and obj.get("cmd") == "run":
            STAMPS.setdefault("send", time.perf_counter())
    except Exception:
        pass
    return _real_dumps(obj, *a, **k)


ER.json.dumps = _dumps


def _cfg():
    src = os.path.join(os.path.expanduser("~"), ".impor_studio.json")
    dst = os.path.join(tempfile.gettempdir(), "_split_cfg_run.json")
    try:
        shutil.copy(src, dst)
    except Exception:
        pass
    return dst


def main():
    runs = int(sys.argv[1]) if len(sys.argv) > 1 else 6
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

    orig_put = app._queue.put
    orig_get = app._queue.get_nowait

    def put(item, *a, **k):
        if "queued" not in STAMPS and isinstance(item, tuple) and item and item[0] == "outbatch":
            STAMPS["queued"] = time.perf_counter()
        return orig_put(item, *a, **k)

    def get_nowait(*a, **k):
        item = orig_get(*a, **k)
        if "picked" not in STAMPS and isinstance(item, tuple) and item and item[0] == "outbatch":
            STAMPS["picked"] = time.perf_counter()
        return item

    app._queue.put = put
    app._queue.get_nowait = get_nowait

    rows = []
    for _ in range(runs):
        app.out.delete("1.0", tk.END)
        STAMPS.clear()
        orig = app.append_out

        def hook(text, tag=None, _o=orig):
            if MARK in str(text) and "ui" not in STAMPS:
                STAMPS["ui"] = time.perf_counter()
            _o(text, tag)
        app.append_out = hook

        t0 = time.perf_counter()
        app._task_run("run")
        deadline = time.time() + 30
        while time.time() < deadline:
            t.update()
            if "ui" in STAMPS and app.btn_run.label != "\u25cf 运行中":
                break
            time.sleep(0.002)
        app.append_out = orig
        if "ui" in STAMPS:
            row = []
            for key in ("send", "queued", "picked", "ui"):
                row.append((STAMPS[key] - t0) * 1000 if key in STAMPS else -1000.0)
            rows.append(row)
    t.destroy()

    if not rows:
        print("没取到样本")
        return 1
    print("次数 %d" % len(rows))
    for name, idx in (("请求发出", 0), ("进队列", 1), ("UI 取到", 2), ("首行进面板", 3)):
        vals = [r[idx] for r in rows if r[idx] > -500]
        if vals:
            print("%-12s 中位 %6.1f ms  最快 %6.1f  最慢 %6.1f" % (
                name, statistics.median(vals), min(vals), max(vals)))
    print("明细(发出/队列/取到/面板)：" + "  ".join("%.0f-%.0f-%.0f-%.0f" % tuple(r) for r in rows))
    return 0


if __name__ == "__main__":
    sys.exit(main())
