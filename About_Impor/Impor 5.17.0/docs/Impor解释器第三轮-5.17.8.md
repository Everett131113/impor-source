# Impor 解释器第三轮：七条全开（5.17.8）

日期：2026-12-05
范围：上一轮列出的七条候选，本轮一次性全部推进。
红线：**功能一个字不改**——语法、报错文案、退出值、int64 溢出规则、`for`/`while` 退出后的循环变量取值全部保持原样，只换执行方式。

---

## 一、结论

1. **七条全部落地，没有一条被否。** 最赚的是「VM 吃 if」（517×）、「for-range 接计划」（357×）和「数组进 VM」（334×）。
2. **整份基准 4.2–5.2 ms**（三段：算术 20 万 + 调用 5 万 + 字符串 5 千），其中算术段 0.6 ms、调用段 0.4 ms，**字符串 2.8–4.2 ms 成了唯一的大头**。
3. **四层同进程 A/B：L3（树遍历 + while 计划 + range 计划 + C 虚拟机）4.4 ms，相对 L0 树遍历 3305.9 ms 是 754.7×。**
4. **「运行首行」57.7–63.6 ms → 47.6–54.2 ms，最快 23.4 ms**；常驻执行器内部单次执行从 41–65 ms 压到 **11–16 ms**（这一段是纯收益，不受 UI 噪声影响）。
5. 四套差分共 **88 例全部 0 差异**；编辑器冒烟 PASS；端到端 socket 跑通。

---

## 二、七条各自的实测

同机、同进程交替 A/B 或 min-of-N。这台机器有 1.6–1.8 倍窗口噪声，所以一律看「A/B 比值」而不是绝对值。

| # | 条目 | 关掉加速 | 开加速 | 倍数 |
|---|------|---------|--------|------|
| 1 | `for … in range()` 接快速计划 | 1006 ms | 2.8 ms | **357×** |
| 2 | 调用出现在表达式里（`s = s + f(i)`） | 1410 ms | 28 ms | **50×** |
| 3 | VM 加比较 + 条件跳转吃 `if` | 2594 ms | 5.0 ms | **517×** |
| 4 | `_fast_def` 放开多语句 + 局部变量 | 1657 ms | 37.5 ms | **44×** |
| 5 | 数组下标进 VM | 3519 ms | 10.5 ms | **334×** |
| 6 | 运行时编成原生 .so/.dll（20 万圈） | VM 2.9–4.4 ms | **0.63 ms** | 约 5–7× |
| 7 | 首跑延迟（见下一节） | — | — | 见下 |

补充几档 for-range 形状：倒着数 966→2.5 ms（385×）、带 if 1499→5.4 ms（276×）、数组 1186→5.8 ms（205×）、while 算术 2501→5.7 ms（438×）。

### 实现要点（给未来的自己）

- **计划层（`impor/interpreter.py`）**：新增 `_plan_expr()` 递归分析表达式，`Call` 只要求 callee 是变量，并顺手收 `(函数名, 实参数)` 签名；`_emit_i64` 加 `callmap` 参数，遇到 `Call` 展开成 `cals[k](...)`。`_fast_for` 只收 `range` 的 1~3 个参数、步长限字面量 ±1，512 圈一次 `tick`，**判空用 `try: _r[0]` 而不是 `len(_r)`**（超大 range 的 `len` 会 OverflowError）。
- **`_fast_def` 的关键坑**：`Closure.head_len` 对单语句函数等于 1，用它当闸门会把所有函数拒掉；正确闸门是 `tail_expr`。
- **VM v2（`fastvm.c` / `fastvm.py`）**：新增 `LT/LE/GT/GE/EQ/NE/JMP/JZ/LOAD/STORE`，`fastvm_version()` 返回 2，DLL 缓存在 `~/.impor/fastvm/fastvm64_2.dll`。数组走「连续 int64 缓冲 + `adesc` 描述 (起点, 长度)」，跑完 `v[:] = ...` 写回**同一个 list 对象**（别名可见）。`compile_cached` 的 key 失配必须重翻、不能返回 None。
- **原生（`impor/fastnat.py`）**：把同一张指令表二次翻译成 C，寄存器变 C 局部变量，`gcc -O3 -shared` 编成 dll，**异步 + 磁盘缓存**（`~/.impor/native/<sha1[:16]>.c/.dll`）。同步编译一次 2.4 s，要上亿圈才回本，所以首次仍走 VM。
  - 踩的坑：循环正常退出后忘了把 `r<lv>` 写成 `i`，`regs[lv]` 停在最后一圈，上层 `i = regs[lv]` 往回退 → **死循环**。修法：循环结束后、`out:` 标签前插一行 `r<lv> = i;`（出错路径不动）。

---

## 三、第七条：首跑延迟拆到四段

先用 `tools/_run_split.py` 把「点运行 → 首行上屏」拆开（不碰 socket，只在 `json.dumps`、`queue.put/get_nowait`、`append_out` 上打时间戳）：

| 段 | 改前中位 | 改后中位 |
|----|---------|---------|
| 点运行 → 请求发出 | 7.6 ms | 7.6 ms |
| 请求发出 → 执行器首批输出进队列 | 28.0 ms | **9.0 ms** |
| 队列 → 首行进面板（Tk 主循环） | 22.0 ms | 22–30 ms |
| **合计** | **57.7–63.6 ms** | **47.6–54.2 ms（最快 23.4）** |

