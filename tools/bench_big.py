"""超大文件编译耗时基准：解析 → cfast 转译 → tcc 编译 → 运行校验。

用法:
    python tools/bench_big.py <file.impor> [期望输出]

设计目的：不经过 `impor build` 的外层包装（那条路径会走 gcc -O3 -flto，
慢且与"编译速度"无关），直接测前端三段的真实耗时，便于逐项定位瓶颈。
"""
import os
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)

from impor import cli, cfast, interpreter  # noqa: E402


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    path = os.path.abspath(sys.argv[1])
    expect = sys.argv[2] if len(sys.argv) > 2 else None

    t0 = time.perf_counter()
    with open(path, encoding="utf-8", errors="replace") as fh:
        src = fh.read()
    body = interpreter.strip_header(src)
    t_read = time.perf_counter() - t0

    t0 = time.perf_counter()
    ast = interpreter.parse_source(body, path)
    t_parse = time.perf_counter() - t0

    t0 = time.perf_counter()
    ccode = cfast.c_fast_transpile(ast, entry="main")
    t_trans = time.perf_counter() - t0

    tmp = tempfile.mkdtemp(prefix="impor_bench_")
    cfile = os.path.join(tmp, "out.c")
    exe = os.path.join(tmp, "out.exe")
    with open(cfile, "w", encoding="utf-8") as fh:
        fh.write(ccode)

    t0 = time.perf_counter()
    cc = cli._find_tcc()
    cmd = cli._cc_build_cmd(cc, "tcc", cfile, exe, 2, lto=False)
    proc = subprocess.run(cmd, capture_output=True, text=True)
    t_cc = time.perf_counter() - t0
    if proc.returncode != 0:
        print("tcc 失败:", proc.stderr[:500])
        return 2

    t0 = time.perf_counter()
    run = subprocess.run([exe], capture_output=True, text=True)
    t_run = time.perf_counter() - t0

    lines = body.count("\n") + 1
    total = t_read + t_parse + t_trans + t_cc
    print(f"源文件      {lines} 行 / {len(src)} 字节 / {len(ccode.splitlines())} 行 C")
    print(f"读入        {t_read:.3f}s")
    print(f"解析        {t_parse:.3f}s   ({len(src) / max(t_parse, 1e-9) / 1000:.0f} 千字节/秒)")
    print(f"cfast 转译  {t_trans:.3f}s")
    print(f"tcc 编译    {t_cc:.3f}s")
    print(f"--------------------------------")
    print(f"编译合计    {total:.3f}s")
    print(f"产物运行    {t_run:.3f}s")
    got = (run.stdout or "").strip()
    if expect is not None:
        print(f"输出        {got}  期望 {expect}  {'一致' if got == expect else '不一致'}")
    elif got:
        print(f"输出        {got[:60]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())