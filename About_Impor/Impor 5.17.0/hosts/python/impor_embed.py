"""impor_embed —— 把 Impor 当「不可信逻辑执行层」嵌进 Python 宿主。

这不是"用 Python 跑 Impor"，是反过来：Python 主程序一行不改，只把那段
「用户提交 / AI 生成、不能信」的逻辑交给 Impor 跑，拿回两样东西：

    1. 一个字符串结果；
    2. 一份固定字段的错误契约（code / why / fix / docs）。

为什么宿主该关心第 2 条：AI 产品最痛的不是跑不动，是用户看到一坨栈。
Impor 的运行时错误本来就是四段式（是什么 / 为什么 / 怎么改 / 文档在哪），
这里把它解析成 dict，宿主可以直接渲染到页面上。

底层是 imporc_core/build/imp_embed.dll（进程内 VM，微秒级调用）：

    dll = imporc_core/build/imp_embed.dll      # pwsh -File imporc_core/build_embed.ps1
    vm = ImporVM()
    vm.load_source(open("rule.impor", encoding="utf-8").read())
    vm.run()
    print(vm.call("judge", "A100,2,99.5"))     # -> PASS 199.0

约束（来自 imp_embed_inproc.h，不是这里加的）：
    * 一个进程只能有一个 ImporVM（VM 是进程单例，第二个 new 返回 NULL）；
    * 不是线程安全的，一个实例归一个线程；
    * 脚本仍能读文件、仍能调 system()，沙箱只是"能被打断"，要真隔离用子进程后端。

零依赖：只用标准库 ctypes。
"""

from __future__ import annotations

import ctypes
import ctypes.util
import os
import re
from dataclasses import dataclass, field
from typing import Callable, Iterable

__all__ = ["ImporVM", "ImporError", "EmbedUnavailable", "parse_error"]

# 与 imp_embed_inproc.h 的 enum 对齐；0 成功，负数失败
EMB_OK = 0
EMB_ERR_BUSY = -1
EMB_ERR_IO = -2
EMB_ERR_COMPILE = -3
EMB_ERR_RUNTIME = -4
EMB_ERR_TIMEOUT = -5
EMB_ERR_ABORT = -6
EMB_ERR_NOFUNC = -7
EMB_ERR_ARG = -8

_CODE_NAMES = {
    EMB_ERR_BUSY: "BUSY",
    EMB_ERR_IO: "IO",
    EMB_ERR_COMPILE: "COMPILE",
    EMB_ERR_RUNTIME: "RUNTIME",
    EMB_ERR_TIMEOUT: "TIMEOUT",
    EMB_ERR_ABORT: "ABORT",
    EMB_ERR_NOFUNC: "NOFUNC",
    EMB_ERR_ARG: "ARG",
}


class EmbedUnavailable(RuntimeError):
    """找不到或加载不了 imp_embed.dll。"""


@dataclass
class ImporError(RuntimeError):
    """Impor 的四段式错误，拆成字段。"""

    status: int
    stage: str = ""                 # 运行错误 / 编译错误（VM 外层前缀）
    kind: str = ""                  # TypeError / ValueError / IndexError / …
    code: str = ""                  # E1002 / E1005 / …
    line: int = 0
    message: str = ""               # 一句话：哪里错了
    why: str = ""                   # 为什么错（给人看的因果）
    fix: str = ""                   # 怎么改
    docs: str = ""                  # docs/errors.md#E1002
    raw: str = ""                   # 原始文本，排障用

    def __str__(self) -> str:  # noqa: D105
        head = f"[{self.code or self.kind or self.status}]"
        return f"{head} 第{self.line}行 {self.message}".strip()

    def as_dict(self) -> dict:
        """给 Web 层直接 jsonify 的形状：稳定字段，前端不用解析文本。"""
        return {
            "ok": False,
            "status": self.status,   # 0 OK / -5 超预算 / -6 急停 / -3 编译 / -4 运行
            "stage": self.stage,
            "kind": self.kind,
            "code": self.code,
            "line": self.line,
            "message": self.message,
            "why": self.why,
            "fix": self.fix,
            "docs": self.docs,
        }


