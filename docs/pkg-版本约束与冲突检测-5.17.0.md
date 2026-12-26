# pkg check：版本约束与冲突检测（5.17.0）

## 现象

改之前 `impor pkg check` 只做一件事：把 `impor.toml` 的 `[dependencies]` 念一遍，然后用 `fileexists` 看 `<lib>\<包名>` 在不在。由此有四类问题：

1. **不看版本**。`webkit = ">=2.0.0"`，实际装的是 1.0.0，照样打印“依赖齐了”。
2. **只看一个 lib**。`pk_lib()` 是二选一：当前目录有 `impor.toml` 就返回 `<项目>\lib`，否则返回 `<SDK>\lib`。项目里 `./lib` 是空的、包装在 SDK 的 `lib` 里时，全部依赖判缺失。
3. **没有冲突、没有环**。两个包对同一个包提了互斥的约束，或者 A 要 B、B 也要 A，都查不出来。
4. **根目录直接跳过**。Impor 自己的根目录没有 `impor.toml`（这是故意的，见下），于是 `pkg check` 打印 `[跳过] 当前目录没有 impor.toml` 返回 0 —— SDK 自带的 5 个包永远不受检查。

## 为什么

- 旧 `pk_check` 的实现里没有一处读 `version`，只有 `fileexists`。
- `pk_lib()` 的“二选一”是为 `pkg install` 决定装哪儿用的。用它当**查找**路径，就把“装在哪儿”和“去哪找”混成了一个概念。npm 的 `node_modules` 是逐级向上找，这里缺了这一层。
- 根目录不加 `impor.toml` 是有原因的：`pk_scope()` 用它的存在与否切换安装目标，一旦加上，`pkg install` 就从装进 SDK 的 `lib` 变成装进 `./lib`。所以不能靠“给根目录补个 toml”来解决第 4 条，只能让检查逻辑本身不依赖它。

改的过程中踩到三个真坑：

**坑 1：布尔不能当 1 用。** `pk_ver_sat` 一开始写 `return d >= 0`，调用处写 `if pk_ver_sat(v, c) == 1`。`d >= 0` 求值出的布尔和整数 `1` 不相等，于是**所有满足的约束都被判成不满足**，连 `webkit >=1.0.0` 对 1.0.0 都报错。冲突汇总里 `if pk_ver_sat(...) == 0` 同一个错，导致互斥的两条约束被判成“同时满足”。修复是把 `pk_ver_sat` 所有出口改成显式 `return 1` / `return 0`。

**坑 2：改 `.impor` 源码不会自动生效。** `impor_native.exe` 是 `impor\imporc.exe build launcher\impor_cli.impor` 的**编译产物**（1.19 MB，编一次 53–62 s）。改完源码直接跑 `impor pkg check`，看到的还是旧逻辑 —— 第一次就撞上了，输出跟改之前一模一样。必须先重编再替换：

```
impor\imporc.exe build launcher\impor_cli.impor -o %TEMP%\in_new.exe
copy /y %TEMP%\in_new.exe impor_native.exe
```

**坑 3：字符串比大小不可靠。** 环检测里原来写 `if len(a) < len(b) or (len(a) == len(b) and a < b)` 想定一个稳定的输出顺序，结果字符串的 `<` 在这个组合下不按预期求值，两个等长包名一律走进分支。改成命中即返回，不再比大小。

## 修复

`launcher/impor_cli.impor` 新增 9 个函数，重写 `pk_check()`：

| 函数 | 作用 |
| --- | --- |
| `pk_has` / `pk_index_of` | 列表里找元素、找下标（本来没有，避免依赖 `in` 的边界行为） |
| `pk_ver_nums` | `1.2.3-beta` → `[1,2,3]`，只取数字段，缺的补 0，全程位/字符判断不用浮点 |
| `pk_ver_cmp` | 三段数字逐位比，返回 -1 / 0 / 1 |
| `pk_ver_sat` | 解析 `>=` `<=` `>` `<` `==` `!=` 与裸版本，返回 **整数** 1/0 |
| `pk_cst_show` | 约束回显，空约束显示 `(任意版本)` |
| `pk_dep_pairs` | 读 `<dir>\impor.toml` 的 `[dependencies]` 段，返回 `[[名, 约束], ...]`，会剥值两侧的引号 |
| `pk_locate` | 按 `[项目 lib, SDK lib]` 顺序找第一个存在的包目录 |
| `pk_all_names` | 合并多个 lib 下的包名并去重 |
| `pk_pair_cycle` | 查 `A 依赖自己` 与 `A <-> B` 两包互依赖 |

`pk_check()` 现在做的事：

