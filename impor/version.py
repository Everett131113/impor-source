# -*- coding: utf-8 -*-
"""版本号读取：仓库根 VERSION 为唯一真源，构建/冻结时允许回退基线。

全仓只有 VERSION 一个文件写"当前版本"。本模块把它读成 __version__，
再用 version_tuple() 给需要比较大小的地方（编辑器检查更新）提供定长元组，
避免 "5.17" 与 "5.17.2" 直接比元组时 2 段 < 3 段、把旧版当新版。
"""
import os

# 真源文件缺失时的回退值：必须与 VERSION 同线，改版本时一起改
_BASE = "5.17"


def _read_version():
    here = os.path.dirname(os.path.abspath(__file__))
    for path in (os.path.join(os.path.dirname(here), "VERSION"),
                 os.path.join(here, "VERSION")):
        try:
            with open(path, encoding="utf-8") as f:
                v = f.read().strip()
            if v:
                return v
        except OSError:
            continue
    return _BASE


__version__ = _read_version()


def version_tuple(v=None):
    """定长三元组，用于版本大小比较。"5.17" → (5, 17, 0)。"""
    parts = []
    for chunk in str(v or __version__).split("."):
        try:
            parts.append(int(chunk))
        except ValueError:
            parts.append(0)
    while len(parts) < 3:
        parts.append(0)
    return tuple(parts[:3])
