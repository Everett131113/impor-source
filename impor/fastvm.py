"""Impor 快速循环虚拟机（纯 Python 侧的装载器 + 代码生成）

第二轮加速：解释器在编译快速计划时，如果发现循环体是纯算术（没有字符串、没有
`/ %`），就不生成 Python 源码，而是把这段循环翻成一张指令表，交给
impor/fastvm.c 编出来的 DLL 一次跑完 N 圈。循环体里 `x = add(t, k)` 这类
「纯算术小函数」会被就地内联成同样的指令，不再付一次 Python 调用。

5.17.8（VM v2）新增两件事，对应两个实测缺口：
  - 比较 + 条件跳转 → 循环体里带 `if` 也能下沉（此前 2971 ms，与树遍历相同）；
  - 整型数组缓冲 → `a[i]` 读写直接在 C 里做（此前 27 s，同样零加速）。
    Python 侧在跑之前把 list 拷进一块 int64 连续缓冲，跑完拷回去；
    越界时把出错指令交回来，按 visit_IndexGet 的同一句文案抛 IndexError。

几条硬约束（都为了「功能一个字没改」）：
  - DLL 只在首次使用时编译一次，缓存在 ~/.impor/fastvm/ 下；编译失败、加载失败、
    机器没装编译器，一律返回 None，调用方无缝退回现有 Python 快速路径；
  - 溢出语义照旧：C 侧停在出错的那条指令上，把下标交回来，Python 侧用当初那个
    表达式节点的行号/列号抛 E1012（文案、码位与树遍历完全相同）；出错指令在
    被内联的函数里时，还会补一帧 ``-> 函数名（第 N 行）``，与 _fast_def 一致；
  - 退出后循环变量的值与 while/for 版本一致；
  - 只接计数循环（`while i < N { …; i = i + 1 }` 与 `for i in range(N)`）。
"""

import ctypes
import os
import subprocess
import threading

__all__ = ["available", "Program", "build_program", "compile_loop", "cached_dir"]

VM_VERSION = 2

OP_MOV_IMM = 0
OP_MOV_REG = 1
OP_ADD = 2
OP_SUB = 3
OP_MUL = 4
OP_LT = 5
OP_LE = 6
OP_GT = 7
OP_GE = 8
OP_EQ = 9
OP_NE = 10
OP_JMP = 11
OP_JZ = 12
OP_LOAD = 13
OP_STORE = 14

_BINOPS = {"+": OP_ADD, "-": OP_SUB, "*": OP_MUL}
_CMPOPS = {"<": OP_LT, "<=": OP_LE, ">": OP_GT, ">=": OP_GE,
           "==": OP_EQ, "!=": OP_NE}

_lock = threading.Lock()
_lib = None
_failed = False


class _Ins(ctypes.Structure):
    _fields_ = [("op", ctypes.c_int32),
                ("dst", ctypes.c_int32),
                ("s1", ctypes.c_int32),
                ("s2", ctypes.c_int32)]


def cached_dir():
    base = os.environ.get("IMPOR_HOME") or os.path.join(os.path.expanduser("~"), ".impor")
    return base


def _cache_dir():
    return os.path.join(cached_dir(), "fastvm")


def _dll_name():
    return ("fastvm64_%d.dll" if os.name == "nt" else "fastvm64_%d.so") % VM_VERSION


def _build_dll():
    """拿出可用的共享库路径（必要时编译一次）；失败返回 None（不抛异常）。

    注意：`from . import cli` 本身要 220 ms（cli 的模块级 import 很重），
    所以只在「确实需要编译」时才拉它，日常走缓存这条路完全不碰 cli。
    """
    src = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fastvm.c")
    if not os.path.isfile(src):
        return None
    out_dir = _cache_dir()
    out = os.path.join(out_dir, _dll_name())
    try:
        if os.path.isfile(out) and os.path.getmtime(out) >= os.path.getmtime(src):
            return out
    except OSError:
        pass

    from . import cli
    try:
        os.makedirs(out_dir, exist_ok=True)
    except OSError:
        return None
    cc, kind, opt = cli._resolve_build_cc(None, cli._find_tcc(), 3)
    if not cc:
        return None
    cmd = cli._cc_build_cmd(cc, kind, src, out, opt, lib=True)
    try:
        # 编译器在中文 Windows 下吐 GBK，按字节收，免得编码异常毁掉整次装载
        p = subprocess.run(cmd, capture_output=True, timeout=90, env=cli._cc_env(cc))
    except Exception:
        return None
    if p.returncode != 0 or not os.path.isfile(out):
        return None
    return out


