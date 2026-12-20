# Impor (I++) Conformance 三后端一致性测试

同一份 `.impor` 脚本，分别由三条执行路径运行，要求 **stdout 逐字节一致**：

| 后端 | 命令 | 说明 |
| --- | --- | --- |
| 解释器 | `python Impor.py run case.impor` | Python 实现，语言语义基准 |
| C 后端 | `python Impor.py build case.impor -o out.exe` | `ctrans.py` 生成 C，`tcc` 编译 |
| 自举编译器 | `impor/imporc.exe build case.impor -o out.exe` | 参数经 `imporc_args.txt` 传递 |

任何一处输出不同，脚本即以非零码退出，并在报告中给出首个差异行。

## 运行

```bash
python conformance/run_conformance.py          # 全部用例，打印逐条结果
python conformance/run_conformance.py --ci     # CI 模式：有不一致则 exit 1
python conformance/run_conformance.py --only 05
python conformance/run_conformance.py --json conformance/report.json
```

Windows 环境需要 `impor/tcc/win32/tcc.exe` 与 `impor/imporc.exe`（仓库自带）。
`tests/test_conformance.py` 会把全量比对挂到 `python run_tests.py` / GitHub Actions 上；
非 Windows 平台自动跳过。

### 零 Python 校验（golden 基准，主线）

上面的 runner 每次都要 `python Impor.py run` 一遍当标准答案，那是旧路线。
现在的主线是这套：

```bat
conformance\check.bat                    rem 全部用例（140 成功用例 + 11 错误用例）
conformance\check.bat -Only 05           rem 只跑编号含 05 的
conformance\check.bat -UpdateGolden      rem 重新生成基准（双编译器互证，也不需要 Python）
```

只调用 `impor/imporc.exe`，产物 exe 的 stdout 与 `conformance/golden/<用例>.txt`
逐字节比对。`-UpdateGolden` 会用 stage1 重建 stage2、两个编译器各编一遍、输出
逐字节相同才写盘。基准的来源与新增用例的做法见 `golden/README.md`。

实测：`PATH` 只剩 `C:\Windows\System32` 时 162/162 通过，全程无 `python.exe`。
CI：`.github/workflows/native.yml`（`ci.yml` 仍保留旧的 Python 套件，两者并存）。

## 用例清单（140 个成功用例，全部位于三后端公共子集）

