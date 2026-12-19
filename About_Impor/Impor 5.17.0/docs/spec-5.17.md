# Impor 语言规范 v5.17

| 项目 | 内容 |
|---|---|
| 文档状态 | **规范版（Normative）**：可据此判定"实现错了"还是"程序错了" |
| 适用版本 | Impor 5.17（`VERSION` 是唯一版本真源） |
| 语义真源 | 树遍历解释器（`impor run`）的**实际行为**。本文每条结论要么标「实测」，要么标「按实现阅读」，无第三种来源 |
| 与既有文档关系 | `语言规范.md`（标 v4.0.0）已过期，只作历史参考；`正式语言规范.md` 管内存模型/UB/ABI，本文不重复；`写法规范.md`（v4.0.0）部分条目与 5.17 实现不符，逐条列在 §8.8 |
| 冻结约束 | 自 v3.5 起冻结语法糖。本文只描述与约束既有能力，不引入新关键字、新同义写法 |
| 配套 | `docs/errors.md`（错误码手册）、`docs/整数语义.md`、`docs/类型系统承诺.md`、`修复报告-20261206.md` |

---

## 0. 这份文档要解决什么

一个语言没有规范，会出现四种症状。Impor 5.17.2 四种全有：

1. **同一写法文档合法、实现静默变义**——`class B : A` 丢掉父类，不报错；
2. **两个执行面结果不同，没人能说谁对**——`/` 是浮点、`div` 是整除、`%` 是第三套符号规则；
3. **文档之间互相矛盾**——`整数语义.md` 说超界字面量必被拒绝，实测只 WARN 然后回绕；
4. **测试红了几个版本没人管**——`test_semantic_honesty` 还在断言 `interface` 未实现，`test_v42_diag` 把合法的别名对当重复码（前者已改为断言真实语义、后者改为白名单校验，见 §8.8）。

规范的职责是把这些一条条钉死：**先定义，再对照，最后列出已知偏差**。本文不假装实现已经合规——§8 是实测出来的偏差清单，它比 §1–§7 更重要。

### 0.1 三类条款

| 标签 | 含义 | 违反的后果 |
|---|---|---|
| **MUST / 必须** | 所有合规实现都要这样 | 实现缺陷，开 issue 改实现 |
| **MAY / 实现定义** | 程序合法，取值由实现决定 | 依赖具体取值即不可移植，不算缺陷 |
| **DEVIATION / 已知偏差** | 规范这么要求，当前实现不这么干 | 记录在 §8；修完前按"实际行为"编程 |

### 0.2 怎么验证本文

所有「实测」结论都能用一条命令复验：

```powershell
cd "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
python Impor.py run 你的探针.impor
```

多后端一致性：

```powershell
python conformance\run_conformance.py
```

注意：新生成的 exe 首次执行有约 4 秒延迟（Windows Defender 扫描），不是语言慢；测速请用 `cmd /c "for /L ..."` 循环。

---

## 1. 定位

一句话：**Impor 是"Python 的写法 + C 的数值口径 + K&R 的编译流程"拼起来的动态脚本语言，真实身份是一套多后端转译器。**

三个身份直接决定语法细节，必须分开看：

- **写法像 Python**：缩进块、`def`、`var`、`for x in xs`、`elif`；也接受 `{}` 块，两种可混用。
- **数值像 C**：整数只有 `int64` 一档，溢出报错不回绕；`/` 永远浮点除，整除必须 `div(a, b)`；`//` 是**注释**，不是整除——这是本语言最高频的踩坑点。
- **流程像 K&R C**：稳定交付路径是"翻成 C → gcc/tcc → exe"，所以后端能力是 C 的子集，且不支持项在编译期干净拒绝。

三条不变量（贯穿全文）：

1. **一种意图，一种写法**（v4.0.0）。历史写法物理删除，写了报 E2002/E2099，绝不静默改义。
2. **未实现的关键字必须拒绝**（v3.11）。`async`/`await`/`final` 出现即 exit 2。
3. **不静默降级**。后端不支持就在构建期失败，不产出"能跑但语义不同"的产物。

---

## 2. 词法

### 2.1 源文件

- 编码 **UTF-8**；`\n` 与 `\r\n` 均可；BOM 当空白跳过。
- 头部标记形如 `important<<DAY<<english("English"):` 的行，由调用方在词法前剥离，不是用户语法。
- 文件末尾隐式补 `DEDENT*` 与 EOF。EOF 的行号是哨兵 `9999`，**任何面向用户的报错都不许显示它**（5.17.2 已修，见 §8.7）。

### 2.2 行结构与缩进

- 同时支持缩进块与 `{}` 块，块引导统一由 `_opt_colon()` 处理。
- 冒号 `:` 在 `if/while/for/def/class/try` 之后**只是块引导符**，既不是类型标注也不是继承符。`class B : A` 里的 `A` 因此不是父类——这就是 §8.1 那个 bug 的根。
- 缩进按**列数**比较，不要求 4 的倍数，但同一文件应统一（混用报 E2005）。
- **括号续行**：处于 `(` 或 `[` 内部时，换行不产生 `NEWLINE`、不判缩进，直到括号闭合。这是唯一合法的跨行表达式写法（没有 `\` 续行符）。
- 空行与纯注释行不产生 `NEWLINE`，也不参与缩进栈。

### 2.3 注释

| 写法 | 语义 | 备注 |
|---|---|---|
| `# 说明` | 单行注释 | 最常用 |
| `// 说明` | 单行注释 | **是注释，不是整除**；历史遗留，不会移除 |
| `/* ... */` | 块注释，可跨行 | 未闭合报"多行注释 `/*` 没有匹配的 `*/`" |
| `## 说明` | **文档注释** | 整行以 `##` 开头；进符号表、LSP hover、`impor doc` |

必须记住：`print(7 // 2)` 会把右括号一起注释掉，得到 E2004；5.17.2 起该文案直接提示"整除请写 `div(7, 2)`"。整除只用 `div`。

### 2.4 标识符

- 首字符：Unicode 字母（含中文）或 `_`；后续：字母、数字、`_`。
- **中文标识符完全合法**：`var 总数 = 0`、`def 面积() -> float` 都跑得通（实测）。
- 大小写敏感。

### 2.5 关键字的三个档位

最容易误解的地方：关键字不是"是/不是"，而是三档。

| 档位 | 成员 | 行为 |
|---|---|---|
| **硬关键字** | `if else elif while for in def var set return true false and or not break continue import as try catch finally nonlocal global class new super exception raise exit cls from export assert use const interface namespace public private protected abstract override implements sealed` | 词法层直接分类为 `KEY`，**永不能作标识符** |
| **软关键字** | `static readonly this have defer match enum struct repeat with yield` | 只在特定语法位置生效，其余位置是普通标识符（`var have = 1`、`var fn = 1` 实测合法） |
| **未实现（出现即拒）** | `final`、`async`、`await`；`defer` 的非块写法 | 报 E2001，**不**退化成标识符或普通函数调用 |

容易搞混的两个：`fn` 不是软关键字，就是普通标识符（`var fn = 1` 可用）；`unless` 属**已删除**，写了报 E2002。

已删除的历史关键字（报错，不静默改义）：`func`→`def`、`loop`→`while true`、`local`/`let`→`var`、`then`→`:` 或 `{}`、`unless`→`if not`、`do`→`while true` 或 `for in`。

同义收敛：`elseif` ≡ `elif`（推荐 `elif`）、`switch` ≡ `match`（推荐 `match`）。二者仍是合法输入，但 `fmt` 只输出推荐写法。

中文关键字：**v5.2 起全部移除**，`如果/变量/打印` 只按普通标识符处理。设 `IMPOR_LEGACY_CN=1`（或 `--legacy-cn`）可开旧中文→英文映射兼容层，仅作迁移用。

### 2.6 字面量

```
int     : 十进制，可含 _ 分隔（1_000_000）
        | 0x/0X 十六进制（0x1F → 31），可含 _
        | 0b/0B 二进制（0b1010 → 10）
float   : 含小数点（2.5）或指数（1e3 → 1000.0，2.5e-4 → 0.00025）
str     : "..." | '...' | """...""" | '''...'''
raw     : r"..." | r'...'（关闭转义，反斜杠原样保留）
interp  : 任意普通字符串里的 {expr}（不需要 f 前缀）
```

- 转义集合：`\n \t \r \\ \" \' \{ \}`。
- **插值是所有引号字符串的默认能力**：`var n = 5` + `print("n={n + 1}")` → `n=6`（实测）。输出字面花括号写 `\{` `\}`。
- 三引号字符串保留换行，可跨行。
- 容器字面量：`[1, "a", true]`（异构 list）、`{"k": 1}`（dict）。
- `1..5` 不解析成区间（`..` 已在 v4.0.0 删除）；计数循环一律 `range(a, b + 1)`。

### 2.7 运算符与分隔符

