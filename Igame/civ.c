// ============================================================
//  万世 —— 文明式 4X 回合策略
//  纯 C + Win32 + GDI，双缓冲，地形整图预渲染，每帧一次 BitBlt
//  编译：tcc -o 万世.exe civ.c -lgdi32 -luser32 -mwindows
// ============================================================
#include <windows.h>

/* tcc 的 win32 头没有带上 winnls 的这一组，手动声明 */
#ifndef CP_UTF8
#define CP_UTF8 65001
#endif
int __stdcall MultiByteToWideChar(unsigned int cp, unsigned long flags,
                                  const char *s, int cb, wchar_t *out, int cch);

#define GW      72
#define GH      46
#define TS      30
#define MAPW    (GW*TS)
#define MAPH    (GH*TS)
#define VW      960
#define VH      640
#define TOPH    44
#define CPW     700
#define CPH     596
#define PANX    700
#define PANW    260

#define EMIN    0
#define ECU     1
#define EGRASS  2
#define EPLAIN  3
#define EFOREST 4
#define EHILL   5
#define EMOUNT  6
#define EDESERT 7
#define ETUNDRA 8

/* ---------- 基础工具 ---------- */
static unsigned int g_seed = 1234567u;

static int rnd(void)
{
    g_seed = g_seed * 1103515245u + 12345u;
    return (int)((g_seed >> 16) & 0x7fff);
}

static float f_abs(float v) { return v < 0.0f ? -v : v; }

static int f_floor(float v)
{
    int i = (int)v;
    return (v < (float)i) ? (i - 1) : i;
}

static float f_sqrt(float v)
{
    float x;
    int i;
    if (v <= 0.0f) return 0.0f;
    x = v > 1.0f ? v : 1.0f;
    for (i = 0; i < 18; i++) x = 0.5f * (x + v / x);
    return x;
}

static float hash2(int x, int y, int s)
{
    unsigned int n = (unsigned int)(x * 374761393 + y * 668265263 + s * 1442695041);
    n = (n ^ (n >> 13)) * 1274126177u;
    n = n ^ (n >> 16);
    return (float)(n & 0xffffu) / 65535.0f;
}

/* 平滑值噪声 */
static float vnoise(int s, float x, float y)
{
    int xi = f_floor(x);
    int yi = f_floor(y);
    float fx = x - (float)xi;
    float fy = y - (float)yi;
    float a, b, c, d;
    float ux, uy;

    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);

    a = hash2(xi, yi, s);
    b = hash2(xi + 1, yi, s);
    c = hash2(xi, yi + 1, s);
    d = hash2(xi + 1, yi + 1, s);

    ux = a + (b - a) * fx;
    uy = c + (d - c) * fx;
    return ux + (uy - ux) * fy;
}

/* ---------- 状态 ---------- */
static unsigned char terr[GH][GW];

typedef struct {
    int x, y, t, hp, own, mv;
} Unit;

typedef struct {
    int x, y, own, prod, build, alive;
} City;

static Unit  U[24];
static City  C[12];

static int turn = 1;
static int gold = 0;
static int techp = 0;
static int tlv = 0;
static int won = 0;
static int camx = 0, camy = 0;
static int selu = -1, selc = -1;
static int cmx = 0, cmy = 0;
static int g_click = 0;
static int hgx = -1, hgy = -1;
static int msg_t = 0;
static char msg_s[96];

static HDC     g_map;
static HBITMAP g_mapbmp;
static HDC     g_mem;
static HBITMAP g_membmp;

/* ---------- 字体与文字 ---------- */
typedef struct { int h, b; HFONT f; } FontSlot;
static FontSlot g_font[10];
static int g_nfont = 0;

static HFONT make_font(int h, int bold)
{
    wchar_t fn[64];
    MultiByteToWideChar(CP_UTF8, 0, "微软雅黑", -1, fn, 64);
    return CreateFontW(h, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL,
                       0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                       DEFAULT_PITCH | FF_DONTCARE, fn);
}

static HFONT get_font(int h, int bold)
{
    int i;
    for (i = 0; i < g_nfont; i++)
        if (g_font[i].h == h && g_font[i].b == bold) return g_font[i].f;
    if (g_nfont < 10) {
        g_font[g_nfont].h = h;
        g_font[g_nfont].b = bold;
        g_font[g_nfont].f = make_font(h, bold);
        g_nfont++;
        return g_font[g_nfont - 1].f;
    }
    return g_font[0].f;
}

static void txt(HDC dc, int x, int y, const char *s, int size, int bold, COLORREF col)
{
    wchar_t wb[192];
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, wb, 192);
    if (n <= 1) return;
    SelectObject(dc, get_font(size, bold));
    SetTextColor(dc, col);
    SetBkMode(dc, TRANSPARENT);
    TextOutW(dc, x, y, wb, n - 1);
}

static void numt(HDC dc, int x, int y, int v, int size, int bold, COLORREF col)
{
    char b[16];
    wsprintfA(b, "%d", v);
    txt(dc, x, y, b, size, bold, col);
}

static void box(HDC dc, int x, int y, int w, int h, COLORREF c)
{
    RECT r; HBRUSH br;
    r.left = x; r.top = y; r.right = x + w; r.bottom = y + h;
    br = CreateSolidBrush(c);
    FillRect(dc, &r, br);
    DeleteObject(br);
}

