# -*- coding: utf-8 -*-
"""
Impor (I++) 运行时支撑库 —— 供「编译产物」引用。

impor compile 生成的 .py 文件顶部会：
    from impor.runtime import *
    然后直接使用这里的函数（range/vec2/clamp/...）。

注意：本模块刻意用 `_b.` 前缀访问 Python 内建函数，
避免被同名 Impor 内建（range/type/open/hash/...）遮蔽。
"""

import sys
import os
import time
import random
import string
import hashlib
import math
import json
import importlib
import re
import ctypes
import struct
import subprocess
import builtins as _b

from .builtin_manifest import RUNTIME_BUILTINS, check_runtime_namespace

# 4.2：并发内建（线程/锁/原子量）。转译产物 `from impor.runtime import *` 能直接拿到。
from .rt_concurrency import (  # noqa: F401
    thread_spawn, thread_join, thread_alive, thread_id, cpu_count,
    mutex_new, mutex_lock, mutex_unlock, mutex_trylock,
    cond_new, cond_wait, cond_wait_ms, cond_notify, cond_notify_all,
    atomic_new, atomic_load, atomic_store, atomic_add, atomic_sub,
    atomic_exchange, atomic_cas,
)

__all__ = [
    "ImporException", "UserError", "ExitScriptExc", "Vec2", "Color",
    "range", "type", "type_of", "to_num", "to_str", "inputstr", "expect",
    "clamp", "lerp", "remap", "sign", "distance", "angle",
    "randi", "randstr", "seed", "trim", "upper", "lower",
    "strpad", "strcut", "strjoin", "strfind", "strlines", "filelines", "strreplace", "hash",
    "arrappend", "arrpop", "arrfind", "arrfill", "arrdup", "arrrev",
    "shuffle", "max_arr", "min_arr", "sum_arr",
    "vec2", "rgb", "frame", "fps",
    "now", "clock", "sleep", "wait", "pause",
    "watch", "snapshot", "breakpoint", "import_path",
    "open", "readln", "writeln", "filemv", "filecat",
    "fileexists", "filemkdir", "fileread", "filewrite",
    "json_encode", "json_decode",
    "defer_enter", "defer", "defer_exit",
    "args", "cls", "tick_frame", "err_name", "err_attr", "load_module",
    "load_rel_module", "star_import", "install_tb_map", "attr_kw", "list",
    # 5.17：编译产物也提供 FFI（转发解释器实现，共用同一张库表与缓冲区表）
    "ffi_open", "ffi_call", "ffi_alloc", "ffi_alloc_str", "ffi_buffer_size",
    "ffi_buffers", "ffi_read_i64", "ffi_write_i64", "ffi_read_f64",
    "ffi_write_f64", "ffi_read_str", "ffi_write_str", "ffi_read_str_at",
] + sorted(RUNTIME_BUILTINS)


# ---------------- 异常 ----------------
class ExitScriptExc(BaseException):
    pass


class ImporException(Exception):
    def __init__(self, name, msg, lineno=0, col=0):
        self.name = name
        self.msg = msg
        self.lineno = lineno
        self.col = col          # v2.11：列号（1 起，0=未知）
        super().__init__(f"{name}: {msg}")


class UserError(ImporException):
    """用户 exception 声明出的异常类型的基类。"""
    def __init__(self, msg):
        super().__init__(_b.type(self).__name__, str(msg))


def err_name(e):
    return _b.type(e).__name__


# ---------------- defer 运行时（v3.7.8） ----------------
_defer_frames = []


def defer_enter():
    """进入一个函数/模块作用域的延迟栈。"""
    frame = []
    _defer_frames.append(frame)
    return frame


def defer(fn):
    """把清理闭包注册到当前作用域；退出时按 LIFO 执行。"""
    if not _defer_frames:
        raise RuntimeError("defer 不在函数或模块作用域内")
    _defer_frames[-1].append(fn)


def defer_exit(frame):
    """执行当前作用域注册的清理闭包，并保证帧一定弹出。"""
    try:
        while frame:
            fn = frame.pop()
            fn()
    finally:
        if _defer_frames:
            if _defer_frames[-1] is frame:
                _defer_frames.pop()
            else:
                try:
                    _defer_frames.remove(frame)
                except ValueError:
                    pass


def err_attr(e, attr):
    if hasattr(e, attr):
        return getattr(e, attr)
    return str(e)


def raise_from(e, cause):
    """raise Err("m", from old)：携带原始异常再抛出（转译产物用）。"""
    e.cause = cause
    raise e


# ---------------- 编译产物行号映射 ----------------
_tb_line_map = {}
_tb_gen_file = ""
_tb_src_name = ""
_tb_src_lines = []
_orig_excepthook = sys.excepthook


def install_tb_map(line_map, gen_file, src_name="<impor>", src_lines=None):
    """编译产物末尾调用：安装 {py行号: impor行号} 映射 + 源码行。

    之后未捕获异常输出 Impor 风格报错：文件:行 + 源码片段 + ^ 波浪线，
    不再打印 Python 内部堆栈（设 IMPOR_DEBUG=1 可查看完整调试栈）。
    src_lines：原始 .impor 源码按行拆分，用于渲染出错源码片段。
    """
    global _tb_line_map, _tb_gen_file, _tb_src_name, _tb_src_lines
    _tb_line_map = line_map
    _tb_gen_file = gen_file
    _tb_src_name = src_name
    _tb_src_lines = src_lines or []
    sys.excepthook = _impor_excepthook


