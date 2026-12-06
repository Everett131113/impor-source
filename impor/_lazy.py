# -*- coding: utf-8 -*-
"""按需 import 的重量级标准库代理。

命令行 `impor run` 的启动路径上，`ctypes` / `json` / `subprocess` / `shutil`
只有少数几个冷门内置和子命令真正用到，却在 import 期白白花掉 100~150 ms
（本机实测 ctypes ≈ 53 ms、subprocess ≈ 35 ms、json ≈ 31 ms、shutil ≈ 47 ms）。

用法：

    from ._lazy import lazy
    ctypes = lazy("ctypes")          # 模块级别名，用法与真模块一致
    ...
    ctypes.c_int64(1)                # 第一次访问属性时才真正 import

语义保证：
- 首次访问属性时 `import_module`，之后缓存，重复访问只多一层 `__getattr__`；
- 抛 ImportError 的时机从 import 期推迟到首次使用期（与懒加载同义，可接受）；
- 不支持 `from ctypes import c_int64` 这种取名字的写法——需要时请用属性访问。
"""
import importlib


class LazyModule(object):
    __slots__ = ("_name", "_mod")

    def __init__(self, name):
        object.__setattr__(self, "_name", name)
        object.__setattr__(self, "_mod", None)

    def _load(self):
        mod = object.__getattribute__(self, "_mod")
        if mod is None:
            mod = importlib.import_module(object.__getattribute__(self, "_name"))
            object.__setattr__(self, "_mod", mod)
        return mod

    def __getattr__(self, item):
        return getattr(self._load(), item)

    def __setattr__(self, key, value):
        setattr(self._load(), key, value)

    def __repr__(self):
        mod = object.__getattribute__(self, "_mod")
        return "<lazy %s%s>" % (object.__getattribute__(self, "_name"),
                                "" if mod is not None else " (未加载)")


def lazy(name):
    """返回一个按需加载的模块代理（同一个包内可多处共用）。"""
    return LazyModule(name)