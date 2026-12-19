// ============================================================
//  raid3d.c  ·  《雨夜行动》原生渲染层
// ------------------------------------------------------------
//  纯 C 软光栅：网格 DDA 光线投射 + 透视地板 + 光照图 + 雨丝
//  + 精灵 + 枪械视模 + 渐晕调色。
//
//  编译：
//    zig cc -shared -O2 -o raid3d.dll raid3d.c -lm -lkernel32 -luser32 -lgdi32
//    zig cc -O2 -DSTANDALONE -o raid3d_demo.exe raid3d.c -lm -lkernel32 -luser32 -lgdi32 -lgdiplus
//
//  Impor 侧只做游戏逻辑（地图生成 / 移动 / 命中 / AI / 搜刮 / 撤离 / HUD 文字），
//  每帧把相机、敌人、开火闪光推给本模块，再 r3_present 贴进 igfx 的画布。
// ============================================================

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define MAPMAX 96
#define TW 64
#define TW_MASK (TW - 1)
#define PI 3.14159265f
#define MAXENT 32

typedef struct { float x, y, ang, hp; int kind; } ENT;

static uint32_t *g_fb = NULL;
static int g_fw = 0, g_fh = 0;

static unsigned char g_map[MAPMAX * MAPMAX];
static float g_lm[MAPMAX * MAPMAX];
static int g_mw = MAPMAX, g_mh = MAPMAX;

static uint32_t g_wall[6][TW * TW];
static uint32_t g_floor[TW * TW];
static unsigned char g_sold[64 * 128];   // 士兵精灵灰度 + alpha
static unsigned char g_sold_a[64 * 128];
static unsigned char g_elite[64 * 128];
static unsigned char g_elite_a[64 * 128];

static float *g_zbuf = NULL;
static unsigned char *g_vig = NULL;
static short g_skyline[1024];

static float g_px = 8.5f, g_py = 8.5f, g_pz = 0.66f;
static float g_yaw = 0.0f, g_pitch = 0.0f;
static float g_flash = 0.0f;
static float g_time = 0.0f;
static int g_sway = 0;
static float g_walk = 0.0f;

static ENT g_ents[MAXENT];
static int g_entn = 0;

static float g_wallh[6] = { 0.0f, 3.1f, 6.2f, 1.7f, 0.62f, 3.1f };

// ---------------- 随机 ----------------
static unsigned int g_seed = 0x2F6E2B1u;
static unsigned int rnd(void)
{
    g_seed ^= g_seed << 13;
    g_seed ^= g_seed >> 17;
    g_seed ^= g_seed << 5;
    return g_seed;
}

