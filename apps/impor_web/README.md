# impor_web —— 用 Impor 写前端，0 依赖

一句话：**Impor 写组件和状态，浏览器直接跑**。不装 Node、不装 npm、不引任何第三方包，产物是一个 HTML 文件，双击就能打开。

```
state.impor  ┐
ui.impor     ├─(manifest.json 排序)─▶ 一个 bundle
pages.impor  │                            │
app.impor    ┘                            ▼
                              imporc.js 编译 ~13 ms
                                          ▼
                              ES2020 + impor_rt.js
                                          ▼
                             keyed diff 只改动了的那几个 DOM 节点
```

## 现在能做什么（和 JS 前端逐条对）

| 前端日常 | JS 生态的做法 | 这里怎么做 | 状态 |
| --- | --- | --- | --- |
| 组件化 | 函数组件 / 单文件组件 | `def card(title) { return h("div", {...}, [...]) }`，参数进、节点出 | ✅ |
| 状态驱动视图 | `useState` + 重渲染 | `cell()` 建状态，`val()` 读、`put()` 写，改了自动重渲染 | ✅ |
| 列表 + key | `v-for` / `.map` + `key` | `each(list, fn)`，`h` 的第 4 个参数 `key` | ✅ |
| 最小 DOM 改动 | 虚拟 DOM diff | keyed diff：复用节点、按序 `insertBefore`、删多余 | ✅ |
| 路由 | vue-router / react-router | `mount_app("#app", routes())`，hash 路由 + `"*"` 兜底 | ✅ |
| 双向绑定 | `v-model` | `field(cell)` 一行接输入框，光标不跳 | ✅ |
| 多文件工程 | 模块 + 打包器 | `manifest.json` 列 `srcs` 顺序，打包时拼接（不加新语法） | ✅ |
| 报错定位 | sourcemap | `/*@L*/` 行标记 + 两级映射，报错显示 `pages.impor:16` | ✅ |
| 存盘即刷新 | vite dev server | `start_dev.bat`，0.9 秒轮询，改了自动 reload | ✅ |
| 依赖安装 | package.json / node_modules | 没有这一步，运行时和编译器各一个文件 | — |

## 目录

```
apps/impor_web/
├─ compiler/imporc.js      43 KB   Impor → ES2020，浏览器/Node 通用，零依赖
├─ rt/impor_rt.js          36 KB   值语义 + 内建 + DOM + VIEW 视图层（cell/diff/路由）
├─ build/build_web.impor          打包器：单文件模式 / manifest 多文件模式
├─ build/dev_server.impor         开发服务器（Impor 自己写，import lib/webkit + lib/filekit）
├─ build/dev_server.exe           上面这个编出来的产物，start_dev.bat 优先跑它
├─ build/dev_server.ps1           后备版（exe 编不出来时才用）
├─ template_app.html              多文件应用外壳（含错误面板，错误带 文件:行）
├─ template.html                  单文件模式外壳
├─ start_dev.bat                  双击开 dev
├─ examples/app/                  ★ 三页示例：1000 行列表 / 组件演示 / 说明
│   ├─ state.impor  ui.impor  pages.impor  app.impor
│   ├─ body.html    manifest.json
│   └─ index.html   构建产物（双击可开）
├─ examples/todo/                 旧写法示例（el_* 手动操作 DOM），保留作对照
└─ test/
    ├─ selftest.js                ★ 24 条断言，node 直接跑，0 依赖
    ├─ pkg_parity.js              ★ 生态包两端对拍（native vs 浏览器），同一份源码逐行比输出
    ├─ case1.impor                原生 / JS 后端对拍用例
    └─ run_js.js                  跑对拍的脚本
```

## 一、写一个多文件项目

四类文件，各管一件事（`examples/app` 就是模板）：

```impor
# state.impor —— 数据与动作
var items = cell(make_items(1000))
def visible() { ... }
def toggle(id) { ... }

# ui.impor —— 组件，参数进、节点出
def card(title, body) {
  return h("div", {"class": "card"}, [
    h("h3", {}, [txt(title)]),
    body
  ])
}

# pages.impor —— 页面，用组件拼
def page_list() {
  return h("div", {}, [
    card("列表", h("div", {"class": "rows"}, [each(val(items), row_item)]))
  ])
}

# app.impor —— 入口
def routes() {
  return box([
    ["/", page_list],
    ["/demo", page_demo],
    ["/about", page_about],
    ["*", page_miss]
  ])
}
mount_app("#host", routes())
```

`manifest.json` 决定顺序和外壳：

