import io, sys, re
p = r"C:\Users\41482\Desktop\Impor_Master_Files\Igame\native\raid3d.c"
src = io.open(p, encoding="utf-8").read()

new_weapon = '''    // 枪械视模
    {
        float s = (float)g_fh;
        float rec = g_flash * 0.030f;
        float swx = sinf(g_walk * 3.1f) * 0.010f;
        float ax = (float)g_fw * 0.575f + swx * s;
        float ay = (float)g_fh + 0.05f * s - rec * s;
        // 后手
        quadf(ax + 0.29f * s, ay - 0.15f * s, ax + 0.45f * s, ay - 0.05f * s,
              ax + 0.43f * s, ay + 0.03f * s, ax + 0.27f * s, ay - 0.05f * s, 150, 124, 106, 1.0f);
        // 枪托
        quadf(ax + 0.15f * s, ay - 0.19f * s, ax + 0.41f * s, ay - 0.09f * s,
              ax + 0.43f * s, ay + 0.05f * s, ax + 0.17f * s, ay - 0.05f * s, 44, 46, 52, 1.0f);
        // 机匣
        quadf(ax + 0.01f * s, ay - 0.29f * s, ax + 0.29f * s, ay - 0.21f * s,
              ax + 0.33f * s, ay - 0.07f * s, ax + 0.03f * s, ay - 0.15f * s, 58, 60, 66, 1.0f);
        // 上导轨高光
        quadf(ax + 0.02f * s, ay - 0.30f * s, ax + 0.29f * s, ay - 0.22f * s,
              ax + 0.29f * s, ay - 0.20f * s, ax + 0.02f * s, ay - 0.28f * s, 122, 126, 134, 1.0f);
        // 弹匣
        quadf(ax + 0.19f * s, ay - 0.09f * s, ax + 0.29f * s, ay - 0.06f * s,
              ax + 0.25f * s, ay + 0.09f * s, ax + 0.15f * s, ay + 0.06f * s, 38, 40, 46, 1.0f);
        // 护木
        quadf(ax - 0.07f * s, ay - 0.35f * s, ax + 0.09f * s, ay - 0.31f * s,
              ax + 0.11f * s, ay - 0.21f * s, ax - 0.05f * s, ay - 0.25f * s, 52, 54, 60, 1.0f);
        // 枪管
        quadf(ax - 0.22f * s, ay - 0.45f * s, ax - 0.11f * s, ay - 0.43f * s,
              ax - 0.02f * s, ay - 0.32f * s, ax - 0.13f * s, ay - 0.34f * s, 32, 34, 38, 1.0f);
        // 前手
        quadf(ax - 0.15f * s, ay - 0.23f * s, ax + 0.01f * s, ay - 0.21f * s,
              ax + 0.01f * s, ay - 0.13f * s, ax - 0.15f * s, ay - 0.15f * s, 158, 130, 110, 1.0f);
        // 瞄具
        quadf(ax + 0.07f * s, ay - 0.37f * s, ax + 0.17f * s, ay - 0.34f * s,
              ax + 0.17f * s, ay - 0.29f * s, ax + 0.07f * s, ay - 0.32f * s, 28, 30, 36, 1.0f);
        {
            int dx = (int)(ax + 0.12f * s), dy = (int)(ay - 0.332f * s);
            int k, j;
            for (j = -2; j <= 2; j++) {
                for (k = -2; k <= 2; k++) {
                    if (j * j + k * k > 5) continue;
                    int px2 = dx + k, py2 = dy + j;
                    if (px2 >= 0 && px2 < g_fw && py2 >= 0 && py2 < g_fh)
                        g_fb[py2 * g_fw + px2] = rgb(212, 66, 56);
                }
            }
        }
        // 枪口火光
        if (g_flash > 0.02f) {
            int fx = (int)(ax - 0.20f * s), fyy = (int)(ay - 0.47f * s);
            int rad = (int)(0.055f * s * g_flash) + 5;
            int j, k;
            for (j = -rad; j <= rad; j++) {
                for (k = -rad; k <= rad; k++) {
                    float d = sqrtf((float)(j * j + k * k));
                    if (d > (float)rad) continue;
                    int col = fx + k, row = fyy + j;
                    if (col < 0 || col >= g_fw || row < 0 || row >= g_fh) continue;
                    float a = (1.0f - d / (float)rad) * g_flash;
                    uint32_t c = g_fb[row * g_fw + col];
                    int r = (int)((c >> 16) & 255) + (int)(235 * a);
                    int g = (int)((c >> 8) & 255) + (int)(186 * a);
                    int b = (int)(c & 255) + (int)(112 * a);
                    g_fb[row * g_fw + col] = rgb(r, g, b);
                }
            }
        }
    }

'''

a = src.index("    // 枪械视模")
b = src.index("    // 渐晕 / 调色")
src = src[:a] + new_weapon + src[b:]
io.open(p, "w", encoding="utf-8", newline="\n").write(src)
print("weapon replaced", a, b)