```
算术      +  -  *  /  %
比较      ==  !=  >  <  >=  <=
逻辑      and  or  not      （别名 && || ! 仍被解析器接受，但写法规范要求不用）
赋值      =  +=  -=  *=  /=  %=
管道      |>
三元      ?  :
其他      .  ,  :  ;  (  )  [  ]  {  }
标识      have（软关键字，只在比较位生效）、->
```

**不存在**：`**`（用 `std.mathx` 或连乘）、`//`（用 `div`）、`++`/`--`、`<>`、`:=`、`a..b`、`=>`、lambda、列表/字典推导式。

### 2.8 常见写法错误对照

| 写了 | 得到 | 正确写法 |
|---|---|---|
| `print(7 // 2)` | E2004（右括号被注释掉） | `print(div(7, 2))` |
| `class B : A {}` | E2008 | `class B(A) {}` |
| `var with = 1` | E2002（关键字不能当标识符） | 改名 |
| `print "x"` | E2002（v4.0.0 已删） | `print("x")` |
| `x++` | E2002 | `x += 1` |
| `for i in 1..5` | E2002 | `for i in range(1, 6)` |
| `1 = x` | E2006 | 左边写变量/下标/属性 |
| `while true` 无块 | E2004（块未闭合） | `while true { }` |
| `var x =` 后换行 | E2003 | `var x = none` |
| `def f(x = 1)` | E2007 | 函数体内赋默认值 |

---

## 3. 语法

EBNF 约定：`{}` 重复 0 次以上，`[]` 可省略，终端符号大写。

### 3.1 程序

```
program     = { statement } EOF
statement   = simple_stmt | compound_stmt
simple_stmt = decl | assign | compound_assign | expr_stmt
            | return_stmt | break_stmt | continue_stmt | raise_stmt
            | assert_stmt | import_stmt | from_import | use_stmt
            | export_decl | exit_stmt | cls_stmt | yield_stmt
compound    = if_stmt | while_stmt | for_stmt | repeat_stmt | def_stmt
            | class_stmt | interface_decl | try_stmt | match_stmt
            | block | defer_stmt | with_stmt
```

语句以换行分隔；`;` 也可分隔，但 `fmt` 不改写，团队统一一行一条。

### 3.2 声明与赋值

```
decl        = ("var" | "set") IDENT [":" type] ["=" expr]
            | ("const" | "static" | "readonly") IDENT [":" type] ["=" expr]
assign      = IDENT "=" expr
            | postfix "." IDENT "=" expr
            | postfix "[" expr "]" "=" expr
            | ("global" | "nonlocal") ["set"] IDENT "=" expr
compound_assign = IDENT ("+=" | "-=" | "*=" | "/=" | "%=") expr
```

语义分档（与 Python 差异最大的地方）：

| 写法 | 语义 |
|---|---|
| `var x = 1` | **声明局部**变量，同名遮蔽外层 |
| `set x = 1` | **就近更新**已存在的变量（闭包里改外层就用它，v2.10 起） |
| `x = 1` | 已声明后可用，等价 `set` |
| `global x = 1` / `nonlocal x = 1` | 显式跨作用域赋值（`set` 可省） |
| `const N = 10` | 只读，改它报 E1009 `ConstError`；`static`/`readonly` 是别名 |
| `var x` | 合法，值为 `none` |

类型标注 `var x: int = 1` 只做"字面量与标注冲突"检查，不是静态类型系统：`var x = 1` 之后 `x = "s"` 合法（见 `docs/类型系统承诺.md`）。

### 3.3 条件

```
if_stmt = "if" expr block { ("elif" | "elseif") expr block } [ "else" block ]
block   = "{" { statement } "}" | ":" NEWLINE INDENT { statement } DEDENT
        | statement                    // quick 单行块：块体只有同一行那一条
```

**单行块的作用域到本行行末为止**（MUST）：`if c print(1)` 只覆盖 `print(1)` 这一条，紧接**下一行**的 `else` / `elif` 不合法，报 E2002 并提示两种改法（挪到同一行，或改用大括号块）。大括号块与缩进块之后的 `else` 可以换行写——`}` 换行后接 `else` 是 5.17.3 起支持的合法写法。

```impor
var score = 85
if score >= 90 {
    print("优")
} elif score >= 60 {
    print("及格")
} else {
    print("不及格")
}
```

`if x then` 已删除；块引导只用 `:` 或 `{}`。

### 3.4 循环

```
while_stmt  = "while" expr block
for_stmt    = "for" IDENT "in" expr block
repeat_stmt = "repeat" expr block      // 等价 for __r in range(N)
```

```impor
for i in range(0, 3) { print(i) }      // 0 1 2
var xs = [10, 20]
for x in xs { print(x) }               // 10 20
for ch in "ab" { print(ch) }           // a b
var d = {"a": 1}
for k in d { print(k) }                // a（遍历键）
repeat 2 { print("r") }                // r r
```

- `break` / `continue` 作用于最近循环。
- 无限循环写 `while true { }`（`loop` 已删除）。
- `until cond { }` **不是**合法语法（报 E2099，见 §8.6）；要写 `while not cond { }`。

### 3.5 函数

```
def_stmt = "def" IDENT "(" [params] ")" ["->" type] block
params   = param { "," param }
param    = IDENT [":" type]
```

```impor
def add(a, b) -> int {
    return a + b
}
print(add(1, 2))     // 3
```

- **不支持**默认参数、变参（`*args`/`**kwargs`）、关键字实参——写了报 E2007。
- 无 `return` 返回 `none`；末行隐式返回（按实现阅读，不推荐依赖）。
- 递归深度上限 **3200**（实现定义），超限 E1011。
- 函数是一等值：可赋给变量、作实参、作返回值；闭包按引用捕获外层变量。
- 无块体的 `def f()` 只允许出现在 `interface` / `abstract` 类体内（契约签名）。

### 3.6 类与接口

```
class_stmt     = ["sealed" | "abstract"] "class" IDENT ["(" IDENT ")"]
                 ["implements" IDENT {"," IDENT}] block
interface_decl = "interface" IDENT block     // 体内允许无块体 def 签名
new_expr       = "new" IDENT "(" [args] ")"
```

```impor
class A {
    def __init__(self, x) {
        self.x = x
    }
    def get(self) -> int {
        return self.x
    }
}
class B(A) {
    def get(self) -> int {
        return super().get() + 1
    }
}
var b = new B(7)
print(b.get())     // 8（实测）
print(b.x)         // 7
```

- **实例化必须 `new`**：`B(7)` 会被当函数调用，报 E1099「不是可调用对象」（实测）。
- 构造器固定名 `__init__(self, ...)`；`self` 必须显式写在形参表里。
- 读未赋值字段 → E1006；方法不存在 → E1006。
- 单继承；查找顺序 本类 → 父类 → …。
- `sealed` 禁止被继承，违反是**类型错误**（构建/检查期拦下）。
- `interface` + `implements`：必须实现全部方法，缺失报 **E1014 ContractError**。
- `override` 必须真的覆盖父类方法；`public/private/protected` 参与可见性检查。
- 继承**只认括号**；`class B : A { }` 报 E2008（5.17.2 起）。

### 3.7 异常

```
exception_decl = "exception" IDENT
raise_stmt     = "raise" IDENT "(" expr ["," "from" expr] ")"  | ... "from" expr
try_stmt       = "try" block { "catch" [["IDENT"] IDENT] block } [ "finally" block ]
```

```impor
exception 业务错误
try {
    raise 业务错误("出事了")
} catch 业务错误 e {
    print("捕获: " + e.msg)      // 捕获: 出事了（实测）
} finally {
    print("finally")            // 总会执行
}
```

- 只能抛异常类型；`raise 1` / `raise "x"` 是语法错误（catch 无法按类型分派）。
- `catch e { }` 收所有；`catch 业务错误 e { }` 按类型收；`catch { }` 合法。
- 异常对象是普通对象，消息字段是 **`.msg`**（不是 `.message`；写错会得到 E1099 并提示"消息在 .msg"）。`str(e)` 返回 `<对象>`，**不是**消息。
- `finally` 在 catch 之后、返回之前执行；`raise E("m") from old` 记录原因链。
- 未捕获 → 退出码 1 + 四段式诊断 + 调用栈。

### 3.8 模块

```
import_stmt = "import" dotted_name ["as" IDENT]
from_import = "from" dotted_name "import" IDENT {"," IDENT} | "from" dotted_name "import" "*"
use_stmt    = "use" dotted_name
export_decl = "export" ("def" | "var") ...
```

- 标准库位于 `impor/std/`，以 **`std.` 前缀**导入：

```impor
import std.algo
import std.channel as ch
use std.text
```

- 用户模块按搜索路径解析；失败分两码：E1010 ImportError（名字失败）、E1015 ModuleNotFound（文件不存在）。
- `export` 只对顶层声明生效；`build --lib` 仅导出 `export def`，符号加前缀 `impor_`（`正式语言规范.md` §3.2）。

### 3.9 其他语句

