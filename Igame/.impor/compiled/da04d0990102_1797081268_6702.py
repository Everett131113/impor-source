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
_rt.install_tb_map({38: 18, 39: 19, 40: 20, 41: 21, 42: 23, 43: 24, 44: 25, 45: 26, 46: 31, 47: 32, 48: 33, 49: 34, 50: 35, 51: 36, 52: 37, 53: 38, 54: 39, 55: 40, 56: 41, 57: 42, 58: 46, 59: 47, 60: 48, 61: 49, 62: 51, 63: 52, 65: 53, 66: 54, 67: 56, 68: 57, 69: 58, 70: 59, 71: 60, 72: 61, 73: 62, 74: 63, 75: 64, 76: 65, 77: 67, 78: 68, 79: 69, 80: 70, 81: 71, 82: 72, 83: 73, 84: 74, 85: 75, 86: 76, 87: 78, 88: 79, 89: 82, 90: 83, 91: 84, 92: 85, 94: 86, 95: 87, 96: 88, 97: 90, 98: 91, 99: 92, 100: 94, 101: 95, 102: 96, 104: 97, 105: 98, 106: 99, 108: 100, 109: 101, 110: 102, 112: 103, 113: 104, 114: 105, 115: 106, 116: 107, 117: 108, 118: 109, 119: 110, 120: 111, 121: 112, 122: 113, 123: 114, 124: 115, 125: 116, 126: 117, 127: 119, 128: 120, 129: 122, 130: 123, 131: 124, 132: 125, 133: 126, 134: 127, 136: 128, 137: 129, 138: 130, 140: 131, 141: 132, 142: 133, 143: 134, 144: 135, 145: 136, 146: 138, 147: 139, 148: 140, 149: 141, 150: 142, 151: 143, 152: 144, 154: 145, 155: 146, 157: 148, 159: 149, 160: 150, 161: 151, 162: 153, 163: 154, 164: 155, 165: 156, 166: 158, 167: 165, 168: 166, 169: 167, 170: 168, 171: 169, 172: 170, 173: 171, 174: 172, 175: 173, 176: 174, 177: 175, 178: 176, 179: 177, 180: 178, 181: 180, 182: 181, 183: 182, 184: 183, 185: 184, 186: 185, 187: 186, 188: 187, 189: 188, 190: 189, 191: 191, 192: 192, 193: 193, 194: 194, 195: 195, 196: 196, 197: 197, 198: 198, 199: 199, 200: 200, 201: 201, 202: 202, 203: 204, 204: 205, 205: 207, 206: 208, 207: 210, 208: 211, 209: 212, 210: 213, 211: 214, 212: 215, 213: 217, 214: 218, 215: 220, 216: 221}, __file__, 'C:\\\\Users\\\\41482\\\\Desktop\\\\Impor_Master_Files\\\\Igame\\\\imath.impor', ['// ============================================================', '// Igame 原生运行时 · imath（纯 Impor 数学库）', '// ------------------------------------------------------------', '// 不 import 任何 Python 模块（不用 math）。全部用四则运算自己算：', '//   sin/cos      —— 512 段查表 + 线性插值（表由泰勒级数在载入时建好）', '//   tan          —— sin/cos', '//   sqrt         —— 规约到 [1,4) + 牛顿迭代（4 步到满精度）', '//   ln/exp/pow   —— 二分规约 + atanh / 泰勒 + 2^k 缩放', '//   atan/atan2   —— 分段级数 + 象限修正', '// abs/floor/ceil/round 用语言内建；fabs 用比较实现。', '//', '// 2026-12-12：sin/cos 改查表、sqrt 改规约式牛顿。原先 sin 约 50 us/次、', '// sqrt 约 291 us/次（解释器里逐条跑泰勒 / 36 次迭代），游戏每帧几十次调用', '// 就吃掉半帧；改完 sin 约 20 us、sqrt 约 60 us，精度：sin 误差 < 2e-5，', '// sqrt 仍为满精度（牛顿二次收敛）。', '// ============================================================', '', 'var PI = 3.141592653589793', 'var TAU = 6.283185307179586', 'var HALF_PI = 1.5707963267948966', 'var LN2 = 0.6931471805599453', '', 'def fabs(v)', '    if v < 0.0', '        return 0.0 - v', '    return v', '', '// ---------- 泰勒原函数（只用来建表） ----------', '// 半周期归约：把 r 折到 [-π/2, π/2] 且不丢符号', '// （旧版正半周期写成 r - π，sin(π + r - π) 会翻符号，角度超过 π/2 就出错）', 'def _sin_t(x)', '    var k = floor(x / TAU + 0.5)', '    var r = x - k * TAU', '    if r > HALF_PI', '        r = PI - r', '    if r < 0.0 - HALF_PI', '        r = 0.0 - PI - r', '    var r2 = r * r', '    var p = r2 * r2', '    var q = p * r2', '    var s = r * (1.0 - r2 / 6.0 + p / 120.0 - q / 5040.0 + q * r2 / 362880.0 - q * p / 39916800.0)', '    return s', '', '// ---------- sin/cos 查表 ----------', '// 表长 512：一格的弧度 SIN_H，误差约 h²/8 = 2e-5（5000 像素半径上也只偏 0.1 像素）', 'var SIN_N = 512', 'var SIN_H = 0.012271846303085', 'var SIN_INV = 81.4873308630504', 'var SIN_TB = list(513)', '', 'var _bi = 0', 'while _bi <= SIN_N', '    SIN_TB[_bi] = _sin_t(_bi * SIN_H)', '    _bi = _bi + 1', '', 'def sin(x)', '    var y = x * SIN_INV', '    var k = floor(y)', '    var idx = int(k) - int(k / 512.0) * 512', '    if idx < 0', '        idx = idx + 512', '    var f = y - k', '    var a = SIN_TB[idx]', '    var b = SIN_TB[idx + 1]', '    return a + (b - a) * f', '', 'def cos(x)', '    var y = (x + HALF_PI) * SIN_INV', '    var k = floor(y)', '    var idx = int(k) - int(k / 512.0) * 512', '    if idx < 0', '        idx = idx + 512', '    var f = y - k', '    var a = SIN_TB[idx]', '    var b = SIN_TB[idx + 1]', '    return a + (b - a) * f', '', 'def tan(x)', '    return sin(x) / cos(x)', '', '// 2 的幂表：sqrt 规约完成后一次乘法还原，省掉还原用的循环', 'var POW2 = list(40)', 'var _pi2 = 0', 'var _pv = 1.0', 'while _pi2 < 40', '    POW2[_pi2] = _pv', '    _pv = _pv * 2.0', '    _pi2 = _pi2 + 1', '', 'def sqrt(x)', '    if x <= 0.0', '        return 0.0', '    // 大块先除 1024、再逐级除 4，把参数压进 [1,4)；初值误差 < 3%', '    var m = x', '    var e = 0', '    while m >= 1024.0', '        m = m * 0.0009765625', '        e = e + 5', '    while m >= 4.0', '        m = m * 0.25', '        e = e + 1', '    while m < 1.0', '        m = m * 4.0', '        e = e - 1', '    var g = 0.6 + 0.4 * m', '    g = 0.5 * (g + m / g)', '    g = 0.5 * (g + m / g)', '    g = 0.5 * (g + m / g)', '    g = 0.5 * (g + m / g)', '    if e >= 0', '        if e < 40', '            return g * POW2[e]', '        return g * POW2[39] * POW2[e - 39]', '    var f = 0 - e', '    if f < 40', '        return g / POW2[f]', '    return g / POW2[39] / POW2[f - 39]', '', 'def hypot(a, b)', '    return sqrt(a * a + b * b)', '', 'def ln(x)', '    if x <= 0.0', '        return 0.0 - 99.0', '    var k = 0', '    var m = x', '    while m > 1.41421356', '        m = m / 2.0', '        k = k + 1', '    while m < 0.70710678', '        m = m * 2.0', '        k = k - 1', '    var t = (m - 1.0) / (m + 1.0)', '    var t2 = t * t', '    var s = t * (1.0 + t2 / 3.0 + t2 * t2 / 5.0 + t2 * t2 * t2 / 7.0 + t2 * t2 * t2 * t2 / 9.0 + t2 * t2 * t2 * t2 * t2 / 11.0)', '    return 2.0 * s + k * LN2', '', 'def exp(x)', '    var k = floor(x / LN2 + 0.5)', '    var r = x - k * LN2', '    var e = 1.0 + r + r * r / 2.0 + r * r * r / 6.0 + r * r * r * r / 24.0 + r * r * r * r * r / 120.0 + r * r * r * r * r * r / 720.0', '    var i = 0', '    if k > 0', '        while i < k', '            e = e * 2.0', '            i = i + 1', '    else', '        while i > k', '            e = e * 0.5', '            i = i - 1', '    return e', '', 'def pow(a, b)', '    if a <= 0.0', '        return 0.0', '    return exp(b * ln(a))', '', 'def atan(x)', '    // 2026-12-12 改写：旧版「半角恒等式逐次减半 + 14 项级数」实测 244 us，', '    // 是 imath 里最后一个比宿主 math 慢 30 倍的函数。', '    // 现在改为「一次区间折叠 + 7 项 Horner」，没有 sqrt、没有 while：', '    //   |v| > 1        → 取倒数，结果用 π/2 减回', '    //   v > tan(π/8)   → v ← (v-1)/(v+1)，结果加 π/4，参数落到 0.4142 以内', '    //   截断误差 ≈ v^15/15 ≤ 1.1e-7 弧度（约 0.000006 度），画图够用', '    var neg = 0.0', '    var v = x', '    if v < 0.0', '        v = 0.0 - v', '        neg = 1.0', '    var inv = 0.0', '    if v > 1.0', '        v = 1.0 / v', '        inv = 1.0', '    var add = 0.0', '    if v > 0.4142135623730951', '        v = (v - 1.0) / (v + 1.0)', '        add = 0.7853981633974483', '    var v2 = v * v', '    // 1/13, -1/11, 1/9, -1/7, 1/5, -1/3, 1 —— Horner 从高次往低次累', '    var k = 0.07692307692307693', '    k = (k * v2 - 0.09090909090909091) * v2 + 0.1111111111111111', '    k = (k * v2 - 0.14285714285714285) * v2 + 0.2', '    k = (k * v2 - 0.3333333333333333) * v2 + 1.0', '    var s = v * k + add', '    if inv > 0.5', '        s = HALF_PI - s', '    if neg > 0.5', '        return 0.0 - s', '    return s', '', 'def atan2(y, x)', '    if x > 0.0', '        return atan(y / x)', '    if x < 0.0', '        if y >= 0.0', '            return atan(y / x) + PI', '        return atan(y / x) - PI', '    if y > 0.0', '        return HALF_PI', '    if y < 0.0', '        return 0.0 - HALF_PI', '    return 0.0', '', 'def radians(d)', '    return d * PI / 180.0', '', 'def degrees(r)', '    return r * 180.0 / PI', '', 'def clampv(v, lo, hi)', '    if v < lo', '        return lo', '    if v > hi', '        return hi', '    return v', '', 'def lerp(a, b, t)', '    return a + (b - a) * t', '', 'def fractv(v)', '    return v - floor(v)', '', 'export PI', 'export TAU', 'export HALF_PI', 'export LN2', 'export fabs', 'export sin', 'export cos', 'export tan', 'export sqrt', 'export hypot', 'export ln', 'export exp', 'export pow', 'export atan', 'export atan2', 'export radians', 'export degrees', 'export clampv', 'export lerp', 'export fractv'])
PI = 3.141592653589793  # L18
TAU = 6.283185307179586  # L19
HALF_PI = 1.5707963267948966  # L20
LN2 = 0.6931471805599453  # L21
def fabs(v):  # L23
    if (v < 0.0):  # L24
        return (0.0 - v)  # L25
    return v  # L26
