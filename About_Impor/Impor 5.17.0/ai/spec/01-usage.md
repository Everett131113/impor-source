## 0. 怎么用

1. 把本文件整篇塞进上下文，当作硬约束，不是参考读物。
2. 让模型**只输出一个 `.impor` 文件的内容**，不要解释、不要 Markdown 代码围栏以外的文字。
3. 落地后立刻验证：

```powershell
.\impor_native.exe run 你的脚本.impor
```

4. 要交付给别人，编译成单 exe：

```powershell
.\impor_native.exe build 你的脚本.impor -o 工具.exe
```

---