1. 组装查找路径 `libs = [pk_lib(), <home>\lib]`（两者相同时只留一个）。
2. 收集依赖声明：项目 `impor.toml`（有的话）算作声明者 `.`；`libs` 里每个带 `impor.toml` 的包各自算一个声明者。
3. 逐条判定：找不到包 → 失败；包没写 `version` → 打 `?` 跳过；约束不满足 → 失败；满足 → 计数。
4. 同一个包被多处要求时，用**实际装着的版本**统一复核，全都满足打 `v`，否则打 `x 冲突：<包> 被要求 <各约束>，实际 <版本>`。
5. 环检测，命中打 `x 循环依赖：A <-> B`。
6. 有失败 `return 1`，全绿 `return 0` —— 可以拿退出码卡 CI。

约束语法（与 `impor.toml` 一致）：

```
[dependencies]
webkit  = ">=1.0.0"
filekit = ">=1.0.0"
argkit  = "==1.0.0"
```

空值、`0`、`*` 都当“任意版本”；裸版本 `1.0` 等于 `1.0.0`。

真实工程用例 `apps/impor_web/impor.toml`（这个工程 `import webkit as wk` / `import filekit as fk`）：

```
$ cd apps\impor_web && impor pkg check
检查范围：...\apps\impor_web
  包目录：...\apps\impor_web\lib ; ...\lib
  包个数：5
  依赖声明：2 条

[通过] 2 项版本约束满足，无缺失、无冲突
```

把 `filekit` 那行改成 `">=9.0.0"` 后：

```
  x . 要 filekit >=9.0.0，实际 1.0.0

[失败] 1 个问题
```

## 锁文件：让 `impor.lock` 从装饰变守门

`impor.lock` 原来一直存在：`pkg install` / `pkg remove` 之后静默重写，格式是

```
[package."webkit"]
version = "1.0.0"
sha256 = "6534a8a9…"
```

但**没有任何代码读它**。写出来只为好看，`pkg check` 完全不比对 —— 你把 `lib` 里的包改烂、版本改乱、整个删掉，锁文件都还在原地安静地记着旧值。

写的过程中还发现两个真 bug：

1. **项目里 `pkg lock` 什么都不写，却报成功**。`pk_lock_quiet()` 开头有 `if not fileexists(lib): return 0`，而项目自己的 `./lib` 通常是空的，于是直接返回，一个字节都没写；子命令却照样打印“已写 impor.lock（0 个包）”。
2. **锁里所有版本都写成 `0`（部分场景）**。`pk_lock_text()` 用 `pk_ver(nm)` 取版本，而 `pk_ver` 内部只查 `pk_lib()`；项目作用域下 `pk_lib()` 是空的 `./lib`，取不到版本就退化成 `0`。

### 修复

| 新增 | 作用 |
| --- | --- |
| `pk_lock_libs` | 项目 lib + SDK lib，两处合并，lock 与 check 共用 |
| `pk_pkg_sha` | 指纹三级回退：安装产物 `.zip` → 单入口 `.impor` → `dir /s` 目录清单 |
| `pk_lock_find` | 先找项目 `impor.lock`，再找 SDK 根 |
| `pk_lock_parse` / `pk_header_name` / `pk_qval` | 解析锁文件为 `[[名, 版本, sha256], …]` |
| `pk_lock_has` | 锁里有没有这个包 |

`pk_check()` 多了一段锁校验，四类问题：

```
  x 锁 webkit 1.0.0，实际 1.0.1                      ← 版本漂移
  x 锁里锁着 demo_lib 1.0.0，lib 里没有这个包          ← 锁里有、装的没有
  x demo_lib_x 装着呢，但没进 impor.lock             ← 装的包没进锁
  x webkit 内容 sha256 不符（锁 6534a8a96373…，实际 74761d43242c…）
```

`pkg lock` 现在会打印真实落点，写不出来就报失败：

```
已写 C:\...\apps\impor_web\impor.lock（5 个包）
```

### 又多踩的三个坑

**坑 4：`dir` 的结尾行会让哈希永远不稳定。** 第三级指纹取的是 `dir /s /a-d` 的输出，而它最后一行是 `0 Dir(s) 74,745,200,640 bytes free` —— 磁盘剩余空间每秒都在动。结果 `pkg lock` 刚写完，紧接着 `pkg check` 就报 `demo_lib`、`std` 内容不符；同一目录连算两次哈希都不一样。修法是在管道里滤掉这一行：

```
dir /s /a-d "<目录>" | findstr /v /c:"Dir(s)"
```

