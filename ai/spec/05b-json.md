<!--compact-->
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