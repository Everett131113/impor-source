// ============================================================
// Igame 原生渲染层 · rain3d（C 软光栅）
// ------------------------------------------------------------
// 给《雨夜漫游 3D》提供“不像贴图”的画面：
//   * 逐像素 z-buffer，遮挡正确
//   * 墙/窗/店面是透视正确的纹理四边形 + 四级 mipmap（防斜视角雪花）
//   * 地面用 mode-7 反推：湿沥青 + 水洼 + 路灯在地面的反光条
//   * 灯光用启动时烘焙的光照贴图（静态灯，逐帧零开销）
//   * 3D 雨丝（带深度，被建筑遮挡）
//   * 雾查表、暗角预计算、颗粒
//
// 接口（cdecl，参数少）：
//   int  r3_init(int w,int h)      void r3_free()
//   void r3_city_reset()
//   void r3_addbox(double x0,double z0,double x1,double z1,double h,double style)
//   void r3_addlamp(double x,double y,double z,double inten)
//   void r3_bake(double x0,double z0,double x1,double z1)
//   void r3_cam(double x,double y,double z,double yaw,double pitch,double fov)
//   void r3_setrain(double d)      void r3_render(double t)
//   void r3_present(int hdc)       int  r3_tris()
// ============================================================
#include <windows.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define EXPORT __declspec(dllexport)

#define TW 128
#define NTEX 13
#define NMIP 5
#define MAXBOX 1500
#define MAXLAMP 160
#define MAXW 2000
#define MAXH 1280
#define NEARZ 0.09f

static uint32_t TEXM[NTEX][NMIP][TW * TW];
static uint8_t NSEED[256 * 256];          // 低频噪声图（水洼/湿痕）
// 地面大瓦片：256 覆盖 16 个世界单位（16 texel/单位），已烘焙石板缝 + 积水
#define GW 256
#define GLOG 8
static uint32_t GTEX[GLOG][GW * GW];
static uint32_t GTEXB[GLOG][GW * GW];

static inline uint32_t hsh(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352du;
    x ^= x >> 15; x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}
static inline float hf(uint32_t x) { return (float)(hsh(x) & 0xffff) / 65535.0f; }

static inline int sat(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }
static inline uint32_t pack(int r, int g, int b)
{
    return (uint32_t)((sat(r) << 16) | (sat(g) << 8) | sat(b));
}

static float SINT[257];
static inline float fsin(float x)
{
    float k = x * 40.7436654f;
    int i = (int)k;
    float f = k - (float)i;
    i &= 255;
    return SINT[i] + (SINT[i + 1] - SINT[i]) * f;
}
static float EXPT[200];
static float VIGN[1];

static void build_textures(void)
{
    uint32_t *T0 = TEXM[0][0], *T1 = TEXM[1][0], *T2 = TEXM[2][0], *T3 = TEXM[3][0];
    uint32_t *T4 = TEXM[4][0], *T5 = TEXM[5][0], *T6 = TEXM[6][0], *T7 = TEXM[7][0];
    uint32_t *T8 = TEXM[8][0], *T9 = TEXM[9][0];
    uint32_t *T10 = TEXM[10][0], *T11 = TEXM[11][0];
    uint32_t *T12 = TEXM[12][0];
    int x, y;
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            uint32_t h = hsh((uint32_t)(x * 131 + y * 977 + 11));
            float n = (float)(h & 0xff) / 255.0f;
            float n2 = hf((uint32_t)(x * 17 + y * 31 + 5));
            int base = 30 + (int)(n * 15.0f) + (int)(n2 * 7.0f);
            if ((h & 0x3ff) < 46) base += 16;
            int crack = (int)(SINT[(int)(y * 3) & 255] * 5.0f);
            if (abs((x + crack) - (int)(20 + 30 * SINT[(int)(y * 0.7f) & 255])) < 1) base -= 12;
            T0[y * TW + x] = pack(base - 4, base, base + 8);
        }
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            int row = y / 16;
            int off = (row & 1) ? 16 : 0;
            int bx = (x + off) % 32;
            int by = y % 16;
            int mortar = (bx < 2 || by < 2);
            uint32_t h = hsh((uint32_t)((x / 2) * 71 + row * 977 + 3));
            float v = (float)(h & 0xff) / 255.0f;
            if (mortar) {
                int m = 40 + (int)(v * 10.0f);
                T1[y * TW + x] = pack(m, m + 1, m + 3);
            } else {
                int r = 64 + (int)(v * 34.0f);
                int g = 44 + (int)(v * 20.0f);
                int b = 36 + (int)(v * 15.0f);
                if (hf((uint32_t)(x * 53 + 7)) > 0.94f) { r -= 15; g -= 13; b -= 11; }
                T1[y * TW + x] = pack(r, g, b);
            }
        }
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            float n = hf((uint32_t)(x * 7919 + y * 104729 + 13));
            int g = 70 + (int)(n * 18.0f);
            g += (int)(SINT[(int)(x * 2.3f) & 255] * SINT[(int)(y * 1.8f) & 255] * 7.0f);
            T2[y * TW + x] = pack(g + 2, g, g - 4);
        }
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            int plank = x / 16;
            int seam = (x % 16) < 1;
            float v = hf((uint32_t)(plank * 911 + y * 37 + 1));
            int r = 46 + (int)(v * 13.0f);
            int g = 32 + (int)(v * 9.0f);
            int b = 24 + (int)(v * 7.0f);
            if (((x * 3 + (int)(SINT[(int)(y * 3.5f) & 255] * 3)) % 11) == 0) { r += 12; g += 9; b += 6; }
            if (seam) { r -= 15; g -= 11; b -= 9; }
            T3[y * TW + x] = pack(r, g, b);
        }
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            int band = y % 6;
            float v = hf((uint32_t)(x * 31 + (y / 6) * 17 + 9));
            int g = 46 + (int)(v * 10.0f);
            if (band < 1) g += 18;
            if (band == 3) g -= 12;
            if (hf((uint32_t)(x * 13 + y * 71)) > 0.96f) { g += 9; }
            T4[y * TW + x] = pack(g + 6, g + 1, g - 6);
        }
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            float u = (float)x / TW, v = (float)y / TW;
            float edge = fminf(fminf(u, 1 - u), fminf(v, 1 - v));
            float lum = 0.50f + 0.85f * edge;
            float cur = 0.88f + 0.12f * SINT[(int)(u * 900) & 255];
            int frame = (abs(x - 64) < 2) || (abs(y - 60) < 2);
            int border = (edge < 0.05f);
            int r = (int)(250 * lum * cur), g = (int)(186 * lum * cur), b = (int)(112 * lum * cur);
            if (frame) { r = 44; g = 36; b = 30; }
            if (border) { r = 24; g = 20; b = 18; }
            T5[y * TW + x] = pack(r, g, b);
        }
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            float u = (float)x / TW, v = (float)y / TW;
            float edge = fminf(fminf(u, 1 - u), fminf(v, 1 - v));
            int g = 13 + (int)(edge * 14.0f);
            int frame = (abs(x - 64) < 2) || (abs(y - 60) < 2);
            int border = (edge < 0.05f);
            int r = g - 2, gg = g + 2, b = g + 12;
            if (frame) { r = 44; gg = 36; b = 30; }
            if (border) { r = 24; gg = 20; b = 18; }
            T6[y * TW + x] = pack(r, gg, b);
        }
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            float n = hf((uint32_t)(x * 6151 + y * 3571 + 3));
            int g = 40 + (int)(n * 15.0f);
            T7[y * TW + x] = pack(g, g + 1, g + 3);
        }
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            float n = hf((uint32_t)(x * 977 + y * 131 + 7));
            int g = 34 + (int)(n * 12.0f);
            if ((y % 8) < 1) g -= 8;
            T8[y * TW + x] = pack(g + 2, g + 2, g + 5);
        }
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            float v = (float)y / TW;
            int hot = (v > 0.24f && v < 0.76f);
            uint32_t h = hsh((uint32_t)(x * 31 + 5));
            int r = hot ? (196 + (int)((h & 63))) : 28;
            int g = hot ? (146 + (int)((h & 47))) : 24;
            int b = hot ? (74 + (int)((h & 23))) : 22;
            if (hot && ((x / 7) % 3 == 1)) { r = 56; g = 42; b = 30; }
            T9[y * TW + x] = pack(r, g, b);
        }
    // 12 冷白灯板：车厢顶灯 / 站台灯管，接近纯白，只有一点点脏
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            float n = hf((uint32_t)(x * 911 + y * 337 + 41));
            int g = 232 + (int)(n * 18.0f);
            if ((y % 32) < 1) g -= 26;
            T12[y * TW + x] = pack(g - 2, g, g + 8);
        }
    // 10 树叶：暗绿团块 + 少量高光，夜雨里只剩轮廓和湿边
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            float n = hf((uint32_t)(x * 3571 + y * 6151 + 17));
            float n2 = hf((uint32_t)((x / 3) * 131 + (y / 3) * 71 + 29));
            int g = 30 + (int)(n * 16.0f) + (int)(n2 * 26.0f);
            int r = g - 8 + (int)(n2 * 5.0f);
            int b = g - 12;
            if (n > 0.93f) { r += 18; g += 16; b += 8; }   // 湿叶反光
            if (n2 > 0.80f) { r += 5; g += 10; b += 3; }
            T10[y * TW + x] = pack(r, g, b);
        }
    // 11 树皮
    for (y = 0; y < TW; y++)
        for (x = 0; x < TW; x++) {
            float n = hf((uint32_t)(x * 977 + (y / 2) * 131 + 41));
            int g = 40 + (int)(n * 16.0f);
            if ((x % 7) < 1) g -= 9;
            T11[y * TW + x] = pack(g + 3, g, g - 4);
        }

    // mip 链
    int t, lv, i;
    for (t = 0; t < NTEX; t++)
        for (lv = 1; lv < NMIP; lv++) {
            int sz = TW >> lv, psz = sz * 2;
            for (y = 0; y < sz; y++)
                for (x = 0; x < sz; x++) {
                    uint32_t a = TEXM[t][lv - 1][(y * 2) * psz + x * 2];
                    uint32_t b = TEXM[t][lv - 1][(y * 2) * psz + x * 2 + 1];
                    uint32_t c = TEXM[t][lv - 1][(y * 2 + 1) * psz + x * 2];
                    uint32_t d = TEXM[t][lv - 1][(y * 2 + 1) * psz + x * 2 + 1];
                    int rr = (int)((((a >> 16) & 255) + ((b >> 16) & 255) + ((c >> 16) & 255) + ((d >> 16) & 255)) >> 2);
                    int gg = (int)((((a >> 8) & 255) + ((b >> 8) & 255) + ((c >> 8) & 255) + ((d >> 8) & 255)) >> 2);
                    int bb = (int)(((a & 255) + (b & 255) + (c & 255) + (d & 255)) >> 2);
                    TEXM[t][lv][y * sz + x] = (uint32_t)((rr << 16) | (gg << 8) | bb);
                }
        }
    // 噪声图：两倍频糊状
    for (y = 0; y < 256; y++)
        for (x = 0; x < 256; x++) {
            float a = 0, amp = 1.0f, fr = 1.0f, tot = 0;
            for (i = 0; i < 3; i++) {
                float fx = (float)x * fr, fy = (float)y * fr;
                int ix = (int)fx & 255, iy = (int)fy & 255;
                float tx = fx - (int)fx, ty = fy - (int)fy;
                tx = tx * tx * (3 - 2 * tx); ty = ty * ty * (3 - 2 * ty);
                uint32_t s00 = hsh((uint32_t)(ix * 374761393 + iy * 668265263 + i * 131));
                uint32_t s10 = hsh((uint32_t)(((ix + 1) & 255) * 374761393 + iy * 668265263 + i * 131));
                uint32_t s01 = hsh((uint32_t)(ix * 374761393 + ((iy + 1) & 255) * 668265263 + i * 131));
                uint32_t s11 = hsh((uint32_t)(((ix + 1) & 255) * 374761393 + ((iy + 1) & 255) * 668265263 + i * 131));
                float v00 = (float)(s00 & 0xffff) / 65535.0f, v10 = (float)(s10 & 0xffff) / 65535.0f;
                float v01 = (float)(s01 & 0xffff) / 65535.0f, v11 = (float)(s11 & 0xffff) / 65535.0f;
                float top = v00 + (v10 - v00) * tx, bot = v01 + (v11 - v01) * tx;
                a += (top + (bot - top) * ty) * amp;
                tot += amp;
                amp *= 0.5f; fr *= 4.0f;
            }
            NSEED[y * 256 + x] = (uint8_t)sat((int)(a / tot * 255.0f));
        }

    // ---- 地面大瓦片（256 texel = 32 世界单位，8 texel/单位）----
    // 关键：色调起伏走低频（NSEED 平滑场），只有一点点高频颗粒。
    // 全是白噪声会变成"马赛克贴图"，近距离一眼假。
    for (y = 0; y < GW; y++)
        for (x = 0; x < GW; x++) {
            uint32_t h = hsh((uint32_t)(x * 131 + y * 977 + 11));
            float fine = (float)(h & 0xff) / 255.0f - 0.5f;
            // 一块石板 = 4 texel（0.5 世界单位），整块同一色调，块与块之间有差
            int sx4 = x >> 2, sy4 = y >> 2;
            float st = hf((uint32_t)(sx4 * 928371 + sy4 * 27491 + 11));
            float st2 = hf((uint32_t)(sx4 * 131 + sy4 * 761 + 5));
            int base = 24 + (int)(st * 15.0f) + (int)(st2 * 7.0f) + (int)(fine * 3.0f);
            // 石缝
            int gx = x & 3, gz = y & 3;
            if (gx == 0 || gz == 0) base -= 9;

            float pd = (float)NSEED[(y & 255) * 256 + (x & 255)] * 0.00392157f;
            float wet = (pd - 0.40f) * 2.6f;
            if (wet < 0) wet = 0; if (wet > 1) wet = 1;
            wet = wet * wet * (3 - 2 * wet) * 0.85f;

            int r = base - 4, g = base, b = base + 9;
            r = (int)(r * (1 - 0.42f * wet) + 10 * wet);
            g = (int)(g * (1 - 0.36f * wet) + 15 * wet);
            b = (int)(b * (1 - 0.20f * wet) + 27 * wet);
            GTEX[0][y * GW + x] = pack(r, g, b);
        }
    int lv2;
    for (lv2 = 1; lv2 < GLOG; lv2++) {
        int sz = GW >> lv2, psz = sz * 2;
        for (y = 0; y < sz; y++)
            for (x = 0; x < sz; x++) {
                uint32_t a = GTEX[lv2 - 1][(y * 2) * psz + x * 2];
                uint32_t b = GTEX[lv2 - 1][(y * 2) * psz + x * 2 + 1];
                uint32_t c = GTEX[lv2 - 1][(y * 2 + 1) * psz + x * 2];
                uint32_t d = GTEX[lv2 - 1][(y * 2 + 1) * psz + x * 2 + 1];
                int rr = (int)((((a >> 16) & 255) + ((b >> 16) & 255) + ((c >> 16) & 255) + ((d >> 16) & 255)) >> 2);
                int gg = (int)((((a >> 8) & 255) + ((b >> 8) & 255) + ((c >> 8) & 255) + ((d >> 8) & 255)) >> 2);
                int bb = (int)(((a & 255) + (b & 255) + (c & 255) + (d & 255)) >> 2);
                GTEX[lv2][y * sz + x] = (uint32_t)((rr << 16) | (gg << 8) | bb);
            }
    }

    // ---- 草地 / 林地地面瓦片：湿泥 + 苔草 + 落叶，同样带积水坑 ----
    for (y = 0; y < GW; y++)
        for (x = 0; x < GW; x++) {
            uint32_t h = hsh((uint32_t)(x * 617 + y * 131 + 77));
            float fine = (float)(h & 0xff) / 255.0f - 0.5f;
            float c1 = (float)NSEED[(y & 255) * 256 + (x & 255)] * 0.00392157f;
            float c2 = hf((uint32_t)(x * 517 + y * 271 + 13));
            float pd = c1;
            float mud = (pd - 0.46f) * 2.4f;
            if (mud < 0) mud = 0; if (mud > 1) mud = 1;
            int g = 30 + (int)(c1 * 13.0f) + (int)(c2 * 3.0f) + (int)(fine * 2.0f);
            int r = g - 5 + (int)(mud * 10.0f) + (int)(c2 * 2.0f);
            int b = g - 9 + (int)(mud * 3.0f);
            if ((h & 0x3f) == 0) { r += 14; g += 10; b += 5; }   // 落叶
            if ((h & 0x7f) == 1) { r += 5; g += 13; b += 5; }    // 草簇
            float wet = (c1 - 0.56f) * 2.0f;
            if (wet < 0) wet = 0; if (wet > 1) wet = 1;
            wet = wet * wet * (3 - 2 * wet) * 0.55f;
            r = (int)(r * (1 - 0.34f * wet) + 8 * wet);
            g = (int)(g * (1 - 0.30f * wet) + 12 * wet);
            b = (int)(b * (1 - 0.22f * wet) + 20 * wet);
            GTEXB[0][y * GW + x] = pack(r, g, b);
        }
    for (lv2 = 1; lv2 < GLOG; lv2++) {
        int sz = GW >> lv2, psz = sz * 2;
        for (y = 0; y < sz; y++)
            for (x = 0; x < sz; x++) {
                uint32_t a = GTEXB[lv2 - 1][(y * 2) * psz + x * 2];
                uint32_t b = GTEXB[lv2 - 1][(y * 2) * psz + x * 2 + 1];
                uint32_t c = GTEXB[lv2 - 1][(y * 2 + 1) * psz + x * 2];
                uint32_t d = GTEXB[lv2 - 1][(y * 2 + 1) * psz + x * 2 + 1];
                int rr = (int)((((a >> 16) & 255) + ((b >> 16) & 255) + ((c >> 16) & 255) + ((d >> 16) & 255)) >> 2);
                int gg = (int)((((a >> 8) & 255) + ((b >> 8) & 255) + ((c >> 8) & 255) + ((d >> 8) & 255)) >> 2);
                int bb = (int)(((a & 255) + (b & 255) + (c & 255) + (d & 255)) >> 2);
                GTEXB[lv2][y * sz + x] = (uint32_t)((rr << 16) | (gg << 8) | bb);
            }
    }
}

