# Impor 5.17 代码级体检报告

实测日期：2026-12-19　｜　对象：`C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0`
方法：不采信 README 与导览里的宣称，每条结论都由命令行实跑得到，命令附在条目后。

---

## 一、八个硬数字

| # | 项目 | 实测结果 | 复现命令 |
|---|---|---|---|
| 1 | 回归用例 | **153 个，153 通过，0 差异**，耗时 97.8 秒 | `impor_native.exe test` |
| 2 | 独立实现 A：自举编译器 imporc | **156/156 通过，0 差异** | `conformance\run_matrix.ps1 -Paths imporc` |
| 3 | 独立实现 B：手写 x64 发射器 native64 | **156/156 通过，0 差异** | `conformance\run_matrix.ps1 -Paths n64` |
| 4 | 热循环速度（100 万次 while 累加） | **2.86 ms**；同机 CPython 3.13.16 为 **149.48 ms**，差 **52 倍** | `impor_native.exe bench --gate` / `python pybench.py` |
| 5 | 端到端（含编译+启动+抓输出） | **238 ms**；CPython 同负载 **218 ms** | 同上 |
| 6 | 官方基础示例 demo_01~40 | **40 个，40 通过** | `impor_native.exe run <示例> --quiet` |
| 7 | 核心实现代码量 | Python 侧 **18,209 行**（10 个文件）；Impor 侧 CLI 129 KB + DAP 9.3 KB + LSP 11.6 KB；C# 版 IDE 58 KB | `Get-Content | Measure-Object` |
| 8 | 文档资产 | `docs/` **222 个文件 / 2.59 MB**；README 1,181 行；CHANGELOG 3,282 行 | 同上 |

核心 10 个文件的行数：cli 4,569｜native64 4,723｜heap_rt 2,610｜parser 1,862｜typecheck 949｜ir_lower 943｜ir 810｜irop 746｜x64asm 556｜lexer 441。

---

## 二、这次才确认的三个强项

**1. 两份互相独立、又能对齐到逐字节的实现。**
`imporc.exe` 是用 Impor 自己写的自举编译器（Impor → C → 随包 tcc → exe）；`native64.py` 是完全不经 C 编译器的手写 x64 机器码发射器。两条路互不相干，却在同一套 156 个用例、同一套 golden 上给出 0 差异的输出。抽样单独复核（`-Only 146`、`-Only 142`）两端同样 0 差异。
这是编译器项目最难的一道坎——"同一个语言，两种事实"是最常见的死法，这里过了。

**2. 速度是能拿去跟 CPython 并排的量级。**
100 万次累加 2.86 ms 对 149.48 ms。这个数字不需要任何前置知识就能听懂，也是唯一能一秒说服外行的数字。

**3. 这套规格真的能教会 AI 写 Impor。**
只读 `ai/IMPOR-FOR-AI.md` 前 90 行，一次写出花括号版类/继承/字典遍历，实跑输出 `狗 叫 / 5 / 0 1 2 / k`，无返工。语言有缩进冒号版与花括号版两套写法，两套都跑通。
这意味着 Impor 的第一批"用户"不是人，是模型——这条护城河别人没有。

---

## 三、三条必须马上改的硬伤

**1. "五种后端"这句话，在分发的 exe 上已经不成立。**
```
impor: vm 没有原生实现
  原生管线不提供这个子命令；它属于旧的 CPython 工具链，不再随包。
impor: wasm 没有原生实现
```
`native` 也只保留 `build`，内部仍走 imporc，不是第五条路。
wasm 实物共 25 个、总计 25,695 字节、平均 1,028 字节、最大 1,291 字节——是导入壳，不是可用后端。
**真实可交付的入口只有一条：run / build / compile --c / ir，背后是同一个 imporc。**

**2. 教材的"严格布尔"实测不成立。**
`if 1:` 在 `run`、`build`、`native build` 三个入口都输出 `int-true`，`if 0:` 走 else。与导览里"不做真值判断、`if 1` 报类型错误"冲突。
同类漂移还有 `ai/keywords.json` 自述：55 个关键字里可用 36、半可用 9、未实现 10（until / cls / sealed / override / super / public / private / protected / namespace / yield）。
这份 JSON 的 meta 自己写着"Derived from textbook prose only; verify against the runtime"——文档是意图，编译器才是事实。

**3. 应用层已经失修。**
`apps/impor_ssg` 从源码跑直接挂：
```
运行错误: 第292行: AttributeError: 模块没有属性 write [E1006]
```
根因是 `import std.fs as fs` 的 `as` 别名 + `fs.write` 缺失，两个已知缺口叠在一起。目录里却留着 4 个成功生成过的 html 和编译好的 ssg.exe——**看起来能用，实际跑不动**。
apps 下 20 个应用、impor_httpbin 3,652 行、impor_httpd 898 行、modbus_poll 677 行，规模是真的，但没有任何一道闸门守着它们不腐烂。

---

## 四、结论：该推荐什么，不该推荐什么

不推荐它作为"该换掉 Python 的语言"——生态复利不在一个量级，这一点跑多少用例都改变不了。

推荐它作为**一件能被验证的编译器工程**，因为下面三句话都能当场复现：
- 156 个用例，两份独立实现，0 差异；
- 100 万次循环 2.86 ms，同机 CPython 149.48 ms；
- 40 个官方示例 40 个跑通。

**0 个人用它，原因不是不好，是这三个数字没有出现在任何一个路人能看见的地方。**
但如果现在把"五种后端"发出去，第一个来验证的人会当场问住你——那比 0 个人伤。

建议把对外那一句从"五种后端"改成：

> 两种互相独立的实现（自举编译器 + 手写 x64 发射器），同一套 156 个用例，0 差异。

这句话更短、更真，而且没有人能反驳。
