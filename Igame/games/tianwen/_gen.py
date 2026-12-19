# -*- coding: utf-8 -*-
"""生成 game.impor：把 30 颗星的初始坐标写成字面量，替换 //SINHERE。
不再使用正弦表，运行时用增量旋转。
"""
import math, io, os

D = os.path.dirname(os.path.abspath(__file__))
tmpl = os.path.join(D, "_tmpl.impor")
out = os.path.join(D, "game.impor")

SR = [40, 52, 44,
      130, 155, 182,
      110, 140, 168,
      96, 120, 146,
      150, 176, 204,
      210, 240, 175, 255, 200,
      230, 160, 250, 140, 215,
      120, 265, 190, 245, 155]
SA = [10, 16, 22,
      88, 95, 102,
      163, 170, 177,
      243, 250, 257,
      313, 320, 327,
      40, 62, 120, 140, 205,
      232, 280, 300, 340, 15,
      55, 85, 355, 190, 225]

xs = [round(r * math.cos(math.radians(a)), 2) for r, a in zip(SR, SA)]
ys = [round(r * math.sin(math.radians(a)), 2) for r, a in zip(SR, SA)]

def arr(name, vals):
    lines = ["var %s = [" % name]
    for i in range(0, len(vals), 10):
        chunk = ", ".join("%.2f" % v for v in vals[i:i + 10])
        tail = "," if i + 10 < len(vals) else ""
        lines.append("    " + chunk + tail)
    lines.append("]")
    return "\n".join(lines)

block = "\n".join([
    "// 星位（相对天极，单位像素）",
    arr("STX", xs),
    arr("STY", ys),
    "// 星图上用的固定位置（不随天穹旋转）",
    arr("P0X", xs),
    arr("P0Y", ys),
])

src = io.open(tmpl, encoding="utf-8").read()
if "//SINHERE" not in src:
    raise SystemExit("marker missing")
src = src.replace("//SINHERE", block)
io.open(out, "w", encoding="utf-8", newline="\n").write(src)
print("written", out, len(src))