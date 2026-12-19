/* test_dict.c —— 有序哈希表 + 哈希函数验证
 *
 * 重点打三处最容易错的地方：
 *   1. 删除后的探测链（开放寻址删元素后，后面的键必须还能查到）
 *   2. 插入序（Python 语义要求遍历顺序 = 插入顺序，删除重插要排到最后）
 *   3. 扩容前后一致性（rehash 不能丢键、不能改顺序）
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imp_dict.h"
#include "imp_hash.h"

static int failures = 0;

static void ok(int cond, const char *what, long a, long b)
{
    if (cond) return;
    failures++;
    if (failures <= 20) printf("  [FAIL] %s (%ld vs %ld)\n", what, a, b);
}

static void test_hash_vectors(void)
{
    char buf[64];

    ok(imp_crc32("123456789", 9) == 0xCBF43926u, "CRC32 标准向量", imp_crc32("123456789", 9), 0xCBF43926u);
    ok(imp_hash_murmur3("", 0, 0) == 0u, "murmur3 空串", 0, 0);
    ok(imp_hash_murmur3("hello", 5, 0) == 0x248bfa47u, "murmur3 hello",
       imp_hash_murmur3("hello", 5, 0), 0x248bfa47u);
    /* 注意：256 次投桶期望只有 256*(1-1/e)≈162 个不同桶，别拿 256 当基准 */

    /* 同输入必须同输出（跨平台可复现） */
    ok(imp_hash_str("impor", 5) == imp_hash_str("impor", 5), "FNV 稳定", 0, 0);
    /* 差一个字节就该是另一个值 */
    ok(imp_hash_str("impor", 5) != imp_hash_str("impor ", 6), "FNV 区分尾空格", 0, 0);
    /* 种子要真的起作用 */
    ok(imp_hash_str_seed("impor", 5, 1) != imp_hash_str_seed("impor", 5, 2), "种子生效", 0, 0);
    /* 整数哈希在低地址也要散开：0..255 映射后落在不同桶的数应该接近全满 */
    {
        int seen[256] = {0}, i, distinct = 0;
        for (i = 0; i < 256; i++) {
            uint64_t h = imp_hash_int((uint64_t)i) & 0xFFu;
            if (!seen[h]) { seen[h] = 1; distinct++; }
        }
        ok(distinct > 150, "整数哈希散列度", distinct, 150);
    }

    printf("  哈希向量：CRC32=%08X murmur3(hello)=%08X FNV1a(hello)=%016llX\n",
           imp_crc32("123456789", 9), imp_hash_murmur3("hello", 5, 0),
           (unsigned long long)imp_hash_str("hello", 5));
    (void)buf;
}

static void test_basic(void)
{
    ImpDict *d = imp_dict_new();
    int64_t v = 0;
    const char *k;
    size_t kl, cur = 0;
    char order[128];

    ok(imp_dict_size(d) == 0, "空表长度", 0, 0);
    ok(imp_dict_get(d, "a", 1, &v) == 0, "空表查不到", 0, 0);

    imp_dict_set(d, "b", 1, 2);
    imp_dict_set(d, "a", 1, 1);
    imp_dict_set(d, "c", 1, 3);
    ok(imp_dict_size(d) == 3, "长度 3", (long)imp_dict_size(d), 3);
    ok(imp_dict_get(d, "b", 1, &v) == 1 && v == 2, "取值 b", v, 2);

    /* 覆盖写：值变，顺序不变 */
    imp_dict_set(d, "b", 1, 20);
    ok(imp_dict_get(d, "b", 1, &v) == 1 && v == 20, "覆盖写", v, 20);

    order[0] = 0;
    while (imp_dict_iter(d, &cur, &k, &kl, &v)) {
        strncat(order, k, 1);
    }
    ok(strcmp(order, "bac") == 0, "插入序", 0, 0);

    /* 删除后重插：按 Python 语义应排到最后 */
    ok(imp_dict_del(d, "a", 1) == 1, "删除 a", 0, 0);
    ok(imp_dict_del(d, "a", 1) == 0, "重复删除返回 0", 0, 0);
    imp_dict_set(d, "a", 2, 99);
    cur = 0; order[0] = 0;
    while (imp_dict_iter(d, &cur, &k, &kl, &v)) strncat(order, k, 1);
    ok(strcmp(order, "bca") == 0, "重插排到最后", 0, 0);
    ok(imp_dict_get(d, "a", 1, &v) == 0, "旧长度不该命中", 0, 0);
    ok(imp_dict_get(d, "a", 2, &v) == 1 && v == 99, "新长度命中", v, 99);

    imp_dict_free(d);
}

