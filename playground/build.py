# -*- coding: utf-8 -*-
"""把 playground/demos/*.impor 编成「双击即开」的静态演示页，并生成画廊首页。

为什么不是「在线编辑器」：浏览器里没有 Impor 编译器，`impor wasm` 得在宿主侧跑。
所以这里的做法是——每个 demo 预编译成内嵌 wasm 的单文件 HTML，点开就能在浏览器里
看到真实执行结果；改代码要本地跑（命令写在每页底部）。

用法：
    python playground/build.py            # 全量构建
    python playground/build.py --check    # 只检查产物是否齐、是否比源文件旧

产物：
    playground/build/<name>.wasm   中间产物（可选保留，便于别人直接拿去用）
    playground/demo/<name>.html    单文件演示页（内嵌 wasm，无外链）
    playground/index.html          画廊首页
"""
import io
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
DEMOS = os.path.join(HERE, "demos")
BUILD = os.path.join(HERE, "build")
PAGES = os.path.join(HERE, "demo")
INDEX = os.path.join(HERE, "index.html")

# 展示顺序 + 一句话说明（说明是给人看的，不参与编译）
DESCS = [
    ("sum.impor", "1²+2²+…+10²", "for 循环 + 累加，最小的完整程序"),
    ("fib.impor", "递归求 fib(20)", "函数调用、if 分支、返回值"),
    ("gcd.impor", "欧几里得求最大公约数", "while 循环 + 取模"),
    ("primes.impor", "2000 以内的素数个数", "嵌套 while + 试除"),
    ("power.impor", "2⁴⁰", "循环累乘；改成 70 次会触发 64 位溢出 trap"),
    ("grid.impor", "九九表（三角输出）", "嵌套 for，输出 45 个数字"),
    ("strings.impor", "字符串拼接", "字面量 + 循环里逐步拼长，用 len 收尾"),
    ("floats.impor", "浮点运算", "1.5 × 2.25、3.0 / 4.0，与解释器逐位相同"),
]

CARD = """    <article class="card">
      <h2>{title}</h2>
      <p class="desc">{desc}</p>
      <pre><code>{code}</code></pre>
      <p class="meta">wasm {bytes} 字节 · 函数 {funcs} 个 · 全局 {globals} 个</p>
      <a class="run" href="demo/{name}.html">打开演示页 →</a>
    </article>
"""

PAGE = """<!DOCTYPE html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Impor Playground</title>
<style>
  :root {{ color-scheme: dark; }}
  * {{ box-sizing: border-box; }}
  body {{ margin: 0; background: #0b0e14; color: #e6edf7;
         font: 15px/1.65 -apple-system, "Segoe UI", "Microsoft YaHei", sans-serif; }}
  header {{ padding: 48px 24px 8px; max-width: 1000px; margin: 0 auto; }}
  h1 {{ margin: 0 0 8px; font-size: 30px; letter-spacing: .5px; }}
  h1 span {{ color: #7aa2f7; }}
  .lead {{ color: #98a3b3; margin: 0 0 6px; }}
  .hint {{ color: #6b7688; font-size: 13px; }}
  .hint code {{ background: #131a26; padding: 1px 5px; border-radius: 4px; }}
  main {{ max-width: 1000px; margin: 0 auto; padding: 24px; display: grid;
          grid-template-columns: repeat(auto-fill, minmax(300px, 1fr)); gap: 18px; }}
  .card {{ background: #0f141c; border: 1px solid #1c232e; border-radius: 10px;
           padding: 16px 18px 14px; display: flex; flex-direction: column; }}
  .card h2 {{ margin: 0 0 4px; font-size: 16px; color: #cfe0ff; }}
  .desc {{ margin: 0 0 10px; color: #98a3b3; font-size: 13px; }}
  pre {{ margin: 0 0 10px; background: #0a0e15; border: 1px solid #161d28;
         border-radius: 6px; padding: 10px 12px; overflow-x: auto; }}
  code {{ font: 12.5px/1.5 "Cascadia Code", "Consolas", monospace; color: #c5d1e0; }}
  .meta {{ margin: auto 0 10px; color: #5d6779; font-size: 12px; }}
  .run {{ display: inline-block; align-self: flex-start; text-decoration: none;
          color: #0b0e14; background: #7aa2f7; padding: 6px 12px; border-radius: 6px;
          font-size: 13px; font-weight: 600; }}
  .run:hover {{ background: #9ece6a; }}
  footer {{ max-width: 1000px; margin: 0 auto; padding: 8px 24px 56px; color: #5d6779; font-size: 13px; }}
  footer a {{ color: #7aa2f7; }}
</style>
</head>
<body>
<header>
  <h1>Impor <span>Playground</span></h1>
  <p class="lead">下面每个页面里的程序，都是真的编译成 WebAssembly 之后在浏览器里跑的——不是贴图，也不是 JS 重写。</p>
  <p class="hint">为什么不能在线改代码：浏览器里没有 Impor 编译器。想改就本地跑
    <code>python Impor.py wasm playground/demos/sum.impor --html out.html</code>。</p>
</header>
<main>
{cards}</main>
<footer>后端：<code>impor wasm</code>（手写二进制，无 LLVM / 无 C 工具链）。子集外写法会<b>明确报错</b>，不静默降级。
  回到 <a href="../README.md">README</a>。</footer>
</body>
</html>
"""


