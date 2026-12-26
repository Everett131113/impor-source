# filekit 1.0.0

路径处理小工具，0 依赖。断言：`filekit_test.impor`，19 条全绿。

```impor
import filekit as fk
fk.ext("a/b/app.js")        // .js
fk.base("C:\\x\\a.impor")   // a.impor
fk.dir("a/b/c.js")          // a/b
fk.stem("a/c.min.js")       // c.min
fk.join("a/b", "/c.js")     // a/b/c.js
fk.normalize("a\\b//c")     // a/b/c
fk.is_abs("C:/tmp/x")       // true
```

## API

`normalize` / `base` / `dir` / `ext` / `stem` / `is_abs` / `join` / `ends_with` / `substr_from` / `substr_to` / `last_index`

- 分隔符统一按 `/` 处理，Windows 的 `\` 先由 `normalize` 转成 `/`。
- `ext(".gitignore")` 返回空串（隐藏文件不算扩展名）；`ext("x.tar.gz")` 返回 `.gz`。
- `is_abs` 认 `/` 开头和 `C:` 形式。

## 坑

- 文件内不写行注释（见 webkit README 第 1 条）。
- 切片 `s[a:b]` 可用，本包已全部改用它，不再逐字符拼。
