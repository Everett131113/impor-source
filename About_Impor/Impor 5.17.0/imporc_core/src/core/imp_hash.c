/* imp_hash.c —— ImporC 核心 · 哈希函数实现
 *
 * 全部算法都是公开标准，输出在各平台、各编译器上必须逐位一致。
 * tests/test_hash.c 里钉了已知测试向量（"hello" / "" / CRC 标准字符串）。
 */
#include "imp_hash.h"

#include <string.h>

#define FNV_OFFSET 0xcbf29ce484222325ULL
#define FNV_PRIME  0x100000001b3ULL

uint64_t imp_hash_str(const void *data, size_t len)
{
    return imp_hash_str_seed(data, len, FNV_OFFSET);
}

uint64_t imp_hash_str_seed(const void *data, size_t len, uint64_t seed)
{
    const unsigned char *p = (const unsigned char *)data;
    uint64_t h = seed;
    size_t i;
    for (i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= FNV_PRIME;
    }
    return h;
}

uint64_t imp_hash_int(uint64_t v)
{
    /* splitmix64 的收尾混合：位扩散好、无分支、可内联 */
    v += 0x9e3779b97f4a7c15ULL;
    v = (v ^ (v >> 30)) * 0xbf58476d1ce4e5b9ULL;
    v = (v ^ (v >> 27)) * 0x94d049bb133111ebULL;
    return v ^ (v >> 31);
}

uint64_t imp_hash_combine(uint64_t a, uint64_t b)
{
    return imp_hash_int(a ^ (b + 0x9e3779b97f4a7c15ULL + (a << 6) + (a >> 2)));
}

uint32_t imp_hash_djb2(const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    uint32_t h = 5381u;
    size_t i;
    for (i = 0; i < len; i++) h = ((h << 5) + h) + p[i];
    return h;
}

uint32_t imp_hash_sdbm(const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    uint32_t h = 0;
    size_t i;
    for (i = 0; i < len; i++) h = p[i] + (h << 6) + (h << 16) - h;
    return h;
}

static uint32_t rotl32(uint32_t x, int r) { return (x << r) | (x >> (32 - r)); }

uint32_t imp_hash_murmur3(const void *data, size_t len, uint32_t seed)
{
    const unsigned char *p = (const unsigned char *)data;
    uint32_t h = seed;
    size_t nblocks = len / 4, i;

    for (i = 0; i < nblocks; i++) {
        uint32_t k = (uint32_t)p[i * 4] | ((uint32_t)p[i * 4 + 1] << 8) |
                     ((uint32_t)p[i * 4 + 2] << 16) | ((uint32_t)p[i * 4 + 3] << 24);
        k *= 0xcc9e2d51u;
        k = rotl32(k, 15);
        k *= 0x1b873593u;
        h ^= k;
        h = rotl32(h, 13);
        h = h * 5u + 0xe6546b64u;
    }

    {
        const unsigned char *tail = p + nblocks * 4;
        uint32_t k = 0;
        switch (len & 3) {
        case 3: k ^= (uint32_t)tail[2] << 16; /* fall through */
        case 2: k ^= (uint32_t)tail[1] << 8;  /* fall through */
        case 1: k ^= (uint32_t)tail[0];
            k *= 0xcc9e2d51u;
            k = rotl32(k, 15);
            k *= 0x1b873593u;
            h ^= k;
        }
    }

    h ^= (uint32_t)len;
    h ^= h >> 16;
    h *= 0x85ebca6bu;
    h ^= h >> 13;
    h *= 0xc2b2ae35u;
    h ^= h >> 16;
    return h;
}

/* CRC-32/ISO-HDLC：多项式 0xEDB88320 反射，初值 0xFFFFFFFF，末尾取反。
   表在第一次调用时生成（256 项，开销可忽略），避免再抄一张 256 行的常量表。 */
static uint32_t crc_table[256];
static int crc_ready = 0;

static void crc_init(void)
{
    uint32_t i, j, c;
    for (i = 0; i < 256; i++) {
        c = i;
        for (j = 0; j < 8; j++)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        crc_table[i] = c;
    }
    crc_ready = 1;
}

uint32_t imp_crc32_update(uint32_t crc, const void *data, size_t len)
{
    const unsigned char *p = (const unsigned char *)data;
    size_t i;
    if (!crc_ready) crc_init();
    crc = ~crc;
    for (i = 0; i < len; i++)
        crc = crc_table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    return ~crc;
}

uint32_t imp_crc32(const void *data, size_t len)
{
    return imp_crc32_update(0u, data, len);
}