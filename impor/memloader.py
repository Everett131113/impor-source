# -*- coding: utf-8 -*-
"""内存 PE 加载器：绕过 CreateProcess 拦截，在本进程内加载并执行 Impor 生成的 PE。

x64 内部引用全部 RIP 相对（位置无关），IAT 由本加载器填充，因此可在任意
可执行内存地址加载。调用 main 函数（而非 entry __start），避免 ExitProcess
终止当前 Python 进程。
"""
import ctypes
import os
import struct
import sys
from ctypes import wintypes

k32 = ctypes.windll.kernel32
k32.VirtualAlloc.restype = ctypes.c_void_p
k32.VirtualAlloc.argtypes = [ctypes.c_void_p, ctypes.c_size_t,
                            wintypes.DWORD, wintypes.DWORD]

MEM_COMMIT = 0x1000
MEM_RESERVE = 0x2000
MEM_RELEASE = 0x8000
PAGE_EXECUTE_READWRITE = 0x40
IMAGE_ORDINAL_FLAG64 = 0x8000000000000000

# base -> PE 可选头在镜像里的偏移；load_pe 登记，patch_exit_import 复用
_PE_OPT = {}


def _u16(b, o):
    return struct.unpack_from("<H", b, o)[0]


def _u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def _u64(b, o):
    return struct.unpack_from("<Q", b, o)[0]


def load_pe(pe_bytes):
    """加载 PE 到可执行内存，返回 (base, size_of_image)。"""
    pe = _u32(pe_bytes, 0x3C)
    nsec = _u16(pe_bytes, pe + 6)
    opt = pe + 24
    size_of_image = _u32(pe_bytes, opt + 56)
    image_base = struct.unpack_from("<Q", pe_bytes, opt + 24)[0]
    sec_off = opt + _u16(pe_bytes, pe + 20)
    sections = []
    for i in range(nsec):
        b = sec_off + i * 40
        vsize, rva, raw_size, raw_ptr = struct.unpack_from(
            "<IIII", pe_bytes, b + 8)
        sections.append((rva, vsize, raw_size, raw_ptr))

    base = k32.VirtualAlloc(ctypes.c_void_p(image_base), size_of_image,
                            MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)
    if not base:
        base = k32.VirtualAlloc(None, size_of_image,
                                MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)
    if not base:
        raise MemoryError("VirtualAlloc 失败")
    base = int(base)

    # 复制 PE 头（含数据目录），使内存镜像完整
    size_of_headers = _u32(pe_bytes, opt + 60)
    ctypes.memmove(ctypes.c_void_p(base),
                   pe_bytes[:size_of_headers], size_of_headers)

    for rva, vsize, raw_size, raw_ptr in sections:
        if raw_size == 0:
            continue
        ctypes.memmove(ctypes.c_void_p(base + rva),
                       pe_bytes[raw_ptr:raw_ptr + raw_size], raw_size)

    _resolve_imports(base, opt)
    _PE_OPT[base] = opt        # 供 patch_exit_import 复用（别再抄一遍头部算术）
    return base, size_of_image


def _resolve_imports(base, opt):
    dd = opt + 112
    imp_rva, imp_size = struct.unpack_from("<II", _dd_bytes(base, dd + 8, 8))
    if imp_rva == 0:
        return
    k32.LoadLibraryA.restype = wintypes.HMODULE
    k32.LoadLibraryA.argtypes = [wintypes.LPCSTR]
    k32.GetProcAddress.restype = ctypes.c_void_p
    k32.GetProcAddress.argtypes = [wintypes.HMODULE, wintypes.LPCSTR]

    iid = imp_rva
    while True:
        rec = ctypes.string_at(base + iid, 20)
        ilt_rva, tds, fwd, name_rva, iat_rva = struct.unpack("<IIIII", rec)
        if name_rva == 0 and ilt_rva == 0:
            break
        name = _read_cstr(base, name_rva)
        mod = k32.LoadLibraryA(name.encode("ascii"))
        if not mod:
            raise OSError("无法加载 %s" % name)
        thunk, slot = ilt_rva, iat_rva
        while True:
            val = _u64(ctypes.string_at(base + thunk, 8), 0)
            if val == 0:
                break
            if val & IMAGE_ORDINAL_FLAG64:
                addr = k32.GetProcAddress(mod, ctypes.c_char_p(val & 0xFFFF))
            else:
                fn_name = _read_cstr(base, val + 2)
                addr = k32.GetProcAddress(mod, fn_name.encode("ascii"))
            if not addr:
                raise OSError("无法解析导入")
            struct.pack_into("<Q",
                            (ctypes.c_char * 8).from_address(base + slot),
                            0, addr)
            thunk += 8
            slot += 8
        iid += 20


def _dd_bytes(base, dd, n):
    return ctypes.string_at(base + dd, n)


