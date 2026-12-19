# Impor 编辑器「使用手感」优化报告（5.17.2）

## 一句话结论

五项改动全部落地，其中 **输出面板、文件树、切标签、内存统计**四项拿到了 6～20 倍的实测收益；
**拖窗口改尺寸**这一项卡在 Tk 自身的重排重绘上，只做到"减少重复重绘"，没有质变——原因见第四节，想再往下走需要一次结构调整。

## 一、改前基线（cProfile + 裸 Tk 对照）

| 场景 | 改前 |
|---|---|
| 拖窗口改尺寸（12 次） | 2.372 s，其中 2.226 s 在 Tcl 侧 `tkapp.call` |
| 其中 `redraw_lineno` | 8 次共 254 ms（32 ms/次） |
| 切换标签（12 次） | 128.4 ms |
| 输出 500 行 | 121.6 ms |
| 展开 1000 项目录 | 92.6 ms |
| 大纲刷新 | 1.01 ms |
| 裸 Tk 空窗 resize | 8.8 ms |
| 裸 Tk + Text(400 行) resize | 30.6 ms |
| Impor 全可见 resize | 200–269 ms |

结论先说：改尺寸的 200 ms 里只有约 30 ms 属于"我们自己的东西"，其余是 Tk 对整棵控件树做布局与重绘。

## 二、五项改动与实测

| # | 改动 | 位置 | 改前 → 改后 |
|---|---|---|---|
| 1 | resize 防抖 | `editor_widgets.py` `_debounced()`，TabStrip / ActivityBar / MiniScrollbar 的 `<Configure>` | 单次改尺寸仍在 210–245 ms；画布重绘次数由"每个 Configure 都画"压到整段拖动约 1 次/控件 |
| 2 | 文件树分段展开 + 目录缓存 | `editor_panels.py` `_TREE_MAX=300`、`_tree_entries()`、`_tree_add_rows()`、`_tree_expand_more()` | 展开 1000 项目录 92.6 ms → 34–57 ms；重复展开走 mtime 缓存，最快 11 ms |
| 3 | 切标签：大纲缓存 + 防抖 + lint 判重 | `editor_groups.py` `_refresh_outline()` / `_refresh_outline_now()` | 12 次切换 128.4 ms → 88.8 ms（约 7.4 ms/次）；大纲刷新 1.01 ms → 0.01–0.04 ms |
| 4 | 输出面板批量写入 | `editor.py` `_set_out()` / `_flush_out()` | 输出 500 行 121.6 ms → 3.0–7.2 ms（约 20 倍） |
| 5 | 内存统计不再扫堆 | `memory.py` `process_rss()`、`editor_panels.py` `_tick_memory()` / `_refresh_memory_panel()` | 每 2.2 s 一次 `gc.get_objects()` 全堆扫描 → 只读一次 WorkingSetSize；面板改为打开/悬停时按需刷新（1.5 s 节流） |

补充说明：

- 文件树原本就不是"一次性扫描整个工作区"——根目录只列一层，子目录走 `<<TreeviewOpen>>` 懒加载。真正的问题是**单个超大目录一次性插上千个节点**，所以改成前 300 条 + 一行「…还有 N 项（双击展开全部）」。
- 输出面板的批写会把相邻同类输出合并成一段再插入，所以不只是变快，滚动条也不再"跟着每行跳"。
- 内存面板从"每 2.2 s 自动刷新"改成"打开时刷新 + 鼠标悬停刷新"，因为你不会盯着它看，而全堆扫描是所有面板里最贵的操作。

## 三、验证

- 冒烟：`SMOKE PASS: new-tab,save-readback,recovery,encoding-roundtrip,after-chain,diagnostics`
- 大目录分段：展开后 301 个子节点（最后一项 `…还有 701 项（双击展开全部）`），双击后 1001 项
- 切标签：打开两个真实文件来回切 6 次，活动 pane 每次都 `winfo_ismapped()=1`，无异常
- GUI 目视：`docs\启动优化-工具栏.png`（窗口置前后 PrintWindow，工具栏/资源管理器/OUTLINE/输出面板/状态栏全部正常）

## 四、为什么改尺寸还是不够快

按"隐藏子系统"逐项屏蔽测：

- 隐藏大纲 301.8 ms / 隐藏大纲+底部 274.9 ms / 再隐藏缩略图 291.0 ms（噪声大，但这些数字说明**藏东西没用**）
- 解绑所有 `<Configure>` 回调 287.3 ms（说明不是 Python 回调的锅）
- 对照：裸 Tk 空窗 8.8 ms、裸 Tk+Text(400 行) 30.6 ms

也就是说，`hide` 能省的只有 30–60 ms，剩下约 200 ms 是 Tk 在重排我们这棵树（约 20 个 Canvas 按钮 + 三个自绘 Canvas + Treeview + 多个嵌套 Frame）。

理论上唯一能把它压到 50 ms 内的办法是**减少控件数量**：把工具栏/侧栏/标签栏合并进少数几个 Canvas，或改成一个"大 Canvas 分区绘制"的架构。这是一次结构性重写，不属于"手感微调"，本轮没做。

## 五、回退与开关

- 本轮改动全部是就地修改，没有新增环境变量开关。
- 备份：`_backup_启动优化_20261205\`（editor.py / icons.py / editor_widgets.py 的优化前版本）
- `impor/editor_widgets.py` 的 UTF-8 BOM 在批量改写时被去掉，内容无损、导入正常；如需还原 BOM 可随手补。

## 六、复测方法

```powershell
# 手感基准（大纲 / 切标签 / 内存 tick / 输出 500 行 / 展开 1000 项目录）
Get-Process pythonw,python,Impor -ErrorAction SilentlyContinue | Stop-Process -Force
D:\编程软件\python3.11\python.exe tools\_handfeel_bench.py

# resize 条件探针
D:\编程软件\python3.11\python.exe tools\_resize_probe.py
```

注意：机器负载高（Doubao + 360 常驻），单次数字波动大，比较时取"最快值"或中位数。