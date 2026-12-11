# -*- coding: utf-8 -*-
"""v6.3（内存执行档）回归：`impor run` 的第一档在本进程可执行内存里直接跑。

锁住五件事：
1. 循环型脚本确实走内存档（verbose 里有 [mem] 标记），输出正确；
2. 递归函数被门禁挡住（原生后端没有递归深度诊断，深调用是栈溢出不是报错）；
3. 字符串重复被门禁挡住（原生后端拿到的是指针值）；
4. 整数溢出仍然给 E1012 诊断、退出码非 0；
5. 内存执行跑完后，调用方的 stdout 还能正常写（capture_run 的 fd 恢复）。
"""
import io
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)

LOOP_SRC = (
    'var s = 0\n'
    'for i in range(1000)\n'
    '    set s = s + i\n'
    'print(s)\n'
)

RECUR_SRC = (
    'def fib(n: int) -> int\n'
    '    if n < 2\n'
    '        return n\n'
    '    return fib(n - 1) + fib(n - 2)\n'
    'print(fib(10))\n'
)

STRREP_SRC = 'print("ab" * 3)\n'

OVERFLOW_SRC = (
    'var x = 9223372036854775807\n'
    'set x = x + 1\n'
    'print(x)\n'
)


def _run(src, extra=None):
    d = tempfile.mkdtemp(prefix="impor_v63mem_", dir=os.path.join(ROOT, "tests"))
    sp = os.path.join(d, "case.impor")
    try:
        with io.open(sp, "w", encoding="utf-8", newline="\n") as f:
            f.write(src)
        r = subprocess.run(
            [sys.executable, "-m", "impor", "run", sp] + (extra or []),
            capture_output=True, text=True, timeout=120,
            encoding="utf-8", errors="replace", cwd=ROOT,
            # 5.17.5 起 `--native` 会自动把 IMPOR_RUN_MEM 置 0（"给我产物"语义），
            # 内存档的用例因此不能再传 --native；改用 env 打开 verbose。
            env=dict(os.environ, IMPOR_RUN_NATIVE="1"))
        return r.returncode, r.stdout, r.stderr
    finally:
        shutil.rmtree(d, ignore_errors=True)


class TestMemRun(unittest.TestCase):
    def test_loop_takes_mem_path(self):
        rc, out, err = _run(LOOP_SRC)
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.strip(), "499500")
        self.assertIn("[mem]", err)

    def test_recursion_is_guarded(self):
        rc, out, err = _run(RECUR_SRC)
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.strip(), "55")
        self.assertIn("递归", err)

    def test_str_repeat_takes_mem_path(self):
        rc, out, err = _run(STRREP_SRC)
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.strip(), "ababab")
        self.assertIn("[mem]", err)

    def test_str_repeat_zero_is_empty(self):
        # 曾经被 IR 的 `x * 0 → 0` 化简吃掉，输出整数 0；现在必须走重复、给空串。
        rc, out, err = _run('print("-" * 0)\nprint(len("-" * 0))\n')
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.splitlines(), ["", "0"])

    def test_deep_recursion_reports_diagnostic(self):
        # 库层直调：CLI 层会把带 def 的脚本挡在门外，这里验证原生档自己的栈诊断。
        # 5.17.7 起 ExitProcess 被换成「把返回码带回调用点」的替身，宿主进程不再被
        # 目标里的一次 abort 直接杀掉，所以判据从「子进程退出码」改成「内存执行的
        # 返回码 + stderr 里的诊断」——后者才是这条用例真正要守的东西。
        code = (
            "import sys\n"
            "sys.path.insert(0, r'%s')\n"
            "from impor import native64\n"
            "src = 'def f(n)\\n    if n <= 0\\n        return 0\\n"
            "    return f(n - 1) + 1\\nprint(f(1000000))\\n'\n"
            "r = native64.run_source_in_memory(src, 'deep')\n"
            "print('RC=%%d' %% r.returncode)\n"
        ) % ROOT
        r = subprocess.run([sys.executable, "-c", code], capture_output=True,
                           text=True, timeout=180, encoding="utf-8",
                           errors="replace", cwd=ROOT)
        self.assertIn("RC=1", r.stdout)
        self.assertIn("递归过深", r.stderr)
        self.assertIn("E1011", r.stderr)

    def test_overflow_reports_e1012(self):
        rc, out, err = _run(OVERFLOW_SRC)
        self.assertNotEqual(rc, 0)
        self.assertIn("E1012", err)

    def test_no_mem_flag(self):
        rc, out, err = _run(LOOP_SRC, extra=["--no-mem"])
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.strip(), "499500")
        self.assertNotIn("[mem]", err)

    def test_stdout_alive_after_mem_run(self):
        code = (
            "import sys\n"
            "sys.path.insert(0, r'%s')\n"
            "from impor import native64\n"
            "native64.run_source_in_memory('print(1)\\n', 't')\n"
            "print('AFTER')\n"
        ) % ROOT
        r = subprocess.run([sys.executable, "-c", code], capture_output=True,
                           text=True, timeout=120, encoding="utf-8",
                           errors="replace", cwd=ROOT)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("AFTER", r.stdout)


if __name__ == "__main__":
    unittest.main(verbosity=2)