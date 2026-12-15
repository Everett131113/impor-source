/* test_unicode.c —— ImporC 核心 Unicode 子系统验证
 *
 * 干三件事：
 *   1. 调用库自带的一致性自检 imp_uc_selftest()
 *   2. 对全部 111.4 万个码位做 UTF-8 编解码往返
 *   3. 抽样做 NFD/NFC 往返 + 大小写 + 宽度抽查
 * 全过返回 0，退出码即失败项数（>255 截断）。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imp_unicode.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static int failures = 0;

static void ok(int cond, const char *what, unsigned long a, unsigned long b)
{
    if (cond) return;
    failures++;
    if (failures <= 20)
        printf("  [FAIL] %s  (0x%lX vs 0x%lX)\n", what, a, b);
}

/* 1. UTF-8 全码位往返 */
static void test_utf8_roundtrip(void)
{
    ImpRune cp;
    long tested = 0;
    for (cp = 0; cp <= 0x10FFFFu; cp++) {
        char buf[8];
        size_t w, used = 0;
        ImpRune back;
        if (cp >= 0xD800u && cp <= 0xDFFFu) {          /* 代理码位必须编码失败 */
            ok(imp_u8_encode(cp, buf) == 0, "代理码位不该能编码", cp, 0);
            continue;
        }
        w = imp_u8_encode(cp, buf);
        ok(w >= 1 && w <= 4, "编码长度", cp, w);
        back = imp_u8_decode(buf, w, &used);
        ok(back == cp && used == w, "往返", cp, back);
        tested++;
    }
    printf("  UTF-8 往返：%ld 个码位通过\n", tested);

    /* 非法输入必须被拒绝，而不是悄悄解码成别的东西 */
    {
        size_t used = 0;
        ok(imp_u8_decode("\xC0\xAF", 2, &used) == IMP_RUNE_ERROR, "超长编码要拒绝", 0, 0);
        ok(imp_u8_decode("\xED\xA0\x80", 3, &used) == IMP_RUNE_ERROR, "代理 UTF-8 要拒绝", 0, 0);
        ok(imp_u8_decode("\xF5\x80\x80\x80", 4, &used) == IMP_RUNE_ERROR, ">U+10FFFF 要拒绝", 0, 0);
        ok(imp_u8_decode("\x80", 1, &used) == IMP_RUNE_ERROR, "孤立续字节要拒绝", 0, 0);
        ok(imp_u8_decode("\xE4\xB8", 2, &used) == IMP_RUNE_ERROR, "截断要拒绝", 0, 0);
        ok(!imp_u8_valid("\xE4\xB8", 2), "valid 判负", 0, 0);
        ok(imp_u8_valid("\xE4\xB8\xAD", 3), "valid 判正", 0, 0);
    }
}

/* 2. 归一化：NFD → NFC 必须回到原串（对已归一的字符串） */
static void test_normalize(void)
{
    static const char *const samples[] = {
        "Hello, World!",
        "\xC3\xA9",                          /* é */
        "e\xCC\x81",                         /* e + 组合尖音符 */
        "\xE1\xBB\x87",                      /* ệ (U+1EC7，二级分解) */
        "\xEA\xB0\x81",                      /* 각：谚文 LVT */
        "\xEF\xAC\x81",                      /* ﬁ 连字 */
        "\xE2\x84\xAB",                      /* Å  angstrom sign (U+212B) */
        "\xE4\xB8\xAD\xE6\x96\x87",          /* 中文 */
        "\xE0\xA4\x95\xE0\xA5\x8D\xE0\xA4\xB7", /* क्ष 天城文 */
    };
    size_t i;
    for (i = 0; i < sizeof(samples) / sizeof(samples[0]); i++) {
        size_t n1 = 0, n2 = 0;
        char *nfd = imp_u8_normalize(samples[i], strlen(samples[i]), IMP_NFD, &n1);
        char *nfc = nfd ? imp_u8_normalize(nfd, n1, IMP_NFC, &n2) : NULL;
        char *nfc2 = nfc ? imp_u8_normalize(nfc, n2, IMP_NFC, &n2) : NULL;
        ok(nfd != NULL && nfc != NULL, "归一化返回非空", i, 0);
        /* NFC 幂等 */
        if (nfc && nfc2) ok(memcmp(nfc, nfc2, n2) == 0, "NFC 幂等", i, 0);
        /* 已是 NFC 的样本要原样回来 */
        if (i == 0 || i == 1 || i == 4)
            ok(nfc && n2 == strlen(samples[i]) && memcmp(nfc, samples[i], n2) == 0,
               "NFC 还原", i, n2);
        free(nfd);
        free(nfc);
        free(nfc2);
    }
    printf("  归一化：%d 组样本检查完成\n", (int)i);
}

