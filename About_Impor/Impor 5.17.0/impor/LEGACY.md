# impor/ 当前定位：参考实现，不再是主线

这个目录（97 个 `.py`，约 72,800 行）是 Impor 的 Python 实现。
它仍然在运行，但从 5.17.x 起**不再是语言的入口**。

## 现在的入口是谁

| 场景 | 用谁 | 依赖 CPython 吗 |
| --- | --- | --- |
| 编译 `.impor` 为 exe | `impor\imporc.exe`（自举，PE） | 否 |
| 语言行为校验 | `conformance\check.bat` | 否 |
| 日常跑脚本 | `impor.bat` → `impor_native.exe` | 否 |
| 内存档执行（`impor run` 默认档） | `impor/native64.py` + `impor/heap_rt.py` | 是 |
| 生成 golden、`-UpdateGolden` | `impor\imporc.exe` + 自建 stage2（双编译器互证） | 否 |
| fmt / lint / doctor / 编辑器 | `impor/*.py` | 是 |

表格里还剩"是"的那几行，就是当前还吊着 CPython 的地方——**全部属于开发工具，
不属于语言本身**。

## 这个包现在承担四个角色

1. **历史裁判（已被冻结的 golden 取代）**：`conformance/golden/*.txt` 最初由这里的解释器
   生成；现在 golden 是 frozen baseline，新增基准改走 stage1/stage2 双编译器互证，不再经过这里。
   它的旧输出仍是最有说服力的历史证据，只是不再参与日常判定。
2. **机器码后端**：`native64.py`（约 4,200 行）把 AST 直接降到 x86-64，`heap_rt.py` 提供运行时
   （GC 堆、list/dict/str 的原子操作）。`impor run` 掉的不是 Python 的 exec，是这两份代码生成的机器码。
3. **工具链**：格式化、静态检查、编辑器、包管理都还在这里。
4. **历史资产**：C 后端（`ctrans.py`）、优化器（`irop`/`optc`）、类型检查，共 7 万多行。

## 为什么不把它整体搬进 legacy_py/

搬目录本身是 `git mv` 一行的事，代价是同时打断四件事：

- `Impor.py` 的 `import impor.cli`
- `impor.bat` 的 `IMPOR_SOURCE=1` 回退路径
- `conformance\run_native.ps1 -UpdateGolden` 的参考解释器
- 78 个 `tests/*.py` 的 `import impor`

也就是说，搬走之后**没有裁判了** —— 而裁判正是这套体系现在唯一的支柱。

真要做物理归档，前提是先把上面四条改成指向新路径（或改成子进程调用），
那是一次独立的、可回滚的改动，不适合和"加 native 门禁"混在一起做。

## 什么时候可以真的删

按依赖顺序，从下往上砍：

1. 参考解释器被 `imporc.exe` + 冻结 golden 完全替代（golden 不再需要重新生成）
2. fmt / lint / doctor 有原生版本
3. `native64` 的机器码能力并入 `imporc`，`impor run` 不再需要 Python 宿主

到第 3 步完成，`impor/` 才真正是"历史"，那时搬或删都不再有牵连。

## 改动纪律

- 改这里之前先跑 `python run_tests.py`，改完再跑 `conformance\check.bat`
- 两者冲突时以 conformance 为准（黑盒判对错），但必须查清白盒为什么没拦住
- 5.17 起语法糖冻结：`impor/` 里的改动只允许落在语义、后端、性能层