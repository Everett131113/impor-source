# ImporWorkAI（纯 `.impor` 机器学习库）

不依赖 `imporai`、不依赖 `imporai.dll`、不写一行 Python/C —— 张量、自动求导、层、损失、优化器、调度器、训练循环、指标、存取全部用 Impor 自己实现。

已用两个运行时实测通过：`About_Impor\Impor 5.6.0\ImporPortable.exe` 与 `ImporWorkAI\Impor 5.2.0\ImporPortable.exe`；当前主线在 `ImporWorkAI\Impor 5.17.0`（`python -m impor run`）上做回归。

## 为什么做这个

1. **让 Impor 自包含地跑 AI**——语言自带运行时，不再需要外挂 Python 后端。
2. **当语言完备性回归测试**——类、闭包、模块、数组、浮点、字符串、JSON、文件 IO 全被真实压到，任何语义退化立刻暴露。
3. **可分发的小模型运行时**——单份 `.impor` + 一个解释器，就能在别人机器上加载 `.iwa` / `.json` 权重推理。

## 快速开始

```impor
import imporworkai as ai

ai.set_seed(1)
var x = ai.tensor([[0.0, 0.0], [0.0, 1.0], [1.0, 0.0], [1.0, 1.0]])
var y = ai.tensor([[0.0], [1.0], [1.0], [0.0]])

var model = ai.mlp([2, 8, 1], "tanh")
var opt   = ai.adam(model.params(), 0.05)

var hist = ai.fit(model, opt, "bce", x, y, [], 200, 4, true, 50)
print(hist["last"])
print(ai.predict_proba(model, x).to_rows())
```

运行（脚本所在目录即模块搜索路径）：

```
cd lib
ImporPortable.exe run demo_xor.impor
```

## 二维卷积与多头注意力

```impor
import imporworkai as ai

// 一个样本一行：NCHW 展平，行内下标 ((c*H)+h)*W+w
var conv = ai.conv2d_layer(1, 4, 3, 1, 1, 6, 6)   // cin, cout, k, stride, pad, hh, ww
var pool = ai.maxpool2d(2, 2, 4, 6, 6)            // k, stride, channels, hh, ww
var x = ai.param([[/* 6*6=36 个数 */]])
var h = ai.relu(conv.forward(x))                  // 1 × (4*6*6)
var p = pool.forward(h)                           // 1 × (4*3*3)

var mha = ai.multihead(8, 2)                      // dim=8，2 头，每头 4 维
var seq = ai.tensor([[/* 3 行 × 8 列：3 个时间步 */]])
var out = mha.forward(seq)                        // 3 × 8
```

权重布局对齐 PyTorch：`w` 是 `[cout, cin*kh*kw]` 展平，输出边长 `floor((H+2p-k)/s)+1`，四周零填充；`MaxPool2d` 反向按窗内 argmax 回传。`MultiHeadAttention` 内部是 4 个 `dim×dim` 投影 + 4 个偏置，`params()` 返回 8 个张量。批量版 `MultiHeadAttentionBatch(dim, heads, tl, bs)` 吃 `[B*T, dim]`，注意力只在条内做（`core.multihead_attention_b`），权重布局与单条版完全一致。

## 循环层 RNN / LSTM

序列不是「一个样本一行」，而是**一个序列 = T 行**，每行一个时间步（`x` 为 `[T, insz]`）。逐条模式一次喂一条序列；要一次算 B 条，用下面的批量版。

```impor
import imporworkai as ai

var r = ai.rnn_layer(2, 4)        // 输入 2 维、隐层 4 维，返回整条序列 [T, 4]
var l = ai.lstm_last(2, 4)        // 同上，但只返回最后一步 [1, 4]，接分类头用

var x = ai.tensor([[0.5, 0.1], [0.4, 0.2], [0.3, 0.5]])
var seq = r.forward(x)            // 3 × 4
var z = ai.linear_layer(4, 1).forward(l.forward(x))   // 1 × 1
```

权重布局对齐 PyTorch：`wih` 是 `[hsz, insz]`、`whh` 是 `[hsz, hsz]`；LSTM 的 `wih` 是 `[4*hsz, insz]`，门序 `i, f, g, o`（和 `nn.LSTM` 一致），`c` 的初值为零。四个工厂：`rnn_layer` / `rnn_last` / `lstm_layer` / `lstm_last`；底层核是 `core.rnn(x, wih, whh, bih, bhh, hsz, seq)` 与 `core.lstm(...)`，反向由 `bw_rnn` / `bw_lstm` 整段回传（含 `t=0` 的零初值边界）。