static void frame(HDC dc, int x, int y, int w, int h, COLORREF c)
{
    box(dc, x, y, w, 1, c);
    box(dc, x, y + h - 1, w, 1, c);
    box(dc, x, y, 1, h, c);
    box(dc, x + w - 1, y, 1, h, c);
}

/* ---------- 地形生成 ---------- */
static int is_land(int t) { return t >= EGRASS; }

static int passable(int t)
{
    return t != EMIN && t != ECU && t != EMOUNT;
}

static void gen_map(void)
{
    int x, y;
    float cx = (float)GW * 0.5f;
    float cy = (float)GH * 0.5f;

    for (y = 0; y < GH; y++) {
        for (x = 0; x < GW; x++) {
            float fx = (float)x;
            float fy = (float)y;
            float n1 = vnoise(11, fx * 0.085f, fy * 0.085f);
            float n2 = vnoise(37, fx * 0.190f, fy * 0.190f);
            float n3 = vnoise(73, fx * 0.400f, fy * 0.400f);
            float hh = 0.47f * n1 + 0.27f * n2 + 0.26f * n3;
            float dx = (fx - cx) / cx;
            float dy = (fy - cy) / cy;
            float d2 = dx * dx + dy * dy;
            float d = f_sqrt(d2);
            float edge = d * d * d;
            float lat;
            int t;

            hh = hh - 0.46f * edge + 0.062f;

            lat = fy / (float)GH;

            if (hh < 0.272f)      t = EMIN;
            else if (hh < 0.322f) t = ECU;
            else if (hh > 0.625f) t = EMOUNT;
            else if (hh > 0.574f) t = EHILL;
            else if (lat > 0.90f) t = ETUNDRA;
            else if (n2 > 0.55f)  t = EFOREST;
            else if (n2 < 0.22f && lat < 0.52f) t = EDESERT;
            else if (n3 > 0.44f)  t = EGRASS;
            else                  t = EPLAIN;

            terr[y][x] = (unsigned char)t;
        }
    }
}

/* ---------- 地形配色 ---------- */
static COLORREF terr_base(int t)
{
    switch (t) {
        case EMIN:    return RGB(11, 30, 52);
        case ECU:     return RGB(26, 62, 92);
        case EGRASS:  return RGB(76, 124, 68);
        case EPLAIN:  return RGB(100, 132, 72);
        case EFOREST: return RGB(42, 86, 54);
        case EHILL:   return RGB(120, 106, 70);
        case EMOUNT:  return RGB(104, 106, 112);
        case EDESERT: return RGB(180, 160, 108);
        case ETUNDRA: return RGB(158, 166, 168);
    }
    return RGB(80, 80, 80);
}

static COLORREF shade(COLORREF c, int d)
{
    int r = (int)GetRValue(c) + d;
    int g = (int)GetGValue(c) + d;
    int b = (int)GetBValue(c) + d;
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    return RGB(r, g, b);
}

/* 画一格地形（含装饰） */
static void paint_tile(int gx, int gy)
{
    int px = gx * TS;
    int py = gy * TS;
    int t = terr[gy][gx];
    COLORREF base = terr_base(t);
    int v = (int)(hash2(gx, gy, 991) * 14.0f) - 7;
    int i;

    box(g_map, px, py, TS, TS, shade(base, v));

    /* 上半部略亮，做出体积感 */
    box(g_map, px, py, TS, TS / 3, shade(base, v + 6));

    if (t == EGRASS || t == EPLAIN) {
        int n = 3 + (int)(hash2(gx, gy, 7) * 4.0f);
        for (i = 0; i < n; i++) {
            int ox = 3 + (int)(hash2(gx * 31 + i, gy, 5) * (TS - 8));
            int oy = 4 + (int)(hash2(gx, gy * 17 + i, 9) * (TS - 10));
            box(g_map, px + ox, py + oy, 2, 3, shade(base, 22));
        }
    } else if (t == EFOREST) {
        int n = 4 + (int)(hash2(gx, gy, 3) * 3.0f);
        for (i = 0; i < n; i++) {
            int ox = 3 + (int)(hash2(gx * 13 + i, gy * 7, 21) * (TS - 12));
            int oy = 6 + (int)(hash2(gx * 5, gy * 11 + i, 33) * (TS - 16));
            /* 树干 */
            box(g_map, px + ox + 3, py + oy + 8, 2, 6, RGB(26, 40, 28));
            /* 树冠：三层三角 */
            box(g_map, px + ox + 2, py + oy + 6, 6, 2, RGB(24, 62, 38));
            box(g_map, px + ox + 3, py + oy + 3, 4, 3, RGB(30, 74, 44));
            box(g_map, px + ox + 4, py + oy + 0, 2, 3, RGB(38, 88, 52));
        }
    } else if (t == EHILL) {
        for (i = 0; i < 2; i++) {
            int ox = 4 + i * 12;
            int oy = 10 + i * 6;
            box(g_map, px + ox, py + oy, 10, 2, shade(base, -24));
            box(g_map, px + ox + 2, py + oy - 3, 7, 3, shade(base, 16));
            box(g_map, px + ox + 3, py + oy - 5, 5, 2, shade(base, 26));
        }
    } else if (t == EMOUNT) {
        /* 主峰 */
        int bx = px + 4;
        int by = py + 22;
        box(g_map, bx + 8, by - 22, 4, 22, RGB(96, 98, 104));
        box(g_map, bx + 5, by - 16, 10, 16, RGB(104, 106, 112));
        box(g_map, bx + 2, by - 9, 16, 9, RGB(112, 114, 120));
        /* 雪顶 */
        box(g_map, bx + 8, by - 22, 4, 4, RGB(232, 238, 244));
        box(g_map, bx + 6, by - 18, 8, 4, RGB(214, 222, 230));
        /* 次峰 */
        box(g_map, px + 20, py + 26, 3, 8, RGB(92, 94, 100));
        box(g_map, px + 18, py + 20, 7, 8, RGB(100, 102, 108));
        box(g_map, px + 20, py + 20, 3, 3, RGB(210, 218, 226));
    } else if (t == EDESERT) {
        for (i = 0; i < 5; i++) {
            int ox = 3 + (int)(hash2(gx + i, gy, 41) * (TS - 8));
            int oy = 3 + (int)(hash2(gx, gy + i, 43) * (TS - 8));
            box(g_map, px + ox, py + oy, 3, 1, shade(base, 30));
        }
    } else if (t == EMIN || t == ECU) {
        int n = 2 + (int)(hash2(gx, gy, 61) * 3.0f);
        for (i = 0; i < n; i++) {
            int oy = 5 + (int)(hash2(gx, gy * 3 + i, 63) * (TS - 10));
            box(g_map, px + 3 + i * 7, py + oy, 5, 1, shade(base, 16));
        }
    } else if (t == ETUNDRA) {
        for (i = 0; i < 4; i++) {
            int ox = 4 + (int)(hash2(gx + i, gy, 71) * (TS - 9));
            int oy = 4 + (int)(hash2(gx, gy + i, 73) * (TS - 9));
            box(g_map, px + ox, py + oy, 2, 2, RGB(220, 230, 234));
        }
    }

    /* 格线 */
    box(g_map, px, py, TS, 1, shade(base, -26));
    box(g_map, px, py, 1, TS, shade(base, -26));
}

