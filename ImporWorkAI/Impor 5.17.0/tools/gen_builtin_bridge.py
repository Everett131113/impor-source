# -*- coding: utf-8 -*-
"""给自举编译器的 bi_expr 补内建映射：只补「C 运行时已有实现且参数个数与语言侧一致」的那些。

判定依据（都不猜）：
  1. 语言侧 arity —— 从 impor/builtins.py 的 `def builtin_<name>(...)` 用 ast 数参数；
  2. C 侧 arity   —— 从 impor/c_runtime.c 的 `rt_<name>(...)` 声明数参数；
  3. 两者相等才生成 `if t == "<name>"` → `return "rt_<name>(" + args + ")"`。

输出：一段可直接插进 bootstrap/imporc.impor 的 if 链代码 + 一份清单，供人工核看。
"""
import ast
import io
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
B = os.path.join(ROOT, "impor", "builtins.py")
C = os.path.join(ROOT, "impor", "c_runtime.c")
S = os.path.join(ROOT, "bootstrap", "imporc.impor")

# ---- 1. 语言侧 arity ----
tree = ast.parse(io.open(B, encoding="utf-8").read())
py_arity = {}
for node in ast.walk(tree):
    if isinstance(node, ast.FunctionDef) and node.name.startswith("builtin_"):
        py_arity[node.name[len("builtin_"):]] = len(node.args.args)

# ---- 2. C 侧 arity ----
c_src = io.open(C, encoding="utf-8").read()
c_arity = {}
for m in re.finditer(r"\bstatic\s+[\w\s\*]+?\brt_(\w+)\s*\(([^)]*)\)\s*\{", c_src):
    name, params = m.group(1), m.group(2).strip()
    if params in ("", "void"):
        c_arity[name] = 0
    else:
        # 只数顶层逗号
        depth, cur, n = 0, "", 1
        for ch in params:
            if ch in "([{":
                depth += 1
            elif ch in ")]}":
                depth -= 1
            if ch == "," and depth == 0:
                n += 1
        c_arity[name] = n

# ---- 3. 自举编译器已覆盖的名字 ----
s_src = io.open(S, encoding="utf-8").read()
have = set(re.findall(r'if t == "(\w+)"', s_src))

cands = []
for name, a in sorted(py_arity.items()):
    if name in have:
        continue
    if name in c_arity and c_arity[name] == a:
        cands.append((name, a))

skipped = [(name, a, c_arity.get(name)) for name, a in sorted(py_arity.items())
           if name not in have and (name in c_arity and c_arity[name] != a)]
noc = [n for n in sorted(py_arity) if n not in have and n not in c_arity]

lines = []
for name, a in cands:
    lines.append('    if t == "%s"' % name)
    lines.append('        return "rt_%s(" + args + ")"' % name)
patch = "\n".join(lines)

out = os.path.join(os.environ["TEMP"], "bi_patch.impor")
io.open(out, "w", encoding="utf-8", newline="\n").write(patch + "\n")

rep = os.path.join(os.environ["TEMP"], "bi_patch_report.txt")
with io.open(rep, "w", encoding="utf-8") as f:
    f.write("可补（arity 一致）%d 个：\n" % len(cands))
    f.write(", ".join("%s(%d)" % (n, a) for n, a in cands) + "\n\n")
    f.write("跳过（arity 不一致）%d 个：\n" % len(skipped))
    f.write(", ".join("%s 语言%d/C%s" % (n, a, c) for n, a, c in skipped) + "\n\n")
    f.write("无 rt_ 实现 %d 个：\n" % len(noc))
    f.write(", ".join(noc) + "\n")
print("candidates:", len(cands), "skipped:", len(skipped), "no-c:", len(noc))
print(patch[:1200])