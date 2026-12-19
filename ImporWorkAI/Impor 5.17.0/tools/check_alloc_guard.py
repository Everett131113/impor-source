#!/usr/bin/env python
# -*- coding: utf-8 -*-
"""check_alloc_guard.py —— 内存门禁：c_runtime.c 只允许走统一分配器。

为什么要有这道门禁
------------------
v5.25 给运行时加了内存安全网：所有分配走 rt_malloc / rt_calloc / rt_realloc /
rt_free，特点有三条 ——
  · 分配失败不再返回 NULL 任调用方静默继续，而是抛 MemoryError[E1013]；
  · 进程占用超过 IMPOR_MAX_ALLOC_MB 就抛 MemoryLimit[E1022]（把「跑一阵就消失」
    变成几百毫秒内能定位的报错）；
  · calloc 先查 c*n 溢出，溢出报错而不是分到一小块再去越界写。
它成立的前提是「没有一条分配路径绕过它」。c_runtime.c 的做法是在统一分配器之后
写 #define malloc(n) rt_malloc((size_t)(n)) 这一组宏，用宏接管全文的裸调用；唯一
可以直接碰 libc / Windows 堆的是 rt_raw_* 这一层。

于是本门禁查四件事：
1. 统一分配器的函数与宏都还在（被删掉就等于安全网消失）；
2. 没有任何 #undef malloc / free / realloc / calloc / strdup（会把后续调用打回裸分配）；
3. 宏定义行之前，除了 rt_raw_* 内部，不许出现裸分配调用（那是真正的绕过）；
4. 除 rt_raw_* 内部，不许出现 (malloc)(...) 这类加括号的反宏写法（它是唯一能绕过
   宏展开的手法，只有底层实现需要）。
另外核对预算常量、溢出检查与两个错误码映射都在。

用法：python tools\\check_alloc_guard.py [--verbose]
退出码：0 通过；1 有违规。
"""
import io
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TARGET = os.path.join(ROOT, "impor", "c_runtime.c")

CALL_RE = re.compile(r"\b(malloc|calloc|realloc|free|strdup)\s*\(")
PAREN_CALL_RE = re.compile(r"\((malloc|calloc|realloc|free|strdup)\)\s*\(")
MACRO_DEF_RE = re.compile(r"^\s*#\s*define\s+(malloc|calloc|realloc|free|strdup)\s*\(")
UNDEF_RE = re.compile(r"^\s*#\s*undef\s+(malloc|calloc|realloc|free|strdup)\s*$")
RAW_IMPL_RE = re.compile(r"static\s+(?:void\s*\*|void|size_t|char\s*\*)\s*(rt_raw_\w+)\s*\(")

REQUIRED_FUNCS = ["rt_raw_alloc", "rt_raw_realloc", "rt_raw_free", "rt_raw_size",
                  "rt_alloc_init", "rt_alloc_fail", "rt_alloc_impl",
                  "rt_malloc", "rt_calloc", "rt_realloc", "rt_free", "rt_strdup"]

REQUIRED_SNIPPETS = [
    ("calloc 乘法溢出检查", "n > (size_t)-1 / c"),
    ("预算按机器内存自适应", "rt_total_ram_mb"),
    ("预算下限 6GB", "6144ULL"),
    ("预算环境变量", "IMPOR_MAX_ALLOC_MB"),
    ("MemoryLimit 错误码映射", 'strcmp(t, "MemoryLimit") == 0) return "E1022"'),
    ("MemoryError 错误码映射", 'strcmp(t, "MemoryError") == 0) return "E1013"'),
    ("占用记账变量", "g_live_bytes"),
    ("malloc 接管宏", "#define malloc(n) rt_malloc"),
    ("失败走不可捕获的 rt_fatal", "rt_fatal("),
]


def read_text(path):
    with io.open(path, "r", encoding="utf-8", errors="replace") as f:
        return f.read()


