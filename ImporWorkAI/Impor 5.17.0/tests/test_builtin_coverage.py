# -*- coding: utf-8 -*-
"""原生后端内建覆盖基线（ratchet）。

ccomp.c 的 BI_TABLE 决定「哪些内建能被 imporc 认出来并直译成 rt_ 调用」。
不在表里的内建，编译器会把它当变量，生成 g_<name>，随后 C 编译报
`'g_<name>' undeclared`——也就是说这个内建在原生后端等于不可用。

当前覆盖：31 / 121。缺的 91 个里，有 56 个运行时（c_runtime.c）其实已经
实现了 rt_*，只差一张表项；另 35 个连实现都没有（含 print/list 这类
宿主内建与 ffi_* 这类解释器专用）。

本测试是「只许变好」的棘轮：
  - 缺口出现在基线之外  → 失败（新增内建必须同步进 BI_TABLE）
  - 缺口从基线里消失    → 通过（并且会提示你更新基线）
跑法：python -m unittest tests.test_builtin_coverage -v
"""
import os
import re
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CCOMP = os.path.join(ROOT, "impor", "ccomp.c")
MANIFEST = os.path.join(ROOT, "impor", "builtin_manifest.py")
BASELINE = os.path.join(ROOT, "tests", "data", "native_builtin_gap.txt")


def table_names():
    with open(CCOMP, encoding="utf-8", errors="replace") as f:
        src = f.read()
    block = src[src.index("BI_TABLE[]"):src.index("static const char *bi_rt")]
    return {m.group(1) for m in re.finditer(r'\{"([a-z_0-9]+)",\s*"rt_', block)}


def manifest_names():
    with open(MANIFEST, encoding="utf-8", errors="replace") as f:
        src = f.read()
    out = set()
    for var in ("RUNTIME_BUILTINS", "HOST_BUILTINS"):
        i = src.index(var + " = frozenset({")
        j = src.index("})", i)
        out |= set(re.findall(r'"([A-Za-z_0-9]+)"', src[i:j]))
    return out


def baseline_names():
    if not os.path.isfile(BASELINE):
        return set()
    with open(BASELINE, encoding="utf-8") as f:
        return {ln.strip() for ln in f if ln.strip() and not ln.startswith("#")}


class TestNativeBuiltinCoverage(unittest.TestCase):
    def test_no_new_gaps(self):
        gap = manifest_names() - table_names()
        base = baseline_names()
        new = sorted(gap - base)
        self.assertFalse(new, "这些内建没进 BI_TABLE，原生后端会用不了：\n  "
                         + "\n  ".join(new)
                         + "\n补进 impor/ccomp.c 的 BI_TABLE，或更新基线说明原因。")

    def test_baseline_not_stale(self):
        """缺口缩小了就把基线也改小，避免基线变成「永久的借口」。"""
        gap = manifest_names() - table_names()
        base = baseline_names()
        stale = sorted(base - gap)
        self.assertFalse(stale, "基线里这些已经补上了，请从 tests/data/native_builtin_gap.txt 删掉：\n  "
                         + "\n  ".join(stale))


if __name__ == "__main__":
    unittest.main()