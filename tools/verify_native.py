# -*- coding: utf-8 -*-
"""原生后端对拍：50 个社区示例 × (原生 / 解释器) × 既有期望输出。

用法：
    python tools/verify_native.py            # 全部 50 个
    python tools/verify_native.py 10         # 只跑前 10 个（冒烟）

判定三件事：
  1. 原生产物输出 == 期望输出（说明 C 后端语义没被改坏）
  2. 解释器输出   == 期望输出（确认期望本身仍成立）
  3. 两者逐字节一致（说明 run 走哪条路结果都一样）

任何一条不成立都会列出来，并以退出码 1 结束，方便挂进 CI。
"""
import json
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PY = sys.executable
SITE = r"C:\Users\41482\Doubao\chats\2026-12-05\new-chat\impor-site"


def load_samples():
    raw = open(os.path.join(SITE, "samples.js"), encoding="utf-8").read()
    body = raw.split("=", 1)[1].strip()
    if body.endswith(";"):
        body = body[:-1]
    return json.loads(body)


def load_expected():
    return json.load(open(os.path.join(SITE, "sample-outputs.json"), encoding="utf-8"))


def norm(text):
    return (text or "").replace("\r\n", "\n").replace("\r", "\n").strip()


def run(path, native):
    env = dict(os.environ)
    env["IMPOR_RUN_NATIVE"] = "1" if native else "0"
    p = subprocess.run([PY, "-m", "impor", "run", path], cwd=ROOT,
                       capture_output=True, timeout=180, env=env)
    out = p.stdout.decode("utf-8", "replace")
    err = p.stderr.decode("utf-8", "replace")
    return p.returncode, out, err


def main():
    limit = int(sys.argv[1]) if len(sys.argv) > 1 else 0
    samples = load_samples()
    expected = load_expected()
    if limit:
        samples = samples[:limit]
    tmpdir = os.path.join(tempfile.gettempdir(), "impor-verify")
    os.makedirs(tmpdir, exist_ok=True)

    rows = []
    bad = []
    for s in samples:
        sid = str(s["id"])
        path = os.path.join(tmpdir, "s%s.impor" % sid)
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(s["code"])
        exp = norm(expected.get(sid, ""))
        try:
            rc_n, out_n, err_n = run(path, True)
        except subprocess.TimeoutExpired:
            rc_n, out_n, err_n = -1, "", "timeout"
        try:
            rc_i, out_i, err_i = run(path, False)
        except subprocess.TimeoutExpired:
            rc_i, out_i, err_i = -1, "", "timeout"
        ok_native = norm(out_n) == exp
        ok_interp = norm(out_i) == exp
        ok_same = norm(out_n) == norm(out_i)
        rows.append((sid, s.get("title", ""), ok_native, ok_interp, ok_same))
        if not (ok_native and ok_interp and ok_same):
            bad.append((sid, s.get("title", ""), exp, norm(out_n), norm(out_i),
                        err_n.strip().splitlines()[:1], err_i.strip().splitlines()[:1]))

    total = len(rows)
    n_ok = sum(1 for r in rows if r[2] and r[3] and r[4])
    print("=" * 72)
    print("原生 vs 解释器 对拍：%d/%d 全部一致" % (n_ok, total))
    print("  原生对期望: %d/%d" % (sum(1 for r in rows if r[2]), total))
    print("  解释器对期望: %d/%d" % (sum(1 for r in rows if r[3]), total))
    print("  两边互等: %d/%d" % (sum(1 for r in rows if r[4]), total))
    print("=" * 72)
    if bad:
        print("不一致明细：")
        for sid, title, exp, on, oi, en, ei in bad:
            print("-" * 72)
            print("  #%s %s" % (sid, title))
            print("   期望: %r" % (exp[:160],))
            print("   原生: %r" % (on[:160],))
            print("   解释: %r" % (oi[:160],))
            if en:
                print("   原生错误: %s" % en[0][:160])
            if ei:
                print("   解释错误: %s" % ei[0][:160])
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())