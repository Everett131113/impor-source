# 源镜像对齐与上线准备（5.17.0）

## 一、一开始的判断是错的

第 8.11 段收尾时我以为官方源是"13 个平铺 zip + index.json"，`pkg index` 扫一遍目录就能生成一份对得上的 `index.txt`。真去线上核才发现三件事全不对：

| 我以为 | 实际 |
| --- | --- |
| 线上有 `index.txt` | **404**，从来没有过 |
| 线上 zip 是 `<包>-0.1.0.zip` 平铺 | 是 `<包>\<包>.zip`（子目录、无版本号） |
| 本地平铺 zip 就是线上那批 | **不是同一份内容**（见下表） |

同一批文件差了四十来字节：

| 包 | 线上 `<包>/<包>.zip` | 本地 `<包>-0.1.0.zip` |
| --- | --- | --- |
| strkit | 957 B `4679d432d134…` | 914 B `e81a9f6b9b3e…` |
| mathx | 1,208 B `f57eadb4b5cf…` | 1,162 B `ed9e252c3a30…` |
| uuidx | 760 B `c03a65b1f91e…` | 723 B `328182b1b085…` |

**同包同版本、内容不同**——这比"少几行索引"严重：任何按 sha 校验的锁都会失配。而且包集合也不一样：线上有 `strbox` 没有 `demo_pkg`，本地反过来。

## 二、所以改了策略：让索引去描述现实

原计划是"把本地 16 个包连同 zip 一起推上去"，那样线上同一个包会同时存在两份不同内容的 zip，索引指向哪份都说不清。

改成**以线上为准做镜像**：