| 语句 | 语义 | 备注 |
|---|---|---|
| `assert cond` | 假则 E1007，退出 1 | 不是函数，是关键字 |
| `exit(n)` / `exit` | 以码 n（默认 0）结束进程 | 后续代码不执行 |
| `cls` | 清屏 | 终端用 |
| `match expr { case pat { } default { } }` | 模式分支 | `switch` 是别名；实测命中正确 |
| `defer { ... }` | 当前作用域退出时执行，**后写先执行** | 只接受块写法 |
| `with expr [as name] block` | 上下文块，块体照常执行 | 实测 `with 1 { print(...) }` 正常 |
| `yield expr` | 函数变成取值序列工厂 | `print(gen())` → `<取值序列 gen：2 项>` |
| `enum` / `struct` / `record` / `namespace` | 枚举/结构/记录/命名空间 | 5.17 可解析，native64 覆盖有限 |

`defer` 示例（实测输出顺序）：

```impor
def f() {
    defer { print("退出时执行") }
    print("函数体")
}
f()          // 先“函数体”，后“退出时执行”
```

### 3.10 表达式与优先级

由低到高（除注明外左结合）：

| 级 | 运算符 | 说明 |
|---|---|---|
| 1 | `?:` | 三元，右结合：`a ? b : c` |
| 2 | `\|>` | 管道，左结合：`x \|> f(1)` == `f(x, 1)` |
| 3 | `or` / `\|\|` | 短路，返回操作数 |
| 4 | `and` / `&&` | 短路，返回操作数 |
| 5 | `not` / `!` | 前缀 |
| 6 | `-` `+` | 一元前缀；**比 `*` 松**：`-a * b` == `-(a * b)` |
| 7 | `> < >= <= == !=`、`have` | 可链式，但**不是**区间判断 |
| 8 | `+` `-` | 二元 |
| 9 | `*` `/` `%` | 二元 |
| 10 | `f(...)`、`a[i]`、`a[i:j]`、`.attr`、`new T(...)` | 后缀 |
| 11 | 字面量、标识符、`( expr )`、`[ ... ]`、`{ ... }` | 原子 |

三个会实际咬人的推论：

- **一元负号比 `%` 紧**：`-7 % 3` 与 `(0 - 7) % 3` 同为 `2`（实测，`run` 与 C 后端逐字节相同）。§8.5 曾按本表推断成 `-(7 % 3)` = `-1`，核实后已撤回；测取模语义请写 `(0 - 7) % 3`，别用带负号的字面量。
- 比较可链但语义是"布尔套布尔"：`1 < 2 < 3` == `(1 < 2) < 3`，别当区间用。
- `?:` 的 `:` 与块引导的 `:` 不冲突（前者在表达式位置）。

---

## 4. 值与类型

### 4.1 值域

| 类型 | 表示 | 语义 |
|---|---|---|
| `int` | int64（`-2^63 .. 2^63-1`） | 值语义 |
| `float` | IEEE-754 binary64 | 值语义 |
| `bool` | `true`/`false` | 值语义；与 int 可比较但**不混算** |
| `str` | 不可变 UTF-8 序列 | 引用语义（不可变） |
| `none` | 单值 | 值语义 |
| `list` | 动态数组，异构 | 引用语义 |
| `dict` | 键值表 | 引用语义 |
| `obj` | 类实例（字段 + 方法） | 引用语义 |
| `function` | 函数/闭包，以及 `print` 这类内建 | 引用语义 |
| `seq` | `yield` 产生的取值序列 | 一次性消费 |

`type(v)` 返回的类型名（三端逐字一致，5.17.2-fix 统一）：`int` / `float` / `str` / `bool` / `none` / `list` / `dict` / `obj` / `function`。空值的类型名是 **`none`**——不是 Python 的 `NoneType`，也不是字面量写法 `null`；同样是 `null` 这个值，`impor run`、`--no-native`、`impor build` 产物都给 `none`。

`x have <类型名>` 里可写 `int`/`float`/`str`/`bool`/`none`/`null`/`nil`/`list`/`dict`/`class`/`module`/`exception` 或任意类名；`have null`、`have nil` 与 `have none` 等价。`func` 是 v4.0.0 已删除的词，源码里写不出来，所以类型名用 `function` 而不是 `func`。

### 4.2 相等（`==`）

| 表达式 | 结果 | 说明 |
|---|---|---|
| `1 == true` | `true` | 布尔与整数**按数值**比较 |
| `1 == 1.0` | `true` | 整数与浮点按数值比较 |
| `1 == "1"` | `false` | 跨类型不等，不报错 |
| `none == none` | `true` | 单值 |
| `[1,2,3] == [1,2,3]` | `true` | list 按元素结构比较 |
| `0.1 + 0.2 == 0.3` | `false` | 浮点不做容差，需自己算 |

**MUST**：`==` 永不抛错；跨类型一律 `false`。

### 4.3 真值性

| 值 | 真值 |
|---|---|
| `0`、`0.0` | 假 |
| `""` | 假 |
| `none` | 假 |
| `[]`、`{}` | 假 |
| 非零数值、非空串、非空容器、`obj`、`func` | 真 |

`and` / `or` 返回**操作数本身**（实测：`1 and 2` → `2`；`0 or "x"` → `x`；`not 0` → `True`）。条件是布尔的位置再按本表转真值。

### 4.4 类型判定

- `x have T`：**精确类型判定**，不是子类型判定。实测：`1 have int` true；`1.0 have float` true；`true have bool` true；`true have int` **false**；`0 have bool` **false**。
- `have` 是软关键字，只在比较位置生效；`var have = 1` 合法。
- 需要类别判定用 `type(x) == "int"`。

### 4.5 打印格式

| 值 | 输出 |
|---|---|
| `1` | `1` |
| `1.0` / `2.50` | `1.0` / `2.5`（浮点一定带小数点） |
| `true` / `false` | `True` / `False` |
| `none` | `None` |
| `"abc"`（顶层） | `abc`（**不带引号**） |
| `[1, "a", true]` | `[1, 'a', True]`（容器内字符串**带单引号**） |
| `{"k": 1}` | `{'k': 1}` |
| `print(a, b)` | 空格分隔后换行 |

"顶层不带引号、容器内带引号"是刻意设计（面向人读）。写 golden 文件时必须知道这条，否则 conformance 会假失败。

### 4.6 转换

| 目的 | 正确写法 | 备注 |
|---|---|---|
| 任意 → 字符串 | `str(x)` / `to_str(x)` | 两个都存在 |
| 字符串 → 整数 | `int("42")` | 实测 `int("42") + 1` → `43` |
| 字符串 → 数值 | `to_num("3.14")` | **`num()` 不存在**，见 §8.9 |
| 数值 → 浮点 | `to_num(...)` | `float` 不是内建 |

**MUST**：字符串与数字不隐式互转；`1 + "x"` 报 E1002，文案要求显式转换。

### 4.7 容器与字符串常用操作

| 操作 | 写法 | 说明 |
|---|---|---|
| 列表长度 | `len(xs)` | 字符串按码点计 |
| 追加 | `arrappend(xs, v)` 或 `xs.append(v)` | 实测两者都可用 |
| 下标/切片 | `xs[i]`、`s[i:j]` | 负下标从末尾数 |
| 字典取值 | `d[k]` | 缺键 E1004 |
| 遍历字典 | `for k in d` | 遍历**键** |
| 字符串重复 | `"ab" * 3` → `"ababab"` | 已定义运算 |
| 字符串比较 | `"a" < "b"` → `true` | 按码点 |

### 4.8 类型系统的边界

Impor **不是**静态类型语言：

- 标注只查"字面量与标注冲突"，运行期类型自由；
- 混合算术（`int + float`）是 **WARN**；`int + str` 是运行期 E1002；
- `--strict-types`（或 `IMPOR_STRICT_TYPES=1`）把 `arith-type` / `int-range` / `missing-return` 三类告警升为错误；
- 任何档位都**不保证**运行期类型、无标注函数的返回类型、泛型擦除路径、溢出语义（详见 `docs/类型系统承诺.md`）。

---

## 5. 求值语义

### 5.1 求值顺序

- 表达式与实参**从左到右**求值；
- `and`/`or` 短路并返回操作数（§4.3）；
- `|>` 先求左侧，再作为第一个实参传入右侧调用；
- `?:` 只求命中的分支；
- `match` 自上而下试 `case`，命中即停，`default` 兜底。

### 5.2 算术

| 表达式 | 结果 | 规则 |
|---|---|---|
| `7 / 2` | `3.5` | `/` **永远**浮点除 |
| `div(7, 2)` | `3` | 整除，**向下取整**：`div(-7,2)` = `-4`，`div(7,-3)` = `-3`，`div(-7,-3)` = `2` |
| `7 % 3` | `1` | 余数，符号规则见 §8.5 |
| `-7 % 3` | `2` | 一元负号比 `%` 紧，等价 `(0-7) % 3`；符号随除数 |
| `1 + "x"` | E1002 | 不做隐式转换 |
| `"ab" * 3` | `"ababab"` | 字符串重复已定义 |
| int64 溢出 | E1012 | 加/减/乘/取负越界即报错，**不回绕** |
| `1 / 0` | E1001 | 整数除零 |
| `1 / 0.0` | E1001（当前） | 与 `正式语言规范.md` §1.3 冲突，见 §8.4 |

