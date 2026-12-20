# 原生 CLI（红线①：主入口不再依赖 CPython）

`impor_native.exe` 是用 **Impor 自己写**、由 `imporc` 编出来的命令行入口。它覆盖的
子命令，从敲命令到产出 exe 的整条链路上都没有 CPython：

```
impor build foo.impor
  └─ impor_native.exe（Impor 源码 launcher/impor_cli.impor，tcc 编出的原生 exe）
      └─ impor/imporc.exe（C 后端自举编译器）
          └─ impor/tcc/win32/x86_64-win32-tcc.exe
              └─ foo.exe（独立可执行文件）
```

## 覆盖范围

| 子命令 | 状态 | 说明 |
| --- | --- | --- |
| `build <脚本> [-o 输出] [--quiet]` | 原生 | 产出 `<脚本名>.exe`，中间 C 文件留成 `<脚本名>.c` |
| `run <脚本> [-- 参数...]` | 原生 | 编译后立即运行，退出码透传，产物用完即删 |
| `check <脚本>` | 原生 | 试编译一次判「能不能编过」，产物与日志用完即删。**不做**类型/lint/导入检查 |
| `new <文件名> [--template script\|lib]` | 原生 | 写模板文件；输出与 Python 侧**逐字节一致**（含 CRLF）。`game`/`pkg` 模板仍在 Python 侧 |
| `fmt <文件> [--check] [-o 输出] [--indent N] [--max-line N]` | 原生 | 与 Python 侧 `impor/fmt.py` 同规则，输出**逐字节一致**；例外见下方「fmt 移植」 |
| `teach` / `teach N` / `teach N --write` / `teach grade N 文件` | 原生 | 12 课讲义、练习、答案全部内置；判题＝编译后跑一遍比输出 |
| `bench [--gate]` | 原生 | 只测 C 后端原生 exe（树遍历解释器在 CPython 侧，原生不测） |
| `lint <文件...>` | 原生 | **文本级**检查：`set` 目标未定义（错误）、未使用变量、未使用导入（提示）。`--style` / `--fix` 仍在 Python 侧 |
| `repl` | 原生 | 编译执行模式：每次输入把会话整段重编重跑，只显示新增输出；单条约 1–3 秒 |
| `pkg init [目录]` | 原生 | 生成项目骨架（`impor.toml` / `main.impor` / `lib/*_lib.impor`），骨架可直接 `impor build` 跑通 |
| `version` / `-V` / `--version` | 原生 | 读 `VERSION` 文件 + 打印 `imporc` 版本 |
| `doctor` | 原生 | 自检 imporc / c_runtime.c / tcc / VERSION 是否在位 |
| `help` / `-h` / `--help` | 原生 | 列出原生实现的命令，并指出其余命令仍在 Python 侧 |
| `lsp` `dap` `editor` `test` `mem` `wasm` `vm` `bench-spec` … | Python | 命中时明确报「仍在 Python 侧」，退出码 3 |

命中 Python 侧的命令不会静默失败，会打印：

```
impor: 子命令 lsp 仍在 Python 侧（需要 CPython）
       请用：py -3.11 -m impor lsp ...（在仓库根目录执行）
```

## 构建与重编

```powershell
# 在仓库根目录
impor\imporc.exe build launcher\impor_cli.impor -o impor_native.exe
```

`impor_native.exe` 会把 `impor/c_runtime.c` 内联进去（编译期读盘），**改运行库之后必须重编它**，
否则它内联的还是旧运行库。

`bootstrap/imporc_synonly.exe` 不能就地自举，要用上一代引导器（约 3.5 分钟）：

```powershell
# 工作目录里要有 impor\c_runtime.c 和 bootstrap\cc64.bat（路径含空格会让 cc64.bat 失败）
cd %TEMP%\at5174
...\Impor 5.17.0\bootstrap\imporc_prev5174b.exe build seed2.impor -o imporc_synonly.exe
```

## 接进启动链

- 仓库根 `impor.bat`：第 0 顺位尝试 `impor_native.exe`，命中 `build/run/check/new/version/help/doctor`
  直接走原生；否则按原顺序走 `ImporFast.exe` → `python -m impor` → `ImporPortable.exe`。
- PATH 入口 `...\Programs\Impor\bin\impor.cmd`：解析出仓库位置后同样第 0 顺位走原生。
- 想临时关掉：`set IMPOR_NO_NATIVE=1`。

