#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""loc_audit.py —— Impor 核心体量审计

回答一个问题：离「核心 50 万行 C、标准库 100 万行」还差多少，差在哪。

统计口径（三条，缺一条数字就没意义）：
  1. 生成代码单独一列。ucd_tables.c 这种由脚本吐出来的表必须和手写代码分开，
     否则「50 万行」就变成「跑了几个生成器」。
  2. 第三方内嵌单独一列。tcc、zlib、expat 这类不算自研。
  3. 空行和纯注释行单独一列，不计入代码行。

用法：
    python -X utf8 tools/loc_audit.py <工程根目录> [--json 输出文件]
"""

import json
import os
import sys

# 第三方 / 自动生成目录，整体不计入自研
VENDOR_DIRS = {"tcc", "dist", "_pyz_src", "node_modules", ".git", "__pycache__",
               "build", "_run_tmp", "_backup_语言修复_20261213"}
SKIP_DIR_PREFIX = ("_backup", "_archive", "_Archive", "_旧", "_proicon")

LANGS = {
    ".c": "C", ".h": "C", ".py": "Python", ".impor": "Impor",
    ".rs": "Rust", ".js": "JavaScript", ".ts": "TypeScript",
    ".md": "Markdown", ".ps1": "PowerShell", ".bat": "Batch",
}

GEN_MARK = "@generated"
# impor build 出来的 .c 会把整个运行库内嵌一份，靠这个标记识别产物
ARTIFACT_MARK = "Impor C 运行库"
ARTIFACT_KEEP = ("c_runtime.c",)      # 运行库本体，唯一例外


def read_head(path, nbytes=4096):
    try:
        with open(path, "r", encoding="utf-8", errors="ignore") as f:
            return f.read(nbytes)
    except OSError:
        return ""


def is_generated(path):
    head = read_head(path, 512)
    return GEN_MARK in head[:400]


def is_artifact(path):
    """编译产物：内嵌了运行库的生成程序（不是源码，统计时必须剔掉）"""
    if os.path.basename(path).lower() in ARTIFACT_KEEP:
        return False
    return ARTIFACT_MARK in read_head(path)


def count_file(path):
    """返回 (总行, 代码行, 注释行, 空行)"""
    total = code = comment = blank = 0
    in_block = False
    try:
        with open(path, "r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                total += 1
                s = line.strip()
                if not s:
                    blank += 1
                    continue
                if in_block:
                    comment += 1
                    if "*/" in s:
                        in_block = False
                    continue
                if s.startswith("/*"):
                    comment += 1
                    if "*/" not in s:
                        in_block = True
                    continue
                if s.startswith("//") or s.startswith("#") and path.endswith(".py"):
                    comment += 1
                    continue
                code += 1
    except OSError:
        pass
    return total, code, comment, blank


def walk(root):
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = [d for d in dirnames
                       if d not in VENDOR_DIRS and not d.startswith(SKIP_DIR_PREFIX)]
        for fn in filenames:
            ext = os.path.splitext(fn)[1].lower()
            if ext not in LANGS:
                continue
            yield os.path.join(dirpath, fn), LANGS[ext]


def rel_top(root, path):
    r = os.path.relpath(path, root)
    return r.split(os.sep)[0] if os.sep in r else "(根目录)"


def main():
    if len(sys.argv) < 2:
        sys.stderr.write(__doc__)
        return 2
    root = os.path.abspath(sys.argv[1])
    json_out = None
    if "--json" in sys.argv:
        json_out = sys.argv[sys.argv.index("--json") + 1]

    stats = {}   # (组, 语言, 类别) -> [总, 代码]

    def add(group, lang, kind, total, code):
        k = (group, lang, kind)
        cur = stats.setdefault(k, [0, 0])
        cur[0] += total
        cur[1] += code

    files = 0
    artifacts = [0, 0]
    for path, lang in walk(root):
        files += 1
        total, code, _c, _b = count_file(path)
        if lang == "C" and is_artifact(path):
            artifacts[0] += total
            artifacts[1] += code
            continue
        kind = "生成" if is_generated(path) else "手写"
        add(rel_top(root, path), lang, kind, total, code)

    # ---- 汇总 ----
    def agg(pred):
        t = c = 0
        for (g, l, k), v in stats.items():
            if pred(g, l, k):
                t += v[0]
                c += v[1]
        return t, c

    core_hand = agg(lambda g, l, k: l == "C" and k == "手写")
    core_gen = agg(lambda g, l, k: l == "C" and k == "生成")
    std_impor = agg(lambda g, l, k: l == "Impor")
    lib_impor = agg(lambda g, l, k: l == "Impor" and g == "lib")
    std_py = agg(lambda g, l, k: l == "Python")

    TARGET_CORE = 500_000
    TARGET_STD = 1_000_000

    lines = []
    lines.append("=" * 74)
    lines.append("Impor 体量审计 · %s" % root)
    lines.append("=" * 74)
    lines.append("扫描文件 %d 个（已排除 tcc/dist/.git 等第三方与历史备份）" % files)
    lines.append("另有 %d 行 C 是 impor build 的产物（内嵌运行库的生成程序），不计入" % artifacts[1])
    lines.append("")
    lines.append("%-34s %10s %10s" % ("分组 / 语言", "总行", "代码行"))
    lines.append("-" * 74)
    for (g, l, k), v in sorted(stats.items(), key=lambda x: -x[1][1])[:20]:
        lines.append("%-34s %10d %10d" % (("%s | %s | %s" % (g, l, k))[:34], v[0], v[1]))
    lines.append("-" * 74)
    lines.append("")

    def bar(cur, target):
        pct = cur * 100.0 / target
        fill = int(pct / 2.5)
        return "[%s%s] %5.1f%%  %d / %d" % (
            "#" * fill, "." * (40 - fill), pct, cur, target)

    lines.append("核心 C 代码")
    lines.append("  手写     %10d 行   %s" % (core_hand[1], bar(core_hand[1], TARGET_CORE)))
    lines.append("  生成     %10d 行   （UCD 表等，不计入手写进度但确实要打进二进制）" % core_gen[1])
    lines.append("  合计     %10d 行   %s" % (core_hand[1] + core_gen[1],
                                              bar(core_hand[1] + core_gen[1], TARGET_CORE)))
    lines.append("")
    lines.append("标准库")
    lines.append("  lib/ 下  %10d 行   %s" % (lib_impor[1], bar(lib_impor[1], TARGET_STD)))
    lines.append("  全工程   %10d 行   （含 bootstrap 自举编译器、游戏、示例，不只标准库）" % std_impor[1])
    lines.append("  Python   %10d 行   （解释器/工具，不属于标准库，单列）" % std_py[1])
    lines.append("")
    lines.append("说明：目标线只统计代码行。注释和空行不算——"
                 "把注释写长来凑数，编译器不会因此变强。")

    out = "\n".join(lines)
    print(out)

    if json_out:
        with open(json_out, "w", encoding="utf-8") as f:
            json.dump({
                "root": root,
                "files": files,
                "core_c_handwritten": core_hand[1],
                "core_c_generated": core_gen[1],
                "stdlib_impor": std_impor[1],
                "python": std_py[1],
                "targets": {"core_c": TARGET_CORE, "stdlib": TARGET_STD},
                "detail": {"%s|%s|%s" % k: v for k, v in stats.items()},
            }, f, ensure_ascii=False, indent=2)
    return 0


if __name__ == "__main__":
    sys.exit(main())