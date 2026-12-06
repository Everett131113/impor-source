# -*- coding: utf-8 -*-
"""Ink 实测契约：把 Ink 编译器踩出来的 9 条宿主行为钉成回归用例。

来源：C:\\Users\\41482\\Desktop\\Ink\\README.md
      「实测出来的 Impor 脾气（写 Ink 时踩到的）」一节，共 9 条。
基线：Impor 5.17.2（本目录 VERSION 文件），2026-12-05 逐条实跑复现。

写法与 test_semantic_honesty.py 一致：走真实 CLI 子进程，断言用户实际看到的
退出码和文案，而不是只测 parser 内部。

两类标记，每个测试类顶部标明：
  [FIXED] 已在标记的版本上修复。正常断言正确行为，防止回退。
  [SPEC]  设计规格而非缺陷。断言现行行为，防止被"顺手修"成另一种。

2026-12-05 当天坑 1、坑 2 已修（5.17.3），原来的 [OPEN] 分类清空。
以后再遇到"断言写正确行为但暂时做不到"的用例，仍沿用 [OPEN] +
@unittest.expectedFailure：修好后它会报 unexpectedSuccess，提醒你删装饰器。

关于第 4 条（默认参数）：现在明确报 E2007 拒绝。这本身是正确设计——
语义诚实，不假装支持。所以用例锁的是"必须报错、不许静默忽略"，
而不是"必须支持"。将来真做了默认参数，本用例的断言要一起改。

跑法：
    py -3.11 run_tests.py                                        # 会被 discover 收进来
    py -3.11 -m unittest discover -s tests -p "test_ink_regressions.py" -v
"""
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IMPOR_PY = os.path.join(ROOT, "Impor.py")


def _run_source(source, native=False, timeout=90):
    """在临时目录落一个 .impor，走真实 CLI 跑一遍，返回 (rc, stdout+stderr)。"""
    env = dict(os.environ)
    env["IMPOR_RUN_NATIVE"] = "1" if native else "0"
    cmd = [sys.executable, IMPOR_PY, "run"]
    if native:
        cmd.append("--native")
    with tempfile.TemporaryDirectory() as td:
        path = os.path.join(td, "probe.impor")
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write(source)
        cmd.append(path)
        proc = subprocess.run(
            cmd,
            cwd=ROOT,
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=timeout,
        )
        return proc.returncode, proc.stdout


def _lines(out):
    """把输出切成去空白的非空行，便于逐行断言。"""
    return [ln.strip() for ln in out.splitlines() if ln.strip()]


class TestPit01BraceBlockThenNewline(unittest.TestCase):
    """[FIXED 5.17.3] 坑 1：花括号块的 `}` 之后换行写 else / elif，报 E2002。

    Ink 原文只记了"块写成一行时"下一行接 else/elif 失败。实测边界更宽：
    只要 `}` 与 else/elif 之间换行就失败，块写成多行也一样。一直不受影响的
    有两种写法：`} else {` 写在同一行；缩进式（无花括号）语法。

    5.17.3 修法：parser 的 if 分支改用 _peek_continuation() —— 先临时跳过排版
    记号（NEWLINE/INDENT/DEDENT）探测 elif/else，不命中就恢复游标。不能照抄
    try 的无条件 _skip_fill()，那会把块结束的换行一起吃掉，让后面紧跟的独立
    语句和 if 粘连。
    """

    def test_else_on_next_line_should_run(self):
        src = r"""var c = true
if c {
    print("in")
}
else {
    print("out")
}
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, "else 换行写应当正常执行，当前 rc=%d\n%s" % (rc, out))
        self.assertEqual(_lines(out), ["in"])

    def test_elif_on_next_line_should_run(self):
        src = r"""var n = 2
if n == 1 {
    print("a")
}
elif n == 2 {
    print("b")
}
else {
    print("c")
}
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, "elif 换行写应当正常执行，当前 rc=%d\n%s" % (rc, out))
        self.assertEqual(_lines(out), ["b"])

    def test_block_then_standalone_statement_is_not_glued(self):
        """修 else 换行的同时必须保住语句分隔：块后的独立语句不能被粘进 if。"""
        src = r"""var c = false
if c {
    print("in")
}
print("after")
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["after"], "块后的独立语句必须照常执行，顺序不能乱")

    def test_multiline_block_then_newline_else(self):
        """多行块（块内多条语句）后换行写 else，也不能丢。"""
        src = r"""var n = 7
if n % 2 == 0 {
    var k = n
    print("even")
}
else {
    var k = n * 2
    print("odd")
}
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["odd"])

    # ---- 以下是"现行可用写法"的守卫：现在就该绿，修 bug 时不许搞坏 ----

    def test_guard_brace_else_same_line(self):
        """`} else {` 同行是可用的，这条守住它。"""
        src = r"""var c = true
if c {
    print("in")
} else {
    print("out")
}
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["in"])

    def test_guard_indent_style_else_on_next_line(self):
        """缩进式语法换行写 else 是可用的，这条守住它。"""
        src = r"""var c = true
