# Impor 工具集

给 Impor 5.8.0 配的六件桌面工具。全部是本地 tkinter 程序，只调度你机器上已有的 `impor` 命令，**不改语言本体、不引入第二套流程、不联网**。

---

## 一、怎么开始

## 一、怎么开始

**双击 `Impor工具集.exe`**。它自带 Python 运行时，拷到没装 Python 的电脑上也能直接开。

| 双击这个 | 需要 Python | 说明 |
|---|---|---|
| `Impor工具集.exe` | **不需要** | 独立程序，11.1 MB，启动时先解包 1–2 秒 |
| `启动Impor工具集.pyw` | 需要 | 源码版入口，改了 `.py` 之后用这个测 |
| `启动Impor工具集.lnk` | 需要 | 同上，绑 `python3.11\pythonw.exe`，带 Impor 图标 |
| 各工具目录里的 `启动XXX.pyw` / `启动XXX.lnk` | 需要 | 跳过启动器，直接开那一个 |

- `.exe` 和 `.pyw` **共用同一个 `config.json`**（就在 exe 旁边），改一次两边都生效。
- 启动器点了「打开」之后，每个工具是**独立进程**：关掉启动器不影响已经开的窗口。
- `.pyw` 按**自身位置**定位脚本，整个文件夹随便挪都不会坏；`.lnk` 写的是绝对路径，搬家后会失效，改用 `.exe` 或 `.pyw` 即可。
- 首次运行若没找到 `config.json`，会在程序旁边生成一份默认的。装在别处就点启动器里的「改路径」，改完重启生效。

---

## 二、六件工具

### 1. 发布中心 `发布中心\release_center.py`

发版那天用。七个按钮对应七步，也可以点「一键全套」：

| 步骤 | 做什么 |
|---|---|
| ① 环境与版本检查 | Python / tkinter / 主树 `VERSION` / 发布目录 是否存在 |
| ② 回归 107 项 | `impor test` |
| ③ release-check | `impor release-check` |
| ④ 打包 | `tools\pack_release.py`，输出到 `IMPOR_OUT` 指定的发布目录 |
| ⑤ 同步镜像 | robocopy 到 `ImporWorkAI` 镜像 |
| ⑥ 回灌 D 盘 | 同步到 `D:\ImporWork\impor471` 开发树 |
| ⑦ 校验三处一致 | 比 `VERSION`、zip 名内嵌版本、`update.json` 版本 |

以前这套要在三个窗口里手动敲，现在是点七下，失败一步就停在那儿不再往下走。

### 2. 项目工作台 `项目工作台\impor_studio.py`

平时写代码用。左边选项目、选文件，中间编辑（`Ctrl+S` 保存），右边一排动作：

- **新建项目**：四种模板 `script` / `lib` / `game` / `pkg`，实际调用 `impor new NAME --template X`
- **运行**：`impor run`
- **编 exe（C 后端）**：`impor build -o OUT`，功能最全
- **编 exe（自足 AOT）**：`impor native build`，不依赖 Python
- **注入图标**：编完 exe 再调 `impor\peicon.apply_icon(exe, ico)`
- **错误码跳转**：报错里的 `E1008` 直接连到 `docs\errors.md`

`editor.py` 是 313 KB 的单文件编辑器，功能已经很多，这里不重叠——工作台只补「项目级」的视角（多文件、模板、出 exe），不往编辑器里再塞按钮。

### 3. ImporOS 图形前端 `ImporOS图形前端\imporos_gui.py`

不想记 shell 命令时用。