_RE_STAGE = re.compile(r"^(运行错误|编译错误|语法错误|加载错误|VM 错误|RuntimeError|CompileError)\s*[:：]\s*")
_RE_LINE = re.compile(r"^第\s*(\d+)\s*行\s*[:：]\s*")
_RE_CODE = re.compile(r"\s*\[(E\d+)\]\s*$")
_RE_KIND = re.compile(r"^([A-Z][A-Za-z0-9_]*Error|Exception|[A-Z][A-Za-z]+)\s*[:：]\s*")


def parse_error(text: str, status: int = EMB_ERR_RUNTIME) -> ImporError:
    """把 VM 的错误文本拆成字段。

    实测格式（imp_vm.c 的 set_rt_error 生成，最外层还有一段阶段前缀）：

        运行错误: 第4行: ValueError: 字符串不是合法整数（int）：`abc` [E1005]
          为什么： int() 只接受十进制整数写法；……
          修复： 要取整先用 to_num() 再 int()，……
          文档： docs/errors.md#E1005

    一层层剥：阶段 → 行号 → 错误类 → [错误码]。剥不动就停，
    剩余部分原样留在 message；解析失败时宁可只剩 raw，也不编造字段。
    """
    raw = (text or "").strip()
    err = ImporError(status=status, raw=raw)
    if not raw:
        return err

    lines = raw.splitlines()
    head = lines[0].strip()
    body = lines[1:]

    for _ in range(8):                          # 防呆：最多剥 8 层
        before = head
        m = _RE_STAGE.match(head)
        if m:
            err.stage = m.group(1)
            head = head[m.end():].strip()
        m = _RE_LINE.match(head)
        if m:
            err.line = int(m.group(1))
            head = head[m.end():].strip()
        m = _RE_CODE.search(head)
        if m:
            err.code = m.group(1)
            head = head[:m.start()].strip()
        m = _RE_KIND.match(head)
        if m and not err.kind:                  # 最内层的那个才是真类名
            err.kind = m.group(1)
            head = head[m.end():].strip()
        if head == before:
            break
    err.message = head.strip()

    for ln in body:
        s = ln.strip()
        for label, attr in (("为什么：", "why"), ("为什么:", "why"),
                            ("修复：", "fix"), ("修复:", "fix"),
                            ("文档：", "docs"), ("文档:", "docs")):
            if s.startswith(label):
                setattr(err, attr, s[len(label):].strip())
                break
    return err


def _locate_dll(explicit: str | None = None) -> str:
    """按「显式参数 → 环境变量 → 仓库内 → 同目录 → PATH」找 dll。"""
    here = os.path.dirname(os.path.abspath(__file__))
    candidates: list[str] = []
    if explicit:
        candidates.append(explicit)
    env = os.environ.get("IMPOR_EMBED_DLL")
    if env:
        candidates.append(env)
    # hosts/python/ → 仓库根
    root = os.path.dirname(os.path.dirname(here))
    candidates.append(os.path.join(root, "imporc_core", "build", "imp_embed.dll"))
    candidates.append(os.path.join(here, "imp_embed.dll"))
    for c in candidates:
        if c and os.path.isfile(c):
            return os.path.abspath(c)
    found = ctypes.util.find_library("imp_embed")
    if found:
        return found
    raise EmbedUnavailable(
        "找不到 imp_embed.dll。先构建：pwsh -File imporc_core\\build.ps1 -NoTest "
        "然后 pwsh -File imporc_core\\build_embed.ps1；或用参数/环境变量 IMPOR_EMBED_DLL 指定路径。"
    )


# 返回类型用 c_void_p 而不是 c_char_p：ctypes 对「回调返回 char*」会打
# RuntimeWarning: memory leak in callback function，因为它无法判断所有权。
# 这里返回的是我们自己缓冲区的地址，VM 立刻拷走，所有权始终在我们手上。
_HOSTFN = ctypes.CFUNCTYPE(ctypes.c_void_p, ctypes.c_char_p, ctypes.c_char_p, ctypes.c_void_p)


