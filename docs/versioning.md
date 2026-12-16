# 版本号约定

## 唯一真源

仓库根 `VERSION` 是**全仓唯一**的版本号来源：里面只有一行，例如 `5.17`。

- `impor version`、编辑器标题、审计日志读的都是它（`impor/version.py`）；
- `pyproject.toml` 用它做包版本（`version = { file = ["VERSION"] }`）；
- 其余所有"当前版本"字样由 `tools/version_sync.py` 从它写入，不手改。

## 派生点（改版本只改 VERSION）

| 类别 | 位置 |
|---|---|
| 运行时 | `impor/ir.py` 的 `IR_VERSION` |
| 编辑器扩展 | `vscode-impor/package.json` 的 `version` |
| 打包 | `tools/pack_release.py` 的 `VER`、`site/update.json`（重打包时生成） |
| 自举编译器 | `bootstrap/imporc.impor` 的版本行与横幅 |
| 基线 | `tools/api_baseline.json`、`tools/ir_coverage_baseline.json`、`tools/verify_ir_coverage.py` |
| 文档 | `README.md`（英文默认）、`README.zh-CN.md`、`docs/claims.md`、`RELEASE_NOTES.txt` 首行 |
| 规范 | `docs/spec-<版本>.md` 的文件名，以及指向它的链接（README、快速上手、`tools/readme_firstscreen.py`） |

用法：

```powershell
py -3.11 tools/version_sync.py --check      # 有漂移退出码 1，CI 用这个
py -3.11 tools/version_sync.py --apply      # 按 VERSION 修所有派生点
py -3.11 tools/version_sync.py --set 5.18   # 升版：写 VERSION 再 apply
```

## 版本写法

- 正式写法是两段：`5.17`。需要给单个修复编号时用三段：`5.17.1`。
- 只有 VS Code 扩展清单强制三段，`pack_release.py` 用 `_semver3()` 把 `5.17` 补成 `5.17.0`，
  **不引入第二个版本号**。
- 版本比较统一走 `impor/version.py` 的 `version_tuple()`（定长三元组），
  否则 `(5, 17)` 和 `(5, 17, 2)` 直接比元组会把旧版判成新版。

## 历史里的版本号不是发布号

源码注释、CHANGELOG、`docs/releases/*`、`修复报告-*.md` 里出现的 `5.17.3：`、`6.0：` 这类前缀，
描述的是**"这条能力属于哪一轮设计"**，不是发布状态：

> 一个设计笔记可能按 `6.0` 规划十一个 OOP 关键字，实现时并进 `5.17`，但注释里的前缀被保留下来当索引。

因此这些位置**不做批量改写**——改它们不影响行为，只会制造无意义的 diff。判断某个能力到底有没有，
不要看注释里的版本号，看这三处：

| 想知道 | 看哪里 |
|---|---|
| 语法是否接受 | `impor/lexer.py` 的 `KEYWORDS` / `IMPLEMENTED_*` / `UNIMPLEMENTED_*` |
| 语义是否实现 | `impor/interpreter.py` 对应节点分支 |
| 是否被门禁覆盖 | `conformance/cases/` 里有没有对应用例 |

新写的注释不再带未来版本号前缀，改用 `能力：` 之类的标签。

## 不归本工具管的

- **目录名 / 备份名**：改目录名会断开桌面快捷方式和 `.bat` 里的绝对路径，
  应由安装脚本按 `--print-names` 的输出去建。
- **已打好的 zip / vsix / exe / `dist` 里的 VERSION**：只能重跑
  `py -3.11 tools/pack_release.py` 才会变，手改等于伪造发布件。