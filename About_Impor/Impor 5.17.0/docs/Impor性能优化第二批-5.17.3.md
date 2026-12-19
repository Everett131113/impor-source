# Impor 性能与手感第二批优化（5.17.3）

本轮按用户点选的编号推进：1 大文件首帧、2 滚动降级、3 迷你地图缓存、4 按键合并、7 常驻预热、
8 启动分段、10 运行输出整块读取、11 基准回归。**5（工具栏合并单 Canvas）和 9（常驻解释器 worker + 编译缓存）没做**，
原因见最后一节。

---

## 一、编辑区（第 1~4 项）

### 1. 大文件首帧拆分

改动前先量了一遍：6000 行文件 **首帧 106 ms、完全画完 701 ms**。也就是说首帧本来就达标，
慢的是首帧之后那 600ms 的后台补算（行号 28ms、输出面板写入 23ms、大纲 14ms、高亮与重绘若干）。

- `EditorPane.__init__`：大于 1200 行或 120KB 的文档，行号与语法着色改成 `after(1, ...)`，
  先把纯文本交给 Tk 画出来。注意**不能用 `after_idle`**——idle 会在首帧重绘之前就执行，等于没延后
  （第一版写成 after_idle，首帧反而涨到 295ms，已修正）。
- `open_path` 里「已打开 xxx」的输出面板写入改成 `root.after_idle`，不和首帧抢绘制。

实测：首帧 106 → **125~139 ms**（含机器负载波动），完成后仍有 700ms 左右的后台补算，
但这两段现在都发生在文字已经上屏之后，不再是一次 450ms 的黑屏。

### 2. 滚动降级

- `_on_yscroll` 不再每步都调 `minimap.redraw_view()`；滚动期间只维持行号跟随（合并到 40ms 一次），
  缩略图视口与可见区高亮补算推到「停手 120ms」后的 `_end_scroll()` 一次性补齐。
- 行号重绘改成**纯滚动快路径**：行号 Canvas 的图元按行登记在 `_ln_map` 里，滚动时只做
  `canvas.move` + 补画新露出的行 + 删除滚出的行；光标行高亮单独一组图元（`_ln_cursor`），
  换行/移光标不再重建整屏。

实测（6000 行，纯重绘口径，与旧基准同方法）：

| 指标 | 改前 | 改后 |
|---|---|---|
| 行号重绘 | 5.9 ms | **1.4~1.9 ms** |
| 滚动 | 10.8 ms/步 | **6.7~8.0 ms/步** |
| 裸 Tk 对照（同文档同字体） | 4.0~4.5 ms/步 | — |

对齐校验：滚动 90 行后、再反向滚动后各抽 24 行比对行号数字坐标与 `dlineinfo`，**错位 0 行**。

### 3. 迷你地图缓存

- `_lines()` 按「末行索引」缓存全文行，纯滚动和改尺寸不再整篇 `get + split`。
- `redraw_view()` 复用同一个矩形图元，只 `coords()` 移动，不再每次 `delete + create`。

### 4. 按键路径合并

旧版一次按键要 cancel+after 四组定时器（行号 / 状态栏 / 括号 / 大纲），约 8 次 Tcl 往返。
现在只维护一个 30ms 合并任务 `_flush_key_all()`，一次做完光标行高亮、行号、括号匹配、状态栏，
大纲仍是 400ms 单独一条（本来就不该跟着每次按键跑）。

实测（6000 行，真实 `<Key>` 事件，含 update）：**4.1~6.4 ms/键**。

---

## 二、运行输出（第 10 项）

`editor_runtime._run_task_cmd` 原来是 `for line in p.stdout`，每行往队列塞两条消息（outtag + problem）。

改成 64KB 整块读取 + 按块推送（`outbatch`），`_poll_queue` 收到一批后把相邻同色段拼成一段再 `append_out`。

实测：脚本打印 2000 行 → **append_out 调用 2000+ 次 → 5 次**，输出面板 2009 行内容完整，末尾「✓ 运行结束」。

---

## 三、启动与常驻（第 7、8 项）

`IMPOR_BOOT_TRACE=1` 的实测分段（三次采样）：

```
0.15s  tkinter 已 import
0.61s  Tk 根窗口已建          ← 单这一步就要 0.46s
0.64s  图标已载入
0.84s  启动界面内容已建好
0.99s  外壳已在屏幕上
1.56s  import impor.editor 完成
```

也就是「亮窗口」约 1.0s，但**窗口里真正能编辑要 1.5s 以上**，因为 `import impor.editor` 之后还有
`App.__init__` 建界面（这段最贵，约 0.9~1.0s）。

### 常驻预热（第 7 项）

新增 `launcher/impor_resident.py`：

- `--serve` 常驻：先把 tkinter + `impor.editor` 预热（实测 410ms），然后只监听本地端口（默认 47615，
  端口号写 `%TEMP%\impor-resident.port`）。
