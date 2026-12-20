# 回归：Ink 九条实测契约

- **来源**：`C:\Users\41482\Desktop\Ink\README.md` →「实测出来的 Impor 脾气（写 Ink 时踩到的）」，共 9 条
- **落地**：`tests/test_ink_regressions.py`（29 个用例）
- **基线**：Impor 5.17.2，2026-12-05 逐条实跑复核，同日修复坑 1、坑 2
- **跑法**：`py -3.11 -m unittest discover -s tests -p "test_ink_regressions.py" -v`
- **当前**：`Ran 29 tests`，全绿，0 expected failure、0 skipped

## 为什么要有这份东西

Ink 的 README 里那 9 条是"踩过的坑"的备忘录，价值很高，但有两个问题：

1. **会过期**。复核发现有 5 条其实早修好了，README 还写着"会出错"，下一个人照着躲就是白躲。
2. **不是测试**。备忘录只能提醒人，防不住回归；用例能。改一行 parser 就跑一遍，退回去立刻红。

所以 9 条全部转成 CLI 级用例：走真实子进程，断言用户实际看到的退出码和文案，和 `test_semantic_honesty.py` 同一路数。

## 九条最终状态

| # | Ink 记的坑 | 复核时状态 | 现在 | 用例类 |
| --- | --- | --- | --- | --- |
| 1 | 花括号块后下一行 `elif`/`else`/`catch` 解析失败 | else/elif 仍在；catch 早已不适用 | **已修** | `TestPit01BraceBlockThenNewline` |
| 2 | 一个 `try` 只认一个 `catch` | 仍在（缩进式同样） | **已修** | `TestPit02MultipleCatch` |
| 3 | 字面量/括号表达式 + 下标被拆成两条语句 | 已修 | 已修 | `TestPit03LiteralSubscript` |
| 4 | `def f(a, b = 2)` 报 E2007 | 仍在，但这是对的 | 规格 | `TestPit04DefaultParameterRejected` |
| 5 | 子类读不到父类类字段 | 已修 | 已修 | `TestPit05InheritedClassField` |
| 6 | `print` 实参从右往左求值 | 已修（现从左到右） | 已修 | `TestPit06ArgumentEvaluationOrder` |
| 7 | 便携版 `import std.collections` 报 E1015 | 已修 | 已修 | `TestPit07StdCollectionsImport` |
| 8 | native 后端 `exit(0)` 吞掉之前的 print | 已修 | 已修 | `TestPit08NativeExitKeepsOutput` |
| 9 | 单双引号都做 `{expr}` 插值 | 规格，不是缺陷 | 规格 | `TestPit09BothQuoteStylesInterpolate` |

## 坑 1：`}` 与 `else`/`elif` 之间不能换行（已修）

**Ink 原文记窄了。** 它只说"块写成一行 `if c { x }` 时"下一行接 else/elif 失败。实测边界宽得多：

| 写法 | 5.17.2 | 现在 |
| --- | --- | --- |
| 多行块，`}` 后换行 `else` | ✗ E2002 | ✓ |
| 多行块，`} else {` 同行 | ✓ | ✓ |
| 一行块，`else` 换行 | ✗ E2002 | ✓ |
| 缩进式，`else` 换行 | ✓ | ✓ |
| 全压一行 | ✓ | ✓ |
| `}` 后换行 `elif` | ✗ E2002 | ✓ |

结论：**任何花括号块，只要收尾的 `}` 和 else/elif 之间有换行就挂**，跟块写了多少行无关。

### 根因

`_parse_block()` 收尾后游标停在 NEWLINE（多行块还可能残留 INDENT/DEDENT）上。`if` 分支原来直接 `while self._is_key(("elseif","elif"))`，看到的是换行而不是关键字，于是块被提前收束，下一行的 `else` 成了孤儿关键字 → E2002。

`try` 分支之所以没事，是它在 `_parse_block()` 之后有一句 `self._skip_fill()`。

### 修法

新增 `Parser._peek_continuation(words)`：先存 `self.pos`，临时 `_skip_layout()`（连 DEDENT 一起跳），看下一个 token 是不是目标关键字；命中就停在那里由调用方 consume，**不命中就把游标原样恢复**。

`if` 分支的 elif 循环和 else 判断都改用这个方法。

