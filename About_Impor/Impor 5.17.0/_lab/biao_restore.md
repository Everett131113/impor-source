# 后端一致表（2026-12-16 实测）

Impor 有两套后端：

- **自举后端**：`impor\imporc.exe build x.impor -o x.exe`，把 Impor 编成 C 再调 tcc。
- **原生 VM**：`imporc_core\build\imp.exe x.impor`，字节码解释器（也是 `imp_embed_inproc` 干活的引擎）。

两边行为不一致的地方，用户会当成"这门语言不可靠"。这张表不是抱怨清单，是**待结清的账**。
每条都有可复现的探针：`tools\parity_probe.ps1`，一次跑完 16 条，输出 `_lab\parity\parity.csv`。

本轮实测：**16 条探针里 13 条不一致**。

## 1. 逐条账目

> **这一节是 2026-12-16 的原始快照，不要当成今天的现状读。** 后续 §5/§7/§8/§9/§10 是一条条
> 收口的实测记录；今天复测已收口的有：#1（bool 打印）、#2/#3（`print(nil)` 与 `type(nil)` 两侧都是 `nil`）、
> #4（顶层 def 默认值）、#5–#8、#14–#16（内建与切片的调用差异）、#11、#13。仍没对齐的是
> #9/#10（两侧都废，形态不同）、#12（已改判，见 §5）之外的新账目 #23（集合字面量只有 VM 认）。
> 表里出现「否」不等于今天还错，判断现状请看后面的收口小节。

| # | 探针 | 自举后端 | 原生 VM | 一致 |
| --- | --- | --- | --- | --- |
| 1 | `print(1 < 2)` | `True` / `False` | `true` / `false` → 现 `True` / `False` | **是**（§9.5） |
| 2 | `var x = nil; print(x)` | `None` | `nil` | 否 |
| 3 | `print(type(nil))` | `none` | `nil` | 否 |
| 4 | `def f(a, b = 7)` | 编译失败：`期望`（当时）→ 现 `8` / `3` | `8` / `3` | **是**（顶层 def，见 §9） |
| 5 | `strbyte("abc", 0)` | `97` / `228` | 不可调用（nil） | 否 |
| 6 | `strcut("abcdef", 1, 3)` | `bc` | 不可调用（nil） | 否 |
| 7 | `s[1:3]` | `bc` | 编译错误：`缺少 ']'` | 否 |
| 8 | `to_num("120")` | `120` / `3.5` | 不可调用（nil） | 否 |
| 9 | `num("120")` | 不可用（E1099 明确报"不认识这个内建"） | 不可调用（nil） | 否（两侧都废，形态不同） |
| 10 | `to_float("3.5")` | 不可用（E1099） | 不可调用（nil） | 否（同上） |
| 11 | `d.remove("a")` | `{'b': 2}` / `1` | `{'b': 2}` / `1` | **是** |
| 12 | 嵌套别名：`wrap={"in":inner}; inner["n"]=5` | `{'in': {'n': 1}}`（断裂） | `{'in': {'n': 5}}`（共享） | 否 |
| 13 | `d.set("k",1)` 返回值 | `{'k': 1}` | `{'k': 1}` | **是** |
| 14 | `"AB".lower()` | 编译失败：`期望` | `ab` | 否 |
| 15 | `1.0e3` | 编译失败：`期望` | `1000` | 否 |
| 16 | `2 ** 10` | 编译失败：`表达式错误` | `1024` | 否 |

## 2. 按性质分三类，处理方式完全不同

### A 类：表现差异，不影响计算（1、2、3）

`True/true`、`None/nil`、`none/nil`。**必须统一，但不用改语义**。

建议统一到**自举后端**的形态（`True` / `False` / `nil`），因为：
- `nil` 是 Impor 自己的字面量（`var x = nil` 是合法写法），打印成 `None` 是 Python 遗留；
- `True/False` 与 JSON 的 `true/false` 不同，但那本来就该由 `json_dump` 负责，
  不该指望 `print` 输出合法 JSON。

