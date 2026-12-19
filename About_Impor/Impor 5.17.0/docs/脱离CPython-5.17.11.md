# 完全脱离 CPython（Impor 5.17.11）

## 一句话结论

写代码、编译、运行、跑测试、查文档、装全局命令——这条链上所有默认入口现在都只用
**Impor 自己写的 exe + 随包 tcc**。CPython 不再是任何默认路径的前置条件。

链条是：

```
impor.exe（Impor 自写，源码 launcher/impor_cli.impor）
    → imporc.exe（Impor 自写，源码 bootstrap/imporc.impor）
        → 随包 tcc（x86_64-win32-tcc）
            → 产物 exe（只依赖系统 DLL）
```

---

## 1. 之前到底依赖在哪（审计）

审计范围：`About_Impor\Impor 5.17.0` 整个目录。

| 入口 / 资产 | 之前的情况 | 现在 |
|---|---|---|
| `impor.bat` 默认路径 | 已走 `impor_native.exe` | ✅ 原生（`set IMPOR_SOURCE=1` 才走 Python，仅作对照） |
| `开始这里.bat` | 已走 `impor_native.exe` | ✅ 原生 |
| `impor <子命令>` 19 个后端子命令 | `py -3.11 -m impor <子命令>` | ✅ 全部原生接管（见 §2.2） |
| `install.bat` | `pip install -e .`，要求 Python 3.8+ | ✅ 纯原生安装（见 §2.3） |
| 编译器自举 `bootstrap/rebuild_imporc.py` | 需要 CPython + `_setstack.py` 打补丁 | ✅ 纯 Impor 自举（见 §3.3） |
| `impor/` 包 | 97 个 `.py`，73,554 行，3.25 MB（参考实现 + 旧工具链） | ⚠️ 保留，但不在任何默认入口上 |
| `tests/` | 96 个 `.py` 测试 | ⚠️ 保留；原生一致性测试改走 `impor test` |
| `Impor编辑器.exe` | 44 MB，PyInstaller 打包，内嵌 CPython | ❌ 仍在，见 §4 |
| `ImporPortable.exe` | 13.2 MB，同上 | ❌ 仍在，见 §4 |
| `dist/impor.pyz` | 1.9 MB 纯 Python zipapp | ❌ 仍在，见 §4 |
| `dist/srv_pack.exe` | 8.5 MB，PyInstaller | ❌ 仍在，见 §4 |

关键点：**语言本身（编译 + 运行）早就脱离 CPython 了**，卡住的是「工具链的其余部分」和
「编译器没法从源码重建自己」这两块。

---

## 2. 这次改了什么

### 2.1 编译器：三个真 Bug

**Bug 1｜插值误伤普通字符串**

5.17.5 加的字符串插值在源码文本层把 `"...{expr}..."` 改写成拼接表达式。
但它的「这段像不像表达式」判据太松：`"字典用 {键: 值}"` 里的 `{键: 值}` 会被当成
插值去解析，直接报

```
第 14 行: 期望 ) 实际 :
第 14 行: 数组字面量需要 ]
```

修法：`mi_bare_colon()` —— 插值段里出现**顶层冒号**（不在 `[] ()` 之内）就判定为普通文本。

**Bug 2｜空内容与非表达式开头**

`"~{~}~"`、`"{"`、`"asm{"` 这类把花括号当数据的字符串会被当成「插值空表达式」。
修法：`mi_expr_start()` —— 内容为空、或首字符不是「表达式开头」（标识符字符、
`(`、`[`、`-`、`!`、引号）就原样保留。

> 这两条一起，正好覆盖 `conformance/cases/141_interp_guard.impor` 的契约：
> `"font: {Segoe UI} 9"` 原样输出，`"n = {n}"` 正常插值。

**Bug 3｜自举时 O(n²) 拼接导致内存爆**

旧的 `mi_interp()` 逐字符重建整个源文件：

```
while i < n
    set res = res + c     # 每次拼接都复制整串
```

编译 187 KB 的 `imporc.impor` 自身时，这是十几亿次字节拷贝，最终
`MemoryError [E1013]`。这就是「自举重建只能退回 CPython」的真正原因
（`bootstrap/rebuild_imporc.py` 因此依赖 `python` + `_setstack.py`）。

修法：改成**分段切片**——只在真正遇到含 `{` 的字面量时落一段 `strcut` 切片，
其余部分一次带过。总拷贝量从 O(n²) 降到 O(源码长度 × 片段数)。

### 2.2 CLI：19 个子命令原生接管

新增（都在 `launcher/impor_cli.impor` 里，纯 Impor）：