static inline uint32_t rgb(int r, int g, int b)
{
    if (r < 0) r = 0;
    if (r > 255) r = 255;
    if (g < 0) g = 0;
    if (g > 255) g = 255;
    if (b < 0) b = 0;
    if (b > 255) b = 255;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline float clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

// ---------------- 纹理 ----------------
static void gen_textures(void)
{
    int x, y;
    g_seed = 0x2F6E2B1u;

    // 1 砖墙
    for (y = 0; y < TW; y++) {
        for (x = 0; x < TW; x++) {
            int row = y / 4;
            int off = (row & 1) ? 4 : 0;
            int bx = (x + off) % 8;
            int base = 72 + (int)(rnd() % 16);
            int r = base, g = base + 2, b = base + 6;
            if (y % 4 == 0 || bx == 0) { r = 38; g = 40; b = 44; }
            if (rnd() % 29 == 0) { r += 12; g += 10; b += 6; }
            int wet = y > 44 ? (y - 44) : 0;
            r -= wet / 3; g -= wet / 4; b -= wet / 5;
            g_wall[1][y * TW + x] = rgb(r, g, b);
        }
    }
    // 2 玻璃塔楼
    for (y = 0; y < TW; y++) {
        for (x = 0; x < TW; x++) {
            int cx = x % 16, cy = y % 16;
            int r = 36, g = 43, b = 56;
            if (cx < 2 || cy < 2) { r = 15; g = 18; b = 24; }
            else {
                int k = (x / 16) * 7 + (y / 16) * 13;
                unsigned int h = (unsigned int)(k * 2654435761u) % 100u;
                if (h < 22) { r = 196; g = 168; b = 104; }
                else if (h < 30) { r = 96; g = 118; b = 142; }
                else { r = 44; g = 54; b = 70; }
            }
            g_wall[2][y * TW + x] = rgb(r, g, b);
        }
    }
    // 3 卷帘门店面
    for (y = 0; y < TW; y++) {
        for (x = 0; x < TW; x++) {
            int r = 58, g = 56, b = 52;
            if ((x % 4) == 0) { r = 40; g = 39; b = 36; }
            if (y < 10) { r = 46; g = 52; b = 62; if ((x / 8) % 2 == 0) { r = 150; g = 122; b = 72; } }
            if (y > 52) { r += 16; g += 12; b += 6; }
            if (rnd() % 31 == 0) { r += 20; }
            g_wall[3][y * TW + x] = rgb(r, g, b);
        }
    }
    // 4 铁栅栏
    for (y = 0; y < TW; y++) {
        for (x = 0; x < TW; x++) {
            int bar = (x % 8) < 3;
            if (y < 4 || y > 59) bar = 1;
            int r = bar ? 104 : 26, g = bar ? 104 : 30, b = bar ? 110 : 38;
            g_wall[4][y * TW + x] = rgb(r, g, b);
        }
    }
    // 5 门洞/深色墙
    for (y = 0; y < TW; y++) {
        for (x = 0; x < TW; x++) {
            int r = 44, g = 48, b = 56;
            if (x < 3 || x > 60 || y < 3) { r = 72; g = 76; b = 84; }
            g_wall[5][y * TW + x] = rgb(r, g, b);
        }
    }

    // 湿沥青地面（无重复斑块，只留细颗粒与裂纹）
    for (y = 0; y < TW; y++) {
        for (x = 0; x < TW; x++) {
            int v = 38 + (int)(rnd() % 4);
            int r = v, g = v + 3, b = v + 10;
            if (rnd() % 53 == 0) { r += 3; g += 3; b += 3; }
            if (rnd() % 83 == 0) { r -= 3; g -= 3; b -= 2; }
            
            g_floor[y * TW + x] = rgb(r, g, b);
        }
    }
}

// 士兵精灵：64 x 128
static void gen_sprite(unsigned char *shade, unsigned char *alpha, int elite)
{
    int x, y;
    memset(alpha, 0, 64 * 128);
    memset(shade, 0, 64 * 128);
    for (y = 0; y < 128; y++) {
        for (x = 0; x < 64; x++) {
            float fx = (float)x - 32.0f;
            float fy = (float)y;
            int on = 0;
            int s = 50;
            // 腿
            if (fy > 74.0f && fy < 124.0f) {
                if (fabsf(fx) > 4.0f && fabsf(fx) < 17.0f) { on = 1; s = 34; }
            }
            // 躯干
            if (fy > 34.0f && fy < 80.0f) {
                float w = 17.0f - (fy - 34.0f) * 0.05f;
                if (fabsf(fx) < w) { on = 1; s = 44; }
            }
            // 肩
            if (fy > 30.0f && fy < 46.0f) {
                if (fabsf(fx) < 24.0f) { on = 1; s = 52; }
            }
            // 头 / 头盔
            if (fy > 8.0f && fy < 34.0f) {
                float d = fx * fx + (fy - 21.0f) * (fy - 21.0f);
                if (d < 132.0f) { on = 1; s = 62; }
                if (fy < 17.0f && d < 150.0f) { on = 1; s = 46; }
            }
            // 枪
            if (fy > 50.0f && fy < 62.0f) {
                if (fx > 6.0f && fx < 30.0f) { on = 1; s = 26; }
            }
            if (on) {
                if (fx < -8.0f) s -= 12;
                if (fy < 20.0f) s += 10;
                if (elite && fy > 34.0f && fy < 76.0f && fabsf(fx) < 14.0f) s += 8;
                alpha[y * 64 + x] = 255;
                shade[y * 64 + x] = (unsigned char)(s < 4 ? 4 : (s > 200 ? 200 : s));
            }
        }
    }
}

// ---------------- 光照图 ----------------
static void bake_light(float x, float y, float rad, float inten)
{
    int cx0 = (int)(x - rad), cx1 = (int)(x + rad);
    int cy0 = (int)(y - rad), cy1 = (int)(y + rad);
    int ix, iy;
    if (cx0 < 0) cx0 = 0;
    if (cy0 < 0) cy0 = 0;
    if (cx1 >= g_mw) cx1 = g_mw - 1;
    if (cy1 >= g_mh) cy1 = g_mh - 1;
    for (iy = cy0; iy <= cy1; iy++) {
        for (ix = cx0; ix <= cx1; ix++) {
            float dx = (float)ix + 0.5f - x;
            float dy = (float)iy + 0.5f - y;
            float d = dx * dx + dy * dy;
            float r2 = rad * rad;
            if (d < r2) {
                float k = 1.0f - d / r2;
                g_lm[iy * MAPMAX + ix] += inten * k * k;
            }
        }
    }
}

static float sample_lm(float x, float y)
{
    if (x < 0.0f || y < 0.0f || x > (float)(g_mw - 1) || y > (float)(g_mh - 1)) return 0.12f;
    int ix = (int)x, iy = (int)y;
    float fx = x - (float)ix, fy = y - (float)iy;
    int ix1 = ix + 1, iy1 = iy + 1;
    if (ix1 >= g_mw) ix1 = g_mw - 1;
    if (iy1 >= g_mh) iy1 = g_mh - 1;
    float a = g_lm[iy * MAPMAX + ix];
    float b = g_lm[iy * MAPMAX + ix1];
    float c = g_lm[iy1 * MAPMAX + ix];
    float d = g_lm[iy1 * MAPMAX + ix1];
    float t = (a + (b - a) * fx) * (1.0f - fy) + (c + (d - c) * fx) * fy;
    if (t < 0.0f) t = 0.0f;
    if (t > 2.4f) t = 2.4f;
    return t;
}

// ---------------- 帧缓冲 ----------------
// 凸四边形填充（按扫描线取交点，任意朝向）
static void poly4(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3,
                  int cr, int cg, int cb, float k)
{
    float xs[4], ys[4];
    int i, y;
    xs[0] = x0; ys[0] = y0; xs[1] = x1; ys[1] = y1;
    xs[2] = x2; ys[2] = y2; xs[3] = x3; ys[3] = y3;
    float ymin = ys[0], ymax = ys[0];
    for (i = 1; i < 4; i++) {
        if (ys[i] < ymin) ymin = ys[i];
        if (ys[i] > ymax) ymax = ys[i];
    }
    int ya = (int)ymin, yb = (int)ymax + 1;
    if (ya < 0) ya = 0;
    if (yb > g_fh) yb = g_fh;
    float span = (ymax - ymin) > 0.5f ? (ymax - ymin) : 0.5f;
    for (y = ya; y < yb; y++) {
        float fy = (float)y + 0.5f;
        float lo = 1e9f, hi = -1e9f;
        for (i = 0; i < 4; i++) {
            int j = (i + 1) & 3;
            float ay = ys[i], by = ys[j];
            if ((ay <= fy && by > fy) || (by <= fy && ay > fy)) {
                float t = (fy - ay) / (by - ay);
                float xx = xs[i] + (xs[j] - xs[i]) * t;
                if (xx < lo) lo = xx;
                if (xx > hi) hi = xx;
            }
        }
        if (lo > hi) continue;
        int xa = (int)lo, xb = (int)hi + 1;
        if (xa < 0) xa = 0;
        if (xb > g_fw) xb = g_fw;
        float sh = (0.72f + 0.42f * (1.0f - (fy - ymin) / span)) * k;
        uint32_t c = rgb((int)(cr * sh), (int)(cg * sh), (int)(cb * sh));
        uint32_t *row = g_fb + y * g_fw;
        for (i = xa; i < xb; i++) row[i] = c;
    }
}

// 沿轴向的一段「枪身条」，off 为垂直于枪管的偏移（像素）
static void gun_bar(float gx, float gy, float ux, float uy, float t0, float t1,
                    float off, float w0, float w1, int cr, int cg, int cb)
{
    float px = -uy, py = ux;
    float ax0 = gx + ux * t0 + px * off, ay0 = gy + uy * t0 + py * off;
    float ax1 = gx + ux * t1 + px * off, ay1 = gy + uy * t1 + py * off;
    poly4(ax0 + px * w0, ay0 + py * w0, ax1 + px * w1, ay1 + py * w1,
          ax1 - px * w1, ay1 - py * w1, ax0 - px * w0, ay0 - py * w0, cr, cg, cb, 1.0f);
}

static void gun_dot(float cx, float cy, float r, int cr, int cg, int cb)
{
    int y, x;
    int ya = (int)(cy - r), yb = (int)(cy + r) + 1;
    if (ya < 0) ya = 0;
    if (yb > g_fh) yb = g_fh;
    for (y = ya; y < yb; y++) {
        float dy = (float)y + 0.5f - cy;
        float hw = sqrtf(r * r - dy * dy);
        if (hw <= 0.0f) continue;
        int xa = (int)(cx - hw), xb = (int)(cx + hw) + 1;
        if (xa < 0) xa = 0;
        if (xb > g_fw) xb = g_fw;
        float sh = 0.78f + 0.30f * (1.0f - (dy + r) / (2.0f * r));
        uint32_t c = rgb((int)(cr * sh), (int)(cg * sh), (int)(cb * sh));
        uint32_t *row = g_fb + y * g_fw;
        for (x = xa; x < xb; x++) row[x] = c;
    }
}

static void fb_fill_gradient(void)
{
    int y, x;
    float hor = (float)g_fh * 0.5f + g_pitch * (float)g_fw * 0.55f;
    for (y = 0; y < g_fh; y++) {
        float k;
        int r, g, b;
        uint32_t c;
        if (y < (int)hor) {
            k = (float)y / (hor > 1.0f ? hor : 1.0f);
            r = (int)(9 + 26 * k);
            g = (int)(12 + 30 * k);
            b = (int)(18 + 40 * k);
            // 低空的水汽
            if (k > 0.55f) {
                float hz = (k - 0.55f) / 0.45f;
                r += (int)(16 * hz);
                g += (int)(18 * hz);
                b += (int)(22 * hz);
            }
            c = rgb(r, g, b);
        } else {
            k = ((float)y - hor) / (float)g_fh;
            r = (int)(14 - 6 * k);
            g = (int)(17 - 6 * k);
            b = (int)(23 - 6 * k);
            c = rgb(r, g, b);
        }
        uint32_t *row = g_fb + y * g_fw;
        for (x = 0; x < g_fw; x++) row[x] = c;
    }
    // 远处天际线（在雨幕里若隐若现）
    int i;
    float off = g_yaw * 220.0f;
    for (x = 0; x < g_fw; x++) {
        int idx = (int)(x + off) & 1023;
        int hh = (int)g_skyline[idx];
        int top = (int)hor - hh;
        int y2;
        if (top < 0) top = 0;
        for (y2 = top; y2 < (int)hor && y2 < g_fh; y2++) {
            float kk = (float)(y2 - top) / (float)(hh > 1 ? hh : 1);
            int r = (int)(16 + 10 * kk);
            int g = (int)(20 + 11 * kk);
            int b = (int)(27 + 13 * kk);
            g_fb[y2 * g_fw + x] = rgb(r, g, b);
        }
    }
}

// ---------------- 主渲染 ----------------
__declspec(dllexport) void r3_render(float t)
{
    int x, y;
    const float fov = 1.16f;
    const float proj = ((float)g_fw * 0.5f) / tanf(fov * 0.5f);
    float hor = (float)g_fh * 0.5f + g_pitch * proj;
    const float FOG_R = 17.0f, FOG_G = 22.0f, FOG_B = 31.0f;
    float bob = sinf(g_walk * 6.0f) * 0.012f;
    float eye = g_pz + bob;

    if (!g_fb || !g_zbuf) return;
    g_time = t;

    fb_fill_gradient();

    for (x = 0; x < g_fw; x++) {
        float ang = g_yaw - fov * 0.5f + fov * ((float)x + 0.5f) / (float)g_fw;
        float dx = cosf(ang), dy = sinf(ang);
        int mx = (int)g_px, my = (int)g_py;
        float ddx = (dx == 0.0f) ? 1e30f : fabsf(1.0f / dx);
        float ddy = (dy == 0.0f) ? 1e30f : fabsf(1.0f / dy);
        int stepx = (dx < 0.0f) ? -1 : 1;
        int stepy = (dy < 0.0f) ? -1 : 1;
        float sdx = (dx < 0.0f) ? ((g_px - (float)mx) * ddx) : (((float)mx + 1.0f - g_px) * ddx);
        float sdy = (dy < 0.0f) ? ((g_py - (float)my) * ddy) : (((float)my + 1.0f - g_py) * ddy);
        int side = 0;
        int hit = 0;
        int type = 1;
        int guard = 0;
        while (!hit && guard < 200) {
            if (sdx < sdy) { sdx += ddx; mx += stepx; side = 0; }
            else { sdy += ddy; my += stepy; side = 1; }
            if (mx < 0 || my < 0 || mx >= g_mw || my >= g_mh) { hit = 1; type = 0; break; }
            if (g_map[my * MAPMAX + mx]) { hit = 1; type = g_map[my * MAPMAX + mx]; }
            guard++;
        }
        float tdist = (side == 0) ? (sdx - ddx) : (sdy - ddy);
        if (tdist < 0.0001f) tdist = 0.0001f;
        float cosc = cosf(ang - g_yaw);
        if (cosc < 0.05f) cosc = 0.05f;
        float perp = tdist * cosc;

        float wh = (type > 0) ? g_wallh[type] : 2.4f;
        float top = hor - (wh - eye) * proj / perp;
        float bot = hor + eye * proj / perp;
        int y0 = (int)top, y1 = (int)bot;
        int wx = x;
        float fogk = 1.0f - expf(-perp * 0.046f);
        if (fogk > 0.94f) fogk = 0.94f;

        // 墙面贴图坐标
        float wallX = 0.0f;
        if (side == 0) wallX = g_py + tdist * dy;
        else wallX = g_px + tdist * dx;
        wallX = wallX - floorf(wallX);
        int tx = (int)(wallX * (float)TW) & TW_MASK;
        float hitx = g_px + dx * tdist;
        float hity = g_py + dy * tdist;
        float lm = sample_lm(hitx + cosf(ang + 1.5707f) * 0.25f, hity + sinf(ang + 1.5707f) * 0.25f);
        float facing = 0.55f + 0.45f * fabsf(cosf(ang - g_yaw));
        float lightsum = (0.17f + lm * 1.85f + g_flash * 1.35f) * (side == 1 ? 0.80f : 1.0f) * facing;
        lightsum *= 1.0f / (1.0f + perp * 0.020f);

        int lo = y0 < 0 ? 0 : y0;
        int hi = y1 > g_fh ? g_fh : y1;
        if (lo < hi) {
            float inv = (float)TW / (float)(y1 - y0 > 0 ? (y1 - y0) : 1);
            float vrep = (wh > 1.0f) ? wh : 1.0f;
            const uint32_t *tex = g_wall[type > 0 && type < 6 ? type : 1];
            for (y = lo; y < hi; y++) {
                int ty = (int)((float)(y - y0) * inv * vrep) & TW_MASK;
                uint32_t c = tex[ty * TW + tx];
                int r = (int)((c >> 16) & 255), g = (int)((c >> 8) & 255), b = (int)(c & 255);
                r = (int)(r * lightsum); g = (int)(g * lightsum); b = (int)(b * lightsum);
                r = (int)(r + (FOG_R - r) * fogk);
                g = (int)(g + (FOG_G - g) * fogk);
                b = (int)(b + (FOG_B - b) * fogk);
                g_fb[y * g_fw + x] = rgb(r, g, b);
            }
        }
        if (y1 < 0) y1 = 0;

        // 地面：透视地板
        int fy0 = y1;
        if (fy0 < (int)hor + 1) fy0 = (int)hor + 1;
        float kx = dx / cosc;
        float ky = dy / cosc;
        for (y = fy0; y < g_fh; y++) {
            float dyf = (float)y - hor;
            if (dyf < 0.6f) continue;
            float rowd = eye * proj / dyf;
            float gx = g_px + kx * rowd;
            float gy = g_py + ky * rowd;
            int fxp = (int)((gx - floorf(gx)) * (float)TW) & TW_MASK;
            int fyp = (int)((gy - floorf(gy)) * (float)TW) & TW_MASK;
            uint32_t c = g_floor[fyp * TW + fxp];
            float lg = sample_lm(gx, gy);
            float lf = 0.10f + lg * 1.30f + g_flash * 0.9f;
            lf *= 1.0f / (1.0f + rowd * 0.026f);
            float ff = 1.0f - expf(-rowd * 0.043f);
            if (ff > 0.93f) ff = 0.93f;
            int r = (int)(((c >> 16) & 255) * lf);
            int g = (int)(((c >> 8) & 255) * lf);
            int b = (int)((c & 255) * lf);
            r = (int)(r + (FOG_R - r) * ff);
            g = (int)(g + (FOG_G - g) * ff);
            b = (int)(b + (FOG_B - b) * ff);
            g_fb[y * g_fw + x] = rgb(r, g, b);
        }
        g_zbuf[x] = perp;
    }

    // 精灵
    int i;
    for (i = 0; i < g_entn; i++) {
        ENT *e = &g_ents[i];
        float dx = e->x - g_px, dy = e->y - g_py;
        float fwd = dx * cosf(g_yaw) + dy * sinf(g_yaw);
        float rgt = -dx * sinf(g_yaw) + dy * cosf(g_yaw);
        if (fwd < 0.25f) continue;
        float scale = proj / fwd;
        float hpx = 0.72f * scale;
        float wpx = 0.40f * scale;
        float cxs = (float)g_fw * 0.5f + (rgt / fwd) * proj;
        float boty = hor + eye * proj / fwd;
        float topy = boty - hpx;
        int sx0 = (int)(cxs - wpx * 0.5f), sx1 = (int)(cxs + wpx * 0.5f);
        int sy0 = (int)topy, sy1 = (int)boty;
        if (sy0 < 0) sy0 = 0;
        if (sy1 > g_fh) sy1 = g_fh;
        if (sx1 < 0 || sx0 > g_fw) continue;
        float lms = sample_lm(e->x, e->y);
        float lf = (0.34f + lms * 1.2f + g_flash * 0.8f) * (1.0f / (1.0f + fwd * 0.04f));
        float ff = 1.0f - expf(-fwd * 0.05f);
        if (ff > 0.9f) ff = 0.9f;
        unsigned char *sh = (e->kind == 1) ? g_elite : g_sold;
        unsigned char *al = (e->kind == 1) ? g_elite_a : g_sold_a;
        int xx, yy;
        if (sx0 < 0) sx0 = 0;
        if (sx1 > g_fw) sx1 = g_fw;
        for (xx = sx0; xx < sx1; xx++) {
            if (g_zbuf[xx] <= fwd) continue;
            int txp = (int)(((float)xx - (cxs - wpx * 0.5f)) / wpx * 64.0f);
            if (txp < 0) txp = 0;
            if (txp > 63) txp = 63;
            for (yy = sy0; yy < sy1; yy++) {
                int typ = (int)(((float)yy - topy) / hpx * 128.0f);
                if (typ < 0) typ = 0;
                if (typ > 127) typ = 127;
                if (!al[typ * 64 + txp]) continue;
                float s = (float)sh[typ * 64 + txp] / 60.0f;
                int r, g, b;
                if (e->kind == 1) {
                    r = (int)(96 * s * lf); g = (int)(58 * s * lf); b = (int)(56 * s * lf);
                } else {
                    r = (int)(74 * s * lf); g = (int)(70 * s * lf); b = (int)(66 * s * lf);
                }
                r = (int)(r + (FOG_R - r) * ff);
                g = (int)(g + (FOG_G - g) * ff);
                b = (int)(b + (FOG_B - b) * ff);
                g_fb[yy * g_fw + xx] = rgb(r, g, b);
            }
        }
    }

    // 雨
    {
        int n = 240;
        for (i = 0; i < n; i++) {
            unsigned int h = (unsigned int)i * 2654435761u;
            int rx = (int)((h >> 3) % (unsigned int)g_fw);
            int ry = (int)(((unsigned int)((h >> 9) + (unsigned int)(t * 900.0f)) % (unsigned int)g_fh));
            int len = 8 + (int)((h >> 17) % 14);
            int j;
            int bright = 30 + (int)((h >> 21) % 34);
            for (j = 0; j < len; j++) {
                int py = ry + j;
                int pxx = rx + (j >> 2);
                if (py >= g_fh || pxx >= g_fw || py < 0 || pxx < 0) continue;
                uint32_t *p = &g_fb[py * g_fw + pxx];
                uint32_t c = *p;
                int r = (int)((c >> 16) & 255) + bright;
                int g = (int)((c >> 8) & 255) + bright + 4;
                int b = (int)(c & 255) + bright + 8;
                *p = rgb(r, g, b);
            }
        }
    }

    // 枪械视模：右下角握持，沿枪管轴向上前方
    {
        float U = (float)g_fh;
        float rec = g_flash * 0.028f * U;
        float swx = sinf(g_walk * 3.1f) * 0.008f * U;
        float gx = (float)g_fw * 0.985f + swx;
        float gy = (float)g_fh * 1.06f - rec;
        float ux = -0.872f, uy = -0.489f;
        float T = 0.54f * U;
        // 枪托（最靠身体）
        gun_bar(gx, gy, ux, uy, -0.10f * T, 0.02f * T, 0.0f, 0.052f * U, 0.058f * U, 44, 46, 52);
        // 机匣主块
        gun_bar(gx, gy, ux, uy, 0.02f * T, 0.46f * T, 0.0f, 0.060f * U, 0.052f * U, 56, 59, 66);
        // 机匣上沿（亮边）
        gun_bar(gx, gy, ux, uy, 0.04f * T, 0.44f * T, 0.040f * U, 0.016f * U, 0.014f * U, 108, 112, 120);
        // 弹匣
        gun_bar(gx, gy, ux, uy, 0.14f * T, 0.20f * T, 0.0f, 0.046f * U, 0.044f * U, 34, 36, 42);
        poly4(gx + ux * 0.16f * T + 0.030f * U, gy + uy * 0.16f * T + 0.030f * U,
              gx + ux * 0.16f * T + 0.115f * U, gy + uy * 0.16f * T + 0.045f * U,
              gx + ux * 0.16f * T + 0.145f * U, gy + uy * 0.16f * T + 0.155f * U,
              gx + ux * 0.16f * T + 0.048f * U, gy + uy * 0.16f * T + 0.150f * U,
              32, 34, 40, 1.0f);
        // 护木
        gun_bar(gx, gy, ux, uy, 0.46f * T, 0.74f * T, 0.0f, 0.046f * U, 0.040f * U, 50, 53, 60);
        // 枪管 + 消焰器
        gun_bar(gx, gy, ux, uy, 0.74f * T, 1.00f * T, 0.0f, 0.017f * U, 0.015f * U, 30, 32, 37);
        gun_bar(gx, gy, ux, uy, 0.96f * T, 1.02f * T, 0.0f, 0.024f * U, 0.022f * U, 22, 24, 28);
        // 瞄具
        gun_bar(gx, gy, ux, uy, 0.10f * T, 0.24f * T, 0.072f * U, 0.030f * U, 0.028f * U, 26, 28, 34);
        gun_dot(gx + ux * 0.17f * T - uy * 0.086f * U, gy + uy * 0.17f * T + ux * 0.086f * U,
                0.010f * U, 208, 66, 56);
        // 前手（护木上）
        gun_dot(gx + ux * 0.62f * T - uy * 0.010f * U, gy + uy * 0.62f * T + ux * 0.010f * U,
                0.052f * U, 152, 124, 104);
        // 后手（握把处）
        gun_dot(gx + ux * 0.10f * T - uy * 0.040f * U, gy + uy * 0.10f * T + ux * 0.040f * U,
                0.055f * U, 140, 114, 96);
        // 枪口火光
        if (g_flash > 0.02f) {
            int fx = (int)(gx + ux * 1.03f * T), fyy = (int)(gy + uy * 1.03f * T);
            int rad = (int)(0.050f * U * g_flash) + 5;
            int j, k;
            for (j = -rad; j <= rad; j++) {
                for (k = -rad; k <= rad; k++) {
                    float d = sqrtf((float)(j * j + k * k));
                    if (d > (float)rad) continue;
                    int col = fx + k, row = fyy + j;
                    if (col < 0 || col >= g_fw || row < 0 || row >= g_fh) continue;
                    float a = (1.0f - d / (float)rad) * g_flash;
                    uint32_t c = g_fb[row * g_fw + col];
                    g_fb[row * g_fw + col] = rgb((int)((c >> 16) & 255) + (int)(244 * a),
                                                 (int)((c >> 8) & 255) + (int)(190 * a),
                                                 (int)(c & 255) + (int)(104 * a));
                }
            }
        }
    }

    // 渐晕 / 调色
    if (g_vig) {
        int total = g_fw * g_fh;
        int p;
        for (p = 0; p < total; p++) {
            uint32_t c = g_fb[p];
            int m = (int)g_vig[p];
            int r = ((int)((c >> 16) & 255) * m) >> 8;
            int g = ((int)((c >> 8) & 255) * m) >> 8;
            int b = ((int)(c & 255) * m) >> 8;
            b += 6;
            g_fb[p] = rgb(r, g, b);
        }
    }
    g_flash *= 0.0f;
}

// ---------------- 接口 ----------------
__declspec(dllexport) int r3_init(int w, int h)
{
    if (w < 160 || h < 120) return 0;
    if (w > 2400) w = 2400;
    if (h > 1500) h = 1500;
    if (g_fb) { free(g_fb); g_fb = NULL; }
    if (g_zbuf) { free(g_zbuf); g_zbuf = NULL; }
    if (g_vig) { free(g_vig); g_vig = NULL; }
    g_fw = w;
    g_fh = h;
    g_fb = (uint32_t *)malloc((size_t)w * (size_t)h * 4);
    g_zbuf = (float *)malloc((size_t)w * sizeof(float));
    g_vig = (unsigned char *)malloc((size_t)w * (size_t)h);
    if (!g_fb || !g_zbuf || !g_vig) return 0;
    int x, y;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            float nx = ((float)x / (float)w - 0.5f) * 2.0f;
            float ny = ((float)y / (float)h - 0.5f) * 2.0f;
            float d = sqrtf(nx * nx + ny * ny) / 1.42f;
            float v = 1.0f - 0.30f * d * d;
            if (v < 0.52f) v = 0.52f;
            g_vig[y * w + x] = (unsigned char)(v * 255.0f);
        }
    }
    // 天际线轮廓
    {
        int s = 12345;
        int i2 = 0;
        int cur = 6;
        while (i2 < 1024) {
            int ww = 6 + (s & 15);
            s = s * 1103515245 + 12345;
            int hh = 6 + ((s >> 8) & 31);
            int j;
            for (j = 0; j < ww && i2 < 1024; j++) {
                g_skyline[i2] = (short)hh;
                i2++;
            }
            cur = hh;
            (void)cur;
        }
    }
    gen_textures();
    gen_sprite(g_sold, g_sold_a, 0);
    gen_sprite(g_elite, g_elite_a, 1);
    memset(g_map, 0, sizeof(g_map));
    memset(g_lm, 0, sizeof(g_lm));
    g_mw = MAPMAX;
    g_mh = MAPMAX;
    g_entn = 0;
    return 1;
}