// ---------------- 状态 ----------------
typedef struct { float x0, z0, x1, z1, h; int style; float tint; int lit; } Box;
typedef struct { float x, y, z, in; } Lamp;

static struct {
    int w, h, ok;
    uint32_t *col;
    float *zb;
    int *vigQ;
    float cx, cy, cz, yaw, cs, sn, pitch, fov, focal, eyeH;
    float horizon;
    int nbox, nlamp, ntris;
    Box box[MAXBOX];
    Lamp lamp[MAXLAMP];
    float fogTab[600];
    int fogQ1[600], fogQ2[600];
    float rainD, rainT;
    float gfog;
    uint8_t *terr;
    int terrW, terrH;
    uint8_t *lm;
    int lmW, lmH;
    float lmx0, lmz0, lms;
    HDC memdc; HBITMAP dib; void *bits;
} G;

static inline int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

static inline const uint8_t *lm_ptr(float x, float z)
{
    if (!G.lm) return 0;
    int ix = (int)((x - G.lmx0) * G.lms);
    int iz = (int)((z - G.lmz0) * G.lms);
    if (ix < 0 || iz < 0 || ix >= G.lmW || iz >= G.lmH) return 0;
    return G.lm + (iz * G.lmW + ix) * 3;
}

static inline float lm_r(float x, float z)
{
    const uint8_t *p = lm_ptr(x, z);
    return p ? (float)p[0] * 0.00392157f : 0.0f;
}
static inline float lm_g(float x, float z)
{
    if (!G.lm) return 0.0f;
    int ix = (int)((x - G.lmx0) * G.lms);
    int iz = (int)((z - G.lmz0) * G.lms);
    if (ix < 0 || iz < 0 || ix >= G.lmW || iz >= G.lmH) return 0.0f;
    return (float)G.lm[(iz * G.lmW + ix) * 3 + 1] * 0.00392157f;
}
static inline float lm_b(float x, float z)
{
    if (!G.lm) return 0.0f;
    int ix = (int)((x - G.lmx0) * G.lms);
    int iz = (int)((z - G.lmz0) * G.lms);
    if (ix < 0 || iz < 0 || ix >= G.lmW || iz >= G.lmH) return 0.0f;
    return (float)G.lm[(iz * G.lmW + ix) * 3 + 2] * 0.00392157f;
}

static inline int proj(float wx, float wy, float wz, float *sx, float *sy, float *dd)
{
    float dx = wx - G.cx, dy = wy - G.cy, dz = wz - G.cz;
    float xc = dx * G.cs - dz * G.sn;
    float zc = dx * G.sn + dz * G.cs;
    if (zc < NEARZ) return 0;
    float inv = 1.0f / zc;
    *sx = G.w * 0.5f + G.focal * xc * inv;
    *sy = G.horizon - G.focal * dy * inv;
    *dd = zc;
    return 1;
}

// ---------------- 光栅 ----------------
typedef struct { float x, y, iw, u, v, sr, sg, sb; } TV;

static int g_tex, g_lv_bias;
static float g_tscale, g_shade;
static float g_rk = 1.0f, g_gk = 1.0f, g_bk = 1.0f;
static int g_step = 1;   // 光栅块大小：1 精细 / 2 省 3/4 像素计算
static int g_want = 1;   // Impor 侧自适应给的目标值

static void tri_rast(TV a, TV b, TV c)
{
    float minx = a.x, maxx = a.x, miny = a.y, maxy = a.y;
    if (b.x < minx) minx = b.x; if (b.x > maxx) maxx = b.x;
    if (c.x < minx) minx = c.x; if (c.x > maxx) maxx = c.x;
    if (b.y < miny) miny = b.y; if (b.y > maxy) maxy = b.y;
    if (c.y < miny) miny = c.y; if (c.y > maxy) maxy = c.y;

    int x0 = (int)floorf(minx), x1 = (int)ceilf(maxx) + 1;
    int y0 = (int)floorf(miny), y1 = (int)ceilf(maxy) + 1;
    if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
    if (x1 > G.w) x1 = G.w; if (y1 > G.h) y1 = G.h;
    if (x0 >= x1 || y0 >= y1) return;

    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (area > -1e-6f && area < 1e-6f) return;
    float ia = 1.0f / area;
    float lodk = g_tscale / G.focal;

    // 边函数改写成对 x / y 线性：每像素只剩加法，取里面那套重乘全免
    float e0 = (b.x * c.y - b.y * c.x) * ia;
    float e1 = (c.x * a.y - c.y * a.x) * ia;
    float d0x = (b.y - c.y) * ia, d0y = (c.x - b.x) * ia;
    float d1x = (c.y - a.y) * ia, d1y = (a.x - c.x) * ia;
    // 属性同样转成"以 c 为基准 + w0/w1 增量"，每像素一次加法
    float du =(d0x * (a.u - c.u) + d1x * (b.u - c.u));
    float dv =(d0x * (a.v - c.v) + d1x * (b.v - c.v));
    float diw =(d0x * (a.iw - c.iw) + d1x * (b.iw - c.iw));
    float dsr =(d0x * (a.sr - c.sr) + d1x * (b.sr - c.sr));
    float dsg =(d0x * (a.sg - c.sg) + d1x * (b.sg - c.sg));
    float dsb =(d0x * (a.sb - c.sb) + d1x * (b.sb - c.sb));
    float d0y_ = d0y, d1y_ = d1y;
    const int *fqt = G.gfog < 0.9f ? G.fogQ2 : G.fogQ1;

    int y, x;
    int stp = g_step;
    int sd0x = (int)(d0x * stp * 1000.0f), sd1x = (int)(d1x * stp * 1000.0f);
    (void)sd0x; (void)sd1x;
    for (y = y0; y < y1; y += stp) {
        float py = (float)y + 0.5f * (float)stp;
        float qx = (float)x0 + 0.5f * (float)stp;
        uint32_t *row = G.col + (size_t)y * G.w;
        float *zrow = G.zb + (size_t)y * G.w;

        float w0 = e0 + qx * d0x + py * d0y_;
        float w1 = e1 + qx * d1x + py * d1y_;
        float iw = c.iw + w0 * (a.iw - c.iw) + w1 * (b.iw - c.iw);
        float uu = c.u + w0 * (a.u - c.u) + w1 * (b.u - c.u);
        float vv = c.v + w0 * (a.v - c.v) + w1 * (b.v - c.v);
        float sr = c.sr + w0 * (a.sr - c.sr) + w1 * (b.sr - c.sr);
        float sg = c.sg + w0 * (a.sg - c.sg) + w1 * (b.sg - c.sg);
        float sb = c.sb + w0 * (a.sb - c.sb) + w1 * (b.sb - c.sb);
        float dx0 = d0x * (float)stp, dx1 = d1x * (float)stp;
        float diw2 = diw * (float)stp, du2 = du * (float)stp, dv2 = dv * (float)stp;
        float dsr2 = dsr * (float)stp, dsg2 = dsg * (float)stp, dsb2 = dsb * (float)stp;

        for (x = x0; x < x1; x += stp) {
            float w2 = 1.0f - w0 - w1;
            if (w2 < 0 || w0 < 0 || w1 < 0) {
                w0 += dx0; w1 += dx1;
                iw += diw2; uu += du2; vv += dv2; sr += dsr2; sg += dsg2; sb += dsb2;
                continue;
            }
            if (iw <= zrow[x]) {
                w0 += dx0; w1 += dx1;
                iw += diw2; uu += du2; vv += dv2; sr += dsr2; sg += dsg2; sb += dsb2;
                continue;
            }
            float z = 1.0f / iw;

            float tpp = lodk * z;
            int lv = g_lv_bias;
            if (tpp > 1.5f) lv++;
            if (tpp > 3.1f) lv++;
            if (tpp > 6.5f) lv++;
            if (tpp > 14.0f) lv++;
            if (lv > NMIP - 1) lv = NMIP - 1;
            int sz = TW >> lv, msk = sz - 1;
            int tx = ((int)(uu * z * (float)sz)) & msk;
            int ty = ((int)(vv * z * (float)sz)) & msk;
            uint32_t t = TEXM[g_tex][lv][ty * sz + tx];
            int r = (int)(((t >> 16) & 255) * sr);
            int gg = (int)(((t >> 8) & 255) * sg);
            int bb = (int)((t & 255) * sb);

            int fi = (int)(z * 12.0f);
            if (fi < 0) fi = 0; if (fi > 599) fi = 599;
            int fq = fqt[fi];
            if (fq > 0) {
                int iq = 256 - fq;
                r = (r * iq + 42 * fq) >> 8;
                gg = (gg * iq + 48 * fq) >> 8;
                bb = (bb * iq + 64 * fq) >> 8;
            }
            uint32_t cv = pack(r, gg, bb);
            if (stp == 1) {
                zrow[x] = iw;
                row[x] = cv;
            } else {
                int dy, dxx;
                for (dy = 0; dy < stp; dy++) {
                    int yy = y + dy;
                    if (yy >= G.h) break;
                    uint32_t *rr = G.col + (size_t)yy * G.w;
                    float *zz = G.zb + (size_t)yy * G.w;
                    for (dxx = 0; dxx < stp; dxx++) {
                        int xx = x + dxx;
                        if (xx >= G.w) break;
                        rr[xx] = cv; zz[xx] = iw;
                    }
                }
            }

            w0 += dx0; w1 += dx1;
            iw += diw2; uu += du2; vv += dv2; sr += dsr2; sg += dsg2; sb += dsb2;
        }
    }
    G.ntris++;
}

// 屏幕空间 1D 半平面裁剪（保顶点属性线性插值，屏幕线性即正确）
static int clip1d(const TV *in, int n, TV *out, int axis, float bound, int ge)
{
    int m = 0, i;
    for (i = 0; i < n; i++) {
        int j = (i + 1 == n) ? 0 : i + 1;
        float a = axis ? in[i].y : in[i].x;
        float b = axis ? in[j].y : in[j].x;
        int ina = ge ? (a >= bound) : (a <= bound);
        int inb = ge ? (b >= bound) : (b <= bound);
        if (ina && m < 12) out[m++] = in[i];
        if (ina != inb && m < 12) {
            float t = (bound - a) / (b - a);
            TV v;
            v.x = in[i].x + (in[j].x - in[i].x) * t;
            v.y = in[i].y + (in[j].y - in[i].y) * t;
            v.iw = in[i].iw + (in[j].iw - in[i].iw) * t;
            v.u = in[i].u + (in[j].u - in[i].u) * t;
            v.v = in[i].v + (in[j].v - in[i].v) * t;
            v.sr = in[i].sr + (in[j].sr - in[i].sr) * t;
            v.sg = in[i].sg + (in[j].sg - in[i].sg) * t;
            v.sb = in[i].sb + (in[j].sb - in[i].sb) * t;
            if (axis) v.y = bound; else v.x = bound;
            out[m++] = v;
        }
    }
    return m;
}

static void quad_tex(float px[4], float py[4], float pz[4], float pu[4], float pv[4],
                     int tex, float shade, int emissive, float tscale)
{
    g_tex = tex; g_shade = shade; g_tscale = tscale;
    G.gfog = emissive ? 0.5f : 1.0f;
    int i;
    float wv[4][3];
    for (i = 0; i < 4; i++) {
        float dx = px[i] - G.cx, dy = py[i] - G.cy, dz = pz[i] - G.cz;
        wv[i][0] = dx * G.cs - dz * G.sn;
        wv[i][1] = dy;
        wv[i][2] = dx * G.sn + dz * G.cs;
    }
    int nout = 0;
    float ox[8], oy[8], oz[8], ou[8], ov[8];
    {
        float cx3[8], cy3[8], cz3[8], cu[8], cv3[8];
        int cnt = 0;
        for (i = 0; i < 4; i++) {
            int j = (i + 1) & 3;
            float zi = wv[i][2], zj = wv[j][2];
            int ini = zi >= NEARZ, inj = zj >= NEARZ;
            if (ini) {
                cx3[cnt] = wv[i][0]; cy3[cnt] = wv[i][1]; cz3[cnt] = zi;
                cu[cnt] = pu[i]; cv3[cnt] = pv[i]; cnt++;
            }
            if (ini != inj) {
                float t = (NEARZ - zi) / (zj - zi);
                cx3[cnt] = wv[i][0] + (wv[j][0] - wv[i][0]) * t;
                cy3[cnt] = wv[i][1] + (wv[j][1] - wv[i][1]) * t;
                cz3[cnt] = NEARZ;
                cu[cnt] = pu[i] + (pu[j] - pu[i]) * t;
                cv3[cnt] = pv[i] + (pv[j] - pv[i]) * t;
                cnt++;
            }
        }
        nout = cnt;
        for (i = 0; i < cnt; i++) { ox[i] = cx3[i]; oy[i] = cy3[i]; oz[i] = cz3[i]; ou[i] = cu[i]; ov[i] = cv3[i]; }
    }
    if (nout < 3) {
        return;
    }

    TV tv[8];
    for (i = 0; i < nout; i++) {
        float iz = 1.0f / oz[i];
        tv[i].iw = iz;
        tv[i].x = G.w * 0.5f + G.focal * ox[i] * iz;
        tv[i].y = G.horizon - G.focal * oy[i] * iz;
        tv[i].u = ou[i] * iz;
        tv[i].v = ov[i] * iz;
        // 顶点光照（Gouraud）：省掉逐像素光照贴图随机访存
        float wx = G.cx + (ox[i] * G.cs + oz[i] * G.sn);
        float wz = G.cz + (-ox[i] * G.sn + oz[i] * G.cs);
        float wy = oy[i] + G.cy;
        float sr = shade * g_rk, sg = shade * g_gk, sb = shade * g_bk;
        if (emissive == 0 && G.lm) {
            float k = 1.30f - wy * 0.30f;
            if (k < 0.10f) k = 0.10f;
            if (k > 1.0f) k = 1.0f;
            const uint8_t *lp = lm_ptr(wx, wz);
            if (lp) {
                sr += (float)lp[0] * 0.00392157f * k;
                sg += (float)lp[1] * 0.00392157f * k;
                sb += (float)lp[2] * 0.00392157f * k;
            }
        }
        tv[i].sr = sr; tv[i].sg = sg; tv[i].sb = sb;
        if (tv[i].x < -9000) tv[i].x = -9000;
        if (tv[i].x > 9000) tv[i].x = 9000;
        if (tv[i].y < -9000) tv[i].y = -9000;
        if (tv[i].y > 9000) tv[i].y = 9000;
    }
    // 视口裁剪：否则近平面切出来的顶点屏幕坐标上千，边函数精度崩掉整片丢像素
    {
        static TV c0[12], c1[12];
        int n = nout, k;
        for (k = 0; k < nout; k++) c0[k] = tv[k];
        n = clip1d(c0, n, c1, 0, 0.0f, 1);            if (n < 3) return;
        n = clip1d(c1, n, c0, 0, (float)(G.w - 1), 0); if (n < 3) return;
        n = clip1d(c0, n, c1, 1, 0.0f, 1);            if (n < 3) return;
        n = clip1d(c1, n, c0, 1, (float)(G.h - 1), 0); if (n < 3) return;
        for (k = 1; k + 1 < n; k++)
            tri_rast(c0[0], c0[k], c0[k + 1]);
    }
}

