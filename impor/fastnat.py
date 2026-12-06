"""Impor 循环的运行时原生编译（第二轮加速的最后一级台阶）

快速虚拟机（fastvm.c）已经是「一张指令表 + 一个 switch」的 C 循环，但每条指令
仍要过一次 switch 派发、寄存器仍旧存在内存数组里。把同一张指令表**二次翻译**
成 C 源码、交给 gcc -O3 编成 .so，寄存器就变成了 C 局部变量（GCC 会把它们放进
CPU 寄存器），指令变成直白的语句，溢出检查只有两三条比较。

为什么不改成「同步编译」：一次 gcc -O3 约 2.4 s，而算术循环 1.7 ms/20 万圈，
编一次要跑上亿圈才回本。所以这里只做**异步 + 磁盘缓存**：
  - 第一次遇到某个循环形状 → 后台线程编，本次仍用虚拟机跑（零等待）；
  - 编好的 .so 按 C 源码哈希命名存在 ~/.impor/native/ 下；
  - 下次运行同一个脚本 → 直接 dlopen，不碰 gcc，白拿一份原生代码。

不适用/失败（没装编译器、编译超时、形状里含数组）一律返回 None，调用方继续用
虚拟机，功能一个字不变。
"""

import ctypes
import hashlib
import os
import subprocess
import threading

from . import fastvm

__all__ = ["native_for", "VERSION"]

VERSION = 2

_lock = threading.Lock()
_cache = {}          # key -> 已装载的 ctypes 函数（None 表示「正在编」）
_pending = set()
_failed = False


def _native_dir():
    return os.path.join(fastvm.cached_dir(), "native")


def _int_ovf_helpers():
    return r"""
static int im_add(int64_t a, int64_t b, int64_t *o)
{
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b)) return 1;
    *o = a + b; return 0;
}
static int im_sub(int64_t a, int64_t b, int64_t *o)
{
    if ((b < 0 && a > INT64_MAX + b) || (b > 0 && a < INT64_MIN + b)) return 1;
    *o = a - b; return 0;
}
static int im_mul(int64_t a, int64_t b, int64_t *o)
{
    int64_t r;
    if (a == 0 || b == 0) { *o = 0; return 0; }
    if ((a == -1 && b == INT64_MIN) || (b == -1 && a == INT64_MIN)) return 1;
    r = (int64_t)((uint64_t)a * (uint64_t)b);
    if (r / b != a) return 1;
    *o = r; return 0;
}
"""


def render_c(prog):
    """把一张指令表翻译成 C 源码。

    5.17.9：数组读写也接了。数组仍按虚拟机那边的约定传：`arr` 是所有整型数组拼成
    的连续缓冲区，`adesc` 每两个 int32 是 (起始位置, 长度)，`narr` 是数组个数。
    越界与负下标回绕的判定照抄 fastvm.c 的 arr_index，越界时把
    `out_errk` 置 2（下标越界），与虚拟机的错误种类一致。
    """
    n = prog.nregs
    if n > 64 or len(prog.code) > 512:
        return None

    out = []
    out.append("#include <stdint.h>\n")
    out.append(_int_ovf_helpers())
    out.append("#ifdef _WIN32\n#define IM_API __declspec(dllexport)\n#else\n#define IM_API\n#endif\n")
    decls = ", ".join("r%d" % i for i in range(n))
    out.append("IM_API int impor_run(int64_t *regs, int64_t start, int64_t stop,\n"
               "                        int32_t step, int64_t *arr,\n"
               "                        const int32_t *adesc, int32_t narr,\n"
               "                        int64_t *out_iters, int32_t *out_errk)\n{\n")
    out.append("    int64_t %s;\n" % decls)
    out.append("    int64_t i = start, it = 0, t;\n    int err = 0, errk = 0;\n")
    out.append("    (void)narr;\n")
    for i in range(n):
        out.append("    r%d = regs[%d];\n" % (i, i))
    out.append("    for (;;) {\n")
    out.append("        if (step > 0) { if (i >= stop) break; } else { if (i <= stop) break; }\n")
    out.append("        r%d = i;\n" % prog.lv)
    out.append("        {\n")
    for k, (op, dst, s1, s2) in enumerate(prog.code):
        out.append("        L%d:;\n" % k)
        if op == fastvm.OP_MOV_IMM:
            out.append("            r%d = %dLL;\n" % (dst, prog.imm[s1]))
        elif op == fastvm.OP_MOV_REG:
            out.append("            r%d = r%d;\n" % (dst, s1))
        elif op in (fastvm.OP_ADD, fastvm.OP_SUB, fastvm.OP_MUL):
            fn = {fastvm.OP_ADD: "im_add", fastvm.OP_SUB: "im_sub",
                  fastvm.OP_MUL: "im_mul"}[op]
            out.append("            if (%s(r%d, r%d, &t)) { *out_iters = it; err = %d; errk = 1; goto out; }\n"
                       % (fn, s1, s2, k + 1))
            out.append("            r%d = t;\n" % dst)
        elif op in (fastvm.OP_LT, fastvm.OP_LE, fastvm.OP_GT,
                    fastvm.OP_GE, fastvm.OP_EQ, fastvm.OP_NE):
            sym = {fastvm.OP_LT: "<", fastvm.OP_LE: "<=", fastvm.OP_GT: ">",
                   fastvm.OP_GE: ">=", fastvm.OP_EQ: "==", fastvm.OP_NE: "!="}[op]
            out.append("            r%d = (r%d %s r%d) ? 1 : 0;\n" % (dst, s1, sym, s2))
        elif op == fastvm.OP_JMP:
            out.append("            goto L%d;\n" % dst)
        elif op == fastvm.OP_JZ:
            out.append("            if (r%d == 0) goto L%d;\n" % (s1, dst))
        elif op in (fastvm.OP_LOAD, fastvm.OP_STORE):
            ai = s2 if op == fastvm.OP_LOAD else dst
            ir = s1
            out.append("            { int64_t _ix = r%d; int32_t _ln = adesc[2 * %d + 1];\n"
                       % (ir, ai))
            out.append("              if (_ix < 0) _ix += _ln;\n")
            out.append("              if (_ix < 0 || _ix >= _ln) "
                       "{ *out_iters = it; err = %d; errk = 2; goto out; }\n" % (k + 1))
            if op == fastvm.OP_LOAD:
                out.append("              r%d = arr[(int64_t)adesc[2 * %d] + _ix]; }\n"
                           % (dst, ai))
            else:
                out.append("              arr[(int64_t)adesc[2 * %d] + _ix] = r%d; }\n"
                           % (ai, s2))
        else:
            return None
    out.append("        }\n")
    out.append("        it++;\n")
    out.append("        i += (step > 0 ? 1 : -1);\n")
    out.append("    }\n")
    # 正常退出时循环变量要写成「第一个越过界的值」（与 while 版、虚拟机版一致）；
    # 出错那条路径上 r_lv 已经是当前圈的值，不能再动。
    out.append("    r%d = i;\n" % prog.lv)
    out.append("    *out_iters = it; err = 0;\n")
    out.append("out:\n")
    out.append("    *out_errk = errk;\n")
    for i in range(n):
        out.append("    regs[%d] = r%d;\n" % (i, i))
    out.append("    return err;\n}\n")
    return "".join(out)


