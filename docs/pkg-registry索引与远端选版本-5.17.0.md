# registry 索引与远端按版本安装（Impor 5.17.0）

## 现象

装包这条路在本地走得通，一换到"远端源"就全是死路：

- `pkg install 包名` 在远端只拼一个地址 `<registry>/<包名>/<包名>.zip`，远端有几个版本它不知道，也选不了；
- `pkg search` 只读远端一份 `names.txt`。官方源里根本没有这个文件，只有 `index.json`，于是搜索永远"取不到包列表"；
- 官方源 `dist\registry` 放的是**平铺 zip**（`arrx-0.1.0.zip` 直接躺在根下）+ 一份 `index.json`，而原生 CLI 只认 `<包名>\<包名>-<版本>.zip` 的子目录布局，一个都扫不到；
- 远端 404 时 curl 仍然返回 0，把 404 页面写成 `_download.zip`，接着 `tar -xf` 在 HTML 上报错，用户看到的是"tar 解包失败"——真正的原因（没这个包）被埋掉了；
- `pkg check` 每次都算全量 sha256，包里文件一多，光检查就一两秒。

## 为什么

静态托管（GitHub Pages 这类）列不出目录，所以远端必须有一份"有哪些版本"的清单。项目里本来就有：Python 侧 `pkgmgr.py` 一直在生成 `index.json`，结构是

```json
{
  "packages": {
    "arrx": {
      "0.1.0": {
        "sha256": "72831dd9…5d63",
        "url": "arrx-0.1.0.zip",
        "yanked": false
      }
    }
  }
}
```

真正缺的不是格式，是**原生 CLI 没有去读它**。所以这轮做的是让 `impor_native.exe` 读这份既有索引，而不是另造一套让用户维护两份。

同时补一份更轻的 `index.txt`（一行 `包名|版本|sha256|文件名`），给"自己搭源、不想写 JSON"的场景用。两种格式都认，优先级 `index.txt` > `index.json` > 现场扫目录。

## 怎么做的

**读 `index.json`（不引 JSON 库）**

没有 JSON 内建，也不允许加依赖，所以实现的是一个**只认格式化输出**的行解析器：`pkgmgr.py` 用 `indent=2` 写文件，缩进 4 是包名、6 是版本块起止、8 是字段。按缩进取 `"sha256"` / `"url"` / `"yanked"`，`yanked: true` 的版本直接丢弃。压缩成一行的 JSON 读不出来，这条写进已知局限。

**三种源布局都认**

| 布局 | 例子 | 谁在用 |
| --- | --- | --- |
| 子目录多版本 | `<源>\webkittest\webkittest-1.2.0.zip` | 自己按版本发 |
| 平铺多版本 | `<源>\arrx-0.1.0.zip` | Python 侧 registry、官方源 |
| 子目录单版本（旧） | `<源>\webkit\webkit.zip` | 最早的约定 |

平铺的文件名按**最后一个 `-`** 拆包名和版本（包名约定不含 `-`）。

**三个新命令**

- `pkg index [目录]`：本地目录扫两种布局、逐个算 sha256、写 `index.txt` 并列出；给 http(s) 源则只读，先试 `index.txt` 再试 `index.json`。
- `pkg avail <包名>`：列源上有哪些版本，并按当前工程 `impor.toml` 的约束预判"会装哪个"或"无解"，不用真装。
- `pkg check --no-hash`：跳过内容指纹，只查版本对齐、缺包、冲突、成环、锁漂移，并明写"内容指纹：跳过"。

**`install` 的取包顺序**

本地 zip → 本地目录型源（读索引）→ 远端索引（txt→json）→ 远端单版本老路径。远端拿到索引后：按约束挑最高版本（命令行 `@` > 项目 toml > 任意）→ 下载索引里的 `url` → 核对 sha256，不符就删文件退出 1。取不到索引就退回 `<源>/<包名>/<包名>.zip`，老源不用改。

**下载一律 `curl -f`**

`-f` 让 4xx/5xx 变成退出码 22，不再把错误页当 zip 存下来。三处下载（直装 URL、源取包、索引）都加了。

## 用法

```powershell
# 自己搭一个源（离线、内网都行）
impor pkg index D:\myreg
impor pkg registry D:\myreg
impor pkg avail webkittest
impor pkg install webkittest@==1.0.0

# 官方源（GitHub Pages，静态托管，只有 index.json + 平铺 zip）
impor pkg search              # 列出 13 个包及版本
impor pkg install datex       # 走索引挑版本 + 核对 sha256

# 改 toml 时想快
impor pkg check --no-hash
```

## 实跑结果

**线上源真的能装**（不是本地模拟）。默认源 `https://everett131113.github.io/Impor/registry`：