// ---------------- 地面 ----------------
static float lsx[MAXLAMP], lsy[MAXLAMP], lsig[MAXLAMP];
static int lvis[MAXLAMP], lnear[MAXLAMP], ln = 0;

static void draw_ground(void)
{
    int hy = (int)(G.horizon + 1);
    if (hy < 0) hy = 0;
    const uint32_t *tex0 = TEXM[0][0];
    float rt = G.rainT;
    int i, x, y;

    ln = 0;
    for (i = 0; i < G.nlamp; i++) {
        float sx, sy, dd;
        Lamp *L = &G.lamp[i];
        float dx = L->x - G.cx, dz = L->z - G.cz;
        float dist = sqrtf(dx * dx + dz * dz);
        if (dist > 15.0f || L->in < 0.3f) continue;
        float fw = dx * G.sn + dz * G.cs;
        if (fw < 1.0f) continue;
        if (!proj(L->x, 0.02f, L->z, &sx, &sy, &dd)) continue;
        lsx[i] = sx; lsy[i] = sy;
        lsig[i] = fmaxf(2.0f, G.focal * 0.05f / dd);
        lvis[i] = 1;
        if (ln < 10) lnear[ln++] = i;
    }

    for (y = hy; y < G.h; y++) {
        float dy = ((float)y + 0.5f - G.horizon) / G.focal;
        if (dy < 0.0012f) dy = 0.0012f;
        float t = G.eyeH / dy;
        if (t > 62.0f) t = 62.0f;

        // 世界坐标对 x 线性：wx = wx0 + dxs*x，wz = wz0 + dzs*x
        float wx0 = G.cx + t * G.sn - t * G.cs * (G.w * 0.5f) / G.focal;
        float wz0 = G.cz + t * G.cs + t * G.sn * (G.w * 0.5f) / G.focal;
        float dxs = t * G.cs / G.focal;
        float dzs = -t * G.sn / G.focal;

        float tpp = 8.0f * t / G.focal;
        int lv = 0;
        if (tpp > 1.5f) lv = 1;
        if (tpp > 3.1f) lv = 2;
        if (tpp > 6.5f) lv = 3;
        if (tpp > 14.0f) lv = 4;
        if (tpp > 30.0f) lv = 5;
        if (tpp > 60.0f) lv = 6;
        if (tpp > 120.0f) lv = 7;
        int sz = GW >> lv, msk = sz - 1;
        const uint32_t *tex = GTEX[lv];
        float gscale = (float)sz / 32.0f;

        int fi = (int)(t * 12.0f);
        if (fi < 0) fi = 0; if (fi > 599) fi = 599;
        float fog = G.fogTab[fi];
        float ifog = 1.0f - fog;

        uint32_t *row = G.col + (size_t)y * G.w;
        float *zrow = G.zb + (size_t)y * G.w;
        float zinv = 1.0f / t;
        float wx = wx0, wz = wz0;

        for (x = 0; x < G.w; ) {
            // 每 8 像素取一次地形材质：石板街 / 草地林地
            int cx = (int)wx, cz = (int)wz;
            if (cx < 0) cx = 0; if (cx >= G.terrW) cx = G.terrW - 1;
            if (cz < 0) cz = 0; if (cz >= G.terrH) cz = G.terrH - 1;
            const uint32_t *tt = (G.terr && G.terr[cz * G.terrW + cx]) ? GTEXB[lv] : tex;
            int xe = x + 4;
            if (xe > G.w) xe = G.w;
            for (; x < xe; x++) {
                int tx = ((int)(wx * gscale)) & msk;
                int ty = ((int)(wz * gscale)) & msk;
                uint32_t tc = tt[ty * sz + tx];
                int r = (int)((tc >> 16) & 255), gg = (int)((tc >> 8) & 255), b = (int)(tc & 255);

                if (G.lm) {
                    int ix = (int)((wx - G.lmx0) * G.lms);
                    int iz = (int)((wz - G.lmz0) * G.lms);
                    if (ix >= 0 && iz >= 0 && ix < G.lmW && iz < G.lmH) {
                        const uint8_t *p = G.lm + (iz * G.lmW + ix) * 3;
                        r += p[0]; gg += p[1]; b += p[2];
                    }
                }

                if (fog > 0.0001f) {
                    r = (int)(r * ifog + 37 * fog);
                    gg = (int)(gg * ifog + 43 * fog);
                    b = (int)(b * ifog + 60 * fog);
                }
                row[x] = pack(r, gg, b);
                zrow[x] = zinv;
                wx += dxs;
                wz += dzs;
            }
        }
    }
    G.ntris += 2;
}

// 湿地面反光：只扫每盏灯的窄条，避免整屏逐像素付代价
static void ground_streaks(void)
{
    int i, x, y;
    float rt = G.rainT;
    for (i = 0; i < ln; i++) {
        int li = lnear[i];
        float in = G.lamp[li].in;
        int y0 = (int)lsy[li];
        if (y0 < 0) y0 = 0;
        if (y0 >= G.h) continue;
        float sigmx = lsig[li] * (1.0f + (float)(G.h - y0) * 0.05f);
        int x0 = (int)(lsx[li] - 2.4f * sigmx) - 1;
        int x1 = (int)(lsx[li] + 2.4f * sigmx) + 1;
        if (x0 < 0) x0 = 0;
        if (x1 > G.w) x1 = G.w;
        if (x0 >= x1) continue;
        for (y = y0; y < G.h; y++) {
            float dv = (float)y - lsy[li];
            float sig = lsig[li] * (1.0f + dv * 0.05f);
            int w = (int)(sig * 2.4f);
            int xa = (int)lsx[li] - w, xb = (int)lsx[li] + w;
            if (xa < 0) xa = 0;
            if (xb > G.w) xb = G.w;
            if (xa < x0) xa = x0;
            if (xb > x1) xb = x1;
            int fd = (int)(dv * 0.9f);
            if (fd > 199) fd = 199;
            float fade = EXPT[fd];
            uint32_t *row = G.col + (size_t)y * G.w;
            for (x = xa; x < xb; x++) {
                float ax = ((float)x - lsx[li]) / sig;
                float a2 = ax * ax;
                int ci = (int)(a2 * 22.0f);
                if (ci > 199) continue;
                float k = EXPT[ci] * fade * in * 0.40f;
                // 波纹断续
                float wxp = G.cx + (float)x * 0.02f + rt * 0.4f + (float)y * 0.03f;
                k *= 0.72f + 0.28f * fsin(wxp * 9.0f);
                uint32_t c = row[x];
                int r = (int)((c >> 16) & 255) + (int)(255 * k);
                int g = (int)((c >> 8) & 255) + (int)(180 * k);
                int b = (int)(c & 255) + (int)(86 * k);
                row[x] = pack(r, g, b);
            }
        }
    }
}

// ---------------- 建筑 ----------------
static void wall_rect(float ax, float az, float dirx, float dirz, float nx, float nz,
                      float s0, float s1, float h0, float h1, int tex, float shade, int emissive,
                      float u0, float u1, float v0, float v1, float tscale)
{
    float px[4], py[4], pz[4], pu[4], pv[4];
    float off = emissive ? 0.035f : 0.0f;
    float ox = nx * off, oz = nz * off;
    px[0] = ax + dirx * s0 + ox; pz[0] = az + dirz * s0 + oz; py[0] = h0;
    px[1] = ax + dirx * s1 + ox; pz[1] = az + dirz * s1 + oz; py[1] = h0;
    px[2] = ax + dirx * s1 + ox; pz[2] = az + dirz * s1 + oz; py[2] = h1;
    px[3] = ax + dirx * s0 + ox; pz[3] = az + dirz * s0 + oz; py[3] = h1;
    pu[0] = u0; pu[1] = u1; pu[2] = u1; pu[3] = u0;
    pv[0] = v0; pv[1] = v0; pv[2] = v1; pv[3] = v1;
    quad_tex(px, py, pz, pu, pv, tex, shade, emissive, tscale);
}

static void draw_box(Box *bx)
{
    float dx0 = bx->x0 - G.cx, dz0 = bx->z0 - G.cz;
    float dx1 = bx->x1 - G.cx, dz1 = bx->z1 - G.cz;
    float dmax = fabsf(dx0) + fabsf(dz0);
    float dm2 = fabsf(dx1) + fabsf(dz1);
    if (dmax < dm2) dmax = dm2;
    if (dmax > 44.0f) return;

    float h = bx->h;
    int i;
    // style: 0 砖 / 1 灰泥 / 2 混凝土 / 3 塔楼 / 4 树 / 5 矮墙围挡 / 6 店铺
    int stl = bx->style;
    int baseTex = stl == 0 ? 1 : (stl == 1 ? 2 : (stl == 3 || stl == 6 ? 2 : 7));
    float tint = bx->tint;
    int litPct = bx->lit;

    float cxs[4], czs[4], dxs[4], dzs[4], nxs[4], nzs[4], lens[4];
    cxs[0] = bx->x0; czs[0] = bx->z0; dxs[0] = 1; dzs[0] = 0; nxs[0] = 0; nzs[0] = -1; lens[0] = bx->x1 - bx->x0;
    cxs[1] = bx->x1; czs[1] = bx->z0; dxs[1] = 0; dzs[1] = 1; nxs[1] = 1; nzs[1] = 0; lens[1] = bx->z1 - bx->z0;
    cxs[2] = bx->x1; czs[2] = bx->z1; dxs[2] = -1; dzs[2] = 0; nxs[2] = 0; nzs[2] = 1; lens[2] = bx->x1 - bx->x0;
    cxs[3] = bx->x0; czs[3] = bx->z1; dxs[3] = 0; dzs[3] = -1; nxs[3] = -1; nzs[3] = 0; lens[3] = bx->z1 - bx->z0;

    int isTree = (stl == 4);
    for (i = 0; i < 4; i++) {
        float L = lens[i];
        if (L < 0.02f) continue;
        float mx = cxs[i] + dxs[i] * L * 0.5f, mz = czs[i] + dzs[i] * L * 0.5f;
        float vx = G.cx - mx, vz = G.cz - mz;
        if (vx * nxs[i] + vz * nzs[i] <= 0.0f) continue;

        float shade = (0.62f + 0.10f * nzs[i] + 0.05f * fabsf(nxs[i])) * tint;
        float fdist = sqrtf(vx * vx + vz * vz);

        if (isTree) {
            // 树：三层树冠 + 细树干，远距离自动降级，避免满屏方块
            float h1 = h * 0.56f;
            float h2 = h * 0.80f;
            float i1 = L * 0.14f;
            float i2 = L * 0.30f;
            wall_rect(cxs[i], czs[i], dxs[i], dzs[i], nxs[i], nzs[i],
                      0, L, h * 0.30f, h1, 10, shade * 0.80f, 0, 0, L * 2.4f, h * 0.30f, h1, 128.0f);
            wall_rect(cxs[i], czs[i], dxs[i], dzs[i], nxs[i], nzs[i],
                      i1, L - i1, h1 - 0.03f, h2, 10, shade * 0.98f, 0, 0, L * 2.4f, h1, h2, 128.0f);
            if (fdist < 32.0f)
                wall_rect(cxs[i], czs[i], dxs[i], dzs[i], nxs[i], nzs[i],
                          i2, L - i2, h2 - 0.03f, h, 10, shade * 1.16f, 0, 0, L * 2.4f, h2, h, 128.0f);
            // 树干只在近处画
            if (fdist < 15.0f) {
                float tw2 = L * 0.11f;
                float tc = L * 0.5f;
                wall_rect(cxs[i], czs[i], dxs[i], dzs[i], nxs[i], nzs[i],
                          tc - tw2, tc + tw2, 0.0f, h * 0.32f, 11, shade * 0.74f, 0, 0, 1, 0, 1, 64.0f);
            }
            continue;
        }

        float wy0 = stl == 3 ? 0.95f : (stl == 5 ? 0.0f : (stl == 6 ? 2.34f : 0.62f));
        if (wy0 > h - 0.15f) wy0 = 0.0f;

        // 墙体
        wall_rect(cxs[i], czs[i], dxs[i], dzs[i], nxs[i], nzs[i],
                  0, L, wy0, h, baseTex, shade, 0, 0, L, wy0, h, 128.0f);
        if (fdist > 26.0f) continue;      // 远处只剩墙体
        if (stl == 5) continue;           // 围挡没有门窗

        // 店面 / 大堂
        if (stl == 6) {
            // 店铺：暗门槛 + 一整片亮橱窗（带窗棂）+ 上面一条招牌
            float gy0 = 0.46f, gy1 = wy0 - 0.52f, sy0 = wy0 - 0.46f, sy1 = wy0 - 0.10f;
            wall_rect(cxs[i], czs[i], dxs[i], dzs[i], nxs[i], nzs[i],
                      0.04f, L - 0.04f, 0.0f, gy0, 7, shade * 0.62f, 0, 0, L, 0, 1, 128.0f);
            wall_rect(cxs[i], czs[i], dxs[i], dzs[i], nxs[i], nzs[i],
                      0.06f, L - 0.06f, gy0, gy1, 5, 0.96f, 1, 0, (L - 0.12f) * 0.95f, 0, 1, 96.0f);
            wall_rect(cxs[i], czs[i], dxs[i], dzs[i], nxs[i], nzs[i],
                      0.06f, L - 0.06f, sy0, sy1, 9, 1.10f, 1, 0, (L - 0.12f) * 1.4f, 0, 1, 96.0f);
        } else if (wy0 > 0.05f) {
            int shopTex = (hsh((uint32_t)((int)(mx * 13) * 31 + (int)(mz * 17))) & 1) ? 3 : 4;
            wall_rect(cxs[i], czs[i], dxs[i], dzs[i], nxs[i], nzs[i],
                      0, L, 0.0f, wy0, shopTex, shade * 1.04f, 0, 0, L * 1.6f, 0, 1.0f, 128.0f);
        }

        // 窗：楼层按楼高均分，塔楼也能从上亮到下
        float usable = h - wy0 - 0.10f;
        int floors = (int)(usable / 1.75f);
        if (floors < 1) floors = 1;
        if (floors > 12) floors = 12;
        float fh = usable / (float)floors;
        float winH = fh * 0.50f;
        if (winH > 0.92f) winH = 0.92f;
        if (winH < 0.34f) winH = 0.34f;
        int fi, wi;
        for (fi = 0; fi < floors; fi++) {
            float yb = wy0 + 0.05f + fi * fh;
            float yt = yb + winH;
            if (yt > h - 0.03f) break;
            int cols = (int)((L - 0.30f) / 1.00f);
            if (cols < 1) cols = 1;
            if (cols > 8) cols = 8;
            float span = cols * 1.00f;
            float s0 = (L - span) * 0.5f + 0.20f;
            for (wi = 0; wi < cols; wi++) {
                float a0 = s0 + wi * 1.00f;
                float a1 = a0 + 0.62f;
                uint32_t seed = hsh((uint32_t)((int)(mx * 37) * 7919 + (int)(mz * 41) * 104729 + fi * 131 + wi * 17));
                int on = (int)(seed & 255) < litPct;
                wall_rect(cxs[i], czs[i], dxs[i], dzs[i], nxs[i], nzs[i],
                          a0, a1, yb, yt, on ? 5 : 6, on ? 1.0f : 0.9f, on ? 1 : 0, 0, 1, 0, 1, 320.0f);
            }
        }
        // 招牌（塔楼不挂小招牌，改在腰部一条灯带）
        if (stl == 3) {
            if (h > 3.0f)
                wall_rect(cxs[i], czs[i], dxs[i], dzs[i], nxs[i], nzs[i],
                          L * 0.08f, L * 0.92f, wy0 + 0.02f, wy0 + 0.10f, 9, 1.0f, 1, 0, L, 0, 1, 160.0f);
        } else if (h > 1.05f) {
            // 招牌只挂在部分店面，位置长短随机——全都挂就成了一条灯带
            uint32_t ss = hsh((uint32_t)((int)(mx * 53) * 2654435761u + (int)(mz * 59) * 40503u));
            if ((ss & 7) < 5) {
                float sy = 0.52f + (float)((ss >> 24) & 7) * 0.022f;
                float a0 = 0.10f + (float)((ss >> 16) & 7) * 0.07f;
                float a1 = L - 0.10f - (float)((ss >> 20) & 7) * 0.07f;
                if (a1 - a0 > 0.7f)
                    wall_rect(cxs[i], czs[i], dxs[i], dzs[i], nxs[i], nzs[i],
                              a0, a1, sy, sy + 0.14f, 9, 0.82f + (float)((ss >> 9) & 31) / 31.0f * 0.18f, 1,
                              0, (a1 - a0) * 2.0f, 0, 1, 128.0f);
            }
        }
    }
}

