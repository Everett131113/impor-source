# C ABI（--lib）与 LSP / DAP 原生服务 — Impor 5.17.12

这一版补上了两块「和别人打交道」的能力，全部用 Impor 自己写、自己编译，CPython 一行没碰。

- 编译器能在 `--lib` 模式下把 `.impor` 直接编成 **Windows DLL + C 头文件**，C 程序可以链接调用。
- `launcher\impor_lsp.exe` —— 原生 LSP 服务器，编辑器能拿到语法诊断。
- `launcher\impor_dap.exe` —— 原生 DAP 适配器，编辑器能一键编译并运行程序、回收输出。

---

## 1. `--lib`：把 Impor 编成 DLL 给 C 用

### 用法

```bat
impor\imporc.exe build examples\c_abi\lib.impor -o lib.dll --lib
```

产物两个，落在 `-o` 指定的目录里：

- `lib.dll`（367,616 字节）
- `lib.h`（503 字节）

C 侧的写法：

```c
#include "lib.h"     /* tcc 按源文件目录找头文件，不在同目录就补 -I */
int main(void) {
    printf("add = %lld\n", impor_add(2, 3));
    printf("greet = %s\n", impor_greet("Impor"));
    return 0;
}
```

链接运行（tcc 自带，无需 MSVC）：

```bat
impor\tcc\win32\x86_64-win32-tcc.exe -I. examples\c_abi\demo.c lib.dll -o demo.exe
demo.exe
```

实测输出：

```
add(2, 3) = 5
greet("Impor") = Hello, Impor
twice((size_t)21) = 42
```

### 导出规则

- 只导出顶层 `export def`，其余函数一律不出现在 DLL 符号表里。
- 参数和返回值必须显式标注类型，支持 `int / float / bool / str / size_t / void`。
- 符号统一加 `impor_` 前缀，`add` → `impor_add`。
- 类型映射：`int` ↔ `long long`，`float` ↔ `double`，`bool` ↔ `int`，`str` ↔ `const char *`，`size_t` ↔ `size_t`，`void` ↔ `void`。
- 头文件里自动带 `IMPOR_API` 宏（`__declspec(dllexport)` / `dllimport`）和 `extern "C"` 包装，C++ 也能直接 include。
- 额外导出两个工具函数：`impor_free_str()`、`impor_runtime_shutdown()`。

### 内部怎么做的

`imporc` 生成的 C 里，用户函数是 `static Val c_add(Val p0, Val p1)`，`static` 且签名是内部的 `Val`，外部链接不上。所以 `--lib` 走的不是「打开导出开关」，而是**再生成一层包装**：

```c
IMPOR_API long long impor_add(long long a0, long long a1) {
    return rt_int(c_add(v_int(a0), v_int(a1)));
}
IMPOR_API const char *impor_greet(const char *a0) {
    return strdup(rt_str_of(c_greet(v_str(a0))));
}
```

- 进：`v_int / v_float / v_bool / v_str` 把 C 值装箱成运行时值。
- 出：`rt_int / rt_num / rt_truth / rt_str_of` 拆箱。
- `impor_free_str()` 目前是 **no-op**，故意的：`v_str` 的 `strdup` 已经登记在运行时的字符串表里，真去 `free` 会双重释放。等运行时有引用计数再改。

已经打通的边界：`handle / ptr` 参数、类方法导出**暂不支持**，遇到会跳过并在生成代码里留注释。

---

## 2. 原生 LSP 服务器

文件：`launcher\impor_lsp.impor` → 编成 `launcher\impor_lsp.exe`（约 340 行，零依赖）。

### 支持的能力

| 方法 | 行为 |
| --- | --- |
| `initialize` | 回能力：`textDocumentSync: 1`（全文同步）、`completionProvider`、`hoverProvider: false` |
| `initialized` | 无动作 |
| `textDocument/didOpen / didSave / didChange` | 调 `imporc check <文件>`，把「第 N 行」解析成 `publishDiagnostics`，最多 50 条 |
| `textDocument/hover` | 回 `null`（还没做类型推断） |
| `textDocument/completion` | 回空列表 |
| `shutdown` / `exit` | 正常退出 |