- 收到 `open` 请求：先回执让客户端立刻退出，再在主线程里 `tk.Tk()` + `editor.main(root=root)`，
  **跳过启动窗外壳那一段**；窗口关掉后回到等待，模块缓存仍然热着。
- `--probe` 客户端 / `--status` / `--stop`；空闲 4 小时自动退出。
- `launcher/impor_open.py` 开头会先问常驻；没有（返回 2）才走原来的冷启动。
  `IMPOR_NO_RESIDENT=1` 可以强制冷启动。

实测（同一台机器，界面就绪耗时）：

| 方式 | 到界面就绪 |
|---|---|
| 冷启动（`Impor.exe` → shell → editor） | 约 1000ms 到窗口、1500ms+ 到可编辑 |
| 常驻第 1 次开窗 | 982ms |
| 常驻第 2 次 | 811ms |
| 常驻第 3 次 | **555ms** |

结论要说清楚：**没做到 0.1s**。省掉的是解释器启动 + `import impor.editor`（约 0.5~0.6s），
而 `App.__init__` 建界面本身就要 0.5~0.9s，这部分只能靠在第 8 项里继续拆，或第 5 项的布局精简。

启用方式（要开机自启就放快捷方式到启动目录）：

```powershell
Start-Process "D:\编程软件\python3.11\pythonw.exe" -ArgumentList "-S","launcher\impor_resident.py","--serve" -WorkingDirectory "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
```

---

## 四、基准回归（第 11 项）

新增三个工具，都不写用户配置（配置复制到 `%TEMP%` 再改路径）：

- `tools/_open_bench.py`：打开 N 行文件的「首帧 / 完成」。
- `tools/_scroll_bench.py`：首帧 / 滚动（纯重绘、含定时器两种口径）/ 真实按键 / 行号重绘。
- `tools/bench_regress.py`：跑上面两个 + `_handfeel_bench.py`，和 `tools/bench_baseline.json` 比对，
  超过阈值（默认 10%）返回 1。`--save` 写新基线，`--tol N` 调阈值。

当前基线（2026-12-05 存）：

| 指标 | 值 |
|---|---|
| 打开首帧 | 125 ms |
| 滚动每步 | 6.71 ms |
| 按键 | 6.38 ms |
| 行号重绘 | 1.60 ms |
| 输出 500 行 | 9.35 ms |
| 展开 1000 项目录 | 45.38 ms |

---

## 五、没做的两项，以及为什么

**5. 工具栏 20 个 Canvas 合并成一个**：这是唯一能把 resize 从 200ms 压到 100ms 以内的路子，
但要重写 `FlatButton` 的 hover/按下/禁用三态绘制与命中测试，属于改工具栏视觉与交互，
出问题就是「整个顶部不能用」。在没做完整手测的情况下我没动它——建议单独一轮做，做完用截图对比。

**9. 常驻解释器 worker + 增量编译缓存**：Windows 没有 fork，没法把热解释器交给新进程，
只能让常驻进程自己跑；而「运行脚本」的耗时里进程启动和 import 占大头，缓存编译产物要先给
`impor` 加一层「源文件哈希 → 字节码」的磁盘缓存，涉及编译器入口改造。同样建议单独一轮。

---

## 六、验证

- 冒烟：`SMOKE PASS: new-tab,save-readback,recovery,encoding-roundtrip,after-chain,diagnostics`
- 行号对齐：滚动 90 行 / 反向滚动，各 24 行抽检 0 错位
- 常驻：开窗 → 关窗 → 再次开窗（回到等待、模块仍热）已验证
- 界面截图：`docs\启动优化-工具栏.png`（本轮改动后，行号紧贴当前行、缩略图、大纲、输出面板均正常）
- 冷启动回退：`IMPOR_NO_RESIDENT=1` 下窗口正常打开

## 七、改动文件

- `impor/editor_pane.py`：首帧延迟（after(1)）、`_on_yscroll`/`_end_scroll` 滚动降级、
  `redraw_lineno` 快路径 + `_ln_cursor` + `_ln_draw`、`_on_key`/`_flush_key_all` 合并
- `impor/editor_widgets.py`：`Minimap._lines()` 缓存、`redraw_view()` 图元复用、`redraw_map` 复位视口图元
- `impor/editor.py`：`open_path` 输出面板写入改 `after_idle` + 新增 `_announce_opened`
- `impor/editor_runtime.py`：`_run_task_cmd` 整块读取 + `outbatch` 批处理
- `launcher/impor_resident.py`（新增）
- `launcher/impor_open.py`：优先问常驻
- `tools/_open_bench.py`、`tools/_scroll_bench.py`、`tools/bench_regress.py`、`tools/bench_baseline.json`（新增）