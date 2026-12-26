# 0 依赖最后一块：mem_load_file + zipread，以及索引的依赖/标签列

版本：Impor 5.17.0 · 2026-12-21
涉及：`impor\c_runtime.c`、`bootstrap\imporc.impor`、`impor\std\zipread.impor`、`launcher\impor_cli.impor`、`tools\registry_site\build.impor`、`tools\pkg_dep_selftest.ps1`

## 为什么做

"0 依赖"这条线一直有两条尾巴：

1. `pkg install` 解 zip 要转手给系统 `tar.exe`。
2. 源上的包看不清**依赖**和**标签**——`pkg index --json` 的 `requires`/`tags` 恒为空数组。

两条的根都是同一个：**Impor 读不了二进制文件**。`fileread` 遇 `0x00` 就断（`std\bytes.impor` 头部注释自己写着"不能 `fileread` 一个 PNG 再当字节用"），所以 zip 里的中央目录、压缩流根本到不了 Impor 手里；也读不到包内 `impor.toml`。

## 怎么做的

### 一、新内建 `mem_load_file(path, addr, cap)`

把整个文件读进一块原生内存，返回字节数（失败 -1）。不产生字符串，不受 `0x00` 影响。

三处改动：

- `impor\c_runtime.c`：新增 `rt_mem_load_file`（`rt_fopen_utf8` + `fseek`/`ftell`/`fread`），放在 `rt_filelines` 之前；`rt_low_builtin` 的 `strcmp` 链里在 `mem_set_bytes` 之后加一行派发。
- `bootstrap\imporc.impor`：生成期把名字翻成 C 调用，在 `if t == "fileread"` 分支后插 `elif t == "mem_load_file"`（Impor 支持 `elif`，不用重排缩进）。
- 改完必须自举重编：`impor\imporc.exe build bootstrap\imporc.impor -o impor\imporc_new.exe`，实测 180.6 s，产物 2,617,030 B；替换 `imporc.exe` 前先 `Stop-Process imporc,impor_native`，否则 `Copy-Item` 报 being used。然后再重编 CLI（66~92 s）替换 `impor_native.exe`。

### 二、`impor\std\zipread.impor`（约 220 行，纯 Impor）

只 import 自家 `std.inflate`（`inflate_raw`）和 `std.bytes`（`to_text`）：

- `open(path)`：`mem_load_file` 读全文件 → 从尾部反向找 EOCD（`PK\x05\x06`，最多回看 65557 字节）→ 返回 `{addr, size, cnt, cd}`。
- `entries(z)`：遍历中央目录（`PK\x01\x02`），取 method / 压缩后大小 / 原大小 / 局部头偏移 / 文件名。
- `read_text(z, e)`：跳到局部头（30 + 文件名长 + 扩展区长）取数据段；method 0 直接切片，method 8 交 `inflate_raw`。**压缩数据全程留在原生内存，一次都不进字符串。**
- 另有 `get` / `get_suffix` / `has` / `names` / `ends_with` / `close` / `last_error`。

### 三、索引 4 列 → 7 列

```
包名|版本|sha256|相对路径|弃用消息|依赖(name@range,逗号分隔)|标签(逗号分隔)
```

CLI 新增 `pk_zip_meta(zip)`：用 zipread 读包内 `impor.toml` 的 `[dependencies]` 段与 `tags = [...]`，返回 `"dep1@range,dep2\ntag1,tag2"`。`pk_idx_build` 每行写 7 列；`pk_idx_rows` 解析 `r[5]`/`r[6]`；`pk_json_text` 的 `requires`/`tags` 用 `pk_json_arr` 填真值。

原来 5 处手拼索引行的地方统一换成 `pk_idx_line7(...)`——其中 `pkg deprecate` 与 `pkg unpublish` 如果还用旧的拼法，写一次就会把第 6、7 列抹掉。

### 四、页面接上

- 门面页：卡片多一排标签药丸（`class="tg"`），`data-t` 让搜索框也能搜标签；数据源从手抄的 `tools\registry_site\index.txt`（4 列）换成 `dist\registry\index.txt`（pkg 生成的真索引）。
- 详情页：「依赖」栏不再是写死的"源上未声明"——空写"无依赖，自包含"，有则列 `<code>包@范围</code>`；新增「标签」栏，空写"源上没写标签"；弃用版本顶部加一行黄字提醒。

### 五、默认源地址改直连

`pk_registry()` 的默认值从 `https://everett131113.github.io/Impor/registry` 改成 `https://everett.is-a.dev/registry`。前者会 301 到 http 再跳 https，两次多余往返。

## 三个坑

1. **zip 内条目名两种布局**：13 个包是根级 `impor.toml`，argkit / filekit / webkit 是 `./impor.toml`（含 `./` 目录项）。`get` 精确匹配在 webkit 上返回 null，所以加了 `get_suffix` 按后缀匹配。
2. **页面只出 13 个包**：`build.impor` 用 `len(cur) > 0` 判断"这行有内容"，可 7 列索引最后一段是标签，argkit / filekit / strbox / webkit 四个包标签为空 → 整行被吞。改成 `col > 0` 后 17/17。
3. **自检断言过期**：`tools\pkg_dep_selftest.ps1` 里三处写死 `.Split("|").Count -eq 4/5`，索引变 7 列后 A/C/E 三项必红。改成 7 段 + 检查第 5 列的实际值。

## 验收（都是实跑）

- `mem_load_file`：读自身 exe `filesize=957 got=957`，前四字节 `80 75 03 04`（PK）；不存在的文件返回 -1；`impor run` 路径同样通（`size=5023 got=5023 sig=80,75`）。
- 索引逐包对照：17/17 的 deps 与 tags 与包内 toml 一致，不一致 0 个。
- 主页：15,693 B / 17 卡片 / 38 个标签药丸（13 个有标签的包 × 各 2~3 个，正好 38）。
- 详情页 17 页；strkit 页显示 `string` `text` `format` + "无依赖，自包含"；webkit 页显示"源上没写标签"。
- 线上（`https://everett.is-a.dev/registry`）：`index.txt` 17 行 × 7 列、strkit 行带 `string,text,format`；主页 38 药丸；strkit 详情页 3 药丸 + 标签行；推送 20/20 成功。
- 端到端：`pkg install strkit` 从线上装下来（sha 一致）→ `import strkit as s` → `s.slug("Hello Impor World")` 实跑输出 `hello-impor-world`。
- 自检：六支 15/0、7/0、7/0、7/0、11/0、7/0；前端 `selftest.js` 24/0、`pkg_parity.js` 0/22；`publish_registry.ps1 -Check` 通过。

## 限制

- `zipread` 只出**文本**（`bs.to_text` 遇 `0x00` 就停），所以能读包内 toml，还不能解二进制资源；`pkg install` 的解包路径**本轮没改**，仍走 `tar`。要彻底 0 依赖，还差一个"把解出来的字节写到调用方地址"的出口。
- 不支持 zip64 / 加密 / 多卷。
- 索引与包都不签名；17 个包的 `dependencies` 全空是真实情况（它们确实自包含），不是解析失败。

## 复跑

```powershell
cd "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0"

# 重建索引进 dist\registry（7 列）
.\impor_native.exe pkg index dist\registry

# 重新生成门面页 + 17 个详情页
.\impor_native.exe run tools\registry_site\build.impor

# 自检
pwsh -NoProfile -File tools\pkg_index_selftest.ps1
pwsh -NoProfile -File tools\pkg_dep_selftest.ps1
pwsh -NoProfile -File tools\publish_registry.ps1 -Check
```
