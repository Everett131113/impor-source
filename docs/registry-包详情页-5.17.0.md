# 官方源包详情页（2026-12-21）

## 为什么做这个

上一轮门面页上线后，17 个包只在一张网格里各占一格：能看名字、能复制安装命令、能下 zip。但访客想看"这个包多大会不会拖慢装包""sha 对不对""还有没有别的类似的"，页面上没有落点 —— 点包名什么都不会发生。

npm 那套东西之所以能让陌生人上手，一半在于 `npmjs.com/package/xxx` 这个详情页：版本、体积、依赖、校验值、安装命令全在一页。Impor 的源要"对外可见、有人用"，缺的就是这一页。

所以：每个包一页，仍然由 Impor 自己生成，不引入任何构建链。

## 长什么样

`impor run tools/registry_site/build.impor` 一次跑出：

```
dist/registry/index.html          主页（17 张卡片，包名可点）
dist/registry/pkg/<包名>.html     17 个详情页
```

每页四块：

1. **装它** —— `impor pkg install <包名>` 代码块 + 复制按钮（两级兜底：`navigator.clipboard` → `execCommand`，复制成功才显示"已复制"）+ 一句"不需要 Node/Python/编译"。
2. **包信息** —— 版本、压缩包（可点下载）、字节大小、完整 sha256、依赖声明、索引坐标（`index.txt` / `index.json`）。
3. **自己校验一遍** —— 告诉人怎么验：`impor pkg check` 会把 lib 里实际内容算一遍，跟锁文件里记的 sha 比。
4. **源上的其它包** —— 6 个相邻包，互相能跳，不靠浏览器后退。

顶部有"← 回到索引（17 个包）"面包屑，底部写明"这一页由 Impor 自己生成"。整页单文件、内联 CSS/JS，无外链资源。

主页卡片两处变化：包名变成链接（后面跟一个灰色 `›` 提示能点，hover 变蓝），底部多出 `2446 B · d79ca467a85…` 的体积与 sha 前缀。**体积是从真 zip 现算的**（`filesize`），不是写死的。

## 撞到的东西

### 1. 一个域名早已换了，页面还在写旧的

页面里所有地址原本是 `https://everett131113.github.io/Impor/registry`。用 `Invoke-WebRequest` 抓线上时 PowerShell 直接报错：

```
Cannot follow an insecure redirection by default.
```

追下去才明白：Pages 已经绑了自定义域，`everett131113.github.io/Impor/registry/...` 现在 **301 到 `http://everett.is-a.dev/registry/...`**（http，不是 https），再由它跳到 https。也就是说：

- 线上真正的内容域是 `https://everett.is-a.dev/registry`；
- 页面上那个"源地址"是过期信息，点进去还要多跳两跳；
- PowerShell 默认不跟 http 跳转，所以脚本"看起来抓不到"。

修法：生成器里两处地址全部改成 `https://everett.is-a.dev/registry`。改完 grep 全站：旧地址 0 处、新地址 18 处（1 主页 + 17 详情）。

### 2. C 后端不能返回列表，第二遍只能靠字符串带数据

要"扫一遍索引 → 每个包生成一页"，最自然是先收集成列表再遍历。但 C/tcc 后端的函数返回列表会生成 `rt_gc_add_root(…)`，链接直接失败（这个坑上一轮踩过）。

所以做法是：第一遍扫 `index.txt` 时，把每包信息拼成一行塞进一根字符串 `tbl`：

```
包名|版本|sha256|相对路径|字节数|说明\n
```

第二遍再按 `|` 把这个字符串切回来。全程只有字符串和标量，没有列表、没有字典。

内层还要给每页挑 6 个"其它包"，于是又套一层扫 `tbl` 的循环，用 `rc` 计数封顶 6。三层循环用 `ch2` / `ch3` 分开的游标变量，避免 C 后端变量作用域打架。

### 3. `filewrite` 不造目录

`dist/registry/pkg/` 不存在时 `filewrite` 直接失败。生成器里加了一行：

