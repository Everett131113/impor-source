# -*- coding: utf-8 -*-
# 本文件由 Impor 编译器生成，请勿手改。
import os
import sys
_IMPOR_HERE = os.path.dirname(os.path.abspath(__file__))
_IMPOR_CANDIDATES = [
    os.environ.get("IMPOR_HOME", ""),
    'C:\\Users\\41482\\Desktop\\Impor_Master_Files\\About_Impor\\Impor 5.17.0',
    _IMPOR_HERE,
    os.path.dirname(_IMPOR_HERE),
    os.getcwd(),
]
_IMPOR_FOUND = ""
for _p in _IMPOR_CANDIDATES:
    if not _p:
        continue
    try:
        _p = os.path.abspath(_p)
    except Exception:
        continue
    if os.path.isdir(os.path.join(_p, "impor")):
        _IMPOR_FOUND = _p
        break
if _IMPOR_FOUND and _IMPOR_FOUND not in sys.path:
    sys.path.insert(0, _IMPOR_FOUND)
try:
    from impor.runtime import *
    from impor.runtime import tick_frame, err_name, err_attr
    import impor.runtime as _rt
except ModuleNotFoundError as _e:
    sys.stderr.write(
        "Impor 编译产物找不到运行时 impor.runtime。\n"
        "  已尝试: " + ", ".join([p for p in _IMPOR_CANDIDATES if p]) + "\n"
        "  修复: 设置环境变量 IMPOR_HOME 指向 Impor 安装目录，或把产物放回安装目录下运行。\n"
    )
    raise SystemExit(3) from _e