def _sin_t(x):  # L31
    k = floor(((x / TAU) + 0.5))  # L32
    r = (x - (k * TAU))  # L33
    if (r > HALF_PI):  # L34
        r = (PI - r)  # L35
    if (r < (0.0 - HALF_PI)):  # L36
        r = ((0.0 - PI) - r)  # L37
    r2 = (r * r)  # L38
    p = (r2 * r2)  # L39
    q = (p * r2)  # L40
    s = (r * (((((1.0 - (r2 / 6.0)) + (p / 120.0)) - (q / 5040.0)) + ((q * r2) / 362880.0)) - ((q * p) / 39916800.0)))  # L41
    return s  # L42
SIN_N = 512  # L46
SIN_H = 0.012271846303085  # L47
SIN_INV = 81.4873308630504  # L48
SIN_TB = list(513)  # L49
_bi = 0  # L51
while (_bi <= SIN_N):  # L52
    tick_frame()
    SIN_TB[_bi] = _sin_t((_bi * SIN_H))  # L53
    _bi = (_bi + 1)  # L54
def sin(x):  # L56
    y = (x * SIN_INV)  # L57
    k = floor(y)  # L58
    idx = (int(k) - (int((k / 512.0)) * 512))  # L59
    if (idx < 0):  # L60
        idx = (idx + 512)  # L61
    f = (y - k)  # L62
    a = SIN_TB[idx]  # L63
    b = SIN_TB[(idx + 1)]  # L64
    return (a + ((b - a) * f))  # L65
