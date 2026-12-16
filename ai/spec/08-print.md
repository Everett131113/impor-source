<!--compact:start-->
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
<!--compact:end-->
- **已知缺陷**：`impor_eval.exe`（纯解释器）把整数值浮点打成 `1e+001` 这种科学计数法；`impor_native.exe run`（C 后端）打成 `10.0`，符合规范。**验收请用 C 后端**。

---