### 批量版：B 条序列一次算完

批量核不再把序列竖起来，而是**把 B 条序列首尾接成一列**：`x` 为 `[B*T, insz]`，第 `b` 条的第 `t` 步落在第 `b*T+t` 行；隐状态按 `[B, hsz]` 展平。

```impor
var rec = ai.lstm_batch(1, 4, 5, 20)      // insz=1, hsz=4, T=5, B=20
var xb = ai.from_flat(vals, 100, 1)       // 20 条 x 5 步 = 100 行
var last = rec.forward_last(xb)           // [B, hsz] = 20x4，接分类头
var all  = rec.forward(xb)                // [B*T, hsz] = 100x4，要逐步输出时用
```

底层：`core.rnn_b(x, wih, whh, bih, bhh, hsz, tl, bs, seq)`、`core.lstm_b(...)`（`tl`=T、`bs`=B）；反向是 `bw_rnn_b` / `bw_lstm_b`，按条倒序做 BPTT。**`seq=false` 时输出只有 `[B, hsz]`，没有时间维**（这里踩过坑：反向若仍按 `(b*T+t)*hsz` 取值会越界，已按 `b*hsz` 修正）。

## 文件清单

| 文件 | 作用 |
| --- | --- |
| `iwa_core.impor` | 数值内核：`Tensor`（惰性梯度）、后序 DFS 反传、**表驱动反向注册表**（35 个 `bw_*` + `dispatch_node` 查表）、全部算子与融合算子 |
| `iwa_nn.impor` | 层：`Linear`/`ReLU`/`Sigmoid`/`Tanh`/`Softmax`/`Dropout`/`Sequential`/`mlp` |
| `iwa_layer.impor` | 进阶层：`BatchNorm1d`（训练/推理双态）、`LayerNorm1d`、`Embedding`、`SelfAttention`、`MultiHeadAttention`（多头，`dim` 必须被 `heads` 整除）与批量版 `MultiHeadAttentionBatch`、`PositionalEncoding` |
| `iwa_conv.impor` | 卷积：`Conv1d`/`MaxPool1d`、**`Conv2d`/`MaxPool2d`**（NCHW 展平、一行一样本），`Flatten` |
| `iwa_rnn.impor` | 循环：**`RNN`、`LSTM`**（整序列 / last 两态）与**批量版 `RNNBatch`、`LSTMBatch`**（B 条序列一次算完），工厂 `rnn_layer`/`rnn_last`/`lstm_layer`/`lstm_last`/`rnn_batch`/`lstm_batch` |
| `iwa_util.impor` | 诊断：`grad_check`（中心差分校验任意自定义层）、`param_count`、`summary` |
| `iwa_loss.impor` | 损失：MSE / BCE / BCE-logits / 加权 BCE / Huber / 交叉熵 / 标签平滑 / Hinge |
| `iwa_optim.impor` | 优化器：SGD / Momentum / Adam / AdamW / RMSProp / Adagrad / NAdam；调度器：Step / Cosine / Exponential / Plateau |
| `iwa_train.impor` | 训练器：切批、`fit`、`evaluate`、`predict_*`、`EarlyStopping`、`Checkpoint` |
| `iwa_export.impor` | 单文件模型导出：把权重"编译"成一份无任何 import、可直接 `run` 的 `.impor` 文本 |
| `iwa_data.impor` | 数据：分批、切分、标准化、min-max、one-hot、k 折、随机切分 |
| `iwa_metrics.impor` | 指标：准确率 / 混淆矩阵 / PRF / Macro-F1 / MSE / MAE / R² / Top-k / AUC / 每类准确率 |
| `iwa_io.impor` | 存取：`.iwa` 二进制权重、IWA2 JSON（带 meta）、`exists`、`summary` |
| `iwa_math.impor` | 缺什么造什么：`sin`/`cos`/`tan`/`atanh`/`log1p`/`expm1`（12 项泰勒 + 2π 规约） |
| `imporworkai.impor` | 统一入口：手写包装 + `tools/gen_ai_ns.py` 生成的 **123 个转发**，子模块里的函数基本都能直接写成 `ai.xxx` |
| `iwa_test_core.impor` | 内核自测：数学精度 + 形状 + 4 组数值梯度校验（27 条检查） |
| `iwa_test_all.impor` | 全库自测 32 项 |
| `iwa_test_ext.impor` | 扩展能力自测 112 项（含 Conv2d / MaxPool2d / MultiHeadAttention / RNN / LSTM 的语义与梯度、三个批量核与逐条核逐位一致 + 各条互不串味、反向注册表一致性、形状两种写法、`param` 梯度初值、`ai.` 转发） |
| `run_tests.ps1` / `run_tests.bat` | 统一测试入口：一条命令跑完上面三个套件、汇总表格、失败即退出码 1 |
| `demo_xor` / `demo_binary` / `demo_multiclass` / `demo_regression` / `demo_advanced` / `demo_export` / `demo_cnn` / `demo_rnn` / `demo_rnn_batch` | 九份示例 |
| `bench.impor` / `bench_grad.impor` | 性能基准 / 建图与不建图对比 |
| `smoke.impor` | 冒烟脚本 |

