# -*- coding: utf-8 -*-
"""book_check.py — 把《Impor 从入门到精通》里的代码块真跑一遍，和书上的输出对账。

用法（在本目录执行）：
    python book_check.py                 全量检查，写 book_check_report.md
    python book_check.py --only 2.4      只查标题含 "2.4" 的小节
    python book_check.py --limit 20      只查前 20 个代码块（快速冒烟）
    python book_check.py --json out.json 另存一份机器可读结果

判定：
    OK     跑通，且输出与紧跟其后、无反引号标注的那个代码块逐行一致
    DIFF   跑通，但输出和书上的不一样（这是真正要改的地方）
    ERR    跑不通（语法错/运行错）——有些块本来就是演示报错，需人工确认
    RUN    跑通，但后面没有输出块可比对（只证明它现在不报错）

退出码：0 全部 OK/RUN；1 存在 DIFF；2 存在 ERR；3 脚本自身出错。
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
MD = HERE.parent / "Impor从入门到精通.md"
RUNTIME = Path(os.environ.get(
    "IMPOR_RUNTIME",
    r"C:\Users\41482\AppData\Local\Programs\Impor\runtime",
))
IMPOR_PY = RUNTIME / "Impor.py"
BLOCK_TIMEOUT = 25
NATIVE = False

# 书上本来就"故意跑不对"或"输出天生不可比"的块。键是章节标题前缀。
KNOWN = [
    ("2.4 字符串", "DIFF", "循环次数分叉：默认路径 0、解释器 3（已写进正文）"),
    ("11.5 时间与计时", "DIFF", "耗时是浮点数，每次都不一样"),
    ("13.2 写测试", "DIFF", "断言结果要 `impor test` 才打印，直接跑文件没有输出"),
    ("2.5 整数是 64 位", "ERR", "故意演示溢出 E1012"),
    ("7.7 契约", "ERR", "故意演示 implements 未实现的类型错误"),
    ("7.9 sealed", "ERR", "故意演示 sealed 禁止继承"),
    ("7.10 可见性", "ERR", "故意演示 private 越界"),
    ("9.2 自己写模块", "ERR", "模块文件直接运行才报 export 错，被 import 时正常"),
    ("9.4 目录包", "ERR", "__pkg__ 单独运行才报 export 错，被 import 成包时正常"),
]

FENCE = re.compile(r"^```(\S*)\s*$")


def parse_blocks(lines):
    """返回 [(start_line, tag, code_lines, heading, output_lines_or_None)]。"""
    blocks = []
    heading = ""
    i = 0
    n = len(lines)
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
        start = i + 1
        body = []
        i += 1
        while i < n and not lines[i].strip().startswith("```"):
            body.append(lines[i])
            i += 1
        i += 1  # 跳过收尾栅栏
        if tag == "impor":
            out = None
            j = i
            while j < n and not lines[j].strip():
                j += 1
            if j < n:
                m2 = FENCE.match(lines[j].strip())
                if m2 and m2.group(1) == "":
                    out = []
                    j += 1
                    while j < n and not lines[j].strip().startswith("```"):
                        out.append(lines[j])
                        j += 1
            blocks.append((start, tag, body, heading, out))
        else:
            continue
    return blocks


def norm(seq):
    return [ln.rstrip() for ln in seq]


def is_command(expect):
    """书里紧跟的那块如果是一条命令行，就不是程序输出，跳过比对。"""
    if not expect:
        return False
    first = expect[0].strip()
    return (first.startswith("python ") or first.startswith("impor ")
            or first.startswith("python Impor.py") or first.startswith("$ "))


NAME_RE = re.compile(r"//\s*(?:文件名[：:]\s*)?(\S+\.impor)\s*$")


def block_filename(code):
    """例子开头写了 `// 文件名：工具.impor` 的，就按那个名字落盘，模块示例才跑得起来。"""
    for line in code[:3]:
        m = NAME_RE.search(line)
        if m:
            return m.group(1).replace("\\", "/")
    return "block.impor"


def run_block(code, workdir):
    src = workdir / block_filename(code)
    src.parent.mkdir(parents=True, exist_ok=True)
    src.write_text("\n".join(code) + "\n", encoding="utf-8")
    env = dict(os.environ)
    env["PYTHONIOENCODING"] = "utf-8"
    # 默认强制走解释器：书里的输出本来就以解释器为准，而且省掉每块几秒的原生编译。
    # 想连原生路径一起验，加 --native。
    if not NATIVE:
        env["IMPOR_RUN_NATIVE"] = "0"
    try:
        proc = subprocess.Popen(
            [sys.executable, str(IMPOR_PY), "run", str(src)],
            cwd=str(workdir), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            text=True, encoding="utf-8", errors="replace", env=env,
        )
        try:
            out, err = proc.communicate(timeout=BLOCK_TIMEOUT)
        except subprocess.TimeoutExpired:
            # Impor 起的线程/子进程会攥着管道不放，只 kill 父进程会一直卡在 communicate。
            # 在 Windows 上连整棵树一起收掉（/T），再读一次残留输出。
            subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"],
                           capture_output=True)
            try:
                out, err = proc.communicate(timeout=10)
            except subprocess.TimeoutExpired:
                out, err = "", ""
            return 124, out or "", "超时（%d 秒）：可能卡在 input() 或死循环" % BLOCK_TIMEOUT
    except Exception as exc:  # 不因为单个块炸掉整轮
        return 125, "", "启动失败：%s" % exc
    return proc.returncode, out, err


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--only", default="")
    ap.add_argument("--limit", type=int, default=0)
    ap.add_argument("--json", default="")
    ap.add_argument("--offset", type=int, default=0)
    ap.add_argument("--native", action="store_true", help="走原生快路径（慢很多）")
    args = ap.parse_args()

    global NATIVE
    NATIVE = args.native

    if not MD.exists():
        print("找不到合并后的教程：%s" % MD)
        return 3
    if not IMPOR_PY.exists():
        print("找不到 Impor.py：%s" % IMPOR_PY)
        return 3

    lines = MD.read_text(encoding="utf-8").splitlines()
    blocks = parse_blocks(lines)
    if args.only:
        blocks = [b for b in blocks if args.only in b[3]]
    if args.offset:
        blocks = blocks[args.offset:]
    if args.limit:
        blocks = blocks[: args.limit]

    results = []
    workdir = HERE / "_book_check_tmp"
    workdir.mkdir(exist_ok=True)
    if True:
        for idx, (start, _tag, code, heading, expect) in enumerate(blocks, 1):
            rc, out, err = run_block(code, workdir)
            got = [ln for ln in norm(out.splitlines())]
            while got and not got[-1].strip():
                got.pop()
            item = {
                "no": idx, "line": start, "heading": heading,
                "first": code[0].strip() if code else "",
                "rc": rc, "expect": expect, "got": got,
            }
            if rc != 0:
                item["status"] = "ERR"
                item["detail"] = (err or out).strip().splitlines()[:3]
            elif expect is None:
                item["status"] = "RUN"
            elif is_command(expect):
                # 书里紧跟的"输出块"其实是一条命令行（impor doc / build / ir），
                # 那段代码本身跑通了就算过，不比对文字。
                item["status"] = "CMD"
            elif norm(expect) == got:
                item["status"] = "OK"
            else:
                item["status"] = "DIFF"
            for prefix, status, why in KNOWN:
                if item["heading"].startswith(prefix) and item["status"] == status:
                    item["status"] = "KNOWN"
                    item["why"] = why
                    break
            results.append(item)
            print("[%3d] %-4s %s  %s" % (idx, item["status"], heading[:24], item["first"][:40]),
                  flush=True)

    counts = {}
    for r in results:
        counts[r["status"]] = counts.get(r["status"], 0) + 1

    rep = ["# 教程示例复跑报告", "",
           "源：`%s`" % MD.name,
           "共 %d 个 `impor` 代码块：%s" % (
               len(results),
               "，".join("%s %d" % (k, v) for k, v in sorted(counts.items()))),
           ""]
    for status, title in (("DIFF", "输出与书上不一致"), ("ERR", "跑不通"), ("RUN", "跑通但书上没给输出")):
        group = [r for r in results if r["status"] == status]
        if not group:
            continue
        rep.append("## %s（%d）" % (title, len(group)))
        rep.append("")
        for r in group:
            rep.append("- 第 %d 行 · %s · `%s`" % (r["line"], r["heading"], r["first"][:60]))
            if status == "DIFF":
                rep.append("  - 书上：%s" % " / ".join(norm(r["expect"])[:4]))
                rep.append("  - 实跑：%s" % " / ".join(r["got"][:4]))
            elif status == "ERR":
                rep.append("  - 报错：%s" % " / ".join(r["detail"]))
        rep.append("")

    known = [r for r in results if r["status"] == "KNOWN"]
    if known:
        rep.append("## 已知差异（%d）" % len(known))
        rep.append("")
        for r in known:
            rep.append("- 第 %d 行 · %s · `%s`" % (r["line"], r["heading"], r["first"][:50]))
            rep.append("  - 原因：%s" % r.get("why", ""))

    report = HERE / "book_check_report.md"
    report.write_text("\n".join(rep), encoding="utf-8")
    if args.json:
        Path(args.json).write_text(
            json.dumps(results, ensure_ascii=False, indent=2), encoding="utf-8")

    print("\n汇总：" + "，".join("%s %d" % (k, v) for k, v in sorted(counts.items())))
    print("报告：" + str(report))
    if counts.get("DIFF"):
        return 1
    if counts.get("ERR"):
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())