_rt.install_tb_map({38: 22, 39: 23, 40: 24, 41: 25, 42: 27, 43: 28, 44: 29, 45: 30, 46: 31, 47: 32, 48: 33, 49: 34, 50: 42, 51: 43, 52: 45, 53: 47, 55: 48, 56: 49, 57: 50, 58: 51, 59: 52, 60: 54, 61: 55, 62: 57, 64: 58, 65: 59, 66: 60, 67: 61, 68: 62, 69: 63, 70: 64, 72: 66, 73: 67, 74: 69, 75: 71, 77: 72, 78: 73, 79: 79, 80: 80, 81: 81, 82: 82, 83: 85, 84: 86, 85: 87, 86: 89, 87: 90, 88: 91, 89: 92, 90: 94, 91: 96, 93: 97, 94: 98, 95: 99, 96: 101, 98: 102, 99: 103, 100: 104, 102: 105, 103: 106, 104: 107, 105: 108, 106: 109, 107: 110, 108: 111, 109: 112, 110: 116, 111: 117, 112: 118, 113: 119, 114: 120, 115: 121, 116: 122, 117: 123, 118: 124, 119: 125, 120: 126, 121: 127, 122: 128, 124: 130, 125: 131, 126: 132, 128: 133, 129: 134, 130: 135, 131: 136, 132: 137, 133: 138, 134: 139, 135: 140, 136: 142, 137: 143, 138: 144, 139: 145, 140: 146, 141: 147, 142: 148, 143: 149, 144: 151, 145: 152, 146: 153, 147: 154, 148: 155, 149: 156, 150: 157, 151: 158, 152: 159, 153: 160, 154: 161, 155: 162, 156: 163, 157: 164, 158: 165, 159: 166, 160: 168, 161: 171, 162: 172, 163: 179, 164: 180, 165: 181, 166: 182, 167: 183, 168: 184, 169: 185, 170: 186, 171: 188, 172: 189, 174: 190, 175: 191, 176: 192, 177: 193, 178: 194, 179: 195, 180: 196, 181: 197, 182: 198, 183: 199, 184: 200, 185: 201, 186: 202, 187: 203, 188: 204, 189: 205, 190: 207, 192: 208, 193: 209, 194: 210, 195: 211, 196: 215, 197: 217, 198: 218, 199: 222, 200: 223, 201: 224, 202: 225, 203: 226, 204: 227, 205: 231, 206: 232, 207: 233, 208: 234, 209: 235, 211: 237, 212: 238, 213: 239, 214: 242, 215: 243, 216: 244, 217: 245, 218: 246, 219: 247, 220: 248, 221: 249, 222: 250, 223: 251, 224: 252, 225: 253, 226: 254, 227: 255, 228: 256, 229: 257, 230: 258, 231: 259, 232: 260, 233: 261, 234: 262, 235: 263, 236: 264, 237: 265, 238: 266, 239: 267, 240: 270, 241: 271, 242: 272, 243: 273, 244: 274, 245: 276, 246: 277, 247: 278, 248: 279, 249: 280, 250: 281, 251: 282, 252: 285, 253: 287, 254: 288, 255: 289, 256: 291, 257: 292, 258: 293, 259: 294, 260: 295, 261: 296, 262: 297, 263: 298, 264: 299, 265: 300, 266: 301, 267: 303, 268: 304, 269: 305, 270: 306, 271: 307, 272: 308, 273: 309, 274: 312, 275: 313, 276: 314, 277: 315, 278: 316, 279: 317, 280: 318, 281: 319, 282: 322, 283: 323, 284: 324, 285: 325, 286: 326, 287: 330, 288: 332, 289: 333, 290: 334, 291: 335, 292: 337, 293: 338, 294: 340, 295: 341, 296: 342, 297: 343, 298: 344, 299: 345, 300: 347, 302: 348, 303: 349, 304: 353, 305: 354, 306: 355, 307: 356, 308: 357, 309: 358, 310: 359, 311: 360, 312: 361, 313: 362, 314: 363, 315: 364, 316: 365, 317: 366, 318: 367, 319: 368, 320: 369, 321: 370, 322: 373, 324: 374, 325: 375, 326: 378, 327: 379, 328: 380, 329: 381, 330: 382, 331: 383, 332: 384, 333: 385, 334: 386, 335: 387, 336: 388, 337: 389, 338: 390, 339: 391, 340: 392, 341: 393, 342: 394, 343: 395, 344: 396, 345: 397, 346: 398, 347: 399, 348: 403, 350: 404, 351: 405, 352: 406, 353: 407, 354: 408, 355: 409, 356: 410, 357: 411, 358: 412, 359: 413, 360: 414, 361: 415, 362: 416, 363: 417, 364: 418, 365: 419, 366: 420, 367: 421, 368: 422, 369: 423, 370: 424, 371: 425, 373: 426, 374: 427, 375: 428, 376: 429, 377: 430, 378: 431, 379: 432, 380: 433, 381: 434, 382: 435, 383: 436, 384: 439, 385: 440, 386: 441, 387: 442, 388: 443, 389: 444, 390: 445, 391: 446, 392: 447, 393: 450, 394: 451, 395: 452, 396: 453, 397: 454, 398: 455, 399: 456, 401: 457, 402: 458, 403: 459, 404: 460, 405: 461, 406: 462, 407: 463, 408: 464, 409: 465, 410: 466, 411: 467, 412: 468, 413: 469, 414: 470, 415: 471, 416: 474, 418: 475, 419: 476, 420: 477, 421: 478, 422: 479, 423: 480, 425: 481, 426: 482, 427: 483, 428: 484, 429: 485, 430: 486, 431: 487, 432: 488, 433: 489, 434: 490, 435: 491, 436: 492, 437: 493, 438: 494, 439: 495, 440: 496, 441: 497, 442: 498, 443: 500, 444: 502, 445: 503, 446: 504, 447: 505, 448: 506, 449: 507, 450: 508, 451: 509, 452: 510, 453: 511, 454: 512, 455: 513, 456: 514, 457: 515, 458: 518, 459: 520, 460: 521, 461: 522, 462: 523, 463: 524, 464: 525, 465: 526, 466: 527, 467: 528, 468: 529, 469: 530, 470: 531, 471: 532, 472: 533, 473: 534, 474: 535, 475: 536, 476: 537, 477: 538, 478: 539, 479: 540, 480: 543, 482: 544, 483: 545, 484: 546, 485: 547, 486: 548, 487: 549, 488: 550, 489: 551, 490: 552, 491: 553, 492: 554, 493: 555, 494: 556, 495: 557, 496: 558, 497: 559, 498: 560, 499: 561, 500: 562, 501: 563, 502: 564, 503: 565, 504: 566, 505: 567, 506: 568, 507: 569, 508: 570, 509: 573, 510: 574, 511: 575, 512: 578, 513: 579, 514: 580, 515: 581, 516: 582, 517: 583, 518: 584, 519: 585, 520: 586, 521: 587, 522: 588, 523: 589, 524: 590, 525: 592, 526: 593, 527: 594, 528: 595, 529: 596, 530: 597, 531: 598, 532: 599, 533: 600, 534: 601, 535: 602, 536: 603, 537: 604, 538: 606, 540: 609, 541: 610, 542: 611, 543: 612, 544: 613, 545: 614, 546: 615, 547: 616, 548: 617, 549: 620, 550: 621, 551: 622, 553: 624, 554: 625, 555: 626, 556: 627, 557: 628, 558: 629, 559: 630, 560: 631, 561: 632, 562: 633, 563: 634, 564: 637, 565: 638, 566: 639, 567: 640, 568: 641, 569: 642, 570: 643, 571: 644, 572: 645, 573: 646, 575: 647, 576: 648, 577: 649, 578: 650, 579: 652, 580: 653, 581: 654, 582: 655, 583: 656, 584: 657, 585: 658, 586: 659, 587: 660, 588: 661, 589: 665, 590: 667, 591: 668, 592: 669, 593: 670, 594: 672, 595: 673, 596: 674, 597: 675, 598: 676, 599: 677, 601: 679, 602: 680, 603: 682, 604: 683, 605: 684, 606: 685, 607: 686, 608: 688, 609: 689, 610: 690, 611: 692, 612: 693, 613: 694, 614: 695, 615: 696, 616: 697, 617: 698, 618: 702, 619: 703, 620: 704, 621: 705, 622: 706, 623: 707, 624: 708, 625: 711, 626: 712, 627: 714, 628: 715, 629: 716, 630: 717, 631: 718, 632: 719, 633: 720, 634: 721, 635: 724, 636: 725, 637: 726, 638: 727, 639: 728, 640: 729, 641: 730, 642: 731, 643: 732, 644: 735, 645: 738, 646: 739, 647: 740, 648: 741, 649: 742, 650: 744, 651: 745, 652: 746, 653: 747, 654: 748, 655: 749, 656: 750, 657: 751, 658: 752, 659: 753, 660: 754, 661: 755, 662: 756, 663: 757, 664: 758, 665: 759, 666: 761, 667: 762, 668: 764, 670: 769, 671: 770, 672: 771, 673: 772, 674: 773, 675: 774, 676: 775, 677: 776, 678: 777, 679: 778, 680: 779, 681: 780, 682: 782, 683: 783, 684: 785, 685: 786, 686: 787, 687: 788, 688: 789, 689: 791, 690: 792, 691: 794, 692: 795, 693: 797, 694: 798, 695: 802, 696: 803, 697: 804, 698: 805, 700: 806, 701: 807, 702: 808, 703: 809, 704: 810, 705: 811, 706: 813, 707: 814, 708: 815, 709: 816, 710: 817, 711: 818, 712: 819, 713: 821, 714: 822, 715: 823, 716: 824, 717: 825, 718: 826, 719: 827, 720: 828, 721: 831, 722: 832, 723: 833, 724: 835, 726: 836, 727: 837, 728: 838, 729: 839, 730: 840, 731: 841, 732: 842, 733: 844, 734: 845, 735: 846, 736: 847, 737: 848, 739: 850, 740: 851, 741: 852, 742: 853, 743: 854, 744: 855, 745: 860, 746: 861, 747: 862, 748: 863, 749: 864, 750: 865, 751: 866, 752: 867, 753: 868, 754: 869, 755: 870, 756: 871, 757: 872, 758: 873, 759: 874, 760: 877, 761: 878, 762: 879, 763: 882, 764: 883, 765: 884, 766: 888, 767: 889, 768: 890, 769: 891, 770: 892, 771: 893, 772: 894, 773: 895, 774: 896, 775: 897, 776: 898, 777: 899, 778: 900, 779: 901, 780: 902, 781: 903, 782: 906, 783: 907, 784: 908, 785: 909, 786: 910, 788: 911, 789: 912, 790: 913, 791: 914, 792: 915, 793: 916, 794: 917, 795: 918, 796: 919, 797: 921, 798: 922, 799: 923, 800: 924, 801: 925}, __file__, 'C:\\\\Users\\\\41482\\\\Desktop\\\\Impor_Master_Files\\\\Igame\\\\igfx.impor', ['// ============================================================', '// Igame 原生运行时 · igfx（纯 Impor 的 Win32 窗口 + GDI 画布）', '// ------------------------------------------------------------', '// 不 import tkinter：全部靠 ffi 直接调 user32/gdi32。', '//   * 窗口：CreateWindowExA（12 个参数，需要 Impor 的 FFI 参数上限 ≥ 12）', '//     类名借用系统已注册的 "STATIC"（带标题栏，可拖拽 / 最小化 / 关闭），客户区自己作画', '//   * 绘制：内存 DC + 兼容位图做双缓冲，每帧 BitBlt 一次性贴屏（不闪）', '//   * 图元：填充矩形 / 填充多边形 / 直线 / 文本（支持中文，UTF-16 自己拼）', '//   * 输入：GetAsyncKeyState 轮询（ESC 退出、方向键、字母键）', '//', '// 用法：', '//     import igfx', '//     var cv = igfx.init(1200, 700, "Igame")', '//     igfx.clear(cv, igfx.rgb(8, 14, 18))', '//     igfx.rect(cv, 10, 10, 80, 40, igfx.rgb(90, 220, 200))', '//     igfx.text(cv, 20, 20, "你好 Impor", 20, 0, igfx.rgb(255, 255, 255))', '//     igfx.present(cv)', '//     if igfx.quit(cv)', '//         ...', '// ============================================================', '', 'var K32 = "C:/Windows/System32/kernel32.dll"', 'var U32 = "C:/Windows/System32/user32.dll"', 'var G32 = "C:/Windows/System32/gdi32.dll"', 'var M32 = "C:/Windows/System32/msimg32.dll"', '', 'var WS_POPUP = 2147483648', 'var WS_VISIBLE = 268435456', 'var WS_CAPTION = 12582912', 'var WS_SYSMENU = 524288', 'var WS_MINIMIZEBOX = 131072', 'var SW_SHOW = 5', 'var SRCCOPY = 13369376', 'var TRANSPARENT = 1', '', '// zxwin.dll：把 12 参数的 CreateWindowExA 包成「塞槽位 + 无参调用」，', '// 绕开 FFI 6/8 参数上限（CreateWindowExA 12 参必须这样过）', '//', '// 路径口径：5.17 的 ffi_open 把相对路径解析成「入口脚本所在目录」，', '// 而游戏入口都在 games\\<id>\\ 下，写 "zxwin64.dll" 会去找 games\\<id>\\zxwin64.dll。', '// 所以这里统一用库根绝对路径（与 launcher.impor 的 SPAWN 同口径，搬目录时一起改）。', 'var LIBROOT = "C:/Users/41482/Desktop/Impor_Master_Files/Igame"', 'var ZDL = LIBROOT + "/zxwin64.dll"', '// zxwin 的参数暂存区：所有超参调用都先把值写进这里，再只传一个指针过去', 'var ZAB = 0', '', 'def _zab()', '    if ZAB == 0', '        ZAB = ffi_alloc(128)', '    return ZAB', 'var LIBS = { "k": 0, "u": 0, "g": 0, "m": 0, "z": 0 }', 'var ST = { "cv": none }', '// winmm：只用来把定时器精度提到 1ms（timeBeginPeriod），让 sleep(0.001) 真的只睡 1ms', 'var WM64 = "C:/Windows/System32/winmm.dll"', 'var TIMER_HI = false', '', 'def _timer_1ms()', '    if TIMER_HI', '        return true', '    try', '        var wm = ffi_open(WM64)', '        if wm != 0', '            ffi_call(wm, "timeBeginPeriod",[1], "int",["int"])', '            TIMER_HI = true', '    catch err', '        TIMER_HI = false', '    return TIMER_HI', '// 强制缩放（1.0 = 跟随系统 DPI）。必须在 init 之前调，用于测试高 DPI 布局', 'var FORCE_SC = 1.0', '', 'def set_scale(s)', '    FORCE_SC = s', '    return FORCE_SC', '', '// ---------- 绘制缓存（全进程共享，跟具体画布无关） ----------', '// TBUF：字符串 -> [宽字符缓冲指针, 字数]，避免每次 text/measure 都逐字写一遍', '// MEAS：字符串+字号+粗体 -> 像素宽，text_c 每帧不用重复测宽', '// GRAD：渐变参数 -> 预渲染好的位图，每帧只 BitBlt 一次', 'var TBUF = { }', 'var MEAS = { }', 'var GRAD = { }', 'var SZBUF = 0', '// FFI 受控缓冲区全局只有 128 个槽，TBUF 缓存 + 环形池必须留在安全预算内，', '// 否则字符串种类一多（比如每帧变化的数值文本）就会用满 128 个槽直接崩。', 'var TBUF_MAX = 60', 'var MEAS_MAX = 300', 'var GRAD_MAX = 4', '// 溢出用的定长环形池：只在缓存放不下时拿来周转，内容每次覆盖，不进 TBUF', 'var RING = [ ]', 'var RING_I = 0', 'var RING_N = 30', 'var RING_SZ = 512', '// 各热点缓存命中 [命中, 未命中]，供 cache_stats() 出命中率', 'var STAT = { "tbuf": [0, 0], "meas": [0, 0], "grad": [0, 0] }', '', 'def _ensure_buf()', '    if SZBUF == 0', '        SZBUF = ffi_alloc(8)', '    return true', '', 'def _ring_pick(need)', '    if len(RING) == 0', '        var k = 0', '        while k < RING_N', '            RING.append(ffi_alloc(RING_SZ))', '            k = k + 1', '    var n = len(RING)', '    var b = RING[RING_I]', '    global set RING_I = (RING_I + 1) % n', '    if need > RING_SZ', '        b = ffi_alloc(need)', '    return b', '', '// 画布状态（字体 / 颜色）按 mem 句柄分开记，主画布和离屏画布互不干扰', '// 取（或首次构建）一个字符串的 UTF-16LE 缓冲', 'def _tbuf(s)', '    var got = TBUF.get(s)', '    if got != none', '        STAT["tbuf"][0] = STAT["tbuf"][0] + 1', '        return got', '    STAT["tbuf"][1] = STAT["tbuf"][1] + 1', '    var n = len(s)', '    var need = (n + 4) * 2', '    var keep = false', '    var b = 0', '    if len(TBUF) < TBUF_MAX', '        b = ffi_alloc(need)', '        keep = true', '    else', '        b = _ring_pick(need)', '    var i = 0', '    while i < n', '        var c = ord(s[i])', '        if c > 65535', '            c = 63', '        ffi_write_i64(b, c, i * 2)', '        i = i + 1', '    if keep', '        TBUF[s] = [b, n]', '    return[b, n]', '', 'def libs()', '    if LIBS["k"] == 0', '        LIBS["k"] = ffi_open(K32)', '        LIBS["u"] = ffi_open(U32)', '        LIBS["g"] = ffi_open(G32)', '        LIBS["m"] = ffi_open(M32)', '        LIBS["z"] = ffi_open(ZDL)', '    return LIBS', '', 'def rgb(r, g, b)', '    var rr = int(r)', '    var gg = int(g)', '    var bb = int(b)', '    if rr < 0', '        rr = 0', '    if rr > 255', '        rr = 255', '    if gg < 0', '        gg = 0', '    if gg > 255', '        gg = 255', '    if bb < 0', '        bb = 0', '    if bb > 255', '        bb = 255', '    // COLORREF = 0x00BBGGRR', '    return rr + gg * 256 + bb * 65536', '', '// RGB 整数 → COLORREF（rgb() 已经算好 COLORREF，这里只做取整保护）', 'def col(v)', '    return int(v)', '', '// 高分屏下把窗口客户区撑到 pw x ph 物理像素。', '// 原来走的 zxwin64.zx_resize 在这台机器上返回 1 却不改尺寸（125% 缩放下', '// 客户区仍是 600x660，画布却是 750x825，右侧和底部被切掉）。', '// 这里用 GetSystemMetrics 量出边框厚度，再用 SetWindowPos 一并补上。', '// （SWP_NOMOVE(2) | SWP_NOZORDER(4) | SWP_NOACTIVATE(16) = 22）', 'def _fit_window(u, hwnd, pw, ph)', '    var pad = ffi_call(u, "GetSystemMetrics",[92], "int",["int"])', '    var fr = ffi_call(u, "GetSystemMetrics",[32], "int",["int"]) + 2 * pad', '    var fh = ffi_call(u, "GetSystemMetrics",[4], "int",["int"]) + ffi_call(u, "GetSystemMetrics",[33], "int",["int"]) + 2 * pad', '    if fr < 2', '        fr = 2', '    if fh < 30', '        fh = 30', '    // 量 → 补 → 再量，三轮足够收敛；系统主题的边框厚度和 GetSystemMetrics 常常差几像素', '    var pass = 0', '    while pass < 3', '        ffi_call(u, "SetWindowPos",[hwnd, 0, 0, 0, pw + fr, ph + fh, 22], "bool",["int","int","int","int","int","int","int"])', '        var cr = ffi_alloc(16)', '        ffi_call(u, "GetClientRect",[hwnd, cr], "bool",["int","ptr"])', '        var v = ffi_read_i64(cr, 8)', '        var cw = v - int(v * 1.0 / 4294967296.0) * 4294967296', '        var ch = int(v * 1.0 / 4294967296.0)', '        var dw = pw - cw', '        var dh = ph - ch', '        if dw > 64 or dw < 0 - 64', '            dw = 0', '        if dh > 64 or dh < 0 - 64', '            dh = 0', '        fr = fr + dw', '        fh = fh + dh', '        pass = pass + 1', '    return true', '', 'def init(w, h, title)', '    libs()', '    var k = LIBS["k"]', '    var u = LIBS["u"]', '    var g = LIBS["g"]', '    // 把系统定时器精度提到 1ms（默认 15.6ms）。', '    // 默认精度下 sleep(0.001) 实际会睡满一个 15.6ms tick，', '    // 所有「做完一帧睡 1ms」的游戏都被硬压到 30fps 上下——这一行直接解锁帧率。', '    _timer_1ms()', '    // 关掉 DPI 虚拟化：像素 1:1，图形才锐利（必须在建窗前调用）', '    ffi_call(u, "SetProcessDPIAware",[], "bool",[])', '    var hinst = ffi_call(k, "GetModuleHandleA",[0], "int",["int"])', '    // 建窗整条链路交给 zxwin64.dll 的 zx_open：样式、AdjustWindowRectEx、', '    // CreateWindowExW、标题（UTF-8→UTF-16）、ShowWindow 全在 C 里做完。', '    // 这里只传 客户区宽、高、标题 三个参数，彻底绕开跨语言拼 RECT 的坑。', '    var z = LIBS["z"]', '    var hwnd = ffi_call(z, "zx_open",[w, h, ffi_alloc_str(title)], "int",["int", "int", "ptr"])', '    if hwnd == 0', '        ST["cv"] = none', '        return none', '    ffi_call(u, "SetForegroundWindow",[hwnd], "bool",["int"])', '    // ---------- DPI 缩放 ----------', '    // 高分屏（125% / 150%）上仍按逻辑坐标写游戏，物理像素自动放大，字更清晰。', '    // GetDpiForWindow 缺失（老系统）时退回 1.0，行为与旧版一致。', '    var sc = FORCE_SC', '    var dpi = 0', '    if sc == 1.0', '        try', '            dpi = ffi_call(u, "GetDpiForWindow",[hwnd], "int",["int"])', '        catch err', '            dpi = 96', '        if dpi > 96', '            sc = dpi * 1.0 / 96.0', '    // 屏幕装不下时缩小缩放比：宁可整体小一点，也不要把页脚切掉。', '    // 768 高的本子上 660 逻辑行 ×1.25 = 825 像素，加上标题栏就顶出屏幕了。', '    var scr_w = ffi_call(u, "GetSystemMetrics",[0], "int",["int"])', '    var scr_h = ffi_call(u, "GetSystemMetrics",[1], "int",["int"])', '    if scr_w > 0', '        var mx = (scr_w - 24) * 1.0 / w', '        if sc > mx', '            sc = mx', '    if scr_h > 0', '        var my = (scr_h - 96) * 1.0 / h', '        if sc > my', '            sc = my', '    if sc < 1.0', '        sc = 1.0', '    var pw = int(w * sc + 0.5)', '    var ph = int(h * sc + 0.5)', '    if sc != 1.0', '        _fit_window(u, hwnd, pw, ph)', '    var dc = ffi_call(u, "GetDC",[hwnd], "int",["int"])', '    var mem = ffi_call(g, "CreateCompatibleDC",[dc], "int",["int"])', '    var bmp = ffi_call(g, "CreateCompatibleBitmap",[dc, pw, ph], "int",["int", "int", "int"])', '    ffi_call(g, "SelectObject",[mem, bmp], "int",["int", "int"])', '    ffi_call(g, "SetBkMode",[mem, TRANSPARENT], "int",["int", "int"])', '    var msg = ffi_alloc(64)', '    var fonts = { }', '    var pens = { }', '    var brushes = { }', '    var cv = { "hwnd": hwnd, "dc": dc, "mem": mem, "bmp": bmp, "w": w, "h": h, "sw": pw, "sh": ph, "sc": sc, "msg": msg, "fonts": fonts, "pens": pens, "brushes": brushes, "pts": ffi_alloc(512), "wbuf": ffi_alloc(1024), "rc": ffi_alloc(16), "frame": 0, "quit": false, "ms": 0.0, "cb": 0, "cf": 0, "cc":-1, "cp": 0 }', '    // 窗口刚建好时系统还会处理 WM_DPICHANGED 把尺寸改回去，', '    // 所以第一帧再补一次尺寸（present 里做），这里只记个标记。', '    cv["fit"] = 0', '    if sc != 1.0', '        cv["fit"] = 1', '    ST["cv"] = cv', '    return cv', '', 'def clear(cv, color)', '    var u = LIBS["u"]', '    var rc = cv["rc"]', '    ffi_write_i64(rc, 0, 0)', '    ffi_write_i64(rc, cv["sw"] + cv["sh"] * 4294967296, 8)', '    ffi_call(u, "FillRect",[cv["mem"], rc, _brush(color)], "bool",["int", "ptr", "int"])', '    return true', '', '// 最近用过的刷子（同一颜色连着画很多块时，省掉 to_str + 字典查找）', 'var LASTB = { "c":-1, "h": 0 }', '// 最近用过的字体（同理，界面里同一字号会连着画很多串）', 'var LASTF = { "s":-1, "b":-1, "h": 0 }', 'var PATCOPY = 15728673', 'var NULLPEN = 0', '', 'def _brush(color)', '    if LASTB["c"] == color', '        return LASTB["h"]', '    var cache = ST["cv"]["brushes"]', '    var b = cache.get(color)', '    if b == none', '        b = ffi_call(LIBS["g"], "CreateSolidBrush",[col(color)], "int",["int"])', '        cache[color] = b', '    LASTB["c"] = color', '    LASTB["h"] = b', '    return b', '', 'def _pen(color)', '    var cache = ST["cv"]["pens"]', '    var p = cache.get(color)', '    if p == none', '        p = ffi_call(LIBS["g"], "CreatePen",[0, 1, col(color)], "int",["int", "int", "int"])', '        cache[color] = p', '    return p', '', '// 指定线宽的画笔（key 用整数拼，省掉字符串拼接）', 'def _penw(color, w)', '    var key = 0 -(color * 4096 + int(w))', '    var cache = ST["cv"]["pens"]', '    var p = cache.get(key)', '    if p == none', '        p = ffi_call(LIBS["g"], "CreatePen",[0, int(w), col(color)], "int",["int", "int", "int"])', '        cache[key] = p', '    return p', '', '// 逻辑坐标 -> 物理像素（DPI 缩放）。四舍五入，避免高分屏上出现 1px 缝', 'def _px(cv, v)', '    var s = cv.get("sc")', '    if s == none', '        return int(v)', '    return int(v * s + 0.5)', '', '// 系统 stock 对象（GetStockObject 取一次缓存起来）：', '// 18 = DC_BRUSH，8 = NULL_PEN。手写 -18 / -8 当句柄是不行的，Windows 不认。', 'var STK = { }', '// 帧率统计（真实帧间隔，不是贴屏耗时）；FPSON = -1 表示还没探过开关文件', 'var FPSON = -1', 'var FPSN = 0', 'var FPST = 0.0', 'var FPSL = 0.0', '// 最热路径用的两个句柄，取到后直接放模块变量，省掉每次的 dict 查表', 'var DCB = 0', 'var NPEN = 0', '', 'def _stock(idx)', '    var h = STK.get(idx)', '    if h == none', '        h = ffi_call(LIBS["g"], "GetStockObject",[idx], "int",["int"])', '        STK[idx] = h', '    return h', '', 'def rect(cv, x, y, w, h, color)', '    var g = LIBS["g"]', '    var mem = cv["mem"]', '    // 系统 DC_BRUSH：只选一次，之后换色只调 SetDCBrushColor。', '    // 这条路径上每一行都是一次解释执行（约 5~8us），所以 _px 一律内联，', '    // stock 句柄也提到模块变量里，省掉每个图元 4 次函数调用。', '    if DCB == 0', '        DCB = _stock(18)', '    if cv.get("cb") != DCB', '        ffi_call(g, "SelectObject",[mem, DCB], "int",["int", "int"])', '        cv["cb"] = DCB', '        cv["bc"] = -1', '    if cv.get("bc") != color', '        ffi_call(g, "SetDCBrushColor",[mem, color], "int",["int", "int"])', '        cv["bc"] = color', '    var s = cv.get("sc")', '    if s == none', '        s = 1.0', '    var x0 = int(x * s + 0.5)', '    var y0 = int(y * s + 0.5)', '    var x1 = int((x + w) * s + 0.5)', '    var y1 = int((y + h) * s + 0.5)', '    ffi_call(g, "PatBlt",[mem, x0, y0, x1 - x0, y1 - y0, PATCOPY], "bool",["int", "int", "int", "int", "int", "int"])', '    return true', '', '// 实心圆', 'def circle(cv, cx, cy, r, color)', '    var g = LIBS["g"]', '    var mem = cv["mem"]', '    // 描边和填充同色，根本不需要画笔：GDI 带画笔画椭圆约 1ms/个，', '    // 换成 NULL_PEN 只填充后约 0.17ms/个（5 倍）。填充同样走 DC_BRUSH。', '    if DCB == 0', '        DCB = _stock(18)', '        NPEN = _stock(8)', '    if cv.get("cb") != DCB', '        ffi_call(g, "SelectObject",[mem, DCB], "int",["int", "int"])', '        cv["cb"] = DCB', '        cv["bc"] = -1', '    if cv.get("cp") != NPEN', '        ffi_call(g, "SelectObject",[mem, NPEN], "int",["int", "int"])', '        cv["cp"] = NPEN', '    if cv.get("bc") != color', '        ffi_call(g, "SetDCBrushColor",[mem, color], "int",["int", "int"])', '        cv["bc"] = color', '    var s = cv.get("sc")', '    if s == none', '        s = 1.0', '    var l = int((cx - r) * s + 0.5)', '    var t = int((cy - r) * s + 0.5)', '    var ri = int((cx + r) * s + 0.5)', '    var b = int((cy + r) * s + 0.5)', '    ffi_call(g, "Ellipse",[mem, l, t, ri, b], "bool",["int", "int", "int", "int", "int"])', '    return true', '', '// 竖向渐变背景（每帧十几条实心矩形，肉眼就是平滑过渡）', '// 竖向渐变背景：首次按参数预渲染到位图，之后每帧只 BitBlt 一次', 'def vgrad(cv, y0, y1, c0, c1, steps)', '    var key = to_str(int(y0)) + "|" + to_str(int(y1)) + "|" + to_str(c0) + "|" + to_str(c1) + "|" + to_str(int(steps)) + "|" + to_str(cv["w"]) + "|" + to_str(cv["sw"])', '    var bm = GRAD.get(key)', '    if bm != none', '        STAT["grad"][0] = STAT["grad"][0] + 1', '        blit(cv, bm, 0, int(y0))', '        return true', '    STAT["grad"][1] = STAT["grad"][1] + 1', '    var hh0 = int(y1) - int(y0)', '    if hh0 < 1', '        return false', '    var sc = sub(cv["w"], hh0)', '    var r0 = c0 % 256', '    var g0 =(c0 % 65536 - r0) / 256', '    var b0 = c0 / 65536', '    var r1 = c1 % 256', '    var g1 =(c1 % 65536 - r1) / 256', '    var b1 = c1 / 65536', '    var n = int(steps)', '    if n < 2', '        n = 2', '    var i = 0', '    while i < n', '        var t = i * 1.0 / n', '        var yy = int(hh0 * t)', '        var hh = int(hh0 / n) + 1', '        var c = rgb(int(r0 +(r1 - r0) * t), int(g0 +(g1 - g0) * t), int(b0 +(b1 - b0) * t))', '        rect(sc, 0, yy, cv["w"], hh, c)', '        i = i + 1', '    if len(GRAD) >= GRAD_MAX', '        GRAD = { }', '    GRAD[key] = sc', '    blit(cv, sc, 0, int(y0))', '    return true', '', '// 用当前笔 + 填充刷画线（GDI MoveToEx / LineTo）', 'def line(cv, x0, y0, x1, y1, color)', '    var g = LIBS["g"]', '    var p = _pen(color)', '    if cv["cp"] != p', '        ffi_call(g, "SelectObject",[cv["mem"], p], "int",["int", "int"])', '        cv["cp"] = p', '    ffi_call(g, "MoveToEx",[cv["mem"], _px(cv, x0), _px(cv, y0), 0], "bool",["int", "int", "int", "int"])', '    ffi_call(g, "LineTo",[cv["mem"], _px(cv, x1), _px(cv, y1)], "bool",["int", "int", "int"])', '    return true', '', '// 填充多边形：pts = [x0, y0, x1, y1, ...]', 'def poly(cv, pts, color)', '    var n = int(len(pts) / 2)', '    if n < 3', '        return false', '    var buf = cv["pts"]', '    var i = 0', '    while i < n', '        var px = _px(cv, pts[i * 2])', '        var py = _px(cv, pts[i * 2 + 1])', '        ffi_write_i64(buf, px + py * 4294967296, i * 8)', '        i = i + 1', '    var g = LIBS["g"]', '    var pb = _brush(color)', '    var pp = _pen(color)', '    if cv["cb"] != pb', '        ffi_call(g, "SelectObject",[cv["mem"], pb], "int",["int", "int"])', '        cv["cb"] = pb', '    if cv["cp"] != pp', '        ffi_call(g, "SelectObject",[cv["mem"], pp], "int",["int", "int"])', '        cv["cp"] = pp', '    ffi_call(g, "Polygon",[cv["mem"], buf, n], "bool",["int", "ptr", "int"])', '    return true', '', '// 只填充、不描边的多边形（3D 面片、色块这类不需要轮廓的地方用它，省一次 SelectObject）', 'def polyf(cv, pts, color)', '    var n = int(len(pts) / 2)', '    if n < 3', '        return false', '    var buf = cv["pts"]', '    var i = 0', '    while i < n', '        var px = _px(cv, pts[i * 2])', '        var py = _px(cv, pts[i * 2 + 1])', '        ffi_write_i64(buf, px + py * 4294967296, i * 8)', '        i = i + 1', '    var g = LIBS["g"]', '    var pb = _brush(color)', '    var pn = NULLPEN', '    if pn == 0', '        pn = ffi_call(g, "GetStockObject",[8], "int",["int"])', '        NULLPEN = pn', '    if cv["cb"] != pb', '        ffi_call(g, "SelectObject",[cv["mem"], pb], "int",["int", "int"])', '        cv["cb"] = pb', '    if cv["cp"] != pn', '        ffi_call(g, "SelectObject",[cv["mem"], pn], "int",["int", "int"])', '        cv["cp"] = pn', '    ffi_call(g, "Polygon",[cv["mem"], buf, n], "bool",["int", "ptr", "int"])', '    return true', '', 'def _font(size, bold)', '    // 最近一次命中的字号/粗细直接返回：同一段界面里字号基本不跳，省掉 to_str + 拼串 + 字典查找', '    if LASTF["s"] == size', '        if LASTF["b"] == bold', '            return LASTF["h"]', '    var key = to_str(size) + "_" + to_str(bold)', '    var cache = ST["cv"]["fonts"]', '    var f = cache.get(key)', '    if f != none', '        LASTF["s"] = size', '        LASTF["b"] = bold', '        LASTF["h"] = f', '        return f', '    var weight = 400', '    if bold == 1', '        weight = 700', '    // 用 CreateFontA（14 个参数）：CreateFontIndirectA 的 LOGFONT 在这台机器上', '    // 会把 lfWidth 落成 -1，字形被横向压成一条线；CreateFontA 实测正常。', '    var face = ffi_alloc_str("Microsoft YaHei")', '    // CreateFontA 是 14 参数，超过 FFI 上限，走 zxwin 暂存区', '    var zf = LIBS["z"]', '    var zb = _zab()', '    ffi_write_i64(zb, 0 - size, 0)', '    ffi_write_i64(zb, 0, 8)', '    ffi_write_i64(zb, 0, 16)', '    ffi_write_i64(zb, 0, 24)', '    ffi_write_i64(zb, weight, 32)', '    ffi_write_i64(zb, 0, 40)', '    ffi_write_i64(zb, 0, 48)', '    ffi_write_i64(zb, 0, 56)', '    ffi_write_i64(zb, 1, 64)', '    ffi_write_i64(zb, 0, 72)', '    ffi_write_i64(zb, 0, 80)', '    ffi_write_i64(zb, 0, 88)', '    ffi_write_i64(zb, 0, 96)', '    var fh = ffi_call(zf, "zx_font3",[zb, face], "int",["ptr", "ptr"])', '    cache[key] = fh', '    LASTF["s"] = size', '    LASTF["b"] = bold', '    LASTF["h"] = fh', '    return fh', '', '// 量一段文字的像素宽度（带缓存：同串同字号第二次开始几乎零成本）', 'def measure(cv, s, size, bold)', '    var scl = 1.0', '    var sv = cv.get("sc")', '    if sv != none', '        scl = sv', '    var mk = s + "|" + to_str(size) + "|" + to_str(bold) + "|" + to_str(int(scl * 100))', '    var hit = MEAS.get(mk)', '    if hit != none', '        STAT["meas"][0] = STAT["meas"][0] + 1', '        return hit', '    STAT["meas"][1] = STAT["meas"][1] + 1', '    _ensure_buf()', '    var g = LIBS["g"]', '    var tb = _tbuf(s)', '    var fh = _font(_px(cv, size), bold)', '    if cv["cf"] != fh', '        ffi_call(g, "SelectObject",[cv["mem"], fh], "int",["int", "int"])', '        cv["cf"] = fh', '    ffi_call(g, "GetTextExtentPoint32W",[cv["mem"], tb[0], tb[1], SZBUF], "bool",["int", "ptr", "int", "ptr"])', '    var raw = ffi_read_i64(SZBUF, 0)', '    var cx = raw % 4294967296', '    if cx > 2147483647', '        cx = cx - 4294967296', '    var lw = int(cx / scl + 0.5)', '    if len(MEAS) > MEAS_MAX', '        MEAS = { }', '    MEAS[mk] = lw', '    return lw', '', '// 居中文字', 'def text_c(cv, cx, y, s, size, bold, color)', '    var w = measure(cv, s, size, bold)', '    return text(cv, int(cx - w / 2.0), y, s, size, bold, color)', '', '// 文本：宽字符缓冲与字体/颜色选择都带缓存，SetBkMode 在建窗口时设一次就够', 'def text(cv, x, y, s, size, bold, color)', '    var g = LIBS["g"]', '    var mem = cv["mem"]', '    var tb = _tbuf(s)', '    var fh = _font(_px(cv, size), bold)', '    if cv["cf"] != fh', '        ffi_call(g, "SelectObject",[mem, fh], "int",["int", "int"])', '        cv["cf"] = fh', '    if cv["cc"] != color', '        ffi_call(g, "SetTextColor",[mem, col(color)], "int",["int", "int"])', '        cv["cc"] = color', '    ffi_call(g, "TextOutW",[mem, _px(cv, x), _px(cv, y), tb[0], tb[1]], "bool",["int", "int", "int", "ptr", "int"])', '    return true', '', 'def _blt(dstmem, x, y, w, h, srcmem, sx, sy)', '    var z = LIBS["z"]', '    var zb = _zab()', '    ffi_write_i64(zb, dstmem, 0)', '    ffi_write_i64(zb, x, 8)', '    ffi_write_i64(zb, y, 16)', '    ffi_write_i64(zb, w, 24)', '    ffi_write_i64(zb, h, 32)', '    ffi_write_i64(zb, srcmem, 40)', '    ffi_write_i64(zb, sx, 48)', '    ffi_write_i64(zb, sy, 56)', '    ffi_write_i64(zb, SRCCOPY, 64)', '    return ffi_call(z, "zx_blt2",[zb], "int",["ptr"])', '', 'def present(cv)', '    // 前 256 帧里按 2/4/8/16… 的间隔补几次窗口尺寸：建窗瞬间系统会用', '    // WM_DPICHANGED 把窗口改回逻辑尺寸，只在第一帧补还不够，得连着补几轮。', '    if cv["fit"] == 1', '        var f = cv["frame"]', '        if f == 2 or f == 4 or f == 8 or f == 16 or f == 32 or f == 64 or f == 128 or f == 256', '            _fit_window(LIBS["u"], cv["hwnd"], cv["sw"], cv["sh"])', '    var tnow = clock()', '    _blt(cv["dc"], 0, 0, cv["sw"], cv["sh"], cv["mem"], 0, 0)', '    cv["frame"] = cv["frame"] + 1', '    var dt =(clock() - tnow) * 1000.0', '    cv["ms"] = dt', '    // 按需帧率输出：工作目录下有 .impor\\perf_on 这个文件时，每 60 帧打一行', '    // 「FPS xx · 帧 yy ms」。默认没有这个文件，一条判断就过去了。', '    if FPSON < 0', '        if fileexists(".impor/perf_on")', '            FPSON = 1', '        else', '            FPSON = 0', '    if FPSON == 1', '        if FPSL > 0', '            FPST = FPST +(tnow - FPSL) * 1000.0', '            FPSN = FPSN + 1', '            if FPSN >= 60', '                print("FPS", int(1000.0 * FPSN / FPST), "· 帧", int(FPST / FPSN * 100) / 100.0, "ms")', '                FPSN = 0', '                FPST = 0.0', '        FPSL = tnow', '    return dt', '', '// 处理消息队列；窗口被关掉 → 返回 true', 'def quit(cv)', '    if cv["quit"]', '        return true', '    var u = LIBS["u"]', '    if ffi_call(u, "IsWindow",[cv["hwnd"]], "bool",["int"]) == false', '        cv["quit"] = true', '        return true', '    var msg = cv["msg"]', '    var i = 0', '    while i < 8', '        var got = ffi_call(u, "PeekMessageA",[msg, 0, 0, 0, 1], "bool",["ptr", "int", "int", "int", "int"])', '        if got == false', '            return false', '        var hw = ffi_read_i64(msg, 0)', '        // 顺手记下左键按下：真实点击和自己点都会进消息队列，比读键状态可靠', '        var mm = ffi_read_i64(msg, 8) % 65536', '        if mm < 0', '            mm = mm + 65536', '        if mm == 513', '            KEYS["hit"] = KEYS["hit"] + 1', '        ffi_call(u, "TranslateMessage",[msg], "bool",["ptr"])', '        if hw != 0', '            ffi_call(u, "DispatchMessageA",[msg], "int",["ptr"])', '        i = i + 1', '    return false', '', '// 键盘状态批读：一次 GetKeyboardState 拿 256 字节，之后按键直接查内存。', '// 旧实现每查一个键就是一次 GetAsyncKeyState，一帧查 10 个键就是 10 次 FFI。', 'var KB = { "buf": 0, "ready": false, "ok": true, "t":-1.0 }', '', 'def _kb_refresh()', '    if LIBS["u"] == 0', '        libs()', '    if KB["ready"] == false', '        // 多留 8 字节：查 vk=255 时要读它后面那 8 个字节，别读越界', '        KB["buf"] = ffi_alloc(264)', '        KB["ready"] = true', '    if KB["ok"] == false', '        return false', '    try', '        ffi_call(LIBS["u"], "GetKeyboardState",[KB["buf"]], "bool",["ptr"])', '    catch err', '        KB["ok"] = false', '    return KB["ok"]', '', 'def _key_async(vk)', '    var v = ffi_call(LIBS["u"], "GetAsyncKeyState",[vk], "int",["int"])', '    if v < 0', '        return true', '    return false', '', 'def key(vk)', '    if LIBS["u"] == 0', '        libs()', '    // 每 ~8ms 才刷新一次整张键盘表，同一帧里查多少个键都只花一次 FFI', '    var now = clock()', '    if now - KB["t"] > 0.008', '        KB["t"] = now', '        if _kb_refresh() == false', '            return _key_async(vk)', '    if vk < 0 or vk > 255', '        return _key_async(vk)', '    // 直接按 vk 当偏移读 8 字节，只看最低位那一字节：', '// 高位字节可能是「按下=0x80」的键，读出来的 int64 会是负数，', '// 所以取模后负值补 256（256 = 一字节的模，2^64 也是它的整数倍，补完就是真值）。', '    var q = ffi_read_i64(KB["buf"], vk)', '    var b = q % 256', '    if b < 0', '        b = b + 256', '    if b > 127', '        return true', '    return false', '', '// 键按下沿检测：连续真只报一次（避免长按重复触发）', 'var KEYS = { "state": { }, "hit": 0 }', 'var ARMED = 1', '', 'def pressed(vk)', '    var on = key(vk)', '    var st = KEYS["state"]', '    var was = st.get(vk)', '    st[vk] = on', '    if on and was != true', '        return true', '    return false', '', '// 粗线（树枝、地面轮廓用）', 'def linew(cv, x0, y0, x1, y1, color, w)', '    var g = LIBS["g"]', '    var p = _penw(color, _px(cv, w))', '    if cv["cp"] != p', '        ffi_call(g, "SelectObject",[cv["mem"], p], "int",["int", "int"])', '        cv["cp"] = p', '    ffi_call(g, "MoveToEx",[cv["mem"], _px(cv, x0), _px(cv, y0), 0], "bool",["int", "int", "int", "int"])', '    ffi_call(g, "LineTo",[cv["mem"], _px(cv, x1), _px(cv, y1)], "bool",["int", "int", "int"])', '    return true', '', '// 鼠标：返回 {"x":.., "y":.., "on":bool}', 'def mouse(cv)', '    // 坐标一律交给 C 侧算：GetCursorPos + ScreenToClient 全在 C 里，', '    // Impor 侧只取两个整数，避开缓冲区指针跨语言传递不可靠的问题。', '    var z = LIBS["z"]', '    if z == 0', '        libs()', '    var px = ffi_call(z, "zx_mouse",[cv["hwnd"], 0], "int",["int", "int"])', '    var py = ffi_call(z, "zx_mouse",[cv["hwnd"], 1], "int",["int", "int"])', '    // 客户区是物理像素，换回逻辑坐标给游戏用', '    var scl = 1.0', '    var sv = cv.get("sc")', '    if sv != none', '        scl = sv', '    var cx = px', '    var cy = py', '    if scl != 1.0', '        cx = int(px / scl + 0.5)', '        cy = int(py / scl + 0.5)', '    var on = false', '    if cx >= 0', '        if cy >= 0', '            if cx < cv["w"]', '                if cy < cv["h"]', '                    on = true', '    return { "x": cx, "y": cy, "on": on }', '', 'def down(cv)', '    return key(1)', '', 'def click(cv)', '    // 左键按下：交给 C 侧 zx_mouse 直接读 GetAsyncKeyState。', '    // Impor 侧读 FFI 返回值高位不确定，消息队列又受 PeekMessage 批次限制，', '    // C 里同一进程同一线程读键状态最稳。', '    // 一次物理点击只认一次：按下触发后必须看到抬起，才重新装弹。', '    var z = LIBS["z"]', '    if z == 0', '        libs()', '    var down = ffi_call(z, "zx_mouse",[cv["hwnd"], 2], "int",["int", "int"])', '    if down != 0', '        if ARMED == 1', '            global set ARMED = 0', '            return true', '        return false', '    if ARMED == 0', '        global set ARMED = 1', '    return false', '', 'def size_w(cv)', '    return cv["w"]', '', 'def sc(cv)', '    var v = cv.get("sc")', '    if v == none', '        return 1.0', '    return v', '', 'def size_h(cv)', '    return cv["h"]', '', 'def ms(cv)', '    return cv["ms"]', '', 'def frame(cv)', '    return cv["frame"]', '', '// 删除一张画布持有的 GDI 对象（字体 / 画笔 / 画刷 / 内存 DC / 位图）。', '// 漏删会持续占用进程 GDI 句柄（单进程上限 1 万），反复开关游戏最终开不出窗口。', 'def _del_map(g, d)', '    var ks = d.keys()', '    var i = 0', '    while i < len(ks)', '        var h = d.get(ks[i])', '        if h != none and h != 0', '            ffi_call(g, "DeleteObject",[int(h)], "bool",["int"])', '        d[ks[i]] = 0', '        i = i + 1', '    return true', '', 'def _free_gdi(cv)', '    if cv.get("freed") == true', '        return true', '    var g = LIBS["g"]', '    _del_map(g, cv["fonts"])', '    _del_map(g, cv["pens"])', '    _del_map(g, cv["brushes"])', '    // 先删 DC（会隐式取消选中位图），再删位图，否则位图仍被选中状态删不掉', '    if cv["mem"] != 0', '        ffi_call(g, "DeleteDC",[cv["mem"]], "bool",["int"])', '        cv["mem"] = 0', '    if cv["bmp"] != 0', '        ffi_call(g, "DeleteObject",[cv["bmp"]], "bool",["int"])', '        cv["bmp"] = 0', '    cv["freed"] = true', '    return true', '', '// 释放一张离屏小画布（sub 出来的），主画布请用 close', 'def release(cv)', '    _free_gdi(cv)', '    return true', '', 'def close(cv)', '    if cv.get("closed") == true', '        return true', '    var u = LIBS["u"]', '    _free_gdi(cv)', '    ffi_call(u, "ReleaseDC",[cv["hwnd"], cv["dc"]], "int",["int", "int"])', '    ffi_call(u, "DestroyWindow",[cv["hwnd"]], "bool",["int"])', '    cv["closed"] = true', '    // 还回定时器精度，别一直占着系统的 1ms tick', '    if TIMER_HI', '        try', '            var wm = ffi_open(WM64)', '            if wm != 0', '                ffi_call(wm, "timeEndPeriod",[1], "int",["int"])', '        catch err', '            TIMER_HI = true', '        TIMER_HI = false', '    var main = ST["cv"]', '    if main != none and main["hwnd"] == cv["hwnd"]', '        ST["cv"] = none', '    return true', '', '// ---------- 离屏小画布（给 HUD / 小地图这类「只变一点点」的图层用） ----------', '// 先在自己的位图上画好，之后每帧只用一次 BitBlt 贴上去，', '// 省掉每帧重画几十个矩形、几段文字的开销。', 'def sub(w, h)', '    var g = LIBS["g"]', '    var main = ST["cv"]', '    var scl = 1.0', '    var sv = main.get("sc")', '    if sv != none', '        scl = sv', '    var sw = int(w * scl + 0.5)', '    var sh = int(h * scl + 0.5)', '    var mem = ffi_call(g, "CreateCompatibleDC",[main["dc"]], "int",["int"])', '    var bmp = ffi_call(g, "CreateCompatibleBitmap",[main["dc"], sw, sh], "int",["int", "int", "int"])', '    ffi_call(g, "SelectObject",[mem, bmp], "int",["int", "int"])', '    ffi_call(g, "SetBkMode",[mem, TRANSPARENT], "int",["int", "int"])', '    var sc = { "hwnd": main["hwnd"], "dc": main["dc"], "mem": mem, "bmp": bmp, "w": w, "h": h, "sw": sw, "sh": sh, "sc": scl, "rc": ffi_alloc(16), "pts": ffi_alloc(512), "wbuf": ffi_alloc(1024), "fonts": { }, "pens": { }, "brushes": { }, "frame": 0, "ms": 0.0, "quit": false, "cb": 0, "cf": 0, "cc":-1, "cp": 0 }', '    return sc', '', '// 把离屏画布贴到主画布（或另一个离屏画布）的 (x, y)', 'def blit(dst, src, x, y)', '    _blt(dst["mem"], _px(dst, x), _px(dst, y), src["sw"], src["sh"], src["mem"], 0, 0)', '    return true', '', '// 只贴源画布的一块：精灵表按格切帧、九宫格贴图都用这个', 'def blit_part(dst, src, x, y, w, h, sx, sy)', '    _blt(dst["mem"], _px(dst, x), _px(dst, y), _px(dst, w), _px(dst, h), src["mem"], _px(src, sx), _px(src, sy))', '    return true', '', '// 抠色贴图：源画布中等于 key 的像素不落笔。', '// 离屏小图默认黑底，用它贴圆形/异形精灵就不会糊出一块方块。', 'def blit_key(dst, src, x, y, key)', '    var z = LIBS["z"]', '    var zb = _zab()', '    ffi_write_i64(zb, dst["mem"], 0)', '    ffi_write_i64(zb, _px(dst, x), 8)', '    ffi_write_i64(zb, _px(dst, y), 16)', '    ffi_write_i64(zb, src["sw"], 24)', '    ffi_write_i64(zb, src["sh"], 32)', '    ffi_write_i64(zb, src["mem"], 40)', '    ffi_write_i64(zb, 0, 48)', '    ffi_write_i64(zb, 0, 56)', '    ffi_write_i64(zb, src["sw"], 64)', '    ffi_write_i64(zb, src["sh"], 72)', '    ffi_write_i64(zb, key, 80)', '    ffi_call(z, "zx_tblt2",[zb], "int",["ptr"])', '    return true', '', '// 缓存命中率统计：返回 { 缓存名: { hit, miss, rate(0..1) } }，调优离屏/文本缓存用', 'def cache_stats()', '    var out = { }', '    var keys = STAT.keys()', '    var i = 0', '    while i < len(keys)', '        var h = STAT[keys[i]][0]', '        var m = STAT[keys[i]][1]', '        var tot = h + m', '        var rate = 0.0', '        if tot > 0', '            rate = h / tot', '        out[keys[i]] = { "hit": h, "miss": m, "rate": rate }', '        i = i + 1', '    return out', '', 'def cache_stats_reset()', '    STAT["tbuf"] = [0, 0]', '    STAT["meas"] = [0, 0]', '    STAT["grad"] = [0, 0]', '    return true', '', 'export sub', 'export blit', 'export blit_part', 'export blit_key', '', 'export libs', 'export set_scale', 'export rgb', 'export col', 'export init', 'export clear', 'export rect', 'export circle', 'export vgrad', 'export line', 'export linew', 'export mouse', 'export down', 'export click', 'export poly', 'export polyf', 'export text', 'export text_c', 'export measure', 'export present', 'export quit', 'export key', 'export pressed', 'export size_w', 'export size_h', 'export ms', 'export frame', 'export close', 'export release', 'export cache_stats', 'export cache_stats_reset'])
K32 = 'C:/Windows/System32/kernel32.dll'  # L22
U32 = 'C:/Windows/System32/user32.dll'  # L23
G32 = 'C:/Windows/System32/gdi32.dll'  # L24
M32 = 'C:/Windows/System32/msimg32.dll'  # L25
WS_POPUP = 2147483648  # L27
WS_VISIBLE = 268435456  # L28
WS_CAPTION = 12582912  # L29
WS_SYSMENU = 524288  # L30
WS_MINIMIZEBOX = 131072  # L31
SW_SHOW = 5  # L32
SRCCOPY = 13369376  # L33
TRANSPARENT = 1  # L34
LIBROOT = 'C:/Users/41482/Desktop/Impor_Master_Files/Igame'  # L42
ZDL = (LIBROOT + '/zxwin64.dll')  # L43
ZAB = 0  # L45
def _zab():  # L47
    global ZAB
    if (ZAB == 0):  # L48
        ZAB = ffi_alloc(128)  # L49
    return ZAB  # L50
