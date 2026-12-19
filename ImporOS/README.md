# ImporOS 1.6

用 **Impor（I++）** 从零写的**原生 x86-64 系统外壳**：内核服务 + 公共库层 + 命令解释器 + 用户态程序，编译成单个自足 exe，运行时不依赖 Python、不依赖任何 .impor 解释器。

```
ImporOS.exe   ← 纯 Impor 源码 → C 后端 → gcc 原生机器码，单文件约 1.75 MB（仅依赖系统 DLL，零第三方依赖）
```

## 这是什么，不是什么

**是**：一个按操作系统方式组织起来的系统程序。
- 有自己的内核启动流程（自检 → 内存 → 文件系统 → 进程表 → 系统调用表 → 账户 → init/shell → rc.boot）
- 有自己的虚拟文件系统（真实目录挂载 + `/bin` `/dev` `/proc` 虚拟挂载）
- 有自己的页框分配器、进程表、时间片轮转调度器
- 有 20 项系统调用表，`syscall.invoke` 会真正执行调用、并在执行前做**权限拦截**
- 有 15 个模块、317 个函数的公共库层（console / lib / textlib / mathlib / pathlib / fmtlib / win / net / user / crypto / tui / drv / intr / edit / gui / pkg）
- 有支持管道 `|`、输入 `<`、输出 `>` `>>` 的命令解释器与 6 个用户态程序
- 能起**真正的子进程**并持有真句柄：`run/start/exec/bg` 起任意外部程序或 cmd 命令，`kill` 直接 `TerminateProcess` 强杀
- 有**网络**：Winsock 原始 TCP、DNS、HTTP 客户端、本地 HTTP 服务端，全在 `.impor` 里自己拼
- 有**多用户与权限**：`/etc/users` 账户表、登录会话、djb2 口令摘要、属主表，`root/user/guest` 三档
- 有**字符窗口系统与全屏文本编辑器**：字符格屏幕、边框窗口、叠加对话框、ANSI 渲染，`edit` 支持方向键/Ctrl-S/Ctrl-Q 与 `-b` 批量命令
- 有**设备驱动层**：con/kbd/disk/tmr/net/null 六个设备挂 `/dev`，`open/read/write/ioctl` 与计数统计
- 有**软中断层**：8 个中断向量、屏蔽字、64 条待处理队列，`fire` 触发、`poll` 探测、`service` 派发
- 有**图形界面上层**：桌面 + 多窗口 + 侧边菜单 + 状态栏的字符窗口 GUI，另有三条真 Win32 通道（桌面度量、原生消息框、真窗口抓句柄操控）与一条 GDI 真像素通道（全屏色块绘制）
- 有**包管理器**：明文本 `.imsh` 包、依赖递归安装、SHA-256 指纹校验、本地仓库与远程 URL 安装

**不是**：不能用 QEMU/真机引导的裸机内核。
裸机版需要自写引导扇区、进入保护模式/长模式、驱动 VGA 与键盘，并在 QEMU 里验证；本机没有 QEMU、nasm、gcc 裸机工具链，所以这一版采用「原生 exe 承载内核服务」的形态，先把操作系统的**结构与服务**做实，引导层留作下一步。

**也不是**：像素级图形窗口、ring0 驱动、硬件中断。
1.6 把其中三条做成了实测能力：屏幕尺寸按真控制台自适应（探不到才兜底 20×76）、鼠标（键鼠事件都能读）、以及一个能改名/移动/绘制的真 Win32 窗口（借系统对话框，`CreateWindowEx` 的 12 参数上限仍未突破，见 1.6 节）。驱动仍是**用户态设备模型**、中断仍是**软中断/事件队列**——这两块在用户态 exe 里做不成真的，命名与文档里继续标边界，不冒充内核态能力。

## 快速开始

| 操作 | 做法 |
|---|---|
| 启动 | 双击 `启动ImporOS.bat`（或直接 `ImporOS.exe`；exe 会自己把控制台切到 UTF-8） |
| 无人值守自检 | `ImporOS.exe --selftest`（243 项断言 / 26 组，全过退出码 0） |
| 跑脚本 | `ImporOS.exe --script demo.imsh`（每行一条命令，跳过空行与 `#`） |
| 只跑一个程序（子进程模式） | `ImporOS.exe --app calc 1+2*3` |
| 版本 / 用法 | `ImporOS.exe --version` / `ImporOS.exe --help` |
| 重新编译 + 自检 | `pwsh -File build.ps1`（或双击 `构建ImporOS.bat`；需要 Impor 5.6.0 + Python + gcc，只在编译期需要） |
| 浏览库 | lib 看模块总表，lib textlib 看单个模块的函数表，libtest 跑 52 项库回归 |
| 看图形能力 | `gui size`（桌面像素 + 真控制台行列） `gui paint`（GDI 真像素） `gui win`（起真 Win32 窗口并改名/移动/绘制/关闭） `gui`（字符窗口演示，可鼠标操作） |

首次启动会在 exe 同目录生成 `root\`，那就是 ImporOS 的「C 盘」：

```
root\
  home\        用户目录（notes.txt 记笔记；多用户后每个账户一个 /home/<名字>）
  etc\         rc.boot（开机脚本）、motd（欢迎语）、users（账户表）
  var\log\     预留日志目录
  .trash\      回收站（rm 进来的文件）
  .tmp\        内核临时文件（run/start/exec 的输出）