代价：`type(nil)` 要跟 `nil` 对齐；**47 行 golden 要刷**（见 `conformance\golden`）。

### B 类：一侧有、一侧没有（4、5、6、7、8、14、15、16）

这类是**能力缺口**，不是矛盾。逐条判定"谁该赢"：

| 能力 | 现状 | 判定 | 理由 |
| --- | --- | --- | --- |
| 默认参数 | 只有 VM 有 | **补进自举** | 已经是文档承诺的语法；VM 已经实现，照抄即可。代价：再一次固定点 |
| `strbyte` / `strcut` | 只有自举有 | **补进 VM** | 是 `lib/std` 在用的内建（`strx`、`seg` 依赖），VM 缺了就是库跑不了 |
| `s[a:b]` 切片 | 只有自举有 | **补进 VM** | 语法层的东西，VM 缺了等于语法不完整 |
| `to_num` / `num` / `to_float` | 两侧都废 | **先定规范再实现** | 三个名字三套语义，规范里得先写死"字符串转数的规则与失败行为"（`"abc"` 该报错还是该给 0） |
| `.lower()` 等字符串方法 | 只有 VM 有 | **补进自举** | `lib/std` 里因为缺它，已经手写了一堆 `_en_lower1` / `_lx_has` 兜底，是真实成本 |
| `1.0e3` 科学计数法 | 只有 VM 有 | **补进自举词法** | 已记在 `docs/标准库-真实状态-20261216.md` §3.7.7，改词法即可 |
| `**` 幂运算 | 只有 VM 有 | **要么补进自举，要么两侧都删** | 现在 `lib/std/encode` 为了绕它写成 `1 << bits`。留着不一致比删掉更坏 |

### C 类：真矛盾，会算错（12）

嵌套别名：自举断开、VM 共享。这不是"缺功能"，是**同一个程序在两套后端上得到不同结果**。

根因与判决在 `docs/semantics.md`：字典是引用类型，`d[k] = v` 存引用不复制。
自举的 `rt_dict_set` 违反这条（`rt_val_dup` + `rt_val_free`），
顺带造成 `lib/std/bst` 的 use-after-free 与 AVL 旋转重复节点。

**这条不修，`lib/std` 里所有嵌套容器的库都不可信。**

## 3. 结账顺序（按"修一条解锁多少"排）

1. **C 类 / 语义**（§12 + bst）：改 `rt_dict_set` / `rt_arr_set` / `rt_val_free` 三处，
   解锁 `bst` 与全部嵌套容器库。验收：`semantics.md` §4 的四条。
2. **B 类 / 内建补齐**（`strbyte`、`strcut`、`s[a:b]`、`.lower()` 等）：让 `lib/std` 不再写兜底私有函数。
3. **B 类 / 语法**（默认参数、科学计数法、`**`）：要动词法与前端，走一次完整固定点链。
4. **A 类 / 打印**：最后做，因为要刷 golden，越晚做返工越少。

## 4. 这张表怎么维护

`tools\parity_probe.ps1` 是唯一入口。加一条新探针就是往 `$cases` 里加一行，
跑完看 `不一致 N / M`。**每次动后端（`c_runtime.c` 或 `imp_vm.c`）之后都要跑一次**，
数字只许降不许升；升了就是回归，不是"新特性"。

---

## 5. 2026-12-16 收口记录（B 线）

改动落点：`imp_parse.c`（切片语法、`**` 优先级、`*` `/` `%` 的右操作数改走幂层）、
`imp_vm.c`（`OP_SLICE`、五个数值/字符串内建、浮点打印补 `.0`）、`imp_code.[ch]`（新操作码）、
`c_runtime.c`（nil 打印、`num`/`to_float` 别名、默认参数）、`bootstrap\imporc.impor`
（科学计数法词法、`**` 词法、`parse_pow`、表达式级 `.方法()` 后缀、默认参数、缓存身份戳）。

