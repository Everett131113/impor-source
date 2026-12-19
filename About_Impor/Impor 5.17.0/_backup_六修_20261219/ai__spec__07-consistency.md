<!--compact-->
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