__declspec(dllexport) void r3_free(void)
{
    if (g_fb) { free(g_fb); g_fb = NULL; }
    if (g_zbuf) { free(g_zbuf); g_zbuf = NULL; }
    if (g_vig) { free(g_vig); g_vig = NULL; }
}

__declspec(dllexport) void r3_map_size(int w, int h)
{
    if (w < 4 || h < 4 || w > MAPMAX || h > MAPMAX) return;
    g_mw = w;
    g_mh = h;
    memset(g_map, 0, sizeof(g_map));
    memset(g_lm, 0, sizeof(g_lm));
}

__declspec(dllexport) void r3_cell(int x, int y, int t)
{
    if (x < 0 || y < 0 || x >= g_mw || y >= g_mh) return;
    if (t < 0) t = 0;
    if (t > 5) t = 5;
    g_map[y * MAPMAX + x] = (unsigned char)t;
}

__declspec(dllexport) void r3_light(float x, float y, float rad, float inten)
{
    bake_light(x, y, rad, inten);
}

__declspec(dllexport) void r3_cam(float x, float y, float z, float yaw, float pitch)
{
    g_px = x;
    g_py = y;
    g_pz = z;
    g_yaw = yaw;
    g_pitch = pitch;
}

__declspec(dllexport) void r3_walk(float k)
{
    g_walk = k;
}