当前 `tools\parity_probe.ps1`：**不一致 1 / 16**（原 12 / 16）。

| 探针 | 自举 | 原生VM | 判定 |
| --- | --- | --- | --- |
| bool-print | `True \| False` | `true \| false` | 仍未统一（待定口径，见下） |
| nil-print / type-nil | `nil` | `nil` | 已同 |
| strbyte / strcut / str-slice / to-num / num / to-float | 一致 | 一致 | 已同 |
| sci-literal | `1000.0` | `1000.0` | 已同（VM 整数值浮点补 `.0`） |
| power-op | `1024` | `1024` | 已同 |
| dict-remove / nested-alias / dict-set-ret / str-methods | 一致 | 一致 | 已同 |
| **default-arg** | `8 \| 3` | `8 \| 3` | 已同（顶层 def；方法与嵌套 def 见 §9） |

§5 这两条尾巴都已收口：default-arg 见 §9，bool 打印见 §9.5。
剩的是本轮新发现的一条类型层分歧：`true == 1` 自举 `True`、VM 报 E1099（bool 是不是 int 子类型），
见 §9.6 —— 这条要改的是值模型，不是打印。

`conformance`：167 / 167（`003_default_param` 从「必须编译失败」转成正常用例，
golden = `1`，两条后端都打 1）。

固定点：`999FD50AF5373BD1…`（3,036,160 字节），`tools\verify_bootstrap.ps1` 已同步。
新增纪律：**改了 `bootstrap\imporc.impor` 的语义，就把 `gselfver` 里的版本号 bump 一下**，
否则 `.impsrc` 侧车会让旧产物被判「已是最新」而跳过重编（本轮踩到过一次：
`0xdead` 被当成科学计数法打出 `57005.0`，产物却是改动前编的）。

## 6. 2026-12-17 新增账目（C 线）

这一批只做"错误码契约"，但顺手把三条**会让同一条 import 两边结论不同**的分叉记下来，免得下一个人再被带跑。

| # | 项 | 自举 | 原生 VM | 现状 | 结论 |
| --- | --- | --- | --- | --- | --- |
| 17 | `interface` / `implements` / `abstract` | 有，且缺方法出 `ContractError … [E1014]`（行号取 class 声明行） | 关键字本来就在表里，但没有校验；D 线补了契约层，行为与自举同口径 | **已对齐**（2026-12-17） | 见 §7 四例实测 |
| 18 | `std.*` 命名空间 | 一律当内建吞掉，前缀由编译器削掉 | 以前硬报 E1015；现在也按"保留命名空间"处理：找不到文件时返回空模块表 | 已对齐 | 口径写进语义：`std` 保留，名字可用性由后端保证 |
| 19 | `import` 的搜索根 | 脚本目录 → impor → lib | 以前只认 cwd，同目录模块报 E1015；现在脚本目录排第一 | 已对齐 | `imp_vm_set_script_path()` 由 CLI 在 run 前设好 |
| 20 | `exit(n)` | 内建，`exit(3)` → 退出码 3（进程级 `rt_exit`） | 补了内建，语义是"结束脚本"而不是结束进程；CLI 把退出码原样返回 | **已对齐**（2026-12-17） | 嵌入宿主不会被执行中的脚本带走 |
| 21 | 预算开关 `--max-steps/--max-ms/--max-mem/--max-out/--max-alloc` | D 线接了 4 个（E1021–E1024 实测可达）；`--max-steps` 只提示不生效 | 有，E1020–E1024 实测可达 | **已对齐 4/5**（2026-12-17） | 见 §8；`--max-steps` 是原生后端的结构性缺口，不是待办遗漏 |

