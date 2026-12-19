#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""fix_implicit_var.py —— 给隐式首次赋值的局部变量补 var

背景：lib/std 下 41 个标准库模块是按"首次赋值不用 var"的习惯写的，
在 Impor 5.17 上全部编译不过（`变量 x 未声明；首次赋值请写 var x = ...`）。
这个脚本只做一件事：找出函数体内（以及模块级）真正的首次赋值，补上 var。

判定口径（保守，宁可不改也不改错）：
  · 只认 `名字 = 表达式`，左边必须是裸标识符
    —— `a.b = `、`a[0] = `、`a += `、`a == ` 全部不碰
  · 函数参数、for 循环变量、前面已经 var/赋值过的名字，都算已声明
  · 缩进 0 的按模块级算，def 体内的按该函数算

用法：
  python -X utf8 tools/fix_implicit_var.py lib/std/hashx.impor          # 只报告
  python -X utf8 tools/fix_implicit_var.py lib/std/*.impor --apply      # 写回
"""
import re
import sys
import glob

ASSIGN = re.compile(r"^(\s*)([A-Za-z_]\w*)\s*=(?!=)\s*(.*)$")
FORVAR = re.compile(r"^(\s*)for\s+([A-Za-z_]\w*)\s+in\s+")
DEF = re.compile(r"^(\s*)def\s+(\w+)\s*\((.*?)\)")
DECL = re.compile(r"^(\s*)(var|const|export)\s+")


def params_of(m):
    names = set()
    for part in m.group(3).split(","):
        part = part.strip()
        if not part:
            continue
        nm = re.match(r"([A-Za-z_]\w*)", part)
        if nm:
            names.add(nm.group(1))
    return names


def declared_names(line):
    """var a = 1, b = 2 / const X = 3 / export var ... 里声明的名字"""
    out = set()
    m = DECL.match(line)
    if not m:
        return out
    rest = line.strip()
    for kw in ("export ", "var ", "const "):
        if rest.startswith(kw):
            rest = rest[len(kw):]
    for chunk in rest.split(","):
        nm = re.match(r"\s*([A-Za-z_]\w*)\s*=(?!=)", chunk)
        if nm:
            out.add(nm.group(1))
    return out


def fix_text(src):
    lines = src.split("\n")
    res = []
    changes = []
    cur = None          # 当前函数：{'indent': int, 'declared': set}
    gdecl = set()       # 模块级已声明

    for ln, line in enumerate(lines, 1):
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            res.append(line)
            continue
        indent = len(line) - len(line.lstrip(" "))

        dm = DEF.match(line)
        if dm:
            cur = {"indent": indent, "declared": params_of(dm)}
            res.append(line)
            continue

        if cur is not None and indent <= cur["indent"]:
            cur = None

        scope = cur["declared"] if cur is not None else gdecl

        fm = FORVAR.match(line)
        if fm:
            scope.add(fm.group(2))
            res.append(line)
            continue

        scope |= declared_names(line)

        am = ASSIGN.match(line)
        if am and not DECL.match(line) and am.group(2) not in scope:
            name = am.group(2)
            scope.add(name)
            res.append("%svar %s = %s" % (am.group(1), name, am.group(3)))
            changes.append((ln, name, line.strip()))
            continue

        res.append(line)

    return "\n".join(res), changes


def main(argv):
    apply_ = "--apply" in argv
    paths = []
    for a in argv:
        if a == "--apply":
            continue
        paths.extend(glob.glob(a))
    if not paths:
        print("用法: python -X utf8 tools/fix_implicit_var.py <文件...> [--apply]")
        return 2

    total = 0
    for p in sorted(paths):
        with open(p, "r", encoding="utf-8", newline="") as f:
            src = f.read()
        new, changes = fix_text(src)
        if not changes:
            print("%-24s 无需修改" % p)
            continue
        total += len(changes)
        print("%-24s 补 %d 处 var" % (p, len(changes)))
        for ln, name, before in changes[:6]:
            print("    L%-5d %s" % (ln, before))
        if len(changes) > 6:
            print("    …… 其余 %d 处" % (len(changes) - 6))
        if apply_:
            with open(p, "w", encoding="utf-8", newline="") as f:
                f.write(new)
    print("\n合计 %d 处" % total)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
