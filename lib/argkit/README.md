# argkit 1.0.0

命令行参数解析，0 依赖。断言：`argkit_test.impor`，8 条全绿。

```impor
import argkit as ak
var args = ["--port", "8848", "--dir=examples/app", "extra.impor"]
ak.has_flag(args, "dir")              // true
ak.value_of(args, "port", "0")        // 8848
ak.value_of(args, "host", "0.0.0.0")  // 0.0.0.0（默认值）
ak.positionals(args)                  // ["extra.impor"]
```

## API

| 函数 | 说明 |
| --- | --- |
| `has_flag(args, name)` | 支持 `--name` 和 `--name=v` 两种写法 |
| `value_of(args, name, fallback)` | 先找 `--name v`，再找 `--name=v`，都没有返回 fallback |
| `positionals(args)` | 收集不带 `--` 的参数；带 `--` 且无 `=` 时会跳过它的值 |
| `starts_with(s, head)` | 前缀判断 |

## 坑

- 文件内不写行注释。
- 往 list 里塞元素用 `out.append(x)`；`out = out + [x]` 是 O(n²)（`docs/写法-长循环累积容器-20261218.md` 有实测：100 万次 0.11 s vs 13.94 s）。
