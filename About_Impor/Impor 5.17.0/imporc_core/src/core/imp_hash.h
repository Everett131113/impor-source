/* imp_hash.h —— ImporC 核心 · 哈希函数
 *
 * 为什么自己写：Impor 的 dict/set 需要对字符串和整数用同一套哈希，
 * 而且要能在解释器（Python 侧）和 C 后端算出完全一致的值 ——
 * 一旦哈希不同，序列化出来的 dict 顺序就变，跨端复现就废了。
 * 所以这里把算法钉死，不用实现相关的 std::hash / 平台库。
 */
#ifndef IMP_HASH_H
#define IMP_HASH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* FNV-1a 64 位：Impor 字符串的默认哈希 */
uint64_t imp_hash_str(const void *data, size_t len);

/* FNV-1a 64 位，种子可变：用于防止哈希碰撞攻击（运行时随机种子） */
uint64_t imp_hash_str_seed(const void *data, size_t len, uint64_t seed);

/* 整数的混合哈希（splitmix64 末轮），保证 0..n 均匀散开 */
uint64_t imp_hash_int(uint64_t v);

/* 组合两个哈希（用于 tuple 键） */
uint64_t imp_hash_combine(uint64_t a, uint64_t b);

/* 其它常用算法，给标准库和测试用 */
uint32_t imp_hash_djb2(const void *data, size_t len);
uint32_t imp_hash_sdbm(const void *data, size_t len);
uint32_t imp_hash_murmur3(const void *data, size_t len, uint32_t seed);
uint32_t imp_crc32(const void *data, size_t len);          /* 标准 CRC-32/ISO-HDLC */
uint32_t imp_crc32_update(uint32_t crc, const void *data, size_t len);

#ifdef __cplusplus
}
#endif
#endif /* IMP_HASH_H */