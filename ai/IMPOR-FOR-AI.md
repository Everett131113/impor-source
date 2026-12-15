# Impor 写作手册（给 AI 模型用）

> 版本：Impor 5.17 · 最后核对：2026-12-14
> 适用对象：把本文件放进上下文的模型 / 规则文件（Cursor、Claude、GPT、豆包等）
> 每条断言都用 `tools/impor_eval.exe` 与 `impor_native.exe run` 实测过；未实测的会明确标注「未验证」

---

## 0. 怎么用

1. 把本文件整篇塞进上下文，当作硬约束，不是参考读物。
2. 让模型**只输出一个 `.impor` 文件的内容**，不要解释、不要 Markdown 代码围栏以外的文字。
3. 落地后立刻验证：

```powershell
.\impor_native.exe run 你的脚本.impor
```

4. 要交付给别人，编译成单 exe：

```powershell
.\impor_native.exe build 你的脚本.impor -o 工具.exe
```

---

## 1. 一句话定位

**Impor 是「Python 的缩进写法 + C 的 int64 数值口径 + 必须带括号的调用」拼起来的动态脚本语言。** 写法像 Python，但下面十条不一样，写错就报错。

---

## 2. 十条铁律（违反必错）

| # | 规则 | 错 | 对 |
|---|---|---|---|
| 1 | `//` 是**注释**，不是整除 | `div(7 // 2)` → 整个右括号被注释掉 | `div(7, 2)` |
| 2 | 调用**必须**带括号 | `print "x"` | `print("x")` |
| 3 | 整除只有一个函数，`/` 永远浮点 | `7 // 2`、`int(7/2)` | `div(7, 2)` |
| 4 | 没有 `**`、`++`、`--`、`:=`、`<>`、`..` | `x++`、`2 ** 10` | `x += 1`、连乘 |
| 5 | 没有推导式、lambda、默认参数、`*args`、关键字实参 | `[x*2 for x in xs]`、`def f(x=1)` | 显式 `for` + `arrappend`；函数体内赋默认值 |
| 6 | 字符串**默认插值**，花括号是活的 | `"共 {n} 项"` 想输出字面花括号 | 见 §5 花括号专条 |
| 7 | 实例化必须 `new`，构造器固定 `__init__(self, ...)` | `Dog("旺财")` | `new Dog("旺财")` |
| 8 | 继承写**括号**，不是冒号 | `class Dog : Animal {}` | `class Dog(Animal) {}` |
| 9 | 字符串和数字**不隐式转换** | `1 + "x"` → E1002 | `str(1) + "x"` |
| 10 | 空值只有一个：`none`（`null`/`nil` 可写，等价） | `undefined`、`NULL` | `none` |

---

## 3. 语法骨架（照抄改）

```impor
// 注释用 // 或 #；## 是文档注释

var a = 1          // 声明
set a = 2          // 赋值（也可直接 a = 3）
const LIMIT = 10   // 常量

if a > 0 {
    print("正")
} elif a == 0 {
    print("零")
} else {
    print("负")
}

while a < 3 {
    a += 1
}

for i in range(0, 5) {      // 0 1 2 3 4，右开
    print(i)
}

for x in [10, 20] { print(x) }
for ch in "ab" { print(ch) }
for k in {"a": 1} { print(k) }   // 遍历的是键

def add(x, y) -> int {
    return x + y
}

class Animal {
    def __init__(self, name) {
        self.name = name
    }
    def speak(self) -> str {
        return self.name + " 叫"
    }
}

class Dog(Animal) {
    def speak(self) -> str {
        return super.speak() + "：汪"    // super 后面不带括号！
    }
}

var d = new Dog("旺财")

exception 业务错误

try {
    raise 业务错误("出事了")
} catch 业务错误 e {
    print(e.msg)          // 消息字段是 .msg，不是 .message
} finally {
    print("收尾")
}
```

缩进块和 `{}` 块都行，**同一文件别混用**。单行块也合法：`if x > 0 print("正")`。

---

## 4. 内建函数清单（2026-12-15 按 `imporc.exe build` 产物逐个实测）