static void render_map(void)
{
    int x, y;
    for (y = 0; y < GH; y++)
        for (x = 0; x < GW; x++)
            paint_tile(x, y);
}

/* ---------- 城市 / 单位图元 ---------- */
static void paint_city(HDC dc, int sx, int sy, int own, int sel)
{
    COLORREF wall = own == 0 ? RGB(196, 168, 106) : RGB(178, 118, 112);
    COLORREF roof = own == 0 ? RGB(140, 96, 58) : RGB(120, 70, 70);
    COLORREF dark = RGB(28, 30, 34);

    /* 阴影 */
    box(dc, sx + 4, sy + 22, 22, 5, RGB(24, 28, 32));

    /* 三栋楼 */
    box(dc, sx + 4,  sy + 12, 7, 10, wall);
    box(dc, sx + 4,  sy + 10, 7, 3,  roof);
    box(dc, sx + 12, sy + 7,  8, 15, wall);
    box(dc, sx + 12, sy + 5,  8, 3,  roof);
    box(dc, sx + 21, sy + 14, 6, 8,  wall);
    box(dc, sx + 21, sy + 12, 6, 3,  roof);

    /* 窗 */
    box(dc, sx + 6,  sy + 15, 2, 2, dark);
    box(dc, sx + 14, sy + 11, 2, 3, dark);
    box(dc, sx + 17, sy + 11, 2, 3, dark);
    box(dc, sx + 23, sy + 17, 2, 2, dark);

    if (sel) frame(dc, sx + 2, sy + 3, 27, 26, RGB(226, 200, 120));
}

static void paint_unit(HDC dc, int sx, int sy, int t, int own, int sel)
{
    COLORREF body = own == 0 ? RGB(216, 214, 206) : RGB(206, 130, 124);
    COLORREF trim = own == 0 ? RGB(96, 140, 200) : RGB(170, 70, 70);
    int cx = sx + 15;
    int cy = sy + 16;

    /* 影子 */
    box(dc, cx - 8, cy + 8, 16, 4, RGB(26, 30, 34));

    if (t == 0) {              /* 战士：盾 + 剑 */
        box(dc, cx - 6, cy - 8, 12, 14, body);
        box(dc, cx - 6, cy - 8, 12, 4, trim);
        box(dc, cx + 5, cy - 12, 2, 16, RGB(200, 204, 210));
    } else if (t == 1) {       /* 开拓者：篷车 */
        box(dc, cx - 9, cy - 2, 18, 8, RGB(150, 112, 72));
        box(dc, cx - 7, cy - 9, 14, 8, body);
        box(dc, cx - 7, cy - 9, 14, 3, trim);
        box(dc, cx - 6, cy + 6, 4, 3, RGB(60, 60, 62));
        box(dc, cx + 3, cy + 6, 4, 3, RGB(60, 60, 62));
    } else if (t == 2) {       /* 工匠：锤 */
        box(dc, cx - 6, cy - 7, 11, 13, body);
        box(dc, cx - 6, cy - 7, 11, 3, trim);
        box(dc, cx + 5, cy - 10, 2, 12, RGB(150, 120, 80));
        box(dc, cx + 3, cy - 13, 6, 4, RGB(176, 178, 184));
    } else {                   /* 弓手：弓 */
        box(dc, cx - 6, cy - 7, 11, 13, body);
        box(dc, cx - 6, cy - 7, 11, 3, trim);
        box(dc, cx + 6, cy - 9, 2, 15, RGB(178, 150, 96));
        box(dc, cx + 5, cy - 9, 1, 15, RGB(120, 132, 140));
    }

    if (sel) {
        /* 金色选中环 */
        int r;
        for (r = 0; r < 12; r++) {
            int px = cx + (-11 + r);
            int py = cy - 11;
            box(dc, px, py, 1, 1, RGB(228, 202, 118));
            box(dc, px, cy + 11, 1, 1, RGB(228, 202, 118));
        }
        for (r = 0; r < 24; r++) {
            box(dc, cx - 11, cy - 11 + r, 1, 1, RGB(228, 202, 118));
            box(dc, cx + 11, cy - 11 + r, 1, 1, RGB(228, 202, 118));
        }
    }
}

