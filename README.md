# Impor 全量源码树

这是 Impor (I++) 项目的**完整开发树**——不是精选出来的演示，是作者本机实际在用的那份工作目录，按主题分目录，原样公开。

> 代码授权见 [LICENSE](LICENSE)（Apache-2.0）；**「Impor」「I++」和图标是保留商标**，fork 之后要改名换图标，细则见 [TRADEMARK.md](TRADEMARK.md)。范围与排除清单见 [PUBLISH-SCOPE.md](PUBLISH-SCOPE.md)。

## 目录里有什么

| 目录 | 内容 |
|---|---|
| `About_Impor/Impor 5.17.0/` | 主开发树：`imporc_core/`（原生 C 核心）、`impor/`（Python 实现）、`selfhost/`（自举）、`bindings/`、`conformance/`、`examples/`、`docs/`、`ai/`、`playground/`、`launcher/`、`vscode-impor/`、`apps/`、`bench/`、`tools/`、`_lab/`（实验场） |
| `ImporWorkAI/` | 同一套树的 AI 工作副本（历史原因保留，内容和主树有重复） |
| `Igame/` | 用 Impor 写的小游戏与其素材（含 wav） |
| `ImporOS/` | 内核方向的实验（ring 0 / 页表 / CPL3） |
| `Impor_Toolkit/` | 周边工具 |
| `Impor_From_Zero_to_Mastery/` | 教材资产 |
| `_Docs_and_Reports/` | 报告与说明文档 |
| `BlockImpor/` | 相关工具 |
| `00_START_HERE/` | 入口说明 |

## 三个仓库的关系

- **本仓库** = 全量开发树（你现在看的）
- [impor-core](https://github.com/Everett131113/impor-core) = 只放原生 C 核心，干净、可克隆即构建（69 个文件 / 17.6 MB）
- [impor-lang](https://github.com/Everett131113/impor-lang) = Python 完整实现 + 发布说明 + 社区链接

想要能跑的最小集合，用 `impor-core`；想看全部历史现场，用这个仓库。

## 能跑吗

主开发树需要 Windows + PowerShell 7。构建 C 核心：

```powershell
cd "About_Impor\Impor 5.17.0\imporc_core"
.\build.ps1 -Tcc "C:\path\to\tcc.exe" -NoTest      # 或 -Compiler zig
```

`impor-core` 里实测 7.5 秒出 `imp.exe`（10,576,384 B）。本仓库是同一份代码，但多了 `_lab`、历史现场，路径更深；脚本里若有相对路径假设，可能需要按目录调整。

## 为什么有些东西没进来

编译产物（.exe/.o/.a/.dll/.pdb）、压缩包与密封包（.zip/.seal）、构建缓存目录、`.bak` 备份、浏览器缓存，以及作者指定的 6 项私人目录，都不在本仓库。**逐项数字写在 [PUBLISH-SCOPE.md](PUBLISH-SCOPE.md) 里**，不是"悄悄删掉"。
