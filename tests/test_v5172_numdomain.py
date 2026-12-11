# -*- coding: utf-8 -*-
"""5.17.2-fix 回归：浮点文件里的大整数字面量、取模恒等式、错误文案真名。

锁定三件事（对应 docs/spec-5.17.md §8.2 / §8.5 / §8.9）：

1. 文件里有没有浮点字面量，**不能**影响一个整数字面量的值。
   以前 `impor run` 的原生快路径只要见到浮点字面量就把整脚本提升到 double 域，
   9223372036854775807 被舍入后 (long long) 回转成 LLONG_MIN（静默错答案）。
2. `%` 与 `div` 满足恒等式、符号随除数；测的时候必须加括号，
   否则测到的是 `-(7 % 3)` 这个一元负号优先级陷阱。
3. 错误文案里推荐的内建必须真的存在（`num()` / `float()` 不存在）。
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

# 浮点字面量 + int64 上界：任何一条路径都不许把它变成别的数
FLOAT_BIG_SRC = "print(1e3)\nprint(9223372036854775807)\n"
# 2^53 以内但 double 表示不了的整数：double 域里会被舍入成 …680
FLOAT_ODD_SRC = "var y = 1e3\nprint(123456789012345678)\n"
# 含浮点时的 int64 加法越界：必须报 E1012，不许回绕
FLOAT_OVF_SRC = "var y = 1e3\nprint(9223372036854775807 + 1)\n"
# 取模恒等式（全部加括号，避开一元负号优先级）
MOD_SRC = ("print((0-7) % 3)\n"
           "print(7 % (0-3))\n"
           "print((0-7) % (0-3))\n"
           "print((0-7) == div(0-7, 2) * 2 + (0-7) % 2)\n")
MOD_EXPECT = ["2", "-2", "-1", "True"]


def _write(text):
    d = tempfile.mkdtemp(prefix="v5172_")
    p = os.path.join(d, "t.impor")
    with io.open(p, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    return d, p


def run(src, extra=None):
    d, p = _write(src)
    try:
        cmd = [PY, IMPOR, "run"] + list(extra or []) + [p]
        r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8",
                           errors="replace", timeout=180, cwd=ROOT)
        return (r.returncode,
                (r.stdout or "").replace("\r\n", "\n"),
                (r.stderr or "").replace("\r\n", "\n"))
    finally:
        shutil.rmtree(d, ignore_errors=True)


class TestFloatDoesNotCorruptInt(unittest.TestCase):
    """§8.2：字面量的值不许被文件里别的字面量影响。"""

    def _lines(self, src, extra=None):
        rc, out, err = run(src, extra)
        self.assertEqual(rc, 0, err)
        return out.strip().splitlines()

    def test_default_native(self):
        self.assertEqual(self._lines(FLOAT_BIG_SRC), ["1000.0", "9223372036854775807"])

    def test_no_native(self):
        self.assertEqual(self._lines(FLOAT_BIG_SRC, ["--no-native"]),
                         ["1000.0", "9223372036854775807"])

    def test_big_mode(self):
        self.assertEqual(self._lines(FLOAT_BIG_SRC, ["--big"]),
                         ["1000.0", "9223372036854775807"])

    def test_odd_int_not_rounded(self):
        # double 域能把 …678 舍成 …680；这正是 5.17.2-fix 之前的表现
        self.assertEqual(self._lines(FLOAT_ODD_SRC), ["123456789012345678"])

    def test_overflow_still_reported(self):
        rc, out, err = run(FLOAT_OVF_SRC)
        self.assertEqual(rc, 1)
        self.assertIn("E1012", out + err)
        self.assertNotIn("-9223372036854775807", out)


class TestModPairsWithDiv(unittest.TestCase):
    """§8.5：`%` 与 `div` 配对（floor），测试必须带括号。"""

    def test_interpreter(self):
        rc, out, err = run(MOD_SRC, ["--no-native"])
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.strip().splitlines(), MOD_EXPECT)

    def test_default_native_matches(self):
        rc, out, err = run(MOD_SRC)
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.strip().splitlines(), MOD_EXPECT)


class TestDiagnosticsRecommendRealBuiltins(unittest.TestCase):
    """§8.9：文案里提到的转换函数必须存在。"""

    def test_e1002_fix_text(self):
        from impor.diagnostics import explain, ERROR_TITLES
        # TypeError 的"修复"文案：不许推荐不存在的 num() / float()
        why, fix = explain("TypeError", '不能将字符串与数字相加')
        self.assertNotIn("num()", fix.replace("to_num()", ""))
        self.assertNotIn("float()", fix)
        self.assertIn("to_num()", fix)
        # E1005 的最小示例必须真能复现该错误码
        example = ERROR_TITLES["E1005"][2]
        self.assertIn("chr(", example)
        self.assertNotIn("num(", example)
        rc, out, err = run(example + "\n", ["--no-native"])
        self.assertEqual(rc, 1)
        self.assertIn("E1005", out + err)

    def test_num_is_undefined_and_to_num_works(self):
        rc, out, err = run('print(num("1"))\n', ["--no-native"])
        self.assertEqual(rc, 1)
        self.assertIn("E1008", out + err)
        rc, out, err = run('print(to_num("3.5"))\n', ["--no-native"])
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.strip(), "3.5")


class TestRunFlagsAfterFile(unittest.TestCase):
    """`impor run 脚本.impor --big` 里的开关必须生效（以前被当脚本参数静默丢弃）。

    脚本参数与 impor 开关同名时用 `--` 分隔。
    """

    def test_big_after_filename_takes_effect(self):
        src = "print(9223372036854775807 + 1)\n"
        # 默认 int64：越界报 E1012
        rc, out, err = run(src)
        self.assertEqual(rc, 1)
        self.assertIn("E1012", out + err)
        # `--big` 写在**文件名之后**也必须生效：能打出 …808 才算数
        d, p = _write(src)
        try:
            r = subprocess.run([PY, IMPOR, "run", p, "--big"], capture_output=True,
                               text=True, encoding="utf-8", errors="replace",
                               timeout=180, cwd=ROOT)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual((r.stdout or "").strip(), "9223372036854775808")
        finally:
            shutil.rmtree(d, ignore_errors=True)

    def test_double_dash_passes_flags_to_script(self):
        d, p = _write("print(args())\n")
        try:
            r = subprocess.run([PY, IMPOR, "run", "--no-native", p, "--", "--big", "x"],
                               capture_output=True, text=True, encoding="utf-8",
                               errors="replace", timeout=180, cwd=ROOT)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual((r.stdout or "").strip(), "['--big', 'x']")
        finally:
            shutil.rmtree(d, ignore_errors=True)

    def test_plain_args_still_reach_script(self):
        d, p = _write("print(args())\n")
        try:
            r = subprocess.run([PY, IMPOR, "run", "--no-native", p, "a", "b"],
                               capture_output=True, text=True, encoding="utf-8",
                               errors="replace", timeout=180, cwd=ROOT)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual((r.stdout or "").strip(), "['a', 'b']")
        finally:
            shutil.rmtree(d, ignore_errors=True)


if __name__ == "__main__":
    unittest.main()