判定方式都留了探针：`_lab\C\` 下 `e1014.impor`（缺方法）、`e1014b.impor`（接口名不存在）、`e1010c.impor`（from 缺名）、`e1015std.impor`（`import std.math`），以及 `_lab\C\p_mem.impor` / `p_mem2.impor` / `p_spam2.impor`（预算三码）。

## 7. 2026-12-17 D 线：契约层 / 异常 / exit 三项补齐（实测）

### 7.1 `interface` / `implements` / `abstract`（#17 收口）

VM 侧在 `imp_parse.c` 里加了契约登记表（`ifs[32]` / `cls[64]` / `cur_clsm` / `cur_abs`）、
`scan_defs`（只扫名字、不生成代码）、`check_class_contract`（类体扫完后校验）和带行号的
`fail6_at`。四类探针（全部 `imporc_core\build\imp.exe` 实跑）：

| 探针 | 内容 | 实测输出 | 退出码 |
| --- | --- | --- | --- |
| `_lab\C\e1014.impor` | `class A implements S` 缺 `area` | `第4行: ContractError: A 声明 implements S，但没有实现 area [E1014]` | 1 |
| `_lab\C\e1014b.impor` | `class A implements Nope` | `第1行: ContractError: A implements Nope，但 Nope 不是本文件里声明过的 interface [E1014]` | 1 |
| `_lab\C\e1014c.impor` | `abstract class A implements S` 只有 `other()` | 编译通过，输出 `42` | 0 |
| `_lab\C\e1014d.impor` | 父类 `Base` 提供 `area`，子类 `implements S` | 编译通过，`a.area()` = `1`（父链查找生效） | 0 |
| `_lab\C\e1014e.impor` | 类自己实现 `area` 返回 2 | 输出 `2` | 0 |

两个实现坑记在这（都是踩过的）：
- `scan_defs` 进来时扫描位置停在声明行行尾（`NEWLINE`），块起点 `INDENT` 在它后面。
  不先把行尾吃掉，就会被当成"单行声明"直接返回，`def` 行漏给语句解析器报
  `表达式不完整` —— 第一版四例全挂在这个位置上。
- 方法名要登记进 `cur_clsm`，所以 `def` 解析比 `cstr_app` 的定义更早用到它；
  `cstr_app/cstr_has/find_if_idx` 需要在 `fail6` 后面补前置声明，否则 tcc 报
  `implicit declaration` + `incompatible types for redefinition`。

回归：`conformance` **167 / 167**、`tools\error_contract.ps1` **自举 11/11 原生 11/11 一致 11/11**。

### 7.2 `catch` 的单标识符：**是变量名，不是类型名**

自举侧规则（`bootstrap\imporc.impor` 的 `catch [类型] 变量`）：一个标识符 = 通配捕获并绑到它；
两个标识符才是 `catch 类型 变量`。VM 以前把单个标识符当类型过滤，于是

```
try
    raise MyErr("bad")
catch e
    print("caught:" + str(e))