下面这些是**实测可用**的。名字写错不会自动纠正，直接 E1099「C 后端不认识这个内建函数」。

**数值**：`abs div min max round floor ceil clamp sign sum_arr max_arr min_arr pow sqrt`
**转换**：`type str to_str int to_num chr ord`
**容器**：`len list arrappend arrpop arrfind arrsort arrcount arrrev arrinsert arrremove arrdup`
**字符串**：`strsplit strjoin strreplace strfind strcount strstart strend strlines trim upper lower strpad strcut`
**迭代**：`range enumerate map filter any all`
**文件**：`fileread filewrite filelines fileexists filemkdir filelist filesize open`
**进程 / 环境**：`args getenv system exit input`
**其他**：`print sleep now clock randi seed hash json_encode json_decode expect`

### 4.1 旧版手册的错误已更正（重要）

2026-12-15 之前的版本把下面 9 个标成「原生未实现，一调用就报错」。**这个说法是错的**，
实测全部可用。如果你的记忆里有「原生没有 args」，忘掉它：

| 名字 | 实测行为（2026-12-15） |
|---|---|
| `args()` | 用户参数列表，**不含程序名**。`tool.exe a "b c"` → `['a', 'b c']`；把文件拖到 exe 图标上 → `['C:/路径/文件.csv']` |
| `getenv(name)` | 环境变量字符串，如 `getenv("TEMP")` |
| `system(cmd)` | 执行命令，返回值可用 |
| `exit(code)` | 立即退出，退出码真实生效（`exit(7)` → `%ERRORLEVEL%` 为 7） |
| `input(prompt)` | 打印提示后读一行 |
| `expect(实际, 期望)` | **参数顺序是（实际, 期望）**，两个相等才通过；不等抛 `AssertionError`。写成 `expect(条件, "消息")` 会误报 |
| `filemkdir(path)` | 建目录 |
| `filelist(dir)` | 列目录，返回数组 |
| `filesize(path)` | 字节数 |

### 4.2 确实不存在的

`float` `dict` `num` `is_num` `append` `zip`

这六个调用即 E1099。要转浮点用 `to_num`，要追加用 `arrappend`，要判数字自己写：

```impor
def is_num(s) {
    var t = trim(s)
    if len(t) == 0 { return 0 }
    var ok = "0123456789-+."
    for c in t {
        if strfind(ok, c) < 0 { return 0 }
    }
    return 1
}
```

### 4.3 写命令行工具的正确姿势

参数不要写死成常量。`args()` 能用，实测三种入口都通：

```impor
var a = args()
if len(a) >= 1 { set 输入 = a[0] }
if len(a) >= 2 { set 输出 = a[1] }
```

- `imporc.exe build 脚本.impor -o 工具.exe` → `工具.exe 数据.csv` 拿到 `['数据.csv']`
- `impor_native.exe run 脚本.impor -- x y` → 拿到 `['x','y']`（注意那个 `--`）
- 把 csv 拖到 exe 图标上 → 拿到文件路径

**别静默降级**：用户指定的文件不存在就报错退出，不要偷偷换成演示数据或默认值。

`list` 的三种用法（2026-12-14 两后端已对齐）：`list()` 空表、`list(n)` 得到 n 个 0、`list(a, b, c)` 依次装入；要复制一份现有列表用 `arrdup(xs)`。

> 需要「退出码」直接用 `exit(code)`，实测生效（上面 §4.1）。需要命令行参数用 `args()`，
> **不要**把参数写成脚本顶部的常量——那是 2026-12-15 之前的错误说法，已更正。

---

## 4.5 JSON（两后端口径一致，2026-12-14 起）

JSON 是两个**内建函数**，不用 import、不用第三方库：

| 调用 | 作用 | 例子 |
|---|---|---|
| `json_decode(text)` | 文本 → 值 | `json_decode("{\"a\": 1}")` → `{'a': 1}` |
| `json_encode(value)` | 值 → **紧凑**文本 | `json_encode({"a": 1})` → `{"a":1}` |

口径（C 后端与解释器逐字节一致）：

