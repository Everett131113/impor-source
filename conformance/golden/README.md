# golden 基准

每个 `conformance/cases/*.impor` 对应这里一个同名 `.txt`，内容是**该用例被
编译成原生 exe 之后应该打印的 stdout**。`../run_native.ps1` 拿它逐字节比对，
整个过程不需要 Python。

## 为什么要有这个目录

以前 conformance 是"三后端实时比对"：解释器跑一遍、C 后端跑一遍、imporc 跑
一遍，三者输出一致才算过。听着安全，其实有两个问题：

1. 每次校验都要启动 `python Impor.py run`，编译链明明已经零 CPython 了，测试
   链还吊着它
2. 参照物本身会坏。`100_in_operator` 就是例子（见下），解释器一错，三端比对
   反而会把正确结果判成异端

把期望输出固化成文件之后，解释器只在"改基准"时出场一次，平时校验完全不碰它。

## 生成与校验

```powershell
# 校验：162 个用例，只用 imporc.exe，不碰 Python
pwsh -NoProfile -File conformance\run_native.ps1

# 改基准：双编译器互证，任何阶段都不碰 Python
pwsh -NoProfile -File conformance\run_native.ps1 -UpdateGolden

# 只跑一部分
pwsh -NoProfile -File conformance\run_native.ps1 -Only 05
```

`-UpdateGolden` 现在的做法是：先用 `impor\imporc.exe`（stage1）从
`bootstrap\imporc.impor` 重建一份 stage2，然后**用两个编译器各编译同一个用例**，
两份 stdout 逐字节相同才写进 golden；只要有一个字节不同就报
`stage1 / stage2 disagree` 并拒绝写入。校验模式下不写任何文件，可以放心接进 CI。

stage2 必须放在 `impor\` 目录下——imporc 是按**自己所在目录**去找
`tcc\win32\tcc.exe` 的，放到 `%TEMP%` 会让每次编译都报 `fileread: 无法打开文件`。
脚本跑完会自动删掉 stage2。

## 例外清单

**空**（5.17.7 起）。而且从双编译器互证上线后，这张表已经不再承担"绕开参照物"
的作用——没有参照物可绕了。

历史上唯一一条是 `100_in_operator`，当时的理由是"解释器把 `print(2 in a, 9 in a, 9 not in a)`
打成 `2 9 9`，`"x" in d` 打成对象 id"。这条判断是错的：出问题的不是解释器，而是
`impor run` 的**默认档**——它先走 `cli._mem_run` → `native64.run_source_in_memory`（内存内原生
档），那一档的 `_emit_binop` 没有 `else` 兜底，未识别的算符会一路落到
`_store_to(dst, T_R10)`，把左操作数当结果存回去。纯解释器（`IMPOR_RUN_NATIVE=0`）和 C 后端
一直都是正确的。

现在 `_emit_binop` 遇到未支持算符会抛 `BackendError`，`_mem_run` 捕获后返回 `None`，自动
改走完整后端。

`$RefDefects` 仍然留在 `run_native.ps1` 里，但它现在只是一份历史记录：命中时只会在
stderr 打一行 `[ref-defect]`，**不再改变 golden 的来源**。这张表不能拿来掩盖 imporc
的 bug——那等于把错误固化成标准。

## 新增用例

1. 在 `cases/` 加 `NNN_xxx.impor`
2. `-UpdateGolden` 生成 golden：stage1 与 stage2 输出逐字节一致才会落盘
3. 用校验模式跑一次确认全绿
4. **人眼读一遍新 golden**——双编译器互证只能保证"两个 stage 一致"，保证不了
   "两个 stage 一起错"。这是自举之后唯一必须靠人守的一关

## 现状

- 用例 145 个（含 2 个目录用例），golden 145 个，**全部已入库**。此前整个 `golden/` 目录从未进过
  版本库，干净 clone 上校验必然全挂（5.17.7 修）
- 另有 11 个错误用例在 `conformance/errors/`：比 rc 与报错文案，不参与 golden 生成
- 校验模式在 `PATH` 只剩 `C:\Windows\System32` 时实测 110/110，全程无 `python.exe`（120 秒）
- `-UpdateGolden` 也不再调用 Python：stage2 重建约 4 分钟，之后每例双编译
- 参照物例外 0 个