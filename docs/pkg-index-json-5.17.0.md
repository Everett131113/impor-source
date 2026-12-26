# `pkg index --json`：把 index.json 收回 CLI，顺手修掉一个会毁索引的 bug

版本：Impor 5.17.0 · 日期：2026-12-21 · 改动面：`launcher\impor_cli.impor`（`pk_idx_scan` / `pk_index_cmd` / 新增 5 个函数）

## 一、为什么要动

一个源，两套维护者：`index.txt` 由 `impor pkg` 自己写，`index.json` 由 `tools\publish_registry.ps1` 写。这样有两个后果：

- 谁的机器上没有 PowerShell，就写不出 json；
- 两者一旦跑的顺序错了（先 publish 再 index），txt 和 json 的包集合就不一样，而"哪个才是对的"没人说得清。

而且 ps1 里那段 `ConvertTo-Json` 是唯一还在依赖外部工具的地方 —— 说好的 0 依赖，在索引这一环破了口子。

## 二、做了什么

`impor pkg index [目录] [--json]`：`--json` 时在写完 `index.txt` 之后再写一份 `index.json`，格式与原 pkgmgr 完全一致：

```
{"packages":{包:{版本:{description,published,requires,sha256,tags,url,yanked}}},schema:1,updated:ISO}
```

几个实现细节：

- **手写序列化**。没有 JSON 内建，字符串转义只处理 `\` 和 `"`（说明文字里不该有控制字符）。
- **字段继承**。`published` 和 `description` 先到旧 json 里按"包名 → 版本 → 字段"三段定位捞一遍：捞到就沿用。所以重跑 index 不会把"首发时间"刷成"最近重建时间"，也不会因为包不在本地 `lib\` 里就把描述刷空（官方源 17 个包里只有 3 个在 SDK 的 lib 里）。
- **时间戳自己算**。`time()` 给 Unix 秒，用 `civil_from_days`（纯整数、15 行）还原成 `2026-12-21T01:38:25Z`。不需要任何日期库。
- **`yanked`** 由索引第 5 列（弃用消息）推出来：有消息就是 `true`。这条链路本来就在，`pk_idx_build` 会继承旧 txt 的第 5 列，不会被重扫抹掉。

## 三、顺手挖出来的 bug（比新功能重要）

**现象**：在官方源镜像上跑 `pkg index`，输出 `索引：4 个包、4 个版本`。而源上明明 17 个。

**为什么**：`pk_idx_scan` 只认 `<包名>\<包名>-<版本>.zip` 这一种命名。而线上 17 个包里 13 个是 **`<包名>\<包名>.zip`**（文件名不带版本号，版本只存在于索引里）。扫描器认不出这 13 个，于是：

- `pkg index` 会把 `index.txt` 从 17 行重写成 4 行；
- 那 13 个包的 `install` 立刻失效（索引里没有它们了）；
- 而且没有报错，只是"安静地少了一大半"。

这是**会毁索引**的 bug，且从"支持三种布局"那句注释看，它被误以为已经支持了。

**修复**：扫描时先看 `<包名>\<包名>.zip` 在不在；在就从旧索引里认这个包的版本（认不到就跳过，不瞎猜）；不在才走原来的 `<包名>-<版本>.zip` 分支。这样两种布局都对，且不带版本的布局优先。

## 四、验收（实跑数字）

在官方源镜像副本上跑 `pkg index --json`，与线上 `index.json` 逐字段对比：

| 对比项 | 结果 |
| --- | --- |
| 包数 / 版本数 | 17 / 17，与线上一致 |
| `sha256` 差异 | 0 |
| `url` 差异 | 0 |
| `description` 差异 | 0（17 条全部沿用旧值，没有一条变空） |
| `published` 差异 | 0（线上时间原样保留） |
| 生成的 `index.txt` | 17 行，与线上那份**逐行等价**（排序后完全相同） |
| `publish_registry.ps1 -Check` | 17 个 zip 校验通过、txt 与 json 一致 |

回归（替换 `impor_native.exe` 后）：

| 项 | 结果 |
| --- | --- |
| `impor_native.exe` | 1,502,699 B，sha256 `E0F2F00A949CE203…` |
| 根 `pkg check` | 通过（6 个包） |
| `apps\impor_web` 的 `pkg check` | 通过（2 项约束 + 开发依赖 1 条） |
| 六支自检 | 15 / 7 / 7 / 7 / 11 / 7，全 0 失败 |
| 前端 `selftest.js` | 24 通过 / 0 失败 |
| 前端 `pkg_parity.js` | 差异 0 / 22 |

顺带处理的一件旧账：`lib\` 在半夜被改过（新增 `py`、`std` 与 `demo_lib` 内容变了），两个 `impor.lock` 都跟不上，`pkg check` 一直红。跑了两次 `impor pkg lock` 重锁（6 个包），两个工程都恢复绿。这属于状态对齐，没动 `lib` 里任何内容。

## 五、限制

- `requires` 恒为 `[]`：索引 txt 没有依赖列，要填得先给索引加第 6 列（或者从包里的 `impor.toml` 读，但那要被装下来才知道）。
- `tags` 恒为 `[]`，同样没有来源；`index.json` 里现有的 tags 也全是空的。
- `description` 的第一来源是旧 json，第二来源才是 `<项目>\lib\<包名>\impor.toml`。所以"给包改名描述"要改 lib 里的 toml 并删掉旧 json 对应字段，否则会一直沿用旧值。
- `tools\publish_registry.ps1` 没有删除：它还负责"四道校验 + 待推清单"，比 CLI 现在做的多。但它不再是 json 的唯一出口，`-Check` 模式可以单独当验证器用。

## 六、复跑

```
impor pkg index <源目录> --json
# 期望：已写 <源>\index.txt / 已写 <源>\index.json（schema 1，17 条）
```

在真源上跑之前，先 `publish_registry.ps1 -Check` 留一份基线，跑完再比一次；`pkg index` 会重写 txt（内容等价、顺序可能变）。