```json
{
  "title": "Impor 前端 · 组件 / 状态 / 路由",
  "template": "../../template_app.html",
  "body": "body.html",
  "head": "",
  "srcs": ["pkg:webkit", "state.impor", "ui.impor", "pages.impor", "app.impor"]
}
```

`srcs` 里写 `pkg:名字` 就是引用 Impor 根下 `lib/名字/名字.impor` 的生态包，按顺序拼进同一个 bundle，
写页面时直接调包里的函数（示例的"说明"页就调了 `html_escape` / `mime_of` / `status_text` / `url_decode`）。
dev server 与打包器用的是同一条规则，不会出现"dev 能跑、打包挂了"。

打包（一个项目目录 + 一个输出路径）：

```powershell
cd C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0
.\impor_native.exe run apps\impor_web\build\build_web.impor `
    apps\impor_web\examples\app apps\impor_web\examples\app\index.html --ms 90000
```

输出：`build_web: 4 个源文件 → ...index.html（93944 字符）`，实测约 11 秒（首次要现场编 `build_web__run.exe`）。

**要给别人的话，直接发这个 `index.html`**：编译器、运行时、你的逻辑、CSS 全在里面，`file://` 双击能开，不联网、不装东西。

单文件项目照旧（4 个参数）：

```powershell
.\impor_native.exe run apps\impor_web\build\build_web.impor `
    apps\impor_web\examples\todo\app.impor apps\impor_web\examples\todo\body.html `
    "Impor 待办" apps\impor_web\examples\todo\index.html --ms 90000
```

## 二、开发时开 dev

双击 `apps\impor_web\start_dev.bat`，浏览器开 `http://127.0.0.1:8848/`。

- 服务器按 `manifest.json` 的 `srcs` 现拼 `/bundle` 给页面，**改任何 .impor 存盘，约 1 秒页面自动刷新**
- 顶栏一直显示：编译耗时、当前 DOM 操作次数、编译/运行状态
- 出错时红面板直接给 `ui.impor:76  看不懂的记号 ;` 这种位置，不用自己数行
- 换项目：`start_dev.bat` 里改 `-Dir`；换端口加 `-Port 9000`

> **dev 服务器现在也是 Impor 自己写的**（`build/dev_server.impor` → `build/dev_server.exe`），不再是 PowerShell。
> 2026-12-20 之前确实是 PowerShell，因为当时 `impor/std/websrv.impor` 报"打印 listening 但端口不监听"；
> 复核后那个结论是**测量口径错**（curl 走系统代理 + 在 `impor run` 现场编译期就去测），不是 socket 缺陷。
> 现在 dev 链上编译、运行时、打包、HTTP 服务全是 Impor，外部依赖 0 个。
> 2026-12-20 15:54 之后，这个服务器还直接吃生态包：`import webkit as wk`（状态短语、转义、MIME）
> 和 `import filekit as fk`（路径归一化、拼接、扩展名），状态短语跟路径拼装不再各写一份。
> 换掉前后把 6 条路由的响应逐字节比过：`/` `/bundle` `/body.html` `/imporc.js` `/impor_rt.js` `/nope` 全部一致。
> 新增诊断路由 `/__pkg`，返回包函数在运行时的真实结果（含 `%E4%B8%AD%E6%96%87` 解成"中文"），
> 用来证明生产链路里跑的就是 `lib` 下的包，不是另抄的一份。
> 实测：`dev_server.exe` 585 KB（内联两个包后变大），编译 17.5 s（一次性），启动到可服务 < 1 s；
> `/bundle` 8608 字符，改一行存盘后下一次请求立刻反映（200 ms 轮询缓存）。
> `build/dev_server.ps1` 保留作后备，`start_dev.bat` 在 exe 编译失败时会自动回退到它。

## 三、写页面时能用的内建

逻辑层和原生一致：`var`、`if/elif/else`、`while/for`、`def/lambda`、`class/继承/super`、`try/catch/finally`、`exception`、`match`、`enum`、`list/dict`、字符串插值。

视图层（全部在 `rt/impor_rt.js` 的 `VIEW` 段）：