```

## 命令表（67 条）

| 分类 | 命令 |
|---|---|
| 文件系统 | `pwd` `ls [-l]` `cd` `cat` `echo` `touch` `mkdir` `rm` `mv` `tree` `stat` `cp` `du` `find [-d N]` |
| 文本工具 | `wc [-l] [-w] [-c]` `grep [-i] [-v] [-n]` `head [-n N]` `tail [-n N]` `sort [-r] [-n]` `uniq` `hash [-f 文件] 文本` |
| 管道与重定向 | `a | b | c`、`cmd < 文件`、`cmd > 文件`、`cmd >> 文件（追加）` |
| 进程 | `ps` `spawn 名字 [页数]` `kill <pid 或作业号>` `run 程序 [参数]` `start 程序 [参数]` `wait 作业号` `exec 命令` `bg 命令` |
| 网络 | `net` `dns 域名` `http [-h] URL`（别名 `fetch`） `wget URL 路径` `serve [端口] [请求数]` |
| 用户与权限 | `login 用户名 [口令]` `logout` `whoami` `su 用户名 [口令]` `useradd 名字 [角色] [口令]` `userdel 名字` `passwd 名字 新口令` `users` `chown 路径 用户名` `chmod <644|rwxr-xr-x> 路径` |
| 编辑器 | `edit 文件`（交互全屏） `edit -b 文件 set 行 文本 ins 行 文本 del 行 rep 旧 新 find 词 save` |
| 图形界面 | `gui`（桌面演示，键鼠都能操作） `gui text`（整屏文本快照） `gui size`（桌面像素 + 真控制台尺寸） `gui paint`（GDI 真像素绘制，需在真窗口里跑） `gui win [标题]`（起真 Win32 窗口并操控） `gui msg 文本`（消息框） |
| 驱动 | `drv` `drv list` `drv probe` `drv stats` `drv read 设备` `drv ioctl 设备 命令 参数` |
| 中断 | `intr` `intr list` `intr fire <IRQ> [来源]` `intr mask <IRQ> <on|off>` `intr poll` `intr service` `intr install <IRQ> 处理名` `intr stats` `intr step` |
| 包管理 | `pkg` `pkg list` `pkg avail` `pkg install <名字>` `pkg install --url <url>` `pkg remove 名字` `pkg info 名字` `pkg verify 名字` `pkg run 名字` |
| 内存 | `mem` `free` |
| 内核 | `sysmon` `syscall` `dmesg` `uptime` `date` `ver` |
| 用户态程序 | `calc 1+2*3` `count 文件或文本` `note 内容` `hello` |
| 库 | `lib [模块名|all]` `libtest` |
| 会话 | `help` `history` `clear` `exit` |

小技巧：
- 跑任意 Windows 程序：`exec ver`、`exec dir C:\Windows`、`exec notepad`（`exec`/`bg` 要 root）
- 长任务后台化再强杀：`bg ping -n 60 127.0.0.1` → `ps` 看到 `pid=xxxxx` → `kill 1` 立刻消失，退出码 1
- 看外网通不通：`dns www.baidu.com`、`http -h http://example.com`、`http -h https://example.com`（https 走系统 WinHTTP 做 TLS）
- 当文件服务器：`serve 18080`，浏览器访问 `http://127.0.0.1:18080/etc/motd`
- 换身份：`useradd alice user secret` → `login alice secret` → 写 `/etc/x` 会当场被 `syscall` 拒掉 → `logout`
- 改权限位：`chmod 600 /home/alice/note.txt`、`chmod rwxr-xr-x /home/alice`，`stat` 会显示 `rw------- (600)`
- 算摘要：`hash abc`（= `ba7816bf8f01cfea…20015ad`）、`hash -f /etc/motd`
- 真子进程：`run calc 1+2*3` 看它自己的输出与退出码；`start calc 2+3` 立刻返回作业号，`wait 1` 收结果
- `/bin` 是程序注册表，`ls /bin` 看得到 6 个程序；`/proc` 有 `ps` `meminfo` `uptime` `version` `self`
- 开机自动执行 `/etc/rc.boot` 里的非注释行
- 全屏写文件：`edit /home/notes.txt`（方向键移动、Ctrl-S 存盘、Ctrl-Q 退出、Ctrl-F 查找）
- 脚本改文件：`edit -b /tmp/a.txt set 1 第一行 ins 2 第二行 rep 旧 新 save`，一条命令干完
- 看设备：`drv list` 六个设备、`drv probe` 逐个自检、`drv stats` 看调用计数
- 玩中断：`intr fire 2 手动` → `intr service` 派发一条 → `intr stats` 看次数
- 装包：`pkg avail` → `pkg install demo`（自动先装 `# deps:` 里的依赖）→ `pkg run demo` → `pkg verify demo`

## 1.6 做了什么（P6）：把 1.5 标出的边界做掉

1.5 交付时写了四条边界：屏幕固定 20×76、没有鼠标、建不了真窗口、驱动是用户态模型 + 软中断。这一版把**前三条**做掉，第四条如实保留（见下面边界段）。仍然只用 `.impor`，没有引入第二种语言做运行时。

**① 屏幕尺寸不再写死**：`win.con_probe` 用 `CreateFileA("CONOUT$")` + `GetConsoleScreenBufferInfo` 读真实缓冲尺寸（cmd 里实测 120 列 × 30 行，pwsh 下是 120×60 的缓冲），`tui.probe` 把结果夹在 12–60 行、40–200 列之间再缓存，`default_rows/default_cols` 直接吃探测值；探不到真控制台（管道、无桌面会话）才兜底 20×76。`gui size` 会同时打印桌面像素与真控制台字符尺寸。