if c
    print("in")
else
    print("out")
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["in"])

    def test_guard_brace_all_one_line(self):
        """整条 if 压成一行是可用的，这条守住它。"""
        src = r"""var c = true
if c { print("in") } else { print("out") }
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["in"])


class TestPit02MultipleCatch(unittest.TestCase):
    """[FIXED 5.17.3] 坑 2：一个 try 只认一个 catch，第二个 catch 报 E2002。

    实测（5.17.2）：缩进式与花括号式一样，都只支持一个 catch。Ink 的 README
    提到教程第 8.2 节写了两 catch 的例子，当时两种写法都跑不通。

    5.17.3 修法：parser 抽出 _parse_catch_head()，try 分支用 while 把全部
    catch 收集到 node.handlers；interpreter 按书写顺序匹配第一个类型相符的，
    `catch e {}`（et 为 None）是通配兜底，全都不符就继续向上抛。

    注意 err_type / err_var / catch_body 三个老字段仍等于**第一个** catch，
    C 后端 / IR / NATIVE / transpiler 只读它们，行为与 5.17.2 一致。
    """

    def test_first_matching_catch_wins(self):
        src = r"""try {
    var a = [1]
    print(a[99])
} catch IndexError e1 {
    print("c1")
} catch e2 {
    print("c2")
}
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["c1"], "应当由 IndexError 那个 catch 接管")

    def test_unmatched_falls_through_to_wildcard(self):
        src = r"""try {
    print(1 / 0)
} catch IndexError e1 {
    print("c1")
} catch e2 {
    print("c2")
}
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["c2"], "ZeroDivisionError 不匹配 IndexError，应落到通配 catch")

    def test_no_match_propagates_to_outer(self):
        """内层两个 catch 都不匹配时，必须继续抛给外层，不能被内层吞掉。"""
        src = r"""try {
    try {
        print(1 / 0)
    } catch IndexError e1 {
        print("inner")
    } catch TypeError e2 {
        print("inner2")
    }
} catch e3 {
    print("outer")
}
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["outer"])

    def test_multiple_catch_with_finally_and_return(self):
        """多 catch 与 finally、return 混用：catch 里 return 仍然要过 finally。"""
        src = r"""def f() {
    try {
        var a = [1]
        print(a[9])
    } catch IndexError e {
        print("caught")
        return 1
    } catch e2 {
        print("never")
    } finally {
        print("finally")
    }
}
print(f())
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["caught", "finally", "1"])

    def test_two_catches_indent_style(self):
        """缩进式同样支持多个 catch。"""
        src = r"""try
    var a = [1]
    print(a[99])
catch IndexError e1
    print("c1")
catch e2
    print("c2")
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["c1"])

    # ---- 守卫：单 catch 的各种写法都得继续能用 ----

    def test_guard_single_catch_brace_same_line(self):
        src = r"""try {
    print(1 / 0)
} catch e {
    print("caught")
}
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["caught"])

    def test_guard_single_catch_after_newline(self):
        """单 catch 换行写是能用的（这点和 if/else 不同，别一起改坏）。"""
        src = r"""try {
    print(1 / 0)
}
catch e {
    print("caught")
}
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["caught"])

    def test_guard_single_catch_indent(self):
        src = r"""try
    print(1 / 0)
catch e
    print("caught")
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["caught"])


class TestPit03LiteralSubscript(unittest.TestCase):
    """[FIXED] 坑 3：字面量 / 括号表达式后面直接加下标，被拆成两条语句。

    Ink 当时的记录是"结果不对也不报错"，最危险的那种静默错误。
    5.17.2 上实测全部正确：列表、元组括号、映射、字符串，赋值位置和
    表达式位置都对。这条用例从此守着它别再退回去。
    """

    def test_literal_subscript_everywhere(self):
        src = r"""print([1, 2, 3][0])
print(("abc")[1])
var z = [1, 2, 3][0]
print(z)
print([1, 2, 3][0] + 1)
print([10, 20][1] * 2)
print({"a": 1}["a"])
print("abcdef"[2])
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["1", "b", "1", "2", "40", "1", "c"])

    def test_adjacent_literal_subscripts_do_not_merge(self):
        """两个相邻的下标表达式必须各自成句，不能被并成一条。"""
        src = r"""print([1, 2][0])
print([3, 4][1])
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["1", "4"])


class TestPit04DefaultParameterRejected(unittest.TestCase):
    """[SPEC] 坑 4：`def f(a, b = 2)` 报 E2007。

    这不是"缺陷用例"而是"底线用例"：不支持可以，假装支持不行。
    断言的是——必须明确拒绝、给出可检索的错误码、指出位置。
    将来真实现了默认参数，把这几个断言改成"应该算出 3"。
    """

    def test_default_parameter_is_rejected_loudly(self):
        src = r"""def f(a, b = 2) {
    return a + b
}
print(f(1))
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 2, "默认参数应 exit 2（明确拒绝），当前 rc=%d\n%s" % (rc, out))
        self.assertIn("默认参数尚未实现", out)
        self.assertIn("E2007", out)
        self.assertIn("docs/errors.md#E2007", out)

    def test_rejection_points_at_the_right_line(self):
        """错误位置必须指向第 1 行的参数表，不能含糊报个全局错。"""
        src = r"""def f(a, b = 2) {
    return a + b
}
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 2, out)
        self.assertIn("第1行", out)


class TestPit05InheritedClassField(unittest.TestCase):
    """[FIXED] 坑 5：子类实例读不到父类的类字段，只有方法能继承。

    Ink 当时的绕法是"字段一律在 __init__ 里赋值"。5.17.2 上实测已经修好：
    子类实例既能通过方法读到父类类字段，也能直接读属性。

    顺带锁住一个更容易出错的语义：类字段必须是**每个实例一份**。
    两个实例各自 push 一次，互不影响；如果实现退化成类级共享，
    下面第二个用例会立刻变红。
    """

    def test_subclass_reads_parent_class_field(self):
        src = r"""class A
    var x = 7
    def get()
        return self.x