/* ---------- 地图查询 ---------- */
static int unit_at(int gx, int gy)
{
    int i;
    for (i = 0; i < 24; i++)
        if (U[i].t >= 0 && U[i].x == gx && U[i].y == gy) return i;
    return -1;
}

static int city_at(int gx, int gy)
{
    int i;
    for (i = 0; i < 12; i++)
        if (C[i].alive && C[i].x == gx && C[i].y == gy) return i;
    return -1;
}

static int free_unit(void)
{
    int i;
    for (i = 0; i < 24; i++) if (U[i].t < 0) return i;
    return -1;
}

static int free_city(void)
{
    int i;
    for (i = 0; i < 12; i++) if (!C[i].alive) return i;
    return -1;
}

static void place_unit(int x, int y, int t, int own)
{
    int i = free_unit();
    if (i < 0) return;
    U[i].x = x; U[i].y = y; U[i].t = t; U[i].own = own;
    U[i].hp = (t == 0 ? 12 : (t == 3 ? 8 : 10));
    U[i].mv = 1;
}

/* ---------- 游戏初始化 ---------- */
static const char *CNAME[12] = {
    "长安", "洛阳", "姑苏", "成都", "临淄", "邯郸",
    "咸阳", "大梁", "郢都", "会稽", "蓟城", "寿春"
};
static const char *UNAME[4] = { "战士", "开拓者", "工匠", "弓手" };
static const char *BNAME[4] = { "战士 20", "开拓者 25", "工匠 15", "纪念碑 12" };
static const int   BCOST[4] = { 20, 25, 15, 12 };

static int find_grass(int *ox, int *oy, int minx, int maxx)
{
    int x, y;
    for (y = 2; y < GH - 2; y++) {
        for (x = minx; x < maxx; x++) {
            if (terr[y][x] == EGRASS || terr[y][x] == EPLAIN) {
                *ox = x; *oy = y;
                return 1;
            }
        }
    }
    return 0;
}

/* 在给定矩形里找一块平地；先找草原/平原，找不到就退化为任意可通行格 */
static int find_spot(int *ox, int *oy, int x0, int y0, int x1, int y1, int strict)
{
    int x, y, pass;

    for (pass = 0; pass < 2; pass++) {
        for (y = y0; y <= y1; y++) {
            for (x = x0; x <= x1; x++) {
                int t;
                if (x < 1 || y < 1 || x >= GW - 1 || y >= GH - 1) continue;
                t = terr[y][x];
                if (t == EGRASS || t == EPLAIN) {
                    if (city_at(x, y) >= 0) continue;
                    *ox = x; *oy = y;
                    return 1;
                }
                if (!strict && pass == 1) {
                    if (!passable(t)) continue;
                    if (city_at(x, y) >= 0) continue;
                    *ox = x; *oy = y;
                    return 1;
                }
            }
        }
    }
    return 0;
}

static void found_city(int x, int y, int own)
{
    int ci = free_city();
    if (ci < 0) return;
    C[ci].x = x; C[ci].y = y; C[ci].own = own;
    C[ci].prod = 0; C[ci].build = 0; C[ci].alive = 1;
}

static void new_game(void)
{
    int i, x, y;

    for (i = 0; i < 24; i++) { U[i].t = -1; U[i].hp = 0; }
    for (i = 0; i < 12; i++) { C[i].alive = 0; }

    turn = 1; gold = 0; techp = 0; tlv = 0; won = 0;
    camx = 0; camy = 0; selu = -1; selc = -1;

    /* 玩家：地图中部偏左 */
    if (find_spot(&x, &y, GW / 2 - 10, GH / 2 - 6, GW / 2 + 4, GH / 2 + 6, 0)) {
        found_city(x, y, 0);
        place_unit(x + 1, y, 0, 0);
        place_unit(x, y + 1, 1, 0);
        /* 视野居中到首都 */
        camx = (x + 1) * TS - CPW / 2;
        camy = (y + 1) * TS - CPH / 2;
        selu = 0;
    }

    /* AI 一号：东北 */
    if (find_spot(&x, &y, GW - 22, 6, GW - 4, 20, 0)) {
        found_city(x, y, 1);
        place_unit(x - 1, y, 0, 1);
    }
    /* AI 二号：西南 */
    if (find_spot(&x, &y, 5, GH - 20, 20, GH - 5, 0)) {
        found_city(x, y, 2);
        place_unit(x + 1, y, 0, 2);
    }
}