**② 鼠标能用了**：`ReadConsoleInputW` 读 `INPUT_RECORD`。"读不了"其实一直能读——结构体不需要写，只要 `ffi_alloc` 一块缓冲交给系统填，再用 `ffi_read_i64` 按偏移取字段：EventType@0、KEY_EVENT 的 vk@10 / uChar@14、MOUSE_EVENT 的 x@4 / y@6 / buttonState@8 / eventFlags@16。`win.input_read` 解出这些，`win.input_peek` 只看类型不消费（键盘事件继续留给 CRT 的 `kbhit`/`getch`）。`gui demo` 的菜单可以鼠标点，`edit` 左键点正文就把光标跳过去。

**③ 真 Win32 窗口**：`CreateWindowExA` 要 12 个参数、C 后端 `ffi_call` 上限 8 个，这条硬墙没变。绕过办法是换一个参数更少的入口：`win.win_open(title, …)` 用 `_wspawnl` 起一个 `ImporOS.exe --winhost <标题>` 子进程，子进程弹系统对话框（边框、标题栏、按钮都是真的），父进程用 `FindWindowA` 抓到那个跨进程真句柄，随后 `SetWindowTextA` 改名、`MoveWindow` 移动改尺寸、`GetDC + FillRect + TextOutA` 在客户区画自己的内容、`PostMessageA(WM_COMMAND, IDOK)` 关掉。`gui win` 一条命令跑完整条链路（3 秒后自动关）。

- 诚实边界：窗口的消息循环在子进程里由系统对话框过程跑，Impor 造不出自己的 `WndProc`（`rt_ffi_sym` 只能按"库名 + 函数名"取符号，不能按地址调用自己拿到的函数指针）。所以窗口能建、能改、能画、能关，但**不能承载 Impor 自己的重绘逻辑**：缩放窗口不会重排，`WM_PAINT` 之后的像素仍是最后画的那张。

**④ 真像素绘制**：`GetDC(0)` 拿整个屏幕的设备上下文，`CreateSolidBrush + FillRect` 画色块、`TextOutA` 写字，画完 `ReleaseDC + RedrawWindow` 让系统重画桌面（不留痕）。`gui paint` 是这条链路的演示（管道里会拒绝执行，必须在真窗口里跑）。

**⑤ 内存构造（上面几条的地基）**：以前说"写不了内存结构"，其实通道一直有，只是没用：`ffi_alloc` 拿清零内存、`memset` 清、`sscanf("%d", …)` 写 4 字节整数、`MultiByteToWideChar` 把 UTF-8 直写成 UTF-16 宽串、`memcpy` 写字节串，再用 `ffi_read_i64` / `ffi_read_str_at` 读回。`win.mem_*` 把这套封成 `mem_alloc/mem_clear/mem_put_int/mem_get_int/mem_put_wide/mem_put_str/mem_get_str`，另加 `byte_at/word_at/dword_at` 三个按偏移取数的工具。DLGTEMPLATE、RECT、MSG 这些结构体都是从这条路现拼出来的。

**⑥ 接线**：`win` 17 → **43** 函数，`tui` 17 → **19**（+`probe`/`size_text`），`gui` 9 → **11**（+`paint_screen`/`open_window`）；`.impor/ffi_allow.json` 加 `gdi32.dll`（共 7 个 DLL）；内核加隐藏入口 `--winhost`；自检 224 → **243 项 / 26 组**（新增 P6 组 19 项：尺寸区间与自适应屏幕 2 项、内存构造 6 项、输入事件偏移 4 项、GDI 4 项、窗口查找负向断言 1 项）。

**这轮踩到的坑**（都写进源码注释了）：`_wspawnl` 的子进程里 `args()` 的第一个元素就是第一个参数（不是 exe 路径），参数判定要从 `i = 0` 开始；把 `DefDlgProcA` 当对话框过程传给 `CreateDialogIndirectParamA` 会**栈溢出**（`0xC00000FD`，它被当 `WndProc` 后递归调自己），所以走"子进程弹框 + 父进程抓句柄"这条路；控制台行数要用整数减法算（`/` 在 C 后端是真除法，`30.00183` 不能直接当行数）。还有一处是重编后才暴露的：`self_file()` 原来走 `GetModuleFileNameA`，本项目路径是「总Impor文件」这种中文目录，A 版返回 GBK 字节，再按 UTF-8 转宽串就成了乱码，`_wspawnl` 直接起不来（`gui win` 报"窗口宿主没起来"）——换成 `GetModuleFileNameW` + `WideCharToMultiByte(65001)` 之后才稳定。


## 1.5 做了什么（P5）：六块，全部自己写

这一版没有新增任何依赖，也没有引入第二种语言：六个模块（`tui` `drv` `intr` `edit` `gui` `pkg`）都是 `.impor` 文件，函数合计 80 个，自检从 180 项扩到 **224 项 / 25 组**。

**① 字符窗口系统 `tui.impor`（17 函数）**

屏幕不是"若干字符串行"，而是**字符格数组**：每格 1 列，中文等宽字符占两格、第二格写 `chr(1)` 占位标记。这样 `lib.width` 的宽度计算与光标位置才对得上——第一版按 `len()` 拼字符串时，中文标题和边框整体错位（`│第一行 text` 后面缺一格），改字符格后 76 列全行等宽校验 `bad=0`。

