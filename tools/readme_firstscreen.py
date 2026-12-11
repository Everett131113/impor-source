# -*- coding: utf-8 -*-
"""一次性脚本：给 README.md 换首屏。

做三件事：
  1. 标题/语言切换之后插入「30 秒」区块（定位、三条硬指标、可复制命令、一段完整代码、去哪看）；
  2. 原来的长篇版本演进（①-⑨ 与两段"已有条目都写在上面"）收进 <details>，不删内容；
  3. 「CI 证据/徽章说明」挪进 details（仓库 private 时首屏放这个没意义）。

可重复执行：检测到 `<!-- firstscreen:start -->` 就直接退出。
"""
import io
import os

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
README = os.path.join(ROOT, "README.md")

FIRST = """<!-- firstscreen:start -->
**Impor**（读作 "I++"）是一门可交付的小型编程语言：一个 `.impor` 脚本能编译成**单个 exe**，能编成 **WebAssembly** 在浏览器里跑，还能用**自己写的编译器**把自己编译一遍。

## 30 秒

- **单文件交付**：`impor build x.impor -o x.exe` → 一个 exe，不带 Python、不带运行库。
- **三路径一致**：解释器 / C 后端 / 自举编译器 `imporc` 对同一脚本的 stdout 逐字节相同（`conformance/cases` 见 [能力矩阵](docs/能力矩阵.md)）。
- **能自举**：A→B→C→D 四代编译器产物逐字节一致（`python bootstrap/selfhost_check.py`）。
- **诊断带修法**：报错给位置 + 为什么 + 修法 + 文档锚点，错误码可直查 [`docs/errors.md`](docs/errors.md)。

### 跑起来

```powershell
# 只要 Python 3.9+，不装编译器、不装第三方包
python Impor.py run playground/demos/fib.impor

# 编成单文件 exe
python Impor.py build playground/demos/fib.impor -o fib.exe
.\\fib.exe

# 编成浏览器里能跑的 wasm，顺手生成一个双击即开的演示页
python Impor.py wasm playground/demos/sum.impor --html demo.html
```

### 一段完整代码

```impor
def fib(n)
    if n < 2
        return n
    return fib(n - 1) + fib(n - 2)

var i = 1
while i <= 10
    print(fib(i))
    set i = i + 1
```

这就是全部语法开销：没有类型标注、没有括号、没有分号；`while` / `for i in range(n)` / `def` / `class` 都按缩进成块。

### 接下来看什么

| 想看什么 | 去哪 |
| --- | --- |
| 在线跑几个 demo | [`playground/index.html`](playground/index.html) |
| 完整语法 | [`docs/spec-5.17.md`](docs/spec-5.17.md) |
| 哪个后端支持什么 | [`docs/能力矩阵.md`](docs/能力矩阵.md) |
| 每版改了什么 | [`CHANGELOG.md`](CHANGELOG.md) |
| 解压即用的图形界面 | 双击 `开始这里.bat` |
<!-- firstscreen:end -->
"""


def main():
    with io.open(README, encoding="utf-8") as f:
        text = f.read()
    if "<!-- firstscreen:start -->" in text:
        print("README 已有首屏区块，跳过")
        return 0

    lines = text.split("\n")
    # 1) 找到标题后的语言切换行
    head_end = 0
    for i, ln in enumerate(lines[:8]):
        if ln.startswith("> [中文]"):
            head_end = i + 1
            break
    if head_end == 0:
        print("找不到语言切换行，退出")
        return 1

    # 2) 找到版本演进段落的起止（从 `**Impor**（读作` 到 "三路径 stdout 逐字节相同）。"）
    start = None
    for i, ln in enumerate(lines):
        if ln.startswith("**Impor**（读作"):
            start = i
            break
    end = None
    if start is not None:
        for i in range(start, min(start + 80, len(lines))):
            if "三路径 stdout 逐字节相同）。" in lines[i]:
                end = i
                break
    if start is None or end is None:
        print("找不到版本演进段落边界，退出")
        return 1

    before = lines[:head_end]
    body = lines[start:end + 1]
    after = lines[end + 1:]

    out = []
    out.extend(before)
    out.append("")
    out.extend(FIRST.rstrip("\n").split("\n"))
    out.append("")
    out.append("<details>")
    out.append("<summary><b>研发日志：版本演进与逐条实测（点开）</b></summary>")
    out.append("")
    out.extend(body)
    out.append("")
    out.append("</details>")

    new_text = "\n".join(out) + "\n" + "\n".join(after)
    with io.open(README, "w", encoding="utf-8", newline="\n") as f:
        f.write(new_text)
    print("已写入新首屏：原 %d 行 → %d 行，收进 details 的段落 %d 行"
          % (len(lines), len(new_text.split("\n")), len(body)))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())