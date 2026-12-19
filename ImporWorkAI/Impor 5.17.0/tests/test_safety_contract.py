# -*- coding: utf-8 -*-
"""安全契约回归：致命错误必须「五件套齐全、退出码为 1、不许裸崩」。

背景（v5.18）：Impor 的错误码手册（docs/errors.md）承诺每个运行错误都带
位置 / 为什么 / 修复 / 稳定错误码 / 文档锚点五项。但此前数值快路径
（cfast.py 生成的 C）只用 exit(3) 打一行自定义文案，没有错误码、没有位置；
自举后端的 C 产物更是连行号都是 0。这套测试把「承诺」钉死：

  1. 解释器（--int64）与自举原生产物，对同一份源码必须报同一个 E 码；
  2. 两侧都必须给出 位置（第 N 行）、为什么、修复、文档锚点；
  3. 退出码必须是 1，不能是 Windows 访问越界（0xC0000005）或 SIGFPE 之类的裸崩。

只要有人以后又把某条错误改成 exit(3) 或去掉行号，这里立刻变红。
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
IMPOR_PY = os.path.join(ROOT, "Impor.py")
IMPORC = os.path.join(ROOT, "impor", "imporc.exe")

# (用例名, 源码, 期望错误码, 期望行号)
CASES = [
    ("list_oob", "var a = [1, 2, 3]\nprint(a[5])\n", "E1003", 2),
    ("neg_oob", "var a = [1, 2, 3]\nprint(a[-9])\n", "E1003", 2),
    ("str_oob", 'var s = "abc"\nprint(s[10])\n', "E1003", 2),
    ("div_zero", "var z = 0\nprint(10 / z)\n", "E1001", 2),
    ("mod_zero", "var z = 0\nprint(10 % z)\n", "E1001", 2),
    ("ovf_add", "var m = 9223372036854775807\nprint(m + 1)\n", "E1012", 2),
    ("ovf_mul", "var m = 9223372036854775807\nprint(m * 2)\n", "E1012", 2),
    ("range_step", "for i in range(0, 3, 0)\n    print(i)\n", "E1005", 1),
]

CRASH_CODES = {3221225477, -1073741819, 3221225620, -1073741676}  # AV / SIGFPE


def has_five_parts(text, code, line):
    """位置 + 为什么 + 修复 + 错误码 + 文档锚点，五项缺一不可。"""
    need = [
        ("第%d行" % line, "位置"),
        ("为什么", "为什么"),
        ("修复", "修复"),
        ("[%s]" % code, "错误码"),
        ("docs/errors.md#%s" % code, "文档锚点"),
    ]
    missing = [name for token, name in need if token not in text]
    return missing


class SafetyContract(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.work = tempfile.mkdtemp(prefix="safety_")
        if not os.path.exists(IMPORC):
            raise unittest.SkipTest("没有 impor/imporc.exe，跳过原生侧")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work, ignore_errors=True)

    def _write(self, name, src):
        p = os.path.join(self.work, name + ".impor")
        with open(p, "wb") as f:
            f.write(src.encode("utf-8"))
        return p

    def _run_interp(self, path):
        p = subprocess.run([sys.executable, IMPOR_PY, "run", "--int64", path],
                           cwd=ROOT, capture_output=True, timeout=120)
        return p.returncode, (p.stdout + p.stderr).decode("utf-8", "replace")

    def _run_native(self, path, name):
        exe = os.path.join(self.work, name + ".exe")
        b = subprocess.run([IMPORC, "build", path, "-o", exe],
                           cwd=self.work, capture_output=True, timeout=180)
        if not os.path.exists(exe):
            return None, "", (b.stdout + b.stderr).decode("utf-8", "replace")
        p = subprocess.run([exe], cwd=self.work, capture_output=True, timeout=120)
        return p.returncode, (p.stdout + p.stderr).decode("utf-8", "replace"), ""

    def test_interpreter_contract(self):
        for name, src, code, line in CASES:
            with self.subTest(case=name):
                path = self._write("i_" + name, src)
                rc, out = self._run_interp(path)
                self.assertNotIn(rc, CRASH_CODES, "解释器裸崩：%s" % out[:200])
                self.assertEqual(rc, 1, "退出码应为 1：%s" % out[:300])
                missing = has_five_parts(out, code, line)
                self.assertEqual(missing, [], "缺项 %s：%s" % (missing, out[:300]))

    def test_native_contract(self):
        for name, src, code, line in CASES:
            with self.subTest(case=name):
                path = self._write("n_" + name, src)
                rc, out, berr = self._run_native(path, "n_" + name)
                if rc is None:
                    # 自举编译器是子集实现：不支持该语法时跳过，不算安全缺陷
                    self.assertIn("编译失败", berr + out, berr[:200])
                    continue
                self.assertNotIn(rc, CRASH_CODES, "原生产物裸崩：%s" % out[:200])
                self.assertEqual(rc, 1, "退出码应为 1：%s" % out[:300])
                missing = has_five_parts(out, code, line)
                self.assertEqual(missing, [], "缺项 %s：%s" % (missing, out[:300]))

    def test_same_code_both_backends(self):
        """两侧报同一个 E 码：不允许「解释器 E1003、原生 E1099」这种漂移。"""
        for name, src, code, line in CASES:
            with self.subTest(case=name):
                path = self._write("s_" + name, src)
                _, iout = self._run_interp(path)
                rc, nout, _ = self._run_native(path, "s_" + name)
                if rc is None:
                    continue
                ic = re.findall(r"\[(E\d{4})\]", iout)
                nc = re.findall(r"\[(E\d{4})\]", nout)
                self.assertEqual(ic[:1], [code], "解释器错误码不符：%s" % iout[:200])
                self.assertEqual(nc[:1], [code], "原生错误码不符：%s" % nout[:200])

    def test_no_c_error_leak(self):
        """v5.19：原生产物/编译失败都不许把 C 世界的报错漏给用户。

        `import math` 这类 CPython 模块，原生后端永远不支持。旧行为是生成
        `g_import;` 然后吐一串 tcc 的 undeclared；现在必须在 Impor 的语境内
        说清楚（E2001 五件套），输出里不能出现 out2.c / undeclared / implicit
        declaration 这类实现细节。
        """
        src = "import math\nprint(math.pi)\n"
        path = self._write("leak", src)
        rc, out, berr = self._run_native(path, "leak")
        blob = out + berr
        self.assertNotIn("out2.c", blob, "不该暴露生成的 C 文件名：%s" % blob[:300])
        self.assertNotIn("undeclared", blob, "不该暴露 C 的 undeclared：%s" % blob[:300])
        self.assertNotIn("implicit declaration", blob, "不该暴露 C 的隐式声明：%s" % blob[:300])
        self.assertIn("E2001", blob, "应给出 Impor 侧的导入错误码：%s" % blob[:300])
        self.assertIn("为什么", blob, "五件套缺「为什么」：%s" % blob[:300])
        self.assertIn("修复", blob, "五件套缺「修复」：%s" % blob[:300])
        self.assertEqual(rc, None)

    def test_assert_has_position(self):
        """assert 是语句：失败必须带行号与 E1007，而不是 C 侧的空指针。"""
        src = 'var x = 1\nassert x == 2, "示范失败"\n'
        path = self._write("as_rt", src)
        rc, out, berr = self._run_native(path, "as_rt")
        if rc is None:
            self.assertIn("编译失败", out + berr)
            return
        self.assertEqual(rc, 1)
        self.assertIn("E1007", out, out[:300])
        self.assertIn("第2行", out, "assert 失败要指回第 2 行：%s" % out[:300])
        self.assertIn("示范失败", out, "自定义说明要原样带出：%s" % out[:300])


if __name__ == "__main__":
    unittest.main()