def available():
    """返回已装载的 DLL 句柄；不可用返回 None（结果缓存，失败只试一次）。

    设 `IMPOR_NO_FASTVM=1` 可以整段关掉这条加速，退回纯 Python 快速计划
    （排查「到底是不是虚拟机的问题」时用）。
    """
    global _lib, _failed
    if _lib is not None:
        return _lib
    if _failed:
        return None
    if os.environ.get("IMPOR_NO_FASTVM"):
        _failed = True
        return None
    with _lock:
        if _lib is not None:
            return _lib
        if _failed:
            return None
        try:
            path = _build_dll()
            if not path:
                _failed = True
                return None
            lib = ctypes.CDLL(path)
            lib.fastvm_version.restype = ctypes.c_int
            lib.fastvm_run.restype = ctypes.c_int
            lib.fastvm_run.argtypes = [
                ctypes.POINTER(ctypes.c_int64), ctypes.c_int32,
                ctypes.POINTER(_Ins), ctypes.c_int32,
                ctypes.POINTER(ctypes.c_int64), ctypes.c_int32,
                ctypes.POINTER(ctypes.c_int64), ctypes.POINTER(ctypes.c_int32),
                ctypes.c_int32,
                ctypes.c_int32, ctypes.c_int64, ctypes.c_int64, ctypes.c_int32,
                ctypes.POINTER(ctypes.c_int64), ctypes.POINTER(ctypes.c_int32),
            ]
            if lib.fastvm_version() != VM_VERSION:
                _failed = True
                return None
            _lib = lib
            return lib
        except Exception:
            _failed = True
            return None


class Program(object):
    """一段编译好的循环：寄存器布局 + 指令表 + 每条指令的出错位置。"""

    __slots__ = ("code", "imm", "nregs", "lv", "step", "names", "nodes", "arrs",
                 "_ct_code", "_ct_imm")

    def __init__(self, code, imm, nregs, lv, step, names, nodes, arrs=()):
        self.code = code          # list[(op, dst, s1, s2)]，寄存器下标全是绝对值
        self.imm = imm            # list[int] 立即数池
        self.nregs = nregs
        self.lv = lv              # 循环变量所在的寄存器
        self.step = step          # 1 / -1
        self.names = names        # 寄存器下标 -> Impor 变量名（只含真变量，临时量不在内）
        self.nodes = nodes        # 指令下标 -> (表达式节点, 调用帧信息或 None)
        self.arrs = arrs          # 数组名（下标即 VM 里的数组号）
        self._ct_code = None
        self._ct_imm = None

    # ---- 运行时 -------------------------------------------------------
    def _arrays(self):
        if self._ct_code is None:
            n = len(self.code)
            code = (_Ins * n)()
            for i, (op, dst, s1, s2) in enumerate(self.code):
                code[i].op = op
                code[i].dst = dst
                code[i].s1 = s1
                code[i].s2 = s2
            self._ct_code = code
            m = max(1, len(self.imm))
            imm = (ctypes.c_int64 * m)()
            for i, v in enumerate(self.imm):
                imm[i] = v
            self._ct_imm = imm
        return self._ct_code, self._ct_imm

    def run(self, regs_in, start, stop, arrbuf=None, adesc=None):
        """跑一段。返回 (regs, iters, err_ins, err_kind)；err_ins 为 None 表示跑完。"""
        lib = available()
        if lib is None:
            raise RuntimeError("fastvm unavailable")
        regs = (ctypes.c_int64 * max(1, self.nregs))(*regs_in)
        code, imm = self._arrays()
        iters = ctypes.c_int64(0)
        err = ctypes.c_int32(0)
        if arrbuf is None:
            arrbuf = (ctypes.c_int64 * 1)()
            adesc = (ctypes.c_int32 * 2)()
        rc = lib.fastvm_run(regs, self.nregs, code, len(self.code),
                            imm, len(self.imm), arrbuf, adesc,
                            len(self.arrs), self.lv, start, stop,
                            1 if self.step > 0 else -1,
                            ctypes.byref(iters), ctypes.byref(err))
        return (list(regs), iters.value,
                (None if rc == 0 else rc - 1), err.value)


