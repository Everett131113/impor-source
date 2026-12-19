# 内建面两后端覆盖矩阵（自动生成）

生成: `python tools/bi_coverage.py`（会起真实进程逐名探针，非静态猜测）

- VM 注册名（g_bi_names）: 128
- VM 可调用名（含别名）: 137
- Python 后端名字: 128
- 差异名实测: 74 个，VM 可用 52 / 不可用 22

## 差异名逐个实测

| 名字 | VM | Python | 分类 |
|---|---|---|---|
| `all` | ok | ok | 其他 |
| `any` | ok | ok | 其他 |
| `arrappend` | ok | ok | 其他 |
| `arrcount` | ok | ok | 其他 |
| `arrdup` | ok | ok | 其他 |
| `arrfill` | ok | ok | 其他 |
| `arrfind` | ok | ok | 其他 |
| `arrinsert` | ok | ok | 其他 |
| `arrpop` | ok | ok | 其他 |
| `arrremove` | ok | ok | 其他 |
| `arrrev` | ok | ok | 其他 |
| `arrsort` | ok | ok | 其他 |
| `autogc` | missing | ok | 运行时管理 |
| `breakpoint` | missing | ok | 运行时管理 |
| `clamp` | ok | ok | 其他 |
| `clock` | ok | ok | 其他 |
| `distance` | ok | ok | 其他 |
| `enumerate` | ok | ok | 其他 |
| `exedir` | ok | ok | 其他 |
| `filecat` | ok | ok | 其他 |
| `filelines` | ok | ok | 其他 |
| `filelist` | ok | ok | 其他 |
| `filemkdir` | ok | ok | 其他 |
| `filemv` | ok | ok | 其他 |
| `filereadb` | ok | ok | 其他 |
| `filewriteb` | ok | ok | 其他 |
| `filewritebytes` | ok | ok | 其他 |
| `fps` | missing | ok | 图形/帧循环（需 GUI 宿主） |
| `frame` | missing | ok | 图形/帧循环（需 GUI 宿主） |
| `hash` | ok | ok | 其他 |
| `import_path` | missing | ok | 运行时管理 |
| `input` | missing | ok | 交互输入（stdin） |
| `inputstr` | missing | ok | 交互输入（stdin） |
| `lerp` | ok | ok | 其他 |
| `list` | missing | ok | 文件句柄/容器转换 |
| `lower` | ok | ok | 其他 |
| `max_arr` | ok | ok | 其他 |
| `mem` | missing | ok | 运行时管理 |
| `memstats` | missing | ok | 运行时管理 |
| `min_arr` | ok | ok | 其他 |
| `now` | ok | ok | 其他 |
| `open` | missing | ok | 文件句柄/容器转换 |
| `pause` | missing | ok | 交互输入（stdin） |
| `proc_kill` | missing | ok | 进程/任务 |
| `proc_spawn` | missing | ok | 进程/任务 |
| `proc_wait` | missing | ok | 进程/任务 |
| `randi` | ok | ok | 其他 |
| `randstr` | ok | ok | 其他 |
| `reload` | missing | ok | 运行时管理 |
| `rgb` | missing | ok | 图形/帧循环（需 GUI 宿主） |
| `run_tasks` | missing | ok | 进程/任务 |
| `seed` | ok | ok | 其他 |
| `shuffle` | ok | ok | 其他 |
| `sign` | ok | ok | 其他 |
| `sleep` | ok | ok | 其他 |
| `snapshot` | missing | ok | 图形/帧循环（需 GUI 宿主） |
| `sorted` | ok | ok | 其他 |
| `sorted_desc` | ok | ok | 其他 |
| `strcount` | ok | ok | 其他 |
| `strend` | ok | ok | 其他 |
| `strfind` | ok | ok | 其他 |
| `strjoin` | ok | ok | 其他 |
| `strlines` | ok | ok | 其他 |
| `strpad` | ok | ok | 其他 |
| `strreplace` | ok | ok | 其他 |
| `strsplit` | ok | ok | 其他 |
| `strstart` | ok | ok | 其他 |
| `sum_arr` | ok | ok | 其他 |
| `system` | ok | ok | 其他 |
| `task_status` | missing | ok | 进程/任务 |
| `trim` | ok | ok | 其他 |
| `upper` | ok | ok | 其他 |
| `vec2` | missing | ok | 图形/帧循环（需 GUI 宿主） |
| `watch` | missing | ok | 图形/帧循环（需 GUI 宿主） |

## 仍缺（VM 侧）

- **交互输入（stdin）**：`input`, `inputstr`, `pause`
- **图形/帧循环（需 GUI 宿主）**：`fps`, `frame`, `rgb`, `snapshot`, `vec2`, `watch`
- **文件句柄/容器转换**：`list`, `open`
- **运行时管理**：`autogc`, `breakpoint`, `import_path`, `mem`, `memstats`, `reload`
- **进程/任务**：`proc_kill`, `proc_spawn`, `proc_wait`, `run_tasks`, `task_status`