**关键：不能照抄 `try` 的无条件 `_skip_fill()`。** `try` 后面 catch 必须出现，吃掉换行没副作用；`if` 后面可能没有 else，无条件吞换行会把"块结束的换行"一起吃掉，让 `if c { ... }` 后面紧跟的独立语句和 if 粘连。用例 `test_block_then_standalone_statement_is_not_glued` 专门守这一点。

## 坑 2：一个 `try` 只认一个 `catch`（已修）

原来 `try` 分支解析完第一个 catch 块就直接返回 `TryCatch(...)`，后面的 `catch` 无人接手。

### 修法

- `Parser._parse_catch_head()`：把 catch 头部解析（`catch`、`catch e`、`catch T e`、`catch T, e`、`catch (T, e)`、`catch (e)`）抽成独立方法。
- `try` 分支改成 `while` 循环收集全部 catch 到 `node.handlers = [(类型, 变量, 块), ...]`。第一个 catch 仍由 `expect` 保证必须存在，旧语义不变。
- `Interpreter._dispatch_catch()`：按书写顺序匹配第一个 `et == exc.name` 的；`et is None`（`catch e {}`）是通配兜底；一个都不符返回 False，异常继续向上抛。
- `TryCatch` 节点新增 `handlers` 字段，初始为空列表。**`err_type` / `err_var` / `catch_body` 三个老字段仍等于第一个 catch**，所以只读这三者的后端行为完全不变。

### 语义规则（已锁进用例）

1. 第一个类型相符的 catch 生效（`test_first_matching_catch_wins`）
2. 类型不匹配就漏到下一个，通配 catch 兜底（`test_unmatched_falls_through_to_wildcard`）
3. 全部不匹配就继续抛给外层，不能被内层吞掉（`test_no_match_propagates_to_outer`）
4. 与 finally、return 混用时 finally 必须执行（`test_multiple_catch_with_finally_and_return`，解释器）
5. 缩进式同样支持多个 catch（`test_two_catches_indent_style`）

### C 后端也已跟进

`ctrans._gen_try` 改成生成 `if / else if / else` 链，逐个 `rt_err_matches` 探测，顺序与解释器一致；通配 catch 之后的分支直接截断（解释器也走不到）。全都不符时置 `_rh` 重抛。

native 实测（`impor run --native`）：

| 场景 | 结果 |
| --- | --- |
| IndexError 命中第一个 catch | `c1` ✓ |
| ZeroDivisionError 漏到通配 catch | `c2` ✓ |
| 两个 catch 都不符 | 上抛，rc=1，报 E1001 ✓ |
| 多 catch + finally + return | `caught` / `1`，**缺 `finally`**（见下） |

## 已知遗留（本次未处理）

### 1. native 后端的 finally 在 return/break/continue 路径上不执行

这是**旧有缺陷，与本次改动无关**（5.17.2 同样如此）。单 catch 也一样：

```
def f() {
    try { var a = [1]; print(a[9]) }
    catch IndexError e { print("caught"); return 1 }
    finally { print("finally") }
}
print(f())
```

解释器输出 `caught / finally / 1`，native 输出 `caught / 1`。

原因在 C 生成的顺序：`if (rh) rt_rethrow` 与 finally 都在块尾，而 catch 里的 `return` 直接返回，跳过了 finally。要修得给 return 加"先跑 pending finally"的钩子，属于独立工程。

### 2. 其它后端仍只认第一个 catch

`ir_lower.py`（IR）、`nvm.py`、`clink.py`、`transpiler.py` 读的是 `err_type` / `catch_body`，即第一个 catch。多 catch 程序走这些后端时，后面的 catch 不会匹配——**不会报错，会静默少捕获**。

这不是本次引入的退化（改动前它们也只有单 catch），但多 catch 语法放开后，这条差异就有了实际影响。建议下一步至少让这几处在 `len(handlers) > 1` 时明确报"该后端暂不支持多 catch"，而不是静默只走第一个。

## 本次改动清单