溢出报错样式（实测）：

```
ImporRuntimeError: 整数溢出：超出 64 位有符号整数范围（加法）[E1012]
  整数是 int64（数值快路径与 C 后端一致）；要任意精度请用：impor run 脚本.impor --big
  交付前核对同一份源码：impor run 脚本.impor --int64
```

**MUST**：`a == div(a, b) * b + a % b`，`%` 符号随除数。**已满足**（§8.5 为误判，已核实并撤回）。

### 5.3 字符串

- 不可变：任何"修改"产生新串；
- 长度与下标按 **Unicode 码点**：`len("中文")` = `2`（实测）；
- 负下标：`"abc"[-1]` = `"c"`（实测）；越界 E1003；
- `+` 要求两侧都是 str，混用 E1002，需 `str(12) + "!"`；
- 插值 `"{expr}"` 在词法阶段切成"文本段 + 表达式段"，表达式按普通表达式求值。

### 5.4 容器

- list 异构可变：`xs.append(4)`、`len(xs)`、`xs[i]`、`xs[i] = v`；
- dict：`d["a"]`、`len(d)`、`for k in d` 遍历键；
- 越界/缺键 E1003 / E1004，不是 UB；
- **迭代中结构性修改同一容器是 UB-07**（`正式语言规范.md` §2.2）；
- 相等按结构递归。

### 5.5 作用域与闭包

- 块**不**引入新作用域：`if`/`while`/`for` 体内的 `var` 声明进函数作用域。函数与类才引入作用域。
- `var` 声明局部；`set` 就近更新；`global`/`nonlocal` 显式穿透。
- 闭包按引用捕获，内层用 `set`/`nonlocal` 改外层会真实生效：

```impor
def outer() {
    var n = 0
    def inner() {
        nonlocal n = n + 1
        return n
    }
    inner()
    inner()
    return n
}
print(outer())     // 2（实测）
```

### 5.6 函数调用

- 参数按值传（标量复制值，引用类型复制引用）；
- 实参个数必须匹配形参（无默认值、无变参）；
- 调用非函数值报 E1099「不是可调用对象」（典型：把类当函数 `B()` 而不是 `new B()`）。

### 5.7 类

- `new T(...)` 分配实例并调 `__init__`；没有 `__init__` 就用父类的，再无则空实例；
- 方法隐式绑定 `self`（但 `self` 必须在形参表显式写出）；
- `sealed` / `abstract` / `interface`+`implements` / `override` 都是**检查期**约束：`run` 可能放过，`build`/`check-types` 会拦；
- 继承链单链查找，不存在菱形问题。

### 5.8 异常

- 异常是对象，字段 `.msg`；`catch T e` 按声明类型精确匹配，不匹配继续向上抛；
- `finally` 在 catch 之后、返回之前执行；
- 未捕获 → 退出码 1 + 四段式 + 调用栈（只列有帧映射的函数）。

### 5.9 模块

- 模块是 `.impor` 文件；`import` 建命名空间别名，`from ... import` 引入名字；
- 模块顶层代码首次导入时执行一次（缓存策略为实现定义）；
- `export` 只影响 `build --lib` 的符号导出，不影响 `import` 可见性。

### 5.10 defer / with / yield

- `defer { ... }`：作用域退出（正常返回或异常展开）时执行，**多块 LIFO**；
- `defer` 体内禁止 `return`/`break`/`continue`（拒绝，不静默）；
- `with expr [as name] block`：块体在 `expr` 的上下文中执行（实测普通值也可）；
- `yield expr`：函数变取值序列工厂，调用返回 `seq`，`print(gen())` → `<取值序列 gen：N 项>`。

### 5.11 资源与预算（`--stable`）

稳定模式下有五个执行预算，全部在**真正分配/写出之前**判定：

| 码 | 预算 | 放宽 |
|---|---|---|
| E1020 | 语句步数 | `--max-steps` |
| E1021 | 墙钟时间 | `--max-seconds` |
| E1022 | 进程内存 | `--max-memory` |
| E1023 | 输出字节 | `--max-output` |
| E1024 | 单次分配 | `--max-alloc` |

不开 `--stable` 的脚本永远不会看到这五个码——它们是执行预算，不是语法错误。

---

## 6. 错误模型

### 6.1 四段式诊断（MUST）

任何面向用户的错误必须包含五项：

1. 位置：`第 3 行 列 5`
2. 人话原因：`为什么：...`
3. 怎么修：`修复：...`
4. 稳定错误码：`E1009`
5. 文档锚点：`docs/errors.md#E1009`

`tools/error_audit.py` 用 20 条真实探针检查这五项，缺一项审计失败。

语法错误的实际样式（5.17.2）：

```
impor: 语法错误: 第2行 列9: 类 B 的继承写法不对：Impor 只支持 `class B(A)`，不支持 `class B : A` [E2008]
  1 │ }
  2 │ class B : A {
    │         ^^^^^
  为什么： 冒号在 class 之后只是块引导符，A 会被当成类体里的表达式，父类静默丢失
  修复： 改成 class B(A) { ... }
  文档： docs/errors.md#E2008
```

### 6.2 运行错误 E1xxx

| 码 | 异常 | 含义 |
|---|---|---|
| E1001 | ZeroDivisionError | 除数为 0 |
| E1002 | TypeError | 类型不匹配 |
| E1003 | IndexError | 下标越界 |
| E1004 | KeyError | 键不存在 |
| E1005 | ValueError | 值不合法 |
| E1006 | AttributeError | 属性/方法不存在 |
| E1007 | AssertionError | 断言失败 |
| E1008 | NameError | 名字未定义 |
| E1009 | ConstError | 修改 const |
| E1010 | ImportError | 导入失败 |
| E1011 | RecursionError | 递归过深（`RecursionDeep` 同码） |
| E1012 | OverflowError | 整数溢出 |
| E1013 | MemoryError | 内存不足 |
| E1014 | ContractError | 接口契约不满足 |
| E1015 | ModuleNotFound | 模块文件不存在 |
| E1099 | RuntimeError | 未分类 |

注：`RecursionError` 与 `RecursionDeep` 共用 E1011，是 `ERROR_CODES` 里唯一允许的**别名对**，已在 `diagnostics.ERROR_CODE_ALIASES` 显式登记（§8.8）；解释器抛 `RecursionDeep`、C 侧报 `RecursionError`，四端给同一个码。调用栈末尾统一补栈底帧 `  <main>`。

### 6.3 语法/编译错误 E2xxx

| 码 | 含义 | 典型 |
|---|---|---|
| E2001 | 未实现的关键字 | `async def f()`、`await g()`、非块 `defer` |
| E2002 | 记号错误 | 漏逗号、关键字当标识符、`unless`/`func` |
| E2003 | 表达式缺失 | `var x =` 后换行 |
| E2004 | 括号/引号/块未闭合 | 少 `}`；`//` 吞掉 `)` |
| E2005 | 缩进不一致 | 空格与 Tab 混用 |
| E2006 | 赋值左侧不可写 | `1 = x` |
| E2007 | 默认参数/变参不支持 | `def f(x = 1)` |
| E2008 | 类/继承语法不对 | `class B : A { }` |
| E2099 | 其他语法错误 | 未分类解析失败 |

**MUST**：E2xxx 一律在运行前产生，不会"跑一半再报语法错"；退出码 2。

### 6.4 退出码

| 码 | 含义 |
|---|---|
| 0 | 正常 |
| 1 | 运行错误（未捕获异常、断言失败） |
| 2 | 语法/词法错误（E2xxx） |
| 3 | 用法错误 / 构建失败 / 后端拒绝 |
| n | `exit(n)` 显式指定 |

### 6.5 诊断文案的写作要求（给实现者）

- 主文案只说"哪里、什么"，不复述源码；
- `为什么` 必须给出**机制**（"冒号只是块引导符"），不是"你写错了"；
- `修复` 必须给出**可直接替换的代码**，不是方向；
- 错误码与锚点必须真实存在（`impor explain E2008` 能查到）；
- 不要推荐不存在的东西（§8.9 就是反面教材：文案推荐了 `num()`）。

---

## 7. 工具链与后端

### 7.1 命令行