def _impor_excepthook(etype, evalue, tb):
    if issubclass(etype, ExitScriptExc):
        # exit 语义：静默正常退出
        sys.exit(0)
    impor_lineno = None
    t = tb
    while t is not None:
        if t.tb_frame.f_code.co_filename == _tb_gen_file and t.tb_lineno in _tb_line_map:
            impor_lineno = _tb_line_map[t.tb_lineno]
        t = t.tb_next
    if isinstance(evalue, ImporException):
        name, msg = evalue.name, evalue.msg
    else:
        name, msg = _b.type(evalue).__name__, str(evalue)
    debug_flag = os.environ.get("IMPOR_DEBUG")
    if impor_lineno is not None:
        lines_out = [f"{_tb_src_name}: 第{impor_lineno}行 {name}: {msg}"]
        if 1 <= impor_lineno <= len(_tb_src_lines):
            src_line = _tb_src_lines[impor_lineno - 1]
            lines_out.append("  " + src_line)
            # 编译产物只有行号映射（无列号）：波浪线从行首标记整行出错
            lines_out.append("  " + "^" * _b.max(1, _b.min(len(src_line), 8)))
        if not debug_flag:
            lines_out.append("（设 IMPOR_DEBUG=1 可查看完整调试栈）")
        _b.print("\n".join(lines_out), file=sys.stderr)
        if debug_flag:
            _orig_excepthook(etype, evalue, tb)
        return
    # 找不到映射行：仍屏蔽 Python 栈，只给单行 Impor 风格报错
    if debug_flag:
        _orig_excepthook(etype, evalue, tb)
        return
    _b.print(f"{_tb_src_name}: {name}: {msg}（设 IMPOR_DEBUG=1 可查看完整调试栈）", file=sys.stderr)


# ---------------- 游戏对象 ----------------
class Vec2:
    def __init__(self, x=0, y=0):
        self.x = x
        self.y = y

    def length(self):
        return (self.x ** 2 + self.y ** 2) ** 0.5

    def dist(self, other):
        return ((self.x - other.x) ** 2 + (self.y - other.y) ** 2) ** 0.5

    def angle_to(self, other):
        return math.degrees(math.atan2(other.y - self.y, other.x - self.x))

    def __add__(self, o):
        return Vec2(self.x + o.x, self.y + o.y)

    def __sub__(self, o):
        return Vec2(self.x - o.x, self.y - o.y)

    def __mul__(self, k):
        return Vec2(self.x * k, self.y * k)

    __rmul__ = __mul__

    def __eq__(self, o):
        return isinstance(o, Vec2) and self.x == o.x and self.y == o.y

    def __str__(self):
        return f"({self.x}, {self.y})"


class Color:
    def __init__(self, r, g, b):
        self.r = _b.max(0, _b.min(255, int(r)))
        self.g = _b.max(0, _b.min(255, int(g)))
        self.b = _b.max(0, _b.min(255, int(b)))

    @property
    def hex(self):
        return "#%02X%02X%02X" % (self.r, self.g, self.b)

    def __eq__(self, o):
        return isinstance(o, Color) and (self.r, self.g, self.b) == (o.r, o.g, o.b)

    def __str__(self):
        return self.hex


def typename(v):
    if isinstance(v, Vec2):
        return "vec2"
    if isinstance(v, Color):
        return "color"
    if isinstance(v, _b.bool):
        return "bool"
    if isinstance(v, _b.int):
        return "int"
    if isinstance(v, _b.float):
        return "float"
    if isinstance(v, _b.str):
        return "str"
    if isinstance(v, _b.list):
        return "list"
    if isinstance(v, _b.dict):
        return "dict"
    if isinstance(v, ImporException):
        return "exception"
    return _b.type(v).__name__


# ---------------- 帧统计 ----------------
_frame_count = 0
_fps = 0.0
_fps_t0 = time.time()
_fps_count = 0


def tick_frame():
    global _frame_count, _fps, _fps_t0, _fps_count
    _frame_count += 1
    _fps_count += 1
    now = time.time()
    dt = now - _fps_t0
    if dt >= 0.5:
        _fps = _fps_count / dt
        _fps_t0 = now
        _fps_count = 0


def frame():
    return _frame_count


def fps():
    return _fps


# ---------------- 基础内建 ----------------
def range(start, end=None, step=1):
    if end is None:
        return _b.list(_b.range(int(start)))
    return _b.list(_b.range(int(start), int(end), int(step)))


def type(v):
    return typename(v)


def type_of(v):
    return typename(v)


def to_num(s):
    text = str(s).strip()
    if not text:
        return 0
    if "." in text or "e" in text.lower():
        return _b.float(text)
    return _b.int(text)


def to_str(v):
    return str(v)


_SMOKE_MODE = False


def inputstr(prompt=""):
    if _SMOKE_MODE:
        return "0\n"
    return input(prompt) + "\n"


def expect(actual, expected, label=""):
    """v4.2：表驱动断言；失败消息与解释器 / C 后端同格式。"""
    if actual != expected:
        where = label + "：" if label else ""
        raise AssertionError(f"{where}期望 {expected!r}，实际 {actual!r}")


def args():
    return _b.list(sys.argv[1:])


def exedir():
    """当前程序所在目录；编译产物用 sys.argv[0]，与 C 后端 exedir() 对齐。"""
    p = os.path.abspath(sys.argv[0]) if sys.argv and sys.argv[0] else ""
    return os.path.dirname(p) if p else os.getcwd()


def exit(code=0):  # noqa: A001 - Impor 语言内建名
    raise SystemExit(_b.int(code))


def cls():
    pass