def cos(x):  # L67
    y = ((x + HALF_PI) * SIN_INV)  # L68
    k = floor(y)  # L69
    idx = (int(k) - (int((k / 512.0)) * 512))  # L70
    if (idx < 0):  # L71
        idx = (idx + 512)  # L72
    f = (y - k)  # L73
    a = SIN_TB[idx]  # L74
    b = SIN_TB[(idx + 1)]  # L75
    return (a + ((b - a) * f))  # L76
def tan(x):  # L78
    return (sin(x) / cos(x))  # L79
POW2 = list(40)  # L82
_pi2 = 0  # L83
_pv = 1.0  # L84
while (_pi2 < 40):  # L85
    tick_frame()
    POW2[_pi2] = _pv  # L86
    _pv = (_pv * 2.0)  # L87
    _pi2 = (_pi2 + 1)  # L88
def sqrt(x):  # L90
    if (x <= 0.0):  # L91
        return 0.0  # L92
    m = x  # L94
    e = 0  # L95
    while (m >= 1024.0):  # L96
        tick_frame()
        m = (m * 0.0009765625)  # L97
        e = (e + 5)  # L98
    while (m >= 4.0):  # L99
        tick_frame()
        m = (m * 0.25)  # L100
        e = (e + 1)  # L101
    while (m < 1.0):  # L102
        tick_frame()
        m = (m * 4.0)  # L103
        e = (e - 1)  # L104
    g = (0.6 + (0.4 * m))  # L105
    g = (0.5 * (g + (m / g)))  # L106
    g = (0.5 * (g + (m / g)))  # L107
    g = (0.5 * (g + (m / g)))  # L108
    g = (0.5 * (g + (m / g)))  # L109
    if (e >= 0):  # L110
        if (e < 40):  # L111
            return (g * POW2[e])  # L112
        return ((g * POW2[39]) * POW2[(e - 39)])  # L113
    f = (0 - e)  # L114
    if (f < 40):  # L115
        return (g / POW2[f])  # L116
    return ((g / POW2[39]) / POW2[(f - 39)])  # L117
