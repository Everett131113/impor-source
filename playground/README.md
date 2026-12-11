# Impor Playground

`playground/index.html` 是**开箱即用**的静态画廊：每个 demo 都是一个内嵌 wasm 的单文件 HTML，
双击就能在浏览器里看到真实执行结果，不联网、不装任何东西。

## 为什么不能在线改代码

浏览器里没有 Impor 编译器。`impor wasm` 是宿主侧的编译步骤，所以这里做的是
**预编译**：源文件在 `demos/`，编译产物在 `demo/`，首页只是把结果列出来。

想改代码就在本地跑，一行命令就能得到同样形态的页面：

```powershell
python Impor.py wasm playground/demos/sum.impor --html out.html
```

（不要 Open in browser 里手改网页里的 wasm —— 那是二进制。）

## 重新构建

```powershell
python playground/build.py             # 全量重建
python playground/build.py --check     # 只检查产物是否齐全、是否比源文件旧
```

产物：

| 路径 | 内容 |
| --- | --- |
| `demos/*.impor` | 源文件，人写的 |
| `build/*.wasm` | 中间产物，可以直接喂给任何 WASM 运行时 |
| `demo/*.html` | 单文件演示页（内嵌 wasm，无外链） |
| `index.html` | 画廊首页，由 `build.py` 生成，**别手改** |

## 部署到 GitHub Pages

**前置条件**：GitHub Pages 对**私有仓库需要 GitHub Pro**。免费账号只能给公开仓库开 Pages。
所以要么把仓库转公开，要么就本地双击 `index.html`——效果完全一样，因为没有外部依赖。

公开后两种开法都行：Settings → Pages 选 `main` 分支 `/ (root)`，访问 `/playground/`；
或者加一个上传 `playground/` 目录的 Actions workflow。全是静态文件，不需要构建环境。

## 加一个 demo

1. 在 `demos/` 放一个 `.impor`。当前 WASM 子集**已经覆盖**：整数（`+ - * %`，溢出 trap 对应
   E1012）、浮点（`+ - * /`、`print` 浮点）、字符串（字面量、`+` 拼接、`len`、`print` 混排）、
   列表/字典（字面量、下标、`len`）、`if` / `while` / `for i in range(n)` / `def` / 递归。
   还没进去的是：类与闭包、异常、`break` / `continue`、`div()`、容器的高阶方法。
   越界会得到明确的 `WasmUnsupported` 报错（带行号），不会静默改语义。
2. 在 `build.py` 的 `DESCS` 里按展示顺序加一行：`(文件名, 标题, 一句话说明)`。
3. `python playground/build.py`。
4. 想确认新 demo 真的跑对了，用与页面同一套胶水对拍：
   `node` 里按 `_WASM_HTML` 的 imports 实现 `print_i64/print_f64/print_str/print_nl`，
   再和 `python Impor.py run demos/x.impor --no-native` 的输出逐行比。

## 当前 8 个 demo

| demo | 展示什么 |
| --- | --- |
| `sum.impor` | for 循环 + 累加，最小的完整程序 |
| `fib.impor` | 递归、if 分支、返回值 |
| `gcd.impor` | while + 取模 |
| `primes.impor` | 嵌套 while 试除 |
| `power.impor` | 循环累乘；改到 70 次会触发 64 位溢出 trap |
| `grid.impor` | 嵌套 for 的三角输出 |
| `strings.impor` | 字符串拼接 + `len`，输出与解释器逐行相同 |
| `floats.impor` | 浮点乘除，输出与解释器逐行相同 |