| 内建 | 作用 |
| --- | --- |
| `h(tag, attrs, kids, key)` | 建节点描述。`attrs` 里 `on*` 自动绑事件，`value/checked` 写 property，`class/style/html` 特殊处理 |
| `txt(s)` / `raw_html(s)` | 文本节点 / 原样 HTML 片段 |
| `each(list, fn)` | 列表渲染，`fn(item, index)` 返回节点，带 `key` 时按 key 复用 |
| `cell(v)` `val(c)` `put(c, v)` `upd(c, fn)` | 状态单元与读写；同值不触发重渲染 |
| `field(c)` | 绑定输入框（`oninput` → `put`），重渲染时值相同不重写、光标不跳 |
| `mount_app(sel, def)` | 挂载。`def` 是函数当视图，是 `Map`/`box()` 当路由表 |
| `here()` `go(path)` `title(s)` | 当前路径 / 跳转 / 改标签页标题 |
| `on_win(ev, fn)` `on_doc(ev, fn)` `after_render(fn)` | 窗口事件 / 文档事件 / 每次渲染后钩子 |
| `ops_total()` `ops_reset()` | DOM 操作计数（自己量化"改一处动了几个节点"） |
| `merge(a, b)` `box(pairs)` | 合并属性 / 造有序键值对（后写的覆盖先写的） |

`el_*` 一族（`el_text/el_on/el_add_class/el_append/...`）和 `store_get/store_set/timeout/interval/raf/fetch_json/esc` 仍在，手动操作 DOM 也能用，两套并存。

## 四、验收数字（本机真跑，不是估的）

内置浏览器打开 `examples/app/index.html`：

| 动作 | 耗时 | DOM 操作 |
| --- | --- | --- |
| 页面内编译 4 个文件 | **12.8 ms** | — |
| 首屏 1000 行 | **27.6 ms** | 14055 次（全是新建，一次性） |
| 搜索 "77" → 19 行 | **10.9 ms** | 1002 次（删 981 行） |
| **切换一行完成态** | 21.9 ms | **5 次** ← keyed diff 只碰那一行 |
| 重置回 1000 行 | 18.1 ms | — |

功能：计数器 0→3→2 ✅；输入框回显 `你好，Everett！` ✅；三页路由切换、`#/nope` 兜底页 ✅；`.stat` 与 DOM 计数实时更新 ✅。

自检（改完编译器跑一遍，红绿分明）：

```powershell
node apps\impor_web\test\selftest.js
# 全部通过：24 通过 / 0 失败

node apps\impor_web\test\pkg_parity.js
# native 行数 22 / js 行数 22
# 差异行：0 / 22
```

`pkg_parity.js` 是"包能不能在浏览器里用"的守门：同一份源码（webkit + filekit + 22 条调用）分别交给
`impor_native.exe` 和 `imporc.js + impor_rt.js`，逐行比输出。切片、`list.append`、`chr/ord`、中文解码都在里面。

覆盖：行映射一致性、空 `{}` 当字面量、**局部名优先于内建**、错误带行号、视图层 20 个 API 齐全、`cell/put` 语义、示例工程整包可编译、`pkg:` 引用生效。

## 五、几个踩过的坑（写代码前值得看）

- **切片 `s[a:b]` 现在两端都支持**：`s[i:len(s)]`、`s[2:]`、`s[:2]` 都行。2026-12-20 之前前端编译器只认 `s[a]`，写切片报"这里应该是 ]，实际是 :"，而 native 后端一直是支持的。
- **`list.append(x)` 现在两端都支持**：返回 list 本身（可链式），`pop()` 返回元素。之前前端运行时报"list 没有方法 append()"。
- **局部名现在优先于内建**：`var all = [...]`、`def pick(len, min)` 都按局部变量走；没声明的地方 `len(x)` 仍然翻成内建。之前是"变量名和内建同名就静默变成函数对象"，现在编译期按作用域分流。
- **关键字**：`as`、`all` 这类名字当变量会直接在词法/语法层报错，换 `nodes`、`every` 之类。
- **dict 取不存在的键直接抛 E1004**，判存在要 `"k" in d`。
- **`str` 这类内建不能当值传递**，要 `lambda v: str(v)`。
- **没有 `break/continue`、`**`、`++`、推导式、默认参数、装饰器**；`//` 是注释；调用必须带括号；空值只有 `none`。
- **字符串里的空 `{}` 当字面量**，写 `h("div", {}, [])` 不会再被当插值吃掉。

## 六、已知差异与边界（不藏）

- **int / float 都是 JS Number**：`print(1.0)` 出 `1`，原生出 `1.0`。
- **循环变量是 `let`**：循环外不可见；原生可见。要跨循环就先 `var`。
- **重渲染是整树重建**：1000 行改一行，DOM 只动 5 次，但节点描述要重建 1000 个，所以是 21.9 ms 而不是 1 ms。要再压就上 `memo`（按 props 跳过子树），还没做。
- **无 key 时按索引复用**：列表会错位复用节点，长列表请给 `key`。
- **编译器只做语法检查**，没有类型推断；错误靠行标记映射回 `文件:行`。
- **不支持** `with`、`struct`，遇到直接报错，不静默降级。
- **`examples/todo` 还是旧写法**（`el_*` 手动操作），没迁到组件层；新代码请照 `examples/app`。

