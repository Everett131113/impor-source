# backend_zero —— Impor 的"零依赖后端"示范

这个目录就是一个能干活的 HTTP 后端：注册、登录、口令哈希、签名 token、受保护的 CRUD、分页、
统一错误信封、请求 ID、访问日志、`/healthz`、`/metrics`、静态页面、CORS、限流、落盘。

另外它还带一个**客户端**样本：`hc_test.impor`（用 `std/httpcli` 把自己这套接口调一遍），
说明 Impor 既能当服务端也能调别人的服务。

## 它到底"零"在哪

| 常见做法 | 这里的做法 |
|---|---|
| nginx / IIS 做静态 | 框架自带静态挂载 |
| Python + uvicorn | 不需要 Python |
| SQLite（sqlite3.dll） | `std/storezero`，纯 Impor 读写 JSON Lines |
| 第三方密码库 | `std/authzero`，SHA-256/HMAC/PBKDF2 在 Impor 里实现 |
| 随包 DLL（impor_bind_socket.dll） | `std/netzero` 直接调系统自带 `ws2_32.dll` |

产物只有一个 `server.exe`（外加 `public/` 里的静态文件和运行时生成的 `data/`）。

## 跑起来

```powershell
# 编译
impor_native.exe build server.impor -o server.exe

# 起服务（默认 127.0.0.1:8090）
.\server.exe

# 浏览器
start http://127.0.0.1:8090/
```

环境变量（都可选）：

| 变量 | 默认 | 说明 |
|---|---|---|
| `IMPOR_PORT` | 8090 | 端口 |
| `IMPOR_DATA` | `<exe目录>/data` | 数据目录 |
| `IMPOR_SECRET` | 自动生成并写入 `data/secret.txt` | token 签名密钥 |
| `IMPOR_MODE` | `ev` | `ev` = 单线程事件循环（WSAPoll 多路复用）；`blocking` = 单线程阻塞（对照用） |
| `IMPOR_RATE` | 600 | 限流阈值：每 60 秒最多多少个请求 |
| `IMPOR_LOG` | 1 | 访问日志开关；压测/线上建议 `0`（每条一次 `print`，实测约 2 倍吞吐差） |
| `IMPOR_GC_EVERY` | 16 | 每多少个请求回收一次垃圾（0 = 不主动回收，会按 84 KB/请求涨）。实测 2 万请求 fail=0，见下"内存与 GC" |
| `IMPOR_DEBUG` | 0 | `1` 时额外挂出 `/__ping`、`/__mem`、`/__gc`、`/__conns` 诊断路由（`/__conns` 导出每条连接的 `sd/served/buf`） |
| `IMPOR_WZ_TRACE` | 0 | `1` 时打印事件循环的 recv/drain trace（排障用） |
| `IMPOR_WORKERS` | 1 | 工作线程；>1 是实验性的（见 docs 踩坑 4） |

## 接口

| 方法 | 路径 | 说明 |
|---|---|---|
| GET | `/` | 302 → `/static/index.html` |
| GET | `/healthz` | 自检（内置） |
| GET | `/metrics` | 计数（内置） |
| GET | `/api/stats` | 表行数、写入次数、框架计数 |
| POST | `/api/register` | `{username, password}` → 201 |
| POST | `/api/login` | `{username, password}` → `{token, expires_in}` |
| GET | `/api/me` | 需要 `Authorization: Bearer <token>` |
| GET | `/api/notes?limit=&offset=` | 只能是自己的笔记 |
| POST | `/api/notes` | `{title, body}` → 201 |
| GET | `/api/notes/:id` | 单条 |
| PUT | `/api/notes/:id` | 改 `title` / `body`，`_rev` +1 |
| DELETE | `/api/notes/:id` | 204 |

错误统一是：`{"error":{"code":"…","message":"…"},"request_id":"…"}`

## 实测

```powershell
pwsh -File test_http.ps1
```