| 命令 | 用途 |
|---|---|
| `impor run FILE [args]` | 运行（语义真源） |
| `impor run-dbg FILE` | 交互式调试（单步/断点/调用栈） |
| `impor repl` | 交互式解释器 |
| `impor check FILE` | 只做语法检查 |
| `impor build FILE [-o OUT]` | 编译为 exe（C 后端；默认数值快路径） |
| `impor build --lib` | 编译为 dll + 头文件（稳定 ABI） |
| `impor compile FILE` | 编译为 Python（开发兼容，不定义语义） |
| `impor ir FILE [--run] [-o OUT]` | 三地址 IR / IR 参考求值 |
| `impor check-int FILE` | 常量字面量是否可按 int64 交付 |
| `impor check-types [PATH]` | 类型门禁（`--strict-types` 升错） |
| `impor lint FILE` / `--style` / `--fix` | 静态检查/风格/自动修 |
| `impor fmt FILE` / `check-fmt` | 格式化与格式门禁 |
| `impor doc FILE` | 由 `##` 注释生成 API 文档 |
| `impor syntax print` | 语法查询（意思/格式/例子/说明） |
| `impor explain E2008` | 错误码解释 |
| `impor list-modules` / `reload` / `check-imports` | 模块相关 |
| `impor pkg ...` | 包管理（本地/git/私有源，锁文件复现） |
| `impor lsp` | LSP 服务器（stdio） |
| `impor mem` | 内存概览 / 运行并显示内存变化 |
| `impor version` | 版本（唯一真源） |

**注（文档缺口）**：`build` 与 `check-int` 是核心命令，却**没有出现在 `impor --help` 的用法列表里**；`--help` 只列到 `compile`。新用户会以为没有编译命令。

### 7.2 多后端矩阵

| 执行面 | 命令 | 语义地位 | 支持面 |
|---|---|---|---|
| 树遍历解释器 | `impor run` | **语义真源** | 全部语言特性 |
| Python 转译 | `impor compile` | 开发兼容，不定义语义 | 大部分 |
| 通用值模型 C 后端 | `impor build --no-fast` | 翻成 C（`Val` 联合体） | 大部分，动态派发 |
| 数值快路径 | `impor build`（默认） | 翻成 C，标量特化 | 更快，类型推断受限 |
| IR→C | `impor ir FILE --build OUT` | 走三地址 IR | 同上 |
| native64 | `n64c` | 直出 PE/ELF，零工具链 | **仅标量过程式核心**；list/dict/class/try 编译期拒绝 |
| 自举编译器 | `imporc` | 用 Impor 写的编译器（2831 行，零 import） | 子集，产出 exe 实测正确 |

**MUST**：任何后端不得改变已定义语义；不支持的特性必须**编译期干净拒绝**（BackendError），不得静默产生不同结果。

### 7.3 一致性契约

`conformance/cases/` 现有 **101** 个用例，要求三端（解释器 / C 后端 / imporc）stdout **逐字节相同**。

覆盖情况必须说清，否则 101 这个数字会骗人：

- **具名语义用例 24 个**：`01_arith_int`、`02_float`、`03_str_concat`、`04_len_ascii`、`05_unicode`、`06_bool_cmp`、`07_str_repeat`、`08_for_range`、`09_while`、`10_if_else`、`11_func`、`12_recursion`、`13_array`、`14_array_set`、`15_nested_call`、`16_str_cmp`、`17_div_mod`、`18_type`、`19_print_multi`、`20_mixed`、`21_struct`、`22_enum`、`23_switch_match`、`100_eval_order`；
- **其余 77 个是 `NN_ext`**，主题不体现在文件名上；
- **没有**类/继承、接口契约、异常、闭包、`defer`、`match` 模式的具名用例——这正是"静默丢父类"能活下来的原因：门禁没覆盖继承语法。

**建议（非规范）**：每条偏差各写一个用例，编号 110 起：`110_class_inherit`、`111_int64_edge`、`112_float_divzero`、`113_mod_sign`、`114_msg_field`。

### 7.4 性能基线与噪声

| 项 | 数值 | 说明 |
|---|---|---|
| 解释器启动 | 亚秒级 | `docs/Impor启动优化报告2` |
| 单次 exe 运行 | 约 59ms | 用 `cmd /c "for /L ..."` 循环测 |
| 首次运行新 exe | 约 4s | Defender 扫描，**不是语言慢** |
| `impor build` 单例 | 约 10s | gcc -O3 + LTO |
| 种子自举编译峰值 | 约 2.0GB | 故 `cc64.bat` 固定 `-O0` |

`run_tests.py` 自带 14 次重试，专为杀软锁 exe 设计；`run_conformance.py` 的 240s 总超时跑不完 101 例，需分批。

---

## 8. 已知偏差（本轮实测）

本节最有价值。每条给**最小复现**与**规范要求**，可直接转成 issue 或 conformance 用例。

### 8.1 类继承静默失效 —— 已修（5.17.2）

- 复现：`class B : A { }` → 修复前静默通过，运行时 `o.w` 抛 E1006。
- 现状：报 E2008，文案指路 `class B(A)`，四段式完整。
- 规范要求：**MUST** 拒绝，不得静默改变语义。

### 8.2 大整数字面量在含浮点的文件里被误读 —— **已修 5.17.2-fix**

最小复现：

```impor
print(1e3)
print(9223372036854775807)
```

修复前输出 `1000.0` 与 **`-9223372036854775808`**；两行对调结果同样错，删掉 `1e3` 就正确。

- **根因（与初稿的猜测不同）**：不是词法、不是常量池、也不是 `_run_fast` 的 Python 转译。`impor run` 默认走**原生数值快路径** `impor/cfast.py`，而它的第 181 行写着"脚本里出现浮点字面量时，**整脚本走 double 数值域**"（`self.double = _has_float(root)`）。于是 `_num_c` 把一个整数常量直接发成 `((double)9223372036854775807)`：double 只能精确到 2^53，这个常量先被舍入成 `9223372036854775808.0`，再被 `(long long)` 回转——越界转换是未定义行为，x86 的 `cvttsd2si` 正好落到 `LLONG_MIN`。
- 同一根因还藏着第二处静默错误：修复前 `print(9223372036854775807 + 1)` 在含浮点的文件里返回 `-9223372036854775807`（double 相加后回绕），**而不是报 E1012**；现在恢复为 E1012。
- 修法：`cfast._validate_expr` 在 double 域下拒收 `|v| > 2^53` 的整数字面量（抛 `FastUnsupported`），该脚本回落到解释器执行，答案精确。宁可慢一次，也不给错答案。
- 验证：`impor run`（默认原生）、`impor run --no-native`、`impor run --big` 三条路径对 `print(1e3)` + 边界常量的输出已逐字节一致。
- 规范要求：字面量求值必须与文件内其他字面量**无关**（MUST）；后端支撑不了就必须拒绝，不得静默降精度。

### 8.3 `LLONG_MIN` 字面量无法书写 —— 未修

- 复现：`print(-9223372036854775808)` → `E1012 整数溢出（取负）`。
- 原因：一元负号先把 `9223372036854775808` 当字面量（已越界），再取负。
- 与文档冲突：`docs/整数语义.md` §3 写"`-9223372036854775808` 合法"。
- 规范要求：**MUST** 允许 `LLONG_MIN`（按"负号 + 字面量"整体判定）。

### 8.4 浮点除零抛 E1001 —— 与规范文档冲突

- 复现：`print(1 / 0.0)` → `E1001 ZeroDivisionError`。
- 与文档冲突：`正式语言规范.md` §1.3 写"浮点除法被零得到 ±Inf 或 NaN，**不抛异常**"。
- 规范要求（二选一并统一）：① 跟随 IEEE-754；② 跟随当前实现并改文档。
- 建议选 ②：Impor 的教学定位更适"除零即错误"，也省掉 `nan != nan` 的解释成本。

### 8.5 `%` 与 `div` 不配对 —— **误判，已核实并撤回**

初稿列了一张表，说 `-7 % 3` 得 `-1`、恒等式不成立。复验后**这个结论是错的**，原因是一元负号的优先级：

| 写法 | 实际解析 | 结果 |
|---|---|---|
| `-7 % 3` | `-(7 % 3)` | `-1` |
| `(0-7) % 3` | 真正的负被除数 | **`2`** ✅ |
| `7 % (0-3)` | 负除数 | `-2` ✅ |
| `(0-7) % (0-3)` | 双负 | `-1` ✅ |
| `(0-7) == div(0-7,2)*2 + (0-7)%2` | 恒等式 | **`True`** ✅ |

- 实测：`%` 本来就是 floor 取余、符号随除数，与 `div` 的向下取整配对，恒等式成立；`impor run` 与 `--no-native` 输出逐字节相同。
- `docs/语言规范.md` 早就写明了这一点，并且专门警告了 `-7 % 3` 这个陷阱（"要取负数取余请写成 `(0 - 7) % 3`"）。是初稿拿 `-7 % 3` 当证据，没做括号对照。
- 教训（写进 §10 第 9 条）：**测运算符先测括号版本**，否则测的是优先级不是运算符。
- 顺带确认的两处真差异，属于"文档已声明"而非缺陷：`%` 是 floor（Python 口径）、`/` 是浮点（Python 口径），`div` 向下取整（C 的 `/` 是截断）——一门语言里三套除法并存，但每一套都有明文。

