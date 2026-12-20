# 让 AI 直接写 Impor

这套东西只解决一件事：**模型在没有 Impor 训练数据、没有工具链的情况下，也能一次写出能跑的 `.impor`。**

不靠模型「记得」这个语言，靠一份可放进上下文的规格 + 一套能验证对错的评测。

## 目录

```
ai/
  spec/                      规格源头：14 个主题片段，改规格只改这里
  build_spec.ps1             从 spec/ 生成两个派生版本（-Check 可校验没漂移）
  IMPOR-FOR-AI.md            全文（299 行，生成物）
  IMPOR-FOR-AI.compact.md    精简版（190 行，贴进短上下文，生成物）
  keywords.json              55 关键字签名/状态/绕行/每章坑（生成物，勿手改）
  tools/
    extract_keywords.py      教材高亮版 -> ai/keywords.json
    build_pitfalls.py        附录 E -> conformance/pitfalls.json
  examples/                  9 个参考实现，两个后端逐字节一致
  eval/
    run.ps1                  评测脚本
    solutions/               30 道题参考解
    expected/                30 份人工推演的期望输出
  ab/
    tasks.md                 10 道盲测题面（AB1–AB10）
    score.ps1                盲测判分器
    results/                 每轮真机盲测的一手记录
    README.md                三模型对照的跑法
```

## 教材沉淀资产（服务「让 AI 直接写 Impor」）

| 资产 | 内容 | 再生命令 |
| --- | --- | --- |
| `ai/keywords.json` | 55 个关键字的签名语法、5.17 状态、卷末四档、绕行写法、每章陷阱与教材溯源行号；供规格检索片段与文档站点复用 | `python ai/tools/extract_keywords.py` |
| `conformance/pitfalls.json` | 附录 E 二十七件展品：教材说法 `doc`、现行实测 `observed`、已锁现行行为的用例 `locked_by`、状态与是否入闸门 | `python ai/tools/build_pitfalls.py` |

口径：断言只跟现行后端，不照抄教材滞后段落。`drift` / `historical_fixed` / `gap_silent` 条目的现行行为以 `locked_by` 用例 golden 或 `observed` 实跑记录为准；各章陷阱清单已结构化进 `keywords.json` 每章 `pitfalls` 字段。

## 三种用法

**一、让模型写代码**

把 `IMPOR-FOR-AI.md`（或 `compact.md`）作为系统提示或规则文件，然后提需求：

> 按 IMPOR-FOR-AI.md 的约束，写一个统计 CSV 各科平均分的 .impor 脚本，只输出文件内容。

**二、验收模型写的代码**

```powershell
.\impor_native.exe run 模型输出.impor
```

C 后端是验收口径。纯解释器在浮点打印上仍有已知缺陷（整数值浮点打成 `1e+001`）。

**三、迭代规格**

改 `ai/spec/` 里的片段 → `.\ai\build_spec.ps1` → 重跑评测 → 看通过率。规格里每加一条规则，都应该能对应到某道题从 FAIL 变 PASS。

```powershell
.\ai\build_spec.ps1 -Check         # 规格产物有没有和片段脱节
.\ai\eval\run.ps1                  # 30 题 · C 后端
.\ai\eval\run.ps1 -Backend eval    # 30 题 · 纯解释器
```

## 当前基线（2026-12-14）

| 套件 | 后端 | 通过 |
|---|---|---|
| `ai/eval`（30 题） | `impor_native.exe run` | 30 / 30 |
| `ai/eval`（30 题） | `tools/impor_eval.exe` | 30 / 30 |
| `impor_native.exe test`（回归） | C 后端 | 144 / 144 |
| `ai/ab`（10 题，Kimi / 千问 两个真机客户端） | C 后端 | kimi 9/10、qianwen 8/10；AB4 补语法骨架后两边都过，qianwen 剩 AB6（题面没说清「只输出值」，它多打了标签） |

同一批判分在 `tools/impor_eval.exe` 上跑出的结果完全一致（19 通过 / 3 失败），说明判分不看后端。

第一版基线是 1/10：不是解法错，是规格里没写这些坑，模型按 Python 直觉写就会撞上。