def run_wasm(src, wasm, html):
    py = sys.executable or "python"
    cmd = [py, os.path.join(ROOT, "Impor.py"), "wasm", src,
           "-o", wasm, "--html", html]
    return subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                          encoding="utf-8", errors="replace", timeout=300)


def main(argv):
    check = "--check" in argv
    os.makedirs(BUILD, exist_ok=True)
    os.makedirs(PAGES, exist_ok=True)
    rows = []
    bad = 0
    for name, title, desc in DESCS:
        src = os.path.join(DEMOS, name)
        if not os.path.isfile(src):
            print("缺源文件：%s" % name)
            bad += 1
            continue
        stem = os.path.splitext(name)[0]
        wasm = os.path.join(BUILD, stem + ".wasm")
        html = os.path.join(PAGES, stem + ".html")
        if check:
            stale = (not os.path.isfile(html)
                     or os.path.getmtime(html) < os.path.getmtime(src))
            print("%-14s %s" % (name, "需要重建" if stale else "最新"))
            if stale:
                bad += 1
            continue
        r = run_wasm(src, wasm, html)
        if r.returncode != 0:
            print("%-14s 失败（rc=%s）\n%s" % (name, r.returncode, (r.stdout + r.stderr)[-500:]))
            bad += 1
            continue
        meta = {"bytes": 0, "funcs": 0, "globals": 0}
        for line in (r.stdout or "").splitlines():
            if "· 函数" in line:
                try:
                    seg = line.split("（")[1].split("）")[0]
                    for part in seg.split("·"):
                        part = part.strip()
                        if part.endswith("字节"):
                            meta["bytes"] = int(part.replace("字节", "").strip())
                        elif part.startswith("函数"):
                            meta["funcs"] = int(part.replace("函数", "").strip())
                        elif part.startswith("全局"):
                            meta["globals"] = int(part.replace("全局", "").strip())
                except (IndexError, ValueError):
                    pass
        with io.open(src, encoding="utf-8") as f:
            code = f.read().rstrip("\n")
        rows.append(CARD.format(title=title, desc=desc,
                                code=code.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;"),
                                name=stem, bytes=meta["bytes"] or os.path.getsize(wasm),
                                funcs=meta["funcs"], globals=meta["globals"]))
        print("%-14s ok  wasm %d 字节  html %d 字节"
              % (name, os.path.getsize(wasm), os.path.getsize(html)))

    if check:
        return 1 if bad else 0

    with io.open(INDEX, "w", encoding="utf-8", newline="\n") as f:
        f.write(PAGE.format(cards="".join(rows)))
    print("\n首页：%s（%d 个 demo）" % (INDEX, len(rows)))
    man = os.path.join(HERE, "manifest.json")
    with io.open(man, "w", encoding="utf-8", newline="\n") as f:
        json.dump([{"demo": n, "title": t, "desc": d} for n, t, d in DESCS],
                  f, ensure_ascii=False, indent=2)
        f.write("\n")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))