# -*- coding: utf-8 -*-
"""Impor 原生 x64 后端（真 AOT，零外部工具链）。

在三地址 IR（TAC）之上，自己做：
  1. 标量类型推断（让机器码知道 print 操作数是 int/bool/str/none）；
  2. 复用 optc 的 CFG / 活跃分析 / 线性扫描寄存器分配内核；
  3. 把 TAC 直接发射成 x86-64 机器码（含整数转字符串等运行时例程）；
  4. 由 pe64 链接成可在 Windows 直接运行的 PE（.exe）。

不调用任何汇编器/链接器/编译器。能力边界与 optc 一致（标量过程式核心），
本版 print 支持 int/bool/str/none；print 浮点（需 dtoa）编译期干净拒绝。
"""
import os
import struct

from . import optc
from .x64asm import Asm, REG
from .pe64 import link_exe, TEXT_RVA
from .dtoa_rt import DtoaRt, RDATA_STRINGS
from .atod_rt import AtodRt
from .builtin_rt import BuiltinRt, BUILTIN_RDATA, M_DIV_ZERO, M_UNCAUGHT_EXC
from .heap_rt import (HeapRt, HEAP_RDATA, G_SYM, G_SIZE, G_LINE, M_NIL, TAG_RAW,
                      ITER_LIST, ITER_IDX, LIST_LEN, LIST_ELEMS,
                      G_LOS, G_LOS_COUNT, G_LOS_SLOTS, G_TOTAL,
                      MEM_COMMIT_RESERVE, PAGE_READWRITE, MEM_RELEASE,
                      TAG_STR, L1, L2, L3, L4, L5, L6, L7)
from .interpreter import ImporException, parse_source, strip_header
from .ir import IRError, Lit, Instr, IRFunction

# 原生后端可映射的内建函数
NATIVE_BUILTINS = frozenset(
    {"len", "int", "str", "ord", "chr", "div", "range", "cstr_to_str",
     # 5.10.0：自举工具链系统内建（文件/进程/参数）
     "exit", "args", "to_num", "to_str", "strcut", "exedir", "fileexists",
     "filemv", "fileread", "filewrite", "filewritebytes", "system", "str_eq",
     "type", "type_of", "max", "min", "copy", "map", "filter",
     "__module__", "ffi_open", "ffi_call"})

# 诊断导出（infer_types 内部描述，仅供调试脚本读取）
_INFER_DBG = {}
# 原生后端在标量之外额外支持的容器/堆指令（运行时见 heap_rt）
NATIVE_CONTAINER_OPS = frozenset({
    "LIST", "DICT", "INDEX", "SETINDEX", "CALLMETHOD", "ITER", "ITER_NEXT",
    "TOSTR", "CONCAT"})
NATIVE_SUPPORTED_OPS = optc.SUPPORTED_OPS | NATIVE_CONTAINER_OPS | {
    "NEW", "GETATTR", "SETATTR", "SUPERCALL",
    "TRY_BEGIN", "TRY_END", "CATCH_BEGIN", "ERR_MATCH", "CATCH_END",
    "TRY_CLOSE", "RAISE", "WITH_ENTER", "WITH_FINISH",
    "MKCLOSURE", "CAPGET", "CALLVAL"}
# 异常处理：静态 handler 栈。
# 每条记录 4 个 qword（rsp、rbp、catch 地址、finally 地址）+ 6 个保留寄存器快照
# + 4 个空闲位 = 80 字节。保留寄存器也必须记：跨帧展开时被调函数的收尾（pop 保留
# 寄存器）会被跳过，不还原的话 try 所在帧的分配寄存器里全是内层函数的值。
EXC_REC = 80
EXC_MAX = 48
EXC_STACK_BYTES = EXC_REC * EXC_MAX
# 每个内建字符串结果缓冲的固定字节数
STRBUF_SIZE = 32
# 5.8.0：常量 ffi_call 的参数量如需暂存区（8 个 8 字节槽）与单个宽字符缓冲字节数
# （260 个 UTF-16 码元，够覆盖 Win32 常用路径/文本上限）
FFI_TMP_SIZE = 64
FFI_WBUF_SIZE = 520
# 宽字符返回值转 UTF-8 的缓冲：260 个码元最多 780 字节，留到 1024
FFI_RET_BUF = 1024
# 宽字符转换调用要用的两个栈参数（[rsp+32]/[rsp+40]）与暂存区之间的间隙
FFI_GAP = 16

# 模块级全局变量存储区（可写 .data，独立于 GC 的 __gc_globals）
MOD_G_SYM = "__mod_globals"

# 5.10.0 系统内建（文件/进程/目录）：需要栈上的宽字符工作区
SYS_WIDE_BUILTINS = frozenset(
    {"fileexists", "filemv", "fileread", "filewrite", "filewritebytes",
     "exedir", "args"})
SYS_TMP_BYTES = 64          # 通用暂存（8 个 8 字节槽）
SYS_WBUF_BYTES = FFI_WBUF_SIZE  # 单个宽字符缓冲（与 FFI 同宽，520）


def _sys_wbuf_count(callee):
    """单个系统内建调用点需要的宽字符缓冲个数（每个可容纳 260 个 UTF-16 码元）。"""
    if callee == "filemv":
        return 2
    if callee == "exedir":
        # 第一个存 UTF-16 模块路径，第二个存转回的 UTF-8 目录
        return 2
    return 1


# system 内建：CreateProcessW 走 cmd.exe，命令行宽前缀（不含 NUL，运行时拼接用户命令）
# 用 /S 并在用户命令外整体包一对引号：/S 让 cmd 只剥这层外层引号、保留命令内部引号，
# 避免含引号命令（"path\cc64.bat" out.c -o "out.exe"）被 cmd 误剥首尾引号。
SYS_CMD_PREFIX = "__sys_cmd_prefix"
SYS_RDATA = {
    SYS_CMD_PREFIX: "cmd.exe /S /c ".encode("utf-16-le"),
}

# 常量解析的「解析不出」哨兵（5.8.0 ffi_call 烘焙用）
_FFI_UNKNOWN = object()

# optc 的 R0..R5（线性扫描编号）-> 真实 x64 保留寄存器编号
# 全部选非易失寄存器，函数 prologue 统一保存，跨调用天然安全。
REAL_REGS = [REG["rbx"], REG["r12"], REG["r13"],
             REG["r14"], REG["r15"], REG["rdi"]]
# 临时/scratch 寄存器（非保留，调用约定易失）
T_RAX, T_RCX, T_RDX, T_R8, T_R9, T_R10, T_R11 = (
    REG["rax"], REG["rcx"], REG["rdx"], REG["r8"],
    REG["r9"], REG["r10"], REG["r11"])
T_RBX = REG["rbx"]

# 6 个保留寄存器在 prologue 的 push 顺序（与 REAL_REGS 对应）
PUSH_REGS = list(REAL_REGS)
PUSH_BYTES = 8 * len(PUSH_REGS)          # 48

# SSE2 scratch XMM（调用约定易失，浮点运算临时用）
XMM0, XMM1, XMM2 = 0, 1, 2
XMM5 = 5  # 调用约定中不承载参数的易失 xmm，用作浮点栈参数临时

# 类型字符串
T_INT, T_FLOAT, T_BOOL, T_STR, T_NONE, T_UNKNOWN, T_LIST, T_DICT = (
    "int", "float", "bool", "str", "none", "unknown", "list", "dict")

_CMP_OPS = frozenset({"==", "!=", "<", ">", "<=", ">="})


def _lit_type(v):
    if isinstance(v, bool):
        return T_BOOL
    if isinstance(v, int):
        return T_INT
    if isinstance(v, float):
        return T_FLOAT
    if isinstance(v, str):
        return T_STR
    if v is None:
        return T_NONE
    return T_UNKNOWN


def _merge(a, b):
    if a == b:
        return a
    if a == T_UNKNOWN:
        return b
    if b == T_UNKNOWN:
        return a
    if {a, b} == {T_INT, T_FLOAT}:
        return T_FLOAT
    return T_UNKNOWN


def _bin_type(op, tx, ty):
    if op in _CMP_OPS:
        return T_BOOL
    if op == "+" and tx == T_STR and ty == T_STR:
        return T_STR
    # list + list = 拼接（结果仍是 list）。
    if op == "+" and tx == T_LIST and ty == T_LIST:
        return T_LIST
    if op == "*" and ((tx == T_LIST and ty in (T_INT, T_UNKNOWN))
                      or (ty == T_LIST and tx in (T_INT, T_UNKNOWN))):
        return T_LIST
    if op == "*" and ((tx == T_STR and ty in (T_INT, T_UNKNOWN))
                      or (ty == T_STR and tx in (T_INT, T_UNKNOWN))):
        return T_STR
    if op == "/":
        return T_FLOAT
    if op in ("//", "%"):
        if tx == T_INT and ty == T_INT:
            return T_INT
        if tx == T_UNKNOWN or ty == T_UNKNOWN:
            return T_UNKNOWN
        return T_FLOAT
    if op in ("+", "-", "*"):
        if tx == T_STR or ty == T_STR:
            return T_UNKNOWN
        if tx == T_INT and ty == T_INT:
            return T_INT
        if tx == T_UNKNOWN or ty == T_UNKNOWN:
            return T_UNKNOWN
        return T_FLOAT
    if op in ("&", "|", "^", "<<", ">>"):
        return T_INT
    return T_UNKNOWN


def _builtin_ret_type(name):
    # len/int/ord/div 返回整数；str/chr/cstr_to_str 返回字符串；range 返回列表
    if name in ("len", "int", "ord", "div", "system", "to_num"):
        return T_INT
    if name in ("str", "chr", "cstr_to_str", "exedir", "fileread", "to_str",
                "strcut", "type"):
        return T_STR
    if name in ("range", "map", "filter"):
        # map/filter 一律返回列表（元素类型未知，打印走运行期动态分支）
        return T_LIST
    if name in ("fileexists",):
        return T_BOOL
    if name in ("filemv", "filewrite", "filewritebytes"):
        return T_BOOL
    if name == "args":
        return T_LIST
    # to_num 运行期可能返回 int 或 float，由专用发射逻辑处理；exit 不返回
    return T_UNKNOWN


def inline_enum_constants(module):
    """把无载荷枚举成员（编译期整型常量）的引用内联为字面量。

    枚举在 parser 里脱糖为 __main__ 的全局 `__enum_类型_成员 = Num`，
    但 native64 没有跨函数的全局变量槽（变量按函数局部栈/寄存器分配），
    独立函数无法访问 __main__ 帧里的枚举值。枚举值本就是编译期常量，
    故从 main 提取常量映射，把所有【使用位置】上的枚举名替换为 Lit。
    """
    consts = {}
    for ins in module.main.body:
        if (ins.op == "STORE" and ins.args[0].startswith("__enum_")
                and ins.args[1] == "global"
                and isinstance(ins.args[2], Lit)):
            consts[ins.args[0]] = ins.args[2].value
    if not consts:
        return

    def rewrite(ins):
        dst, _ = optc._analyze(ins)
        newargs = []
        changed = False
        for x in ins.args:
            if isinstance(x, str) and x in consts and x != dst:
                newargs.append(Lit(consts[x]))
                changed = True
            else:
                newargs.append(x)
        return Instr(ins.op, newargs, ins.lineno) if changed else ins

    for fn in [module.main] + list(module.funcs):
        fn.body = [rewrite(ins) for ins in fn.body]


# 单态化：类型 -> 函数名后缀
_SPEC_SUFFIX = {
    T_INT: "i", T_FLOAT: "f", T_STR: "s", T_BOOL: "b",
    T_LIST: "l", T_DICT: "d", T_NONE: "n", T_UNKNOWN: "u"}


def _spec_name(base, sig):
    suf = "".join(_SPEC_SUFFIX.get(t, "u") for t in sig)
    return "%s__%s" % (base, suf)


def _site_arg_type(x, env):
    if isinstance(x, Lit):
        return _lit_type(x.value)
    if isinstance(x, str):
        if x in optc.KNOWN_GLOBALS:
            return _lit_type(optc.KNOWN_GLOBALS[x])
        return env.get(x, T_UNKNOWN)
    return T_UNKNOWN


def _map_helper(name, mode):
    """为 map/filter 生成一个纯 IR 辅助函数（含 f 的闭包调用）。

    之前的做法是手写汇编运行时例程，但闭包调用要跨层换环境，寄存器/帧槽
    容易互相踩；改成生成 IR 后，闭包调用直接复用已验证过的 CALLVAL 路径。
    """
    body = []

    def I(op, *args):
        # RETURN 不能标成 synthetic：合成 RETURN 会被当成“函数没有真实返回值”，
        # 调用结果定型为 nil，进而 print(map(...)) 打不出列表。
        body.append(Instr(op, args, 0, synthetic=(op != "RETURN")))

    I("CALL", "t_copy", "copy", "xs")
    if mode == "map":
        I("STORE", "out", "local", "t_copy")
    else:
        I("LIST", "t_empty")
        I("STORE", "out", "local", "t_empty")
    I("CONST", "t_zero", Lit(0))
    I("STORE", "i", "local", "t_zero")
    I("CALL", "t_len", "len", "xs")
    I("STORE", "n", "local", "t_len")
    I("LABEL", "loop")
    I("LOAD", "t_i", "i")
    I("LOAD", "t_n", "n")
    I("BINOP", "t_lt", "<", "t_i", "t_n")
    I("JUMP_IF_FALSE", "t_lt", "end")
    I("LOAD", "t_i2", "i")
    I("INDEX", "t_x", "xs", "t_i2")
    I("CALLVAL", "t_r", "f", "t_x")
    if mode == "map":
        I("LOAD", "t_i3", "i")
        I("SETINDEX", "out", "t_i3", "t_r")
    else:
        I("JUMP_IF_FALSE", "t_r", "keep_end")
        I("CALLMETHOD", "t_ap", "out", Lit("append"), "t_x")
        I("LABEL", "keep_end")
    I("LOAD", "t_i4", "i")
    I("BINOP", "t_inc", "+", "t_i4", Lit(1))
    I("STORE", "i", "update", "t_inc")
    I("JUMP", "loop")
    I("LABEL", "end")
    I("RETURN", "out")
    return IRFunction(name, ["f", "xs"], body, 0)


def rewrite_map_filter(module):
    """把 `map(f, xs)` / `filter(f, xs)` 改写成调用生成的 IR 辅助函数。"""
    used = {}
    for fn in [module.main] + list(module.funcs):
        for idx, ins in enumerate(fn.body):
            if ins.op != "CALL" or len(ins.args) != 4:
                continue
            mode = ins.args[1]
            if mode not in ("map", "filter"):
                continue
            if mode not in used:
                hname = "__n64_%s" % mode
                module.funcs.append(_map_helper(hname, mode))
                used[mode] = hname
            fn.body[idx] = Instr(
                "CALL", (ins.args[0], used[mode], ins.args[2], ins.args[3]),
                ins.lineno, synthetic=getattr(ins, "synthetic", False))


def monomorphize(module):
    """按调用点实参类型为每个用户函数生成特化副本（泛型擦除的静态化）。

    一份共享的泛型函数会被不同类型调用，参数/返回无法用单一静态类型统一，
    调用方与被调方对参数落在 GPR 还是 XMM 的判断会不一致。这里迭代到不动点：
    每轮先 infer_types 拿到当前各调用点实参的准确类型，为新出现的
    (函数, 实参类型签名) 克隆特化函数，并把调用点 callee 指向特化名；
    特化函数内部的调用在下一轮 infer 后继续展开，直到没有新特化。
    最后删除不再被任何调用点引用的原始（未特化）函数。
    """
    originals = {fn.name for fn in [module.main] + list(module.funcs)}
    spec_map = {}        # (base, sig) -> 特化函数名

    for _ in range(12):
        envs, _ = infer_types(module)
        current = [module.main] + list(module.funcs)
        name_set = {fn.name for fn in current}
        base_by_name = {fn.name: fn for fn in current}

        call_sites = []    # (fn, idx, callee, sig)
        new_specs = []
        for fn in current:
            env = envs[fn.name]
            for idx, ins in enumerate(fn.body):
                if ins.op != "CALL" or ins.args[1] in NATIVE_BUILTINS:
                    continue
                callee = ins.args[1]
                sig = tuple(_site_arg_type(x, env) for x in ins.args[2:])
                call_sites.append((fn, idx, callee, sig))
                if (callee in originals and callee in name_set
                        and (callee, sig) not in spec_map):
                    sname = _spec_name(callee, sig)
                    spec_map[(callee, sig)] = sname
                    new_specs.append((callee, sig, sname))

        for base, sig, sname in new_specs:
            src = base_by_name[base]
            clone = IRFunction(
                sname, src.params,
                [Instr(i.op, i.args, i.lineno,
                       synthetic=getattr(i, "synthetic", False))
                 for i in src.body],
                src.lineno, is_main=False, is_method=src.is_method,
                param_types=list(getattr(src, "param_types", []) or []),
                ret_type=getattr(src, "ret_type", "") or "",
                ndefaults=getattr(src, "ndefaults", 0) or 0)
            module.funcs.append(clone)

        for fn, idx, callee, sig in call_sites:
            target = spec_map.get((callee, sig))
            if target is None:
                continue
            ins = fn.body[idx]
            fn.body[idx] = Instr(
                ins.op, (ins.args[0], target) + ins.args[2:], ins.lineno,
                synthetic=getattr(ins, "synthetic", False))

        if not new_specs:
            break

    # 删除不再被任何调用点引用的原始函数（保留 main）
    referenced = set()
    for fn in [module.main] + list(module.funcs):
        for ins in fn.body:
            if ins.op == "CALL":
                referenced.add(ins.args[1])
            elif (ins.op == "MKCLOSURE" and isinstance(ins.args[1], Lit)
                    and isinstance(ins.args[1].value, str)):
                # 函数值（闭包）目标只在 MKCLOSURE 里出现，也属于被引用
                referenced.add(ins.args[1].value)
    module.funcs = [
        fn for fn in module.funcs
        if fn.name in referenced or fn.name not in originals]


# ============================================================
# 类型推断：每个函数建立 变量名 -> 类型，迭代到不动点（含跨函数调用）
# ============================================================
def _scan_ffi_ret(module):
    """5.8.0：从常量形式的 ffi_call 里读出声明的返回类型，供类型推断使用。

    类型推断原本不认识 ffi_call，会把结果当成 T_UNKNOWN，进而让 print 走错分支。
    """
    hints = {}
    for fn in [module.main] + list(module.funcs):
        for ins in fn.body:
            a = ins.args
            if ins.op != "CALL" or len(a) < 2 or a[1] != "ffi_call":
                continue
            if not isinstance(a[0], str):
                continue
            rt = "int"
            if len(a) > 5 and isinstance(a[5], Lit):
                rt = str(a[5].value).strip().lower()
            hints[id(ins)] = T_STR if rt in ("str", "cstr", "char*") else T_INT
    return hints


