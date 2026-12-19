# Impor 数据小站（impor_studio.exe）

一个 exe 里跑完「数据库 + 聚合 + 网页」，双击就能用。

- 数据：SQLite，走 Windows 自带的 `winsqlite3.dll`，不需要装数据库、不带第三方 dll
- 网页：Impor 自己写的 HTTP（`std.socket` 绑定 + 手写协议），不需要 IIS / Node / 任何 Web 框架
- 首次启动自动建库并写入 300 行示例销售数据，之后启动直接读旧库

## 用法

```
impor_studio.exe            默认 8770 端口，浏览器打开 http://127.0.0.1:8770/
impor_studio.exe 9000       换端口
```

页面：

| 路径 | 内容 |
|---|---|
| `/` | 按大区聚合（行数 / 件数 / 金额） |
| `/report` | 明细，最多 20 行，`?region=华东` 可按大区过滤 |
| `/export.csv` | 聚合结果导出 CSV |
| `/health` | `{"ok":true,"rows":300,"served":N}` |

数据库文件 `impor_studio.db` 就在 exe 旁边，删掉即重置。

## 从源码重建

```
impor build apps/impor_studio/app.impor -o apps/impor_studio/impor_studio.exe --sealed
```

`--sealed` 会把 `.impsrc`、中间 `.c` 移出产物目录，只留 exe 与这份 README（`.impor` 源码仍在本目录，供维护）。

## 已知限制

- 单线程、每连接一收一发、不支持并发与 keep-alive：这是「一个人能看懂的服务器」，不是替代 Nginx
- `std.httpd`（1274 行、嵌套函数）原生后端编不过，本成品没有用它，协议在这份源码里
- `?region=` 已支持 `%XX` 与 UTF-8（`%E5%8D%8E%E4%B8%9C` → 华东），`+` 当空格；没做的是百分号编码以外的畸形输入校验
