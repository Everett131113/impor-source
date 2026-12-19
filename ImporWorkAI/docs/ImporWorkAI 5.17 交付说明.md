# ImporWorkAI 5.17 交付说明：二维卷积 + 多头注意力 + RNN/LSTM（含批量版）+ 统一回归入口

本次交付在 `Impor 5.17.0` 运行时上完成，改动全部落在 `lib/`（纯 `.impor`）与工程脚本，未改语言本体。

## 一、补能力

| 新增 | 位置 | 语义 |
| --- | --- | --- |
| `conv2d` 算子 / `Conv2d` 层 / `ai.conv2d_layer` | `iwa_core` / `iwa_conv` / `imporworkai` | `(cin, cout, k, stride, pad, hh, ww)`，输出边长 `floor((H+2p-k)/s)+1`，四周零填充 |
| `maxpool2d` 算子 / `MaxPool2d` 层 / `ai.maxpool2d` | 同上 | `(k, stride, channels, hh, ww)`，反向按窗内 argmax 回传 |
| `multihead_attention` 算子 / `MultiHeadAttention` 层 / `ai.multihead` | `iwa_core` / `iwa_layer` / `imporworkai` | `(dim, heads)`，`assert heads > 0 and dim % heads == 0`，4 个 `dim×dim` 投影 + 偏置，`params()` 返回 8 个张量 |
| `mha_b` 算子 / `MultiHeadAttentionBatch` 层 / `ai.multihead_batch` | 同上 | `(q, k, v, heads, tl, bs)`；输入 `[B*T, dim]`，第 b 条占第 b*T..b*T+T-1 行，注意力只在条内做 |
| `rnn` / `lstm` 算子 / `RNN`、`LSTM` 层 / `ai.rnn_layer` 等四个工厂 | `iwa_core` / `iwa_rnn` / `imporworkai` | `(x, wih, whh, bih, bhh, hsz, seq)`；`x` 为 `[T, insz]`，`seq=true` 返回 `[T, hsz]`、`false` 返回 `[1, hsz]` |
| `rnn_b` / `lstm_b` 算子 / `RNNBatch`、`LSTMBatch` 层 / `ai.rnn_batch`、`ai.lstm_batch` | 同上 | `(x, wih, whh, bih, bhh, hsz, tl, bs, seq)`；`x` 为 `[B*T, insz]`，`seq=true` 返回 `[B*T, hsz]`、`false` 返回 `[B, hsz]` |

布局约定：**一个样本一行，NCHW 展平，行内下标 `((c*H)+h)*W+w`**；权重 `[cout, cin*kh*kw]` 与 PyTorch `[out,in,kh,kw]` 展平一致。三者的前向与反向都进了 `dispatch_node`，和现有算子共用同一套后序 DFS 反传。

正确性：三个算子 / 三层都做了中心差分梯度校验（eps=1e-5，容差 1e-4），0 处不符；`Conv2d` 用恒等核验证可还原输入、多通道按通道求和；`MaxPool2d` 4×4 → 2×2 取到窗内最大值；`MultiHeadAttention` 前向形状、一步 Adam 训练 loss 下降均通过。这些断言已写进 `iwa_test_ext.impor`（41 → 54 项）。

循环层单独说明：序列是「一个序列 T 行」，逐条模式一次喂一条；`wih` 是 `[hsz, insz]`、`whh` 是 `[hsz, hsz]`，LSTM 的 `wih` 是 `[4*hsz, insz]`、门序 `i, f, g, o`，`c` 初值为零，与 PyTorch `nn.RNN` / `nn.LSTM` 的权重布局一致。反向整段在 `dispatch_node` 里回传（含 `t=0` 的零初值边界）。