## API 一览

```
ai.tensor(rows)            ai.from_flat(arr, r, c)     ai.param(rows)     ai.zeros(r, c)
ai.add/sub/mul/div/scale/neg    ai.matmul/linear/transpose
ai.relu/tanh/sigmoid/softmax/softmax_t/log/exp/sqrt/powf
ai.sum_all/len_of            .backward()  .zero_grad()  .to_rows()  .flat()
ai.mse / bce / bce_logits / bce_weighted / huber / xent / xent_smooth / hinge
ai.mlp(sizes, act)  ai.sequential(layers)  ai.linear_layer(fin, fout)
ai.batchnorm(n)  ai.layernorm(n)  ai.embedding(vocab, dim)  ai.attention(dim)  ai.positional(dim, len)
ai.conv1d_layer(cin, cout, k, stride)  ai.maxpool(window, stride, channels)  ai.flatten()
ai.conv2d_layer(cin, cout, k, stride, pad, hh, ww)  ai.maxpool2d(k, stride, channels, hh, ww)
ai.multihead(dim, heads)  ai.multihead_batch(dim, heads, tl, bs)
ai.rnn_layer(insz, hsz)  ai.rnn_last(insz, hsz)  ai.lstm_layer(insz, hsz)  ai.lstm_last(insz, hsz)

ai.rnn_batch(insz, hsz, tl, bs)  ai.lstm_batch(insz, hsz, tl, bs)
ai.grad_check(name, loss_fn, params, eps)  ai.grad_check_report(...)  ai.param_count(params)  ai.summary(model)
ai.plateau(opt, factor, patience, min_lr)  ai.read_csv(path, skip)  ai.write_csv(path, rows)  ai.read_csv_xy(path, skip, label_col)
ai.sgd / momentum / adam / adamw / adagrad / nadam / rmsprop
ai.step_lr / cosine_lr / exponential_lr
ai.fit(model, opt, kind, x, y, labels, epochs, bs, shuffle, verbose)  ai.evaluate(...)
ai.early_stopping(patience, min_delta)          ai.predict_raw / predict_proba
ai.set_grad_mode(false)   // 推理模式：不建图、省内存
ai.save_model / load_model / save_json / read_meta / emit_model
ai.minmax_scale / kfold / random_split / onehot / standardize
ai.accuracy / confusion / prf / macro_f1 / topk_accuracy / binary_auc / r2
ai.sin / cos / tan / atanh / pi
```

不支持的地方都已绕过：无 `**`/变参、默认参数只做位置形式（不支持 `f(b = 2)` 具名实参）。`new` 限定类名、属性链左值、位置默认值在 5.17.4 都已可用。

## 实测结果