两个批处理都是 **GBK + CRLF**。用 UTF-8 写进去会让 cmd 按 GBK 解码，注释里的中文被切碎后
半截当命令执行（症状是一堆 `'em' 不是内部或外部命令`，然后整段逻辑被跳过）。

命令行判断必须在**顶层**，不能包在 `call :sub` 里——`exit /b` 在子程序里只是返回调用点，
脚本会继续往下跑，原生和 Python 两条链就会都执行一遍（version 打印两遍就是这么来的）。

## `check` 的语义边界（别当 Python 的 `check` 用）

原生 `check` 是**前端闸门**，两条路：

| 条件 | 走法 | 单次耗时 |
| --- | --- | --- |
| 仓库里有 `bootstrap/imporc_synonly.exe` | 调它的 `check` 模式：预处理 + 扫描 + 转译，跑完就停 | **137 ms**（直调）/ **291 ms**（经原生 CLI） |
| 没有这个 exe，但 `impor/imporc.exe` 在（**v5.18.20 起的默认状况**） | 直调主编译器的 `check` 子命令，同样只跑前端 | **约 1,700 ms**（经原生 CLI，实测 `apps/impor_studio/app.impor`） |
| 两样都没有 | 退回老办法：真编一次，成功即删产物 | 1,838 ms |

synonly 已经不在树里了（编它要上一代引导器 + 3.5 分钟），所以 v5.18.20 把「主编译器的 `check`」补成第二顺位，
`impor check` 不再依赖一个可能丢失的旁支产物；代价是 137 ms → 约 1.7 s。退出码口径不变：前端过 = 0，报错 = 1。

它**不**做 Python 侧那四件套（语法 AST 检查 / 导入图 / lint / 类型推导）。

### parse-only 是怎么来的

`imporc` 原来是 `[run|build]` 两模式。第四段加了个 `check`：走完与 `build` 完全相同的前端
（`mi_expand_imports` → 剥头部 → `mi_brace_to_indent` → 预扫描登记函数 → `gen_block` 转译循环），
在「组装 C 源码」之前 `exit(0)` ——**不读 `c_runtime.c`、不拼 C 字符串、不调 `cc64.bat`、不产出任何文件**。

它是**同一份种子多编出来的一个 exe**（`bootstrap/imporc_synonly.exe`，1,156,608 字节，sha `FDA71B78F7BDDB49`），
不是另写一个解析器。所以语法口径天然一致。

为什么不直接替换 `impor/imporc.exe`：那个文件由另一条流水线在改（5.17.6 自举链），
在别人正在改的产品上覆盖编译器等于制造冲突。等那边收尾、照新种子重编一次，
`impor/imporc.exe check` 就自然有了，届时这个 synonly 可以删掉。

### 口径验证：check 与 build 判定对拍

`tests/kern` + `tests/sys` + `conformance/cases` 共 **142** 个样例，用
`imporc_synonly check` 与 `imporc build` 各判一次：**141 一致**，唯一不一致是
`tests/sys/s0_sum.impor`——`check` 通过、`build` 失败。

失败原因不是版本差异，是**编译器自己的 bug**（**已在 v5.17.7 修掉**，见下方「编译器修复」）：

```
out2.c:7506: error: 'g_const' undeclared
[cc64] bundled x86_64 tcc failed
运行错误: 第4103行: RuntimeError: filemv: 移动/重命名失败 [E1099]
```

顶层 `const N = 3` 前端收得下，转译出的 C 却引用了一个从未声明的 `g_const`。第二个毛病更麻烦：
tcc 失败后 `cc64.bat` 的退出码仍是 0，于是走到 `filemv` 抛 `E1099`，把真正的病因盖掉了。
前者已修；后者（`cc64.bat` 退出码）仍未动，是批处理地盘。

按现状，`check` 的准确说法是：**前端过了，不代表 C 层能过**。所以文案写「语法与转译」而不是「编译通过」。

## 编译器修复（v5.17.7：三处代码生成）

三条都是「前端收得下、C 产物编不过或直接崩」的同一类问题，改的是 `bootstrap/imporc.impor`：

