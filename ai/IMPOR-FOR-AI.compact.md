# Impor 写作手册 · 精简版

> 与 IMPOR-FOR-AI.md 同源：由 ai/build_spec.ps1 从 ai/spec/ 拼接生成，不要手改。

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

## 4. 内建函数白名单

下面 62 个是**在原生实现里实测可用**的。名字写错不会自动纠正，直接 E1008「不存在」。

**数值**：`abs div min max round floor ceil clamp sign sum_arr max_arr min_arr`
**转换**：`type str to_str int to_num chr ord`
**容器**：`len list arrappend arrpop arrfind arrsort arrcount arrrev arrinsert arrremove arrdup`
**字符串**：`strsplit strjoin strreplace strfind strcount strstart strend strlines trim upper lower strpad strcut`
**迭代**：`range enumerate zip map filter any all`
**文件**：`fileread filewrite filelines fileexists`
**其他**：`print sleep now clock randi seed hash json_encode json_decode`

**原生未实现**（名字存在但一调用就报「尚未在原生解释器中实现」）：
`exit` `args` `input` `expect` `system` `filelist` `filemkdir` `filesize`

**根本不存在**（E1008）：
`pow` `sqrt` `float` `dict` `num` `is_num` `append` `open`

`list` 的三种用法（2026-12-14 两后端已对齐）：`list()` 空表、`list(n)` 得到 n 个 0、`list(a, b, c)` 依次装入；要复制一份现有列表用 `arrdup(xs)`。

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
