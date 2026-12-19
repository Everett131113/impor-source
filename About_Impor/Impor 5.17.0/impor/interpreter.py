# -*- coding: utf-8 -*-
"""
Impor (I++) 解释器。

作用域走 Python 那套，从 v2 起没变：顶层赋值写全局，函数里的赋值默认写局部。
要改外层函数的局部变量写 nonlocal set，要直接写全局写 global set；
x += v 就地更新最近的那个绑定。

异常：语言层的错误统一抛 ImporException。内建函数冒出来的 Python 异常，
进 try 或到顶层的时候再包成 ImporException。exception 声明自己的异常类型，
raise 抛出，catch Type e 或 catch e 接住。
"""

import os
import sys
import threading
import time

from .ast_nodes import (
    Num, Str, FStr, Bool, Null, Var, Pipe, ExprStmt, AttrGet, AttrSet, BinOp, UnaryOp, TernaryExpr,
    Assign, CompoundAssign, Print, If, While, For, Def, Return, Call,
    NewInstance, SuperCall, Break, Continue, ExitScript, ClsOut,
    ListLit, DictLit, IndexGet, IndexSet, Slice, ImportNode, FromImportNode,
    ExportNode, Block, Defer, TryCatch,
    ClassDef, ExceptionDef, Raise, AssertNode, MatchNode, BindingPattern, AdtPattern, Lambda,
    Await, TypeTest, WithNode, YieldNode,
)
from .lexer import tokenize
from .parser import Parser
from .memory import MemoryManager


# ---------------- 控制流异常 ----------------
class BreakExc(Exception):
    pass


class ContinueExc(Exception):
    pass


class ExitScriptExc(BaseException):
    pass


class ReturnExc(Exception):
    def __init__(self, value):
        super().__init__()
        self.value = value


# ---------------- 运行时对象 ----------------
class Closure:
    __slots__ = ("params", "body", "outer_env", "bound_self", "bound_cls",
                 "is_method", "is_async", "interp", "name", "tail_expr", "head_len",
                 "is_generator", "defaults")

    # 解释器本身不是重入的：cur_env、call_stack 都挂在实例上。
    # 所以 thread_spawn 给每个线程备一份执行副本，放在这个线程局部槽里，
    # Closure 调用时优先用副本，两个线程才不会互相踩 cur_env。
    _thread_interp = threading.local()
    def __init__(self, params, body, outer_env, interp=None, name=None, defaults=None):
        self.params = params
        self.body = body
        self.outer_env = outer_env
        self.defaults = list(defaults or [])
        self.bound_self = None
        self.bound_cls = None
        self.is_method = False
        self.is_async = False
        self.is_generator = False
        self.interp = interp
        self.name = name
        # 末尾是不是隐式返回，建的时候算好；每次调用再判一遍太浪费
        self.tail_expr = bool(body and isinstance(body[-1], (Call, ExprStmt)))
        self.head_len = len(body) - 1 if self.tail_expr else len(body)

    def arity_span(self):
        """(最少实参, 最多实参)。只有尾部连着带默认值的形参可以缺，中间不能跳。

        原生那边同一套判法（VM 的 cf->arity / cf->ndefs）；两边都按这个区间放行，
        少给不补 nil、多给不吞，越界就是 E1099。
        """
        total = len(self.params)
        ds = self.defaults
        if len(ds) != total:            # 方法可能多塞一个 self 占位，也可能根本没有
            ds = (ds + [None] * total)[:total] if len(ds) < total else ds[-total:]
        nd = 0
        while nd < total and ds[total - 1 - nd] is not None:
            nd += 1
        return total - nd, total

    def __call__(self, *args):
        """让 Closure 可直接调用（编译产物从模块取函数后调用）。"""
        need, total = self.arity_span()
        if not (need <= len(args) <= total):
            raise ImporException("CallError",
                                 f"函数需要 {total} 个参数，给了 {len(args)} 个", 0)
        interp = getattr(Closure._thread_interp, "inst", None) or self.interp
        if interp is None:
            from .runtime import _get_interp
            interp = _get_interp()
        return interp._call_closure(self, list(args), None)


class Task:
    """单线程协程任务：保存闭包和参数，await / run_tasks 时按顺序执行。"""
    __slots__ = ("closure", "args", "kwargs", "done", "result", "error")
    def __init__(self, closure, args=None, kwargs=None):
        self.closure = closure
        self.args = list(args or [])
        self.kwargs = dict(kwargs or {})
        self.done = False
        self.result = None
        self.error = None

    def run(self):
        if self.done:
            if self.error is not None:
                raise self.error
            return self.result
        self.done = True
        try:
            interp = self.closure.interp
            if interp is None:
                from .runtime import _get_interp
                interp = _get_interp()
            self.result = interp._call_closure(self.closure, self.args, None, self.kwargs)
        except Exception as exc:
            self.error = exc
            raise
        return self.result

    def __repr__(self):
        return "<Task %s%s>" % (getattr(self.closure, "name", ""), " done" if self.done else "")


class ImporGenerator:
    """yield 的产物：一个能 for 遍历的取值序列。

    Impor 是树遍历解释器。要真做出惰性流，就得把"跑到一半"的调用栈冻起来再解冻，
    这里没这么干，选了即时收集：函数体跑完，把每个 yield 的值按顺序收下来。
    所以它能 for、能 list() 展开，但不是惰性流，也不能 send。
    """

    MAX_ITEMS = 100000

    def __init__(self, values, name="<generator>"):
        self.values = list(values)
        self.name = name
        self._i = 0

    def __iter__(self):
        return iter(self.values)

    def next(self):
        if self._i >= len(self.values):
            raise StopIteration
        v = self.values[self._i]
        self._i += 1
        return v

    def __len__(self):
        return len(self.values)

    def __str__(self):
        return "<取值序列 %s：%d 项>" % (self.name, len(self.values))


class ImporException(Exception):
    def __init__(self, name, msg, lineno=0, cause=None, col=0):
        self.name = name
        self.msg = msg
        self.lineno = lineno
        self.col = col          # v2.10：列号（1 起，0=未知）
        self.cause = cause      # raise ... from 携带的原始异常
        self.stack = None       # 抛出时快照的调用栈帧（Frame 列表，main→抛出点）
        super().__init__(f"{name}: {msg}")


class ImporRuntimeError(ImporException):
    """v2.10 运行时错误：解释器把 Python 底层异常包装成此类后向外抛出。

    携带脚本源码位置（lineno/col/filename），隐藏 Python 内部堆栈；
    继承 ImporException，旧的 except ImporException / except Exception 捕获保持兼容。
    cause：被包装的 Python 原始异常（仅 IMPOR_DEBUG=1 时展示）。
    """

    def __init__(self, name, msg, lineno=0, col=0, filename=None, cause=None):
        super().__init__(name, msg, lineno, cause, col)
        self.filename = filename

    def __str__(self):
        pos = f"第{self.lineno}行" + (f" 列{self.col}" if self.col else "")
        return f"{pos}: {self.name}: {self.msg}"


class Frame:
    """调用栈帧：函数名 + 局部环境 + 当前行号。"""
    __slots__ = ("name", "env", "lineno", "is_method")
    def __init__(self, name, env, lineno, is_method=False):
        self.name = name
        self.env = env
        self.lineno = lineno
        self.is_method = is_method

    def __str__(self):
        return f"{self.name} (第{self.lineno}行)"


class UserExceptionType:
    def __init__(self, name):
        self.name = name

    def __str__(self):
        return f"<异常类型 {self.name}>"


class ImporClass:
    def __init__(self, name, base, methods, class_fields, private=None, protected=None):
        self.name = name
        self.base = base
        self.methods = methods
        self.class_fields = class_fields
        # 显式标了 private/protected 的成员名；public 不进这两张表
        self.private_names = set(private or ())
        self.protected_names = set(protected or ())

    def __str__(self):
        return f"<类 {self.name}>"


class ImporInstance:
    def __init__(self, cls_obj):
        self.cls = cls_obj
        self.instance_fields = {}

    def __str__(self):
        return f"<{self.cls.name} 实例>"


class SuperProxy:
    """super() 返回的代理：方法查找沿父类链。"""
    def __init__(self, instance, base_cls):
        self.instance = instance
        self.base_cls = base_cls


class Module:
    """Impor 用户模块 / 目录包命名空间对象。

    元信息：__name__（逻辑名）、__file__（源文件路径）、__is_package__（是否目录包）。
    普通符号读写走内部 _store；元信息不可被模块代码覆盖。
    """

    def __init__(self, store=None, name="", file_path="", is_package=False, state="loaded"):
        object.__setattr__(self, "_store", dict(store) if store else {})
        object.__setattr__(self, "__name__", name)
        object.__setattr__(self, "__file__", file_path)
        object.__setattr__(self, "__is_package__", is_package)
        object.__setattr__(self, "_state", state)
        object.__setattr__(self, "_private", set())
        object.__setattr__(self, "_protected", set())

    def __getattr__(self, name):
        try:
            return self._store[name]
        except KeyError:
            raise AttributeError(name)

    def __setattr__(self, name, value):
        if name.startswith("_") and name in ("_store", "_state", "_private", "_protected"):
            object.__setattr__(self, name, value)
        elif name in ("__name__", "__file__", "__is_package__"):
            object.__setattr__(self, name, value)
        else:
            self._store[name] = value

    def __contains__(self, name):
        return name in self._store

    def __iter__(self):
        # 模块当字典用：原生模块就是 dict，for k in mod 走的是键。
        # std 里 has_key(d, k) 就是 for 循环扫键，缺这个 d 不可迭代。
        return iter(self._store)

    def __len__(self):
        return len(self._store)

    def __str__(self):
        kind = "包" if self.__is_package__ else "模块"
        return f"<Impor {kind} {self.__name__}>"

    __repr__ = __str__


class Vec2:
    """2D 向量。"""
    def __init__(self, x=0, y=0):
        self.x = x
        self.y = y

    def length(self):
        return (self.x ** 2 + self.y ** 2) ** 0.5

    def dist(self, other):
        return ((self.x - other.x) ** 2 + (self.y - other.y) ** 2) ** 0.5

    def angle_to(self, other):
        import math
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
    """RGB 颜色。"""
    def __init__(self, r, g, b):
        self.r = max(0, min(255, int(r)))
        self.g = max(0, min(255, int(g)))
        self.b = max(0, min(255, int(b)))

    @property
    def hex(self):
        return "#%02X%02X%02X" % (self.r, self.g, self.b)

    def __eq__(self, o):
        return isinstance(o, Color) and (self.r, self.g, self.b) == (o.r, o.g, o.b)

    def __str__(self):
        return self.hex


class Env:
    def __init__(self, outer=None, store=None):
        self.store = store if store is not None else {}
        self.outer = outer
        self.consts = set()  # v2.17：只读常量名（本层作用域）

    def get(self, name):
        cur = self
        while cur is not None:
            if name in cur.store:
                return cur.store[name]
            cur = cur.outer
        raise ImporException("NameError", f"变量 {name} 未定义")

    def is_const(self, name):
        """沿作用域链查最近绑定是否为 const（最近绑定决定可见性）。"""
        cur = self
        while cur is not None:
            if name in cur.store:
                return name in cur.consts
            cur = cur.outer
        return False

    def check_mutable(self, name, lineno=0, col=0):
        """赋值/复合赋值前检查 const；const 不可修改。"""
        if self.is_const(name):
            raise ImporException("ConstError", f"常量 {name} 不可修改（const 只读）",
                                 lineno, col=col)

    def set_local(self, name, value):
        self.store[name] = value

    def set_global(self, name, value):
        cur = self
        while cur.outer is not None:
            cur = cur.outer
        cur.store[name] = value

    def set_nonlocal(self, name, value):
        cur = self.outer
        while cur is not None:
            if cur.outer is None:
                break  # 到达全局环境
            if name in cur.store:
                cur.store[name] = value
                return
            cur = cur.outer
        raise ImporException("ScopeError", f"nonlocal：找不到外层局部变量 '{name}'")

    def update_nearest(self, name, value, lineno=0, col=0):
        """更新已存在的绑定；找不到就报 NameError，绝不静默创建变量。"""
        cur = self
        while cur is not None:
            if name in cur.store:
                cur.store[name] = value
                return
            cur = cur.outer
        raise ImporException(
            "NameError",
            f"变量 {name} 未声明；首次赋值请写 `var {name} = ...`",
            lineno, col=col)

    def has(self, name):
        cur = self
        while cur is not None:
            if name in cur.store:
                return True
            cur = cur.outer
        return False


