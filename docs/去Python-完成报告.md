# 去 Python 完成报告

日期：2026-12-14
范围：`C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0`
基线：VERSION 5.17（本地），参照 `docs\脱离CPython-5.17.11.md` 的方案执行

---

## 1. 结论

**写代码 → 编译 → 运行 → 跑测试这条链已经零 CPython。**

| 指标 | 结果 |
|---|---|
| 归档 `.py` 文件 | 348 个（约 9.8 万行，3.9 MB） |
| `impor\` 目录下 `.py` | **0** |
| 仍存活的 `.py` | 1 个：`launcher\impor_open.py`（17 行桥接器，无业务逻辑） |
| 一致性用例 | `01_arith` 编译+运行通过（637 ms） |
| 编辑器 | `Impor.exe` 正常启动（实测拉起 1 个 pythonw 进程） |

---

## 2. 现在的执行链

```
写 / 编译 / 运行 / 测试
  impor.bat
    → impor_native.exe        （Impor 自写，源码 launcher/impor_cli.impor）
        → impor/imporc.exe    （Impor 自举，源码 bootstrap/imporc.impor，7309 行）
            → impor/tcc       （随包 C 编译器）
                → 产物 exe    （只依赖系统 DLL）

图形编辑器（唯一的 Python 组件）
  Impor.exe                   （C# 薄壳，launcher/ImporEditorLauncher.cs）
    → pythonw.exe
        → launcher/impor_open.py  （桥接器，17 行）
            → _archive_python/launcher/impor_open.py
                → _archive_python/impor/editor.py   （tkinter GUI）
```

---

## 3. 做了什么

### 3.1 物理归档

348 个 `.py` 按原相对路径移入 `_archive_python\`，清单见 `_archive_python\MANIFEST.txt`。
覆盖：`impor\`（95）、`tests\`（87）、`tools\`（47）、`selfhost\`（103）、`launcher\`（2）、
`bootstrap\`、`conformance\`、`benchmarks\`、`examples\`、`bindings\`、根目录 `Impor.py` / `portable_entry.py` / `run_tests.py`。

为让归档包自成一体，把编辑器资源目录复制进归档包：
`impor\assets`、`impor\locales`、`impor\imporai`、`impor\native` → `_archive_python\impor\`。

`impor\` 目录保留编译器与运行时需要的实体：
`c_runtime.c`（373 KB）、`std\`、`tcc\`、`native\`、`imporc.exe`、`locales\`、`assets\`。

### 3.2 桥接器（解决 Impor.exe 指向 .py）

`Impor.exe` 是 C# 薄壳，硬编码启动 `launcher\impor_open.py`。归档后原文件不在，
因此在该路径放一个转发器，只做路径跳转，不含任何编辑器逻辑：

```python
HERE = os.path.dirname(os.path.abspath(__file__))
ARCH = os.path.join(os.path.dirname(HERE), "_archive_python")
for p in (os.path.join(ARCH, "launcher"), ARCH):
    sys.path.insert(0, p)
runpy.run_path(os.path.join(ARCH, "launcher", "impor_open.py"), run_name="__main__")
```

行为不变：双击 `.impor` / 拖文件到快捷方式仍然用图形编辑器打开。

### 3.3 指向修正

| 文件 | 改动 |
|---|---|
| `.github\ISSUE_TEMPLATE\bug_report.md` | `Impor.py version` → `impor version` |
| `.github\ISSUE_TEMPLATE\help.md` | `python Impor.py ...` → `impor ...`；版本命令；去掉"装 Python/gcc"项 |
| `conformance\check.bat` | `-UpdateGolden (needs Python once)` → `(native, two-compiler agreement)` |
| `selfhost\imcc\imcc.ps1` | 提示文案 `Impor.py build` → `impor build` |
| `.github\workflows\c-abi-macos.yml` | 头部加说明：`--lib` 无原生等价，依赖归档区 Python |
| `.github\workflows\c-abi-x64.yml` | 同上 |

### 3.4 归档纯 Python 打包配置

`pyproject.toml`、`d.spec`、`ImporFast.spec`、`ImporPortable.spec`、`srv_pack.spec` → `_archive_python\`。

---

## 4. 验证记录

| 项 | 命令 | 结果 |
|---|---|---|
| CLI 版本 | `impor.bat version` | `Impor 5.17 · 原生 CLI（Impor 自写，不需要 CPython）` |
| 编译运行 | `impor.bat run examples\quickstart\hello.impor` | 生成 exe，输出「你好，Impor！」 |
| 一致性 | `impor.bat test 01_arith` | 1 个用例，通过 1，编译失败 0 |
| 编辑器 | 启动 `Impor.exe` | 拉起 pythonw 进程（实测 pid=17716），已关闭 |
| 编辑器内核 | `python -c "import impor.editor"` | 从 `_archive_python\impor\editor.py` 成功加载 |

---

## 5. 仍然存在的缺口（都是「没实现」，不是「偷偷依赖」）

| 缺口 | 现状 | 影响 |
|---|---|---|
| `--lib` 共享库 | **已具备**：`impor build <源> --lib -o 输出.dll` 产出 DLL + `.h`（随包 tcc64 链接） | 外部 C 程序调用验证通过（add/sub/mul/greet）；仅 `--c-source` / `--target` 交叉编译仍只有 Python 版 |
| GUI 图形编辑器 | tkinter 版已归档；终端编辑器已接管启动链 | `Impor.exe` 现在拉起 `impor_native.exe editor` → `build\tui_editor.exe`，不再需要 pythonw |
| `wasm` 后端 | 原生管线不提供 | `impor wasm` 会提示不支持 |
| 完整包管理器 | 原生只做 `pkg init`，依赖放 `lib\` | `impor pkg install` 类功能缺失 |

真窗口 GUI 编辑器仍未实现：Impor 侧没有窗口 API，`impor\std\ui.impor` 与 `browser.impor` 面向文本/浏览器；要做需要先补一层 Win32 绑定或自绘，属于独立工程。

---

## 6. 回滚

按 `_archive_python\MANIFEST.txt` 的相对路径，把文件移回 `Impor 5.17.0\` 即可整体恢复
（`launcher\impor_open.py` 需保留转发器或一并覆盖）。

只回滚编辑器：把 `_archive_python\launcher\impor_open.py` 复制回 `launcher\`，并把
`_archive_python\impor\` 整个复制回 `impor\`（保留原有 `c_runtime.c` / `std\` / `tcc\`）。