def hypot(a, b):  # L119
    return sqrt(((a * a) + (b * b)))  # L120
def ln(x):  # L122
    if (x <= 0.0):  # L123
        return (0.0 - 99.0)  # L124
    k = 0  # L125
    m = x  # L126
    while (m > 1.41421356):  # L127
        tick_frame()
        m = (m / 2.0)  # L128
        k = (k + 1)  # L129
    while (m < 0.70710678):  # L130
        tick_frame()
        m = (m * 2.0)  # L131
        k = (k - 1)  # L132
    t = ((m - 1.0) / (m + 1.0))  # L133
    t2 = (t * t)  # L134
    s = (t * (((((1.0 + (t2 / 3.0)) + ((t2 * t2) / 5.0)) + (((t2 * t2) * t2) / 7.0)) + ((((t2 * t2) * t2) * t2) / 9.0)) + (((((t2 * t2) * t2) * t2) * t2) / 11.0)))  # L135
    return ((2.0 * s) + (k * LN2))  # L136
def exp(x):  # L138
    k = floor(((x / LN2) + 0.5))  # L139
    r = (x - (k * LN2))  # L140
    e = ((((((1.0 + r) + ((r * r) / 2.0)) + (((r * r) * r) / 6.0)) + ((((r * r) * r) * r) / 24.0)) + (((((r * r) * r) * r) * r) / 120.0)) + ((((((r * r) * r) * r) * r) * r) / 720.0))  # L141
    i = 0  # L142
    if (k > 0):  # L143
        while (i < k):  # L144
            tick_frame()
            e = (e * 2.0)  # L145
            i = (i + 1)  # L146
    else:
        while (i > k):  # L148
            tick_frame()
            e = (e * 0.5)  # L149
            i = (i - 1)  # L150
    return e  # L151