```

在 VM 上是 `第6行: NameError: 名字未定义：e [E1008]`，自举上正常。现在两侧同一条规则：
`catch e` / `catch (e)` / `catch { }` 都是通配（前者绑名字），`catch Type e` 才按类型过滤。
`conformance\105_try_catch.impor` 用的全是 `catch Type e`，改语义后仍 167/167。

### 7.3 异常消息、`str(e)` 与未捕获输出

| 场景 | 自举（C 后端产物） | 原生 VM |
| --- | --- | --- |
| `exception MyErr` + `raise MyErr("boom")` 未捕获 | `运行错误: 第0行: MyErr: boom [E1099]` | `第3行: MyErr: boom [E1099]` |
| `raise ValueError("bad")` 被 `catch e` 接住 | `caught:ValueError: bad` | `caught:ValueError: bad` |
| `str(异常实例)` | `MyErr: boom` | `MyErr: boom` |

四个改动点：
1. `compile_exception` 在成员表里多写一个 `__exc__` 标记，运行期才能把"异常实例"和普通实例分开
   （普通实例仍是 `<obj>`，规则没扩大）。
2. `to_str` 的实例分支：带 `__exc__` 的类按「类型: 消息」渲染；消息**先读实例字段**再退回类默认值。
   只看类成员时 `str(e)` 永远是 `MyErr: `（默认空串），这是 7.3 表里第二行修掉的东西。
3. `L_THROW` 未捕获时不再只有一句 `未捕获的异常`，改成 `set_rt_error(g_line, 类型名, "E1099", …, "消息")`。
4. 内建异常类型：`Exception` 加 `RuntimeError/ValueError/TypeError/ImportError/IndexError/KeyError/ZeroDivisionError/AssertionError/NameError/AttributeError`，
   全部挂在 `Exception` 下，`catch Exception` 能兜底；建类后必须调 `ensure_init`（不打 `__init__` 成员，
   `new` 里的 `find_method` 会拿到 NULL，CALL 一个 nil 直接报 `调用了不可调用的值`）。

**一处有意收紧**：自举侧 `raise X(...)` 的 `X` 只是文本（`rt_throw` 按字符串比较），未声明的名字也能抛；
VM 要求 `X` 可达（自举用 `exception` 声明过，或内建异常名），否则 `E1008`。这条写在语义里，
不当 bug 处理——拼错类型名在 VM 上是编译/运行期立刻报错，比"抛出去、catch 永远不匹配"好。

**一处已知残差**：自举侧 `rt_throw` 不带行号，未捕获异常一律报 `第0行`。要修得给
`rt_throw` 加行号参数并重跑三代固定点，本轮不动，记在 §8 待办。

### 7.4 `exit(n)`

| 场景 | 自举 | VM |
| --- | --- | --- |
| `exit(3)` | 退出码 3，后续语句不执行 | 同上（`_lab\C\s_exit3.impor`：只打 `before`） |
| `exit()` | 退出码 0 | 同上 |
| `exit("x")` | 编译/运行期报错 | `E1005 ValueError: exit() 的退出码不是整数` |

VM 侧 `exit` 是**脚本级**退出：`BI_EXIT` 只置 `g_exit_flag/g_exit_code`，主循环在内建返回处、
以及 `map/filter` 回调循环里收束，`vm_done` 正常回收栈与 try 帧。宿主侧接口：

```c
int imp_vm_exited(void);    /* 这段脚本调过 exit() */
int imp_vm_exit_code(void); /* 它给的退出码（&0xFF） */
```

CLI（`src\cli\imp.c`）在无错误时用这个码当进程退出码。**没有把检查塞进 `NEXT()`**：那是每条指令
都要走的宏，多一次全局加载就是全局降速；`exit` 只可能从内建调用返回，检查点放在那里足够。

### 7.5 本轮性能（同机、连续 4 轮，`test_vm.exe`）

| 项 | 本轮 | 本轮之前（同一台机器，会话早期） |
| --- | --- | --- |
| `fib(25)`（24.3 万次调用） | 58.9 / 63.1 / 66.7 / 67.3 / 59.9 / 60.4 / 62.9 / 65.2 ms | 51.8 ms |
| 100 万次循环累加 | 86.9–104.4 ms | 73.9 ms |
| 编译小脚本 2000 次 | 18.7 → 23.8–33.0 ms | 18.7 ms |

**这两组数不能直接当回归结论**：同一二进制连测 8 轮就在 58.9–67.3 之间飘，幅度比改动本身大；
`docs\性能报告-v6.3.md` 也记过 `fib(25)` 两轮 24.8–32.6 ms 的区间。新增分支只在"内建返回"与
"map/filter 回调边界"，不在 `NEXT()` 里，热路径没加东西。要判回归得在空闲机器上同二进制交替多轮取最小值。
## 8. 2026-12-17 D 线续：自举产物接上预算开关（#21）

改动全在 `impor/c_runtime.c`（编译器源码 `bootstrap/imporc.impor` 一行没动），
所以这一轮不需要 bump `gselfver`：产物必然带上新运行库，缓存戳里的
`filesize(c_runtime.c)` 会让旧产物自动失效。开关在 `rt_args_init()` 里解析，
并从 argv 里压实摘掉——`args()` 只看得到真正的脚本参数。

| 码 | 探针 | 实测（自举产物） | 退出码 |
| --- | --- | --- | --- |
| E1023 | `b_out.exe --max-out 100`（50 行 print） | `运行错误: 第0行: RuntimeError: 输出量超过上限：已写 101 字节，上限 100 [E1023]`，stdout 停在 13 行 | 1 |
| E1024 | `b_alloc.exe --max-alloc 100000`（字符串翻倍） | `MemoryError: 单次分配 131073 字节，超过上限 100000 [E1024]` | 1 |
| E1022 | `p_mem.exe --max-mem 1048576`（200 万次 append） | `MemoryError: 堆内存在用 1048931 字节，超过上限 1048576 [E1022]`，287 ms 停下 | 1 |
| E1021 | `b_ms.exe --max-ms 300`（20 亿次空转循环） | `RuntimeError: 墙钟时间用完了：已跑 300 毫秒，上限 300 [E1021]`，进程总耗时 532 ms | 1 |

对照（同一批产物、不给预算）：`b_out` 50 行 rc=0；`p_mem` 200 万条约 462 ms rc=0；
`b_alloc`/`b_ms` 正常跑完。VM 侧同一探针的口径见 §7.4 与
`docs/错误码契约-20261216.md` §7.1：`--max-mem 1` 下 VM 报 1,055,376 字节，
原生这边 1,048,931 字节——同一个量级下的同一条限制，两边都是"在用字节"。

**`--max-steps` 为什么不接**：原生后端把程序编译成机器码，没有"指令分派"这一层
可数；要数只能往每个循环回边插检查，那是拿运行速度换一个编译产物用不上的保护。
现在的行为是：给了 `--max-steps` 打一行提示说明它无效，然后忽略，**不假装生效**。
要兜住失控的原生程序，用 `--max-ms`（看门狗线程）或 `--max-alloc`。

**顺手修的记账黑洞**：`arr_push` / `objset` 的扩容走 `realloc`，而只有 `malloc`
被宏接过账——于是 200 万个整数的数组（约 32 MB）在 `g_rt_bytes` 里几乎是 0，
`--max-mem` 给多少都不触发（实测 `--max-mem 1048576` 跑完 200 万次 append 仍 rc=0）。
现在两处扩容都把 `(新容量 − 旧容量) × 元素大小` 计入 `rt_note_alloc`，E1022 才真的
能命中。这条同时让 `mem()` 报的字节数变准了。

回归：`tools\verify_bootstrap.ps1 -CleanPath` → `G0 == G1 == G2 = BABF623D…2E07`
（3,360,768 字节，第 ⑨ 代固定点）；`tools\error_contract.ps1` 自举 11/11 · 原生 11/11 ·
一致 11/11；`tools\parity_probe.ps1` 16 条仍只有 `default-arg` 一条不一致（B 线尾巴）。

## 9. 2026-12-17 B 线尾巴：VM 默认参数 + 嵌套 def 闭包（实测）

上一轮 parity 的最后一条 `default-arg` 已对齐：`tools\parity_probe.ps1` 现在
**不一致 0 / 16**，`default-arg` 两侧都是 `8 | 3`；`conformance\run_native.ps1` 167 / 167。
改动全在 `imporc_core\src\core\`（`imp_code.h` + `imp_parse.c` + `imp_vm.c`），没动自举编译器。

### 9.1 默认值存在哪、四条路都要填

`ImpFunc` 加 `uint8_t ndefs; uint32_t defc[8];`，存的是**常量池下标**——GC 顺着
`chunk.consts` 就能跟到，不必给函数对象新开一条扫描路径。缺参填充点多达四处，
少一处的表现都是"安静地拿到 nil"：

| 路径 | 位置 | 实测 |
| --- | --- | --- |
| `f(1)` | `L_CALL`（`NEED`/nil 循环之后） | `d1` → 8 / 3 |
| `obj.m()` / `super.m()` | `L_CALL_METHOD` 方法帧（`nb = sp - nargs - 1`，实参是 `self + nargs`） | `d6` → 20 / 30（修前 0 / 30） |
| `mod.fn()` | `L_CALL_METHOD` 的字典分支 | 同上帧约定，无 self |
| 入口帧 | `vm_execute` 开帧（`base == sp`） | `__init__` 与宿主 `imp_vm_call_value` |

踩坑记录（都是实测出来的，不是推测）：

- `TK_INT` 的小整数在 `tok.ival` 里，只有超 int32 才填 `i64val`。第一版直读 `i64val`
  → `def q(b = 700)` 的 `q()` 打 **0**。修法：`i64big ? i64val : (long long)ival`。
- 减号 token 是 `TK_SUB`，不是 `TK_MINUS`（tcc 直接报 undeclared）。
- `L_CLOSURE` 里要一并拷 `ndefs`/`defc`，否则闭包丢默认值。

### 9.2 嵌套 def 原来拿不到外层形参（顺带修掉）

```impor
def outer(base)
    def inner()
        return base
    return inner()
