"""bi_probe.py —— 内建面两后端覆盖探针。

对 _lab/bi_gap.json 里"Python 有、VM 静态名单没有"的每个名字，
生成一条最小探针 print(type(NAME))，分别用 VM（imp.exe）与 Python 后端跑，
记录 ok / missing。结果落 _lab/bi_probe.json，供覆盖率矩阵使用。
"""
import json
import os
import subprocess
import sys
import tempfile

R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
gap = json.load(open(os.path.join(R, "_lab", "bi_gap.json"), encoding="utf-8"))
names = gap.get("only_py") or []
IMP = os.path.join(R, "imporc_core", "build", "imp.exe")
env = dict(os.environ)
env["PYTHONPATH"] = R
env["PYTHONIOENCODING"] = "utf-8"

out = {}
tmpdir = tempfile.mkdtemp(prefix="biprobe_")
for name in names:
    src = os.path.join(tmpdir, "p.impor")
    with open(src, "w", encoding="utf-8", newline="\n") as f:
        f.write('print("%s", type(%s))\n' % (name, name))
    row = {}
    for tag, cmd in (("vm", [IMP, src]),
                     ("py", [sys.executable, "-m", "impor", src])):
        try:
            p = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8",
                               errors="replace", timeout=60, env=env)
            blob = (p.stdout or "") + (p.stderr or "")
            ok = p.returncode == 0 and ("未定义" not in blob) and ("Traceback" not in blob)
            row[tag] = "ok" if ok else "missing"
            if not ok:
                row[tag + "_err"] = blob.strip().splitlines()[0][:120] if blob.strip() else "rc=%d" % p.returncode
        except subprocess.TimeoutExpired:
            row[tag] = "timeout"
    out[name] = row

vm_missing = [n for n, r in out.items() if r.get("vm") != "ok"]
py_missing = [n for n, r in out.items() if r.get("py") != "ok"]
print("probed %d names" % len(out))
print("vm ok %d / missing %d" % (len(out) - len(vm_missing), len(vm_missing)))
print("py ok %d / missing %d" % (len(out) - len(py_missing), len(py_missing)))
print("VM_MISSING: " + ",".join(vm_missing))
print("PY_MISSING: " + ",".join(py_missing))
json.dump(out, open(os.path.join(R, "_lab", "bi_probe.json"), "w", encoding="utf-8"),
          ensure_ascii=False, indent=1)