- `json_encode` 不插空格、不加换行：`{"b":1,"a":2}`、`[1,"x",true,null]`；对象键保持书写顺序。
- 布尔写 `true` / `false`，空值写 `null`（不是 `True` / `None`）。
- `json_decode` 反过来：`true` → `True`、`null` → `none`、`12` → int、`2.5` → float、`"s"` → 字符串；嵌套任意层。
- 字符串里的 `"`、`\`、换行会转义；中文原样保留。
- **转义符是反斜杠 `\`**：`\"` `\'` `\\` `\n` `\r` `\t` `\{` `\}`。
  **写成 `""` 不是转义**——两个引号在词法阶段一起被吞掉，输出少两个字符，
  而且**不报错**。写 HTML 属性（`class=""ok""`）时最容易踩，结果是
  `class=`，页面结构看着还在，样式和 charset 全丢。
  要么用 `\"`，要么改用单引号属性（`class='ok'`，HTML 合法且更省事）。
- 解析失败**抛异常**（可以 `try` 接住），不会静默返回 none。

**别手写 JSON 文本**：`"{"a": 1}"` 里的 `{` 会被当插值求值，报「未定义的名称 a」；确要手写就 `\{`。构造数据一律用字典字面量再 `json_encode`：

```impor
var user = {"name": "张三", "tags": ["a", "b"], "ok": true}
var text = json_encode(user)
print(text)                 // {"name":"张三","tags":["a","b"],"ok":true}

var back = json_decode(text)
print(back["name"])         // 张三
print(len(back["tags"]))    // 2
```

从文件读 JSON：`var d = json_decode(fileread(path))`。写文件：`filewrite(path, json_encode(d))`。

`print` 的容器格式和 `json_encode` **不一样**：`print({"k": 1})` 输出 `{'k': 1}`（单引号、带空格），`json_encode({"k": 1})` 输出 `{"k":1}`。写死输出比对时别混用。

---

## 5. 会咬人的六个细节

**① 路径**：没有 `r"..."` 原始字符串。Windows 路径用正斜杠最省事：

```impor
var f = "C:/Users/me/data.txt"     // 推荐
var g = "C:\\Users\\me\\data.txt"  // 也行，必须双写
```

**② 科学计数法字面量不支持**：`1e3` 会被拆成 `1` 和名字 `e3` → NameError。写 `1000.0`。

**③ 花括号**：字符串默认插值，`{` 是活的。要**输出**字面花括号，两条路：

```impor
print("a\{b}")                         // 输出 a{b}（2026-12-14 实测：两后端都认，native 会警告 unknown escape 但没问题）
print(chr(123) + "k" + chr(125))       // 输出 {k}（最保险，任何后端都一样）
```

写 JSON 文本时注意：`"{"k": 1}"` 会被当成插值去求值 `k`，报「未定义的名称 k / g_k 未声明」——直接用 `\{`，或 `chr(123)`。
**根本用不着手写 JSON**：字典字面量 + `json_encode` 就行（`{` 在这里是语法，不是字符串）。

**④ `super()` 不带括号**：`super.speak()` 可以，`super().speak()` 报「super 不可调用」。

**⑤ 三元表达式别直接塞进 `print` 的参数**：

```impor
var label = "odd"
if x % 2 == 0 { label = "even" }   // 这样最稳
print(label)
```

**⑥ 几个「文档写了但原生没实现」的东西，别用**：`repeat N {}`、`x have 类名`、`r"..."`、`1e3`。（`json_decode` 两后端从 2026-12-14 起都能用，已从这份黑名单移出。）

---

## 5.5 跨后端一致性（2026-12-14 起已统一）

同一个脚本，`tools/impor_eval.exe`（解释器）和 `impor_native.exe run`（C 后端）现在结果一致。下面六条曾是对齐的缺口，**已在实现里修掉，可以放心直接写**：

| 写法 | 现在的统一语义 |
|---|---|
| `for ch in "abc"` | 逐个字符遍历；`len` / 下标同样可用 |
| `arrsort(xs)` | **原地**排序，返回 `none`；返回值别接着用 |
| `arrdup(xs)` | 返回独立的新列表，改副本不影响原表 |
| 子类构造器里 `super.__init__(...)` | 两个后端都能用；不带括号的 `super()` 仍然不行 |
| `round(x)` | 四舍五入，正好 `.5` 一律进位：`round(2.5)` = 3、`round(-2.5)` = -2 |
| `list()` | 空表；`list(a, b, c)` 依次装入（C 后端此前完全没有这个名字，直接 E1099） |

