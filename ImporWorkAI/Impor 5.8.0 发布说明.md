# Impor 5.8.0 发布说明

## 版本定位

**Impor 5.8.0** 的主题是「给 Impor 补上原生软件的两条腿」：上一版把 Native64 磨成完整原生后端，
这一版回答"用 Impor 能做出什么原生软件"。按性价比把候选能力分成 S / A 两档，两档都做完了。
语言表面零变化：不新增关键字、不新增语法糖（遵循 v3.5 冻结）。

## 编译器内核：SSA 机器无关优化（对标并超越 XLang）

5.8.0 在编译器内部落地完整 SSA（静态单赋值），语言表面零变化、不新增关键字、不新增语法糖：

- 完整 SSA 构建与 out-of-SSA：CFG、支配树（Cooper-Harvey-Kennedy）与支配边界、剪枝 φ 插入、沿支配树重命名、临界边拆分、φ 降 MOVE 回线性 IR。
- 三个机器无关优化 pass：SCCP 稀疏条件常量传播（Wegman-Zadeck 双 worklist，同时做常量折叠与不可达块删除）、CSE 公共子表达式消除（沿支配树对纯运算去重）、复制传播。
- 安全 gate：仅对 18 个 SSA 安全算子生效，含不支持特性的函数自动跳过，不影响正确性。
- 实测：62 个可分析示例总指令数 3371 → 2869（**减少 14.9%**），43 个示例有缩减、零异常；跨块常量分支、重复表达式等线性优化无法处理的场景，SSA 可大幅压缩。

## S 档：编译期常量 `ffi_call`——Native64 直调 Win32

不引入 `extern` 之类的新关键字，而是让既有的 `ffi_call(...)` 内建在**编译期常量**形式下
直接烘焙进 PE 导入表：

- 库名 / 函数名 / 返回类型 / 参数类型表在编译期确定 → 编译期解析符号、写导入表、
  用 Win64 ABI 发射调用；运行时零 `LoadLibrary`，产物仍是单文件 exe。
- 参数值可以是变量（只要求库名/函数名/类型表是常量），所以 `VirtualAlloc` 拿到的指针能继续
  传给下一个调用。
- 类型表 `int/bool/i32/float/str/cstr/ptr/addr/void`，最多 8 个参数，第 5 个起按 ABI 落栈；
  整数/浮点各自计数装寄存器（`rcx/rdx/r8/r9` + `xmm0-3`）。
- 函数名以 `A` 结尾自动改调 `W` 版，字符串参数运行时经 `MultiByteToWideChar(CP_UTF8,...)`
  转 UTF-16，中文不乱码。
- 顺手修掉一个类型推断缺陷：`ffi_call` 的结果原被推断成 unknown，导致 `print` 走错分支、
  输出为空。

示例 `examples/native_ffi_win32/native_win32_demo.impor`（14848 字节单文件 exe）实测项：
Beep、Sleep + GetTickCount64 计时、`lstrlenA("中文测试")=4`、VirtualAlloc/VirtualFree、
6 参数 `MultiByteToWideChar`、8 参数 `WideCharToMultiByte`（第 5–8 实参上栈）、
浮点 `lround`（走 xmm，需要 ucrtbase）、MessageBoxA 中文弹窗。

## A 档一：`bindings/native/impor_native.dll`

薄 C 绑定层，把"FFI 直调太麻烦"的系统能力收成平铺函数：

| 能力 | 函数 |
|---|---|
| 文件对话框 | `im_open_file` / `im_save_file`（`OPENFILENAMEW` 结构体封装，中文路径安全） |
| 剪贴板 | `im_clip_set` / `im_clip_get` |
| 截图 | `im_screenshot`（全屏 24 位 BMP） |
| 串口 | `im_serial_open` / `im_serial_write` / `im_serial_read` / `im_serial_close` |
| 通知 | `im_toast`（托盘气泡，阻塞 seconds 秒） |
| 文件总线 | `im_file_append` / `im_file_read_from` / `im_file_read_print`（后者给 AOT 用） |
| 版本 | `im_version` |

工程要点：随包 tcc 编译（`-shared -rdynamic`，缺 `-rdynamic` 会导出符号查不到）；
tcc 自带 winapi 头过精简（无 `commdlg.h`/`shellapi.h`，`windows.h` 也没 `MultiByteToWideChar`），
因此 C 源完全自包含；`comdlg32.def` / `shell32.def` 为手写导入库；失败统一返回 0，
避免 64 位 ABI 下 `-1` 被读成 4294967295。`bindings/native/build.bat` 一键重建。

## A 档二：`bindings/webview2/impor_webview_host.exe`

给 Impor 一个能显示网页的原生窗口（窗口是 WinForms，页面由系统 WebView2 渲染）：

- WebView2 是 COM 且需要事件回调，Impor 的 FFI 只有"调用→返回"，纯 C 手搓 vtable 不可靠；
  因此用 .NET Framework 自带的 `csc.exe` 编一个 12 KB 独立宿主，Impor 侧只需一次
  `ShellExecuteW`。
- 双向通信走**文件总线**：Impor 往 bus-in 追加一行 JS，宿主每 200ms 取新增完整行
  `ExecuteScriptAsync`；页面 `chrome.webview.postMessage` 的 JSON 追加到 bus-out，Impor 增量读。
- `--shot out.png --shot-delay N` 可在导航完成后延时 `CapturePreviewAsync` 截图再自动退出，
  便于无人验收；`--devtools` 打开 F12。
- `bindings/webview2/demo/`（`index.html` + `demo.impor`）：Impor 启动窗口 → 打印页面消息 →
  注入一行 `imporLog('来自 Impor 的问候')`，实测双向通道与中文渲染均正常。

## 验证结果

- `test_native64 / test_native_gc / test_elf64 / test_vm / test_ir / test_optc`：
  **107 个测试全绿（2 skip）**。
- `python Impor.py release-check`：版本一致性、生产化必备文件、一致性用例数量 3 项全过。
- A 档两个产物逐项实测：对话框（选中/取消）、剪贴板往返、全屏截图、托盘气泡、
  总线追加/增量读/读取输出、串口错误路径、窗口渲染中文、双向总线、截图导出。

## 已知限制

- `impor_native.dll` 只提供 64 位；串口只验证了错误路径（本机无串口设备）。
- native 后端（AOT）对 `ShellExecuteW` 这类"多字符串参数 + 第 5 参数上栈"的 ffi 调用仍有
  0xC0000005，A 档二请走解释器（`impor run`）。
- WebView2 依赖系统里的 Edge WebView2 Runtime（Win10/11 一般自带，也可装 Evergreen Runtime）。

## 安装与兼容性

- 平台：Windows x64；发布件 `Impor-5.8.0-Windows-x64.zip`（含完整源码、工具、示例与便携版）
  与 `vscode-impor-5.8.0.vsix`，均附 SHA256 校验。
- 语言表面零变化，旧版 Impor 源码可直接在 5.8.0 运行。