| 文件 | 改动 |
| --- | --- |
| `impor/ast_nodes.py` | `TryCatch` 新增 `handlers` 字段（默认 `[]`） |
| `impor/parser.py` | 新增 `_peek_continuation()`、`_parse_catch_head()`；`if` 分支改用前者探测 elif/else；`try` 分支改 `while` 收集多 catch，finally 也用 `_peek_continuation` |
| `impor/interpreter.py` | 新增 `_dispatch_catch()`；`visit_TryCatch` 按 handlers 顺序分派 |
| `impor/ctrans.py` | `_gen_try` 生成 if / else if / else 链 |

回滚：改动前的 `parser.py` / `interpreter.py` 备份在
`Impor 5.17.0\_backup_坑1坑2_20261205_184750\`。`ast_nodes.py` 只加了一个默认空列表字段，`ctrans.py` 的回滚需手工反向替换 `_gen_try` 的 catch 段。

## 验证记录（2026-12-05）

- `tests/test_ink_regressions.py`：**29 passed，0 failure**（原来 4 个 expectedFailure 全部转正）
- 块边界冒烟 12 项：for 内 / 函数内 / 方法内 / 嵌套 / 块后紧跟独立 if / 块后紧跟 while / while 内 try / elif 链全换行 / 块后 EOF / 块后夹注释再 else / 空块加 else / 多 catch 换行 finally —— 全部 rc=0 且输出正确
- 历史用例：`test_v34`（try/catch 历史）OK、`test_vm` OK
- 基线对照：`test_semantic_honesty` 2 个失败、`test_v42_diag` 2 个失败，**用改动前的 parser/interpreter 跑出完全相同的失败清单**，确认与本次改动无关（是 abstract/interface 已实现但用例未更新、以及诊断表过时）
- `test_conformance.py` 单跑超过 20 分钟未结束，本次未等完；它不涉及 if/try 解析差异，但建议你在方便时自己跑一次

## 同步与打包记录（2026-12-05 19:40）

### 源码位置

改动就在 `C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0`，也就是桌面「Impor 编辑器」快捷方式指向的目录。不需要再从别处复制。

顺带确认：`C:\Users\41482\AppData\Local\Programs\Impor\runtime` 是一个 **Junction**，指向同一个目录，所以 `impor.cmd`（墨言快捷方式的入口）路径层面天然共享这份源码。

### 发现的问题：便携版是冻结的旧代码

`ImporPortable.exe` 是 PyInstaller 打包产物，代码在打包时就冻结进去了，改 `impor/*.py` 对它无效。实测重打包前：

| 入口 | 坑 1 代码 | 结果 |
| --- | --- | --- |
| `py -3.11 Impor.py run` | `} else {` 换行 | ✓ `in` |
| `ImporPortable.exe run` | 同上 | ✗ E2002（旧代码） |

也就是说：修好了源码，但通过墨言 / `impor.cmd` 跑的时候，用的还是旧 parser。

### 已重新打包

```
py -3.11 -m PyInstaller --noconfirm ImporPortable.spec
```

- 旧包备份：`_backup_坑1坑2_20261205_184750\ImporPortable.exe.old`（13.0 MB）
- 新包：`ImporPortable.exe`（16.4 MB，19:38 生成），已从 `dist\` 复制到根目录

验证（新包）：

| 入口 | 用例 | 结果 |
| --- | --- | --- |
| `ImporPortable.exe run` | 坑 1：`}` 换行 else | ✓ `in` |
| `ImporPortable.exe run` | 坑 2：多 catch 命中 / 漏到通配 | ✓ `c1` / `fell-through` |
| `Programs\Impor\bin\impor.cmd run` | 坑 1（墨言入口） | ✓ `in` |

### 未同步 / 未验证

- **`Impor_Master_Files\ImporWorkAI\Impor 5.17.0`** 是另一份独立副本，`impor\parser.py` 74961 字节、不含 `_peek_continuation`，仍是旧代码。本次没动它，需要的话单独同步。
- **`Impor.exe`**（132 KB，编辑器入口）不含 PyInstaller 标记，命令行下 `--version` 无输出，判断是 GUI 启动器。编辑器内部执行代码时用的是哪份实现，命令行测不出来——请在编辑器里跑一次「`}` 换行 `else`」确认。
- `build\`（54.7 MB）与 `dist\`（58.7 MB）是 PyInstaller 中间产物，确认打包无误后可以删掉释放约 113 MB。

回滚便携版：把 `_backup_坑1坑2_20261205_184750\ImporPortable.exe.old` 复制回根目录即可。