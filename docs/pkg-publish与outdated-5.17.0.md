# 发布自己的包：pkg publish / outdated / update（Impor 5.17.0）

## 现象

在这之前 `pkg` 只能"装"，不能"发"：`lib` 里那 5 个包只能手工压 zip、手工放位置、手工写索引，一旦改一行就得重来一遍。别人要用你的包，你得把 zip 发给他、告诉他放哪；`outdated` 也没有，只能自己拿 `pkg list` 和 `pkg avail` 对眼睛。

npm 的日常是 `npm init` → `npm install` → `npm publish` → 别人 `npm install 你的包` → `npm outdated` → `npm update`。这条路上 Impor 原来缺后三个。

## 为什么

发布 = 打包 + 算指纹 + 让源知道有新版本。索引已经有了（`index.txt` / `index.json`），打包系统有 `tar`，指纹有 `certutil`，所以不需要引任何东西，只要把这三步串起来、并且守住"版本号不可重用"这条规则。

版本号不可重用是必须的：`tar` 会把文件 mtime 写进 zip，同样内容两次打包得到的 sha256 不同。如果允许覆盖同版本，别人 `impor.lock` 里记的指纹会突然失配，`pkg check` 报"内容被改"，排查起来莫名其妙。

## 怎么做的

**`pkg publish [目录]`**

1. 读当前 `impor.toml` 的 `name` / `version`，缺一个就报错；
2. 源必须是本地目录（静态托管写不了，见下）；
3. `robocopy` 把包目录复制到 `.impor\pub`，**排除 `lib` / `.impor` / `node_modules` / `.git` / 已有 zip`**——避免把依赖打进包；
4. `tar -a -c -f` 压成 `<源>\<包名>\<包名>-<版本>.zip`；
5. `certutil` 算 sha256，按 `包名|版本|sha256|文件名` 写进源的 `index.txt`（同包同版本的行会被替换，不会出现两行）；
6. 目标 zip 已存在时**直接拒绝**：`版本号不能重用，改 impor.toml 的 version 再发布`。

**`pkg outdated`**

对每个已装的包，从源索引取它能装的最高版本（受项目 `impor.toml` 约束限制），比当前版本高就打一行 `^ 名 旧 -> 新（约束 …）`，最后告诉你有几个可升级。全部最新时只说一句"全部是最新可装版本"。

**`pkg update`**

`pkg upgrade` 的别名：按约束把已装包重装到源上最高版本。写惯了 npm 的人可以直接敲 `update`。

## 用法

```powershell
# 发布方
impor pkg registry D:\myreg      # 指到自己的源
cd D:\work\myplib
impor pkg publish                # 打包 + 打指纹 + 更新索引
# 改了代码就把 impor.toml 的 version 改成 1.1.0 再 publish，同版本会被拒

# 使用方
impor pkg install myplib             # 按 toml 约束装
impor pkg outdated                   # 看谁有新版
impor pkg update                     # 升上去
```

## 自检

`tools\pkg_publish_selftest.ps1`，7 项，**7 通过 / 0 失败 / 9 s**，全程不联网：

| 用例 | 期望 |
| --- | --- |
| A 首次发版 | zip 生成、`index.txt` 1 行、zip 里**不含 `lib/`**、有 `impor.toml` |
| B 重发被拒 | 退出 1，"已经在源里"，原 zip 长度不变（没被覆盖） |
| C 升版发布 | `index.txt` 2 行，1.0.0 与 1.1.0 都在 |
| D 别人装上 | 另一个工程 `install myplib`（约束 `>=1.1.0`）装上 1.1.0 |
| E outdated | 把本地版本改回 1.0.0 后报 `1.0.0 -> 1.1.0`、"1 个包可升级" |
| F update | 升到 1.1.0，再 `outdated` 说"全部是最新可装版本" |
| G 远程源被拒 | registry 指 http(s) 时 publish 退出 1，提示先发本地 |

原有三支照旧：`pkg_check_selftest` 15/0、`pkg_install_selftest` 7/0、`pkg_index_selftest` 7/0；前端侧 `selftest.js` 24/24、`pkg_parity.js` 0/22。

## 跟 npm 对照

| npm | impor pkg | 状态 |
| --- | --- | --- |
| `npm init` | `pkg init` | 有 |
| `npm install` | `pkg install` / `pkg add` | 有 |
| `npm uninstall` | `pkg remove` | 有 |
| `npm ls` | `pkg list` | 有 |
| `npm search` | `pkg search` | 有（读源索引） |
| `npm view` | `pkg avail` | 有 |
| `npm publish` | `pkg publish` | 有（本地源） |
| `npm outdated` | `pkg outdated` | 有 |
| `npm update` | `pkg update` / `upgrade` | 有 |
| `npm ci`（按锁装） | `pkg install`（按 toml + 锁校验） | 近似 |
| `npm run`（脚本） | — | 没有 |
| `devDependencies` | — | 没有 |
| `npm unpublish` / `deprecate` | — | 没有 |

## 已知局限

- **只能发到本地目录源**。静态托管（GitHub Pages）没有写入接口，发完要自己推 zip 和 `index.txt` 上去；源上没索引时再跑一次 `impor pkg index`。
- **没有 `deprecate` / `unpublish` / `yank`**。发错了只能改版本号往前发。
- **不做内容级去重**。同版本重发一律拒绝，哪怕内容完全没变。
- **没有 `devDependencies` 与 `run scripts`**。`impor.toml` 目前只有 `[dependencies]` 一节。
- **`outdated` 只看源上索引**，源没更新索引就看不到新版本。
