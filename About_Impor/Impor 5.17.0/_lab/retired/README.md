# 退役区（可恢复，不要直接删）

放的是已经被取代、但先留着对照的产物。恢复只需要把文件搬回原路径。

## 2026-12-19 —— 旧的工程工具 CLI 退役

| 文件 | 原路径 | 为什么退 |
|---|---|---|
| `tools-impor_cli-20261219.impor` | `tools\impor_cli.impor` | 和 `launcher\impor_cli.impor` 是两套同名不同语义的 CLI。旧的那份 `find_imporc()` 只向上找三层 `impor\imporc.exe`、模板路径是 `"templates/" + 名字`，所以**只在仓库根能跑**：装到 `D:\Impor` 之后在别的目录 `impor new` 报「没有这个模板」，`impor run` 拿到空前缀，cmd 把 `build` 当命令名。 |
| `impor-exe-old-20261219.exe` | `impor\impor.exe` | 上面那份源码编出来的产物，461,824 字节。发布包（`dist\Impor-5.17.1-x64`）里从来没有它，`impor.bat` 也只用 `impor_native.exe`。 |

现在的唯一入口：`impor_native.exe`（源码 `launcher\impor_cli.impor`），`impor.bat` 在缺 exe 时用 `impor\imporc.exe` 自动重建。

`templates\` 目录保留：crud / worker / cli 三个骨架还能手抄进新项目，只是没挂到 `impor new` 上（发布版 `new` 是单文件模板 script / lib）。