### 8.6 `until` 报错码不对

- 复现：`until i >= 3 { }` → `E2099 关键字 'until' 已保留（v2.18 预留，语义将在后续版本实现）`。
- 问题：这是"未实现关键字"，应报 **E2001**；文案还说"将在后续版本实现"，对用户是空头承诺（已过 4 个版本）。
- 规范要求：未实现关键字统一 E2001，文案给替代写法（`while not cond`）。

### 8.7 `TypeError` 前缀重复 + EOF 行号

- 复现：`print("x" + 1)` → `TypeError: TypeError: 不能将字符串与数字相加`（异常名出现两次）。
- 另一处已修：`//` 吞掉右括号时曾报"第 9999 行 无法解析的记号"，现改报 E2004 并提示 `div(7,2)`。
- 规范要求：诊断头只出现一次类型名；不显示 EOF 哨兵行号。

### 8.8 过期的测试与文档（会让门禁说谎）—— 前三行**已清 5.17.2-fix**

| 对象 | 过期内容 | 实际 | 处置 |
|---|---|---|---|
| `tests/test_semantic_honesty.py` | 断言 `interface Foo` / `abstract class A` 必须 exit 2 | 二者 5.17 已实现 | 改为断言真实语义：`implements` 缺方法 exit 2、`new` 抽象类 exit 2、实现齐全 exit 0 |
| `tests/test_v42_diag.py::test_table` | `ERROR_CODES` 不许重复 | `RecursionError`/`RecursionDeep` 都是 E1011 | 确认为**别名对**，`diagnostics.ERROR_CODE_ALIASES` 显式登记；测试只许白名单内的重复 |
| `tests/test_v42_diag.py::test_*_stack` | 断言调用栈含 `b` 帧 | 只打印 `a` 帧 | 栈底补 `<main>`（四端一致）；内联时帧名是调用点所在函数（§4 of `docs/inline-rules.md`），断言 `b` 帧改用 `IMPOR_NO_INLINE=1` 对照 |
| `docs/语言规范.md` | 标 v4.0.0，`with`/`yield`/`interface` 状态全过时 | 5.17 均已落地 | 待重写 |
| `docs/写法规范.md` | 称 `&& \|\| !` 已删除 | 解析器仍接受（宽容别名） | 待重写 |
| `docs/正式语言规范.md` | 浮点除零不抛异常 | 实测抛 E1001 | 待重写 |

规范要求：**文档里的每条断言都要能用一条命令复验**；不能复验的删掉，别留着。

### 8.9 错误文案推荐了不存在的内建 `num()` —— **已修 5.17.2-fix**

- 现象：`print(num("42"))` → `E1008 变量 num 未定义`；`float("1")` 同样不存在（`E1008`）。
- 原有三处在教用户用它：`impor/diagnostics.py` 的 E1005 示例 `print(num("abc"))`、`docs/errors.md` 的 E1005 行、E1002 的"修复"文案"用 `str()` / `num()` / `int()` / `float()` 转换"。
- 正确名字是 `to_num`（返回 int 或 float）、`int`、`str`；`docs/语言规范.md` §9 与 `新手教程.md` 都这么写。
- 已改：三处文案统一为 `str()` / `int()` / `to_num()`；E1005 的示例换成**真会报错**的 `chr(0-1)`（`to_num("abc")` 其实返回 `0` 不报错，原来的示例既用了不存在的函数、又演示不了这个错误码）。
- 规范要求：文案只能推荐真实存在的内建，且示例必须能复现该错误码。

### 8.10 单行 if 的跨行 `else` 被静默绑定 —— **已修 5.17.2-fix**

- 复现：`if c print(1)` 换行写 `else print(2)` → 修复前 rc=0、只打印 `1`，`else` 被静默绑成 if-else。
- 成因：5.17.3 为了让"`}` 换行后写 `else`"合法，`_peek_continuation` 无差别跳过块尾的排版记号；单行块体后面也一并跳过，于是跨行 `else` 被吞。
- 修法：`_peek_continuation` 加 `same_line_only`，`if` 解析时按块体形态（quick / 大括号 / 缩进）传入；单行块体只认同一行的 `else`/`elif`。
- 附带：给孤儿 `else`/`elif` 一条能照着改的文案（原来只有"无法解析的记号"），错误码按 E2002。
- 三种跨行写法**继续合法**：`}` 换行接 `else`、缩进块的 `else`、`} else {` 同行。
- 规范要求（§3.3）：单行块体的作用域到本行行末为止。

### 8.11 调试模式下断点/单步在函数体内失效 —— **已修 5.17.2-fix**

- 复现：`def add(a, b)` 里第 3 行设断点，`breakpoints={3}`，跑完 `pauses` 为空。
- 成因：5.17.6 的"纯算术小函数编译成宿主 Python 函数"（`_fast_def`）在 `visit_Call` 里优先于 `_call_closure`，
  却**没有看 `debug_mode`**；宿主函数不推 `Frame`、也不经过 `_exec_stmt`，调试检查根本没机会跑。
- 修法：`debug_mode` 或 `stab`（稳定模式）开启时禁用宿主快函数，走树遍历——与 `visit_While` 里
  `plan_ok = not self.debug_mode and self.stab is None` 同一理由（快速路径会让断点与步数计量一起失效）。
- 影响：普通运行不变；`--stable` 的步数计量现在把函数体也算进去（此前少算）。

### 8.12 `type(null)` 三端三个答案 —— **已修 5.17.2-fix**

| 执行面 | 修复前 | 修复后 |
|---|---|---|
| `impor run`（原生快路径） | `null` | `none` |
| `impor run --no-native`（解释器） | `NoneType` | `none` |
| `impor build` 产物 | `null` | `none` |

- 成因：解释器 `typename()` 对 `None` 落到 `type(v).__name__`（Python 的 `NoneType`）；C 侧 `rt_type` 直接把 `V_NULL` 写成 `null`；两边都没按 §4.1 的 `none`。
- 顺带统一函数类型名：解释器说 `func`、C 说 `function`，而 `func` 是 v4.0.0 已删除的词（源码里写不出来），故统一为 `function`。
- 附带修正：`x have none` 此前在纯解释器里报"`have` 的类型名未知：none"，现补进白名单，`null`/`nil` 作为同义写法一并接受。

---

## 9. 合规性

一个实现"符合 Impor 5.17.2 规范"当且仅当：

1. 通过 §2–§3 全部语法，且拒绝"已删除""未实现"两类写法；
2. 满足 §4 的相等、真值性、打印格式；
3. 满足 §5 的求值语义，特别是 int64 溢出报 E1012、`div` floor、`/` 浮点；
4. 错误按 §6 的码表与四段式输出；
5. 后端可只实现子集，但**不支持必须在编译期干净拒绝**；
6. 通过 `conformance/run_conformance.py`（当前 101 例，逐字节一致）。

**不符合合规的典型**：静默改变语义（§8.1 修复前）、跨后端结果不同而不报错、把未实现关键字当标识符。

本文与实现冲突时：**先信本文，再把实现改成一致**；确认本文写错则走 RFC。唯一例外是 §8 标注"当前实现如此、待定"的条目——那些先按实现编程，等规范收敛。

---

## 10. 给实现者的清单

如果你要写第二个 Impor 实现（或让某个后端追上语义），按这个顺序做，别跳步：

1. **词法**：三档关键字表先落地（硬/软/未实现），已删除词必须报错。这一条做不对，后面全是静默接受。
2. **缩进 + 括号续行**：`INDENT`/`DEDENT` 与 `paren_depth` 抑制 `NEWLINE` 是最容易做错的两处。
3. **AST**：语句与表达式各一套节点；源码位置（行、列）必须逐节点保留——四段式诊断全靠它。
4. **求值**：先把 int64 闸门做对（加法/减法/乘法/取负四处检查），再做 `/`、`div`、`%` 三套语义。
5. **错误映射**：内建异常 → E1xxx 一张表；语法错误 → E2xxx 一张表；两者都不许临时造码。
6. **诊断渲染**：位置 / 为什么 / 修复 / 锚点，四项一次成型，不要"先能跑再补文案"——补不上的。
7. **一致性**：把 conformance 接进 CI，且**只以 stdout 逐字节相同为准**，不接受"大致一样"。
8. **回归**：任何修复都补一个 conformance 用例，编号递增，永不删除。
9. **测运算符先加括号**：`-7 % 3` 测的是优先级（解析成 `-(7 % 3)`），不是取模语义；写 `(0-7) % 3` 才是测运算符。初稿的 §8.5 就是栽在这里。
10. **"能跑"要分后端签**：一个特性在解释器上对、在 `impor run` 默认原生路径上错，是完全可能的（§8.2）。每条语义断言都写明它属于哪几个后端，别用一个后端的结果给整门语言背书。

---

## 11. 迁移指南：从别的语言过来会踩什么

