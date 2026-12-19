# -*- coding: utf-8 -*-
"""生成 Impor 应用图标（v8：四沓源文件 + 纸面 Impor 标签）。

设计约定（2026-12-13 v8）：
  - 外底板透明，不留方形藏青背景板；
  - 中央是四张错开叠放的源文件页面，纸张整体放大、占满更多图标区域；
  - “Impor” 标签写在最前面那张白纸的空白处；
  - 墨绿、紫色只做小圆点和代码条点缀；不使用 “I++” 旧标识。

输出：
  impor/assets/icons/impor.svg       矢量源（设计稿/文档用）
  impor/assets/icons/impor-1024.png  母版
  impor/assets/icons/impor-512/256/128/64/48/32/16.png
  impor/assets/icons/impor.ico       Windows 多尺寸图标
"""
import os
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "impor", "assets", "icons")

S = 4
BASE = 1024
W = BASE * S

GREEN = (70, 185, 138)
PURPLE = (155, 140, 242)
PAPER_R3 = (189, 205, 215)     # 最后面一张
PAPER_R2 = (208, 219, 226)     # 倒数第二张
PAPER_MID = (228, 235, 240)    # 倒数第三张
PAPER_FRONT = (255, 255, 255)  # 最前面一张：白纸
INK_PAPER = (27, 40, 64)
RULE = (198, 209, 217)
FONT_CANDIDATES = (
    r"C:\Windows\Fonts\arialbd.ttf",
    r"C:\Windows\Fonts\segoeuib.ttf",
    r"C:\Windows\Fonts\arial.ttf",
)
WORD = "Impor"


def sc(v):
    return int(round(v * S))


def _font(size):
    for path in FONT_CANDIDATES:
        if os.path.exists(path):
            try:
                return ImageFont.truetype(path, size)
            except OSError:
                pass
    return ImageFont.load_default()


def fit_font(text, target_w, start=360, step=14):
    size = sc(start)
    for _ in range(24):
        f = _font(size)
        probe = Image.new("RGB", (10, 10))
        pd = ImageDraw.Draw(probe)
        if pd.textlength(text, font=f) <= target_w:
            return f
        size -= sc(step)
    return f


def _sheet(d, x, y, w, h, fill, outline=None):
    d.rounded_rectangle(
        [sc(x), sc(y), sc(x + w), sc(y + h)],
        radius=sc(30), fill=fill, outline=outline, width=sc(10),
    )


def build_master():
    bg = Image.new("RGBA", (W, W), (0, 0, 0, 0))
    d = ImageDraw.Draw(bg)

    # 四张纸：从最后面到最前面依次向左上方错开；竖向长纸并尽量占满图标
    pw, ph = 720, 884
    _sheet(d, 200, 116, pw, ph, PAPER_R3)
    _sheet(d, 184, 100, pw, ph, PAPER_R2)
    _sheet(d, 168, 84, pw, ph, PAPER_MID)
    _sheet(d, 152, 68, pw, ph, PAPER_FRONT, outline=RULE)

    # 前面纸张：标题栏三点（墨绿 / 紫 / 浅灰）
    dot_y = 148
    for cx, col in ((212, GREEN), (256, PURPLE), (300, RULE)):
        d.ellipse([sc(cx - 16), sc(dot_y - 16), sc(cx + 16), sc(dot_y + 16)], fill=col)

    # 顶部几行代码条
    d.rounded_rectangle([sc(212), sc(196), sc(448), sc(220)], radius=sc(10), fill=GREEN)
    d.rounded_rectangle([sc(212), sc(240), sc(388), sc(264)], radius=sc(10), fill=PURPLE)
    d.rounded_rectangle([sc(212), sc(284), sc(496), sc(308)], radius=sc(10), fill=RULE)

    # 纸面空白处的 Impor 标签
    word_font = fit_font(WORD, sc(460), start=226, step=10)
    wb = d.textbbox((0, 0), WORD, font=word_font)
    tw, th = wb[2] - wb[0], wb[3] - wb[1]
    lx = (W - tw) / 2 - wb[0]
    ly = sc(536) - th / 2 - wb[1]
    d.text((lx, ly), WORD, font=word_font, fill=INK_PAPER)

    # 标签下方两条浅灰横线，保持纸面质感
    d.rounded_rectangle([sc(212), sc(680), sc(536), sc(702)], radius=sc(10), fill=RULE)
    d.rounded_rectangle([sc(212), sc(718), sc(460), sc(740)], radius=sc(10), fill=RULE)

    return bg


def write_svg():
    svg = """<svg xmlns="http://www.w3.org/2000/svg" width="1024" height="1024" viewBox="0 0 1024 1024" role="img" aria-label="Impor 应用图标">
  <title>Impor 应用图标</title>
  <rect x="200" y="116" width="720" height="884" rx="30" fill="#BDCDD7"/>
  <rect x="184" y="100" width="720" height="884" rx="30" fill="#D0DBE2"/>
  <rect x="168" y="84" width="720" height="884" rx="30" fill="#E4EBF0"/>
  <rect x="152" y="68" width="720" height="884" rx="30" fill="#FFFFFF" stroke="#C6D1D9" stroke-width="10"/>
  <circle cx="212" cy="148" r="16" fill="#46B98A"/>
  <circle cx="256" cy="148" r="16" fill="#9B8CF2"/>
  <circle cx="300" cy="148" r="16" fill="#C6D1D9"/>
  <rect x="212" y="196" width="236" height="24" rx="10" fill="#46B98A"/>
  <rect x="212" y="240" width="176" height="24" rx="10" fill="#9B8CF2"/>
  <rect x="212" y="284" width="284" height="24" rx="10" fill="#C6D1D9"/>
  <text x="512" y="536" font-family="Arial, Helvetica, sans-serif" font-weight="700" font-size="178" fill="#1B2840" text-anchor="middle" dominant-baseline="central">Impor</text>
  <rect x="212" y="680" width="324" height="22" rx="10" fill="#C6D1D9"/>
  <rect x="212" y="718" width="248" height="22" rx="10" fill="#C6D1D9"/>
</svg>
"""
    with open(os.path.join(OUT, "impor.svg"), "w", encoding="utf-8") as f:
        f.write(svg)


def main():
    os.makedirs(OUT, exist_ok=True)
    master = build_master()
    master1024 = master.resize((BASE, BASE), Image.LANCZOS)
    master1024.save(os.path.join(OUT, "impor-1024.png"), "PNG")

    for size in (512, 256, 128, 64, 48, 32, 16):
        master1024.resize((size, size), Image.LANCZOS).save(
            os.path.join(OUT, "impor-%d.png" % size), "PNG")

    master1024.save(os.path.join(OUT, "impor.ico"), format="ICO",
                    sizes=[(16, 16), (24, 24), (32, 32), (48, 48), (64, 64),
                           (128, 128), (256, 256)])
    write_svg()
    print("icon written to", OUT)


if __name__ == "__main__":
    main()
