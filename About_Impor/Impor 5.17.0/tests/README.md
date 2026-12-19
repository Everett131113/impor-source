# tests/ 的分层与边界

这个目录里的 96 个 `test_*.py` 是 **Python 参考实现的单元测试**，不是原生链路的门禁。
它们仍然有效、仍然会被 `run_tests.py` 跑，但它们不再代表"Impor 语言本身是否正确"。

## 三层验证，各管一段

**第 1 层：`conformance/`（黑盒，零 Python，主线门禁）**

- 入口：`conformance\check.bat`（等价 `conformance\run_native.ps1`）
- 做法：每个 `.impor` 用例由 `impor\imporc.exe` 编译成独立 exe，跑完 stdout 与 `conformance/golden/*.txt` 逐字节比对
- 特性：不 import 任何 Python 模块，不读 `impor/` 里的 `.py`
- 唯一用到 Python 的地方是 `-UpdateGolden`（重新生成 golden 时借用参考解释器），日常校验永远不走
- CI：`.github/workflows/native.yml`
- 现状：110 个用例，110/110

**第 2 层：`tests/`（白盒，Python 单测）**

- 入口：`python run_tests.py`，或 `py -3.11 -m unittest tests.test_xxx`
- 做法：直接 `import impor`，测内部函数（词法、语法、类型检查、C 转译、内存档机器码生成）
- 特性：78 个文件依赖 `impor` 包，改动 `impor/*.py` 后必须跑
- CI：`.github/workflows/ci.yml`
- 定位：参考实现的回归网，不是语言规范的判据

**第 3 层：`benchmarks/`、`bench/`**

- 性能与体积基线，跑法见各自目录

## 为什么不全改成黑盒

黑盒测不出"为什么错"。`in` 运算符那次的教训是：只有单元测试能定位到 `native64._emit_binop`
的 `else` 分支缺失，黑盒只会告诉你"输出不对"。

所以分工是：**黑盒判"对不对"，白盒查"哪里错"**，两层都保留。

## 加新用例该放哪

- 语言行为（三端应当一致的输出）→ `conformance/cases/NNN_名字.impor` + golden
- 内部实现细节（某个函数的返回、某个优化是否触发）→ `tests/test_xxx.py`
- 一个语言行为只能有一个来源：**别在 `tests/` 里再写一遍 conformance 已经覆盖的输出断言**

## 迁移进度（把白盒测试搬进黑盒）

目标：让 `conformance/` 独立承担"语言行为是否正确"，`tests/` 只留"内部实现为什么错"。

现状统计（96 个文件 / 14,454 行 / 1,138 个测试）：

| 分类 | 文件数 | 说明 |
| --- | --- | --- |
| 纯白盒 | 24 | 只 `import impor`，直接调内部函数，转不了黑盒 |
| 混合 | 54 | 既 import impor 又起 subprocess，需要拆 |
| 纯黑盒 | 18 | 不 import impor，只写 `.impor` 再跑 CLI，最容易搬 |

已迁移（可删，但保留着方便对照）：

- `test_v5172_if_else.py`（6 个断言）→ `conformance/cases/108-110` + `errors/001-002`
  其中 `test_same_line_else_ok` 暴露了 imporc 的真缺陷（单行块 + 同行 `else` 被拒绝），
  5.17.8 已修，由 `cases/111_same_line_else` 锁死。
- 2026-12-10 这一批（17 个纯黑盒文件，172 个测试）→ 19 个新 `cases/`（112–130）+ 5 个新
  `errors/`（003–007），共 24 个用例文件、26 个测试转成了黑盒。

### 2026-12-10：17 个纯黑盒文件的逐文件判定

搬不动的不是"懒得搬"，是这些测试断言的东西黑盒表达不了。分类如下：