| 项目 | 结果 |
| --- | --- |
| `iwa_test_core.impor` | 27 条检查全部通过（MLP+bce、softmax_xent、linear+mse、relu 两层 四组梯度均对上） |
| `iwa_test_all.impor` | 共 32 项，失败 0（5.17 上约 58–63 s） |
| `iwa_test_ext.impor` | 共 112 项，失败 0（5.17.4 上约 21 s） |
| `demo_xor.impor` | 准确率 1.0，输出 `[0.0, 1.0, 1.0, 0.0]` |
| `demo_binary.impor` | 准确率 1.0，存盘再载入前后输出差 0.0 |
| `demo_multiclass.impor` | 准确率 1.0，三类 P/R/F1 全 1.0 |
| `demo_regression.impor` | MSE 0.0075，R² 0.996 |
| `demo_advanced.impor` | 加 BatchNorm 的两层网络 60 轮余弦退火，训练集准确率 1.0、混淆矩阵 `[[40,0],[0,40]]`；BatchNorm 输出均值 0.0；LayerNorm 单行 `[-1.34, -0.45, 0.45, 1.34]`；注意力输出 3×8；词嵌入 3×4；位置编码 sin/cos 对上 |
| `demo_cnn.impor` | 一维卷积网络（conv 1→4 k=3 → relu → pool 2/2 → linear 20→2）识别上升/下降信号：60 轮训练 86 s，训练集准确率 1.0、混淆矩阵 `[[40,0],[0,40]]`；单条上升信号 logits `[5.09, -8.05]`，下降信号 `[-6.34, 3.40]` |
| `demo_rnn.impor` | LSTM(last) 4 维 → 线性 → BCE，判断 20 条长度 5 的序列是升序还是降序（±0.02 抖动）：逐条训练 20 轮约 24 s，平均 loss 0.704 → 0.00047，准确率 20/20 |
| `demo_rnn_batch.impor` | 同一任务改批量 LSTM：20 条拼成 100 行，一次前向/反向，20 轮约 15.7 s，loss 0.704 → 0.113，准确率 20/20；同窗口交替跑 24.3 s → 15.7 s（**1.55 倍**） |
| 批量 vs 逐条（前向+反向 ×5，B=20/T=5/hsz=4） | 逐条 4.18 s → 一次 `lstm_b` 3.48 s（**快 17%**）：省的是建图与调度，算术量不变 |
| 批量注意力 vs 逐条（前向+反向 ×5，B=8/T=6/dim=8/2 头） | 2.34 s → 2.31 s（**1%，噪声内**）：注意力本身计算量大，建图开销占比小，批量化在这里主要是接口收益，不是速度收益 |

新增层与损失的梯度全部做过中心差分校验（步长 1e-5，容差 1e-4）：BatchNorm 训练态与推理态两条路径、LayerNorm、Embedding 的行散射回传、自注意力 8 个参数张量、Huber、加权 BCE、标签平滑交叉熵。

### 性能（本机 Windows，ImporPortable 5.6.0）

| 基准 | 优化前 | 优化后 |
| --- | --- | --- |
| matmul 64×16×16 ×100 | 23.18 s | 21.48 s（−7%） |
| linear 64×16→16 前向+反传 ×100 | 45.58 s | 40.42 s（−11%） |
| MLP 16-32-16-4 bs64 训练一步 ×50 | 166.66 s | 157.83 s（−5%） |

推理模式（`ai.set_grad_mode(false)`）不建图，前向耗时与训练模式基本持平（约 0.95×，解释器算术占绝对大头），但省掉整张计算图的节点与梯度数组，内存占用明显下降，适合批量推理与部署。

### 性能第二轮（5.17 上重做）

这一轮先把耗时拆开看：`demo_xor` 的 600 轮里，`tanh` 走的 `exp`、Adam 每步 33 次 `sqrt`、`bce_logits` 的 `log` 是三个热点。

| 标量函数 | 旧实现 | 新实现 | 同进程 A/B | 精度变化 |
| --- | --- | --- | --- | --- |
| `sqrt` | 固定 26 次牛顿迭代 | 先规约到 [0.25, 4) 再 5 次迭代 | **2.5×** | 与旧实现逐位相同（相对误差 0） |
| `log` | 41 项级数、区间 [0.5, 2] | 区间 [0.707, 1.414]、项数按 \|t\| 自适应（9–23 项） | **1.5×** | 绝对误差 ≤ 8.9e-16 |
| `exp` | 15 项 + k 次连乘 2 | 15→13 项自适应（5/8/13）、2^k 改平方求幂 | 1.1× | 相对误差 ≤ 8.7e-14 |

Adam 内层把 `lr/(1-β₁ᵗ)` 与 `√(1-β₂ᵗ)` 折叠成一个常数，元素级只留一次除法（参数差 7e-15，等价）。

端到端：`demo_xor` 用「整库复制成旧实现、新旧轮流跑、各取 min-of-3」的配对测法，**26.24 s → 22.17 s，快 15.5%**（本机负载 30–80% 波动，绝对值不能跨时段比较，只认这个配对比值）。

## 部署形态：单文件模型（这一项真的比 PyTorch 省）

`iwa_export` 把训练好的权重"编译"成一份 `.impor` 文本：不 import 任何模块、不带优化器与梯度代码、激活函数（exp/tanh/sigmoid）按同一算法内联，解释器直接 `run` 就出结果。