# ---------------- 数学工具 ----------------
def div(a, b):
    """div(a, b)：整数除法，向下取整。

    v4.3.2：此前 `div` 只登记在 INTERPRETER_ONLY_BUILTINS 里，转译产物
    （impor compile → xxx.py）根本没有这个函数，`print(div(7, 2))` 直接
    NameError。div 是纯算术、不依赖解释器状态，改为三路同语义：
    与 builtins.builtin_div 和 C 运行时 rt_div 一致（向下取整、除零报错）。
    """
    try:
        ia, ib = int(a), int(b)
    except (TypeError, ValueError):
        raise ImporException("TypeError", "div 需要数值参数", 0)
    if ib == 0:
        raise ImporException("DivisionByZero", "div 除数为 0", 0)
    return ia // ib


def clamp(v, lo, hi):
    return _b.max(lo, _b.min(hi, float(v)))


def lerp(a, b, t):
    return float(a) + (float(b) - float(a)) * float(t)


def remap(v, in_min, in_max, out_min, out_max):
    v, in_min, in_max, out_min, out_max = (_b.float(x) for x in (v, in_min, in_max, out_min, out_max))
    if in_max == in_min:
        return out_min
    return (v - in_min) / (in_max - in_min) * (out_max - out_min) + out_min


def sign(v):
    v = _b.float(v)
    return -1 if v < 0 else (1 if v > 0 else 0)


def distance(x1, y1, x2, y2):
    return ((_b.float(x2) - _b.float(x1)) ** 2 + (_b.float(y2) - _b.float(y1)) ** 2) ** 0.5


def angle(x1, y1, x2, y2):
    return math.degrees(math.atan2(_b.float(y2) - _b.float(y1), _b.float(x2) - _b.float(x1)))


# ---------------- 随机 ----------------
def randi(lo, hi):
    return random.randint(int(lo), int(hi))


def randstr(n):
    pool = string.ascii_letters + string.digits
    return "".join(random.choice(pool) for _ in _b.range(int(n)))


def seed(n):
    random.seed(int(n))


# ---------------- 字符串 ----------------
def trim(s):
    return str(s).strip()


def upper(s):
    return str(s).upper()


def lower(s):
    return str(s).lower()


def strpad(s, w, ch):
    return str(s).rjust(int(w), str(ch)[:1])


def strcut(s, st, ed):
    return str(s)[int(st):int(ed)]


def strjoin(lst, sep):
    return str(sep).join(str(x) for x in lst)


def strfind(s, sub, start=0):
    return str(s).find(str(sub), int(start))


def strlines(s):
    return str(s).splitlines()


def filelines(path):
    with _b.open(str(path), "r", encoding="utf-8", errors="replace") as f:
        return f.read().splitlines()


def strreplace(s, old, new):
    return str(s).replace(str(old), str(new))


def hash(s):
    return hashlib.md5(str(s).encode("utf-8")).hexdigest()


# ---------------- 数组 ----------------
def arrappend(arr, val):
    arr.append(val)
    return arr


def arrpop(arr):
    return arr.pop() if _b.len(arr) else None


def arrfind(arr, val):
    return arr.index(val) if val in arr else -1


def arrfill(sz, v):
    return [v for _ in _b.range(int(sz))]


def arrdup(arr):
    return _b.list(arr)


def arrrev(arr):
    return _b.list(reversed(arr))


def shuffle(arr):
    random.shuffle(arr)
    return arr


def max_arr(arr):
    return _b.max(arr)


def min_arr(arr):
    return _b.min(arr)


def sum_arr(arr):
    return _b.sum(arr)


# ---------------- 5.2 新增 ----------------
def strsplit(s, sep=None, maxsplit=-1):
    if sep is None:
        return str(s).split(maxsplit=int(maxsplit))
    return str(s).split(str(sep), int(maxsplit))


def strcount(s, sub):
    return str(s).count(str(sub))


def strstart(s, prefix):
    return str(s).startswith(str(prefix))


def strend(s, suffix):
    return str(s).endswith(str(suffix))


def arrinsert(arr, idx, val):
    out = _b.list(arr)
    out.insert(int(idx), val)
    return out


def arrremove(arr, val):
    out = _b.list(arr)
    try:
        out.remove(val)
    except ValueError:
        raise ImporException("ValueError", "arrremove 找不到元素：%s" % str(val), 0)
    return out


def arrsort(arr, reverse=False):
    return _b.sorted(arr, reverse=bool(reverse))


def arrcount(arr, val):
    return arr.count(val)


def round(x, ndigits=None):  # noqa: A001 - Impor 内建名
    if ndigits is None:
        return _b.round(x)
    return _b.round(x, int(ndigits))


def floor(x):
    return math.floor(x)


def ceil(x):
    return math.ceil(x)


# ---- 数学 / getenv：原生 VM 一直有，解释器与转译运行时以前都没有 ----
# 三个后端同一批名字、同一批语义：数学一律返回 float，getenv 取不到给 nil。
def sqrt(x):
    return math.sqrt(x)


def sin(x):
    return math.sin(x)


def cos(x):
    return math.cos(x)


def tan(x):
    return math.tan(x)


def asin(x):
    return math.asin(x)


def acos(x):
    return math.acos(x)


def atan(x):
    return math.atan(x)


def atan2(y, x):
    return math.atan2(y, x)


def exp(x):
    return math.exp(x)


def log(x):
    return math.log(x)


def log2(x):
    return math.log2(x)


def log10(x):
    return math.log10(x)


def pow(x, y):  # noqa: A001 - Impor 内建名
    return math.pow(x, y)


def hypot(x, y):
    return math.hypot(x, y)