### 协议层怎么读的

原生的 `print` 一定带换行，写不了 LSP 的帧头，所以这一版给语言加了 **`write(...)` 语句**：`printf` + `fflush`，不换行。帧读取用 `input()` 逐行吃，按 `Content-Length` 拼正文。

帧格式实测（喂 `initialize` 一帧）：

```
Content-Length: 198

{"jsonrpc":"2.0","id":1,"result":{"capabilities":{...},"serverInfo":{"name":"impor-lsp","version":"5.17.12"}}}
```

诊断实测（故意写坏 `def f(a` 的第 1 行）：

```json
{"jsonrpc":"2.0","method":"textDocument/publishDiagnostics","params":{
  "uri":"file:///.../_bad.impor",
  "diagnostics":[
    {"range":{"start":{"line":1,"character":0},"end":{"line":1,"character":1}},
     "severity":1,"source":"imporc","message":" 期望  )  实际  return"},
    {"range":{"start":{"line":1,"character":0},"end":{"line":1,"character":1}},
     "severity":1,"source":"imporc","message":" 编译失败，不生成产物"}
  ]}}
```

`tools\lsp_probe.ps1` 可以手工喂帧复现。

---

## 3. 原生 DAP 适配器

文件：`launcher\impor_dap.impor` → `launcher\impor_dap.exe`。帧格式和 LSP 一样。

### 支持的命令

| 命令 | 行为 |
| --- | --- |
| `initialize` | 回 `supportsConfigurationDoneRequest / supportsTerminateRequest / supportsSetBreakpoints`，并发 `initialized` 事件 |
| `launch` | 拿到 `program` 路径 → `imporc build` 出临时 exe → 执行 → 把输出逐行作为 `output` 事件推回 → `terminated` + `exited` |
| `setBreakpoints` | 只记录，回 `verified: false` 并提示「断点暂未生效」 |
| `configurationDone` | 若 `launch` 时还没跑，在这里跑 |
| `threads` | 回单个 `main` 线程 |
| `disconnect` / `terminate` | 回空响应并退出 |

一次完整会话（`initialize` + `launch` + `disconnect`）实测 7 条报文，全部是合法 JSON：

```
response initialize
event    initialized
response launch
event    output
event    output
event    terminated
event    exited
```

**断点为什么不做假**：`imporc` 生成的 C 里还没有行号表，也没有暂停/继续的钩子。要做真断点，得先在代码生成阶段插入行映射和 `__debugbreak()` 式的挂起点，那是下一轮的事。这一版宁可回 `verified: false`，也不假装断点生效。

---

## 4. 编译器版本链

| 版本 | 内容 | 大小 |
| --- | --- | --- |
| 517c = 517d | 自举不动点（逐字节相同） | 1,365,504 |
| 517e | + `--lib` | 1,416,704 |
| **517f（已安装）** | + `write` 语句 | 1,420,288 |

`impor\imporc.exe` 已换成 517f；`bootstrap\imporc_517d_keep.exe` 留作回退。

换完之后跑了全量一致性测试，确认没被这两处改动带坏：

```
用例 144 个：通过 144，输出不一致 0，编译失败 0，缺基准 0
耗时 394385 ms
```

日志 `_test_full_517f.log`。

---

## 5. 这一版没做的事（说清楚，不装）

- 断点/单步/变量查看：没有行号表，做不了。
- `handle / ptr` 与类方法的 C 导出。
- `impor_free_str` 真释放（要等引用计数）。
- LSP 的 `hover` 与补全内容：现在只回 `null` / 空列表。
- DAP 的交互式 stdin（程序要输入时目前是一次性跑完）。