LIBS = {'k': 0, 'u': 0, 'g': 0, 'm': 0, 'z': 0}  # L51
ST = {'cv': None}  # L52
WM64 = 'C:/Windows/System32/winmm.dll'  # L54
TIMER_HI = False  # L55
def _timer_1ms():  # L57
    global TIMER_HI
    if TIMER_HI:  # L58
        return True  # L59
    try:  # L60
        wm = ffi_open(WM64)  # L61
        if (wm != 0):  # L62
            ffi_call(wm, 'timeBeginPeriod', [1], 'int', ['int'])  # L63
            TIMER_HI = True  # L64
    except Exception as err:
        TIMER_HI = False  # L66
    return TIMER_HI  # L67
FORCE_SC = 1.0  # L69
def set_scale(s):  # L71
    global FORCE_SC
    FORCE_SC = s  # L72
    return FORCE_SC  # L73
TBUF = {}  # L79
MEAS = {}  # L80
GRAD = {}  # L81
SZBUF = 0  # L82
TBUF_MAX = 60  # L85
MEAS_MAX = 300  # L86
GRAD_MAX = 4  # L87
RING = []  # L89
RING_I = 0  # L90
RING_N = 30  # L91
RING_SZ = 512  # L92
STAT = {'tbuf': [0, 0], 'meas': [0, 0], 'grad': [0, 0]}  # L94
def _ensure_buf():  # L96
    global SZBUF
    if (SZBUF == 0):  # L97
        SZBUF = ffi_alloc(8)  # L98
    return True  # L99