- 能力：清屏、光标定位、前景/反显、整屏 `frame` 边框、`body` 内容区、`dialog` 叠加对话框、`render` 生成 ANSI 串、`flush` 一次写出
- ANSI 转义只能靠 `chr(27)` 拼：Impor 的字符串转义表只有 `n t r \ " ' { }`，**没有 `\x1b`**。实测 `ESC[2J` 在 Windows 控制台直接生效，不需要 `SetConsoleMode`
- 屏幕尺寸**固定 20 行 × 76 列**（1.5 的判断）：`GetConsoleScreenBufferInfo` / `GetLargestConsoleWindowSize` / `GetConsoleWindow` 在当时那个"没有真控制台"的进程里全部返回 0，于是按固定网格排版。1.6 换到真 cmd 窗口重测，这套 API 是能用的——见上面 1.6 第 ① 条

**② 设备驱动层 `drv.impor`（12 函数）**

用户态驱动模型：`drv.drivers()` 登记 con/kbd/disk/tmr/net/null 六个设备，各带名字、类型（char/block/clock/net）、说明，并在 VFS 里挂成 `/dev/con` `/dev/kbd` …；`open/read/write/ioctl` 按设备分派，`probe` 逐个自检，`stats` 统计 opens / reads / writes / bytes / ioctls。

诚实边界：这是**内核对象模型**，不是 ring0 驱动。真正的硬件读写仍由系统执行（`_kbhit/_getch`、`clock()`、VFS 走 Win32 文件 API），Impor 负责设备表、句柄语义、命令分派与计数——和"驱动"这个词的软件含义对齐，不冒充硬件抽象层。

**③ 软中断层 `intr.impor`（14 函数）**

8 个中断向量（TIMER/KEYBOARD/NET/DISK/SYSCALL/SIGNAL/ERROR/IDLE）、每向量一个屏蔽位、一个 64 条上限的待处理队列、每向量的处理函数名与计数。

- `fire(K, irq, 来源)` 入队（队列满丢最旧的并记丢弃数）；`poll` 非阻塞探测（按 0.2s tick 阈值自动产生 TIMER）；`service` 逐条派发到处理函数并累加计数
- `set_mask(K, irq, on)`：`on=true` 表示**启用**（内部 mask=1），`false` 表示屏蔽，屏蔽期间 `fire` 直接丢弃并计入 dropped
- 诚实边界：这是**软中断/事件队列模型**（协作式、单线程轮询），不是硬件中断与 IDT。`intr.step` 由 shell 与编辑器主循环调用，等价于"这一轮检查有没有待处理事件"

**④ 全屏文本编辑器 `edit.impor`（17 函数）**

双模式：

- 交互全屏：`edit 文件`，方向键移动、Home/End、回车拆行、Backspace 退格（行首退格与上一行合并，自检直接验证 `aaa`+`bbb` → `aaabbb`）、Tab 缩进、Ctrl-S 存盘、Ctrl-Q 退出、Ctrl-F 查找；主循环 `kbhit` 保护 + `Sleep(20)` + `intr.step`，不会空转烧 CPU
- 批量命令：`edit -b 文件 set 1 文本 ins 2 文本 del 3 rep 旧 新 find 词 save`，用于脚本与自检。`ins N` 是"插到第 N 行之前"（`ins 1` 即首位）
- 界面同样走 `tui`：行号列（`lib.pad_num` 右对齐 4 位）、状态栏、`frame_of` 生成 20×76 帧并做全行等宽校验
- `replace_all` 用 `lib.count_of` 记次数——`strcount()` 在 C 后端不支持

**⑤ 图形界面 `gui.impor`（9 函数，1.6 扩到 11）**

两层：

- 主体是**字符窗口 GUI**：桌面背景 + 多个带标题栏的窗口 + 左侧菜单 + 底部状态栏，全部由 `tui` 的 `compose` 合成，`gui demo` 演示多窗口叠加与对话框；`gui text` 输出整屏纯文本快照（管道里也能看，方便贴进文档）
- 真 Win32 两个通道：`GetSystemMetrics(0/1)` 取真实屏幕像素（本机实测 **1536×864**），`MessageBoxA` 弹原生消息框（`gui msg 文本`）

为什么建不了真窗口：`CreateWindowEx` 要 12 个参数，C 后端 `ffi_call` 上限 8 个，所以"自己建窗口"这条路走不通。1.6 换了个入口（子进程弹系统对话框 + 父进程抓句柄），见 1.6 节第 ③ 条。

**⑥ 包管理器 `pkg.impor`（15 函数）**

只认**明文本包**，没有二进制、没有压缩包、没有第二种打包格式：

```
/repo/<包名>/main.imsh        本地仓库（源头，只读）
/usr/pkg/<包名>/main.imsh     已安装
/etc/pkgs                    注册表：名字|版本|指纹|说明
```

- 包头是注释元数据：`# name:` `# version:` `# desc:` `# deps:`，正文就是 ImporOS 命令
- `install` 递归装依赖（深度上限 3，防环），装完写注册表；`verify` 重算 SHA-256 与注册表指纹比对（自检里篡改一个字节就报"不符"）；`remove` 删文件并注销；`run` 由 shell 逐行 `exec_line` 执行正文
- 远程安装 `pkg install --url https://…/x.imsh` 走 `net.fetch`（含 https，复用 1.4 的 WinHTTP 通道）
- `pkg` 不 `import shell`（避免循环依赖），执行正文这件事交回 shell

**⑦ 接线**