class _Builder(object):
    """把一段循环体翻成指令表。"""

    def __init__(self, var, names, arrs, cals):
        self.var = var
        self.reg = {v: i for i, v in enumerate(sorted(names))}
        self.arrs = sorted(arrs)
        self.arr_idx = {a: i for i, a in enumerate(self.arrs)}
        self.cals = cals
        self.code = []
        self.imm = []
        self.nodes = []
        self.next = len(self.reg)
        self._zero = None

    # ---- 基础 ---------------------------------------------------------
    def new_reg(self):
        r = self.next
        self.next += 1
        return r

    def emit(self, op, dst=0, s1=0, s2=0, node=None, frame=None):
        self.code.append((op, dst, s1, s2))
        self.nodes.append((node, frame))
        return len(self.code) - 1

    def patch(self, idx, target):
        op, _d, s1, s2 = self.code[idx]
        self.code[idx] = (op, target, s1, s2)

    def imm_reg(self, value, node):
        self.imm.append(value)
        r = self.new_reg()
        self.emit(OP_MOV_IMM, r, len(self.imm) - 1, 0, node)
        return r

    def zero_reg(self):
        if self._zero is None:
            self._zero = self.new_reg()
            self.imm.append(0)
            self.emit(OP_MOV_IMM, self._zero, len(self.imm) - 1, 0)
        return self._zero

    # ---- 表达式 -------------------------------------------------------
    def expr(self, e, vmap, frame):
        """把表达式算进一个寄存器并返回它的下标；不可编译返回 None。"""
        from .interpreter import Num, Var, BinOp, Call, IndexGet

        tp = type(e)
        if tp is Var:
            r = vmap.get(e.name) if vmap else None
            if r is None:
                r = self.reg.get(e.name)
            return r
        if tp is Num:
            if type(e.val) is not int or not (-2 ** 63 <= e.val < 2 ** 63):
                return None
            return self.imm_reg(e.val, e)
        if tp is BinOp:
            op = _BINOPS.get(e.op)
            if op is None:
                return None
            a = self.expr(e.left, vmap, frame)
            b = self.expr(e.right, vmap, frame)
            if a is None or b is None:
                return None
            dst = self.new_reg()
            self.emit(op, dst, a, b, e, frame)
            return dst
        if tp is Call:
            if type(e.callee) is not Var:
                return None
            info = self.cals.get(e.callee.name)
            if info is None or len(info["params"]) != len(e.args):
                return None
            argregs = []
            for a in e.args:
                r = self.expr(a, vmap, frame)
                if r is None:
                    return None
                argregs.append(r)
            # 内联：形参直接绑到实参寄存器上，失败时能还原出调用帧的局部变量
            pvmap = {p: r for p, r in zip(info["params"], argregs)}
            return self.expr(info["expr"], pvmap,
                             (info["name"], 0, argregs, info["params"]))
        if tp is IndexGet:
            if type(e.container) is not Var:
                return None
            ai = self.arr_idx.get(e.container.name)
            if ai is None:
                return None
            ir = self.expr(e.idx, vmap, frame)
            if ir is None:
                return None
            dst = self.new_reg()
            self.emit(OP_LOAD, dst, ir, ai, e, frame)
            return dst
        return None

    def cond(self, e, vmap):
        """条件：比较直接出 0/1；其它表达式与 0 比较（Python 真值，int 下等价）。"""
        from .interpreter import BinOp

        if type(e) is BinOp and e.op in _CMPOPS:
            a = self.expr(e.left, vmap, None)
            b = self.expr(e.right, vmap, None)
            if a is None or b is None:
                return None
            dst = self.new_reg()
            self.emit(_CMPOPS[e.op], dst, a, b, e, None)
            return dst
        a = self.expr(e, vmap, None)
        if a is None:
            return None
        dst = self.new_reg()
        self.emit(OP_NE, dst, a, self.zero_reg(), e, None)
        return dst

    # ---- 语句 ---------------------------------------------------------
    def stmt(self, st):
        from .interpreter import Assign, IndexSet, If, Var

        tp = type(st)
        if tp is Assign:
            r = self.expr(st.expr, None, None)
            if r is None:
                return False
            tgt = self.reg.get(st.name)
            if tgt is None:
                return False
            if tgt != r:
                self.emit(OP_MOV_REG, tgt, r, 0, st.expr)
            return True
        if tp is IndexSet:
            if type(st.container) is not Var:
                return False
            ai = self.arr_idx.get(st.container.name)
            if ai is None:
                return False
            ir = self.expr(st.idx, None, None)
            if ir is None:
                return False
            vr = self.expr(st.val, None, None)
            if vr is None:
                return False
            self.emit(OP_STORE, ai, ir, vr, st)
            return True
        if tp is If:
            ends = []
            blocks = [(st.cond, st.body)] + list(st.elseifs)
            for c, bd in blocks:
                r = self.cond(c, None)
                if r is None:
                    return False
                jz = self.emit(OP_JZ, 0, r, 0, c)
                for s in bd:
                    if not self.stmt(s):
                        return False
                ends.append(self.emit(OP_JMP, 0, 0, 0))
                self.patch(jz, len(self.code))
            for s in st.elseb:
                if not self.stmt(s):
                    return False
            for e in ends:
                self.patch(e, len(self.code))
            return True
        return False