22 项端到端检查（真开 TCP、真发 HTTP），覆盖 302/201/204/401/404/405/409/411/422、token 篡改、
keep-alive、48 条并发连接、重启后数据仍在；第 23 项是**一次灌 3000 个走路由的流水线请求**（防止派发层的
堆损坏悄悄回归，见下面"内存与 GC"里的 try 陷阱）。最近一次结果见 `test_result.txt`。

## 当客户端：`std/httpcli`

```powershell
# 先起一个服务，再用 Impor 自己写的客户端把它调一遍（33 项）
pwsh -NoProfile -File ..\..\_lab\httpcli_test.ps1
# gzip 解压：先用 .NET 造真实 gzip，再逐字节比对（3 个用例）
pwsh -NoProfile -File ..\..\_lab\gzip_test.ps1
# gzip 端到端：起一个"会发 gzip"的对端，跑 Content-Length / chunked 两条路径
pwsh -NoProfile -File ..\..\_lab\gzip_e2e.ps1
# 并发专项：串并行对照、顺序、坏 URL、gzip 对拍、连跑 200 个（8 项）
pwsh -NoProfile -File ..\..\_lab\many_test.ps1
# 高并发压一压：默认 1000 个请求 / 32 并发（MS_N / MS_C 可调）
..\..\_lab\many_stress.exe
```

`hc_test.impor` 里能直接看到怎么用：

```impor
import std.httpcli as hc
var r  = hc.get("http://127.0.0.1:8090/healthz")
var t  = hc.post_json("http://127.0.0.1:8090/api/login", { "username": "a", "password": "b" })
var me = hc.get_opt("http://127.0.0.1:8090/api/me",
                    { "headers": { "Authorization": "Bearer " + hc.json_of(t)["token"] } })

hc.pool_stats()                              # { idle, new, reuse, dead }
hc.get_opt(url, { "keepalive": false })      # 这一发用完就关，不进池
hc.get_opt(url, { "follow": false })         # 不跟重定向，自己看 headers["location"]
hc.get_opt(url, { "gzip": false })           # 不发 Accept-Encoding: gzip

# 并发（一次问多个接口）：顺序与入参一致
var rs = hc.get_many(urls)                                     # 默认 4 并发
var rs = hc.get_many_opt(urls, { "concurrency": 8, "timeout_ms": 5000 })
rs[0]["status"]   rs[0]["body"]   rs[0]["error"]   rs[0]["ms"]
```

要点：返回固定是 `{ok, status, headers, body, error, ms, reused, retried}`；`ok=false` 也不抛异常；
**host 可以是域名**（`netzero.resolve4` 走 `getaddrinfo`，还是只用系统自带的 `ws2_32.dll`），
`https://` 会明确报错而不是静默降级。
`get`/`post` 这些都有两个名字（`get` 和 `get_opt`）——Impor 没有默认参数，不能只写一个。

**默认走 keep-alive + 连接池**（每个 `host:port` 留 1 条，空闲 15 秒丢弃）：
复用前用 `netzero.alive()` 偷看一个字节体检，对端关了就换新连接；
旧连接一个响应字节都没拿回来时，`GET/HEAD/OPTIONS` 自动重试一次（`POST` 不重试，避免重复下单）。
loopback 单请求 1.59 → 0.56 ms；公网 `example.com` 447 → 203 ms。

要验证"真的能上公网"、以及"池在公网上也复用"（需要联网，不属于自动测试）：

```powershell
..\..\_lab\hc_real.exe     # GET http://example.com/ 连发三次，打印 status / 字节数 / server / reused
```

要验证"服务重启后池能自愈"（脚本会自己杀服务再起）：

```powershell
pwsh -NoProfile -File ..\..\_lab\pool_reconnect.ps1     # 末尾应出现 RESULT PASS
```

## 压测（阻塞式 vs 事件循环）

