# -*- coding: utf-8 -*-
"""跑全量测试套件，但跳过最慢的 test_conformance（三后端对拍要几十分钟）。

存在的意义：验证「一次进程里跑完所有模块」能否正常结束——顺序依赖和进程级
状态只有在这种跑法下才会暴露（test_v40 的栈溢出就是例子）。conformance 单独用
`python conformance/run_conformance.py --ci` 跑。

用法：
    python tools/run_suite_fast.py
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


def main():
    suite = unittest.defaultTestLoader.discover("tests")
    cases = list(iter_cases(suite))
    keep = [c for c in cases if not any(m in c.id() for m in SKIP_MODULES)]
    print("套件共 %d 项，跳过 %d 项（%s），实际执行 %d 项"
          % (len(cases), len(cases) - len(keep),
             "/".join(SKIP_MODULES), len(keep)), flush=True)
    result = unittest.TextTestRunner(verbosity=1).run(unittest.TestSuite(keep))
    print("\n执行 %d 项：失败 %d，错误 %d，跳过 %d"
          % (result.testsRun, len(result.failures), len(result.errors),
             len(result.skipped)), flush=True)
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())