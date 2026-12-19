/* zxsky.c —— 观星游戏的天穹渲染核（64 位 GDI）
 *
 * 为什么要有它：Impor 侧每帧要发 250~300 次 ffi_call 去画圆/线，
 * 跨语言调用的固定开销把帧时间顶到几十毫秒，鼠标明显拖影。
 * 这里把「一帧的全部图元」在 C 内一次画完，Impor 每帧只需 ~36 次调用。
 *
 * 接口约定（参数个数都 <= 6，避开动态 ffi_call 的 6 参上限）：
 *   zxsky_begin(dc, sw, sh, cx, cy, rd)   清屏 + 天穹四层 + 外描边
 *   zxsky_star(x, y, r, col, halo)        追加一颗星（halo=1 带提示环）
 *   zxsky_cloud(x, y, r, col)             追加一朵云
 *   zxsky_flush()                         先把攒的星、再攒的云画出去
 *   zxsky_cross(mx, my, prog, rng)        观测准星 + 进度环
 *
 * 颜色一律用 Impor 的 rgb() 结果，它算的就是 COLORREF(0x00BBGGRR)，可直接用。
 * 逻辑坐标系固定 960x640，按物理宽度自动算缩放系数。
 *
 * 编译：x86_64-win32-tcc.exe -shared -o zxsky64.dll zxsky.c
 */
#include <windows.h>
#include <stdio.h>

#define LOGW 960.0
#define DOME_X 296
#define DOME_Y 322
#define DOME_R 278
#define MAXSTAR 128
#define MAXCLOUD 24

typedef struct {
    int x, y, r, col, halo;
} Item;

static Item g_s[MAXSTAR];
static int  g_ns = 0;
static Item g_c[MAXCLOUD];
static int  g_nc = 0;
static HDC  g_dc = 0;
static double g_k = 1.0;
static int  g_call = 0;

/* 前若干次调用写一份日志，用来确认 Impor 侧到底有没有把调用送到这里 */
static void lg(const char *tag, long long a, long long b, long long c)
{
    FILE *fp;
    if (g_call > 220) return;
    fp = fopen("zxsky_log.txt", "a");
    if (!fp) return;
    fprintf(fp, "%s %lld %lld %lld k=%.3f ns=%d nc=%d\n", tag, a, b, c, g_k, g_ns, g_nc);
    fclose(fp);
    g_call = g_call + 1;
}

/* 逻辑坐标 -> 物理像素 */
static int sx(int v) { return (int)(v * g_k + 0.5); }

/* 实心圆，无边框 */
static void dot(HDC dc, int cx, int cy, int r, int col)
{
    HBRUSH b, ob;
    HPEN p, op;
    if (r <= 0) return;
    b = CreateSolidBrush((COLORREF)col);
    p = (HPEN)GetStockObject(NULL_PEN);
    ob = (HBRUSH)SelectObject(dc, b);
    op = (HPEN)SelectObject(dc, p);
    Ellipse(dc, sx(cx - r), sx(cy - r), sx(cx + r), sx(cy + r));
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(b);
}

/* 环：先画外圆，再用底色压出内圆（Impor 侧 circle 只能画实心） */
static void ringc(HDC dc, int cx, int cy, int r, int thick, int col, int base)
{
    if (r <= 0) return;
    dot(dc, cx, cy, r, col);
    dot(dc, cx, cy, r - thick, base);
}

/* 线段，宽度按缩放走，避免 1.25 倍下细得看不见 */
static void seg(HDC dc, int x0, int y0, int x1, int y1, int col)
{
    int w = (int)(1.5 * g_k + 0.5);
    HPEN p, op;
    if (w < 1) w = 1;
    p = CreatePen(PS_SOLID, w, (COLORREF)col);
    op = (HPEN)SelectObject(dc, p);
    MoveToEx(dc, sx(x0), sx(y0), 0);
    LineTo(dc, sx(x1), sx(y1));
    SelectObject(dc, op);
    DeleteObject(p);
}

