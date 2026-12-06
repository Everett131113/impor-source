# -*- coding: utf-8 -*-
"""tools/native 三件（ipm / itest / iedit）的编译 + 冒烟门禁。

为什么单独一个门禁：这三个文件是 n64c 的文本包含方言（`import "_text.impor"`），
主解析器不认，因此不进 `check_fmt_all` 的格式化扫描。但它们确实是产品代码，
必须证明「改完之后还能编译、还能用」，否则格式化一次就可能悄悄改坏。

做的事：
  1) 用 selfhost/n64_front/n64c.exe 把三件各编译一遍（rc 必须 0 且出 exe）；
  2) ipm：init / add / list 三步，检查清单内容；
  3) iedit：show / set / find / del 四个子命令，检查行号与内容；
  4) itest：造一个最小用例（编译 -> 运行 -> 比对），全过必须 rc=0。

用法：python tools/check_native_tools.py
退出码：0 全通过；1 有失败。
"""
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "tools", "native")
N64C = os.path.join(ROOT, "selfhost", "n64_front", "n64c.exe")

RESULTS = []


def run(args, cwd=None, timeout=120):
    p = subprocess.run(args, cwd=cwd, capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=timeout)
    return p.returncode, p.stdout or "", p.stderr or ""


def check(name, cond, detail=""):
    RESULTS.append((name, bool(cond), detail))
    print(("OK   " if cond else "FAIL ") + name + (("  " + detail) if detail else ""))
    return cond


def build(name, tmp):
    exe = os.path.join(tmp, name + ".exe")
    rc, out, err = run([N64C, os.path.join(SRC, name + ".impor"), exe])
    check("build " + name, rc == 0 and os.path.exists(exe),
          "rc=%s %s" % (rc, (out + err).strip()[:120]))
    return exe if rc == 0 and os.path.exists(exe) else None


def smoke_ipm(exe, tmp):
    work = os.path.join(tmp, "ipm_work")
    os.makedirs(work, exist_ok=True)
    rc, out, err = run([exe, "init", "demo"], cwd=work)
    pkg = os.path.join(work, "impor.pkg")
    ok = rc == 0 and os.path.exists(pkg)
    check("ipm init", ok, out.strip()[:80])
    if not ok:
        return
    rc, out, err = run([exe, "add", "lib", "..\\lib\\lib.impor"], cwd=work)
    with open(pkg, encoding="utf-8") as fh:
        text = fh.read()
    check("ipm add", rc == 0 and "dep=lib|" in text, out.strip()[:80])
    rc, out, err = run([exe, "list"], cwd=work)
    check("ipm list", rc == 0 and "name=demo" in out and "dep=lib|" in out,
          out.strip().replace("\n", " / ")[:100])


def smoke_iedit(exe, tmp):
    f = os.path.join(tmp, "edit.txt")
    with open(f, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("one\ntwo\nthree\n")
    rc, out, err = run([exe, f, "set", "2", "TWO"])
    with open(f, encoding="utf-8") as fh:
        body = fh.read()
    check("iedit set", rc == 0 and "TWO" in body, "rc=%s" % rc)
    rc, out, err = run([exe, f, "find", "TWO"])
    check("iedit find", rc == 0 and "2" in out, out.strip()[:60])
    rc, out, err = run([exe, f, "del", "3"])
    with open(f, encoding="utf-8") as fh:
        body = fh.read()
    check("iedit del", rc == 0 and "three" not in body, "rc=%s" % rc)
    rc, out, err = run([exe, f, "show"])
    check("iedit show", rc == 0 and "TWO" in out, out.strip().replace("\n", " / ")[:80])
    rc, out, err = run([exe, f, "set", "99", "x"])
    check("iedit 越界 rc=2", rc == 2, "rc=%s" % rc)


def smoke_itest(exe, tmp):
    case = os.path.join(tmp, "case_hello.impor")
    with open(case, "w", encoding="utf-8", newline="\n") as fh:
        fh.write('print("hello")\n')
    want = os.path.join(tmp, "case_hello.txt")
    with open(want, "w", encoding="utf-8", newline="\n") as fh:
        fh.write("hello\n")
    lst = os.path.join(tmp, "tests.list")
    with open(lst, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(case + "|" + want + "\n")
    rc, out, err = run([exe, N64C, lst], cwd=tmp)
    check("itest 全过 rc=0", rc == 0 and "fail 0" in out,
          out.strip().replace("\n", " / ")[:120])


def main():
    if not os.path.exists(N64C):
        print("缺少 n64c：" + N64C)
        return 2
    tmp = tempfile.mkdtemp(prefix="impor_native_tools_")
    try:
        ipm = build("ipm", tmp)
        itest = build("itest", tmp)
        iedit = build("iedit", tmp)
        if ipm:
            smoke_ipm(ipm, tmp)
        if itest:
            smoke_itest(itest, tmp)
        if iedit:
            smoke_iedit(iedit, tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    bad = [r for r in RESULTS if not r[1]]
    print("\nnative tools：%d/%d 通过" % (len(RESULTS) - len(bad), len(RESULTS)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())