def getenv(name):
    v = os.environ.get(_b.str(name))
    return v if v is not None else None


# ---- 位运算：口径与原生 imp_int_* 一致（任意精度、负数走补码），非整数给 nil ----
def _int_or_none(v):
    if isinstance(v, _b.bool):
        return 1 if v else 0
    if isinstance(v, _b.int):
        return v
    if isinstance(v, _b.float):
        return _b.int(v)
    return None


def band(a=0, b=0):
    x, y = _int_or_none(a), _int_or_none(b)
    return None if x is None or y is None else x & y


def bor(a=0, b=0):
    x, y = _int_or_none(a), _int_or_none(b)
    return None if x is None or y is None else x | y


def bxor(a=0, b=0):
    x, y = _int_or_none(a), _int_or_none(b)
    return None if x is None or y is None else x ^ y


def bnot(a=0):
    x = _int_or_none(a)
    return None if x is None else ~x


def shl(a=0, b=0):
    x, y = _int_or_none(a), _int_or_none(b)
    if x is None or y is None:
        return None
    if y < 0:
        return x >> (-y)
    if y > 1 << 20:
        return None
    return x << y


def shr(a=0, b=0):
    x, y = _int_or_none(a), _int_or_none(b)
    if x is None or y is None:
        return None
    if y < 0:
        return x << (-y)
    return x >> y


def u32hex(v=0):
    x = _int_or_none(v)
    return "00000000" if x is None else "%08x" % (x & 0xFFFFFFFF)


def _dwidth_cp(cp):
    if cp == 0 or cp < 32:
        return 0
    if cp < 0x1100:
        return 1
    if cp <= 0x115F:
        return 2
    if 0x2E80 <= cp <= 0x303E:
        return 2
    if 0x3041 <= cp <= 0x33FF:
        return 2
    if 0x3400 <= cp <= 0x4DBF:
        return 2
    if 0x4E00 <= cp <= 0x9FFF:
        return 2
    if 0xA000 <= cp <= 0xA4CF:
        return 2
    if 0xAC00 <= cp <= 0xD7A3:
        return 2
    if 0xF900 <= cp <= 0xFAFF:
        return 2
    if 0xFE30 <= cp <= 0xFE6F:
        return 2
    if 0xFF00 <= cp <= 0xFF60:
        return 2
    if 0xFFE0 <= cp <= 0xFFE6:
        return 2
    if 0x1F300 <= cp <= 0x1F64F:
        return 2
    if 0x1F900 <= cp <= 0x1F9FF:
        return 2
    if 0x20000 <= cp <= 0x3FFFD:
        return 2
    if 0x0300 <= cp <= 0x036F:
        return 0
    if 0x200B <= cp <= 0x200F:
        return 0
    return 1


def dwidth(s):
    if not isinstance(s, _b.str):
        return 0
    return _b.sum(_dwidth_cp(_b.ord(ch)) for ch in s)


def dpad(s, want=0):
    if not isinstance(s, _b.str):
        s = ""
    try:
        want = _b.int(want)
    except Exception:
        want = 0
    fill = want - dwidth(s)
    return s + " " * fill if fill > 0 else s


# ---- 文件：字节口径，失败给 nil / false / -1，不抛 ----
def _read_bytes(path):
    try:
        with _b.open(_b.str(path), "rb") as f:
            return f.read()
    except Exception:
        return None


def read_file(path):
    raw = _read_bytes(path)
    return None if raw is None else raw.decode("utf-8", "surrogateescape")


def _write_bytes(path, data, mode):
    try:
        raw = data.encode("utf-8", "surrogateescape") if isinstance(data, _b.str) \
            else to_str(data).encode("utf-8", "surrogateescape")
        with _b.open(_b.str(path), mode) as f:
            f.write(raw)
        return True
    except Exception:
        return False


def write_file(path, content=""):
    return _write_bytes(path, content, "wb")


def append_file(path, content=""):
    return _write_bytes(path, content, "ab")


def file_exists(path):
    try:
        return os.path.isfile(_b.str(path))
    except Exception:
        return False


def file_size(path):
    try:
        return os.path.getsize(_b.str(path)) if os.path.isfile(_b.str(path)) else -1
    except Exception:
        return -1


def remove_file(path):
    try:
        os.remove(_b.str(path))
        return True
    except Exception:
        return False


# ---- 数值转换 ----
def float(x=0):  # noqa: A001 - Impor 内建名
    if isinstance(x, _b.str):
        m = re.match(r"\s*[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?", x)
        return _b.float(m.group(0)) if m else 0.0
    if isinstance(x, _b.bool):
        return 1.0 if x else 0.0
    try:
        return _b.float(x)
    except Exception:
        return 0.0


def _strict_number(v, who):
    if isinstance(v, _b.bool):
        raise ValueError("%s 不接受 bool；要 0/1 就写 int(x)" % who)
    if isinstance(v, (_b.int, _b.float)):
        return v
    if not isinstance(v, _b.str):
        raise ValueError("%s 只能吃数字或数字字符串" % who)
    text = v.strip(" \t\r\n")
    if not text:
        raise ValueError("%s 的入参是空字符串，里面没有数字" % who)
    m = re.match(r"[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?", text)
    if not m or m.group(0) != text:
        raise ValueError("%s 不是合法数字（不做部分解析）：%r" % (who, v))
    if "." in text or "e" in text or "E" in text:
        return _b.float(text)
    return _b.int(text)


def num(v):
    return _strict_number(v, "num")


def to_float(v):
    return _strict_number(v, "to_float")