- `kernel`：`import` 六个模块，`K` 加 `drv_stat/drv_ready/intr/intr_ready`，boot 里 `drv.init(K)` → `intr.init(K)` → 登记 `timer_handler`(IRQ0) / `kbd_handler`(IRQ1)，版本 **1.5.0**
- `shell`：命令表 62 → **67**，五个 `cmd_*` 实现 + `rest_text` 参数拼回
- `libmap`：模块 9 → **15**，函数 198 → **287**，`lib` 命令能列出 `tui/drv/intr/edit/gui/pkg` 各自的函数表
- `win`：`kbhit/getch/sleep/metric/msgbox` 五个新原语，api 12 → **17**；`.impor/ffi_allow.json` 加 `user32.dll`（共 6 个 DLL）

**踩到并修的真问题**（都写在源码注释里）：`raise` 与 `from` 是 Impor 关键字，不能做函数名/形参名（`intr.raise` → `fire`、`rest_text(args, from)` → `start`）；`ffi_call` 的 `argtypes` 不收 `"ptr"`（句柄一律用 `"addr"`）；`kernel32` 不导出 `GetSystemMetrics`（在 `user32`，写错报 E1099）；C 后端构建的 exe 不会自动调 `main()`，入口要显式写。

## 1.4 做了什么（P4）：三块地基

**① https 直连**

`net.impor` 新增 `https_get` 与 `fetch`：走 `winhttp.dll`（`WinHttpOpen` → `WinHttpConnect` → `WinHttpOpenRequest` → `WinHttpSendRequest` → `WinHttpReceiveResponse` → `WinHttpReadData` / `WinHttpQueryHeaders`），TLS 握手交给系统的 WinHTTP，握手之后的请求行、响应头、正文解析全在 Impor 里。`http` / `wget` 都改调 `net.fetch(url)`，按 scheme 派发到 http 或 https。

实测：`http -h https://example.com` → `状态 200` + 完整 cloudflare 头；`http https://example.com` → 200 + 577 字节正文。

两个必须踩明白的点：

- `WinHttpQueryHeaders` 的 `lpdwBufferLength` 要**先写进去**再调。C 后端没有 `ffi_write_*`，`ffi_alloc` 又清零，长度恒为 0、API 返回空。最后用 `msvcrt.sscanf("8192", "%d", addr)` 把整数写进任意地址解决——顺带把"没有写接口"这个根本限制打开了。
- `WINHTTP_QUERY_RAW_HEADERS_CRLF` 返回的是 **UTF-16 宽串**，要 `WideCharToMultiByte(65001, …)` 转 UTF-8（正好 8 个参数，卡在上限）。另外 `WinHttpReadData` 读到 EOF 时返回 1 但字节数为 0，循环必须按字节数判断，否则死循环（这一条真的挂过一次）。

**② 权限从角色档位升到 rwx 九位 + chmod**

除属主表 `K["owners"]` 之外新增权限位表 `K["modes"]`：路径 → 三位九标志。`user` 层加 `default_mode`（目录 755 / 文件 644）、`mode_of` / `set_mode`、`parse_mode`（同时吃 `644` 和 `rwxr-xr-x`，非法返回 -1）、`mode_text`（反过来显示成 `rw-r--r--`）。

`syscall.permit` 的判定改成按位算：属主是自己就看 owner 三位，否则看 other 三位，按操作取 `r=4` / `w=2` / `x=1`。拒绝信息带属主与位值，例如 `权限不足：carl 对 /home/carl/t.txt 没有 write 权限（属主 carl，位 444）`。

`chmod` 命令：非 root 只能改自己属主的文件；`stat` 多两行（权限、属主）。`useradd` 现在会把 `/home/<名字>` 的属主记成新用户、位 755——早先家目录属主全是 root，根因是 `set_owner` 用 `for o in K["owners"]` 改元素**改的是副本**，改成"重建数组再赋值"后才对。

还有一处整除坑：Impor 的 `/` 是**真除法**，`644 / 100` = `6.44`，权限位必须用内建 `div(a, b)`；顺手发现 `//` 在 Impor 里是**注释起始**（写 `mode // 100` 会把后面整段注释掉，报"期望 OP 得到 var"）。

**③ 密码学地基**

本打算纯 Impor 手写 SHA-256，探针第一版 `5 ^ 3` 直接语法报错；查 `impor/nvm.py` 的 `BINARY_OPS = ("+","-","*","/","//","%","**")`，确认**解释器与 C 后端都没有 `& | ^ << >>`**，32 位压缩函数写不出来。于是 `crypto.impor` 走 Windows CNG（`bcrypt.dll`）：`BCryptOpenAlgorithmProvider` → `BCryptCreateHash` → `BCryptHashData` → `BCryptFinishHash` → 销毁，算法名用宽串、`SHA256` 大写。

- `sha256` / `sha1` / `md5` 三个摘要 + `digest(algo, text)` 通用入口
- `base64` 与 UTF-8 展开（`utf8_len` / `utf8_bytes`）是**纯 Impor 实现**。`len("中")=1`、`ord("中")=20013`（Impor 按码点算），所以喂给 CNG 的长度只能自己算字节数，否则中文摘要会错
- `hash <文本>` / `hash -f <文件>` 命令，走 `syscall.rd`，因此照样受权限管
- 向量全对：`sha256("abc")=ba7816bf…20015ad`、`sha1("abc")=a9993e36…9cd0d89d`、`md5("abc")=90015098…17f72`、`base64("Man")="TWFu"`、`sha256("")=e3b0c442…2b855`

口径：**算法由系统 CNG / WinHTTP 执行，调用链与数据流全在 Impor 里**，没有引入任何其它语言的运行时。

**④ 顺带修掉的**