| 现象 | 真因 | 修法 |
| --- | --- | --- |
| 闭包里 `set n = n + 1` → `'g_n' undeclared` | `set` 关键字分支只认「本层局部 / 全局」两档，漏了「捕获来的外层变量」，把 `n` 写成 `g_n` | 新增 `lv_ref(name)`：局部 `(*l_x)` → 捕获 `(*c_x)` → 全局 `g_x`，三条赋值路径（`set x`、`set x[i]`、`set x.p`）统一走它 |
| 顶层 `const N = 3` → `'g_const' undeclared` | 编译器根本不认识 `const/static/readonly`（Python 侧 parser 把它们归一成 scope="const" 的 Assign），`const` 被当成标识符表达式 | `gen_stmt` 新增一档，与 `var` 同构（只读约束留在解释器侧，C 产物只是不写回去） |
| `set d.n = 1`（字典）直接段错误 | 一律生成 `rt_objset(d.o, ...)`，但字典是 `V_DICT`，载荷是 `Arr*` 而不是 `Obj*` | 运行时新增 `rt_setattr(Val, name, v)`：`V_OBJ` → `rt_objset`，`V_DICT` → `rt_dict_set`，其余报错；读取侧 `rt_getattr` 本来就是分派的，写入侧补齐后读写对称 |

验证：`tests/sys/s0_sum.impor` 输出 5；闭包计数器输出 1、2 且两个实例互不影响；字典属性写 `{"n":2}` 写回 10；
类实例 `self.x` 写回 5、9；`lambda` 捕获顶层变量正常。

**回归**：`tests` + `examples` + `conformance` 共 253 个 `.impor` 用 `check` 全扫，失败集合与修前完全一致（29 个，
全是 `struct` / `raw { }` / C 风格花括号这类系统级语法，与本次改动无关）；`tests` 里 23 个能过 `check` 的文件做真实
C 构建，失败 2 个（`class P { }` + `from pt import P`，旧编译器同样失败）。

**自举不动点**：用新编译器编译它自己的源码得到一代（1,227,264 字节），再用一代编出二代（1,246,208），
二代编出三代（1,246,208），三代编出四代——**三、四代 sha 完全一致（`516B5C1918684527`）**，
说明代码生成已收敛，不再抖动。产物存为 `bootstrap/imporc_5177.exe`，并已装到 `impor/imporc.exe`
（旧版备份 `impor/imporc.exe.bak20261206`）。

## `fmt` 移植（550 行 Python → 约 760 行 Impor）

一开始判断「fmt 要完整解析器，搬不动」，读透 `impor/fmt.py` 后自己推翻了：它是**纯文本级**的——
`_format_inline` 是字符状态机（空格/运算符/字符串/注释），缩进靠逐行 token 扫描，不建 AST。
所以可以 1:1 移植，验收标准是「与 Python 侧输出逐字节相同」。

规则常量照抄：`_BIN_OPS`（`+ - * / % == != < <= > >= = += -= *= /= %= ? : -> |> || &&`）、
`_NO_SPACE_OPS`（`( ) [ ] { } , . !`）。Impor 里没有集合字面量，编码成 `~tok~` 拼接串，用 `strfind` 判成员。

### `asm` 块的语义回退

Python 的 `tokenize()` 遇到 `asm` 汇编块会抛 `ImporSyntaxError`，`_code_line_numbers` 捕获后返回 `{}`，
于是整篇**只做行内空格与行尾清理，完全不重排缩进**。移植版必须复现这个回退：
`f_has_asm()` 扫到 `asm` 开头的行，就把所有行的缩进层数打成 `-2`（不重排）。

### 两处性能坑（都是 O(n²)）

| 位置 | 原写法 | 真因 | 修法 |
| --- | --- | --- | --- |
| 切行 | 逐字符 `strcut(s, i, i+1)` 比前缀 | 每次 `strcut` 都从 0 扫到 i，162KB 的 `imporc.impor` 是 10¹⁰ 级 | 改用运行时内建 `split(s, sep)` |
| 换行归一 | 逐字符拼 `out` | 同上，还叠加逐字符字符串拼接 | `s.replace("\r\n","\n")` → `.replace("\r","\n")` |

修完 162KB 文件从「4 分钟没跑完」降到 **4.9 秒**；20KB 文件 0.43 秒；仓库里 99% 的脚本是几 KB，
单次约 100 ms。经 PATH 调 `impor fmt`（原生）617 ms，同样命令走 Python 链 2,309 ms。

### 逐字节对拍

`examples` + `tests` + `conformance` + `launcher` + `stdlib` 全部 `.impor`（**253** 个）双端各跑一遍、比 sha：
**252 一致，1 不一致**。

