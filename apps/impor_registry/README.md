# Impor 包源（impor_registry）

一个用 **Impor 自己写的** 包源服务端。`impor pkg publish` / `impor pkg install` 认的协议只有两条，
这里把两条都实现，别的都不做。

## 协议（就两条）

| 动词 | 路径 | 说明 |
|---|---|---|
| `GET` | `/index.json` | `{"packages": {名字: {版本: {"url": "xxx.zip", "sha256": "…"}}}}` |
| `PUT` | `/<file>` | 写包归档（二进制正文直接落盘）或写 `index.json`（文本） |

客户端负责算 `sha256` 并写进索引；服务端只做落盘，不碰摘要 —— 少一处可能算错的地方。

## 跑起来（三条路线，按现状选）

**A. 本机不想起服务：目录源**（最省事，实测通路）

```powershell
$env:IMPOR_REGISTRY = "C:\path\to\store"   # 就是 index.json + *.zip 的目录
impor pkg install 你的包名
```

**B. 要个 HTTP 源：`tools/registry_server.py`**（当前**唯一实测可跑**的 HTTP 服务端）

```powershell
# 仓库根目录；必须用 ProcessStartInfo 起，Start-Process 拉起的 python 会被沙箱立刻回收
python tools\registry_server.py --root .\store --port 18200 --log .\srv.log
```

带 `--token` 才校验 `PUT`，`--root` 指落盘目录，日志默认写 stderr、给了 `--log` 就写文件。
打开 <http://127.0.0.1:18200/> 是包列表页，`/healthz` 探活。

**C. `server.impor`（本目录，纯 Impor 实现，约 300 行）—— 源码完整，当前编不出 exe**

```powershell
impor run apps\impor_registry\server.impor        # 会直接 OOM
imporc build apps\impor_registry\server.impor -o registry.exe
```

实测卡点：`imporc build` 跑 85 秒后 `内存不足 [E1013]`（第 7150 行，栈
`mi_replace_word → mi_mangle_symbols → mi_expand_imports`）。根因是自举编译器
`mi_mangle_symbols` 对**每个符号**调一次 `mi_replace_word`（每次全文件扫描 + 大量 `strcut`），
本文件 import 的 `std.httpdbin`(35KB)+`std.netbin`+`std.bytes`+`std.httpd` 把 O(N×L) 放大到爆内存。
这是编译器缺陷，不是服务端逻辑问题；`import std.json` 0 秒、`import std.websrv` 1 秒，
说明只要把符号改名从「每符号一次全文件扫描」改成「一遍扫描 + 单表替换」就能修。
修好后把路线 B 换成 C 即可，协议与配置完全一致。

## 发布与安装

```powershell
# 发布：先打包，再推到源上
impor pkg publish . --registry http://127.0.0.1:18200

# 装：把源指过去
$env:IMPOR_REGISTRY = "http://127.0.0.1:18200"
impor pkg install 你的包名
```

## 配置（config.json）

| 键 | 说明 |
|---|---|
| `port` | 端口，默认 18200 |
| `root` | 包与索引的落盘目录，默认 `apps/impor_registry/_store` |
| `token` | 非空时 `PUT` 必须带 `Authorization: Bearer <token>`；为空则开放（只适合本机） |
| `max_conns` `cap` `idle_ms` | 并发连接数、单请求上限、空闲超时（都交给 `std.httpdbin`） |
| `logfile` `stopfile` | 访问日志与停机信号文件 |

## 安全边界（写清楚，不靠“应该没问题”）

- 文件名只允许 `[A-Za-z0-9._-]`，含 `..` 直接 400，杜绝路径穿越。
- 只接受 `.zip` / `.json` 两种扩展名。
- 配了 `token` 才校验；不配则任何能连上端口的人都能 PUT —— 局域网/公网必须配。

## 公共源（零成本路线）

`_store` 目录本身就是一份静态源：`index.json` + `*.zip`。把整个目录推到 GitHub Pages
（或任何静态托管），把 `IMPOR_REGISTRY` 指到那个 URL，`install` / `outdated` / `search`
全都能用，不需要服务器在跑。区别只有一个：别人不能直接 PUT，发布走 `git push`。

## 和 PyPI 的差距（诚实写出来）

已经有：索引、多版本、`sha256` 校验、锁文件、依赖解析、`outdated` / `upgrade` / `audit`、静态源与自建源两种托管。
还没有：去中心化镜像、包名占用与撤销、上传权鉴权的账号体系、下载统计。这些都需要一个长期在线的服务，
等有真实用户再谈；静态源这条路可以让前 100 个包先跑起来。
