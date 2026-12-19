# -*- coding: utf-8 -*-
# Impor.exe 的桥接入口（转发器）
#
# Python 参考实现（Impor.py / impor 包 / impor_shell.py）现在整体位于
# ..\_archive_python\ ，不在 Impor 的任何默认执行路径上：
#   CLI / 编译器 / 运行时 = impor_native.exe -> imporc.exe -> 随包 tcc（零 CPython）
#   GUI 编辑器 = 本文件 -> _archive_python\launcher\impor_open.py（tkinter，唯一保留的 Python 组件）
#
# 这样 Impor.exe 不再悄悄指向 impor\ 下的 .py，同时「双击 .impor 用 Impor 打开」行为不变。
import os
import sys
import runpy

HERE = os.path.dirname(os.path.abspath(__file__))
ARCH = os.path.join(os.path.dirname(HERE), "_archive_python")

for p in (os.path.join(ARCH, "launcher"), ARCH):
    if p not in sys.path:
        sys.path.insert(0, p)

runpy.run_path(os.path.join(ARCH, "launcher", "impor_open.py"), run_name="__main__")