class B(A)
    def __init__()
        var y = 1

var b = new B()
print(b.get())
print(b.x)
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["7", "7"])

    def test_class_field_is_per_instance(self):
        src = r"""class A
    var x = 7
    def bump()
        set self.x = self.x + 1

class B(A)
    def __init__()
        var y = 1

var b1 = new B()
var b2 = new B()
b1.bump()
print(b1.x)
print(b2.x)
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(
            _lines(out), ["8", "7"],
            "类字段被实例共享了：b2.x 应仍为 7\n%s" % out,
        )


class TestPit06ArgumentEvaluationOrder(unittest.TestCase):
    """[FIXED] 坑 6：print 的实参从右往左求值。

    5.17.2 上实测是从左到右，符合绝大多数语言的直觉。锁住它。
    """

    def test_print_args_left_to_right(self):
        src = r"""def f(n) {
    print(n)
    return n
}
print(f(1), f(2), f(3))
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["1", "2", "3", "1 2 3"])

    def test_binary_operands_left_to_right(self):
        """二元运算符两侧的副作用顺序同样要从左到右。"""
        src = r"""def f(n) {
    print(n)
    return n
}
print(f(1) + f(2))
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["1", "2", "3"])


class TestPit07StdCollectionsImport(unittest.TestCase):
    """[FIXED] 坑 7：便携版里 `import std.collections` 报 E1015。

    5.17.2 上实测可以正常导入。锁住它，防止打包时又把 std 漏掉。
    """

    def test_import_std_collections(self):
        src = r"""import std.collections
print("ok")
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, "std.collections 应可导入，当前 rc=%d\n%s" % (rc, out))
        self.assertIn("ok", out)
        self.assertNotIn("E1015", out)


class TestPit08NativeExitKeepsOutput(unittest.TestCase):
    """[FIXED] 坑 8：走 native 后端时，脚本以 exit(0) 收尾会吞掉之前的 print。

    这条必须在 native 后端上跑才有意义，所以本类固定 native=True。
    不预判 gcc 在不在 PATH 里（Impor 可能用自带的工具链），而是真跑一次：
    只有当输出里出现编译器找不到 / native 不可用时才跳过。
    """

    def test_exit_after_print_keeps_output(self):
        src = r"""print("before")
exit(0)
"""
        rc, out = _run_source(src, native=True)
        if rc != 0 and ("gcc" in out or "native" in out.lower()):
            self.skipTest("native 后端在本机不可用：%s" % _lines(out)[:1])
        self.assertEqual(rc, 0, out)
        self.assertIn("before", out, "exit(0) 之前的输出被吞了：\n%s" % out)

    def test_exit_after_print_interpreter_baseline(self):
        """解释器后端的同一条基线，作为 native 对照。"""
        src = r"""print("before")
exit(0)
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertIn("before", out)


class TestPit09BothQuoteStylesInterpolate(unittest.TestCase):
    """[SPEC] 坑 9：单引号和双引号字符串都做 {expr} 插值。

    这是设计规格，不是缺陷——但必须在文档里写死，否则下一个人会以为
    单引号是"字面量字符串"从而写出错的程序。用例锁三件事：
      1. 两种引号都插值；
      2. `\\{` `\\}` 是字面花括号的逃生写法，两种引号都认；
      3. 单引号里可以直接写双引号，不需要转义。
    """

    def test_both_quote_styles_interpolate(self):
        src = r"""var n = 5
print('value {n}')
print("value {n}")
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["value 5", "value 5"])

    def test_escaped_braces_are_literal(self):
        src = r"""var n = 5
print('a \{n\} b')
print("a \{n\} b")
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ["a {n} b", "a {n} b"])

    def test_single_quotes_hold_double_quotes(self):
        src = r"""print('say "hi"')
"""
        rc, out = _run_source(src)
        self.assertEqual(rc, 0, out)
        self.assertEqual(_lines(out), ['say "hi"'])


if __name__ == "__main__":
    unittest.main(verbosity=2)