def _compile(src, key):
    from . import cli

    d = _native_dir()
    try:
        os.makedirs(d, exist_ok=True)
    except OSError:
        return None
    cpath = os.path.join(d, key + ".c")
    out = os.path.join(d, key + (".dll" if os.name == "nt" else ".so"))
    try:
        with open(cpath, "w", encoding="utf-8", newline="\n") as f:
            f.write(src)
    except OSError:
        return None
    cc, kind, opt = cli._resolve_build_cc(None, cli._find_tcc(), 3)
    if not cc:
        return None
    cmd = cli._cc_build_cmd(cc, kind, cpath, out, opt, lib=True)
    try:
        p = subprocess.run(cmd, capture_output=True, timeout=120, env=cli._cc_env(cc))
    except Exception:
        return None
    if p.returncode != 0 or not os.path.isfile(out):
        return None
    return out


def _load(path):
    lib = ctypes.CDLL(path)
    fn = lib.impor_run
    fn.restype = ctypes.c_int
    fn.argtypes = [ctypes.POINTER(ctypes.c_int64), ctypes.c_int64, ctypes.c_int64,
                   ctypes.c_int32, ctypes.POINTER(ctypes.c_int64),
                   ctypes.POINTER(ctypes.c_int32), ctypes.c_int32,
                   ctypes.POINTER(ctypes.c_int64), ctypes.POINTER(ctypes.c_int32)]
    return fn


def _bg_build(src, key):
    try:
        path = _compile(src, key)
        fn = _load(path) if path else None
    except Exception:
        fn = None
    with _lock:
        _cache[key] = fn
        _pending.discard(key)


def native_for(prog):
    """拿到这段循环的原生实现；没有就返回 None（并在后台开始编）。"""
    if os.environ.get("IMPOR_NO_FASTNAT"):
        return None
    try:
        src = render_c(prog)
    except Exception:
        return None
    if src is None:
        return None
    key = hashlib.sha1(("v%d\n" % VERSION + src).encode("utf-8")).hexdigest()[:16]
    with _lock:
        if key in _cache:
            return _cache[key]
        if key in _pending:
            return None
        path = os.path.join(_native_dir(), key + (".dll" if os.name == "nt" else ".so"))
        _pending.add(key)
    # 磁盘上已有成品：同步装载（dlopen 只要几百微秒）
    try:
        if os.path.isfile(path):
            fn = _load(path)
            with _lock:
                _cache[key] = fn
                _pending.discard(key)
            return fn
    except Exception:
        pass
    try:
        threading.Thread(target=_bg_build, args=(src, key), daemon=True).start()
    except Exception:
        with _lock:
            _pending.discard(key)
    return None


def run_native(fn, regs_in, start, stop, step, arrbuf=None, adesc=None):
    """跑一段原生循环。返回 (regs, iters, err_ins, err_kind)。

    err_kind 与虚拟机一致：1 = 整数溢出，2 = 下标越界，0 = 跑完。
    数组缓冲区沿用 VM 那套（连续缓冲 + adesc），原生代码直接在里面读写，
    跑完由调用方 writeback_arrays 一次性写回 Python 列表。
    """
    n = len(regs_in)
    regs = (ctypes.c_int64 * max(1, n))(*regs_in)
    iters = ctypes.c_int64(0)
    errk = ctypes.c_int32(0)
    if arrbuf is None:
        arrbuf = (ctypes.c_int64 * 1)()
        adesc = (ctypes.c_int32 * 2)()
    rc = fn(regs, start, stop, 1 if step > 0 else -1, arrbuf, adesc, 0,
            ctypes.byref(iters), ctypes.byref(errk))
    return list(regs), iters.value, (None if rc == 0 else rc - 1), errk.value