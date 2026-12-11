# -*- coding: utf-8 -*-
"""全仓库 .impor 语法自检：把每个文件过一遍 tokenize + Parser，统计解析失败。

用于验证 parser 改动没有让别处退化——比跑整套 unittest 快得多，覆盖面更大。
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from impor.lexer import tokenize          # noqa: E402
from impor.parser import Parser  # noqa: E402
from impor.errors import ImporSyntaxError  # noqa: E402
from impor.interpreter import strip_header  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SKIP_DIRS = {".git", "node_modules", "__pycache__", "venv", ".venv", "build", "dist"}


def main():
    files = []
    for base, dirs, names in os.walk(ROOT):
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
        for n in names:
            if n.endswith(".impor"):
                files.append(os.path.join(base, n))
    files.sort()

    bad = []
    for f in files:
        try:
            with open(f, "r", encoding="utf-8", errors="replace") as fh:
                src = fh.read()
            Parser(tokenize(strip_header(src)), f).program()
        except ImporSyntaxError as exc:
            bad.append((os.path.relpath(f, ROOT), str(exc)[:120]))
        except Exception as exc:  # 词法或其他异常也计入
            bad.append((os.path.relpath(f, ROOT), "%s: %s" % (type(exc).__name__, str(exc)[:100])))

    print("扫描 %d 个 .impor 文件，解析失败 %d 个" % (len(files), len(bad)))
    for path, err in bad[:40]:
        print("  %s\n      %s" % (path, err))
    return 0 if not bad else 1


if __name__ == "__main__":
    sys.exit(main())