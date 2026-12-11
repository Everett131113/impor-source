# -*- coding: utf-8 -*-
"""fastc 与解释器的一致性对拍（conformance 全量）。

`fastc.cmd stats` 只能说明「fastc 接受了这份源码」（退出码 0/3），
不代表生成的程序输出正确。本脚本补上真正的判定：

    解释器 `python Impor.py run case`  ├─ stdout 逐字节比较
    fastc   `fastc.exe → tcc → exe`    ┘

判定四类：
    ok          两边 stdout 完全一致
    fallback    fastc 主动回退（退出码 3，超出快速子集），不计错误
    wrong       都跑完了，但输出不一致（真 Bug，会打印首处差异）
    broken      fastc 内部错误 / tcc 编译失败 / 程序崩溃

用法：
    python tools/verify_fastc_conformance.py            # cases + compat_3_11
    python tools/verify_fastc_conformance.py --only 21  # 只看编号含 21 的
"""
import argparse
import glob
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FASTC = os.path.join(ROOT, "tools", "fastc", "fastc.exe")
TCC = os.path.join(ROOT, "impor", "tcc", "win32", "x86_64-win32-tcc.exe")
PY = sys.executable or "python"
ENTRY = os.path.join(ROOT, "Impor.py")
TIMEOUT = 60


def norm(t):
    return (t or "").replace("\r\n", "\n").replace("\r", "\n")


def run(cmd, cwd=None):
    return subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8",
                          errors="replace", timeout=TIMEOUT, cwd=cwd or ROOT,
                          stdin=subprocess.DEVNULL)


def collect():
    cases = sorted(glob.glob(os.path.join(ROOT, "conformance", "cases", "*.impor")))
    cases += sorted(glob.glob(os.path.join(ROOT, "conformance", "compat_3_11", "*.impor")))
    return cases


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--json", default="")
    args = ap.parse_args()

    cases = [c for c in collect() if args.only in os.path.basename(c)]
    if not cases:
        print("没有匹配的用例")
        return 2

    stats = {"ok": [], "fallback": [], "wrong": [], "broken": []}
    work = tempfile.mkdtemp(prefix="fastc-conf-")
    for case in cases:
        name = os.path.basename(case)
        # 1) 解释器基准
        try:
            ref = run([PY, ENTRY, "run", case])
            ref_out, ref_rc = norm(ref.stdout), ref.returncode
        except subprocess.TimeoutExpired:
            stats["broken"].append((name, "解释器超时"))
            continue

        # 2) fastc 前端
        outc = os.path.join(work, "o.c")
        try:
            f = run([FASTC, case, outc])
        except subprocess.TimeoutExpired:
            stats["broken"].append((name, "fastc 超时"))
            continue
        if f.returncode == 3:
            stats["fallback"].append((name, norm(f.stderr).strip()[:120]))
            continue
        if f.returncode != 0:
            stats["broken"].append((name, "fastc rc=%d %s" % (f.returncode, norm(f.stderr).strip()[:100])))
            continue

        # 3) tcc + 运行
        exe = os.path.join(work, "o.exe")
        if os.path.exists(exe):
            os.remove(exe)
        try:
            t = run([TCC, outc, "-o", exe])
        except subprocess.TimeoutExpired:
            stats["broken"].append((name, "tcc 超时"))
            continue
        if t.returncode != 0 or not os.path.isfile(exe):
            stats["broken"].append((name, "tcc 失败 " + norm(t.stderr).strip()[:100]))
            continue
        try:
            got = run([exe])
            got_out = norm(got.stdout)
        except subprocess.TimeoutExpired:
            stats["broken"].append((name, "产物运行超时"))
            continue

        if got_out == ref_out and (got.returncode == ref_rc or ref_rc == 0):
            stats["ok"].append(name)
        else:
            rl, gl = ref_out.split("\n"), got_out.split("\n")
            diff = ""
            for i in range(max(len(rl), len(gl))):
                a = rl[i] if i < len(rl) else "<缺行>"
                b = gl[i] if i < len(gl) else "<缺行>"
                if a != b:
                    diff = "第%d行 期望%r 实际%r" % (i + 1, a, b)
                    break
            stats["wrong"].append((name, diff))

    total = len(cases)
    print("conformance 对拍：%d 个用例" % total)
    for k in ("ok", "fallback", "wrong", "broken"):
        print("  %-9s %d" % (k, len(stats[k])))
    if total:
        print("  一致率   %.1f%%" % (100.0 * len(stats["ok"]) / total))

    for k in ("wrong", "broken", "fallback"):
        if stats[k]:
            print("\n[%s]" % k)
            for item in stats[k]:
                print("  " + (item if isinstance(item, str) else "%s  %s" % item))
    return 0 if not stats["wrong"] and not stats["broken"] else 1


if __name__ == "__main__":
    sys.exit(main())