**坑 5：`[package."x"]` 这行没有等号。** 解析走 `pk_qval`（从 `k = "v"` 取引号内），对表头取不到值返回空串，于是每个包的 `cur` 都为空、整份锁解析出 **0 个包**，`pkg lock` 愉快地打印“0 个包”。修法是给表头单独写一个 `pk_header_name`，只认第一个引号对。

**坑 6：早退挡在锁校验前面。** `pk_check` 里 `if len(reqs) == 0: say("..."); return 0` 在锁校验之前，而 SDK 根目录的依赖声明恰好是 0 条 —— 于是“有锁也不查”。改成不早退，让依赖、锁、环三段都跑完再汇总。

## install：从「有就装」到「按约束挑版本」

前面几步把「检查」做厚了，但**装**这一侧还停在旧世界：

- `pkg install webkittest` 只认三种固定路径（`<reg>\<包>\<包>.zip`、`<reg>\<包>.zip`），registry 里放十个版本也只能装到那一个写死名字的文件。
- `pkg install`（无参）只判 `fileexists(<lib>\<包>)`，装着 1.0.0 而约束写着 `>=1.2.0`，它会说「已就位」然后走人。
- `pkg upgrade` 就是把每个包原样 `install` 一遍，版本一点没动。

### 版本布局约定

一个版本一个文件，目录按包名分：

```
<registry>\webkittest\webkittest-1.0.0.zip
<registry>\webkittest\webkittest-1.2.0.zip
<registry>\webkittest\webkittest-2.0.0.zip
```

旧两种布局继续认（单版本 `<reg>\<包>\<包>.zip`、平铺 `<reg>\<包>.zip`），多版本优先。

### 修复

| 新增 | 作用 |
| --- | --- |
| `pk_ls_files` | 列目录下的文件名（原来只有 `pk_ls_dirs`） |
| `pk_reg_versions` | 从 `<reg>\<包>\` 里按 `<包>-<版本>.zip` 抽出可用版本 |
| `pk_pick` | 过滤出满足约束的版本、取最高 |
| `pk_dep_cst` | 读项目 `impor.toml` 里某个包的约束 |
| `pk_join_list` | 把可用版本拼成一行给报错看 |

`pk_install` 的行为：

1. 支持 `包名@约束`，例如 `impor pkg install webkittest@==1.0.0`。
2. 约束优先级：**命令行 `@` > 项目 `impor.toml` > 任意版本**。
3. 命中多版本就挑满足约束的最高版本，并打印「从本地 registry 取 webkittest 1.2.0（约束 <2.0.0）」。
4. 一个都不满足时报错并列出可用版本：

```
[失败] webkittest 有 3 个版本，没有一个满足 >3.0.0
       可用：1.0.0 1.2.0 2.0.0
```

5. 装完当场复核版本是否满足约束（手工 `install xxx.zip` 时这是唯一把关）。
6. `pkg install`（无参）不再只看目录在不在：已装版本不满足约束就重装，输出「本次补装 1」。

### 又踩的三个坑

**坑 7：注释和 `def` 挤到一行，编译器报的是 C 层的类型错。** 编辑时手滑把

```
def pk_locate(libs, nm)
    for L in libs
