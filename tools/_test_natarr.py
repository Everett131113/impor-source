"""5.17.9 原生编译的数组支持：正确性 + 速度。

原生代码是异步编的（gcc 约 2.4 s），所以同一段程序跑三遍：第一遍后台开编，
等一会儿再跑第二/三遍就命中原生。每遍都和树遍历的结果逐字比对，
越界文案与行号列号也必须一致。
"""
import os
import sys
import time

root = r"C:\Users\41482\Desktop\总Impor文件\关于Impor\Impor 5.17.0"
sys.path.insert(0, root)
os.chdir(root)
from impor import interpreter as I

CASES = [
    ("递增写回", 'var a = [0, 0, 0]\nvar i = 0\nwhile i < 1000 { a[0] = a[0] + 1\n a[1] = a[1] + 2\n i = i + 1 }\nprint(a[0], a[1])\n'),
    ("按下标累加", 'var a = [1, 2, 3, 4, 5]\nvar s = 0\nvar i = 0\nwhile i < 5 { s = s + a[i]\n i = i + 1 }\nprint(s)\n'),
    ("负下标回绕", 'var a = [10, 20, 30]\nvar i = 0\nvar s = 0\nwhile i < 3 { s = s + a[-1]\n i = i + 1 }\nprint(s)\n'),
    ("写越界", 'var a = [1, 2]\nvar i = 0\nwhile i < 10 { a[i] = i\n i = i + 1 }\n'),
    ("读越界", 'var a = [1, 2]\nvar i = 0\nvar s = 0\nwhile i < 10 { s = s + a[5]\n i = i + 1 }\nprint(s)\n'),
    ("数组加溢出", 'var a = [9223372036854775807]\nvar i = 0\nwhile i < 3 { a[0] = a[0] + 1\n i = i + 1 }\n'),
    ("for 嵌数组", 'var a = [0, 0]\nfor i in range(100) { a[0] = a[0] + i }\nprint(a[0])\n'),
]


def run(code, fast=True, seed=0):
    ast = I.parse_source(I.strip_header(code), filename="c.impor")
    out = []
    it = I.Interpreter(log_cb=lambda s="", **k: out.append(str(s)), argv=[],
                        filename="c.impor", fast_mode=True, int64_mode=True)
    if not fast:
        it._fast_while = lambda n: None
        it._fast_for = lambda n: None
        it._fast_def = lambda f: None
        it._vm_try = lambda n: False
        it._vm_try_for = lambda n: False
    err = None
    try:
        it.run(ast)
    except I.ImporException as e:
        err = "%s|%s|%s|%s" % (e.name, e.msg, e.lineno, e.col)
    except Exception as e:
        err = "PYTHON:%s:%s" % (type(e).__name__, e)
    return out, err


print("等原生编译（后台 gcc）……")
first = {}
for name, code in CASES:
    first[name] = run(code)
time.sleep(6)

bad = 0
for name, code in CASES:
    got = run(code)
    slow = run(code, fast=False)
    again = run(code)
    ok = (got == first[name] == again == slow)
    if not ok:
        bad += 1
        print("!! %s\n   原生/虚拟机: %s\n   树遍历    : %s" % (name, got, slow))
    else:
        print("ok %-10s out=%s err=%s" % (name, got[0][:30], got[1]))

print("数组原生差异数: %d / %d" % (bad, len(CASES)))

# ---- 速度：数组循环 20 万圈，原生 vs 虚拟机 ----
BENCH = ('var a = [0, 0, 0]\nvar i = 0\n'
         'while i < 200000 { a[0] = a[0] + 1\n a[1] = a[1] + i\n i = i + 1 }\n'
         'print(a[0], a[1])\n')


def bench(fastnat_on):
    old = os.environ.get("IMPOR_NO_FASTNAT")
    if fastnat_on:
        os.environ.pop("IMPOR_NO_FASTNAT", None)
    else:
        os.environ["IMPOR_NO_FASTNAT"] = "1"
    best = None
    for _ in range(3):
        t = time.perf_counter()
        run(BENCH)
        d = time.perf_counter() - t
        if best is None or d < best:
            best = d
        time.sleep(0.05)
    if old is None:
        os.environ.pop("IMPOR_NO_FASTNAT", None)
    else:
        os.environ["IMPOR_NO_FASTNAT"] = old
    return best * 1e3


vm = bench(False)
# 先跑一遍把这段形状送去后台编译，等它落地再量——否则三次都在等编译，量到的是虚拟机
os.environ.pop("IMPOR_NO_FASTNAT", None)
run(BENCH)
time.sleep(10)
nat = bench(True)
print("数组循环 20 万圈：虚拟机 %.2f ms → 原生 %.2f ms（%.1f×）" % (vm, nat, vm / nat))
sys.exit(1 if bad else 0)