__declspec(dllexport) long long zxsky_begin(long long dc, long long sw, long long sh)
{
    RECT r;
    HBRUSH b;
    g_dc = (HDC)dc;
    g_ns = 0;
    g_nc = 0;
    g_k = (double)sw / LOGW;
    if (g_k <= 0.0) g_k = 1.0;
    lg("begin", dc, sw, sh);
    {
        FILE *fp = fopen("zxsky_dc.txt", "a");
        if (fp)
        {
            fprintf(fp, "dc=%lld hres=%d vres=%d bpp=%d saved=%d\n",
                    dc,
                    (int)GetDeviceCaps(g_dc, HORZRES),
                    (int)GetDeviceCaps(g_dc, VERTRES),
                    (int)GetDeviceCaps(g_dc, BITSPIXEL),
                    (int)SaveDC(g_dc));
            fclose(fp);
        }
    }
    if (GetDeviceCaps(g_dc, HORZRES) <= 0)
        return 0;

    r.left = 0;
    r.top = 0;
    r.right = (LONG)sw;
    r.bottom = (LONG)sh;
    b = CreateSolidBrush(RGB(7, 10, 20));
    FillRect(g_dc, &r, b);
    DeleteObject(b);

    /* 天穹：外描边 + 四层同心圆，越靠中心越亮，做出穹顶内侧的层次 */
    dot(g_dc, DOME_X, DOME_Y, DOME_R + 1, RGB(38, 46, 66));
    dot(g_dc, DOME_X, DOME_Y, DOME_R, RGB(11, 15, 30));
    dot(g_dc, DOME_X, DOME_Y, 208, RGB(13, 17, 34));
    dot(g_dc, DOME_X, DOME_Y, 132, RGB(15, 19, 38));
    dot(g_dc, DOME_X, DOME_Y, 62, RGB(17, 21, 42));
    return 1;
}

__declspec(dllexport) long long zxsky_star(long long x, long long y, long long r,
                                           long long col, long long halo)
{
    if (g_ns >= MAXSTAR) return 0;
    lg("star", x, y, r);
    g_s[g_ns].x = (int)x;
    g_s[g_ns].y = (int)y;
    g_s[g_ns].r = (int)r;
    g_s[g_ns].col = (int)col;
    g_s[g_ns].halo = (int)halo;
    g_ns++;
    return 1;
}

__declspec(dllexport) long long zxsky_cloud(long long x, long long y, long long r, long long col)
{
    if (g_nc >= MAXCLOUD) return 0;
    lg("cloud", x, y, r);
    g_c[g_nc].x = (int)x;
    g_c[g_nc].y = (int)y;
    g_c[g_nc].r = (int)r;
    g_c[g_nc].col = (int)col;
    g_c[g_nc].halo = 0;
    g_nc++;
    return 1;
}

__declspec(dllexport) long long zxsky_flush(void)
{
    int i;
    lg("flush", g_ns, g_nc, 0);
    /* 星：目标星先垫一圈暗底，再画亮芯 */
    for (i = 0; i < g_ns; i++)
    {
        if (g_s[i].halo)
        {
            ringc(g_dc, g_s[i].x, g_s[i].y, g_s[i].r + 9, 1, RGB(120, 132, 92), RGB(13, 17, 34));
            ringc(g_dc, g_s[i].x, g_s[i].y, g_s[i].r + 5, 1, RGB(196, 172, 96), RGB(13, 17, 34));
        }
        dot(g_dc, g_s[i].x, g_s[i].y, g_s[i].r, g_s[i].col);
    }
    /* 云：一朵由 4 个错位圆拼出絮状，压在星上面 */
    for (i = 0; i < g_nc; i++)
    {
        int cx = g_c[i].x, cy = g_c[i].y, r = g_c[i].r, c = g_c[i].col;
        dot(g_dc, cx, cy, r, c);
        dot(g_dc, cx - r / 2, cy - r / 3, r * 2 / 3, c);
        dot(g_dc, cx + r / 2, cy + r / 4, r * 3 / 5, c);
        dot(g_dc, cx + r / 5, cy - r / 2, r / 2, c);
    }
    return 1;
}

/* prog: 0..100 的凝神进度；rng: 判定半径（用于准星圈大小） */
__declspec(dllexport) long long zxsky_cross(long long mx, long long my,
                                            long long prog, long long rng)
{
    int x = (int)mx, y = (int)my, p = (int)prog, R = (int)rng;
    int gap = 12, arm = 34;
    int pr;
    int gold = RGB(226, 190, 112);
    int dim = RGB(96, 116, 156);
    lg("cross", mx, my, prog);
    if (!g_dc) return 0;

    /* 十字线：留中心空洞，避免糊住星点 */
    seg(g_dc, x - arm, y, x - gap, y, RGB(150, 168, 200));
    seg(g_dc, x + gap, y, x + arm, y, RGB(150, 168, 200));
    seg(g_dc, x, y - arm, x, y - gap, RGB(150, 168, 200));
    seg(g_dc, x, y + gap, x, y + arm, RGB(150, 168, 200));

    /* 判定圈 */
    if (R > 0)
        ringc(g_dc, x, y, R, 1, dim, RGB(11, 15, 30));

    /* 凝神进度环：随进度收拢 */
    if (p > 0)
    {
        if (p > 100) p = 100;
        pr = 44 - p * 26 / 100;
        ringc(g_dc, x, y, pr, 2, gold, RGB(11, 15, 30));
    }
    lg("cross_end", 0, 0, 0);
    return 1;
}