__declspec(dllexport) void r3_ents_reset(void)
{
    g_entn = 0;
}

__declspec(dllexport) void r3_ent(float x, float y, float ang, int kind, float hp)
{
    if (g_entn >= MAXENT) return;
    g_ents[g_entn].x = x;
    g_ents[g_entn].y = y;
    g_ents[g_entn].ang = ang;
    g_ents[g_entn].kind = kind;
    g_ents[g_entn].hp = hp;
    g_entn++;
}

__declspec(dllexport) void r3_flash(float k)
{
    g_flash = k;
}

__declspec(dllexport) void r3_present(int hdc, int w, int h)
{
    if (!g_fb || !hdc) return;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = g_fw;
    bi.bmiHeader.biHeight = -g_fh;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    StretchDIBits((HDC)hdc, 0, 0, w, h, 0, 0, g_fw, g_fh, g_fb, &bi, DIB_RGB_COLORS, SRCCOPY);
}

// ---------------- 单机自测 ----------------
#ifdef STANDALONE

static int g_keys[256];
static HWND g_hwnd = NULL;

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_DESTROY) { PostQuitMessage(0); return 0; }
    if (m == WM_KEYDOWN) { g_keys[wp & 255] = 1; return 0; }
    if (m == WM_KEYUP) { g_keys[wp & 255] = 0; return 0; }
    return DefWindowProc(h, m, wp, lp);
}

