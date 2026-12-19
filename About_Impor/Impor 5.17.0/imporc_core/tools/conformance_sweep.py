# 用 build\imp.exe -c 扫 conformance\cases，统计 C 前端能编过多少
import subprocess, sys, pathlib, collections, re

root = pathlib.Path(r"C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0")
exe = root / "imporc_core" / "build" / "imp.exe"
dirs = [root / "conformance" / "cases", root / "tests" / "sys"]

files = []
for d in dirs:
    if d.is_dir():
        files += sorted(d.glob("*.impor"))

ok = 0
fail = []
for f in files:
    try:
        r = subprocess.run([str(exe), "-c", str(f)], capture_output=True, timeout=30)
    except subprocess.TimeoutExpired:
        fail.append((f.name, "超时"))
        continue
    out = (r.stdout + r.stderr).decode("utf-8", "replace").strip()
    if r.returncode == 0:
        ok += 1
    else:
        fail.append((f.name, out.replace("\n", " ")[:90]))

print(f"总计 {len(files)} 个，编过 {ok} 个，失败 {len(fail)} 个")
kinds = collections.Counter()
for name, msg in fail:
    m = re.sub(r"第 \d+ 行", "第 N 行", msg)
    kinds[m] += 1
print("\n失败原因分布：")
for msg, n in kinds.most_common(20):
    print(f"  {n:3d}  {msg}")

print("\n前 40 个失败明细：")
for name, msg in fail[:40]:
    print(f"  {name}: {msg}")