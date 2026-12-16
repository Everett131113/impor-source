#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""fix_slice_call.py —— 把 x.slice(a, b) 换成 x[a:b]

背景：lib/std 下 41 个模块里 211 处用了 `x.slice(a, b)`，而 Impor 从来没有
这个方法（运行期报 E1006 字符串无此方法）。Impor 的原生切片是 `x[a:b]`，
字符串和列表都支持（rt_slice）。

只转两种确定安全的形态：
  · 标识符或点链开头：`s.slice(`、`self.src.slice(`
  · 参数恰好两个，且括号能在本处配对
其余（参数里含未闭合括号、参数超过两个、前缀是函数调用结果）一律跳过并报出来，
留给人看。
"""
import re
import sys
import glob

CALL = re.compile(r"([A-Za-z_]\w*(?:\.[A-Za-z_]\w*)*)\.slice\(")


def split_args(s, start):
    """s[start] 是 '(' 之后的位置。返回 (args, end_pos) 或 (None, None)"""
    depth = 0
    args = []
    cur = ""
    i = start
    n = len(s)
    while i < n:
        c = s[i]
        if c in "([{":
            depth += 1
            cur += c
        elif c in ")]}":
            if depth == 0:
                args.append(cur)
                return args, i
            depth -= 1
            cur += c
        elif c == "," and depth == 0:
            args.append(cur)
            cur = ""
        elif c == '"' :
            # 跳过字符串字面量，别把里面的逗号当分隔
            j = i + 1
            buf = c
            while j < n:
                buf += s[j]
                if s[j] == "\\":
                    j += 1
                    if j < n:
                        buf += s[j]
                elif s[j] == '"':
                    break
                j += 1
            cur += buf
            i = j
        else:
            cur += c
        i += 1
    return None, None


def fix_text(src):
    out = []
    pos = 0
    changed = 0
    skipped = []
    for m in CALL.finditer(src):
        if m.start() < pos:
            continue
        head = src[pos:m.start()]
        base = m.group(1)
        args, end = split_args(src, m.end())
        if args is None or len(args) != 2:
            skipped.append((base, "参数不是两个或括号不配对"))
            continue
        a, b = args[0].strip(), args[1].strip()
        out.append(head)
        out.append("%s[%s:%s]" % (base, a, b))
        pos = end + 1
        changed += 1
    out.append(src[pos:])
    return "".join(out), changed, skipped


def main(argv):
    apply_ = "--apply" in argv
    paths = []
    for a in argv:
        if a == "--apply":
            continue
        paths.extend(glob.glob(a))
    if not paths:
        print("用法: python -X utf8 tools/fix_slice_call.py <文件...> [--apply]")
        return 2
    total = 0
    for p in sorted(paths):
        with open(p, "r", encoding="utf-8", newline="") as f:
            src = f.read()
        new, n, skipped = fix_text(src)
        total += n
        if n:
            print("%-24s 换 %d 处切片" % (p, n))
            if apply_:
                with open(p, "w", encoding="utf-8", newline="") as f:
                    f.write(new)
        else:
            print("%-24s 无" % p)
        for base, why in skipped:
            print("    跳过 %s.slice(...)：%s" % (base, why))
    print("\n合计 %d 处" % total)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