print(outer(7))     # 修前：第3行: NameError: 名字未定义：base [E1008]
```

原因不是默认值：嵌套 def 一律走 `OP_BUILD_FUNC`，`C->fs.parent/ncaps` 从没接上父链，
`base` 于是被当全局名查。现在非方法、非顶层的 def 若有捕获就发
`OP_CLOSURE`（模板 + 捕获表，与 `lambda` 同一条路），`t2` 打 7、`d3` 打 105 / 6。
方法不接父链——方法的调用约定里没有 self 之外的捕获，接了只会生成用不上的 upval。

### 9.3 已知不对称：自举只在顶层 def 认 `=`

| 写法 | 自举 | VM |
| --- | --- | --- |
| 顶层 `def f(a, b = 7)` | 8 / 3 | 8 / 3 |
| 方法 `def scale(self, k = 2)` | 编译失败 `期望 ) 实际 =` | 20 / 30 |
| 嵌套 `def inner(extra = 5)` | 编译失败 `期望 ) 实际 =` | 5 / 6 |

自举侧的默认值是 `gfdflt`（`|函数名#参数序号#C文本|`），**键里只有函数名**——
方法同名（两个类各写一个 `__init__(self, x = 1)`）就会串表，嵌套 def 还会跟外层同名函数撞。
所以这不是"漏了两个分支"，是要先把键改成类限定名 + 嵌套限定名，属于语义级改动：
要 bump `gselfver`、重跑三代固定点。**在它落地之前，这条按「VM 超集」记账，不写"已一致"。**

