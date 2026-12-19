# -*- coding: utf-8 -*-
"""离屏探针：只跑 C 层车厢模式，几秒钟出图，不用开游戏窗口。"""
import ctypes, os, struct, zlib
from ctypes import wintypes

HERE = os.path.dirname(os.path.abspath(__file__))
DLL = os.path.join(HERE, "..", "native", "rain3d.dll")
OUT = r"C:\Users\41482\AppData\Local\Doubao\User Data\Default\.doubao\agent_mode\workspace\.sessions\38457193278800642\agents\m_0cwGXOGKXIO"

W, H = 803, 535
gdi = ctypes.windll.gdi32
l = ctypes.WinDLL(DLL)


class BMIH(ctypes.Structure):
    _fields_ = [("biSize", wintypes.DWORD), ("biWidth", wintypes.LONG),
                ("biHeight", wintypes.LONG), ("biPlanes", wintypes.WORD),
                ("biBitCount", wintypes.WORD), ("biCompression", wintypes.DWORD),
                ("biSizeImage", wintypes.DWORD), ("biXPelsPerMeter", wintypes.LONG),
                ("biYPelsPerMeter", wintypes.LONG), ("biClrUsed", wintypes.DWORD),
                ("biClrImportant", wintypes.DWORD)]


class BMI(ctypes.Structure):
    _fields_ = [("bmiHeader", BMIH), ("bmiColors", wintypes.DWORD * 3)]


def make_dib(w, h):
    hdc = gdi.CreateCompatibleDC(0)
    bi = BMI()
    bi.bmiHeader.biSize = ctypes.sizeof(BMIH)
    bi.bmiHeader.biWidth = w
    bi.bmiHeader.biHeight = -h
    bi.bmiHeader.biPlanes = 1
    bi.bmiHeader.biBitCount = 32
    bits = ctypes.c_void_p()
    hbmp = gdi.CreateDIBSection(hdc, ctypes.byref(bi), 0, ctypes.byref(bits), None, 0)
    gdi.SelectObject(hdc, hbmp)
    return hdc, hbmp, bits


def write_png(path, bgra, w, h):
    rows = []
    for y in range(h):
        row = bgra[y * w * 4:(y + 1) * w * 4]
        out = bytearray(w * 3)
        for x in range(w):
            out[x * 3 + 0] = row[x * 4 + 2]
            out[x * 3 + 1] = row[x * 4 + 1]
            out[x * 3 + 2] = row[x * 4 + 0]
        rows.append(b"\x00" + bytes(out))

    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xffffffff)

    png = b"\x89PNG\r\n\x1a\n"
    png += chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(b"".join(rows), 6))
    png += chunk(b"IEND", b"")
    open(path, "wb").write(png)


def shot(name, t, run, stop, stopp, cam, man, style=0):
    hdc, hbmp, bits = make_dib(W, H)
    l.r3_init(W, H)
    l.r3_car(1, ctypes.c_double(15.0), ctypes.c_double(2.55), ctypes.c_double(2.30))
    l.r3_sta(int(style))
    l.r3_car_move(ctypes.c_double(run), 1 if stop else 0, ctypes.c_double(stopp))
    l.r3_car_man(ctypes.c_double(man[0]), ctypes.c_double(man[1]), 1 if man[2] else 0)
    l.r3_cam(ctypes.c_double(cam[0]), ctypes.c_double(cam[1]), ctypes.c_double(cam[2]),
             ctypes.c_double(cam[3]), ctypes.c_double(cam[4]), ctypes.c_double(1.06))
    l.r3_render(ctypes.c_double(t))
    l.r3_present(hdc, W, H)
    buf = ctypes.string_at(bits, W * H * 4)
    write_png(os.path.join(OUT, name + ".png"), buf, W, H)
    print(name, "tris=", l.r3_tris())
    l.r3_free()
    gdi.DeleteDC(hdc)


CAM = (0.0, 1.55, 5.0, 0.0, -0.03)
for st in range(5):
    shot("sta%d" % st, 1.0, 0.0, 1, 1.0, CAM, (-0.72, 5.4, 0), st)
shot("sta2_side", 2.0, 0.0, 1, 1.0, (0.2, 1.55, 6.0, 1.5708, 0.0), (-0.72, 5.4, 0), 2)
print("done")