```powershell
pwsh -File bench.ps1              # 两种模式都跑，打印对照表
pwsh -File bench.ps1 -Mode ev     # 只跑事件循环
pwsh -File bench.ps1 -Repeat 5    # 每组重复次数，取范围而不是只看一次
pwsh -File bench.ps1 -Path /api/stats   # 量"走路由"的主路径（默认 /healthz，不进路由）
```

压测客户端是 `benchcli.exe`——**用 Impor 自己写的**（`benchcli.impor`，只用 `std/netzero`，
ffi 直调同一个 `ws2_32.dll`）。之前用 PowerShell 的 `TcpClient`，客户端自己就吃掉相当一部分时间，
串行只量到 400–500 请求/秒，说不清是服务端慢还是尺子粗。

`benchcli` 也可以单独用：

```powershell
$env:IMPOR_BENCH_PORT="8090"; $env:IMPOR_BENCH_N="3000"; $env:IMPOR_BENCH_PIPE="0"; .\benchcli.exe
# 输出 RESULT mode=serial ... ok=3000 fail=0 ms=1520 rps=1973
```

`bench.ps1` 做四组：串行 keep-alive 600 请求、流水线 100 请求一口气发、并发突发 8/24/48/96/192 条各 1 请求、
"先挂一条只连不发的空闲连接，再测 10 个正常请求"；最后再跑一遍"开访问日志"的串行，用来看日志的代价。

最近一次实测（2026-12-20 深夜，单趟解析 + 路由链缓存之后）：

| 场景 | `ev` 事件循环 | `blocking` 单线程阻塞 |
|---|---|---|
| 串行 keep-alive 600 | 600/600，**1.6k–2.65k 请求/秒**（同 exe 三次：1691 / 2033 / 2582） | 600/600，2281–2678 请求/秒 |
| 服务端 CPU/请求（自归一化，最可信） | **0.375 ms**（改之前 0.47–0.58） | — |
| 每请求分配 | 走路由 **72.3 次** / 走内建 58.3 次（改之前 95.3） | — |
| 流水线 100 请求一口气发 | 100/100，**1204–1960 请求/秒** | 100/100，1298–1960 请求/秒 |
| 并发 192 条各 1 请求 | 192/192，0 失败，248–330 ms | 192/192，0 失败，191–231 ms |
| 挂 1 条空闲连接后 10 个正常请求 | 10/10，**11–16 ms** | 10/10，被钉住（这才是要用 `ev` 的原因） |
| 串行同上但开访问日志 | 988–1232 请求/秒（关掉 1.6k–2.65k） | 1272 请求/秒 |

**关于那几个数字的诚实说明**：墙钟吞吐在这台机器上不可复现，同一份 exe 前后两次能差 50%
（豆包客户端自己常占 20–30% CPU）。所以判断改动有没有用，只看"进程 CPU 时间/请求"和"分配次数"。
另外 `bench.ps1` 压的是 `/healthz`，**走内建不进路由**——路由派发那条主路径得用 `_lab/pipes.ps1`
或把 `benchcli` 的路径指到 `/api/stats` 才量得到。

读法要说准：

- **吞吐上阻塞式反而略高**。Windows 上 `WSAPoll` 每次醒来有固定成本（本机实测每请求约多 0.2–0.3 ms），
  连接少、一问一答时它是负担。要压极限单连接吞吐，`IMPOR_MODE=blocking` 更快。
- **事件循环买的是"不被钉住"**：那条只连不发的空闲连接会把阻塞式卡满 15 秒读超时，事件循环 8 ms 就答完了。
  线上只要有人开着半截连接，就必须用 `ev`。
- 访问日志（每条请求一次 `print`）成本很高，压测时用 `IMPOR_LOG=0` 关掉；量的才是框架本身。

## 内存与 GC（这条一定要看）

**2026-12-23 更新：局部变量现在能当 GC 根了，`gc_every>0` 不再丢在途应答。**

