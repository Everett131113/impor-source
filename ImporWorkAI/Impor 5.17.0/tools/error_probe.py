# -*- coding: utf-8 -*-
"""错误码行为探针（v5.20 / P7）。

为什么不用「grep 代码里出现过几个 E码」来度量：那只是数常量字符串。
一个码写在表里不等于它会被发出——真正要问的是「用户做错这件事时，
实际看到的是哪个码，五件套齐不齐」。所以这里一条条真跑：

    python tools/error_probe.py            # 跑全部探针
    python tools/error_probe.py E2004      # 只跑指定的

每个探针给出：期望码 / 实测码 / 位置有没有 / 为什么有没有 / 修复有没有 / 锚点有没有。
退出码 0 表示全部探针都达到了期望。
"""

import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CODE_RE = re.compile(r"\[(E\d{4})\]")
ANCHOR_RE = re.compile(r"docs/errors\.md#E\d{4}")
POS_RE = re.compile(r"第\s*\d+\s*行")

# (码, 说明, 源码, 额外参数, 后端)
# 后端 "run" = 解释器；"build" = C 后端（impor build）；两者都要能编出来才比。
PROBES = [
    ("E1001", "除零", "print(1 % 0)\n", [], "run"),
    ("E1002", "类型不匹配", 'print(1 + "a")\n', [], "run"),
    ("E1003", "下标越界", "var a = [1, 2]\nprint(a[5])\n", [], "run"),
    ("E1004", "字典键不存在", 'var d = {"a": 1}\nprint(d["b"])\n', [], "run"),
    ("E1005", "值不合法", 'var a = []\nprint(max_arr(a))\n', [], "run"),
    ("E1006", "属性不存在", "var x = 1\nprint(x.nope)\n", [], "run"),
    ("E1007", "断言失败", 'expect(1, 2, "one")\n', [], "run"),
    ("E1008", "名字未定义", "print(nope)\n", [], "run"),
    ("E1009", "改 const", "const A = 1\nA = 2\n", [], "run"),
    ("E1010", "导入失败", "from std.text import nope\n", [], "run"),
    ("E1011", "递归过深", "def f(n)\n    return f(n + 1)\nf(0)\n", [], "run"),
    ("E1012", "整数溢出", "var x = 9223372036854775807\nprint(x + 1)\n", [], "run"),
    ("E1013", "内存不足", "print(list(1000000000))\n", [], "run"),
    ("E1014", "契约不满足",
     "interface S\n    def area()\n        return 0\n\nclass A implements S\n    var x = 1\n",
     [], "run"),
    ("E1015", "模块不存在", "import no_such_mod_at_all\n", [], "run"),
    ("E1016", "递归超解释器栈", "def f(n)\n    return f(n + 1)\nf(0)\n",
     ["--max-depth", "50"], "run"),
    ("E1020", "步数预算", "var i = 0\nwhile true\n    set i = i + 1\n",
     ["--stable", "--max-steps", "1000"], "run"),
    ("E1021", "时间预算", "var i = 0\nwhile true\n    set i = i + 1\n",
     ["--stable", "--max-seconds", "1"], "run"),
    ("E1022", "内存预算", "var keep = list()\nvar i = 0\nwhile true\n    arrappend(keep, arrfill(200000, i))\n    set i = i + 1\n",
     ["--stable", "--max-memory", "200"], "run"),
    ("E1023", "输出预算", "var i = 0\nwhile true\n    print(i)\n    set i = i + 1\n",
     ["--stable", "--max-output", "4"], "run"),
    ("E1024", "单次分配预算", "var a = arrfill(50000000, 0)\nprint(len(a))\n",
     ["--stable", "--max-alloc", "1000"], "run"),
    ("E2001", "未实现的关键字", "async def f()\n    return 1\n", [], "run"),
    ("E2002", "记号错误", "var x = 1 + *\n", [], "run"),
    ("E2003", "表达式缺失", "var x =\n", [], "run"),
    ("E2004", "未闭合", 'print("a"\n', [], "run"),
    ("E2005", "缩进不一致", "if 1 > 0\n    print(1)\n\tprint(2)\n", [], "run"),
    ("E2006", "左侧不可写", "1 = x\n", [], "run"),
    ("E2007", "默认参数", "def f(x = 1)\n    return x\n", [], "run"),
    ("E2099", "其他语法错误", "print(1)\n%%%\n", [], "run"),
]


def _run_probe(src, extra, backend):
    d = tempfile.mkdtemp(prefix="errprobe_")
    p = os.path.join(d, "probe.impor")
    with open(p, "w", encoding="utf-8") as f:
        f.write(src)
    if backend == "run":
        cmd = [sys.executable, os.path.join(ROOT, "Impor.py"), "run", p] + extra
    else:
        exe = os.path.join(d, "probe.exe")
        cmd = [sys.executable, os.path.join(ROOT, "Impor.py"), "build", p, "-o", exe] + extra
    try:
        r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=25)
        return (r.stdout or "") + (r.stderr or "")
    except subprocess.TimeoutExpired:
        return "__TIMEOUT__"


def check(only=None, verbose=False):
    rows = []
    for code, what, src, extra, backend in PROBES:
        if only and code not in only:
            continue
        out = _run_probe(src, extra, backend)
        if out == "__TIMEOUT__":
            rows.append({"code": code, "what": what, "got": "超时", "pos": False,
                         "why": False, "fix": False, "anchor": False, "ok": False})
            if verbose:
                print("%-7s %-16s 超时（25s 内没结束）" % (code, what), flush=True)
            continue
        got = CODE_RE.findall(out)
        got = got[0] if got else "—"
        row = {
            "code": code, "what": what, "got": got,
            "pos": bool(POS_RE.search(out)),
            "why": "为什么：" in out,
            "fix": "修复：" in out,
            "anchor": bool(ANCHOR_RE.search(out)),
            "ok": got == code,
        }
        rows.append(row)
        if verbose:
            print("%-7s %-16s -> %-6s %s" % (code, what, got, "OK" if row["ok"] else "不符"),
                  flush=True)
    return rows


def main():
    only = set(a.upper() for a in sys.argv[1:]) or None
    rows = check(only, verbose=True)
    print("%-7s %-16s %-7s %-4s %-4s %-4s %-5s" % ("码", "触发", "实测", "位置", "为什么", "修复", "锚点"))
    bad = [r for r in rows if not r["ok"]]
    for r in rows:
        print("%-7s %-16s %-7s %-5s %-5s %-5s %-5s %s"
              % (r["code"], r["what"], r["got"],
                 "有" if r["pos"] else "缺", "有" if r["why"] else "缺",
                 "有" if r["fix"] else "缺", "有" if r["anchor"] else "缺",
                 "" if r["ok"] else "  <-- 码不对"))
    hit = len(rows) - len(bad)
    print("\n行为命中：%d/%d" % (hit, len(rows)))
    five_bad = [r["code"] for r in rows if r["ok"] and not (r["pos"] and r["why"] and r["fix"] and r["anchor"])]
    if five_bad:
        print("码对但五件套不齐：%s" % ", ".join(five_bad))
    if bad:
        print("码不对：%s" % ", ".join("%s(实际 %s)" % (r["code"], r["got"]) for r in bad))
    sys.exit(0 if not bad else 1)


if __name__ == "__main__":
    main()