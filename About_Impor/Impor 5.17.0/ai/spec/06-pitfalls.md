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