int main(void)
{
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "raid3ddemo";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    RegisterClassA(&wc);
    RECT rc = { 0, 0, 960, 560 };
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, 0);
    g_hwnd = CreateWindowExA(0, "raid3ddemo", "raid3d demo", WS_OVERLAPPEDWINDOW,
        60, 40, rc.right - rc.left, rc.bottom - rc.top, NULL, NULL, wc.hInstance, NULL);
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    r3_init(960, 560);

    // 简易测试地图：10 格一个街区，街宽 3 格
    r3_map_size(64, 64);
    int i, j;
    for (i = 0; i < 64; i++) {
        for (j = 0; j < 64; j++) {
            int t = 0;
            int lx = i % 10, ly = j % 10;
            if (i < 2 || j < 2 || i > 61 || j > 61) t = 2;
            else if (lx >= 3 && ly >= 3) {
                if (lx == 6 || ly == 6) t = 0;
                else if (lx == 3 || ly == 3) t = 3;
                else if (lx >= 7 && ly >= 7) t = 2;
                else t = 1;
            }
            r3_cell(i, j, t);
        }
    }
    for (i = 0; i < 6; i++) {
        for (j = 0; j < 6; j++) {
            r3_light(1.5f + (float)(i * 10), 1.5f + (float)(j * 10), 5.5f, 2.4f);
            r3_light(11.5f + (float)(i * 10), 11.5f + (float)(j * 10), 5.0f, 1.9f);
        }
    }
    g_px = 12.5f; g_py = 21.4f; g_yaw = 0.02f; g_pitch = 0.03f;
    r3_ent(20.0f, 20.6f, 0.0f, 0, 100.0f);
    r3_ent(27.0f, 22.4f, 0.0f, 1, 100.0f);

    HDC dc = GetDC(g_hwnd);
    unsigned int last = GetTickCount();
    float t = 0.0f;
    MSG msg;
    for (;;) {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) goto done;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        unsigned int now = GetTickCount();
        float dt = (float)(now - last) / 1000.0f;
        last = now;
        t += dt;
        float sp = 2.2f * dt;
        if (g_keys['W']) { g_px += cosf(g_yaw) * sp; g_py += sinf(g_yaw) * sp; }
        if (g_keys['S']) { g_px -= cosf(g_yaw) * sp; g_py -= sinf(g_yaw) * sp; }
        if (g_keys['A']) { g_px += cosf(g_yaw - 1.5707f) * sp; g_py += sinf(g_yaw - 1.5707f) * sp; }
        if (g_keys['D']) { g_px += cosf(g_yaw + 1.5707f) * sp; g_py += sinf(g_yaw + 1.5707f) * sp; }
        if (g_keys[VK_LEFT]) g_yaw -= 1.6f * dt;
        if (g_keys[VK_RIGHT]) g_yaw += 1.6f * dt;
        if (g_keys[VK_UP]) g_pitch = clampf(g_pitch + 1.0f * dt, -0.55f, 0.55f);
        if (g_keys[VK_DOWN]) g_pitch = clampf(g_pitch - 1.0f * dt, -0.55f, 0.55f);
        if (g_keys[VK_SPACE]) g_flash = 0.9f;
        r3_cam(g_px, g_py, 0.66f + sinf(t * 6.0f) * 0.008f, g_yaw, g_pitch);
        r3_walk(t);
        r3_render(t);
        r3_present((int)dc, 960, 560);
        Sleep(1);
    }
done:
    ReleaseDC(g_hwnd, dc);
    r3_free();
    return 0;
}
#endif