### 9.4 诊断口径

`def f(a = 1 + 2)` 原来报 `缺少 ')'`（`def_literal` 收下 `1` 就把 `+ 2` 留给了
`expect(RP)`）。现在字面量后面必须紧跟 `,` 或 `)`，否则直接报
`默认值只支持字面量（数字、字符串、true/false/nil），不能写表达式`。
`fail()` 只记首个错误，所以后面那句 `缺少 ')'` 不会再盖掉它。
### 9.5 bool 打印：`True` / `False`（已同）

定 `True`/`False` 的依据不是"哪个好看"，是**文档早就这么承诺**：
`docs/快速上手.md` §230「`and`/`or`/`not` 返回布尔，输出是 `True`/`False`，不是 `1`/`0`」，
`第二个后端-WASM-4.9.0.md` 也写同一条。VM 侧原来打 `true`/`false`，属于实现没跟上文档。

改动只有 `imp_vm.c` 两处（`to_str` 的 bool 分支 + 快速格式化里的 bool 分支），
`imp_cjson.c` 里的 JSON 序列化仍是 `true`/`false`——那是 JSON 的语法，不该跟着改。

实测：`print(true)` → `True`；`print([true, false])` → `[True, False]`；
`str(true)` → `True`；`type(true)` → `bool`（两侧一致）。`parity` 16 条 `bool-print` 从
"值不同却记同"变成"真同"；`conformance\run_native.ps1` 仍 167 / 167。

