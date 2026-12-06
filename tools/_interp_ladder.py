"""同进程 A/B：四层加速逐层断开，量每一层各自的贡献（5.17.7）。

用法：python tools/_interp_ladder.py

L0 树遍历 / L1 只开 5.17.6 的 while 计划 / L2 再开 range 形态 / L3 再开 C 虚拟机
基准脚本用 tools/_bench_loop.impor（与 tools/_interp_speed.py 的三段脚本同一份）。
"""
import os, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)
os.chdir(ROOT)
from impor import interpreter as I

BENCH = os.path.join(ROOT, "tools", "_bench_loop.impor")
if os.path.isfile(BENCH):
    src = open(BENCH, encoding="utf-8").read()
else:  # 兜底：直接取基准工具里的那份脚本
    from tools._interp_speed import WHOLE as src
ast = I.parse_source(I.strip_header(src), filename="b.impor")

FW = I.Interpreter._fast_while
VM = I.Interpreter._vm_try
RO = I.Interpreter._range_ok
RT = I.Interpreter._range_types_ok

_no_fast = lambda self, n: None
_no_vm = lambda self, n: False
_no_range = lambda self, store, cnt: False


def set_level(lv):
    I.Interpreter._fast_while = FW
    I.Interpreter._range_ok = RO
    I.Interpreter._range_types_ok = RT
    I.Interpreter._vm_try = VM
    if lv == 0:
        I.Interpreter._fast_while = _no_fast
        I.Interpreter._vm_try = _no_vm
    elif lv == 1:
        I.Interpreter._vm_try = _no_vm
        I.Interpreter._range_ok = _no_range
        I.Interpreter._range_types_ok = _no_range
    elif lv == 2:
        I.Interpreter._vm_try = _no_vm


def once():
    out = []
    it = I.Interpreter(log_cb=lambda s="", **k: out.append(str(s)), argv=[], filename="b.impor",
                       fast_mode=True, int64_mode=True)
    t = time.perf_counter(); it.run(ast)
    return (time.perf_counter() - t) * 1000, out


res = {0: [], 1: [], 2: [], 3: []}
for lv in (3, 0, 1, 2, 3):
    set_level(lv)
    once()
set_level(3)
expect = once()[1]
for _ in range(7):
    for lv in (0, 1, 2, 3):
        set_level(lv)
        ms, out = once()
        res[lv].append(ms)
        assert out == expect, ("输出不一致", lv, out)

names = {0: "L0 树遍历", 1: "L1 5.17.6 while 计划", 2: "L2 + range 形态", 3: "L3 + C 虚拟机"}
print("脚本输出:", expect)
base = None
for lv in (0, 1, 2, 3):
    xs = sorted(res[lv])
    med = xs[len(xs)//2]
    if base is None:
        base = med
    print("%-22s 中位 %8.1f ms   最快 %8.1f ms   相对 L0 %.1f×" % (names[lv], med, xs[0], base/med))