# ---- 字节视图 ----
def strbyte(s, i=0):
    if not isinstance(s, _b.str):
        return 0
    try:
        i = _b.int(i)
    except Exception:
        return 0
    if i < 0 or i >= _b.len(s):
        return 0
    return s[i].encode("utf-8", "surrogateescape")[0]


def strbytes(s):
    if not isinstance(s, _b.str):
        return []
    return _b.list(s.encode("utf-8", "surrogateescape"))


# ---- 时间 ----
def now_us():
    return time.perf_counter_ns() // 1000


def now_ms():
    return time.perf_counter_ns() // 1000000


def now_s():
    return time.perf_counter_ns() / 1e9


def wall_s():
    return _b.float(_b.int(time.time()))


def sleep_ms(ms=0):
    try:
        ms = _b.int(ms)
    except Exception:
        return None
    if ms > 0:
        time.sleep(ms / 1000.0)
    return None


# ---- 浅拷贝 ----
def copy(a=None):  # noqa: A001 - Impor 内建名
    if isinstance(a, _b.list):
        return _b.list(a)
    if isinstance(a, _b.dict):
        return _b.dict(a)
    if isinstance(a, (_b.set, _b.frozenset)):
        return _b.set(a)
    return a


def any(arr):  # noqa: A001 - Impor 内建名
    return _b.any(arr)


def all(arr):  # noqa: A001 - Impor 内建名
    return _b.all(arr)


def map(fn, arr):  # noqa: A001 - Impor 内建名
    return [fn(x) for x in arr]


def filter(fn, arr):  # noqa: A001 - Impor 内建名
    return [x for x in arr if fn(x)]


def zip(*arrs):  # noqa: A001 - Impor 内建名
    return [_b.list(g) for g in _b.zip(*arrs)]


def enumerate(arr):  # noqa: A001 - Impor 内建名
    return [[i, x] for i, x in _b.enumerate(arr)]


# ---------------- 游戏工具 ----------------
def vec2(x=0, y=0):
    return Vec2(x, y)


def rgb(r, g, b):
    return Color(r, g, b)


# ---------------- 时间 ----------------
def now():
    return time.ctime()


def clock():
    return time.time()


def sleep(sec):
    time.sleep(_b.float(sec))


def wait(sec):
    time.sleep(_b.float(sec))


def pause():
    try:
        input("按回车继续...")
    except EOFError:
        pass


# ---------------- 子进程句柄（v5.15：spawn 不阻塞，wait/kill 显式接管） ----------------
_RT_PROCS = {}


def proc_spawn(cmd):
    p = subprocess.Popen(str(cmd), shell=True)
    _RT_PROCS[len(_RT_PROCS) + 1] = p
    return len(_RT_PROCS)


def proc_wait(handle):
    p = _RT_PROCS.get(int(handle))
    if p is None:
        return -1
    return p.wait()


def proc_kill(handle):
    p = _RT_PROCS.get(int(handle))
    if p is None:
        return -1
    try:
        if sys.platform == "win32":
            subprocess.run(
                ["taskkill", "/PID", str(p.pid), "/T", "/F"],
                capture_output=True, timeout=5,
            )
        p.kill()
        p.wait()
    except Exception:
        pass
    return 0


# ---------------- 监视与调试（编译后为空操作） ----------------
def watch(*vars):
    return True


def snapshot():
    return True


def breakpoint():
    return None


def import_path(p):
    _rt_search_paths.append(str(p))
    # 持久解释器已存在时同步搜索路径，保证后续 load_module 立即可见
    global _rt_interp
    if _rt_interp is not None and str(p) not in _rt_interp.module_search_paths:
        _rt_interp.module_search_paths.insert(0, str(p))
    return True


_rt_search_paths = [os.getcwd()]


# ---------------- 文件 API ----------------
def open(fn, mode="r"):
    return _b.open(fn, mode, encoding="utf-8")


def readln(fn):
    return _b.open(fn, "r", encoding="utf-8").readline()


def writeln(fn, txt):
    with _b.open(fn, "a", encoding="utf-8") as f:
        f.write(str(txt) + "\n")
    return True


def filemv(old, new):
    os.rename(old, new)
    return True


def filecat(f1, f2):
    with _b.open(f1, "r", encoding="utf-8") as a, _b.open(f2, "r", encoding="utf-8") as b:
        return a.read() + b.read()


def fileexists(path):
    """编译产物用：路径存在返回 true（与解释器内建同名同义）。"""
    return os.path.exists(path)


def filelist(path):
    """编译产物用：返回目录下文件名数组（排序，与解释器一致）。"""
    try:
        return sorted(os.listdir(path))
    except Exception as e:
        raise ImporException("IOError", str(e), 0)


def regex_match(text, pattern):
    """编译产物用：整串匹配返回 bool。"""
    try:
        return re.fullmatch(pattern, text) is not None
    except Exception as e:
        raise ImporException("ValueError", str(e), 0)


def dict_has(obj, key):
    """编译产物用：d.has(k) / d.contains(k)。"""
    try:
        return key in obj
    except Exception as e:
        raise ImporException("ValueError", str(e), 0)


def filemkdir(path):
    """编译产物用：创建目录，已存在则忽略。"""
    try:
        os.makedirs(path, exist_ok=True)
        return True
    except Exception as e:
        raise ImporException("IOError", str(e), 0)


def fileread(path):
    """编译产物用：UTF-8 读取整个文本文件。"""
    try:
        with _b.open(path, "r", encoding="utf-8") as f:
            return f.read()
    except Exception as e:
        raise ImporException("IOError", str(e), 0)