# ---------------- 类型名 ----------------
# 调试只停在语句级节点；纯子表达式不触发断点/单步（Call 也排除：
# 赋值/调用行由 Assign/Print 等语句节点承载，裸 f() 语句可用 breakpoint()）
_EXPR_NODES = frozenset((Num, Str, Bool, Var, AttrGet, BinOp, UnaryOp,
                         TernaryExpr, ListLit, DictLit, IndexGet, Slice,
                         NewInstance, SuperCall, BindingPattern, Call))


def typename(v):
    if isinstance(v, ImporInstance):
        return v.cls.name
    if isinstance(v, ImporClass):
        return "class"
    if isinstance(v, Module):
        # 原生 import 回来的模块就是一张 dict（imp_vm.c 的 BI_IMPORT 直接
        # new_module_dict() 返回普通字典），type 给 "dict"、len 给键数、
        # json.keys() 能调。解释器这边是 Module 对象，对外口径跟着那张字典走。
        return "dict"
    if isinstance(v, Closure):
        return "func"
    if isinstance(v, Vec2):
        return "vec2"
    if isinstance(v, Color):
        return "color"
    if isinstance(v, bool):
        return "bool"
    if isinstance(v, int):
        return "int"
    if isinstance(v, float):
        return "float"
    if isinstance(v, str):
        return "str"
    if isinstance(v, list):
        return "list"
    if isinstance(v, dict):
        return "dict"
    if isinstance(v, UserExceptionType):
        return "exception"
    return type(v).__name__


def wrap_py_error(e, lineno=0, col=0, filename=None):
    """把 Python 底层异常包装为 ImporRuntimeError（隐藏内部堆栈）。

    ImporException 家族原样返回；其余 Python 异常（ZeroDivisionError/TypeError
    等）统一包装为 ImporRuntimeError，携带脚本源码位置与原始 cause。
    """
    if isinstance(e, ImporException):
        return e
    if isinstance(e, RecursionError):
        return ImporRuntimeError(
            "RecursionDeep",
            "递归过深：超出解释器栈上限（默认约 3200 层，可用 --max-depth 调整）。"
            "请改用循环/迭代实现，或减少递归深度", lineno, col, filename, cause=e)
    return ImporRuntimeError(type(e).__name__, str(e), lineno, col, filename, cause=e)


# C 后端（c_runtime.c 里的 rt_ck_add/sub/mul、rt_neg）按 int64 上下界判；
# 解释器在 --int64 模式下用同一组常量和同一句文案，两个后端的输出能逐字比对。
I64_MIN = -9223372036854775808
I64_MAX = 9223372036854775807
I64_MSG = "整数溢出：超出 64 位有符号整数范围"