这一章不是"入门教程"，是**差异清单**。每条都标注了实际后果，按"过来人最容易连踩三个坑"的顺序排。

### 11.1 从 Python 过来（8 个坑）

| # | 你的习惯 | Impor 的实际行为 | 怎么改 |
|---|---|---|---|
| 1 | `7 // 2` 得 3 | `//` 是**注释**，右括号被吃掉 → E2004 | `div(7, 2)` |
| 2 | `2 ** 10` | `**` 不存在 → E2002 | 连乘，或写函数 |
| 3 | `-7 % 3` 得 2 | **同样得 `2`**（一元负号比 `%` 紧，与 `(0-7) % 3` 等价） | 无需改写 |
| 4 | `f(x=1)` 默认参数 | 不支持 → E2007 | 函数体内赋默认值 |
| 5 | `f(*args)` / `**kw` | 不支持 → E2007 | 传 list/dict 显式解包 |
| 6 | `[x*2 for x in xs]` | 不支持 → E2002 | 显式 `for` 循环 + `arrappend` |
| 7 | `lambda x: x+1` | 不支持 → E2002 | 定义具名 `def` |
| 8 | `f"{x}"` 才插值 | `"{x}"` **就**插值（不需要前缀）；要字面花括号写 `\{` | 注意正则/JSON 字符串里的 `{` |

另外两条**相同点**可以放心用：`and/or` 同样返回操作数本身；真值性同样把 `0`、`""`、`none`、`[]`、`{}` 判假。

### 11.2 从 C 过来（6 个坑）

| # | 你的习惯 | Impor 的实际行为 | 怎么改 |
|---|---|---|---|
| 1 | `int` 溢出回绕 | 抛 E1012，**不回绕** | 先判断范围，或用 float |
| 2 | `a % b` 符号随被除数 | 符号规则不统一（§8.5） | 先 `abs`，再补符号 |
| 3 | `a & b`、`a << 2`、`~a` | **没有位运算符**（词法层不含 `& \| ^ ~`） | 用标准库/内建，或先转字符串处理 |
| 4 | `for (i=0; i<n; i++)` | 不支持三段式 → E2002 | `for i in range(0, n)` |
| 5 | `char*` 随手改 | str 不可变，`s[i] = 'x'` 非法 | 拼新串 |
| 6 | `printf("%d", x)` | `print(x)` 直接打，浮点带 `.0`，`none` 打 `None` | 用 `str()` 拼格式 |

### 11.3 从 JavaScript 过来（4 个坑）

| # | 你的习惯 | Impor 的实际行为 | 怎么改 |
|---|---|---|---|
| 1 | `a === b` | 只有 `==`，且跨类型不报错、返回 `false` | 用 `==`，必要时先判 `type` |
| 2 | `undefined` 与 `null` | 只有 `none`（`nil`/`null` 是字面量别名） | 统一用 `none` |
| 3 | 原型链/混入 | 单继承 + `interface` 契约 | `class 子(父)` + `implements` |
| 4 | `a && b` | 能跑，但写法规范要求 `and` | 统一 `and`/`or`/`not` |

### 11.4 三条"过来人共识"

1. **先读 §8 再读 §3**。语法错误至少报错，语义偏差是静默的——`class B : A` 和 int64 边界都属于后者。
2. **不要用 `//` 做整除，也不要用 `%` 处理负数**。这两条是 Impor 与所有主流语言差最大的地方。
3. **类型标注不是契约**。除非开 `--strict-types`，标注只是给优化器看的提示。

---

## 12. 并发与资源共享

Impor 提供**共享内存多线程**，配套同步原语。本章按 `正式语言规范.md` §1.7 的承诺整理，标注为「文档承诺」，未做并发实测。

### 12.1 原语

| 原语 | 形态 | 约束 |
|---|---|---|
| 线程 | `thread_spawn(fn)`、`join`、`alive`、`id` | 入口必须是**无参函数**；不支持线程取消、不支持 `select` |
| 互斥 | `mutex` | **不可重入**：同线程重复加锁属误用（UB-05） |
| 原子 | `atomic_new/load/store/add/sub/cas/exchange` | 呈现**顺序一致**语义；实现是锁，不是无锁 |
| 条件变量 | `cond_new/wait/wait_ms/notify/notify_all` | 等待必须与互斥配对使用 |
| 高层抽象 | `std.thread`、`std.pool`、`std.sync`、`std.channel`、`std.atomic` | 推荐优先用这些 |

### 12.2 happens-before

- 互斥的"解锁—加锁"、原子操作、条件变量的"等待—通知"构成同步关系；
- 线程 A 在解锁前的写入，对成功获取同一把锁的线程 B **可见**；
- 原子操作之间按其程序总序相互可见；
- 正确使用上述原语即可获得确定可见性，语言不暴露裸内存屏障。

### 12.3 数据竞争是 UB

- 两个以上线程在**无任何同步关系**下访问同一内存位置，且至少一个写，即数据竞争 → **UB-04**。
- 容器（list/dict）**不会自动加锁**；跨线程共享可变容器必须自己用 mutex/atomic 保护。
- 句柄是整数 id，**不同种类句柄不通用**；在无效句柄上操作是已定义错误（不是崩溃）。

### 12.4 一段可用的骨架

```impor
import std.thread
var m = mutex()
var total = 0
def worker() {
    // 临界区：只在这里碰 total
    // lock/unlock 成对；不要在里面做 I/O
}
```

（具体 lock/unlock 命名以 `std.thread` 实现为准；本章只约束**语义**，不复刻 API 拼写。）

---

## 13. 稳定 ABI 与交付

### 13.1 C ABI（`build --lib`，稳定面）

| 项 | 规则 |
|---|---|
| 导出范围 | 仅顶层 `export def`；类方法与局部函数不导出 |
| 符号名 | 统一加前缀 `impor_`（`export def add` → `impor_add`） |
| 头文件 | 随库生成，包裹 `extern "C" { }`，C/C++ 可直接包含 |
| 调用约定 | Windows 用 Microsoft x64 ABI，POSIX 用 System V AMD64 ABI |

类型映射：

| Impor | C |
|---|---|
| `int` | `long long` |
| `float` | `double` |
| `bool` | `int`（0/1） |
| `str`（入参） | `const char*`（UTF-8，NUL 结尾） |
| `void` | `void` |
| `size`/句柄/指针 | `size_t` / 整型句柄 / 指针类型 |

**所有权（最容易出事的一条）**：

- 入参 `const char*` 归调用方，库只在调用期间使用，不释放；
- **返回字符串由库新分配**，调用方必须用 `impor_free_str` 归还，**不得**用自己那边的 `free`（两侧堆可能不同）；
- 句柄型资源（文件、锁）必须用配套的创建/关闭函数成对管理。

### 13.2 不稳定面（不要依赖）

- native64 的内部符号 `__rt_*`、寄存器划分、对象头、段布局；
- 三地址 IR（`IR_VERSION`）与 NVM 字节码（`IBC_VERSION`）格式；
- AST 结构与编译器内部 API、list 的容量与扩容系数。

**MUST**：跨语言集成统一走 §13.1 的 C ABI，禁止直接链接 `__rt_*` 符号。

### 13.3 交付检查清单

```powershell
python Impor.py check-int 主脚本.impor      # 常量是否可按 int64 交付
python Impor.py check-types 主脚本.impor    # 名字/实参冲突（--strict-types 更严）
python conformance\run_conformance.py       # 三端逐字节一致
python Impor.py build 主脚本.impor -o 产物.exe
```

四步全过再发布。跳过 `check-int` 的后果：常量超界要等到 gcc 编完才报，或者更糟——静默回绕（§8.2）。

---

## 14. 教学顺序（14 课）

Impor 的定位偏教学，所以给一条经过验证的推进路线。每课都有**可执行的验收**，不靠"感觉学会了"。

| 课 | 目标 | 验收 |
|---|---|---|
| 1 | 打印与表达式 | `print(1 + 2)` 输出 `3` |
| 2 | 变量与常量 | `var`/`const` 各写一次；改 `const` 看到 E1009 |
| 3 | 条件 | 三档判定（`if/elif/else`）各命中一次 |
| 4 | 循环 | `while`、`for in range`、`for in list` 各写一次 |
| 5 | 字符串 | 插值、`len("中文")` = 2、`+` 与 `*` |
| 6 | 列表与字典 | 增删查、遍历字典拿键 |
| 7 | 函数 | 参数、返回值、递归（`fib(10)`） |
| 8 | 整数边界 | 亲手触发一次 E1012，理解 int64 |
| 9 | 错误处理 | `exception` + `raise` + `catch 类型 e` + `e.msg` |
| 10 | 类 | `class`/`new`/`self`/`__init__` |
| 11 | 继承与契约 | `class 子(父)`、`super()`、`interface`+`implements` |
| 12 | 模块 | `import std.algo`、`use std.text` |
| 13 | 编译 | `build` 出 exe，跟 `run` 对比输出 |
| 14 | 一致性 | 自己写一个 conformance 用例，跑三端 |

