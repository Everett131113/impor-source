# SBOM —— Impor 由什么组成

> 由 `tools/gen_sbom.py` 自动生成，勿手改。版本 5.17

## 源码构成

| 语言 | 文件 | 行数 | 占比 |
|---|---:|---:|---:|
| impor | 772 | 294566 | 62.1% |
| c | 91 | 74398 | 15.7% |
| python | 104 | 67323 | 14.2% |
| c-header | 101 | 36636 | 7.7% |
| powershell | 20 | 1483 | 0.3% |
| batch | 10 | 249 | 0.1% |
| **合计** | **1098** | **474655** | 100% |

## 发布产物

| 文件 | 字节 | SHA-256 |
|---|---:|---|
| `impor_native.exe` | 1341440 | `81bdc5e7b4a7f819b1bf29b3ac96c93ca4074d648232f0101922c24ca60fd1a2` |
| `impor/imporc.exe` | 2785792 | `4bb4c3c50bbbab21c05bf586b51a8e6d91bad41b7fd88a8797e39be8d1eeebf9` |
| `dist/ImporPortable.exe` | 13807715 | `de216d623a5d556d823d4fec6251364273edf73610ae94cf5bc1270740c3a813` |
| `impor/tcc/win32/tcc.exe` | 20992 | `11b86934bb2833f57fa0453a605ca342aee9207e193faea9b973baa2b2b4c35b` |

## 外部依赖

| 名称 | 类型 | 路径 | 说明 |
|---|---|---|---|
| tcc (Tiny C Compiler) | bundled-toolchain | impor/tcc/win32/tcc.exe | 随包分发，用于 32 位产物；缺失时 build 退化为需要系统 gcc |
| Windows 系统 DLL (kernel32/user32/advapi32/ws2_32 等) | os-provided | — | 由操作系统提供，不随包分发；FFI 白名单在 .impor/ffi_allow.json 内 |
| certutil.exe | os-provided | — | 仅 --sealed 打印 SHA-256 时调用；缺失时只少一行哈希，不影响产物 |
| gcc (可选) | optional-build-tool | — | 存在时 build 默认走 gcc -O2（产物更大但更快）；不存在则用随包 tcc |

## 构建属性

- 构建过程无需联网：`--offline` 下零外连
- 无遥测
- 可复现：`tools/repro_build.ps1`
- 密封交付：`impor build --sealed`


## 未计入的转译产物

以下文件是 imporc 生成的 C 展开（内容是整个运行时），**不是手写源码**，因此不计入上面的构成统计：

| 文件 | 字节 |
|---|---:|
| `_ir_iter2.c` | 373500 |
| `bench7.c` | 358158 |
| `bench8.c` | 357283 |
| `bench9.c` | 361771 |
| `c1.c` | 355684 |
| `examples/底层/out2.c` | 354130 |
| `h1.c` | 355684 |
| `impor/out2.c` | 940672 |
| `impor_bench.c` | 330842 |
| `impor_repl.c` | 330592 |
| `impor_teach_grade.c` | 330843 |
| `imporc_axerr.c` | 758784 |
| `imporc_base.c` | 757299 |
| `imporc_core/src/ucd/ucd_tables.c` | 16617126 |
| `imporc_new.c` | 741094 |
| `imporc_new2.c` | 741094 |
| `imporc_new3.c` | 742262 |
| `imporc_new4.c` | 750566 |
| `iter.c` | 373893 |
| `lib.c` | 340264 |
| `plain.c` | 374648 |
| `r1.c` | 374648 |
| `r2.c` | 374648 |
| `spd.c` | 356087 |
| `spd_cli19.c` | 368984 |
| `spd_new.c` | 368606 |
| `t_str_after.c` | 374169 |
