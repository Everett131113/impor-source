# -*- coding: utf-8 -*-
"""诊断：全量套件跑到一半时 sys.stdout 变成 Errno 9（Bad file descriptor）。

现象：test_v46 / v49 / v50 / v51 / v53 里 in-process 调 cli.cmd_build，最后
`print("构建成功…")` 抛 OSError: [Errno 9]。说明进程里 fd 1 在某个用例中途被
关掉了（之后 tempfile.mkstemp 会重新拿到 1 号 fd，再 os.close 就把标准输出关死）。

本脚本按 discover 的真实顺序逐个用例跑，每个用例结束后探测 fd 1 是否还活着，
一旦发现失效就打印"上一个用例"，并立即停止。

用法：
    python -u tools/diag_fd1.py            # 打印每个用例名 + fd1 状态
    python -u tools/diag_fd1.py --quiet    # 只打印失效点
"""
import os
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
os.chdir(ROOT)

SKIP_MODULES = ("test_conformance",)


def iter_cases(suite):
    for item in suite:
        if isinstance(item, unittest.TestSuite):
            for case in iter_cases(item):
                yield case
        else:
            yield item


_GOLDEN = None


def _stat1():
    try:
        st = os.fstat(1)
    except OSError:
        return None
    return (st.st_dev, getattr(st, "st_ino", 0), st.st_size)


def fd1_alive():
    """探测 1 号 fd 是否还是进程启动时那个 stdout。

    只用 os.fstat(1) 探不出问题：fd 1 被关掉后，任何 tempfile.mkstemp() 都会
    重新占用 1 号 fd，fstat 又"看起来正常"。所以记下启动时的 (dev, ino) 身份，
    之后身份一变就说明 stdout 已经被别人换掉，而 Python 的 sys.stdout 仍绑着旧
    句柄 —— 正是 cli.cmd_build 里 print 抛 OSError: Errno 9 的成因。
    """
    global _GOLDEN
    now = _stat1()
    if _GOLDEN is None:
        _GOLDEN = now
        return True
    return now is not None and _GOLDEN is not None and now[:2] == _GOLDEN[:2]


def main():
    quiet = "--quiet" in sys.argv
    cases = [c for c in iter_cases(unittest.defaultTestLoader.discover("tests"))
             if not any(m in c.id() for m in SKIP_MODULES)]
    print("共 %d 项，逐个执行并探活 fd 1" % len(cases), flush=True)
    prev = "(起点)"
    for i, case in enumerate(cases, 1):
        if not fd1_alive():
            print("\n!! fd 1 在上一个用例之后失效：%s" % prev, flush=True)
            print("   序号 %d/%d" % (i - 1, len(cases)), flush=True)
            return 2
        result = unittest.TestResult()
        case.run(result)
        bad = len(result.failures) + len(result.errors)
        if not fd1_alive():
            print("\n!! fd 1 在本用例之后失效：%s" % case.id(), flush=True)
            print("   序号 %d/%d" % (i, len(cases)), flush=True)
            return 2
        if not quiet:
            print("[%4d/%4d] %-72s %s" % (i, len(cases), case.id(),
                                          "FAIL/ERR x%d" % bad if bad else "ok"), flush=True)
        prev = case.id()
    print("\n全部跑完，fd 1 正常", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())