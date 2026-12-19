# Impor 稳定性加固 · 交付报告

日期：2026-11-21　工程：`C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 4.0.0`　版本：4.0.0（未发版，`VERSION` 未动）

## 一句话结论

Impor 现在有了一层**脚本级执行预算**：打开 `--stable` 后，死循环、卡死、刷屏、巨型分配、内存累积都会在**一秒内**变成一条带错误码的错误，而不是把进程拖死。同一批敌意脚本上，Impor `--stable` 是五家里**唯一 5/5 全部结构化熔断、零挂起、零原生崩溃**的实现，最慢一例 1.12 秒。这是实测结论，不是设计目标。

## 做了什么

**新增 `impor/stability.py`（约 600 行）**

| 组件 | 作用 |
|---|---|
| `Limits` | 五份额度：默认档 500 万语句 / 30 s / 768 MB / 8192 KB / 800 万元素；严格档 200 万 / 10 s / 256 MB / 1024 KB / 100 万 |
| `Governor` | 每条语句记步数与墙钟，每 4096 条采一次 RSS，输出按 UTF-8 字节计数，分配前按元素数预检 |
| `run_isolated` | 子进程围栏：采集线程 + 超时强杀 + 输出上限，退出码 0/1/2/3/4/5/6 |
| `selftest` | 8 个敌意用例自检，`impor stability` 调用 |
| `write_crash_log` | 写 `~/.impor/crash.log`，512 KB 轮转 |

**接线（全部新增式，默认关闭，不开时行为逐字节不变）**：解释器计量与快路径禁用、7 个内建函数的分配前预检、CLI 的 `--stable` 与 `--max-*`、`stability` 子命令、诊断码 E1020–E1024、编辑器与运行时按 `IMPOR_STABLE` 自动开启、编辑器崩溃兜底。

**顺手修掉的既有缺陷**：`RecursionDeep` 没有错误码映射，递归太深此前落到 `E1099`，现在正确报 `E1011`。

## 实测对照（五引擎 × 五类敌意脚本）

同一台机器、外部 10 秒 watchdog、stdout 读取上限 1 MB；C 用内置 tcc -O2，Python 3.13，Node v22.23.2。

| 用例 | Impor --stable | Impor 默认 | Python 3.13 | C (tcc -O2) | Node.js |
|---|---|---|---|---|---|
| 无限循环 | 结构化熔断 1.12 s | 未停（11.10 s 被杀） | 未停（11.05 s 被杀） | 未停（11.27 s 被杀） | 未停（11.12 s 被杀） |
| 无限递归 | 结构化熔断 0.03 s | 结构化熔断 0.06 s | 结构化熔断 0.10 s | **原生崩溃** 0xC00000FD | 结构化熔断 0.00 s |
| 一次要 100M 元素 | 结构化熔断 0.00 s（分配前拦下） | 正常退出 5.27 s | 正常退出 0.86 s | 正常退出 | 未停（11.32 s 被杀） |
| 无上限刷屏 | 结构化熔断 0.14 s | 刷屏被掐断 0.28 s | 刷屏被掐断 0.24 s | 未停（11.31 s 被杀） | 未停（11.21 s 被杀） |
| 除零 | 结构化熔断 0.00 s | 结构化熔断 | 结构化熔断 0.04 s | **原生崩溃** 0xC0000094 | 结构化熔断 |

> 耗时已扣掉各引擎的启动地板（C 0.25 s / Impor 0.32 s / Node 0.22 s / Python 0.09 s）。"正常退出"不等于安全：Impor 默认档与 Python 真的把 100M 元素的数组建出来了（5.27 s / 0.86 s），只是没崩；稳定档在分配前就按预算拒了。

**正常负载的代价**（20 万次整数循环 + 3000 次字符串拼接，端到端）：稳定档 1.37 s，默认档 1.16 s，约 **1.2 倍**（上一轮实测 1.4 倍，两轮取 1.2–1.4）；Python 0.12 s、C 0.05 s、Node 0.20 s——Impor 作为树遍历解释器本身慢一个量级，这是架构成本，与稳定性无关，两笔账分开算。

## 边界（不吹的地方）

- 只保证**失败可控**，不保证永不失败。
- 内存是 RSS 采样（每 4096 条语句），不是硬配额；要硬上限用容器。
- 解释器自身或 FFI 的原生崩溃，内部闸门管不到，靠 `run_isolated` 或容器兜。
- 稳定模式不改变语义、不改输出、不让慢脚本变快；代价是每条语句一次预算判断。
- C 的崩溃不是 tcc 的 bug，是 C「未定义行为不检查」的既定规则；Python/Node 的挂起是「语言自身不提供预算」，都能被外部超时兜住——这是定位差异，不是谁更差。

