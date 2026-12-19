# -*- coding: utf-8 -*-
"""离屏探针：只跑 C 层车厢模式，几秒钟出图，不用开游戏窗口。"""
import ctypes, os, struct, sys
from ctypes import wintypes

HERE = os.path.dirname(os.path.abspath(__file__))
DLL = os.path.join(HERE, "..", "native", "rain3d.dll")
OUT = r"C:\Users\41482\AppData\Local\Doubao\User Data\Default\.doubao\agent_mode\workspace\.sessions\38457193278800642\agents\m_0cwGXOGKXIO"

W, H = 803, 535

u32 = ctypes.windll.user32
gdi = ctypes.windll.gdi32

l = ctypes.WinDLL(DLL)


class BITMAPINFOHEADER(ctypes.Structure):
    _fields_ = [("biSize", wintypes.DWORD), ("biWidth", wintypes.LONG),
                ("biHeight", wintypes.LONG), ("biPlanes", wintypes.WORD),
                ("biBitCount", wintypes.WORD), ("biCompression", wintypes.DWORD),
                ("biSizeImage", wintypes.DWORD), ("biXPelsPerMeter", wintypes.LONG),
                ("biYPelsPerMeter", wintypes.LONG), ("biClrUsed", wintypes.DWORD),
                ("biClrImportant", wintypes.DWORD)]


class BITMAPINFO(ctypes.Structure):
    _fields_ = [("bmiHeader", BITMAPINFOHEADER), ("bmiColors", wintypes.DWORD * 3)]


def make_dib(w, h):
    hdc = gdi.CreateCompatibleDC(0)
    bi = BITMAPINFO()
    bi.bmiHeader.biSize = ctypes.sizeof(BITMAPINFOHEADER)
    bi.bmiHeader.biWidth = w
    bi.bmiHeader.biHeight = -h
    bi.bmiHeader.biPlanes = 1
    bi.bmiHeader.biBitCount = 32
    bi.bmiHeader.biCompression = 0
    bits = ctypes.c_void_p()
    hbmp = gdi.CreateDIBSection(hdc, ctypes.byref(bi), 0, ctypes.byref(bits), None, 0)
    gdi.SelectObject(hdc, hbmp)
    return hdc, hbmp, bits


def save_png(hdc, bits, path):
    hbmp2 = gdi.CreateCompatibleBitmap(hdc, W, H)
    mem = gdi.CreateCompatibleDC(hdc)
    gdi.SelectObject(mem, hbmp2)
    gdi.BitBlt(mem, 0, 0, W, H, hdc, 0, 0, 0x00CC0020)
    hbmp2 = gdi.SelectObject(mem, hbmp2)

    class BMI(ctypes.Structure):
        _fields_ = [("biSize", wintypes.DWORD), ("biWidth", wintypes.LONG),
                    ("biHeight", wintypes.LONG), ("biPlanes", wintypes.WORD),
                    ("biBitCount", wintypes.WORD), ("biCompression", wintypes.DWORD),
                    ("biSizeImage", wintypes.DWORD), ("biXPelsPerMeter", wintypes.LONG),
                    ("biYPelsPerMeter", wintypes.LONG), ("biClrUsed", wintypes.DWORD),
                    ("biClrImportant", wintypes.DWORD)]

    class BI(ctypes.Structure):
        _fields_ = [("bmiHeader", BMI), ("bmiColors", wintypes.DWORD * 3)]

    bi = BI()
    bi.bmiHeader.biSize = ctypes.sizeof(BMI)
    bi.bmiHeader.biWidth = W
    bi.bmiHeader.biHeight = -H
    bi.bmiHeader.biPlanes = 1
    bi.bmiHeader.biBitCount = 24
    bi.bmiHeader.biCompression = 0
    buf = ctypes.create_string_buffer(W * H * 3)
    gdi.GetDIBits(mem, hbmp2, 0, H, buf, ctypes.byref(bi), 0)

    rows = []
    for y in range(H):
        row = bytearray(buf.raw[y * W * 3:(y + 1) * W * 3])
        for x in range(0, len(row), 3):
            row[x], row[x + 2] = row[x + 2], row[x]
        rows.append(bytes(row))

    def chunk(tag, data):
        c = struct.pack(">I", len(data)) + tag + data
        return c + struct.pack(">I", ctypes.c_uint(0).value ^ 0) if False else c + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)

    import zlib
    raw = b"".join(b"\x00" + r for r in rows)
    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 6))
    png += chunk(b"IEND", b"")
    open(path, "wb").write(png)
    gdi.DeleteObject(hbmp2)
    gdi.DeleteDC(mem)


def shot(name, t, run, stop, stopp, cam, man):
    hdc, hbmp, bits = make_dib(W, H)
    l.r3_init(W, H)
    l.r3_car(1, ctypes.c_double(15.0), ctypes.c_double(2.55), ctypes.c_double(2.30))
    l.r3_car_move(ctypes.c_double(run), 1 if stop else 0, ctypes.c_double(stopp))
    l.r3_car_man(ctypes.c_double(man[0]), ctypes.c_double(man[1]), 1 if man[2] else 0)
    l.r3_cam(ctypes.c_double(cam[0]), ctypes.c_double(cam[1]), ctypes.c_double(cam[2]),
             ctypes.c_double(cam[3]), ctypes.c_double(cam[4]), ctypes.c_double(1.06))
    l.r3_render(ctypes.c_double(t))
    l.r3_present(hdc, W, H)
    save_png(hdc, bits, os.path.join(OUT, name + ".png"))
    print(name, "tris=", l.r3_tris())
    l.r3_free()
    gdi.DeleteDC(hdc)


shot("car_a", 1.0, 12.0, 0, 0.0, (0.0, 1.55, 2.2, 0.0, -0.03), (-0.72, 5.4, 1))
shot("car_b", 2.0, 12.0, 0, 0.0, (0.0, 1.55, 6.0, 1.5708, -0.05), (-0.72, 8.6, 1))
shot("car_c", 3.0, 0.0, 1, 1.0, (0.0, 1.55, 6.0, 1.5708, -0.05), (-0.72, 8.6, 1))
shot("car_d", 4.0, 12.0, 0, 0.0, (0.0, 1.55, 12.4, 3.1416, 0.02), (-0.72, 8.6, 1))
print("done")