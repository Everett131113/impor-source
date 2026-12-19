# -*- coding: utf-8 -*-
"""对拍「纯整数直算」与「装箱」两条发射路径（v5.20 / P1b）。

imporc 在整份脚本只碰整数时，会把变量发成 long long 直算（rt_iadd 等），
否则维持 Val 装箱。优化最怕的是「快了一点、结果错了」，所以这条工具做一件事：

    同一份脚本，分别用默认模式与 --no-int 各编一次，
    两边都能编出来时，比较退出码与 stdout；任何一处不同就算失败。

用法：
    python tools/int_mode_check.py                 # 跑 examples/ 全部
    python tools/int_mode_check.py a.impor b.impor # 只跑指定文件

退出码 0 表示两条路径完全一致；1 表示有不一致（会打印差异）。
"""

import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IMPORC = os.path.join(ROOT, "impor", "imporc.exe")


def _build(src, out, extra):
    cmd = [IMPORC, "build", src, "-o", out] + extra
    r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=180)
    return r.returncode == 0 and os.path.exists(out)


def _run(exe, timeout=20):
    try:
        r = subprocess.run([exe], cwd=ROOT, capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=timeout)
        return r.returncode, r.stdout, r.stderr
    except subprocess.TimeoutExpired:
        return "timeout", "", ""


def check(paths):
    tmp = tempfile.mkdtemp(prefix="int_mode_")
    same = diff = skipped = 0
    bad = []
    for src in paths:
        name = os.path.basename(src)
        a = os.path.join(tmp, "a.exe")
        b = os.path.join(tmp, "b.exe")
        for p in (a, b):
            if os.path.exists(p):
                os.remove(p)
        if not _build(src, a, []):
            skipped += 1
            continue
        if not _build(src, b, ["--no-int"]):
            skipped += 1
            continue
        ra = _run(a)
        rb = _run(b)
        if ra == rb:
            same += 1
        else:
            diff += 1
            bad.append((name, ra, rb))
    print("两条发射路径对拍：一致 %d，不一致 %d，跳过 %d（有一侧编不出来）"
          % (same, diff, skipped))
    for name, ra, rb in bad:
        print("  !! %s" % name)
        print("     直算 rc=%s stdout=%r" % (ra[0], ra[1][:160]))
        print("     装箱 rc=%s stdout=%r" % (rb[0], rb[1][:160]))
    return diff == 0


def main():
    args = sys.argv[1:]
    if args:
        paths = [os.path.abspath(p) for p in args]
    else:
        d = os.path.join(ROOT, "examples")
        paths = sorted(os.path.join(d, f) for f in os.listdir(d) if f.endswith(".impor"))
    print("待检查脚本：%d 个" % len(paths))
    ok = check(paths)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()