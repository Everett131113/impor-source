# -*- coding: utf-8 -*-
"""版本号读取：仓库根 VERSION 为唯一真源，构建/冻结时允许回退基线。"""
import os

_BASE = "5.18.0-beta"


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

# 人类可读写法：5.18.0-alpha -> 5.18.0 Alpha
__version_label__ = (__version__.replace("-alpha", " Alpha")
                                  .replace("-beta", " Beta")
                                  .replace("-rc", " RC"))


def parse(text=None):
    """把版本号解析成可比较的数字元组。

    '5.18.0-alpha' / '5.18.0 Alpha' / '5.17.4' 都能解析；无法解析时返回 ()。
    """
    s = __version__ if text is None else str(text)
    head = s.replace("-", " ").split()[0] if s else ""
    out = []
    for part in head.split("."):
        digits = "".join(ch for ch in part if ch.isdigit())
        if not digits:
            break
        out.append(int(digits))
    return tuple(out)
