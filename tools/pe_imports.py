#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""pe_imports.py —— 只读 PE 导入表，回答一个问题：这个 exe 到底依赖谁。

为什么需要它：
    「运行时零依赖」和「自举脱离 CPython」这两句话，只能靠导入表证明。
    路径里没有 Python、机器上没装 Python，都不等于二进制不 import python311.dll——
    有可能它只是碰巧没被调用。导入表是硬证据。

用法：
    python tools/pe_imports.py impor/imporc.exe
    python tools/pe_imports.py impor_native.exe --json
"""

import json
import struct
import sys


def parse_imports(path):
    with open(path, "rb") as f:
        data = f.read()

    if data[:2] != b"MZ":
        raise ValueError("不是 PE 文件")
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if data[e_lfanew:e_lfanew + 4] != b"PE\0\0":
        raise ValueError("PE 签名不对")

    coff = e_lfanew + 4
    machine, nsec = struct.unpack_from("<HH", data, coff)
    opt_size = struct.unpack_from("<H", data, coff + 16)[0]
    opt = coff + 20
    magic = struct.unpack_from("<H", data, opt)[0]
    is64 = magic == 0x20B

    # 数据目录：PE32 偏移 96，PE32+ 偏移 112。
    # 注意第 0 项是「导出表」，第 1 项才是「导入表」——第一版写成读第 0 项，
    # 结果连 notepad.exe 都被判成「零导入」，这种错会直接毁掉一条结论。
    dd = opt + (112 if is64 else 96)
    imp_rva, imp_size = struct.unpack_from("<II", data, dd + 8)

    sec_off = opt + opt_size
    sections = []
    for i in range(nsec):
        s = sec_off + i * 40
        name = data[s:s + 8].rstrip(b"\0").decode("latin1")
        vsize, vaddr, rsize, raddr = struct.unpack_from("<IIII", data, s + 8)
        sections.append((name, vaddr, max(vsize, rsize), raddr))

    def rva2off(rva):
        for _name, vaddr, vsize, raddr in sections:
            if vaddr <= rva < vaddr + vsize:
                return raddr + (rva - vaddr)
        return None

    dlls = []
    if imp_rva:
        off = rva2off(imp_rva)
        while off:
            entry = data[off:off + 20]
            if len(entry) < 20:
                break
            orig_thunk, _ts, _fc, name_rva, first_thunk = struct.unpack("<IIIII", entry)
            if name_rva == 0:
                break
            noff = rva2off(name_rva)
            end = data.index(b"\0", noff)
            dll = data[noff:end].decode("latin1")
            dlls.append(dll)
            off += 20

    return {
        "path": path,
        "arch": "x64" if is64 else "x86",
        "machine": hex(machine),
        "imports": dlls,
        "python_deps": [d for d in dlls if "python" in d.lower()],
    }


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not args:
        print("用法: python tools/pe_imports.py <exe> [--json]")
        return 2
    out = []
    for p in args:
        try:
            r = parse_imports(p)
        except Exception as e:  # noqa: BLE001
            print("%s: 解析失败：%s" % (p, e))
            continue
        out.append(r)
        if "--json" not in sys.argv:
            print("=" * 60)
            print("%s  (%s)" % (r["path"], r["arch"]))
            print("导入 DLL：%d 个" % len(r["imports"]))
            for d in r["imports"]:
                print("  - " + d)
            if r["python_deps"]:
                print("!! 依赖 Python：%s" % ", ".join(r["python_deps"]))
            else:
                print("-> 不依赖任何 Python DLL")
    if "--json" in sys.argv:
        print(json.dumps(out, ensure_ascii=False, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