def filewrite(path, content):
    """编译产物用：UTF-8 覆盖写入文本文件。"""
    try:
        with _b.open(path, "w", encoding="utf-8") as f:
            f.write(str(content))
        return True
    except Exception as e:
        raise ImporException("IOError", str(e), 0)


def json_encode(value):
    """编译产物用：序列化为紧凑 JSON，中文不转义。"""
    try:
        return json.dumps(value, ensure_ascii=False, separators=(",", ":"))
    except Exception as e:
        raise ImporException("ValueError", str(e), 0)


def json_decode(text):
    """编译产物用：解析 JSON 字符串。"""
    try:
        return json.loads(text)
    except Exception as e:
        raise ImporException("ValueError", "JSON 解析失败：" + str(e), 0)


# ---------------- 模块加载 ----------------
_rt_interp = None


def _get_interp():
    global _rt_interp
    if _rt_interp is None:
        from .interpreter import Interpreter
        _rt_interp = Interpreter(log_cb=print)
        for p in reversed(_rt_search_paths):
            if p not in _rt_interp.module_search_paths:
                _rt_interp.module_search_paths.insert(0, p)
    return _rt_interp


def list(it=None):
    """Impor 语义的 list：`list(n)` 是 n 个 0 的数组，不是 Python 的 list(int)。

    编译产物里 `list(513)` 原先直接落到 Python 内建上，抛
    `TypeError: 'int' object is not iterable`（真实案例：imath 的正弦查表）。
    """
    if it is None:
        return []
    if isinstance(it, bool):
        return [_b.bool(it)]
    if isinstance(it, (int, float)):
        n = _b.int(it)
        if n < 0:
            raise ImporException("ValueError", "list(n) 的 n 不能为负", 0)
        return [0] * n
    return _b.list(it)


def attr_kw(obj, name):
    """取一个名字正好是 Python 关键字的成员（如 `istate.is(...)`）。

    Impor 允许用 `is` / `pass` / `class` 当函数名或成员名，Python 不允许，
    转译时这类名字统一加了 `_impor_kw_` 前缀。这里按"字典键 → 原名 → 转义名"
    的顺序找，编译态与解释态的模块、字典都能命中。
    """
    if isinstance(obj, dict):
        if name in obj:
            return obj[name]
        alias = "_impor_kw_" + name
        if alias in obj:
            return obj[alias]
    alias = "_impor_kw_" + name
    got = getattr(obj, name, None)
    if got is not None:
        return got
    return getattr(obj, alias, None)


def load_module(name):
    """import 用户模块：先找 .impor 用户模块/包，再回退宿主 Python 模块。

    编译产物经由本函数获得与解释器一致的模块语义（缓存 / 包 / export / 循环导入）。
    5.17 起支持 IMPOR_COMPILED=1：把被导入的 .impor 模块同样转译成 Python 执行，
    否则"编译过的脚本 + 被解释的库"只有主脚本那层提速，库里的热函数仍是解释执行。
    """
    interp = _get_interp()
    found = interp._find_user_module_path(name)
    if found:
        mod_path, is_pkg = found
        # 包（__pkg__.impor）目前仍走解释执行：包内相对导入与子模块索引由解释器维护
        if _compiled_enabled() and not is_pkg:
            return _load_compiled_module(name, mod_path, interp)
        return interp._load_module(name, 0, 0)
    try:
        return importlib.import_module(name)
    except ImportError:
        return interp._load_module(name, 0, 0)


# ---- 编译模块（IMPRO_COMPILED）----
_compiled_mods = {}


def _compiled_enabled():
    return os.environ.get("IMPOR_COMPILED", "").strip().lower() in ("1", "true", "yes", "on")


def _compiled_cache_path(path, stamp):
    """转译结果的磁盘缓存路径：`<项目>/.impor/compiled/<hash>_<mtime>_<size>.py`。

    转译一个模块要几十到一百多毫秒（igfx 约 134ms），每次启动重做等于白等；
    缓存键里带 mtime 和大小，源文件一改就换新文件，不会读到旧结果。
    """
    import hashlib
    key = hashlib.sha1(os.path.abspath(path).encode("utf-8")).hexdigest()[:12]
    cache_dir = os.path.join(os.path.abspath("."), ".impor", "compiled")
    fname = "%s_%d_%d.py" % (key, int(stamp[0]), int(stamp[1]))
    return cache_dir, key, os.path.join(cache_dir, fname)


def _compiled_source(name, path, stamp, src):
    """取转译后的 Python 源码：先看磁盘缓存，没有就转译并写盘。失败返回 None。"""
    cache_dir, key, cache_file = _compiled_cache_path(path, stamp)
    try:
        if os.path.isfile(cache_file):
            with _b.open(cache_file, "r", encoding="utf-8") as f:
                return f.read()
    except OSError:
        pass
    from .interpreter import strip_header, parse_source
    from .transpiler import transpile
    body = strip_header(src)
    ast = parse_source(body, filename=path)
    code = transpile(ast, source_name=path, src_lines=src.splitlines())
    try:
        os.makedirs(cache_dir, exist_ok=True)
        with _b.open(cache_file, "w", encoding="utf-8", newline="\n") as f:
            f.write(code)
        # 清掉同一模块的旧缓存（改过源码后旧文件不会再被命中）
        for old in os.listdir(cache_dir):
            if old.startswith(key + "_") and old != os.path.basename(cache_file):
                try:
                    os.remove(os.path.join(cache_dir, old))
                except OSError:
                    pass
    except OSError:
        pass
    return code