/* ---------- 提示 ---------- */
static void say(const char *s)
{
    int i = 0;
    while (s[i] && i < 90) { msg_s[i] = s[i]; i++; }
    msg_s[i] = 0;
    msg_t = 140;
}

/* ---------- 回合结算 ---------- */
static int city_count(int own)
{
    int i, n = 0;
    for (i = 0; i < 12; i++)
        if (C[i].alive && C[i].own == own) n++;
    return n;
}

static void spawn_from_city(int ci)
{
    int cost = BCOST[C[ci].build];
    int x = C[ci].x, y = C[ci].y;
    int dx, dy;
    int u;
    if (C[ci].prod < cost) return;
    C[ci].prod = 0;

    if (C[ci].build == 3) {
        /* 纪念碑：加科技 */
        techp = techp + 8;
        say("纪念碑落成");
        return;
    }
    for (dy = -1; dy <= 1; dy++) {
        for (dx = -1; dx <= 1; dx++) {
            int nx = x + dx, ny = y + dy;
            if (nx < 0 || ny < 0 || nx >= GW || ny >= GH) continue;
            if (!passable(terr[ny][nx])) continue;
            if (unit_at(nx, ny) >= 0) continue;
            u = free_unit();
            if (u < 0) return;
            U[u].x = nx; U[u].y = ny; U[u].t = C[ci].build;
            U[u].own = C[ci].own; U[u].mv = 0;
            U[u].hp = (C[ci].build == 0 ? 12 : (C[ci].build == 3 ? 8 : 10));
            return;
        }
    }
}

static void end_turn(void)
{
    int i;

    /* 城市产出 */
    for (i = 0; i < 12; i++) {
        if (!C[i].alive) continue;
        C[i].prod = C[i].prod + 2 + (C[i].own == 0 ? 1 : 0);
        spawn_from_city(i);
    }

    gold = gold + city_count(0) * 2;
    techp = techp + city_count(0) * 3;

    /* 科技升级 */
    while (techp >= 30 + tlv * 18) {
        techp = techp - (30 + tlv * 18);
        tlv = tlv + 1;
        if (tlv >= 12) { won = 1; say("文明达到顶峰"); }
        else say("时代推进");
    }

    /* 恢复移动力 */
    for (i = 0; i < 24; i++) if (U[i].t >= 0) U[i].mv = 1;

    /* AI 行动 */
    for (i = 0; i < 24; i++) {
        int j, best = -1, bd = 9999, tx = 0, ty = 0;
        if (U[i].t < 0 || U[i].own == 0) continue;

        /* 找最近目标 */
        for (j = 0; j < 24; j++) {
            int d;
            if (U[j].t < 0 || U[j].own == 0) continue;
            d = f_floor(f_abs((float)(U[j].x - U[i].x)) + f_abs((float)(U[j].y - U[i].y)));
            if (d < bd) { bd = d; best = j; }
        }
        if (best >= 0) { tx = U[best].x; ty = U[best].y; }
        else {
            for (j = 0; j < 12; j++) {
                int d;
                if (!C[j].alive || C[j].own == 0) continue;
                d = f_floor(f_abs((float)(C[j].x - U[i].x)) + f_abs((float)(C[j].y - U[i].y)));
                if (d < bd) { bd = d; best = 100 + j; }
            }
            if (best >= 100) { tx = C[best - 100].x; ty = C[best - 100].y; }
        }

        if (bd <= 1 && best >= 0 && best < 100) {
            /* 攻击 */
            U[best].hp = U[best].hp - 4;
            if (U[best].hp <= 0) U[best].t = -1;
        } else if (bd > 1) {
            int nx = U[i].x, ny = U[i].y;
            if (tx > U[i].x) nx++;
            else if (tx < U[i].x) nx--;
            if (ty > U[i].y) ny++;
            else if (ty < U[i].y) ny--;
            if (nx >= 0 && ny >= 0 && nx < GW && ny < GH) {
                if (passable(terr[ny][nx]) && unit_at(nx, ny) < 0) {
                    U[i].x = nx; U[i].y = ny;
                }
            }
        }
    }

    turn = turn + 1;
}

/* ---------- 输入 ---------- */
static int s2gx(int sx) { return (camx + sx) / TS; }
static int s2gy(int sy) { return (camy + (sy - TOPH)) / TS; }

