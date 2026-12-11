# -*- coding: utf-8 -*-
"""5.17.6 回归：`in` / `not in` 成员运算与匿名函数（lambda）四路径一致。

四路径 = 解释器 / `--py` 转译 / C 后端 / imporc。判据是逐行同输出：
lambda 的捕获语义（同一份存储、逐层链式）在四条路上必须给出同一个答案。
"""
import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from impor import cli
from tests.test_v42_closure import (ROOT, run_interp, run_pytrans, run_c, run_imporc)


def _compile_run(src, mode, prefix):
    """mode="py" → 转译成 .py 再跑；mode="c" → 编译成 exe 再跑。带 stderr。"""
    d = tempfile.mkdtemp(prefix=prefix, dir=os.path.join(ROOT, "tests"))
    sp = os.path.join(d, "case.impor")
    target = os.path.join(d, "case.py" if mode == "py" else "case.exe")
    try:
        with io.open(sp, "w", encoding="utf-8", newline="\n") as f:
            f.write(src)
        rc = cli.cmd_compile([sp, "-o", target]) if mode == "py" else \
            cli.cmd_build([sp, "-o", target])
        if rc != cli.EXIT_OK:
            return rc, "", ""
        cmd = [sys.executable, target] if mode == "py" else [target]
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
        return r.returncode, r.stdout, r.stderr
    finally:
        shutil.rmtree(d, ignore_errors=True)


def run_pytrans_ex(src):
    return _compile_run(src, "py", "impor_inpy_")


def run_c_ex(src):
    return _compile_run(src, "c", "impor_inc_")


def run_imporc_ex(src):
    """imporc 这条要分开写：进度行混在 stdout，运行期错误在 exe 一侧，
    而且要看的是产物的退出码，不是编译器自己的。"""
    from tests.test_v42_closure import IMPORC, ARGFILE
    d = tempfile.mkdtemp(prefix="impor_inic_", dir=os.path.join(ROOT, "tests"))
    sp = os.path.join(d, "case.impor")
    exe = os.path.join(d, "case.exe")
    old = None
    try:
        if os.path.exists(ARGFILE):
            with io.open(ARGFILE, "r", encoding="utf-8") as f:
                old = f.read()
        with io.open(sp, "w", encoding="utf-8", newline="\n") as f:
            f.write(src)
        with io.open(ARGFILE, "w", encoding="utf-8", newline="\n") as f:
            f.write('build "' + sp + '" -o "' + exe + '"\n')
        r = subprocess.run([IMPORC], capture_output=True, text=True, cwd=ROOT,
                           timeout=300)
        ctext = (r.stdout or "") + (r.stderr or "")
        if not os.path.exists(exe):
            return r.returncode, ctext, ""
        rr = subprocess.run([exe], capture_output=True, text=True, timeout=60)
        return rr.returncode, ctext + rr.stdout, rr.stderr
    finally:
        shutil.rmtree(d, ignore_errors=True)
        try:
            if old is not None:
                with io.open(ARGFILE, "w", encoding="utf-8", newline="\n") as f:
                    f.write(old)
        except OSError:
            pass

IN_SRC = (
    'var a = [1, 2, 3]\n'
    'print(2 in a, 9 in a, 9 not in a)\n'
    'var d = {"x": 1, "y": 2}\n'
    'print("x" in d, "z" in d, "z" not in d)\n'
    'print("ell" in "hello", "xyz" in "hello")\n'
    'var n = 0\n'
    'for v in a\n'
    '    if v in d\n'
    '        set n = n + 1\n'
    'var w = "y"\n'
    'if w in d\n'
    '    print("键里没有 b")\n'
)
IN_EXPECTED = ["True False True", "True False True", "True False", "键里没有 b"]

LAMBDA_SRC = (
    'var f = lambda x: x * 2\n'
    'var add = lambda (a, b): a + b\n'
    'print(f(3), add(2, 5))\n'
    'var xs = [1, 2, 3, 4]\n'
    'print(map(lambda v: v * v, filter(lambda v: v > 2, xs)))\n'
    'var acc = lambda x: (lambda y: x + y)\n'
    'print(acc(10)(5))\n'
    'def make(n)\n'
    '    return lambda x: x + n\n'
    'def cur3(a)\n'
    '    return lambda b: (lambda c: a + b + c)\n'
    'print(make(10)(5), cur3(1)(2)(3))\n'
    'print((lambda x: x + 1)(41))\n'
)
LAMBDA_EXPECTED = ["6 7", "[9, 16]", "15", "15 6", "42"]


def _imp_output(out):
    # imporc 会把「<源文件> : 已生成 <exe>」这类进度行混进 stdout，
    # 只留程序真正的输出。
    return [l for l in out.splitlines() if "已生成" not in l and not l.startswith("imporc.impor:")]


class TestInOperator(unittest.TestCase):
    def _check(self, out, rc=0):
        self.assertEqual(rc, 0, out)
        self.assertEqual(_imp_output(out), IN_EXPECTED)

    def test_interpreter(self):
        self.assertEqual(run_interp(IN_SRC), IN_EXPECTED)

    def test_python_transpile(self):
        rc, out = run_pytrans(IN_SRC)
        self._check(out, rc)

    def test_c_backend(self):
        rc, out = run_c(IN_SRC)
        self._check(out, rc)

    def test_imporc_backend(self):
        rc, out = run_imporc(IN_SRC)
        self._check(out, rc)


class TestLambda(unittest.TestCase):
    def test_interpreter(self):
        self.assertEqual(run_interp(LAMBDA_SRC), LAMBDA_EXPECTED)

    def test_python_transpile(self):
        rc, out = run_pytrans(LAMBDA_SRC)
        self.assertEqual(rc, 0, out)
        self.assertEqual(out.splitlines(), LAMBDA_EXPECTED)

    def test_c_backend(self):
        rc, out = run_c(LAMBDA_SRC)
        self.assertEqual(rc, 0, out)
        self.assertEqual(out.splitlines(), LAMBDA_EXPECTED)

    def test_imporc_backend(self):
        rc, out = run_imporc(LAMBDA_SRC)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_imp_output(out), LAMBDA_EXPECTED)


class TestInErrorPath(unittest.TestCase):
    """`1 in 5` 这类用错的地方，四路必须报同一个错（E1002 / TypeError）。

    以前解释器的"双字面量快速路径"没有 in 分支，异常被包成
    `OpError: 未知运算符 in`，另外三路报 TypeError，同一个程序四种说法。
    """

    BAD = 'print(1 in 5)\n'

    def test_interpreter(self):
        from impor.interpreter import ImporException
        with self.assertRaises(ImporException) as cm:
            run_interp(self.BAD)
        self.assertEqual(cm.exception.name, "TypeError", cm.exception.msg)
        self.assertIn("in 的右边必须是列表 / 字典 / 字符串", cm.exception.msg)

    def _err_text(self, d):
        rc, out, err = d
        self.assertNotEqual(rc, 0, out + err)
        text = out + err
        self.assertIn("in 的右边必须是列表 / 字典 / 字符串", text)
        self.assertIn("E1002", text)

    def test_python_transpile(self):
        self._err_text(run_pytrans_ex(self.BAD))

    def test_c_backend(self):
        self._err_text(run_c_ex(self.BAD))

    def test_imporc_backend(self):
        self._err_text(run_imporc_ex(self.BAD))


if __name__ == "__main__":
    unittest.main()