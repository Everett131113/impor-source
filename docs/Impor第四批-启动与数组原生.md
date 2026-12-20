# Impor 优化第四批：启动懒加载 · 数组进原生 · 输出首行（5.17.9）

日期：2026-12-05　承接上一轮的「内置函数进快速计划」。
前提照旧：**功能一个字不改**，只改怎么跑得快。

---

## 第 2 条：命令行懒 import

### 做了什么

新增 `impor/_lazy.py`：一个极小的模块代理，第一次访问属性时才 `import_module`，之后缓存。

```python
from ._lazy import lazy
ctypes = lazy("ctypes")      # 用法与真模块一模一样：ctypes.c_int64(...)
```

挪走的四个模块，全都是「只在冷门内置/子命令里用到，却在每次 `impor run` 启动时白背」的：

| 模块 | 位置 | 谁在用 |
|---|---|---|
| `ctypes` | `impor/builtins.py` | FFI 那一组（`ffi_open`/`ffi_call`/缓冲区读写） |
| `json` | `impor/builtins.py` | `json_encode` / `json_decode` / 配置读取 |
| `subprocess` | `impor/builtins.py` | `proc_spawn` / `proc_kill` |
| `shutil` | `impor/cli.py` | 找 gcc、`rmtree`、`copy2` |
| `tempfile` | `impor/observability.py` | 被吞异常日志的路径（改成第一次真要写日志时才算） |

### 实测（单次新进程，取 3 次里的最小/中位）

| 目标 | 改前 | 改后 |
|---|---|---|
| `import impor.builtins` | 318.4 / 340.0 ms | **109.4 / 117.6 ms** |
| `import impor.cli` | 253.2 / 265.8 ms | **161.2 / 193.9 ms** |
| `import impor` | 103.1 / 109.4 ms | 87.8 / 91.7 ms（窗口噪声，基本没变） |

`builtins` 这一条少掉 209 ms，是这批里最实的一块。

### 语义验证

懒加载改变的是「什么时候 import」，不是「用不用得到」，所以专门验了三条冷路径：

- `json_encode` / `json_decode`：`[1,2,"中文"]` 往返、字典编码都正常；
- `proc_spawn` / `proc_wait`：真的拉起 `cmd /c echo`，退出码 0，重定向文件内容正确；
- `ffi_alloc_str` / `ffi_read_str` / `ffi_alloc` / `ffi_buffer_size` / `ffi_write_str` / `ffi_buffers`：token 1 读回 `hello`，16 字节缓冲写入 `abc` 后读回 `abc`，缓冲计数 2。

### 还剩什么

`python -X importtime -m impor run` 的启动分布里，最大两块仍然不是 Impor 的代码：

| 项 | 累计 |
|---|---|
| `site`（解释器自身） | 237 ms |
| `__editable___impor_lang_2_0_0_finder` | **190 ms** |

后者是 `pip install -e` 留下的可编辑安装钩子（每次启动都要跑一遍 `pathlib` 去找包）。要砍它只能改环境（`pip uninstall impor-lang` 或改回普通安装），这会影响到本机其它调用方式，**没有你的点头我不动**。真正属于 Impor 的启动成本现在约 160 ms。

---

## 第 3 条：数组也进原生编译

### 做了什么

`impor/fastnat.py` 以前一看到 `LOAD`/`STORE` 就直接返回 `None`（「这边不做数组」）。现在接了：

- 生成的原生函数签名多三个参数：`int64_t *arr`（所有整型数组拼成的连续缓冲）、`const int32_t *adesc`（每两个 int32 是「起始位置、长度」）、`int32_t narr`；
- 读写各自展开成「负下标回绕 + 越界判定 + 直接访存」，判定逻辑**照抄 `fastvm.c` 的 `arr_index`**；
- 错误种类与虚拟机对齐：`out_errk` 里 1 = 整数溢出、2 = 下标越界，调用方按同一套分支报错（越界那句 `list index out of range` / `list assignment index out of range` 与树遍历逐字一致，行号列号取表达式本身）；
- `fastnat.VERSION` 从 1 抬到 2，磁盘缓存按源码哈希命名，旧的非数组 `.dll` 不会被误用；
- `interpreter.py` 里去掉 `if not prog.arrs` 这道限制，数组循环也去问原生要函数，并把 `arrdat`（缓冲 + 描述表）传进去；跑完仍旧走 `writeback_arrays` 一次性写回 Python 列表。

### 实测（20 万圈，`a[0] = a[0] + 1` / `a[1] = a[1] + i`）

| | 时间 |
|---|---|
| C 虚拟机 | 10.12 ms |
| 原生 | **2.15 ms**（4.7×） |

### 正确性与语义