def _read_cstr(base, rva):
    out = b""
    p = rva
    while True:
        ch = ctypes.string_at(base + p, 1)
        if ch == b"\x00":
            break
        out += ch
        p += 1
    return out.decode("latin-1")


def call_func(base, rva, restype=ctypes.c_int64):
    fn = ctypes.cast(base + rva, ctypes.CFUNCTYPE(restype))
    return fn()


def _alloc_rwx(code):
    """把一段机器码放进可执行内存，返回地址。"""
    addr = k32.VirtualAlloc(None, len(code),
                            MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE)
    if not addr:
        raise MemoryError("VirtualAlloc 失败")
    ctypes.memmove(ctypes.c_void_p(addr), code, len(code))
    return int(addr)


def _free_rwx(addr):
    if not addr:
        return
    k32.VirtualFree.restype = wintypes.BOOL
    k32.VirtualFree.argtypes = [ctypes.c_void_p, ctypes.c_size_t, wintypes.DWORD]
    k32.VirtualFree(ctypes.c_void_p(int(addr)), 0, MEM_RELEASE)


def make_exit_trampoline():
    """造「ExitProcess 替身」：不终止宿主 Python，而是把返回码带回调用点。

    内存档是在**本进程**里跑目标的机器码，而 Impor 的 `exit(code)` 与运行期报错
    都发 `ExitProcess`。真去调它就会把 CLI 自己杀掉：目标 `print("before")` 之后
    `exit(0)`，管道里那半句输出还没被读走，进程已经没了——表现为「什么都没打印、
    退出码 0」（conformance 的 `129_exit_keeps_output` 就是这么挂的）。

    替身的做法是把栈指针拨回入口处的值，再把返回码放进 RAX 直接 `ret`：
    调用方（ctypes）自然拿到返回码，管道内容也就保住了。

    返回 (stub_addr, cells_addr)。cells 三格：[0]=入口 rsp、[8]=入口 rbp、
    [16]=目标返回码，由入口跳板写入、由替身读出。
    """
    from .x64asm import Asm
    RAX, RCX, RSP, RBP = 0, 1, 4, 5
    R10 = 10
    cells = k32.VirtualAlloc(None, 24, MEM_COMMIT | MEM_RESERVE,
                             PAGE_EXECUTE_READWRITE)
    if not cells:
        raise MemoryError("cells VirtualAlloc 失败")
    cells = int(cells)
    a = Asm()
    a.mov_imm64(R10, cells + 16)
    a.store(RCX, R10, 0)                    # 记下 exit 返回码
    a.mov_imm64(R10, cells + 8)
    a.load(RBP, R10, 0)                     # 还原本帧的 rbp
    a.mov_imm64(R10, cells)
    a.load(RSP, R10, 0)                     # 栈拨回入口（[rsp] 就是返回地址）
    a.mov_imm64(RAX, cells + 16)
    a.load(RAX, RAX, 0)                     # 返回值 = 返回码
    a.ret()
    return _alloc_rwx(bytes(a.buf)), cells


def patch_exit_import(base, stub_addr):
    """把 PE 导入表里的 ExitProcess 槽改指向替身，返回改了几处。"""
    opt = _PE_OPT.get(int(base))
    if opt is None:
        return 0
    dd = opt + 112
    imp_rva = _u32(ctypes.string_at(base + dd + 8, 8), 0)   # 第 2 个数据目录 = 导入表
    if imp_rva == 0:
        return 0
    patched = 0
    iid = imp_rva
    while True:
        rec = ctypes.string_at(base + iid, 20)
        ilt_rva, _tds, _fwd, name_rva, iat_rva = struct.unpack("<IIIII", rec)
        if name_rva == 0 and ilt_rva == 0:
            break
        thunk, slot = ilt_rva, iat_rva
        while True:
            val = _u64(ctypes.string_at(base + thunk, 8), 0)
            if val == 0:
                break
            if not (val & IMAGE_ORDINAL_FLAG64):
                fn_name = _read_cstr(base, val + 2)
                if fn_name == "ExitProcess":
                    struct.pack_into(
                        "<Q",
                        (ctypes.c_char * 8).from_address(base + slot), 0,
                        stub_addr)
                    patched += 1
            thunk += 8
            slot += 8
        iid += 20
    return patched


def make_entry_trampoline(base, init_rva, main_rva, cells=None):
    """生成位置无关的入口跳板：以自身 rbp 为栈底调用 init，再调用 main。

    模拟真实 PE 的 __start（push rbp; rcx=rbp; call heap_init; call main），
    但不调用 ExitProcess，因此可在本进程内安全执行。返回可执行入口地址。

    cells 给定时，入口第一件事是把 rsp / rbp 记进去，供 ExitProcess 替身
    （见 make_exit_trampoline）把栈拨回来。
    """
    from .x64asm import Asm
    RAX, RCX, RSP, RBP = 0, 1, 4, 5
    R10 = 10
    a = Asm()
    if cells:
        a.mov_imm64(R10, cells)
        a.store(RSP, R10, 0)
        a.store(RBP, R10, 8)
    a.push(RBP)
    a.mov_rr(RBP, RSP)
    a.mov_rr(RCX, RBP)
    a.mov_imm64(RAX, base + init_rva)
    a.raw(b"\xff\xd0")                  # call rax
    a.mov_imm64(RAX, base + main_rva)
    a.raw(b"\xff\xd0")                  # call rax
    a.pop(RBP)
    a.ret()
    return _alloc_rwx(bytes(a.buf))


