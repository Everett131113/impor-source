"""fastc 对拍：用社区 50 个示例验收纯 C 前端。

判定口径：
  - fastc 明确退出 3 → 记 "unsupported"，属预期（调用方应回退到 Python 后端）；
  - fastc 成功但输出与标准答案不符 → 记 "WRONG"，这是必须修的；
  - 产物崩溃 / tcc 编译失败 → 记 "BROKEN"。

用法:
    python tools/verify_fastc.py [N]
"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from verify_native import load_expected, load_samples, norm  # noqa: E402

FASTC = os.path.join(HERE, "fastc", "fastc.exe")
TCC = os.path.join(os.path.dirname(HERE), "impor", "tcc", "win32", "x86_64-win32-tcc.exe")


def main():
    limit = int(sys.argv[1]) if len(sys.argv) > 1 else 0
    if not os.path.exists(FASTC):
        print("找不到 fastc.exe，先编译：tcc fastc.c -o fastc.exe")
        return 1
    samples = load_samples()
    expected = load_expected()
    if limit:
        samples = samples[:limit]

    tmp = os.path.join(tempfile.gettempdir(), "fastc-verify")
    os.makedirs(tmp, exist_ok=True)

    ok = unsupported = wrong = broken = 0
    bad = []
    for s in samples:
        sid = str(s["id"])
        src = os.path.join(tmp, "s%s.impor" % sid)
        cf = os.path.join(tmp, "s%s.c" % sid)
        exe = os.path.join(tmp, "s%s.exe" % sid)
        with open(src, "w", encoding="utf-8", newline="\n") as f:
            f.write(s["code"])

        p = subprocess.run([FASTC, src, cf], capture_output=True)
        if p.returncode == 3:
            unsupported += 1
            continue
        if p.returncode != 0:
            broken += 1
            bad.append((sid, "fastc rc=%d %s" % (p.returncode,
                                                  p.stderr.decode("utf-8", "replace")[:80])))
            continue

        c = subprocess.run([TCC, cf, "-o", exe], capture_output=True)
        if c.returncode != 0:
            broken += 1
            bad.append((sid, "tcc: " + c.stderr.decode("utf-8", "replace")[:80]))
            continue

        try:
            r = subprocess.run([exe], capture_output=True, timeout=20)
        except subprocess.TimeoutExpired:
            broken += 1
            bad.append((sid, "运行超时"))
            continue

        got = norm(r.stdout.decode("utf-8", "replace"))
        exp = norm(expected.get(sid, ""))
        if got == exp:
            ok += 1
        else:
            wrong += 1
            bad.append((sid, "输出不符：期望 %r 实得 %r" % (exp[:40], got[:40])))

    total = len(samples)
    print("共 %d 例：正确 %d，超出子集(回退) %d，输出不符 %d，损坏 %d"
          % (total, ok, unsupported, wrong, broken))
    for sid, why in bad[:20]:
        print("  #%s %s" % (sid, why))
    return 0 if (wrong == 0 and broken == 0) else 1


if __name__ == "__main__":
    sys.exit(main())