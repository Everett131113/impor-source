# -*- coding: utf-8 -*-
"""v5.17.3 语言本体修复的回归（按《Impor 语言缺陷清单》优先级落地的那几项）。

每条都走真实 CLI 子进程，断言用户能看到的东西（退出码 + 文案），
不碰 parser/interpreter 内部结构。
"""
import io
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IMPOR = os.path.join(ROOT, "Impor.py")


def run_src(src, *args):
    """把源码写进临时文件跑一遍，返回 (returncode, stdout+stderr)。"""
    with tempfile.TemporaryDirectory() as td:
        path = os.path.join(td, "probe.impor")
        with io.open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(src)
        env = dict(os.environ)
        env["PYTHONIOENCODING"] = "utf-8"
        p = subprocess.run([sys.executable, "-X", "utf8", IMPOR, "run", *args, path],
                           cwd=ROOT, env=env, capture_output=True, text=True,
                           encoding="utf-8", errors="replace", timeout=120)
        return p.returncode, (p.stdout or "") + (p.stderr or "")


class TestExportManyNames(unittest.TestCase):
    """清单 #2：单行 `export a b c` 原先只生效第一个名字。"""

    def test_export_three_names(self):
        rc, out = run_src(
            'def a()\n    return 1\n'
            'def b()\n    return 2\n'
            'def c()\n    return 3\n'
            'export a b c\n'
            'print(a(), b(), c())\n')
        self.assertEqual(rc, 0, out)
        self.assertIn("1 2 3", out)


class TestInitTypoCaught(unittest.TestCase):
    """清单 #1：`def __init`（少尾下划线）必须当场报语法错误。"""

    def test_missing_trailing_underscore(self):
        rc, out = run_src(
            'class A\n'
            '    var x = 0\n'
            '    def __init()\n'
            '        set x = 1\n'
            'var a = new A()\n')
        self.assertEqual(rc, 2, out)
        self.assertIn("__init__", out)
        self.assertIn("E2099", out)


class TestAssertEcho(unittest.TestCase):
    """清单 #6：断言失败要回显条件本身与两侧取值。"""

    def test_condition_and_values(self):
        # 取值回显（x=50）需要求值探针，只有解释器做；产物只回显条件本身。
        rc, out = run_src(
            'var x = 50\n'
            'var y = 10\n'
            'assert x < y\n', "--no-native")
        self.assertEqual(rc, 1, out)
        self.assertIn("x < y", out)
        self.assertIn("x=50", out)

    def test_condition_on_native(self):
        rc, out = run_src('var x = 50\nvar y = 10\nassert x < y\n')
        self.assertEqual(rc, 1, out)
        self.assertIn("x < y", out)

    def test_literals_not_echoed(self):
        rc, out = run_src('assert 10 > 100\n', "--no-native")
        self.assertEqual(rc, 1, out)
        self.assertIn("10 > 100", out)
        self.assertNotIn("10=10", out)


class TestQualifiedNew(unittest.TestCase):
    """清单 #3：`new` 支持限定名（模块.子模块.类）。"""

    def test_module_qualified_class(self):
        with tempfile.TemporaryDirectory() as td:
            lib = os.path.join(td, "mylib.impor")
            with io.open(lib, "w", encoding="utf-8", newline="\n") as f:
                f.write('class Box\n'
                        '    var n = 0\n'
                        '    def __init__(k)\n'
                        '        set self.n = k\n')
            main = os.path.join(td, "main.impor")
            with io.open(main, "w", encoding="utf-8", newline="\n") as f:
                f.write('import mylib as m\n'
                        'var b = new m.Box(4)\n'
                        'print(b.n)\n')
            env = dict(os.environ)
            env["PYTHONIOENCODING"] = "utf-8"
            p = subprocess.run([sys.executable, "-X", "utf8", IMPOR, "run", main],
                               cwd=ROOT, env=env, capture_output=True, text=True,
                               encoding="utf-8", errors="replace", timeout=120)
            out = (p.stdout or "") + (p.stderr or "")
            self.assertEqual(p.returncode, 0, out)
            self.assertIn("4", out)

    def test_unqualified_still_works(self):
        rc, out = run_src('class A\n    var b = 7\nvar x = new A\nprint(x.b)\n')
        self.assertEqual(rc, 0, out)
        self.assertIn("7", out)


class TestBackendAgreement(unittest.TestCase):
    """清单 #7/#11：同一份脚本换后端，type(null) 与调用栈必须一致。"""

    def test_type_null_same_on_both_paths(self):
        src = 'var q\nprint(type(q))\n'
        for extra in ((), ("--no-native",)):
            rc, out = run_src(src, *extra)
            self.assertEqual(rc, 0, out)
            self.assertIn("NoneType", out, f"后端 {extra} 输出不一致：{out}")

    def test_c_stack_keeps_inner_frame(self):
        src = ('def b(x)\n'
               '    return 1 / x\n'
               'def a()\n'
               '    return b(0)\n'
               'a()\n')
        rc, out = run_src(src)
        self.assertEqual(rc, 1, out)
        self.assertIn("调用栈（自顶向下）:", out)
        self.assertIn("-> b（第", out)


