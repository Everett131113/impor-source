# -*- coding: utf-8 -*-
"""示例编译门禁（v5.23，棘轮式）。

为什么要棘轮而不是「全过」：
    examples/ 里有几个示例本来就在 C 后端的边界外（tkinter 图形、imporai 训练），
    要求「全过」等于逼人删示例或造假。棘轮只承诺一件事：
    **今天能编的，明天不能悄悄编不过。**

口径：
    - 只编译不运行。图形/交互示例运行会挂住，编译失败才是这里要抓的问题。
    - 基线存在 tools/examples_baseline.json：{"pass": [...]}
    - 少一个就退出码 1；多出来的算赚到，提示可以 --update 收紧基线。

用法：
    python tools/check_examples_build.py            # 门禁
    python tools/check_examples_build.py --update   # 重记基线
    python tools/check_examples_build.py --verbose  # 打印每个失败的编译输出首行
"""
import argparse
import json
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = os.path.join(ROOT, "tools", "examples_baseline.json")
LAUNCHER = os.path.join(ROOT, "Impor.py")
EXAMPLES = os.path.join(ROOT, "examples")


def build_one(path, out_dir):
    name = os.path.basename(path)[:-len(".impor")]
    out = os.path.join(out_dir, name + ".exe")
    cmd = [sys.executable, LAUNCHER, "build", path, "-o", out]
    try:
        p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                           timeout=180, encoding="utf-8", errors="replace")
    except subprocess.TimeoutExpired:
        return False, "超时 180s"
    if p.returncode == 0 and os.path.isfile(out):
        return True, ""
    tail = ((p.stdout or "") + (p.stderr or "")).strip().splitlines()
    return False, (tail[0][:120] if tail else "退出码 %d" % p.returncode)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--verbose", action="store_true")
    args = ap.parse_args()

    files = sorted(f for f in os.listdir(EXAMPLES) if f.endswith(".impor"))
    if not files:
        print("examples/ 里没有 .impor")
        return 1

    out_dir = tempfile.mkdtemp(prefix="impor_ex_")
    passed, failed = [], []
    for f in files:
        ok, why = build_one(os.path.join(EXAMPLES, f), out_dir)
        (passed if ok else failed).append(f[:-len(".impor")])
        if not ok and args.verbose:
            print("  失败 %-32s %s" % (f, why), flush=True)

    print("编译通过 %d / %d" % (len(passed), len(files)))
    if failed:
        print("未通过：" + ", ".join(failed))

    if args.update:
        with open(BASE, "w", encoding="utf-8", newline="\n") as fp:
            json.dump({"pass": passed}, fp, ensure_ascii=False, indent=1)
            fp.write("\n")
        print("基线已写入 tools/examples_baseline.json")
        return 0

    if not os.path.isfile(BASE):
        print("缺少基线文件，先跑 --update")
        return 1
    with open(BASE, encoding="utf-8") as fp:
        want = set(json.load(fp).get("pass", []))
    lost = sorted(want - set(passed))
    gained = sorted(set(passed) - want)
    if lost:
        print("\n回归 %d 个（基线里能编，现在编不过）：" % len(lost))
        for n in lost:
            print("  - " + n)
        return 1
    if gained:
        print("新可编译 %d 个（可跑 --update 收紧基线）：%s" % (len(gained), ", ".join(gained)))
    print("棘轮门禁通过。")
    return 0


if __name__ == "__main__":
    sys.exit(main())