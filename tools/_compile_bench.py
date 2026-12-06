# -*- coding: utf-8 -*-
"""编译链路分段基准（5.17.4）。

回答一个问题：从「脚本源码」到「产物跑完」，时间都花在哪一段。

分段口径（全部用真实编译器环境 `_cc_env`，与 `impor run` 一致）：
    parse      strip_header + parse_source
    cache_key  _native_cache_key（每次原生调用都要算一次产物指纹）
    cfast      数值快路径转 C（不支持则记 SKIP）
    ctrans     完整 Val 后端转 C
    cc1        gcc -c：前置运行时 + 脚本合成的大文件（含进程/杀软地板）
    ld         gcc <obj> -o exe：纯链接
    product    产物执行（含进程启动），取中位
    interp     同 AST 走解释器执行，取中位

用法：
    python tools/_compile_bench.py [脚本路径] [次数]
不给脚本则用内置的双循环样例（该样例 5.17.4 之前会因 `_fi0` 重定义编不出来）。
"""
import os
import sys
import time
import subprocess

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)

from impor.interpreter import parse_source, strip_header, Interpreter
from impor import cli as C


SAMPLE = """var s = 0
var i = 0
while i < 200000 {
    s = s + i * 2
    i = i + 1
}
print(s)

def add(a, b) { return a + b }
var t = 0
var k = 0
while k < 50000 {
    t = add(t, k)
    k = k + 1
}
print(t)
"""


def ms(t0):
    return (time.perf_counter() - t0) * 1000.0


def med(xs):
    xs = sorted(xs)
    return xs[len(xs) // 2]


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else None
    n = int(sys.argv[2]) if len(sys.argv) > 2 else 3
    if path:
        fname = os.path.abspath(path)
        src = open(fname, encoding="utf-8").read()
    else:
        fname = os.path.join(os.environ.get("TEMP", "."), "_compile_bench_sample.impor")
        src = SAMPLE
        with open(fname, "w", encoding="utf-8", newline="\n") as f:
            f.write(src)

    body = strip_header(src)
    t0 = time.perf_counter(); ast = parse_source(body, filename=fname); t_parse = ms(t0)

    t0 = time.perf_counter(); key = C._native_cache_key(fname, src, 2, "fast"); t_key = ms(t0)

    csrc = None
    t0 = time.perf_counter()
    try:
        C._transpile_for_native(ast, src, fname, "fast")
        t_fast, fast_ok = ms(t0), True
    except Exception:
        t_fast, fast_ok = ms(t0), False

    t0 = time.perf_counter()
    try:
        csrc = C._transpile_for_native(ast, src, fname, "full")
        t_full = ms(t0)
    except Exception as e:
        t_full = ms(t0)
        print("ctrans 不支持该脚本：%s" % str(e)[:100])
        csrc = None

    print("脚本      %s（%d 行）" % (os.path.basename(fname), src.count("\n") + 1))
    print("parse     %7.1f ms" % t_parse)
    print("cache_key %7.1f ms  (key=%s…)" % (t_key, key[:8]))
    print("cfast     %7.1f ms  %s" % (t_fast, "OK" if fast_ok else "不支持（走下一档）"))
    print("ctrans    %7.1f ms  %s" % (t_full, "OK" if csrc else "不支持（回落解释器）"))

    if csrc:
        cpath = os.path.join(os.environ.get("TEMP", "."), "_compile_bench.c")
        with open(cpath, "w", encoding="utf-8", newline="\n") as f:
            f.write(csrc)
        print("C 源码    %d 行（其中脚本部分约 %d 行，其余是前置运行时）"
              % (csrc.count("\n") + 1, 60))
        cc, kind, _opt = C._resolve_build_cc(None, C._find_tcc(), 2)
        env = C._cc_env(cc)
        obj = os.path.join(os.environ["TEMP"], "_compile_bench.o")
        exe = os.path.join(os.environ["TEMP"], "_compile_bench.exe")
        for f in (obj, exe):
            if os.path.exists(f):
                try:
                    os.unlink(f)
                except OSError:
                    pass
        t0 = time.perf_counter()
        p = subprocess.run([cc, "-std=gnu99", "-c", "-O1", cpath, "-o", obj],
                           capture_output=True, text=True, env=env)
        print("cc1 -O1   %7.1f ms  rc=%d  (%s)" % (ms(t0), p.returncode, os.path.basename(cc)))
        if p.returncode:
            print("   ", (p.stderr or "").strip().splitlines()[:2])
        else:
            t0 = time.perf_counter()
            p2 = subprocess.run([cc, obj, "-o", exe], capture_output=True, text=True, env=env)
            print("ld        %7.1f ms  rc=%d" % (ms(t0), p2.returncode))
            if p2.returncode == 0:
                runs = []
                for _ in range(max(3, n)):
                    t0 = time.perf_counter()
                    subprocess.run([exe], capture_output=True)
                    runs.append(ms(t0))
                print("产物执行  %7.1f ms 中位 / %7.1f ms 最快（含进程启动）"
                      % (med(runs), min(runs)))

    runs = []
    for _ in range(max(2, n)):
        t0 = time.perf_counter()
        it = Interpreter(log_cb=lambda *a, **k: None, argv=[], filename=fname,
                         fast_mode=True, int64_mode=True)
        import io
        import contextlib
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            it.run(ast)
        runs.append(ms(t0))
    print("解释器    %7.1f ms 中位" % med(runs))


if __name__ == "__main__":
    main()