| 子命令 | 做法 |
|---|---|
| `test` / `conformance` | 遍历 `conformance/cases/*.impor`，逐个 `imporc build` → 运行 → 与 `conformance/golden/*.txt` 逐行比对；支持 `过滤词`、`--list`、`--limit N`、`--keep` |
| `compile` | 编译；`--c` 保留中间 C 并打印路径 |
| `ir` | 编译后打印生成的 C（`--head N` 控制行数） |
| `explain` | 从 `docs/errors.md` 抓对应错误码条目 |
| `doc` | 文档索引；`doc 关键词` 在 README + `docs/*.md` 里全文检索 |
| `check-imports` | 文本级检查 `import "路径"` 与 `from a.b import c` 的模块是否存在 |
| `editor` | 拉起纯 Impor 的 `build/tui_editor.exe`（393 KB，非 PyInstaller） |
| `native build` | 等价 `build`（原生后端就是 imporc） |

同时：
- `impor help` 里「仍在 Python 侧」整段删除，改成原生能力清单
- `impor lint --style/--fix` 不再提示「请用 py -3.11」
- `impor pkg` 子命令改为说明「原生只做了 init，依赖放 lib/」
- 残留的旧子命令名（`lsp`、`dap`、`wasm`、`serve`、`vm`、`opt`、`bench-spec`…）
  统一走 `nc_report()`：明确说「原生管线不提供」，并给出替代命令，**不再指向 CPython**

### 2.3 安装：从 pip 改成纯原生

`install.bat` 原来：

```bat
py -3 -m pip install -e . --no-build-isolation
```

现在：调用 `tools/install_native.ps1`
1. 若 `impor_native.exe` 不存在，先用 `impor\imporc.exe` 现场生成
2. 在 `%LOCALAPPDATA%\Impor\bin\impor.cmd` 写一个转发脚本
3. `install.bat --path` 才改用户 PATH（默认不动系统设置）

### 2.4 顺带修的兼容问题

插值「接管」了 `{}` 之后，两处本来靠花括号当数据的代码必须改写法：

- `pkg init` 模板里的 `{name}` → `@NAME@`（`PKGTOML` / `PKGMAIN` / `PKGLIB` + 两处 `replace`）
- `f_noset()` / `f_unset()` 里的 `{~}` 改成 `"{" + ob + "~" + cb`，用变量拼

这两处不改的话，`impor pkg init` 生成的项目会是错的（`{name}` 会被当变量去插值）。

---

## 3. 验证

### 3.1 编译器行为探针

用 `bootstrap\imporc_517a.exe` 编译并运行：

| 源码 | 期望 | 实际 |
|---|---|---|
| `print("v={n}")`（n=7） | `v=7` | `v=7` ✅ |
| `print("字典用 {键: 值} 的写法")` | 原样 | 原样 ✅ |
| `print("~{~}~")` | 原样 | `~{~}~` ✅ |
| `print("{{n}}")` | 原样（契约） | `{{n}}` ✅ |
| `"{name}".replace("{name}", "ok")` | `ok` | `ok` ✅ |

### 3.2 一致性用例

`impor test`（原生运行器，143 条用例逐条编译 → 运行 → 与 `conformance/golden` 逐行比对）：

```
用例 143 个：通过 143，输出不一致 0，编译失败 0，缺基准 0
耗时 375700 ms
```

单条约 2.6 秒（其中编译 ~1.5 秒、进程创建 ~1 秒；这台机器每次进程启动都要过一遍
Windows Defender，是主要开销）。这一轮跑的是收敛后的自举编译器（517c），比第一轮
用 517a 跑出的 `628700 ms` 快了约 40%。

### 3.3 自举：不靠 CPython 重建编译器

编译器 `bootstrap/imporc.impor`（约 190 KB，4658 行）由它自己编译，不用 CPython。
链条是：517a → 517b → 517c → 517d，每一代都是「上一代编译器编译同一份源码」：

| 代 | 由谁编译 | 大小 | SHA256 前 12 位 |
|---|---|---|---|
| 517b | 517a（改声明顺序之前的那代） | 1,365,504 B | `B3340942EAEA` |
| 517c | 517b | 1,365,504 B | `D6BD8769908D` |
| 517d | 517c | 1,365,504 B | `D6BD8769908D` ★ |

**517c 与 517d 逐字节完全相同，生成的 C 文件也完全相同**（704,323 B，hash `8CBD7B705077`），
即编译器已经收敛（fixpoint）：从这一代起，无论重建多少次，产物都不再变化。

517b 与 517c 曾有 628 字节差异，原因是 517b 由「改声明顺序之前」的 517a 生成，C 里字符串
常量池少一个字符，后续所有 `lea reg,[rip+disp]` 的偏移整体 +1。同一代编译器之间没有这个差异，
所以这不是缺陷。

两个自举工具都用 Impor 重写好了，全程不经过 CPython：