def build_program(body, var, names, arrs=(), cals=None, step=1, lv=None):
    """把一段循环体翻成 Program；形状不吃就返回 None。

    body  -- 循环体语句（不含增量语句时由调用方自己保证）
    var   -- 循环变量名
    names -- 循环里出现的所有标量变量名（决定寄存器布局）
    arrs  -- 循环里读写的整型数组名
    cals  -- {函数名: {"expr","params","name"}}，循环体里要内联的小函数
    """
    cals = cals or {}
    b = _Builder(var, names, arrs, cals)
    if b.reg.get(var) is None:
        return None
    for st in body:
        if not b.stmt(st):
            return None
    if not b.code:
        return None
    return Program(b.code, b.imm, b.next, b.reg[var],
                   1 if step > 0 else -1,
                   {i: v for v, i in b.reg.items()}, b.nodes, b.arrs)


def compile_cached(node, body, var, names, arrs=(), cals=None, key=None, step=1):
    """带缓存的入口：同一节点、同一批被调函数只翻一次。

    key 里带被调闭包的身份，换一次运行（闭包是新对象）就得重翻，不能沿用旧
    指令表——这里必须「失配就重翻」，早期写成「失配就返回 None」会让同一份
    AST 第二次以后永久退回 Python 路径。
    """
    cache = getattr(node, "_fastvm_prog", None)
    if cache is not None and cache[0] == key:
        return cache[1]
    try:
        prog = build_program(body, var, names, arrs, cals, step)
    except Exception:
        prog = None
    node._fastvm_prog = (key, prog)
    return prog


compile_loop = compile_cached


def prepare_arrays(prog, store):
    """把程序用到的整型数组拷进一块连续缓冲；不是「全 int 的 list」就返回 None。"""
    lists = []
    desc = []
    base = 0
    for name in prog.arrs:
        v = store.get(name)
        if type(v) is not list:
            return None
        for x in v:
            if type(x) is not int or not (-2 ** 63 <= x < 2 ** 63):
                return None
        lists.append((name, v))
        desc.append((base, len(v)))
        base += len(v)
    total = sum(n for _b, n in desc)
    buf = (ctypes.c_int64 * max(1, total))()
    off = 0
    for name, v in lists:
        if v:
            buf[off:off + len(v)] = v
        off += len(v)
    adesc = (ctypes.c_int32 * (2 * max(1, len(desc))))()
    for i, (b, n) in enumerate(desc):
        adesc[2 * i] = b
        adesc[2 * i + 1] = n
    return buf, adesc, lists


def writeback_arrays(buf, desc_lists):
    """把缓冲写回原来的 list 对象（保持同一个 list 身份，别名仍然可见）。"""
    off = 0
    for name, v in desc_lists:
        n = len(v)
        if n:
            v[:] = list(buf[off:off + n])
        off += n