def infer_types(module, ffi_ret=None):
    order = [module.main] + list(module.funcs)
    envs = {fn.name: {p: T_UNKNOWN for p in fn.params} for fn in order}
    ret = {fn.name: T_UNKNOWN for fn in order}
    names = {fn.name for fn in order}
    fn_by_name = {fn.name: fn for fn in order}
    # 模块级全局变量名（与 NativeEmitter.mod_global_names 同口径）：
    # 函数内引用这些名字时，类型须从 main 帧推断结果取，否则会被当成 unknown，
    # 导致 str+str 拼接结果误判为 unknown、代码生成错误走整数加法。
    mod_global_names = set()
    for _ins in module.main.body:
        if (_ins.op == "STORE" and len(_ins.args) >= 2 and _ins.args[1] == "local"
                and isinstance(_ins.args[0], str)):
            mod_global_names.add(_ins.args[0])
        elif (_ins.op == "CATCH_BEGIN" and len(_ins.args) >= 2
                and _ins.args[1] != "__err"):
            # catch 绑定的异常变量也住在 main 帧里，按模块全局处理
            mod_global_names.add(_ins.args[1])
    # 每个函数自身的局部名集合（参数 + 函数内 STORE local 目标），用于遮蔽
    # 同名模块全局：函数内局部变量即使与全局同名，类型也须从本函数 env 取，
    # 而不是被强制取 main 帧（否则局部 list 类型丢失，返回类型退化为 unknown）。
    local_names = {}
    for _fn in order:
        if _fn.is_main:
            local_names[_fn.name] = set()
            continue
        _names = set(_fn.params)
        for _ins in _fn.body:
            if (_ins.op == "STORE" and len(_ins.args) >= 2
                    and _ins.args[1] == "local"
                    and isinstance(_ins.args[0], str)):
                _names.add(_ins.args[0])
        local_names[_fn.name] = _names
    cur_local = [set()]
    # 模块里的类名（含 clink 改名后的 `__m_mod_Cls`）：这些名字当函数调用就是构造
    class_names = {c.name for c in (getattr(module, "classes", None) or [])}    # lower 会在每个函数末尾无条件补一条合成的 RETURN None（不可达兜底），
    # 记录其下标，推断返回类型时跳过，避免污染真实返回类型。
    synth_ret = set()
    for fn in order:
        body = fn.body
        # 5.10.0：优先用 lower 打的 synthetic 标记识别不可达兜底 RETURN，
        # 不再依赖「必须是最后一条」——SSA 重排后兜底 RETURN 可能落在函数中间
        # （后面跟循环回边），旧的位置检测会漏判，导致 str+none 误并为 unknown。
        for idx, ins in enumerate(body):
            if ins.op == "RETURN" and getattr(ins, "synthetic", False):
                synth_ret.add((fn.name, idx))
        if body:
            last = body[-1]
            if last.op == "RETURN" and not isinstance(last.args[0], str) \
                    and last.args[0].value is None:
                synth_ret.add((fn.name, len(body) - 1))
    # 只有合成兜底 RETURN、没有真实返回值的函数：调用结果一律定型为 nil
    no_value_fns = set()
    for fn in order:
        reals = [i for i, ins in enumerate(fn.body)
                 if ins.op == "RETURN" and (fn.name, i) not in synth_ret]
        if not reals:
            no_value_fns.add(fn.name)

    def operand_type(x, env):
        if isinstance(x, str):
            if x in optc.KNOWN_GLOBALS:
                return _lit_type(optc.KNOWN_GLOBALS[x])
            if x in mod_global_names and x not in cur_local[0]:
                # 模块全局变量：类型在 main 帧推断，跨函数引用时从 main env 取
                return envs[module.main.name].get(x, T_UNKNOWN)
            return env.get(x, T_UNKNOWN)
        return _lit_type(x.value)

    # list 变量 -> (元素类型, 内层元素类型)，支持嵌套 list 的类型传播
    list_desc = {}

    # 函数返回 list 时，其返回值的 (元素类型, 内层类型) 描述，
    # 供调用点把返回 list 的元素类型传播给接收变量（否则索引结果恒为 unknown）。
    ret_desc = {fn.name: (T_UNKNOWN, T_UNKNOWN) for fn in order}

    def _dkey(fnname, name):
        # 模块全局 list 跨函数共享同一描述（在多处 append/读取）；
        # 局部 SSA 临时名（t1/t2/...）按函数隔离，避免跨函数同名污染。
        if name in mod_global_names:
            return ("__G__", name)
        return (fnname, name)

    def merge_desc(fnname, name, et, inner):
        key = _dkey(fnname, name)
        oet, oin = list_desc.get(key, (T_UNKNOWN, T_UNKNOWN))
        net, nin = _merge(oet, et), _merge(oin, inner)
        if (net, nin) != (oet, oin):
            list_desc[key] = (net, nin)
            return True
        return False

    def get_desc(fnname, name):
        return list_desc.get(_dkey(fnname, name), (T_UNKNOWN, T_UNKNOWN))

    def has_desc(fnname, name):
        return _dkey(fnname, name) in list_desc

    # ---- dict 值类型传播：按静态 key 字符串跟踪每个 dict 身份的值类型 ----
    dict_id_of = {}           # 变量 dkey -> dict 身份 token
    dict_val = {}             # token -> {keystr: valtype}
    dict_list_desc = {}      # token -> {keystr: (元素类型, 内层类型)}
    list_elem_did = {}        # list dkey -> 元素 dict token
    ret_did = {}              # 函数名 -> 返回 dict token
    ret_list_elem_did = {}    # 函数名 -> 返回 list 的元素 dict token
    _did_n = [0]

    def _static_str(x):
        if isinstance(x, Lit) and isinstance(x.value, str):
            return x.value
        return None

    def _did_get(fnname, name, create=False):
        key = _dkey(fnname, name)
        if key in dict_id_of:
            return dict_id_of[key]
        if not create:
            return None
        tok = _did_n[0]
        _did_n[0] += 1
        dict_id_of[key] = tok
        dict_val[tok] = {}
        return tok

    def _did_set_name(fnname, name, tok):
        # 把 dict 身份 tok 绑定到变量；若变量已有另一身份，合并两者的值表
        key = _dkey(fnname, name)
        old = dict_id_of.get(key)
        if old is None:
            dict_id_of[key] = tok
            dict_val.setdefault(tok, {})
            return True
        if old == tok:
            return False
        tm = dict_val.get(tok, {})
        for kk, vv in tm.items():
            ov = dict_val[old].get(kk, T_UNKNOWN)
            nv = _merge(ov, vv)
            if nv != ov:
                dict_val[old][kk] = nv
        return True

    def _merge_dval(tok, keystr, vt):
        m = dict_val.setdefault(tok, {})
        ov = m.get(keystr, T_UNKNOWN)
        nv = _merge(ov, vt)
        if nv != ov:
            m[keystr] = nv
            return True
        return False

    def _set_dlist(tok, keystr, et, inner):
        # 记录 dict 中某个 list 值的元素描述，单调合并
        m = dict_list_desc.setdefault(tok, {})
        oet, oin = m.get(keystr, (T_UNKNOWN, T_UNKNOWN))
        net, nin = _merge(oet, et), _merge(oin, inner)
        if (net, nin) != (oet, oin):
            m[keystr] = (net, nin)
            return True
        return False

    def _get_dlist(tok, keystr):
        return dict_list_desc.get(tok, {}).get(
            keystr, (T_UNKNOWN, T_UNKNOWN))

    def _get_dval(fnname, name, keystr):
        if keystr is None:
            return T_UNKNOWN
        tok = _did_get(fnname, name)
        if tok is None:
            return T_UNKNOWN
        return dict_val.get(tok, {}).get(keystr, T_UNKNOWN)

    for _ in range(40):
        changed = False
        for fn in order:
            cur_local[0] = local_names[fn.name]
            env = envs[fn.name]
            for idx, ins in enumerate(fn.body):
                op, a = ins.op, ins.args
                new = None
                if op == "CONST":
                    new = (a[0], _lit_type(a[1].value))
                elif op in ("LOAD", "MOVE"):
                    new = (a[0], operand_type(a[1], env))
                    srcname = a[1]
                    if isinstance(srcname, str) and has_desc(fn.name, srcname):
                        if merge_desc(fn.name, a[0],
                                      *get_desc(fn.name, srcname)):
                            changed = True
                    src_tok = _did_get(fn.name, srcname)
                    if src_tok is not None:
                        if _did_set_name(fn.name, a[0], src_tok):
                            changed = True
                    sle = list_elem_did.get(_dkey(fn.name, srcname))
                    if sle is not None:
                        if list_elem_did.get(_dkey(fn.name, a[0])) != sle:
                            list_elem_did[_dkey(fn.name, a[0])] = sle
                            changed = True
                elif op == "STORE":
                    new = (a[0], operand_type(a[2], env))
                    valname = a[2]
                    if isinstance(valname, str) and has_desc(fn.name, valname):
                        if merge_desc(fn.name, a[0],
                                      *get_desc(fn.name, valname)):
                            changed = True
                    sv_tok = _did_get(fn.name, valname)
                    if sv_tok is not None:
                        if _did_set_name(fn.name, a[0], sv_tok):
                            changed = True
                    svle = list_elem_did.get(_dkey(fn.name, valname))
                    if svle is not None:
                        if list_elem_did.get(_dkey(fn.name, a[0])) != svle:
                            list_elem_did[_dkey(fn.name, a[0])] = svle
                            changed = True
                elif op == "BINOP":
                    new = (a[0], _bin_type(
                        a[1], operand_type(a[2], env),
                        operand_type(a[3], env)))
                elif op == "UNOP":
                    t = operand_type(a[2], env)
                    if a[1] == "not":
                        t = T_BOOL
                    new = (a[0], t)
                elif op == "CATCH_BEGIN":
                    # catch 绑定的异常值按字符串（消息）参与类型推断
                    new = (a[1], T_STR)
                elif op == "ERR_MATCH":
                    new = (a[0], T_BOOL)
                elif op == "CAPGET":
                    new = (a[0], T_UNKNOWN)
                elif op == "MKCLOSURE":
                    new = (a[0], T_UNKNOWN)
                    if merge_desc(fn.name, a[0], T_UNKNOWN, T_UNKNOWN):
                        pass
                elif op == "CALLVAL":
                    new = (a[0], T_UNKNOWN)
                elif op == "WITH_ENTER":
                    # 进入后的绑定值与对象同类（无 __enter__ 时就是对象本身）
                    new = (a[0], operand_type(a[1], env))
                elif op == "CALL":
                    callee = a[1]
                    if ffi_ret and id(ins) in ffi_ret:
                        new = (a[0], ffi_ret[id(ins)])
                    elif callee in NATIVE_BUILTINS:
                        new = (a[0], _builtin_ret_type(callee))
                        if callee == "copy":
                            # copy 的返回类型跟着实参走（列表→列表、字典→字典）
                            new = (a[0], operand_type(a[2], env))
                        if callee == "range":
                            # range 返回整数列表，登记其元素类型为 int
                            if merge_desc(fn.name, a[0], T_INT, T_UNKNOWN):
                                changed = True
                        elif callee == "args":
                            # 命令行参数列表，元素均为字符串
                            if merge_desc(fn.name, a[0], T_STR, T_UNKNOWN):
                                changed = True
                    else:
                        new = (a[0], ret.get(callee, T_UNKNOWN))
                        if callee in class_names:
                            # 类当函数调用（`Cls(1, 2)` 构造）：实例，类型交给类追踪
                            new = (a[0], T_UNKNOWN)                        # 用户函数返回 list：把其返回元素描述传播给接收变量
                        if callee in ret_desc:
                            if merge_desc(fn.name, a[0],
                                          *ret_desc[callee]):
                                changed = True
                        # 用户函数返回 dict / 元素为 dict 的 list：传播身份
                        if callee in ret_did:
                            if _did_set_name(fn.name, a[0], ret_did[callee]):
                                changed = True
                        if callee in ret_list_elem_did:
                            old = list_elem_did.get(_dkey(fn.name, a[0]))
                            nlt = ret_list_elem_did[callee]
                            if old != nlt:
                                list_elem_did[_dkey(fn.name, a[0])] = nlt
                                changed = True
                    # 调用点实参类型 -> 被调用函数参数（前向传播，迭代到不动点）
                    if callee in envs:
                        cparams = fn_by_name[callee].params
                        cenv = envs[callee]
                        for j, argx in enumerate(a[2:]):
                            if j >= len(cparams):
                                break
                            argty = operand_type(argx, env)
                            pname = cparams[j]
                            oldp = cenv.get(pname, T_UNKNOWN)
                            mtp = _merge(oldp, argty)
                            if mtp != oldp:
                                cenv[pname] = mtp
                                changed = True
                            # list 实参的元素描述（list_desc）一并传播给形参，
                            # 否则函数内 list 形参的元素类型恒为 unknown。
                            # 实参描述在调用方作用域，形参落在被调方作用域。
                            if (argty == T_LIST and isinstance(argx, str)
                                    and has_desc(fn.name, argx)):
                                if merge_desc(callee, pname,
                                              *get_desc(fn.name, argx)):
                                    changed = True
                            # dict 实参身份 / 元素为 dict 的 list 实参传播给形参
                            if isinstance(argx, str):
                                atok = _did_get(fn.name, argx)
                                if atok is not None:
                                    if _did_set_name(callee, pname, atok):
                                        changed = True
                                ale = list_elem_did.get(_dkey(fn.name, argx))
                                if ale is not None:
                                    pk = _dkey(callee, pname)
                                    if list_elem_did.get(pk) != ale:
                                        list_elem_did[pk] = ale
                                        changed = True
                elif op == "LIST":
                    new = (a[0], T_LIST)
                    et = T_UNKNOWN
                    inner = T_UNKNOWN
                    for it in a[1:]:
                        et = _merge(et, operand_type(it, env))
                        if isinstance(it, str) and has_desc(fn.name, it):
                            inner = _merge(inner, get_desc(fn.name, it)[0])
                    if merge_desc(fn.name, a[0], et, inner):
                        changed = True
                elif op == "DICT":
                    new = (a[0], T_DICT)
                    dtok = _did_get(fn.name, a[0], create=True)
                    dflat = a[1:]
                    for dj in range(len(dflat) // 2):
                        dk = _static_str(dflat[2 * dj])
                        dv = dflat[2 * dj + 1]
                        if dk is not None:
                            dvt = operand_type(dv, env)
                            if _merge_dval(dtok, dk, dvt):
                                changed = True
                            # 值是 list 变量：记录其元素描述，供取出时传播
                            if dvt == T_LIST and isinstance(dv, str) \
                                    and has_desc(fn.name, dv):
                                if _set_dlist(dtok, dk,
                                              *get_desc(fn.name, dv)):
                                    changed = True
                elif op == "SETINDEX":
                    container, sidx, sval = a[0], a[1], a[2]
                    sk = _static_str(sidx)
                    stok = _did_get(fn.name, container)
                    if sk is not None and stok is not None:
                        svt = operand_type(sval, env)
                        if _merge_dval(stok, sk, svt):
                            changed = True
                        if svt == T_LIST and isinstance(sval, str) \
                                and has_desc(fn.name, sval):
                            if _set_dlist(stok, sk,
                                          *get_desc(fn.name, sval)):
                                changed = True
                elif op == "INDEX":
                    base = a[1]
                    bty = operand_type(base, env)
                    if bty == T_STR:
                        # 字符串下标返回单字符字符串
                        new = (a[0], T_STR)
                    elif bty == T_DICT:
                        # 按静态 key 查该 dict 已记录的值类型
                        dkey_str = _static_str(a[2])
                        dvtype = _get_dval(fn.name, base, dkey_str)
                        new = (a[0], dvtype)
                        # 取出的值是 list：把记录的元素描述传播给接收变量
                        if dvtype == T_LIST:
                            dtok2 = _did_get(fn.name, base)
                            if dtok2 is not None and dkey_str is not None:
                                dlet, dnin = _get_dlist(dtok2, dkey_str)
                                if merge_desc(fn.name, a[0], dlet, dnin):
                                    changed = True
                    else:
                        if isinstance(base, str):
                            et, inner = get_desc(fn.name, base)
                        else:
                            et, inner = T_UNKNOWN, T_UNKNOWN
                        new = (a[0], et)
                        if et == T_LIST:
                            # 取出的元素本身是 list，其元素类型 = 内层类型
                            if merge_desc(fn.name, a[0],
                                          inner, T_UNKNOWN):
                                changed = True
                        if et == T_DICT and isinstance(base, str):
                            # list 元素是 dict：继承元素 dict 身份
                            ltok = list_elem_did.get(_dkey(fn.name, base))
                            if ltok is not None:
                                if _did_set_name(fn.name, a[0], ltok):
                                    changed = True
                elif op == "CALLMETHOD":
                    obj, mname = a[1], a[2].value
                    if mname == "append":
                        new = (a[0], T_NONE)
                        et = operand_type(a[3], env) if len(a) > 3 \
                            else T_UNKNOWN
                        nin = T_UNKNOWN
                        # 嵌套 list：append 一个 list 时，把它的元素类型作为内层描述，
                        # 否则 rows->f2->字符串 这类两层 list 的内层类型会丢失。
                        if (et == T_LIST and len(a) > 3
                                and isinstance(a[3], str)
                                and has_desc(fn.name, a[3])):
                            nin = get_desc(fn.name, a[3])[0]
                        if merge_desc(fn.name, obj, et, nin):
                            changed = True
                        # append 一个 dict：记录 list 元素 dict 身份
                        if et == T_DICT and len(a) > 3:
                            src_tok = _did_get(fn.name, a[3])
                            if src_tok is not None:
                                old = list_elem_did.get(_dkey(fn.name, obj))
                                if old != src_tok:
                                    list_elem_did[_dkey(fn.name, obj)] = src_tok
                                    changed = True
                elif op == "ITER":
                    # 迭代器变量继承源 list 的元素描述
                    src = a[1]
                    if isinstance(src, str) and has_desc(fn.name, src):
                        if merge_desc(fn.name, a[0],
                                      *get_desc(fn.name, src)):
                            changed = True
                elif op == "ITER_NEXT":
                    # 取出的元素类型 = 迭代器（即源 list）的元素类型
                    itv = a[1]
                    et = get_desc(fn.name, itv)[0] if (
                        isinstance(itv, str) and has_desc(fn.name, itv)) \
                        else T_UNKNOWN
                    new = (a[0], et)
                if new is not None:
                    nm, ty = new
                    old = env.get(nm, T_UNKNOWN)
                    mt = _merge(old, ty)
                    if mt != old:
                        env[nm] = mt
                        changed = True
                if op == "RETURN" and (fn.name, idx) in synth_ret:
                    # 只有编译器补的隐式返回：函数没有真实返回值 → 定型为 nil
                    if ret[fn.name] == T_UNKNOWN and fn.name in no_value_fns:
                        ret[fn.name] = T_NONE
                        changed = True
                if op == "RETURN" and (fn.name, idx) not in synth_ret:
                    ty = operand_type(a[0], env)
                    mt = _merge(ret[fn.name], ty)
                    if mt != ret[fn.name]:
                        ret[fn.name] = mt
                        changed = True
                    # 返回 list 变量：把其元素描述累积到函数级 ret_desc
                    if (isinstance(a[0], str) and ty == T_LIST
                            and has_desc(fn.name, a[0])):
                        et0, in0 = ret_desc[fn.name]
                        let0, lin0 = get_desc(fn.name, a[0])
                        net0, nin0 = _merge(et0, let0), _merge(in0, lin0)
                        if (net0, nin0) != (et0, in0):
                            ret_desc[fn.name] = (net0, nin0)
                            changed = True
                    # 返回 dict / 元素为 dict 的 list：记录身份供调用点继承
                    rt_tok = _did_get(fn.name, a[0])
                    if ty == T_DICT and rt_tok is not None:
                        if ret_did.get(fn.name) != rt_tok:
                            ret_did[fn.name] = rt_tok
                            changed = True
                    if ty == T_LIST:
                        le_tok = list_elem_did.get(_dkey(fn.name, a[0]))
                        if le_tok is not None and \
                                ret_list_elem_did.get(fn.name) != le_tok:
                            ret_list_elem_did[fn.name] = le_tok
                            changed = True
        if not changed:
            break

    global _INFER_DBG
    _INFER_DBG = {
        "ret_desc": ret_desc, "list_desc": list_desc,
        "dict_id_of": dict_id_of, "dict_val": dict_val,
        "dict_list_desc": dict_list_desc,
        "list_elem_did": list_elem_did, "ret_did": ret_did,
        "ret_list_elem_did": ret_list_elem_did}
    return envs, ret


# ============================================================
# 字符串池：去重收集 rdata 字符串（统一加 \0，供 strlen 与 WriteFile 使用）
# ============================================================
class StringPool:
    def __init__(self):
        self._bytes = {}
        self.data = {}
        self.n = 0

    def get(self, s):
        b = s.encode("utf-8") + b"\0"
        if b in self._bytes:
            return self._bytes[b]
        sym = "__str%d" % self.n
        self.n += 1
        self._bytes[b] = sym
        # 5.10.0 末尾附加 8 字节码点缓存槽（初始 0），供 strcut 惰性建表，
        # 与 gc_alloc 动态字符串的槽布局保持一致。
        self.data[sym] = b + b"\0" * 8
        return sym


class FloatPool:
    """浮点常量池：按 64 位 bits 去重，rdata 存 8 字节原始 double。"""

    def __init__(self):
        self._bits = {}
        self.data = {}
        self.n = 0

    def get(self, v):
        bits = struct.unpack("<Q", struct.pack("<d", v))[0]
        if bits in self._bits:
            return self._bits[bits]
        sym = "__flt%d" % self.n
        self.n += 1
        self._bits[bits] = sym
        self.data[sym] = struct.pack("<Q", bits)
        return sym


# 比较运算符 -> setcc 条件助记符（整数 CMP：有符号条件码）
_CMP_CC = {"==": "je", "!=": "jne", "<": "jl",
           ">": "jg", "<=": "jle", ">=": "jge"}
# 浮点 comisd：结果由 CF/ZF 表达，用无符号条件码
_FP_CMP_CC = {"==": "je", "!=": "jne", "<": "jb",
              ">": "ja", "<=": "jbe", ">=": "jae"}


def _align16(v):
    return (v + 15) & ~15


def _spill_disp(k):
    # rbp 之下先有 6 个保留寄存器（48 字节），再排 spill 槽
    return -(PUSH_BYTES + 8 * (k + 1))


class NativeEmitter:
    def __init__(self, module, target="win"):
        self.module = module
        self.target = target
        self.asm = Asm()
        self.pool = StringPool()
        self.fpool = FloatPool()
        inline_enum_constants(module)
        rewrite_map_filter(module)
        monomorphize(module)
        # 类系统：字段表、方法表、合成的"字段初始化"函数，都要在类型推断前挂进 module.funcs
        self.class_info = {}    # 类名 -> {"fields": [...], "methods": {名: 发射名}, "base": 基类名}
        self.fn_class = {}      # 方法发射名 -> 类名
        self.method_retcls = {}  # 方法发射名 -> 返回的类名（能静态确定时）
        self._register_classes(module)
        self.envs, self.ret = infer_types(module, _scan_ffi_ret(module))
        self.order = [module.main] + list(module.funcs)
        self.objcls = {}        # 函数名 -> {SSA 名 -> 类名}
        self.fnset = {fn.name for fn in self.order}
        # 每个函数编译期分配结果
        self.info = {}
        # 每个函数帧底的调用区大小（shadow32 + 栈参数，16 对齐）
        self.call_area = {}
        # 内建字符串结果缓冲：(函数名, 指令下标) -> 缓冲编号；每函数计数
        self.strbuf_map = {}
        self.strbuf_count = {}
        self._bool_n = 0
        self._b_n = 0
        self.rbp = REG["rbp"]
        # 5.8.0：常量 ffi_call 烘焙（编译期确定 DLL/函数/参数，发 Win64 调用）
        self.ffi_desc = {}      # id(Instr) -> 描述字典
        self.ffi_skip = set()   # 被烘焙吃掉的 LIST/CONST 指令 id（不再发射）
        self.ffi_imports = {}   # dll(小写) -> [函数名, ...]（保序去重）
        self.ffi_str_count = {}  # 函数名 -> 该函数需要的宽字符缓冲个数
        # 5.10.0：ffi 返回 str/cstr（且已改调 W 版）时的 UTF-8 回写缓冲
        self.ffi_ret_map = {}    # (函数名, 指令下标) -> 缓冲编号
        self.ffi_ret_count = {}
        # 5.10.0：系统内建调用点 -> 宽字符缓冲起始索引；每函数宽字符缓冲总数
        self.sys_wbuf_map = {}
        self.sys_wbuf_count = {}
        # 模块级全局变量：统一放 __mod_globals 区，每个变量一个 8 字节槽（int/ptr/str/float 同宽）
        self.mod_global_names = set()
        for _ins in module.main.body:
            if (_ins.op == "STORE" and len(_ins.args) >= 2 and _ins.args[1] == "local"
                    and isinstance(_ins.args[0], str)):
                self.mod_global_names.add(_ins.args[0])
            elif (_ins.op == "CATCH_BEGIN" and len(_ins.args) >= 2
                    and _ins.args[1] != "__err"):
                self.mod_global_names.add(_ins.args[1])
        self.global_slot = {name: k for k, name in enumerate(sorted(self.mod_global_names))}
        # 模块全局变量的类型：取 main 帧推断结果，供所有函数查询
        main_env = self.envs[module.main.name]
        self.global_type = {name: main_env.get(name, T_UNKNOWN)
                           for name in self.mod_global_names}
    # ---------- 类系统：字段表 / 方法表 ----------
    def _register_classes(self, module):
        """把 IRClass 摊成可直接发射的形状：

        - 字段按"基类字段在前、本类字段按类体出现顺序"编号，实例就是元素为此数
          的列表（借 GC 的 list 遍历，不需要新增 tag 和标记逻辑）；
        - 方法名统一改写成 `类$方法`，避免与全局函数撞名，也避免两个类同名方法互抢；
        - 类体的 `set self.x = ...` 合成一个 `类$fields(self)` 函数，NEW 时先跑它。
        """
        for cls in module.classes:
            base = self.class_info.get(cls.base) if cls.base else None
            fields = list(base["fields"]) if base else []
            for ins in cls.field_body:
                if ins.op == "SETATTR" and len(ins.args) >= 2 \
                        and isinstance(ins.args[1], Lit):
                    name = ins.args[1].value
                    if name not in fields:
                        fields.append(name)
            methods = dict(base["methods"]) if base else {}
            for m in cls.methods:
                methods[m.name] = "%s$%s" % (cls.name, m.name)
                # 方法体里 `set self.x = ...` 首次出现的属性也算字段（动态建域），
                # 位置按首次出现顺序追加，保证同一个类里 GETATTR/SETATTR 口径一致。
                self_param = m.params[0] if m.params else None
                for ins in m.body:
                    if ins.op in ("SETATTR", "GETATTR") and len(ins.args) >= 2 \
                            and isinstance(ins.args[1], Lit) \
                            and ins.args[0] == self_param:
                        name = ins.args[1].value
                        if name not in fields:
                            fields.append(name)
            self.class_info[cls.name] = {
                "fields": fields, "methods": methods, "base": cls.base}

        for cls in module.classes:
            for m in cls.methods:
                emit_name = self.class_info[cls.name]["methods"][m.name]
                if emit_name != m.name:
                    clone = IRFunction(emit_name, m.params, m.body, m.lineno,
                                       is_main=False, is_method=True)
                    module.funcs.append(clone)
                    self.fn_class[emit_name] = cls.name
            # 字段初始化函数（类体里除方法以外的 SETATTR 段）
            init_name = "%s$fields" % cls.name
            params = ["self"]
            body = list(cls.field_body)
            if body:
                module.funcs.append(IRFunction(init_name, params, body,
                                               cls.lineno, is_method=True))
                self.fn_class[init_name] = cls.name

    def _analyze_objcls(self):
        """每个函数里 SSA 名对应的类名（只认静态能定死的：NEW 直达、MOVE/LOAD/STORE
        传递、以及返回 `new X()` 的方法调用）。属性访问与实例方法调用都靠它。"""
        for fn in self.order:
            m = {}
            if fn.is_method and fn.name in self.fn_class and fn.params:
                m[fn.params[0]] = self.fn_class[fn.name]
            # 形参上的类标注：`def describe(r: Rect)` 里 r 直接定为该类实例。
            # 模块链接会把类改名成 `__m_mod_Cls`，所以按“原名/后缀”两种匹配。
            for pname, an in zip(fn.params, getattr(fn, "param_types", []) or []):
                if not an:
                    continue
                hit = self._resolve_class_name(an)
                if hit:
                    m[pname] = hit
            for ins in fn.body:
                op, aa = ins.op, ins.args
                if op == "NEW" and isinstance(aa[1], Lit):
                    m[aa[0]] = aa[1].value
                elif op in ("MOVE", "LOAD") and len(aa) >= 2:
                    cls = m.get(aa[1])
                    if cls:
                        m[aa[0]] = cls
                elif op == "STORE" and len(aa) >= 3:
                    cls = m.get(aa[2])
                    if cls:
                        m[aa[0]] = cls
                elif op == "CALLMETHOD" and len(aa) >= 3 \
                        and isinstance(aa[2], Lit):
                    objcls = m.get(aa[1])
                    if objcls:
                        target = self._method_label(objcls, aa[2].value)
                        cls = self.method_retcls.get(target)
                        if cls:
                            m[aa[0]] = cls
                elif op == "CALL" and len(aa) >= 2 and aa[1] in self.class_info:
                    # 类当函数调用（模块里的类）：结果就是该类实例
                    m[aa[0]] = aa[1]
                elif op == "WITH_ENTER" and len(aa) >= 2:                    # with 绑定名沿用被管理对象的类（__enter__ 返回新对象时
                    # 由 method_retcls 覆盖，这里只兜底“没有 __enter__”的情形）
                    cls = m.get(aa[1])
                    if cls and aa[0] not in m:
                        target = self._method_label(cls, "__enter__")
                        rcls = self.method_retcls.get(target) if target else None
                        if rcls:
                            m[aa[0]] = rcls
                        elif target is None:
                            m[aa[0]] = cls
            self.objcls[fn.name] = m

    def _analyze_method_rets(self):
        """方法返回值能静态定死是某个类时记下来（所有 RETURN 都返回同一个 `new X()`）。"""
        for fn in self.order:
            if fn.name not in self.fn_class:
                continue
            defs = {}
            for ins in fn.body:
                if ins.args and isinstance(ins.args[0], str):
                    defs.setdefault(ins.args[0], ins)
            found = set()
            ok = True
            for ins in fn.body:
                if ins.op != "RETURN" or not ins.args:
                    continue
                x = ins.args[0]
                if isinstance(x, Lit) and x.value is None:
                    continue          # 合成的兜底 return None 不算返回值
                d = defs.get(x) if isinstance(x, str) else None
                if d is not None and d.op == "NEW" and isinstance(d.args[1], Lit):
                    found.add(d.args[1].value)
                else:
                    ok = False
                    break
            if ok and len(found) == 1:
                self.method_retcls[fn.name] = found.pop()

    def _field_type_of(self, cls, attr):
        """沿基类链查字段静态类型。"""
        seen = 0
        cur = cls
        while cur and seen < 32:
            t = self.field_type.get(cur, {}).get(attr)
            if t:
                return t
            info = self.class_info.get(cur)
            cur = info["base"] if info else None
            seen += 1
        return None

    def _analyze_member_types(self):
        """成员类型回填：方法返回值、字段值、属性读取、方法调用结果。

        原生后端没有运行时类型标签，`print` 走哪条分支全靠静态类型，
        所以这些位置必须把类型钉死，否则字符串会被当整数打成指针。
        """
        # 1) 方法返回类型：看 RETURN 的操作数在该方法 env 里的类型
        self.method_rettype = {}
        for fn in self.order:
            if fn.name not in self.fn_class:
                continue
            env = self.envs.get(fn.name, {})
            rt = None
            for ins in fn.body:
                if ins.op != "RETURN" or not ins.args:
                    continue
                x = ins.args[0]
                if isinstance(x, Lit):
                    if x.value is None:
                        continue
                    t = _lit_type(x.value)
                else:
                    t = env.get(x, T_UNKNOWN)
                if t == T_UNKNOWN:
                    rt = T_UNKNOWN
                    break
                if rt is None:
                    rt = t
                elif rt != t:
                    rt = T_UNKNOWN
                    break
            if rt and rt != T_UNKNOWN:
                self.method_rettype[fn.name] = rt

        # 2) 字段类型：类体默认值与方法里 set self.x = ... 的已知类型
        self.field_type = {}
        for fn in self.order:
            for ins in fn.body:
                if ins.op != "SETATTR" or len(ins.args) < 3 \
                        or not isinstance(ins.args[1], Lit):
                    continue
                cls = self._class_of(ins.args[0], fn.name)
                if not cls:
                    continue
                t = self._operand_type(ins.args[2], fn.name)
                if t != T_UNKNOWN:
                    self.field_type.setdefault(cls, {})[ins.args[1].value] = t

        # 3) 把 GETATTR / CALLMETHOD / SUPERCALL 的结果类型写回调用方的 env
        for fn in self.order:
            env = self.envs.setdefault(fn.name, {})
            for ins in fn.body:
                if ins.op == "GETATTR" and len(ins.args) >= 3 \
                        and isinstance(ins.args[2], Lit):
                    cls = self._class_of(ins.args[1], fn.name)
                    t = self._field_type_of(cls, ins.args[2].value) if cls else None
                    if t and t != T_UNKNOWN:
                        env[ins.args[0]] = t
                elif ins.op == "CALLMETHOD" and len(ins.args) >= 3 \
                        and isinstance(ins.args[2], Lit):
                    cls = self._class_of(ins.args[1], fn.name)
                    label = self._method_label(cls, ins.args[2].value) if cls else None
                    t = self.method_rettype.get(label) if label else None
                    if t and t != T_UNKNOWN:
                        env[ins.args[0]] = t
                elif ins.op == "SUPERCALL" and len(ins.args) >= 3 \
                        and isinstance(ins.args[1], Lit) and isinstance(ins.args[2], Lit):
                    info = self.class_info.get(ins.args[1].value)
                    label = self._method_label(info["base"], ins.args[2].value) if info else None
                    t = self.method_rettype.get(label) if label else None
                    if t and t != T_UNKNOWN:
                        env[ins.args[0]] = t

    def _method_label(self, cls, method):
        """沿基类链找方法发射名；找不到返回 None。"""
        seen = 0
        cur = cls
        while cur and seen < 32:
            info = self.class_info.get(cur)
            if not info:
                return None
            if method in info["methods"]:
                return info["methods"][method]
            cur = info["base"]
            seen += 1
        return None

    def _resolve_class_name(self, name):
        """把源码里的类名解析成实际注册的类名（考虑模块前缀改名）。"""
        if name in self.class_info:
            return name
        for cand in self.class_info:
            if cand.endswith("_" + name):
                return cand
        return None

    def _class_of(self, operand, fname):
        if isinstance(operand, str):
            return self.objcls.get(fname, {}).get(operand)
        return None

    def _field_index(self, cls, attr):
        seen = 0
        cur = cls
        while cur and seen < 32:
            info = self.class_info.get(cur)
            if not info:
                return None
            if attr in info["fields"]:
                return info["fields"].index(attr)
            cur = info["base"]
            seen += 1
        return None

    # ---------- 对外 ----------
    def build(self):
        self._collect_ffi()
        self._precheck()
        self._alloc_all()
        # 列表元素种类的静态判定要用到 _alloc_all 建立的局部名集合
        self._analyze_list_kinds()
        self._analyze_method_rets()
        self._analyze_objcls()
        self._analyze_member_types()
        self._emit_runtime()
        for fn in self.order:
            self._emit_function(fn)
        self._emit_start()
        # 字符串池前后加边界符号，供 __rt_hash 识别 find_block=0 的静态字符串
        # 字面量（整数/指针与静态串都无 GC 块，需靠区间区分，保证静态串走 FNV
        # 内容哈希，与 GC 堆字符串哈希一致，dict 开放寻址才能正确命中）。
        rdata = {"__rstr_begin": b"\0"}
        rdata.update(self.pool.data)
        rdata["__rstr_end"] = b"\0"
        rdata.update(self.fpool.data)
        rdata.update(RDATA_STRINGS)
        rdata.update(BUILTIN_RDATA)
        rdata.update(HEAP_RDATA)
        rdata.update(SYS_RDATA)
        mod_size = _align16(max(16, 8 * len(self.global_slot)))
        data = {G_SYM: b"\0" * G_TOTAL, MOD_G_SYM: b"\0" * mod_size,
                "__diag": b"\0" * 65536, "__diag_n": b"\0" * 8,
                "__miss_n": b"\0" * 8, "__miss_buf": b"\0" * 4096,
                "__gc_count": b"\0" * 8, "__bad_gc": b"\0" * 8,
                "__bad_elems": b"\0" * 8, "__bad_expect": b"\0" * 8,
                "__bad_actual": b"\0" * 8,
                "__trace": b"\0" * 32768, "__trace_n": b"\0" * 8,
                "__ltrace": b"\0" * 8192, "__ltrace_n": b"\0" * 8,
                "__dtrace": b"\0" * 8192, "__dtrace_n": b"\0" * 8,
                "__dangling": b"\0" * 8192, "__dangling_n": b"\0" * 8,
                "__freed2": b"\0" * 8192, "__freed2_n": b"\0" * 8,
                "__fbmiss": b"\0" * 8192, "__fbmiss_n": b"\0" * 8,
                "__snap2": b"\0" * 32768, "__snap2_n": b"\0" * 8,
                "__snap2_r": b"\0" * 32768, "__snap2_rn": b"\0" * 8,
                "__snap2_mem": b"\0" * 65536, "__snap2_seg": b"\0" * 8,
                "__reuse": b"\0" * 16384, "__reuse_n": b"\0" * 8,
                "__volsave": b"\0" * 64,
                "__swcheck": b"\0" * 4096,
                # 异常处理：handler 深度、记录栈、当前异常的类型/消息（指针 + 长度）
                "__exc_depth": b"\0" * 8,
                "__exc_stack": b"\0" * EXC_STACK_BYTES,
                # 当前闭包环境指针（CALLVAL 前后保存/恢复，CAPGET 从它取捕获值）
                "__env_cur": b"\0" * 8,
                "__call_nargs": b"\0" * 8,
                "__mod_cnt": b"\0" * 8,
                "__mod_tab": b"\0" * (32 * 32),
                "__exc_ty": b"\0" * 8, "__exc_tylen": b"\0" * 8,
                "__exc_msg": b"\0" * 8, "__exc_msglen": b"\0" * 8}
        if self.target == "linux":
            from .elf64 import link_elf
            return link_elf(self.asm, rdata, data, "__start")
        imports = {"kernel32.dll": [
            "GetStdHandle", "WriteFile", "ExitProcess", "VirtualAlloc",
            "VirtualFree",
            "MultiByteToWideChar",
            # 5.10.0 系统内建
            "GetFileAttributesW", "MoveFileW", "GetModuleFileNameW",
            "GetCommandLineW", "CreateFileW", "ReadFile", "GetFileSizeEx",
            "CloseHandle", "CreateProcessW", "WaitForSingleObject",
            "GetExitCodeProcess", "WideCharToMultiByte",
            "GetCurrentDirectoryW", "GetLastError",
            "LoadLibraryA", "GetProcAddress"],
            "shell32.dll": ["CommandLineToArgvW"]}
        # 5.8.0：把常量 ffi_call 烘焙出来的 DLL 并入导入表（保持基础集合）
        for dll, funcs in self.ffi_imports.items():
            bucket = imports.setdefault(dll, [])
            for fn in funcs:
                if fn not in bucket:
                    bucket.append(fn)
        _pe, _syms = link_exe(self.asm, rdata, imports, "__start", data=data,
                              return_symbols=True)
        self.symbol_rva = _syms
        return _pe

    # ---------- 5.8.0：常量 ffi_call 烘焙 ----------
    def _ffi_defs(self, fn):
        """函数体内 SSA 名 -> 定义指令（只看第一次定义）。"""
        d = {}
        for ins in fn.body:
            if ins.args and isinstance(ins.args[0], str) and ins.args[0] not in d:
                d[ins.args[0]] = ins
        return d

    def _ffi_const(self, x, defs, depth=0):
        """把 IR 操作数解析成编译期常量（标量或常量列表）。解析不出返回哨兵。"""
        if isinstance(x, Lit):
            return x.value, None
        if isinstance(x, str):
            ins = defs.get(x)
            if ins is None or depth > 2:
                return _FFI_UNKNOWN, None
            if ins.op == "CONST":
                return ins.args[1].value, ins
            if ins.op == "LIST":
                items = []
                for sub in ins.args[1:]:
                    v, _ = self._ffi_const(sub, defs, depth + 1)
                    if v is _FFI_UNKNOWN:
                        return _FFI_UNKNOWN, ins
                    items.append(v)
                return items, ins
        return _FFI_UNKNOWN, None

    def _collect_ffi(self):
        """先扫描一遍 IR，把常量形式的 ffi_call 全部烘焙成导入表条目。"""
        if self.target != "win":
            return
        for fn in self.order:
            defs = self._ffi_defs(fn)
            nstr = 0
            nret = 0
            for idx, ins in enumerate(fn.body):
                if ins.op != "CALL" or ins.args[1] != "ffi_call":
                    continue
                desc = self._parse_ffi(ins, defs)
                if desc is None:
                    continue
                desc["wj"] = nstr
                nstr += desc["nstr"]
                # 返回字符串且参数已改调 W 版：返回值是 LPWSTR，要自己转回 UTF-8
                if desc["wide"] and desc["ret"] in ("str", "cstr", "char*"):
                    self.ffi_ret_map[(fn.name, idx)] = nret
                    nret += 1
                self.ffi_desc[id(ins)] = desc
                for d in desc["skip"]:
                    if d is not None:
                        self.ffi_skip.add(id(d))
                bucket = self.ffi_imports.setdefault(desc["dll"], [])
                if desc["sym"] not in bucket:
                    bucket.append(desc["sym"])
            if nstr:
                self.ffi_str_count[fn.name] = nstr
            if nret:
                self.ffi_ret_count[fn.name] = nret

    _FFI_ARG_TYPES = frozenset({
        "int", "bool", "i32", "int32", "float", "str", "cstr", "ptr", "addr", "void"})

    def _parse_ffi(self, ins, defs):
        aa = ins.args
        ln = ins.lineno
        bad_msg = ("原生后端的 ffi_call 要求库名、函数名、返回类型、参数类型表都是编译期"
                   "常量（第 %s 行）；参数值本身可以是变量。要按运行时决定的库名/函数名"
                   "调用，请改用 `impor run`" % ln)
        lib, _ = self._ffi_const(aa[2], defs) if len(aa) > 2 else (_FFI_UNKNOWN, None)
        fname, _ = self._ffi_const(aa[3], defs) if len(aa) > 3 else (_FFI_UNKNOWN, None)
        aops, args_ins = self._ffi_ops(aa[4], defs) if len(aa) > 4 else (None, None)
        ret, _ = self._ffi_const(aa[5], defs) if len(aa) > 5 else ("int", None)
        types, types_ins = self._ffi_const(aa[6], defs) if len(aa) > 6 \
            else ([], None)
        if (lib is _FFI_UNKNOWN or fname is _FFI_UNKNOWN or aops is None
                or ret is _FFI_UNKNOWN or types is _FFI_UNKNOWN
                or not isinstance(types, (list, tuple))):
            # 编译期定不下来：交给运行时的 __rt_ffi_call（库名/函数名都在运行期取）
            return None
        dll = os.path.basename(str(lib)).lower()
        if not dll.endswith(".dll"):
            dll += ".dll"
        sym = str(fname)
        wide = False
        if len(sym) > 1 and sym.endswith("A"):
            # Win32 的 A 版（ANSI）在中文系统上用 UTF-8 会乱码：统一改调 W 版，
            # 并把字符串参数在运行时转成 UTF-16。
            sym = sym[:-1] + "W"
            wide = True
        elif sym.endswith("W"):
            wide = True
        tl = [str(t).lower() for t in types]
        if len(tl) < len(aops):
            tl += ["int"] * (len(aops) - len(tl))
        for t in tl:
            if t not in self._FFI_ARG_TYPES:
                raise ImporException(
                    "BackendError",
                    "原生后端不认识 ffi_call 的参数类型 %s（第 %s 行）；"
                    "支持 int/bool/i32/float/str/cstr/ptr/addr" % (t, ln), ln)
        if len(aops) > 8:
            raise ImporException(
                "BackendError", "原生后端的 ffi_call 最多 8 个参数（第 %s 行）" % ln, ln)
        rt = str(ret).lower()
        if rt == "float":
            raise ImporException(
                "BackendError",
                "原生后端暂不支持浮点返回值（第 %s 行）；请改用 `impor run`" % ln, ln)
        nstr = sum(1 for t in tl if t in ("str", "cstr")) if wide else 0
        return {
            "dll": dll,
            "sym": sym,
            "args": list(aops),
            "types": tl,
            "ret": rt,
            "wide": wide,
            "nstr": nstr,
            "skip": [args_ins, types_ins],
        }

    def _ffi_ops(self, x, defs):
        """取出参数表的操作数列表（每个元素可以是 Lit，也可以是 SSA 名）。"""
        if isinstance(x, str):
            ins = defs.get(x)
            if ins is not None and ins.op == "LIST":
                return list(ins.args[1:]), ins
        if isinstance(x, Lit) and isinstance(x.value, (list, tuple)):
            return [Lit(v) for v in x.value], None
        return None, None

    def _emit_ffi_call(self, ins, fn):
        """发射一次 Win64 原生调用：参数先求值进暂存区，再统一装进寄存器与栈槽。"""
        a = self.asm
        desc = self.ffi_desc[id(ins)]
        dst = ins.args[0]
        # 暂存区与宽字符缓冲一律用 rbp 相对寻址：它们在帧里位于 strbuf 之下、
        # 且不再和调用区（[rsp..rsp+call_area)）抢地址。老写法用 rsp + ca + GAP，
        # 实际指到 slot/strbuf 那片内存上，会把还在用的变量写坏（5.8 的 0xC0000005 根源）。
        tmp = lambda i: self._ffi_tmp_disp(i, fn)
        wbuf = lambda j: self._ffi_wbuf_disp(j, fn)
        args, types, wide = desc["args"], desc["types"], desc["wide"]
        wj = desc["wj"]

        # 阶段 A：参数求值（字符串参数按需转 UTF-16），全部落到暂存区
        # 参数既可以是字面量也可以是变量：统一的 _load_* 系列两者都认。
        for i, (x, t) in enumerate(zip(args, types)):
            if t == "float":
                self._load_numeric_to_xmm(x, XMM0, fn.name)
                a.movq_rr_xmm(T_R10, XMM0)
                a.store(T_R10, self.rbp, tmp(i))
                continue
            if t in ("str", "cstr"):
                self._load_operand(x, T_R10, fn.name)
                a.store(T_R10, self.rbp, tmp(i))
                if wide:
                    # MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wbuf, 260)
                    a.mov_imm32(T_RCX, 65001)
                    a.xor_rr(T_RDX, T_RDX)
                    a.load(T_R8, self.rbp, tmp(i))
                    a.mov_imm64(T_R9, 0xFFFFFFFFFFFFFFFF)
                    a.lea_mem(T_R10, self.rbp, wbuf(wj))
                    a.store(T_R10, REG["rsp"], 32)
                    a.mov_imm32(T_R10, 260)
                    a.store(T_R10, REG["rsp"], 40)
                    a.call_rip("MultiByteToWideChar")
                    a.lea_mem(T_R10, self.rbp, wbuf(wj))
                    a.store(T_R10, self.rbp, tmp(i))
                    wj += 1
                continue
            self._load_operand(x, T_R10, fn.name)
            a.store(T_R10, self.rbp, tmp(i))

        # 阶段 B：按 Win64 约定装参数（整数/浮点各自计数，超 4 个上栈）
        gp_regs = [REG["rcx"], REG["rdx"], REG["r8"], REG["r9"]]
        gp_n = fp_n = stk = 0
        for i, t in enumerate(types):
            if t == "float":
                if fp_n < 4:
                    a.movsd_load(fp_n, self.rbp, tmp(i))
                else:
                    a.load(T_R10, self.rbp, tmp(i))
                    a.store(T_R10, REG["rsp"], 32 + 8 * stk)
                    stk += 1
                fp_n += 1
            else:
                if gp_n < 4:
                    a.load(gp_regs[gp_n], self.rbp, tmp(i))
                else:
                    a.load(T_R10, self.rbp, tmp(i))
                    a.store(T_R10, REG["rsp"], 32 + 8 * stk)
                    stk += 1
                gp_n += 1

        a.call_rip(desc["sym"])

        rt = desc["ret"]
        if rt == "void":
            return
        alloc = self.info[fn.name][0]
        if not (isinstance(dst, str) and dst in alloc):
            return                      # 返回值没人用：连字符串都不必造
        if rt in ("str", "cstr", "char*"):
            self._emit_ffi_str_result(dst, ins, fn, desc)
            return
        self._store_to(dst, T_RAX, fn.name)

    def _emit_ffi_str_result(self, dst, ins, fn, desc):
        """ffi 返回 C 字符串：转成托管字符串（wide 的先 WideCharToMultiByte 回 UTF-8）。"""
        a = self.asm
        if desc["wide"]:
            k = self.ffi_ret_map[(fn.name, fn.body.index(ins))]
            d = self._ffi_ret_disp(k, fn)
            frame = self._sys_call_enter(4)
            a.mov_rr(T_R8, T_RAX)              # lpWideCharStr
            a.mov_imm32(T_RCX, 65001)          # CP_UTF8
            a.xor_rr(T_RDX, T_RDX)             # dwFlags
            a.mov_imm64(T_R9, 0xFFFFFFFFFFFFFFFF)  # cchWideChar=-1
            a.lea_mem(T_R10, self.rbp, d)
            a.store(T_R10, REG["rsp"], 32)     # lpMultiByteStr
            a.mov_imm32(T_R10, FFI_RET_BUF)
            a.store(T_R10, REG["rsp"], 40)     # cbMultiByte
            a.xor_rr(T_R10, T_R10)
            a.store(T_R10, REG["rsp"], 48)     # lpDefaultChar=NULL
            a.store(T_R10, REG["rsp"], 56)     # lpUsedDefaultChar=NULL
            a.call_rip("WideCharToMultiByte")
            a.lea_mem(T_RCX, self.rbp, d)
            a.call("__rt_str_new")
            self._sys_call_leave(frame)
        else:
            a.mov_rr(T_RCX, T_RAX)
            a.call("__rt_str_new")
        self._store_to(dst, T_RAX, fn.name)

    # ---------- 边界检查 ----------
    def _analyze_list_kinds(self):
        """静态判断列表的元素种类：'i' 整数、's' 字符串、None 未知。

        只服务于 print(list)：原生后端没有运行时类型标记，元素怎么打印必须
        靠静态类型。拿不准时要继续报 E1099，而不是猜一个打印出来。
        """
        self.list_kind = {}
        for fn in self.order:
            tmp, var = {}, {}

            def kind_of(x):
                if isinstance(x, str):
                    return tmp.get(x, var.get(x))
                return None

            for ins in fn.body:
                a = ins.args
                op = ins.op
                if op == "LIST":
                    ks = {self._operand_type(e, fn.name) for e in a[1:]}
                    ks.discard(T_UNKNOWN)
                    if not ks or ks == {T_INT}:
                        k = "i"
                    elif ks == {T_STR}:
                        k = "s"
                    else:
                        k = None
                    tmp[a[0]] = k
                elif op == "BINOP" and len(a) == 4 and a[1] == "*":
                    tmp[a[0]] = kind_of(a[2]) or kind_of(a[3])
                elif op == "MOVE" and len(a) == 2:
                    tmp[a[0]] = kind_of(a[1])
                elif op == "CALL" and len(a) >= 3 and a[1] == "copy":
                    tmp[a[0]] = kind_of(a[2])
                elif op == "LOAD" and len(a) == 2:
                    tmp[a[0]] = var.get(a[1])
                elif op == "STORE" and len(a) == 3:
                    var[a[0]] = kind_of(a[2])
                else:
                    continue
                self.list_kind[(fn.name, a[0])] = tmp.get(a[0], var.get(a[0]))

    def _precheck(self):
        for fn in self.order:
            for ins in fn.body:
                if ins.op not in NATIVE_SUPPORTED_OPS:
                    raise ImporException(
                        "BackendError",
                        "原生后端暂不支持指令 %s（%s，第 %s 行）；请改用 `impor run`"
                        % (ins.op, fn.name, ins.lineno), ins.lineno)
                if (ins.op == "CALL" and ins.args[1] not in self.fnset
                        and ins.args[1] not in NATIVE_BUILTINS
                        and ins.args[1] not in self.class_info
                        and id(ins) not in self.ffi_desc):
                    raise ImporException(
                        "BackendError",
                        "原生后端暂不支持内建调用 %s（第 %s 行）；请改用 `impor run`"
                        % (ins.args[1], ins.lineno), ins.lineno)

    def _operand_type(self, x, fname):
        if isinstance(x, str):
            if x in optc.KNOWN_GLOBALS:
                return _lit_type(optc.KNOWN_GLOBALS[x])
            if x in self.mod_global_names and x not in self.local_names.get(fname, ()):
                return self.global_type.get(x, T_UNKNOWN)
            return self.envs[fname].get(x, T_UNKNOWN)
        return _lit_type(x.value)

    # ---------- 寄存器分配（复用 optc 内核） ----------
    def _alloc_all(self):
        # 每个函数自身的局部名字集合（参数 + 函数内 STORE local 目标）。
        # 用于在名字解析时遮蔽同名模块全局变量：函数内局部变量即使与全局
        # 同名，也必须走本函数栈槽，而不是 __mod_globals。main 不遮蔽
        # （其 local 即模块全局，应走 __mod_globals 固定槽）。
        self.local_names = {}
        for fn in self.order:
            if fn.is_main:
                self.local_names[fn.name] = set()
                continue
            names = set(fn.params)
            for _ins in fn.body:
                if (_ins.op == "STORE" and len(_ins.args) >= 2
                        and _ins.args[1] == "local"
                        and isinstance(_ins.args[0], str)):
                    names.add(_ins.args[0])
            self.local_names[fn.name] = names
        for fn in self.order:
            body = fn.body
            _, bounds, succ, _ = optc.build_cfg(body)
            _, live_out = optc.liveness(body, bounds, succ)
            intervals = optc.live_intervals(body, bounds, live_out)
            alloc, slot_count = optc.linear_scan(intervals, fn.params)
            has_print = any(i.op == "PRINT" for i in body)
            # 浮点 SSA 名（类型推断为 float）独立分配 8 字节栈槽，不进整数寄存器
            float_names = sorted(
                nm for nm, ty in self.envs[fn.name].items() if ty == T_FLOAT)
            float_alloc = {nm: k for k, nm in enumerate(float_names)}
            self.info[fn.name] = (alloc, slot_count, has_print, float_alloc)
            # 调用区：shadow32 + 栈参数（第5+ 每个 8 字节），16 对齐
            max_stack = 0
            for ins in body:
                if ins.op == "CALL":
                    desc = self.ffi_desc.get(id(ins))
                    nargs = len(desc["args"]) if desc else (len(ins.args) - 2)
                    max_stack = max(max_stack, nargs - 4)
                elif ins.op == "CALLVAL":
                    max_stack = max(max_stack, len(ins.args) - 3 - 4)
            self.call_area[fn.name] = _align16(32 + 8 * max(0, max_stack))
            # 内建字符串结果缓冲：每个 str/to_str/chr 调用点独立一个，避免结果互相覆盖
            sb = 0
            for idx, ins in enumerate(body):
                if (ins.op == "CALL" and ins.args[1] in ("str", "to_str", "chr")):
                    self.strbuf_map[(fn.name, idx)] = sb
                    sb += 1
            self.strbuf_count[fn.name] = sb
            # 5.10.0：系统内建宽字符缓冲，按调用点顺序分配起始索引
            wtotal = 0
            for idx, ins in enumerate(body):
                if ins.op == "CALL" and ins.args[1] in SYS_WIDE_BUILTINS:
                    self.sys_wbuf_map[(fn.name, idx)] = wtotal
                    wtotal += _sys_wbuf_count(ins.args[1])
            self.sys_wbuf_count[fn.name] = wtotal

    def _work_size(self, fn):
        _, slot_count, has_print, float_alloc = self.info[fn.name]
        # 工作区（push 非易失之后）：spill + 浮点槽 + intbuf + 内建字符串缓冲 + ffi + 系统区 + 调用区
        size = 8 * slot_count + 8 * len(float_alloc)
        if has_print:
            size += 32                      # intbuf（兼 dtoa 输出缓冲）
        size += STRBUF_SIZE * self.strbuf_count[fn.name]
        # 5.8.0：常量 ffi_call 的暂存区与宽字符缓冲（只在用到 ffi 的函数里预留）
        nstr = self.ffi_str_count.get(fn.name, 0)
        if nstr:
            size += FFI_GAP + FFI_TMP_SIZE + FFI_WBUF_SIZE * nstr
        nret = self.ffi_ret_count.get(fn.name, 0)
        if nret:
            size += FFI_RET_BUF * nret
        # 5.10.0：系统内建宽字符工作区（通用暂存 + 每缓冲 520）
        wcnt = self.sys_wbuf_count.get(fn.name, 0)
        if wcnt:
            size += SYS_TMP_BYTES + SYS_WBUF_BYTES * wcnt
        # 调用区必须紧贴 rsp：[rsp+0..32) 是 shadow，之后是第 5+ 个栈参数，
        # 所以它要排在帧的最底部（其余区域全部 rbp 相对寻址，不吃 rsp 的正偏移）。
        size += self.call_area[fn.name]
        return _align16(size)

    def _ffi_base_disp(self, fn):
        """ffi 暂存区最低地址的负偏移（块内向高地址增长）。"""
        _, slot_count, has_print, float_alloc = self.info[fn.name]
        base = PUSH_BYTES + 8 * slot_count + 8 * len(float_alloc)
        if has_print:
            base += 32
        base += STRBUF_SIZE * self.strbuf_count[fn.name]
        nstr = self.ffi_str_count.get(fn.name, 0)
        if nstr:
            base += FFI_GAP + FFI_TMP_SIZE + FFI_WBUF_SIZE * nstr
        nret = self.ffi_ret_count.get(fn.name, 0)
        if nret:
            base += FFI_RET_BUF * nret
        return -base

    def _ffi_tmp_disp(self, i, fn):
        """参数暂存槽 i（8 字节）的负偏移（自块底向上）。"""
        return self._ffi_base_disp(fn) + 8 * i

    def _ffi_wbuf_disp(self, j, fn):
        """宽字符缓冲 j 的负偏移（自块底向上；MultiByteToWideChar 向高地址写）。"""
        return self._ffi_base_disp(fn) + FFI_TMP_SIZE + FFI_WBUF_SIZE * j

    def _ffi_ret_disp(self, k, fn):
        """返回值 UTF-8 回写缓冲 k 的负偏移。"""
        nstr = self.ffi_str_count.get(fn.name, 0)
        return (self._ffi_base_disp(fn) + FFI_TMP_SIZE
                + FFI_WBUF_SIZE * nstr + FFI_RET_BUF * k)

    def _float_disp(self, k, fname):
        _, slot_count, _, _ = self.info[fname]
        return -(PUSH_BYTES + 8 * slot_count + 8 * (k + 1))

    def _intbuf_disp(self, fn):
        _, slot_count, has_print, float_alloc = self.info[fn.name]
        base = PUSH_BYTES + 8 * slot_count + 8 * len(float_alloc)
        if has_print:
            base += 32
        return -(base + 32)

    def _strbuf_disp(self, k, fn):
        _, slot_count, has_print, float_alloc = self.info[fn.name]
        base = PUSH_BYTES + 8 * slot_count + 8 * len(float_alloc)
        if has_print:
            base += 32
        return -(base + STRBUF_SIZE * (k + 1))

    # ---------- 5.10.0 系统内建工作区偏移 ----------
    def _sys_base_disp(self, fn):
        """系统宽字符工作区最低地址的负偏移（位于 ffi 区之下、调用区之上）。"""
        _, slot_count, has_print, float_alloc = self.info[fn.name]
        base = PUSH_BYTES + 8 * slot_count + 8 * len(float_alloc)
        if has_print:
            base += 32
        base += STRBUF_SIZE * self.strbuf_count[fn.name]
        nstr = self.ffi_str_count.get(fn.name, 0)
        if nstr:
            base += FFI_GAP + FFI_TMP_SIZE + FFI_WBUF_SIZE * nstr
        wcnt = self.sys_wbuf_count.get(fn.name, 0)
        if wcnt:
            base += SYS_TMP_BYTES + SYS_WBUF_BYTES * wcnt
        return -base

    def _sys_tmp_disp(self, k, fn):
        """通用暂存槽 k（8 字节）的负偏移（自块底向上）。"""
        return self._sys_base_disp(fn) + 8 * k

    def _sys_wbuf_disp(self, j, fn):
        """宽字符缓冲 j 的负偏移（自块底向上；函数向高地址写）。"""
        return self._sys_base_disp(fn) + SYS_TMP_BYTES + SYS_WBUF_BYTES * j

    def _sys_call_enter(self, n_stack_args):
        """临时压低一个 Win64 调用帧（shadow32 + 栈参数），返回帧大小（16 对齐）。

        系统工作区用 rbp 相对寻址，不受 rsp 临时变化影响；栈参数在新帧的 [rsp+32+8i]。
        """
        frame = _align16(32 + 8 * n_stack_args)
        self.asm.sub_rsp(frame)
        return frame

    def _sys_call_leave(self, frame):
        self.asm.add_rsp(frame)

    def _sys_to_wide(self, src, wbuf_disp, fn, n_wide=260):
        """把一个 UTF-8 操作数 src 转成 UTF-16，写入 rbp 相对的宽字符缓冲。"""
        a = self.asm
        frame = self._sys_call_enter(2)
        a.mov_imm32(T_RCX, 65001)              # CP_UTF8
        a.xor_rr(T_RDX, T_RDX)                 # dwFlags=0
        self._load_operand(src, T_R8, fn.name)  # lpMultiByteStr
        a.mov_imm64(T_R9, 0xFFFFFFFFFFFFFFFF)  # cbMultiByte=-1（整串含 NUL）
        a.lea_mem(T_R10, self.rbp, wbuf_disp)
        a.store(T_R10, REG["rsp"], 32)         # lpWideCharStr
        a.mov_imm32(T_R10, n_wide)
        a.store(T_R10, REG["rsp"], 40)         # cchWideChar
        a.call_rip("MultiByteToWideChar")
        self._sys_call_leave(frame)

    # ---------- 操作数加载 ----------
    def _load_const(self, dst, v):
        if isinstance(v, bool):
            self.asm.mov_imm32(dst, 1 if v else 0)
        elif isinstance(v, int):
            if 0 <= v <= 0xFFFFFFFF:
                self.asm.mov_imm32(dst, v)
            else:
                self.asm.mov_imm64(dst, v)
        elif isinstance(v, str):
            self.asm.lea_rip(dst, self.pool.get(v))
        elif v is None:
            self.asm.mov_imm32(dst, 0)

    def _load_operand(self, x, dst, fname):
        if isinstance(x, str) and x in self.mod_global_names \
                and x not in self.local_names.get(fname, ()):
            # 模块级全局：从 __mod_globals 固定槽读取
            self.asm.lea_rip(dst, MOD_G_SYM)
            self.asm.load(dst, dst, 8 * self.global_slot[x])
            return
        if isinstance(x, str):
            if x in optc.KNOWN_GLOBALS:
                self._load_const(dst, optc.KNOWN_GLOBALS[x])
                return
            alloc, _, _, _ = self.info[fname]
            loc = alloc[x]
            if loc[0] == "r":
                src = REAL_REGS[loc[1]]
                if src != dst:
                    self.asm.mov_rr(dst, src)
            else:
                self.asm.load(dst, self.rbp, _spill_disp(loc[1]))
        else:
            self._load_const(dst, x.value)

    def _store_to(self, name, src, fname):
        if isinstance(name, str) and name in self.mod_global_names \
                and name not in self.local_names.get(fname, ()):
            # 模块级全局：写入 __mod_globals 固定槽（R11 做基址，src 为 R10 不冲突）
            self.asm.lea_rip(T_R11, MOD_G_SYM)
            self.asm.store(src, T_R11, 8 * self.global_slot[name])
            return
        alloc, _, _, _ = self.info[fname]
        loc = alloc[name]
        if loc[0] == "r":
            dst = REAL_REGS[loc[1]]
            if dst != src:
                self.asm.mov_rr(dst, src)
        else:
            self.asm.store(src, self.rbp, _spill_disp(loc[1]))

    # ---------- 浮点操作数 ----------
    def _load_float_operand(self, x, xmm, fname):
        a = self.asm
        if isinstance(x, str) and x in self.mod_global_names \
                and x not in self.local_names.get(fname, ()):
            a.lea_rip(T_R11, MOD_G_SYM)
            a.movsd_load(xmm, T_R11, 8 * self.global_slot[x])
            return
        if isinstance(x, str):
            _, _, _, float_alloc = self.info[fname]
            k = float_alloc[x]
            a.movsd_load(xmm, self.rbp, self._float_disp(k, fname))
        else:
            a.movsd_load_rip(xmm, self.fpool.get(x.value))

    def _store_float(self, name, xmm, fname):
        if isinstance(name, str) and name in self.mod_global_names \
                and name not in self.local_names.get(fname, ()):
            self.asm.lea_rip(T_R11, MOD_G_SYM)
            self.asm.movsd_store(xmm, T_R11, 8 * self.global_slot[name])
            return
        _, _, _, float_alloc = self.info[fname]
        k = float_alloc[name]
        self.asm.movsd_store(xmm, self.rbp, self._float_disp(k, fname))

    def _load_numeric_to_xmm(self, x, xmm, fname):
        # 浮点直接载入；整数先入 GPR 再 cvtsi2sd
        if self._operand_type(x, fname) == T_FLOAT:
            self._load_float_operand(x, xmm, fname)
        else:
            self._load_operand(x, T_R10, fname)
            self.asm.cvtsi2sd(xmm, T_R10)

    # ---------- 运行时例程 ----------
    def _emit_runtime(self):
        self._rt_write()
        self._rt_strlen()
        self._rt_int_to_str()
        self._rt_concat()
        self._rt_repeat()
        self._rt_list_repeat()
        self._rt_list_concat()
        self._rt_tostr_helpers()
        self._rt_print_list()
        DtoaRt(self.asm).emit()
        AtodRt(self.asm).emit()
        BuiltinRt(self.asm, self.target).emit()
        HeapRt(self.asm, self.target, len(self.global_slot)).emit()
        self._emit_divzero_trap()
        self._emit_exc_runtime()
        self._rt_modules()
        self._rt_ffi()

    def _emit_exc_runtime(self):
        """异常运行时：__rt_raise / __rt_unwind / __rt_exc_match / __rt_exc_msg。"""
        a = self.asm
        # __rt_raise RCX=类型名指针 RDX=类型名长度 R8=消息指针（NUL 结尾）
        a.label("__rt_raise")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(32)
        a.store(REG["rcx"], self.rbp, -8)
        a.store(REG["rdx"], self.rbp, -16)
        a.store(REG["r8"], self.rbp, -24)
        self._exc_debug("[R]")
        a.load(REG["r8"], self.rbp, -24)
        a.mov_rr(REG["rcx"], REG["r8"])
        a.call("__rt_strlen")
        a.mov_rr(T_R9, REG["rax"])              # 消息长度
        a.load(REG["rcx"], self.rbp, -8)
        a.load(REG["rdx"], self.rbp, -16)
        a.load(REG["r8"], self.rbp, -24)
        a.lea_rip(T_R11, "__exc_ty")
        a.store(REG["rcx"], T_R11, 0)
        a.lea_rip(T_R11, "__exc_tylen")
        a.store(REG["rdx"], T_R11, 0)
        a.lea_rip(T_R11, "__exc_msg")
        a.store(REG["r8"], T_R11, 0)
        a.lea_rip(T_R11, "__exc_msglen")
        a.store(T_R9, T_R11, 0)
        # 落到统一展开
        a.label("__rt_unwind")
        self._exc_debug("[U]")
        a.lea_rip(T_R11, "__exc_depth")
        a.load(REG["rax"], T_R11, 0)
        a.label("__rt_unwind_loop")
        a.test_rr(REG["rax"], REG["rax"])
        a.jcc("je", "__rt_uncaught")
        a.alu_ri("sub", REG["rax"], 1)
        a.store(REG["rax"], T_R11, 0)
        # 记录地址 = __exc_stack + depth*EXC_REC
        a.mov_imm32(T_RCX, EXC_REC)
        a.imul_rr(REG["rax"], T_RCX)
        a.lea_rip(T_R10, "__exc_stack")
        a.alu_rr("add", T_R10, REG["rax"])
        a.load(T_R9, T_R10, 16)                 # catch 地址
        a.test_rr(T_R9, T_R9)
        a.jcc("je", "__rt_unwind_next")         # 无 catch：继续往外抛
        for i, r in enumerate(REAL_REGS):       # 还原保留寄存器快照
            a.load(r, T_R10, 32 + 8 * i)
        a.load(REG["rsp"], T_R10, 0)
        a.load(self.rbp, T_R10, 8)
        a.jmp_rr(T_R9)
        a.label("__rt_unwind_next")
        a.lea_rip(T_R11, "__exc_depth")
        a.load(REG["rax"], T_R11, 0)
        a.jmp("__rt_unwind_loop")
        a.label("__rt_uncaught")
        a.lea_rip(REG["rcx"], M_UNCAUGHT_EXC)
        a.call("__rt_abort")

        # __rt_raise_exc RCX=类型名指针 RDX=类型名长度 R8=消息指针：
        # 有活跃 handler 时按异常抛出，否则原样返回（调用方继续走致命报错）。
        a.label("__rt_raise_exc")
        a.lea_rip(T_R11, "__exc_depth")
        a.load(REG["rax"], T_R11, 0)
        a.test_rr(REG["rax"], REG["rax"])
        skip_l = self._exc_uniq("__rt_no_handler")
        a.jcc("je", skip_l)
        a.jmp("__rt_raise")
        a.label(skip_l)
        a.ret()

        # __rt_exc_match RCX=类型名指针 RDX=类型名长度 → RAX 1/0
        a.label("__rt_exc_match")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(32)
        a.store(REG["rcx"], self.rbp, -8)
        a.store(REG["rdx"], self.rbp, -16)
        a.lea_rip(T_R11, "__exc_tylen")
        a.load(T_R10, T_R11, 0)
        a.alu_rr("cmp", T_R10, REG["rdx"])
        a.jcc("jne", "__rt_exc_match_no")
        a.lea_rip(T_R11, "__exc_ty")
        a.load(T_R11, T_R11, 0)                 # 当前异常类型名
        a.load(T_R9, self.rbp, -8)              # 常量类型名
        a.load(T_R8, self.rbp, -16)             # 常量长度
        a.mov_imm32(T_R10, 0)
        a.label("__rt_exc_match_loop")
        a.mov_rr(T_RAX, T_R10)
        a.alu_rr("sub", T_RAX, T_R8)
        a.jcc("je", "__rt_exc_match_yes")
        a.load_byte_idx(T_RAX, T_R9, T_R10, 1, 0)
        a.load_byte_idx(T_RCX, T_R11, T_R10, 1, 0)
        a.alu_rr("sub", T_RAX, T_RCX)
        a.jcc("jne", "__rt_exc_match_no")
        a.alu_ri("add", T_R10, 1)
        a.jmp("__rt_exc_match_loop")
        a.label("__rt_exc_match_yes")
        a.mov_imm32(T_RAX, 1)
        a.raw(b"\xC9")                          # leave
        a.ret()
        a.label("__rt_exc_match_no")
        a.mov_imm32(T_RAX, 0)
        a.raw(b"\xC9")
        a.ret()

        # __rt_exc_name_str → RAX = 新建 str（复制在飞异常的类型名）
        a.label("__rt_exc_name_str")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(48)
        a.lea_rip(T_R11, "__exc_ty")
        a.load(REG["rcx"], T_R11, 0)
        a.store(REG["rcx"], self.rbp, -8)       # src
        a.lea_rip(T_R11, "__exc_tylen")
        a.load(REG["rcx"], T_R11, 0)
        a.store(REG["rcx"], self.rbp, -16)      # len
        a.mov_imm32(T_RDX, TAG_STR)
        a.call("__rt_gc_alloc")
        a.store(REG["rax"], self.rbp, -24)      # dst
        a.load(REG["rsi"], self.rbp, -8)
        a.load(REG["rdi"], self.rbp, -24)
        a.load(REG["rcx"], self.rbp, -16)
        a.rep_movsb()
        a.load(REG["rdi"], self.rbp, -24)
        a.load(T_R9, self.rbp, -16)
        a.xor_rr(T_R8, T_R8)
        a.store_byte_idx(T_R8, REG["rdi"], T_R9, 1, 0)
        a.load(REG["rax"], self.rbp, -24)
        a.raw(b"\xC9")
        a.ret()

        # __rt_with_finish RCX=对象 RDX=异常标志 R8=收尾函数地址 R9=1 表示 __exit__
        # 调收尾函数；异常在飞行中且收尾返回真就吞掉，否则重抛（depth 已在外层）。
        a.label("__rt_with_finish")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(64)
        a.store(REG["rcx"], self.rbp, -8)       # obj
        a.store(REG["rdx"], self.rbp, -16)      # excf
        a.store(REG["r8"], self.rbp, -24)       # fn
        a.store(REG["r9"], self.rbp, -32)       # wants_t
        t_nil = self._exc_uniq("__wf_t_nil")
        t_have = self._exc_uniq("__wf_t_have")
        w_done = self._exc_uniq("__wf_done_r")
        a.xor_rr(REG["rdx"], REG["rdx"])        # t 默认 nil
        a.load(T_R10, self.rbp, -16)
        a.test_rr(T_R10, T_R10)
        a.jcc("je", t_nil)
        a.load(T_R10, self.rbp, -32)
        a.test_rr(T_R10, T_R10)
        a.jcc("je", t_nil)
        a.call("__rt_exc_name_str")
        a.mov_rr(REG["rdx"], REG["rax"])
        a.jmp(t_have)
        a.label(t_nil)
        # 没有异常时 t 就是 nil：给堆串 "nil"，动态打印/格式化都按 nil 走
        a.lea_rip(REG["rcx"], M_NIL)
        a.call("__rt_str_new")
        a.mov_rr(REG["rdx"], REG["rax"])
        a.label(t_have)
        a.load(REG["rcx"], self.rbp, -8)        # self
        a.xor_rr(REG["r8"], REG["r8"])
        a.xor_rr(REG["r9"], REG["r9"])
        a.load(T_R11, self.rbp, -24)
        a.call_rr(T_R11)
        a.store(REG["rax"], self.rbp, -40)      # 收尾返回值
        a.load(T_R10, self.rbp, -16)
        a.test_rr(T_R10, T_R10)
        a.jcc("je", w_done)
        a.load(REG["rax"], self.rbp, -40)
        a.test_rr(REG["rax"], REG["rax"])
        a.jcc("jne", w_done)                    # 真值 → 吞掉异常
        a.call("__rt_unwind")
        a.label(w_done)
        a.raw(b"\xC9")
        a.ret()

    def _emit_divzero_trap(self):
        a = self.asm
        a.label("__rt_divzero_trap")
        # 有 handler 时抛 DivisionByZero，否则维持原来的致命报错
        a.lea_rip(T_RCX, self.pool.get("DivisionByZero"))
        a.mov_imm32(T_RDX, len("DivisionByZero"))
        a.lea_rip(T_R8, M_DIV_ZERO)
        a.call("__rt_raise_exc")
        a.lea_rip(T_RCX, M_DIV_ZERO)
        a.call("__rt_abort")

    def _rt_write(self):
        # RCX=buf RDX=len
        a = self.asm
        a.label("__rt_write")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(48)
        a.store(REG["rcx"], self.rbp, -8)
        a.store(REG["rdx"], self.rbp, -16)
        if self.target == "linux":
            from . import linux_rt
            a.load(REG["rsi"], self.rbp, -8)
            a.load(REG["rdx"], self.rbp, -16)
            a.mov_imm32(REG["rax"], linux_rt.SYS_WRITE)
            a.mov_imm32(REG["rdi"], 1)            # stdout
            a.syscall()
        else:
            a.mov_imm64(REG["rcx"], -11)
            a.call_rip("GetStdHandle")
            a.mov_rr(REG["rcx"], REG["rax"])
            a.load(REG["rdx"], self.rbp, -8)
            a.load(REG["r8"], self.rbp, -16)
            a.lea_mem(REG["r9"], self.rbp, -24)
            a.xor_rr(REG["r10"], REG["r10"])
            a.store(REG["r10"], REG["rsp"], 32)
            a.call_rip("WriteFile")
        a.raw(b"\xC9")                      # leave
        a.ret()

    def _rt_strlen(self):
        a = self.asm
        a.label("__rt_strlen")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.mov_rr(REG["r10"], REG["rcx"])
        a.xor_rr(REG["r11"], REG["r11"])
        a.label("__rt_strlen_l")
        a.load_byte(REG["r8"], REG["r10"], 0)
        a.test_rr(REG["r8"], REG["r8"])
        a.jcc("je", "__rt_strlen_d")
        a.alu_ri("add", REG["r10"], 1)
        a.alu_ri("add", REG["r11"], 1)
        a.jmp("__rt_strlen_l")
        a.label("__rt_strlen_d")
        a.mov_rr(REG["rax"], REG["r11"])
        a.raw(b"\xC9")
        a.ret()

    def _rt_int_to_str(self):
        a = self.asm
        a.label("__rt_int_to_str")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(48)
        a.store(REG["rdx"], self.rbp, -8)       # 原始 buf
        a.mov_rr(REG["r8"], REG["rdx"])         # 写指针
        a.mov_rr(REG["rax"], REG["rcx"])        # 值
        a.xor_rr(REG["r11"], REG["r11"])        # 数字计数
        a.test_rr(REG["rax"], REG["rax"])
        a.jcc("jns", "__rt_ints_pos")
        a.mov_imm32(REG["r10"], 45)             # '-'
        a.store_byte(REG["r10"], REG["r8"], 0)
        a.alu_ri("add", REG["r8"], 1)
        a.neg(REG["rax"])
        a.label("__rt_ints_pos")
        a.mov_imm32(REG["r10"], 10)
        a.label("__rt_ints_l")
        a.xor_rr(REG["rdx"], REG["rdx"])
        a.udiv(REG["r10"])
        a.alu_ri("add", REG["rdx"], 48)
        a.push(REG["rdx"])
        a.alu_ri("add", REG["r11"], 1)
        a.test_rr(REG["rax"], REG["rax"])
        a.jcc("jne", "__rt_ints_l")
        a.label("__rt_ints_p")
        a.pop(REG["rcx"])
        a.store_byte(REG["rcx"], REG["r8"], 0)
        a.alu_ri("add", REG["r8"], 1)
        a.alu_ri("sub", REG["r11"], 1)
        a.jcc("jne", "__rt_ints_p")
        # 补 NUL 终止符，使结果可作为 C 字符串（strlen / 拼接）使用
        a.xor_rr(REG["r10"], REG["r10"])
        a.store_byte(REG["r10"], REG["r8"], 0)
        a.load(REG["r10"], self.rbp, -8)
        a.mov_rr(REG["rax"], REG["r8"])
        a.alu_rr("sub", REG["rax"], REG["r10"])   # 长度 = 写指针 - 原始buf
        a.raw(b"\xC9")
        a.ret()

    def _rt_concat(self):
        # RCX=left RDX=right：在 GC 堆上分配新串并拼接，RAX=新托管字符串。
        # 结果在堆上而非栈缓冲区，函数可安全返回，且无固定长度上限。
        a = self.asm
        a.label("__rt_concat")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        # 本例行 rep_movsb 会破坏 rsi/rdi（callee-saved，且 rdi 是用户保留寄存器），
        # 必须保存恢复，否则会覆盖调用方活在 rdi 里的变量。
        a.push(REG["rsi"])
        a.push(REG["rdi"])
        a.sub_rsp(64)
        a.store(REG["rcx"], self.rbp, L1)          # left
        a.store(REG["rdx"], self.rbp, L2)          # right
        # 字节长度 left
        a.call("__rt_strlen")
        a.store(REG["rax"], self.rbp, L3)          # llen
        a.load(REG["rcx"], self.rbp, L2)
        a.call("__rt_strlen")
        a.store(REG["rax"], self.rbp, L4)          # rlen
        # total = llen + rlen
        a.load(REG["rcx"], self.rbp, L3)
        a.alu_rr("add", REG["rcx"], REG["rax"])
        a.store(REG["rcx"], self.rbp, L5)          # total
        # gc_alloc(RCX=total, RDX=TAG_STR)；left/right 已在栈槽，GC 保守扫描可保护
        a.mov_imm32(REG["rdx"], TAG_STR)
        a.call("__rt_gc_alloc")                    # RAX = 新用户区
        a.store(REG["rax"], self.rbp, L6)          # newstr
        # 拷贝 left：rsi=left, rdi=newstr, rcx=llen
        a.load(REG["rsi"], self.rbp, L1)
        a.mov_rr(REG["rdi"], REG["rax"])
        a.load(REG["rcx"], self.rbp, L3)
        a.rep_movsb()
        # 拷贝 right：rsi=right, rdi=newstr+llen, rcx=rlen
        a.load(REG["rsi"], self.rbp, L2)
        a.load(REG["rdi"], self.rbp, L6)
        a.load(REG["r9"], self.rbp, L3)
        a.alu_rr("add", REG["rdi"], REG["r9"])
        a.load(REG["rcx"], self.rbp, L4)
        a.rep_movsb()
        # 写 NUL：newstr[total] = 0
        a.load(REG["rdi"], self.rbp, L6)
        a.load(REG["r9"], self.rbp, L5)
        a.xor_rr(REG["r8"], REG["r8"])
        a.store_byte_idx(REG["r8"], REG["rdi"], REG["r9"], 1, 0)
        a.load(REG["rax"], self.rbp, L6)
        a.add_rsp(64)
        a.pop(REG["rdi"])
        a.pop(REG["rsi"])
        a.raw(b"\xC9")
        a.ret()

    def _rt_repeat(self):
        # RCX=str RDX=n：str × int 重复，结果在 GC 堆上。
        # 与 c_runtime 的 rt_str_repeat 同一口径：n <= 0 或空串 → ""。
        # 以前没有这条，`"ab" * 3` 会掉到整数乘法上，把指针当整数乘，静默给错数。
        a = self.asm
        a.label("__rt_repeat")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.push(REG["rsi"])
        a.push(REG["rdi"])
        a.sub_rsp(80)
        a.store(REG["rcx"], self.rbp, L1)          # str
        a.store(REG["rdx"], self.rbp, L2)          # n
        a.alu_ri("cmp", REG["rdx"], 0)
        a.jcc("jle", "__rt_rep_empty")
        a.call("__rt_strlen")                      # RCX 仍是 str → RAX = len
        a.test_rr(REG["rax"], REG["rax"])
        a.jcc("je", "__rt_rep_empty")
        a.store(REG["rax"], self.rbp, L3)          # len
        a.load(REG["r11"], self.rbp, L2)
        a.imul_rr(REG["rax"], REG["r11"])
        a.store(REG["rax"], self.rbp, L4)          # total = len * n
        a.mov_rr(REG["rcx"], REG["rax"])
        a.mov_imm32(REG["rdx"], TAG_STR)
        a.call("__rt_gc_alloc")                    # RAX = 新用户区（内部已含 NUL 位）
        a.store(REG["rax"], self.rbp, L6)          # newstr
        a.store(REG["rax"], self.rbp, L5)          # cur 写指针
        a.xor_rr(REG["r10"], REG["r10"])
        a.store(REG["r10"], self.rbp, L7)          # k = 0
        a.label("__rt_rep_loop")
        a.load(REG["r10"], self.rbp, L7)
        a.load(REG["r11"], self.rbp, L2)
        a.alu_rr("cmp", REG["r10"], REG["r11"])
        a.jcc("jge", "__rt_rep_done")
        a.load(REG["rsi"], self.rbp, L1)
        a.load(REG["rdi"], self.rbp, L5)
        a.load(REG["rcx"], self.rbp, L3)
        a.rep_movsb()                              # rdi 前进 len 字节
        a.store(REG["rdi"], self.rbp, L5)
        a.load(REG["r10"], self.rbp, L7)
        a.alu_ri("add", REG["r10"], 1)
        a.store(REG["r10"], self.rbp, L7)
        a.jmp("__rt_rep_loop")
        a.label("__rt_rep_done")
        a.load(REG["rdi"], self.rbp, L6)
        a.load(REG["r9"], self.rbp, L4)
        a.xor_rr(REG["r8"], REG["r8"])
        a.store_byte_idx(REG["r8"], REG["rdi"], REG["r9"], 1, 0)
        a.load(REG["rax"], self.rbp, L6)
        a.jmp("__rt_rep_out")
        a.label("__rt_rep_empty")
        a.mov_imm32(REG["rcx"], 1)
        a.mov_imm32(REG["rdx"], TAG_STR)
        a.call("__rt_gc_alloc")
        a.xor_rr(REG["r10"], REG["r10"])
        a.store_byte(REG["r10"], REG["rax"], 0)    # "" 的 NUL
        a.label("__rt_rep_out")
        a.add_rsp(80)
        a.pop(REG["rdi"])
        a.pop(REG["rsi"])
        a.raw(b"\xC9")
        a.ret()

    def _rt_print_list(self):
        # RCX=list RDX=kind（0=整数元素，1=字符串元素）：打印 "[a, b]"。
        a = self.asm
        a.label("__rt_print_list")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.push(REG["rsi"])
        a.push(REG["rdi"])
        a.sub_rsp(128)
        a.store(REG["rcx"], self.rbp, L1)          # list
        a.store(REG["rdx"], self.rbp, L2)          # kind
        a.lea_rip(REG["rcx"], self.pool.get("["))
        a.mov_imm32(REG["rdx"], 1)
        a.call("__rt_write")
        a.load(REG["r9"], self.rbp, L1)
        a.load(REG["r11"], REG["r9"], LIST_LEN)
        a.store(REG["r11"], self.rbp, L4)          # len
        a.xor_rr(REG["r10"], REG["r10"])
        a.store(REG["r10"], self.rbp, L3)          # i = 0
        a.label("__rt_pl_loop")
        a.load(REG["r10"], self.rbp, L3)
        a.load(REG["r11"], self.rbp, L4)
        a.alu_rr("cmp", REG["r10"], REG["r11"])
        a.jcc("jge", "__rt_pl_done")
        a.test_rr(REG["r10"], REG["r10"])
        a.jcc("je", "__rt_pl_nosep")
        a.lea_rip(REG["rcx"], self.pool.get(", "))
        a.mov_imm32(REG["rdx"], 2)
        a.call("__rt_write")
        a.label("__rt_pl_nosep")
        a.load(REG["r9"], self.rbp, L1)
        a.load(REG["rsi"], REG["r9"], LIST_ELEMS)
        a.load(REG["r10"], self.rbp, L3)
        a.shift_imm("shl", REG["r10"], 3)
        a.load_idx(REG["rax"], REG["rsi"], REG["r10"], 1, 0)
        a.store(REG["rax"], self.rbp, L5)          # 元素值
        a.load(REG["rdx"], self.rbp, L2)
        a.alu_ri("cmp", REG["rdx"], 1)
        a.jcc("je", "__rt_pl_str")
        a.test_rr(REG["rdx"], REG["rdx"])
        a.jcc("jne", "__rt_pl_dyn")
        a.load(REG["rcx"], self.rbp, L5)
        a.lea_mem(REG["rdx"], self.rbp, -104)      # 数字缓冲（32 字节）
        a.call("__rt_int_to_str")
        a.lea_mem(REG["rcx"], self.rbp, -104)
        a.mov_rr(REG["rdx"], REG["rax"])
        a.call("__rt_write")
        a.jmp("__rt_pl_next")
        a.label("__rt_pl_dyn")
        # kind=2：元素类型运行期才定，走 dyn_tostr 再按字符串长度写出
        a.load(REG["rcx"], self.rbp, L5)
        a.call("__rt_dyn_tostr")
        a.store(REG["rax"], self.rbp, -112)        # 临时串（strlen 会破坏易失寄存器）
        a.mov_rr(REG["rcx"], REG["rax"])
        a.call("__rt_strlen")
        a.mov_rr(REG["rdx"], REG["rax"])
        a.load(REG["rcx"], self.rbp, -112)
        a.call("__rt_write")
        a.jmp("__rt_pl_next")
        a.label("__rt_pl_str")
        a.load(REG["rcx"], self.rbp, L5)
        a.call("__rt_strlen")
        a.mov_rr(REG["rdx"], REG["rax"])
        a.load(REG["rcx"], self.rbp, L5)
        a.call("__rt_write")
        a.label("__rt_pl_next")
        a.load(REG["r10"], self.rbp, L3)
        a.alu_ri("add", REG["r10"], 1)
        a.store(REG["r10"], self.rbp, L3)
        a.jmp("__rt_pl_loop")
        a.label("__rt_pl_done")
        a.lea_rip(REG["rcx"], self.pool.get("]"))
        a.mov_imm32(REG["rdx"], 1)
        a.call("__rt_write")
        a.add_rsp(128)
        a.pop(REG["rdi"])
        a.pop(REG["rsi"])
        a.raw(b"\xC9")
        a.ret()

    def _rt_tostr_helpers(self):
        # 字符串插值用：把整数/浮点直接格式化到 GC 堆上，不占函数帧缓冲。
        # RCX=值（浮点传 bit 模式） → RAX=托管字符串。
        a = self.asm
        a.label("__rt_tostr_int")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(48)
        a.store(REG["rcx"], self.rbp, L1)
        a.mov_imm32(REG["rcx"], 32)
        a.mov_imm32(REG["rdx"], TAG_STR)
        a.call("__rt_gc_alloc")                    # RAX = 32 字节用户区
        a.store(REG["rax"], self.rbp, L2)
        a.load(REG["rcx"], self.rbp, L1)
        a.mov_rr(REG["rdx"], REG["rax"])
        a.call("__rt_int_to_str")                  # 写数字，RAX=长度
        a.load(REG["rax"], self.rbp, L2)
        a.add_rsp(48)
        a.raw(b"\xC9")
        a.ret()

        a.label("__rt_tostr_float")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(48)
        a.store(REG["rcx"], self.rbp, L1)
        a.mov_imm32(REG["rcx"], 64)
        a.mov_imm32(REG["rdx"], TAG_STR)
        a.call("__rt_gc_alloc")
        a.store(REG["rax"], self.rbp, L2)
        a.load(REG["rcx"], self.rbp, L1)
        a.mov_rr(REG["rdx"], REG["rax"])
        a.call("__rt_dtoa")
        a.load(REG["rax"], self.rbp, L2)
        a.add_rsp(48)
        a.raw(b"\xC9")
        a.ret()

    def _rt_list_concat(self):
        # RCX=a RDX=b：列表拼接，结果在新列表里（元素按值复制）。
        a = self.asm
        a.label("__rt_list_concat")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.push(REG["rsi"])
        a.push(REG["rdi"])
        a.sub_rsp(80)
        a.store(REG["rcx"], self.rbp, L1)          # a
        a.store(REG["rdx"], self.rbp, L2)          # b
        a.load(REG["r11"], REG["rcx"], LIST_LEN)
        a.store(REG["r11"], self.rbp, L3)          # alen
        a.load(REG["r9"], REG["rdx"], LIST_LEN)
        a.store(REG["r9"], self.rbp, L4)           # blen
        a.alu_rr("add", REG["r11"], REG["r9"])
        a.store(REG["r11"], self.rbp, L5)          # total
        a.mov_rr(REG["rcx"], REG["r11"])
        a.call("__rt_list_new")
        a.store(REG["rax"], self.rbp, L6)          # 新列表
        a.load(REG["rdi"], REG["rax"], LIST_ELEMS)  # 目标 elems
        # 拷 a
        a.load(REG["r9"], self.rbp, L1)
        a.load(REG["rsi"], REG["r9"], LIST_ELEMS)
        a.load(REG["rcx"], self.rbp, L3)
        a.shift_imm("shl", REG["rcx"], 3)
        a.rep_movsb()
        # 拷 b（rdi 已被 rep_movsb 推到位）
        a.load(REG["r9"], self.rbp, L2)
        a.load(REG["rsi"], REG["r9"], LIST_ELEMS)
        a.load(REG["rcx"], self.rbp, L4)
        a.shift_imm("shl", REG["rcx"], 3)
        a.rep_movsb()
        a.load(REG["rax"], self.rbp, L6)
        a.add_rsp(80)
        a.pop(REG["rdi"])
        a.pop(REG["rsi"])
        a.raw(b"\xC9")
        a.ret()

    def _rt_list_repeat(self):
        # RCX=list RDX=n：列表重复。与 c_runtime 的 rt_arr_repeat 同口径：
        # n <= 0 或空表 → []；元素按值复制（每项 8 字节，指针也照搬）。
        # 以前没有这条，`[1,2] * 2` 会掉到整数乘法上静默给 0。
        a = self.asm
        a.label("__rt_list_repeat")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.push(REG["rsi"])
        a.push(REG["rdi"])
        a.sub_rsp(80)
        a.store(REG["rcx"], self.rbp, L1)          # list
        a.store(REG["rdx"], self.rbp, L2)          # n
        a.load(REG["r11"], REG["rcx"], LIST_LEN)
        a.store(REG["r11"], self.rbp, L3)          # len
        a.alu_ri("cmp", REG["rdx"], 0)
        a.jcc("jle", "__rt_lrep_empty")
        a.test_rr(REG["r11"], REG["r11"])
        a.jcc("je", "__rt_lrep_empty")
        a.mov_rr(REG["rax"], REG["r11"])
        a.load(REG["r10"], self.rbp, L2)
        a.imul_rr(REG["rax"], REG["r10"])
        a.store(REG["rax"], self.rbp, L4)          # total = len * n
        a.mov_rr(REG["rcx"], REG["rax"])
        a.call("__rt_list_new")                    # RAX = 新列表（LEN=CAP=total）
        a.store(REG["rax"], self.rbp, L6)          # newlist
        a.load(REG["r9"], REG["rax"], LIST_ELEMS)
        a.store(REG["r9"], self.rbp, L5)           # cur 写指针
        a.xor_rr(REG["r10"], REG["r10"])
        a.store(REG["r10"], self.rbp, L7)          # k = 0
        a.label("__rt_lrep_loop")
        a.load(REG["r10"], self.rbp, L7)
        a.load(REG["r11"], self.rbp, L2)
        a.alu_rr("cmp", REG["r10"], REG["r11"])
        a.jcc("jge", "__rt_lrep_done")
        a.load(REG["r9"], self.rbp, L1)
        a.load(REG["rsi"], REG["r9"], LIST_ELEMS)  # 源 elems
        a.load(REG["rdi"], self.rbp, L5)
        a.load(REG["rcx"], self.rbp, L3)
        a.shift_imm("shl", REG["rcx"], 3)          # len * 8 字节
        a.rep_movsb()
        a.store(REG["rdi"], self.rbp, L5)
        a.load(REG["r10"], self.rbp, L7)
        a.alu_ri("add", REG["r10"], 1)
        a.store(REG["r10"], self.rbp, L7)
        a.jmp("__rt_lrep_loop")
        a.label("__rt_lrep_done")
        a.load(REG["rax"], self.rbp, L6)
        a.jmp("__rt_lrep_out")
        a.label("__rt_lrep_empty")
        a.xor_rr(REG["rcx"], REG["rcx"])
        a.call("__rt_list_new")
        a.label("__rt_lrep_out")
        a.add_rsp(80)
        a.pop(REG["rdi"])
        a.pop(REG["rsi"])
        a.raw(b"\xC9")
        a.ret()

    # ---------- 函数 ----------
    def _fn_label(self, name):
        return "__fn_" + name

    def _emit_function(self, fn):
        a = self.asm
        work = self._work_size(fn)
        a.label(self._fn_label(fn.name))
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        for r in PUSH_REGS:
            a.push(r)
        a.sub_rsp(work)

        # 参数进入保留寄存器（前 4 个）；浮点参数走 XMM0-3。
        # 未在分配结果中出现的参数（函数体未使用）无需落槽，直接忽略。
        arg_regs = [REG["rcx"], REG["rdx"], REG["r8"], REG["r9"]]
        alloc, _, _, float_alloc = self.info[fn.name]
        for i, p in enumerate(fn.params):
            is_fp = self.envs[fn.name].get(p) == T_FLOAT
            if is_fp:
                if p not in float_alloc:
                    continue
                fdisp = self._float_disp(float_alloc[p], fn.name)
                if i < 4:
                    # 浮点实参在 XMM(i)，直接搬到浮点栈槽
                    a.movsd_store(i, self.rbp, fdisp)
                else:
                    # 第5+ 浮点参数在调用方栈区：取 bits 入 GPR 再入 xmm。
                    # 返回地址在 rbp+8，第 i 参数（0-based）= rbp+(16+8i)。
                    a.load(T_R10, self.rbp, 16 + 8 * i)
                    a.movq_xmm_rr(XMM0, T_R10)
                    a.movsd_store(XMM0, self.rbp, fdisp)
            elif p not in alloc:
                continue
            elif i < 4:
                self._store_to(p, arg_regs[i], fn.name)
            else:
                # 第5+ 整数参数在调用方栈区：rbp+(16+8i)
                a.load(REG["r10"], self.rbp, 16 + 8 * i)
                self._store_to(p, REG["r10"], fn.name)

        # 闭包调用：实参不足时用闭包对象里的默认值补槽
        nd = int(getattr(fn, "ndefaults", 0) or 0)
        if nd and not fn.is_method:
            npar = len(fn.params)
            skip_all = "__df_%s_0" % fn.name
            a.lea_rip(T_R10, "__call_nargs")
            a.load(T_R11, T_R10, 0)
            a.test_rr(T_R11, T_R11)
            a.jcc("je", skip_all)
            for j in range(npar - nd, npar):
                p = fn.params[j]
                if p not in alloc:
                    continue
                if self.envs[fn.name].get(p) == T_FLOAT:
                    continue          # 浮点默认值暂不走这条（未见用例）
                skip = "__df_%s_%d" % (fn.name, j + 1)
                a.lea_rip(T_R10, "__call_nargs")
                a.load(T_R11, T_R10, 0)
                a.alu_ri("sub", T_R11, 1)      # R11 = 实参个数
                a.alu_ri("cmp", T_R11, j)
                a.jcc("jg", skip)              # 实参个数 > j → 这一位已经给了
                a.lea_rip(T_R10, "__env_cur")
                a.load(T_R10, T_R10, 0)
                # 默认值排在捕获值前面：第 j 个形参的默认值在 nd 块里的第
                # (j - (npar - nd)) 个
                a.load(T_R11, T_R10,
                       self.CLOSURE_HDR + 8 * (j - (npar - nd)))
                self._store_to(p, T_R11, fn.name)
                a.label(skip)
            a.label(skip_all)
        last_line = 0
        for ins in fn.body:
            if id(ins) in self.ffi_skip:
                continue
            ln = ins.lineno
            if ln and ln != last_line:
                a.lea_rip(T_R10, G_SYM)
                a.store_imm32(T_R10, G_LINE, ln)
                last_line = ln
            self._emit_instr(ins, fn)

        a.label("__ep_" + fn.name)
        a.add_rsp(work)
        for r in reversed(PUSH_REGS):
            a.pop(r)
        a.pop(self.rbp)
        a.ret()

    def _emit_instr(self, ins, fn):
        a = self.asm
        op, aa = ins.op, ins.args
        fname = fn.name

        if op == "LABEL":
            a.label("__lb_%s_%s" % (fname, aa[0]))
        elif op == "CONST":
            if isinstance(aa[1].value, float):
                a.movsd_load_rip(XMM0, self.fpool.get(aa[1].value))
                self._store_float(aa[0], XMM0, fname)
            else:
                self._load_const(T_R10, aa[1].value)
                self._store_to(aa[0], T_R10, fname)
        elif op in ("LOAD", "MOVE"):
            if self._operand_type(aa[1], fname) == T_FLOAT:
                self._load_float_operand(aa[1], XMM0, fname)
                self._store_float(aa[0], XMM0, fname)
            else:
                self._load_operand(aa[1], T_R10, fname)
                self._store_to(aa[0], T_R10, fname)
        elif op == "STORE":
            if self._operand_type(aa[0], fname) == T_FLOAT:
                # 目标为浮点变量：值（int 或 float）统一载入 XMM0
                # （int 经 cvtsi2sd），再存浮点栈槽
                self._load_numeric_to_xmm(aa[2], XMM0, fname)
                self._store_float(aa[0], XMM0, fname)
            else:
                self._load_operand(aa[2], T_R10, fname)
                self._store_to(aa[0], T_R10, fname)
        elif op == "BINOP":
            self._emit_binop(ins, fn)
        elif op == "UNOP":
            if aa[1] == "-" and self._operand_type(aa[2], fname) == T_FLOAT:
                # 浮点取负：movq 到 GPR，翻转符号位，movq 回 XMM
                self._load_float_operand(aa[2], XMM0, fname)
                a.movq_rr_xmm(T_RAX, XMM0)
                a.mov_imm64(T_RCX, 1 << 63)
                a.alu_rr("xor", T_RAX, T_RCX)
                a.movq_xmm_rr(XMM0, T_RAX)
                self._store_float(aa[0], XMM0, fname)
            else:
                self._load_operand(aa[2], T_R10, fname)
                if aa[1] == "not":
                    a.xor_rr(T_RAX, T_RAX)
                    a.test_rr(T_R10, T_R10)
                    a.setcc("je", T_RAX)
                    a.mov_rr(T_R10, T_RAX)
                elif aa[1] == "-":
                    a.neg(T_R10)
                elif aa[1] == "~":
                    a.not_rr(T_R10)
                self._store_to(aa[0], T_R10, fname)
        elif op == "JUMP":
            a.jmp("__lb_%s_%s" % (fname, aa[0]))
        elif op == "JUMP_IF_FALSE":
            self._load_operand(aa[0], REG["r10"], fname)
            a.test_rr(REG["r10"], REG["r10"])
            a.jcc("je", "__lb_%s_%s" % (fname, aa[1]))
        elif op == "CALL":
            if id(ins) in self.ffi_desc:
                self._emit_ffi_call(ins, fn)
            else:
                self._emit_call(ins, fn)
        elif op == "RETURN":
            if self._operand_type(aa[0], fname) == T_FLOAT:
                self._load_float_operand(aa[0], XMM0, fname)
            else:
                self._load_operand(aa[0], REG["rax"], fname)
            a.jmp("__ep_" + fname)
        elif op == "PRINT":
            self._emit_print(ins, fn)
        elif op == "LIST":
            self._emit_list(ins, fname)
        elif op == "DICT":
            self._emit_dict(ins, fname)
        elif op == "INDEX":
            self._emit_index(ins, fname)
        elif op == "SETINDEX":
            self._emit_setindex(ins, fname)
        elif op == "CALLMETHOD":
            self._emit_callmethod(ins, fname)
        elif op == "ITER":
            self._emit_iter(ins, fname)
        elif op == "ITER_NEXT":
            self._emit_iter_next(ins, fname)
        elif op == "TOSTR":
            self._emit_tostr(ins, fn)
        elif op == "CONCAT":
            self._emit_concat(ins, fn)
        elif op == "NEW":
            self._emit_new(ins, fn)
        elif op == "GETATTR":
            self._emit_attrget(ins, fn)
        elif op == "SETATTR":
            self._emit_attrset(ins, fn)
        elif op == "SUPERCALL":
            self._emit_supercall(ins, fn)
        elif op == "TRY_BEGIN":
            self._emit_try_begin(ins, fname)
        elif op == "TRY_END":
            self._emit_try_end(ins, fname)
        elif op == "CATCH_BEGIN":
            self._emit_catch_begin(ins, fname)
        elif op == "ERR_MATCH":
            self._emit_err_match(ins, fname)
        elif op == "CATCH_END":
            pass
        elif op == "TRY_CLOSE":
            self._emit_try_close(ins, fname)
        elif op == "RAISE":
            self._emit_raise(ins, fn)
        elif op == "MKCLOSURE":
            self._emit_mkclosure(ins, fname)
        elif op == "CAPGET":
            self._emit_capget(ins, fn)
        elif op == "CALLVAL":
            self._emit_callval(ins, fname)
        elif op == "WITH_ENTER":
            self._emit_with_enter(ins, fname)
        elif op == "WITH_FINISH":
            self._emit_with_finish(ins, fname)

    # ---------- 函数值（闭包） ----------
    # 闭包对象用户区布局：+0 函数地址  +8 形参个数  +16 默认值个数
    #                     +24 捕获值...   末尾 默认值...
    CLOSURE_HDR = 24

    def _emit_mkclosure(self, ins, fname):
        a = self.asm
        aa = ins.args
        dst = aa[0]
        fname_lit = aa[1]
        if not (isinstance(fname_lit, Lit) and isinstance(fname_lit.value, str)):
            raise ImporException("BackendError",
                                 "闭包目标名字必须是常量（第 %s 行）" % ins.lineno,
                                 ins.lineno)
        target = self._fn_label(fname_lit.value)
        nparams = aa[2].value if isinstance(aa[2], Lit) else 0
        ndef = aa[3].value if isinstance(aa[3], Lit) else 0
        rest = list(aa[4:])
        # 参数顺序：默认值在前、捕获值在后（与 CAPGET / 补默认值的偏移一致）
        defs = rest[:ndef]
        caps = rest[ndef:]
        size = self.CLOSURE_HDR + 8 * (len(caps) + len(defs))
        a.mov_imm32(T_RCX, size)
        a.mov_imm32(T_RDX, TAG_RAW)
        a.call("__rt_gc_alloc")                 # RAX = 用户区
        a.mov_rr(T_R10, T_RAX)                  # R10 作闭包基址
        a.lea_label(T_R11, target)
        a.store(T_R11, T_R10, 0)
        a.mov_imm32(T_R11, nparams)
        a.store(T_R11, T_R10, 8)
        a.mov_imm32(T_R11, ndef)
        a.store(T_R11, T_R10, 16)
        for i, v in enumerate(defs + caps):
            self._load_operand(v, T_R11, fname)
            a.store(T_R11, T_R10, self.CLOSURE_HDR + 8 * i)
        self._store_to(dst, T_R10, fname)

    def _emit_capget(self, ins, fn):
        """CAPGET dst, k：从 __env_cur 指向的闭包里取第 k 个捕获值。

        环境布局：+24 起先是尾部默认值（ndefaults 个），再是捕获值。
        """
        a = self.asm
        dst, k = ins.args[0], ins.args[1]
        if isinstance(k, Lit):
            k = k.value
        nd = int(getattr(fn, "ndefaults", 0) or 0)
        a.lea_rip(T_R10, "__env_cur")
        a.load(T_R10, T_R10, 0)
        a.load(T_R11, T_R10, self.CLOSURE_HDR + 8 * (nd + k))
        self._store_to(dst, T_R11, fn.name)

    def _emit_callval(self, ins, fname):
        """CALLVAL dst, f, args...：闭包对象里的函数地址间接调用。

        闭包环境走全局 __env_cur：调用前保存旧值、换成新闭包，返回后再还原，
        这样被调方（含顶层函数当值用）都不需要多一个隐藏形参。
        """
        a = self.asm
        aa = ins.args
        dst, fobj = aa[0], aa[1]
        argvals = aa[2:]
        nstack = max(0, len(argvals) - 4)
        # shadow32 + 栈参数 + env 槽 + nargs 槽，16 对齐
        extra = _align16(56 + 8 * nstack)
        env_off = 32 + 8 * nstack
        narg_off = env_off + 8
        a.sub_rsp(extra)
        # 保存旧环境
        a.lea_rip(T_R10, "__env_cur")
        a.load(T_R11, T_R10, 0)
        a.store(T_R11, REG["rsp"], env_off)
        # 保存旧 __call_nargs，写成本次实参个数+1（被调方据此补默认值）
        a.lea_rip(T_R11, "__call_nargs")
        a.load(REG["r9"], T_R11, 0)
        a.store(REG["r9"], REG["rsp"], narg_off)
        a.mov_imm32(REG["r9"], len(argvals) + 1)
        a.store(REG["r9"], T_R11, 0)
        # 新环境 = 闭包
        self._load_operand(fobj, T_R11, fname)
        a.store(T_R11, T_R10, 0)
        arg_regs = [REG["rcx"], REG["rdx"], REG["r8"], REG["r9"]]
        for i, x in enumerate(argvals):
            if self._operand_type(x, fname) == T_FLOAT:
                if i < 4:
                    self._load_float_operand(x, i, fname)
                else:
                    self._load_float_operand(x, XMM5, fname)
                    a.movq_rr_xmm(T_R10, XMM5)
                    a.store(T_R10, REG["rsp"], 32 + 8 * (i - 4))
            else:
                self._load_operand(x, T_R10, fname)
                if i < 4:
                    a.mov_rr(arg_regs[i], T_R10)
                else:
                    a.store(T_R10, REG["rsp"], 32 + 8 * (i - 4))
        # 实参摆好后取函数地址，避免装载过程覆盖参数寄存器
        a.lea_rip(T_R10, "__env_cur")
        a.load(T_R10, T_R10, 0)
        a.load(T_R11, T_R10, 0)
        a.call_rr(T_R11)
        # 还原环境与 __call_nargs
        a.lea_rip(T_R10, "__env_cur")
        a.load(T_R11, REG["rsp"], env_off)
        a.store(T_R11, T_R10, 0)
        a.lea_rip(T_R10, "__call_nargs")
        a.load(T_R11, REG["rsp"], narg_off)
        a.store(T_R11, T_R10, 0)
        a.add_rsp(extra)
        self._store_to(dst, T_RAX, fname)

    def _rt_ffi(self):
        """运行时 FFI：__rt_ffi_call(RCX=DLL 句柄, RDX=函数名 cstr, R8=实参列表)。

        只做整数/字符串两种口径：静态串与托管串本体都是 NUL 结尾的 cstr，
        所以参数值原样传；返回值按 32 位有符号数符号扩展。
        """
        a = self.asm
        a.label("__rt_ffi_call")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(96)
        a.store(REG["rcx"], self.rbp, -8)    # 句柄
        a.store(REG["rdx"], self.rbp, -16)   # 名字
        a.store(REG["r8"], self.rbp, -24)    # 实参列表
        a.load(T_RCX, self.rbp, -8)
        a.load(T_RDX, self.rbp, -16)
        a.call_rip("GetProcAddress")
        a.test_rr(T_RAX, T_RAX)
        a.jcc("jne", "__ffi_ok")
        a.lea_rip(T_RCX, self.pool.get("ffi: 找不到函数"))
        a.call("__rt_abort")
        a.label("__ffi_ok")
        a.store(T_RAX, self.rbp, -32)        # 函数地址
        # 前 4 个实参（缺省 0）
        for i, off in ((0, -40), (1, -48), (2, -56), (3, -64)):
            a.load(T_RCX, self.rbp, -24)
            a.mov_imm32(T_RDX, i)
            a.call("__rt_list_mget")
            a.store(T_RAX, self.rbp, off)
        a.load(T_RCX, self.rbp, -40)
        a.load(T_RDX, self.rbp, -48)
        a.load(T_R8, self.rbp, -56)
        a.load(T_R9, self.rbp, -64)
        a.load(T_RAX, self.rbp, -32)
        a.call_rr(T_RAX)
        a.shift_imm("shl", T_RAX, 32)        # int32 返回值符号扩展
        a.shift_imm("sar", T_RAX, 32)
        a.mov_rr(REG["rsp"], self.rbp)
        a.pop(self.rbp)
        a.ret()

    def _rt_modules(self):
        """模块对象运行时。

        模块 = 带 "__modname__" 键的字典（键值是模块名静态串），所以模块
        对象的成员读写全部复用字典助手；同名模块在建表时按名字常量地址去重，
        保证 `m == m` 之类的身份比较成立。
        """
        a = self.asm
        key = self.pool.get("__modname__")
        left = self.pool.get("<Impor 模块 ")
        right = self.pool.get(">")

        # __rt_mod_marker(RCX=值) -> RAX=1/0：是不是模块对象
        a.label("__rt_mod_marker")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(48)
        a.test_rr(REG["rcx"], REG["rcx"])
        a.jcc("je", "__mm_no")
        a.mov_imm32(T_R11, 0x10000)          # 小于它的值不是堆指针
        a.alu_rr("cmp", REG["rcx"], T_R11)
        a.jcc("jl", "__mm_no")     # 有符号比较：-1 之类负值也算非指针
        a.load(T_R11, REG["rcx"], -8)        # 块头 tag
        a.alu_ri("cmp", T_R11, 3)            # TAG_DICT
        a.jcc("jne", "__mm_no")
        a.lea_rip(T_RDX, key)
        a.xor_rr(T_R8, T_R8)
        a.call("__rt_dict_get_or")
        a.test_rr(T_RAX, T_RAX)
        a.jcc("je", "__mm_no")
        a.mov_imm32(T_RAX, 1)
        a.jmp("__mm_out")
        a.label("__mm_no")
        a.xor_rr(T_RAX, T_RAX)
        a.label("__mm_out")
        a.mov_rr(REG["rsp"], self.rbp)
        a.pop(self.rbp)
        a.ret()

        # __rt_module_new(RCX=模块名静态串, R8=成员字典) -> RAX=模块对象
        a.label("__rt_module_new")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(96)
        a.store(REG["rcx"], self.rbp, -8)    # 名字
        a.store(REG["r8"], self.rbp, -16)    # 字典
        a.lea_rip(T_R9, "__mod_tab")
        a.lea_rip(T_R11, "__mod_cnt")
        a.load(T_R11, T_R11, 0)
        a.xor_rr(T_RDX, T_RDX)               # i
        a.label("__mn_scan")
        a.alu_rr("cmp", T_RDX, T_R11)
        a.jcc("jge", "__mn_miss")
        a.mov_rr(T_RAX, T_RDX)
        a.shift_imm("shl", T_RAX, 5)         # i*32
        a.alu_rr("add", T_RAX, T_R9)
        a.load(T_RCX, T_RAX, 0)
        a.load(T_R8, self.rbp, -8)
        a.alu_rr("cmp", T_RCX, T_R8)
        a.jcc("je", "__mn_hit")
        a.alu_ri("add", T_RDX, 1)
        a.jmp("__mn_scan")
        a.label("__mn_hit")
        a.load(T_RAX, T_RAX, 16)
        a.jmp("__mn_out")
        a.label("__mn_miss")
        # 打上模块标记
        a.load(T_RCX, self.rbp, -16)
        a.lea_rip(T_RDX, key)
        a.load(T_R8, self.rbp, -8)
        a.call("__rt_dict_store")
        # 记进缓存表（r9 / r11 是易失寄存器，call 之后要重新装）
        a.lea_rip(T_R9, "__mod_tab")
        a.lea_rip(T_R11, "__mod_cnt")
        a.load(T_R11, T_R11, 0)
        a.mov_rr(T_RAX, T_R11)
        a.shift_imm("shl", T_RAX, 5)
        a.alu_rr("add", T_RAX, T_R9)
        a.load(T_R8, self.rbp, -8)
        a.store(T_R8, T_RAX, 0)
        a.load(T_R8, self.rbp, -16)
        a.store(T_R8, T_RAX, 16)
        a.alu_ri("add", T_R11, 1)
        a.lea_rip(T_R10, "__mod_cnt")
        a.store(T_R11, T_R10, 0)
        a.load(T_RAX, self.rbp, -16)
        a.label("__mn_out")
        a.mov_rr(REG["rsp"], self.rbp)
        a.pop(self.rbp)
        a.ret()

        # __rt_mod_print(RCX=模块)：<Impor 模块 NAME>
        a.label("__rt_mod_print")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(48)
        a.store(REG["rcx"], self.rbp, -8)
        a.lea_rip(T_RCX, left)
        a.mov_imm32(T_RDX, len("<Impor 模块 ".encode("utf-8")))
        a.call("__rt_write")
        a.load(T_RCX, self.rbp, -8)
        a.lea_rip(T_RDX, key)
        a.xor_rr(T_R8, T_R8)
        a.call("__rt_dict_get_or")
        a.store(T_RAX, self.rbp, -16)
        a.mov_rr(T_RCX, T_RAX)
        a.call("__rt_strlen")
        a.mov_rr(T_RDX, T_RAX)
        a.load(T_RCX, self.rbp, -16)
        a.call("__rt_write")
        a.lea_rip(T_RCX, right)
        a.mov_imm32(T_RDX, 1)
        a.call("__rt_write")
        a.mov_rr(REG["rsp"], self.rbp)
        a.pop(self.rbp)
        a.ret()

        # __rt_mod_call(RCX=模块, RDX=成员名, R9=&实参缓冲, [rsp+32]=实参个数)
        a.label("__rt_mod_call")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(176)
        a.store(REG["rcx"], self.rbp, -40)   # 模块
        a.store(REG["rdx"], self.rbp, -48)   # 成员名
        a.store(REG["r9"], self.rbp, -56)    # 实参缓冲
        a.load(T_RAX, self.rbp, 48)          # 第 5 个实参：个数
        a.store(T_RAX, self.rbp, -64)
        a.load(T_RCX, self.rbp, -40)
        a.load(T_RDX, self.rbp, -48)
        a.xor_rr(T_R8, T_R8)
        a.call("__rt_dict_get_or")
        a.test_rr(T_RAX, T_RAX)
        a.jcc("je", "__mc_bad")
        a.store(T_RAX, self.rbp, -72)        # 闭包
        # 换环境
        a.lea_rip(T_R10, "__env_cur")
        a.load(T_R11, T_R10, 0)
        a.store(T_R11, self.rbp, -80)
        a.store(T_RAX, T_R10, 0)
        # 实参个数
        a.lea_rip(T_R11, "__call_nargs")
        a.load(T_R10, T_R11, 0)
        a.store(T_R10, self.rbp, -88)
        a.load(T_RAX, self.rbp, -64)
        a.alu_ri("add", T_RAX, 1)
        a.store(T_RAX, T_R11, 0)
        # 前 4 个实参进寄存器
        a.load(T_R9, self.rbp, -56)
        a.load(T_RCX, T_R9, 0)
        a.load(T_RDX, T_R9, 8)
        a.load(T_R8, T_R9, 16)
        a.load(T_R9, T_R9, 24)
        a.load(T_RAX, self.rbp, -72)
        a.load(T_R11, T_RAX, 0)
        a.call_rr(T_R11)
        # 还原
        a.lea_rip(T_R10, "__env_cur")
        a.load(T_R11, self.rbp, -80)
        a.store(T_R11, T_R10, 0)
        a.lea_rip(T_R10, "__call_nargs")
        a.load(T_R11, self.rbp, -88)
        a.store(T_R11, T_R10, 0)
        a.mov_rr(REG["rsp"], self.rbp)
        a.pop(self.rbp)
        a.ret()
        a.label("__mc_bad")
        a.lea_rip(T_RCX, self.pool.get("key"))
        a.call("__rt_abort")

    def _emit_with_enter(self, ins, fname):
        """WITH_ENTER dst, obj：有 __enter__ 就调它，否则绑定对象本身。"""
        a = self.asm
        dst, obj = ins.args[0], ins.args[1]
        cls = self._class_of(obj, fname)
        lbl = self._method_label(cls, "__enter__") if cls else None
        if lbl is None:
            self._load_operand(obj, T_RAX, fname)
            self._store_to(dst, T_RAX, fname)
            return
        self._emit_direct_call(lbl, [obj], fname)
        self._store_to(dst, T_RAX, fname)

    def _emit_with_finish(self, ins, fname):
        """WITH_FINISH obj, excf：调 __exit__ 或 close，并按返回值决定吞/重抛。"""
        a = self.asm
        obj, excf = ins.args[0], ins.args[1]
        cls = self._class_of(obj, fname)
        exit_lbl = self._method_label(cls, "__exit__") if cls else None
        wants_t = 0
        if exit_lbl is not None:
            wants_t = 1
        else:
            exit_lbl = self._method_label(cls, "close") if cls else None
        done = self._exc_uniq("__wf_done")
        if exit_lbl is None:
            # 没有收尾方法：异常在飞行中就原样重抛
            self._load_operand(excf, T_RAX, fname)
            a.test_rr(T_RAX, T_RAX)
            a.jcc("je", done)
            a.call("__rt_unwind")
            a.label(done)
            return
        self._load_operand(excf, T_RDX, fname)
        self._load_operand(obj, T_RCX, fname)
        a.lea_label(T_R8, self._fn_label(exit_lbl))
        a.mov_imm32(T_R9, wants_t)
        a.call("__rt_with_finish")
        a.label(done)


    # ---------- 异常：handler 栈 + 手工展开 ----------
    def _exc_uniq(self, prefix):
        """异常相关局部标签的唯一名字。"""
        self._exc_seq = getattr(self, "_exc_seq", 0) + 1
        return "%s_%d" % (prefix, self._exc_seq)

    def _exc_debug(self, text):
        """IMPOR_EXC_DEBUG=1 时在异常路径上打标记，便于定位崩溃点。"""
        if not os.environ.get("IMPOR_EXC_DEBUG"):
            return
        a = self.asm
        a.lea_rip(T_RCX, self.pool.get(text))
        a.mov_imm32(T_RDX, len(text.encode("utf-8")))
        a.call("__rt_write")

    def _exc_rec_addr(self, depth_in_rax):
        """RAX=depth → R10=记录地址（__exc_stack + depth*EXC_REC）。"""
        a = self.asm
        a.mov_imm32(T_RCX, EXC_REC)
        a.imul_rr(T_RAX, T_RCX)
        a.lea_rip(T_R10, "__exc_stack")
        a.alu_rr("add", T_R10, T_RAX)

    def _emit_try_begin(self, ins, fname):
        a = self.asm
        tag, catch_lit, fin_lit, rh = ins.args[:4]
        catch_name = catch_lit.value if isinstance(catch_lit, Lit) else None
        fin_name = fin_lit.value if isinstance(fin_lit, Lit) else None
        a.lea_rip(T_R11, "__exc_depth")
        a.load(T_RAX, T_R11, 0)
        self._exc_rec_addr(REG["rax"])
        a.mov_rr(T_RCX, REG["rsp"])
        a.store(T_RCX, T_R10, 0)              # 进入 try 时的 rsp
        a.store(self.rbp, T_R10, 8)           # 进入 try 时的 rbp
        if catch_name:
            a.lea_label(T_RCX, "__lb_%s_%s" % (fname, catch_name))
        else:
            a.mov_imm32(T_RCX, 0)
        a.store(T_RCX, T_R10, 16)             # catch 落点（0 = 只带 finally）
        if fin_name:
            a.lea_label(T_RCX, "__lb_%s_%s" % (fname, fin_name))
        else:
            a.mov_imm32(T_RCX, 0)
        a.store(T_RCX, T_R10, 24)             # finally 落点
        for i, r in enumerate(REAL_REGS):     # 保留寄存器快照（跨帧展开时还原）
            a.store(r, T_R10, 32 + 8 * i)
        a.lea_rip(T_R11, "__exc_depth")
        a.load(T_RAX, T_R11, 0)
        a.alu_ri("add", T_RAX, 1)
        a.store(T_RAX, T_R11, 0)

    def _emit_try_end(self, ins, fname):
        a = self.asm
        a.lea_rip(T_R11, "__exc_depth")
        a.load(T_RAX, T_R11, 0)
        a.alu_ri("sub", T_RAX, 1)
        a.store(T_RAX, T_R11, 0)
        self._exc_rec_addr(REG["rax"])
        a.load(T_RCX, T_R10, 24)              # 正常出口：跳到 finally 标签
        skip = self._exc_uniq("__exc_try_end_skip")
        a.test_rr(T_RCX, T_RCX)
        a.jcc("je", skip)
        a.jmp_rr(T_RCX)
        a.label(skip)

    def _emit_catch_begin(self, ins, fname):
        a = self.asm
        errvar = ins.args[1]
        self._exc_debug("[C]")
        a.lea_rip(T_R11, "__exc_msg")
        a.load(T_R10, T_R11, 0)
        self._store_to(errvar, T_R10, fname)

    def _emit_err_match(self, ins, fname):
        a = self.asm
        dst, ty_lit = ins.args[0], ins.args[1]
        name = ty_lit.value if isinstance(ty_lit, Lit) else str(ty_lit)
        a.lea_rip(T_RCX, self.pool.get(name))
        a.mov_imm32(T_RDX, len(name.encode("utf-8")))
        a.call("__rt_exc_match")
        self._store_to(dst, REG["rax"], fname)

    def _emit_try_close(self, ins, fname):
        a = self.asm
        rh = ins.args[1]
        skip = self._exc_uniq("__exc_close_skip")
        self._load_operand(rh, T_R10, fname)
        a.test_rr(T_R10, T_R10)
        a.jcc("je", skip)
        a.call("__rt_unwind")
        a.label(skip)

    def _emit_raise(self, ins, fn):
        a = self.asm
        ty, msg = ins.args[0], ins.args[1]
        name = ty.value if isinstance(ty, Lit) else str(ty)
        a.lea_rip(T_RCX, self.pool.get(name))
        a.mov_imm32(T_RDX, len(name.encode("utf-8")))
        self._load_operand(msg, T_R8, fn.name)
        a.call("__rt_raise")

    # ---------- 对象：NEW / 属性读写 / super ----------
    def _emit_new(self, ins, fn):
        a = self.asm
        aa = ins.args
        dst, cls_lit = aa[0], aa[1]
        cls = cls_lit.value if isinstance(cls_lit, Lit) else None
        info = self.class_info.get(cls) if cls else None
        if info is None:
            raise ImporException(
                "BackendError",
                "原生后端不认识的类 %s（第 %s 行）；请改用 `impor run`"
                % (cls, ins.lineno), ins.lineno)
        nfields = len(info["fields"])
        # 实例就是一个"长度 = 字段数"的列表：字段值住在 elems 里，
        # GC 的 list 遍历天然会把字段里的对象标活，不需要新增 tag。
        a.mov_imm32(T_RCX, max(nfields, 1))
        a.call("__rt_list_new")
        self._store_to(dst, T_RAX, fn.name)
        # 字段默认值（类体的 set self.x = ...）：先基类再本类，保证继承字段有值
        chain = []
        cur, seen = cls, 0
        while cur and seen < 32:
            chain.append(cur)
            info2 = self.class_info.get(cur)
            cur = info2["base"] if info2 else None
            seen += 1
        for name in reversed(chain):
            init_name = "%s$fields" % name
            if init_name in self.fnset:
                self._load_operand(dst, T_RCX, fn.name)
                a.call(self._fn_label(init_name))
        args = list(aa[2:])
        if not args:
            return
        ctor = self._method_label(cls, "__init__")
        if ctor:
            self._emit_direct_call(ctor, [dst] + args, fn.name)
            return
        # struct 式构造：实参按字段顺序落值
        for i, x in enumerate(args):
            if i >= nfields:
                break
            self._load_operand(x, T_R8, fn.name)
            self._load_operand(dst, T_R10, fn.name)
            a.load(REG["rsi"], T_R10, LIST_ELEMS)
            a.mov_imm32(T_R9, 8 * i)
            a.store_idx(T_R8, REG["rsi"], T_R9, 1, 0)

    def _emit_direct_call(self, callee_label, argvals, fname):
        """按 Win64 约定（RCX/RDX/R8/R9 + 栈）调用一个已知函数名/标签。"""
        a = self.asm
        arg_regs = [REG["rcx"], REG["rdx"], REG["r8"], REG["r9"]]
        for i, x in enumerate(argvals):
            is_fp = self._operand_type(x, fname) == T_FLOAT
            if is_fp:
                if i < 4:
                    self._load_float_operand(x, i, fname)
                else:
                    self._load_float_operand(x, XMM5, fname)
                    a.movq_rr_xmm(T_R10, XMM5)
                    a.store(T_R10, REG["rsp"], 32 + 8 * (i - 4))
            else:
                self._load_operand(x, REG["r10"], fname)
                if i < 4:
                    a.mov_rr(arg_regs[i], REG["r10"])
                else:
                    a.store(REG["r10"], REG["rsp"], 32 + 8 * (i - 4))
        if callee_label.startswith("__fn_"):
            a.call(callee_label)
        else:
            a.call(self._fn_label(callee_label))

    def _emit_attrget(self, ins, fn):
        a = self.asm
        dst, obj, attr_lit = ins.args
        cls = self._class_of(obj, fn.name)
        idx = self._field_index(cls, attr_lit.value) if cls else None
        if idx is None and attr_lit.value == "msg" \
                and self._operand_type(obj, fn.name) in (T_STR, T_UNKNOWN):
            # 异常值在原生后端就是消息字符串，e.msg 直接取它本身
            self._load_operand(obj, T_R10, fn.name)
            self._store_to(dst, T_R10, fn.name)
            return
        if idx is None:
            # 模块对象（以及普通字典）的成员：运行期按键取
            self._load_operand(obj, T_RCX, fn.name)
            a.lea_rip(T_RDX, self.pool.get(attr_lit.value))
            a.xor_rr(T_R8, T_R8)
            a.call("__rt_dict_get_or")
            self._store_to(dst, T_RAX, fn.name)
            return
        self._load_operand(obj, T_R10, fn.name)
        a.load(REG["rsi"], T_R10, LIST_ELEMS)
        a.mov_imm32(T_R9, 8 * idx)
        a.load_idx(T_RAX, REG["rsi"], T_R9, 1, 0)
        self._store_to(dst, T_RAX, fn.name)

    def _emit_attrset(self, ins, fn):
        a = self.asm
        obj, attr_lit, val = ins.args
        cls = self._class_of(obj, fn.name)
        idx = self._field_index(cls, attr_lit.value) if cls else None
        if idx is None:
            raise ImporException(
                "BackendError",
                "原生后端无法静态确定 %s.%s 的字段位置（第 %s 行）；请改用 `impor run`"
                % (cls or "?", attr_lit.value, ins.lineno), ins.lineno)
        self._load_operand(val, T_R8, fn.name)
        self._load_operand(obj, T_R10, fn.name)
        a.load(REG["rsi"], T_R10, LIST_ELEMS)
        a.mov_imm32(T_R9, 8 * idx)
        a.store_idx(T_R8, REG["rsi"], T_R9, 1, 0)

    def _emit_supercall(self, ins, fn):
        aa = ins.args
        dst, cur_cls_lit, method_lit = aa[0], aa[1], aa[2]
        cur = cur_cls_lit.value if isinstance(cur_cls_lit, Lit) else None
        info = self.class_info.get(cur) if cur else None
        label = self._method_label(info["base"], method_lit.value) if info else None
        if label is None:
            raise ImporException(
                "BackendError",
                "原生后端找不到 super().%s()（第 %s 行）；请改用 `impor run`"
                % (method_lit.value, ins.lineno), ins.lineno)
        self_op = fn.params[0] if fn.params else None
        self._emit_direct_call(label, [self_op] + list(aa[3:]), fn.name)
        self._store_to(dst, T_RAX, fn.name)

    # ---------- 字符串插值 ----------
    def _emit_tostr(self, ins, fn):
        a = self.asm
        dst, x = ins.args[0], ins.args[1]
        xt = self._operand_type(x, fn.name)
        if xt == T_STR:
            self._load_operand(x, T_R10, fn.name)
            self._store_to(dst, T_R10, fn.name)
        elif xt == T_BOOL:
            n = self._b_n
            self._b_n += 1
            self._load_operand(x, T_R10, fn.name)
            a.test_rr(T_R10, T_R10)
            a.jcc("je", "__ts_f_%d" % n)
            a.lea_rip(T_RAX, self.pool.get("True"))
            a.jmp("__ts_m_%d" % n)
            a.label("__ts_f_%d" % n)
            a.lea_rip(T_RAX, self.pool.get("False"))
            a.label("__ts_m_%d" % n)
            self._store_to(dst, T_RAX, fn.name)
        elif xt == T_FLOAT:
            self._load_float_operand(x, XMM0, fn.name)
            a.movq_rr_xmm(T_RCX, XMM0)
            a.call("__rt_tostr_float")
            self._store_to(dst, T_RAX, fn.name)
        else:
            # 静态类型不明：运行时看它是不是托管字符串，再决定格式化方式
            if xt == T_UNKNOWN:
                self._load_operand(x, T_RCX, fn.name)
                a.call("__rt_dyn_tostr")
                self._store_to(dst, T_RAX, fn.name)
                self.envs[fn.name][dst] = T_STR
                return
            self._load_operand(x, T_RCX, fn.name)
            a.call("__rt_tostr_int")
            self._store_to(dst, T_RAX, fn.name)
        self.envs[fn.name][dst] = T_STR

    def _emit_concat(self, ins, fn):
        a = self.asm
        dst, parts = ins.args[0], list(ins.args[1:])
        parts = [p for p in parts
                 if not (isinstance(p, Lit) and p.value == "")]
        if not parts:
            a.lea_rip(T_RAX, self.pool.get(""))
            self._store_to(dst, T_RAX, fn.name)
            self.envs[fn.name][dst] = T_STR
            return
        self._load_operand(parts[0], T_RCX, fn.name)
        for p in parts[1:]:
            self._store_to(dst, T_RCX, fn.name)     # 中间结果先落槽，避免被 load 覆盖
            self._load_operand(p, T_RDX, fn.name)
            a.call("__rt_concat")
            a.mov_rr(T_RCX, T_RAX)
        self._store_to(dst, T_RCX, fn.name)
        self.envs[fn.name][dst] = T_STR

    # ---------- 容器指令 ----------
    def _emit_list(self, ins, fname):
        a = self.asm
        dst, items = ins.args[0], ins.args[1:]
        n = len(items)
        a.mov_imm32(T_RCX, n)
        a.call("__rt_list_new")
        self._store_to(dst, T_RAX, fname)
        for i, item in enumerate(items):
            self._load_operand(dst, T_RCX, fname)
            a.mov_imm32(T_RDX, i)
            self._load_operand(item, T_R8, fname)
            a.call("__rt_list_set")

    def _emit_dict(self, ins, fname):
        a = self.asm
        dst = ins.args[0]
        flat = ins.args[1:]
        npair = len(flat) // 2
        a.mov_imm32(T_RCX, npair)
        a.call("__rt_dict_new")
        self._store_to(dst, T_RAX, fname)
        for j in range(npair):
            key = flat[2 * j]
            val = flat[2 * j + 1]
            self._load_operand(dst, T_RCX, fname)
            self._load_operand(key, T_RDX, fname)
            self._load_operand(val, T_R8, fname)
            a.call("__rt_dict_store")

    def _emit_index(self, ins, fname):
        a = self.asm
        dst, base, idx = ins.args
        btype = self._operand_type(base, fname)
        if btype == T_STR:
            self._load_operand(base, T_RCX, fname)
            self._load_operand(idx, T_RDX, fname)
            a.call("__rt_str_char")
            self._store_to(dst, T_RAX, fname)
            return
        self._load_operand(base, T_RCX, fname)
        self._load_operand(idx, T_RDX, fname)
        if btype == T_DICT:
            a.call("__rt_dict_get")
        else:
            a.call("__rt_list_get")
        self._store_to(dst, T_RAX, fname)

    def _emit_setindex(self, ins, fname):
        a = self.asm
        container, idx, val = ins.args
        ctype = self._operand_type(container, fname)
        self._load_operand(container, T_RCX, fname)
        self._load_operand(idx, T_RDX, fname)
        self._load_operand(val, T_R8, fname)
        if ctype == T_DICT:
            a.call("__rt_dict_store")
        else:
            a.call("__rt_list_store")

    def _emit_callmethod(self, ins, fname):
        a = self.asm
        dst, obj, method_lit, margs = (
            ins.args[0], ins.args[1], ins.args[2], ins.args[3:])
        method = method_lit.value
        cls = self._class_of(obj, fname)
        if cls:
            label = self._method_label(cls, method)
            if label is None:
                raise ImporException(
                    "BackendError",
                    "原生后端在类 %s 上找不到方法 %s（第 %s 行）；请改用 `impor run`"
                    % (cls, method, ins.lineno), ins.lineno)
            self._emit_direct_call(label, [obj] + list(margs), fname)
            self._store_to(dst, T_RAX, fname)
            return
        if method == "append":
            self._load_operand(obj, T_RCX, fname)
            self._load_operand(margs[0], T_RDX, fname)
            a.call("__rt_list_append")
            self._store_to(dst, T_RAX, fname)
            return
        if method == "get":
            if self._operand_type(obj, fname) == T_DICT:
                self._load_operand(obj, T_RCX, fname)
                self._load_operand(margs[0], T_RDX, fname)
                if len(margs) > 1:
                    self._load_operand(margs[1], T_R8, fname)
                else:
                    a.xor_rr(T_R8, T_R8)          # 未命中给 nil(0)
                a.call("__rt_dict_get_or")
                self._store_to(dst, T_RAX, fname)
                return
            self._load_operand(obj, T_RCX, fname)
            self._load_operand(margs[0], T_RDX, fname)
            a.call("__rt_list_mget")
            self._store_to(dst, T_RAX, fname)
            return
        if method == "has" and self._operand_type(obj, fname) == T_DICT:
            self._load_operand(obj, T_RCX, fname)
            self._load_operand(margs[0], T_RDX, fname)
            a.call("__rt_dict_contains")
            self._store_to(dst, T_RAX, fname)
            self.envs[fname][dst] = T_BOOL
            return
        if method == "set":
            self._load_operand(obj, T_RCX, fname)
            self._load_operand(margs[0], T_RDX, fname)
            self._load_operand(margs[1], T_R8, fname)
            a.call("__rt_list_mset")
            a.xor_rr(T_RAX, T_RAX)
            self._store_to(dst, T_RAX, fname)
            return
        if self._operand_type(obj, fname) in (T_DICT, T_UNKNOWN):
            # 模块成员调用：取成员（闭包）后按闭包约定间接调用
            nargs = len(margs)
            bufsz = 8 * max(4, nargs)
            frac = _align16(40 + bufsz)
            a.sub_rsp(frac)
            for i, x in enumerate(margs):
                self._load_operand(x, T_R10, fname)
                a.store(T_R10, REG["rsp"], 40 + 8 * i)
            a.mov_imm32(T_R10, nargs)
            a.store(T_R10, REG["rsp"], 32)
            self._load_operand(obj, T_RCX, fname)
            a.lea_rip(T_RDX, self.pool.get(method))
            a.lea_mem(T_R9, REG["rsp"], 40)
            a.call("__rt_mod_call")
            a.add_rsp(frac)
            self._store_to(dst, T_RAX, fname)
            return
        raise ImporException(
            "BackendError",
            "原生后端暂不支持列表方法 %s（第 %s 行）；请改用 `impor run`"
            % (method, ins.lineno), ins.lineno)

    def _emit_iter(self, ins, fname):
        a = self.asm
        dst, src = ins.args
        self._load_operand(src, T_RCX, fname)
        a.call("__rt_iter_new")
        self._store_to(dst, T_RAX, fname)

    def _emit_iter_next(self, ins, fname):
        a = self.asm
        dst, it, endlabel = ins.args
        end_sym = "__lb_%s_%s" % (fname, endlabel)
        self._load_operand(it, T_R10, fname)
        a.load(T_R11, T_R10, ITER_LIST)          # list
        a.load(T_R9, T_R10, ITER_IDX)            # idx
        a.load(T_R8, T_R11, LIST_LEN)            # len
        a.alu_rr("cmp", T_R9, T_R8)
        a.jcc("jae", end_sym)                    # idx >= len -> 结束
        a.load(T_R8, T_R11, LIST_ELEMS)
        a.mov_rr(T_RCX, T_R9)
        a.shift_imm("shl", T_RCX, 3)
        a.load_idx(T_RAX, T_R8, T_RCX, 1, 0)     # elems[idx]
        self._store_to(dst, T_RAX, fname)
        a.alu_ri("add", T_R9, 1)
        a.store(T_R9, T_R10, ITER_IDX)           # idx += 1

    def _emit_binop(self, ins, fn):
        a = self.asm
        aa = ins.args
        dst, op = aa[0], aa[1]
        tl = self._operand_type(aa[2], fn.name)
        tr = self._operand_type(aa[3], fn.name)
        any_float = tl == T_FLOAT or tr == T_FLOAT
        # `in` / `not in`：列表按元素比较、字典查键、字符串查子串
        if op in ("in", "not in"):
            negate = op == "not in"
            if tr == T_DICT:
                self._load_operand(aa[3], T_RCX, fn.name)
                self._load_operand(aa[2], T_RDX, fn.name)
                a.call("__rt_dict_contains")
            elif tr == T_STR or (tr == T_UNKNOWN and tl == T_STR):
                self._load_operand(aa[3], T_RCX, fn.name)
                self._load_operand(aa[2], T_RDX, fn.name)
                a.call("__rt_str_contains")
            elif tr == T_LIST or tl in (T_INT, T_STR, T_UNKNOWN):
                kind = self.list_kind.get((fn.name, aa[3]))
                if kind == "s":
                    k = 1
                elif kind == "i":
                    k = 0
                elif tl == T_STR:
                    k = 1
                elif tl in (T_INT, T_FLOAT):
                    k = 0
                else:
                    k = 2                 # 元素种类未知/是列表：交给 __rt_eq_any
                self._load_operand(aa[3], T_RCX, fn.name)
                self._load_operand(aa[2], T_RDX, fn.name)
                a.mov_imm32(T_R8, k)
                a.call("__rt_list_contains")
            else:
                raise ImporException(
                    "BackendError",
                    "原生后端暂不支持对 %s 做 `in` 判断（第 %s 行）；请改用 `impor run`"
                    % ("该类型", ins.lineno), ins.lineno)
            if negate:
                a.xor_rr(T_R11, T_R11)
                a.alu_rr("cmp", T_RAX, T_R11)
                a.setcc("je", T_RAX)
                a.movzx8(T_RAX, T_RAX)
            self._store_to(dst, T_RAX, fn.name)
            self.envs[fn.name][dst] = T_BOOL
            return
        # 运行时字符串拼接（str+str）：结果由 __rt_concat 在 GC 堆上分配。
        # 异构 dict 取出的值静态类型为 unknown，但运行时实际是 str：已知一侧
        # 确定为 str 时，另一侧 str/unknown 都按字符串拼接（str 不会与 int 相加）。
        if op == "+" and ((tl == T_STR and tr in (T_STR, T_UNKNOWN))
                          or (tr == T_STR and tl in (T_STR, T_UNKNOWN))):
            self._load_operand(aa[2], T_RCX, fn.name)
            self._load_operand(aa[3], T_RDX, fn.name)
            a.call("__rt_concat")
            self._store_to(dst, T_RAX, fn.name)
            return
        # list + list = 拼接：新列表在 GC 堆上，元素按值复制。
        if op == "+" and tl == T_LIST and tr == T_LIST:
            self._load_operand(aa[2], T_RCX, fn.name)
            self._load_operand(aa[3], T_RDX, fn.name)
            a.call("__rt_list_concat")
            self._store_to(dst, T_RAX, fn.name)
            return
        # list × int = 重复：由 __rt_list_repeat 分配新列表并逐项复制。
        if op == "*" and ((tl == T_LIST and tr in (T_INT, T_UNKNOWN))
                          or (tr == T_LIST and tl in (T_INT, T_UNKNOWN))):
            if tl == T_LIST:
                self._load_operand(aa[2], T_RCX, fn.name)
                self._load_operand(aa[3], T_RDX, fn.name)
            else:
                self._load_operand(aa[3], T_RCX, fn.name)
                self._load_operand(aa[2], T_RDX, fn.name)
            a.call("__rt_list_repeat")
            self._store_to(dst, T_RAX, fn.name)
            return
        # str × int = 重复：由 __rt_repeat 在 GC 堆上分配。必须排在浮点/整数乘法之前，
        # 否则字符串指针会被当整数参与 imul（历史上 8 个用例就是这样静默算错的）。
        if op == "*" and ((tl == T_STR and tr in (T_INT, T_UNKNOWN))
                          or (tr == T_STR and tl in (T_INT, T_UNKNOWN))):
            if tl == T_STR:
                self._load_operand(aa[2], T_RCX, fn.name)
                self._load_operand(aa[3], T_RDX, fn.name)
            else:
                self._load_operand(aa[3], T_RCX, fn.name)
                self._load_operand(aa[2], T_RDX, fn.name)
            a.call("__rt_repeat")
            self._store_to(dst, T_RAX, fn.name)
            return
        # bool 是独立类型（用户 2026-12-17 定的口径）：true == 1 必须是 False，
        # 不能落到整数比较上把 true 当 1。
        if op in ("==", "!=") and ((tl == T_BOOL and tr == T_INT)
                                   or (tl == T_INT and tr == T_BOOL)):
            a.xor_rr(T_RAX, T_RAX)
            if op == "!=":
                a.mov_imm32(T_RAX, 1)
            self._store_to(dst, T_RAX, fn.name)
            return
        # 浮点算术。"/" 恒为浮点除法（int 操作数经 cvtsi2sd 转换），
        # 其余 +-* 仅在至少一个操作数为 float 时才走 SSE2 路径。
        if op in ("+", "-", "*", "/") and (any_float or op == "/"):
            self._load_numeric_to_xmm(aa[2], XMM0, fn.name)
            self._load_numeric_to_xmm(aa[3], XMM1, fn.name)
            if op == "+":
                a.addsd(XMM0, XMM1)
            elif op == "-":
                a.subsd(XMM0, XMM1)
            elif op == "*":
                a.mulsd(XMM0, XMM1)
            else:
                # 除数为零（0 或 0.0）要抛 DivisionByZero，不能静默算出 inf/NaN
                a.xorpd(XMM2, XMM2)
                a.comisd(XMM1, XMM2)
                nz = "__nodiv0_%d" % self._b_n
                self._b_n += 1
                a.jcc("jne", nz)
                a.call("__rt_divzero_trap")
                a.label(nz)
                a.divsd(XMM0, XMM1)
            self._store_float(dst, XMM0, fn.name)
            return
        # 浮点比较（结果 bool）
        if op in _CMP_CC and any_float:
            self._load_numeric_to_xmm(aa[2], XMM0, fn.name)
            self._load_numeric_to_xmm(aa[3], XMM1, fn.name)
            a.xor_rr(T_RAX, T_RAX)
            a.comisd(XMM0, XMM1)
            a.setcc(_FP_CMP_CC[op], T_RAX)
            a.mov_rr(T_R10, T_RAX)
            self._store_to(dst, T_R10, fn.name)
            return
        # 字符串相等/不等：内容比较（不能走整数指针比较，否则非驻留串恒判不等）。
        # 一侧确定 str、另一侧 str/unknown 即走内容比较（unknown 运行时为 str）。
        if op in ("==", "!=") and ((tl == T_STR and tr in (T_STR, T_UNKNOWN))
                                   or (tr == T_STR and tl in (T_STR, T_UNKNOWN))):
            self._load_operand(aa[2], T_RCX, fn.name)
            self._load_operand(aa[3], T_RDX, fn.name)
            a.call("__rt_str_eq")
            if op == "!=":
                # 内容相等 RAX=1，!= 需取反：RAX==0 时置 1
                a.test_rr(T_RAX, T_RAX)
                a.setcc("je", T_RAX)
            self._store_to(dst, T_RAX, fn.name)
            return
        # 字符串排序比较（< > <= >=）：字典序。__rt_str_cmp 返回 -1/0/1，再与 0 做有符号比较。
        # 一侧确定 str、另一侧 str/unknown 即走字典序（unknown 运行时为 str）。
        if op in ("<", ">", "<=", ">=") and ((tl == T_STR and tr in (T_STR, T_UNKNOWN))
                                             or (tr == T_STR and tl in (T_STR, T_UNKNOWN))):
            self._load_operand(aa[2], T_RCX, fn.name)
            self._load_operand(aa[3], T_RDX, fn.name)
            a.call("__rt_str_cmp")
            a.xor_rr(T_R10, T_R10)
            a.alu_rr("cmp", T_RAX, T_R10)
            a.setcc(_CMP_CC[op], T_R10)
            self._store_to(dst, T_R10, fn.name)
            return
        # 整数路径
        # 两侧均 unknown 的相等/不等：运行时动态分派（可能是字符串，也可能是 int），
        # 不能直接做整数指针比较，否则非驻留字符串恒判不等。
        if op in ("==", "!=") and tl == T_UNKNOWN and tr == T_UNKNOWN:
            self._load_operand(aa[2], T_RCX, fn.name)
            self._load_operand(aa[3], T_RDX, fn.name)
            a.call("__rt_eq_dyn")
            if op == "!=":
                a.test_rr(T_RAX, T_RAX)
                a.setcc("je", T_RAX)
            self._store_to(dst, T_RAX, fn.name)
            return
        self._load_operand(aa[2], T_R10, fn.name)
        self._load_operand(aa[3], T_R11, fn.name)
        if op in ("+", "-"):
            a.alu_rr("add" if op == "+" else "sub", T_R10, T_R11)
        elif op == "*":
            a.imul_rr(T_R10, T_R11)
        elif op in ("//", "%"):
            a.test_rr(T_R11, T_R11)
            a.jcc("je", "__rt_divzero_trap")
            a.mov_rr(T_RAX, T_R10)
            a.cqo()
            a.idiv(T_R11)
            if op == "%":
                # idiv 给截断余数；Impor 为 floor 取模：余数非零且异号时
                # 余数 += 除数（与 div 内建的 floor 商配套）
                n = self._b_n
                self._b_n += 1
                ok = "__mod_ok_%d" % n
                a.test_rr(T_RDX, T_RDX)
                a.jcc("je", ok)
                a.mov_rr(T_R8, T_R10)
                a.alu_rr("xor", T_R8, T_R11)
                a.jcc("jns", ok)
                a.alu_rr("add", T_RDX, T_R11)
                a.label(ok)
                a.mov_rr(T_R10, T_RDX)
            else:
                a.mov_rr(T_R10, T_RAX)
        elif op in _CMP_CC:
            a.xor_rr(T_RAX, T_RAX)
            a.alu_rr("cmp", T_R10, T_R11)
            a.setcc(_CMP_CC[op], T_RAX)
            a.mov_rr(T_R10, T_RAX)
        elif op in ("&", "|", "^"):
            a.alu_rr({"&": "and", "|": "or", "^": "xor"}[op], T_R10, T_R11)
        elif op in ("<<", ">>"):
            # 移位：CL 存移位量（x86 只取低 6 位，与 64 位口径一致）
            a.mov_rr(T_RCX, T_R11)
            a.shift_cl("shl" if op == "<<" else "sar", T_R10)
        self._store_to(dst, T_R10, fn.name)

    def _emit_call(self, ins, fn):
        a = self.asm
        aa = ins.args
        dst, callee = aa[0], aa[1]
        if callee in NATIVE_BUILTINS:
            self._emit_builtin_call(ins, fn)
            return
        if callee in self.class_info:
            # 模块里的类被 clink 改名成 `__m_mod_Class` 之后，`Cls(3, 4)` 这种
            # “把类当函数调用”的构造写法会以 CALL 形态出现：等价于 new + __init__。
            self._emit_new(Instr("NEW", (dst, Lit(callee)) + tuple(aa[2:]),
                                 ins.lineno), fn)
            return
        argvals = aa[2:]
        arg_regs = [REG["rcx"], REG["rdx"], REG["r8"], REG["r9"]]
        for i, x in enumerate(argvals):
            is_fp = self._operand_type(x, fn.name) == T_FLOAT
            if is_fp:
                if i < 4:
                    # 浮点实参载入 XMM(i)
                    self._load_float_operand(x, i, fn.name)
                else:
                    # 第5+ 浮点参数：用 XMM5 临时（勿碰承载参数的 XMM0-3），
                    # 取 bits 存入栈参数槽
                    self._load_float_operand(x, XMM5, fn.name)
                    a.movq_rr_xmm(T_R10, XMM5)
                    a.store(T_R10, REG["rsp"], 32 + 8 * (i - 4))
            else:
                self._load_operand(x, REG["r10"], fn.name)
                if i < 4:
                    a.mov_rr(arg_regs[i], REG["r10"])
                else:
                    a.store(REG["r10"], REG["rsp"], 32 + 8 * (i - 4))
        a.call(self._fn_label(callee))
        # 浮点返回值在 XMM0（家=浮点栈槽），整数返回值在 RAX（家=整数 alloc）
        if self.ret.get(callee) == T_FLOAT:
            self._store_float(dst, XMM0, fn.name)
        else:
            self._store_to(dst, REG["rax"], fn.name)

    # ---------- 内建调用（len/int/str/ord/chr，均单参数） ----------
    def _emit_builtin_call(self, ins, fn):
        a = self.asm
        aa = ins.args
        dst, callee = aa[0], aa[1]
        if callee == "to_str":
            # to_str 语义等同 str，归一化后复用函数末尾完整的 str 发射（全类型）
            callee = "str"
        if callee == "type_of":
            # type_of 是 type 的别名（同一套静态折叠 / 模块运行期分辨）
            callee = "type"
        if callee == "exit":
            # exit(code)：加载退出码到 RCX，调 ExitProcess 结束进程，不返回。
            code_op = aa[2] if len(aa) > 2 else Lit(0)
            self._load_operand(code_op, T_RCX, fn.name)
            a.call_rip("ExitProcess")
            return
        if callee == "to_num":
            # to_num(s)：入参为字符串。复用 __rt_int_str——其内部经 __rt_atod
            # 完整解析（自动 strip、符号、小数、指数），失败/溢出统一归零，返回整数。
            self._load_operand(aa[2], T_RCX, fn.name)
            a.call("__rt_int_str")
            self._store_to(dst, T_RAX, fn.name)
            return
        if callee == "ffi_open":
            # ffi_open("x.dll")：LoadLibraryA，失败直接中止
            n = self._b_n
            self._b_n += 1
            self._load_operand(aa[2], T_RCX, fn.name)
            a.call_rip("LoadLibraryA")
            a.test_rr(T_RAX, T_RAX)
            a.jcc("jne", "__fo_ok_%d" % n)
            a.lea_rip(T_RCX, self.pool.get("ffi: 打不开动态库"))
            a.call("__rt_abort")
            a.label("__fo_ok_%d" % n)
            self._store_to(dst, T_RAX, fn.name)
            self.envs[fn.name][dst] = T_INT
            return
        if callee == "ffi_call":
            # 运行期解析的 ffi_call：句柄 + 函数名 + 实参列表
            self._load_operand(aa[2], T_RCX, fn.name)
            self._load_operand(aa[3], T_RDX, fn.name)
            self._load_operand(aa[4], T_R8, fn.name)
            a.call("__rt_ffi_call")
            self._store_to(dst, T_RAX, fn.name)
            self.envs[fn.name][dst] = T_INT
            return
        if callee == "__module__":
            # __module__(名字常量, 成员字典)：建/取模块对象（同名复用）
            self._load_operand(aa[2], T_RCX, fn.name)
            self._load_operand(aa[3], T_R8, fn.name)
            a.call("__rt_module_new")
            self._store_to(dst, T_RAX, fn.name)
            self.envs[fn.name][dst] = T_DICT
            return
        if callee == "str_eq":
            # str_eq(a, b)：RCX=a RDX=b，逐字节比较，RAX=0/1
            self._load_operand(aa[2], T_RCX, fn.name)
            self._load_operand(aa[3], T_RDX, fn.name)
            a.call("__rt_str_eq")
            self._store_to(dst, T_RAX, fn.name)
            return
        if callee == "strcut":
            # strcut(s, st, ed)：独立 runtime 例程 __rt_strcut，RCX=s RDX=st R8=ed，
            # 返回 RAX=托管串；例程自己保存非易失寄存器。shadow 由函数 call_area 预留。
            self._load_operand(aa[2], T_RCX, fn.name)
            self._load_operand(aa[3], T_RDX, fn.name)
            self._load_operand(aa[4], T_R8, fn.name)
            a.call("__rt_strcut")
            self._store_to(dst, T_RAX, fn.name)
            return
        if callee == "fileexists":
            # GetFileAttributesW(wpath)：返回 -1(0xFFFFFFFF) 即不存在
            idx = fn.body.index(ins)
            wj = self.sys_wbuf_map[(fn.name, idx)]
            wd = self._sys_wbuf_disp(wj, fn)
            self._sys_to_wide(aa[2], wd, fn)
            frame = self._sys_call_enter(0)
            a.lea_mem(T_RCX, self.rbp, wd)
            a.call_rip("GetFileAttributesW")
            n = self._b_n
            self._b_n += 1
            a.mov_imm32(T_RDX, 0xFFFFFFFF)
            a.alu_rr("cmp", T_RAX, T_RDX)
            a.jcc("je", "__fex_%d" % n)
            a.mov_imm32(T_RAX, 1)
            a.jmp("__fexm_%d" % n)
            a.label("__fex_%d" % n)
            a.xor_rr(T_RAX, T_RAX)
            a.label("__fexm_%d" % n)
            self._store_to(dst, T_RAX, fn.name)
            self._sys_call_leave(frame)
            return
        if callee == "filemv":
            # MoveFileW(wold, wnew)：非 0 成功
            idx = fn.body.index(ins)
            wj = self.sys_wbuf_map[(fn.name, idx)]
            wd0 = self._sys_wbuf_disp(wj, fn)
            wd1 = self._sys_wbuf_disp(wj + 1, fn)
            self._sys_to_wide(aa[2], wd0, fn)
            self._sys_to_wide(aa[3], wd1, fn)
            frame = self._sys_call_enter(0)
            a.lea_mem(T_RCX, self.rbp, wd0)
            a.lea_mem(T_RDX, self.rbp, wd1)
            a.call_rip("MoveFileW")
            n = self._b_n
            self._b_n += 1
            a.test_rr(T_RAX, T_RAX)
            a.jcc("je", "__fmv_%d" % n)
            a.mov_imm32(T_RAX, 1)
            a.jmp("__fmvm_%d" % n)
            a.label("__fmv_%d" % n)
            a.xor_rr(T_RAX, T_RAX)
            a.label("__fmvm_%d" % n)
            self._store_to(dst, T_RAX, fn.name)
            self._sys_call_leave(frame)
            return
        if callee == "exedir":
            # GetModuleFileNameW 取模块路径，截到最后一个反斜杠，转回 UTF-8
            idx = fn.body.index(ins)
            wj = self.sys_wbuf_map[(fn.name, idx)]
            wd0 = self._sys_wbuf_disp(wj, fn)
            wd1 = self._sys_wbuf_disp(wj + 1, fn)
            frame = self._sys_call_enter(0)
            a.xor_rr(T_RCX, T_RCX)
            a.lea_mem(T_RDX, self.rbp, wd0)
            a.mov_imm32(T_R8, 260)
            a.call_rip("GetModuleFileNameW")
            self._sys_call_leave(frame)
            # 找最后一个反斜杠（UTF-16 0x5C）：last 存 tmp0，遍历指针 p 存 tmp1
            t0 = self._sys_tmp_disp(0, fn)
            t1 = self._sys_tmp_disp(1, fn)
            a.xor_rr(T_RAX, T_RAX)
            a.store(T_RAX, self.rbp, t0)
            a.lea_mem(T_RAX, self.rbp, wd0)
            a.store(T_RAX, self.rbp, t1)
            n0 = self._b_n
            self._b_n += 1
            a.label("__ex_lp_%d" % n0)
            a.load(T_RAX, self.rbp, t1)
            a.load_word16(T_RCX, T_RAX, 0)
            a.test_rr(T_RCX, T_RCX)
            a.jcc("je", "__ex_dn_%d" % n0)
            n1 = self._b_n
            self._b_n += 1
            a.mov_imm32(T_RDX, 0x5C)
            a.alu_rr("cmp", T_RCX, T_RDX)
            a.jcc("jne", "__ex_nx_%d" % n1)
            a.load(T_RAX, self.rbp, t1)
            a.store(T_RAX, self.rbp, t0)
            a.label("__ex_nx_%d" % n1)
            a.load(T_RAX, self.rbp, t1)
            a.alu_ri("add", T_RAX, 2)
            a.store(T_RAX, self.rbp, t1)
            a.jmp("__ex_lp_%d" % n0)
            a.label("__ex_dn_%d" % n0)
            # 在 last 处写 16 位 NUL 截断（last 为 0 则跳过）
            a.load(T_RAX, self.rbp, t0)
            n2 = self._b_n
            self._b_n += 1
            a.test_rr(T_RAX, T_RAX)
            a.jcc("je", "__ex_sk_%d" % n2)
            a.xor_rr(T_RCX, T_RCX)
            a.store_word16(T_RCX, T_RAX, 0)
            a.label("__ex_sk_%d" % n2)
            # WideCharToMultiByte(UTF8, 0, wdir, -1, out, 520, NULL, NULL)
            frame2 = self._sys_call_enter(4)
            a.mov_imm32(T_RCX, 65001)
            a.xor_rr(T_RDX, T_RDX)
            a.lea_mem(T_R8, self.rbp, wd0)
            a.mov_imm64(T_R9, 0xFFFFFFFFFFFFFFFF)
            a.lea_mem(T_R10, self.rbp, wd1)
            a.store(T_R10, REG["rsp"], 32)
            a.mov_imm32(T_R10, SYS_WBUF_BYTES)
            a.store(T_R10, REG["rsp"], 40)
            a.xor_rr(T_R10, T_R10)
            a.store(T_R10, REG["rsp"], 48)
            a.store(T_R10, REG["rsp"], 56)
            a.call_rip("WideCharToMultiByte")
            self._sys_call_leave(frame2)
            a.lea_mem(T_RCX, self.rbp, wd1)
            a.call("__rt_str_new")
            self._store_to(dst, T_RAX, fn.name)
            return
        if callee == "args":
            # GetCommandLineW + CommandLineToArgvW 解析，逐个转 UTF-8 托管串并 append
            idx = fn.body.index(ins)
            wj = self.sys_wbuf_map[(fn.name, idx)]
            wd0 = self._sys_wbuf_disp(wj, fn)
            t0 = self._sys_tmp_disp(0, fn)   # argc
            t1 = self._sys_tmp_disp(1, fn)   # argv 数组
            t2 = self._sys_tmp_disp(2, fn)   # list
            t3 = self._sys_tmp_disp(3, fn)   # i
            t4 = self._sys_tmp_disp(4, fn)   # 当前宽参数
            # 5.10.0 先清零 argc 槽：CommandLineToArgvW 只写 32 位 int，
            # 高 4 字节若残留栈垃圾，会让下方 64 位循环边界比较失效，越界读 argv 崩溃
            a.xor_rr(T_RAX, T_RAX)
            a.store(T_RAX, self.rbp, t0)
            frame = self._sys_call_enter(0)
            a.call_rip("GetCommandLineW")
            a.mov_rr(T_RCX, T_RAX)
            a.lea_mem(T_RDX, self.rbp, t0)
            a.call_rip("CommandLineToArgvW")
            a.store(T_RAX, self.rbp, t1)
            self._sys_call_leave(frame)
            # 空 list
            a.mov_imm32(T_RCX, 0)
            a.call("__rt_list_new")
            a.store(T_RAX, self.rbp, t2)
            a.mov_imm32(T_RAX, 1)
            a.store(T_RAX, self.rbp, t3)
            n0 = self._b_n
            self._b_n += 1
            a.label("__ag_lp_%d" % n0)
            a.load(T_RAX, self.rbp, t3)
            a.load(T_RCX, self.rbp, t0)
            a.alu_rr("cmp", T_RAX, T_RCX)
            a.jcc("jge", "__ag_dn_%d" % n0)
            # warg = argv[i]
            a.load(T_RAX, self.rbp, t1)
            a.load(T_RCX, self.rbp, t3)
            a.load_idx(T_RDX, T_RAX, T_RCX, 8)
            a.store(T_RDX, self.rbp, t4)
            # WideCharToMultiByte 转 UTF-8 到 wd0
            frame2 = self._sys_call_enter(4)
            a.mov_imm32(T_RCX, 65001)
            a.xor_rr(T_RDX, T_RDX)
            a.load(T_R8, self.rbp, t4)
            a.mov_imm64(T_R9, 0xFFFFFFFFFFFFFFFF)
            a.lea_mem(T_R10, self.rbp, wd0)
            a.store(T_R10, REG["rsp"], 32)
            a.mov_imm32(T_R10, SYS_WBUF_BYTES)
            a.store(T_R10, REG["rsp"], 40)
            a.xor_rr(T_R10, T_R10)
            a.store(T_R10, REG["rsp"], 48)
            a.store(T_R10, REG["rsp"], 56)
            a.call_rip("WideCharToMultiByte")
            self._sys_call_leave(frame2)
            # 托管字符串
            a.lea_mem(T_RCX, self.rbp, wd0)
            a.call("__rt_str_new")
            a.mov_rr(T_RDX, T_RAX)
            a.load(T_RCX, self.rbp, t2)
            a.call("__rt_list_append")
            # i++
            a.load(T_RAX, self.rbp, t3)
            a.alu_ri("add", T_RAX, 1)
            a.store(T_RAX, self.rbp, t3)
            a.jmp("__ag_lp_%d" % n0)
            a.label("__ag_dn_%d" % n0)
            a.load(T_RAX, self.rbp, t2)
            self._store_to(dst, T_RAX, fn.name)
            return
        if callee == "fileread":
            # CreateFileW 打开 -> GetFileSizeEx -> VirtualAlloc -> ReadFile -> 托管字符串
            idx = fn.body.index(ins)
            wj = self.sys_wbuf_map[(fn.name, idx)]
            wd0 = self._sys_wbuf_disp(wj, fn)
            self._sys_to_wide(aa[2], wd0, fn)
            th = self._sys_tmp_disp(0, fn)
            ts = self._sys_tmp_disp(1, fn)
            tb = self._sys_tmp_disp(2, fn)
            tr = self._sys_tmp_disp(3, fn)
            frame = self._sys_call_enter(3)
            a.lea_mem(T_RCX, self.rbp, wd0)
            a.mov_imm32(T_RDX, 0x80000000)
            a.mov_imm32(T_R8, 1)
            a.xor_rr(T_R9, T_R9)
            a.mov_imm32(T_R10, 3)
            a.store(T_R10, REG["rsp"], 32)
            a.mov_imm32(T_R10, 0x80)
            a.store(T_R10, REG["rsp"], 40)
            a.xor_rr(T_R10, T_R10)
            a.store(T_R10, REG["rsp"], 48)
            a.call_rip("CreateFileW")
            a.store(T_RAX, self.rbp, th)
            self._sys_call_leave(frame)
            frame = self._sys_call_enter(0)
            a.load(T_RCX, self.rbp, th)
            a.lea_mem(T_RDX, self.rbp, ts)
            a.call_rip("GetFileSizeEx")
            self._sys_call_leave(frame)
            frame = self._sys_call_enter(0)
            a.xor_rr(T_RCX, T_RCX)
            a.load(T_RDX, self.rbp, ts)
            a.alu_ri("add", T_RDX, 1)
            a.mov_imm32(T_R8, 0x3000)
            a.mov_imm32(T_R9, 4)
            a.call_rip("VirtualAlloc")
            a.store(T_RAX, self.rbp, tb)
            self._sys_call_leave(frame)
            frame = self._sys_call_enter(1)
            a.load(T_RCX, self.rbp, th)
            a.load(T_RDX, self.rbp, tb)
            a.load(T_R8, self.rbp, ts)
            a.lea_mem(T_R9, self.rbp, tr)
            a.xor_rr(T_R10, T_R10)
            a.store(T_R10, REG["rsp"], 32)
            a.call_rip("ReadFile")
            self._sys_call_leave(frame)
            frame = self._sys_call_enter(0)
            a.load(T_RCX, self.rbp, th)
            a.call_rip("CloseHandle")
            self._sys_call_leave(frame)
            # buf[size] = 0（NUL 终止）
            a.load(T_RAX, self.rbp, tb)
            a.load(T_RCX, self.rbp, ts)
            a.xor_rr(T_R10, T_R10)
            a.store_byte_idx(T_R10, T_RAX, T_RCX, 1)
            a.load(T_RCX, self.rbp, tb)
            a.call("__rt_str_new")
            self._store_to(dst, T_RAX, fn.name)
            return
        if callee == "filewrite":
            # CreateFileW(CREATE_ALWAYS) -> WriteFile -> CloseHandle，返回 True
            idx = fn.body.index(ins)
            wj = self.sys_wbuf_map[(fn.name, idx)]
            wd0 = self._sys_wbuf_disp(wj, fn)
            self._sys_to_wide(aa[2], wd0, fn)
            th = self._sys_tmp_disp(0, fn)
            tl = self._sys_tmp_disp(1, fn)   # 内容字节长度
            tw = self._sys_tmp_disp(2, fn)   # 已写字节
            # 内容字节长度 = __rt_strlen(content)（WriteFile 按字节，不能用计码点的 u8len）
            self._load_operand(aa[3], T_RCX, fn.name)
            a.call("__rt_strlen")
            a.store(T_RAX, self.rbp, tl)
            frame = self._sys_call_enter(3)
            a.lea_mem(T_RCX, self.rbp, wd0)
            a.mov_imm32(T_RDX, 0x40000000)
            a.mov_imm32(T_R8, 1)
            a.xor_rr(T_R9, T_R9)
            a.mov_imm32(T_R10, 2)
            a.store(T_R10, REG["rsp"], 32)
            a.mov_imm32(T_R10, 0x80)
            a.store(T_R10, REG["rsp"], 40)
            a.xor_rr(T_R10, T_R10)
            a.store(T_R10, REG["rsp"], 48)
            a.call_rip("CreateFileW")
            a.store(T_RAX, self.rbp, th)
            self._sys_call_leave(frame)
            frame = self._sys_call_enter(1)
            a.load(T_RCX, self.rbp, th)
            self._load_operand(aa[3], T_RDX, fn.name)
            a.load(T_R8, self.rbp, tl)
            a.lea_mem(T_R9, self.rbp, tw)
            a.xor_rr(T_R10, T_R10)
            a.store(T_R10, REG["rsp"], 32)
            a.call_rip("WriteFile")
            self._sys_call_leave(frame)
            frame = self._sys_call_enter(0)
            a.load(T_RCX, self.rbp, th)
            a.call_rip("CloseHandle")
            self._sys_call_leave(frame)
            a.mov_imm32(T_RAX, 1)
            self._store_to(dst, T_RAX, fn.name)
            return
        if callee == "filewritebytes":
            # filewritebytes(path, int_list)：把 0-255 整数列表按字节写文件。
            # VirtualAlloc 准备字节缓冲（不占栈），遍历 list 逐字节填入，再
            # CreateFileW + WriteFile，最后 VirtualFree，返回 True。
            idx = fn.body.index(ins)
            n = self._b_n
            self._b_n += 1
            lb_lp = "__fwb_lp_%d" % n
            lb_done = "__fwb_done_%d" % n
            wj = self.sys_wbuf_map[(fn.name, idx)]
            wd0 = self._sys_wbuf_disp(wj, fn)
            d_list = self._sys_tmp_disp(0, fn)
            d_n = self._sys_tmp_disp(1, fn)
            d_buf = self._sys_tmp_disp(2, fn)
            d_h = self._sys_tmp_disp(3, fn)
            d_i = self._sys_tmp_disp(4, fn)
            d_wr = self._sys_tmp_disp(5, fn)
            # 保存 list 指针，取长度 n
            self._load_operand(aa[3], T_RCX, fn.name)
            a.store(T_RCX, self.rbp, d_list)
            a.call("__rt_list_len")
            a.store(T_RAX, self.rbp, d_n)
            # buf = VirtualAlloc(0, n, MEM_COMMIT_RESERVE, PAGE_READWRITE)
            frame = self._sys_call_enter(0)
            a.xor_rr(T_RCX, T_RCX)
            a.load(T_RDX, self.rbp, d_n)
            a.mov_imm32(T_R8, MEM_COMMIT_RESERVE)
            a.mov_imm32(T_R9, PAGE_READWRITE)
            a.call_rip("VirtualAlloc")
            self._sys_call_leave(frame)
            a.store(T_RAX, self.rbp, d_buf)
            # i = 0
            a.xor_rr(T_RAX, T_RAX)
            a.store(T_RAX, self.rbp, d_i)
            a.label(lb_lp)
            # if i >= n -> done
            a.load(T_R10, self.rbp, d_i)
            a.load(T_R11, self.rbp, d_n)
            a.alu_rr("cmp", T_R10, T_R11)
            a.jcc("jae", lb_done)
            # RAX = list_get(list, i)
            frame = self._sys_call_enter(0)
            a.load(T_RCX, self.rbp, d_list)
            a.load(T_RDX, self.rbp, d_i)
            a.call("__rt_list_get")
            self._sys_call_leave(frame)
            # buf[i] = (byte) RAX
            a.load(T_R10, self.rbp, d_buf)
            a.load(T_R11, self.rbp, d_i)
            a.store_byte_idx(T_RAX, T_R10, T_R11, 1, 0)
            # i += 1
            a.load(T_RAX, self.rbp, d_i)
            a.alu_ri("add", T_RAX, 1)
            a.store(T_RAX, self.rbp, d_i)
            a.jmp(lb_lp)
            a.label(lb_done)
            # 路径转宽字符
            self._sys_to_wide(aa[2], wd0, fn)
            # CreateFileW（CREATE_ALWAYS）
            frame = self._sys_call_enter(3)
            a.lea_mem(T_RCX, self.rbp, wd0)
            a.mov_imm32(T_RDX, 0x40000000)
            a.mov_imm32(T_R8, 1)
            a.xor_rr(T_R9, T_R9)
            a.mov_imm32(T_R10, 2)
            a.store(T_R10, REG["rsp"], 32)
            a.mov_imm32(T_R10, 0x80)
            a.store(T_R10, REG["rsp"], 40)
            a.xor_rr(T_R10, T_R10)
            a.store(T_R10, REG["rsp"], 48)
            a.call_rip("CreateFileW")
            self._sys_call_leave(frame)
            a.store(T_RAX, self.rbp, d_h)
            # WriteFile(h, buf, n, &written, 0)
            frame = self._sys_call_enter(1)
            a.load(T_RCX, self.rbp, d_h)
            a.load(T_RDX, self.rbp, d_buf)
            a.load(T_R8, self.rbp, d_n)
            a.lea_mem(T_R9, self.rbp, d_wr)
            a.xor_rr(T_R10, T_R10)
            a.store(T_R10, REG["rsp"], 32)
            a.call_rip("WriteFile")
            self._sys_call_leave(frame)
            # CloseHandle(h)
            frame = self._sys_call_enter(0)
            a.load(T_RCX, self.rbp, d_h)
            a.call_rip("CloseHandle")
            self._sys_call_leave(frame)
            # VirtualFree(buf, 0, MEM_RELEASE)
            frame = self._sys_call_enter(0)
            a.load(T_RCX, self.rbp, d_buf)
            a.xor_rr(T_RDX, T_RDX)
            a.mov_imm32(T_R8, MEM_RELEASE)
            a.call_rip("VirtualFree")
            self._sys_call_leave(frame)
            a.mov_imm32(T_RAX, 1)
            self._store_to(dst, T_RAX, fn.name)
            return
        if callee == "system":
            # CreateProcessW 启动 cmd.exe /c "<cmd>"，等待并取退出码。
            # 帧布局（低地址 -> 高地址）：PI(24) | SI(104) | cmdline(1040)
            rsi, rdi = REG["rsi"], REG["rdi"]
            CMDLINE_BYTES = 1040
            SI_BYTES = 104
            PI_BYTES = 24
            frame = _align16(CMDLINE_BYTES + SI_BYTES + PI_BYTES)
            a.sub_rsp(frame)
            d_pi = -frame                            # -1168
            d_si = d_pi + PI_BYTES                   # -1144
            d_cmdline = d_si + SI_BYTES              # -1040
            # 拷贝宽前缀（28 字节 = 14 字符 "cmd.exe /S /c "）到命令行最低地址
            a.lea_rip(rsi, SYS_CMD_PREFIX)
            a.lea_mem(rdi, self.rbp, d_cmdline)
            a.mov_imm32(T_RCX, 28)
            a.rep_movsb()
            # 前引号：在 cmdline+28 写宽字符 0x22，整体包裹用户命令
            a.mov_imm32(T_RAX, 0x22)
            a.store_word16(T_RAX, self.rbp, d_cmdline + 28)
            # 用户命令 UTF-8 -> UTF-16，写到 cmdline+30
            d_append = d_cmdline + 30
            mb = self._sys_call_enter(2)
            a.mov_imm32(T_RCX, 65001)
            a.xor_rr(T_RDX, T_RDX)
            self._load_operand(aa[2], T_R8, fn.name)
            a.mov_imm64(T_R9, 0xFFFFFFFFFFFFFFFF)
            a.lea_mem(T_R10, self.rbp, d_append)
            a.store(T_R10, REG["rsp"], 32)
            a.mov_imm32(T_R10, 498)
            a.store(T_R10, REG["rsp"], 40)
            a.call_rip("MultiByteToWideChar")
            self._sys_call_leave(mb)
            # RAX = 写入的宽字符数 n；后引号写到 [rbp+d_append + n*2]
            a.shift_imm("shl", T_RAX, 1)
            a.lea_mem(T_R11, self.rbp, d_append)
            a.alu_rr("add", T_R11, T_RAX)
            a.mov_imm32(T_RCX, 0x22)
            a.store_word16(T_RCX, T_R11, 0)
            # 清零 STARTUPINFOW（rdi 向高地址写 13 qword = 104 字节），设 cb=104
            a.lea_mem(rdi, self.rbp, d_si)
            a.xor_rr(T_RAX, T_RAX)
            a.mov_imm32(T_RCX, 13)
            a.rep_stosq()
            a.store_imm32(self.rbp, d_si, 104)
            # CreateProcessW：10 参数，6 个栈参数
            cp = self._sys_call_enter(6)
            a.xor_rr(T_RCX, T_RCX)
            a.lea_mem(T_RDX, self.rbp, d_cmdline)
            a.xor_rr(T_R8, T_R8)
            a.xor_rr(T_R9, T_R9)
            a.xor_rr(T_R10, T_R10)
            a.store(T_R10, REG["rsp"], 32)
            a.store(T_R10, REG["rsp"], 40)
            a.store(T_R10, REG["rsp"], 48)
            a.store(T_R10, REG["rsp"], 56)
            a.lea_mem(T_R11, self.rbp, d_si)
            a.store(T_R11, REG["rsp"], 64)
            a.lea_mem(T_R11, self.rbp, d_pi)
            a.store(T_R11, REG["rsp"], 72)
            a.call_rip("CreateProcessW")
            nfail = self._b_n
            self._b_n += 1
            a.test_rr(T_RAX, T_RAX)
            a.jcc("je", "__sys_fail_%d" % nfail)
            self._sys_call_leave(cp)
            # WaitForSingleObject(pi.hProcess, INFINITE)
            wf = self._sys_call_enter(0)
            a.load(T_RCX, self.rbp, d_pi)
            a.mov_imm64(T_RDX, 0xFFFFFFFFFFFFFFFF)
            a.call_rip("WaitForSingleObject")
            self._sys_call_leave(wf)
            # GetExitCodeProcess(pi.hProcess, &code)，code 落在已无用的 SI 区
            ge = self._sys_call_enter(0)
            a.load(T_RCX, self.rbp, d_pi)
            a.lea_mem(T_RDX, self.rbp, d_si)
            a.call_rip("GetExitCodeProcess")
            self._sys_call_leave(ge)
            a.jmp("__sys_cont_%d" % nfail)
            # 失败路径：仍在 cp 帧内，取 GetLastError 作为返回值
            a.label("__sys_fail_%d" % nfail)
            a.call_rip("GetLastError")
            a.store(T_RAX, self.rbp, d_si)
            self._sys_call_leave(cp)
            a.label("__sys_cont_%d" % nfail)
            # CloseHandle(hThread), CloseHandle(hProcess)（句柄为 0 时调用无害）
            ch = self._sys_call_enter(0)
            a.load(T_RCX, self.rbp, d_pi + 8)
            a.call_rip("CloseHandle")
            a.load(T_RCX, self.rbp, d_pi)
            a.call_rip("CloseHandle")
            self._sys_call_leave(ch)
            a.load(T_RAX, self.rbp, d_si)
            a.add_rsp(frame)
            self._store_to(dst, T_RAX, fn.name)
            return
        if callee in ("max", "min"):
            # 两参数整数版：比较后取值（相等时取左边，与解释器一致）。
            if len(aa) != 4:
                raise ImporException(
                    "BackendError",
                    "原生后端的 %s() 目前只支持两个参数（第 %s 行）；请改用 `impor run`"
                    % (callee, ins.lineno), ins.lineno)
            self._load_operand(aa[2], T_R10, fn.name)
            self._load_operand(aa[3], T_R11, fn.name)
            cc = "jge" if callee == "max" else "jle"
            n = self._b_n
            self._b_n += 1
            a.alu_rr("cmp", T_R10, T_R11)
            a.jcc(cc, "__mm_keep_%d" % n)
            a.mov_rr(T_R10, T_R11)
            a.label("__mm_keep_%d" % n)
            self._store_to(dst, T_R10, fn.name)
            return
        if callee == "div":
            # 双参数整数 floor 除法：RCX=a, RDX=b → RAX=商
            self._load_operand(aa[2], T_RCX, fn.name)
            self._load_operand(aa[3], T_RDX, fn.name)
            a.call("__rt_int_div")
            self._store_to(dst, T_RAX, fn.name)
            return
        if callee == "range":
            # 归一化到 start/end/step 三参数：RCX=start, RDX=end, R8=step
            rargs = aa[2:]
            if len(rargs) == 1:
                s0, s1, s2 = Lit(0), rargs[0], Lit(1)
            elif len(rargs) == 2:
                s0, s1, s2 = rargs[0], rargs[1], Lit(1)
            else:
                s0, s1, s2 = rargs[0], rargs[1], rargs[2]
            self._load_operand(s0, T_RCX, fn.name)
            self._load_operand(s1, T_RDX, fn.name)
            self._load_operand(s2, T_R8, fn.name)
            a.call("__rt_range")
            self._store_to(dst, T_RAX, fn.name)
            return
        if callee == "cstr_to_str":
            # 原生 NUL 结尾 C 字符串指针 -> 托管字符串（独立拷贝，不持有原指针）
            self._load_operand(aa[2], T_RCX, fn.name)
            a.call("__rt_str_new")
            self._store_to(dst, T_RAX, fn.name)
            return
        x = aa[2]
        xt = self._operand_type(x, fn.name)
        idx = fn.body.index(ins)

        def buf_disp():
            k = self.strbuf_map[(fn.name, idx)]
            return self._strbuf_disp(k, fn)

        if callee == "type":
            if xt in (T_DICT, T_UNKNOWN):
                # 字典可能是模块对象（带 __modname__ 标记），运行期分辨
                n = self._b_n
                self._b_n += 1
                self._load_operand(x, T_RCX, fn.name)
                a.call("__rt_mod_marker")
                a.test_rr(T_RAX, T_RAX)
                a.jcc("je", "__ty_plain_%d" % n)
                a.lea_rip(T_RAX, self.pool.get("module"))
                a.jmp("__ty_out_%d" % n)
                a.label("__ty_plain_%d" % n)
                if xt == T_DICT:
                    a.lea_rip(T_RAX, self.pool.get("dict"))
                else:
                    a.lea_rip(T_RAX, self.pool.get("nil"))
                a.label("__ty_out_%d" % n)
                self._store_to(dst, T_RAX, fn.name)
                return
            # 原生后端没有运行时类型标记，但这一层的静态类型是可信的：
            # 直接折叠成字符串常量。拿不准就报错，不猜。
            tname = {T_INT: "int", T_FLOAT: "float", T_STR: "str",
                     T_BOOL: "bool", T_LIST: "list", T_DICT: "dict",
                     T_NONE: "nil"}.get(xt)
            if tname is None:
                raise ImporException(
                    "BackendError",
                    "原生后端的 type() 需要编译期已知类型（第 %s 行）；请改用 `impor run`"
                    % ins.lineno, ins.lineno)
            a.lea_rip(T_RAX, self.pool.get(tname))
            self._store_to(dst, T_RAX, fn.name)
            return

        if callee == "len":
            self._load_operand(x, T_RCX, fn.name)
            if xt == T_LIST:
                a.call("__rt_list_len")
            elif xt == T_DICT:
                a.call("__rt_dict_len")
            else:
                a.call("__rt_u8len")
            self._store_to(dst, T_RAX, fn.name)
            return

        if callee == "copy":
            self._load_operand(x, T_RCX, fn.name)
            if xt == T_LIST:
                a.call("__rt_list_copy")
            elif xt == T_DICT:
                a.call("__rt_dict_copy")
            else:
                a.mov_rr(T_RAX, T_RCX)          # 字符串/标量原样返回
            self._store_to(dst, T_RAX, fn.name)
            self.envs[fn.name][dst] = xt
            if dst in self.mod_global_names:
                self.global_type[dst] = xt
            return

        if callee == "ord":
            self._load_operand(x, T_RCX, fn.name)
            a.call("__rt_ord")
            self._store_to(dst, T_RAX, fn.name)
            return

        if callee == "chr":
            self._load_operand(x, T_RCX, fn.name)
            d = buf_disp()
            a.lea_mem(T_RDX, self.rbp, d)
            a.call("__rt_chr")
            # 栈缓冲复制到 GC 堆，使其可作 dict 键、存入容器并安全逃逸
            a.lea_mem(T_RCX, self.rbp, d)
            a.call("__rt_str_new")
            self._store_to(dst, T_RAX, fn.name)
            return

        if callee == "int":
            if xt in (T_INT, T_BOOL):
                self._load_operand(x, T_R10, fn.name)
                self._store_to(dst, T_R10, fn.name)
            elif xt == T_FLOAT:
                self._load_float_operand(x, XMM0, fn.name)
                a.cvttsd2si(T_RAX, XMM0)
                n = self._b_n
                self._b_n += 1
                a.mov_imm64(T_R10, 0x8000000000000000)
                a.alu_rr("cmp", T_RAX, T_R10)
                a.jcc("jne", "__bint_%d" % n)
                a.xor_rr(T_RAX, T_RAX)
                a.label("__bint_%d" % n)
                self._store_to(dst, T_RAX, fn.name)
            else:  # T_STR
                self._load_operand(x, T_RCX, fn.name)
                a.call("__rt_int_str")
                self._store_to(dst, T_RAX, fn.name)
            return

        # callee == "str"
        if xt == T_STR:
            self._load_operand(x, T_R10, fn.name)
            self._store_to(dst, T_R10, fn.name)
        elif xt == T_BOOL:
            self._load_operand(x, T_R10, fn.name)
            n = self._b_n
            self._b_n += 1
            a.test_rr(T_R10, T_R10)
            a.jcc("je", "__bstr_f_%d" % n)
            a.lea_rip(T_R10, self.pool.get("True"))
            a.jmp("__bstr_m_%d" % n)
            a.label("__bstr_f_%d" % n)
            a.lea_rip(T_R10, self.pool.get("False"))
            a.label("__bstr_m_%d" % n)
            self._store_to(dst, T_R10, fn.name)
        else:
            d = buf_disp()
            if xt == T_UNKNOWN:
                # 静态类型不明：运行时判断是不是托管字符串
                self._load_operand(x, T_RCX, fn.name)
                a.call("__rt_dyn_tostr")
                self._store_to(dst, T_RAX, fn.name)
                self.envs[fn.name][dst] = T_STR
                return
            if xt == T_FLOAT:
                self._load_float_operand(x, XMM0, fn.name)
                a.movq_rr_xmm(T_RCX, XMM0)
                a.lea_mem(T_RDX, self.rbp, d)
                a.call("__rt_dtoa")
            else:
                # T_INT / T_UNKNOWN 统一按整数兜底，避免 unknown 误走浮点崩溃
                self._load_operand(x, T_RCX, fn.name)
                a.lea_mem(T_RDX, self.rbp, d)
                a.call("__rt_int_to_str")
            # 栈缓冲不是托管对象：复制到 GC 堆，使其可作 dict 键、存入容器并安全逃逸
            a.lea_mem(T_RCX, self.rbp, d)
            a.call("__rt_str_new")
            self._store_to(dst, T_RAX, fn.name)

    def _emit_print(self, ins, fn):
        a = self.asm
        args = ins.args
        last = len(args) - 1
        for i, x in enumerate(args):
            ty = self._operand_type(x, fn.name)
            if ty == T_LIST:
                k = self.list_kind.get((fn.name, x))
                # 元素类型未知（如 map/filter 的结果）走运行期动态分支（kind=2）
                kind_code = 2 if k is None else (0 if k == "i" else 1)
                self._load_operand(x, REG["rcx"], fn.name)
                a.mov_imm32(REG["rdx"], kind_code)
                a.call("__rt_print_list")
            if ty == T_DICT:
                # 模块对象打印成 <Impor 模块 NAME>
                n = self._b_n
                self._b_n += 1
                self._load_operand(x, REG["rcx"], fn.name)
                a.call("__rt_mod_marker")
                a.test_rr(T_RAX, T_RAX)
                a.jcc("je", "__pd_plain_%d" % n)
                self._load_operand(x, REG["rcx"], fn.name)
                a.call("__rt_mod_print")
                a.jmp("__pd_out_%d" % n)
                a.label("__pd_plain_%d" % n)
                self._load_operand(x, REG["rcx"], fn.name)
                a.call("__rt_dict_print")
                a.label("__pd_out_%d" % n)
            if ty == T_INT:
                self._load_operand(x, REG["rcx"], fn.name)
                a.lea_mem(REG["rdx"], self.rbp, self._intbuf_disp(fn))
                a.call("__rt_int_to_str")
                a.lea_mem(REG["rcx"], self.rbp, self._intbuf_disp(fn))
                a.mov_rr(REG["rdx"], REG["rax"])
                a.call("__rt_write")
            elif ty == T_UNKNOWN:
                # 静态类型不明（例如同一个字段先整数后字符串）：交给运行时看块头
                n = self._b_n
                self._b_n += 1
                self._load_operand(x, REG["rcx"], fn.name)
                a.call("__rt_mod_marker")
                a.test_rr(T_RAX, T_RAX)
                a.jcc("je", "__pu_plain_%d" % n)
                self._load_operand(x, REG["rcx"], fn.name)
                a.call("__rt_mod_print")
                a.jmp("__pu_out_%d" % n)
                a.label("__pu_plain_%d" % n)
                self._load_operand(x, REG["rcx"], fn.name)
                a.call("__rt_dyn_print")
                a.label("__pu_out_%d" % n)
            elif ty == T_BOOL:
                self._emit_print_bool(x, fn)
            elif ty == T_NONE:
                a.lea_rip(REG["rcx"], self.pool.get("nil"))
                a.mov_imm32(REG["rdx"], 3)
                a.call("__rt_write")
            elif ty == T_STR:
                self._load_operand(x, REG["rcx"], fn.name)
                a.call("__rt_strlen")
                a.mov_rr(REG["rdx"], REG["rax"])
                self._load_operand(x, REG["rcx"], fn.name)
                a.call("__rt_write")
            elif ty == T_FLOAT:
                self._load_float_operand(x, XMM0, fn.name)
                a.movq_rr_xmm(T_RCX, XMM0)
                a.lea_mem(T_RDX, self.rbp, self._intbuf_disp(fn))
                a.call("__rt_dtoa")
                a.lea_mem(T_RCX, self.rbp, self._intbuf_disp(fn))
                a.mov_rr(T_RDX, T_RAX)
                a.call("__rt_write")
            if i != last:
                a.lea_rip(REG["rcx"], self.pool.get(" "))
                a.mov_imm32(REG["rdx"], 1)
                a.call("__rt_write")
        a.lea_rip(REG["rcx"], self.pool.get("\n"))
        a.mov_imm32(REG["rdx"], 1)
        a.call("__rt_write")

    def _emit_print_bool(self, x, fn):
        a = self.asm
        self._load_operand(x, REG["r10"], fn.name)
        a.test_rr(REG["r10"], REG["r10"])
        n = self._bool_n
        self._bool_n += 1
        a.jcc("je", "__pb_f_%d" % n)
        a.lea_rip(REG["rcx"], self.pool.get("True"))
        a.mov_imm32(REG["rdx"], 4)
        a.jmp("__pb_m_%d" % n)
        a.label("__pb_f_%d" % n)
        a.lea_rip(REG["rcx"], self.pool.get("False"))
        a.mov_imm32(REG["rdx"], 5)
        a.label("__pb_m_%d" % n)
        a.call("__rt_write")

    # ---------- 入口 ----------
    def _emit_start(self):
        a = self.asm
        a.label("__start")
        a.push(self.rbp)
        a.mov_rr(self.rbp, REG["rsp"])
        a.sub_rsp(48)
        a.mov_rr(REG["rcx"], self.rbp)
        a.call("__rt_heap_init")
        a.call(self._fn_label(self.module.main.name))
        if self.target == "linux":
            from . import linux_rt
            linux_rt.emit_exit_imm(a, 0)
        else:
            a.xor_rr(REG["rcx"], REG["rcx"])
            a.call_rip("ExitProcess")


# ============================================================
# 顶层入口
# ============================================================
def build_exe_from_module(module, target="win"):
    return NativeEmitter(module, target).build()


def build_elf_from_module(module):
    return NativeEmitter(module, "linux").build()


def build_exe_from_source(source, filename=None, target="win"):
    from .ir_lower import lower_ast
    from .irop import optimize_module

    ast = parse_source(strip_header(source), filename)
    try:
        module = lower_ast(ast, filename)
    except IRError as e:
        raise ImporException(
            "BackendError",
            "原生后端暂不支持该语法（%s）；请改用 `impor run`" % e,
            getattr(e, "lineno", 0))
    optimize_module(module)
    return build_exe_from_module(module, target)


def build_elf_from_source(source, filename=None):
    return build_exe_from_source(source, filename, target="linux")


class MemResult:
    """内存执行结果，字段对齐 subprocess.CompletedProcess（returncode/stdout/stderr）。"""
    __slots__ = ("returncode", "stdout", "stderr")

    def __init__(self, returncode, stdout, stderr=b""):
        self.returncode = returncode
        self.stdout = stdout
        self.stderr = stderr


def run_source_in_memory(source, filename=None):
    """在本进程可执行内存中编译并运行源码，返回 MemResult（无需 CreateProcess）。"""
    from .ir_lower import lower_ast
    from .irop import optimize_module
    from . import memloader

    ast = parse_source(strip_header(source), filename)
    try:
        module = lower_ast(ast, filename)
    except IRError as e:
        raise ImporException(
            "BackendError",
            "原生后端暂不支持该语法（%s）；请改用 `impor run`" % e,
            getattr(e, "lineno", 0))
    optimize_module(module)
    emitter = NativeEmitter(module)
    pe = emitter.build()
    main_rva = TEXT_RVA + emitter.asm.labels["__fn___main__"]
    base, _ = memloader.load_pe(pe)
    init_rva = TEXT_RVA + emitter.asm.labels["__rt_heap_init"]
    rc, out = memloader.capture_run(base, main_rva, init_rva=init_rva)
    return MemResult(rc, out)