| 编号 | 覆盖点 |
| --- | --- |
| 01 | 整数四则与优先级 |
| 02 | 浮点运算与浮点除法 |
| 03 | 字符串拼接 |
| 04 | ASCII 字符串 `len`（含空串） |
| 05 | Unicode 字符串 `len` / 下标 / `strcut`（按字符，非字节） |
| 06 | `1 == true` 等布尔与数值比较 |
| 07 | 字符串重复 `"ab" * 3`（含 0 次） |
| 08 | `for i in range(n)` |
| 09 | `while` 累加 |
| 10 | `if / else` |
| 11 | 函数定义与嵌套调用 |
| 12 | 递归（阶乘） |
| 13 | 数组字面量、`len`、下标、遍历求和 |
| 14 | `set arr[i] = v` 下标赋值 |
| 15 | 多层嵌套调用 |
| 16 | 字符串比较与相等 |
| 17 | `div()` 整除与 `%` 取模 |
| 18 | `type()` 结果 |
| 19 | `print` 多参数分隔 |
| 20 | 综合（斐波那契 + 字符串累加 + `to_str`） |
| 21 | `struct` 字段记录（构造传参 + 字段读写） |
| 22 | `enum` 枚举（自动递增 + 显式值 + 成员比较） |
| 23 | `switch` / `match`（enum 常量、`case Color.MEMBER`、绑定模式 `case v`、负数、`default`） |
| 100 | `in` / `not in` 基本形态（列表 / 字典 / 字符串） |
| 101 | `lambda` |
| 102 | `class` 构造参数 |
| 103 | 隐式返回 |
| 104 | 复合赋值 `+= -= *= %=`（标量、字符串、循环累加） |
| 105 | 自定义 `exception`、类型化 `catch`、`finally`、类型不匹配时向外层重抛 |
| 106 | 嵌套 `switch`（`case` 体里再写 `match`，两级分派 6 条路径） |
| 107 | `in` 深用例（嵌套列表、`not in`、循环内成员测试、与 `and` 组合） |
| 108 | 花括号块 + 换行 `else` |
| 109 | 缩进块 + `else` |
| 110 | `}else{` 同行的花括号写法 |
| 111 | 单行块 + 同行 `else`（`else` / `else if` 链各一组） |
| 112 | 单行大括号块定义 `def f() { return 1 }` |
| 113 | 带 UTF-8 BOM 的源文件 |
| 114 | 多行定界符（调用实参、数组字面量、缩进块内多行调用） |
| 115 | 类型注解三处（变量 / 参数 / 返回值）+ 未初始化 `var` |
| 116 | 类型标注参与运行语义（`float` 提升、`set` 后仍是 3.0） |
| 117 | `this` 与 `self` 等价 |
| 118 | 1000 次循环累加 |
| 119 | 递归 `fib(10)` |
| 120 | 字符串重复 `"ab" * 3` |
| 121 | FFI 调用 `msvcrt.dll`（`strlen` / `abs`） |
| 122 | 花括号块后换行写 `else` |
| 123 | 花括号块后换行写 `elif` / `else` |
| 124 | 块后独立语句不被粘进 `if` |
| 125 | 一个 `try` 挂多个 `catch`，按类型匹配 |
| 126 | 类型不匹配时落到通配 `catch` |
| 127 | 实参从左到右求值 |
| 128 | `import std.collections` |
| 129 | `exit(0)` 之前的输出不被吞 |
| 130 | 单引号字符串里直接写双引号 |
| 131 | 多文件模块：模块对象本身当值输出（**目录用例**） |
| 132 | 嵌套导入：`from modx import add, base` + `import pkg.util as u`（**目录用例**） |
| 133 | 一元负号与 `not` 的结合范围（`-7 % 3` / `-7 - 3` / `not 1 == 2`） |
| 134 | 字面量/括号后直接下标、连续下标 |
| 135 | 子类实例读父类类字段（含 `self.x`） |
| 136 | `catch { }` / `catch (e)` / 带类型 `catch` 混用 |
| 137 | `new 盒` 省略空括号、`super.name()` |
| 138 | 字符串插值 `"{expr}"`（含 `{{n}}` 退化、单双引号、多段混合） |
| 139 | 分号分隔语句（同一行多条、块内分号） |
| 140 | 块头冒号 `:` + 缩进（class / def / while / for / if-else） |
| 141 | 插值白名单：`{Segoe UI}` 原样、`{n + 1}` 求值 |
| 142 | with 协议：close / enter-exit / 吞异常 / 块内 return / 冒号版 |