- 左边是真实 `root\` 文件树，双击文件 = `cat`，双击目录 = `ls -l`
- 中间是终端，命令有回显，输出原样保留（UTF-8）
- 右边 13 个快捷指令：`help` `ver` `ls` `cat` `ps` `mem` `sysmon` `calc` 等
- 支持 ↑↓ 翻命令历史、重启、清屏、跑内核自检（51 项断言）

ImporOS 本身是 `ImporOS.exe` + 30 条 shell 命令 + 20 项 syscall + 6 个用户态程序，这里只是给它套一层窗口，内核一行没动。

### 4. 工具箱 `工具箱\toolbox.py`

15 个检查命令一排放，点一下就把结果贴在下半屏：

`check` `check-types` `lint` `fmt` `check-fmt` `ir` `run` `conformance` `stability` `doctor` `sys-check` `env` `bench` `syntax` `release-check`

第二个标签页是**错误码速查**：从 `docs\errors.md` 解析出 29 个错误码（`E1008` 名字未定义、`E2002` 已删除的历史写法……），带「为什么」「修复」「文档锚点」。专门防 5.8 删掉 `func` / `1..5` 之后踩老坑。

### 5. 学堂 `学堂\learn.py`

19 关闯关练习，分六组：

| 组 | 关 |
|---|---|
| 入门 | 你好世界、变量、运算、字符串、输入输出 |
| 流程 | if、while、for |
| 函数 | def、递归（斐波那契） |
| 数据 | 数组、字典、切片 |
| 进阶 | struct、enum + match、exception、管道 `\|>`、闭包 |
| 综合 | 成绩统计、求最大值 |
| 自由 | 自己写点东西，不判分 |

关键设计：**判分用你本机的 `impor run`，不用任何在线内核**。所以这里学到的写法，在你机器上一定跑得通。旁边那个「Impor 在线运行台」用的是 3.11 语法（`func`、`1..5`、`keys()`），在 5.8 下会直接报 `E2002`，所以没有拿它当判分器。

进度存在 `progress.json`，关掉再开还在。

### 6. 包商店与更新器 `包商店与更新器\pkg_store.py`

两个标签页：

- **包管理**：`list` `search` `install` `remove` `check` `lock` `upgrade` `registry` `init`，把 `impor pkg` 的九个子命令铺成按钮，工作目录可切
- **版本与更新**：六张卡片 `local` / `remote` / `channel` / `zip` / `vsix` / `state`，读 `update.json` 比对版本，并对最新 zip 逐条目算 SHA256

目前 `registry` 是指向本地目录的，没有做远端源——这是刻意留的，远端源一接就得考虑签名和信任链，不是现在该做的事。

---

## 三、依赖与边界

- **独立 exe**：`Impor工具集.exe` 自带 Python 3.11.5 + Tk 8.6，**不需要目标机器装 Python**
- **源码版**：`D:\编程软件\python3.11\python.exe`（3.11.5, 64 位），`pythonw.exe` 同目录，tkinter 8.6
- **系统**：Windows 11（x64），cmd/PowerShell 不需要
- **不改的东西**：Impor 词法/语法/编译器、ImporOS 内核、`editor.py`、官网、在线运行台
- **不联网**：更新器读的是本地 `update.json` 和本地 zip
- **路径全在 config.json**，没有散落在代码里的硬编码
- **打包后路径规则**：脚本在解包目录（`sys._MEIPASS\app\`，只读），`config.json` / `progress.json` 写在 exe 旁边（可写）。所以 exe 可以放在任何有写权限的目录里。

---

## 四、这一版做过什么验证

| 项目 | 结果 |
|---|---|
| 六个工具 `--selftest`（源码模式） | 全过 |
| 六个工具 `--selftest`（**exe 模式**，`--tool X --selftest`） | 6 / 6 exit 0 |
| 学堂 `--judge-all` 逐关判分 | **19 / 19 通过**（自由关不计） |
| 真窗口冒烟（源码版，pythonw 启动，等 4 秒看存活） | **7 / 7 存活** |
| 真窗口冒烟（**exe 版**，启动器 + 工作台 + 学堂 + ImporOS） | **4 / 4 存活**，无崩溃日志 |
| exe 启动器自检回读六个脚本 | 6 / 6 True，`frozen=True` |
| 七个快捷方式回读 TargetPath / Arguments / 图标 | 7 / 7 正确 |
| `启动Impor工具集.pyw --selftest` | 通过 |

exe 的 SHA256：`1E83C982A2019CFD9B7200D32E092EF3636D18C4B066FCEA7B60C6FCD23A0E65`（11,636,812 字节）

`_smoke.py` 是源码版冒烟脚本；`impor_toolset.spec` 是打包配置，改了代码之后重新打包：

```
cd 工具集目录
D:\编程软件\python3.11\python.exe -m PyInstaller --clean --noconfirm impor_toolset.spec
```

---

## 五、放进 `Impor_Master_Files` 之后要做什么

这个文件夹已经在 `Impor_Master_Files` 里了，是自包含的。

1. 双击 `Impor工具集.exe`（**不用 Python**，位置随便放）
2. 若换了机器或路径，点启动器里的「改路径」——**主树 / 发布目录 / 镜像 / D 盘树 / ImporOS / 项目根**这六个是外部路径，写在 exe 旁边的 `config.json` 里
3. 想恢复带图标的快捷方式：右键 `.exe` → 发送到 → 桌面快捷方式

---

## 六、目录一览

```
Impor_Toolkit\
├─ Impor工具集.exe            ← 主入口（双击这个，不需要 Python）
├─ 启动Impor工具集.pyw        ← 源码版入口
├─ 启动Impor工具集.lnk
├─ launcher.py               启动器
├─ main_entry.py             打包入口（--tool 分派）
├─ impor_paths.py            共享模块：路径 / 子进程 / SHA256 / 版本读取
├─ impor_toolset.spec        PyInstaller 打包配置
├─ config.json               七个路径，首次运行生成
├─ _smoke.py                 真窗口冒烟脚本
├─ _assets\impor-lang.ico    图标
├─ 发布中心\                  release_center.py + 启动入口
├─ 项目工作台\                impor_studio.py + 启动入口
├─ ImporOS图形前端\           imporos_gui.py + 启动入口
├─ 工具箱\                    toolbox.py + 启动入口
├─ 学堂\                      learn.py + 启动入口（首次玩会生成 progress.json）
└─ 包商店与更新器\            pkg_store.py + 启动入口
```