class ImporVM:
    """进程内 Impor VM 的 Python 外壳。一个进程只能有一个。"""

    _instance: "ImporVM | None" = None

    def __init__(self, dll_path: str | None = None, *, budget_ms: int | None = None,
                 out_cap: int | None = None) -> None:
        if ImporVM._instance is not None:
            raise ImporError(status=EMB_ERR_BUSY,
                             message="本进程已有一个 ImporVM（VM 是进程单例）",
                             fix="复用那个实例；要并发就一个线程一个进程")
        self.dll_path = _locate_dll(dll_path)
        self._lib = ctypes.WinDLL(self.dll_path) if os.name == "nt" else ctypes.CDLL(self.dll_path)
        self._bind()
        self._vm = self._lib.impor_inproc_new()
        if not self._vm:
            raise ImporError(status=EMB_ERR_BUSY, message="impor_inproc_new 返回空（已有实例）")
        ImporVM._instance = self
        self._host_fn = None            # 保住 CFUNCTYPE 回调，别被 GC
        self._host_ret = b""            # 回调返回值必须活到 VM 拷走
        self._host_py: Callable[[str, str], str | None] | None = None
        if budget_ms:
            self.set_budget_ms(budget_ms)
        if out_cap:
            self._lib.impor_inproc_output_cap(self._vm, ctypes.c_size_t(out_cap))

    # ---------- 绑定 ----------
    def _bind(self) -> None:
        L = self._lib
        L.impor_inproc_new.restype = ctypes.c_void_p
        L.impor_inproc_new.argtypes = []
        L.impor_inproc_free.restype = None
        L.impor_inproc_free.argtypes = [ctypes.c_void_p]
        L.impor_inproc_load_src.restype = ctypes.c_int
        L.impor_inproc_load_src.argtypes = [ctypes.c_void_p, ctypes.c_char_p,
                                            ctypes.c_size_t, ctypes.c_char_p]
        L.impor_inproc_load.restype = ctypes.c_int
        L.impor_inproc_load.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
        L.impor_inproc_run.restype = ctypes.c_int
        L.impor_inproc_run.argtypes = [ctypes.c_void_p]
        L.impor_inproc_call.restype = ctypes.c_int
        L.impor_inproc_call.argtypes = [ctypes.c_void_p, ctypes.c_char_p,
                                        ctypes.POINTER(ctypes.c_char_p), ctypes.c_int]
        L.impor_inproc_output.restype = ctypes.c_char_p
        L.impor_inproc_output.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_size_t)]
        L.impor_inproc_output_cap.restype = None
        L.impor_inproc_output_cap.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
        L.impor_inproc_error.restype = ctypes.c_char_p
        L.impor_inproc_error.argtypes = [ctypes.c_void_p]
        L.impor_inproc_set_budget_ms.restype = None
        L.impor_inproc_set_budget_ms.argtypes = [ctypes.c_void_p, ctypes.c_int]
        L.impor_inproc_abort.restype = None
        L.impor_inproc_abort.argtypes = [ctypes.c_void_p]
        L.impor_inproc_set_host_fn.restype = None
        L.impor_inproc_set_host_fn.argtypes = [ctypes.c_void_p, _HOSTFN, ctypes.c_void_p]
        L.impor_inproc_version.restype = ctypes.c_char_p
        L.impor_inproc_instructions.restype = ctypes.c_size_t
        L.impor_inproc_instructions.argtypes = [ctypes.c_void_p]

    # ---------- 便捷属性 ----------
    @property
    def version(self) -> str:
        v = self._lib.impor_inproc_version()
        return v.decode("utf-8", "replace") if v else ""

    @property
    def instructions(self) -> int:
        return int(self._lib.impor_inproc_instructions(self._vm))

    @property
    def output(self) -> str:
        n = ctypes.c_size_t(0)
        p = self._lib.impor_inproc_output(self._vm, ctypes.byref(n))
        if not p:
            return ""
        return ctypes.string_at(p, n.value).decode("utf-8", "replace")

    def error(self, status: int = EMB_ERR_RUNTIME) -> ImporError:
        p = self._lib.impor_inproc_error(self._vm)
        return parse_error(p.decode("utf-8", "replace") if p else "", status)

    # ---------- 加载与执行 ----------
    def load_source(self, src: str, name: str = "<host>") -> None:
        data = src.encode("utf-8")
        st = self._lib.impor_inproc_load_src(self._vm, data, ctypes.c_size_t(len(data)),
                                             name.encode("utf-8"))
        if st != EMB_OK:
            raise self.error(st)

    def load_file(self, path: str) -> None:
        """读文件再交给 VM，**不走** impor_inproc_load。

        实测：C 侧用窄字符 fopen 打开含中文的路径会返回 IO 错误（Windows 上是
        ANSI 代码页与 UTF-8 的差），而 Python 的 open 走宽字符 API，一定打得开。
        路径仍作为 name 传给 VM，报错里的出处照样是真实路径。
        """
        with open(path, "r", encoding="utf-8") as f:
            src = f.read()
        self.load_source(src, name=os.path.abspath(path))

    def run(self) -> str:
        st = self._lib.impor_inproc_run(self._vm)
        if st != EMB_OK:
            raise self.error(st)
        return self.output

    def call(self, fn: str, *args: str) -> str:
        n = len(args)
        arr = (ctypes.c_char_p * n)(*[a.encode("utf-8") for a in args])
        st = self._lib.impor_inproc_call(self._vm, fn.encode("utf-8"), arr, n)
        if st != EMB_OK:
            raise self.error(st)
        return self.output

    # ---------- 预算 / 急停 ----------
    def set_budget_ms(self, ms: int) -> None:
        self._lib.impor_inproc_set_budget_ms(self._vm, int(ms))

    def abort(self) -> None:
        """别的线程也能调；下一次指令边界生效。"""
        self._lib.impor_inproc_abort(self._vm)

    # ---------- 宿主回调 ----------
    def on_host_call(self, fn: Callable[[str, str], str | None]) -> None:
        """脚本里 host_call("名字", "参数") → 你的 Python 函数。

        返回 str 就原样给脚本；返回 None 表示 nil。
        """
        self._host_py = fn

        def _bridge(name, args, _ud):  # noqa: ANN001
            try:
                got = self._host_py(
                    (name or b"").decode("utf-8", "replace") if name else "",
                    (args or b"").decode("utf-8", "replace") if args else "",
                )
            except Exception:          # 宿主自己的异常不能崩进 VM
                got = None
            if got is None:
                return None
            self._host_ret = ctypes.create_string_buffer(str(got).encode("utf-8"))
            return ctypes.addressof(self._host_ret)

        self._host_fn = _HOSTFN(_bridge)
        self._lib.impor_inproc_set_host_fn(self._vm, self._host_fn, None)

    # ---------- 生命周期 ----------
    def close(self) -> None:
        if getattr(self, "_vm", None):
            self._lib.impor_inproc_free(self._vm)
            self._vm = None
            if ImporVM._instance is self:
                ImporVM._instance = None

    def __enter__(self) -> "ImporVM":
        return self

    def __exit__(self, *exc) -> None:  # noqa: D105
        self.close()

    def __del__(self) -> None:  # noqa: D105
        try:
            self.close()
        except Exception:
            pass


def run_script(src: str, fn: str | None = None, args: Iterable[str] = (),
               *, budget_ms: int | None = None, name: str = "<host>") -> str:
    """一次性用法：加载 → 跑顶层 → 可选调函数 → 关掉。"""
    vm = ImporVM(budget_ms=budget_ms)
    try:
        vm.load_source(src, name=name)
        vm.run()
        return vm.call(fn, *args) if fn else vm.output
    finally:
        vm.close()