/* 3. 大小写 */
static void test_case(void)
{
    size_t n = 0;
    char *u = imp_u8_upper("\xC3\x9F", 2, &n);          /* ß */
    ok(u && n == 2 && memcmp(u, "SS", 2) == 0, "ß 大写变 SS", n, 0);
    free(u);

    u = imp_u8_upper("Impor \xE4\xB8\xAD\xE6\x96\x87", strlen("Impor \xE4\xB8\xAD\xE6\x96\x87"), &n);
    ok(u && strcmp(u, "IMPOR \xE4\xB8\xAD\xE6\x96\x87") == 0, "中英混排大写", 0, 0);
    free(u);

    u = imp_u8_lower("IMPOR", 5, &n);
    ok(u && strcmp(u, "impor") == 0, "ASCII 小写", 0, 0);
    free(u);

    u = imp_u8_casefold("\xC2\xB5", 2, &n);             /* µ → μ */
    ok(u && n == 2 && memcmp(u, "\xCE\xBC", 2) == 0, "µ 折叠成 μ", n, 0);
    free(u);

    ok(imp_uc_toupper(0xFF41u) == 0xFF21u, "全角 ａ → Ａ", 0, 0);
    ok(imp_uc_tolower(0x0410u) == 0x0430u, "西里尔 А → а", 0, 0);
}

/* 4. 宽度与杂项 */
static void test_misc(void)
{
    char nm[128];
    ok(imp_u8_display_width("\xE4\xB8\xAD\xE6\x96\x87", 6) == 4, "中文宽度 4", 0, 0);
    ok(imp_u8_display_width("abc", 3) == 3, "ASCII 宽度 3", 0, 0);
    ok(imp_uc_wcwidth(0x1F600u) == 2, "emoji 宽度 2", 0, 0);
    ok(imp_uc_is_ident_start(0x4E2Du), "中文可作标识符首字符", 0, 0);
    ok(!imp_uc_is_ident_start('1'), "数字不可作首字符", 0, 0);
    ok(imp_uc_is_ident_cont('1'), "数字可作后续字符", 0, 0);
    ok(imp_uc_is_private(0xE000u), "私用区识别", 0, 0);
    ok(!imp_uc_is_private(0xE0000u), "非法私用区", 0, 0);
    ok(imp_uc_name(0xAC01u, nm, sizeof(nm)) > 0 &&
       strcmp(nm, "HANGUL SYLLABLE GAG") == 0, "谚文算法名", 0, 0);
    printf("  宽度/标识符/名称：抽查完成\n");
}

int main(int argc, char **argv)
{
    char msg[256] = {0};
    int bad;
    double t0, t1;
    LARGE_INTEGER freq, c0, c1;

    (void)argc; (void)argv;
    QueryPerformanceFrequency(&freq);

    printf("ImporC 核心 · Unicode %s\n", IMP_UCD_VERSION);
    printf("码位记录 %d 条，分解 %d，组合 %d，折叠 %d，数字 %d\n",
           IMP_UCD_RECORDS,
           (int)(sizeof(imp_ucd_decomp) / sizeof(imp_ucd_decomp[0])),
           (int)imp_ucd_comp_len,
           (int)(sizeof(imp_ucd_fold) / sizeof(imp_ucd_fold[0])),
           (int)(sizeof(imp_ucd_numeric) / sizeof(imp_ucd_numeric[0])));

    QueryPerformanceCounter(&c0);
    bad = imp_uc_selftest(msg, sizeof(msg));
    QueryPerformanceCounter(&c1);
    t1 = (double)(c1.QuadPart - c0.QuadPart) * 1000.0 / (double)freq.QuadPart;
    if (bad) printf("  [FAIL] 自检：%s\n", msg);
    else printf("  自检：全部通过（%.1f ms）\n", t1);
    failures += bad;

    QueryPerformanceCounter(&c0);
    test_utf8_roundtrip();
    QueryPerformanceCounter(&c1);
    t0 = (double)(c1.QuadPart - c0.QuadPart) * 1000.0 / (double)freq.QuadPart;
    printf("  UTF-8 全码位耗时：%.1f ms（%.1f 万码位/秒）\n",
           t0, 1114112.0 / (t0 > 0 ? t0 : 1) * 1000.0 / 10000.0);

    test_normalize();
    test_case();
    test_misc();

    printf("%s  失败 %d 项\n", failures ? "测试未通过：" : "全部测试通过。", failures);
    return failures;
}