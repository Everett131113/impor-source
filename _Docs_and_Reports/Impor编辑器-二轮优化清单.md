# Impor 编辑器：第二轮优化清单（实测）

日期：2026-11-29
对象：`ImporWorkAI/Impor 5.2.0`（VERSION 实为 5.14.0）里的编辑器
前提：上一轮 `editor_pane.py` 已经把「按键 → 重绘 → 高亮 → 行号栏」压到 1.4–1.7 ms。
本轮只查**那条链路之外、停顿之后才跑起来的后台作业**。

复现脚本（新增，可反复跑）：

```powershell
cd "C:\Users\41482\Desktop\Impor_Master_Files\ImporWorkAI\Impor 5.2.0"
& "D:\编程软件\python3.11\python.exe" tools\bench_editor_rest.py     # 各作业单项耗时
& "D:\编程软件\python3.11\python.exe" tools\bench_editor_stall.py    # 后台作业对打字的干扰
```

---

## 一、结论：打字那层已经到底了，卡的是诊断

| 场景（3.2 千行 / 88 KB） | 按键 p50 | 按键 p95 |
|---|---|---|
| 静默（无后台作业） | **1.93 ms** | 13.2 ms |
| 诊断线程正在跑全文 lint | **262.8 ms** | 295.7 ms |

| 场景（6.5 千行 / 176 KB） | 按键 p50 | 按键 p95 |
|---|---|---|
| 静默 | **1.78 ms** | 4.0 ms |
| 诊断线程正在跑全文 lint | **202.6 ms** | 327.9 ms |

也就是说：**只要停手 300 ms，编辑器就会在接下来 0.4–3 s 内变成 200 ms 级延迟。**
这就是「1.4 ms 的按键」和「用户实际手感」之间的差。

单个作业的实测：

| 作业 | 触发时机 | 3.2 千行 | 6.5 千行 | 1.3 万行 | 2.1 万行 |
|---|---|---|---|---|---|
| `_collect_lint` 全文诊断 | 每次改动后 300 ms | 395 ms | — | — | 1977 ms |
| `_symbols()` 补全符号表 | 每次按键后 28 ms | 3.8 ms | — | 16.1 ms | 25.7 ms |
| `_recompute_folds` 折叠重算 | 每次改动后 450 ms | 5.5 ms | 11.4 ms | 21.1 ms | — |
| `_refresh_outline` 大纲重建 | 每次按键后 500 ms | 4.0 ms | 8.7 ms | — | — |
| `_apply_inline_diagnostics` | 每次诊断结果回来 | 1.0 ms | 1.0 ms | 0.9 ms | — |
| 打开（pane 级，非首次） | — | — | — | 17.0 ms | — |

已经不用再动的：行内诊断 1 ms、大纲 4–9 ms、行号栏 0.3–0.7 ms、pane 级打开 17 ms
（上一轮报告的 100–170 ms 里大头是首次建窗和 Tk 冷启动，不是文本灌入：裸 Tk 灌 585 KB 只要 7.5 ms）。

---

## 二、P0：诊断别在本进程里跑（唯一的大头）

现状：`editor_pane.py:640 _start_diagnostics` 起 `threading.Thread` 跑
`app._collect_lint`（`editor.py:1936`，`Parser → analyze → style_lint → check_source` 全篇四遍）。
Python 解析器全程持有 GIL，所以后台线程再「异步」也会把 UI 线程饿死——
上面 262 ms 的按键延迟就是这么来的。而且这个线程**一旦起跑就不能取消**，
连续打字会一次压一次地排队跑全文分析（实测 20 次按键期间跑了 14 轮诊断）。

三步一起做才有效果，按顺序落地：

1. **进程外**：用常驻子进程做诊断（`multiprocessing` + `spawn`，进程启动一次后复用；
   请求 = 源码字符串，回包 = issues 列表）。GIL 彻底隔离，UI 线程不再参与。
   585 KB 源码走一次 pipe 约 1–3 ms，比现在省下的 200 ms 便宜得多。
2. **延长 idle 门槛**：300 ms → 1200–1500 ms（只影响「停下多久才标红」，手感反而更稳）。
3. **结构指纹缓存**：把「影响诊断的行」抽成签名
   （每行首 token：`def/class/var/const/let/if/elif/else/for/while/import` + 缩进层级），
   签名没变的编辑（改函数体、改字面量、改注释）直接复用上次 issues，只按行号平移。
   真实编辑里这类改动占大多数，可以把诊断触发次数砍掉一大截。

落地后目标：**打字期间按键稳定在 2 ms 级，诊断结果延后 1–2 s 出现。**
风险：子进程要能 import `impor` 包（打包成 exe 后注意 `-F` 会把子进程入口吞掉，
用 `multiprocessing.freeze_support()` 或独立 `impor-diag.exe` 两种方案里选一种）。

---

## 三、P1：缩略图一直在抛异常（一行修，但会改变可见行为）

`editor_widgets.py:422` 用了没注入的 `FLOW_WORDS`，`<Configure>` 绑定（389 行）里直接抛
`NameError`。实测每次窗口尺寸变化都刷一段 traceback；`_refresh_minimap` 的 350 ms 定时
也每轮撞一次（被 `except` 吞掉）。结果就是**缩略图从来没画出来过**，

两个选择，二选一即可：