// ---------------- 天空 ----------------
// 一片被城灯从下往上照亮的雨云穹顶。抬头时看到的是云，不是黑屏。
#define CLW 128
static uint8_t CLOUD[CLW * CLW];

static float vnoise2(float x, float y, int per)
{
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float fx = x - (float)ix, fy = y - (float)iy;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    // 周期性取址，保证贴图无缝
    int x0 = ix % per; if (x0 < 0) x0 += per;
    int y0 = iy % per; if (y0 < 0) y0 += per;
    int x1 = (x0 + 1) % per, y1 = (y0 + 1) % per;
    float a = hf((uint32_t)(x0 * 374761393 + y0 * 668265263 + 7));
    float b = hf((uint32_t)(x1 * 374761393 + y0 * 668265263 + 7));
    float c = hf((uint32_t)(x0 * 374761393 + y1 * 668265263 + 7));
    float d = hf((uint32_t)(x1 * 374761393 + y1 * 668265263 + 7));
    float tp = a + (b - a) * fx, bt = c + (d - c) * fx;
    return tp + (bt - tp) * fy;
}

static void build_clouds(void)
{
    int y, x, o;
    for (y = 0; y < CLW; y++)
        for (x = 0; x < CLW; x++) {
            float fx = (float)x / CLW, fy = (float)y / CLW;
            float a = 0.0f, amp = 1.0f, tot = 0.0f;
            int f = 2;
            for (o = 0; o < 6; o++) {
                a += vnoise2(fx * (float)f, fy * (float)f, f) * amp;
                tot += amp;
                amp *= 0.52f;
                f *= 2;
            }
            float v = a / tot;
            v = (v - 0.30f) * 1.85f;
            if (v < 0) v = 0; if (v > 1) v = 1;
            v = v * v * (3.0f - 2.0f * v);
            CLOUD[y * CLW + x] = (uint8_t)(int)(v * 255.0f);
        }
}

static void draw_sky(void)
{
    int y, x;
    float horizon = G.horizon;
    int ymax = (int)horizon + 1;
    if (ymax > G.h) ymax = G.h;
    if (ymax <= 0) return;
    const float HC = 30.0f;        // 云层高度（世界单位）
    const float KTE = 1.6f;        // 世界单位 → 云图索引
    float cp = cosf(G.pitch), sp = sinf(G.pitch);
    float sn = G.sn, cs = G.cs;
    float driftU = G.rainT * 0.55f, driftV = G.rainT * 0.30f;
    float halfw = (float)G.w * 0.5f;
    float halfh = (float)G.h * 0.5f;
    for (y = 0; y < ymax; y++) {
        // 屏幕上方为正的仰角分量
        float syy = (halfh - ((float)y + 0.5f)) / G.focal;
        float rayY = sp + syy * cp;
        float g = expf(-(rayY < 0.0f ? 0.0f : rayY) * 1.05f);   // 城市辉光：贴地平线最亮
        float cfa = (rayY - 0.03f) / 0.19f;                     // 贴近地平线让云化在雾里
        if (cfa > 1.0f) cfa = 1.0f;
        if (cfa < 0.0f) cfa = 0.0f;
        cfa = cfa * cfa * (3.0f - 2.0f * cfa);
        float base_r = 5.0f + 34.0f * g;
        float base_g = 6.0f + 38.0f * g;
        float base_b = 12.0f + 48.0f * g;
        uint32_t *row = G.col + (size_t)y * G.w;
        float *zrow = G.zb + (size_t)y * G.w;

        if (rayY < 0.02f) {                    // 视线上扬不足：纯渐变
            uint32_t c = pack((int)base_r, (int)base_g, (int)base_b);
            for (x = 0; x < G.w; x++) { row[x] = c; zrow[x] = 0.0f; }
            continue;
        }
        float t = HC / rayY;                   // 视线与云层平面的交点距离
        float bx = sn * (cp - syy * sp);
        float bz = cs * (cp - syy * sp);
        float u = (t * bx - t * cs * halfw / G.focal) * KTE + driftU;
        float v = (t * bz + t * sn * halfw / G.focal) * KTE + driftV;
        float du = t * cs / G.focal * KTE;
        float dv = -t * sn / G.focal * KTE;
        float kk = (22.0f + 90.0f * g) * cfa;
        for (x = 0; x < G.w; x++) {
            int iu = (int)u, iv = (int)v;
            float cl = (float)CLOUD[(iv & (CLW - 1)) * CLW + (iu & (CLW - 1))] * 0.00392157f;
            float k = (0.50f * cl + 0.90f * cl * cl) * kk;
            row[x] = pack((int)(base_r + k * 1.14f), (int)(base_g + k * 1.00f), (int)(base_b + k * 0.86f));
            zrow[x] = 0.0f;
            u += du;
            v += dv;
        }
    }
}

// ---------------- 路灯（灯杆 + 灯头 + 光晕） ----------------
static void draw_lamps(void)
{
    int i;
    for (i = 0; i < G.nlamp; i++) {
        Lamp *L = &G.lamp[i];
        float sx, sy, dd;
        if (!proj(L->x, L->y, L->z, &sx, &sy, &dd)) continue;
        if (dd > 26.0f) continue;

        // 灯杆
        float pw = 0.045f;
        float px[4], py[4], pz[4], pu[4], pv[4];
        px[0] = L->x - pw; px[1] = L->x + pw; px[2] = L->x + pw; px[3] = L->x - pw;
        pz[0] = L->z; pz[1] = L->z; pz[2] = L->z; pz[3] = L->z;
        py[0] = 0.0f; py[1] = 0.0f; py[2] = L->y; py[3] = L->y;
        pu[0] = 0; pu[1] = 0.1f; pu[2] = 0.1f; pu[3] = 0;
        pv[0] = 0; pv[1] = 0; pv[2] = L->y * 2; pv[3] = L->y * 2;
        quad_tex(px, py, pz, pu, pv, 7, 0.34f, 0, 128.0f);

        float rr = G.focal * (0.30f * L->in) / dd;
        if (rr < 0.5f) rr = 0.5f;
        int x0 = (int)(sx - rr * 4), x1 = (int)(sx + rr * 4);
        int y0 = (int)(sy - rr * 4), y1 = (int)(sy + rr * 4);
        if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
        if (x1 > G.w) x1 = G.w; if (y1 > G.h) y1 = G.h;
        float iw = 1.0f / dd;
        int x, y;
        for (y = y0; y < y1; y++)
            for (x = x0; x < x1; x++) {
                size_t idx = (size_t)y * G.w + x;
                if (iw <= G.zb[idx]) continue;
                float ax = ((float)x - sx) / rr, ay = ((float)y - sy) / rr;
                float r2 = ax * ax + ay * ay;
                if (r2 > 16.0f) continue;
                float k = 1.0f / (1.0f + r2 * 2.6f);
                k = k * k * L->in * 0.75f;
                uint32_t c = G.col[idx];
                G.col[idx] = pack((int)((c >> 16) & 255) + (int)(255 * k),
                                  (int)((c >> 8) & 255) + (int)(192 * k),
                                  (int)(c & 255) + (int)(108 * k));
            }
    }
}

// ---------------- 会发光的小东西（拾取点） ----------------
#define MAXGLOW 24
static float gl_x[MAXGLOW], gl_y[MAXGLOW], gl_z[MAXGLOW];
static float gl_s[MAXGLOW], gl_r[MAXGLOW], gl_g[MAXGLOW], gl_b[MAXGLOW];
static int gl_n = 0;

EXPORT void r3_glow_clear(void)
{
    gl_n = 0;
}

EXPORT void r3_glow(double x, double y, double z, double size, double r, double g, double b)
{
    if (gl_n >= MAXGLOW) return;
    gl_x[gl_n] = (float)x; gl_y[gl_n] = (float)y; gl_z[gl_n] = (float)z;
    gl_s[gl_n] = (float)size;
    gl_r[gl_n] = (float)r; gl_g[gl_n] = (float)g; gl_b[gl_n] = (float)b;
    gl_n++;
}

static void draw_glows(void)
{
    int i;
    for (i = 0; i < gl_n; i++) {
        float sx, sy, dd;
        if (!proj(gl_x[i], gl_y[i], gl_z[i], &sx, &sy, &dd)) continue;
        if (dd > 42.0f) continue;
        float rr = G.focal * gl_s[i] / dd;
        if (rr < 1.0f) rr = 1.0f;
        // 光晕：比原先收紧（3.2 倍半径 + 更陡衰减），不再像天上一轮太阳
        int x0 = (int)(sx - rr * 3.2f), x1 = (int)(sx + rr * 3.2f);
        int y0 = (int)(sy - rr * 3.2f), y1 = (int)(sy + rr * 3.2f);
        if (x0 < 0) x0 = 0; if (y0 < 0) y0 = 0;
        if (x1 > G.w) x1 = G.w; if (y1 > G.h) y1 = G.h;
        float iw = 1.0f / dd;
        int x, y;
        for (y = y0; y < y1; y++)
            for (x = x0; x < x1; x++) {
                size_t o = (size_t)y * G.w + x;
                if (iw <= G.zb[o]) continue;
                float ax = ((float)x - sx) / rr, ay = ((float)y - sy) / rr;
                float r2 = ax * ax + ay * ay;
                if (r2 > 10.5f) continue;
                float k = 1.0f / (1.0f + r2 * 3.0f);
                k = k * k * 0.92f;
                uint32_t c = G.col[o];
                G.col[o] = pack((int)((c >> 16) & 255) + (int)(255 * k * gl_r[i]),
                                (int)((c >> 8) & 255) + (int)(255 * k * gl_g[i]),
                                (int)(c & 255) + (int)(255 * k * gl_b[i]));
            }
        // 实心核：让它在远处也是一个"物件"，不是一团雾
        float rc = rr * 0.26f;
        if (rc < 2.0f) rc = 2.0f;
        if (rc > 16.0f) rc = 16.0f;
        int cx0 = (int)(sx - rc - 1), cx1 = (int)(sx + rc + 1);
        int cy0 = (int)(sy - rc - 1), cy1 = (int)(sy + rc + 1);
        if (cx0 < 0) cx0 = 0; if (cy0 < 0) cy0 = 0;
        if (cx1 > G.w) cx1 = G.w; if (cy1 > G.h) cy1 = G.h;
        for (y = cy0; y < cy1; y++)
            for (x = cx0; x < cx1; x++) {
                size_t o = (size_t)y * G.w + x;
                if (iw <= G.zb[o]) continue;
                float ax = ((float)x - sx) / rc, ay = ((float)y - sy) / rc;
                float r2 = ax * ax + ay * ay;
                if (r2 > 1.0f) continue;
                float k = 1.0f - r2 * 0.55f;
                uint32_t c = G.col[o];
                G.col[o] = pack((int)((c >> 16) & 255) + (int)(232 * k * gl_r[i]),
                                (int)((c >> 8) & 255) + (int)(206 * k * gl_g[i]),
                                (int)(c & 255) + (int)(132 * k * gl_b[i]));
            }
    }
}

// ---------------- 远处信标：一道竖直光柱（排队，跟光晕一起在帧末画） ----------------
#define MAXPIL 4
static float pi_x[MAXPIL], pi_y0[MAXPIL], pi_y1[MAXPIL], pi_z[MAXPIL];
static float pi_w[MAXPIL], pi_r[MAXPIL], pi_g[MAXPIL], pi_b[MAXPIL];
static int pi_n = 0;

EXPORT void r3_pillar(double x, double y0, double y1, double z,
                      double halfw, double r, double g, double b)
{
    if (pi_n >= MAXPIL) return;
    pi_x[pi_n] = (float)x; pi_y0[pi_n] = (float)y0; pi_y1[pi_n] = (float)y1;
    pi_z[pi_n] = (float)z; pi_w[pi_n] = (float)halfw;
    pi_r[pi_n] = (float)r; pi_g[pi_n] = (float)g; pi_b[pi_n] = (float)b;
    pi_n++;
}

static void draw_pillars(void)
{
    int i;
    for (i = 0; i < pi_n; i++) {
        float sy0, sy1, d0, d1, sx0 = 0, sx1 = 0;
        if (!proj(pi_x[i], pi_y0[i], pi_z[i], &sx0, &sy0, &d0)) continue;
        if (!proj(pi_x[i], pi_y1[i], pi_z[i], &sx1, &sy1, &d1)) continue;
        if (d0 < 0.8f || d1 < 0.8f || d0 > 220.0f) continue;
        int yt = (int)sy1, yb = (int)sy0;
        if (yt > yb) { int t = yt; yt = yb; yb = t; }
        if (yt < 0) yt = 0;
        if (yb > G.h) yb = G.h;
        float ih0 = 1.0f / d0, ih1 = 1.0f / d1;
        int y;
        for (y = yt; y < yb; y++) {
            float t = ((float)y - sy1) / (sy0 - sy1);
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            float dd = 1.0f / (ih1 + (ih0 - ih1) * t);
            float wpp = G.focal * pi_w[i] / dd;
            if (wpp < 0.8f) wpp = 0.8f;
            float ccx = sx1 + (sx0 - sx1) * t;
            float iw = 1.0f / dd;
            float va = 1.0f - t;
            va = va * va * 0.95f;
            if (va < 0.01f) continue;
            int xa = (int)(ccx - wpp * 2.2f), xb = (int)(ccx + wpp * 2.2f);
            if (xa < 0) xa = 0;
            if (xb > G.w) xb = G.w;
            int x;
            for (x = xa; x < xb; x++) {
                size_t o = (size_t)y * G.w + x;
                if (iw <= G.zb[o]) continue;
                float ax = ((float)x - ccx) / wpp;
                float k = 1.0f / (1.0f + ax * ax * 3.0f);
                k = k * k * va;
                if (k < 0.004f) continue;
                uint32_t c = G.col[o];
                G.col[o] = pack((int)((c >> 16) & 255) + (int)(255 * k * pi_r[i]),
                                (int)((c >> 8) & 255) + (int)(255 * k * pi_g[i]),
                                (int)(c & 255) + (int)(255 * k * pi_b[i]));
            }
        }
    }
    pi_n = 0;
}