## 七、下一步（按性价比）

1. **`memo`**：按 props 跳过未变化的子树，把 21.9 ms 压到 1–2 ms 量级。
2. **`impor web` 子命令**：把 `build_web.impor` 收进 `impor_native.exe`，不用记长参数。
3. **组件作用域样式**：`body.html` 现在全局 CSS，加 `<style>` 局部化。
4. **`examples/todo` 迁到组件层**，删掉并存的旧写法。
5. **WASM 直出**：不经过 JS 直接出 `.wasm`，工程量大，留给 G3。

## 八、包与版本约束（`pkg check`）

本工程根目录有一份 `impor.toml`，声明它用到 SDK `lib` 里的两个包：

```toml
[dependencies]
webkit  = ">=1.0.0"
filekit = ">=1.0.0"
```

跑检查：

```powershell
cd apps\impor_web
impor pkg check
# [通过] 2 项版本约束满足，无缺失、无冲突     ← 退出码 0
```

把 `filekit` 改成 `">=9.0.0"` 再跑：

```
  x . 要 filekit >=9.0.0，实际 1.0.0
[失败] 1 个问题                                ← 退出码 1
```

能查四类问题：**版本不满足**、**包缺失**、**同包多约束冲突**、**两包互依赖成环**。查找顺序是「项目 `./lib` → SDK `lib`」，所以项目自己 `./lib` 是空的时候也能找到装成全局的包。

约束写法：`>=` `<=` `>` `<` `==` `!=`、裸版本（`1.0` 等于 `1.0.0`）；空值 / `0` / `*` 表示任意版本。

锁文件 `impor.lock` 记着每个包的版本和内容指纹，`pkg check` 会比对：

```powershell
impor pkg lock      # 生成 / 刷新锁（落在项目根；没有 impor.toml 就落 SDK 根）
impor pkg check     # 版本漂移、缺包、多余包、内容被改，都会红
```

```
  x 锁 webkit 1.0.0，实际 1.0.1
  x webkit 内容 sha256 不符（锁 6534a8a96373…，实际 74761d43242c…）
[失败] 2 个问题
```

指纹三级回退：安装产物 `.zip` → 单入口 `.impor` → `dir /s` 目录清单。前两级直接哈希内容，第三级只保证改名、增删、改大小能抓到；「大小和时间戳都没变」的编辑抓不到，这点别误会。

装包也能按约束挑版本，registry 支持本地目录、完全离线：

```powershell
impor pkg registry D:\myreg            # 指向本地目录
impor pkg install webkittest           # 按 impor.toml 的约束挑最高版本
impor pkg install webkittest@==1.0.0   # 命令行约束优先于 toml
```

registry 目录约定 `<reg>\<包名>\<包名>-<版本>.zip`，一个版本一个文件。一个都不满足时报错并列可用版本；无参 `pkg install` 发现已装版本不满足约束会重装。装包自检：`pwsh -File tools\pkg_install_selftest.ps1` → 7 通过 / 0 失败（约 25 秒）。

**远端源也能选版本**：静态托管列不出目录，所以源上要有索引。两种都认——`index.txt`（一行 `包名|版本|sha256|文件名`，本地一条命令生成）和 Python 侧 `pkgmgr.py` 一直在写的 `index.json`（官方源就是它）：

```powershell
impor pkg index D:\myreg     # 扫版本、算 sha256、写 D:\myreg\index.txt
impor pkg index              # 远端源：只读，列出有哪些版本
impor pkg avail webkittest   # 这个包有哪些版本，项目约束会装哪个
```

源布局三种都支持：`<包>\<包>-<版本>.zip`、平铺的 `<包>-<版本>.zip`（官方源就是这种）、旧的 `<包>\<包>.zip`。

远端 `install` 的顺序是：读索引 → 按约束挑版本（命令行 `@` > toml > 任意）→ 下载索引里的 `url` → 核对 sha256，不符就删文件退出 1；取不到索引就退回老的单版本路径 `<源>/<包名>/<包名>.zip`，老源不用改。`pkg check --no-hash` 跳过内容指纹，改 toml 时快很多。

**发布自己的包**：`pkg publish` 一条命令打包、算 sha256、更新源索引；同版本重发会被拒（`tar` 会带 mtime，同内容两次打包指纹不同，覆盖会让别人锁里的指纹突然失配）。