旧结论（"gc 的根里没有局部变量，所以请求中途调 gc 会误杀在用的对象"）是错的——错在扫栈上界。
生成的 `main` 从来没调用过 `rt_gc_stack_init()`，上界被第一次分配时的深探针定住，实测扫栈窗口只有
**207 字节**，等于没扫。现在改成：`rt_args_init` 第一条语句调薄探针 `rt_gc_top_probe()`（帧只有几字节），
并且把 8 KB 的 `wpath` 缓冲拆到独立函数 `rt_exedir_init()` 里，别再把探针压深。

另外生成的局部变量是"堆上的箱子"（`Val *l_x = rt_box_new(...)`），扫栈现在认得箱池区间，把命中的槽
当活帧局部变量处理（`rt_box_locate` + `gc_mark_val_live`，只标索引里还活着的对象，绝不 deref 野指针）。

实测（`gc_every=16`，32 条连接、`n=1000`×4 轮、关限流、`benchcli` `IMPOR_BENCH_MAXPER=0`）：
4000 个请求 **ok=4000 fail=0**，不再丢应答。`_lab\gcsafe.exe` 里"局部对象 gc 后 1000 次复读，异常 0 次"。

| 设置 | 每请求常驻内存增长 | 吞吐（同口径 4×1000） | 备注 |
|---|---|---|---|
| `gc_every=0`（默认） | **84.0 KB** | 450–484 请求/秒 | 4000 请求后私有字节 331.9 MB |
| `gc_every=16` | **19.5 KB** | 335–374 请求/秒 | 4000 请求后私有字节 81.3 MB |

（上表是"局部变量还全在箱子里"时的存档数字。箱子池根治后见下一段的 2.0 KB/请求。）

**当时那 19.5 KB 不是"没收的垃圾"**：`/__gc` 前后存活数会从 53844 个数组 / 345879 条字符串掉到 44 / 425，
证明 gc 收得掉。真正的来源是**箱子池只 malloc 不释放**：`/__mem` 的箱子计数实测 **每个请求 1080 个箱子
（每箱 16 字节）≈ 17.3 KB/请求**，与斜率对得上。箱子是局部变量槽，函数一返回就死，但 bump 池从不回收。

**2026-12-23 更新（第二轮）：箱子池漏内存从代码生成层根治了，`gc_every=16` 只需 2.0 KB/请求。**

箱子池（每请求 1080 个 × 16 B ≈ 17.3 KB）的根治做在编译器里了，不用运行时补：`bootstrap\imporc.impor`
新增 `mu_unbox`，把**没被任何闭包捕获**的局部变量直接放当前函数的 C 栈上——

```c
Val _b_x = <初值>;  Val *l_x = &_b_x;     /* 原来是 Val *l_x = rt_box_new(<初值>); */
(*l_x) = <新值>;                          /* 原来是 l_x = rt_box_new(<新值>); */
```

判定是"名字级"的：`l_<名字>` 只要出现在闭包环境数组 `{l_a, l_b, }` 或 `rt_fn_mk` 实参里，这个名字就全程
保留堆盒子；不做函数切分、不猜作用域，跨函数同名一律保守保留——最坏是少优化，不会算错。backend_zero 实测
栈化 **850 条声明 + 574 次赋值**，只保留 70 处堆箱子。逃生开关 `IMPOR_UNBOX=0`。

好处不只是省内存：栈上的箱子随帧生死，**天生没有"身份被复用"的风险**——这正是运行时回收器
（`IMPOR_BOXREC`）试不出来的原因（见下）。同口径实测（32 连接、`n=1000` 多轮、`-MaxPer 0`）：

| 设置 | 每请求常驻增长 | 吞吐 | 备注 |
|---|---|---|---|
| `gc_every=0` | **66.7 KB** | 475–537 请求/秒 | 3 千请求 195.3 MB；箱子不再漏，剩下的全是没回收的垃圾 |
| `gc_every=4` | **2.15 KB** | 517–622 请求/秒 | 3 千请求后私有字节 18.1 MB |
| `gc_every=16` | **2.01 KB** | 490–542 请求/秒 | 6 千请求 22.3 MB；1 万请求 fail=0 |
| `gc_every=16`（栈化前） | 19.5 KB | 335–374 请求/秒 | 对照存档 |