// ---------------- 雨 ----------------
static void draw_rain(void)
{
    int n = (int)G.rainD;
    int i;
    if (n <= 0) return;
    if (n > 1400) n = 1400;
    for (i = 0; i < n; i++) {
        uint32_t h1 = hsh((uint32_t)(i * 9781 + 1));
        uint32_t h2 = hsh((uint32_t)(i * 6151 + 7));
        uint32_t h3 = hsh((uint32_t)(i * 3571 + 13));
        float rx = ((float)(h1 & 0xffff) / 65535.0f - 0.5f) * 26.0f;
        float rz = ((float)(h2 & 0xffff) / 65535.0f) * 34.0f + 0.5f;
        float sp = 12.0f + (float)(h3 & 255) / 255.0f * 12.0f;
        float py = 4.2f - fmodf(G.rainT * sp + (float)((h3 >> 8) & 255) / 255.0f * 8.0f, 8.0f);
        float zc = rz;
        float sx = G.w * 0.5f + G.focal * rx / zc;
        float sy = G.horizon - G.focal * (py - G.eyeH) / zc;
        float len = G.focal * 0.42f / zc;
        if (len < 1.2f) len = 1.2f;
        int px = (int)sx, py0 = (int)sy;
        int steps = (int)len;
        if (steps > 26) steps = 26;
        float iw = 1.0f / zc;
        float alpha = 0.26f + 0.22f * (float)(h1 & 63) / 63.0f;
        if (zc > 14.0f) alpha *= 0.55f;
        int k;
        for (k = 0; k < steps; k++) {
            int yy = py0 + k;
            int xx = px + (k * 22) / 100;
            if (xx < 0 || xx >= G.w || yy < 0 || yy >= G.h) continue;
            size_t idx = (size_t)yy * G.w + xx;
            if (iw <= G.zb[idx]) continue;
            uint32_t c = G.col[idx];
            float a = alpha * (1.0f - (float)k / (float)steps);
            G.col[idx] = pack((int)(((c >> 16) & 255) * (1 - a) + 168 * a),
                              (int)(((c >> 8) & 255) * (1 - a) + 184 * a),
                              (int)((c & 255) * (1 - a) + 205 * a));
        }
    }
}

static void post_effect(void)
{
    // 暗角：可分离 + 全定点。每像素只有一次减法、三次乘移位，没有浮点转换。
    int y, x;
    float cxp = (float)G.w * 0.5f, cyp = (float)G.h * 0.5f;
    float inv = 256.0f * 0.50f / (cxp * cxp + cyp * cyp);
    for (y = 0; y < G.h; y++) {
        float dy = (float)y - cyp;
        int rowb = 256 - (int)(dy * dy * inv);
        const int *vq = G.vigQ;
        uint32_t *row = G.col + (size_t)y * G.w;
        for (x = 0; x < G.w; x++) {
            uint32_t c = row[x];
            int k = rowb - vq[x];
            row[x] = pack((int)(((c >> 16) & 255) * k) >> 8,
                          (int)(((c >> 8) & 255) * k) >> 8,
                          (int)((c & 255) * k) >> 8);
        }
    }
}

// ---------------- 烘焙光照 ----------------
EXPORT void r3_bake(double x0, double z0, double x1, double z1)
{
    if (!G.ok) return;
    float pad = 1.0f;
    G.lmx0 = (float)fmin(x0, x1) - pad;
    G.lmz0 = (float)fmin(z0, z1) - pad;
    float wspan = (float)(fabs(x1 - x0) + pad * 2);
    float zspan = (float)(fabs(z1 - z0) + pad * 2);
    G.lms = 4.0f;
    G.lmW = (int)(wspan * G.lms) + 1;
    G.lmH = (int)(zspan * G.lms) + 1;
    if (G.lmW > 2000) G.lmW = 2000;
    if (G.lmH > 2000) G.lmH = 2000;
    if (G.lm) free(G.lm);
    G.lm = (uint8_t *)calloc((size_t)G.lmW * G.lmH * 3, 1);
    if (!G.lm) return;
    int iz, ix, k;
    for (iz = 0; iz < G.lmH; iz++) {
        float wz = G.lmz0 + ((float)iz + 0.5f) / G.lms;
        for (ix = 0; ix < G.lmW; ix++) {
            float wx = G.lmx0 + ((float)ix + 0.5f) / G.lms;
            float ar = 0, ag = 0, ab = 0;
            for (k = 0; k < G.nlamp; k++) {
                Lamp *L = &G.lamp[k];
                float dx = wx - L->x, dz = wz - L->z;
                float d2 = dx * dx + dz * dz + L->y * L->y * 0.55f;
                float rr = 1.7f * L->in;
                float att = (rr * rr) / (rr * rr + d2 * 1.15f);
                float e = att * L->in;
                ar += e; ag += e * 0.60f; ab += e * 0.26f;
            }
            uint8_t *p = G.lm + ((size_t)iz * G.lmW + ix) * 3;
            // 冷色天光打底，暖灯池压在上面
            p[0] = (uint8_t)clampi((int)(7.0f + ar * 74.0f), 0, 255);
            p[1] = (uint8_t)clampi((int)(11.0f + ag * 74.0f), 0, 255);
            p[2] = (uint8_t)clampi((int)(20.0f + ab * 74.0f), 0, 255);
        }
    }
}

// ---------------- 接口 ----------------
EXPORT int r3_init(int w, int h)
{
    if (w <= 0 || h <= 0) return 0;
    if (w > MAXW) w = MAXW;
    if (h > MAXH) h = MAXH;
    memset(&G, 0, sizeof(G));
    G.w = w; G.h = h;
    G.col = (uint32_t *)malloc((size_t)w * h * 4);
    G.zb = (float *)malloc((size_t)w * h * 4);
    G.vigQ = (int *)malloc((size_t)w * 4);
    if (!G.col || !G.zb || !G.vigQ) return 0;

    int i;
    for (i = 0; i <= 256; i++) SINT[i] = sinf((float)i * 6.2831853f / 256.0f);
    for (i = 0; i < 200; i++) EXPT[i] = expf(-(float)i * 0.045f);
    build_textures();
    build_clouds();

    for (i = 0; i < 600; i++) {
        float z = (float)i / 12.0f;
        float f = 1.0f - expf(-z * 0.044f);
        if (f > 0.92f) f = 0.92f;
        G.fogTab[i] = f;
        G.fogQ1[i] = (int)(f * 256.0f);
        G.fogQ2[i] = (int)(f * 128.0f);
    }
    float cxp = (float)w * 0.5f, cyp = (float)h * 0.5f;
    float maxr2 = cxp * cxp + cyp * cyp;
    int x;
    for (x = 0; x < w; x++) {
        float dx = (float)x - cxp;
        G.vigQ[x] = (int)(0.50f * (dx * dx / maxr2) * 256.0f);
    }
    

    G.rainD = 600;
    G.eyeH = 0.62f;
    G.fov = 1.05f;
    G.focal = (float)w * 0.5f / tanf(G.fov * 0.5f);
    G.horizon = (float)h * 0.5f;

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    HDC screen = GetDC(NULL);
    G.memdc = CreateCompatibleDC(screen);
    G.dib = CreateDIBSection(screen, &bmi, DIB_RGB_COLORS, &G.bits, NULL, 0);
    SelectObject(G.memdc, G.dib);
    ReleaseDC(NULL, screen);
    if (!G.dib) return 0;
    G.ok = 1;
    return 1;
}

EXPORT void r3_step(int s)
{
    if (s < 1) s = 1;
    if (s > 2) s = 2;
    g_want = s;
    g_step = s;
}

EXPORT void r3_free(void)
{
    if (G.dib) { DeleteObject(G.dib); G.dib = NULL; }
    if (G.memdc) { DeleteDC(G.memdc); G.memdc = NULL; }
    if (G.col) { free(G.col); G.col = NULL; }
    if (G.zb) { free(G.zb); G.zb = NULL; }
    if (G.vigQ) { free(G.vigQ); G.vigQ = NULL; }
    if (G.lm) { free(G.lm); G.lm = NULL; }
    if (G.terr) { free(G.terr); G.terr = NULL; }
    G.ok = 0;
}

EXPORT void r3_city_reset(void) { G.nbox = 0; G.nlamp = 0; }

EXPORT void r3_addbox(double x0, double z0, double x1, double z1, double h, double style,
                      double tint, double lit)
{
    if (G.nbox >= MAXBOX) return;
    Box *b = &G.box[G.nbox++];
    b->x0 = (float)fmin(x0, x1); b->x1 = (float)fmax(x0, x1);
    b->z0 = (float)fmin(z0, z1); b->z1 = (float)fmax(z0, z1);
    b->h = (float)h;
    b->style = (int)style;
    b->tint = (float)tint;
    b->lit = (int)lit;
}

EXPORT void r3_addlamp(double x, double y, double z, double inten)
{
    if (G.nlamp >= MAXLAMP) return;
    Lamp *L = &G.lamp[G.nlamp++];
    L->x = (float)x; L->y = (float)y; L->z = (float)z; L->in = (float)inten;
}

// ---------------- 室内一个房间（四壁 + 地板 + 天花） ----------------
static int G_rmOn = 0;
static float G_rx0 = 0, G_rz0 = 0, G_rx1 = 0, G_rz1 = 0, G_ry0 = 0, G_ry1 = 0;
static int G_rst = 0;

static void room_wall(float ax, float az, float bx, float bz, float y0, float y1, int tex, float sh)
{
    float px[4], py[4], pz[4], pu[4], pv[4];
    float len = sqrtf((bx - ax) * (bx - ax) + (bz - az) * (bz - az));
    px[0] = ax; px[1] = bx; px[2] = bx; px[3] = ax;
    pz[0] = az; pz[1] = bz; pz[2] = bz; pz[3] = az;
    py[0] = y0; py[1] = y0; py[2] = y1; py[3] = y1;
    pu[0] = 0; pu[1] = len * 0.62f; pu[2] = len * 0.62f; pu[3] = 0;
    pv[0] = y0 * 0.62f; pv[1] = y0 * 0.62f; pv[2] = y1 * 0.62f; pv[3] = y1 * 0.62f;
    quad_tex(px, py, pz, pu, pv, tex, sh, 0, 128.0f);
}

static void room_box(float cx, float cz, float hw, float hd, float y0, float y1, int tex, float sh)
{
    float x0 = cx - hw, x1 = cx + hw, z0 = cz - hd, z1 = cz + hd;
    float px[4], py[4], pz[4], pu[4], pv[4];
    px[0] = x0; px[1] = x1; px[2] = x1; px[3] = x0;
    pz[0] = z0; pz[1] = z0; pz[2] = z1; pz[3] = z1;
    pu[0] = x0 * 3; pu[1] = x1 * 3; pu[2] = x1 * 3; pu[3] = x0 * 3;
    pv[0] = z0 * 3; pv[1] = z0 * 3; pv[2] = z1 * 3; pv[3] = z1 * 3;
    py[0] = y1; py[1] = y1; py[2] = y1; py[3] = y1;
    quad_tex(px, py, pz, pu, pv, tex, sh, 0, 64.0f);
    room_wall(x0, z0, x1, z0, y0, y1, tex, sh * 0.85f);
    room_wall(x1, z0, x1, z1, y0, y1, tex, sh * 0.85f);
    room_wall(x1, z1, x0, z1, y0, y1, tex, sh * 0.85f);
    room_wall(x0, z1, x0, z0, y0, y1, tex, sh * 0.85f);
}

