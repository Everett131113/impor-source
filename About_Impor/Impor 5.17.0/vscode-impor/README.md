# Impor (I++) — VS Code 扩展

语法高亮 + 原生语言服务器 + **原生调试器**。全部由 C 实现，**不需要 Python**。

## 前置要求

- [VS Code](https://code.visualstudio.com) ≥ 1.75

就这一条。语言服务器与调试适配器都随扩展分发（`bin/impor_lsp.exe`、`bin/impor_dap.exe`），装在包里直接用。

## 安装

```powershell
code --install-extension vscode-impor-5.17.4.vsix
```

装完如果 VS Code 正开着，`Ctrl+Shift+P` → **Developer: Reload Window**。

## 调试

`.vscode/launch.json` 只需一条配置：

```json
{
  "type": "impor",
  "request": "launch",
  "name": "调试当前 Impor 脚本",
  "program": "${file}"
}
```

行号左侧点红点打断点，按 `F5`。

| 能力 | 说明 |
|---|---|
| 行断点 | 按行号匹配，断点全部标记为已确认 |
| 启动即停 | 配置里加 `"stopOnEntry": true` |
| 继续 / 单步跳过 / 单步进入 / 单步跳出 | 调试工具条，含运行中暂停 |
| 调用栈 | 显示模块帧与每层函数名、当前行 |
| 变量 | 局部与全局；列表、字典、对象可逐层展开 |
| 悬停求值 | 鼠标悬停表达式，在当前帧环境里真实求值 |
| 未捕获异常 | 抛出点停住，回传异常类型与消息 |
| 程序输出 | 脚本 `print` 显示在调试控制台 |

暂停只在语句边界生效；同一行有多条语句时断点会连续停多次。

## 语言功能

| 能力 | 说明 |
|---|---|
| 语法高亮 | TextMate 语法：关键字/内置函数/字符串（含 `r""` 原始串、三引号）/注释/数字/运算符 |
| 语法诊断 | 打开或编辑 `.impor` 文件时实时报告语法错误 |
| 跳转定义 | 光标置于变量/函数/类上 → `F12` |
| 悬停提示 | 显示符号说明（变量/函数签名/类/导入） |
| 文档符号 | 大纲视图列出顶层函数/类/变量/异常/导入 |
| 运行 | 命令面板「Impor: 运行当前脚本」 |
| 格式化 | 命令面板「Impor: 格式化当前脚本」 |
| 补全 / 重命名 / 引用 / 折叠 / 语义着色 | 由原生语言服务器提供，共 15 项能力 |

## 设置

| 设置项 | 默认 | 说明 |
|---|---|---|
| `impor.serverPath` | 空 | 语言服务器路径。留空自动查找：`扩展\bin\` → `扩展\tools\` → 仓库 `tools\` → 当前工作区 `tools\` |
| `impor.dapPath` | 空 | 调试适配器路径，查找规则同上 |
| `impor.cliPath` | `impor` | 「运行当前脚本」调用的启动器 |
| `impor.pythonPath` | `python` | 仅当上面两级都找不到原生 exe 时才用到的回退项 |

## 开发与打包

```powershell
cd vscode-impor
npm install                                    # 只装 vscode-languageclient（可选，缺了也不影响调试）
npx --yes @vscode/vsce package                 # 生成 vscode-impor-5.17.4.vsix
code --install-extension vscode-impor-5.17.4.vsix
```

`bin/` 下两个 exe 来自仓库根 `tools/`，重新编译后覆盖即可：

```powershell
impor\tcc\win32\x86_64-win32-tcc.exe -o tools\impor_lsp.exe tools\impor_lsp.c
impor\tcc\win32\x86_64-win32-tcc.exe -o tools\impor_dap.exe tools\impor_dap.c
```

发布到 VS Code 市场需要 [Publisher 账号](https://code.visualstudio.com/api/working-with-extensions/publishing-extension)
与 Personal Access Token（PAT）。完整步骤见同目录 `PUBLISH.md`。

```powershell
$env:VSCE_PAT = "<你的 PAT>"           # 不要写进仓库
npx --yes @vscode/vsce publish         # 按 package.json version 发布
```

市场包必须包含 `README.md`、`LICENSE`、`CHANGELOG.md` 与 128×128 `icon.png`；本目录已全部就位。
`vsce ls` 可预览实际打包文件，`vsce package --out dist/xxx.vsix` 可指定输出路径。

## 语言服务器单独使用

`bin/impor_lsp.exe` 走 stdio JSON-RPC，任何 LSP 客户端都能接：

```powershell
.\bin\impor_lsp.exe
```

能力：`textDocumentSync`、`publishDiagnostics`、`definition`、`references`、`hover`、`documentSymbol`、`documentHighlight`、`completion`、`signatureHelp`、`workspaceSymbol`、`inlayHint`、`codeAction`、`rename`、`foldingRange`、`semanticTokens`、`formatting`。