# Impor 启动优化 · 第二轮（2026-12-05 下午）

承接上午的《Impor启动优化报告.md》：那一轮把 8.8–19s 的 onefile 解包拉到 ~1.1–1.8s，
这一轮先把"点开→窗口"压到 **0.93–1.03s**，并顺手修掉一个会导致"保存失败"的真 bug。

## 一、这一轮改了什么

### 1. 惰性导入（省 ~0.2s）

原来 `import impor.editor` 一上来就吃进一堆"打开窗口根本用不到"的模块。
新增 `impor/lazy.py`，把它们换成占位符，第一次真正用到时才导入：

| 模块 | 冷导入耗时 | 现在 |
|---|---|---|
| `symbol_index`（符号索引） | 24ms | 搜索符号 / 建索引时才导入 |
| `editor_dialogs`（连 filedialog、simpledialog） | 约 48ms | 打开命令面板 / 查找 / 关于时才导入 |
| `analysis` | 11ms | 首次诊断时才导入 |
| `project` | 9ms | 读写 `.imporproj` 时才导入 |
| `diagnostics` | 9ms | 跳转报错位置时才导入 |
| `keymap` | 6ms | 建 Keymap 时（启动收尾第 3 段） |
| `typecheck` | 6ms | 首次类型检查时才导入 |

`editor_dialogs` 依赖 editor 模块的全局名（EXAMPLES 等），改成"被导入时再把 editor 全局注入进去"，
不再需要它在启动时就被 import。

回退开关：`IMPOR_EAGER_IMPORT=1` 会让启动时全量导入（排查惰性导入问题时用）。

实测（同一台机器、同负载、各 4 次）：
- 全量导入：最快 1216ms / 中位 1376ms
- 惰性导入：最快 978ms / 中位 1260ms

### 2. `App.__init__` 里的同步重活挪出首帧（省 ~0.45s）

用 cProfile 拆 `App()`（原本 1.22s），发现三块纯"看得见但不挡操作"的开销：

- **`apply_window_icon` 约 150ms**：设置标题栏图标要解析 `.ico` + 等 Explorer 回包。
  改成 `_reveal_shell` 里 `after(80, ...)` 首帧之后再设。
- **`_build_trust_bar` 约 90ms**：受限模式横幅在做完立刻 `grid_remove`，白建。
  改成"工作区没信任才建"，信任状态（就是现在的状态）直接不建。
- **工具栏 12 个自绘按钮**：`create_text` 传 `("Microsoft YaHei UI", 9)` 元组时，
  Tk 每次都要重新解析字体名 + 做 CJK 度量。改成模块级共享 `tkfont.Font` 对象（`btn_font()`），
  12 个按钮从约 115ms 降到约 71ms。

同时把 `FlatButton` 的 hover 从"delete 全部 + 重建图元"改成 `itemconfigure` 只改颜色，
按钮悬停不再有可见延迟。

结果：`App()` 1.22s → 0.67–0.80s。

### 3. 顺手修的真 bug：`save_file()` 整段失败（重要）

冒烟测试 `IMPOR_EDITOR_SMOKE=1` 一直 FAIL，追下去发现不是测试的问题：

`App` 的 `_file_mtimes` / `_external_warned` 原本在启动收尾 **stage 2** 才创建，
而 `save_file()` 在启动后几百毫秒内就访问它 —— 抛 `AttributeError`，
被最外层 `except Exception` 吞成一句"保存失败"弹窗，**文件直接不落盘**。
也就是说：编辑器刚打开就按 Ctrl+S，可能什么都没存下来。

修法：
- `_file_mtimes` / `_external_warned` 移到 `__init__` 就绪；
- stage 2 改成 `getattr` 兜底，不再把启动早期记录的 mtime 基线清空；
- `save_file` 读基线那句也加了 `getattr` 兜底。

修完冒烟：`SMOKE PASS: new-tab,save-readback,recovery,encoding-roundtrip,after-chain,diagnostics`。

## 二、实测数字

口径同上一轮：`Start-Process` → 出现有标题的 Impor 主窗口（毫秒），
`tools\bench_startup.ps1 -Exe <root>\Impor.exe`。

| 阶段 | 优化前 | 现在 |
|---|---|---|
| 惰性导入前（本轮起点） | 中位 1260–1376ms | — |
| 惰性导入 + 首帧拆分后 | — | 最快 **934ms** / 中位 **1025ms** |

分段（同进程内计时，机器负载 88% 时）：
- `import impor.editor`：约 0.56s（tkinter 96ms + editor_pane 109ms + editor 自身约 100ms）
- `tk.Tk()`：0.29–0.47s
- `App()`：0.67–0.80s（含首帧前建控件树）
- pythonw 进程本身起来：约 0.13s（启动器已用 `-S`，绕过 site 的 207ms）

## 三、0.1s 为什么还是做不到

冷启动的固定开销摆在这里：

- `pythonw -S` 空跑：约 0.17s
- `import tkinter` + `_tkinter`：约 0.10s
- `tk.Tk()` 建根窗口：0.29–0.47s

三项相加已经 0.55s 以上，任何 Tk 程序都不可能靠"继续优化代码"突破。
现在的 0.93–1.03s 已经接近这条路的天花板。

想要"点开 0.1s 看到窗口"，只有一条路：**常驻进程预热**。
托盘里常驻一个已经 import 完、Tk 已初始化的 pythonw，点图标时通过本地 socket 让它
新开一个窗口（约 50–100ms）。代价是：多一个常驻进程（约 30–60MB）、要处理"常驻进程崩了怎么办"、
需要托盘菜单和退出入口。

## 四、回退

- 惰性导入出问题：设 `IMPOR_EAGER_IMPORT=1`
- 首帧拆分出问题：图标/信任栏都是独立函数（`_late_chrome` / `_ensure_trust_bar`），可单独回退
- 备份：`_backup_启动优化_20261205\`