static void draw_room(void)
{
    float x0 = G_rx0, z0 = G_rz0, x1 = G_rx1, z1 = G_rz1;
    float y0 = G_ry0, y1 = G_ry1;
    float px[4], py[4], pz[4], pu[4], pv[4];
    int wall = (G_rst == 0) ? 1 : 2;
    float cxw = (x0 + x1) * 0.5f, czw = (z0 + z1) * 0.5f;
    int fl = (int)(y0 / 2.70f + 0.01f);

    // 地板：木地板，偏暖
    px[0] = x0; px[1] = x1; px[2] = x1; px[3] = x0;
    pz[0] = z0; pz[1] = z0; pz[2] = z1; pz[3] = z1;
    pu[0] = x0 * 0.55f; pu[1] = x1 * 0.55f; pu[2] = x1 * 0.55f; pu[3] = x0 * 0.55f;
    pv[0] = z0 * 0.55f; pv[1] = z0 * 0.55f; pv[2] = z1 * 0.55f; pv[3] = z1 * 0.55f;
    py[0] = y0; py[1] = y0; py[2] = y0; py[3] = y0;
    g_rk = 1.16f; g_gk = 1.02f; g_bk = 0.86f;
    quad_tex(px, py, pz, pu, pv, 3, 1.55f, 0, 96.0f);
    // 天花：暗、偏冷
    py[0] = y1; py[1] = y1; py[2] = y1; py[3] = y1;
    g_rk = 1.00f; g_gk = 0.98f; g_bk = 1.06f;
    quad_tex(px, py, pz, pu, pv, 4, 0.62f, 0, 96.0f);

    // 三面墙（店铺里偏暖偏旧一点）
    if (G_rst == 6) { g_rk = 1.12f; g_gk = 0.99f; g_bk = 0.84f; }
    else { g_rk = 1.06f; g_gk = 1.00f; g_bk = 0.94f; }
    room_wall(x0, z0, x1, z0, y0, y1, wall, 1.75f);
    room_wall(x1, z1, x0, z1, y0, y1, wall, 1.75f);
    room_wall(x0, z1, x0, z0, y0, y1, wall, 1.45f);

    // 东墙留一个窗洞，窗外是冷蓝的雨夜
    {
        float wz0 = czw - 0.78f, wz1 = czw + 0.78f;
        float ys = y0 + 0.95f, yh = y0 + 2.25f;
        if (yh > y1 - 0.2f) yh = y1 - 0.2f;
        room_wall(x1, z0, x1, z1, y0, ys, wall, 1.45f);
        room_wall(x1, z0, x1, z1, yh, y1, wall, 1.45f);
        room_wall(x1, z0, x1, wz0, ys, yh, wall, 1.45f);
        room_wall(x1, wz1, x1, z1, ys, yh, wall, 1.45f);

        px[0] = x1 - 0.02f; px[1] = x1 - 0.02f; px[2] = x1 - 0.02f; px[3] = x1 - 0.02f;
        pz[0] = wz0; pz[1] = wz1; pz[2] = wz1; pz[3] = wz0;
        py[0] = ys; py[1] = ys; py[2] = yh; py[3] = yh;
        pu[0] = 0.0f; pu[1] = 1.0f; pu[2] = 1.0f; pu[3] = 0.0f;
        pv[0] = 1.0f; pv[1] = 1.0f; pv[2] = 0.0f; pv[3] = 0.0f;
        g_rk = 0.72f; g_gk = 0.86f; g_bk = 1.12f;
        quad_tex(px, py, pz, pu, pv, 6, 2.40f, 1, 48.0f);
        // 窗外：对面屋顶的暗影 + 街灯的暖光斑，让窗子像"外面"而不是一块蓝板
        px[0] = x1 - 0.03f; px[1] = x1 - 0.03f; px[2] = x1 - 0.03f; px[3] = x1 - 0.03f;
        pz[0] = wz0 + 0.10f; pz[1] = wz1 - 0.10f; pz[2] = wz1 - 0.10f; pz[3] = wz0 + 0.10f;
        py[0] = ys + 0.02f; py[1] = ys + 0.02f; py[2] = ys + 0.20f; py[3] = ys + 0.20f;
        pu[0] = 0; pu[1] = 1; pu[2] = 1; pu[3] = 0;
        pv[0] = 0; pv[1] = 0; pv[2] = 1; pv[3] = 1;
        g_rk = 0.42f; g_gk = 0.48f; g_bk = 0.66f;
        quad_tex(px, py, pz, pu, pv, 2, 0.95f, 0, 32.0f);
        pz[0] = wz0 + 0.30f; pz[1] = wz0 + 0.46f; pz[2] = wz0 + 0.46f; pz[3] = wz0 + 0.30f;
        py[0] = ys + 0.26f; py[1] = ys + 0.26f; py[2] = ys + 0.36f; py[3] = ys + 0.36f;
        g_rk = 1.45f; g_gk = 1.05f; g_bk = 0.52f;
        quad_tex(px, py, pz, pu, pv, 9, 3.10f, 1, 1.0f);
        pz[0] = wz1 - 0.50f; pz[1] = wz1 - 0.36f; pz[2] = wz1 - 0.36f; pz[3] = wz1 - 0.50f;
        py[0] = ys + 0.21f; py[1] = ys + 0.21f; py[2] = ys + 0.29f; py[3] = ys + 0.29f;
        g_rk = 1.10f; g_gk = 0.92f; g_bk = 0.62f;
        quad_tex(px, py, pz, pu, pv, 9, 2.20f, 1, 1.0f);
        g_rk = 1.00f; g_gk = 1.00f; g_bk = 1.00f;
    }

    // 吊灯：天花上一块暖光板 + 灯绳
    px[0] = cxw - 0.20f; px[1] = cxw + 0.20f; px[2] = cxw + 0.20f; px[3] = cxw - 0.20f;
    pz[0] = czw - 0.20f; pz[1] = czw - 0.20f; pz[2] = czw + 0.20f; pz[3] = czw + 0.20f;
    py[0] = py[1] = py[2] = py[3] = y1 - 0.05f;
    pu[0] = 0; pu[1] = 1; pu[2] = 1; pu[3] = 0;
    pv[0] = 0; pv[1] = 0; pv[2] = 1; pv[3] = 1;
    g_rk = 1.32f; g_gk = 1.00f; g_bk = 0.58f;
    quad_tex(px, py, pz, pu, pv, 9, 3.60f, 1, 48.0f);
    g_rk = 1.00f; g_gk = 1.00f; g_bk = 1.00f;
    room_box(cxw, czw, 0.02f, 0.02f, y1 - 0.34f, y1 - 0.05f, 7, 0.70f);

    if (G_rst == 6) {
        // 店铺：柜台（灰柜体 + 木台面）、柜后两层墙架、两侧墙架、货和暖光
        float hw = (x1 - x0) * 0.5f - 0.30f;
        if (hw > 1.05f) hw = 1.05f;
        if (hw < 0.55f) hw = 0.55f;
        float hd = (z1 - z0) * 0.5f;
        g_rk = 1.08f; g_gk = 1.00f; g_bk = 0.90f;
        room_box(cxw, z0 + 0.30f, hw, 0.16f, y0, y0 + 0.84f, 4, 1.00f);
        room_box(cxw, z0 + 0.30f, hw + 0.03f, 0.20f, y0 + 0.84f, y0 + 0.92f, 3, 1.55f);
        // 柜台后面的两层墙架
        g_rk = 1.16f; g_gk = 1.00f; g_bk = 0.86f;
        room_box(cxw, z0 + 0.10f, hw * 0.90f, 0.06f, y0 + 1.08f, y0 + 1.14f, 3, 1.35f);
        room_box(cxw, z0 + 0.10f, hw * 0.90f, 0.06f, y0 + 1.56f, y0 + 1.62f, 3, 1.35f);
        // 两侧墙上的货架
        room_box(x0 + 0.12f, czw, 0.06f, hd * 0.32f, y0 + 1.06f, y0 + 1.12f, 3, 1.30f);
        room_box(x1 - 0.12f, czw, 0.06f, hd * 0.32f, y0 + 1.06f, y0 + 1.12f, 3, 1.30f);
        // 架子上的货：暖光小罐，一间店看着就有东西卖
        g_rk = 1.40f; g_gk = 1.05f; g_bk = 0.52f;
        room_box(cxw - hw * 0.62f, z0 + 0.10f, 0.07f, 0.07f, y0 + 1.14f, y0 + 1.30f, 9, 1.9f);
        room_box(cxw - hw * 0.22f, z0 + 0.10f, 0.09f, 0.06f, y0 + 1.14f, y0 + 1.26f, 9, 1.7f);
        room_box(cxw + hw * 0.26f, z0 + 0.10f, 0.06f, 0.07f, y0 + 1.14f, y0 + 1.34f, 9, 1.8f);
        room_box(cxw + hw * 0.64f, z0 + 0.10f, 0.08f, 0.06f, y0 + 1.14f, y0 + 1.24f, 9, 1.6f);
        room_box(cxw - hw * 0.44f, z0 + 0.10f, 0.06f, 0.06f, y0 + 1.62f, y0 + 1.76f, 9, 1.8f);
        room_box(cxw + hw * 0.40f, z0 + 0.10f, 0.07f, 0.06f, y0 + 1.62f, y0 + 1.74f, 9, 1.7f);
        // 台面上摆三件
        g_rk = 1.36f; g_gk = 1.04f; g_bk = 0.54f;
        room_box(cxw - hw * 0.55f, z0 + 0.30f, 0.08f, 0.08f, y0 + 0.92f, y0 + 1.08f, 9, 1.9f);
        room_box(cxw + 0.02f, z0 + 0.30f, 0.12f, 0.07f, y0 + 0.92f, y0 + 1.00f, 9, 1.7f);
        room_box(cxw + hw * 0.52f, z0 + 0.30f, 0.07f, 0.08f, y0 + 0.92f, y0 + 1.14f, 9, 1.8f);
        // 两侧墙架上的货 + 墙脚木踢脚
        g_rk = 1.34f; g_gk = 1.03f; g_bk = 0.56f;
        room_box(x0 + 0.12f, czw - hd * 0.18f, 0.05f, 0.06f, y0 + 1.12f, y0 + 1.24f, 9, 1.7f);
        room_box(x0 + 0.12f, czw + hd * 0.16f, 0.05f, 0.07f, y0 + 1.12f, y0 + 1.26f, 9, 1.8f);
        room_box(x1 - 0.12f, czw - hd * 0.16f, 0.05f, 0.07f, y0 + 1.12f, y0 + 1.22f, 9, 1.7f);
        room_box(x1 - 0.12f, czw + hd * 0.18f, 0.05f, 0.06f, y0 + 1.12f, y0 + 1.26f, 9, 1.8f);
        g_rk = 1.06f; g_gk = 1.00f; g_bk = 0.88f;
        room_box(cxw, z0 + 0.06f, (x1 - x0) * 0.5f, 0.05f, y0, y0 + 0.13f, 3, 0.95f);
        room_box(cxw, z1 - 0.06f, (x1 - x0) * 0.5f, 0.05f, y0, y0 + 0.13f, 3, 0.95f);
        room_box(x0 + 0.06f, czw, 0.05f, (z1 - z0) * 0.5f, y0, y0 + 0.13f, 3, 0.95f);
        room_box(x1 - 0.06f, czw, 0.05f, (z1 - z0) * 0.5f, y0, y0 + 0.13f, 3, 0.95f);
        g_rk = 1.00f; g_gk = 1.00f; g_bk = 1.00f;
    } else {
    // 家具：木色，全部靠东侧摆，别挡住从西边进屋的落点
    g_rk = 1.18f; g_gk = 1.00f; g_bk = 0.82f;
    float fx = x1 - 0.95f;
    if (fl % 3 == 0) {
        room_box(fx, czw - 0.85f, 0.46f, 0.40f, y0, y0 + 0.70f, 3, 1.45f);
        room_box(fx, czw - 0.85f, 0.05f, 0.05f, y0, y0 + 0.70f, 3, 1.00f);
        room_box(fx + 0.25f, czw + 0.85f, 0.30f, 0.30f, y0, y0 + 0.52f, 3, 1.20f);
    } else if (fl % 3 == 1) {
        room_box(fx, z0 + 1.15f, 0.62f, 1.00f, y0, y0 + 0.40f, 3, 1.55f);
        room_box(fx + 0.35f, z1 - 0.75f, 0.28f, 0.28f, y0, y0 + 0.46f, 3, 1.25f);
    } else {
        room_box(fx, z0 + 0.80f, 0.36f, 0.36f, y0, y0 + 0.60f, 3, 1.35f);
        room_box(fx, z0 + 0.80f, 0.26f, 0.26f, y0 + 0.60f, y0 + 1.02f, 3, 1.15f);
        room_box(fx - 0.05f, z1 - 0.85f, 0.42f, 0.52f, y0, y0 + 0.74f, 3, 1.30f);
    }
    }
    g_rk = 1.00f; g_gk = 1.00f; g_bk = 1.00f;
}

EXPORT void r3_room_rect(double x0, double z0, double x1, double z1)
{
    G_rx0 = (float)x0; G_rz0 = (float)z0; G_rx1 = (float)x1; G_rz1 = (float)z1;
}

EXPORT void r3_room_h(double y0, double y1, int style, int on)
{
    G_ry0 = (float)y0; G_ry1 = (float)y1; G_rst = style; G_rmOn = on ? 1 : 0;
}

EXPORT void r3_cam(double x, double y, double z, double yaw, double pitch, double fov)
{
    G.cx = (float)x; G.cy = (float)y; G.cz = (float)z;
    G.eyeH = (float)(y > 0.06 ? y : 0.06);
    G.yaw = (float)yaw;
    G.cs = (float)cos(yaw); G.sn = (float)sin(yaw);
    G.pitch = (float)pitch;
    if (fov > 0.3 && fov < 2.4) { G.fov = (float)fov; G.focal = (float)G.w * 0.5f / tanf(G.fov * 0.5f); }
    G.horizon = (float)G.h * 0.5f + (float)tan(pitch) * G.focal;
}

EXPORT void r3_setrain(double d) { G.rainD = (float)d; }
EXPORT int r3_tris(void) { return G.ntris; }

// 地形材质图：Impor 侧把 MW*MH 个字节（0 石板 / 1 草地）写进文件，这里一次读进来
EXPORT int r3_loadmap(const char *path, int w, int h)
{
    if (!path || w <= 0 || h <= 0 || w > 4096 || h > 4096) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    if (G.terr) { free(G.terr); G.terr = NULL; }
    G.terr = (uint8_t *)malloc((size_t)w * h);
    if (!G.terr) { fclose(f); return 0; }
    size_t got = fread(G.terr, 1, (size_t)w * h, f);
    fclose(f);
    if (got != (size_t)w * h) { free(G.terr); G.terr = NULL; return 0; }
    G.terrW = w;
    G.terrH = h;
    return 1;
}

// ============================================================
// 车厢模式（《末班车》）：一节地铁车厢的内景 + 窗外掠过的雨夜城市
//   r3_car(on,len,wid,hgt)  r3_car_move(run,stop,stopp)  r3_car_man(x,z,on)
// ============================================================
static int   G_carOn = 0;
static float G_carL = 15.0f, G_carW = 2.55f, G_carH = 2.30f;
static float G_carRun = 0.0f, G_carStopP = 0.0f, G_carTT = 0.0f;
static int   G_carStop = 0;
static int   G_staStyle = 0;
static float G_carManX = 0.0f, G_carManZ = 0.0f;
static int   G_carManOn = 0;

static void c_flat(float ax, float az, float bx, float bz, float y, int tex, float sh, int em)
{
    float px[4], py[4], pz[4], pu[4], pv[4];
    px[0] = ax; px[1] = bx; px[2] = bx; px[3] = ax;
    pz[0] = az; pz[1] = az; pz[2] = bz; pz[3] = bz;
    py[0] = y; py[1] = y; py[2] = y; py[3] = y;
    pu[0] = ax * 1.4f; pu[1] = bx * 1.4f; pu[2] = bx * 1.4f; pu[3] = ax * 1.4f;
    pv[0] = az * 1.4f; pv[1] = az * 1.4f; pv[2] = bz * 1.4f; pv[3] = bz * 1.4f;
    quad_tex(px, py, pz, pu, pv, tex, sh, em, 128.0f);
}

static void c_side(float x, float z0, float z1, float y0, float y1, int tex, float sh, int em)
{
    float px[4], py[4], pz[4], pu[4], pv[4];
    float L = z1 - z0, Hh = y1 - y0;
    px[0] = x; px[1] = x; px[2] = x; px[3] = x;
    pz[0] = z0; pz[1] = z1; pz[2] = z1; pz[3] = z0;
    py[0] = y0; py[1] = y0; py[2] = y1; py[3] = y1;
    pu[0] = 0; pu[1] = L * 1.4f; pu[2] = L * 1.4f; pu[3] = 0;
    pv[0] = 0; pv[1] = 0; pv[2] = Hh * 1.4f; pv[3] = Hh * 1.4f;
    quad_tex(px, py, pz, pu, pv, tex, sh, em, 128.0f);
}

static void c_end(float z, float x0, float x1, float y0, float y1, int tex, float sh, int em)
{
    float px[4], py[4], pz[4], pu[4], pv[4];
    float W = x1 - x0, Hh = y1 - y0;
    px[0] = x0; px[1] = x1; px[2] = x1; px[3] = x0;
    pz[0] = z; pz[1] = z; pz[2] = z; pz[3] = z;
    py[0] = y0; py[1] = y0; py[2] = y1; py[3] = y1;
    pu[0] = 0; pu[1] = W * 1.4f; pu[2] = W * 1.4f; pu[3] = 0;
    pv[0] = 0; pv[1] = 0; pv[2] = Hh * 1.4f; pv[3] = Hh * 1.4f;
    quad_tex(px, py, pz, pu, pv, tex, sh, em, 128.0f);
}

