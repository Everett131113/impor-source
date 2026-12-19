# templates —— 工程骨架

三套能直接编译的起点，复制走改就行（当前还没有 `impor new` 子命令，复制是最快的路）：

| 目录 | 用途 | 一行命令 |
| --- | --- | --- |
| `crud/` | 数据后台：建表、写入、查询、金额格式化 | `imporc build templates/crud/main.impor -o dist/app.exe` |
| `worker/` | 常驻任务：心跳、计数、干净退出 | `imporc build templates/worker/main.impor -o dist/worker.exe` |
| `cli/` | 命令行工具：args 解析 + usage | `imporc build templates/cli/main.impor -o dist/cli.exe` |

约定与坑：

- 钱一律整数「分」，用 `std.decimal` 的 `fmt/fmt_cny` 打印（别用 float）。
- 用 `std.db` 前，先把 `winsqlite3.dll` 登记进 `.impor/ffi_allow.json` 再重编。
- 块内 `var` 之后别在更深的 `if` 里 `set` 同一个变量（见 `docs/已知缺陷-嵌套赋值-20261217.md`）。
- 库文件放 `data/`，产物放 `dist/`，日志放 `log/`——别把运行期文件混进源码目录。