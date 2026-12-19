"""bi_coverage.py —— 内建面两后端覆盖矩阵（可复跑）

做法：
1) 从 imporc_core/src/core/imp_vm.c 的 g_bi_names[] 抓 VM 注册名（含别名表左列）；
2) 从 impor/builtins.py 抓 Python 后端的 "名字": builtin_xxx 映射；
3) 对「Python 有、VM 名单没有」的每个名字，生成一条最小探针 print(type(NAME))，
   分别用 VM（imporc_core/build/imp.exe）与 Python 后端实跑，记录 ok/missing。

输出 _lab/bi_coverage.md（表格，带每条证据）与 _lab/bi_coverage.json。

用法: python tools/bi_coverage.py [--no-probe]
  --no-probe  只做静态名单对比，不起进程
"""
import json
import os
import re
import subprocess
import sys
import tempfile

R = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VM_SRC = os.path.join(R, "imporc_core", "src", "core", "imp_vm.c")
PY_SRC = os.path.join(R, "impor", "builtins.py")
IMP = os.path.join(R, "imporc_core", "build", "imp.exe")
OUT_MD = os.path.join(R, "_lab", "bi_coverage.md")
OUT_JSON = os.path.join(R, "_lab", "bi_coverage.json")

# 缺口分类：让文档能说清「缺的那批属于什么面」，而不是一串名字
GROUPS = (
    ("图形/帧循环（需 GUI 宿主）", ("fps", "frame", "rgb", "vec2", "snapshot", "watch")),
    ("交互输入（stdin）", ("input", "inputstr", "pause")),
    ("运行时管理", ("autogc", "breakpoint", "import_path", "reload", "mem", "memstats")),
    ("进程/任务", ("proc_kill", "proc_spawn", "proc_wait", "run_tasks", "task_status")),
    ("文件句柄/容器转换", ("open", "list")),
)


def static_diff():
    src = open(VM_SRC, encoding="utf-8", errors="replace").read()
    m = re.search(r"g_bi_names\[BI_COUNT\]\s*=\s*\{(.*?)\n\};", src, re.S)
    vm = set(re.findall(r'"([a-zA-Z_][a-zA-Z0-9_]*)"', m.group(1) if m else ""))
    aliases = re.findall(r'\{\s*"([a-zA-Z_][a-zA-Z0-9_]*)"\s*,\s*"([a-zA-Z_][a-zA-Z0-9_]*)"\s*\}', src)
    vm_all = vm | {a for a, _b in aliases}
    py = set(re.findall(r'"([A-Za-z_][A-Za-z0-9_]*)":\s*builtin_', open(PY_SRC, encoding="utf-8", errors="replace").read()))
    return sorted(vm), sorted(vm_all), sorted(py)


def probe(names):
    env = dict(os.environ)
    env["PYTHONPATH"] = R
    env["PYTHONIOENCODING"] = "utf-8"
    tmpdir = tempfile.mkdtemp(prefix="bicov_")
    rows = {}
    for name in names:
        src = os.path.join(tmpdir, "p.impor")
        with open(src, "w", encoding="utf-8", newline="\n") as f:
            f.write('print("%s", type(%s))\n' % (name, name))
        row = {}
        for tag, cmd in (("vm", [IMP, src]), ("py", [sys.executable, "-m", "impor", src])):
            try:
                p = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8",
                                   errors="replace", timeout=120, env=env)
                blob = (p.stdout or "") + (p.stderr or "")
                ok = p.returncode == 0 and "未定义" not in blob and "Traceback" not in blob
                row[tag] = "ok" if ok else "missing"
            except subprocess.TimeoutExpired:
                row[tag] = "timeout"
        rows[name] = row
    return rows


def group_of(name):
    for title, members in GROUPS:
        if name in members:
            return title
    return "其他"


def main():
    do_probe = "--no-probe" not in sys.argv
    vm, vm_all, py = static_diff()
    only_py = sorted(set(py) - set(vm_all))
    rows = probe(only_py) if do_probe else {}
    vm_ok = sum(1 for r in rows.values() if r.get("vm") == "ok")
    lines = []
    lines.append("# 内建面两后端覆盖矩阵（自动生成）\n")
    lines.append("生成: `python tools/bi_coverage.py`（会起真实进程逐名探针，非静态猜测）\n")
    lines.append("- VM 注册名（g_bi_names）: %d" % len(vm))
    lines.append("- VM 可调用名（含别名）: %d" % len(vm_all))
    lines.append("- Python 后端名字: %d" % len(py))
    if do_probe:
        lines.append("- 差异名实测: %d 个，VM 可用 %d / 不可用 %d" % (len(rows), vm_ok, len(rows) - vm_ok))
    lines.append("")
    if do_probe:
        lines.append("## 差异名逐个实测\n")
        lines.append("| 名字 | VM | Python | 分类 |")
        lines.append("|---|---|---|---|")
        for name in only_py:
            r = rows[name]
            lines.append("| `%s` | %s | %s | %s |" % (name, r.get("vm"), r.get("py"), group_of(name)))
        lines.append("")
        missing = [n for n in only_py if rows[n].get("vm") != "ok"]
        lines.append("## 仍缺（VM 侧）\n")
        by_group = {}
        for n in missing:
            by_group.setdefault(group_of(n), []).append(n)
        for g in sorted(by_group):
            lines.append("- **%s**：%s" % (g, ", ".join("`%s`" % x for x in by_group[g])))
        lines.append("")
    os.makedirs(os.path.dirname(OUT_MD), exist_ok=True)
    with open(OUT_MD, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines))
    json.dump({"vm": vm, "vm_all": vm_all, "python": py, "only_py": only_py, "probe": rows},
              open(OUT_JSON, "w", encoding="utf-8"), ensure_ascii=False, indent=1)
    print("VM 名 %d（含别名 %d）/ Python %d / 差异 %d / VM 缺 %d" %
          (len(vm), len(vm_all), len(py), len(only_py),
           sum(1 for n in only_py if rows.get(n, {}).get("vm") != "ok") if do_probe else -1))
    print("已写 " + OUT_MD)


if __name__ == "__main__":
    main()