```powershell
cd D:\work\myplib
impor pkg publish      # → <源>\myplib\myplib-1.1.0.zip + index.txt
impor pkg outdated     # 已装包里谁有更高版本：^ myplib 1.0.0 -> 1.1.0
impor pkg update       # 按约束升上去（upgrade 的别名）
```

发布自检：`pwsh -File tools\pkg_publish_selftest.ps1` → 7 通过 / 0 失败（约 9 秒，全程离线）。跟 npm 对照：`init / install / add / remove / list / search / view(avail) / publish / outdated / update / run` 都有，缺 `deprecate / unpublish`。

**`npm run` 的对应物**：`impor.toml` 的 `[scripts]` 段 + `pkg run`。cwd 固定项目根、退出码原样透传、多余参数直接接在命令后面。

```powershell
impor pkg run                 # 列脚本
impor pkg run test            # > node test/selftest.js → 24 通过 / 0 失败
impor pkg run check           # 连开发依赖一起查
impor pkg install             # [dependencies] + [dev-dependencies] 一次装齐
```

本工程的 toml 里已经写了四条：`test` / `parity` / `check` / `build-dev`，`[dev-dependencies]` 里放了 `argkit`。dev 依赖**装了会进锁、但不随包下发**——别人装你的包时只读 `[dependencies]`，不会被逼着装你的测试工具。自检：`pwsh -File tools\pkg_run_selftest.ps1` → 11 通过 / 0 失败（约 9 秒，离线）。

**发出去之后还能收**：`pkg deprecate` 给版本加一句提醒（装得上，但会看到"已被标记弃用"），`pkg unpublish` 从源撤下（删索引行 + 删 zip）。

```powershell
impor pkg deprecate dplib@1.0.0 有安全漏洞，请升到 1.1.0
impor pkg deprecate dplib              # 不带消息 = 清除标记
impor pkg unpublish dplib@1.0.0        # 撤版
```

索引第 5 列承载弃用消息，没标记的行仍是 4 列，老工具照读；`pkg index` 重扫目录时会继承已有标记。自检：`pwsh -File tools\pkg_dep_selftest.ps1` → 7 通过 / 0 失败（约 6 秒，离线）。

**线上源实测可用**：默认源 `https://everett131113.github.io/Impor/registry` 上 13 个包全部可读，`impor pkg install` 能真的把 `strbox`、`datex` 装下来并核对 sha256，装完 `pkg check` 全绿。索引自检：`pwsh -File tools\pkg_index_selftest.ps1` → 7 通过 / 0 失败（约 13 秒，用 `python -m http.server` 在 127.0.0.1 当静态源，不联外网）。

**源里现在也有自家包了**：`dist\registry` 补了 `index.txt`（16 行），并把 `webkit` / `filekit` / `argkit` 发布进去。指到本地源就能装到它们，装完能用它编译真程序：

```powershell
impor pkg registry <SDK>\dist\registry
impor pkg install webkit        # 装上，sha256 与索引一致
impor build app.impor -o app.exe   # 用装下来的 webkit 编出 396 KB exe
```

还剩一步是 push：本地改了不会自动出现在 GitHub Pages 上，线上要等 `index.txt` 与三个 zip 推上去。

**给包作者的硬约定**：库代码里用 `print`，不要用 `say`。`say` 只在 native64 后端（CLI 自己）存在，`build` / `run` 走 C（tcc）后端，运行时报 `C 后端不认识这个内建函数 "say" [E1099]`。

自检（15 项断言，跑一遍约 26 秒——锁用例要算 sha 和遍历目录；会临时改包 toml、追加一行源码、改包目录名，全部还原）：

```powershell
pwsh -File tools\pkg_check_selftest.ps1
# 结果：15 通过 / 0 失败
```

注意：**改 `launcher\impor_cli.impor` 之后必须重编 `impor_native.exe`**，直接跑 `impor` 看到的还是旧逻辑（`impor_native.exe` 是编译产物）：

```powershell
impor\imporc.exe build launcher\impor_cli.impor -o %TEMP%\in_new.exe
copy /y %TEMP%\in_new.exe impor_native.exe
```

一个副作用要知道：`pk_scope()` 靠“当前目录有没有 `impor.toml`”决定 `pkg install` 装哪儿。本工程现在有这份 toml，所以在 `apps\impor_web` 里执行 `impor pkg install xxx` 会装进 `apps\impor_web\lib`，而不是 SDK 的 `lib`；装出来的是这个工程私有的依赖，这正是想要的行为。反过来，在 SDK 根目录装包仍然进 `lib`（根目录保持没有 `impor.toml`，是有意为之）。
