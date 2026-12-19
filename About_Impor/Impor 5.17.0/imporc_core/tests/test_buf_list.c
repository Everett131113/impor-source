/* test_buf_list.c —— 字节缓冲 / 字符串查询 / 动态数组验证 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imp_buf.h"
#include "imp_list.h"

static int failures = 0;

static void ok(int cond, const char *what, long a, long b)
{
    if (cond) return;
    failures++;
    if (failures <= 20) printf("  [FAIL] %s (%ld vs %ld)\n", what, a, b);
}

static void test_buf(void)
{
    ImpBuf b;
    imp_buf_init(&b);

    ok(strcmp(imp_buf_cstr(&b), "") == 0, "空缓冲即空串", 0, 0);
    imp_buf_puts(&b, "Impor");
    imp_buf_putc(&b, ' ');
    imp_buf_puts(&b, "核心");
    ok(b.len == 5 + 1 + 6, "中英混排字节数", (long)b.len, 12);
    ok(strcmp(imp_buf_cstr(&b), "Impor 核心") == 0, "内容正确", 0, 0);

    /* 码位追加 */
    imp_buf_clear(&b);
    imp_buf_putrune(&b, 0x4E2D);              /* 中 */
    imp_buf_putrune(&b, 0x1F600);             /* 😀 */
    ok(b.len == 3 + 4, "码位追加字节数", (long)b.len, 7);
    ok(imp_u8_len(b.p, b.len) == 2, "码位数 2", (long)imp_u8_len(b.p, b.len), 2);

    /* 整数与格式化 */
    imp_buf_clear(&b);
    imp_buf_put_int(&b, -9223372036854775807LL);
    ok(strcmp(imp_buf_cstr(&b), "-9223372036854775807") == 0, "INT64_MIN+1", 0, 0);
    imp_buf_clear(&b);
    imp_buf_put_int(&b, 0);
    ok(strcmp(imp_buf_cstr(&b), "0") == 0, "零", 0, 0);

    imp_buf_clear(&b);
    imp_buf_printf(&b, "n=%d s=%s x=%x c=%c pct=%%", 42, "ok", 255, 'Z');
    ok(strcmp(imp_buf_cstr(&b), "n=42 s=ok x=ff c=Z pct=%") == 0, "printf", 0, 0);
    printf("  printf 结果：%s\n", imp_buf_cstr(&b));

    /* 大拼接：20 万次，验证摊还 O(1) 不炸 */
    imp_buf_clear(&b);
    {
        int i;
        for (i = 0; i < 200000; i++) imp_buf_putc(&b, (char)('a' + (i % 26)));
        ok(b.len == 200000, "20 万次追加长度", (long)b.len, 200000);
        ok(b.cap < 200000 * 3, "容量未失控（翻倍增长）", (long)b.cap, 600000);
    }
    printf("  20 万次追加后 cap=%zu（线性 realloc 会是 200001）\n", b.cap);

    /* detach 后所有权转移 */
    {
        char *s = imp_buf_detach(&b);
        ok(s && strlen(s) == 200000, "detach 长度", s ? (long)strlen(s) : -1, 200000);
        ok(b.len == 0 && b.p == NULL, "detach 后缓冲已清空", 0, 0);
        free(s);
    }
    imp_buf_free(&b);
}

static void test_strops(void)
{
    const char *s = "Hello, Impor!";
    size_t len = strlen(s);
    ImpBuf b;

    ok(imp_str_find(s, len, "Impor", 5) == 7, "find 命中", (long)imp_str_find(s, len, "Impor", 5), 7);
    ok(imp_str_find(s, len, "zzz", 3) == (size_t)-1, "find 未命中", 0, 0);
    ok(imp_str_startswith(s, len, "Hello"), "startswith", 0, 0);
    ok(!imp_str_startswith(s, len, "hello"), "startswith 区分大小写", 0, 0);
    ok(imp_str_endswith(s, len, "Impor!"), "endswith", 0, 0);

    imp_buf_init(&b);
    /* 按码位切片：中文一个字 3 字节，切错就会切出半个字符 */
    imp_str_slice(&b, "中文测试", 12, 1, 3);
    ok(strcmp(imp_buf_cstr(&b), "文测") == 0, "中文切片", 0, 0);
    imp_str_slice(&b, "abcdef", 6, -2, -1);
    ok(strcmp(imp_buf_cstr(&b), "e") == 0, "负下标切片", 0, 0);
    imp_str_slice(&b, "abc", 3, 1, 99);
    ok(strcmp(imp_buf_cstr(&b), "bc") == 0, "越界夹住", 0, 0);
    imp_str_slice(&b, "abc", 3, 2, 1);
    ok(strcmp(imp_buf_cstr(&b), "") == 0, "逆序区间为空", 0, 0);
    imp_buf_free(&b);
}

static void test_list(void)
{
    ImpList l, sl;
    size_t i;
    int64_t v;

    imp_list_init(&l);
    ok(imp_list_len(&l) == 0, "空表长度", 0, 0);
    ok(imp_list_pop(&l, -7) == -7, "空表 pop 返回默认值", 0, 0);

    for (i = 0; i < 100000; i++) imp_list_push(&l, (int64_t)i);
    ok(imp_list_len(&l) == 100000, "10 万次追加", (long)imp_list_len(&l), 100000);
    ok(imp_list_get(&l, 99999, -1) == 99999, "末元素", 0, 0);
    ok(imp_list_get(&l, 100000, -1) == -1, "越界读返回默认值", 0, 0);

    /* 插入 / 删除 保持顺序 */
    imp_list_insert(&l, 0, -1);
    ok(imp_list_get(&l, 0, 0) == -1 && imp_list_get(&l, 1, 0) == 0, "头部插入", 0, 0);
    imp_list_remove(&l, 0, &v);
    ok(v == -1 && imp_list_get(&l, 0, 0) == 0, "头部删除", 0, 0);

    /* 切片 */
    imp_list_init(&sl);
    imp_list_slice(&sl, &l, 10, 15);
    ok(imp_list_len(&sl) == 5 && imp_list_get(&sl, 0, -1) == 10 &&
       imp_list_get(&sl, 4, -1) == 14, "切片 [10,15)", 0, 0);
    imp_list_slice(&sl, &l, -3, -1);
    ok(imp_list_len(&sl) == 2 && imp_list_get(&sl, 0, -1) == 99997, "负下标切片", 0, 0);
    imp_list_slice(&sl, &l, 5, 999999);
    ok(imp_list_len(&sl) == 99995, "越界切片夹住", (long)imp_list_len(&sl), 99995);
    imp_list_free(&sl);

    /* 查找 / 反转 / 排序 */
    ok(imp_list_index_of(&l, 500, 0) == 500, "查找 500", 0, 0);
    ok(imp_list_index_of(&l, 500, 600) == (size_t)-1, "从 600 起找不到 500", 0, 0);
    imp_list_reverse(&l);
    ok(imp_list_get(&l, 0, -1) == 99999, "反转后首元素", 0, 0);
    imp_list_sort(&l, NULL);
    ok(imp_list_get(&l, 0, -1) == 0 && imp_list_get(&l, 99999, -1) == 99999, "排序", 0, 0);

    imp_list_clear(&l);
    ok(imp_list_len(&l) == 0, "clear", 0, 0);
    imp_list_free(&l);
}

int main(void)
{
    printf("ImporC 核心 · 缓冲 / 字符串 / 动态数组\n");
    test_buf();
    test_strops();
    test_list();
    printf("%s  失败 %d 项\n", failures ? "测试未通过：" : "全部测试通过。", failures);
    return failures;
}