```impor
import imporworkai as ai
ai.emit_model("model_xor.impor", [2, 8, 1], "tanh", model.params(), "XOR 2-8-1", [[0.0, 0.0]])
```

实测（XOR 2-8-1 tanh，33 个参数）：

| 指标 | 结果 |
| --- | --- |
| 模型文件 | 2.7 KB 纯文本，人类可读、可 diff、可手改 |
| 依赖 | 0（无 import、无 torch、无 numpy、无 Python 环境） |
| 输出一致性 | 与库内推理逐位一致；**5.2.0 与 5.6.0 两个运行时输出完全相同**（`-7.155497722348414`、`5.672984446355564`、`5.426689726838957`、`-5.743666445009957`） |
| 冷启动耗时 | 3.9 s（空脚本 4.5 s，说明模型本身开销≈0，全是便携版解释器启动） |
| 反序列化风险 | 无（纯文本，不存在 pickle 执行任意代码的通道） |

对照：PyTorch 光 CPU 版 wheel 就 195 MB，带 CUDA 的 1.8 GB<RichMediaReference>["https://pypi.io/project/torch/2.8.0/","https://discuss.pytorch.org/t/pytorch-2-0-distribution-that-uses-cuda-only-if-available/177230/2"]</RichMediaReference>，还要匹配 Python 版本与驱动；本机没装 torch，而这份 122 KB 的库已经在跑。**所以"更厉害"成立在部署、体积、可审计、跨版本确定性这几条轴上；算力与规模上永远赢不了 PyTorch，本仓库不宣称、也不做假优化。**

## 设计要点

- **惰性梯度**：`req` 为假时 `grad` 不分配，`accum` 首次累加才开辟空间。
- **融合算子**：`linear` 一次遍历完成 matmul+bias，反向一次分发算 gx/gw/gb；`mse` 融合标量损耗；`bce_logits` 内部走稳定版 sigmoid。
- **热路径指针化**：`matmul` 内层用下标递增（`wp += n`）替代乘法定位，`arrfill` 预分配替代 `arrappend`。
- **表驱动反向**：`dispatch_node` 不再是一串 `if op == "..."`，而是两张平行数组 `bw_ops` / `bw_fns`（同下标）加线性查表；算子按使用频率排序，常用算子少比较。查不到就打印算子名并断言失败，漏登记不会静默跳过。
- **正确性靠数值校验**：统一 `check_grad` 做中心差分，任何新算子必须过这一关。
- **双运行时兼容**：5.2.0 与 5.6.0 上同一套代码、同一批测试全过，只用两版都稳定的内建。

## 加一个算子（四步）

1. 写前向，最后用 `wrap_out(out, [输入们], "op名", 需要缓存的量, [], extra)` 收尾 —— 这一步决定反向能拿到什么（`t.a` / `t.b` / `t.extra`）。
2. 写反向 `def bw_<op名>(t, g)`，签名固定 `(t, g)`，从 `t` 上取缓存、往 `t.a` / `t.b` 的 `grad` 里累加，末尾 `return 0`。
3. 在 `bw_ops` 和 `bw_fns` **同名同下标**各加一项，并把 `bw_count` 加一。
4. 在 `iwa_test_ext.impor` 里补语义断言 + `check_grad`。注册表那节会自动校验两张表长度、重名、下标，以及图里每个算子是否都登记过。

查表没命中时 `dispatch_node` 会打印「反向未注册的算子：xxx」再断言失败，所以第 3 步漏了会当场炸，不会静默算出错误梯度。

## 已知限制

- 纯解释执行，规模上限低：全连接几万参数、单步毫秒到秒级；适合玩具模型、教学与语言自测，不适合真训练大模型。
- 无 GPU。已有**一维**卷积与池化（`Conv1d`/`MaxPool1d`）、**二维**卷积与池化（`Conv2d`/`MaxPool2d`）、单头 `SelfAttention` 与多头 `MultiHeadAttention`（无 mask、无跨样本批注意力）、`RNN`/`LSTM` 与它们的批量版 `RNNBatch`/`LSTMBatch`、`MultiHeadAttention` 与批量版 `MultiHeadAttentionBatch`。
- `Conv2d` 的 `hh/ww` 是**构图时写死的输入尺寸**（和这个库其他层一样按形状建图），换输入分辨率要重建层。`RNN`/`LSTM` 的输入长度 `T` 则不是写死的：同一层可以喂不同步数的序列。
- 无 `sqrt/exp/log/tanh/sin/cos` 内建，全部靠 `iwa_math` 与牛顿迭代自造；`sqrt` 相对误差 1e-15 量级，`exp` 约 1e-14，`log` 绝对误差约 1e-15。
- `PositionalEncoding` 的频率用 `j/2` 浮点除法，与标准 transformer 的 `floor(j/2)` 略有差别。
- 循环层只有**单层单向**：无堆叠、无双向、无 dropout、无 stateful 状态返回（要接着上一段跑就自己把上一步 `h`/`c` 拼进序列喂回去）。批量版要求同一批里 `T` 一致（变长序列自己补到同一长度）；多头注意力仍是一次一条序列，没有跨样本批。