class TestAssertMessage(unittest.TestCase):
    """清单 #4 的配套能力：`assert 条件, "说明"` 失败时说明在前、条件回显在后。"""

    def test_message_before_condition(self):
        rc, out = run_src(
            'try\n'
            '    assert 1 + 1 > 5, "两数相加应该大于 5"\n'
            'catch e\n'
            '    print(e)\n', "--no-native")
        self.assertEqual(rc, 0, out)
        self.assertIn("两数相加应该大于 5", out)
        self.assertIn("1 + 1 > 5", out)
        self.assertLess(out.index("两数相加"), out.index("1 + 1 > 5"), out)

    def test_message_on_native(self):
        rc, out = run_src('assert 10 > 100, "阈值配反了"\n')
        self.assertEqual(rc, 1, out)
        self.assertIn("阈值配反了", out)


class TestChainedLValue(unittest.TestCase):
    """清单 #10：`set a.b.c = v` / `set a.b[i] = v` 这类链式左值。"""

    def test_attr_chain(self):
        rc, out = run_src(
            'class Inner\n'
            '    var v = 0\n'
            'class Outer\n'
            '    var inner = 0\n'
            '    def __init__()\n'
            '        set self.inner = new Inner()\n'
            'var o = new Outer()\n'
            'set o.inner.v = 42\n'
            'print(o.inner.v)\n')
        self.assertEqual(rc, 0, out)
        self.assertIn("42", out)

    def test_index_chain(self):
        rc, out = run_src(
            'var b = [[0, 0], [0, 0]]\n'
            'set b[1][0] = 9\n'
            'print(b[1][0])\n')
        self.assertEqual(rc, 0, out)
        self.assertIn("9", out)


class TestDefaultParams(unittest.TestCase):
    """清单 #8：位置参数默认值（解释器语义定义，C 后端支持字面量默认值）。"""

    def test_omit_trailing_args(self):
        rc, out = run_src(
            'def f(a, b = 10)\n'
            '    return a + b\n'
            'print(f(1), f(1, 2))\n', "--no-native")
        self.assertEqual(rc, 0, out)
        self.assertIn("11 3", out)

    def test_default_refs_earlier_param(self):
        rc, out = run_src(
            'def g(a, k = a * 2)\n'
            '    return k\n'
            'print(g(3), g(3, 1))\n', "--no-native")
        self.assertEqual(rc, 0, out)
        self.assertIn("6 1", out)

    def test_method_and_constructor_defaults(self):
        rc, out = run_src(
            'class C\n'
            '    var n = 0\n'
            '    def __init__(base, extra = 5)\n'
            '        set self.n = base + extra\n'
            '    def show(tag = "n")\n'
            '        return tag + to_str(self.n)\n'
            'var c1 = new C(1)\n'
            'var c2 = new C(1, 2)\n'
            'print(c1.n, c2.n, c1.show(), c2.show("x"))\n', "--no-native")
        self.assertEqual(rc, 0, out)
        self.assertIn("6 3 n6 x3", out)

    def test_static_typecheck_allows_omission(self):
        # 类型检查器曾按"实参个数必须等于形参个数"拦掉带默认值的调用
        rc, out = run_src(
            'def f(a, b = 10)\n'
            '    return a + b\n'
            'print(f(1))\n', "--no-native")
        self.assertEqual(rc, 0, out)
        self.assertNotIn("[FAIL] 类型", out)

    def test_static_typecheck_still_rejects_too_few(self):
        rc, out = run_src(
            'def h(a, b)\n'
            '    return a + b\n'
            'print(h(1))\n', "--no-native")
        self.assertEqual(rc, 2, out)
        self.assertIn("需要 2 个参数", out)

    def test_native_literal_default(self):
        rc, out = run_src(
            'def add(a, b = 100)\n'
            '    return a + b\n'
            'var i = 0\n'
            'while i < 3\n'
            '    print(add(i))\n'
            '    set i = i + 1\n')
        self.assertEqual(rc, 0, out)
        self.assertIn("100", out)
        self.assertIn("102", out)

    def test_required_after_default_is_error(self):
        rc, out = run_src(
            'def bad(a = 1, b)\n'
            '    return a + b\n'
            'print(bad(1, 2))\n')
        self.assertEqual(rc, 2, out)
        self.assertIn("没有默认值", out)


class TestRecursionDeepCode(unittest.TestCase):
    """E1011 与 RecursionDeep 共用错误码会让错误码表重复，v5.17.3 拆成 E1016。"""

    def test_code_table_unique(self):
        from impor.diagnostics import ERROR_CODES
        codes = list(ERROR_CODES.values())
        self.assertEqual(len(codes), len(set(codes)))
        self.assertEqual(ERROR_CODES["RecursionDeep"], "E1016")


if __name__ == "__main__":
    unittest.main()