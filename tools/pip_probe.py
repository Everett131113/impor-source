"""本机 pip 装了什么、以及它们真正的 import 名。

闸门需要「Impor 能不能 import 这些包」，那就必须用真实的模块名：
发行名和模块名常常不是一回事（Pillow -> PIL, beautifulsoup4 -> bs4,
python-dateutil -> dateutil, PyYAML -> yaml ...）。用发行名去 import
会得到假的失败，这种失败不该记在 Impor 头上。

输出每行：发行名 <TAB> 顶层模块名
"""
import importlib.metadata as md

seen = set()
rows = []


def top_from_files(dist):
    cands = set()
    try:
        files = list(dist.files or [])
    except Exception:
        return None
    for f in files:
        p = str(f).replace("\\", "/")
        if "/" in p:
            top = p.split("/")[0]
            if top and not top.endswith(".py") and top not in (
                "bin", "Scripts", "__pycache__", "..", "."
            ):
                cands.add(top)
        elif p.endswith(".py"):
            cands.add(p[:-3])
    cands = {c for c in cands if c and not c.startswith("_") and c.isidentifier()}
    if len(cands) == 1:
        return cands.pop()
    return None


for d in md.distributions():
    try:
        name = d.metadata["Name"]
    except Exception:
        continue
    if not name or name.lower() in seen:
        continue
    seen.add(name.lower())

    mod = None
    try:
        txt = d.read_text("top_level.txt")
    except Exception:
        txt = None
    if txt:
        for line in txt.splitlines():
            line = line.strip()
            if line and line.isidentifier():
                mod = line
                break
    if not mod:
        mod = top_from_files(d)
    if not mod:
        mod = name.replace("-", "_").replace(".", "_").replace(" ", "_").lower()
        if not mod.isidentifier():
            continue
    rows.append((name, mod))

for name, mod in sorted(rows, key=lambda r: r[0].lower()):
    print(name + "\t" + mod)