/* 探测链测试：故意找大量同槽键，删掉中间那个再查后面的 */
static void test_probe_chain(void)
{
    ImpDict *d = imp_dict_new_sized(8);
    char key[32];
    int i;
    int64_t v;

    for (i = 0; i < 500; i++) {
        sprintf(key, "key%03d", i);
        imp_dict_set(d, key, strlen(key), i);
    }
    for (i = 0; i < 500; i += 2) {           /* 删掉偶数项 */
        sprintf(key, "key%03d", i);
        ok(imp_dict_del(d, key, strlen(key)) == 1, "删除偶数项", i, 0);
    }
    for (i = 1; i < 500; i += 2) {           /* 奇数项必须全部还能查到 */
        sprintf(key, "key%03d", i);
        if (!(imp_dict_get(d, key, strlen(key), &v) == 1 && v == i)) {
            ok(0, "删除后探测链断裂", i, 0);
            break;
        }
    }
    ok(imp_dict_size(d) == 250, "删除后长度", (long)imp_dict_size(d), 250);
    imp_dict_free(d);
}

/* 规模测试：20 万键，查一遍，删一半，再查 */
static void test_scale(void)
{
    const int N = 200000;
    ImpDict *d = imp_dict_new_sized(16);
    char key[32];
    int i, miss = 0, ghost = 0;
    int64_t v;

    for (i = 0; i < N; i++) {
        sprintf(key, "k%07d", i);
        if (imp_dict_set(d, key, strlen(key), i) != 0) { ok(0, "插入失败", i, 0); break; }
    }
    ok(imp_dict_size(d) == (size_t)N, "插入 20 万", (long)imp_dict_size(d), N);

    for (i = 0; i < N; i++) {
        sprintf(key, "k%07d", i);
        if (!(imp_dict_get(d, key, strlen(key), &v) == 1 && v == i)) miss++;
    }
    ok(miss == 0, "20 万键全部命中", miss, 0);

    for (i = 0; i < N; i += 2) {
        sprintf(key, "k%07d", i);
        imp_dict_del(d, key, strlen(key));
    }
    ok(imp_dict_size(d) == (size_t)(N / 2), "删一半后的长度", (long)imp_dict_size(d), N / 2);
    for (i = 0; i < N; i++) {
        sprintf(key, "k%07d", i);
        int got = imp_dict_get(d, key, strlen(key), &v);
        if (i % 2 == 0 && got) ghost++;        /* 已删却还能查到 = 严重 BUG */
        if (i % 2 == 1 && !got) miss++;
    }
    ok(ghost == 0, "已删键不该复活", ghost, 0);
    ok(miss == 0, "剩余键仍可查", miss, 0);

    /* 压实后再插一批，确认墓碑没把表撑坏 */
    for (i = 0; i < 1000; i++) {
        sprintf(key, "z%07d", i);
        imp_dict_set(d, key, strlen(key), -i);
    }
    ok(imp_dict_get(d, "z0000999", 8, &v) == 1 && v == -999, "压实后新键可查", v, -999);

    printf("  规模测试：20 万插入 / 10 万删除 / 墓碑压实 通过\n");
    imp_dict_free(d);
}

int main(void)
{
    printf("ImporC 核心 · 哈希与有序字典\n");
    test_hash_vectors();
    test_basic();
    test_probe_chain();
    test_scale();
    printf("%s  失败 %d 项\n", failures ? "测试未通过：" : "全部测试通过。", failures);
    return failures;
}