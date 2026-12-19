# -*- coding: utf-8 -*-
"""book_native_check.py —— 用 5.17.11 原生 CLI 复跑《Impor 从入门到精通》全部代码块。

旧的 book_check.py 走 `python Impor.py`，5.17.11 砍掉 CPython 回退后这条路已经断了。
本脚本改成 `impor_native.exe run <file>`，与用户真实运行方式一致。

用法：
    python book_native_check.py --json out.json [--only 2.4] [--limit N] [--offset N]
"""
import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

MD = Path(r"C:\Users\41482\Desktop\Impor_Master_Files\Impor_From_Zero_to_Mastery\Impor_From_Zero_to_Mastery.md")
RUNTIME = Path(r"C:\Users\41482\AppData\Local\Programs\Impor\runtime")
IMPOR = RUNTIME / "impor_native.exe"
TIMEOUT = 40

FENCE = re.compile(r"^```(\S*)\s*$")
NAME_RE = re.compile(r"//\s*(?:文件名[：:]\s*)?(\S+\.impor)\s*$")


def parse_blocks(lines):
    blocks = []
    heading = ""
    i, n = 0, len(lines)
    while i < n:
        raw = lines[i]
        if raw.startswith("## ") or raw.startswith("### "):
            heading = raw.lstrip("#").strip()
            i += 1
            continue
        m = FENCE.match(raw.strip())
        if not m:
            i += 1
            continue
        tag = m.group(1)
        body = []
        i += 1
        while i < n and not lines[i].strip().startswith("```"):
            body.append(lines[i])
            i += 1
        i += 1
        if tag != "impor":
            continue
        expect = None
        j = i
        while j < n and not lines[j].strip():
            j += 1
        if j < n:
            m2 = FENCE.match(lines[j].strip())
            if m2 and m2.group(1) == "":
                expect = []
                j += 1
                while j < n and not lines[j].strip().startswith("```"):
                    expect.append(lines[j])
                    j += 1
        blocks.append({"start": i - len(body) - 2, "code": body, "heading": heading,
                       "expect": expect})
    return blocks


def norm(seq):
    return [ln.rstrip() for ln in (seq or [])]


def is_command(expect):
    if not expect:
        return False
    first = expect[0].strip()
    return (first.startswith("python ") or first.startswith("impor ")
            or first.startswith("$ ") or first.startswith("PS "))


def block_filename(code, idx):
    for line in code[:3]:
        m = NAME_RE.search(line)
        if m:
            return m.group(1).replace("\\", "/")
    return "block_%03d.impor" % idx


def run_block(code, workdir, idx):
    name = block_filename(code, idx)
    src = workdir / name
    src.parent.mkdir(parents=True, exist_ok=True)
    src.write_text("\n".join(code) + "\n", encoding="utf-8")
    env = dict(os.environ)
    env["PYTHONIOENCODING"] = "utf-8"
    env["IMPOR_HOME"] = str(RUNTIME)
    try:
        proc = subprocess.Popen([str(IMPOR), "run", str(src), "--quiet"], cwd=str(workdir),
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                text=True, encoding="utf-8", errors="replace", env=env)
        try:
            out, err = proc.communicate(timeout=TIMEOUT)
        except subprocess.TimeoutExpired:
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"],
                           capture_output=True)
            try:
                out, err = proc.communicate(timeout=10)
            except subprocess.TimeoutExpired:
                out, err = "", ""
            return 124, out or "", "TIMEOUT(%ds)" % TIMEOUT
    except Exception as exc:
        return 125, "", "SPAWN_FAIL: %s" % exc
    return proc.returncode, out, err


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--limit", type=int, default=0)
    ap.add_argument("--offset", type=int, default=0)
    ap.add_argument("--json", default="")
    args = ap.parse_args()

    lines = MD.read_text(encoding="utf-8").splitlines()
    blocks = parse_blocks(lines)
    if args.only:
        blocks = [b for b in blocks if args.only in b["heading"]]
    if args.offset:
        blocks = blocks[args.offset:]
    if args.limit:
        blocks = blocks[: args.limit]

    workdir = Path(__file__).resolve().parent / "_book_run_tmp"
    workdir.mkdir(exist_ok=True)

    results = []
    for idx, b in enumerate(blocks, 1):
        rc, out, err = run_block(b["code"], workdir, idx + args.offset)
        got = norm(out.splitlines())
        while got and not got[-1].strip():
            got.pop()
        item = {
            "no": idx + args.offset,
            "line": b["start"],
            "heading": b["heading"],
            "first": b["code"][0].strip() if b["code"] else "",
            "rc": rc,
            "expect": b["expect"],
            "got": got,
            "stderr": err.strip(),
        }
        if rc != 0:
            item["status"] = "ERR"
        elif b["expect"] is None:
            item["status"] = "RUN"
        elif is_command(b["expect"]):
            item["status"] = "CMD"
        elif norm(b["expect"]) == got:
            item["status"] = "OK"
        else:
            item["status"] = "DIFF"
        results.append(item)
        print("[%3d] %-4s rc=%-3d" % (item["no"], item["status"], rc), flush=True)

    counts = {}
    for r in results:
        counts[r["status"]] = counts.get(r["status"], 0) + 1
    print("SUMMARY " + " ".join("%s=%d" % (k, v) for k, v in sorted(counts.items())))
    if args.json:
        Path(args.json).write_text(json.dumps(results, ensure_ascii=False, indent=1),
                                   encoding="utf-8")
        print("JSON " + args.json)
    return 0


if __name__ == "__main__":
    sys.exit(main())