三段各改了什么：

1. **`impor/config.py`：进程级配置缓存。** 一次 `cli run` 会问两次 `impor.toml`（一条 6 次 `isfile` 的上溯 + 4 次 `isdir` + 1 次 `listdir`），在开着杀毒的机器上单次 stat 2~3 ms，光这一项就 29 ms。现在按「起始目录」记住结果，包缓存目录清单也一并缓存；`IMPOR_CONFIG_CACHE=0` 可关，`clear_config_cache()` 可手动失效。
   → 同进程 `cli.main(["run", path])`：**51.4 ms → 5.9 ms（中位，8 次）**，首跑 73 ms 是一次性 argparse 构建。
2. **`launcher/impor_runner.py`：输出合并发送。** 原来一行一次 `sendall`，打印 200 行就是 200 次系统调用。现在按「32 行 / 8KB / 12 ms 任意一条到」合并：`FLUSH_LINES=32`、`FLUSH_BYTES=8192`、`FLUSH_MS=12`。
   → 执行器内部单次执行 **41–65 ms → 11–16 ms**；单元校验：500 行输出 **501 次 sendall → 16 次，内容逐字节一致**；慢速脚本（每行隔 20 ms）仍然立刻出字。
3. **`impor/editor_panels.py`：`show_bottom` 快路径。** 原来每按一次运行都把 6 个面板 `pack`/`pack_forget` 一遍、再刷 6 个标签的字体和底色（5~8 ms），而最常见的情况恰恰是「本来就是 out」。现在用 `winfo_manager()` 判实况，布局重建后自动失效。
   → `_task_run` 同步段 **8.0 ms → 4.4 ms**（后续几轮 2.8–3.0 ms）。

### 试过但回退的（不留代码）

- **运行头 0.4 秒把 `_poll_queue` 压到 4 ms**：同进程 A/B 跑两轮，**两轮都比 20 ms 慢约 3 ms**（`41.6 vs 38.6`、`52.3 vs 49.4`）。原因是 Windows 时钟粒度 15.6 ms，`after(4)` 并不会更早触发。
- **`timeBeginPeriod(1)` 把粒度要到 1 ms**：A/B 里没有任何改善，反而引入一个全局系统设置，删掉。
- 结论：剩下那 22–30 ms 花在 Tk 主循环调度 + 输出面板重绘上，不是轮询间隔，也不是执行器。

---

## 四、回归与复验

```
python tools\_diff_r3.py        # 34 + 7 例，0 差异
python tools\_diff_range.py     # 21 例，0 差异
python tools\_diff_fast.py      # 19 例，0 差异
python tools\_diff_default.py   # 7 例，0 差异（默认 big 模式）
python tools\_interp_speed.py 9 # 整份 5.2 ms（算术 0.6 / 调用 0.4 / 字符串 3.8）
python tools\_interp_ladder.py  # L0 3305.9 → L3 4.4 ms，754.7×
IMPOR_EDITOR_SMOKE=1 python -m impor.editor   # SMOKE PASS
```

差分过程中抓出的两个真 bug（已修）：

1. `for` 体里给循环变量赋值时 VM 退出值算错（fast 得 4、tree 得 100）→ 加 `_vm_writes` 拒绝这种形状。
2. 数组写越界文案错（`list index out of range` vs `list assignment index out of range`）→ 按 `type(bad) is IndexSet` 分支。

新增工具：`tools/_diff_r3.py`、`tools/_run_split.py`（四段拆解）、`tools/_run_ab.py`（同进程交替 A/B）、`tools/_poll_trace.py`（轮询节拍）。

开关：`IMPOR_NO_FASTVM=1` 关虚拟机与原生，`IMPOR_NO_FASTNAT=1` 只关原生，`IMPOR_CONFIG_CACHE=0` 关配置缓存。

---

## 五、没做/待定

1. **版本号仍是 5.17.2**（`VERSION` 与 `impor/version.py` 没动），代码注释和本文写 5.17.8。升不升等你一句话。
2. **`ImporPortable.spec` 已补 `impor.fastnat` 进 hiddenimports**（5.17.7 漏的），但打包本身仍未实际跑过一次。
3. **字符串那一段（5.17.7 结论不变）**：C 朴素实现比纯 Python 还慢，`+` 拼接没有更快的路，2.8–4.2 ms 就是当前语义下的地板。
4. **数组只接一维整型**；元素非 int、字符串下标/方法仍走树遍历。
5. **「运行首行」剩余 22–30 ms** 落在 Tk 主循环与面板重绘上，再往下要动整体渲染（另开一条线，不在本轮）。

---

## 六、回退点

- `_backup_r3_interpreter_before.py` → `impor/interpreter.py`
- `_backup_r3_fastvm_before.py` → `impor/fastvm.py`
- `_backup_r3_fastvm_c_before.c` → `impor/fastvm.c`
- 只回退本条第七目：`impor/config.py` 的缓存块、`launcher/impor_runner.py` 的 `_Stream`、`impor/editor_panels.py` 的 `show_bottom` 快路径——三处彼此独立，删任一处都只影响自己那一段。