# ---------------- 解释器 ----------------
class Interpreter:
    def __init__(self, log_cb=None, clear_cb=None, snapshot_cb=None,
                 sandbox_mode=False, gui_root=None, debug_mode=False,
                 debug_pause_callback=None, argv=None, filename=None,
                 fast_mode=False, int64_mode=False, max_depth=None):
        self.fast_mode = bool(fast_mode)
        self._fast_disabled = False
        # 后端对齐模式。False 走 Python 任意精度，默认；True 跟 C 后端一样按 int64 算，
        # 加减乘和字面量越界都报 OverflowError[E1012]。
        # 用 `impor run --int64` 打开，交付前能把"两个后端答案不一样"变成一条看得见的错。
        self.int64_mode = bool(int64_mode)
        _depth_override = max_depth is not None
        if max_depth is None:
            raw = os.environ.get("IMPOR_MAX_DEPTH", "").strip()
            _depth_override = raw.isdigit()
            max_depth = int(raw) if _depth_override else 3200
        self.max_depth = int(max_depth)
        # 这两项都要精确控制语义，而 `_run_fast` 是把 AST 转成 Python 源码执行，
        # 绕过了 visit_* 里的溢出与深度闸门，因此打开任一开关时关掉转译后端的快路径。
        if self.int64_mode or _depth_override:
            self.fast_mode = False
        # 稳定性内核，默认关着（行为和 4.0.0 一样）；打开后五道闸门才生效。
        self.stab = None
        self.global_env = Env()
        self.cur_env = self.global_env
        self.log_cb = log_cb
        self.clear_cb = clear_cb
        self.snapshot_cb = snapshot_cb
        self.sandbox_mode = sandbox_mode
        self.smoke_mode = False  # --smoke：input 自动返回，避免冒烟挂起
        self.gui_root = gui_root
        self.debug_mode = debug_mode
        self.debug_pause_callback = debug_pause_callback
        self.argv = list(argv) if argv is not None else []
        self.filename = filename    # 当前执行的脚本名，运行时错误靠它定位
        self.assert_count = 0       # 已执行的 assert 条数，impor test 拿来统计
        # 运行时行覆盖默认关着，省得常驻开销；要统计就 run_code(coverage=True)
        self.coverage_enabled = False
        self.coverage = {}
        self.coverage_hits = 0
        # defer 帧栈：函数或模块进来时压一个列表，出去按 LIFO 跑
        self._defer_frames = []

        # 树遍历和快速后端用同一个层数（默认 3200，可由 --max-depth 或 IMPOR_MAX_DEPTH 改），
        # 免得脚本里有没有 class 就悄悄换了递归上限。
        # 每层 Impor 调用大概吃 6~7 个 Python 帧，所以 Python 那边的上限按深度放宽。
        _REC_LIMIT = max(200000, self.max_depth * 70)
        if sys.getrecursionlimit() < _REC_LIMIT:
            sys.setrecursionlimit(_REC_LIMIT)
        self._call_depth = 0

        self.module_search_paths = [os_getcwd()]
        # 模块系统（v2.1）：完整缓存 + 安全循环导入 + 包支持
        self.module_cache = {}       # 逻辑名 -> Module（state: loading/loaded/failed）
        self._loading_stack = []     # 正在加载的模块逻辑名栈（reload 保护 / 死循环诊断）
        self._cur_package = None     # 当前正在执行模块的所属包逻辑名（None=主程序）
        self._export_stack = []      # 模块执行期间的 export 名字收集栈
        self.watch_list = set()

        # 自动内存管理：到阈值就回收，顺带清缓存、记统计
        self.memory = MemoryManager()
        self.memory.add_cleaner(self._memory_cleanup)

        # 帧统计（供 frame()/fps()）
        self._frame_count = 0
        self._fps = 0.0
        self._fps_t0 = time.time()
        self._fps_count = 0
        # 帧采样每 1024 轮才做一次；只有真出现过 const，才去查可变性
        self._tick_sample = 0
        self._any_const = False

        # super() 上下文
        self._cur_self = None
        self._cur_cls = None

        # 调试系统（v2.1）：调用栈 / 断点 / 单步
        self.call_stack = [Frame("<main>", self.global_env, 0)]  # 栈底固定 main 帧
        self.breakpoints = set()      # 行号集合（调试时设置，body 行号）
        self.breakpoint_conditions = {}  # v2.5 条件断点：行号 -> 条件表达式字符串
        self.breakpoint_min_hits = {}    # 命中次数达到阈值才暂停
        self.breakpoint_hit_conditions = {}  # v3.7.4 DAP hitCondition：行号 -> ">=3" / "%5" / "5"
        self._bp_counts = {}
        self.step_mode = None         # None / "into" / "over" / "out"
        self._dbg_step_target = 0     # over/out 的目标调用深度
        self._dbg_last_stop = -1      # 单步已暂停过的行（抑制同行子表达式重复暂停）
        self.exception_pause_callback = None  # v3.7.4 DAP 异常断点
        self.exception_break_mode = None      # None / "uncaught" / "all"

        self._init_builtins()
        self._visit_map = {
            Num: self.visit_Num, Str: self.visit_Str, FStr: self.visit_FStr, Bool: self.visit_Bool,
            Null: self.visit_Null,
            Var: self.visit_Var, AttrGet: self.visit_AttrGet, AttrSet: self.visit_AttrSet,
            BinOp: self.visit_BinOp, Pipe: self.visit_Pipe, UnaryOp: self.visit_UnaryOp,
            TernaryExpr: self.visit_TernaryExpr, Assign: self.visit_Assign,
            CompoundAssign: self.visit_CompoundAssign, Print: self.visit_Print,
            ExprStmt: self.visit_ExprStmt,
            If: self.visit_If, While: self.visit_While, For: self.visit_For,
            Def: self.visit_Def, Return: self.visit_Return, Call: self.visit_Call,
            NewInstance: self.visit_NewInstance, SuperCall: self.visit_SuperCall,
            Break: self.visit_Break, Continue: self.visit_Continue,
            ExitScript: self.visit_ExitScript, ClsOut: self.visit_ClsOut,
            ListLit: self.visit_ListLit, DictLit: self.visit_DictLit,
            IndexGet: self.visit_IndexGet, IndexSet: self.visit_IndexSet,
            Slice: self.visit_Slice,
            ImportNode: self.visit_ImportNode, Block: self.visit_Block,
            Defer: self.visit_Defer,
            FromImportNode: self.visit_FromImportNode,
            ExportNode: self.visit_ExportNode,
            TryCatch: self.visit_TryCatch, ClassDef: self.visit_ClassDef,
            ExceptionDef: self.visit_ExceptionDef, Raise: self.visit_Raise,
            AssertNode: self.visit_AssertNode,
            MatchNode: self.visit_MatchNode, BindingPattern: self.visit_BindingPattern,
            AdtPattern: self.visit_AdtPattern,
            Lambda: self.visit_Lambda, Await: self.visit_Await,
            TypeTest: self.visit_TypeTest,
            WithNode: self.visit_With,
            YieldNode: self.visit_Yield,
        }

    # ---------- 运行入口 ----------
    def enable_stability(self, limits=None):
        """4.1：打开稳定性内核（额度/计量/围栏）。返回 Governor，便于读统计。"""
        from .stability import enable as _enable
        gov = _enable(self, limits)
        return gov

    def run(self, node):
        # 每次顶层执行都把额度清零，REPL 和编辑器复用解释器时不会被上一条命令拖累。
        if self.stab is not None:
            self.stab.begin()
        # 模块级的 defer 帧；退出时按 LIFO 跑，正常退出、抛异常、exit 都算。
        frame = []
        self._defer_frames.append(frame)
        try:
            if (self.fast_mode and not self._fast_disabled and not self.debug_mode
                    and not self.coverage_enabled and self.snapshot_cb is None
                    and self.stab is None
                    and self._fast_eligible(node)):
                try:
                    self._run_fast(node)
                    return
                except Exception:
                    # 转译后端只负责“能用就快”的路径；转译/编译阶段失败时回退树遍历。
                    # 一旦开始执行则不回退，避免重复打印或重复副作用。
                    self._fast_disabled = True
            try:
                self._exec_stmt(node)
            except (BreakExc, ContinueExc, ExitScriptExc, ReturnExc):
                pass
            except ImporException as e:
                if e.stack is None:
                    e.stack = list(self.call_stack)
                raise
            except Exception as e:
                wrapped = wrap_py_error(e, col=getattr(e, "col", 0), filename=self.filename)
                if wrapped.stack is None:
                    wrapped.stack = list(self.call_stack)
                raise wrapped
        finally:
            try:
                self._run_defer_frame(frame)
            finally:
                self._defer_frames.pop()

    # ---------- 快速执行后端（树遍历之外的可选路径） ----------
    _FAST_OK_NODES = frozenset({
        "Program", "Block", "Def", "Return", "If", "While", "For", "Break",
        "Continue", "Assign", "CompoundAssign", "Print", "ExprStmt",
        "Num", "Str", "Bool", "Null", "Var", "BinOp", "UnaryOp", "TernaryExpr",
        "Call", "ListLit", "DictLit", "IndexGet", "IndexSet", "Slice",
        "FStr", "Lambda",
    })

    def _fast_eligible(self, node):
        """只让语义与 Python 转译后端一致的简单脚本走快速路径。"""
        stack = [node]
        seen = 0
        while stack:
            cur = stack.pop()
            seen += 1
            if seen > 20000:
                return False
            if isinstance(cur, (list, tuple)):
                stack.extend(cur)
                continue
            t = type(cur)
            if t.__name__ == "Assign" and getattr(cur, "scope", "") == "const":
                # const / readonly / static 的只读语义由树遍历解释器兑现；
                # 转译快速路径不认识 const，必须回退，否则 x = 6 会静默改写常量。
                return False
            if t.__name__ in ("Assign", "CompoundAssign") and getattr(cur, "scope", "") in (
                    "update", "global", "nonlocal"):
                # 更新/跨作用域赋值必须走树遍历：Python 直译会把“未声明变量”
                # 静默创建成局部变量，破坏 v3.13 的严格声明语义。
                return False
            if t.__name__ not in self._FAST_OK_NODES:
                if t.__name__ in ("ImportNode", "FromImportNode", "ExportNode",
                                  "ClassDef", "ExceptionDef", "TryCatch", "Raise",
                                  "AssertNode", "MatchNode", "Await", "NewInstance",
                                  "AttrGet", "AttrSet", "Pipe", "TypeTest"):
                    return False
                continue
            for k, v in getattr(cur, "__dict__", {}).items():
                if isinstance(v, (list, tuple)) or hasattr(v, "__dict__"):
                    stack.append(v)
        return True

    def _run_fast(self, node):
        """把 AST 转成 Python 代码并执行（v3.7.0 性能后端）。"""
        from .transpiler import transpile
        code = transpile(node, skip_tick=True)
        ns = {"__name__": "__main__", "__file__": self.filename or "<impor>"}
        # 快速后端直接借 Python 的递归，就得和树遍历的 3200 层闸门对齐。
        # 不对齐的话，纯递归脚本在快速后端能跑过 3300 层，加一个 class 退回树遍历却报 3200。
        old_limit = sys.getrecursionlimit()
        from . import runtime as _runtime
        old_smoke = _runtime._SMOKE_MODE
        _runtime._SMOKE_MODE = self.smoke_mode
        try:
            if old_limit > 3250:
                sys.setrecursionlimit(3250)
            exec(compile(code, self.filename or "<impor>", "exec"), ns)
        finally:
            _runtime._SMOKE_MODE = old_smoke
            if sys.getrecursionlimit() != old_limit:
                sys.setrecursionlimit(old_limit)
        # 让调用方仍能从 global_env 读到脚本顶层变量（REPL/工具链兼容）
        for k, v in ns.items():
            if not k.startswith("__"):
                self.global_env.store[k] = v

    def _dbg_depth(self):
        return len(self.call_stack) - 1  # 0 = 主程序

    def eval_expr_text(self, text):
        """v2.5 调试用：解析并求值一段表达式（基于当前环境），供条件断点 / 监视表达式。"""
        from .parser import Parser
        from .lexer import tokenize
        node = Parser(tokenize(text)).expr()
        return self.visit(node)

    def _hit_matches(self, count, spec):
        """DAP hitCondition：5 / %5 / >=5 / >5 / <=5 / <5 / ==5 / !=5。"""
        spec = (spec or "").strip()
        if not spec:
            return True
        try:
            if spec.startswith("%"):
                n = int(spec[1:].strip())
                return n > 0 and count % n == 0
            for op in (">=", "<=", "==", "!=", ">", "<"):
                if spec.startswith(op):
                    n = int(spec[len(op):].strip())
                    return {">=": count >= n, "<=": count <= n, "==": count == n,
                            "!=": count != n, ">": count > n, "<": count < n}[op]
            n = int(spec)
            return n > 0 and count % n == 0
        except Exception:
            return True

    def _dbg_check(self, node):
        """调试检查：断点命中或单步暂停（仅语句执行点调用，子表达式不触发）。"""
        ln = getattr(node, "lineno", 0)
        if ln <= 0:
            return
        depth = self._dbg_depth()
        hit = False
        if ln in self.breakpoints:
            self._bp_counts[ln] = self._bp_counts.get(ln, 0) + 1
            if not self._hit_matches(self._bp_counts[ln], self.breakpoint_hit_conditions.get(ln)):
                return
            minimum = self.breakpoint_min_hits.get(ln, 0)
            if minimum and self._bp_counts[ln] < minimum:
                return
            cond = self.breakpoint_conditions.get(ln)
            if cond is not None:
                try:
                    if not self.eval_expr_text(cond):
                        return
                except Exception:
                    return  # 条件求值失败/异常 → 本次不命中
            hit = True
        elif self.step_mode == "into":
            if ln != self._dbg_last_stop:
                hit = True
                self.step_mode = None
        elif self.step_mode == "over":
            if depth <= self._dbg_step_target and ln != self._dbg_last_stop:
                hit = True
                self.step_mode = None
        elif self.step_mode == "out":
            if depth <= self._dbg_step_target and ln != self._dbg_last_stop:
                hit = True
                self.step_mode = None
        if not hit:
            return
        self._dbg_last_stop = ln
        # 更新当前帧行号后暂停
        if self.call_stack:
            self.call_stack[-1].lineno = ln
        if self.debug_pause_callback:
            self.debug_pause_callback(ln, self.cur_env)

    def _exec_stmt(self, node):
        """执行一条语句（语句位置统一入口，含调试检查与行覆盖）。"""
        gov = self.stab
        if gov is not None:
            # 计数只落在语句入口：子表达式不计数，保证三后端步数可比。
            gov.on_stmt(getattr(node, "lineno", 0), getattr(node, "col", 0))
        if self.debug_mode:
            self._dbg_check(node)
        if self.coverage_enabled:
            ln = getattr(node, "lineno", 0)
            if ln > 0:
                self.coverage[ln] = self.coverage.get(ln, 0) + 1
                self.coverage_hits += 1
        func = self._visit_map[type(node)]
        try:
            return func(node)
        except ImporException as exc:
            if (self.debug_mode and self.exception_break_mode == "all"
                    and self.exception_pause_callback
                    and not getattr(exc, "_dbg_noted", False)):
                exc._dbg_noted = True
                self.exception_pause_callback(exc, getattr(node, "lineno", 0))
            raise

    def enable_coverage(self, enabled=True):
        """3.2.2：开关运行时行覆盖（只统计语句执行点，不侵入表达式）。"""
        self.coverage_enabled = bool(enabled)
        if enabled:
            self.coverage = {}
            self.coverage_hits = 0

    def coverage_snapshot(self):
        """返回 {行号: 命中次数}；只包含实际执行过的语句行。"""
        return dict(self.coverage)

    def visit(self, node):
        func = self._visit_map[type(node)]
        res = func(node)
        if self.snapshot_cb:
            self.snapshot_cb(dict(self.global_env.store), self.watch_list)
        return res

    def _tick_frame(self):
        self._frame_count += 1
        self._fps_count += 1
        self._tick_sample += 1
        if self._tick_sample & 1023:
            return
        now = time.time()
        dt = now - self._fps_t0
        if dt >= 0.5:
            self._fps = self._fps_count / dt
            self._fps_t0 = now
            self._fps_count = 0

    # ---------- 内建 ----------
    def _memory_cleanup(self):
        """自动回收回调：清掉失效的模块缓存与残留加载栈（不触碰运行中的帧）。"""
        try:
            for name, mod in list(self.module_cache.items()):
                if getattr(mod, "state", "") == "failed":
                    self.module_cache.pop(name, None)
        except Exception:
            pass
        if getattr(self, "_loading_stack", None):
            self._loading_stack.clear()

    def _init_builtins(self):
        from .builtins import make_builtins
        for k, v in make_builtins(self).items():
            self.global_env.set_local(k, v)

    def collect_globals(self):
        return dict(self.global_env.store)

    # ---------- 字面量 ----------
    def visit_Num(self, n):
        # --int64 模式下字面量本身越界也要报；C 后端编译期和运行期都拒这类数。
        if self.int64_mode:
            return self._i64(n.val, n)
        return n.val

    def _i64(self, v, n, col=None):
        """int64 对齐模式的越界拦截：非 int 原样返回，越界抛 OverflowError[E1012]。"""
        if type(v) is int and (v < I64_MIN or v > I64_MAX):
            raise ImporException("OverflowError", I64_MSG, n.lineno,
                                 col=(col if col is not None else getattr(n, "col", 0)))
        return v

    def visit_Str(self, n):
        return n.val

    def visit_FStr(self, n):
        # 字符串插值：`x = {expr}` 拆成几段再拼起来
        from .lexer import unescape_impor
        out = []
        ei = 0
        for kind, payload in n.parts:
            if kind == "text":
                out.append(unescape_impor(payload))
            else:
                val = self.visit(n.exprs[ei])
                ei += 1
                out.append(str(val))
        return "".join(out)

    def visit_Bool(self, n):
        return n.val

    def visit_Null(self, n):
        return None

    # ---------- 变量与属性 ----------
    def visit_Var(self, n):
        try:
            store = self.cur_env.store
            name = n.name
            if name in store:
                return store[name]
            return self.cur_env.get(name)
        except ImporException as e:
            if not e.lineno:
                e.lineno, e.col, e.filename = n.lineno, n.col, self.filename
            raise

    def _member_owner(self, cls_obj, attr):
        """返回首个声明该成员的类（沿继承链），找不到返回 None。"""
        cur = cls_obj
        while cur is not None:
            if attr in cur.methods or attr in cur.class_fields or \
               attr in cur.private_names or attr in cur.protected_names:
                return cur
            cur = cur.base
        return None

    def _is_subclass(self, cls_obj, base):
        cur = cls_obj
        while cur is not None:
            if cur is base:
                return True
            cur = cur.base
        return False

    def _check_access(self, cls_obj, attr, ln, col):
        """v7.3 访问控制：private 仅类内；protected 类内及子类；public 不限制。"""
        owner = self._member_owner(cls_obj, attr)
        if owner is None:
            return
        if attr in owner.private_names:
            if self._cur_cls is not owner:
                raise ImporException(
                    "AccessError",
                    f"{attr} 是 {owner.name} 的 private 成员，只能在类内部访问",
                    ln, col=col)
        elif attr in owner.protected_names:
            if self._cur_cls is None or not self._is_subclass(self._cur_cls, owner):
                raise ImporException(
                    "AccessError",
                    f"{attr} 是 {owner.name} 的 protected 成员，只能在本类或子类中访问",
                    ln, col=col)

    def _bind_method(self, cls_obj, inst, name, lineno):
        """沿类链查找方法并绑定 self。"""
        cur = cls_obj
        while cur is not None:
            if name in cur.methods:
                mc = cur.methods[name]
                be = Env(outer=mc.outer_env)
                be.set_local("self", inst)
                # self 写不写都行。绑定后的闭包必须把 self 从形参表里摘掉，
                # 不然 visit_Call 查参数个数时会把 c.m(1,2) 判成"需要 3 个参数"，
                # _call_closure 的 zip 还会把 1 绑给 self、2 绑给 a，b 直接没值。
                params = list(mc.params or [])
                defaults = list(getattr(mc, "defaults", []) or [])
                if params and params[0] in ("self", "this", "cls"):
                    params = params[1:]
                    # 默认值跟形参一一对齐，摘掉 self 那格时它也得跟着摘，
                    # 否则 b.scale() 会把 self 的占位当成 scale 的默认值用。
                    if len(defaults) == len(mc.params or []):
                        defaults = defaults[1:]
                clo = Closure(params, mc.body, be, defaults=defaults)
                clo.bound_self = inst
                clo.bound_cls = cur
                clo.is_method = True
                clo.is_generator = bool(getattr(mc, "is_generator", False))
                return clo
            cur = cur.base
        return None

    def visit_TypeTest(self, n):
        """4.9.1：`x have int`。

        判定口径就是运行期真实的类型标签（`typename()`），不做隐式转换：
        1 have float 是 False，True have int 也是 False（bool 是独立类型）。
        右侧除内建类型名外，也接受任意类名，用来判"是不是这个类的实例"。
        """
        v = self.visit(n.expr)
        want = n.type_name
        if want in ("int", "float", "str", "bool", "list", "dict",
                    "class", "module", "func", "exception"):
            return typename(v) == want
        if want in ("object", "instance"):
            return isinstance(v, ImporInstance)
        if isinstance(v, ImporInstance):
            cls = v.cls
            while cls is not None:
                if getattr(cls, "name", None) == want:
                    return True
                cls = getattr(cls, "base_cls", None) or getattr(cls, "base", None)
            return False
        raise ImporException("TypeError", "have 的类型名未知：%s" % want,
                             n.lineno, col=n.col)

    def visit_AttrGet(self, n):
        obj = self.visit(n.obj_expr)
        attr = n.attr_name

        if isinstance(obj, ImporInstance):
            self._check_access(obj.cls, attr, n.lineno, n.col)
            if attr in obj.instance_fields:
                return obj.instance_fields[attr]
            bound = self._bind_method(obj.cls, obj, attr, n.lineno)
            if bound is not None:
                return bound
            raise ImporException("AttributeError", f"实例无属性 {attr}", n.lineno, col=n.col)

        if isinstance(obj, SuperProxy):
            if obj.base_cls is not None:
                self._check_access(obj.base_cls, attr, n.lineno, n.col)
                bound = self._bind_method(obj.base_cls, obj.instance, attr, n.lineno)
                if bound is not None:
                    return bound
            if attr in obj.instance.instance_fields:
                self._check_access(obj.instance.cls, attr, n.lineno, n.col)
                return obj.instance.instance_fields[attr]
            raise ImporException("AttributeError", f"父类无属性 {attr}", n.lineno, col=n.col)

        if isinstance(obj, ImporClass):
            # 类属性、类方法沿继承链往上找。以前只看当前类，
            # 子类读父类的类字段就报"类无属性"，跟实例读取的行为对不上。
            cls = obj
            guard = 0
            while isinstance(cls, ImporClass) and guard < 64:
                guard += 1
                self._check_access(cls, attr, n.lineno, n.col)
                if attr in cls.methods:
                    return cls.methods[attr]
                if attr in cls.class_fields:
                    return cls.class_fields[attr]
                base = cls.base
                if base is None or base == "":
                    break
                if isinstance(base, ImporClass):
                    cls = base
                    continue
                try:
                    nxt = self.cur_env.get(base)
                except ImporException:
                    nxt = None
                cls = nxt if isinstance(nxt, ImporClass) else None
            raise ImporException("AttributeError", f"类无属性 {attr}", n.lineno, col=n.col)

        # 字典方法统一返回数组，跟 C 后端一致，也别让 dict_keys 这类内部类型漏出去
        if isinstance(obj, dict):
            if attr == "keys":
                return lambda: list(obj.keys())
            if attr == "values":
                return lambda: list(obj.values())
            if attr == "items":
                return lambda: [[k, v] for k, v in obj.items()]
            if attr == "get":
                return lambda k, d=None: obj.get(k, d)
            if attr in ("has", "contains"):
                return lambda k: k in obj
            # set/remove/clear/len：原生 method_id 表里有，解释器以前只有前五个，
            # 于是 d.set(k, v) 在原生能跑、换解释器就 E1006。
            if attr == "set":
                def _d_set(k, v):
                    obj[k] = v
                    return obj
                return _d_set
            if attr == "remove":
                def _d_remove(k):
                    obj.pop(k, None)
                    return None
                return _d_remove
            if attr == "clear":
                def _d_clear():
                    obj.clear()
                    return None
                return _d_clear
            if attr == "len":
                return lambda: len(obj)

        # 模块当字典用：键先查符号表（原生也是「键优先，方法在后」），
        # 查不到再给字典方法。这样 json.keys() / json.get(k) 在两端都能跑。
        if isinstance(obj, Module):
            if attr in obj._store:
                return obj._store[attr]
            if attr == "keys":
                return lambda: list(obj._store.keys())
            if attr == "values":
                return lambda: list(obj._store.values())
            if attr == "items":
                return lambda: [[k, v] for k, v in obj._store.items()]
            if attr == "get":
                return lambda k, d=None: obj._store.get(k, d)
            if attr in ("has", "contains"):
                return lambda k: k in obj._store
            if attr == "set":
                def _m_set(k, v):
                    obj._store[k] = v
                    return obj
                return _m_set
            if attr == "remove":
                def _m_remove(k):
                    obj._store.pop(k, None)
                    return None
                return _m_remove
            if attr == "len":
                return lambda: len(obj._store)

        # 列表方法：C 后端的 method_id 那张表里有 19 个，解释器以前一个都没有，
        # 于是 arr.get(i) 在原生能跑、退回解释器就报 E1006。这里按 C 的语义逐个补齐：
        # 原地改的返回 nil，出界一律给 nil 而不是抛错（跟 C 一致）。
        if isinstance(obj, list):
            if attr == "append":
                def _l_append(v):
                    obj.append(v)
                    return None
                return _l_append
            if attr == "pop":
                def _l_pop(i=None):
                    if len(obj) == 0:
                        return None
                    if i is None:
                        return obj.pop()
                    k = int(i)
                    if k < 0:
                        k += len(obj)
                    if k < 0 or k >= len(obj):
                        return None
                    return obj.pop(k)
                return _l_pop
            if attr == "len":
                return lambda: len(obj)
            if attr == "reverse":
                def _l_reverse():
                    obj.reverse()
                    return None
                return _l_reverse
            if attr == "clear":
                def _l_clear():
                    del obj[:]
                    return None
                return _l_clear
            if attr == "extend":
                def _l_extend(other):
                    if isinstance(other, list):
                        obj.extend(other)
                    return None
                return _l_extend
            if attr == "insert":
                def _l_insert(i, v):
                    k = int(i)
                    if k < 0:
                        k = 0
                    if k > len(obj):
                        k = len(obj)
                    obj.insert(k, v)
                    return None
                return _l_insert
            if attr == "index":
                def _l_index(v):
                    try:
                        return obj.index(v)
                    except ValueError:
                        return -1
                return _l_index
            if attr == "get":
                def _l_get(i):
                    k = int(i)
                    if k < 0:
                        k += len(obj)
                    if k < 0 or k >= len(obj):
                        return None
                    return obj[k]
                return _l_get
            if attr == "set":
                def _l_set(i, v):
                    k = int(i)
                    if k < 0:
                        k += len(obj)
                    if 0 <= k < len(obj):
                        obj[k] = v
                    return None
                return _l_set
            if attr == "sum":
                def _l_sum():
                    s = 0
                    for v in obj:
                        if isinstance(v, bool):
                            continue
                        if isinstance(v, (int, float)):
                            s = s + v
                    return s
                return _l_sum
            if attr == "sort":
                def _l_sort():
                    obj.sort()
                    return obj
                return _l_sort
            if attr == "copy":
                return lambda: list(obj)
            if attr == "count":
                return lambda v: obj.count(v)
            if attr == "first":
                return lambda: obj[0] if obj else None
            if attr == "last":
                return lambda: obj[-1] if obj else None
            if attr == "slice":
                def _l_slice(a, b=None):
                    n = len(obj)
                    lo = int(a)
                    hi = n if b is None else int(b)
                    if lo < 0:
                        lo += n
                    if hi < 0:
                        hi += n
                    lo = max(0, lo)
                    hi = min(n, hi)
                    return list(obj[lo:hi])
                return _l_slice
            if attr == "remove":
                def _l_remove(v):
                    try:
                        obj.remove(v)
                        return True
                    except ValueError:
                        return False
                return _l_remove
            if attr == "contains":
                return lambda v: v in obj

        # 字符串方法：C 后端的 method_id 表里有 28 个，解释器这边以前全靠 Python 自带方法，
        # 两者细节不一样（例如同样的 .replace("", "x")：C 返回原串，Python 会给每个缝里插 x）。
        # 这里按 C 的语义重写，不直接转发 Python 方法。
        if isinstance(obj, str):
            if attr in ("upper", "lower"):
                up = attr == "upper"

                def _s_case(up=up):
                    out = []
                    for ch in obj:
                        o = ord(ch)
                        if up and 97 <= o <= 122:
                            out.append(chr(o - 32))
                        elif (not up) and 65 <= o <= 90:
                            out.append(chr(o + 32))
                        else:
                            out.append(ch)
                    return "".join(out)
                return _s_case
            if attr in ("strip", "lstrip", "rstrip"):
                mode = attr

                def _s_strip(mode=mode):
                    if mode == "lstrip":
                        return obj.lstrip(" \t\r\n")
                    if mode == "rstrip":
                        return obj.rstrip(" \t\r\n")
                    return obj.strip(" \t\r\n")
                return _s_strip
            if attr == "find":
                return lambda sub: obj.find(sub)
            if attr == "rfind":
                # C 那边空子串给 -1，Python 给 len；按 C 走，保持一致
                return lambda sub: -1 if sub == "" else obj.rfind(sub)
            if attr == "replace":
                # 空 from 返回原串：C 是这么定的，Python 会往每个缝里插 replace 串
                return lambda old, new: obj if old == "" else obj.replace(old, new)
            if attr == "startswith":
                return lambda p: obj.startswith(p)
            if attr == "endswith":
                return lambda p: obj.endswith(p)
            if attr == "contains":
                return lambda p: p in obj
            if attr == "split":
                def _s_split(sep=""):
                    if sep == "":
                        return obj.split()
                    return obj.split(sep)
                return _s_split
            if attr == "join":
                def _s_join(lst):
                    if not isinstance(lst, list):
                        return ""
                    parts = []
                    for v in lst:
                        parts.append(v if isinstance(v, str) else ("nil" if v is None else str(v)))
                    return obj.join(parts)
                return _s_join
            if attr == "get":
                def _s_get(i):
                    k = int(i)
                    try:
                        return obj[k]
                    except IndexError:
                        return ""
                return _s_get
            if attr == "cp_at":
                def _s_cp_at(i):
                    k = int(i)
                    if k < 0 or k >= len(obj):
                        return 0
                    return ord(obj[k])
                return _s_cp_at
            if attr in ("zfill", "ljust", "rjust", "center"):
                mode = attr

                def _s_pad(w, pad=" ", mode=mode):
                    width = int(w)
                    fill = pad if isinstance(pad, str) and pad != "" else " "
                    total = width - len(obj)
                    if total <= 0:
                        return obj
                    if mode == "zfill":
                        return "0" * total + obj
                    if mode == "ljust":
                        return obj + fill * total
                    if mode == "rjust":
                        return fill * total + obj
                    left = total // 2
                    return fill * left + obj + fill * (total - left)
                return _s_pad
            if attr in ("isdigit", "isalpha", "isalnum", "isspace"):
                kind = {"isdigit": 0, "isalpha": 1, "isalnum": 2, "isspace": 3}[attr]

                def _s_is_kind(kind=kind):
                    if obj == "":
                        return False
                    for ch in obj:
                        o = ord(ch)
                        if o >= 128:
                            if kind == 3:
                                return False
                            continue
                        if kind == 0:
                            ok = 48 <= o <= 57
                        elif kind == 1:
                            ok = (97 <= o <= 122) or (65 <= o <= 90)
                        elif kind == 2:
                            ok = (97 <= o <= 122) or (65 <= o <= 90) or (48 <= o <= 57)
                        else:
                            ok = o in (32, 9, 10, 13)
                        if not ok:
                            return False
                    return True
                return _s_is_kind
            if attr == "count":
                return lambda sub: 0 if sub == "" else obj.count(sub)
            if attr == "capitalize":
                def _s_cap():
                    low = "".join(chr(ord(c) + 32) if 65 <= ord(c) <= 90 else c for c in obj)
                    if low == "":
                        return low
                    h = ord(low[0])
                    head = chr(h - 32) if 97 <= h <= 122 else low[0]
                    return head + low[1:]
                return _s_cap
            if attr == "slice":
                def _s_slice(a, b=None):
                    n = len(obj)
                    lo = int(a)
                    hi = n if b is None else int(b)
                    if lo < 0:
                        lo += n
                    if hi < 0:
                        hi += n
                    lo = max(0, lo)
                    hi = min(n, hi)
                    return obj[lo:hi]
                return _s_slice
            if attr == "repeat":
                def _s_repeat(k):
                    n = int(k)
                    return "" if n <= 0 else obj * n
                return _s_repeat

        # Python 对象 / 模块
        if isinstance(obj, Module) and attr in obj._private:
            if os.path.abspath(obj.__file__ or "") != os.path.abspath(self.filename or ""):
                raise ImporException(
                    "AccessError",
                    f"{attr} 是模块 {obj.__name__} 的 private 符号，不能跨文件访问",
                    n.lineno, col=n.col)
        try:
            return getattr(obj, attr)
        except AttributeError:
            # 报错要说清是"在什么类型的值上找哪个名字"，只说"对象无属性"等于没说。
            # 提示按对象类型给，别乱开药方。
            if isinstance(obj, dict):
                tip = f"字典取键用 [\"{attr}\"]，不是 .{attr}"
            elif isinstance(obj, ImporException) or "msg" in getattr(
                    getattr(obj, "cls", None), "instance_fields", {}):
                tip = "异常的消息用 .msg，不是 .message"
            else:
                tip = "检查拼写与大小写；类字段要先在类里声明"
            raise ImporException(
                "AttributeError",
                f"{typename(obj)} 这个值没有属性 {attr}（{tip}）",
                n.lineno, col=n.col)

    def visit_AttrSet(self, n):
        obj = self.visit(n.obj_expr)
        attr = n.attr_name
        val = self.visit(n.value)

        if isinstance(obj, ImporInstance):
            self._check_access(obj.cls, attr, n.lineno, n.col)
            obj.instance_fields[attr] = val
            return val
        if isinstance(obj, SuperProxy):
            if obj.base_cls is not None:
                self._check_access(obj.base_cls, attr, n.lineno, n.col)
            obj.instance.instance_fields[attr] = val
            return val
        if obj is None or isinstance(obj, (int, float, str, bool, list, tuple, dict)):
            raise ImporException("AttributeError",
                                 f"不能给 {typename(obj)} 类型的值设置属性 {attr}", n.lineno, col=n.col)
        try:
            setattr(obj, attr, val)
            return val
        except AttributeError:
            raise ImporException("AttributeError", f"对象无属性 {attr}", n.lineno, col=n.col)

    # ---------- 运算符 ----------
    def visit_TernaryExpr(self, n):
        return self.visit(n.true_expr) if self.visit(n.cond) else self.visit(n.false_expr)

    def visit_Pipe(self, n):
        # 管道：x |> f(1) 就是 f(x, 1)，x |> f 就是 f(x)
        rhs = n.right
        if isinstance(rhs, Call):
            new_call = Call(rhs.callee, [n.left] + list(rhs.args), rhs.lineno)
            return self.visit(new_call)
        f = self.visit(rhs)
        return f(self.visit(n.left))

    def _stab_repeat(self, l, r, lineno, col):
        """4.1：字符串/数组重复在分配前预检（"x" * 10**8 是典型的瞬间爆内存）。"""
        if self.stab is not None and isinstance(l, (str, list, tuple)) and type(r) is int:
            size = len(l) * max(0, r)
            self.stab.check_alloc(size, "重复拼接的字符串/数组", bytes_each=4,
                                  lineno=lineno, col=col)

    def visit_BinOp(self, n):
        op = n.op
        # and / or 必须在这里短路。parser 早就把 && / || 归一成它们了，
        # 但树遍历这条路以前没这个分支，直接报"未知运算符 and/or"，
        # 是 IR 参考求值器对拍的时候炸出来的（tests/test_ir.py）。
        # 顺序不能反：`x != 0 and 1 / x > 1` 全靠先看左边。
        if op in ("and", "or"):
            left = self.visit(n.left)
            if op == "and":
                return self.visit(n.right) if left else left
            return left if left else self.visit(n.right)
        # 两边都是数字字面量就直接算，省掉两次 visit 查表
        # 这条路径也得过 int64 闸门，不然 print(MAX + 1) 就绕过了溢出检查。
        l, r = n.left, n.right
        if type(l) is Num and type(r) is Num:
            a, b = l.val, r.val
            _i64 = self.int64_mode
            try:
                if op == "+":
                    v = a + b
                    return self._i64(v, n) if _i64 else v
                if op == "-":
                    v = a - b
                    return self._i64(v, n) if _i64 else v
                if op == "*":
                    v = a * b
                    return self._i64(v, n) if _i64 else v
                if op == "/":
                    return a / b
                if op == "%":
                    return a % b
                if op == ">":
                    return a > b
                if op == "<":
                    return a < b
                if op == ">=":
                    return a >= b
                if op == "<=":
                    return a <= b
                if op == "==":
                    return a == b
                if op == "!=":
                    return a != b
                # 位运算：只对整数成立。VM 与自举 C 后端一直支持 & | ^ << >>，
                # Python 前端此前直接落到"未知运算符"，同一行代码两边一跑就分叉。
                if op in ("&", "|", "^", "<<", ">>") and type(a) is int and type(b) is int:
                    if op == "&":
                        return a & b
                    if op == "|":
                        return a | b
                    if op == "^":
                        return a ^ b
                    if op == "<<":
                        return a << b
                    return a >> b
            except Exception as e:
                raise wrap_py_error(e, n.lineno, n.col, self.filename)
            raise ImporException("OpError", f"未知运算符 {op}", n.lineno, col=n.col)
        l = self.visit(n.left)
        r = self.visit(n.right)
        # bool 是独立类型，不是 int 的 0/1。下面三条跟 C 后端逐条对齐：
        #   相等：跨类型一律不等（true == 1 给 False），不报错 —— 相等对任何两个值都能给答案。
        #   比大小：真假域没有"谁更大"，bool 与 bool 也不比，报 E1099。
        #   算术：不把真假悄悄算成数字，报 E1002（int(true) 是明写的转换，走另一条路）。
        if type(l) is bool or type(r) is bool:
            both_bool = type(l) is bool and type(r) is bool
            if op in ("==", "!="):
                eq = (l == r) if both_bool else False
                return eq if op == "==" else (not eq)
            if op in ("<", ">", "<=", ">="):
                raise ImporException(
                    "RuntimeError",
                    f"类型不可比较：{typename(l)} 与 {typename(r)}",
                    n.lineno, col=n.col)
            if op in ("+", "-", "*", "/", "%"):
                raise ImporException(
                    "TypeError",
                    f"算术运算不接受 bool 操作数（左边 {typename(l)}，右边 {typename(r)}）",
                    n.lineno, col=n.col)
        # 整数热路径，不走通用类型分派
        # --int64 打开时只多一次属性读和两次比较；关着就和原来的热路径一样。
        _i64 = self.int64_mode
        if type(l) is int and type(r) is int:
            if op == "+":
                v = l + r
                return self._i64(v, n) if _i64 else v
            if op == "-":
                v = l - r
                return self._i64(v, n) if _i64 else v
            if op == "<":
                return l < r
            if op == "*":
                v = l * r
                return self._i64(v, n) if _i64 else v
            if op == "/":
                if r == 0:
                    raise ImporException("ZeroDivisionError", "division by zero",
                                         n.lineno, col=n.col)
                return l / r
            if op == "%":
                if r == 0:
                    raise ImporException("ZeroDivisionError", "modulo by zero",
                                         n.lineno, col=n.col)
                return l % r
            if op == ">":
                return l > r
            if op == ">=":
                return l >= r
            if op == "<=":
                return l <= r
            if op == "==":
                return l == r
            if op == "!=":
                return l != r
            # 位运算（整数热路径；与 C 后端/VM 的整数位运算对齐）
            if op == "&":
                return l & r
            if op == "|":
                return l | r
            if op == "^":
                return l ^ r
            if op == "<<":
                return l << r
            if op == ">>":
                return l >> r
        try:
            if op == "+":
                # 字符串和数字不隐式拼接，C 后端也是这么拒的
                if isinstance(l, str) != isinstance(r, str):
                    raise ImporException(
                        "TypeError",
                        "不能将字符串与数字相加（请用 to_str() 显式转换）",
                        n.lineno, col=n.col)
                return l + r
            if op == "-":
                return l - r
            if op == "*":
                self._stab_repeat(l, r, n.lineno, n.col)
                return l * r
            if op == "/":
                return l / r
            if op == "%":
                return l % r
            if op == ">":
                return l > r
            if op == "<":
                return l < r
            if op == ">=":
                return l >= r
            if op == "<=":
                return l <= r
            if op == "==":
                return l == r
            if op == "!=":
                return l != r
            if op == "and":
                return l and r
            if op == "or":
                return l or r
        except Exception as e:
            raise wrap_py_error(e, n.lineno, n.col, self.filename)
        raise ImporException("OpError", f"未知运算符 {op}", n.lineno, col=n.col)

    def visit_UnaryOp(self, n):
        c = self.visit(n.child)
        try:
            if n.op in ("not", "!"):
                return not c
            if n.op == "-":
                # -LLONG_MIN 在 C 那边报错，--int64 模式这里也拦
                return self._i64(-c, n) if self.int64_mode else -c
            if n.op == "+":
                return c
            if n.op == "~":
                # 按位取反：只对整数；~5 == -6（与 C/VM 一致）
                if type(c) is not int:
                    raise ImporException("TypeError", "按位取反 ~ 需要整数操作数", n.lineno, col=n.col)
                return ~c
        except Exception as e:
            raise wrap_py_error(e, n.lineno, n.col, self.filename)
        raise ImporException("OpError", f"未知单目运算符 {n.op}", n.lineno, col=n.col)

    # ---------- 赋值 ----------
    def visit_Assign(self, n):
        v = self.visit(n.expr)
        if n.scope == 'const':
            # const 只能声明一次，重复声明报错
            if self.cur_env.has(n.name):
                raise ImporException("ConstError",
                                     f"常量 {n.name} 重复声明（const 只能声明一次）",
                                     n.lineno, col=n.col)
            self.cur_env.set_local(n.name, v)
            self.cur_env.consts.add(n.name)
            self._any_const = True
            return v
        if self._any_const:
            self.cur_env.check_mutable(n.name, n.lineno, n.col)
        if n.scope == 'global':
            self.cur_env.set_global(n.name, v)
        elif n.scope == 'nonlocal':
            self.cur_env.set_nonlocal(n.name, v)
        elif n.scope == 'update':
            # set 就近更新：沿作用域链找到已有的就改，找不到才写当前环境
            self.cur_env.update_nearest(n.name, v, n.lineno, n.col)
        else:
            self.cur_env.set_local(n.name, v)
        return v

    def visit_CompoundAssign(self, n):
        try:
            old = self.cur_env.get(n.name)
        except ImporException as e:
            if not e.lineno:
                e.lineno, e.col, e.filename = n.lineno, n.col, self.filename
            raise
        if self._any_const:
            self.cur_env.check_mutable(n.name, n.lineno, n.col)
        nv = self.visit(n.expr)
        if n.op == "+=":
            res = old + nv
        elif n.op == "-=":
            res = old - nv
        elif n.op == "*=":
            res = old * nv
        elif n.op == "/=":
            res = old / nv
        elif n.op == "%=":
            res = old % nv
        else:
            raise ImporException("OpError", f"不支持 {n.op}", n.lineno, col=n.col)
        if self.int64_mode:
            res = self._i64(res, n)
        if n.scope == 'global':
            self.cur_env.set_global(n.name, res)
        elif n.scope == 'nonlocal':
            self.cur_env.set_nonlocal(n.name, res)
        else:
            self.cur_env.update_nearest(n.name, res, n.lineno, n.col)
        return res

    # ---------- 语句 ----------
    def visit_ExprStmt(self, n):
        # 裸表达式：算完就扔。函数最后一行的值由 _call_closure 截住当返回值。
        return self.visit(n.expr)

    def visit_Print(self, n):
        parts = [str(self.visit(e)) for e in n.items]
        text = " ".join(parts)
        if self.log_cb:
            self.log_cb(text)
        return text

    def visit_ExitScript(self, n):
        raise ExitScriptExc()

    def visit_ClsOut(self, n):
        if self.clear_cb:
            self.clear_cb()

    def visit_Break(self, n):
        raise BreakExc()

    def visit_Continue(self, n):
        raise ContinueExc()

    def visit_If(self, n):
        if self.visit(n.cond):
            for s in n.body:
                self._exec_stmt(s)
            return
        for cond, bd in n.elseifs:
            if self.visit(cond):
                for s in bd:
                    self._exec_stmt(s)
                return
        for s in n.elseb:
            self._exec_stmt(s)

    _FAST_BIN = {
        "+": "+", "-": "-", "*": "*", "/": "/", "%": "%",
        "<": "<", "<=": "<=", ">": ">", ">=": ">=", "==": "==", "!=": "!=",
    }

    def _fast_expr_src(self, node):
        """v6.1：把纯变量/数字/比较表达式编译成 Python 源码；不支持返回 None。"""
        tp = type(node)
        if tp is Num:
            return repr(node.val)
        if tp is Var:
            return "store[%r]" % node.name
        if tp is Bool:
            return "True" if node.val else "False"
        if tp is BinOp:
            op = self._FAST_BIN.get(node.op)
            if op is None:
                return None
            l = self._fast_expr_src(node.left)
            r = self._fast_expr_src(node.right)
            if l is None or r is None:
                return None
            return "(%s %s %s)" % (l, op, r)
        return None

    def _fast_names(self, node, out):
        tp = type(node)
        if tp is Var:
            out.add(node.name)
        elif tp is BinOp:
            self._fast_names(node.left, out)
            self._fast_names(node.right, out)

    def _fast_while(self, n):
        """v6.1：while + 纯赋值体的专用执行计划，只在本层变量上生效。"""
        plan = getattr(n, "_fast_plan", False)
        if plan is not False:
            return plan
        cond = self._fast_expr_src(n.cond)
        if cond is None:
            n._fast_plan = None
            return None
        names = set()
        self._fast_names(n.cond, names)
        lines = []
        for st in n.body:
            if type(st) is not Assign or st.scope not in (None, "", "local"):
                n._fast_plan = None
                return None
            e = self._fast_expr_src(st.expr)
            if e is None:
                n._fast_plan = None
                return None
            self._fast_names(st.expr, names)
            lines.append("        store[%r] = %s" % (st.name, e))
        if not lines:
            n._fast_plan = None
            return None
        src = "def _run(store, tick):\n    while %s:\n        tick()\n%s\n" % (cond, "\n".join(lines))
        ns = {}
        try:
            exec(src, {}, ns)
        except Exception:
            n._fast_plan = None
            return None
        n._fast_plan = ns["_run"]
        n._fast_names = names
        n._fast_assigned = [st.name for st in n.body]
        return n._fast_plan

    def visit_While(self, n):
        # 稳定模式必须关掉"快速循环计划"：不然一整段 while 在一个 Python 帧里跑完
        # 几十万条语句，计量器根本看不到，闸门等于失效。
        plan = self._fast_while(n) if (not self.debug_mode and self.stab is None) else None
        if plan is not None:
            store = self.cur_env.store
            if all(name in store for name in n._fast_names) and \
                    not any(self.cur_env.is_const(x) for x in n._fast_assigned):
                try:
                    plan(store, self._tick_frame)
                except ImporException:
                    raise
                except Exception as e:
                    raise wrap_py_error(e, n.lineno, n.col, self.filename)
                return
        cond = n.cond
        body = n.body
        visit = self.visit
        exec_stmt = self._exec_stmt
        tick = self._tick_frame
        while visit(cond):
            tick()
            try:
                for s in body:
                    exec_stmt(s)
            except BreakExc:
                break
            except ContinueExc:
                continue

    def visit_For(self, n):
        itv = self.visit(n.iter_expr)
        try:
            items = list(itv)
        except Exception as e:
            raise wrap_py_error(e, n.lineno, n.col, self.filename)
        for item in items:
            self._tick_frame()
            self.cur_env.set_local(n.var, item)
            try:
                for s in n.body:
                    self._exec_stmt(s)
            except BreakExc:
                break
            except ContinueExc:
                continue

    def visit_Lambda(self, n):
        body = [ExprStmt(n.expr, getattr(n, "lineno", 0), getattr(n, "col", 0))]
        clo = Closure(n.params, body, self.cur_env, interp=self, name="<lambda>",
                      defaults=getattr(n, "param_defaults", None))
        clo.is_async = False
        return clo

    def visit_Def(self, n):
        clo = Closure(n.params, n.body, self.cur_env, interp=self, name=n.name,
                      defaults=getattr(n, "param_defaults", None))
        clo.is_async = bool(getattr(n, "is_async", False))
        clo.is_generator = bool(getattr(n, "has_yield", False))
        self.cur_env.set_local(n.name, clo)
        self.memory.alloc("func", 96)

    def visit_Await(self, n):
        value = self.visit(n.expr)
        if isinstance(value, Task):
            return value.run()
        return value

    def visit_Return(self, n):
        raise ReturnExc(self.visit(n.expr) if n.expr is not None else None)

    def _run_generator(self, f, args, n):
        """6.0：带 yield 的函数被调用时，跑一遍函数体，收下交出来的值。"""
        sink = []
        old = getattr(self, "_yield_sink", None)
        self._yield_sink = sink
        try:
            self._call_closure(f, args, n)
        finally:
            self._yield_sink = old
        return ImporGenerator(sink, f.name or "<generator>")

    def _call_closure(self, f, args, n, kwargs=None):
        if self._call_depth >= self.max_depth:
            raise wrap_py_error(
                RecursionError("Impor 调用深度超过 %d 层（--max-depth）" % self.max_depth),
                getattr(n, "lineno", 0), getattr(n, "col", 0),
                self.filename)
        self._call_depth += 1
        old_env = self.cur_env
        old_self, old_cls = self._cur_self, self._cur_cls
        le = Env(outer=f.outer_env)
        self.cur_env = le
        if f.is_method and f.bound_self is not None:
            self._cur_self = f.bound_self
            self._cur_cls = f.bound_cls
        for p, a in zip(f.params, args):
            le.store[p] = a
        # 缺的尾部实参用形参默认值补，跟原生那一侧同一个口径：只在调用点求值，
        # 求值时 le 已经建好，后面的默认值可以引用前面的形参。
        if len(args) < len(f.params) and f.defaults:
            ds = f.defaults
            if len(ds) != len(f.params):
                ds = (ds + [None] * len(f.params))[:len(f.params)]
            for i in range(len(args), len(f.params)):
                d = ds[i]
                le.store[f.params[i]] = self.visit(d) if d is not None else None
        for k, v in (kwargs or {}).items():
            le.store[str(k)] = v
        frame = Frame(f.name or "<匿名函数>", le, getattr(n, "lineno", 0), f.is_method)
        self.call_stack.append(frame)
        defer_frame = []
        self._defer_frames.append(defer_frame)
        try:
            body = f.body
            for i in range(f.head_len):
                self._exec_stmt(body[i])
            if f.tail_expr:
                last = body[-1]
                return self.visit(last.expr if isinstance(last, ExprStmt) else last)
            return None
        except ReturnExc as re:
            return re.value
        except ImporException as exc:
            # 异常向上传播时收集当前帧；成功路径不再调用 sys.exc_info
            if getattr(exc, "_stack_kind", None) != "snapshot":
                if exc.stack is None:
                    exc.stack = [frame]
                    exc._stack_kind = "collected"
                else:
                    exc.stack.insert(0, frame)
            raise
        finally:
            try:
                self._run_defer_frame(defer_frame)
            finally:
                self._defer_frames.pop()
                self.call_stack.pop()
                self._call_depth -= 1
                self.cur_env = old_env
                self._cur_self, self._cur_cls = old_self, old_cls

    def visit_Call(self, n):
        f = self.visit(n.callee)
        args = [self.visit(a) for a in n.args]

        if isinstance(f, ImporClass):
            # 类名直接当构造器：原生那条 L_CALL 早就有 `B(...) ≡ new B(...)`，
            # 解释器这边以前只有 new 能用，同一个脚本换个后端就报「不可调用」。
            return self._new_instance(f, args, n)

        if isinstance(f, Closure):
            need, total = f.arity_span()
            if not (need <= len(args) <= total):
                raise ImporException("CallError",
                                     f"函数需要 {total} 个参数，给了 {len(args)} 个", n.lineno, col=n.col)
            # async 调用直接返回一个已完成的 Task（单线程即时执行），await 解包，
            # run_tasks 按顺序收。这样解释器和 C 后端（同步语义）的状态是一致的。
            if getattr(f, "is_async", False):
                task = Task(f, args)
                task.run()
                return task
            if getattr(f, "is_generator", False):
                return self._run_generator(f, args, n)
            return self._call_closure(f, args, n)

        if callable(f):
            try:
                return f(*args)
            except ImporException as e:
                # 内建里抛出的错误没有行号（如分配闸门），在调用点补上，保证四段式诊断有位置
                if not e.lineno:
                    e.lineno, e.col = n.lineno, (e.col or n.col)
                raise
            except Exception as e:
                raise wrap_py_error(e, n.lineno, n.col, self.filename)

        raise ImporException("CallError", "不是可调用对象", n.lineno, col=n.col)

    def visit_NewInstance(self, n):
        try:
            cls = self.cur_env.get(n.cls_name)
        except ImporException as e:
            if not e.lineno:
                e.lineno, e.col, e.filename = n.lineno, n.col, self.filename
            raise
        if not isinstance(cls, ImporClass):
            raise ImporException("TypeError", f"{n.cls_name} 不是类", n.lineno, col=n.col)
        return self._new_instance(cls, [self.visit(a) for a in n.args], n)

    def _new_instance(self, cls, args, n):
        inst = ImporInstance(cls)
        self.memory.alloc("instance", 128)
        # 类字段沿继承链累积（基类优先）
        chain = []
        cur = cls
        while cur is not None:
            chain.append(cur)
            cur = cur.base
        for c in reversed(chain):
            for k, v in c.class_fields.items():
                inst.instance_fields[k] = v
        args = [self.visit(a) for a in n.args]
        # 构造函数沿继承链查找
        init = None
        init_cls = None
        cur = cls
        while cur is not None:
            if "__init__" in cur.methods:
                init = cur.methods["__init__"]
                init_cls = cur
                break
            cur = cur.base
        if init is not None:
            old_env = self.cur_env
            old_self, old_cls = self._cur_self, self._cur_cls
            le = Env(outer=init.outer_env)
            le.set_local("self", inst)
            self.cur_env = le
            self._cur_self, self._cur_cls = inst, init_cls
            _need, _total = init.arity_span()
            if not (_need <= len(args) <= _total):
                self.cur_env = old_env
                self._cur_self, self._cur_cls = old_self, old_cls
                raise ImporException("CallError",
                                     f"构造函数需要 {_total} 个参数，给了 {len(args)} 个", n.lineno, col=n.col)
            for p, a in zip(init.params, args):
                le.set_local(p, a)
            if len(args) < len(init.params) and init.defaults:
                _ds = init.defaults
                if len(_ds) != len(init.params):
                    _ds = (_ds + [None] * len(init.params))[:len(init.params)]
                for i in range(len(args), len(init.params)):
                    d = _ds[i]
                    le.set_local(init.params[i], self.visit(d) if d is not None else None)
            try:
                for s in init.body:
                    self._exec_stmt(s)
            except ReturnExc:
                pass
            finally:
                self.cur_env = old_env
                self._cur_self, self._cur_cls = old_self, old_cls
        return inst

    def visit_SuperCall(self, n):
        if self._cur_self is None or self._cur_cls is None:
            raise ImporException("ScopeError", "super() 只能在类方法中使用", n.lineno, col=n.col)
        return SuperProxy(self._cur_self, self._cur_cls.base)

    # ---------- 容器 ----------
    def visit_ListLit(self, n):
        items = [self.visit(i) for i in n.items]
        self.memory.alloc("list", 64 + 8 * len(items))
        return items

    def visit_DictLit(self, n):
        d = {self.visit(k): self.visit(v) for k, v in n.kv}
        self.memory.alloc("dict", 96 + 16 * len(d))
        return d

    def visit_IndexGet(self, n):
        c = self.visit(n.container)
        i = self.visit(n.idx)
        if isinstance(c, Module):
            # 原生模块是 dict，m["名字"] 就是取键；取不到跟字典一样 E1004，不给 nil。
            if i in c._store:
                return c._store[i]
            raise ImporException("KeyError", f"字典里没有键：{i!r}", n.lineno, col=n.col)
        try:
            return c[i]
        except Exception as e:
            raise wrap_py_error(e, n.lineno, n.col, self.filename)

    def visit_Slice(self, n):
        c = self.visit(n.container)
        start = self.visit(n.start) if n.start is not None else None
        end = self.visit(n.end) if n.end is not None else None
        step = self.visit(n.step) if n.step is not None else None
        try:
            return c[start:end:step]
        except Exception as e:
            raise wrap_py_error(e, n.lineno, n.col, self.filename)

    def visit_IndexSet(self, n):
        c = self.visit(n.container)
        i = self.visit(n.idx)
        v = self.visit(n.val)
        if isinstance(c, Module):
            c._store[i] = v
            return v
        try:
            c[i] = v
        except Exception as e:
            raise wrap_py_error(e, n.lineno, n.col, self.filename)
        return v

    # ---------- 模块系统（v2.1） ----------
    def _find_user_module_path(self, logical_name):
        """按逻辑名在搜索路径中定位 .impor 模块/包；返回 (路径, 是否包) 或 None。

        v2.12：逻辑名以 std. 开头时优先在内置标准库目录 impor/std 下查找
        （标准库随 Impor 分发，任何项目可用）。"""
        import os
        parts = logical_name.split(".")
        if logical_name == "std" or logical_name.startswith("std."):
            std_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "std")
            sub = parts[1:] if len(parts) > 1 else []
            for sp in [std_dir] + self.module_search_paths:
                b2 = os.path.join(sp, *sub)
                pkg2 = os.path.join(b2, "__pkg__.impor")
                if os.path.isfile(pkg2):
                    return pkg2, True
                if os.path.isfile(b2 + ".impor"):
                    return b2 + ".impor", False
                # 包目录同名入口 <根>/<名>/<名>.impor —— 与 clink.py、原生 VM
                # （imp_vm.c 的 form 1）、自举 mi_read_module 同一口径。
                if sub:
                    same2 = os.path.join(b2, sub[-1] + ".impor")
                    if os.path.isfile(same2):
                        return same2, False
            return None
        for sp in self.module_search_paths:
            base = os.path.join(sp, *parts)
            pkg_path = os.path.join(base, "__pkg__.impor")
            if os.path.isfile(pkg_path):
                return pkg_path, True
            if os.path.isfile(base + ".impor"):
                return base + ".impor", False
            same = os.path.join(base, parts[-1] + ".impor")
            if os.path.isfile(same):
                return same, False
        return None

    # std. 前缀下没有 .impor 文件、但确实存在的内建命名空间。
    # 与原生 VM 的 bi_ns[] 是同一份名单：这三者的成员就是内建函数本身，
    # 没有可加载的源码。名单之外的名字一律当拼错处理 —— 原生 VM 以前
    # 「凡是 std. 就发一张空表」，import std.zzz 静默成功，错字被吞掉。
    _BUILTIN_NAMESPACES = ("math", "str", "os")

    def _builtin_namespace(self, logical, lineno=0):
        """std.math / std.str / std.os：用内建表当模块命名空间。"""
        parts = logical.split(".")
        if len(parts) != 2 or parts[0] != "std" or parts[1] not in self._BUILTIN_NAMESPACES:
            return None
        from .builtin_manifest import ALL_BUILTINS
        store = {}
        for name in ALL_BUILTINS:
            if name in self.global_env.store:
                store[name] = self.global_env.store[name]
        mod = Module(store=store, name=logical, file_path="", is_package=False)
        self.module_cache[logical] = mod
        return mod

    def _resolve_logical_name(self, mod_name, rel_level, lineno):
        """把（可能相对）的导入目标解析为完整逻辑名。"""
        if rel_level == 0:
            return mod_name
        if self._cur_package is None:
            raise ImporException("ImportError",
                                 "相对导入（from . / from ..）仅允许在包内使用", lineno)
        pkg_parts = self._cur_package.split(".")
        if len(pkg_parts) < rel_level - 1:
            raise ImporException("ImportError",
                                 f"相对导入超出包层级（{'.' * rel_level}，当前包 {self._cur_package}）", lineno)
        parts = pkg_parts[:len(pkg_parts) - (rel_level - 1)]
        if mod_name:
            parts.extend(mod_name.split("."))
        return ".".join(parts)

    def _exec_module_body(self, mod, full_path, lineno):
        """执行模块源码填充 mod._store，并按 export 规则过滤对外符号。"""
        with open(full_path, "r", encoding="utf-8") as f:
            src = f.read()
        body = strip_header(src)
        ast_mod = Parser(tokenize(body)).program()
        # 跨文件访问控制：模块顶层的 private/protected 只在本模块里可见。
        private_names, protected_names = set(), set()
        for st in getattr(ast_mod, "stmts", []) or []:
            vis = getattr(st, "visibility", "")
            nm = getattr(st, "name", None)
            if nm and vis == "private":
                private_names.add(nm)
            elif nm and vis == "protected":
                protected_names.add(nm)
        mod._private = private_names
        mod._protected = protected_names
        # 模块执行用独立的 store，内部符号全留着；对外能看到哪些，由 mod._store 单独控制。
        # 这样私有辅助函数能被模块内的导出函数调用，外面只看到 export 的名字
        # （没有 export 的时候维持旧行为，全量导出）。
        env = Env(outer=self.global_env, store={})
        self._export_stack.append(set())
        old_cur = self.cur_env
        old_pkg = self._cur_package
        old_fn = self.filename
        # 包（__pkg__.impor）的所属包是它自己；子模块的所属包去掉最后一段
        if mod.__is_package__:
            self._cur_package = mod.__name__
        elif "." in mod.__name__:
            self._cur_package = mod.__name__.rsplit(".", 1)[0]
        else:
            self._cur_package = None
        try:
            self.cur_env = env
            # 模块里的运行时错误要定位到模块文件，别渲染成主程序的行号
            self.filename = full_path
            self.run(ast_mod)
            exports = self._export_stack[-1]
            if exports:
                missing = [nm for nm in exports if nm not in env.store]
                if missing:
                    raise ImporException(
                        "ExportError",
                        f"export 了不存在的名字: {', '.join(missing)}", lineno)
                mod._store.clear()
                for nm in exports:
                    mod._store[nm] = env.store[nm]
            else:
                # 无 export：维持旧行为，全部顶层符号默认对外导出
                mod._store.clear()
                mod._store.update(env.store)
            mod._state = "loaded"
        finally:
            self.cur_env = old_cur
            self._cur_package = old_pkg
            self.filename = old_fn
            self._export_stack.pop()

    def _load_module(self, mod_name, rel_level=0, lineno=0):
        """加载用户 .impor 模块/目录包（带完整缓存与安全循环导入）。

        循环导入：加载前预置 loading 态缓存，循环回导时返回部分初始化的
        模块对象（参考 Python sys.modules 语义），不会死循环。
        """
        logical = self._resolve_logical_name(mod_name, rel_level, lineno)
        cached = self.module_cache.get(logical)
        if cached is not None and cached._state != "failed":
            return cached  # loading（安全循环导入）或 loaded 都直接复用

        found = self._find_user_module_path(logical)
        if found is None:
            bi = self._builtin_namespace(logical, lineno)
            if bi is not None:
                return bi
            raise ImporException("ModuleNotFound", f"模块 {logical} 未找到", lineno)
        full_path, is_pkg = found

        mod = Module(name=logical, file_path=full_path,
                     is_package=is_pkg, state="loading")
        self.module_cache[logical] = mod
        # 模块执行期间，它自己所在的目录是 import 的第一搜索根，执行完恢复。
        # 包内多模块（lib/multi/multi.impor 里 import multi_util）靠这一层；
        # 与原生 VM 的 g_mod_dir、自举的 g_mod_path 同一语义。递归 import 天然成栈。
        import os as _os
        mod_dir = _os.path.dirname(_os.path.abspath(full_path))
        pushed_dir = False
        if mod_dir not in self.module_search_paths:
            self.module_search_paths.insert(0, mod_dir)
            pushed_dir = True
        self._loading_stack.append(logical)
        try:
            self._exec_module_body(mod, full_path, lineno)
            # 子模块挂到父包（Python 语义：import a.b 后 a.b 可访问）
            if "." in logical:
                parent_name, leaf = logical.rsplit(".", 1)
                parent = self.module_cache.get(parent_name)
                if isinstance(parent, Module):
                    parent._store[leaf] = mod
        except ImporException:
            mod._state = "failed"
            self.module_cache.pop(logical, None)  # 失败移出缓存，可再次尝试
            raise
        finally:
            self._loading_stack.pop()
            if pushed_dir:
                try:
                    self.module_search_paths.remove(mod_dir)
                except ValueError:
                    pass
        return mod

    def reload_module(self, mod_name):
        """重新加载已加载的模块（原地刷新：既有引用自动看到新内容）。"""
        mod = self.module_cache.get(mod_name)
        if mod is None:
            raise ImporException("ModuleNotFound", f"模块 {mod_name} 未加载", 0)
        if mod._state == "loading":
            raise ImporException("ImportCycleError",
                                 f"模块 {mod_name} 正在加载中，无法 reload", 0)
        found = self._find_user_module_path(mod_name)
        if found is None:
            raise ImporException("ModuleNotFound", f"模块 {mod_name} 未找到", 0)
        full_path, is_pkg = found
        mod._store.clear()
        object.__setattr__(mod, "__file__", full_path)
        object.__setattr__(mod, "__is_package__", is_pkg)
        self._loading_stack.append(mod_name)
        try:
            self._exec_module_body(mod, full_path, 0)
        except ImporException:
            mod._state = "failed"
            raise
        finally:
            self._loading_stack.pop()
        return mod

    def list_modules(self):
        """列出搜索路径下所有可发现的 .impor 模块与包（逻辑名）。"""
        import os
        found = []
        for sp in self.module_search_paths:
            if not os.path.isdir(sp):
                continue
            for root, dirs, files in os.walk(sp):
                dirs[:] = [d for d in dirs if not d.startswith(("__pycache__", "."))]
                rel = os.path.relpath(root, sp)
                for fn in files:
                    if fn == "__pkg__.impor":
                        name = rel.replace(os.sep, ".")
                        found.append(name)
                    elif fn.endswith(".impor") and not fn.startswith("__"):
                        name = fn[:-6]
                        if rel != ".":
                            name = rel.replace(os.sep, ".") + "." + name
                        found.append(name)
        return sorted(set(found))

    def visit_ExportNode(self, n):
        if not self._export_stack:
            raise ImporException("ImportError",
                                 "export 只能在模块文件中使用", n.lineno, col=n.col)
        self._export_stack[-1].update(n.names)

    def visit_ImportNode(self, n):
        import importlib
        name = n.modname
        target = n.alias or name
        if name == "imporai":
            # AI 数值包位于 impor.imporai，暴露为顶层名 imporai
            try:
                mod = importlib.import_module("impor.imporai")
            except Exception as e:
                raise ImporException("ImportError", f"导入 imporai 失败: {e}",
                                     n.lineno, col=n.col)
            self.cur_env.set_local(target, mod)
            return mod
        if n.is_python:
            # 旧式 important.xxx → 宿主 Python 模块
            try:
                mod = importlib.import_module(name)
            except Exception as e:
                raise ImporException("ImportError", f"导入模块 {name} 失败: {e}", n.lineno, col=n.col)
            self.cur_env.set_local(target, mod)
            return mod
        # 新解析顺序：① 用户 .impor 模块/包优先；② 回退宿主 Python 模块
        if self._find_user_module_path(name):
            if "." in name and not n.alias:
                # import pkg.sub：先加载各级父包，再加载目标，绑定顶层名
                parts = name.split(".")
                for i in range(1, len(parts)):
                    pn = ".".join(parts[:i])
                    if pn not in self.module_cache:
                        try:
                            self._load_module(pn, 0, n.lineno)
                        except ImporException:
                            break
                md = self._load_module(name, 0, n.lineno)
                self.cur_env.set_local(parts[0],
                                       self.module_cache.get(parts[0], md))
                # 末段名也绑一份。import std.json 之后写 json.dumps(...) 是仓库里
                # 占多数的写法（106 处对 23 处），原生 VM 也只认这个名字；
                # 以前这里只绑 std，同一句代码在解释器上得写 std.json.dumps，
                # 换到 imp.exe 又得改成 json.dumps，源码在两个后端之间搬不动。
                if parts[-1] != parts[0]:
                    self.cur_env.set_local(parts[-1], md)
                return md
            md = self._load_module(name, 0, n.lineno)
            self.cur_env.set_local(target, md)
            return md
        bi = self._builtin_namespace(name, n.lineno)
        if bi is not None:
            self.cur_env.set_local(target, bi)
            parts = name.split(".")
            if len(parts) > 1 and parts[-1] != parts[0]:
                self.cur_env.set_local(parts[-1], bi)
            return bi
        try:
            mod = importlib.import_module(name)
        except ImportError:
            raise ImporException(
                "ModuleNotFound",
                f"模块 {name} 未找到（既无 .impor 模块/包，也不是可导入的 Python 模块）", n.lineno, col=n.col)
        except Exception as e:
            raise ImporException("ImportError", f"导入模块 {name} 失败: {e}", n.lineno, col=n.col)
        self.cur_env.set_local(target, mod)
        return mod

    def visit_FromImportNode(self, n):
        if n.modname == "imporai":
            import importlib
            target_mod = importlib.import_module("impor.imporai")
        else:
            target_mod = self._load_module(n.modname, n.rel_level, n.lineno)
        if n.star:
            # from 模块 import * ：导入该模块所有对外符号
            if isinstance(target_mod, Module):
                items = list(target_mod._store.items())
            else:
                items = [(k, getattr(target_mod, k)) for k in dir(target_mod)
                         if not k.startswith("_")]
            for k, v in items:
                if k.startswith("__") and k.endswith("__"):
                    continue
                self.cur_env.set_local(k, v)
            return target_mod
        for orig, alias in n.names:
            if isinstance(target_mod, Module):
                if orig in getattr(target_mod, "_private", ()) and \
                        os.path.abspath(target_mod.__file__ or "") != os.path.abspath(self.filename or ""):
                    raise ImporException(
                        "AccessError",
                        f"{orig} 是模块 {target_mod.__name__} 的 private 符号，不能跨文件导入",
                        n.lineno, col=n.col)
                if orig not in target_mod._store:
                    # from . import x / from .. import x 这类纯相对导入：
                    # 包的 store 里还没有这个名字时，回退去加载包内子模块（跟 Python 一样）
                    try:
                        sub_name = self._resolve_logical_name(
                            orig, n.rel_level, n.lineno)
                        v = self._load_module(sub_name, 0, n.lineno)
                    except ImporException:
                        raise ImporException(
                            "ImportError",
                            f"模块 {n.modname or self._cur_package or '<当前包>'} 没有导出 {orig}",
                            n.lineno, col=n.col)
                else:
                    v = target_mod._store[orig]
            else:
                if not hasattr(target_mod, orig):
                    raise ImporException(
                        "ImportError", f"模块 {n.modname} 没有导出 {orig}", n.lineno, col=n.col)
                v = getattr(target_mod, orig)
            self.cur_env.set_local(alias or orig, v)
        return target_mod

    # 兼容旧接口（runtime / 外部代码仍调用 load_user_module）
    def load_user_module(self, mod_name):
        return self._load_module(mod_name, 0, 0)

    # ---------- 块 / 异常 ----------
    def visit_Block(self, n):
        lv = None
        for s in n.stmts:
            lv = self._exec_stmt(s)
        return lv

    def visit_Yield(self, n):
        """6.0：yield 把值交进当前函数的取值序列。"""
        value = self.visit(n.expr) if n.expr is not None else None
        sink = getattr(self, "_yield_sink", None)
        if sink is None:
            raise ImporException(
                "YieldError",
                "yield 只能写在函数体里；顶层 yield 没有接收者",
                n.lineno, col=n.col)
        if len(sink) >= ImporGenerator.MAX_ITEMS:
            raise ImporException(
                "YieldError",
                "yield 收集超过 %d 项。Impor 的 yield 是即时收集，不是惰性流，"
                "写不出无限序列；要边算边用，请用回调或分页参数" % ImporGenerator.MAX_ITEMS,
                n.lineno, col=n.col)
        sink.append(value)
        return None

    def _member_callable(self, obj, name, n):
        """取对象上可调用的成员：Impor 实例走类方法表，其余走 Python 属性。"""
        if isinstance(obj, ImporInstance):
            return self._bind_method(obj.cls, obj, name, n.lineno)
        if isinstance(obj, Module):
            try:
                val = obj.__getattr__(name)
            except Exception:
                return None
            return val if callable(val) else None
        fn = getattr(obj, name, None)
        return fn if callable(fn) else None

    def _call_member(self, fn, args, n):
        if isinstance(fn, Closure):
            return self._call_closure(fn, args, n)
        try:
            return fn(*args)
        except ImporException:
            raise
        except Exception as e:
            raise wrap_py_error(e, n.lineno, n.col, self.filename)

    def visit_With(self, n):
        """6.0：with 表达式 as 名字 —— 不管块体怎么退出，收尾一定执行。

        收尾顺序：有 __enter__ / __exit__ 就按协议走；否则退一步找 close，
        这在 Impor 里覆盖了文件、通道这类"用完要关"的对象。
        """
        obj = self.visit(n.expr)
        entered = obj
        exit_fn = None
        enter_fn = self._member_callable(obj, "__enter__", n)
        if enter_fn is not None:
            entered = self._call_member(enter_fn, [], n)
            exit_fn = self._member_callable(obj, "__exit__", n)
        else:
            exit_fn = self._member_callable(obj, "close", n)
        if n.name:
            self.cur_env.set_local(n.name, entered)
        try:
            for s in n.body:
                self._exec_stmt(s)
        finally:
            if exit_fn is not None:
                try:
                    self._call_member(exit_fn, [], n)
                except ImporException:
                    raise
                except Exception as e:
                    raise wrap_py_error(e, n.lineno, n.col, self.filename)

    def visit_Defer(self, n):
        # defer 是"登记"不是"立刻执行"：函数或模块退出时按 LIFO 跑。
        if not self._defer_frames:
            raise ImporException("DeferError", "defer 不在函数或模块作用域内",
                                 n.lineno, col=n.col)
        self._defer_frames[-1].append(list(n.body))
        return None

    def _run_defer_frame(self, frame):
        """执行一个作用域内注册的延迟块，后注册先执行。"""
        while frame:
            body = frame.pop()
            for s in body:
                self._exec_stmt(s)

    def visit_TryCatch(self, n):
        try:
            try:
                for s in n.body:
                    self._exec_stmt(s)
            except (BreakExc, ContinueExc, ExitScriptExc, ReturnExc):
                raise
            except ImporException as e:
                if n.err_type is None or n.err_type == e.name:
                    self.cur_env.set_local(n.err_var, e)
                    for s in n.catch_body:
                        self._exec_stmt(s)
                else:
                    raise e
            except Exception as e:
                wrapped = wrap_py_error(e, n.lineno, n.col, self.filename)
                if n.err_type is None or n.err_type == wrapped.name:
                    self.cur_env.set_local(n.err_var, wrapped)
                    for s in n.catch_body:
                        self._exec_stmt(s)
                else:
                    raise wrapped
        finally:
            if n.finally_body:
                for s in n.finally_body:
                    self._exec_stmt(s)

    def visit_ClassDef(self, n):
        # namespace 不是类，是个"命名的袋子"：块里定义的名字都挂它下面，
        # 外面用 `数学.pi` 这样取。实现上直接拿 Module 顶上，它本来就是名字袋。
        if getattr(n, "is_namespace", False):
            ns_env = Env(outer=self.cur_env)
            old_env = self.cur_env
            self.cur_env = ns_env
            try:
                for s in n.body:
                    self._exec_stmt(s)
            finally:
                self.cur_env = old_env
            self.cur_env.set_local(
                n.cls_name, Module(store=dict(ns_env.store), name=n.cls_name))
            return
        methods = {}
        class_fields = {}
        private = set()
        protected = set()
        for stmt in n.body:
            if isinstance(stmt, Def):
                methods[stmt.name] = Closure(stmt.params, stmt.body, self.cur_env,
                                             interp=self, name=stmt.name,
                                             defaults=getattr(stmt, "param_defaults", None))
                methods[stmt.name].is_generator = bool(getattr(stmt, "has_yield", False))
                if getattr(stmt, "visibility", "") == "private":
                    private.add(stmt.name)
                elif getattr(stmt, "visibility", "") == "protected":
                    protected.add(stmt.name)
            elif isinstance(stmt, Assign):
                class_fields[stmt.name] = self.visit(stmt.expr)
                if getattr(stmt, "visibility", "") == "private":
                    private.add(stmt.name)
                elif getattr(stmt, "visibility", "") == "protected":
                    protected.add(stmt.name)
        bc = None
        if n.base_name is not None:
            try:
                bc = self.cur_env.get(n.base_name)
            except ImporException as e:
                if not e.lineno:
                    e.lineno, e.col, e.filename = n.lineno, n.col, self.filename
                raise
            if not isinstance(bc, ImporClass):
                raise ImporException("TypeError", f"{n.base_name} 不是类", n.lineno, col=n.col)
        cls_obj = ImporClass(n.cls_name, bc, methods, class_fields, private, protected)

        # implements 要真校验：接口里声明的方法，在类（含基类）里必须找得到
        def _has_method(c, name):
            while c is not None:
                if name in c.methods:
                    return True
                c = c.base
            return False

        for iface_name in getattr(n, "interfaces", []) or []:
            try:
                iface = self.cur_env.get(iface_name)
            except ImporException:
                raise ImporException("ContractError", f"接口 {iface_name} 未定义", n.lineno, col=n.col)
            if not isinstance(iface, ImporClass):
                raise ImporException("ContractError", f"{iface_name} 不是接口/类", n.lineno, col=n.col)
            missing = [m for m in iface.methods if not _has_method(cls_obj, m)]
            if missing:
                raise ImporException(
                    "ContractError",
                    f"{n.cls_name} 实现 {iface_name} 缺少方法：{', '.join(missing)}",
                    n.lineno, col=n.col)
        self.cur_env.set_local(n.cls_name, cls_obj)

    def visit_ExceptionDef(self, n):
        self.cur_env.set_local(n.exc_name, UserExceptionType(n.exc_name))

    def visit_Raise(self, n):
        try:
            exc_obj = self.cur_env.get(n.exc_type_name)
        except ImporException as e:
            if not e.lineno:
                e.lineno, e.col, e.filename = n.lineno, n.col, self.filename
            raise
        if not isinstance(exc_obj, UserExceptionType):
            raise ImporException("RaiseError", f"{n.exc_type_name} 不是用户自定义异常类型", n.lineno, col=n.col)
        msg_val = str(self.visit(n.msg_expr))
        cause = self.visit(n.cause_expr) if n.cause_expr is not None else None
        exc = ImporException(exc_obj.name, msg_val, n.lineno, cause=cause)
        exc.stack = list(self.call_stack)  # 抛出点完整调用栈快照
        exc._stack_kind = "snapshot"
        raise exc

    def visit_AssertNode(self, n):
        # assert 表达式：条件为假抛 AssertionError（可被 try/catch 捕获）
        # 记下跑了多少条 assert，impor test 输出每文件统计要用
        self.assert_count += 1
        val = self.visit(n.cond)
        if not val:
            raise ImporException("AssertionError", "断言失败", n.lineno, col=n.col)

    def visit_BindingPattern(self, n):
        # 模式本身不求值（绑定语义在 visit_MatchNode 处理）；此处仅为分发完整
        return None

    def visit_AdtPattern(self, n):
        return None

    def visit_MatchNode(self, n):
        subj = self.visit(n.subject)
        for pattern, body in n.cases:
            if isinstance(pattern, AdtPattern):
                if not isinstance(subj, dict) or subj.get("__adt") != pattern.tag:
                    continue
                for bind, fname in zip(pattern.fields, pattern.field_names):
                    if bind:
                        self.cur_env.set_local(bind, subj.get(fname))
                for s in body:
                    self._exec_stmt(s)
                return None
            if isinstance(pattern, BindingPattern):
                if pattern.name is not None:
                    self.cur_env.set_local(pattern.name, subj)
                for s in body:
                    self._exec_stmt(s)
                return None
            pat_val = self.visit(pattern)
            if subj == pat_val:
                for s in body:
                    self._exec_stmt(s)
                return None
        if n.elseb is not None:
            for s in n.elseb:
                self._exec_stmt(s)
        return None