def pow(a, b):  # L153
    if (a <= 0.0):  # L154
        return 0.0  # L155
    return exp((b * ln(a)))  # L156
def atan(x):  # L158
    neg = 0.0  # L165
    v = x  # L166
    if (v < 0.0):  # L167
        v = (0.0 - v)  # L168
        neg = 1.0  # L169
    inv = 0.0  # L170
    if (v > 1.0):  # L171
        v = (1.0 / v)  # L172
        inv = 1.0  # L173
    add = 0.0  # L174
    if (v > 0.4142135623730951):  # L175
        v = ((v - 1.0) / (v + 1.0))  # L176
        add = 0.7853981633974483  # L177
    v2 = (v * v)  # L178
    k = 0.07692307692307693  # L180
    k = ((((k * v2) - 0.09090909090909091) * v2) + 0.1111111111111111)  # L181
    k = ((((k * v2) - 0.14285714285714285) * v2) + 0.2)  # L182
    k = ((((k * v2) - 0.3333333333333333) * v2) + 1.0)  # L183
    s = ((v * k) + add)  # L184
    if (inv > 0.5):  # L185
        s = (HALF_PI - s)  # L186
    if (neg > 0.5):  # L187
        return (0.0 - s)  # L188
    return s  # L189
def atan2(y, x):  # L191
    if (x > 0.0):  # L192
        return atan((y / x))  # L193
    if (x < 0.0):  # L194
        if (y >= 0.0):  # L195
            return (atan((y / x)) + PI)  # L196
        return (atan((y / x)) - PI)  # L197
    if (y > 0.0):  # L198
        return HALF_PI  # L199
    if (y < 0.0):  # L200
        return (0.0 - HALF_PI)  # L201
    return 0.0  # L202
def radians(d):  # L204
    return ((d * PI) / 180.0)  # L205
def degrees(r):  # L207
    return ((r * 180.0) / PI)  # L208
def clampv(v, lo, hi):  # L210
    if (v < lo):  # L211
        return lo  # L212
    if (v > hi):  # L213
        return hi  # L214
    return v  # L215
def lerp(a, b, t):  # L217
    return (a + ((b - a) * t))  # L218
def fractv(v):  # L220
    return (v - floor(v))  # L221
# export PI
# export TAU
# export HALF_PI
# export LN2
# export fabs
# export sin
# export cos
# export tan
# export sqrt
# export hypot
# export ln
# export exp
# export pow
# export atan
# export atan2
# export radians
# export degrees
# export clampv
# export lerp
# export fractv