不一致的是 `launcher/impor_cli.impor`（CLI 自己），差异只有一处：

```
-var rrun = run_wait(q(rout) + rextra)      ← Python 侧输出（缩进被抹成 0）
+    var rrun = run_wait(q(rout) + rextra)  ← 原生输出（保持 4 空格）
```

这是 **Python 侧的 bug，不是移植偏差**：`if gcmd == "run"` 分支尾部（`rrun` / `remove(rout)` /
`rc1` / `exit(rrun)`）被 `_code_line_numbers` 判成第 0 层。成因是 Impor 的那个手写 `tokenize()`
在这段 `while` 内嵌 `if/else` 之后 DEDENT 多吐了一层，`indent_depth` 提前归零。
两份产物都能编过（Impor 允许顶层语句），但 Python 那份把这五行变成了**每次调用都会无条件执行的顶层代码**——
`impor build` / `impor help` 都会去跑一次 `run_wait`。所以这里**不复现**这个 bug，原生保持正确缩进。

其余坑：`strcut/len/ord` 是按字符而不是按字节；`arr_new` 不是内建，数组用 `var a = []` + `arrappend`；
链式调用 `expr.replace(...)` 报「无法识别的语句 [ . ]」，必须落到中间变量再调；`.impor` 源文件是 CRLF，
PowerShell 侧做文本替换前必须先把 `\r\n` 归一成 `\n`，否则 here-string 静默不命中。

## `teach` / `bench` / `lint` / `repl` / `pkg init` 移植（约 1,300 行 Impor）

这五个是「不依赖解释器、不依赖 WASM 后端」的那一半，所以先搬。数据全部内置：12 课正文与答案、
bench 负载源码、`impor.toml` 骨架都从 `impor/teach.py` 与 `impor/cli.py` 的常量导出，
用 `py -3.11` 脚本 dump 成 Impor 数组字面量（避免手写转义出错）。

| 命令 | 实现要点 |
| --- | --- |
| `teach` | 课程表（12 课）、单课讲义、`--write` 写练习/答案、`grade` 判题＝静默编译 + 跑 exe + 抓 stdout 逐行 `rstrip` 比对 |
| `bench` | 写 `BENCH_SCRIPT` 到临时文件 → 静默编译 → `monotonic()` 计时跑 exe；`--gate` 明确说明「gate.json 只定义解释器上限，原生 exe 无对应门槛」 |
| `lint` | 文本级三条规则：`set X` 而 X 从未声明 → 错误；`var` 声明但零次读取 → 提示；`import` 名字零次读取 → 提示。格式对齐 `{file}:{line}:{col} [错误\|警告\|提示] {msg}` |
| `repl` | 编译执行模式：会话累积，每次输入整段重跑，按「上次输出行数」做增量打印（状态留住、重复输出滤掉）；`if/while/def/class/try/match` 后自动续行 |
| `pkg init` | 生成 `impor.toml` / `main.impor` / `lib/<name>_lib.impor`，骨架实测能编能跑 |

实测：12 课答案 **11 课通过**；`bench` 编译 2.1–2.9 s、原生 exe 0.75–1.3 s；`lint` 四条样本全中；
`repl` 会话里 `var a=10; var b=20; print(a+b)` → `30`、`vars` 列出 a/b、`if a > 5` 块输出 `big`。

### 两处必须偏离 Python 模板

`pkg init` 不能照抄 Python 侧的两行：

1. 项目名用 `getcwd()` 取——`getenv("CD")` 在 C 产物里是空串，会把名字退化成 `_`，产出 `lib\__lib.impor`。
2. 入口写 `from lib.<name>_lib import greet` 而不是 `import x` + `x.greet()`——
   C 后端不支持「模块成员调用」，会报「不认识内建函数 greet」；`from … import` 会被展开，能跑。

### 第 12 课（闭包）现在过了

判题曾经报 `out2.c:8342: error: 'g_n' undeclared`，是**编译器 C 后端的闭包捕获缺口**
（与 `g_const` 未声明同一族）。v5.17.7 补齐 `lv_ref` 之后，12 课答案 **12/12 判题通过**。

## 还没搬的五个与它们的体量