def _ring_pick(need):  # L101
    global RING_I
    if (len(RING) == 0):  # L102
        k = 0  # L103
        while (k < RING_N):  # L104
            tick_frame()
            RING.append(ffi_alloc(RING_SZ))  # L105
            k = (k + 1)  # L106
    n = len(RING)  # L107
    b = RING[RING_I]  # L108
    RING_I = ((RING_I + 1) % n)  # L109
    if (need > RING_SZ):  # L110
        b = ffi_alloc(need)  # L111
    return b  # L112
def _tbuf(s):  # L116
    got = TBUF.get(s)  # L117
    if (got != None):  # L118
        STAT['tbuf'][0] = (STAT['tbuf'][0] + 1)  # L119
        return got  # L120
    STAT['tbuf'][1] = (STAT['tbuf'][1] + 1)  # L121
    n = len(s)  # L122
    need = ((n + 4) * 2)  # L123
    keep = False  # L124
    b = 0  # L125
    if (len(TBUF) < TBUF_MAX):  # L126
        b = ffi_alloc(need)  # L127
        keep = True  # L128
    else:
        b = _ring_pick(need)  # L130
    i = 0  # L131
    while (i < n):  # L132
        tick_frame()
        c = ord(s[i])  # L133
        if (c > 65535):  # L134
            c = 63  # L135
        ffi_write_i64(b, c, (i * 2))  # L136
        i = (i + 1)  # L137
    if keep:  # L138
        TBUF[s] = [b, n]  # L139
    return [b, n]  # L140