## 2026-12-14 修掉的五处跨后端不一致

规格里原来的三条「绕行说明」已经删了，因为实现改了：

| 缺口 | 改在哪 | 现在的行为 |
|---|---|---|
| `for ch in "abc"` 在 C 后端静默 0 次 | `bootstrap/imporc.impor` 循环代码生成改用 `rt_iter_n` / `rt_iter_at` | 两个后端都逐字符 |
| `arrsort` 两后端语义相反 | `impor/c_runtime.c` 新增 `rt_arrsort_inplace`，内建走原地版 | 原地排序、返回 `none` |
| `arrdup` 在解释器里是共享引用 | `tools/impor_eval.c` 改为新建列表 | 真复制 |
| `super.__init__(...)` 解释器报「未定义的名称 super」 | `tools/impor_eval.c` 构造器绑定补 `cls` | 两个后端都能用 |
| `round(2.5)` C 后端给 2（银行家舍入）、解释器给 3 | `impor/c_runtime.c` 的 `rt_round` 改成 `floor(x + 0.5)` | 四舍五入，`.5` 进位 |
| C 后端根本没有 `list` 内建（`E1099`），解释器 `list(a,b,c)` 返回 `[0]` | `impor/c_runtime.c` 新增 `rt_bi_list`（挂在 `rt_std_extra` 钩子里，重新生成分派表不会丢）；`tools/impor_eval.c` 补多参分支 | `list()` 空表、`list(n)` n 个 0、`list(a,b,…)` 依次装入 |

回归：`impor_native.exe test` 144/144；评测两后端各 30/30；`ai/examples/` 九份两后端逐字节一致；`T3`、`T4`、`T22` 已改回自然写法并照样通过。

> 维护提醒：改 `impor/c_runtime.c` 或 `bootstrap/imporc.impor` 之后，`impor_native.exe run` 的编译缓存只按脚本内容判定，**必须清 `%LOCALAPPDATA%\Impor\build-cache`**，否则看到的是旧运行时（这次 `round` 就踩了一次）。

## 加一道题的流程

1. 在 `solutions/` 写 `.impor`，只在 `ai/spec/` 的约束内写。
2. **先人工推演** `expected/` 的内容，再去跑——顺序反了就是自己验证自己。
3. 跑 `run.ps1`，不一致时判断是解法错、期望错，还是规格缺一条。
4. 如果同一条坑绊倒两次，把它写进 `ai/spec/06-pitfalls.md` 或 `07-consistency.md`，再 `build_spec.ps1` 重新生成。

## 已知缺口

- 规格还没被任何公开模型「原生」掌握；这份文件是外挂提示，不是训练数据。真机两轮已经跑过（AB1–AB5 见 `ai/ab/results/2026-12-14-compact.md`，AB6–AB10 见 `ai/ab/results/2026-12-14-json.md`，kimi 9/10、qianwen 8/10），样本仍小：两个模型、十道题。
- 30 题覆盖了计算、文件、CSV、文本、类与异常，但**没有** JSON 解析（`json_decode` 已实现且两后端一致，还没沉淀成常驻回归题）、正则（语言没有正则）、`std.*` 标准库（60 个模块尚未进规格）。
- `json_encode` / `json_decode` 两后端已对齐（紧凑格式、`true/false/null`、键保序），规则见 `ai/spec/05b-json.md`。
- `exit`、`args`、`input`、`system`、`filelist`、`filemkdir`、`filesize` 在原生实现里未落地，规格列为禁用。

## 下一步

1. 真机两轮已跑（`2026-12-14-compact.md`、`2026-12-14-json.md`）：下一步在 JSON 方向上继续压题（嵌套数组、类型转换、错误 JSON 的报错文案），并把 AB6 这种「输出格式」歧义写进题面模板。
2. 从 30 题里挑 5 题做成 `AGENTS.md` / `.cursorrules` 示例，验证「规格进仓库」的落地形态。
3. 把 `std.*` 里最常用的 5 个模块（字符串、文件、集合、时间、数学）写进规格，再扩题。