static void try_move_or_select(int gx, int gy)
{
    int u, c;

    if (gx < 0 || gy < 0 || gx >= GW || gy >= GH) return;

    u = unit_at(gx, gy);
    if (u >= 0 && U[u].own == 0) {
        selu = u; selc = -1;
        return;
    }

    c = city_at(gx, gy);
    if (c >= 0 && C[c].own == 0) {
        selc = c; selu = -1;
        return;
    }

    if (selu >= 0 && U[selu].t >= 0) {
        int dx = gx - U[selu].x;
        int dy = gy - U[selu].y;
        int adx = dx < 0 ? -dx : dx;
        int ady = dy < 0 ? -dy : dy;

        if (u >= 0 && U[u].own != U[selu].own) {
            if (adx + ady <= 1) {
                U[u].hp = U[u].hp - 5;
                U[selu].hp = U[selu].hp - 2;
                if (U[u].hp <= 0) U[u].t = -1;
                if (U[selu].hp <= 0) { U[selu].t = -1; selu = -1; }
            }
            return;
        }

        if (adx + ady <= 1 && U[selu].mv > 0) {
            if (passable(terr[gy][gx]) && unit_at(gx, gy) < 0) {
                U[selu].x = gx; U[selu].y = gy; U[selu].mv = 0;
            }
        }
    }
}

static void click_side(int mx, int my)
{
    int b;
    /* 结束回合 */
    if (mx >= 720 && mx <= 940 && my >= 580 && my <= 622) {
        end_turn();
        return;
    }
    /* 生产按钮 */
    if (selc >= 0 && C[selc].alive) {
        for (b = 0; b < 4; b++) {
            int by = 430 + b * 32;
            if (mx >= 720 && mx <= 940 && my >= by && my <= by + 27) {
                C[selc].build = b;
                C[selc].prod = 0;
                return;
            }
        }
    }
}

/* ---------- 绘制 ---------- */
static void draw_top(HDC dc)
{
    int i;
    box(dc, 0, 0, VW, TOPH, RGB(18, 21, 28));
    for (i = 0; i < 6; i++)
        box(dc, 0, i * 7, VW, 7, RGB(20 + i, 24 + i, 32 + i));
    box(dc, 0, TOPH - 1, VW, 1, RGB(52, 58, 70));

    txt(dc, 14, 12, "万世", 17, 1, RGB(214, 196, 146));
    txt(dc, 72, 16, "文明纪元", 12, 0, RGB(110, 118, 132));

    txt(dc, 190, 16, "回合", 11, 0, RGB(110, 118, 132));
    numt(dc, 226, 13, turn, 15, 1, RGB(222, 222, 214));

    txt(dc, 286, 16, "金", 11, 0, RGB(158, 140, 96));
    numt(dc, 306, 13, gold, 15, 1, RGB(212, 194, 132));

    txt(dc, 372, 16, "时代", 11, 0, RGB(116, 146, 180));
    numt(dc, 406, 13, tlv, 15, 1, RGB(176, 200, 232));

    if (msg_t > 0) txt(dc, 470, 15, msg_s, 12, 0, RGB(150, 156, 168));


}

static void draw_panel(HDC dc)
{
    int i, b;
    int yy;

    box(dc, PANX, 0, PANW, VH, RGB(20, 23, 30));
    box(dc, PANX, 0, 1, VH, RGB(56, 62, 74));

    txt(dc, PANX + 22, 16, "万世", 22, 1, RGB(218, 200, 152));
    txt(dc, PANX + 22, 48, "回合", 12, 0, RGB(122, 130, 144));
    numt(dc, PANX + 62, 45, turn, 16, 1, RGB(228, 228, 220));

    txt(dc, PANX + 22, 74, "金币", 12, 0, RGB(198, 170, 90));
    numt(dc, PANX + 62, 71, gold, 16, 1, RGB(228, 208, 142));

    txt(dc, PANX + 22, 100, "科技", 12, 0, RGB(122, 158, 198));
    numt(dc, PANX + 62, 97, tlv, 16, 1, RGB(182, 206, 238));
    box(dc, PANX + 96, 100, 140, 8, RGB(32, 40, 52));
    box(dc, PANX + 96, 100, (int)(140.0 * (float)techp / (float)(30 + tlv * 18)), 8, RGB(88, 132, 184));

    box(dc, PANX + 20, 128, 220, 1, RGB(46, 52, 64));

    if (selu >= 0 && U[selu].t >= 0) {
        txt(dc, PANX + 22, 140, UNAME[U[selu].t], 15, 1, RGB(232, 228, 216));
        txt(dc, PANX + 22, 168, "生命", 11, 0, RGB(152, 152, 152));
        numt(dc, PANX + 58, 165, U[selu].hp, 14, 1, RGB(210, 124, 112));
        if (U[selu].t == 1) txt(dc, PANX + 100, 165, "空格建城", 11, 0, RGB(152, 192, 152));
    } else if (selc >= 0 && C[selc].alive) {
        txt(dc, PANX + 22, 140, "城市", 15, 1, RGB(232, 228, 216));
        txt(dc, PANX + 22, 166, "生产中", 11, 0, RGB(152, 152, 152));
    } else {
        txt(dc, PANX + 22, 140, "点选一支部队", 13, 0, RGB(112, 118, 130));
    }

    txt(dc, PANX + 22, 194, "城市", 12, 0, RGB(142, 134, 114));
    box(dc, PANX + 56, 200, 184, 1, RGB(42, 48, 58));

    yy = 210;
    for (i = 0; i < 12; i++) {
        int k;
        if (!C[i].alive) continue;
        txt(dc, PANX + 22, yy, CNAME[i], 13, 0, C[i].own == 0 ? RGB(224, 220, 208) : RGB(180, 150, 148));
        numt(dc, PANX + 84, yy + 1, C[i].prod, 12, 0, RGB(172, 202, 172));
        k = (int)(96.0 * (float)C[i].prod / (float)BCOST[C[i].build]);
        if (k > 96) k = 96;
        box(dc, PANX + 112, yy + 4, 96, 7, RGB(32, 38, 46));
        box(dc, PANX + 112, yy + 4, k, 7, C[i].own == 0 ? RGB(152, 132, 72) : RGB(132, 90, 88));
        yy = yy + 26;
        if (yy > 410) break;
    }

    if (selc >= 0 && C[selc].alive && C[selc].own == 0) {
        for (b = 0; b < 4; b++) {
            int by = 430 + b * 32;
            box(g_mem, PANX + 20, by, 220, 27, RGB(36, 42, 52));
            frame(g_mem, PANX + 20, by, 220, 27, RGB(64, 74, 88));
            if (C[selc].build == b)
                frame(g_mem, PANX + 19, by - 1, 222, 29, RGB(202, 178, 102));
            txt(g_mem, PANX + 34, by + 6, BNAME[b], 13, 0, RGB(222, 220, 210));
        }
    }

    box(dc, PANX + 20, 580, 220, 42, RGB(54, 64, 48));
    frame(dc, PANX + 20, 580, 220, 42, RGB(114, 132, 90));
    txt(dc, PANX + 108, 592, "结束回合", 15, 1, RGB(226, 234, 208));

    txt(dc, PANX + 22, 550, "WASD 移动视野", 10, 0, RGB(86, 92, 104));
}