```

写成了 `def pk_locate(libs, nm)    for L in libs`，函数体的缩进被吞掉，生成出来的 C 报

```
error: incompatible types when returning type 'Val' but 'int' was expected
```

指向 `_build_tmp\..._12.c:17434` 和第 2498 行。Impor 这层的报错不会告诉你「这里有语法问题」，只能靠行号回原文看 —— 现在见到这类 `Val`/`int` 不匹配，第一反应就是回那一行看缩进。

**坑 8：`pkg` 靠 cwd 决定装到哪。** 写自检脚本时没在临时工程里 `Push-Location`，于是 `pkg install` 把测试包 `webkittest` 装进了 **SDK 自己的 `lib`**，还在 `.impor\artifacts` 留下三个 zip，锁文件一度变成 6 个包。已清理（`lib` 回到 5 个包、锁重新生成、artifacts 扫掉），自检脚本里也补了 `Push-Location $proj` 和收尾扫产物的逻辑。教训：任何 install 类测试都必须在临时工程目录里跑。

**坑 9：`$LASTEXITCODE` 会被中间命令改掉。** 断言函数里先 `Write-Toml` 再取 `$LASTEXITCODE`，拿到的可能是上一条无关命令的退出码；改成紧接 `& $exe pkg install` 之后立刻取值。

## 自检

装包侧另有一支：`tools\pkg_install_selftest.ps1`，7 项断言，跑一遍约 25 s（要造 registry、压三个 zip、跑六次 install），全程离线：

| 用例 | 期望 |
| --- | --- |
| A 取最高 `>=1.0.0` | 装上 2.0.0 |
| B 上限约束 `<2.0.0` | 装上 1.2.0 |
| C 精确约束 `==1.0.0` | 装上 1.0.0 |
| D 无解 `>3.0.0` | 退出 1，“没有一个满足 >3.0.0” + 可用版本列表 |
| E 命令行优先（toml `>=1.0.0`，命令行 `@==1.0.0`） | 装上 1.0.0 |
| F 已装不满足会重装（`>=1.2.0`，装着 1.0.0） | 装上 2.0.0，“本次补装 1” |
| G 装完 `pkg check` | 退出 0，“1 项版本约束满足” |

脚本在 `%TEMP%` 下造 registry 与临时工程，`finally` 里还原 registry 设置、删临时目录、扫掉 `webkittest-*.zip` 产物。

`tools/pkg_check_selftest.ps1`，15 项断言，跑一遍约 26 s（锁用例要算 sha、遍历目录，比纯约束慢得多）：

| 用例 | 期望 |
| --- | --- |
| A 约束满足 `webkit >=1.0.0` | 退出 0，输出“1 项版本约束满足” |
| B 版本不满足 `webkit >=2.0.0` | 退出 1，指名实际 1.0.0 |
| C 缺包 `nosuchpkg` | 退出 1，“找不到这个包” |
| D 同包多约束冲突 `>=2.0.0` 与 `<=0.9.0` | 退出 1，“冲突：webkit 被要求” |
| E 两包互依赖 | 退出 1，“循环依赖：filekit <-> webkit” |
| F 还原后回归 | 退出 0 |
| I 运算符合集 `<` 与 `==` | 退出 0 |
| J `!=` 命中失败 | 退出 1 |
| K 裸版本补零 `1.0` | 退出 0 |
| H 项目作用域（项目 `./lib` 为空，包在 SDK `lib`） | 退出 0，“2 项版本约束满足” |
| L 锁与 lib 一致（`pkg lock` 后立刻 check） | 退出 0，“锁与 lib 一致” |
| M 锁版本漂移（改 `filekit` 版本不重新 lock） | 退出 1，“锁 filekit 1.0.0，实际 1.0.1” |
| N 包内容被改（`webkit.impor` 追加一行） | 退出 1，“内容 sha256 不符” |
| O 锁里的包不见了（`argkit` 临时改名） | 退出 1，“锁里锁着 argkit” |
| G 三个 `impor.toml` 哈希与自检前一致 | — |

自检会临时改 `lib\filekit`、`lib\argkit`、`lib\webkit` 的 toml、追加 `webkit.impor` 一行、把 `argkit` 目录改个名、重写 `impor.lock`；`try/finally` 里全部还原，最后用哈希确认没留脏数据。

无回归证据：用新 CLI 重编 `apps/impor_web/build/dev_server.impor`，产物 **586,657 字节，与旧版完全相同**；新旧两个实例分别跑在 8848 / 8850，`/` `/bundle` `/body.html` `/imporc.js` `/impor_rt.js` `/nope` 六条路由逐字节 `-ceq` 全等（5387 / 16204 / 4678 / 44008 / 37514 / 45 字节）。

## 已知局限

- **不做 SAT**。只判“当前装着的版本能不能满足全部约束”，不会去解“该装哪个版本才不冲突”。和 `impor\versionsolve.py` 那句“不做 SAT”的立场一致。
- **环检测只查两包**。三包以上的长环（A→B→C→A）查不出来，需要递归或拓扑排序，留待后面。
- **`pkg install/upgrade` 现在读约束了，但仍不联网解 SAT**。装的时候按「命令行 > 项目 toml > 任意」挑最高可用版本，一个都不满足就报错；但它不会为了满足整棵依赖树去回退别人的版本。`versionsolve` 那套 Python 实现仍然没有接进 `impor_native.exe`。
- **多文件包的指纹偏弱**。`std` 这类没有单入口的包，指纹的是 `dir /s` 清单（文件名 + 大小 + 时间戳），抓不到“大小和时间戳都没变”的编辑。单入口包与有安装产物的包是直接哈希文件内容，不受这条限制。
- **锁不签名、不锁依赖树**。只记录“装了什么、什么版本、什么指纹”，没有 TSIG/签名，也不展开依赖关系；真正的依赖树锁定要等 `install` 读约束之后。
- **`check` 变慢了**。每个包一次 `certutil`、每个多文件包一次目录遍历，SDK 根 5 个包约 1 s 量级（15 项自检里反复调用，所以整脚本 26 s）。要做快就是加 `--no-hash` 跳过指纹，还没加。