1. 按线上 `index.json` 的 url 把 13 个 zip 全下下来，落到本地 `dist\registry\<包>\<包>.zip`（= 线上真实内容，sha 由本地实测得出）
2. 本地那 13 个平铺 zip（与线上内容不同）挪到 `dist\_old_flat_20261220\`，**不删、不参与索引**
3. `demo_pkg-0.1.0.zip` 进 `demo_pkg\` 子目录（本地独有，保留）
4. `index.txt` 按"文件系统实际有什么"重写 —— 17 行，14 个 `<包>/<包>.zip`（无版本号）+ 3 个 `<包>/<包>-1.0.0.zip`
5. 跑 `publish_registry.ps1` 重建 `index.json`：13 个老条目的 url/sha 换成线上真实值，元数据（描述/时间/tags）原样留

结果：本地目录 = 线上现状 + 3 个新包 + demo_pkg，与线上是**增量关系**，推上去只需要 7 个文件。

## 三、`tools\publish_registry.ps1`

发布准备脚本（PowerShell，不是 Impor 运行时的一部分）：

```
pwsh -File tools\publish_registry.ps1 -Check     # 只校验，不改文件；不一致退 2
pwsh -File tools\publish_registry.ps1            # 校验 + 重建 index.json + 打印待推清单
```

四道硬校验：索引行格式、zip 存在、sha256 一致、无重复条目。`-Check` 另加一道 **txt/json 漂移**：两份索引的 `包@版本` 集合必须相同。

## 四、三个坑，两个是真的

**坑 1（真 bug）：`ConvertFrom-Json` 默认把 ISO 时间换成 DateTime。**

第一版跑完，13 个老包的 `published` 全变成 `"12/19/2026 05:12:26"`——本地化格式，Python `json.load` 和浏览器都读不了。修法：读时 `-AsHashtable`（不做日期转换），写前过 `Normalize-Iso` 兜底。改完核对：非 ISO 条数 0。

**坑 2（真 bug）：PSCustomObject 的动态属性访问在含点号的键上静默失败。**

`$obj.$ver`（`$ver = "0.1.0"`）看起来能用，实际取到 `$null`，于是脚本以为老条目没有 `description`，重建时把 17 条描述全抹成空串——而且不报错，只是"描述莫名其妙没了"。

抓这个 bug 靠对拍：PowerShell 说"17 条空描述"，Python 读同一个文件说"0 条空描述"。两个工具读同一份 json 结论矛盾时，先怀疑读的那一方。

修法：全程 `ConvertFrom-Json -AsHashtable`，用 `$e["description"]` 下标访问，配套 `$e.ContainsKey(...)` 判断。

**坑 3（语法）：`ArrayList.Sort()` 没有单参重载。**

`$sorted.Sort([Comparison[string]]{ ... })` 报 `Cannot find an overload for "Sort" and the argument count: "1"`。改成对版本号每段左补零到 6 位再按字符串排（`1.0.0 < 10.0.0` 才对）。

## 五、验证（全部实跑）

**校验**：

```
索引 17 行：17 个 zip 校验通过，0 个有问题
txt 与 json 一致（各 17 个 包@版本）
[OK] 校验通过（-Check 模式，未改任何文件）
```

**17 个包，描述一条不空**（Python 如实读）：

```
argkit 1.0.0 命令行参数解析：旗标、位置参数、默认值回退
arrx   0.1.0 数组小工具：分块/拍平/去重/去空/首尾取值
…
strbox 0.1.0 字符串小工具：反转/回文/前后缀/计字符/查下标
webkit 1.0.0 HTML 转义与标签组装：转义文本、编码属性、拼装元素
空描述 0
```

**三种布局都能真装**（临时工程，源指向本地镜像）：

```
impor pkg install strbox   -> sha256 4d67b71707ee…（<包>/<包>.zip，无版本号）
impor pkg install webkit   -> sha256 98f66d3d45ca…（<包>/<包>-1.0.0.zip）
impor pkg install demo_pkg -> sha256 0ccd83c608fa…（<包>/<包>-0.1.0.zip）
impor pkg check            -> [通过] 锁与 lib 一致
```

**只留 json 也能装**（临时把 `index.txt` 改名）：`pkg search` 照样 17 个包，`pkg install webkit` 装成，sha 与索引一致。

## 六、还差的：一次上传

线上仓库是 `Everett131113/Impor`（Pages 从这里发），本机这个 SDK 的 remote 是 `impor-source`，两个仓库不是一个；`git config --global credential.helper` 是空的，所以脚本不自动推。

待上传 7 个文件（总 23 KB），已按线上相对路径整理在 `dist\_to_push\`：

```
index.txt          1,775 B   新建（线上从来没有）
index.json         6,493 B   覆盖（13 → 17 个包）
README.md          5,107 B   新建
webkit\webkit-1.0.0.zip      5,023 B
filekit\filekit-1.0.0.zip    2,619 B
argkit\argkit-1.0.0.zip      2,446 B
demo_pkg\demo_pkg-0.1.0.zip    485 B
```

（13 个老包的 zip 线上已有，不用重传。目录里还放了 `上传步骤.txt`。）

传完验证：

```
https://everett131113.github.io/Impor/registry/index.txt    ← 17 行
```

## 七、限制

- `index.json` 靠这个 PowerShell 脚本维护，`impor pkg` 自己不写 json。要闭环得给 CLI 加 `pkg index --json`（等于手写 JSON 生成器）。
- 老包的 `<包>/<包>.zip` 不带版本号，**同一包发新版本会覆盖同名文件**，破坏"版本号不可重用"。新包一律用 `<包>/<包>-<版本>.zip`；老包要发新版时得同时补一条带版本号的路径。
- `-Check` 的漂移检查只比 `包@版本` 集合，不比 sha256。
- 本地 `dist\_old_flat_20261220\` 里那 13 个 zip 与线上内容不同，是历史产物，别误当权威版本往外发。


## 八、真上线之后：artifacts 覆盖 bug

源推上去、用公网默认源做第一次验收时，`impor pkg install strkit` 打出：

```
下载 https://everett131113.github.io/Impor/registry/strkit/strkit.zip
sha256 与索引一致
已安装 strkit 0.1.0
sha256 e81a9f6b9b3eb12b38fdbe0bc35de0010ac2c59b06f20b4a11f381402f321354
```

索引里 strkit 是 `4679d432d134…`（线上 957 B），打印的却是 `e81a9f6b9b3e…`（914 B）—— 正是本地归档目录里那个旧包。追到 `pk_install` 收尾三行：

```
var art = pk_artifact(nm, ver)
if not fileexists(art)
    system("copy /y " + q(zip) + " " + q(art) + " > nul 2>&1")
var sh = pk_sha(art)
```

只在 artifacts 里没有同名文件时才复制。于是同一个「包@版本」只要装过一次，artifacts 那份 zip 就永远不更新，而**打印的 sha256 读的正是它**。`pkg check` 在按内容算不出指纹时也拿这份 zip 当兜底（8.11 假绿修复留的第 3 级回退），旧 zip 同样会让校验失真。

装进 `lib` 的内容其实是对的（解压用的是刚下载的 zip）：线上 `strkit.impor` 1355 B、sha `2C2E0D7B619F`，装进去的一模一样。所以这个 bug 不伪造代码，它**伪造证据**——让你以为装的东西和索引对上了，而报出来的指纹属于一个更早的文件。

修法（无条件覆盖）：

```
system("copy /y " + q(zip) + " " + q(art) + " > nul 2>&1")
```

验证：删掉 artifacts 里的旧 strkit，公网装 → `4679d432…`；再装一次（art 已存在）→ 仍是 `4679d432…`，artifacts 里现在是 957 B 那个。重编 69 s，六支自检 15/7/7/7/11/7，两个工程 `pkg check` 通过，前端 24/0、0/22。

这类 bug 的共同形状值得记：**「文件不存在才写」的缓存 + 「读缓存来报告结果」的打印 = 可重复的错误陈述**。