`self_path` 以前在 exe 改名或临时构建时，会在目录里挑**最大的 `ImporOS*.exe`**——结果挑到旧版本，`run calc` 直接挂死。现在先 `GetModuleFileNameA` 问当前进程自己的真实路径，拿不到才回退旧逻辑。

## 1.3 做了什么（P3）：四件硬需求

**① 跑任意 Windows 程序 / cmd 命令**

`win.impor` 用 Impor 自己的 FFI 调 CRT 的 `_wspawnl(_P_NOWAIT=1, cmd.exe, "/c <整行>  > <输出> 2>&1", 0)`，拿回**真进程句柄**；配套 `GetProcessId` / `GetExitCodeProcess` / `WaitForSingleObject` / `TerminateProcess` / `CloseHandle`。

- `exec 命令`：同步跑整行，回显输出 + 退出码
- `bg 命令`：异步跑，进作业表，可 `wait`/`kill`
- `run/start/wait` 全部改走句柄（不再写 `.bat` 轮询 `.rc` 文件）

为什么不用 `CreateProcessW`：它要 10 个参数，C 后端 `ffi_call` 上限 8 个。为什么用 `_wspawnl` 而不用 `_spawnl`：后者走 ANSI 代码页，**路径里只要有中文就失败**（cmd 报「系统找不到指定的路径」）——这个坑在正式目录（`桌面\Impor_Master_Files`）上让自检一次挂了 8 项，改成 `_wspawnl` + `MultiByteToWideChar(CP_UTF8)` 后全过。

**② 网络**

`net.impor` 全走 `ws2_32.dll`：`WSAStartup` → `socket` → `connect/bind/listen/accept/send/recv`，另有 `gethostbyname` 做 DNS、自己拼 HTTP/1.1 做客户端与本地服务端。

- 没有 `ffi_write_*`，`sockaddr_in` 拼不出来 → 用 `WSAStringToAddressA` 让系统回填（第一次必然失败并回填长度 16，第二次才成功，刻意两步法）
- `hostent` 的 `h_addr_list` 在偏移 24，取出的 8 字节里只有低 4 字节是 IPv4，算点分必须每段 `% 256`
- 实测：`dns www.baidu.com -> 183.2.172.177`；`http -h http://example.com` 拿到 `HTTP/1.1 200 OK` + cloudflare 头；`serve 18080` 能被本机浏览器访问、404 兜底正常

**③ 多用户与权限**

- `/etc/users` 一行一个：`名字|角色|盐|口令摘要|家目录`；摘要用自写 djb2（`hash()` 在 C 后端不支持），输入 `盐 + "|" + 口令`
- `login/logout/whoami/su/useradd/userdel/passwd/users/chown` 十条命令；提示符变 `user@imporos:path#`（非 root 用 `$`）
- 权限判定在**系统调用层**（`syscall.permit` + `invoke` 拦截），不是 shell 的礼貌提示：root 全通；user 只能读写 `/home/<自己>` 与 `/tmp`（属主不是自己就拒），可读 `/`、`/home`、`/bin`、`/etc/motd`；guest 全只读
- 拒绝会记 `K["deny_log"]` 并写内核日志；自检直接调 `syscall.wr(K, "/etc/x", …)` 就验证了"绕过 shell 也拦得住"

**④ 外部进程真强杀**

`kill` 现在先按 **pid** 精确匹配作业、再按作业号匹配，命中就 `TerminateProcess` 并把状态写 `killed`；只有没匹配到作业时才走内核 `proc.kill`（`pid 1` 保护只在这条路上生效）。实测 `bg ping -n 60` → `kill 1`：`ps` 里状态 `killed`、退出码 1，进程确实死了。

## 1.2 做了什么（P0 / P1 / P2）

**P0 · 不崩**
- `pathlib.valid_path`：落盘前校验绝对路径、`\ / : * ? " < > |`、段长 >255、尾空格/尾点、Windows 保留名
- shell 的重定向写入、`touch/mkdir/rm/mv/cp` 全部先过护栏；`rm /` 明确拒绝
- `find` 加 `-d N`（默认 8，`-d 0` 不限）；管道单段缓冲上限 8 MB

**P1 · 不糊**
- `vfs.scan_host` 不再 fork `cmd /c dir`：一次 `filelist`（FindFirstFileW，UTF-8 原生），目录判别用 `fileexists(路径 + "\")`
- 真子进程：`--app` 子进程模式、`run` 同步、`start` + `wait` 异步、`ps` 列外部作业
- `syscall.invoke` 真正执行调用；`vfs` 入口审计，正常运行「VFS 直达」应为 0

**P2 · 可验证**
- 自检扩到 11 组 112 项：负向、模糊（30 条命令池随机跑 200 次不崩）、api 覆盖
- `--script` / `--version` / `--help`
- `build.ps1` 一键 build + selftest；`ci/check.ps1` 做无编译器的静态一致性检查（版本 / 命令条数 / api 计数 / 禁止直连 vfs / FFI 允许清单）

## 体积

同一台机器、同一组参数（`gcc.EXE -O0`）实测节区：

| 产物 | `.text`（真实代码） | 大小 |
|---|---|---|
| 1.0 之前的旧版 | 0x44C200 ≈ 4.50 MB | 4,787,712 B |
| 1.2 | 0xC0770 ≈ 0.75 MB | 1,116,672 B |
| 1.3（+win/net/user，FFI 与宽字符） | 0xEE8A0 ≈ 0.93 MB | 1,328,640 B |
| 1.4（+https/chmod/crypto） | 未单独量（估 ≈1.06 MB） | 1,427,456 B |
| 1.5（+tui/drv/intr/edit/gui/pkg） | 0x15A740 ≈ 1.36 MB | 1,806,336 B |
| 1.6（+P6 真窗口/真像素/自适应/鼠标） | 0x15FA80 ≈ 1.37 MB | 1,839,616 B |