7 例逐字比对（原生 / 虚拟机 / 树遍历三方一致）：递增写回、按下标累加、负下标回绕、写越界、读越界、数组加溢出、`for` 嵌数组。

另外单独做了一次直证：把同一段程序分别用 `run_native` 和 `Program.run` 跑 2000 圈，`{'a': [2000, 1999000], 'i': 0}`、iters 2000、无错，完全一致。

第一次遇到某个数组循环形状仍然要异步编（gcc 约 2.4 s，本次仍用虚拟机跑），下次运行同一个脚本才白拿原生——这条策略没变。

---

## 第 4 条：字符串拼接——已经在地板，不再动

`txt = txt + "x"` 跑 5000 圈：

| | 时间 |
|---|---|
| 树遍历 | 53.17 ms |
| 快速计划 | **4.12 ms**（13×） |

剩下这 4.12 ms 是不是还能压？拿手写宿主代码对照：

| 写法 | 时间 |
|---|---|
| `s = s + "x"`（最朴素） | 1.07 ~ 2.44 ms（同一份代码不同次能差一倍，纯分配噪声） |
| 加了 try + 类型闸门（模拟我们生成的形状） | 3.13 ms |

结论：**大头是 Impor 字符串不可变导致的 O(n²) 复制**，不是解释器开销。我们生成的形状已经和手写宿主的 3.13 ms 同档，没有可捡的了。

---

## 第 5 条：输出面板第一条的 50 ms

### 问题

`_set_out` 的合并刷新原来是「第一条也排 50 ms」：脚本吐出第一行后要白等一个 50 ms 定时器才上屏。运行首行 58.5 ms 里有 40 多毫秒是这个定时器。

### 改法

只有**一串的开头**（缓冲当前为空）走 `after(0)`，后面紧跟的仍旧进 50 ms 合并窗。回调返回前这几行已经攒进缓冲，所以还是「一次 insert 写完」，批量能力一点没丢。

### 实测

| 指标 | 基线 | 现在 |
|---|---|---|
| 运行首行 | 64.50 ms | **43.20 ms**（-33%） |
| 输出 500 行 | 9.35 ms | 5.01 ms（-46%） |
| 打开首帧 | 125.00 | 123.00 |
| 滚动每步 | 6.71 | 5.62 |
| 按键 | 6.38 | 6.55 |
| 行号重绘 | 1.60 | 1.43 |
| 展开 1000 项 | 45.38 | 37.81 |
| 切标签 12 次 | 6.00 | 6.00 |

`bench_regress --tol 60`：全部在阈值内。

---

## 回归

| 套件 | 结果 |
|---|---|
| `tools\_diff_builtins.py` | 0 差异 / 64 |
| `tools\_diff_r3.py` | 0 差异 / 41 |
| `tools\_diff_range.py` | 0 差异 / 21 |
| `tools\_diff_fast.py` | 0 差异 / 19 |
| `tools\_diff_default.py` | 0 差异 / 7 |
| `tools\_test_natarr.py`（新增） | 0 差异 / 7，数组原生 4.7× |
| `IMPOR_EDITOR_SMOKE=1 python -m impor.editor` | SMOKE PASS（6 项） |
| `tools\_interp_ladder.py` | L0 3081.7 ms → L3 **3.8 ms**（807×） |
| `tools\bench_regress.py --tol 60` | 全部在阈值内 |

---

## 复验命令

```powershell
cd "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
$py = "D:\编程软件\python3.11\python.exe"

# 启动成本（单次新进程才有意义，取最小值）
& $py -c "import time;t=time.perf_counter();__import__('impor.cli');print((time.perf_counter()-t)*1000)"

# 数组原生（会等后台 gcc，约 10 s）
& $py tools\_test_natarr.py

# 其余照旧
& $py tools\_diff_builtins.py
& $py tools\_bench_builtins.py
& $py tools\_run_bench.py 10
& $py tools\bench_regress.py --tol 60
```

窗口噪声很大（同一段纯 Python 循环不同窗口能差 1.6~1.8 倍），所有结论都取同进程交替或多次最小值。

---

## 下一批候选（按性价比）

1. **190 ms 的可编辑安装钩子**：需要动环境（卸载 editable 安装 / 改普通安装），要做请你明确说一声；
2. **字符串进 C 虚拟机**：上一轮实测「C 里朴素实现比纯 Python 还慢」，不建议；
3. **全量 C 化**：收益上限 3 ms 量级，成本 3~6 人月，不建议；
4. **打包验证**：`ImporPortable.spec` 的 hiddenimports 加了 `impor.fastnat` 但从未实跑过一次 PyInstaller，这是目前唯一「写了没验」的地方。