## 踩坑记录（库开发中确认的语言行为）

> 5.17.3 起下面几条里有的已经被**改语言本体**修掉了，逐条标了「已修」；没标的仍然有效。

- 模块里**一旦出现 `export`**，未列出的名字对导入方完全不可见；没有 `export` 的模块全部可见。
- `export a b c` 这种单行多名字写法在 5.6.0 上只生效第一个，**每个名字单独一行 `export x` 最稳**。（5.17.3 已修：三个名字都生效；旧代码不必改。）
- `new` 只认简单类名：`new ai.Tensor(...)` 不可用，改 `ai.from_flat(...)`；类内用 `new Conv1d(...)` 可以。（5.17.3 已修：`new ai.optim.Adam(...)` 这类限定名可用，无括号的 `new A.b` 语义不变。）
- 属性链左值赋值不可用（`set self.opt.lr = ...` 报错），要用模块级函数（`set_lr(opt, lr)`）。（5.17.4 已修：`set self.opt.lr = 0.01`、`set b.items[1][0] = 9` 都能写。）
- `zeros(shape)` 收的是**列表** `[r, c]`，且返回非参数张量；要可训练必须 `param([[0.0, ...]])`。（5.17.4 起 `zeros(3, 4)` 与 `zeros([3, 4])` 等价；写错会直接告诉你该怎么写。`param(...)` 的 `grad` 建好即全 0。）
- 数字拼字符串必须 `to_str(...)`；`int / float` 不隐式转换，除法前用 `to_num`。
- **构造函数必须写全 `def __init__(...)` 的双下划线**。写成 `def __init(...)`（少一个尾下划线）解析器不报错，它只是当普通方法收下，`new X(...)` 于是不执行任何初始化，之后第一次读属性才报 `实例无属性 xxx [E1006]`，排查成本极高。库里 `EarlyStopping`、`Checkpoint` 曾因此从未初始化，已修。（5.17.3 已修：这种写法解析期就报 `E2099`。）
- 断言失败现在会回显条件（解释器还带两侧取值，如 `断言失败：x < y（x=50，y=10）`）；产物侧 5.17.3 起也带条件文本。
- `--no-native` / `--no-fast` 这类**开关要写在脚本路径前面**，写在后面会被当成脚本参数传给程序本身。

## 命令

```powershell
# 一条命令跑完三个套件（推荐）
pwsh -File lib\run_tests.ps1
pwsh -File lib\run_tests.ps1 -Suite ext        # 只跑扩展套件
pwsh -File lib\run_tests.ps1 -File demo_xor.impor   # 跑任意脚本并按 [PASS]/[FAIL] 汇总

# 发布：先卡回归，全绿才打包
pwsh -File release.ps1 -DryRun
pwsh -File release.ps1
```

打出来的包根会多一个 `lib\`（`package.ps1 -NoLib` 可关掉），解压后进包目录 `python -m impor run lib\iwa_test_core.impor` 就能自检。

在 `Impor 5.17.0` 目录下用 `python -m impor run` 单跑（cwd 必须是解释器根目录，`..\lib\` 是脚本路径）：

```
cd "Impor 5.17.0"
python -m impor run ..\lib\iwa_test_core.impor
python -m impor run ..\lib\iwa_test_all.impor
python -m impor run ..\lib\iwa_test_ext.impor
python -m impor run ..\lib\demo_advanced.impor
python -m impor run ..\lib\demo_export.impor
python -m impor run ..\lib\demo_cnn.impor
python -m impor run ..\lib\demo_rnn.impor
python -m impor run ..\lib\model_xor.impor
python -m impor run ..\lib\bench.impor
```