1.2 那次从 4.5 MB 掉到 0.75 MB 的分界点，是"把 `vfs.norm/base_name/dir_name`、`apps.words_of`、`klog` 表格等私有副本删掉、统一走 `pathlib/textlib/lib`"的去重提交。1.3 涨了约 0.2 MB：FFI 桩、宽字符串转换、Winsock 调用与账户层都是新增的真代码，不是调试信息（无 `.debug_*` 段）。1.4 又涨约 0.1 MB：WinHTTP 七步、CNG 七步、权限位与 chmod/hash 两条命令，同样是真代码。1.5 涨约 0.36 MB：字符格屏幕与编辑器（含逐格渲染、按键分派、行合并）、六个设备的驱动分派、中断队列与派发、GUI 合成、包管理器的递归安装与指纹校验，全部是真逻辑，`.text` 从约 1.06 MB 涨到 1.36 MB。

## 目录结构

```
ImporOS\
  启动ImporOS.bat          启动（带代码页修正与错误提示）
  构建ImporOS.bat          重新编译（gcc -O0）
  build.ps1                一键 build + selftest（推荐）
  自检ImporOS.bat          跑 243 项内核断言
  ci\check.ps1             CI 静态检查（版本 / 命令数 / api 计数 / 禁止直连 vfs / FFI 清单 / 自检项数）
  ImporOS.exe              编译产物（原生，可直接分发）
  README.md                本文件
  内核手册.md              架构、数据结构、库层、系统调用、FFI 限制、编译说明
  自检结果.txt             最近一次自检的实际输出
  src\                     全部 Impor 源码（28 个 .impor，其中 25 个参与构建）
    .impor\ffi_allow.json  FFI 允许清单（msvcrt / kernel32 / ws2_32 / winhttp / bcrypt / user32 / gdi32，编译期烘焙）
    console.impor          输出通道（捕获/嵌套捕获/静音/8 MB 上限）
    lib.impor              核心基础库（47 函数）
    textlib.impor          文本库（28 函数）
    mathlib.impor          数学库（30 函数）
    pathlib.impor          路径库（17 函数，含 valid_path）
    fmtlib.impor           排版库（13 函数）
    win.impor              Windows 原生层（43 函数：FFI 起进程/句柄/强杀、控制台尺寸探测、内存构造、GDI 绘制、真窗口操控、键鼠事件）
    net.impor              网络层（19 函数：TCP、DNS、HTTP、https）
    user.impor             账户层（21 函数：账户、登录、摘要、属主、rwx 权限位）
    crypto.impor           密码学层（11 函数：SHA-256/SHA-1/MD5、Base64、UTF-8 字节化）
    tui.impor              字符窗口系统（19 函数：字符格屏幕、边框、对话框、ANSI 渲染、真尺寸自适应）
    drv.impor              设备驱动层（12 函数：六设备表、open/read/write/ioctl、probe/stats）
    intr.impor             软中断层（14 函数：向量表、屏蔽字、队列、fire/poll/service）
    edit.impor             文本编辑器（17 函数：全屏交互 + 批量命令 + 查找替换 + 存盘）
    gui.impor              图形界面（11 函数：桌面/多窗口合成、GDI 真像素、真 Win32 窗口操控）
    pkg.impor              包管理器（15 函数：仓库、依赖安装、SHA-256 校验、远程 URL）
    libmap.impor           库目录（版本 1.6.0，15 模块 317 函数）
    test_lib.impor         库回归（52 项断言）
    klog.impor             内核日志 / 横幅 / dmesg 缓冲
    vfs.impor              虚拟文件系统（filelist 扫描 + 审计钩子）
    mem.impor              页框分配器（1024 页 × 4KB）
    proc.impor             进程表与时间片轮转
    syscall.impor          系统调用表、invoke、权限拦截、计数与绕过审计
    apps.impor             用户态程序（calc/count/sysmon/note/hello）
    shell.impor            命令解释器（管道/重定向/67 条命令/句柄式 run/start/wait/chmod/hash/edit/gui/win/paint/drv/intr/pkg）
    kernel.impor           引导、rc.boot、自检、入口（--app/--script/--version/--winhost）
    test_core.impor        VFS/日志回归测试
    test_subsys.impor      内存/进程/系统调用回归测试
  root\                    运行时生成的「C 盘」
```

> C 后端只在**入口脚本所在目录**查找模块，因此 `src` 下的源码必须整体放在一起编译；测试脚本也放在 `src` 里。

## 架构

```
             kernel (引导 / rc.boot / 自检 / 入口模式)
                     │
  ┌──────────┬───────┴────────┬──────────┬──────────┬────────┐
  klog       vfs              mem        proc      syscall  user
  日志       文件系统          页框        进程       调用表    账户/权限
  └──────────┴───────┬────────┴──────────┴──────────┴────────┘
                     │
                   apps  ← 用户态程序（也可作为独立子进程运行）
                     │
                   shell ← 管道 / 重定向 / 历史 / 67 条命令
                     │
  ┌────────────────── 公共库层 ──────────────────┐
  console（输出通道） lib textlib mathlib pathlib fmtlib
                     win（FFI） net（Winsock+WinHTTP） user（账户/RWX） crypto（CNG） libmap

  上层（P5，全部走 K 与公共库）
  tui（字符格屏幕） → gui（桌面/多窗口） → edit（全屏编辑器）
  drv（六设备 /dev） → intr（8 向量 + 队列 + 派发）
  pkg（明文包 + 依赖 + 指纹，run 交回 shell 执行）
```

