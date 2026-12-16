# -*- coding: utf-8 -*-
"""Impor Studio 启动引导（被 launcher\\Impor.exe 调用）。

pythonw 下 sys.stdout / sys.stderr 都是 None，编辑器内部只要有一句 print
就会抛 AttributeError 然后静默退出。这里先把它们接到有效流上：
  - stdout → nul（内容不需要）
  - stderr → %TEMP%\\impor-studio.log（追加，便于排查）
之后再把 impor.editor.main() 拉起来。
"""
import os
import sys

_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
if _root not in sys.path:
    sys.path.insert(0, _root)

if sys.stdout is None:
    try:
        sys.stdout = open(os.devnull, "w", encoding="utf-8", errors="replace")
    except Exception:
        pass

if sys.stderr is None:
    try:
        _log = os.path.join(os.environ.get("TEMP", _root), "impor-studio.log")
        sys.stderr = open(_log, "a", encoding="utf-8", errors="replace")
    except Exception:
        pass

from impor.editor import main

if __name__ == "__main__":
    sys.exit(main())