第 8 课和第 11 课是分水岭：前者让人真正理解"int64 只有一档"，后者让人理解"契约是检查期的"。

---

## 附录 A：关键字索引

| 关键字 | 出现在 | 一句话 |
|---|---|---|
| `var` | §3.2 | 声明局部变量 |
| `set` | §3.2 | 就近更新 |
| `const`/`static`/`readonly` | §3.2 | 只读常量 |
| `global`/`nonlocal` | §3.2 / §5.5 | 跨作用域赋值 |
| `if`/`elif`/`elseif`/`else` | §3.3 | 条件 |
| `while`/`for`/`in`/`repeat` | §3.4 | 循环 |
| `break`/`continue` | §3.4 | 循环控制 |
| `def`/`return` | §3.5 | 函数 |
| `class`/`new`/`super`/`sealed`/`abstract` | §3.6 | 类 |
| `interface`/`implements`/`override`/`public`/`private`/`protected` | §3.6 | 契约与可见性 |
| `exception`/`raise`/`try`/`catch`/`finally`/`from` | §3.7 | 异常 |
| `import`/`use`/`export`/`as` | §3.8 | 模块 |
| `assert`/`exit`/`cls` | §3.9 | 断言/退出/清屏 |
| `match`/`switch`/`case`/`default` | §3.9 | 模式分支 |
| `defer`/`with`/`yield` | §5.10 | 延迟/上下文/序列 |
| `enum`/`struct`/`record`/`namespace` | §3.9 | 复合声明 |
| `have` | §4.4 | 精确类型判定 |
| `true`/`false`/`none`/`nil`/`null` | §4.1 | 字面量 |
| `and`/`or`/`not` | §3.10 | 逻辑 |
| `final`/`async`/`await` | §2.5 | 未实现，出现即拒 |

## 附录 B：内建函数（145 个，分类）

- **数值**：`abs ceil clamp div floor max min round to_num`
- **容器**：`arrappend arrcount arrdup arrfill arrfind arrinsert arrpop arrremove arrrev arrsort len`
- **类型与转换**：`type str int to_str chr ord`
- **断言与退出**：`expect exit breakpoint`（`assert` 是关键字）
- **迭代**：`range enumerate zip`
- **系统**：`clock cpu_count exedir args sleep input`
- **并发**：`thread_spawn mutex atomic_add atomic_cas atomic_exchange atomic_load atomic_new atomic_store atomic_sub cond_new cond_notify cond_notify_all cond_wait cond_wait_ms`
- **其他**：文件、JSON、正则、内存、FFI、`distance` 等，见 `impor/builtin_manifest.py`

**不存在**：`pow`、`sqrt`、`float`、`dict`、`num`、`is_num`、`append`（作为独立函数）。写了得 E1008。

## 附录 C：标准库模块（`impor/std/`，以 `std.` 导入）

`algo atomic browser bytes cache channel cli collections color config csv diff encoding fs http httpd httpdbin image ipc json log mathx mem metrics ncollections netbin nfs nstr path pool process random regex semver socket sort stats store sync table template test text thread time ui units uuid`

例：`import std.algo`、`import std.channel as ch`、`use std.text`。

## 附录 D：复验脚本

```powershell
cd "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
$t="$env:TEMP\impor_spec"; mkdir $t -Force | Out-Null
python Impor.py run $t\s1.impor    # 相等/除法/取模/字符串/插值
python Impor.py run $t\c1.impor    # 类/继承/super
python Impor.py run $t\q2.impor    # div 与 % 四组符号
python Impor.py run $t\p1.impor    # §8.2 大整数误读
python Impor.py run $t\e2.impor    # 异常 .msg / 按类型捕获
```

## 附录 E：变更记录

| 版本 | 变更 |
|---|---|
| 5.17.2 | 新增 E2008（类/继承语法不对）；`//` 吞括号改报 E2004；关键字当标识符文案；语法错误的"为什么/修复"真正渲染；`cc64.bat` 纯 ASCII；`docs/versioning.md` 立版本真源 |
| 5.17.x | int64 单一口径收口；native64 覆盖标量核心；conformance 扩到 101 例 |
| 5.2 | 移除全部中文关键字，保留 `IMPOR_LEGACY_CN` 兼容层 |
| 4.0.0 | 物理删除 12 类历史写法；关键字 58 → 55 |
| 3.5 | 冻结语法糖；引入 `##` 文档注释 |

## 附录 F：错误码 → 最小触发

| 码 | 最小程序 | 现象 |
|---|---|---|
| E1001 | `print(1 / 0)` | 除零，四段式 + 调用栈 |
| E1002 | `print("a" + 1)` | 类型不匹配（当前会重复打印 `TypeError:`，§8.7） |
| E1003 | `var a = [1]; print(a[5])` | 下标越界 |
| E1004 | `var d = {"a":1}; print(d["b"])` | 键不存在 |
| E1005 | `print(chr(0-1))` | 值不合法（注意 `to_num("abc")` 返回 0，不报错） |
| E1006 | `var x = 1; print(x.nope)` | 属性/方法不存在（未赋值字段同理） |
| E1007 | `assert 1 == 2` | 断言失败 |
| E1008 | `print(nope)` / `print(num("1"))` | 名字未定义（`num` 就是这条） |
| E1009 | `const A = 1` 然后 `A = 2` | 改只读常量 |
| E1010 | `from std.nothing import x` | 名字导入失败 |
| E1011 | 无终止递归 | 超过 3200 层 |
| E1012 | `var x = 9223372036854775807; print(x + 1)` | 整数溢出，附 `--big` 提示 |
| E1014 | `interface S { def f() }` 后 `class A implements S { }` | 契约未满足 |
| E1015 | `import mathx`（漏 `std.` 前缀） | 模块文件不存在 |
| E1099 | `class A {}` 后写 `A()` | 不是可调用对象（缺 `new`） |
| E1020–E1024 | `--stable` 下 `while true` / `sleep` / 大分配 / 刷屏 | 五种预算闸门 |
| E2001 | `async def f() {}`、非块 `defer print("x")` | 未实现关键字 |
| E2002 | `var with = 1`、`x++`、`unless x {}` | 记号/已删除写法 |
| E2003 | `var x =` 后换行 | 表达式缺失 |
| E2004 | `print(7 // 2)`、少 `}` | 未闭合（含注释吞括号） |
| E2005 | 同块混用 Tab 与空格 | 缩进不一致 |
| E2006 | `1 = x` | 左侧不可写 |
| E2007 | `def f(x = 1) {}` | 默认参数不支持 |
| E2008 | `class B : A {}` | 继承必须用括号 |

## 附录 G：24 个具名 conformance 用例覆盖什么

| 用例 | 覆盖点 |
|---|---|
| `01_arith_int` | 整数四则与 int64 基本运算 |
| `02_float` | 浮点表示与运算 |
| `03_str_concat` | 字符串拼接 |
| `04_len_ascii` | ASCII 串长度口径 |
| `05_unicode` | Unicode 码点口径（中文长度） |
| `06_bool_cmp` | 布尔与比较 |
| `07_str_repeat` | 字符串重复 `*` |
| `08_for_range` | `for in range` 计数循环 |
| `09_while` | 条件循环 |
| `10_if_else` | 条件分支 |
| `11_func` | 函数定义与调用 |
| `12_recursion` | 递归 |
| `13_array` | list 构造与读取 |
| `14_array_set` | list 元素赋值 |
| `15_nested_call` | 嵌套调用求值顺序 |
| `16_str_cmp` | 字符串比较 |
| `17_div_mod` | 整除与取模（仅正数，故漏掉 §8.5） |
| `18_type` | `type()` 与类型名 |
| `19_print_multi` | 多参 `print` 分隔 |
| `20_mixed` | 混合类型表达式 |
| `21_struct` | struct 声明与使用 |
| `22_enum` | enum 声明与取值 |
| `23_switch_match` | `match`/`case`/`default` |
| `100_eval_order` | 求值顺序 |

**空白区**（没有具名用例的）：类与继承、接口契约、异常、闭包、`defer`、`with`、`yield`、并发、模块导入。这八块目前只有 `NN_ext` 泛化用例或完全没有——下一轮补用例就从这里开始。

## 附录 H：本文的自我约束

- 所有标「实测」的结论，探针都在 `%TEMP%\impor_spec\`，可用附录 D 的命令复跑；
- 所有标「文档承诺」的结论（并发、ABI），来源是 `正式语言规范.md`，本文不改写其含义，只做索引；
- 与实现冲突且未列入 §8 的行为，视为**本文漏写**，应补进 §8 而不是改结论去迁就实现。

---
**本文的用法**：写代码前查 §3–§5；报错查 §6；怀疑"是语言的问题"时查 §8；要做新实现看 §10；带人入门看 §14。
凡本文未覆盖且 §8 未列出的行为，一律视为**未定义**——先补规范，再写代码。