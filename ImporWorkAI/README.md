# ImporWorkAI — Impor 5.17 交付目录

## 目录内容

| 条目 | 说明 |
|---|---|
| `Impor 5.17.0/` | 完整安装目录（VERSION **5.17.4**，可直接运行；目录名沿用历史，未改名） |
| `lib/` | 纯 `.impor` 机器学习库 ImporWorkAI（6000+ 行，无 Python/C 依赖） |
| `lib/run_tests.ps1` / `run_tests.bat` | 统一测试入口：一条命令跑完三个套件并汇总 |
| `release.ps1` | 发布流程：先卡回归（全绿才继续），再打包 |
| `package.ps1` | 把安装目录打成 `Impor-<版本>-Windows-x64.zip` + `.sha256`：跳过备份/旧包/实验产物，并把 `lib/` 一起放进包根 |
| `examples/` | 语言示例 |
| `docs/` | 各版本发布/修复说明（新增 ImporWorkAI 5.17 交付说明） |
| `tools/` | 构建/维护脚本：`gen_ai_ns.py` 生成 `ai.` 命名空间转发（幂等，`--check` 可当门禁）；`IAI/` 是附属产物 |
| `update.json` | 版本更新信息（当前声明 5.17.2） |
| `Impor-5.14.0-Windows-x64.zip` / `vscode-impor-5.14.0.vsix` | 历史发布包（含 .sha256） |

## 本交付做了什么

1. **补能力**：`Conv2d`、`MaxPool2d`（对齐 PyTorch `Conv2d/MaxPool2d` 语义：`[out,in,kh,kw]` 权重展平、`floor((H+2p-k)/s)+1` 输出尺寸、四周零填充、池化按 argmax 回传）、多头自注意力 `MultiHeadAttention`，以及循环层 `RNN`、`LSTM`（门序 i/f/g/o 对齐 `nn.LSTM`，支持整序列与 last 两种输出，并各有一个批量版 `RNNBatch`/`LSTMBatch`：B 条序列拼成 `[B*T, insz]` 一次算完；`MultiHeadAttention` 同样有批量版 `MultiHeadAttentionBatch`，注意力只在条内做）。全部过了中心差分梯度校验，前向另与独立 Python 参考实现逐位对过。
2. **提速度**：`sqrt/exp/log` 重写（26→5 次牛顿迭代、级数项按区间自适应、2^k 改平方求幂），Adam 内层把 `1/(1-β₂ᵗ)` 折叠进步长。同窗口交替 A/B：`demo_xor` 快 **15.5%**（旧 26.24s → 新 22.17s，min-of-3）。
3. **工程化**：反向分发从 1000 行的 33 路 `if` 链改成表驱动注册表（35 个 `bw_*` + 两张平行数组，配一致性测试），加算子只需写函数再登记两行；三个测试套件合并成 `lib/run_tests.ps1` 一条入口（爬 `[PASS]/[FAIL]` 行 + 汇总表 + 退出码）；`release.ps1` 把回归设成发布门禁；顺带修掉库里两处把 `__init__` 写成 `__init` 的潜伏 bug（`EarlyStopping`、`Checkpoint` 构造函数从未执行）。
4. **改语言本体（5.17.3）**：按 `docs/Impor 语言缺陷清单.md` 的优先级改解释器，不再是「绕过去」——`def __init` 少尾下划线当场报错（E2099）、`export a b c` 三个都生效、断言失败回显条件和取值、`new ai.optim.Adam(...)` 这类限定名可用、内联展开的调用也补回调栈帧；顺带修掉「语法错误的 hint 被通用文案盖掉」「产物 `type(null)` 与解释器不一致」「`RecursionDeep` 与 `RecursionError` 共用 E1011」三处跨后端问题。缺陷清单里 #1/#2/#3/#6/#7 已标为已修。
5. **清单收尾（5.17.4）**：缺陷清单剩下的项全部落地——`set a.b.c = v` / `set a.b[i] = v` 链式左值、位置参数默认值（构造器与方法同样支持，可引用前面的参数；C 后端支持字面量默认值）、`assert 条件, "说明"`；库侧 `zeros/ones` 两种形状写法并给出可读错误、`param(...).grad` 建好即全 0、`tools/gen_ai_ns.py` 生成 123 个 `ai.` 转发。回归：core 27 / all 32 / **ext 112** 全绿，语言侧 17 模块 **399 项 0 失败**。

## 快速验证

```powershell
cd "Impor 5.17.0"
pwsh -File ..\lib\run_tests.ps1
```

预期：core 27 项、all 32 项、ext 112 项，全部 0 失败，退出码 0（本机约 53 s）。

单跑某个套件：

```powershell
pwsh -File ..\lib\run_tests.ps1 -Suite ext
python -m impor run ..\lib\demo_xor.impor
python -m impor run ..\lib\demo_rnn.impor         # LSTM 判断序列升/降，逐条训练，约 24 s
python -m impor run ..\lib\demo_rnn_batch.impor   # 同一任务改批量，20 条一次算完，约 16 s
```

## 发布

```powershell
pwsh -File release.ps1 -DryRun       # 只看流程
pwsh -File release.ps1 -SkipPackage  # 只跑回归门禁（三套件 + 语言侧专项）
pwsh -File release.ps1 -SkipLang     # 只跑 lib 三套件
pwsh -File release.ps1               # 回归 + 打包到 dist\
```

产物：`dist\Impor-5.17.4-Windows-x64.zip`（79.43 MB，SHA256 `2B067139…2461DCA`）+ `.sha256`。包名以 `Impor 5.17.0\VERSION`（现为 5.17.4）为准，目录名沿用历史未改。包根含 `lib\`，解压实测 `--version` 报 5.17.4、`iwa_test_core` 与 `iwa_test_ext`（112 项）全过：

```powershell
cd <解压目录>
python -m impor run lib\iwa_test_core.impor
.\ImporPortable.exe run lib\iwa_test_core.impor   # 不装 Python 也行
```

## 边界

仅 CPU、float64，纯解释执行。库适合玩具规模模型、教学与语言完备性回归，不宣称能训练大模型。循环层只有单层单向（无堆叠/双向）；批量版一次算 B 条、但要求同批 `T` 一致，多头注意力仍未做跨样本批。