```impor
system("if not exist \"dist\\registry\\pkg\" mkdir \"dist\\registry\\pkg\" > nul 2>&1")
```

`mkdir` 是 cmd 内建，不算外部依赖（和 `del`、`copy` 同级别），但确实要说明一句：**它让生成器只能在 Windows 跑**。

### 4. 内置浏览器截不了图

`omni_device_use` 这边 `viewport=0x0`，`screenshot()` / `getState({screenshot:true})` 都报 `The BUA page viewport is unavailable for screenshot capture`。DOM 读得到（AX 树完整），像素拿不到。

改用本机 Chrome 无头：

```powershell
& "C:\Program Files\Google\Chrome\Application\chrome.exe" --headless=new --disable-gpu `
  --hide-scrollbars --user-data-dir=$env:TEMP\cr_x --window-size=1100,980 `
  --screenshot=out.png "https://everett.is-a.dev/registry/index.html"
```

（`--user-data-dir` 必须给临时目录，否则会去抢已在运行的 Chrome 的 profile。）

## 验收（实跑数字）

本地生成：

| 项 | 值 |
| --- | --- |
| 详情页 | 17 个，合计 84,351 B（单页约 4.9 KB） |
| 主页 | 13,561 B，17 张卡片、17 个 `pkg/*.html` 链接 |
| 每页"其它包" | 6 个（抽查 strkit） |
| 大小字段 vs 真 zip | 4/4 完全一致（strkit 957 / webkit 5023 / argkit 2446 / uuidx 760） |
| 旧地址残留 | 0 处 |
| 新地址 | 18 处 |

线上（`https://everett.is-a.dev/registry`）：

| 页 | HTTP | 内容 |
| --- | --- | --- |
| `index.html` | 200 | 17 个 `pkg/*.html` 链接 |
| `pkg/strkit.html` | 200 | 6 个其它包、957 字节、sha 完整、依赖未声明 |
| `pkg/webkit.html` | 200 | 6 个其它包 |
| `pkg/demo_pkg.html` | 200 | 6 个其它包 |

推送：`gh api --method PUT contents/registry/...` 逐个文件，18/18 成功（改地址、加箭头各推了一轮，均 18/18）。

视觉：Chrome headless 截图两张 —— 详情页（strkit，53047 B）、主页（1100×980，91502 B）。

## 限制（不吹的部分）

- **依赖一栏恒为"源上未声明"**。索引 txt 只有 4 列（包名/版本/sha/路径）+ 可选的弃用消息，没有 requires/tags 列；`pkg index --json` 写出来的这两个字段也是空数组。要真填上，要么扩索引列，要么解 zip 读包内 `impor.toml` —— 后者需要先有"文件→原生内存"的能力，`fileread` 读二进制会在第一个 `0x00` 断掉。
- **没有版本历史**。源上每包只有 1 个版本，详情页也就不画时间线。
- **不展示包内 README**。同理，不解压读不到。
- **`pkg install` 解 zip 仍走系统 `tar`**。这是整条链最后一个外部进程（`std/inflate.impor` 已经有 0 依赖的 DEFLATE，但还缺一个"读文件进原生内存"的内建来把 zip 解开）。

## 复跑

```powershell
cd "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"
.\impor_native.exe run tools\registry_site\build.impor
# → 详情页 17 个 → dist/registry/pkg/
# → 写出 dist/registry/index.html：13561 字节，17 个包
```

推送（每个文件一次 PUT，已在文件时带 `sha`）：

```powershell
gh api --method PUT repos/Everett131113/Impor/contents/registry/pkg/strkit.html --input body.json
```

线上验收（注意必须带 `-AllowInsecureRedirect`，否则 301→http 那跳会让 PowerShell 直接报错）：

```powershell
(Invoke-WebRequest "https://everett.is-a.dev/registry/pkg/strkit.html" -UseBasicParsing -AllowInsecureRedirect).StatusCode
```