### 9.6 新发现：bool 到底是不是 int 子类型（未决）

| 写法 | 自举 | VM |
| --- | --- | --- |
| `print(true == 1)` | `True` | `False` |
| `print(true < 2)` | `True` | `E1099 类型不可比较：bool 与 int` |
| `print(true + 1)` | `2` | `E1099` |

自举侧 bool 在运行库里就是数字，所以能混算；VM 里 bool 是独立 tag，比较/算术一律拒。
这不是打印口径，是**值模型**分歧，改哪边都不便宜：

- **改 VM 向自举靠（bool 当 0/1）**：`vm_cmp` 与算术分派里把 BOOL 当 INT 参与，
  约 4 处；不动自举、不动固定点。代价是 `true + 1` 从此合法，属于"更 Python、更松"。
- **改自举向 VM 靠（bool 独立）**：要动 `impor/c_runtime.c` 的值表示，
  并 bump `gselfver` 重跑三代固定点，工作量大一个数量级。
- **记账冻结**：两边各自成立，但"同一个程序两个结果"，与 `semantics.md` 的前提冲突。

按 D 线的目标（同一段程序两套后端一个结果），这条迟早得收；先记在这里，等拍板走哪边。

## 10. 2026-12-17：`pass` 与 `copy()` 两侧同时落地（实测）

这两条原来是"两边都没有"，不是分叉；补的时候一次补两侧，因为单独补一侧只会
把"都没有"换成"一侧有"，账目反而更难看。

### 10.1 `pass`

| 写法 | 自举 | VM |
| --- | --- | --- |
| `class MyErr(Exception)` + `pass` | 通过 | 通过 |
| `def f()` + `pass` | 通过，`f()` 返回 `nil` | 通过，返回 `nil` |
| `if c` + `pass` | 通过 | 通过 |
| `pass = 1` | 按普通变量名走 | 按普通变量名走（只有"单独成句"才算 pass） |

实现上 VM 是"先看是不是 `pass`，再回退"：把词法状态整个存一份，`next()` 之后如果
下一个记号不是换行/分号/DEDENT/`}`/EOF，就把词法状态和 `failed` 一起还原，当作
普通标识符继续走——这样 `pass` 不会变成保留字，用户已有的同名变量不受影响。
自举侧是在语句分派里加一条 `if t == "pass"`（不生成代码）与类体里的一个 `else`
分支（以前类体只认 `def` / `var`）。

### 10.2 `copy()`

浅拷贝，两侧同一口径（实测逐行一致）：

```impor
var a = [1, 2]
var b = copy(a)
b.append(3)
print(a)            # [1, 2]
print(b)            # [1, 2, 3]
var d = {"k": 1}
var d2 = copy(d)
d2["k2"] = 2
print(d)            # {'k': 1}
print(d2)           # {'k': 1, 'k2': 2}
print(copy("s"))    # s
print(copy(5))      # 5
```

VM 侧是 `BI_COPY`：`IMP_OT_LIST` 逐个 `imp_list_obj_push`、`IMP_OT_DICT` 用
`imp_dict_iter` 搬键值、`IMP_OT_SET` 用 `imp_set_obj_iter` 重灌；非指针值直接返回。
自举侧是 `rt_copy`：`V_ARR` / `V_DICT` 新建 `Arr` 后逐个 `arr_push`（**不是**
`rt_val_dup`，那是深拷贝），字符串走 `v_str` 复制一份，其它原样返回。

深拷贝没有做，原因写在 `semantics.md` §7.3：对象图里的环与共享节点还没定口径。

### 10.3 顺带发现的第 23 条账目：集合字面量只有 VM 认

`var s = {1, 2}` 在 VM 里正常，自举侧报 `第 17 行: 期望  :  实际  ,`。
这条不是本轮引入的，是"VM 超集"的又一例，尚未排期。