def _load_compiled_module(name, path, interp):
    """把 .impor 模块转译成 Python 并当作模块执行；按 (路径, mtime, 大小) 缓存。"""
    import types
    try:
        stamp = (os.path.getmtime(path), os.path.getsize(path))
    except OSError:
        return interp._load_module(name, 0, 0)
    hit = _compiled_mods.get(name)
    if hit is not None and hit[0] == stamp:
        return hit[1]
    # 注意：本模块有自己的 open（Impor 语义，不认 encoding），这里必须用宿主 builtins
    import builtins as _pb
    with _pb.open(path, "r", encoding="utf-8") as f:
        src = f.read()
    try:
        code = _compiled_source(name, path, stamp, src)
        # 语法错误也在这里就暴露：编译不出来就回退解释执行，不让整款游戏打不开
        compiled = _pb.compile(code, path, "exec")
    except Exception as exc:  # 转译不了就老路走解释器，绝不因为提速把功能弄丢
        note = "impor.runtime: 模块 %s 转译失败（%s），回退解释执行" % (name, exc)
        try:
            from .observability import note_swallowed
            note_swallowed(note)
        except Exception:
            pass
        return interp._load_module(name, 0, 0)
    mod = types.ModuleType(name)
    mod.__file__ = path
    _compiled_mods[name] = (stamp, mod)          # 先占位，防止循环导入无限递归
    try:
        exec(compiled, mod.__dict__)
    except BaseException:
        _compiled_mods.pop(name, None)
        raise
    return mod


def load_rel_module(level, name=""):
    """相对导入（编译产物用）：从调用者源文件目录推断所属包。"""
    import inspect
    frame = inspect.currentframe()
    try:
        caller = frame.f_back
        mod_file = caller.f_globals.get("__file__", "") if caller else ""
    finally:
        del frame
    if not mod_file:
        raise ImporException("ImportError", "无法推断相对导入的包上下文", 0)
    mod_dir = os.path.dirname(os.path.abspath(mod_file))
    # 向上收集含 __pkg__.impor 的包层级
    pkg_parts = []
    d = mod_dir
    while True:
        if os.path.isfile(os.path.join(d, "__pkg__.impor")):
            pkg_parts.insert(0, os.path.basename(d))
            parent = os.path.dirname(d)
            if parent == d:
                break
            d = parent
        else:
            break
    if not pkg_parts:
        raise ImporException("ImportError", "相对导入仅允许在包内使用", 0)
    if level - 1 >= len(pkg_parts):
        raise ImporException("ImportError", "相对导入超出包层级", 0)
    parts = pkg_parts[:len(pkg_parts) - (level - 1)]
    if name:
        parts.extend(name.split("."))
    return load_module(".".join(parts))


def star_import(mod, ns):
    """from 模块 import *（编译产物用）：把模块对外符号拷入命名空间。"""
    if isinstance(mod, dict):
        items = list(mod.items())
    elif hasattr(mod, "_store"):
        items = list(mod._store.items())
    else:
        items = [(k, getattr(mod, k)) for k in dir(mod) if not k.startswith("_")]
    for k, v in items:
        if k.startswith("__") and k.endswith("__"):
            continue
        ns[k] = v
    return mod


_runtime_ffi_allow_cache = None


def _runtime_ffi_allow():
    # 5.14.0：结果缓存。原来每次 ffi_call 都向上找 6 层目录 + 读一次 JSON，
    # 实测单次 ffi_call 因此要 1.7ms，服务端一秒钟只能处理个位数请求。
    global _runtime_ffi_allow_cache
    if _runtime_ffi_allow_cache is not None:
        return _runtime_ffi_allow_cache
    allow = set()
    env = os.environ.get("IMPOR_FFI_ALLOW", "")
    for item in re.split(r"[,;]", env):
        s = item.strip().lower()
        if s:
            allow.add(s)
    base = os.getcwd()
    for _ in range(6):
        cfg = os.path.join(base, ".impor", "ffi_allow.json")
        if os.path.isfile(cfg):
            try:
                with _b.open(cfg, encoding="utf-8") as f:
                    data = json.load(f)
                for item in (data.get("allow") or []):
                    allow.add(str(item).strip().lower())
            except Exception:
                pass
            break
        parent = os.path.dirname(base)
        if parent == base:
            break
        base = parent
    _runtime_ffi_allow_cache = allow
    return allow


_runtime_ffi_libs = {}

_PE_MACHINES = {
    0x014c: ("32 位", "i386"),
    0x8664: ("64 位", "x86-64"),
    0xaa64: ("64 位", "ARM64"),
    0x01c4: ("32 位", "ARM"),
}


_pe_machine_cache = {}


def _pe_machine(path):
    """读 Windows PE/COFF 的 Machine 字段；非 PE 或读失败返回 None。"""
    key = os.path.abspath(str(path))
    if key in _pe_machine_cache:
        return _pe_machine_cache[key]
    val = _pe_machine_uncached(key)
    _pe_machine_cache[key] = val
    return val


def _pe_machine_uncached(path):
    try:
        with _b.open(path, "rb") as f:
            if f.read(2) != b"MZ":
                return None
            f.seek(0x3c)
            e_lfanew = struct.unpack("<I", f.read(4))[0]
            f.seek(e_lfanew)
            if f.read(4) != b"PE\0\0":
                return None
            f.seek(e_lfanew + 4)
            machine = struct.unpack("<H", f.read(2))[0]
            return machine
    except Exception:
        return None


def _host_bits():
    return 8 * ctypes.sizeof(ctypes.c_void_p)