def libs():  # L142
    if (LIBS['k'] == 0):  # L143
        LIBS['k'] = ffi_open(K32)  # L144
        LIBS['u'] = ffi_open(U32)  # L145
        LIBS['g'] = ffi_open(G32)  # L146
        LIBS['m'] = ffi_open(M32)  # L147
        LIBS['z'] = ffi_open(ZDL)  # L148
    return LIBS  # L149
def rgb(r, g, b):  # L151
    rr = int(r)  # L152
    gg = int(g)  # L153
    bb = int(b)  # L154
    if (rr < 0):  # L155
        rr = 0  # L156
    if (rr > 255):  # L157
        rr = 255  # L158
    if (gg < 0):  # L159
        gg = 0  # L160
    if (gg > 255):  # L161
        gg = 255  # L162
    if (bb < 0):  # L163
        bb = 0  # L164
    if (bb > 255):  # L165
        bb = 255  # L166
    return ((rr + (gg * 256)) + (bb * 65536))  # L168
def col(v):  # L171
    return int(v)  # L172
def _fit_window(u, hwnd, pw, ph):  # L179
    pad = ffi_call(u, 'GetSystemMetrics', [92], 'int', ['int'])  # L180
    fr = (ffi_call(u, 'GetSystemMetrics', [32], 'int', ['int']) + (2 * pad))  # L181
    fh = ((ffi_call(u, 'GetSystemMetrics', [4], 'int', ['int']) + ffi_call(u, 'GetSystemMetrics', [33], 'int', ['int'])) + (2 * pad))  # L182
    if (fr < 2):  # L183
        fr = 2  # L184
    if (fh < 30):  # L185
        fh = 30  # L186
    _impor_kw_pass = 0  # L188
    while (_impor_kw_pass < 3):  # L189
        tick_frame()
        ffi_call(u, 'SetWindowPos', [hwnd, 0, 0, 0, (pw + fr), (ph + fh), 22], 'bool', ['int', 'int', 'int', 'int', 'int', 'int', 'int'])  # L190
        cr = ffi_alloc(16)  # L191
        ffi_call(u, 'GetClientRect', [hwnd, cr], 'bool', ['int', 'ptr'])  # L192
        v = ffi_read_i64(cr, 8)  # L193
        cw = (v - (int(((v * 1.0) / 4294967296.0)) * 4294967296))  # L194
        ch = int(((v * 1.0) / 4294967296.0))  # L195
        dw = (pw - cw)  # L196
        dh = (ph - ch)  # L197
        if ((dw > 64) or (dw < (0 - 64))):  # L198
            dw = 0  # L199
        if ((dh > 64) or (dh < (0 - 64))):  # L200
            dh = 0  # L201
        fr = (fr + dw)  # L202
        fh = (fh + dh)  # L203
        _impor_kw_pass = (_impor_kw_pass + 1)  # L204
    return True  # L205
