# -*- coding: utf-8 -*-
"""Impor 记分板：把"这门语言现在多强"变成一张能指到数字的表。

设计原则（接管后的第一条纪律）：
  任何对外宣称的能力，必须能在这里找到对应的一行数字；
  找不到，就当没这回事。

用法：
    python tools/scoreboard.py
    python tools/scoreboard.py --corpus %TEMP%\\corpus_r6.json
    python tools/scoreboard.py --markdown docs/scoreboard.md
"""
import argparse
import glob
import json
import os
import re
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IMPORC = os.path.join(ROOT, "impor", "imporc.exe")


def read(path):
    try:
        with open(path, "r", encoding="utf-8", errors="ignore") as f:
            return f.read()
    except OSError:
        return ""


def loc(pattern):
    """返回 (文件数, 总行数)。"""
    files = [p for p in glob.glob(os.path.join(ROOT, pattern), recursive=True)
             if os.path.isfile(p)]
    lines = 0
    for p in files:
        lines += read(p).count("\n") + 1
    return len(files), lines


def count_tests():
    n = 0
    for p in glob.glob(os.path.join(ROOT, "tests", "*.py")):
        n += len(re.findall(r"^\s*def test_", read(p), re.M))
    return n


def ecodes():
    """文档里登记的错误码 vs 代码里真正会发出的错误码。"""
    doc = read(os.path.join(ROOT, "docs", "errors.md"))
    documented = set(re.findall(r"\bE[12]\d{3}\b", doc))
    emitted = set()
    for pat in ("impor/c_runtime.c", "impor/cfast.py", "impor/interpreter.py"):
        emitted |= set(re.findall(r"\bE[12]\d{3}\b", read(os.path.join(ROOT, pat))))
    return documented, emitted


def five_parts():
    """运行时会话里"五件套"齐不齐：只用代码证据，不看文档。"""
    rt = read(os.path.join(ROOT, "impor", "c_runtime.c"))
    return {
        "位置": "rt_fault_line" in rt and "rt_fault_col" in rt,
        "错误码": "rt_err_code" in rt,
        "为什么": "rt_diag_why" in rt,
        "修复": "rt_diag_fix" in rt,
        "文档锚点": "docs/errors.md" in rt,
    }


def corpus_stats(path):
    if not path or not os.path.exists(path):
        return None
    try:
        data = json.loads(read(path))
    except ValueError:
        return None
    build_ok = run_ok = total = 0
    for _, v in data.items():
        total += 1
        if v.get("build_rc") == 0:
            build_ok += 1
            if v.get("run_rc") == 0:
                run_ok += 1
    return total, build_ok, run_ok


LOOP_SRC = "var s = 0\nvar i = 0\nwhile i < {n}\n    s = s + i\n    i = i + 1\nprint(s)\n"
EMPTY_SRC = "print(0)\n"


def _build(backend, src, out):
    d = os.path.dirname(out)
    p = os.path.join(d, "p.impor")
    with open(p, "w", encoding="utf-8") as f:
        f.write(src)
    if backend == "imporc":
        cmd = [IMPORC, "build", p, "-o", out]
    else:
        cmd = [sys.executable, os.path.join(ROOT, "Impor.py"), "build", p, "-o", out]
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    return r.returncode == 0 and os.path.exists(out)


def _min_time(exe, rounds=9):
    """按进程计时取最小值。

    本机有 4 秒级的偶发停顿（杀毒/系统扫描，随机命中某一轮），
    中位数会被它污染，最小值不会——停顿只会让某轮变慢，不会变快。
    """
    ts = []
    for _ in range(rounds):
        t0 = time.perf_counter()
        subprocess.run([exe], capture_output=True)
        ts.append((time.perf_counter() - t0) * 1000)
    return min(ts)


def perf_both(n=10_000_000, rounds=5):
    """用两点斜率测真实每迭代成本，彻底绕开进程启动噪声。

    单点计时在这个机器上不可信：空程序启动 25~47ms，而 10M 次循环只跑几毫秒，
    启动抖动就能把结论翻个个儿。改成同时测 N 与 10N，用
        (t(10N) - t(N)) / (9N)
    求每次迭代的边际成本——常数开销（启动、初始化）在相减时自动抵消。
    """
    results = {}
    d = tempfile.mkdtemp(prefix="impor_score_")
    for backend in ("cfast", "imporc"):
        small = os.path.join(d, "s_%s.exe" % backend)
        big = os.path.join(d, "b_%s.exe" % backend)
        if not _build(backend, LOOP_SRC.format(n=n), small):
            continue
        if not _build(backend, LOOP_SRC.format(n=n * 10), big):
            continue
        t1 = _min_time(small, rounds)
        t2 = _min_time(big, rounds)
        ns = (t2 - t1) / float(9 * n) * 1e6
        results[backend] = (t1, ns)
    return results
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--corpus", default="")
    ap.add_argument("--markdown", default="")
    ap.add_argument("--no-perf", action="store_true")
    args = ap.parse_args()

    rows = []

    def add(axis, value, note=""):
        rows.append((axis, value, note))

    f, l = loc("impor/**/*.py")
    add("工具链（Python）", "%d 文件 / %d 行" % (f, l))
    f, l = loc("impor/**/*.c")
    add("C 运行时", "%d 文件 / %d 行" % (f, l))
    f, l = loc("bootstrap/*.impor")
    add("自举编译器", "%d 文件 / %d 行" % (f, l))
    f, l = loc("impor/std/*.impor")
    add("标准库（.impor）", "%d 模块 / %d 行" % (f, l))
    f, l = loc("tests/*.py")
    add("测试代码", "%d 文件 / %d 行" % (f, l))
    add("测试用例数", "%d 个 test_*" % count_tests())

    ex = len(glob.glob(os.path.join(ROOT, "examples", "*.impor")))
    add("示例/语料", "%d 个示例" % ex)

    doc, emit = ecodes()
    add("错误码", "文档登记 %d 个 / 代码实际发出 %d 个" % (len(doc), len(emit)))
    fp = five_parts()
    add("五件套", "%d/5 齐全（%s）" % (sum(fp.values()),
                                    "、".join(k for k, v in fp.items() if v)))

    cs = corpus_stats(args.corpus)
    if cs:
        total, b, r = cs
        add("自举编译器覆盖", "编译 %d/%d（%.0f%%），运行 %d/%d" % (b, total, 100.0 * b / total, r, total))
    else:
        add("自举编译器覆盖", "未测（--corpus 未提供）")

    if not args.no_perf:
        perf = perf_both()
        for backend in ("cfast", "imporc"):
            if backend in perf:
                total, ns = perf[backend]
                label = "1000 万次 while 累加 · %s" % ("impor build（数值快路径）" if backend == "cfast"
                                                     else "imporc（自举编译器）")
                add(label, "%.2f ns/次（10M 总耗时 %.1f ms；斜率法，免启动噪声）" % (ns, total))

    width = max(len(a) for a, _, _ in rows)
    out = []
    out.append("| 维度 | 当前值 |")
    out.append("|" + "-" * (width + 2) + "|" + "-" * 40 + "|")
    for a, v, note in rows:
        out.append("| %s | %s |" % (a, v))
    text = "\n".join(out)

    print("Impor 记分板（基线）")
    print(text)

    if args.markdown:
        body = "# Impor 记分板\n\n自动生成，勿手改。\n\n" + text + "\n"
        with open(os.path.join(ROOT, args.markdown), "w", encoding="utf-8") as f2:
            f2.write(body)
        print("\n已写入 " + args.markdown)


if __name__ == "__main__":
    main()