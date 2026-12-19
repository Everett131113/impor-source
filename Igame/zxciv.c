// zxciv.c —— 《万世》地形渲染核
// 职责：生成大陆地形，并把整张地图预渲染到一张离屏位图上。
// Impor 每帧只需调用 zxciv_frame 一次（缩放拷贝可见区），
// 所以地图再大也不影响帧率。
//
// 编译：
//   tcc -shared -o zxciv64.dll zxciv.c -lgdi32 -luser32

#include <windows.h>

// tcc 的 math.h 在 64 位下带内联汇编约束，编不过，这三个函数自己写
static float f_floor(float v)
{
    int i = (int)v;
    return (v < (float)i) ? (float)(i - 1) : (float)i;
}

static float f_abs(float v) { return v < 0.0f ? -v : v; }

static float f_sqrt(float v)
{
    float x;
    int i;
    if (v <= 0.0f) return 0.0f;
    x = v > 1.0f ? v : 1.0f;
    for (i = 0; i < 24; i++) x = 0.5f * (x + v / x);
    return x;
}

#define GW 72
#define GH 46
#define TS 30

static HDC     g_mem = NULL;
static HBITMAP g_bmp = NULL;
static HGDIOBJ g_old = NULL;
static int     g_w = GW * TS;
static int     g_h = GH * TS;
static int     g_ready = 0;
static int     g_seed = 1;
static unsigned char g_terr[GH][GW];

// ---------------------------------------------------------------- 噪声

static unsigned int hs(int x, int y, int s)
{
    unsigned int n = (unsigned int)(x * 374761393) + (unsigned int)(y * 668265263)
                   + (unsigned int)(s * 1442695041);
    n = (n ^ (n >> 13)) * 1274126177u;
    return n ^ (n >> 16);
}

static float r01(int x, int y, int s)
{
    return (float)(hs(x, y, s) & 0xFFFF) / 65535.0f;
}

static float vnoise(float fx, float fy, int s)
{
    int x = (int)f_floor(fx);
    int y = (int)f_floor(fy);
    float tx = fx - (float)x;
    float ty = fy - (float)y;
    float a, b, c, d, top, bot;
    tx = tx * tx * (3.0f - 2.0f * tx);
    ty = ty * ty * (3.0f - 2.0f * ty);
    a = r01(x, y, s);
    b = r01(x + 1, y, s);
    c = r01(x, y + 1, s);
    d = r01(x + 1, y + 1, s);
    top = a + (b - a) * tx;
    bot = c + (d - c) * tx;
    return top + (bot - top) * ty;
}

// ---------------------------------------------------------------- 颜色

static COLORREF C(int r, int g, int b)
{
    return (COLORREF)(r | (g << 8) | (b << 16));
}

static COLORREF terr_color(int t)
{
    switch (t) {
    case 0: return C(9, 18, 32);      // 深海
    case 1: return C(18, 42, 62);     // 海岸
    case 2: return C(43, 82, 48);     // 草原
    case 3: return C(64, 92, 46);     // 平原
    case 4: return C(26, 62, 36);     // 森林
    case 5: return C(96, 82, 46);     // 丘陵
    case 6: return C(104, 100, 94);   // 山脉
    case 7: return C(126, 112, 74);   // 沙漠
    case 8: return C(112, 122, 128);  // 冻土
    }
    return C(0, 0, 0);
}

// ---------------------------------------------------------------- 生成

static void gen_map(int seed)
{
    int x, y;
    g_seed = seed;
    for (y = 0; y < GH; y++) {
        for (x = 0; x < GW; x++) {
            float nx = (float)x / (float)GW;
            float ny = (float)y / (float)GH;
            float dx = (nx - 0.5f) * 2.0f;
            float dy = (ny - 0.5f) * 2.2f;
            float edge = f_sqrt(dx * dx + dy * dy);
            float n1, n2, n3, h, m, lat;
            int t;

            // 三项必须分开存：tcc 对跨行续写的浮点连加会算错
            n1 = vnoise(nx * 4.4f + 3.1f, ny * 4.4f + 7.7f, seed);
            n2 = vnoise(nx * 9.7f + 11.3f, ny * 9.7f + 2.9f, seed + 31);
            n3 = vnoise(nx * 21.5f + 5.5f, ny * 21.5f + 13.1f, seed + 77);
            h = 0.47f * n1 + 0.27f * n2 + 0.26f * n3;
            // 边缘按立方衰减，中央留出一整块大陆；系数太大会整张图变海，太小则全是山
            h = h - 0.45f * edge * edge * edge + 0.055f;
            m = vnoise(nx * 8.2f + 21.7f, ny * 8.2f + 4.3f, seed + 203);
            lat = f_abs(ny - 0.5f) * 2.0f;

            if (h < 0.285f) {
                t = 0;
            } else if (h < 0.335f) {
                t = 1;
            } else if (h > 0.605f) {
                t = 6;
            } else if (h > 0.548f) {
                t = 5;
            } else if (lat > 0.92f) {
                t = 8;
            } else if (m > 0.720f) {
                t = 4;
            } else if (m < 0.160f && lat < 0.55f) {
                t = 7;
            } else if (m > 0.520f) {
                t = 2;
            } else {
                t = 3;
            }
            g_terr[y][x] = (unsigned char)t;
        }
    }
}

