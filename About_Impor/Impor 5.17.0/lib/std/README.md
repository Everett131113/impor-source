# lib/std —— 原生标准库（当前 32 / 41 可编译）

这里放的是**纯 Impor 写**的标准库，和 `impor\std` 那套旧的分开：

- `impor\std`：60 个模块，历史实现，`import std.x` 默认命中这套
- `lib\std`：41 个模块，原生重写，**更完整但还没接入默认搜索路径**

## 现在的真实状态

⚠️ **不要把这些当成现成可用的标准库。**

2026-12-16 实测：

- 修复前 **0 / 41** 能编译（1,890 处局部变量缺 `var`，205 处假方法 `.slice()`）
- 用 `tools\fix_implicit_var.py` + `tools\fix_slice_call.py` 补完后 **32 / 41** 能编译
- 但「能编译」不等于「能跑」：`hashx` 编译通过，一运行就挂在
  `C 后端不认识这个内建函数 "bxor"`

**根因：Impor 目前没有位运算**（`& | ^ ~ <<` 和 `band/bxor/shl/shr/bnot` 都不存在），
凡做哈希、校验和、编解码的模块在语言补上位运算之前不可能正确工作。

完整清单、9 个失败模块的逐个原因、以及实测出来的真实 API 面，
见 [`../docs/标准库-真实状态-20261216.md`](../docs/标准库-真实状态-20261216.md)。

## 怎么自己验一遍

```powershell
# 逐个编译，看真实结果
Get-ChildItem lib\std\*.impor | ForEach-Object {
  & .\impor_native.exe build $_.FullName -o "$env:TEMP\$($_.BaseName).exe"
  "{0,-12} exit={1}" -f $_.BaseName, $LASTEXITCODE
}
```

注意：改了本目录下任何模块后，`import std.x` 的主脚本会因为侧车戳记不含依赖
而打印「已是最新」并复用旧 exe —— 先删掉 `<产物>.impsrc` 再编。

## 目录约定

- 每个模块一个文件，文件名即模块名，`import std.<名字>` 引用
- 顶层只写 `def`，不写 `main`，不自动执行
- 模块之间用 `import std.xxx`（`graph` 依赖 `heapx`、`chart` 依赖 `strfmt`）