// 窗外：行进时是掠过的楼影与街灯，停站时是亮着的站台
static void car_outside(float sd)
{
    float W = G_carW * 0.5f, L = G_carL;
    int k;

if (G_carStopP > 0.02f) {
        float sp = G_carStopP;
        float xb = sd * (W + 7.20f);             // 站台进深 7.2m（侧窗视野能装下）
        float zb[4], zk[3];
        float wr = 1.06f, wg = 1.06f, wb = 1.05f, wsh = 1.55f;
        float dr = 0.52f, dg = 0.72f, db = 0.62f, dh = 1.05f;
        float fsh = 1.15f;
        float roofY = 3.05f;
        float lr = 0.94f, lg = 0.98f, lb = 1.06f;
        int nlight = 6, npil = 5, b;

        zb[0] = -6.0f; zb[1] = 2.5f; zb[2] = 10.0f; zb[3] = 22.0f;
        zk[0] = 1.00f; zk[1] = 0.72f; zk[2] = 0.44f;   // 越远越暗，给出纵深

        if (G_staStyle == 1) {          // 佑民寺：朱红寺墙 + 灰瓦檐 + 灯笼
            wr = 0.95f; wg = 0.28f; wb = 0.20f; wsh = 1.15f;
            dr = 0.34f; dg = 0.26f; db = 0.22f; dh = 0.55f;
            fsh = 1.02f; nlight = 3; npil = 2;
            lr = 1.10f; lg = 0.78f; lb = 0.50f;
        } else if (G_staStyle == 2) {   // 抚河桥：露天高架
            fsh = 0.90f;
        } else if (G_staStyle == 3) {   // 半边街：拆到一半
            wr = 0.92f; wg = 0.86f; wb = 0.80f; wsh = 0.95f;
            dr = 0.42f; dg = 0.44f; db = 0.42f; dh = 0.35f;
            fsh = 1.00f; nlight = 2; npil = 3;
            lr = 0.95f; lg = 0.86f; lb = 0.70f;
        } else if (G_staStyle == 4) {   // 无名终点：荒废
            wr = 0.80f; wg = 0.82f; wb = 0.78f; wsh = 0.52f;
            dr = 0.30f; dg = 0.34f; db = 0.30f; dh = 0.60f;
            fsh = 0.58f; nlight = 0; npil = 4;
        }

        g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
        // ---- 站台地面：分三段逐渐变暗（纵深） ----
        g_rk = 1.10f; g_gk = 1.06f; g_bk = 0.98f;
        for (b = 0; b < 8; b++) {
            float z0 = -6.0f + b * 3.70f;
            c_flat(sd * (W + 0.10f), z0, xb, z0 + 3.70f, -0.10f, 2, fsh * sp, 1);
        }
        // 靠车一侧的黄色安全线
        g_rk = 1.34f; g_gk = 1.02f; g_bk = 0.38f;
        for (b = 0; b < 8; b++) {
            float z0 = -6.0f + b * 3.70f;
            c_flat(sd * (W + 0.10f), z0, sd * (W + 0.52f), z0 + 3.70f, -0.09f, 9,
                   (G_staStyle == 4 ? 0.85f : 2.20f) * sp, 1);
        }
        // 盲道：一条一直往里走的浅色带（最强的纵深线索）
        g_rk = 1.16f; g_gk = 1.06f; g_bk = 0.82f;
        for (b = 0; b < 8; b++) {
            float z0 = -6.0f + b * 3.70f;
            c_flat(sd * (W + 1.05f), z0, sd * (W + 1.42f), z0 + 3.70f, -0.088f, 2, 1.40f * sp, 1);
        }

        if (G_staStyle == 2) {
            // ---- 抚河桥：栏杆、江面、雾、远处的桥灯 ----
            g_rk = 0.88f; g_gk = 0.92f; g_bk = 1.05f;
            for (k = 0; k < 10; k++) {
                float zc = -4.2f + k * 2.6f;
                if (zc > L + 4.0f) break;
                room_box(sd * (W + 1.30f), zc, 0.055f, 0.055f, -0.10f, 1.02f, 7,
                         1.40f * (zc < 10.0f ? 1.0f : 0.7f) * sp);
            }
            g_rk = 0.66f; g_gk = 0.72f; g_bk = 0.88f;
            c_flat(sd * (W + 1.24f), -6.0f, sd * (W + 1.36f), L + 6.0f, 1.02f, 7, 1.25f * sp, 1);
            g_rk = 0.40f; g_gk = 0.46f; g_bk = 0.66f;
            c_flat(sd * (W + 1.36f), -6.0f, sd * (W + 1.58f), L + 6.0f, 0.58f, 7, 1.00f * sp, 1);
            // 江面
            g_rk = 0.42f; g_gk = 0.50f; g_bk = 0.70f;
            c_flat(sd * (W + 1.58f), -14.0f, sd * (W + 26.0f), L + 14.0f, -1.60f, 2, 0.80f * sp, 1);
            // 雾壁
            g_rk = 0.26f; g_gk = 0.33f; g_bk = 0.52f;
            c_side(sd * (W + 9.60f), -14.0f, L + 14.0f, -1.60f, 1.30f, 2, 1.10f * sp, 1);
            g_rk = 0.18f; g_gk = 0.23f; g_bk = 0.40f;
            c_side(sd * (W + 9.60f), -14.0f, L + 14.0f, 1.30f, 6.60f, 2, 1.00f * sp, 1);
            // 远处桥上的一串灯
            for (k = 0; k < 10; k++) {
                float zc = -7.0f + k * 3.4f;
                if (zc > L + 7.0f) break;
                g_rk = 1.32f; g_gk = 1.02f; g_bk = 0.58f;
                c_flat(sd * (W + 9.30f), zc, sd * (W + 9.58f), zc + 0.34f, 1.34f, 12,
                       1.05f * (zc < 10.0f ? 1.0f : 0.65f) * sp, 1);
            }
            // 挂在外侧的站名牌
            g_rk = 1.10f; g_gk = 1.08f; g_bk = 1.02f;
            c_side(sd * (W + 1.52f), L * 0.5f - 1.60f, L * 0.5f + 1.60f, 1.16f, 1.74f, 12, 0.40f * sp, 1);
            g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
            return;
        }

        // ---- 站台顶（两段，远处压暗） ----
        g_rk = 0.96f; g_gk = 0.98f; g_bk = 1.02f;
        for (b = 0; b < 8; b++) {
            float z0 = -6.0f + b * 3.70f;
            c_flat(sd * (W + 0.10f), z0, xb, z0 + 3.70f, roofY, 2, 0.80f * sp, 1);
        }
        // ---- 对面墙：三段，越远越暗 ----
        g_rk = wr; g_gk = wg; g_bk = wb;
        g_rk = dr; g_gk = dg; g_bk = db;
        // 墙裙挪到柱子之外的位置，只留一条低矮的暗色带做地平线
        g_rk = dr; g_gk = dg; g_bk = db;
        c_side(sd * (W + 6.90f), -6.0f, 22.8f, -0.10f, 0.42f, 2, 1.05f * sp, 1);
        // ---- 两排顶灯，往深处排开 ----
        g_rk = lr; g_gk = lg; g_bk = lb;
        for (k = 0; k < nlight; k++) {
            float zc = -4.0f + k * 3.4f;
            float fk;
            if (zc > L + 4.0f) break;
            fk = (zc < 4.0f ? 1.0f : (zc < 12.0f ? 0.72f : 0.44f));
            c_flat(sd * (W + 0.60f), zc, sd * (W + 4.20f), zc + 1.20f, roofY - 0.06f, 12, 0.90f * fk * sp, 1);
            g_rk = lr; g_gk = lg; g_bk = lb;
            c_flat(sd * (W + 4.40f), zc + 1.70f, sd * (W + 6.80f), zc + 2.90f, roofY - 0.06f, 12,
                   0.80f * fk * sp, 1);
        }
        g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
        // ---- 柱列：一台柱子往里排，透视靠它们撑 ----
        for (k = 0; k < npil; k++) {
            float zc = -3.0f + k * 4.4f;
            float fk;
            if (zc > L + 4.0f) break;
            fk = (zc < 4.0f ? 1.0f : (zc < 12.0f ? 0.74f : 0.46f));
            room_box(sd * (W + 3.30f), zc, 0.17f, 0.17f, -0.10f, roofY, 7, 0.95f * fk * sp);
            room_box(sd * (W + 5.60f), zc + 2.2f, 0.15f, 0.15f, -0.10f, roofY, 7, 0.80f * fk * sp);
        }

        if (G_staStyle == 1) {
            // ---- 佑民寺：石阶、瓦檐、红柱、灯笼、香炉 ----
            g_rk = 0.90f; g_gk = 0.88f; g_bk = 0.84f;
            c_flat(xb - sd * 0.30f, -6.0f, xb - sd * 1.05f, L + 6.0f, -0.10f, 1, 1.05f * sp, 1);
            g_rk = 0.34f; g_gk = 0.36f; g_bk = 0.38f;
            room_box(xb - sd * 0.26f, L * 0.5f, 0.28f, L * 0.5f + 3.0f, roofY - 0.28f, roofY, 1, 0.90f * sp);
            // 窗边压低的瓦檐
            c_flat(sd * (W + 1.30f), -6.0f, sd * (W + 1.95f), L + 6.0f, 2.62f, 1, 0.95f * sp, 1);
            // 一串红柱沿站台往里排
            g_rk = 0.96f; g_gk = 0.30f; g_bk = 0.22f;
            for (k = 0; k < 4; k++) {
                float zc = 1.2f + k * 4.6f;
                float fk;
                if (zc > L + 3.0f) break;
                fk = (zc < 5.0f ? 1.0f : (zc < 12.0f ? 0.74f : 0.46f));
                room_box(sd * (W + 2.10f), zc, 0.15f, 0.15f, -0.10f, 2.62f, 2, 1.00f * fk * sp);
            }
            // 灯笼挂在窗边
            g_rk = 1.30f; g_gk = 0.52f; g_bk = 0.26f;
            room_box(sd * (W + 1.60f), 2.6f, 0.22f, 0.22f, 1.58f, 1.96f, 9, 1.15f * sp);
            room_box(sd * (W + 1.60f), 9.4f, 0.22f, 0.22f, 1.58f, 1.96f, 9, 1.10f * sp);
            g_rk = 0.40f; g_gk = 0.30f; g_bk = 0.22f;
            room_box(sd * (W + 1.60f), 2.6f, 0.03f, 0.03f, 1.96f, 2.62f, 1, 0.90f * sp);
            room_box(sd * (W + 1.60f), 9.4f, 0.03f, 0.03f, 1.96f, 2.62f, 1, 0.90f * sp);
            // 香炉
            g_rk = 0.52f; g_gk = 0.48f; g_bk = 0.40f;
            room_box(xb - sd * 2.30f, L * 0.5f, 0.40f, 0.40f, -0.10f, 0.70f, 2, 1.02f * sp);
            g_rk = 0.36f; g_gk = 0.32f; g_bk = 0.28f;
            room_box(xb - sd * 2.30f, L * 0.5f - 0.12f, 0.03f, 0.03f, 0.70f, 1.10f, 1, 1.00f * sp);
            room_box(xb - sd * 2.30f, L * 0.5f + 0.12f, 0.03f, 0.03f, 0.70f, 1.10f, 1, 1.00f * sp);
        } else if (G_staStyle == 3) {
            // ---- 半边街：窗边拆迁围挡（贴残海报）+ 纸箱 + 远处被拆空的楼 ----
            g_rk = 0.86f; g_gk = 0.78f; g_bk = 0.66f;
            c_side(sd * (W + 1.05f), -1.2f, 10.6f, -0.10f, 1.98f, 7, 1.35f * sp, 1);
            g_rk = 0.60f; g_gk = 0.62f; g_bk = 0.70f;
            c_side(sd * (W + 1.07f), 0.0f, 10.4f, 1.62f, 1.98f, 7, 0.85f * sp, 1);
            g_rk = 1.16f; g_gk = 1.00f; g_bk = 0.74f;
            c_side(sd * (W + 1.03f), 2.2f, 3.5f, 0.92f, 1.74f, 12, 0.66f * sp, 1);
            g_rk = 0.88f; g_gk = 0.92f; g_bk = 1.02f;
            c_side(sd * (W + 1.03f), 5.6f, 6.5f, 1.00f, 1.80f, 12, 0.52f * sp, 1);
            g_rk = 0.96f; g_gk = 0.62f; g_bk = 0.52f;
            c_side(sd * (W + 1.03f), 8.2f, 9.1f, 0.82f, 1.64f, 12, 0.55f * sp, 1);
            g_rk = 0.72f; g_gk = 0.66f; g_bk = 0.58f;
            room_box(sd * (W + 1.80f), 8.6f, 0.44f, 0.60f, -0.10f, 0.62f, 8, 0.95f * sp);
            // 围挡后面被拆到只剩框架的楼
            g_rk = 0.34f; g_gk = 0.33f; g_bk = 0.34f;
            c_side(sd * (W + 6.60f), 3.0f, 9.0f, -0.10f, 4.60f, 1, 0.90f * sp, 1);
            for (k = 0; k < 6; k++) {
                float zc = 3.4f + k * 1.9f;
                float yc = 0.6f + (k % 3) * 0.9f;
                g_rk = 0.62f; g_gk = 0.52f; g_bk = 0.40f;
                c_side(sd * (W + 6.55f), zc, zc + 0.9f, yc, yc + 1.3f, 2, 0.70f * sp, 1);
            }
        } else if (G_staStyle == 4) {
            // ---- 无名终点：歪灯杆、闪烁的灯、杂草、歪掉的长椅 ----
            {
                float fk = 0.30f + 0.55f * (0.5f + 0.5f * fsin(G_carTT * 4.3f));
                if (fsin(G_carTT * 7.1f) > 0.72f) fk = 0.06f;
                g_rk = 0.92f; g_gk = 0.96f; g_bk = 1.00f;
                c_flat(sd * (W + 2.10f), 4.2f, sd * (W + 3.50f), 5.60f, roofY - 0.06f, 12, fk * sp, 1);
            }
            g_rk = 0.30f; g_gk = 0.28f; g_bk = 0.26f;
            room_box(sd * (W + 1.34f), 7.0f, 0.07f, 0.07f, -0.10f, 2.55f, 7, 0.85f * sp);
            g_rk = 0.86f; g_gk = 0.90f; g_bk = 0.94f;
            c_flat(sd * (W + 1.20f), 6.80f, sd * (W + 1.52f), 7.24f, 2.52f, 12,
                   0.30f * (0.5f + 0.5f * fsin(G_carTT * 3.1f)) * sp, 1);
            g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
            for (k = 0; k < 12; k++) {
                float zc = -2.4f + k * 1.9f;
                if (zc > L + 2.0f) break;
                g_rk = 0.44f; g_gk = 0.54f; g_bk = 0.34f;
                room_box(sd * (W + 1.22f + hf((uint32_t)(k * 17 + 3)) * 0.5f), zc, 0.14f, 0.28f, -0.10f,
                         0.34f + hf((uint32_t)(k * 37 + 5)) * 0.20f, 10, 0.95f * sp);
            }
            g_rk = 0.60f; g_gk = 0.58f; g_bk = 0.54f;
            room_box(sd * (W + 1.65f), 6.6f, 0.50f, 0.80f, -0.10f, 0.38f, 8, 0.88f * sp);
            g_rk = 0.46f; g_gk = 0.44f; g_bk = 0.42f;
            room_box(sd * (W + 1.66f), 7.34f, 0.50f, 0.10f, 0.38f, 0.72f, 8, 0.85f * sp);
            // 深处的破广告牌
            g_rk = 0.52f; g_gk = 0.54f; g_bk = 0.58f;
            c_side(sd * (W + 4.60f), 11.0f, 13.4f, 0.10f, 2.30f, 2, 0.60f * sp, 1);
        }

        // 对面墙上的站名牌
        if (G_staStyle == 4) {
            g_rk = 0.80f; g_gk = 0.78f; g_bk = 0.72f;
        } else {
            g_rk = 1.10f; g_gk = 1.08f; g_bk = 1.02f;
        }
        c_side(sd * (W + 3.12f), L * 0.5f - 0.85f, L * 0.5f + 0.85f, 1.86f, 2.34f, 12,
               (G_staStyle == 4 ? 0.26f : 0.42f) * sp, 1);
        g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
        return;
    }

    // 行进中：远处夜色 + 掠过的楼影（楼间留缝、远近错开）+ 街灯
    g_rk = 0.50f; g_gk = 0.58f; g_bk = 0.92f;
    c_side(sd * (W + 7.60f), -8.0f, L + 8.0f, -1.30f, 5.20f, 2, 1.25f, 1);
    g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
    {
        float period = 46.0f;
        float off = fmodf(G_carRun, period);
        for (k = 0; k < 11; k++) {
            float zz = k * 4.6f - off - 8.0f;
            float bw, bh, by, dp, wy;
            int q;
            if (zz < -8.0f) zz += period;
            if (zz > L + 8.0f) continue;
            bw = 2.2f + hf((uint32_t)(k * 131 + 7)) * 1.8f;
            bh = 4.0f + hf((uint32_t)(k * 977 + 11)) * 9.0f;
            by = -1.6f + hf((uint32_t)(k * 53 + 3)) * 1.4f;
            dp = 1.30f + hf((uint32_t)(k * 29 + 5)) * 2.6f;
            g_rk = 0.20f; g_gk = 0.26f; g_bk = 0.46f;
            c_side(sd * (W + 0.55f + dp), zz, zz + bw, by, by + bh, 2, 1.05f, 1);
            // 楼上零星几扇亮窗
            for (q = 0; q < 3; q++) {
                if (hf((uint32_t)(k * 71 + q * 13 + 9)) < 0.45f) continue;
                wy = by + 1.6f + hf((uint32_t)(k * 37 + q * 7 + 1)) * (bh - 2.6f);
                if (wy < 1.05f || wy > by + bh - 0.5f) continue;
                g_rk = 1.55f; g_gk = 1.10f; g_bk = 0.52f;
                c_side(sd * (W + 0.52f + dp), zz + 0.45f + q * 0.55f, zz + 0.80f + q * 0.55f,
                       wy, wy + 0.55f, 12, 0.62f, 1);
            }
            g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
        }
    }
    {
        float p2 = 7.4f;
        float o2 = fmodf(G_carRun * 1.5f, p2);
        for (k = 0; k < 5; k++) {
            float zz = k * p2 - o2 - 4.0f;
            if (zz < -4.0f) zz += p2 * 5.0f;
            if (zz > L + 4.0f) continue;
            // 灯杆 + 灯头暖点
            g_rk = 0.35f; g_gk = 0.38f; g_bk = 0.45f;
            c_side(sd * (W + 0.42f), zz, zz + 0.06f, -0.6f, 1.35f, 2, 0.9f, 1);
            g_rk = 1.60f; g_gk = 1.05f; g_bk = 0.40f;
            c_side(sd * (W + 0.40f), zz - 0.10f, zz + 0.16f, 1.30f, 1.62f, 12, 0.80f, 1);
            g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
        }
    }
}

