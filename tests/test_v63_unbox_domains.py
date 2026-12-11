# -*- coding: utf-8 -*-
"""v6.3（去装箱第一刀）回归：变量级数值域。

锁住三件事：
1. 整数与浮点可以在同一份产物里共存（`long long` 与 `double` 各管各的变量/函数），
   生成的 C 里不出现 `Val`；
2. 之前会被整体拒绝的“浮点 + 自定义函数”脚本，现在能进数值快路径；
3. 会与解释器结果不一致的写法（int 实参喂 float 形参、返回域不一致）必须
   明确回退，绝不静默强转。
"""
import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

from impor import cfast, cli
from impor.cfast import FastUnsupported
from impor.interpreter import Interpreter, strip_header, parse_source


def _parse(src):
    return parse_source(strip_header(src), filename="v63")


def _interp(src):
    out = []
    Interpreter(log_cb=out.append, filename="v63").run(_parse(src))
    return out


def _run_c(src, extra=None):
    d = tempfile.mkdtemp(prefix="impor_v63_", dir=os.path.join(ROOT, "tests"))
    sp = os.path.join(d, "case.impor")
    exe = os.path.join(d, "case.exe")
    try:
        with io.open(sp, "w", encoding="utf-8", newline="\n") as f:
            f.write(src)
        rc = cli.cmd_build([sp, "-o", exe, "--no-cache"] + (extra or []))
        if rc != cli.EXIT_OK:
            return rc, ""
        r = subprocess.run([exe], capture_output=True, text=True, timeout=60, encoding="utf-8")
        return r.returncode, r.stdout
    finally:
        shutil.rmtree(d, ignore_errors=True)


MIXED_SRC = (
    'def area(r: float) -> float\n'
    '    return 3.14 * r * r\n'
    '\n'
    'def fib(n: int) -> int\n'
    '    if n < 2\n'
    '        return n\n'
    '    return fib(n - 1) + fib(n - 2)\n'
    '\n'
    'var s = 0\n'
    'for i in range(100)\n'
    '    set s = s + fib(10)\n'
    'print(s)\n'
    'print(area(2.0))\n'
)

INT_ARG_SRC = (
    'def area(r: float) -> float\n'
    '    return 3.0 * r * r\n'
    '\n'
    'print(area(2))\n'
)

RET_MISMATCH_SRC = (
    'def f(n: int) -> int\n'
    '    return 1.5\n'
    '\n'
    'print(f(1))\n'
)


class TestMixedDomains(unittest.TestCase):
    def test_no_val_in_generated_c(self):
        code = cfast.c_fast_transpile(_parse(MIXED_SRC))
        self.assertNotIn("Val", code)
        self.assertIn("static double f_area(double v_r)", code)
        self.assertIn("static long long f_fib(long long v_n)", code)

    def test_mixed_output_matches_interpreter(self):
        want = _interp(MIXED_SRC)
        rc, got = _run_c(MIXED_SRC)
        self.assertEqual(rc, 0)
        self.assertEqual(got.splitlines(), want)

    def test_int_arg_to_float_param_falls_back(self):
        with self.assertRaises(FastUnsupported):
            cfast.c_fast_transpile(_parse(INT_ARG_SRC))
        want = _interp(INT_ARG_SRC)
        rc, got = _run_c(INT_ARG_SRC)
        self.assertEqual(rc, 0)
        self.assertEqual(got.splitlines(), want)

    def test_return_domain_mismatch_falls_back(self):
        with self.assertRaises(FastUnsupported):
            cfast.c_fast_transpile(_parse(RET_MISMATCH_SRC))
        want = _interp(RET_MISMATCH_SRC)
        rc, got = _run_c(RET_MISMATCH_SRC)
        self.assertEqual(rc, 0)
        self.assertEqual(got.splitlines(), want)


if __name__ == "__main__":
    unittest.main(verbosity=2)