// ---------------------------------------------------------------- 预渲染

static void put(HDC dc, int x, int y, int w, int h, COLORREF c)
{
    RECT r;
    HBRUSH b;
    r.left = x; r.top = y; r.right = x + w; r.bottom = y + h;
    b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

static void tri(HDC dc, int x1, int y1, int x2, int y2, int x3, int y3, COLORREF c)
{
    POINT p[3];
    HBRUSH b = CreateSolidBrush(c);
    HPEN pn = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ ob = SelectObject(dc, b);
    HGDIOBJ op = SelectObject(dc, pn);
    p[0].x = x1; p[0].y = y1;
    p[1].x = x2; p[1].y = y2;
    p[2].x = x3; p[2].y = y3;
    Polygon(dc, p, 3);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
    DeleteObject(pn);
}

static void seg(HDC dc, int x1, int y1, int x2, int y2, int wd, COLORREF c)
{
    HPEN pn = CreatePen(PS_SOLID, wd, c);
    HGDIOBJ op = SelectObject(dc, pn);
    MoveToEx(dc, x1, y1, NULL);
    LineTo(dc, x2, y2);
    SelectObject(dc, op);
    DeleteObject(pn);
}

static void paint_tile(HDC dc, int gx, int gy, int t)
{
    int px = gx * TS;
    int py = gy * TS;
    int k;
    COLORREF base = terr_color(t);

    // 底色 + 一点明暗噪声，避免大片死板纯色
    put(dc, px, py, TS, TS, base);

    if (t == 0 || t == 1) {
        // 海面：几道浅色细纹
        int n = (int)(hs(gx, gy, 9) & 3);
        for (k = 0; k < n; k++) {
            int yy = py + 6 + (int)(hs(gx, gy, k + 3) % 18);
            int xx = px + 4 + (int)(hs(gx, gy, k + 7) % 14);
            seg(dc, xx, yy, xx + 7, yy, 1, C(34, 62, 84));
        }
    } else if (t == 2) {
        // 草原：稀疏草点
        int n = 3 + (int)(hs(gx, gy, 11) % 3);
        for (k = 0; k < n; k++) {
            int xx = px + 3 + (int)(hs(gx, gy, k + 20) % (TS - 6));
            int yy = py + 3 + (int)(hs(gx, gy, k + 40) % (TS - 8));
            put(dc, xx, yy, 2, 4, C(58, 104, 60));
        }
    } else if (t == 3) {
        int n = 2 + (int)(hs(gx, gy, 13) % 3);
        for (k = 0; k < n; k++) {
            int xx = px + 4 + (int)(hs(gx, gy, k + 50) % (TS - 8));
            int yy = py + 5 + (int)(hs(gx, gy, k + 60) % (TS - 10));
            put(dc, xx, yy, 3, 2, C(84, 110, 58));
        }
    } else if (t == 4) {
        // 森林：三五棵小树（深绿冠 + 暗干）
        int n = 3 + (int)(hs(gx, gy, 17) % 3);
        for (k = 0; k < n; k++) {
            int xx = px + 4 + (int)(hs(gx, gy, k + 70) % (TS - 10));
            int yy = py + 5 + (int)(hs(gx, gy, k + 90) % (TS - 12));
            put(dc, xx, yy + 6, 2, 3, C(20, 40, 24));
            tri(dc, xx - 2, yy + 7, xx + 5, yy + 7, xx + 1, yy - 1, C(38, 84, 46));
        }
    } else if (t == 5) {
        // 丘陵：两道拱形
        seg(dc, px + 4, py + 20, px + 11, py + 12, 2, C(118, 102, 60));
        seg(dc, px + 11, py + 12, px + 18, py + 20, 2, C(118, 102, 60));
        seg(dc, px + 13, py + 24, px + 19, py + 17, 2, C(108, 92, 54));
        seg(dc, px + 19, py + 17, px + 26, py + 24, 2, C(108, 92, 54));
    } else if (t == 6) {
        // 山脉：主峰 + 次峰 + 雪顶
        tri(dc, px + 2, py + 26, px + 16, py + 5, px + 28, py + 26, C(112, 108, 102));
        tri(dc, px + 9, py + 15, px + 16, py + 5, px + 22, py + 15, C(150, 148, 144));
        tri(dc, px + 12, py + 11, px + 16, py + 5, px + 19, py + 11, C(206, 208, 212));
        tri(dc, px + 1, py + 26, px + 9, py + 14, px + 15, py + 26, C(86, 82, 78));
    } else if (t == 7) {
        int n = 3 + (int)(hs(gx, gy, 23) % 3);
        for (k = 0; k < n; k++) {
            int xx = px + 4 + (int)(hs(gx, gy, k + 110) % (TS - 8));
            int yy = py + 5 + (int)(hs(gx, gy, k + 120) % (TS - 10));
            put(dc, xx, yy, 4, 2, C(150, 134, 92));
        }
    } else if (t == 8) {
        int n = 4 + (int)(hs(gx, gy, 29) % 3);
        for (k = 0; k < n; k++) {
            int xx = px + 3 + (int)(hs(gx, gy, k + 130) % (TS - 6));
            int yy = py + 4 + (int)(hs(gx, gy, k + 140) % (TS - 8));
            put(dc, xx, yy, 3, 2, C(168, 178, 184));
        }
    }

    // 格线：只描右侧与下侧，深色细边，做出棋盘格调的层次
    seg(dc, px + TS - 1, py, px + TS - 1, py + TS - 1, 1, C(6, 12, 20));
    seg(dc, px, py + TS - 1, px + TS - 1, py + TS - 1, 1, C(6, 12, 20));
}

static void render_all(void)
{
    int x, y;
    if (!g_mem) return;
    for (y = 0; y < GH; y++) {
        for (x = 0; x < GW; x++) {
            paint_tile(g_mem, x, y, g_terr[y][x]);
        }
    }
}

// ---------------------------------------------------------------- 对外

__declspec(dllexport) int zxciv_mw(void) { return GW; }
__declspec(dllexport) int zxciv_mh(void) { return GH; }
__declspec(dllexport) int zxciv_ts(void) { return TS; }
__declspec(dllexport) int zxciv_pw(void) { return g_w; }
__declspec(dllexport) int zxciv_ph(void) { return g_h; }

// seed 变化就重建地形与位图；dc 用来建兼容位图
__declspec(dllexport) int zxciv_init(void *dc, int seed)
{
    HDC ref = (HDC)dc;
    if (!ref) return 0;

    if (g_bmp) {
        if (g_mem && g_old) SelectObject(g_mem, g_old);
        DeleteObject(g_bmp);
        if (g_mem) DeleteDC(g_mem);
        g_bmp = NULL;
        g_mem = NULL;
    }

    g_mem = CreateCompatibleDC(ref);
    g_bmp = CreateCompatibleBitmap(ref, g_w, g_h);
    if (!g_mem || !g_bmp) return 0;
    g_old = SelectObject(g_mem, g_bmp);

    gen_map(seed);
    render_all();
    g_ready = 1;
    return 1;
}

__declspec(dllexport) int zxciv_terr(int gx, int gy)
{
    if (gx < 0 || gy < 0 || gx >= GW || gy >= GH) return 0;
    return (int)g_terr[gy][gx];
}

// 把地图上 (camx,camy) 起的 700x596 逻辑区，缩放到目标 dc 的 y=44 以下。
// sw/sh 是客户区物理尺寸，由 Impor 传入；GetDeviceCaps 在兼容 DC 上会返回屏幕尺寸，不能用。
__declspec(dllexport) int zxciv_frame(void *dc, int sw, int sh, int camx, int camy)
{
    HDC dst = (HDC)dc;
    int vwid = 700;
    int vhei = 596;
    int dw, dh, oy;
    if (!g_ready || !dst) return 0;
    if (sw <= 0) sw = 960;
    if (sh <= 0) sh = 640;
    dw = sw * vwid / 960;
    dh = sh * vhei / 640;
    oy = sh * 44 / 640;
    SetStretchBltMode(dst, COLORONCOLOR);
    if (camx < 0) camx = 0;
    if (camy < 0) camy = 0;
    if (camx > g_w - vwid) camx = g_w - vwid;
    if (camy > g_h - vhei) camy = g_h - vhei;
    StretchBlt(dst, 0, oy, dw, dh, g_mem, camx, camy, vwid, vhei, SRCCOPY);
    return 1;
}

// 地形被改动（建城、开垦）后重画那一格
__declspec(dllexport) int zxciv_settile(int gx, int gy, int t)
{
    if (!g_ready || gx < 0 || gy < 0 || gx >= GW || gy >= GH) return 0;
    g_terr[gy][gx] = (unsigned char)t;
    paint_tile(g_mem, gx, gy, t);
    return 1;
}

// 在世界位图上直接点一层归属色（城市周边），alpha 由调用方决定强度
__declspec(dllexport) int zxciv_owner(int gx, int gy, int col, int alpha)
{
    HBRUSH b;
    RECT r;
    if (!g_ready || gx < 0 || gy < 0 || gx >= GW || gy >= GH) return 0;
    r.left = gx * TS + 1;
    r.top = gy * TS + 1;
    r.right = r.left + TS - 2;
    r.bottom = r.top + TS - 2;
    b = CreateSolidBrush((COLORREF)col);
    FillRect(g_mem, &r, b);
    DeleteObject(b);
    if (alpha > 0) {
        paint_tile(g_mem, gx, gy, g_terr[gy][gx]);
    }
    return 1;
}