static void draw_car(void)
{
    float W = G_carW * 0.5f, L = G_carL, H = G_carH;
    float x0 = -W, x1 = W;
    int k, sd;

    g_rk = 0.84f; g_gk = 0.90f; g_bk = 0.98f;
    c_flat(x0, 0.0f, x1, L, 0.0f, 4, 0.95f, 0);
    g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
    c_flat(-0.30f, 0.02f, 0.30f, L - 0.02f, 0.004f, 4, 1.10f, 0);
    g_rk = 0.90f; g_gk = 0.94f; g_bk = 1.04f;
    c_flat(x0, 0.0f, x1, L, H, 2, 0.66f, 0);
    g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;

    for (sd = -1; sd <= 1; sd += 2) {
        float xs = sd * W;
        car_outside(sd);
        g_rk = 0.92f; g_gk = 1.00f; g_bk = 0.94f;
        c_side(xs, 0.0f, L, 0.0f, 0.98f, 2, 1.05f, 0);
        g_rk = 0.98f; g_gk = 1.00f; g_bk = 1.02f;
        c_side(xs, 0.0f, L, 1.94f, H, 2, 0.95f, 0);
        g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
        room_box(xs * 0.995f, L * 0.5f, 0.03f, L * 0.5f, 0.94f, 0.98f, 7, 0.60f);
        room_box(xs * 0.995f, L * 0.5f, 0.03f, L * 0.5f, 1.90f, 1.94f, 7, 0.62f);
        for (k = 0; k <= 8; k++) {
            float zc = 0.55f + k * 1.62f;
            if (zc > L - 0.55f) break;
            room_box(xs * 0.99f, zc, 0.035f, 0.05f, 0.98f, 1.90f, 7, 0.55f);
        }
        // 玻璃上的雨痕：一小段一小段错位，读起来是斜着往下淌
        for (k = 0; k < 10; k++) {
            float zb = 0.70f + k * 1.52f + hf((uint32_t)(k * 37 + 9)) * 0.70f;
            int s;
            if (zb > L - 0.80f) break;
            for (s = 0; s < 4; s++) {
                float zz = zb + s * 0.05f;
                float yy = 1.80f - s * 0.16f;
                g_rk = 0.80f; g_gk = 0.86f; g_bk = 0.98f;
                c_side(xs * 0.985f, zz, zz + 0.022f, yy - 0.075f, yy, 12, 0.42f, 1);
            }
            g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
        }
        g_rk = 1.30f; g_gk = 0.74f; g_bk = 0.54f;
        room_box(sd * (W - 0.40f), L * 0.5f, 0.36f, L * 0.5f - 0.55f, 0.42f, 0.50f, 8, 0.60f);
        g_rk = 1.06f; g_gk = 0.62f; g_bk = 0.48f;
        c_side(xs * 0.97f, 0.55f, L - 0.55f, 0.50f, 1.00f, 8, 0.42f, 0);
        g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
        room_box(sd * (W - 0.42f), L * 0.5f, 0.028f, L * 0.5f - 0.60f, 1.90f, 1.95f, 7, 0.70f);
    }

    for (k = 0; k < 10; k++) {
        float zc = 1.0f + k * 1.45f;
        float sw;
        sd = (k % 2) ? 1 : -1;
        if (zc > L - 0.90f) break;
        sw = 0.035f * fsin(G_carTT * 2.1f + k * 0.7f);
        room_box(sd * (W - 0.42f) + sw, zc, 0.012f, 0.012f, 1.55f, 1.92f, 7, 0.62f);
        g_rk = 0.90f; g_gk = 0.92f; g_bk = 0.96f;
        c_flat(sd * (W - 0.48f) + sw, zc - 0.05f, sd * (W - 0.36f) + sw, zc + 0.05f, 1.52f, 7, 0.55f, 0);
        g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
    }

    for (k = 0; k < 4; k++) {
        float zc = 2.2f + k * 3.3f;
        if (zc > L - 1.4f) break;
        room_box(-0.62f, zc, 0.035f, 0.035f, 0.0f, H, 7, 0.72f);
        room_box(0.62f, zc + 1.1f, 0.035f, 0.035f, 0.0f, H, 7, 0.72f);
    }

    for (k = 0; k < 8; k++) {
        float zc = 1.0f + k * 1.85f;
        float br = 1.55f;
        if (zc > L - 1.1f) break;
        if ((k % 4) == 2) br = 0.30f + 1.10f * (0.5f + 0.5f * fsin(G_carTT * 11.0f + k * 2.0f));
        if ((k % 6) == 4) br = 0.22f;
        g_rk = 0.92f; g_gk = 0.97f; g_bk = 1.06f;
        g_rk = 1.00f; g_gk = 0.965f; g_bk = 0.855f;
        c_flat(-0.92f, zc, -0.30f, zc + 1.30f, H - 0.015f, 12, br * 0.60f, 1);
        g_rk = 1.00f; g_gk = 0.965f; g_bk = 0.855f;
        c_flat(0.30f, zc, 0.92f, zc + 1.30f, H - 0.015f, 12, br * 0.56f, 1);
        g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
        g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
    }

    g_rk = 0.96f; g_gk = 0.98f; g_bk = 1.00f;
    c_end(0.0f, x0, x1, 0.0f, H, 2, 0.50f, 0);
    c_end(L, x0, x1, 0.0f, H, 2, 0.46f, 0);
    g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
    room_box(0.0f, 0.0f, 0.46f, 0.03f, 0.0f, 1.95f, 7, 0.55f);
    room_box(0.0f, L, 0.46f, 0.03f, 0.0f, 1.95f, 7, 0.55f);
    g_rk = 0.55f; g_gk = 0.66f; g_bk = 0.92f;
    c_end(-0.02f, -0.30f, 0.30f, 1.05f, 1.75f, 6, 1.10f, 1);
    c_end(L + 0.02f, -0.30f, 0.30f, 1.05f, 1.75f, 6, 1.05f, 1);
    g_rk = 1.32f; g_gk = 1.10f; g_bk = 0.66f;
    c_end(-0.03f, -0.42f, 0.42f, 2.02f, 2.22f, 9, 1.95f, 1);
    c_end(L + 0.03f, -0.42f, 0.42f, 2.02f, 2.22f, 9, 1.65f, 1);
    g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;

    if (G_carManOn) {
        float mx = G_carManX, mz = G_carManZ;
        g_rk = 0.72f; g_gk = 0.78f; g_bk = 0.96f;
        room_box(mx, mz + 0.12f, 0.16f, 0.15f, 0.50f, 1.02f, 2, 0.62f);
        room_box(mx, mz - 0.02f, 0.22f, 0.13f, 0.90f, 1.14f, 2, 0.52f);
        room_box(mx, mz + 0.04f, 0.095f, 0.095f, 1.12f, 1.32f, 2, 0.72f);
        room_box(mx - 0.30f, mz + 0.30f, 0.16f, 0.20f, 0.44f, 0.58f, 2, 0.50f);
        room_box(mx + 0.30f, mz + 0.30f, 0.16f, 0.20f, 0.44f, 0.58f, 2, 0.50f);
        room_box(mx - 0.30f, mz + 0.50f, 0.13f, 0.10f, 0.10f, 0.46f, 2, 0.46f);
        room_box(mx + 0.30f, mz + 0.50f, 0.13f, 0.10f, 0.10f, 0.46f, 2, 0.46f);
        g_rk = 1.0f; g_gk = 1.0f; g_bk = 1.0f;
    }
}

EXPORT void r3_sta(int style)
{
    G_staStyle = style;
}

EXPORT void r3_car(int on, double len, double wid, double hgt)
{
    G_carOn = on ? 1 : 0;
    if (len > 3.0 && len < 80.0) G_carL = (float)len;
    if (wid > 1.2 && wid < 6.0) G_carW = (float)wid;
    if (hgt > 1.6 && hgt < 5.0) G_carH = (float)hgt;
}

EXPORT void r3_car_move(double run, int stop, double stopp)
{
    G_carRun = (float)run;
    G_carStop = stop ? 1 : 0;
    if (stopp < 0.0) stopp = 0.0;
    if (stopp > 1.0) stopp = 1.0;
    G_carStopP = (float)stopp;
}

EXPORT void r3_car_man(double x, double z, int on)
{
    G_carManX = (float)x;
    G_carManZ = (float)z;
    G_carManOn = on ? 1 : 0;
}

static int G_ON = 63;
EXPORT void r3_only(int m) { G_ON = m; }


// ---------- 涨潮：水面 ----------
static int   G_waterOn = 0;
static float G_waterY  = 0.0f;

// 水面按 4m 一块的格子铺在相机周围，每块自己的亮度随时间和位置波动，
// 看上去就是一片在动的水；亮片是零星的反光。
static void draw_water(void)
{
    float y = G_waterY, tt = G.rainT;
    const float step = 4.0f;
    const float rad = 46.0f;
    int i0 = (int)floorf((G.cx - rad) / step);
    int j0 = (int)floorf((G.cz - rad) / step);
    int n = (int)(rad * 2.0f / step) + 1;
    int di, dj, k, li;
    g_step = 3;
    for (dj = 0; dj < n; dj++) {
        for (di = 0; di < n; di++) {
            float x0 = (float)(i0 + di) * step;
            float z0 = (float)(j0 + dj) * step;
            float mx = x0 + step * 0.5f - G.cx;
            float mz = z0 + step * 0.5f - G.cz;
            float d2 = mx * mx + mz * mz;
            float w, sh;
            if (d2 > rad * rad) continue;
            w = 1.0f + 0.15f * fsin(tt * 0.75f + (x0 - z0) * 0.31f)
                     + 0.05f * fsin(tt * 2.10f + x0 * 1.70f);
            g_rk = 0.52f * w; g_gk = 0.63f * w; g_bk = 0.78f * w;
            c_flat(x0, z0, x0 + step, z0 + step, y, 2, 0.85f, 0);
            sh = fsin(tt * 1.35f + x0 * 0.87f + z0 * 1.63f);
            if (sh > 0.78f) {
                float bw = 0.7f + 0.9f * (sh - 0.78f) * 4.5f;
                g_rk = 0.80f; g_gk = 0.86f; g_bk = 0.94f;
                c_flat(x0 + 0.7f, z0 + 1.3f, x0 + 0.7f + bw, z0 + 1.55f, y + 0.02f, 12, 0.26f, 1);
            }
        }
    }
    // 灯在水里的倒影：从灯脚朝相机拖一串由细到粗、由亮到暗的方块
    for (li = 0; li < G.nlamp; li++) {
        Lamp *L = &G.lamp[li];
        float dx = G.cx - L->x, dz = G.cz - L->z;
        float dist = sqrtf(dx * dx + dz * dz);
        float ux, uz, len;
        if (L->y < y + 0.25f) continue;
        if (dist < 1.2f) continue;
        ux = dx / dist; uz = dz / dist;
        len = dist < 16.0f ? dist * 0.92f : 14.5f;
        for (k = 0; k < 18; k++) {
            float d0 = 0.5f + (float)k * 0.82f;
            float fl = 0.70f + 0.30f * fsin(tt * 2.4f + (float)k * 1.13f + L->x);
            float px, pz, wid, fade;
            if (d0 > len) break;
            wid = 0.16f + d0 * 0.060f;
            fade = 1.0f - d0 / len;
            fade = fade * fade;
            px = L->x + ux * d0 - wid * 0.5f;
            pz = L->z + uz * d0 - wid * 0.5f;
            g_rk = 1.85f; g_gk = 1.24f; g_bk = 0.56f;
            c_flat(px, pz, px + wid, pz + wid, y + 0.03f, 12, (0.07f + 0.30f * fade) * fl, 1);
        }
    }
    g_step = 2;
}

EXPORT void r3_water_set(double y)
{
    G_waterY = (float)y;
    G_waterOn = 1;
}

EXPORT void r3_water_off(void) { G_waterOn = 0; }

EXPORT void r3_render(double t)
{
    if (!G.ok) return;
    G.rainT = (float)t;
    G.ntris = 0;
    int i;
    if (G_rmOn) {
        // 室内：天/地被关掉，必须先自己清屏，否则会留着上一帧的街景残像
        size_t np = (size_t)G.w * G.h;
        memset(G.zb, 0, np * sizeof(float));
        uint32_t bg = pack(11, 13, 19);
        for (i = 0; i < (int)np; i++) G.col[i] = bg;
        g_step = 2;
        draw_room();
        draw_glows();
        draw_pillars();
        g_step = g_want;
        if (G_ON & 32) post_effect();
        return;
    }
    if (G_carOn) {
        size_t np = (size_t)G.w * G.h;
        memset(G.zb, 0, np * sizeof(float));
        uint32_t bg = pack(6, 8, 13);
        for (i = 0; i < (int)np; i++) G.col[i] = bg;
        G_carTT = (float)t;
        g_step = 2;
        draw_car();
        draw_glows();
        g_step = g_want;
        if (G_ON & 32) post_effect();
        return;
    }
    if (G_ON & 1) draw_sky();
    if (G_ON & 2) { draw_ground(); ground_streaks(); }
    if (G_ON & 4) for (i = 0; i < G.nbox; i++) draw_box(&G.box[i]);
    if (G_ON & 8) draw_lamps();
    if (G_waterOn) draw_water();
    draw_glows();
    draw_pillars();
    if (G_ON & 16) draw_rain();
    if (G_ON & 32) post_effect();
}

EXPORT void r3_present(int hdc, int tw, int th)
{
    if (!G.ok || !hdc) return;
    memcpy(G.bits, G.col, (size_t)G.w * G.h * 4);
    if (tw == G.w && th == G.h) {
        BitBlt((HDC)(intptr_t)hdc, 0, 0, G.w, G.h, G.memdc, 0, 0, SRCCOPY);
    } else {
        // 降低内部分辨率换帧率时，用 GDI 的快速拉伸补回来（比自写循环快）
        SetStretchBltMode((HDC)(intptr_t)hdc, COLORONCOLOR);
        StretchBlt((HDC)(intptr_t)hdc, 0, 0, tw, th, G.memdc, 0, 0, G.w, G.h, SRCCOPY);
    }
}

EXPORT int r3_width(void) { return G.w; }
EXPORT int r3_height(void) { return G.h; }