正确性：RNN 27 点、LSTM 90 点中心差分全部 0 不符；前向另与独立 Python 参考实现逐位对比（RNN 9 个数、LSTM 末步 3 个数，差 ≤ 1e-16）；语义断言 `RNN` 常数偏置时 `h=tanh(1)`、`LSTM` 全零输入输出 0、`last` 模式等于序列末行。这些已写进 `iwa_test_ext.impor` 第 22/23 节，套件从 54 项增到 **69 项**。新增 `demo_rnn.impor`（LSTM 判断 20 条长度 5 的序列是升序还是降序），20 轮约 24 s、loss 0.704 → 0.00047、准确率 20/20。

### 一之二、批量循环（B 条序列一次算完）

逐条模式每轮要给 20 条样本各建一张图，建图与调度开销远大于算术本身。批量版把 B 条序列**首尾接成一列**：`x` 为 `[B*T, insz]`，第 `b` 条的第 `t` 步落在第 `b*T+t` 行，隐状态按 `[B, hsz]` 展平；一套权重、一张图、一次反向。

- 新算子 `core.rnn_b` / `core.lstm_b`（不动原版），反向 `bw_rnn_b` / `bw_lstm_b` 按条倒序做 BPTT；注册表 `bw_count` 33 → 35。
- 层封装 `RNNBatch` / `LSTMBatch`（构造 `insz, hsz, tl, bs`，`.forward(x)` 整序列、`.forward_last(x)` 只要末步），工厂 `ai.rnn_batch` / `ai.lstm_batch`，已转发进 `imporworkai`。
- 修掉一个真 bug：`seq=false` 时输出只有 `[B, hsz]` 没有时间维，反向若仍按 `(b*T+t)*hsz` 取值会越界，改为 `b*hsz`（rnn_b / lstm_b 各一处）。

正确性（第 25 节，22 项）：与逐条核逐位相同（差 0.0）、`last` 等于各条末行、改一条的输入不影响别条（差 0.0）、四条梯度路径（`rnn_b`/`lstm_b` × 整序列/last）192 个点中心差分 0 不符、两个批量层各过一步 Adam loss 下降。套件 75 → **104 项**。

速度：同一批数据、同样 20 轮 —— `demo_rnn` 逐条 24.3 s → `demo_rnn_batch` 15.7 s，**快 1.55 倍**，准确率一样 20/20。纯前向+反向微基准（×5 轮，B=20/T=5/hsz=4）逐条 4.18 s → 一次 `lstm_b` 3.48 s（快 17%）：省的是建图与调度，算术量不变，所以批次越大、轮数越多，收益越明显。

## 二、提速度

先把 `demo_xor` 的 600 轮拆开计时，热点是 `exp`（`tanh` 用）、`sqrt`（Adam 每步 33 次）、`log`（`bce_logits` 用）。

| 函数 | 旧 | 新 | 同进程 A/B | 精度 |
| --- | --- | --- | --- | --- |
| `sqrt` | 26 次牛顿迭代 | 规约到 [0.25, 4) + 5 次迭代 | 2.5× | 与旧实现逐位相同 |
| `log` | 41 项级数、[0.5, 2] | [0.707, 1.414]、按 \|t\| 取 9/15/23 项 | 1.5× | 绝对误差 ≤ 8.9e-16 |
| `exp` | 15 项 + k 次连乘 | 5/8/13 项自适应 + 平方求幂 | 1.1× | 相对误差 ≤ 8.7e-14 |

Adam 内层把 `lr/(1-β₁ᵗ)` 和 `√(1-β₂ᵗ)` 折叠成常数、元素级只留一次除法（新旧参数差 7e-15，等价）。

端到端 `demo_xor`：整库复制出「旧实现」副本，新旧在同一时间窗内轮流跑、各取 min-of-3 —— **26.24 s → 22.17 s，快 15.5%**。本机负载 30–80% 波动，跨时段绝对值不可比，只认这个配对比值。

值得注意的是：试过把 `sqrt` 批量化成 `sqrt_arr`（一次调用算整条数组），实测**更慢**（多一次数组分配 + 逐元素写入），已放弃；最终还是靠减少迭代次数和折叠常量。

## 三、工程化

