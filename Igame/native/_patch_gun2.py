import io
p = r"C:\Users\41482\Desktop\Impor_Master_Files\Igame\native\raid3d.c"
src = io.open(p, encoding="utf-8").read()

helper_a = src.index("// 四边形填充（TL,TR,BR,BL）")
helper_b = src.index("static void fb_fill_gradient(void)")

helper = '''// 凸四边形填充（按扫描线取交点，任意朝向）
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

// 沿轴向的一段「枪身条」
static void gun_bar(float gx, float gy, float ux, float uy, float t0, float t1, float w0, float w1,
                    int cr, int cg, int cb)
{
    float px = -uy, py = ux;
    float ax0 = gx + ux * t0, ay0 = gy + uy * t0;
    float ax1 = gx + ux * t1, ay1 = gy + uy * t1;
    poly4(ax0 + px * w0, ay0 + py * w0, ax1 + px * w1, ay1 + py * w1,
          ax1 - px * w1, ay1 - py * w1, ax0 - px * w0, ay0 - py * w0, cr, cg, cb, 1.0f);
}

'''

src = src[:helper_a] + helper + src[helper_b:]

wa = src.index("    // 枪械视模")
wb = src.index("    // 渐晕 / 调色")

weapon = '''    // 枪械视模（沿枪管轴线构建，右下方握持）
    {
        float u = (float)g_fh;
        float rec = g_flash * 0.035f;
        float swx = sinf(g_walk * 3.1f) * 0.008f;
        float gx = (float)g_fw * 0.705f + swx * u;
        float gy = (float)g_fh + 0.30f * u - rec * u;
        float ux = -0.30f, uy = -0.954f;
        // 枪托
        gun_bar(gx, gy, ux, uy, -0.14f * u, 0.10f * u, 0.030f * u, 0.036f * u, 46, 48, 54);
        // 机匣
        gun_bar(gx, gy, ux, uy, 0.10f * u, 0.40f * u, 0.038f * u, 0.034f * u, 58, 61, 68);
        // 机匣上沿高光
        gun_bar(gx, gy, ux, uy, 0.10f * u, 0.40f * u, 0.038f * u, 0.034f * u, 96, 100, 108);
        // 弹匣（斜向下的短条）
        poly4(gx + ux * 0.20f * u - 0.028f * u, gy + uy * 0.20f * u,
              gx + ux * 0.26f * u + 0.028f * u, gy + uy * 0.26f * u,
              gx + ux * 0.30f * u + 0.020f * u + 0.030f * u, gy + uy * 0.30f * u + 0.115f * u,
              gx + ux * 0.24f * u - 0.020f * u + 0.030f * u, gy + uy * 0.24f * u + 0.115f * u,
              36, 38, 44, 1.0f);
        // 护木
        gun_bar(gx, gy, ux, uy, 0.42f * u, 0.72f * u, 0.034f * u, 0.030f * u, 52, 55, 62);
        // 枪管
        gun_bar(gx, gy, ux, uy, 0.72f * u, 1.02f * u, 0.020f * u, 0.017f * u, 34, 36, 41);
        // 瞄具
        gun_bar(gx, gy, ux, uy, 0.26f * u, 0.34f * u, 0.030f * u, 0.028f * u, 28, 30, 36);
        // 前手（握护木）
        poly4(gx + ux * 0.56f * u - 0.045f * u, gy + uy * 0.56f * u + 0.010f * u,
              gx + ux * 0.56f * u + 0.040f * u, gy + uy * 0.56f * u + 0.010f * u,
              gx + ux * 0.50f * u + 0.034f * u, gy + uy * 0.50f * u + 0.075f * u,
              gx + ux * 0.50f * u - 0.040f * u, gy + uy * 0.50f * u + 0.075f * u,
              150, 122, 102, 1.0f);
        // 后手（握把）
        poly4(gx + ux * 0.10f * u - 0.050f * u, gy + uy * 0.10f * u + 0.020f * u,
              gx + ux * 0.10f * u + 0.048f * u, gy + uy * 0.10f * u + 0.020f * u,
              gx + ux * 0.04f * u + 0.040f * u, gy + uy * 0.04f * u + 0.100f * u,
              gx + ux * 0.04f * u - 0.046f * u, gy + uy * 0.04f * u + 0.100f * u,
              138, 112, 94, 1.0f);
        // 红点镜亮点
        {
            int dx = (int)(gx + ux * 0.30f * u), dy = (int)(gy + uy * 0.30f * u);
            int k, j;
            for (j = -2; j <= 2; j++) {
                for (k = -2; k <= 2; k++) {
                    if (j * j + k * k > 5) continue;
                    int px2 = dx + k, py2 = dy + j;
                    if (px2 >= 0 && px2 < g_fw && py2 >= 0 && py2 < g_fh)
                        g_fb[py2 * g_fw + px2] = rgb(208, 64, 54);
                }
            }
        }
        // 枪口火光
        if (g_flash > 0.02f) {
            int fx = (int)(gx + ux * 1.04f * u), fyy = (int)(gy + uy * 1.04f * u);
            int rad = (int)(0.045f * u * g_flash) + 5;
            int j, k;
            for (j = -rad; j <= rad; j++) {
                for (k = -rad; k <= rad; k++) {
                    float d = sqrtf((float)(j * j + k * k));
                    if (d > (float)rad) continue;
                    int col = fx + k, row = fyy + j;
                    if (col < 0 || col >= g_fw || row < 0 || row >= g_fh) continue;
                    float a = (1.0f - d / (float)rad) * g_flash;
                    uint32_t c = g_fb[row * g_fw + col];
                    g_fb[row * g_fw + col] = rgb((int)((c >> 16) & 255) + (int)(240 * a),
                                                 (int)((c >> 8) & 255) + (int)(190 * a),
                                                 (int)(c & 255) + (int)(110 * a));
                }
            }
        }
    }

'''

src = src[:wa] + weapon + src[wb:]
io.open(p, "w", encoding="utf-8", newline="\n").write(src)
print("patched")