| 工具 | 作用 | 耗时 |
|---|---|---|
| `tools/rebuild_imporc.impor` | 用当前编译器重建 `impor/imporc.exe`，旧文件备份成 `bootstrap/imporc_prev.exe`，并同步 `arg_script.impor` | 约 8 分钟 |
| `tools/fixpoint.impor` | 连编三轮并逐字节比对第 2/3 轮产物，判定是否收敛 | 约 24 分钟 |

跑法：`impor_native.exe run tools/rebuild_imporc.impor`

### 3.4 实测记录

| 项目 | 数字 |
|---|---|
| 编译器源码 | `bootstrap/imporc.impor`，190 KB / 4658 行 |
| 一轮自举耗时 | 496.7 s（517a→517b）、477.6 s（517c→517d） |
| 峰值内存 | 约 4.1 GB（修插值前是 `MemoryError [E1013]`，改分段切片后不再爆） |
| 产物大小 | 1,365,504 B（三代相同） |
| 生成的 C | 704,323 B / hash `8CBD7B705077`（517b 与 517c 出的完全一致） |
| 一致性用例 | 143 / 143 通过，375,700 ms |
| 入口自检 | `impor.bat version` 输出原生 CLI + `imporc v5.17`；`impor run examples/quickstart/hello.impor` 正常输出 |

---

## 4. 物理资产：已经搬走了

5.17.11 收尾时做了一次「物理去 Python」：**514 个 .py（7.39 MB）全部移入
`_archive_python/`，目录结构原样保留，清单见 `_archive_python/MANIFEST.txt`**。
PyInstaller 产物也一起搬进去了（`_archive_python/_bin/`）：

| 项 | 大小 | 去向 |
|---|---|---|
| `Impor编辑器.exe` | 44 MB | → `_archive_python/_bin/` |
| `ImporPortable.exe` | 13.2 MB | → `_archive_python/_bin/` |
| `dist/impor.pyz` | 1.9 MB | → `_archive_python/_bin/` |
| `dist/srv_pack.exe` | 8.5 MB | → `_archive_python/_bin/` |
| `impor/` 97 个 .py（73,554 行） | 3.25 MB | → `_archive_python/impor/` |
| `tests/` 96 个 .py | — | → `_archive_python/tests/` |
| `dist/_pyz_src/` 90 个 .py | — | → `_archive_python/dist/_pyz_src/` |
| `tools/` 80 个 .py | — | → `_archive_python/tools/` |
| `selfhost/n64_*` 103 个 .py | — | → `_archive_python/selfhost/` |

搬完之后，除了 `_backup_*` 历史备份目录，**仓库里已经没有活着的 .py**；`impor/` 目录本身还在，
因为 `c_runtime.c`、`std/*.impor`、随包 tcc 都在里面，只是 .py 被清空了。

真正被替换（而不是归档）的少数工具，已用 Impor 重写：

| 原来 | 现在 | 说明 |
|---|---|---|
| `bootstrap/rebuild_imporc.py` + `bootstrap/_setstack.py` | `tools/rebuild_imporc.impor` | 重建编译器 + 备份 + 同步 `arg_script.impor` |
| `tools/selfhost_fixpoint.py`、`bootstrap/selfhost_check.py` | `tools/fixpoint.impor` | 连编三轮、逐字节判收敛 |

调用点也清干净了（原先会在运行时拉起 CPython 的 4 处）：

| 文件 | 改动 |
|---|---|
| `apps/impor_focus/运行专注计时器.bat` | `python ..\..\Impor.py run` → `..\..\impor_native.exe run` |
| `examples/c_abi/build.bat` | 删掉 python 分支；原生管线不出 DLL，改为明确提示需要预置 `lib.dll` |
| `apps/impor_httpd/verify.impor` 第 157 行 | `proc.spawn("python Impor.py run ...")` → `"impor_native.exe run ..."` |
| `apps/impor_httpd/features_selftest.impor` 第 179 行 | 同上 |

仍未原生化的只剩两件，都是独立工程，不影响写代码/跑代码/测代码/改编译器：

| 项 | 性质 | 建议 |
|---|---|---|
| `lsp` / `dap` | 需要长驻进程的 JSON-RPC 服务 | 原生重写，属独立工程 |
| 共享库（`--lib` 产出 .dll） | 编译器目前只产出 .exe | 想用 C ABI 就得补这一块 |

一句话：**默认路径零 CPython，物理资产也已清空**；剩下的都是「还没实现的功能」，
不是「偷偷依赖 Python」。

---

## 5. 怎么用（装完即用）

```bat
install.bat            :: 或 install.bat --path 顺手写 PATH
impor run 脚本.impor
impor build 脚本.impor -o 程序.exe
impor test             :: 跑一致性用例
impor test 138         :: 只跑带 138 的
impor ir 脚本.impor    :: 看生成的 C
impor explain E1001
impor doc 插值
impor editor 脚本.impor
```

全程不需要 Python。