端到端 `test_http.ps1` 仍 **23/23 通过**，`_lab\gcsafe*.exe` / `gcbox.exe` 四个用例 exit=0
（`gcbox` 的"box 命中"从上千掉到 0，与箱子消失一致）。残余 2 KB/请求已不是盒子池，未拆解（疑似串表/arena 容量水位）。

**2026-12-23 更新（第三轮）：残余那 2 KB 也压平了，`gc_every=16` 只需 0.18–0.23 KB/请求，吞吐翻倍。**

做法不是在运行库里抠缓存，而是**改掉请求解析的方式**：`impor/std/webzero.impor` 的 `_parse_buf` 从
"每请求 `strcut` 出一个新串"改成"按偏移量解析"（`_parse_buf(c, data, off, total, ip)`，`total` 用原生
`strlen` 量），`_drain` 整轮只在最后切一刀尾巴。

改这个是因为长跑会**偶发丢请求**：32 条连接 × 31 个流水线请求，偶尔某条连接 `/__conns` 上 `served=30 buf=0`，
那个请求永远没人回。trace 证明数据完好、终止符位置正确，是 `strcut` 出来的视图 `len()` 偏短 73 字节，
导致少切一刀、两个请求被当成一个吃掉。**结论：框架里不要用切片串的 `len()` 做协议边界判断，用 `byte_len`。**

| 设置 | 每请求常驻增长 | 吞吐（32 连接 / n=1000） | 备注 |
|---|---|---|---|
| `gc_every=16`（逐请求切片，旧） | 0.24 KB | 639–777 请求/秒 | 偶发 `served=30` 丢请求 |
| `gc_every=16`（按偏移解析，现） | **0.23 KB / 0.18 KB** | **1410–1607 请求/秒** | 2 万请求 fail=0；32×31 流水线 16 轮全 `served=31` |

`IMPOR_WZ_TRACE=1` 会打开事件循环的 recv/drain trace（排障用，生产别开）。

运行时侧试过"两轮 gc 都没被根碰到就回收复用"（`IMPOR_BOXREC=1` 可开）：内存确实压平了（箱子常驻
813 KB、私有字节 4.2→6.3 MB 不涨），但**实测 700–1200 个请求内必崩**（E1002/E1005/E1099，崩在
`webzero__drain` / `write_response`，读到的是别人变量的值）——保守扫栈没有"活着的箱子一定被看见"的
保证，所以身份复用不成立，**默认关**（`IMPOR_BOXREC=1` 只能用来排障）。

压测时的两个坑：
- `IMPOR_BENCH_MAXPER` 不是 0 时 benchcli 会反复换连接，实测吞吐会假崩（同配置 370 → 12 请求/秒）。量 gc 一定要 `-MaxPer 0`。
- 改完 `c_runtime.c` / `std` 必须删 `%LOCALAPPDATA%\Impor\build-cache`，而且**先杀掉残留的 `server.exe`**，
  否则新进程绑不上端口、压测打到旧进程上，数字和输出全是假的。

### 一个必须知道的语法陷阱：`try` 里别 `return` 容器

```impor
# 会慢慢把堆搞坏：5000 次就 0xC0000005
try { return h(req) } catch e { return error(500, "x", str(e.msg), req) }

# 安全形状：try 里只赋值，出 try 再 return
var hr = nil
try { set hr = h(req) } catch e { var why = str(e.msg) }
```

这个 bug 曾经让**任何走路由的请求**都在破坏内存：一条 keep-alive 连接跑到 60~1100 个请求，
服务端就静悄悄退出（stderr 一个字都没有），而 `/healthz`（走内建，不进 try）2000 个请求全好。
`webzero` 里凡是 `try` 都已经是安全形状，自己写处理器时也照这个写。
