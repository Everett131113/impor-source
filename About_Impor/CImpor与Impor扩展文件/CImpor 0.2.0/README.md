# CImpor 0.2.0 — Impor 的 C 执行引擎

给 Impor 一条不经过 Python 的执行路径，把数值、递归、循环的性能拉到 CPython 之上。
语义以 Impor 解释器为唯一标准，字节码由 Impor 自己的 parser 产出，靠差分测试锁死。

## 结论先说（都是本机实测，不是计划）

| 维度 | 结果 |
|---|---|
| 数值 / 递归 / 循环 | **超过 CPython**：fib(30) 1.48×、fib(25) 2.0×、while 1e6 1.45×、for range 1e6 1.34× |
| 启动开销 | 20 ms vs CPython 49 ms |
| 相对 Impor 解释器 | 2.0×–36× |
| 官方 conformance 用例 | 100 个解释器都能跑；59 个进入双引擎执行，**59/59 逐字节一致**；其余 41 个记 `MY_BUG`（CImpor 未实现，不是用例不支持） |
| 与 CPython 的差距 | 列表、字典、类/struct、switch/match、异常、模块——**未实现** |

“完全超过 CPython”不成立，也没有做这种宣称。赢的是数值/递归/循环；功能面仍是窄子集。

## 实测（同机、含进程启动、3 次取最小，ms）

```
地板(启动)：CPython 49 / cimpor.exe 20 / Impor解释器 48

用例                 CPython  Impor解释器  cimpor   vs CPython
fib(25)                 61        171        30       2.0×
fib(28)                103        215        62       1.7×
fib(30)                195        306       132       1.5×
while 1e6              126       3270        87       1.45×
for range 1e6          122       1588        91       1.34×
```

溢出检查、浮点支持、magic 头校验都加进了执行路径，比 0.1.0 慢约 10%——这是买正确性付的价，不是回退。

## 结构

```
cimpor/
├─ vm.c               执行器（单文件、无依赖）；文件头有完整 ISA 总表
├─ emit.py            Impor AST → .imporc（复用 Impor parser，先 strip_header）
├─ dis.py             反汇编：把 .imporc 变成带地址、跳转标签、中文旁注的可读文本
├─ check.py           小规模差分（8 个用例，逐字节比对）
├─ conformance.py     官方 conformance/cases 全量差分（100 个）
├─ limits.py          边界断言：溢出 / 深度 / magic 三条必须显式报错
├─ bench.py           性能基准
├─ build.py           构建：gcc -std=gnu99 -O2，找不到才退回包内 tcc
├─ tests/             差分用例（basic / fib / forloop / header / loop / builtins_extra / builtins_div / builtins_coerce）
├─ bench/             基准用例
└─ *_report.txt       check / conformance / limits / bench / coverage 的落盘结果
```

## 用法

```bat
python emit.py demo.impor            :: 产出 demo.imporc
cimpor.exe demo.imporc               :: 执行（只吃字节码）
python dis.py demo.imporc            :: 反汇编，看得懂再排查
python check.py                      :: 小规模差分
python conformance.py                :: 100 个官方用例差分（结果写 conformance_report.txt）
python limits.py                     :: 边界断言
python bench.py                      :: 性能基准
python build.py                      :: 重新编译 exe
```

## 字节码格式（v1）

```
IMPORC 1                              ← 第一行必须是 magic+版本，否则拒绝执行
; 注释行，执行器忽略
S <idx> <text>                        ← 字符串常量表
D <idx> <十进制浮点>                    ← 浮点常量表（%.17g，可原样读回）
F <idx> <nargs> <nslots> <entry>      ← 函数表
<OP> <a> <b>                          ← 指令
```

ISA 全表写在 `vm.c` 文件头注释里；`emit.py` 的操作码字符串与 `vm.c` 的 `load()` 映射必须逐字一致。
指令操作数一律用 `i64`（Windows 上 `long` 是 32 位，装不下大整数立即数——这个坑踩过）。

## 四条不可退让的规则

1. **语义唯一来源是 Impor 解释器**。字节码由 Impor 的 parser 产出，前端不分叉。
2. **不支持的写法显式报错**，绝不静默降级；静默降级会让差分测试假装通过。
3. **整数溢出显式报错**（`integer overflow`，exit 2）。Impor 用 Python 大整数，CImpor 用 int64，这是必然差异——让它变成一条看得见的报错，而不是悄悄算出另一个数。这与 Impor 自己 C 后端的既定策略一致（其 README 已文档化“溢出会报错”）。
4. **调用深度先检查再写返回栈**（`MAX_DEPTH - 8` 处判），不留“只有爆栈才崩”的路径。