要排序后的新列表，先复制再原地排：

```impor
var asc = arrdup(scores)
arrsort(asc)
print(asc)
```

反序用 `arrsort(xs, true)` 的形式同样原地生效。降序也可以复制后自己反着读：`for i in range(len(asc) - 1, -1, -1)`。

验证方式（两套都得 100%）：`impor_native.exe test` 应 144/144；`ai/eval/run.ps1` 两个后端当前 30/30。

---

## 6. 打印格式（写 golden 时必须一致）

| 值 | 输出 |
|---|---|
| `print(1, 1.0, true, false, none)` | `1 1.0 True False None` |
| `print([1, "a", true])` | `[1, 'a', True]` |
| `print({"k": 1})` | `{'k': 1}` |
| `print("abc")` | `abc`（顶层字符串不带引号） |
| `print(a, b)` | 空格分隔 + 换行 |
| 浮点 `7 / 2` | `3.5`；`10.0 / 4` → `2.5` |

- 布尔打印成 `True` / `False`，空值打印成 `None`（不是 `none`）。
- 容器内的字符串**带单引号**，顶层不带。
- **已知缺陷**：`impor_eval.exe`（纯解释器）把整数值浮点打成 `1e+001` 这种科学计数法；`impor_native.exe run`（C 后端）打成 `10.0`，符合规范。**验收请用 C 后端**。

---

## 7. 值与真值

- 类型只有：`int`（int64）`float` `bool` `str` `none` `list` `dict` `obj` `function`
- 真值：`0` `0.0` `""` `none` `[]` `{}` 为假，其余为真
- `and` / `or` **返回操作数本身**：`1 and 2` → `2`，`0 or "x"` → `"x"`
- `==` 永不抛错，跨类型返回 `false`：`1 == true` 是 `true`，`"1" == 1` 是 `false`
- 整数溢出抛 E1012，不回绕
- 递归上限 3200 层
- 字典遍历顺序 = **插入顺序**
- `arrsort` 原地排序，返回 `none`

---

## 8. 参考实现

同目录 `examples/` 下九个文件，每个都跑通过两条后端：

| 文件 | 覆盖 |
|---|---|
| `01_basics.impor` | 打印、插值、`type` |
| `02_numbers.impor` | `div`、取模、浮点除、取整、比较 |
| `03_list.impor` | 排序、追加、切片、`sum_arr` |
| `04_dict.impor` | 字典遍历、按值求和 |
| `05_loop.impor` | `for` / `while` / `break` / `continue` |
| `06_func.impor` | 递归、布尔返回 |
| `07_class.impor` | 类、继承、`super.method()` |
| `08_exception.impor` | 自定义异常、`catch 类型 e`、`.msg` |
| `09_file.impor` | 文件读写、词频统计 |

---

## 9. 输出前自检（八条，逐条过）

1. 所有 `//` 都不是在算整除？
2. 每个函数调用都有括号？
3. 没有 `**`、`++`、推导式、lambda、默认参数？
4. 整除处写的是 `div(a, b)` 而不是 `/`？
5. 字符串里有 `{` 吗？有的话要么是**想插值**，要么换成 `chr(123)`。
6. 路径用的是 `/` 或 `\\`？
7. 有 `super()` 带括号吗？改成 `super.method()`。
8. 每个 `if` / `for` / `while` / `def` 都有块（`{}` 或 `:` + 缩进）？

---

## 10. 已知未覆盖（不要写进代码）

`async` / `await` / `final` 出现即报错（E2001）。位运算 `& | ^ ~ <<` 不存在。列表推导、生成器表达式、解包赋值、装饰器、`try/except` 都没有——异常用 `try/catch/finally`。包管理器不存在，标准库靠 `import std.xxx`，49 个模块见 `docs/spec-5.17.md` 附录 C。