def init(w, h, title):  # L207
    global sc
    libs()  # L208
    k = LIBS['k']  # L209
    u = LIBS['u']  # L210
    g = LIBS['g']  # L211
    _timer_1ms()  # L215
    ffi_call(u, 'SetProcessDPIAware', [], 'bool', [])  # L217
    hinst = ffi_call(k, 'GetModuleHandleA', [0], 'int', ['int'])  # L218
    z = LIBS['z']  # L222
    hwnd = ffi_call(z, 'zx_open', [w, h, ffi_alloc_str(title)], 'int', ['int', 'int', 'ptr'])  # L223
    if (hwnd == 0):  # L224
        ST['cv'] = None  # L225
        return None  # L226
    ffi_call(u, 'SetForegroundWindow', [hwnd], 'bool', ['int'])  # L227
    sc = FORCE_SC  # L231
    dpi = 0  # L232
    if (sc == 1.0):  # L233
        try:  # L234
            dpi = ffi_call(u, 'GetDpiForWindow', [hwnd], 'int', ['int'])  # L235
        except Exception as err:
            dpi = 96  # L237
        if (dpi > 96):  # L238
            sc = ((dpi * 1.0) / 96.0)  # L239
    scr_w = ffi_call(u, 'GetSystemMetrics', [0], 'int', ['int'])  # L242
    scr_h = ffi_call(u, 'GetSystemMetrics', [1], 'int', ['int'])  # L243
    if (scr_w > 0):  # L244
        mx = (((scr_w - 24) * 1.0) / w)  # L245
        if (sc > mx):  # L246
            sc = mx  # L247
    if (scr_h > 0):  # L248
        my = (((scr_h - 96) * 1.0) / h)  # L249
        if (sc > my):  # L250
            sc = my  # L251
    if (sc < 1.0):  # L252
        sc = 1.0  # L253
    pw = int(((w * sc) + 0.5))  # L254
    ph = int(((h * sc) + 0.5))  # L255
    if (sc != 1.0):  # L256
        _fit_window(u, hwnd, pw, ph)  # L257
    dc = ffi_call(u, 'GetDC', [hwnd], 'int', ['int'])  # L258
    mem = ffi_call(g, 'CreateCompatibleDC', [dc], 'int', ['int'])  # L259
    bmp = ffi_call(g, 'CreateCompatibleBitmap', [dc, pw, ph], 'int', ['int', 'int', 'int'])  # L260
    ffi_call(g, 'SelectObject', [mem, bmp], 'int', ['int', 'int'])  # L261
    ffi_call(g, 'SetBkMode', [mem, TRANSPARENT], 'int', ['int', 'int'])  # L262
    msg = ffi_alloc(64)  # L263
    fonts = {}  # L264
    pens = {}  # L265
    brushes = {}  # L266
    cv = {'hwnd': hwnd, 'dc': dc, 'mem': mem, 'bmp': bmp, 'w': w, 'h': h, 'sw': pw, 'sh': ph, 'sc': sc, 'msg': msg, 'fonts': fonts, 'pens': pens, 'brushes': brushes, 'pts': ffi_alloc(512), 'wbuf': ffi_alloc(1024), 'rc': ffi_alloc(16), 'frame': 0, 'quit': False, 'ms': 0.0, 'cb': 0, 'cf': 0, 'cc': (- 1), 'cp': 0}  # L267
    cv['fit'] = 0  # L270
    if (sc != 1.0):  # L271
        cv['fit'] = 1  # L272
    ST['cv'] = cv  # L273
    return cv  # L274
def clear(cv, color):  # L276
    u = LIBS['u']  # L277
    rc = cv['rc']  # L278
    ffi_write_i64(rc, 0, 0)  # L279
    ffi_write_i64(rc, (cv['sw'] + (cv['sh'] * 4294967296)), 8)  # L280
    ffi_call(u, 'FillRect', [cv['mem'], rc, _brush(color)], 'bool', ['int', 'ptr', 'int'])  # L281
    return True  # L282
LASTB = {'c': (- 1), 'h': 0}  # L285
LASTF = {'s': (- 1), 'b': (- 1), 'h': 0}  # L287
PATCOPY = 15728673  # L288
NULLPEN = 0  # L289
def _brush(color):  # L291
    if (LASTB['c'] == color):  # L292
        return LASTB['h']  # L293
    cache = ST['cv']['brushes']  # L294
    b = cache.get(color)  # L295
    if (b == None):  # L296
        b = ffi_call(LIBS['g'], 'CreateSolidBrush', [col(color)], 'int', ['int'])  # L297
        cache[color] = b  # L298
    LASTB['c'] = color  # L299
    LASTB['h'] = b  # L300
    return b  # L301
def _pen(color):  # L303
    cache = ST['cv']['pens']  # L304
    p = cache.get(color)  # L305
    if (p == None):  # L306
        p = ffi_call(LIBS['g'], 'CreatePen', [0, 1, col(color)], 'int', ['int', 'int', 'int'])  # L307
        cache[color] = p  # L308
    return p  # L309
def _penw(color, w):  # L312
    key = (0 - ((color * 4096) + int(w)))  # L313
    cache = ST['cv']['pens']  # L314
    p = cache.get(key)  # L315
    if (p == None):  # L316
        p = ffi_call(LIBS['g'], 'CreatePen', [0, int(w), col(color)], 'int', ['int', 'int', 'int'])  # L317
        cache[key] = p  # L318
    return p  # L319
def _px(cv, v):  # L322
    s = cv.get('sc')  # L323
    if (s == None):  # L324
        return int(v)  # L325
    return int(((v * s) + 0.5))  # L326
STK = {}  # L330
FPSON = (- 1)  # L332
FPSN = 0  # L333
FPST = 0.0  # L334
FPSL = 0.0  # L335
DCB = 0  # L337
NPEN = 0  # L338
def _stock(idx):  # L340
    h = STK.get(idx)  # L341
    if (h == None):  # L342
        h = ffi_call(LIBS['g'], 'GetStockObject', [idx], 'int', ['int'])  # L343
        STK[idx] = h  # L344
    return h  # L345
def rect(cv, x, y, w, h, color):  # L347
    global DCB
    g = LIBS['g']  # L348
    mem = cv['mem']  # L349
    if (DCB == 0):  # L353
        DCB = _stock(18)  # L354
    if (cv.get('cb') != DCB):  # L355
        ffi_call(g, 'SelectObject', [mem, DCB], 'int', ['int', 'int'])  # L356
        cv['cb'] = DCB  # L357
        cv['bc'] = (- 1)  # L358
    if (cv.get('bc') != color):  # L359
        ffi_call(g, 'SetDCBrushColor', [mem, color], 'int', ['int', 'int'])  # L360
        cv['bc'] = color  # L361
    s = cv.get('sc')  # L362
    if (s == None):  # L363
        s = 1.0  # L364
    x0 = int(((x * s) + 0.5))  # L365
    y0 = int(((y * s) + 0.5))  # L366
    x1 = int((((x + w) * s) + 0.5))  # L367
    y1 = int((((y + h) * s) + 0.5))  # L368
    ffi_call(g, 'PatBlt', [mem, x0, y0, (x1 - x0), (y1 - y0), PATCOPY], 'bool', ['int', 'int', 'int', 'int', 'int', 'int'])  # L369
    return True  # L370
def circle(cv, cx, cy, r, color):  # L373
    global DCB, NPEN
    g = LIBS['g']  # L374
    mem = cv['mem']  # L375
    if (DCB == 0):  # L378
        DCB = _stock(18)  # L379
        NPEN = _stock(8)  # L380
    if (cv.get('cb') != DCB):  # L381
        ffi_call(g, 'SelectObject', [mem, DCB], 'int', ['int', 'int'])  # L382
        cv['cb'] = DCB  # L383
        cv['bc'] = (- 1)  # L384
    if (cv.get('cp') != NPEN):  # L385
        ffi_call(g, 'SelectObject', [mem, NPEN], 'int', ['int', 'int'])  # L386
        cv['cp'] = NPEN  # L387
    if (cv.get('bc') != color):  # L388
        ffi_call(g, 'SetDCBrushColor', [mem, color], 'int', ['int', 'int'])  # L389
        cv['bc'] = color  # L390
    s = cv.get('sc')  # L391
    if (s == None):  # L392
        s = 1.0  # L393
    l = int((((cx - r) * s) + 0.5))  # L394
    t = int((((cy - r) * s) + 0.5))  # L395
    ri = int((((cx + r) * s) + 0.5))  # L396
    b = int((((cy + r) * s) + 0.5))  # L397
    ffi_call(g, 'Ellipse', [mem, l, t, ri, b], 'bool', ['int', 'int', 'int', 'int', 'int'])  # L398
    return True  # L399
