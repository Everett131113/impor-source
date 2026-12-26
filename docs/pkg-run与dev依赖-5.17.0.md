# npm run 与 devDependencies 的对应物：pkg run / [dev-dependencies]（Impor 5.17.0）

## 现象

前端这边日常是 `npm run dev` / `npm run build` / `npm test`。Impor 之前没有：

- 起了 dev server 得手敲一整行 `impor build build\dev_server.impor -o build\dev_server.exe` 再 `build\dev_server.exe 8788`；
- 测试得记 `node test\selftest.js` 的相对路径，cwd 一错就跑不起来；
- 开发期要用的包（比如测试辅助、dev server 依赖）只能塞进 `[dependencies]`，于是别人 `pkg install 你的包` 时被迫装一堆他根本用不上的东西——npm 里这叫 devDependencies，Impor 里没这个概念。

## 为什么

`[scripts]` 放在 `impor.toml` 里，因为那是项目唯一的声明处；执行交给 `cmd.exe`，因为命令串里会有 `&&`、重定向、`node` 这种要 shell 解释的东西。三条硬要求：

1. **cwd 固定为项目根**。`node test/selftest.js` 这种相对路径只有在根目录下才对；如果按调用者 cwd 跑，在子目录里敲就挂。
2. **退出码原样返回**。CI 和批处理只看退出码，脚本失败而 `impor` 返回 0 是最坏的行为。
3. **dev 依赖只在本地生效**。装要装（本地开发要用），查要查（版本不对要报），但不随包下发（下游不该被迫装你的测试工具）。

## 怎么做的

**段级读取**（原来 `pk_toml_get` 只做全文搜 `键 =`，不分段，两个段里有同名键就串了）：

```impor
def pk_sec_rows(dir, sec)   # 只取 [sec] 段里的 `键 = 值` 行，遇到下一个段头收工
def pk_kv_name(s)           # 取等号左边的键名
def pk_sec_get(dir, sec, key)
```

**`pkg run`**：无参列脚本（名字 + 命令原文），有参就找同名脚本、`say("> " + cmd)` 回显、`system(cmd)` 执行、把这个退出码当自己的退出码返回；多余的参数原样接在命令后面。找不到脚本时返回 1 并列出可用脚本。

**`[dev-dependencies]`**：`pk_dev_pairs(dir)` 读段；`pk_dep_cst` 在 `[dependencies]` 找不到时回退查 dev 段（版本选择要认这个约束）；`pk_install` 无参时把运行依赖与 dev 依赖合并去重后统一装，输出里写明"其中开发依赖 N 个"；`pk_check` 单独跑一轮 dev 校验，报 `x (dev) 要 dl >=1.0.0 —— 开发依赖没装`。**只查当前项目的 dev 段，不查依赖包的 dev 段**——这就是"不往下传"的实现方式。

顺带修了三个会让这条链"看起来能用其实不通"的旧问题：

| 问题 | 现象 | 修法 |
| --- | --- | --- |
| PATH 上的 `impor.cmd` 把 `impor pkg publish` 转给 Python `pkgmgr` | 原生 publish 明明实现了，敲 `impor pkg publish` 跑的却是 CPython 那套，行为不一致且违背 0 依赖 | 删掉 `pkg publish` / `pkg pack` 两条转发，让原生 CLI 自己接 |
| `pkg publish` 把 `impor.lock` 打进 zip | 别人装你的包后，`pkg check` 拿着你的锁报"锁里锁着 X，lib 里没有" | robocopy 的 `/XF` 加 `impor.lock` |
| 启动器缓存 `pkg.txt` 指向已改名的老路径 | 每次启动都要扫桌面找 SDK，慢且可能命中别的副本 | 把缓存写成当前 SDK 路径 |

## 用法

```toml
# apps/impor_web/impor.toml
[dependencies]
webkit = ">=1.0.0"
filekit = ">=1.0.0"

[dev-dependencies]
argkit = ">=1.0.0"

[scripts]
test = "node test/selftest.js"
parity = "node test/pkg_parity.js"
check = "impor pkg check"
build-dev = "impor build build/dev_server.impor -o build/dev_server.exe"
```

```powershell
impor pkg run                 # 列：test / parity / check / build-dev + 每条命令原文
impor pkg run test            # > node test/selftest.js → 24 通过 / 0 失败
impor pkg run check           # 连 dev 依赖一起查
impor pkg install             # 运行依赖 + 开发依赖一次装齐
```

## 自检

`tools\pkg_run_selftest.ps1`，8 项，**8 通过 / 0 失败 / 10 s**，全程离线（本地源里造一个 `dl 1.0.0`）：

| 用例 | 期望 |
| --- | --- |
| A 列脚本 | 退出 0，3 条，含 `hi` 与命令原文 |
| B 跑脚本 | 退出 0，输出 `run-ok` |
| C 退出码透传 | 脚本 `cmd /c exit 7` → `impor` 退出 **7** |
| D 参数透传 | `pkg run args a1 a2` → `got a1 a2` |
| E 无 scripts 段 | 退出 1，提示"没有 [scripts] 段"+ 写法示例 |
| F 无 impor.toml | 退出 1，提示要 impor.toml |
| G 未知脚本 | 退出 1，列出可用脚本 |
| H dev 依赖 | 装前 `x (dev)` 退出 1 → `install` 连带装 → `check` 退出 0 |

五支 pkg 自检现在全绿：check 15/0、install 7/0、index 7/0、publish 7/0、run 8/0。

## 跟 npm 对照

| npm | impor pkg | 差异 |
| --- | --- | --- |
| `npm run <s>` | `pkg run <s>` | 一致：cwd=项目根、退出码透传 |
| `npm run`（列） | `pkg run` | 一致 |
| `npm run x -- a b` | `pkg run x a b` | 不需要 `--`，多余参数直接接在后面 |
| `pre<script>` / `post<script>` | — | 没有钩子 |
| `devDependencies` | `[dev-dependencies]` | 都装、都进锁、都不往下传 |
| `node_modules/.bin` 注入 PATH | — | 没有；命令直接写 `node …` / `impor …` |
| `npm ci` | `pkg install` | 按 toml + 锁校验，不做整树回退 |

## 已知局限

- **没有 pre/post 钩子**，也没有 `&&` 之外的串行编排约定——复杂流程写进一条命令或一个 `.ps1`。
- **不注入 `node_modules/.bin` 到 PATH**。Impor 的包没有可执行入口的概念，命令里显式写解释器。
- **脚本在 `cmd.exe` 下跑**，不是 PowerShell；`$env:X` 这种写法不通，要用 `%X%`。
- **dev 依赖会进 `impor.lock`**（跟 npm 的 lockfile 一致），所以别人拿到的锁里会有 dev 条目；`pkg check` 只对当前项目校验 dev 段，不会因此报错。
- **`impor install`（不带 `pkg`）仍转给 Python `pkgmgr`**：那是全局包老入口，本轮不擅自改语义；项目内的安装一律走 `impor pkg install`。