`lint` 的 AST 版在 `impor/analysis.py`（1,014 行）、`repl` 的解释器在 `impor/interpreter.py`（3,858 行）、
`lsp` 982 行、`dap` 355 行、`wasm` 1,519 行、`vm`（`nvm.py`）1,196 行、
`editor` 7,252 行（Tk GUI，且**根本不是 CLI 子命令**，只出现在 doctor 的模块清单里）。
合计约 1.6 万行，全部绑定解释器或图形界面，属于红线①的下一段。

## 两个踩过的坑

| 现象 | 真因 | 修法 |
| --- | --- | --- |
| `proc_wait 的句柄无效` | 以为 `system()` 返回句柄；实际它阻塞执行并直接返回**子进程退出码** | `rc = system(cmd)`，`proc_wait` 只配 `proc_spawn` |
| 编译成功但 `C 后端不认识这个内建函数 "remove"` | `rt_builtin_call` 是按名字派发的**生成区**，重新生成会把我加的 `rt_host_std` 钩子抹掉 | 钩子写进 `bootstrap/gen_builtin_dispatch.py` 的 HEAD 模板，和 `rt_std_extra` 一样 |

## 已知边界

- `build` 只支持 `-o` / `--quiet`。Python 侧的 `--cc gcc`、`-O2`、`--target`、`--lib`、`--dll`
  等仍只在 Python CLI 上，请走 `py -3.11 -m impor build`。
- 编译仍是「子集模式」：能力边界由 `imporc` 决定，与原生 CLI 无关。
- `lint` 是文本级，没有 AST：不做类型推断、不做控制流分析，`--style` / `--fix` 不支持；
  变量读取判定按「整词出现次数」算，同名出现在字符串里不会算读取。
- `repl` 是编译执行模式，不是解释执行：每条输入都要重编整段会话（约 1–3 秒），
  且不支持在会话中间定义后再改签名；标准输入被重定向时按行读取，适合脚本化测试。
- `bench` 只测 C 后端：树遍历解释器与快速后端在 CPython 侧，`gate.json` 的阈值对原生 exe 无意义。
- `pkg` 只有 `init`；`install` / `remove` / `list` / `search` / `lock` / `check` / `upgrade` / `registry`
  仍走 Python，会明确打印后返回 3。
- 编辑器、LSP、DAP、`wasm`、`vm` 这些还没搬——合计约 1.6 万行，属于红线①的下一段。
- `run` 的产物名是 `<脚本名>__run.exe`；如果用户的程序自己不退出（服务进程），CLI 会一直等着。
- `fmt` 在 162KB 这种量级的文件上要 4.9 秒（Python 侧约 1.5 秒），几 KB 的脚本约 100 ms。
  慢的部分是缩进计算逐行 `strcut`，还没换成按行缓冲。
- **Python 侧 `fmt` 有 bug，原生这里不复现**：大文件里 `while` 内嵌 `if/else` 之后，
  `tokenize()` 多吐 DEDENT，`_code_line_numbers` 把整段函数体判成第 0 层。实测
  `py -3.11 -m impor fmt bootstrap/imporc.impor` 的产物编译失败
  （`cannot cast 'struct <anonymous>' to 'int'`），格式化前的原文件能编过。走原生 `fmt` 则正常。
  所以这次移植不能拿「和 Python 逐字节相同」当唯一标准——Python 那边有两个文件是错的。
## 更正：上一版这里写错了（2026-12-15 当晚重测）

本节原先写的是「原生后端三个能力缺口：没有 `args` / 没有 `getenv` / `system` 未实现」。
**这个判断是错的**，依据是 `ai/IMPOR-FOR-AI.md` 里那份「原生未实现」清单——清单本身过时了。

用 `imporc.exe build` 产物逐个实测，结果：

| 手册原本的断言 | 实测结论 |
|---|---|
| `args` `getenv` `system` `exit` `input` `expect` `filemkdir` `filelist` `filesize` 未实现 | **全部可用** |
| `pow` `sqrt` `open` 不存在 | **可用**（`pow(2,10)`→1024.0、`sqrt(16)`→4.0） |
| `float` `dict` `num` `is_num` `append` `zip` 不存在 | 确实不存在，调用即 E1099 |

代价是实打实的：检测报告生成器第一版把输入路径写死成 `const`，现场换个文件就得重编。
改成 `args()` 之后支持 `工具.exe 数据.csv 报告.html 批次A`，也支持把 csv 直接拖到 exe 图标上。
改动 8 行，能力差一整个档次。