| 交付物 | 用法 |
| --- | --- |
| `lib/run_tests.ps1` | `pwsh -File lib\run_tests.ps1`：跑三个套件、爬 `[PASS]/[FAIL]` 行、打汇总表，有失败退出码 1 |
| | `-Suite core|all|ext` 只跑一个；`-File xxx.impor` 跑任意脚本；`-Python` 指定解释器 |
| `lib/run_tests.bat` | 双击即跑（找不到 pwsh 自动退回 powershell） |
| `release.ps1` | 发布门禁：先跑 `run_tests.ps1`（三套件），再跑语言侧专项 `tests.test_v5173_fixes`，两关全绿才继续；`-SkipPackage` 只跑回归，`-SkipLang` 跳过语言侧，`-DryRun` 只看流程 |
| `package.ps1` | 打包 `dist\Impor-<版本>-Windows-x64.zip` + `.sha256`（先写 `.partial` 再改名）：跳过缓存与历史遗留，并把 `lib\` 一起放进包根；包名以 `VERSION` 为准（目录名可沿用历史） |

失败路径已实测：故意放一条 `[FAIL]` 的套件，`run_tests.ps1` 正确报 FAIL 并返回退出码 1，`release.ps1` 随即中止、不产出发布包。

真实发布包已重打并验证：`dist\Impor-5.17.3-Windows-x64.zip` 79.42 MB（源目录 149.5 MB）、SHA256 `EBC4EE77…054DD563`。包名取 `VERSION`（目录名仍是历史上那个 `Impor 5.17.0`）。包里带 `lib\`（61 个文件，含批量版 MHA/RNN/LSTM），排除 54 个顶层条目（`_backup_*`、`_旧编辑器启动器_*`、`_run_tmp`、内层旧 `dist`、`c1…c14` 与 `tb*` 实验 exe、跑批 txt），并清掉了深层缓存目录（`__pycache__`、`.impor-cache`、WebView2 的 `*.WebView2` 缓存 10.7 MB/188 个文件）。实测把 zip 解压到临时目录后，`python -m impor --version` 报 5.17.3、`python -m impor run lib\iwa_test_ext.impor` 104 项 0 失败、包内 `ImporPortable.exe run lib\iwa_test_core.impor` 全通过 —— 即「解压就能自检」。

## 三之二、反向分发改成表驱动

`dispatch_node` 原来是 438–1468 行里的一串 `if op == "..."`：33 个分支、约 1030 行挤在一个函数里，加一个算子要往里插代码，还得靠变量前缀（`c2*`/`p2*`/`rn*`/`ls*`）人工避免撞名。现在拆成 33 个 `bw_<算子名>(t, g)` 函数，配两张同下标的平行数组 `bw_ops` / `bw_fns` 和 `bw_count`，`dispatch_node` 只做一次线性查表。

配套加了两件事：
- **漏登记会炸**：查表没命中时打印「反向未注册的算子：xxx」再断言失败，不会静默算出错梯度。
- **一致性测试**：`iwa_test_ext.impor` 第 24 节校验两张表长度、无重名、名字与下标对得上、未注册返回 false，并把一批真实图（matmul/relu/sigmoid/log/exp/transpose、maxpool2d、mha、rnn、lstm）里出现过的 24 个节点算子逐个查表。套件从 69 项增到 **75 项**。

性能上不宣称收益。配对 A/B（旧库副本 vs 新库，同窗口交替、取 min）：`demo_xor` 11.81 s → 11.89 s（−0.7%，噪声内）；`ext` 9.12 s → 9.82 s、`all` 31.31 s → 30.81 s，两边互有胜负。中途试过一版「每行一个 `[名字, 函数]` 数组」的写法，每次查表都复制一行，`demo_xor` 慢了 8.5%，才改成平行数组 + 按使用频率排序，把这点回吐抹平。**这次改的是结构，不是速度。**

## 四、顺手修掉的潜伏 bug

`EarlyStopping` 与 `Checkpoint`（`iwa_train.impor`）的构造函数被写成 `def __init(...)`，少了一个尾下划线。解析器不报错，把它当普通方法收下，于是 `new` 时初始化从未执行、属性全缺。

排查时一度怀疑是「模块级类的 `__init__` 偶发不执行」，最后用最小复现锁定了拼写差异：正确写法与错误写法只差一个 `_`，而报错只在读属性时才出现（`实例无属性 dim [E1006]`）。两条都已修正，这条坑也写进了 `lib/README.md` 的踩坑记录。

## 五、回归结果（Impor 5.17.4）

```
core  内核自测       27 项  0 失败   0.8 s
all   全库自测       32 项  0 失败  ~30 s
ext   扩展能力自测  112 项  0 失败  ~21 s
```

一条命令跑完（`pwsh -File lib\run_tests.ps1`）全绿，退出码 0。

语言自带测试：17 个模块的子集（`test_impor` / `v28` / `v42*` / `v36` / `v40` / `v43` / `v44` / `v49`–`v53` / `semantic_honesty` / `strict_declarations` / `v5173_fixes`）共 **399 项 0 失败**（21 项 skip）。其中 `tests/test_v5173_fixes.py` 已从 10 项扩到 21 项，专门盯两轮语言修复。

`demo_xor` 仍为准确率 1.0、输出 `[0, 1, 1, 0]`。

## 六、语言本体修复（5.17.3）

前几轮只动 `lib/`，这一轮按《Impor 语言缺陷清单》的优先级改解释器本体（`Impor 5.17.3/impor/*.py`），清单里排前三的 #1/#6/#2 全部落地，另顺带修掉 #3、#7：

| 清单项 | 改动 | 用户可见变化 |
| --- | --- | --- |
| #1 `def __init` 少尾下划线 | `parser.py` 在类体里扫出 `__init*` 就抛 `E2099`，`errors.py` 新增 `why` 字段 | 当场报「构造函数名写错」，带改名建议，不再等到读属性才炸 |
| #2 `export a b c` | `parser._parse_export` 同一行继续吃标识符 | 三个名字全部生效 |
| #6 断言失败不回显 | 新增 `impor/assert_src.py`（AST 反渲染 + 纯表达式探针）+ `visit_AssertNode` + C 后端代码生成 | `断言失败：x < y（x=50，y=10）`；产物侧至少带条件文本 |
| #3 `new` 只认简单类名 | `parser` new 分支吃限定名 + `interpreter._resolve_new_class` | `new ai.optim.Adam(p, 0.05)` 直接可用（库文档一直这么写，之前是运行期报「ai 不是类」） |
| #7 栈帧缺自身位置 | `_call` 在原生异常弹出本帧前留快照；`inline.py` 在被内联的子树上留名字，`ctrans.py` 据此补 `rt_trace_push/pop` | 除零这类错误现在解释器和产物都打全 `-> b（第4行）` / `a（第5行）` |

顺带修掉的跨后端与工程问题：

- `cli.py` 3 处 `render_diagnostic` 没把 `hint`/`why` 传下去，所有语法错误的精准建议都被通用文案盖掉；
- 产物 `type(null)` 返回 `"null"`、解释器返回 `"NoneType"`，同一脚本换后端输出不同 → 统一 `NoneType`；
- `RecursionDeep` 与 `RecursionError` 共用 `E1011` 导致错误码表重复 → `RecursionDeep` 改用 `E1016`，`docs/errors.md` 补行与锚点；
- 三条陈旧的测试期望（`test_v28` 的断言文案、`test_v42_diag` 的产物 stdout、`test_v40` 的全局 live 计数）按实际语义更正，另两条 `interface`/`abstract` 用例已随语言实现更新。

速度侧：给内联调用补帧会多两次 `rt_trace_push/pop`，实测没有吃掉内联的收益 —— `demo_xor` 同窗口交替 A/B（默认带补帧 vs `IMPOR_NO_INLINE=1`）：10.60 s vs 10.85 s、11.18 s vs 11.76 s，默认仍更快。

## 七、清单收尾（5.17.4）

清单里剩下的 #8/#10 与库侧 #4/#5/#11 全部落地，同时补了 `assert 条件, "说明"`：

| 清单项 | 改动 | 用户可见变化 |
| --- | --- | --- |
| #10 属性链不能当左值 | `parser` 的 `var/set` 分支改成循环，一路吃 `.名字` 与 `[下标]` | `set self.opt.lr = 0.01`、`set b.items[1][0] = 9` 都能写 |
| #8 无默认参数 | `parser._parse_params` 记 `param_defaults`（必填不能跟在小尾巴后面）；`Closure.defaults` 绑参后按位求值（可引用前面的参数）；`typecheck` 按 `[形参-默认数, 形参]` 区间放行；C 后端只收字面量默认值 | `def f(a, b = 10)`、`def g(a, k = a * 2)`、构造器/方法默认值都可用；少传必填参数仍报「需要 2 个参数」 |
| 附带 | `AssertNode.msg` + `assert 条件, "说明"` | 失败时先打说明、再回显条件：`两数相加应该大于 5` / `断言失败：1 + 1 > 5（1 + 1=2）` |
| #4 形状报错误导 | `iwa_core.shape_rc` 统一解析，`zeros/ones/uniform` 两种写法都收 | `zeros(3, 4)` 与 `zeros([3, 4])` 等价；`zeros(3)` 给出「形状要写成 [行, 列] 或直接 zeros(行, 列)」 |
| #5 `param.grad` 初值为空 | `param` 设 `req` 时同步填 `arrfill(rows*cols, 0.0)` | `param(...).grad` 立刻可读可累加，不必先 `zero_grad()` |
| #11 命名空间不一致 | 新增 `tools/gen_ai_ns.py`，扫描各 `iwa_*.impor` 顶层 def 生成 123 个转发 + export（幂等，`--check` 可当门禁） | `ai.add_row`、`ai.onehot`、`ai.tanh_t` 这类直接可用，不必再记 `ai.core.` 前缀 |

回归（5.17.4）：core 27 / all 32 / **ext 112**（新增 8 项：两种形状写法、错误提示、param 梯度、三条命名空间转发）全绿；语言侧 17 模块 **399 项 0 失败**（21 skip），`test_v5173_fixes` 从 10 项扩到 21 项（新增链式左值、默认参数 7 项、assert 说明 2 项）。

## 八、发布产物（5.17.4）

`dist\Impor-5.17.4-Windows-x64.zip`（79.43 MB）+ `.sha256`，SHA256 `2B067139DC714FEE7DC924D3E5665ECF908EECC7CC7A74C0E1697DF7E2461DCA`。解压实测：`python -m impor --version` → `Impor (I++) 5.17.4`；`python -m impor run lib\iwa_test_core.impor` 全部通过；`lib\iwa_test_ext.impor` 112 项 0 失败。

发布门禁（`pwsh -File release.ps1`）：lib 三套件 → `tests.test_v5173_fixes`（21 项）→ 打包，任一环失败即中止。

## 九、边界

- 无 GPU；`MultiHeadAttention` 无 mask、不做跨样本批注意力；循环层只有单层单向（无堆叠、双向、dropout）；批量版要求同批 `T` 一致（变长序列自己补齐）。
- `Conv2d` 的 `hh/ww` 是建图时写死的输入尺寸，换分辨率要重建层。
- 纯解释执行，性能提升是常数级优化，不改变量级结论：适合玩具规模模型、教学与语言完备性回归。
- 默认参数只做「位置参数默认值」：不支持具名实参（`f(b = 2)`）；C 后端只认字面量默认值，遇到 `def g(a, k = a * 2)` 这类会在编译期明确拒绝并提示改用解释器。
- `ai.` 顶层转发覆盖的是**函数**（123 个），类仍走子模块路径（`ai.core.Tensor`、`ai.optim.Adam`）；子模块新增函数后重跑 `python tools/gen_ai_ns.py`。