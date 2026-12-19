# Impor 编辑器「键入 fib() 未响应」修复报告

- 日期：2026-11-21
- 工程：`C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 4.0.0`（桌面即工程本体）
- 版本：VERSION 仍为 **4.0.0**（本轮是缺陷修复，未走发布流程，不擅自升版；CHANGELOG 记在 `[未发布]` 的「4.1」条目下）
- 运行时：编辑器由 `D:\编程软件\python3.11\pythonw.exe` 启动（Tk 8.6）；命令行与测试用 3.13.18

## 一句话

不是脚本跑飞，是 **UI 线程在后台索引重建时等锁**：键入 `(` 触发的参数提示同步调用 `index.definition()`，而索引正在全量重建；旧版删文件还要遍历整张引用表，把重建拖到数十秒——两者叠加就是「未响应」。

## 复现与举证

用无头 Tk（`root.withdraw()`）按真实事件顺序模拟键入 `f`、`i`、`b`、`(`、`)`，并用 `faulthandler.dump_traceback_later(5, repeat=True)` 抓主线程栈。修复前拿到的现场：

```
Thread 0x000054d8 (main):
  symbol_index.py line 380 in definition
  editor_pane.py  line 676 in _show_param_hint
  editor_pane.py  line 450 in _flush_param_hint
  tkinter: callit -> update

Thread 0x0000419c:
  symbol_index.py line 113 in <listcomp>   (refs 全表过滤)
  symbol_index.py line 112 in _drop_file
  symbol_index.py line 85  in _refresh
  symbol_index.py line 56  in refresh
  editor_panels.py line 781 in worker
```

结论：主线程卡在 `definition()` 的 `RLock` 上；持锁方是 `refresh()`，且它正卡在 `_drop_file` 的全表过滤里。键入 `fib()` 只是把它按下了扳机——任何 `(` 都会触发，只是 `fib` 不在内建文档表里，必然走索引。

## 根因（两处叠加）

1. **UI 线程等锁**：`_show_param_hint` 在 UI 线程调用 `index.definition()`；`definition()` 内部 `ensure()` 还可能触发全量建索引。后台 `start_index_watcher`（每 2.5 s）与启动期 `refresh_index_async` 同时在重建，三方抢一把锁。
2. **重建本身太慢**：`_drop_file` 删除一个文件就遍历 `self.refs` 的**所有名字**做过滤（O(文件×名字)），一次重建被拖成数十秒；这数十秒正好变成 UI 的等待时间。

## 修复

| 文件 | 改动 |
|---|---|
| `impor/symbol_index.py` | ① `refresh()` 增加单飞闸门 `_gate`：拿到才扫描，已有重建在跑时后来者**立即返回 False**，不再排队等锁；② 新增 `busy` 属性与 `probe(name, prefer_path=None)`——不等锁、不触发重建，忙/未建好时返回 `[]`；`definition()` 拆出 `_definition_locked()` 复用；③ `_drop_file` 改为按文件清理（新增 `_refs_by_file`），同时把 `by_name` 的空条目删掉 |
| `impor/editor_pane.py` | `_show_param_hint` 改为「先查当前文件的正则（微秒级）→ 再用 `probe()` 查项目索引」，并删掉原先重复的二次全文扫描；索引忙时直接放弃跨文件签名，界面不再等待 |
| `tests/test_v41_editor_freeze.py` | 新增 6 项回归：并发 refresh 单飞（4 线程只扫 1 次）、`probe` 跨线程不等锁、`_gate` 忙时立即返回、`definition` 仍对后台线程完整、删文件只清本文件引用、删后仍能查到另一文件的定义 |
| `CHANGELOG.md` | `[未发布]` 新增「编辑器键入卡死修复：`fib()` 不再「未响应」（4.1）」 |
| `docs/稳定-4.0.md` | 新增「界面也在这条预算里（4.1 卡死修复）」：两条硬规则 + 实测 + 边界 |
| 桌面 `Impor(I++)4.0.0功能总览.docx` | 第 11 章新增 **11.7 界面响应性：键入不再卡死（4.1 修复）**（6 段；文档 303 → 309 段，40 表不变） |

## 实测数据（同一台机器）

| 指标 | 修复前 | 修复后 |
|---|---|---|
| 模拟键入 `fib()` 后 1 秒空闲期实际耗时 | **46.7 s**（5 s 一次栈 dump 连续打满） | **4.7 s**（探针自带 4 s 固定等待，实际约 0.7 s） |
| 单键处理 | 触发后即挂起 | **≤2 ms**（`f/i/b/(/)` 五步合计 5 ms） |
| 全量索引重建 | 数十秒（卡在 `_drop_file`） | **0.69 s**（228 个 `.impor` / 782 名字 / 948 条引用） |
| 增量刷新 | — | 0.073 s |

## 回归与门禁

- `tests/test_v41_editor_freeze.py`：**6 tests OK**
- `tests.test_v41_editor_freeze + test_v40_stability + test_launcher + test_lsp + test_semantic_honesty`：**49 tests OK（12.8 s）**
- `tools/check_fmt_all.py`：**207/207 通过**（跳过 21 个基线/生成文件）

## 桌面同步

- 代码与文档就在桌面工程内，已就地生效；**快捷方式无需改**：`Target=pythonw.exe`，`Args="…\Impor 4.0.0\Impor.py"`，`WorkDir=…\Impor 4.0.0`，启动时脚本目录在 `sys.path` 首位，加载的就是这份 4.0.0 代码。
- 桌面《Impor(I++)4.0.0功能总览.docx》已加 11.7（已回读校验文本落地）。
- `ImporPortable.exe` 仍是旧构建（本机无 PyInstaller），与本次修复无关，如实标注。

## 诚实边界

- 索引重建期间（本机约 0.7 s，工程更大时更久），参数提示与跨文件补全会**暂时少提示**：`probe()` 返回空，编辑器只查当前文件。这是刻意的取舍——用短暂的少提示换永不假死。
- 显式动作（Ctrl+Click 跳转、重命名）仍走阻塞的 `definition()`（它们需要完整结果）；现在最坏只等一次重建（≈0.7 s），不再是数十秒。
- 本轮只修这一条卡死路径，没有做「UI 线程全景审计」；编辑器里其它同步重活（超大文件全量解析等）不在本次范围内。

## 复现命令

```bash
cd "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 4.0.0"
python -m unittest tests.test_v41_editor_freeze -v     # 6 项
python -m unittest tests.test_v40_stability tests.test_launcher tests.test_lsp tests.test_semantic_honesty
python tools/check_fmt_all.py                          # 207/207
```

手工验证：打开编辑器，新建文件键入 `fib()`（或任意 `xxx(`），界面应保持可输入、可滚动；参数提示对不存在的函数不弹窗，对当前文件已定义的函数正常弹出。