def vgrad(cv, y0, y1, c0, c1, steps):  # L403
    global GRAD
    key = ((((((((((((to_str(int(y0)) + '|') + to_str(int(y1))) + '|') + to_str(c0)) + '|') + to_str(c1)) + '|') + to_str(int(steps))) + '|') + to_str(cv['w'])) + '|') + to_str(cv['sw']))  # L404
    bm = GRAD.get(key)  # L405
    if (bm != None):  # L406
        STAT['grad'][0] = (STAT['grad'][0] + 1)  # L407
        blit(cv, bm, 0, int(y0))  # L408
        return True  # L409
    STAT['grad'][1] = (STAT['grad'][1] + 1)  # L410
    hh0 = (int(y1) - int(y0))  # L411
    if (hh0 < 1):  # L412
        return False  # L413
    sc = sub(cv['w'], hh0)  # L414
    r0 = (c0 % 256)  # L415
    g0 = (((c0 % 65536) - r0) / 256)  # L416
    b0 = (c0 / 65536)  # L417
    r1 = (c1 % 256)  # L418
    g1 = (((c1 % 65536) - r1) / 256)  # L419
    b1 = (c1 / 65536)  # L420
    n = int(steps)  # L421
    if (n < 2):  # L422
        n = 2  # L423
    i = 0  # L424
    while (i < n):  # L425
        tick_frame()
        t = ((i * 1.0) / n)  # L426
        yy = int((hh0 * t))  # L427
        hh = (int((hh0 / n)) + 1)  # L428
        c = rgb(int((r0 + ((r1 - r0) * t))), int((g0 + ((g1 - g0) * t))), int((b0 + ((b1 - b0) * t))))  # L429
        rect(sc, 0, yy, cv['w'], hh, c)  # L430
        i = (i + 1)  # L431
    if (len(GRAD) >= GRAD_MAX):  # L432
        GRAD = {}  # L433
    GRAD[key] = sc  # L434
    blit(cv, sc, 0, int(y0))  # L435
    return True  # L436
def line(cv, x0, y0, x1, y1, color):  # L439
    g = LIBS['g']  # L440
    p = _pen(color)  # L441
    if (cv['cp'] != p):  # L442
        ffi_call(g, 'SelectObject', [cv['mem'], p], 'int', ['int', 'int'])  # L443
        cv['cp'] = p  # L444
    ffi_call(g, 'MoveToEx', [cv['mem'], _px(cv, x0), _px(cv, y0), 0], 'bool', ['int', 'int', 'int', 'int'])  # L445
    ffi_call(g, 'LineTo', [cv['mem'], _px(cv, x1), _px(cv, y1)], 'bool', ['int', 'int', 'int'])  # L446
    return True  # L447
def poly(cv, pts, color):  # L450
    n = int((len(pts) / 2))  # L451
    if (n < 3):  # L452
        return False  # L453
    buf = cv['pts']  # L454
    i = 0  # L455
    while (i < n):  # L456
        tick_frame()
        px = _px(cv, pts[(i * 2)])  # L457
        py = _px(cv, pts[((i * 2) + 1)])  # L458
        ffi_write_i64(buf, (px + (py * 4294967296)), (i * 8))  # L459
        i = (i + 1)  # L460
    g = LIBS['g']  # L461
    pb = _brush(color)  # L462
    pp = _pen(color)  # L463
    if (cv['cb'] != pb):  # L464
        ffi_call(g, 'SelectObject', [cv['mem'], pb], 'int', ['int', 'int'])  # L465
        cv['cb'] = pb  # L466
    if (cv['cp'] != pp):  # L467
        ffi_call(g, 'SelectObject', [cv['mem'], pp], 'int', ['int', 'int'])  # L468
        cv['cp'] = pp  # L469
    ffi_call(g, 'Polygon', [cv['mem'], buf, n], 'bool', ['int', 'ptr', 'int'])  # L470
    return True  # L471
def polyf(cv, pts, color):  # L474
    global NULLPEN
    n = int((len(pts) / 2))  # L475
    if (n < 3):  # L476
        return False  # L477
    buf = cv['pts']  # L478
    i = 0  # L479
    while (i < n):  # L480
        tick_frame()
        px = _px(cv, pts[(i * 2)])  # L481
        py = _px(cv, pts[((i * 2) + 1)])  # L482
        ffi_write_i64(buf, (px + (py * 4294967296)), (i * 8))  # L483
        i = (i + 1)  # L484
    g = LIBS['g']  # L485
    pb = _brush(color)  # L486
    pn = NULLPEN  # L487
    if (pn == 0):  # L488
        pn = ffi_call(g, 'GetStockObject', [8], 'int', ['int'])  # L489
        NULLPEN = pn  # L490
    if (cv['cb'] != pb):  # L491
        ffi_call(g, 'SelectObject', [cv['mem'], pb], 'int', ['int', 'int'])  # L492
        cv['cb'] = pb  # L493
    if (cv['cp'] != pn):  # L494
        ffi_call(g, 'SelectObject', [cv['mem'], pn], 'int', ['int', 'int'])  # L495
        cv['cp'] = pn  # L496
    ffi_call(g, 'Polygon', [cv['mem'], buf, n], 'bool', ['int', 'ptr', 'int'])  # L497
    return True  # L498
def _font(size, bold):  # L500
    if (LASTF['s'] == size):  # L502
        if (LASTF['b'] == bold):  # L503
            return LASTF['h']  # L504
    key = ((to_str(size) + '_') + to_str(bold))  # L505
    cache = ST['cv']['fonts']  # L506
    f = cache.get(key)  # L507
    if (f != None):  # L508
        LASTF['s'] = size  # L509
        LASTF['b'] = bold  # L510
        LASTF['h'] = f  # L511
        return f  # L512
    weight = 400  # L513
    if (bold == 1):  # L514
        weight = 700  # L515
    face = ffi_alloc_str('Microsoft YaHei')  # L518
    zf = LIBS['z']  # L520
    zb = _zab()  # L521
    ffi_write_i64(zb, (0 - size), 0)  # L522
    ffi_write_i64(zb, 0, 8)  # L523
    ffi_write_i64(zb, 0, 16)  # L524
    ffi_write_i64(zb, 0, 24)  # L525
    ffi_write_i64(zb, weight, 32)  # L526
    ffi_write_i64(zb, 0, 40)  # L527
    ffi_write_i64(zb, 0, 48)  # L528
    ffi_write_i64(zb, 0, 56)  # L529
    ffi_write_i64(zb, 1, 64)  # L530
    ffi_write_i64(zb, 0, 72)  # L531
    ffi_write_i64(zb, 0, 80)  # L532
    ffi_write_i64(zb, 0, 88)  # L533
    ffi_write_i64(zb, 0, 96)  # L534
    fh = ffi_call(zf, 'zx_font3', [zb, face], 'int', ['ptr', 'ptr'])  # L535
    cache[key] = fh  # L536
    LASTF['s'] = size  # L537
    LASTF['b'] = bold  # L538
    LASTF['h'] = fh  # L539
    return fh  # L540
def measure(cv, s, size, bold):  # L543
    global MEAS
    scl = 1.0  # L544
    sv = cv.get('sc')  # L545
    if (sv != None):  # L546
        scl = sv  # L547
    mk = ((((((s + '|') + to_str(size)) + '|') + to_str(bold)) + '|') + to_str(int((scl * 100))))  # L548
    hit = MEAS.get(mk)  # L549
    if (hit != None):  # L550
        STAT['meas'][0] = (STAT['meas'][0] + 1)  # L551
        return hit  # L552
    STAT['meas'][1] = (STAT['meas'][1] + 1)  # L553
    _ensure_buf()  # L554
    g = LIBS['g']  # L555
    tb = _tbuf(s)  # L556
    fh = _font(_px(cv, size), bold)  # L557
    if (cv['cf'] != fh):  # L558
        ffi_call(g, 'SelectObject', [cv['mem'], fh], 'int', ['int', 'int'])  # L559
        cv['cf'] = fh  # L560
    ffi_call(g, 'GetTextExtentPoint32W', [cv['mem'], tb[0], tb[1], SZBUF], 'bool', ['int', 'ptr', 'int', 'ptr'])  # L561
    raw = ffi_read_i64(SZBUF, 0)  # L562
    cx = (raw % 4294967296)  # L563
    if (cx > 2147483647):  # L564
        cx = (cx - 4294967296)  # L565
    lw = int(((cx / scl) + 0.5))  # L566
    if (len(MEAS) > MEAS_MAX):  # L567
        MEAS = {}  # L568
    MEAS[mk] = lw  # L569
    return lw  # L570
def text_c(cv, cx, y, s, size, bold, color):  # L573
    w = measure(cv, s, size, bold)  # L574
    return text(cv, int((cx - (w / 2.0))), y, s, size, bold, color)  # L575
def text(cv, x, y, s, size, bold, color):  # L578
    g = LIBS['g']  # L579
    mem = cv['mem']  # L580
    tb = _tbuf(s)  # L581
    fh = _font(_px(cv, size), bold)  # L582
    if (cv['cf'] != fh):  # L583
        ffi_call(g, 'SelectObject', [mem, fh], 'int', ['int', 'int'])  # L584
        cv['cf'] = fh  # L585
    if (cv['cc'] != color):  # L586
        ffi_call(g, 'SetTextColor', [mem, col(color)], 'int', ['int', 'int'])  # L587
        cv['cc'] = color  # L588
    ffi_call(g, 'TextOutW', [mem, _px(cv, x), _px(cv, y), tb[0], tb[1]], 'bool', ['int', 'int', 'int', 'ptr', 'int'])  # L589
    return True  # L590
def _blt(dstmem, x, y, w, h, srcmem, sx, sy):  # L592
    z = LIBS['z']  # L593
    zb = _zab()  # L594
    ffi_write_i64(zb, dstmem, 0)  # L595
    ffi_write_i64(zb, x, 8)  # L596
    ffi_write_i64(zb, y, 16)  # L597
    ffi_write_i64(zb, w, 24)  # L598
    ffi_write_i64(zb, h, 32)  # L599
    ffi_write_i64(zb, srcmem, 40)  # L600
    ffi_write_i64(zb, sx, 48)  # L601
    ffi_write_i64(zb, sy, 56)  # L602
    ffi_write_i64(zb, SRCCOPY, 64)  # L603
    return ffi_call(z, 'zx_blt2', [zb], 'int', ['ptr'])  # L604
def present(cv):  # L606
    global FPSL, FPSN, FPSON, FPST
    if (cv['fit'] == 1):  # L609
        f = cv['frame']  # L610
        if ((((((((f == 2) or (f == 4)) or (f == 8)) or (f == 16)) or (f == 32)) or (f == 64)) or (f == 128)) or (f == 256)):  # L611
            _fit_window(LIBS['u'], cv['hwnd'], cv['sw'], cv['sh'])  # L612
    tnow = clock()  # L613
    _blt(cv['dc'], 0, 0, cv['sw'], cv['sh'], cv['mem'], 0, 0)  # L614
    cv['frame'] = (cv['frame'] + 1)  # L615
    dt = ((clock() - tnow) * 1000.0)  # L616
    cv['ms'] = dt  # L617
    if (FPSON < 0):  # L620
        if fileexists('.impor/perf_on'):  # L621
            FPSON = 1  # L622
        else:
            FPSON = 0  # L624
    if (FPSON == 1):  # L625
        if (FPSL > 0):  # L626
            FPST = (FPST + ((tnow - FPSL) * 1000.0))  # L627
            FPSN = (FPSN + 1)  # L628
            if (FPSN >= 60):  # L629
                print('FPS', int(((1000.0 * FPSN) / FPST)), '· 帧', (int(((FPST / FPSN) * 100)) / 100.0), 'ms')  # L630
                FPSN = 0  # L631
                FPST = 0.0  # L632
        FPSL = tnow  # L633
    return dt  # L634
