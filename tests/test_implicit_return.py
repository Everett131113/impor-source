# -*- coding: utf-8 -*-
"""5.17.6 回归：隐式返回（函数末行表达式 = return 它的值）在四条路上同答案。

补的坑：解释器与 `--py` 转译一直支持隐式返回，C 后端（ctrans）只对顶层 def
有、方法/闭包没有；imporc 只对顶层 def 有。于是同一份

    def double(x)
        x * 2
    print(double(21))

解释器打印 42，原生和 imporc 打印 None。这里把每条分支都钉住。
另外钉两件相关的事：`impor run --py` 这个开关必须真的存在（以前只有文档里有，
命令行会把 `--py` 当脚本参数吞掉，跑的其实是原生档）。
"""
import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from tests.test_v42_closure import ROOT, run_interp, run_pytrans, run_c, run_imporc


def _imp_output(out):
    return [l for l in out.splitlines() if "已生成" not in l and not l.startswith("imporc.impor:")]


# 四路都能跑的版本（不含 defer：imporc 明确不支持，见下面的拒绝测试）
IMPLICIT_SRC = (
    'def 双倍(x)\n'
    '    x * 2\n'
    'def 报告(x)\n'
    '    print("计算中")\n'
    '    x + 10\n'
    'def 调用者(x)\n'
    '    双倍(x)\n'
    'class 盒 {\n'
    '    def 值() {\n'
    '        7\n'
    '    }\n'
    '    def 加(n) {\n'
    '        print("盒", n)\n'
    '        n * 3\n'
    '    }\n'
    '}\n'
    'var b = new 盒()\n'
    'print(双倍(21))\n'
    'print(报告(5))\n'
    'print(调用者(4))\n'
    'print(b.值())\n'
    'print(b.加(5))\n'
    'def 造(n)\n'
    '    def 内(x)\n'
    '        x + n\n'
    '    内\n'
    'var f = 造(10)\n'
    'print(f(5))\n'
    'def 取绝对(x)\n'
    '    if x > 0\n'
    '        x\n'
    '    else\n'
    '        -x\n'
    'print(取绝对(-3))\n'
)
IMPLICIT_EXPECTED = ["42", "计算中", "15", "8", "7", "盒 5", "15", "15", "None"]

# defer 与隐式返回的顺序：先算末行的值、再跑清理块、最后返回
DEFER_SRC = (
    'def 带清理()\n'
    '    defer {\n'
    '        print("清理")\n'
    '    }\n'
    '    print("主体")\n'
    '    99\n'
    'print(带清理())\n'
)
DEFER_EXPECTED = ["主体", "清理", "99"]


class TestImplicitReturn(unittest.TestCase):
    def test_interpreter(self):
        self.assertEqual(run_interp(IMPLICIT_SRC), IMPLICIT_EXPECTED)

    def test_python_transpile(self):
        rc, out = run_pytrans(IMPLICIT_SRC)
        self.assertEqual(rc, 0, out)
        self.assertEqual(out.splitlines(), IMPLICIT_EXPECTED)

    def test_c_backend(self):
        rc, out = run_c(IMPLICIT_SRC)
        self.assertEqual(rc, 0, out)
        self.assertEqual(out.splitlines(), IMPLICIT_EXPECTED)

    def test_imporc_backend(self):
        rc, out = run_imporc(IMPLICIT_SRC)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_imp_output(out), IMPLICIT_EXPECTED)


class TestImplicitReturnWithDefer(unittest.TestCase):
    def test_interpreter(self):
        self.assertEqual(run_interp(DEFER_SRC), DEFER_EXPECTED)

    def test_python_transpile(self):
        rc, out = run_pytrans(DEFER_SRC)
        self.assertEqual(rc, 0, out)
        self.assertEqual(out.splitlines(), DEFER_EXPECTED)

    def test_c_backend(self):
        rc, out = run_c(DEFER_SRC)
        self.assertEqual(rc, 0, out)
        self.assertEqual(out.splitlines(), DEFER_EXPECTED)


class TestImporcRefusesDefer(unittest.TestCase):
    """imporc 不支持 defer 时必须说清楚，而不是把 defer 当标识符吃掉、
    报「无法识别的语句 [ { ]」。"""

    def test_message(self):
        rc, out = run_imporc(DEFER_SRC)
        self.assertNotEqual(rc, 0, out)
        self.assertIn("imporc 暂不支持 defer", out)


class TestRunPyFlag(unittest.TestCase):
    """`impor run --py` 必须是真开关：以前它不存在，会被当脚本参数静默吞掉。"""

    def test_flag_declared(self):
        from impor import cli
        self.assertIn("--py", cli._RUN_BOOL_FLAGS)
        self.assertTrue(cli._looks_like_run_option("--py"))

    def test_runs_via_cli(self):
        d = tempfile.mkdtemp(prefix="impor_runpy_", dir=os.path.join(ROOT, "tests"))
        sp = os.path.join(d, "case.impor")
        try:
            with io.open(sp, "w", encoding="utf-8", newline="\n") as f:
                f.write(IMPLICIT_SRC)
            r = subprocess.run([sys.executable, os.path.join(ROOT, "Impor.py"),
                                "run", sp, "--py"],
                               capture_output=True, text=True, timeout=120, cwd=ROOT)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertEqual(r.stdout.splitlines()[-len(IMPLICIT_EXPECTED):],
                             IMPLICIT_EXPECTED)
        finally:
            shutil.rmtree(d, ignore_errors=True)


class TestPyTranspileEdgeCases(unittest.TestCase):
    """`--py` 扶正之后才暴露的两处：转译产物一度不是合法/可用的 Python。"""

    # 形参同名全局：以前转译器把它当 global 抄进去，Python 直接
    # SyntaxError: name 'n' is parameter and global（demo_33 就是这么炸的）。
    # 正确语义是形参遮蔽全局：函数内改的是局部，外面那个 n 不动。
    GLOBAL_PARAM_SRC = (
        'var n = 0\n'
        'def 转(n)\n'
        '    set n = n - 1\n'
        '    n\n'
        'print(转(10))\n'
        'print(n)\n'
    )

    # import imporai：解释器把内置包暴露成顶层名，转译产物找不到就得回退 impor.<名字>
    AI_IMPORT_SRC = (
        'import imporai\n'
        'print(imporai)\n'
    )

    def test_global_param_is_legal_python(self):
        rc, out = run_pytrans(self.GLOBAL_PARAM_SRC)
        self.assertEqual(rc, 0, out)
        self.assertNotIn("SyntaxError", out)
        self.assertEqual(out.splitlines()[-2:], ["9", "0"])
        self.assertEqual(run_interp(self.GLOBAL_PARAM_SRC), ["9", "0"])

    def test_import_imporai_resolves(self):
        rc, out = run_pytrans(self.AI_IMPORT_SRC)
        self.assertEqual(rc, 0, out)
        self.assertNotIn("ModuleNotFound", out)
        self.assertIn("impor.imporai", out)


if __name__ == "__main__":
    unittest.main()