## 验收

- `impor stability` → **8/8 PASS**（步数 0.79 s / 时长 1.18 s / 输出 0.24 s / 分配 0.20 s / 内存 0.72 s / 递归 0.23 s / 除零 0.17 s / 不误报 0.17 s）
- `tests/test_v40_stability.py` → **17/17 OK**（含「默认关闭不计量」「熔断后可继续」「额度按次重置」「6 次反复熔断 RSS < 600 MB」「命令行与环境变量都生效」「围栏超时分类」）
- 回归与门禁（本轮复跑）：见下方 `运行记录`

## 文件清单

**工程内（桌面即是本体，已就地更新）**

| 文件 | 状态 |
|---|---|
| `impor/stability.py` | 新增 |
| `impor/interpreter.py` / `builtins.py` / `cli.py` / `diagnostics.py` / `editor_runtime.py` / `editor.py` | 已改 |
| `tests/test_v40_stability.py` | 新增（17 项） |
| `tests/test_launcher.py` | 白名单补 `stability` |
| `tools/stability_compare.py` | 新增（含启动地板校准、崩溃弹窗抑制、JSON+MD 输出） |
| `tools/append_overview_stability.py` | 新增（把稳定性章节写进桌面总览 docx） |
| `docs/稳定-4.0.md` | 新增（设计说明与边界） |
| `docs/稳定性对照-4.0.md` / `.json` | 新增（实测数据） |
| `docs/errors.md` | 补 E1020–E1024 条目与锚点 |
| `README.md` / `CHANGELOG.md` | 补 `--stable` 说明与变更条目 |

**桌面同步**

- `C:\Users\41482\Desktop\Impor(I++)4.0.0功能总览.docx`：新增第 11 章「稳定性：脚本级执行预算」（表39 五道闸门 / 表40 五引擎对照），数据由 `docs/稳定性对照-4.0.json` 直接生成。
- `Impor 编辑器.lnk`：目标 `D:\编程软件\python3.11\pythonw.exe`，工作目录指向 4.0.0 工程，验证有效。
- `ImporPortable.exe` **未重建**：本机没有 PyInstaller（`import PyInstaller` 失败），因此 16.8 MB 的便携包仍是 11:26 的旧构建；代码与文档已就位，重建需先 `pip install pyinstaller` 再跑 `ImporPortable.spec`。这条如实写在这里，不假装同步完成。

## 收尾补修：原生后端诊断缺锚点（`error_audit` 13/20 → 20/20）

`impor run` 默认走原生后端（patch7），而原生产率里的运行错误诊断只打「位置 / 为什么 / 修复 / 片段 / 调用栈」，**没有**「文档：`docs/errors.md#E1xxx`」这一行，片段还排在修复之后——与解释器的五段式不一致。门禁 `tools/error_audit.py` 因此把 7 个运行错误用例（E1001/E1002/E1003/E1004/E1005/E1007/E1099）全部判成「文档锚点缺失」，从基线 20/20 掉到 13/20。

这是 4.0.0 既有缺陷（不是本轮稳定性改动引入）：`impor/diagnostics.py` 的 `render_diagnostic` 一直有锚点，缺的是 `impor/c_runtime.c`。已在 `rt_report_error` / `rt_report_abort` 两处补齐锚点行，并把代码片段移到「为什么」之前，与解释器顺序一致。复跑结果：

- `error_audit`：**20/20 OK**
- `tests.test_v40_stability` + `tests.test_launcher`：**26 tests OK（9.5 s）**
- `check_fmt_all`：**207/207 通过**（改动为 `.c` 与 `.md`，不涉及 Python 格式门禁）

## 复现

```bash
cd "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 4.0.0"
python Impor.py stability                 # 8/8 自检
python Impor.py stability --limits        # 打印两档额度
python Impor.py run --stable app.impor    # 打开稳定模式
python tests/test_v40_stability.py        # 17 项回归
python tools/stability_compare.py         # 五引擎横向对照（约 2–3 分钟）
```

## 运行记录

（本轮复跑的 unittest 四套 + `error_audit` + `check_fmt_all` + `verify_claims` 结果附在交付消息中；命令与输出一一对应，可复现。）