static void draw_world(HDC dc)
{
    int i;
    int sv = SaveDC(dc);

    /* 视口裁剪，防止城市名/单位溢出到侧栏 */
    IntersectClipRect(dc, 0, TOPH, CPW, VH);

    BitBlt(dc, 0, TOPH, CPW, CPH, g_map, camx, camy, SRCCOPY);

    /* 悬停格 */
    if (hgx >= 0 && hgy >= 0) {
        int sx = hgx * TS - camx;
        int sy = hgy * TS - camy + TOPH;
        if (sx >= -TS && sy >= TOPH - TS && sx < CPW && sy < VH) {
            frame(dc, sx, sy, TS, TS, RGB(226, 204, 130));
        }
    }

    /* 城市 */
    for (i = 0; i < 12; i++) {
        int sx, sy, tw;
        if (!C[i].alive) continue;
        sx = C[i].x * TS - camx;
        sy = C[i].y * TS - camy + TOPH;
        if (sx < -TS || sy < TOPH - TS || sx > CPW || sy > VH) continue;
        paint_city(dc, sx, sy, C[i].own, i == selc);
        /* 名字底衬，保证在任何地形上可读 */
        box(dc, sx - 5, sy + 25, 30, 14, RGB(14, 16, 20));
        frame(dc, sx - 5, sy + 25, 30, 14, C[i].own == 0 ? RGB(120, 104, 62) : RGB(96, 62, 62));
        txt(dc, sx - 4, sy + 26, CNAME[i], 11, 0, C[i].own == 0 ? RGB(240, 234, 214) : RGB(226, 190, 186));
    }

    /* 单位 */
    for (i = 0; i < 24; i++) {
        int sx, sy;
        if (U[i].t < 0) continue;
        sx = U[i].x * TS - camx;
        sy = U[i].y * TS - camy + TOPH;
        if (sx < -TS || sy < TOPH - TS || sx > CPW || sy > VH) continue;
        paint_unit(dc, sx, sy, U[i].t, U[i].own, i == selu);
    }

    RestoreDC(dc, sv);
}

static void draw_frame(void)
{
    box(g_mem, 0, 0, VW, VH, RGB(10, 12, 16));
    draw_world(g_mem);
    draw_top(g_mem);
    draw_panel(g_mem);

    if (won) {
        box(g_mem, 200, 250, 400, 120, RGB(24, 28, 34));
        frame(g_mem, 200, 250, 400, 120, RGB(196, 172, 100));
        txt(g_mem, 262, 282, "文明已达顶峰", 26, 1, RGB(228, 210, 156));
        txt(g_mem, 300, 326, "按 R 重新开始", 14, 0, RGB(160, 166, 178));
    }
}