所有子系统围绕一个共享内核对象 `K`（字典）工作：`K` 里放 `root/cwd/frames/procs/syscalls/history/vfs_ops/jobs/user/role/home/owners/deny_log/users/net_ready/self/...`，各模块的函数直接读写它。

库层是纯函数集合，不碰 `K`、不碰文件（`win/net/user` 是唯一碰系统与 `K` 的三个"能力层"）；输出统一经 `console.out`，因此库生成的表格也能进入管道。`lib` 命令读取各模块的 `api()` 自描述，函数表与实现不会脱节。

## 边界（这一版明确不做）

- `rm` 不真删，移入 `root\.trash`（回收站语义）；`rm /` 直接拒绝
- `ps` 里的 `pid 1/2` 仍是"内核记账"的模拟进程：调度、内存占用、系统调用计数都是真的，但没有真正的 CPU 抢占；`jobs` 里的 `job=N` 才是真进程（有真句柄、能真杀、能真等）
- 网络分两路：明文 TCP（`http`/`wget` 的 http、`serve`）是自己拼的；**https 的 TLS 握手交给系统 WinHTTP**（`winhttp.dll`），Impor 负责请求构造、响应头/正文解析。没有 UDP / IPv6 分支
- 权限是**模型层**：`/etc/users`、属主表、权限位表（`K["modes"]`）、`permit` 都是 ImporOS 自己的记录，不是 Windows ACL。位只有 rwx 九位、没有属组与 setuid；它拦得住所有走 `syscall` 的操作，但拦不住有人在宿主上直接改 `root\` 目录
- C 后端 FFI 的硬限制：参数 ≤ 8 个、`argtypes` 只收 `int/int64/i32/bool/float/cstr/addr`（不收 `ptr`）、无 `ffi_write_*`、无 `0x` 字面量、`hash()` 不可用、允许清单编译期烘焙、入口要显式 `main()`
- 目录列举走 `FindFirstFileW`（`filelist`），仍依赖 Windows 宿主
- 编译必须用 `gcc`：`impor build --cc tcc` 虽然 1.8 秒就完成，但它产出的 exe 里 `system()` 会挂死（实测停在 `before-system`），跑不了 VFS
- `gcc -O1` 对本案体量的生成代码需要 10 分钟以上，实用档位是 `-O0`
- 管道是"捕获上一段输出再喂下一段"，不是并发管道；单段上限 8 MB；`>>` 只支持追加到文件，不支持 `2>` 之类
- `--app`/`run`/`start` 启动的是**当前这个 exe 自己**（用 `GetModuleFileNameA` 问出来的真实路径），改名也能跑；`--self` 只在特殊场景显式覆盖
- `serve` 的请求数参数给 0 表示"一直服务"，交互式下用 Ctrl+C 结束
- **屏幕是字符网格，尺寸自适应**：真控制台里取真实缓冲尺寸（夹 12–60 行、40–200 列），探不到才兜底 20 行 × 76 列；宽字符按两格排版。不是像素级图形窗口
- **鼠标只在真控制台可用**：`ReadConsoleInputW` 要 `CONIN$`，管道/无控制台时 `input_peek` 返回 0、交互退回键盘；只响应左键点击，滚轮与移动不动光标
- **驱动是用户态驱动模型**：设备表、句柄语义、命令分派、计数器都是 ImporOS 自己的结构；真正的字节搬运仍由系统 API 执行（`_getch`、`clock()`、Win32 文件 API）。不是 ring0 驱动，也不是硬件抽象层
- **真窗口是借来的**：`CreateWindowExA` 12 参 > 8 参上限，自己建窗口依然不可能。1.6 用 `--winhost` 子进程弹系统对话框 + 父进程 `FindWindowA` 抓句柄，再改名/移动/绘制/关闭；窗口的重绘由系统的对话框过程掌管，Impor 造不出自己的 `WndProc`，所以缩放后不重排
- **中断是软中断**：8 个向量 + 屏蔽字 + 64 条队列 + 轮询派发，靠 `intr.step` 主动推进；没有 IDT、没有硬中断抢占
- **包是明文脚本**：`.imsh` 就是 ImporOS 命令的文本文件，包头靠注释声明；没有二进制包、没有签名链（指纹只保证"装进来之后没被改"，不保证"来源可信"）

## 下一步可做

1. **让窗口认 Impor 的重绘**：要响应 `WM_PAINT` 就得能从地址调自己的函数，当前 `rt_ffi_sym` 只按"库名 + 函数名"取符号；若 FFI 支持回调地址或结构体缓冲，`WNDCLASS` + `CreateWindowEx`（12 参）才能真正走通
2. **真抢占与硬中断**：调度器挪到后台线程、中断改由真时钟源驱动，`intr` 从"主动 step"变成回调派发
3. **裸机版**：写 512 字节引导扇区 + 保护模式内核，用 QEMU 验证（需装 QEMU/nasm）
4. **UDP / IPv6**：把 socket 层从 TCP-only 拓开
5. **真正的抢占**：用 Impor 的线程原语把调度器做成后台线程，中断改由真时钟源驱动
6. **权限再细化**：补属组、setuid/sticky 位，以及目录的 `x` 位对路径穿越生效
