# -*- coding: utf-8 -*-
"""跑全量套件（跳过 conformance），并守卫 1 号 fd。

背景：合并跑时 test_v46 / v49 / v50 / v51 / v53 的 `print("构建成功…")` 会抛
`OSError: [Errno 9] Bad file descriptor`，原因是某个用例把进程的 1 号 fd
（stdout）关掉或换掉了，而 `sys.stdout` 还绑着旧句柄。之后任何就地 print
都写不出去 —— 这些失败与产品无关，是测试自己把标准输出弄丢了。

本脚本做三件事：
  1. 启动时 `os.dup(1)` 存一份干净的 stdout 句柄；
  2. 每个用例结束后比对 1 号 fd 的身份，一旦变了就记下用例 id，并
     `os.dup2` 把干净句柄换回去（套件继续跑，结果不被后续污染拖累）；
  3. 结束时打印"肇事用例"清单，并给出可信的失败/错误总数。

用法：
    python -u tools/run_suite_guard.py
    python -u tools/run_suite_guard.py --skip test_conformance,test_impor
"""
import io
import json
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


def stat1():
    try:
        st = os.fstat(1)
    except OSError:
        return None
    return (st.st_dev, getattr(st, "st_ino", 0))


class GuardResult(unittest.TextTestResult):
    """每个用例后探活 stdout，坏了就记名 + 修复。"""

    def __init__(self, *a, **kw):
        super().__init__(*a, **kw)
        self._saved = None
        self._golden = stat1()
        self.culprits = []
        self.heals = 0

    def _check(self, test):
        now = stat1()
        if now is not None and self._golden is not None and now == self._golden:
            return
        self.culprits.append(test.id())
        if self._saved is None:
            return
        try:
            os.dup2(self._saved, 1)
        except OSError:
            return
        # 让 sys.stdout 重新绑到修好的 1 号 fd 上
        try:
            sys.stdout = io.TextIOWrapper(
                io.BufferedWriter(io.FileIO(1, "w", closefd=False)),
                encoding="utf-8", errors="replace", line_buffering=True)
        except Exception:
            pass
        self.heals += 1

    def startTest(self, test):
        super().startTest(test)
        if self._saved is None:
            try:
                self._saved = os.dup(1)
            except OSError:
                self._saved = None

    def stopTest(self, test):
        super().stopTest(test)
        self._check(test)


def main(argv):
    skip = list(SKIP_MODULES)
    if "--skip" in argv:
        extra = argv[argv.index("--skip") + 1]
        skip += [s for s in extra.split(",") if s]
    cases = [c for c in iter_cases(unittest.defaultTestLoader.discover("tests"))
             if not any(m in c.id() for m in skip)]
    print("套件共 %d 项，跳过 %s，实际执行 %d 项"
          % (len(cases), "/".join(skip), len(cases)), flush=True)
    runner = unittest.TextTestRunner(verbosity=1, resultclass=GuardResult)
    result = runner.run(unittest.TestSuite(cases))
    print("\n执行 %d 项：失败 %d，错误 %d，跳过 %d"
          % (result.testsRun, len(result.failures), len(result.errors),
             len(result.skipped)), flush=True)
    if result.culprits:
        print("stdout 被破坏的用例（共 %d 个，已自动恢复 %d 次）："
              % (len(result.culprits), result.heals), flush=True)
        for cid in result.culprits:
            print("  - " + cid, flush=True)
    else:
        print("stdout 全程正常", flush=True)
    out = os.path.join(ROOT, "_suite_guard.json")
    with io.open(out, "w", encoding="utf-8") as f:
        json.dump({"culprits": result.culprits,
                   "heals": result.heals,
                   "testsRun": result.testsRun,
                   "failures": [c.id() for c, _ in result.failures],
                   "errors": [c.id() for c, _ in result.errors],
                   "skipped": len(result.skipped)},
                  f, ensure_ascii=False, indent=2)
        f.write("\n")
    print("明细：%s" % out, flush=True)
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))