### 两个仍然成立的真实限制（这两条是实测确认的，不是抄手册）

1. **`getenv("CD")` 在 C 产物里返回空串**。拿不到当前工作目录。
   要定位「exe 旁边」就用相对路径（双击时 cwd 就是 exe 目录），不要指望 `getenv`。
   `getenv("TEMP")`、`getenv("OS")` 这些系统变量正常。
2. **`expect` 的参数顺序是 `(实际, 期望)`**，不是 `(条件, 消息)`。
   写成后者会永远报「期望 xxx，实际 True」。

### 教训

文档里的能力声明必须附可复现的实测，否则会连续误导开发。
这一节至少误导过两轮：v2 嵌入时按「没有 system」绕路；工具开发时按「没有 args」写死常量。
以后任何「某内建不可用」的结论，都要带一条能跑的命令和它的真实输出。

## 文件类报错现在会说清「哪个文件、相对哪个目录、为什么」（v5.17.1）

改 `impor\c_runtime.c` 的三个运行时函数：`rt_fileread` / `rt_filewrite` / `rt_filewritebytes`。

### 为什么必须改

旧报错只有一句话：

```
运行错误: 第0行: RuntimeError: fileread: 无法打开文件 [E1099]
```

同一句话背后可能是四种完全不同的故障，使用者一个都分不出来：

1. 文件真的不存在
2. 相对路径算错了（cwd 不是他以为的那个目录）
3. 路径指到一个目录
4. 文件没权限 / 被别的程序锁着

而 `imporc.exe` 自己就踩在第 2 种上：它编译期靠相对路径读
`impor\c_runtime.c` 和 `impor\tcc\`，一旦 exe 被复制到仓库外面，
只会吐上面那句话——**连它想读什么都不会说**。

### 现在长什么样

四种场景实测：

```
相对路径不存在
  fileread: 无法打开文件 [路径: no_such.impor] [相对此目录: C:\...\err_probe] [原因: 文件或目录不存在, errno=2]

绝对路径不存在
  fileread: 无法打开文件 [路径: D:\que_meiyou_zhege\ghost.csv] [原因: 文件或目录不存在, errno=2]

路径是个目录
  fileread: 无法打开文件 [路径: C:\...\Temp\err_probe] [原因: 这是个目录，不是文件, errno=13]

filewrite 到不存在的目录
  filewrite: 无法写入文件 [路径: D:\no_such_dir\out.txt] [原因: 文件或目录不存在, errno=2]
```

两条设计取舍：

- **相对路径才打当前目录**。绝对路径再打一遍 cwd 是噪音。
- **目录要单独判**。Windows 上 `fopen` 一个目录返回 `EACCES(13)`，
  按 errno 猜会说成「没有权限」，误导性比原报错还强。改用
  `GetFileAttributesW` 查属性，是目录就直接说清楚。

### 顺带把 imporc 的「被搬走」变成可解释的

`bootstrap\imporc.impor` 在读运行库之前加了存在性检查：

```
[错误] 找不到编译器运行库 c_runtime.c

  想读的文件  : .\impor\c_runtime.c
  推算的仓库根: .
  exe 所在目录: C:\Users\...\Temp\outside_repo

  常见原因：imporc.exe 被复制到了仓库外面。
  imporc 不是单个文件就能跑的——它编译时要用仓库里的 impor/c_runtime.c
  作为产物运行库，还要用 impor/tcc/ 里的 C 编译器。

  处理办法：把 imporc.exe 放回 <仓库>\impor\ 目录下再执行；
            或者从仓库根目录用相对路径调用它。
```

### 重建链里修掉的一个真 bug

`tools\rebuild_imporc.impor` 的 `[3/4] 覆盖` 步骤原先只看 `copy` 返回码。
实际跑的时候出现过「编译完成」紧接着「覆盖失败，退出」——刚编出来的
`_rebuild.exe` 还被系统或杀软占用，`copy` 当场返回非 0，但新编译器其实好的。

改成：比对 `filesize` 是否真的一致，不一致就 `sleep(1)` 重试，最多 6 次；
仍然失败则打印可手动执行的 `copy /y` 命令。

### 这一节的实测命令

```powershell
# 造三种故障：相对路径 / 绝对路径 / 目录
imporc.exe build rd.impor -o rd.exe
.\rd.exe no_such.impor
.\rd.exe D:\que_meiyou_zhege\ghost.csv
.\rd.exe .