## conformance 结果（100 个官方用例）

```
解释器可执行 100 个；能进入双引擎执行 59 个：59 OK / 0 DIFF / 0 意外报错
MY_BUG 41 个（解释器 rc=0，但 emit 拒绝：这是 CImpor 的未实现，不是用例不支持）：
  17  列表字面量 ListLit（含 13/14 的下标与赋值）
   9  语句节点 Block（enum/struct 声明块）
   8  ClassDef（struct 编译成类）
   7  MatchNode（switch/match）
UNSUP 0 个（没有“解释器也跑不通”的用例）
```

这一轮补的是不碰对象模型的低成本内建：`len`、`type`、`to_str`、`div`、`strcut`，
以及字符串下标 `s[i]`。官方可执行用例从 41 个推到 59 个，且 59 个全部逐字节一致。

语义不是“差不多”：

- `len` 按 **Unicode 码点**计数，`len("你好世界") == 4`，不是 UTF-8 字节数 12；
- `s[i]` 按码点索引，负下标从尾部算，越界显式报错；
- `strcut(s, st, ed)` 等价 `str(s)[int(st):int(ed)]`，支持负下标和越界夹取；
- `div` 和 `strcut` 的参数按 Python `int()` 接受数字字符串（`div(" 7 ", "2")`），
  但 `s[i]` 只接受整数/布尔下标，`s[1.0]` 与 Python 一样报错；
- `div(a, b)` 是 `int(a) // int(b)`，向负无穷取整，除零报错；
- `to_str` 与 `print` 共用同一套格式化，`True/False/None`、浮点最短表示都一致；
- `type` 返回 `int/float/str/bool/NoneType`，顺序上先判 `bool` 再判 `int`（`True` 不能变成 `int`）。

这一轮还修了一个被用例暴露出来的装载器 bug：字节码 `S <idx> <text>` 原先用
`scanf("%lld %[^\n]")` 读取，格式串里的空格会同时吃掉“分隔空格”和字符串自身的开头空格，
常量 `" "` 被静默读成 `""`，`20_mixed` 因此少了一整串空格。现在装载器只跳过一个分隔空格，
其余内容原样保留；反汇编也按原始行取文本，能看到 `常量 #2 = ' '`。

前一次最值钱的一次修复不是补功能，是把判定逻辑补对：
`conformance.py` 原来一遇 `emit.py` 失败就直接记 `UNSUP`，把 59 个**解释器能跑通**的用例
判成了“语言不支持”。现在 emit 失败后仍跑一遍解释器：
解释器 `rc=0` → `MY_BUG`（我的编译器读得懂却没编出来）；解释器也失败 → 才记 `UNSUP`。
`tests/test_conformance_classify.py` 锁住了这条分界，防止退回“一失败就 UNSUP”。
前一次同类的坑是 `emit.py` 漏了 `strip_header`，导致带标准头的用例被误判（可执行从 13 涨到 41）。
教训：差分测试的价值不在“通过率”，在于它把“我读不懂”和“它不支持”永久分开。

## 下一步（按缺口大小）

1. 列表（字面量、下标、赋值、遍历）——剩余 17 个用例，是最大单块。
2. struct/enum（`ClassDef` + `Block`）——17 个用例，需要对象模型。
3. switch/match（`MatchNode`）——7 个用例，需要跳转表。
4. computed-goto 派发（`-std=gnu99` 的 `&&label`），预计循环再快 1.4×–1.8×。

## 边界（不做不冒充）

- 不是 Impor 官方后端，没进 Impor 仓库/CI；`impor build` 仍走原来的 Python/C 转译路径。
- 不含 Impor 的熔断、四段式诊断、资源闸门；它只负责“按字节码正确且快”地执行。
- 差分测试覆盖 8 个自造用例 + 59 个官方用例，不等于全语言一致。
- 41 个 `MY_BUG` 是 CImpor 的真实未实现清单，不是 conformance 用例“不支持”；补功能后它们会转成 OK/DIFF。
- 字符串内建只做码点级操作；列表、字典、类实例、函数/模块值还没有堆对象模型，不能拿 `type` 解锁列表用例。
- 改了 opcode 必须两端同步并重新 emit 所有 `.imporc`；字节码格式未做多版本兼容。