112–130 是从 `tests/` 那 17 个纯黑盒文件里迁移过来的（判定过程见 `tests/README.md`）。
131、132 是**目录用例**：`cases\131_module_as_value\` 里放 `main.impor` 与 `modx.impor`，
runner 把整个目录拷到临时目录后编译 `main.impor`，golden 名仍是 `131_module_as_value.txt`。
判定规则就是"目录里有没有 `main.impor`"，单文件用例不受影响。

24–100 是 3.6.17 新增的参数化扩展：算术 7、字符串 7、循环 7、递归函数 7、数组 7、struct 7、enum 7、switch 7、布尔比较 7、type/to_str 7、综合迭代 7。生成器见 `tools/gen_conformance.py`，只使用三后端已支持的公共子集；新增用例必须先在 `run_conformance.py --only <编号>` 下三端逐字节通过，才允许留在 `cases/`。

104–107 是 5.17.7 新增的"已知差异区清空"用例：这四类曾经被明确列为不支持（见下面的"限制"），逐一实测后确认三端一致，于是从"避开"改成"锁死"——以后谁把它们改坏，这里会红。

发版门禁：`tests/test_conformance.py` 要求用例数 ≥100 且 `run_conformance.py --ci` 退出码为 0；`run_tests.py` 与 `.github/workflows/ci.yml` 的 Windows job 都会执行这条门禁。

## 错误用例（errors/）

`cases/` 只放"应当成功"的用例，比 stdout。`errors/` 放"应当编译失败"的用例，
比 **rc 与报错文案**——这是 stdout 比对表达不了的断言（`tests/test_v5172_if_else.py`
那类回归就属于这种，只比 stdout 等于把一半断言扔掉）。

每个错误用例是 `errors/NNN_xxx.impor` + 同名 `.expect`：

```text
rc=nonzero            # 或 rc=<数字>；nonzero 表示"只要不是 0 就算对"
must=紧跟在 if 块后    # 报错文案里必须出现的子串，可写多条
mustnot=警告          # 不允许出现的子串，可写多条
# 以 # 开头是注释
```

错误用例不参与 `-UpdateGolden`（期望是手写的，不需要生成）。

当前 17 个（编号 003 在用例 `cases/`）：`001_cross_line_else`、`002_cross_line_elif`、`003_default_param`、
`004_variadic_param`、`005_list_comprehension`、`006_dict_comprehension`、`007_syntax_error`、
`008_const_reassign`、`009_const_reassign_set`、`010_int_annotation_float`、
`011_str_annotation_num`、`012_async_rejected`、`013_yield_rejected`、`014_undeclared_set`、`015_implements_incomplete`、`016_new_abstract`、
`017_increment_postfix_rejected`（`i++` 编译拒绝，锁「表达式错误」）、
`018_empty_class_needs_block`（空类体锁「class 需要缩进块」）。

后四个是 5.17.9 补的只读与标注校验，属于"imporc 拒绝、参考实现也拒绝但时机不同"——
参考实现在运行期抛 `ConstError` / `TypeError`，这里锁的是编译期不给产物。它们在这里的
作用是防止回退，不代表两实现完全一致。

后五个是 2026-12-10 迁移 `tests/` 纯黑盒时新增的：默认参数、变参、列表推导式、字典推导式、
裸语法错误。四个"尚未实现"特性在参考实现与 imporc 上**都**拒绝，属于语义一致，可以放心锁死。

### 已知与参考实现的差异（错误路径）

| 用例 | 参考实现 | imporc | 状态 |
| --- | --- | --- | --- |
| 跨行 `else` / `elif` | rc=2，文案含 `E2002`、「前面没有配对的 if」，并给出改法 | rc=1，文案「else 需要紧跟在 if 块后」 | 语义一致（都拒绝），rc 与文案待统一 |

「同行 `else`」（`if c print(1) else print(2)`）曾经是 imporc 的真缺陷：参考实现判合法
输出 `2`，imporc 直接拒绝编译。5.17.8 已修，现在由 `cases/111_same_line_else` 锁死
（含 `else`、`else if` 链、`true`/`false` 两种分支共 3 行输出），不再列入差异表。

## 已知与参考实现的差异（成功路径）

迁移 `tests/` 时逐条实测出来的。这些**不是** conformance 的失败，是 imporc 与参考实现
真实的语义分歧；每条都写了最小复现，谁修好了就把对应行删掉并补一个 `cases/` 用例。

| # | 场景 | 参考实现 | imporc 当前 |
| --- | --- | --- | --- |
| 1 | `yield` 生成器 | 输出 `0 1 2` | 编译期明确拒绝（rc=2；C 后端没有协程） |
| 2 | 真实应用 `apps/impor_focus/focus.impor` | 可编译并 `--selftest` 通过 | 语法已经过了，卡在 `os.environ` / `tkinter.*` 的宿主库绑定（C 层报 `g_environ` undeclared） |

原第 2 条「`interface` / `implements` / `abstract class`」已在 5.17.12 关掉，见下方两节。

## 5.17.12 关掉的第九条：契约层（interface / implements / abstract）

迁移 `tests/` 时这一条被记成「编译失败」——实际是三个词压根没进语法：`interface` 落进
兜底表达式语句后触发「意外的缩进开始」，`implements` 让 class 头直接报「class 需要缩进块」，
`abstract` 在类体里报「未知语句」。

先按参考实现把契约口径测清楚（`py -3.11 Impor.py run`，五个脚本）：

| 场景 | 参考实现 `run` |
| --- | --- |
| interface + 完整 implements | rc=0，正常执行 |
| 少实现一个方法 | **rc=2** `Square 声明 implements Shape，但没有实现：name` |
| `new` 一个 interface | **rc=2** `Shape 是 interface，不能 new` |
| abstract class + 具体子类 | rc=0，正常执行 |
| interface 成员带实现体 | rc=0（`run` 放过，只有 `check` 的 `interface-body` 会拦） |

两条错误是**硬错误**：`run` / `build` / `check` 都拦，不是可忽略的注解提示。

实现要点：

- 接口在运行期完全不存在。`gen_interface()` 只把方法签名登记进 `gifm`，**一条 C 都不生成**——
  类照样是 `ClassInfo`、方法照样是函数指针，接口只活在编译期。
- `class` 分支补 `implements A, B` 与 `extends B`；无体 `def` 判为抽象成员
  （有体时下一个 token 必定是缩进增加或 `{`，否则就是签名）。
- `abstract` 只是修饰符：吃掉关键字后不另开一条 class 解析路径，class 分支入口改成按
  `gtok` 判断，scan 过了直接落进去，解析逻辑只有一份。
- `new` 分支读到类名后立刻查 `gifs` / `gabs`，命中就 `rc=2`——留到 C 层只会变成
  `rt_new` 找不到类的运行时崩溃。

**和参考实现的一处有意偏离**：interface 成员带实现体，参考实现的 `run` 放过，这里在编译期
拒绝。理由是 `typecheck.py` 自己把 `interface-body` 定义成错误，`run` 没拦只是漏了；生成一个
没人调的函数比报错更糟。差异表不再列这一条，因为它是「更严」而不是「行为不同」。

**踩到的三个坑**（都会伪装成别的问题）：

1. `def mi_cls_has_m(cls, m)` —— `cls` 是保留关键字（`E2002`），词法阶段就被拦掉，
   报错却飘到 962 行的 `gdeclared` 上，看着像单遍时序问题。换名即消失。
2. 方法表最初用 `|` 分隔，而 `mi_kv_get` 取不到尾分隔符，`while len(ims) > 0` 的切分
   永远收不了尾——一个 6 行的 interface 用例直接把编译器挂死。改逗号分隔、无尾符。
3. `print("行: " + clsname + " ...")` —— **实参位不能出现二元运算符**，整条构建静默失败
   （只有 `NO OUTPUT`，没有报错）。改回多参数形式。

`errors/015_implements_incomplete`、`errors/016_new_abstract` 锁错误路径，
`cases/143_interface_contract` 锁成功路径（含 abstract class 实现半个接口、子类补全、
接口继承接口四种形态，golden 双编译器互证）。

## 5.17.12 关掉的第八条：未声明赋值

`set q = 5`（`q` 从没 `var` 过）以前在 imporc 上被当隐式声明，静默生成一个新变量
并输出 `5`；参考实现在运行期查符号表，直接 `rc=2`。两实现行为相反，而且是"错得没声音"
——这是差异表里最该先掐的一条。

| 场景 | 参考实现 | 5.17.11 imporc | 5.17.12 imporc |
| --- | --- | --- | --- |
| 顶层 `set q = 5` | rc=2 未声明 | rc=0 输出 `5` | rc=2 未声明 ✓ |
| 函数内 `set q = 5` | rc=2 未声明 | rc=2，但走 C 层 `'g_q' undeclared` | rc=2 未声明 ✓ |
| 顶层 `w = 7`（不带 `set`） | rc=2 未声明 | rc=0 输出 `7` | rc=2 未声明 ✓ |
| 函数内改已声明的顶层全局 | rc=0 输出 `2` | rc=0 输出 `2` | rc=0 输出 `2` ✓（不能误伤） |
| `var q = 1` 后 `set q = 5` | rc=0 输出 `5` | 同 | 同 ✓ |
| 函数内 `var x` 后 `set x = 2` | rc=0 输出 `2` | 同 | 同 ✓ |

做法是新增 `mi_is_declared(name)`，同时在 `set` 分支和裸赋值分支（`q = 5` 走的是兜底
表达式语句里的 `ak == "var"` 路径，不是 `set` 分支）各插一次检查。三张表的格式不一样，
不能混查：

- `gvars`（顶层全局）、`glocals`（本函数参数+局部）形如 `"a|b|"`，第一个元素前面没有竖线；
- `gdeclared`（本函数声明表）形如 `"|a|b|"`。

所以前两张要手动补一个前导竖线，否则首个变量永远查不到——这种"只漏第一个"的 bug 最难发现。

**单遍编译的时序风险**：imporc 是单遍的，函数体解析时 `gvars` 只含"此刻已经出现过"的顶层
`var`。若源码写成"函数里 `set xxx`，而 `var xxx` 出现在函数定义之后"，会误报。实测
`imporc check bootstrap/imporc.impor` 通过（自举源码的顶层 `var` 都在前），暂不加宽；
真踩到时再退化成"只对顶层 `not ginfunc` 做检查"。

锁在 `errors/014_undeclared_set`（`rc=nonzero` + 文案含「未声明」「首次赋值请写 var」）。

## 5.17.9 关掉的七条

这一轮把方括号下标、继承字段、无类型 `catch`、省略空括号、字符串插值、`"-" * 0`、
溢出退出码一起处理了，各自都有用例锁死：

| 原条目 | 修法 | 锁在 |
| --- | --- | --- |
| 字面量/括号后下标 | `parse_primary` 补一层通用后缀：`parse_primary0` 返回后若紧跟 `[`，按 `rt_index` / `rt_slice` 生成（支持连续下标） | `134_literal_index` |
| 子类读父类类字段 | `c_runtime.c` 的 `rt_new` 沿父类链倒序跑 `init_fields`（父在前、子覆盖），`ctrans.py` 内嵌的同一段同步 | `135_parent_class_fields` |
| 无类型 `catch` | `catch (e)` 解析括号里的变量名当通配捕获；`catch {` 时不再生成 `l_ = ...` 这种非法 C | `136_untyped_catch` |
| `new 盒` 省略括号 | `new` 后的 `(` 变可选，缺省按 0 参构造 | `137_new_and_super` |
| `super.hi()` | `super` 后的空 `()` 变可选，`super.hi()` 与 `super().hi()` 都生成 `rt_supercall` | `137_new_and_super` |
| 字符串插值 `"value {n}"` | `mi_interp` 去掉只给 legacy 中文源用的 `gcn == 1` 门槛，改为所有字符串字面量都过一遍；新增 `mi_interp_bad()` 做"内容不像表达式就整段保留"的近似 | `138_string_interp` |
| `"-" * 0` / 溢出退出码 | 实测两端已经一致（空串 + `len 0`；溢出 rc=1），差异表里的记录过时了，直接删 | 由既有用例覆盖 |

`134`–`138` 的 golden 都是双编译器互证生成的，不是手写。

## 5.17.11 关掉的 `with`

差异表里只剩它一条"纯语法、语义明确、改动面可控"的，所以这一轮单独做。

`with` 的运行时其实**早就在** `impor/c_runtime.c` 里了——6.0 那一批就带了
`rt_with_open` / `rt_with_end` / `rt_with_end_ex` / `rt_with_unwind`，因为 imporc 读的
就是同一份 runtime，所以这一轮**一行 C 都没改**，缺的只是自举前端。

对齐的口径（照 `impor/interpreter.py` 的 `visit_With` 与 `impor/ctrans.py` 的 `_gen_with`）：

| 场景 | 行为 |
| --- | --- |
| 有 `__enter__` | `entered = __enter__()`，`as` 绑到 `entered`，收尾调 `__exit__(类型, 消息, null)` |
| `__exit__` 返回真值 | 异常被吞，不再往外抛 |
| 没有 `__enter__` | `as` 绑到对象本身，收尾找 `close()`（无参、不吞异常） |
| 什么都没有 | 照样入栈一层空收尾层，保证层数对齐 |
| 块内 `return` | 出函数前补 `rt_with_unwind(n)`——C 的 `return` 不受 setjmp 管辖，块体的正常/异常出口都走不到 |

生成骨架和 imporc 自己的 `try` 一致（`setjmp(g_jmp_stack[g_jmp_n])` + `rt_throw_again()`），
异常出口是 `if (rt_with_end_ex(1) == 0) rt_throw_again();`。

`142_with_protocol` 一个用例盖住五种场景：`close` 协议、`__enter__` 返回新值、
`__exit__` 吞异常、块内 `return`、以及冒号写法 `with x as v:` 的缩进块。十三行输出与
参考实现逐行一致。

**已知限制**：`with` 块内 `break` / `continue` 不补收尾（`return` 补了）。因为要算出
"哪几层是当前循环内打开的"需要记录每层进入时的循环深度，imporc 还没有循环深度跟踪。
现象是 `close` 少调一次，不会算出错结果；写进这里免得以后当缺陷报。

### 顺带发现：运行期报错的行号

写用例时先用 `print("exit " + t)`，正常出口时 `t` 是 null，两路都报 E1002 类型错误——
但**参考实现在第 18 行精确指出源码行，imporc 报「第0行」**。这是运行期错误定位的差异，
不属于 `with`，没在这一轮处理，记在这里。

## 5.17.10 关掉的两条（外加两个真缺陷）

| 原条目 | 修法 | 锁在 |
| --- | --- | --- |
| 分号分隔 `var a = 1; var b = 2` | `gen_stmt` 开头把 `;` 当空语句吃掉——imporc 本来就不靠换行分句，跳过分号语义上等价于换行 | `139_semicolon` |
| `async` / `await` | 语句头识别这两个保留字，按参考实现口径拒绝：`async 尚未实现（v3.x 计划）… [E2001]`，`rc=2`。之前它们会落进兜底表达式，`async` 被译成 `g_async`，报错指向生成的 C 行号 | `errors/012_async_rejected` |
| **块头冒号（一整类）** | 见下一节 | `140_colon_blocks` |
| `yield` | 从"落进兜底被译成 `g_yield`"改成明确拒绝，`rc=2`，与 `async` / `defer` 同一口径 | `errors/013_yield_rejected` |

### 冒号块：一个从来没进过差异表的整类差距

追 `yield` 的时候才撞上——参考实现的块有三种写法（`{ }`、缩进、`:` + 缩进），
第三种 imporc 从来没有实现，而且**没有记进差异表**，因为它每次都伪装成别的问题：

| 写法 | imporc 原来的报错 | 看起来像 |
| --- | --- | --- |
| `if a == 1:` | 无法识别的语句 `[ : ]` | 标点错误 |
| `for i in range(3):` | 无法识别的语句 `[ : ]` | 标点错误 |
| `while i < 3:` | 无法识别的语句 `[ : ]` | 标点错误 |
| `def f():` | 无法识别的语句 `[ : ]` | 标点错误 |
| `class A:` | class 需要缩进块 | class 写错了 |
| `def gen():` + `yield` | 无法识别的语句 `[ : ]` | **被误记成 yield 的问题** |

修法放在块入口而不是每个语句分支：`gen_block()` 和 `gen_block2()` 共用同一条路径，
在 `gen_block()` 最前面吃一个可选冒号，`if` / `elif` / `else` / `for` / `while` /
`def` / `try` / `catch` / `finally` 全部自动覆盖。`class` / `struct` 在各自
"需要缩进块"的检查之前单独吃一次（它们不走 `gen_block` 入口），`enum` 本来就有。

`140_colon_blocks` 一个用例同时锁住 `class A:`（含方法体）、`def f(a: int) -> int:`、
`while ...:`、`for ...:`、`if / else:` 六种写法，八行输出与参考实现逐行一致。

### 顺带挖出来的真缺陷：`run` 会执行上一次的旧产物

差异表里 `async` 那行原本写的是「运行崩」，实际比这糟得多：

```text
$ imporc run d5_async.impor
_run_tmp/run.c:8444: error: 'g_async' undeclared
[cc64] bundled x86_64 tcc failed
aa
b
z
```

`aa / b / z` 不是这个程序该有的输出，是 `_run_tmp\run.exe` 里**上一个程序**的。三个原因叠在一起：

1. `run` 模式的缓存戳就是 `run.c` 本身。编译失败时 `run.c` 已经写成新的了，`run.exe` 还是旧的，下次跑同一份源码戳命中，跳过编译直接执行旧 exe。
2. `system()` 调 `cc64.bat` 经 `cmd.exe /c` 转发时，兜底 tcc 的失败码会被吞成 0，于是 `if rrc != 0` 判定不成立，继续往下执行。
3. `run.exe` 压根没生成，`system` 去跑它，cmd 回一句 `'_run_tmp\run.exe' is not recognized` 就当跑完了。

修法三条一起上：戳搬去独立的 `_run_tmp\run.seal`（`run.c` 只管当编译输入）；编译前用 `del /q` 清掉旧 exe；判定改成**看产物在不在**而不是看返回码。`build` 模式同样换成产物判定——以前 tcc 失败码被吞时会对不存在的 `out2_tcc.exe` 做 `filemv`，然后打印「已生成」，是撒谎。

### 插值为什么要有白名单

参考实现的做法在词法层：`impor/lexer.py` 把 `"a {b} c"` 切成 TOK_FSTR 分段，`parser.py`
逐段试解析，解析失败就退化成纯文本。所以 `"{{n}}"` 输出的还是 `{{n}}`——不是转义，
是内层 `{n` 压根解析不过。

imporc 没有"试解析再回滚"的能力，只能在文本层改写成 `("..." + to_str(expr) + ...)`。
全局开启后第一个撞上的是自举源码自己：`"static const Method mt_X[] = { ... {0, 0}};\n"`
和 `"else { rt_throw_again(); }\n"` 这类 C 片段字符串会被当成插值段切开。
`mi_interp_bad(ex)` 就是挡这个的：内容为空、含 `;`、含 `=`、含 `{` / `}`、含 `\`、
含 `"`、或"含逗号却没有 `(`"，以及花括号没闭合（`depth > 0`），一律整段原样保留。
`{0, 0}}` 命中"逗号无括号"，`{{n}}` 命中外层未闭合，都正确退化成字面量。

已知的近似误差：`{a == b}` 这类含比较符号的插值段会被 `=` 规则一并排除，输出原样而
参考实现会求值。要精确只能等 imporc 有真正的试解析，不在这一轮处理。

5.17.10 又补了一条白名单规则，起因是 `apps/impor_focus` 里的 `"{Segoe UI} 9"`——
字体名被当成插值段，编译直接炸。判据是"空格两边都是词字符"：`Segoe UI` 命中，
而合法表达式里的空格旁边必然是运算符、括号或逗号（`n + 1`、`add(1, 2)`）。
锁在 `141_interp_guard`，四行同时验证字体名原样、单标识符插值、带运算符插值、函数调用插值。

## `-7 % 3` 那一行是错的归因（5.17.9 已修）

差异表里曾经有一条「`print(-7 % 3)`：参考实现 -1（截断取模），imporc 2（向下取整取模）」。
真相不是取模语义不同，是**参考实现的解析器把一元负号的作用范围铺满了整个表达式**：

```text
-7 - 3      →  -(7 - 3)      = -4     （应为 -10）
-2 + 5      →  -(2 + 5)      = -7     （应为 3）
-2 - 3 * 4  →  -(2 - 12)     = 10     （应为 -14）
-7 % 3      →  -(7 % 3)      = -1     （应为 2）
-7 * 3      →  -(7 * 3)      = -21    （碰巧对，符号可交换）
```

`impor/parser.py` 的 `neg()` 递归完一元负号后回落到 `self.cmp()`，等于把 `+ -` 链整个吞进
`UnaryOp` 里。修法是让它收在 `mul` 层：`neg()` 末尾返回 `self.primary()`，`mul()` 的首项与
右操作数改用 `self.neg()`，同时 `not_expr()` 的无 `not` 分支改回 `self.cmp()`（否则
`not a == b` 会变成 `(not a) == b`）。

修完三端一致：`-7 % 3` 都是 `2`（Python 语义），`-7 - 3` 都是 `-10`。imporc 一直是对的，
错的是参考实现。锁死在 `cases/133_unary_minus_binding`，八行输出覆盖负号与 `%`、`+`、`-`、
`*`、比较、`not` 的全部结合情况。

## 5.17.9 关闭的三条静默错误

原本这张表里最危险的是三条"不报错但结果错"：`const x = 5` 之后写 `x = 6` 会把常量
悄悄改成 `6`；`var y: int = 2.9` 接受并输出 `2.9`；`var s: str = 1` 接受并输出 `1`。
它们已经从差异表里删掉了，现在由 `errors/008_const_reassign`、`009_const_reassign_set`、
`010_int_annotation_float`、`011_str_annotation_num` 锁死。

实现方式（`bootstrap/imporc.impor`）：`const` / `static` / `readonly` 分支在解析完初值后
把变量名写进全局 `gconsts = "|a|b|"`；`set` 分支与兜底表达式语句的赋值分支在写入前查
`gconsts`，命中就报「常量 X 不可修改（const 声明后只能读）」并置 `gfail`。类型标注分支在
`ann == "float"` 之后补了 `int` 与 `str`：初值表达式里出现 `v_float` 而标注是 `int`，
或者出现 `v_int` / `v_float` 而标注是 `str`，都直接拒绝。

两个已知的边界，写在这里免得以后当缺陷报：

- **时机是编译期，参考实现是运行期**。参考解释器对 `const` 重赋值抛 `ConstError`、对
  `int = 2.9` 抛 `TypeError`，都发生在跑起来之后；imporc 现在直接不给产物。方向是"拒绝"
  而不是"放行"，这类不一致可接受。参考实现的 C 后端本来也是编译期拒绝。
- **初值不是字面量时放行**。`var n = 2` 之后写 `var y: int = n` 能通过——编译器只看得见
  生成的 C 表达式里有没有 `v_float` / `v_int` 的字面量痕迹，`v_null()` 之类动态值不判。
  要做成真正的类型检查得先有符号表，那是下一步的事。
- **`gconsts` 是全局的，不分作用域**。两个不同函数里各自 `const x` 不冲突（同名也只记一次），
  但一个函数里的 `const x` 会让另一个函数里同名的 `var x` 赋值也被拒。自举源码里没有这种
  写法，全量 162 个用例也无一触发。

表里剩下的两条全是「缺语法或内部能力」，没有一条是"结果不对还静默"的：`yield` 要 C 后端
有协程，`focus.impor` 得先补 `os` / `tkinter` 那批宿主库绑定。

`interface` 那一条关掉之后，差异表里再没有「结果不对还静默」的条目了——剩下两条都是
「明着不支持」：一条编译期明确拒绝，一条还没走到语义层。

修法的要点记在这里，防止以后回退：`gen_block()` 的单行块遇到 `else`/`elif`/`elseif`
时，只有在**同一个 token 前面没有换行**的情况下才 `break` 交还给 `if` 的链式解析。
判断依据是 `gtok_nl`（`scan()` 在吐出每个 token 前统计它前面跳过了几个换行），
不能用 `gprev_nl` —— 那个标记在 token 吐出瞬间就被清成 `false`，语句层读到的永远是假。

## 限制

- **曾经的"已知差异区"已全部实测支持**（5.17.7 复核，证据是上面 104–107 四个用例三端逐字节一致）：复合赋值 `+= -= *= %=`、自定义异常与 `try / catch / finally`（含类型化 catch 与外层重抛）、嵌套 `switch`、`in / not in` 成员测试。不再需要绕开这些语法写用例。
- **`100_in_operator` 曾经的"解释器缺陷"是误判**：真实故障在 `impor run` 的默认档——它先尝试 `cli._mem_run` → `native64.run_source_in_memory`（内存内原生档），而 `native64._emit_binop` 对各种已识别算符都 `return` 了，唯独没有 `else` 兜底，未识别的算符会一路落到 `_store_to(dst, T_R10)`，把**左操作数**当结果存回去。所以 `2 in a` 打成 `2`、`"x" in d` 打成堆指针，而纯解释器（`IMPOR_RUN_NATIVE=0`）和 C 后端一直是对的。现在 `_emit_binop` 遇到未支持算符会抛 `BackendError`，`_mem_run` 捕获后自动改走完整后端。
- **整数在四条路径上统一为 int64**（v4.3.2 口径）：C 后端、数值快路径、默认解释器、`--int64` 自检模式越界一律报 `E1012`，不静默回绕。任意精度只剩一个入口：`impor run FILE.impor --big`（C 产物与自适应快路径不提供大整数）。conformance 用例本身不覆盖溢出边界，溢出由 `tests/test_v4_backend_parity.py` 与 `run` 的 E1012 诊断锁定。
- 浮点格式化由各自运行时决定，用例只使用能稳定一致的形式。
- **类型注解错误是负向诊断，不进本 runner**（这里只比三端成功 stdout）；由 `tests/test_annotation_gate.py` 的 20 条正反用例锁定，见 `docs/类型注解边界.md`。
- **路径含空格**：`imporc_args.txt` 按空格切分参数，脚本/输出路径必须用双引号包裹（`build "D:\My Dir\a.impor" -o "D:\My Dir\out.exe"`）。v3.3 起 imporc 支持引号；本 runner 已按此格式写入。