| 文件 | 测试 | 搬出 | 没搬的原因 |
| --- | --- | --- | --- |
| `test_ink_regressions.py` | 29 | 9（122–130） | 字面量下标、父类字段、字符串插值三条 imporc 是坏的（见 `conformance/README.md` 差异表 1–3）；原生档 `exit` 用例依赖后端开关 |
| `test_v42.py` | 34 | 4（114–115） | 大半标了 `@unittest.skip`（历史写法 v4.0 已删）；分号、do-until、unless、`new` 省略括号 imporc 不支持 |
| `test_v4_backend_parity.py` | 23 | 0 | 测 `--big` / `--int64` / `--max-depth` / `impor.toml` 这些 CLI 开关与配置，不是语言行为；`div` 那组卡在 `-7 % 3` 的取模差异上 |
| `test_v39x_ffi.py` | 11 | 1（121 的一部分） | 其余要 `build --lib` 产 DLL/H、`.impor/ffi_allow.json` 白名单、tcc 链接 C demo |
| `test_semantic_honesty.py` | 12 | 1（117） | `async`/`await`/`defer`、`interface`/`abstract` 仍未支持；`const` 只读已对齐（5.17.9） |
| `test_v63_mem_run.py` | 8 | 3（118–120） | 断言 `[mem]` 标记这类内存档内部状态；`"-" * 0` 与溢出退出码有差异 |
| `test_v74_annotations.py` | 7 | 1（116） | `int`/`str` 标注拒绝已对齐（负例进 errors/010–011）；内存档让路、`ctrans` 内部函数仍是内部状态 |
| `test_v383.py` | 6 | 3（112/113/007） | C ABI 的 DLL/头文件产物、PyQt6 可导入性 |
| `test_v384.py` | 7 | 4（003–006） | `yield` / `with` / 无类型 `catch`，imporc 尚不支持 |
| `test_v3617.py` | 8 | 0 | 全部是对 `focus.impor` 源码的字符串断言（"文件里有没有这句话"），不是语言行为 |
| `test_v3615.py` | 3 | 0 | `focus.impor` 用 imporc 编译不过；另一条要求 `compile` 出 `.py` |
| `test_v43_unify.py` | 7 | 0 | `explain`/`build` 的报告文案、C 报错片段、多文件嵌套导入 |
| `test_v42_module.py` | 4 | 0 | 模块对象作为值，需要多文件工程（runner 目前一个用例一个单文件） |
| `test_v401_std_modules.py` | 2 | 0 | 16 个 std 模块全量导入，需要 std 目录；已单独搬 `std.collections`（128） |
| `test_strict_declarations.py` | 5 | 0 | imporc 不拒绝未声明赋值（差异表 16），负例无法成立 |
| `test_v382.py` | 4 | 0 | `build --lib` 产 DLL + `lib.h` + tcc 链接 C demo |
| `test_conformance.py` | 2 | 0 | 元测试：跑 runner、数用例数。已由 `native.yml` 与 `check.bat` 承担，可删 |

两个后续方向都已落地（2026-12-10 收尾）：

1. **runner 已支持目录用例**（`cases/NNN_xxx/` 里放 `main.impor` + 若干模块），
   `test_v42_module.py` 的两条多文件行为已搬成 `131_module_as_value` 与
   `132_nested_imports`。`test_v39x_ffi.py` 的 `--lib` 系列仍留在 `tests/`——它要看
   生成的 DLL 与 `lib.h`，属于文件产物断言，黑盒表达不了。
2. **差异表 5–7 已修**：`const` 只读、`int`/`str` 标注校验在 5.17.9 进了 imporc 编译期，
   对应负例搬成 `errors/008_const_reassign`、`009_const_reassign_set`、
   `010_int_annotation_float`、`011_str_annotation_num`。注意时机不同——参考实现在运行期
   抛 `ConstError` / `TypeError`，imporc 是编译期不给产物。`test_v74_annotations.py` 里
   剩下的 6 条仍要看内存档让路与 `ctrans` 内部函数，留在 `tests/`。

搬运原则：

- 断言只看 stdout 的 → 直接进 `cases/`，golden 由双编译器互证生成
- 断言含 rc / 报错文案的 → 进 `errors/`，写 `.expect`
- 断言看文件产物、退出时序、内部状态的 → 留在 `tests/`，这些黑盒表达不了
- 断言"源码里有没有某段文字"的 → 本质是内容检查，不是语言规范，不该进 conformance

`tests/` 是很多测试创建临时目录的落点，异常中断会留下 `impor_*` 目录。
这些是纯垃圾，可以直接删；`finally: shutil.rmtree` 在进程被硬杀时不会执行。