# ---------------- 工具函数 ----------------
def os_getcwd():
    import os
    return os.getcwd()


def strip_header(src, strict=False, warn=False):
    """去掉文件头标记，返回可解析的代码体。

    - 有头部：剥离后返回；
    - 无头部：strict=True 时抛 FormatError（旧行为）；否则原样返回，
      warn=True 时向 stderr 输出一条提示（头部自 v2.3 起为可选）。
    """
    HEADER_MARK = 'important<<DAY<<english("English"):'
    stripped = src.lstrip()
    if stripped.startswith(HEADER_MARK):
        return stripped[len(HEADER_MARK):]
    if strict:
        raise ImporException("FormatError", f"缺少头部标记 {HEADER_MARK}")
    if warn and os.environ.get("IMPOR_HEADER_HINT", "").strip() in ("1", "true", "yes", "on"):
        # 头部标记从 2.3.1 起就只是个可选的版本标记，默认不再对每个新文件打提示，
        # 想要旧行为把 IMPOR_HEADER_HINT 设成 1。版本标记现在放 impor.toml。
        import sys as _sys
        print('Impor 提示: 未找到可选的头部标记 important<<DAY<<english("English"):'
              '（不影响运行；已不再推荐写进源码，版本信息请放 impor.toml）', file=_sys.stderr)
    return stripped