def quit(cv):  # L637
    if cv['quit']:  # L638
        return True  # L639
    u = LIBS['u']  # L640
    if (ffi_call(u, 'IsWindow', [cv['hwnd']], 'bool', ['int']) == False):  # L641
        cv['quit'] = True  # L642
        return True  # L643
    msg = cv['msg']  # L644
    i = 0  # L645
    while (i < 8):  # L646
        tick_frame()
        got = ffi_call(u, 'PeekMessageA', [msg, 0, 0, 0, 1], 'bool', ['ptr', 'int', 'int', 'int', 'int'])  # L647
        if (got == False):  # L648
            return False  # L649
        hw = ffi_read_i64(msg, 0)  # L650
        mm = (ffi_read_i64(msg, 8) % 65536)  # L652
        if (mm < 0):  # L653
            mm = (mm + 65536)  # L654
        if (mm == 513):  # L655
            KEYS['hit'] = (KEYS['hit'] + 1)  # L656
        ffi_call(u, 'TranslateMessage', [msg], 'bool', ['ptr'])  # L657
        if (hw != 0):  # L658
            ffi_call(u, 'DispatchMessageA', [msg], 'int', ['ptr'])  # L659
        i = (i + 1)  # L660
    return False  # L661
KB = {'buf': 0, 'ready': False, 'ok': True, 't': (- 1.0)}  # L665
def _kb_refresh():  # L667
    if (LIBS['u'] == 0):  # L668
        libs()  # L669
    if (KB['ready'] == False):  # L670
        KB['buf'] = ffi_alloc(264)  # L672
        KB['ready'] = True  # L673
    if (KB['ok'] == False):  # L674
        return False  # L675
    try:  # L676
        ffi_call(LIBS['u'], 'GetKeyboardState', [KB['buf']], 'bool', ['ptr'])  # L677
    except Exception as err:
        KB['ok'] = False  # L679
    return KB['ok']  # L680
def _key_async(vk):  # L682
    v = ffi_call(LIBS['u'], 'GetAsyncKeyState', [vk], 'int', ['int'])  # L683
    if (v < 0):  # L684
        return True  # L685
    return False  # L686
def key(vk):  # L688
    if (LIBS['u'] == 0):  # L689
        libs()  # L690
    now = clock()  # L692
    if ((now - KB['t']) > 0.008):  # L693
        KB['t'] = now  # L694
        if (_kb_refresh() == False):  # L695
            return _key_async(vk)  # L696
    if ((vk < 0) or (vk > 255)):  # L697
        return _key_async(vk)  # L698
    q = ffi_read_i64(KB['buf'], vk)  # L702
    b = (q % 256)  # L703
    if (b < 0):  # L704
        b = (b + 256)  # L705
    if (b > 127):  # L706
        return True  # L707
    return False  # L708
KEYS = {'state': {}, 'hit': 0}  # L711
ARMED = 1  # L712
def pressed(vk):  # L714
    on = key(vk)  # L715
    st = KEYS['state']  # L716
    was = st.get(vk)  # L717
    st[vk] = on  # L718
    if (on and (was != True)):  # L719
        return True  # L720
    return False  # L721
def linew(cv, x0, y0, x1, y1, color, w):  # L724
    g = LIBS['g']  # L725
    p = _penw(color, _px(cv, w))  # L726
    if (cv['cp'] != p):  # L727
        ffi_call(g, 'SelectObject', [cv['mem'], p], 'int', ['int', 'int'])  # L728
        cv['cp'] = p  # L729
    ffi_call(g, 'MoveToEx', [cv['mem'], _px(cv, x0), _px(cv, y0), 0], 'bool', ['int', 'int', 'int', 'int'])  # L730
    ffi_call(g, 'LineTo', [cv['mem'], _px(cv, x1), _px(cv, y1)], 'bool', ['int', 'int', 'int'])  # L731
    return True  # L732
def mouse(cv):  # L735
    z = LIBS['z']  # L738
    if (z == 0):  # L739
        libs()  # L740
    px = ffi_call(z, 'zx_mouse', [cv['hwnd'], 0], 'int', ['int', 'int'])  # L741
    py = ffi_call(z, 'zx_mouse', [cv['hwnd'], 1], 'int', ['int', 'int'])  # L742
    scl = 1.0  # L744
    sv = cv.get('sc')  # L745
    if (sv != None):  # L746
        scl = sv  # L747
    cx = px  # L748
    cy = py  # L749
    if (scl != 1.0):  # L750
        cx = int(((px / scl) + 0.5))  # L751
        cy = int(((py / scl) + 0.5))  # L752
    on = False  # L753
    if (cx >= 0):  # L754
        if (cy >= 0):  # L755
            if (cx < cv['w']):  # L756
                if (cy < cv['h']):  # L757
                    on = True  # L758
    return {'x': cx, 'y': cy, 'on': on}  # L759
def down(cv):  # L761
    return key(1)  # L762
def click(cv):  # L764
    global ARMED
    z = LIBS['z']  # L769
    if (z == 0):  # L770
        libs()  # L771
    down = ffi_call(z, 'zx_mouse', [cv['hwnd'], 2], 'int', ['int', 'int'])  # L772
    if (down != 0):  # L773
        if (ARMED == 1):  # L774
            ARMED = 0  # L775
            return True  # L776
        return False  # L777
    if (ARMED == 0):  # L778
        ARMED = 1  # L779
    return False  # L780
def size_w(cv):  # L782
    return cv['w']  # L783
def sc(cv):  # L785
    v = cv.get('sc')  # L786
    if (v == None):  # L787
        return 1.0  # L788
    return v  # L789
def size_h(cv):  # L791
    return cv['h']  # L792
def ms(cv):  # L794
    return cv['ms']  # L795
def frame(cv):  # L797
    return cv['frame']  # L798
def _del_map(g, d):  # L802
    ks = list(d.keys())  # L803
    i = 0  # L804
    while (i < len(ks)):  # L805
        tick_frame()
        h = d.get(ks[i])  # L806
        if ((h != None) and (h != 0)):  # L807
            ffi_call(g, 'DeleteObject', [int(h)], 'bool', ['int'])  # L808
        d[ks[i]] = 0  # L809
        i = (i + 1)  # L810
    return True  # L811
def _free_gdi(cv):  # L813
    if (cv.get('freed') == True):  # L814
        return True  # L815
    g = LIBS['g']  # L816
    _del_map(g, cv['fonts'])  # L817
    _del_map(g, cv['pens'])  # L818
    _del_map(g, cv['brushes'])  # L819
    if (cv['mem'] != 0):  # L821
        ffi_call(g, 'DeleteDC', [cv['mem']], 'bool', ['int'])  # L822
        cv['mem'] = 0  # L823
    if (cv['bmp'] != 0):  # L824
        ffi_call(g, 'DeleteObject', [cv['bmp']], 'bool', ['int'])  # L825
        cv['bmp'] = 0  # L826
    cv['freed'] = True  # L827
    return True  # L828
def release(cv):  # L831
    _free_gdi(cv)  # L832
    return True  # L833
def close(cv):  # L835
    global TIMER_HI
    if (cv.get('closed') == True):  # L836
        return True  # L837
    u = LIBS['u']  # L838
    _free_gdi(cv)  # L839
    ffi_call(u, 'ReleaseDC', [cv['hwnd'], cv['dc']], 'int', ['int', 'int'])  # L840
    ffi_call(u, 'DestroyWindow', [cv['hwnd']], 'bool', ['int'])  # L841
    cv['closed'] = True  # L842
    if TIMER_HI:  # L844
        try:  # L845
            wm = ffi_open(WM64)  # L846
            if (wm != 0):  # L847
                ffi_call(wm, 'timeEndPeriod', [1], 'int', ['int'])  # L848
        except Exception as err:
            TIMER_HI = True  # L850
        TIMER_HI = False  # L851
    main = ST['cv']  # L852
    if ((main != None) and (main['hwnd'] == cv['hwnd'])):  # L853
        ST['cv'] = None  # L854
    return True  # L855
def sub(w, h):  # L860
    g = LIBS['g']  # L861
    main = ST['cv']  # L862
    scl = 1.0  # L863
    sv = main.get('sc')  # L864
    if (sv != None):  # L865
        scl = sv  # L866
    sw = int(((w * scl) + 0.5))  # L867
    sh = int(((h * scl) + 0.5))  # L868
    mem = ffi_call(g, 'CreateCompatibleDC', [main['dc']], 'int', ['int'])  # L869
    bmp = ffi_call(g, 'CreateCompatibleBitmap', [main['dc'], sw, sh], 'int', ['int', 'int', 'int'])  # L870
    ffi_call(g, 'SelectObject', [mem, bmp], 'int', ['int', 'int'])  # L871
    ffi_call(g, 'SetBkMode', [mem, TRANSPARENT], 'int', ['int', 'int'])  # L872
    sc = {'hwnd': main['hwnd'], 'dc': main['dc'], 'mem': mem, 'bmp': bmp, 'w': w, 'h': h, 'sw': sw, 'sh': sh, 'sc': scl, 'rc': ffi_alloc(16), 'pts': ffi_alloc(512), 'wbuf': ffi_alloc(1024), 'fonts': {}, 'pens': {}, 'brushes': {}, 'frame': 0, 'ms': 0.0, 'quit': False, 'cb': 0, 'cf': 0, 'cc': (- 1), 'cp': 0}  # L873
    return sc  # L874
def blit(dst, src, x, y):  # L877
    _blt(dst['mem'], _px(dst, x), _px(dst, y), src['sw'], src['sh'], src['mem'], 0, 0)  # L878
    return True  # L879
def blit_part(dst, src, x, y, w, h, sx, sy):  # L882
    _blt(dst['mem'], _px(dst, x), _px(dst, y), _px(dst, w), _px(dst, h), src['mem'], _px(src, sx), _px(src, sy))  # L883
    return True  # L884
def blit_key(dst, src, x, y, key):  # L888
    z = LIBS['z']  # L889
    zb = _zab()  # L890
    ffi_write_i64(zb, dst['mem'], 0)  # L891
    ffi_write_i64(zb, _px(dst, x), 8)  # L892
    ffi_write_i64(zb, _px(dst, y), 16)  # L893
    ffi_write_i64(zb, src['sw'], 24)  # L894
    ffi_write_i64(zb, src['sh'], 32)  # L895
    ffi_write_i64(zb, src['mem'], 40)  # L896
    ffi_write_i64(zb, 0, 48)  # L897
    ffi_write_i64(zb, 0, 56)  # L898
    ffi_write_i64(zb, src['sw'], 64)  # L899
    ffi_write_i64(zb, src['sh'], 72)  # L900
    ffi_write_i64(zb, key, 80)  # L901
    ffi_call(z, 'zx_tblt2', [zb], 'int', ['ptr'])  # L902
    return True  # L903
def cache_stats():  # L906
    out = {}  # L907
    keys = list(STAT.keys())  # L908
    i = 0  # L909
    while (i < len(keys)):  # L910
        tick_frame()
        h = STAT[keys[i]][0]  # L911
        m = STAT[keys[i]][1]  # L912
        tot = (h + m)  # L913
        rate = 0.0  # L914
        if (tot > 0):  # L915
            rate = (h / tot)  # L916
        out[keys[i]] = {'hit': h, 'miss': m, 'rate': rate}  # L917
        i = (i + 1)  # L918
    return out  # L919
def cache_stats_reset():  # L921
    STAT['tbuf'] = [0, 0]  # L922
    STAT['meas'] = [0, 0]  # L923
    STAT['grad'] = [0, 0]  # L924
    return True  # L925
# export sub
# export blit
# export blit_part
# export blit_key
# export libs
# export set_scale
# export rgb
# export col
# export init
# export clear
# export rect
# export circle
# export vgrad
# export line
# export linew
# export mouse
# export down
# export click
# export poly
# export polyf
# export text
# export text_c
# export measure
# export present
# export quit
# export key
# export pressed
# export size_w
# export size_h
# export ms
# export frame
# export close
# export release
# export cache_stats
# export cache_stats_reset