def free_pe(base, size=0):
    """释放 load_pe 分配的可执行镜像。

    PAGE_EXECUTE_READWRITE 页不会自动回收：反复内存执行而不释放，每次泄漏一整个
    image（几百 KB），长时间作 REPL/守护进程会吃满地址空间。故用完必须显式释放。
    """
    if not base:
        return False
    _PE_OPT.pop(int(base), None)
    k32.VirtualFree.restype = wintypes.BOOL
    k32.VirtualFree.argtypes = [ctypes.c_void_p, ctypes.c_size_t, wintypes.DWORD]
    return bool(k32.VirtualFree(ctypes.c_void_p(int(base)), 0, MEM_RELEASE))


def _setup_handle_protos():
    k32.CreatePipe.restype = wintypes.BOOL
    k32.CreatePipe.argtypes = [ctypes.POINTER(wintypes.HANDLE),
                              ctypes.POINTER(wintypes.HANDLE),
                              ctypes.c_void_p, wintypes.DWORD]
    k32.SetStdHandle.restype = wintypes.BOOL
    k32.SetStdHandle.argtypes = [wintypes.DWORD, wintypes.HANDLE]
    k32.GetStdHandle.restype = wintypes.HANDLE
    k32.GetStdHandle.argtypes = [wintypes.DWORD]
    k32.ReadFile.restype = wintypes.BOOL
    k32.ReadFile.argtypes = [wintypes.HANDLE, ctypes.c_void_p, wintypes.DWORD,
                            ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p]
    k32.CloseHandle.restype = wintypes.BOOL
    k32.CloseHandle.argtypes = [wintypes.HANDLE]


def capture_run(base, rva, restype=ctypes.c_int64, init_rva=None):
    """重定向 stdout 到匿名管道，调用 main，返回 (retcode, 输出 bytes)。

    init_rva 给定时，先经 trampoline 执行该初始化例程（heap_init），
    保证运行时全局状态（mark 栈、栈底）在 main 前就绪。
    """
    _setup_handle_protos()
    STD_OUTPUT_HANDLE = -11
    rd, wr = wintypes.HANDLE(), wintypes.HANDLE()
    if not k32.CreatePipe(ctypes.byref(rd, ), ctypes.byref(wr), None, 0):
        raise OSError("CreatePipe 失败")
    saved = k32.GetStdHandle(STD_OUTPUT_HANDLE)
    # 6.3：SetStdHandle 只换 kernel32 的进程标准句柄，Python 的 sys.stdout 仍绑在
    # CRT fd 1 上。不备份/恢复 fd 1，调用方之后所有 print 都会静默丢失——这正是
    # 内存执行长期只存在于库、没接进 CLI 的原因。这里用 os.dup/os.dup2 兜住 CRT 层。
    try:
        sys.stdout.flush()
    except Exception:
        pass
    saved_fd = None
    try:
        saved_fd = os.dup(1)
    except OSError:
        saved_fd = None
    if not k32.SetStdHandle(STD_OUTPUT_HANDLE, wr):
        raise OSError("SetStdHandle 失败")
    # 目标里的 `exit(code)` 与运行期报错都发 ExitProcess：把它的 IAT 槽换成替身，
    # 否则目标的第一次 exit 会把宿主 Python 一起带走（管道里已写的内容随之丢失）。
    stub_addr = cells = entry = 0
    try:
        if init_rva is not None:
            stub_addr, cells = make_exit_trampoline()
            patched = patch_exit_import(base, stub_addr)
            entry = make_entry_trampoline(base, init_rva, rva,
                                          cells if patched else None)
            rc = call_func(entry, 0, restype)
        else:
            rc = call_func(base, rva, restype)
    finally:
        _free_rwx(entry)
        _free_rwx(stub_addr)
        _free_rwx(cells)
        k32.SetStdHandle(STD_OUTPUT_HANDLE, saved)
        if saved_fd is not None:
            try:
                os.dup2(saved_fd, 1)
            finally:
                os.close(saved_fd)
        k32.CloseHandle(wr)
    # 读取管道全部内容
    chunks = []
    buf = ctypes.create_string_buffer(4096)
    got = wintypes.DWORD()
    while True:
        ok = k32.ReadFile(rd, buf, 4096, ctypes.byref(got), None)
        if not ok or got.value == 0:
            break
        chunks.append(buf.raw[:got.value])
    k32.CloseHandle(rd)
    return rc, b"".join(chunks)