# 把编译器搬到仓库外，看它怎么解释
copy impor\imporc.exe $env:TEMP\outside_repo\
cd $env:TEMP\outside_repo
.\imporc.exe build h.impor -o h.exe
```

## 编译器现在能脱离仓库单独分发（v5.19 / 2026-12-15 深夜）

### 之前卡在哪

`imporc` 编译时按 `<仓库>\impor\...` 拼路径读两样东西：

- `c_runtime.c` —— 要拼进产物的 C 运行库
- `tcc\win32\x86_64-win32-tcc.exe` —— 把 C 编成 exe 的编译器

`ghome` 是从 `exedir()` 推出来的（exe 目录名是 `impor` 就取上一级，否则 `.`）。
于是只要把 exe 复制出去，两样都找不到，编译器等于只能活在仓库里。

### 改法：资源定位分层

新增 `find_res(sub, second)`，按「先 exe 旁边、再仓库」查：

```impor
def find_res(sub, second)
    var a = gexedir + "\\" + sub          # 独立包布局
    if fileexists(a)
        return a
    var b = ghome + "\\" + second + "\\" + sub   # 仓库布局
    if fileexists(b)
        return b
    return ""

var g_rtpath = find_res("c_runtime.c", "impor")
var g_tcc    = find_res("tcc\\win32\\x86_64-win32-tcc.exe", "impor")
var g_ccbat  = find_res("bootstrap\\cc64.bat", "")
```

四处调用点改成用这三个解析后的路径：`cc_cmd` 里选编译器、读运行库、
`.impsrc` 增量戳里记运行库大小、`--lib` 编 DLL 时调 tcc。

顺带去掉一个历史包袱：原来只有 `%LOCALAPPDATA%\Impor\cc_probe.txt`
写着 `tcc` 时才敢直接调 tcc，否则一律走 `cc64.bat`。独立包和全新机器上
都没有这个探测缓存，所以现在改成「tcc 在手边就直接用」。

`import` 的搜索链也加了一条 `<exe目录>/impor/<模块>`，这样从任意工作目录
调用编译器都能找到包内的 `std`，不要求 cwd 正好是包目录。

### 包长什么样

```
Impor编译器-5.17.1\
  imporc.exe              2,803,712 字节
  c_runtime.c               386,895 字节
  读我.txt
  tcc\win32\                1.6 MB（99 文件，核心是 tcc.exe / libtcc.dll）
  impor\std\                0.26 MB（60 文件）
```

压缩后 **1,441,967 字节（1.4 MB）**，解压 4.93 MB / 162 文件。

一条命令出包：

```powershell
pwsh -File tools\pack_compiler.ps1 -Version 5.17.1
```

脚本会做四道检查：必需文件齐全 → 打包目录无源码泄漏 → **隔离目录 + 裸 PATH
真编一个 hello 并运行** → 记录 SHA-256。试跑不过就直接失败，不给包。

### 实测（裸 PATH = 只有 System32，全机无 Python）

| 场景 | 结果 |
|---|---|
| 包目录里编 hello | ✓ 396,288 字节，输出 `pack ok: 42` |
| 用 `use std.text` / `use std.mathx` | ✓ `upper` / `trim` / `join` / `gcd` / `fact` 全对 |
| 从完全无关的目录调用编译器 | ✓ 编译与运行都正常 |
| 编真实工具（检测报告生成器，约 500 行） | ✓ 647 ms → 629,248 字节，跑出 7,454 字节报告 |

### 仍然成立的三条限制

1. **产物依赖 `msvcrt.dll` + `kernel32.dll`**，这是 Windows 自带的，不算外部依赖。
   但也不是「零依赖静态链接」——真要静态链接得换编译器。
2. **`std` 只有包内那 60 个模块**。用户自己的 `import foo` 走脚本同目录和 cwd，
   想加第三方模块就放在脚本旁边。
3. **一份 tcc 0.9.27（2013 年的版本）**。它编得动现在的 `c_runtime.c`，
   但 C 标准支持停在 C99 的一部分。想用新语法就得换 tcc 或接 clang。

### 对外可以说的一句话

> Impor 编译器是一个 1.4 MB 的压缩包，解压后不需要安装任何东西，
> 直接把 Impor 源码编译成独立 exe。目标机器不需要 Python、不需要 .NET、
> 不需要 Visual Studio。