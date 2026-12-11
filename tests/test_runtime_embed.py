"""_RUNTIME_C_EMBEDDED 必须与 impor/c_runtime.c 同源。

内嵌副本只在 c_runtime.c 缺失（打包漏文件）时兜底，但它一旦落后，
回退路径编出来的产物就和正常路径语义不同（曾经发生过：内嵌副本没有保守扫栈，
连 cir.py 生成的 rt_gc_stack_init() 都编不过）。这里用测试守住这条线。
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from impor import ctrans


class RuntimeEmbedTest(unittest.TestCase):
    def test_embedded_matches_c_runtime(self):
        pkg = os.path.dirname(os.path.abspath(ctrans.__file__))
        path = os.path.join(pkg, "c_runtime.c")
        self.assertTrue(os.path.isfile(path), "缺少 impor/c_runtime.c")
        with open(path, "r", encoding="utf-8") as f:
            src = f.read()
        self.assertEqual(
            ctrans._RUNTIME_C_EMBEDDED.strip(), src.strip(),
            "内嵌运行时副本已漂移：跑 py -3.11 tools/sync_embed_runtime.py")


if __name__ == "__main__":
    unittest.main(verbosity=2)