def _runtime_ffi_load(path):
    raw = str(path)
    target = os.path.abspath(raw)
    name = os.path.basename(target).lower()
    if name not in _runtime_ffi_allow():
        raise ImporException(
            "FFIAccessError",
            "原生库 %s 不在允许清单内；请在 .impor/ffi_allow.json 的 allow 数组登记，"
            "或设置 IMPOR_FFI_ALLOW 环境变量" % name, 0)
    if not os.path.isfile(target):
        raise ImporException("FFIError", "原生库不存在：%s" % target, 0)
    machine = _pe_machine(target)
    if machine is not None and machine in _PE_MACHINES:
        bits, arch = _PE_MACHINES[machine]
        if int(bits[:2]) != _host_bits():
            raise ImporException(
                "FFIArchError",
                "位宽不匹配：解释器为 %d 位，目标库为 %s(%s)。"
                "请用 impor build 产出的 32 位 exe，或用 --c-source 编 64 位库"
                % (_host_bits(), bits, arch), 0)
    if target in _runtime_ffi_libs:
        return _runtime_ffi_libs[target]
    try:
        lib = ctypes.WinDLL(target) if os.name == "nt" else ctypes.CDLL(target)
    except Exception as e:
        raise ImporException("FFIError", "加载原生库失败：%s" % e, 0)
    _runtime_ffi_libs[target] = lib
    return lib


def ord(s):
    """4.5 码点：返回首字符的 Unicode 码点（与 impor/std 和 C 运行时 rt_ord 同口径）。

    4.7.1 修：这两个名字在 4.5 就被登记进 RUNTIME_BUILTINS，但本模块没实现，
    导致 `from .runtime import ...`（ffi_call 会走这条）在导入期直接抛
    `ImportError: impor.runtime 缺少已登记内建: chr, ord`。
    """
    t = str(s)
    if len(t) == 0:
        raise ImporException("ValueError", "ord 的参数不能是空串", 0)
    import builtins as _b
    return _b.ord(t[0])


def chr(n):
    """4.5 码点：按 Unicode 码点生成单字符串（范围 0..0x10FFFF）。"""
    cp = int(n)
    if cp < 0 or cp > 0x10FFFF:
        raise ImporException("ValueError", "chr 的码点超出范围（0..1114111）", 0)
    import builtins as _b
    return _b.chr(cp)


# ---- FFI 内建：统一转发给解释器实现 ----
# 历史问题：本模块自己写了一份 ffi_open / ffi_call，与 impor.builtins 里的那份
# 语义并不一致（这里缺 "ptr"/"addr" 参数类型，缓冲区表也是另一张），编译产物
# 一碰到 igfx 这种用指针传缓冲区、用 ffi_write_i64 拼点表的库就直接崩。
# 5.17 起统一转发：两条路径共用同一张 FFI 库表和缓冲区表，token 可以互认。
def _ffi_host(name):
    return _get_interp().global_env.store[name]


def ffi_open(path):
    """编译产物（Python 后端）的 ffi_open：委托解释器实现，语义与解释执行完全一致。"""
    return _ffi_host("ffi_open")(path)


def ffi_call(lib, func, args=None, ret="int", argtypes=None, calling=None):
    """编译产物（Python 后端）的 ffi_call：委托解释器实现（支持 ptr / addr / cstr）。"""
    return _ffi_host("ffi_call")(lib, func, args, ret, argtypes, calling)


def ffi_alloc(size):
    """编译产物可用的 ffi_alloc：分配托管缓冲区，返回 token。"""
    return _ffi_host("ffi_alloc")(size)


def ffi_alloc_str(value):
    """编译产物可用的 ffi_alloc_str：分配 NUL 结尾的 UTF-8 缓冲区。"""
    return _ffi_host("ffi_alloc_str")(value)


def ffi_buffer_size(token):
    """编译产物可用的 ffi_buffer_size：返回缓冲区字节数。"""
    return _ffi_host("ffi_buffer_size")(token)


def ffi_buffers():
    """编译产物可用的 ffi_buffers：列出当前所有缓冲区 token 与大小。"""
    return _ffi_host("ffi_buffers")()


def ffi_read_i64(token, offset=0):
    """编译产物可用的 ffi_read_i64。"""
    return _ffi_host("ffi_read_i64")(token, offset)


def ffi_write_i64(token, value, offset=0):
    """编译产物可用的 ffi_write_i64。"""
    return _ffi_host("ffi_write_i64")(token, value, offset)


def ffi_read_f64(token, offset=0):
    """编译产物可用的 ffi_read_f64。"""
    return _ffi_host("ffi_read_f64")(token, offset)


def ffi_write_f64(token, value, offset=0):
    """编译产物可用的 ffi_write_f64。"""
    return _ffi_host("ffi_write_f64")(token, value, offset)


def ffi_read_str(token, offset=0):
    """编译产物可用的 ffi_read_str。"""
    return _ffi_host("ffi_read_str")(token, offset)


def ffi_read_str_at(addr):
    """编译产物可用的 ffi_read_str_at：读原生侧返回的 char*。"""
    return _ffi_host("ffi_read_str_at")(addr)


def ffi_write_str(token, value, offset=0):
    """编译产物可用的 ffi_write_str。"""
    return _ffi_host("ffi_write_str")(token, value, offset)


# v3.6.16：运行时内建自检。任何新内建只登记在 builtin_manifest 却没在本模块
# 实现，导入 impor.runtime 时就直接失败，不会拖到 PyInstaller 产物双击才暴露。
_runtime_missing = check_runtime_namespace(globals())
if _runtime_missing:
    raise ImportError(
        "impor.runtime 缺少已登记内建: " + ", ".join(_runtime_missing)
    )
