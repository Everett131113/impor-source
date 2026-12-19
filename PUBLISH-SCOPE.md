# 公开范围：哪些发了，哪些没发

这份文件是账本，不是免责声明。所有数字来自 2026-12-19 对 `C:\Users\41482\Desktop\Impor_Master_Files` 的实际统计。

## 总账

| | 文件 | 体积 |
|---|---|---|
| 扣除作者指定不发的 6 项之后的开发树 | 19,076 | 3,825.6 MB |
| **本仓库实际公开** | **9,320** | **270.4 MB** |
| 未公开 | 9,756 | 3,555.2 MB |

> 注：9,320 = 9,315 个源码/数据文件 + 根目录的 README / LICENSE / NOTICE / TRADEMARK / PUBLISH-SCOPE / .gitignore。推送过程中，嵌套在子目录里的 .gitignore 曾把 5,481 个文件判为忽略，已用 git add -f 补入，所以实际公开数高于最初统计。

也就是说：**文件数的 49%、体积的 7%** 进来了。体积差得远，原因全在下面这张表。

## 作者指定不发的 6 项（原样尊重，一个字节没动）

| 项目 | 体积 |
|---|---|
| `_Archive` | 40.3 MB |
| `Py_for_Impor`（本机私有 Python 环境） | 58.6 MB |
| `Impor_Version_Tree` | 0.2 MB |
| `Gewu_Lab`（格物 · 数理实验室） | 7.5 MB |
| `_图标对照` | 0.1 MB |
| `格物 · 数理实验室.lnk` | 快捷方式 |

## 按类型排除的（可复现的产物，不是源码）

| 类型 | 文件 | 体积 |
|---|---|---|
| `.exe` 可执行文件 | 1,668 | 1,532.3 MB |
| `.zip` 压缩包 | 81 | 1,011.1 MB |
| `.c` 生成物（在 `_build_tmp` / `_run_tmp` 里，由 Impor 编译输出） | 1,306 | 526.9 MB |
| `.seal` 密封包 | 329 | 126.8 MB |
| `.pack` | 2 | 60.1 MB |
| `.o` 目标文件 | 97 | 56.7 MB |
| `.bak` 备份 | 33 | 41.1 MB |
| 无扩展名的缓存/临时文件 | 1,242 | 39.3 MB |

另外排除：`build/`、`build32/`、`_build_tmp/`、`_run_tmp/`、`_run_conformance/`、`dist/`、`__pycache__/`、`node_modules/`、`.git/`、`EBWebView/`（WebView2 浏览器缓存）、`*.dll`、`*.pdb`、`*.lib`、`*.pyc`、`*.whl`、`*.msi`、`*.7z`、`*.rar`、`*.tar`、`*.gz`、`*.pma`、`*.ilk`、`*.exp`、`*.obj`、`*.lnk`。

## 为什么这么切

1. **GitHub 算式**：单文件上限 100 MB（硬限制），推荐的仓库体积远小于 3.8 GB。把 1.5 GB 的 exe 塞进去，`git clone` 会变成几小时的下载，等于把"开源"做成"不可用"。
2. **源码没少**：`.c` / `.h` / `.py` / `.impor` / `.impsrc` / `.md` / `.json` / `.csv` / `.wav` / `.png` 这些都在里面，包括 `_lab` 那 2,900 多个实验文件。被排除的 `.c` 全是 `_build_tmp` 里编译中间产物（每个 ~400 KB、内容是按源码生成的 C 代码），主树的 `imporc_core/src`、`impor/`、`selfhost/` 一行没删。
3. **想拿产物的人另有入口**：`v5.17.2` release 里有打包好的 exe 和 tcc 工具链。

## 如果以后要连产物一起发

走 release 资产，不要走 git：`gh release upload <tag> <文件>`。仓库保持源码形态，二进制在 release 里按版本存档，`git clone` 才不会变成灾难。

## 敏感信息扫描

发布前对全部文本文件跑过密钥形态扫描（`ghp_` / `github_pat_` / `sk-` / `AKIA` / `PRIVATE KEY` / `xox[baprs]-`），12 处命中，逐个看过：11 处是 wasm 的 base64 载荷里撞出的假阳性，1 处是 `make-cert.ps1` 里**生成**密钥时用的 PEM 头模板（不是真密钥）。没有真实凭据进入本仓库。
