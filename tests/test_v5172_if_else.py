# -*- coding: utf-8 -*-
"""5.17.2-fix 回归：单行 if 块体不许跨行接 else / elif。

背景：5.17.3 为了让「`}` 换行后写 else」合法，把块收尾后的排版记号整段跳过，
副作用是单行块 `if c print(1)` 也接受了下一行的 `else`，被静默绑成 if-else
（rc=0，只打印 1）。规范 §3.3 写的是「单行块的作用域到本行行末为止」，
所以这是静默改变语义，必须拒绝。

四种合法写法必须继续工作，跨行写法必须报 E2002 且给出改法。
"""
import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PY = sys.executable or "python"
IMPOR = os.path.join(ROOT, "Impor.py")


def run(src):
    d = tempfile.mkdtemp(prefix="v5172if_")
    p = os.path.join(d, "t.impor")
    try:
        with io.open(p, "w", encoding="utf-8", newline="\n") as f:
            f.write(src)
        r = subprocess.run([PY, IMPOR, "run", "--no-native", p], capture_output=True,
                           text=True, encoding="utf-8", errors="replace",
                           timeout=120, cwd=ROOT)
        return (r.returncode,
                (r.stdout or "").replace("\r\n", "\n").strip(),
                (r.stderr or "").replace("\r\n", "\n") + (r.stdout or ""))
    finally:
        shutil.rmtree(d, ignore_errors=True)


class TestSingleLineBlockScope(unittest.TestCase):

    def test_cross_line_else_rejected(self):
        rc, out, text = run("var c = true\nif c print(1)\nelse print(2)\n")
        self.assertEqual(rc, 2, text)
        self.assertIn("E2002", text)
        self.assertIn("前面没有配对的 if", text)
        # 文案要给可执行的改法，而不是泛泛的「无法解析的记号」
        self.assertIn("if c print(1) else print(2)", text)
        self.assertIn("if c { print(1) }", text)
        self.assertNotIn("\n1\n", out)

    def test_cross_line_elif_rejected(self):
        rc, out, text = run("var c = 1\nif c == 1 print(\"a\")\nelif c == 2 print(\"b\")\n")
        self.assertEqual(rc, 2, text)
        self.assertIn("E2002", text)

    def test_same_line_else_ok(self):
        rc, out, text = run("var c = false\nif c print(1) else print(2)\n")
        self.assertEqual(rc, 0, text)
        self.assertEqual(out, "2")

    def test_brace_block_else_on_next_line_ok(self):
        rc, out, text = run("var c = false\nif c {\n    print(1)\n}\nelse {\n    print(2)\n}\n")
        self.assertEqual(rc, 0, text)
        self.assertEqual(out, "2")

    def test_indent_block_else_ok(self):
        rc, out, text = run("var c = false\nif c\n    print(1)\nelse\n    print(2)\n")
        self.assertEqual(rc, 0, text)
        self.assertEqual(out, "2")

    def test_brace_else_same_line_ok(self):
        rc, out, text = run("var c = true\nif c {\n    print(1)\n}else{\n    print(2)\n}\n")
        self.assertEqual(rc, 0, text)
        self.assertEqual(out, "1")


if __name__ == "__main__":
    unittest.main()