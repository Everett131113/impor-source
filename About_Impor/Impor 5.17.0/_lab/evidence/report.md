# Impor 可复现证据报告

- 生成时间：2026-12-19T20:43:11+08:00
- 版本：`5.17`　commit：`749c7837dbac`　未提交改动：164 个文件
- 环境：Microsoft Windows NT 10.0.26300.0 AMD64　PowerShell 7.6.4　机器 朱涛漫漫路
- 总耗时：150.1 秒
- **判定：全部通过**

## 闸门

| 闸门 | 判定 | 退出码 | 耗时 | 关键数字 |
|---|---|---|---|---|
| conformance 语言一致性用例 | 通过 | 0 | 110.4s | 通过 177/177 |
| 两套后端一致性（白名单闸门） | 通过 | 0 | 24.1s | 白名单在册 1；本次差异 1 |
| 错误码契约（两侧逐条一致） | 通过 | 0 | 11.4s | 两侧一致 11/11；自举符合 11/11；原生符合 11/11 |
| JSON AST 入口与源码入口等价 | 通过 | 0 | 1.7s | 一致用例 3/3 |
| 自举固定点（G0 == G1 == G2 + 功能验证） | 跳过 | 跳过 | 0s |  |
| 代际账本（头对齐 / 回滚目标 / 只追加） | 通过 | 0 | 1.7s | 账本头 23；条目 14 |

## 产物哈希（SHA-256）

| 文件 | 字节 | 修改时间 | SHA-256 |
|---|---|---|---|
| `imporc_core\build\imp.exe` | 10,576,384 | 2026-12-19 20:32:48 | `f30fa1da45d9505e19eaf2eec49c1b9cb8f82d440efbba23ce49682eac3a897e` |
| `imporc_core\build32\imp.exe` | 7,765,504 | 2026-12-18 18:27:25 | `f9c164b0a9f5690619ecf79081278ccd9989bcb23fac666c60ab5f598fd67118` |
| `impor\imporc.exe` | 3,478,016 | 2026-12-19 19:23:25 | `8dbd57b141e68609475276f11b81832a37a37dfde9f5cb002b27e318abea1557` |
| `bootstrap\imporc.impor` | 353,625 | 2026-12-19 18:35:34 | `d7096c0c96338eef5fc8223c2974da6493ac37c06ff0e6df13d0348c26fefe50` |
| `bootstrap\imporc_prev.exe` | 3,440,640 | 2026-12-18 21:03:33 | `9f5b4ce7a827a68cd6efbb5338232d4c2fc7a7dcee3590103eab6a23769cf9ac` |
| `_lab\parity\parity64.csv` | 1,353 | 2026-12-19 20:42:55 | `0493d5eaa0369dbd14fdcd25a0037e525d295d3cb00e224d3784a151b2f5115c` |
| `_lab\parity\parity32.csv` | 1,007 | 2026-12-18 18:28:59 | `0e2328e5d932c167a786f75e1829be2da694287e48a00f1f960fb30010162ba7` |
| `_lab\errcontract\error_contract.csv` | 4,825 | 2026-12-19 20:43:06 | `13cbd17757258b55c6fc30bf0800c228afd42f41cba36b4aec9c538c9099a444` |
| `docs\release-ledger.json` | 12,568 | 2026-12-19 19:54:49 | `b7d56ca55eb192e229fa6f87db6df8862402a68084c7aeca85bfd8a364de3a32` |
| `VERSION` | 5 | 2026-12-11 18:18:42 | `5a7c93e5a5d3e2cec710d9d72eba490c57ae0dd030b14f66b7fa50b8ee2c6668` |

## 这份报告不覆盖什么

评审最怕的不是"没验"，是"以为验了"。以下都是**没有**被这几道闸门证明的：

- Linux / macOS 上的构建与运行：本报告只证明当前这台机器上的 Windows 产物。
- 网络类标准库（`std.http` 服务端、Modbus 客户端）：无真实对端，只在单测里覆盖协议编解码。
- 非默认目标的构建产物：默认只验 64 位；32 位基线要显式 `-ImpExe imporc_core\build32\imp.exe` 再跑一遍。
- 恶意输入的模糊测试：AST 入口的封闭集合与预算上限有正向用例，但没有跑长期 fuzz。
- 第三方安全审计：本报告是自证，不是审计结论。
- 内存安全：核心是 C，工具链层（tcc/zig）不带 ASan，本报告不含内存检查结果。

## 怎么自己复核

```powershell
# 在本仓库根目录
pwsh -File tools\verify_all.ps1
# 只验 32 位基线：
pwsh -File tools\verify_all.ps1 -ImpExe imporc_core\build32\imp.exe -OutDir _lab\evidence32
```

每个闸门的原始输出在 `logs\` 下，文件与上面这张表一一对应；报告里的每个哈希都可以用
`Get-FileHash -Algorithm SHA256` 重算。

_由 `tools\verify_all.ps1` 自动生成。闸门红了这份报告就是红的，不会替它说好话。_
