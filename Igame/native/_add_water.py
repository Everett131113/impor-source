import io

p = 'native/rain3d.c'
s = io.open(p, encoding='utf-8').read()

water_code = '''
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
    int di, dj;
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
            w = 1.0f + 0.13f * fsin(tt * 0.75f + (x0 - z0) * 0.33f);
            g_rk = 0.19f * w; g_gk = 0.25f * w; g_bk = 0.33f * w;
            c_flat(x0, z0, x0 + step, z0 + step, y, 2, 0.52f, 0);
            // 零星的反光片
            sh = fsin(tt * 1.35f + x0 * 0.87f + z0 * 1.63f);
            if (sh > 0.80f) {
                float bw = 0.7f + 0.9f * (sh - 0.80f) * 5.0f;
                g_rk = 0.60f; g_gk = 0.67f; g_bk = 0.74f;
                c_flat(x0 + 0.7f, z0 + 1.3f, x0 + 0.7f + bw, z0 + 1.55f, y + 0.02f, 12, 0.45f, 1);
            }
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

'''

anchor = 'EXPORT void r3_render(double t)\n'
assert anchor in s
s = s.replace(anchor, water_code + anchor, 1)

a2 = '    if (G_ON & 8) draw_lamps();\n'
assert a2 in s
s = s.replace(a2, a2 + '    if (G_waterOn) draw_water();\n', 1)

io.open(p, 'w', encoding='utf-8').write(s)
print('water added')