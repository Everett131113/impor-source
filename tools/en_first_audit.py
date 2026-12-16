#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""en_first_audit.py - measure how much Chinese is left on user-facing surfaces.

English is the default surface of Impor. This script turns "translate everything"
into a number that can go down every week.

Usage:
    python tools/en_first_audit.py              # human summary
    python tools/en_first_audit.py --json       # also write docs/en-first-baseline.json
    python tools/en_first_audit.py --top 40     # show more files

Exit code is always 0: this is a measurement, not a gate. A future --max-cjk
flag can turn it into a gate once the number is low enough.
"""
from __future__ import annotations

import argparse
import json
import os
import re
import time

CJK = re.compile(r"[\u3400-\u4dbf\u4e00-\u9fff\uf900-\ufaff]")
TEXT_EXT = {
    ".md", ".py", ".impor", ".c", ".h", ".txt", ".json", ".html", ".js",
    ".ps1", ".bat", ".cmd", ".cs", ".toml", ".yml", ".yaml", ".css",
}
SKIP_DIRS = {
    ".git", "__pycache__", "build", "dist", "_run_tmp", "_run_conformance",
    ".impor-cache", ".impor", "node_modules", "_archive_python",
    "_probe_mk", "impor_diag", "site-packages",
}
SKIP_DIR_PREFIX = ("_backup", "_archive", "impor_diag_", "impor_v", "_py_run")
# The baseline file contains Chinese paths and would count itself.
SKIP_FILES = {"docs/en-first-baseline.json"}

# User-facing areas, in the order they matter for a stranger's first hour.
AREAS = [
    ("readme", ["README.md", "README.zh-CN.md", "START_HERE.txt", "RELEASE_NOTES.txt"]),
    ("cli", ["impor/cli.py", "impor/errors.py", "impor/diagnostics.py",
             "impor/version.py", "launcher/impor_cli.impor", "launcher/impor_boot.c"]),
    ("editor", ["impor/editor.py", "impor/editor_panels.py", "impor/editor_dialogs.py",
                "impor/editor_widgets.py", "impor/studio_ext.py"]),
    ("docs", ["docs"]),
    ("playground", ["playground", "examples"]),
    ("site", ["site"]),
    ("apps", ["apps"]),
    ("stdlib", ["impor/std", "std"]),
    ("compiler", ["impor/native64.py", "impor/optc.py", "impor/nvm.py",
                  "impor/parser.py", "impor/lexer.py", "impor/typecheck.py"]),
    ("tools", ["tools"]),
]


def should_skip_dir(name: str) -> bool:
    return name in SKIP_DIRS or name.startswith(SKIP_DIR_PREFIX)


def iter_files(base: str, rel: str):
    path = os.path.join(base, rel)
    if not os.path.exists(path):
        return
    if os.path.isfile(path):
        if os.path.splitext(path)[1].lower() in TEXT_EXT:
            yield path
        return
    for root, dirs, files in os.walk(path):
        dirs[:] = [d for d in dirs if not should_skip_dir(d)]
        for name in files:
            if os.path.splitext(name)[1].lower() in TEXT_EXT:
                yield os.path.join(root, name)


def count_file(path: str):
    try:
        with open(path, "r", encoding="utf-8", errors="ignore") as f:
            text = f.read()
    except OSError:
        return None
    cjk = len(CJK.findall(text))
    if not cjk:
        return None
    lines = text.count("\n") + 1
    cjk_lines = sum(1 for line in text.splitlines() if CJK.search(line))
    return {"cjk_chars": cjk, "cjk_lines": cjk_lines, "lines": lines}


def scan(base: str, rel: str):
    out = []
    for path in iter_files(base, rel):
        if os.path.relpath(path, base).replace("\\", "/") in SKIP_FILES:
            continue
        stat = count_file(path)
        if stat:
            stat["path"] = os.path.relpath(path, base).replace("\\", "/")
            out.append(stat)
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--json", action="store_true", help="write docs/en-first-baseline.json")
    ap.add_argument("--top", type=int, default=25)
    args = ap.parse_args()

    base = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    report = {"generated_at": time.strftime("%Y-%m-%dT%H:%M:%S"),
              "root": base, "areas": {}, "files": []}
    seen = set()

    for area, rels in AREAS:
        files = []
        for rel in rels:
            for item in scan(base, rel):
                if item["path"] in seen:
                    continue
                seen.add(item["path"])
                files.append(item)
        files.sort(key=lambda x: -x["cjk_chars"])
        report["areas"][area] = {
            "files_with_cjk": len(files),
            "cjk_chars": sum(f["cjk_chars"] for f in files),
            "cjk_lines": sum(f["cjk_lines"] for f in files),
        }
        report["files"].extend(files)

    report["files"].sort(key=lambda x: -x["cjk_chars"])
    total = sum(a["cjk_chars"] for a in report["areas"].values())
    report["total_cjk_chars"] = total

    readme = next((f["cjk_chars"] for f in report["files"]
                   if f["path"] == "README.md"), 0)
    print("Impor English-first audit  (%s)" % report["generated_at"])
    print("root: %s" % base)
    print("")
    print("%-10s %6s %10s %10s" % ("area", "files", "cjk_chars", "cjk_lines"))
    for area, data in sorted(report["areas"].items(), key=lambda kv: -kv[1]["cjk_chars"]):
        print("%-10s %6d %10d %10d" % (area, data["files_with_cjk"],
                                       data["cjk_chars"], data["cjk_lines"]))
    print("")
    print("TOTAL user-facing CJK chars: %d" % total)
    print("README default (README.md) CJK chars: %d" % readme)
    print("")
    print("Top %d files:" % args.top)
    for item in report["files"][:args.top]:
        print("  %7d  %5d lines  %s" % (item["cjk_chars"], item["cjk_lines"], item["path"]))

    if args.json:
        out = os.path.join(base, "docs", "en-first-baseline.json")
        os.makedirs(os.path.dirname(out), exist_ok=True)
        with open(out, "w", encoding="utf-8") as f:
            json.dump(report, f, ensure_ascii=False, indent=2)
        print("")
        print("wrote %s" % out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