def _iter_ast_nodes(obj):
    """广度遍历 AST：只用于一次性规范化，遇到列表/元组/带 __dict__ 的节点就下沉。"""
    if isinstance(obj, (list, tuple)):
        for x in obj:
            for n in _iter_ast_nodes(x):
                yield n
    elif hasattr(obj, "__dict__"):
        yield obj
        for v in list(vars(obj).values()):
            for n in _iter_ast_nodes(v):
                yield n


def _normalize_method_self(root):
    """5.17.2：把「显式写 self」规范化掉——所有后端都按「self 不是实参」编译。

    此前解释器/ctrans 都把 self 当成第 0 个形参：`c.add(1, 2)` 在解释器里报
    "需要 3 个参数"，在 C 后端里悄悄变成 self=1、a=2、b 空（结果 2，rc=0）。
    在这里一次性摘掉，后端只看到用户真正写的参数；`self` 仍由调用时绑定进环境。
    """
    for node in _iter_ast_nodes(root):
        if node.__class__.__name__ != "ClassDef":
            continue
        for st in list(getattr(node, "body", []) or []):
            if st.__class__.__name__ != "Def":
                continue
            ps = list(getattr(st, "params", []) or [])
            if ps and ps[0] in ("self", "this", "cls"):
                st.params = ps[1:]
                pt = list(getattr(st, "param_types", []) or [])
                if pt:
                    st.param_types = pt[1:]


def parse_source(body, filename=None):
    """把代码体解析成 AST；filename 用于语法错误定位。"""
    tokens = tokenize(body)
    ast = Parser(tokens, filename).program()
    _normalize_method_self(ast)
    return ast
