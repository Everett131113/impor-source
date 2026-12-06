"""性能回归：跑一遍关键基准，和基线 JSON 比对，超过阈值就报红。

用法：
    python tools/bench_regress.py                # 测 + 比对基线
    python tools/bench_regress.py --save         # 测并把当前值写成新基线
    python tools/bench_regress.py --tol 15       # 允许 15% 退化（默认 10）

基线文件：tools/bench_baseline.json
只比对「越大越慢」的指标，单位毫秒；缺项自动补测。
"""
import json
import os
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
os.chdir(ROOT)
BASELINE = os.path.join(ROOT, "tools", "bench_baseline.json")

ENV = dict(os.environ)
ENV["IMPOR_NO_SPLASH"] = "1"


def _run(script, *args):
    out = subprocess.run([sys.executable, os.path.join(ROOT, "tools", script)] + list(args),
                         capture_output=True, text=True, encoding="utf-8", errors="replace",
                         env=ENV, cwd=ROOT)
    return out.stdout + out.stderr


def _grab(text, key):
    for line in text.splitlines():
        s = line.strip()
        if s.startswith(key):
            nums = []
            cur = ""
            for ch in s[len(key):]:
                if ch.isdigit() or ch == ".":
                    cur += ch
                elif cur:
                    nums.append(float(cur))
                    cur = ""
            if cur:
                nums.append(float(cur))
            if nums:
                return nums[0]
    return None


def measure_editor(lines=6000, runs=3):
    res = {}
    open_out = _run("_open_bench.py", str(lines), str(runs))
    res["打开首帧"] = _grab(open_out, "首帧")
    scroll_out = _run("_scroll_bench.py", str(lines), str(runs))
    res["滚动每步"] = _grab(scroll_out, "滚动(纯重绘)")
    res["按键"] = _grab(scroll_out, "打字(真实按键)")
    res["行号重绘"] = _grab(scroll_out, "行号重绘")
    return {k: v for k, v in res.items() if v is not None}


def measure_handfeel():
    out = _run("_handfeel_bench.py")
    res = {}
    res["输出500行"] = _grab(out, "输出 500 行")
    res["展开1000项"] = _grab(out, "展开 1000 项目录")
    res["切标签12次"] = _grab(out, "切标签")
    return {k: v for k, v in res.items() if v is not None}


def measure_run():
    """按下运行 → 第一行输出出现的耗时（常驻执行器这条链路）。"""
    out = _run("_run_bench.py", "3")
    res = {"运行首行": _grab(out, "运行首行")}
    return {k: v for k, v in res.items() if v is not None}


def main():
    tol = 10.0
    if "--tol" in sys.argv:
        tol = float(sys.argv[sys.argv.index("--tol") + 1])
    save = "--save" in sys.argv
    cur = {}
    cur.update(measure_editor())
    cur.update(measure_handfeel())
    cur.update(measure_run())
    base = {}
    if os.path.exists(BASELINE):
        try:
            with open(BASELINE, "r", encoding="utf-8") as fh:
                base = json.load(fh).get("metrics", {})
        except Exception:
            base = {}
    if save or not base:
        with open(BASELINE, "w", encoding="utf-8") as fh:
            json.dump({"saved_at": time.strftime("%Y-%m-%d %H:%M:%S"), "metrics": cur},
                      fh, ensure_ascii=False, indent=2)
        print("已写入基线 %s" % BASELINE)
        for k, v in cur.items():
            print("  %-12s %8.2f" % (k, v))
        return 0
    bad = []
    print("%-12s %10s %10s %8s" % ("指标", "基线", "当前", "变化"))
    for k, v in cur.items():
        b = base.get(k)
        if b is None:
            print("%-12s %10s %10.2f %8s" % (k, "-", v, "新增"))
            continue
        pct = (v - b) / b * 100 if b else 0
        flag = ""
        if pct > tol:
            flag = "  ✗ 退化"
            bad.append((k, b, v, pct))
        print("%-12s %10.2f %10.2f %+7.1f%%%s" % (k, b, v, pct, flag))
    if bad:
        print("\n有 %d 项超过 %.0f%% 阈值" % (len(bad), tol))
        return 1
    print("\n全部在阈值内")
    return 0


if __name__ == "__main__":
    sys.exit(main())