def strip_comments(text):
    """去掉注释但保留换行，保证行号不变。"""
    out = []
    i, n = 0, len(text)
    in_line = False
    in_block = False
    in_str = False
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if in_line:
            if ch == "\n":
                in_line = False
                out.append(ch)
            else:
                out.append(" ")
            i += 1
            continue
        if in_block:
            if ch == "*" and nxt == "/":
                in_block = False
                out.append("  ")
                i += 2
                continue
            out.append("\n" if ch == "\n" else " ")
            i += 1
            continue
        if in_str:
            if ch == "\\" and nxt:
                out.append(ch)
                out.append(nxt)
                i += 2
                continue
            if ch == '"':
                in_str = False
            out.append(ch)
            i += 1
            continue
        if ch == "/" and nxt == "/":
            in_line = True
            out.append("  ")
            i += 2
            continue
        if ch == "/" and nxt == "*":
            in_block = True
            out.append("  ")
            i += 2
            continue
        if ch == '"':
            in_str = True
        out.append(ch)
        i += 1
    return "".join(out)


def main():
    verbose = "--verbose" in sys.argv
    if not os.path.exists(TARGET):
        print("[FAIL] 找不到 %s" % TARGET)
        return 1

    raw_text = read_text(TARGET)
    text = strip_comments(raw_text)
    lines = text.split("\n")

    problems = []

    for name in REQUIRED_FUNCS:
        if not re.search(r"\b%s\s*\(" % re.escape(name), text):
            problems.append("统一分配器缺少 %s()" % name)

    for label, snip in REQUIRED_SNIPPETS:
        if snip not in text:
            problems.append("缺少%s（找不到 %r）" % (label, snip))

    # 宏接管行：取最后一处 #define malloc（允许前面有 #if 分支的定义）
    macro_line = 0
    for idx, ln in enumerate(lines, 1):
        if MACRO_DEF_RE.match(ln):
            macro_line = max(macro_line, idx)
    if not macro_line:
        problems.append("找不到 #define malloc(...) 接管宏，裸分配没有被拦")

    for idx, ln in enumerate(lines, 1):
        if UNDEF_RE.match(ln):
            problems.append("第 %d 行有 #undef：%s（会把后续调用打回裸分配）" % (idx, ln.strip()))

    # rt_raw_* 实现体的字符区间
    raw_ranges = []
    for m in RAW_IMPL_RE.finditer(text):
        brace = text.find("{", m.end())
        if brace < 0:
            continue
        depth, i = 0, brace
        while i < len(text):
            if text[i] == "{":
                depth += 1
            elif text[i] == "}":
                depth -= 1
                if depth == 0:
                    break
            i += 1
        raw_ranges.append((brace, i))

    def in_raw(pos):
        return any(a <= pos <= b for a, b in raw_ranges)

    def line_of(pos):
        return text.count("\n", 0, pos) + 1

    violations = []
    # 3) 宏接管之前的裸调用（rt_raw_* 除外）
    for m in CALL_RE.finditer(text):
        pos = m.start()
        if in_raw(pos):
            continue
        ln = line_of(pos)
        if macro_line and ln >= macro_line:
            continue          # 已经被宏接管，走的就是统一分配器
        if MACRO_DEF_RE.match(lines[ln - 1] or ""):
            continue
        violations.append("第 %d 行在宏接管之前就裸调 %s：%s"
                          % (ln, m.group(1), lines[ln - 1].strip()))

    # 4) (malloc)(...) 反宏写法
    for m in PAREN_CALL_RE.finditer(text):
        pos = m.start()
        if in_raw(pos):
            continue
        violations.append("第 %d 行用 (malloc) 括号写法绕过接管宏：%s"
                          % (line_of(pos), lines[line_of(pos) - 1].strip()))

    for v in violations:
        problems.append(v)

    if verbose:
        print("扫描：%s（%d 行）" % (TARGET, len(lines)))
        print("宏接管行：第 %d 行；rt_raw_* 实现体 %d 段" % (macro_line, len(raw_ranges)))
        print("违规：%d 处" % len(violations))

    if problems:
        print("[FAIL] 内存门禁未通过（%d 项）：" % len(problems))
        for p in problems:
            print("  - " + p)
        print("\n口径：c_runtime.c 里的分配一律走 rt_malloc / rt_calloc / rt_realloc / rt_free；")
        print("      只有 rt_raw_* 这一层可以直接碰 malloc / HeapAlloc。")
        return 1

    print("[OK] 内存门禁通过：分配全部走统一分配器（%d 个函数齐备），预算、溢出检查与 E1013/E1022 映射都在"
          % len(REQUIRED_FUNCS))
    return 0


if __name__ == "__main__":
    sys.exit(main())