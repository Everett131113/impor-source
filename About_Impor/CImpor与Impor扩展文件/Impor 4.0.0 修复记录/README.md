# Impor 4.0.0 修复记录（2026-11-21）

桌面工程本体：`桌面\Impor_Master_Files\About_Impor\Impor 4.0.0`
快捷方式：`桌面\Impor 编辑器.lnk`（`pythonw.exe` + `Impor.py`，工作目录指向 4.0.0 工程）

## 本轮两条改动

1. **稳定性内核（4.0.0 加固）**：`impor/stability.py` 五道执行预算（步数 / 墙钟 / 内存 / 输出 / 单次分配），`--stable` 打开，越界以 `E1020`–`E1024` 结束；五引擎实测对照见工程内 `docs/稳定性对照-4.0.md`。
2. **编辑器键入卡死修复**：键入 `fib(` / `fib()` 不再「未响应」——`refresh()` 改单飞、UI 线程改走 `probe()`、删文件不再遍历整张引用表。键入后空闲期 46.7 s → 4.7 s（探针含 4 s 固定等待），单键 ≤2 ms。

## 怎么验证

```powershell
cd "C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 4.0.0"
python Impor.py stability                          # 8/8 自检
python -m unittest tests.test_v41_editor_freeze    # 6 项：键入不卡死
python -m unittest tests.test_v40_stability tests.test_launcher tests.test_lsp tests.test_semantic_honesty
python tools/check_fmt_all.py                      # 207/207
```

手工：打开 `Impor 编辑器.lnk`，新建文件键入 `fib()`，界面应保持可输入、可滚动。

## 本文件夹内

- `Impor-编辑器卡死修复报告.md`：卡死根因、抓栈证据、改动清单、实测与边界
- `Impor-稳定性-交付报告.md`：五道闸门设计、五引擎对照、代价与边界

版本号仍为 4.0.0（缺陷修复与加固，未走发布流程不擅自升版）；`ImporPortable.exe` 为旧构建（本机无 PyInstaller），重建需先 `pip install pyinstaller`。
