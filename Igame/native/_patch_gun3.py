import io
p = r"C:\Users\41482\Desktop\Impor_Master_Files\Igame\native\raid3d.c"
src = io.open(p, encoding="utf-8").read()

# 1) 替换 gun_bar：增加横向偏移与小圆
ga = src.index("// 沿轴向的一段「枪身条」")
gb = src.index("static void fb_fill_gradient(void)")
gun = '''// 沿轴向的一段「枪身条」，off 为垂直于枪管的偏移（像素）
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

'''
src = src[:ga] + gun + src[gb:]

# 2) 替换枪械视模整段
wa = src.index("    // 枪械视模")
wb = src.index("    // 渐晕 / 调色")
weapon = '''    // 枪械视模：右下角握持，沿枪管轴向上前方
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

'''
src = src[:wa] + weapon + src[wb:]
io.open(p, "w", encoding="utf-8", newline="\n").write(src)
print("gun v3 patched")