- 想让它显示：把 `FLOW_WORDS` 从 `editor.py` 的 `HIGHLIGHT_KEYWORDS` 注入进 `editor_widgets`
  （一行），并按总行数降采样（>6000 行已经直接 return，可改成按比例抽样）。
- 不想显示：删掉 `Minimap` 的 `redraw_map` 与 350 ms 定时，省掉每轮窗口事件里的无效重绘。

需要你点头的是「显示 / 不显示」，不是修不修。

---

## 四、P2：补全符号表每次全文重建

`editor_pane.py:692 _symbols()` 每次都 `text.get("1.0","end-1c")` + 三趟 `re.finditer`。
实测 13k 行 16 ms、2 万行以上 26 ms，而它在**每次按键后 28 ms** 就触发一次，
属于「打字越久越钝」的隐性来源。

修法（改动很小）：按 `(内容版本号, 行数)` 缓存符号集合；版本号用 `editor_pane` 已有的
`_lex_version`（词法缓存那套），或在 `_on_modified` 里自增一个计数器。
只在真正改了声明行时失效即可，纯打字（函数体内）直接命中缓存。

---

## 五、P3：折叠重算可以只在结构变化时跑

`_recompute_folds` 实测 5.5 / 11.4 / 21.1 ms（3.2k / 6.5k / 13k 行），
450 ms 空闲后必跑一次。上一轮已经把它做成单趟 O(n)，再快空间不大；
但可以**少跑**：用逐行词法缓存里已有的「缩进 + 首 token」，判断这次改动有没有改变块结构，
没变就跳过（`_reapply_folds` 也一并跳过）。

---

## 六、P4：启动那 0.7 s 的 import，和 `__init__` 里的同步活

- `import impor.editor` 实测 **0.73 s**（`-X importtime`：editor 自身 63 ms，
  子模块累计 499 ms，`editor_runtime` 一项 16.8 ms）。
  可把 `editor_dialogs` / `editor_runtime` / `dap` / `wasm` 这类只在特定入口用到的模块
  改成函数内 import。
- `App.__init__`（`editor.py:452`）在首帧之前同步做了：读 config、`load_project`、
  `harden_process()` + `AuditLog.write`（写盘）、`pull_snapshot`（同步目录 IO）、
  `ProjectIndex(...)`。前四项都可以挪到 `_finish_startup` 之后或后台线程；
  索引已经是 `refresh_index_async`，但单飞全扫 2.08 s（项目测试里那条
  `test_concurrent_refresh_does_not_queue` 就是它），可只索引当前打开文件与 `import` 闭包，
  其余按需增量。

---

## 七、P5：目录与版本已经乱了（这个比代码更值得先收拾）

实测：

- `ImporWorkAI\Impor 5.2.0\VERSION` 写的是 **5.14.0**，目录名却停在 5.2.0；
  桌面快捷方式 `Impor 编辑器.lnk` 指的就是这个目录。
- 它和 `About_Impor\Impor 5.6.0\impor\editor.py` **哈希完全相同**（`1906868509B0…`），
  即两套副本的编辑器代码是同一份，改一处、另一处不会跟着变。
- 体积：`Impor 5.2.0` 114.4 MB，`Impor 5.6.0` 45.3 MB；其中
  `build` 31.6 MB、`dist` 21.6 MB、`bindings/webview2/…WebView2`（浏览器运行时缓存）13.2 MB、
  `impor/__pycache__` 3.3 MB。
- 完整安装包 `Impor-5.14.0-Windows-x64.zip`（33 MB）在 `About_Impor\` 和 `ImporWorkAI\` 各有一份；
  0 字节的 `关于“关于Impor”与“Impor周边”的分类方式.md`；`parser.py.bak-igame`、
  `editor_runtime.py.bak-igame`、`parser.py.bak-use-paren`、`inl1.exe`(0 B)、`out2.c/exe`、
  `testout.txt`(117 KB) 这些残留。

建议（都不动源码逻辑）：

1. 只留**一个**开发目录（把 VERSION 和目录名对齐到 5.14.0），另一套降级为「归档」或直接删。
2. 快捷方式重指到唯一开发目录，避免「改了 A 跑的是 B」。
3. 发布产物（`dist`、`build`、`*.zip`、`*.vsix`）移出源码树，按版本归档；
   `bindings/**/EBWebView`、`__pycache__` 加进 `.gitignore` 并定期清。

---

## 八、按性价比排序

| 顺序 | 项 | 收益 | 工作量 | 风险 |
|---|---|---|---|---|
| 1 | P0 诊断进程外 + idle 加长 + 结构指纹 | 打字延迟 262 ms → 约 2 ms | 半天 | 中（打包时子进程入口） |
| 2 | P5 目录/版本收拾 | 消除「改的不是跑的那份」 | 1 小时 | 低（只动文件位置） |
| 3 | P2 符号表缓存 | 2 万行文件省 26 ms/键 | 1 小时 | 低 |
| 4 | P1 缩略图（显示或删除） | 去掉每轮窗口事件的异常 | 10 分钟 | 低（需你选行为） |
| 5 | P3 折叠少跑 | 省 5–21 ms/停顿 | 1 小时 | 低 |
| 6 | P4 启动惰性化 | 首帧早 0.3–0.7 s | 2 小时 | 中（import 顺序敏感） |