/* ---------- 主程序 ---------- */
static int g_run = 1;

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l)
{
    switch (m) {
        case WM_DESTROY:
            g_run = 0;
            PostQuitMessage(0);
            return 0;
        case WM_MOUSEMOVE:
            cmx = (int)(short)LOWORD(l);
            cmy = (int)(short)HIWORD(l);
            return 0;
        case WM_LBUTTONDOWN:
            cmx = (int)(short)LOWORD(l);
            cmy = (int)(short)HIWORD(l);
            g_click = 1;
            return 0;
        case WM_KEYDOWN:
            if (w == VK_ESCAPE) {
                g_run = 0;
                PostQuitMessage(0);
            }
            return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmd, int show)
{
    WNDCLASSW wc;
    HWND hwnd;
    HDC hdc;
    MSG msg;
    RECT rc;
    wchar_t wcls[32];
    wchar_t wtitle[64];
    int prev_space = 0;
    int prev_r = 0;
    int slow = 0;

    /* tcc 的导入库没有 SetProcessDPIAware，动态取一次 */
    {
        HMODULE uh = GetModuleHandleA("user32.dll");
        typedef BOOL (__stdcall *PFN_DPIAWARE)(void);
        PFN_DPIAWARE pfn = (PFN_DPIAWARE)GetProcAddress(uh, "SetProcessDPIAware");
        if (pfn) pfn();
    }

    MultiByteToWideChar(CP_UTF8, 0, "ZCIV", -1, wcls, 32);
    MultiByteToWideChar(CP_UTF8, 0, "万世 · 文明纪元", -1, wtitle, 64);

    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndproc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hi;
    wc.hIcon = 0;
    wc.hCursor = LoadCursorA(0, (LPCSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = 0;
    wc.lpszClassName = wcls;
    RegisterClassW(&wc);

    rc.left = 0; rc.top = 0; rc.right = VW; rc.bottom = VH;
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, FALSE);

    hwnd = CreateWindowExW(0, wcls, wtitle,
                           WS_OVERLAPPEDWINDOW,
                           CW_USEDEFAULT, CW_USEDEFAULT,
                           rc.right - rc.left, rc.bottom - rc.top,
                           0, 0, hi, 0);
    if (!hwnd) return 1;

    hdc = GetDC(hwnd);
    g_mem = CreateCompatibleDC(hdc);
    g_membmp = CreateCompatibleBitmap(hdc, VW, VH);
    SelectObject(g_mem, g_membmp);

    g_map = CreateCompatibleDC(hdc);
    g_mapbmp = CreateCompatibleBitmap(hdc, MAPW, MAPH);
    SelectObject(g_map, g_mapbmp);

    gen_map();
    render_map();
    new_game();

    ShowWindow(hwnd, show);
    UpdateWindow(hwnd);

    while (g_run) {
        int sp, rp;

        while (PeekMessageA(&msg, 0, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { g_run = 0; break; }
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (!g_run) break;

        /* 视野滚动 */
        if (GetAsyncKeyState('A') & 0x8000) camx = camx - 9;
        if (GetAsyncKeyState('D') & 0x8000) camx = camx + 9;
        if (GetAsyncKeyState('W') & 0x8000) camy = camy - 9;
        if (GetAsyncKeyState('S') & 0x8000) camy = camy + 9;
        if (GetAsyncKeyState(VK_LEFT) & 0x8000) camx = camx - 9;
        if (GetAsyncKeyState(VK_RIGHT) & 0x8000) camx = camx + 9;
        if (GetAsyncKeyState(VK_UP) & 0x8000) camy = camy - 9;
        if (GetAsyncKeyState(VK_DOWN) & 0x8000) camy = camy + 9;

        /* 鼠标边缘滚屏 */
        if (cmx < 16) camx = camx - 5;
        if (cmx > VW - 16) camx = camx + 5;
        if (cmy < TOPH + 14) camy = camy - 5;
        if (cmy > VH - 8) camy = camy + 5;

        if (camx < 0) camx = 0;
        if (camy < 0) camy = 0;
        if (camx > MAPW - CPW) camx = MAPW - CPW;
        if (camy > MAPH - CPH) camy = MAPH - CPH;

        /* 悬停格 */
        if (cmx < CPW && cmy > TOPH) {
            hgx = s2gx(cmx);
            hgy = s2gy(cmy);
            if (hgx < 0 || hgy < 0 || hgx >= GW || hgy >= GH) { hgx = -1; hgy = -1; }
        } else {
            hgx = -1; hgy = -1;
        }

        /* 点击 */
        if (g_click) {
            g_click = 0;
            if (!won) {
                if (cmx >= PANX) click_side(cmx, cmy);
                else if (cmy > TOPH) try_move_or_select(s2gx(cmx), s2gy(cmy));
            }
        }

        /* 空格：建城 / 结束回合（仅在窗口处于前台时响应，防后台误触） */
        sp = 0;
        if (GetForegroundWindow() == hwnd) {
            if (GetAsyncKeyState(VK_SPACE) & 0x8000) sp = 1;
        }
        if (sp && !prev_space && !won) {
            if (selu >= 0 && U[selu].t == 1) {
                int gx = U[selu].x, gy = U[selu].y;
                int ci, k;
                if (city_at(gx, gy) < 0) {
                    ci = free_city();
                    if (ci >= 0) {
                        C[ci].x = gx; C[ci].y = gy; C[ci].own = 0;
                        C[ci].prod = 0; C[ci].build = 0; C[ci].alive = 1;
                        /* 命新城市名 */
                        for (k = 0; k < 12; k++) {
                            if (ci == k) break;
                        }
                        U[selu].t = -1;
                        selu = -1;
                        say("新城市建立");
                    }
                }
            } else {
                end_turn();
            }
        }
        prev_space = sp;

        /* R 重开 */
        rp = (GetAsyncKeyState('R') & 0x8000) ? 1 : 0;
        if (rp && !prev_r && won) {
            gen_map();
            render_map();
            new_game();
        }
        prev_r = rp;

        if (msg_t > 0) msg_t = msg_t - 1;

        draw_frame();
        BitBlt(hdc, 0, 0, VW, VH, g_mem, 0, 0, SRCCOPY);

        Sleep(12);
        slow++;
    }

    ReleaseDC(hwnd, hdc);
    return 0;
}