# -*- coding: utf-8 -*-
"""v7.4：类型标注参与运行语义。

口径（解释器 Env.coerce 与 ctrans 生成代码一致）：
- `var a: float = 1` 得 1.0；`set a = 3` 之后仍是 3.0；
- `var y: int = 2.9` 报 TypeError，不静默截断；
- 没有标注的 `var e = 1` 行为完全不变；
- 内存执行档不识别标注，遇标注必须让路，保证与解释器同一个答案。
"""
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

SRC = (
    "var a: float = 1\n"
    "print(a)\n"
    "print(a / 2)\n"
    "set a = 3\n"
    "print(a)\n"
    "var e = 1\n"
    "print(e)\n"
)


def _run(text, *flags):
    fd, path = tempfile.mkstemp(suffix=".impor", dir=ROOT)
    os.close(fd)
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)
    # 不传 `--native`：5.17.5 起它会顺手关掉内存档；用 env 打开 verbose 即可。
    env = dict(os.environ, IMPOR_RUN_NATIVE="1")
    try:
        r = subprocess.run(
            [sys.executable, "-m", "impor", "run", path, *flags],
            capture_output=True, text=True, encoding="utf-8", errors="replace",
            cwd=ROOT, timeout=300, env=env)
        return r.returncode, r.stdout, r.stderr
    finally:
        try:
            os.unlink(path)
        except OSError:
            pass


class TestAnnotations(unittest.TestCase):
    def test_float_ann_promotes_int(self):
        rc, out, err = _run(SRC, "--no-native")
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.splitlines(), ["1.0", "0.5", "3.0", "1"])

    def test_float_ann_survives_set(self):
        # 关键回归点：`set a = 3` 不能把 float 变成 int。
        rc, out, err = _run(SRC, "--no-native")
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.splitlines()[2], "3.0")

    def test_unannotated_unchanged(self):
        rc, out, err = _run("var e = 1\nprint(e)\nprint(e / 2)\n", "--no-native")
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.splitlines(), ["1", "0.5"])

    def test_int_ann_rejects_fraction(self):
        rc, out, err = _run("var y: int = 2.9\nprint(y)\n", "--no-native")
        self.assertNotEqual(rc, 0)
        self.assertIn("int", err)
        self.assertIn("2.9", err)

    def test_str_ann_rejected_statically(self):
        rc, out, err = _run('var s: str = 1\nprint(s)\n', "--no-native")
        self.assertNotEqual(rc, 0)
        self.assertIn("str", err)
        self.assertNotIn("1.0", out)

    def test_mem_guard_gives_way_to_annotations(self):
        # 内存档不认标注，必须明确让路，且最终输出与解释器一致。
        # 这里不传 --native（它会关掉内存档），靠 env 打开 verbose。
        rc, out, err = _run(SRC)
        self.assertEqual(rc, 0, err)
        self.assertIn("跳过内存执行", err)
        self.assertEqual(out.splitlines(), ["1.0", "0.5", "3.0", "1"])

    def test_ctrans_emits_float_constructor(self):
        code = (
            "import sys\n"
            "sys.path.insert(0, r'%s')\n"
            "from impor.interpreter import parse_source\n"
            "from impor import ctrans\n"
            "src = 'var a: float = 1\\nprint(a)\\nset a = 3\\n'\n"
            "c = ctrans.c_transpile(parse_source(src, filename='x.impor'))\n"
            "c = c[0] if isinstance(c, tuple) else c\n"
            "hits = [l for l in c.splitlines() if 'v_float(rt_num' in l]\n"
            "print(len(hits))\n"
        ) % ROOT
        r = subprocess.run([sys.executable, "-c", code], capture_output=True,
                           text=True, encoding="utf-8", errors="replace",
                           cwd=ROOT, timeout=300)
        self.assertEqual(r.returncode, 0, r.stderr)
        # 声明与 set 各一处
        self.assertGreaterEqual(int(r.stdout.strip()), 2)


if __name__ == "__main__":
    unittest.main()