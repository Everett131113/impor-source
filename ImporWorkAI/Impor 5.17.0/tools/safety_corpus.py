# -*- coding: utf-8 -*-
"""语料台：用指定编译器把 examples/*.impor 全编一遍并跑一遍，记录结果指纹。

用途：改 bootstrap/imporc.impor 前后各跑一次，diff 两份 JSON，
确认「编译通过集合」「运行退出码」「stdout」都没变——即改动没有偷偷弄坏任何示例。

用法：
    python tools/safety_corpus.py <编译器exe> <输出json>
"""
import hashlib
import json
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EX = os.path.join(ROOT, "examples")


def run(cmd, cwd, timeout):
    try:
        p = subprocess.run(cmd, cwd=cwd, capture_output=True, timeout=timeout)
        return p.returncode, p.stdout, p.stderr
    except subprocess.TimeoutExpired:
        return "TIMEOUT", b"", b""


def main():
    comp = os.path.abspath(sys.argv[1])
    out_json = os.path.abspath(sys.argv[2])
    work = tempfile.mkdtemp(prefix="corpus_")
    res = {}
    files = sorted(f for f in os.listdir(EX) if f.endswith(".impor"))
    for name in files:
        src = os.path.join(EX, name)
        exe = os.path.join(work, name[:-6] + ".exe")
        rc, so, se = run([comp, "build", src, "-o", exe], work, 120)
        rec = {"build_rc": rc}
        if rc == 0 and os.path.exists(exe):
            rc2, so2, se2 = run([exe], work, 10)
            rec["run_rc"] = rc2
            rec["out"] = hashlib.md5(so2).hexdigest()[:10]
            rec["outlen"] = len(so2)
            rec["err"] = (se2.decode("utf-8", "replace")[:120] if se2 else "")
        else:
            rec["build_err"] = (se.decode("utf-8", "replace") + so.decode("utf-8", "replace"))[:160]
        res[name] = rec
        print(name, rec.get("build_rc"), rec.get("run_rc"), rec.get("outlen"))
    with open(out_json, "w", encoding="utf-8") as f:
        json.dump(res, f, ensure_ascii=False, indent=1, sort_keys=True)
    ok_build = sum(1 for v in res.values() if v["build_rc"] == 0)
    ok_run = sum(1 for v in res.values() if v.get("run_rc") == 0)
    print("build ok %d/%d   run ok %d" % (ok_build, len(res), ok_run))


if __name__ == "__main__":
    main()