# -*- coding: utf-8 -*-
"""新增标准库（std.heap / std.bigint / std.hash）的回归测试。

v5.17.0 补：这三个模块是这次新加的，测试只做一件事——把语义钉死，
以后谁改坏了立刻能看见。断言值全部用外部实现（Python / Node）核对过：
  djb2("impor") = 262716910，adler("abc") = 38600999，
  2^100 与 30! 的十进制串与 Python 的 2**100 / math.factorial(30) 一致。
"""
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
LAUNCHER = os.path.join(ROOT, "Impor.py")

PROBE = r"""
import std.heap as heap
import std.bigint as bi
import std.hash as hash

var h = []
heap.push(h, 5)
heap.push(h, 3)
heap.push(h, 8)
heap.push(h, 1)
var order = ""
while not heap.is_empty(h)
    order += str(heap.pop(h)) + " "
print("ORDER=" + order)
print("SORT=" + str(heap.heap_sort([5, 3, 8, 1, 9, 2])))
print("TOPK=" + str(heap.top_k([5, 3, 8, 1, 9, 2], 3)))
print("POW=" + bi.pow("2", 100))
print("FACT=" + bi.fact(30))
print("SQUARE=" + bi.mul("999999999999", "999999999999"))
print("ADD=" + bi.add("18446744073709551616", "18446744073709551616"))
print("SUB=" + bi.sub("100000000000000000000", "1"))
print("CMP=" + str(bi.cmp("123", "124")))
print("DJB2=" + str(hash.djb2("impor")))
print("SDBM=" + str(hash.sdbm("impor")))
print("ADLER=" + str(hash.adler("abc")))
print("BUCKET=" + str(hash.bucket("impor", 97)))
"""

EXPECT = {
    "ORDER": "1 3 5 8 ",
    "SORT": "[1, 2, 3, 5, 8, 9]",
    "TOPK": "[1, 2, 3]",
    "POW": "1267650600228229401496703205376",
    "FACT": "265252859812191058636308480000000",
    "SQUARE": "999999999998000000000001",
    "ADD": "36893488147419103232",
    "SUB": "99999999999999999999",
    "CMP": "-1",
    "DJB2": "262716910",
    "SDBM": "852409344",
    "ADLER": "38600999",
    "BUCKET": "73",
}


class TestNewStdLibs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        fd, cls.path = tempfile.mkstemp(suffix=".impor", prefix="std_newlib_")
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(PROBE)
        r = subprocess.run([sys.executable, LAUNCHER, "run", cls.path],
                           capture_output=True, text=True, encoding="utf-8",
                           errors="replace", timeout=300, cwd=ROOT)
        cls.out = (r.stdout or "") + (r.stderr or "")
        cls.rc = r.returncode

    @classmethod
    def tearDownClass(cls):
        try:
            os.remove(cls.path)
        except OSError:
            pass

    def test_runs(self):
        self.assertEqual(self.rc, 0, "解释器返回非 0：\n" + self.out[-2000:])

    def test_values(self):
        for k, v in EXPECT.items():
            self.assertIn("%s=%s" % (k, v), self.out,
                          "期望 %s=%s，实际输出：\n%s" % (k, v, self.out[-2000:]))


if __name__ == "__main__":
    unittest.main()