```
源上 13 个包：strbox / arrx / csvx / datex / hashx / ini / jsonx / logx / mathx / retryx / strkit / urlx / uuidx，均为 0.1.0

$ impor pkg install
索引选 strbox 0.1.0（约束 >=0.1.0）
下载 https://…/registry/strbox/strbox.zip
sha256 与索引一致
已安装 strbox 0.1.0
索引选 datex 0.1.0（约束 >=0.1.0）
下载 https://…/registry/datex/datex.zip
sha256 与索引一致
已安装 datex 0.1.0
依赖齐了：2 个（本次补装 2）
```

装完 `pkg check`：2 项版本约束满足、7 个包锁与 lib 一致、退出 0；再跑一次 `pkg install` 输出"已就位 strbox 0.1.0 / 已就位 datex 0.1.0 / 本次补装 0"。

## 自检

`tools\pkg_index_selftest.ps1`，7 项，**7 通过 / 0 失败 / 13 s**，全程不联外网。它造一个三版本的源，用 `python -m http.server`（只绑 127.0.0.1、端口随机）当静态远端：

| 用例 | 期望 |
| --- | --- |
| A 生成索引 | `index.txt` 3 行、每行 4 段、sha 为 64 位十六进制 |
| B avail | 列 `1.0.0 1.2.0 2.0.0`，预判"会装 2.0.0" |
| C 远端索引装包 | `@==1.0.0` 装 1.0.0，输出"索引选"与"sha256 与索引一致" |
| D 篡改被拦 | 给 zip 追加一字节后再装，退出 1，"下载内容与索引 sha256 不符" |
| E 无索引回退 | 删掉远端 `index.txt`，退回单版本路径，404 报"取不到" |
| F check --no-hash | 退出 0，输出含"跳过（--no-hash" |
| G 读 index.json | 拷 `dist\registry` 当源（平铺 + 只有 json），`avail datex` 认 0.1.0，`install datex` 装上 |

原有两支照旧：`pkg_check_selftest.ps1` 15/0（30 s）、`pkg_install_selftest.ps1` 7/0（25 s）。前端侧 `selftest.js` 24/24、`pkg_parity.js` 0/22。

## 已知局限

- **只认格式化 JSON**。`index.json` 被压成一行（`json.dump(..., indent=None)`）就解析不出东西；`pkgmgr.py` 输出保持 `indent=2` 即可。
- **索引靠人维护**。往源里加 zip 后要重跑 `pkg index`（本地）或让发布脚本重生成 `index.json`（远端），忘了就没有新版本可选。
- **不校验索引自身**。`index.json` 和 zip 一起被换掉时，sha 校验等于自己校验自己。要防这个得签名，现在没有。
- **不做 SAT**。仍是每个包各自挑最高满足版本，不为满足整棵依赖树回退别人的版本。
- **远端整份下载**。源上包多了索引会越来越大，静态托管没法按包查询。

## 踩过的坑

1. **curl 默认不把 HTTP 错误当失败**。404 会写出一个 HTML 文件，`fileexists` 为真，后面 `tar -xf` 报"解包失败（退出码 1）"，看起来像包坏了。三处下载都加 `-f`。
2. **本地平铺布局漏接**。`pkg index` 会扫 `<源>\<包>-<版本>.zip`，但 `pk_install` 的本地分支仍只扫子目录，于是"官方源格式在本地也装不上"，且报错误导成"远端无索引、按单版本取"。改成本地分支也走 `pk_idx_load`，并按索引里的 `url` 拼路径（`/` 换 `\`）。
3. **`pkg index` 生成完不等于生效**。它只写 `index.txt`，不改 registry 指向；自检第一版漏了 `pkg registry <dir>`，`avail` 直接去问 GitHub Pages。
4. **端口要随机**。固定 8099 时上一轮残留的 http.server 会读到上一轮的源目录，测试结果和代码对不上。改成随机端口 + 启动后探测索引返回 200 才继续。
5. **`python -m http.server --directory <带空格路径>` 起不来**。路径里的空格被拆成两个参数，服务静默失败，客户端只看到"连接被拒绝（curl 7）"。测试里先把源拷到无空格的 `%TEMP%` 副本。
6. **`-f` 改变"文件不存在"的判断**：以前靠 `fileexists(zip)` 兜底，现在必须同时看退出码，写成 `rc != 0 or not fileexists(zip)`。
7. **偶发一次 native 退出码 -1**。第一次"一条命令装两个包"时，第二个包装完、写锁那步进程无输出终止（退出码 -1），锁里少一个包；单独重跑即成功，之后多次复现不出来。未定位，怀疑 native 层文件系统调用的竞态。遇到时重跑 `impor pkg install`，并在 `pkg check` 里确认包确实在锁里。
