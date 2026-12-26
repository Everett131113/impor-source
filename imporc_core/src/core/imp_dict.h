/* imp_dict.h —— ImporC 核心 · 有序哈希表
 *
 * 为什么必须是「有序」的：Python 3.7 起 dict 保证插入顺序，Impor 照抄这条语义。
 * 所以布局跟 CPython 3.6+ 一样，分两层：
 *
 *     items[]  —— 按插入顺序排列的键值对（遍历、len、切片都走它）
 *     index[]  —— 开放寻址的槽位表，只存 items 的下标 + 1（0 表示空槽）
 *
 * 好处：插入序天然有序，删除只打墓碑，重建 index 时顺手压实 items。
 */
#ifndef IMP_DICT_H
#define IMP_DICT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char    *key;      /* 本表持有的副本；NULL 且 dead=0 表示空位 */
    size_t   klen;
    uint64_t hash;
    int64_t  val;      /* 也可存指针：Impor 的 zval 后续就放这里 */
    uint8_t  dead;     /* 1 = 已删除的墓碑 */
} ImpDictItem;

typedef struct {
    ImpDictItem *items;
    size_t       n;        /* items 已用槽数（= 有效键值对 + 墓碑） */
    size_t       icap;     /* items 容量 */
    size_t       dead;     /* 其中墓碑的数量 */
    uint32_t    *index;    /* 槽位表，容量 = mask + 1 */
    size_t       mask;
    uint64_t     seed;     /* 哈希种子，运行时可随机化 */
} ImpDict;

/* 生命周期 */
ImpDict *imp_dict_new(void);
ImpDict *imp_dict_new_sized(size_t hint);
/* 就地初始化（对象内嵌字典时用，省一次 malloc） */
int      imp_dict_init(ImpDict *d, size_t hint);
void     imp_dict_free(ImpDict *d);
void     imp_dict_release(ImpDict *d);   /* 只放 items/index，不 free 结构体 */

/* 基本操作。返回 0 成功，-1 失败（内存不足）。 */
int    imp_dict_set(ImpDict *d, const void *key, size_t klen, int64_t val);
/* 找到返回 1 并写 *out；没有返回 0。 */
int    imp_dict_get(const ImpDict *d, const void *key, size_t klen, int64_t *out);
/* 同 imp_dict_get，但额外给出 items 下标与键哈希——给解释器的全局名内联缓存校验用。
 * 命中返回 1；未命中返回 0。校验不靠「下标没变」这种假设，靠 hash+klen+key 三件套。 */
int    imp_dict_lookup(const ImpDict *d, const void *key, size_t klen,
                       size_t *item_index, uint64_t *hash, int64_t *out);
/* 删除，删掉了返回 1，原本没有返回 0。 */
int    imp_dict_del(ImpDict *d, const void *key, size_t klen);
size_t imp_dict_size(const ImpDict *d);
void   imp_dict_clear(ImpDict *d);

/* 按插入序遍历。*cursor 初值 0，返回 1 表示取到一项，0 表示遍历结束。 */
int imp_dict_iter(const ImpDict *d, size_t *cursor,
                  const char **key, size_t *klen, int64_t *val);

/* 预留容量，避免批量插入时反复重建 */
int imp_dict_reserve(ImpDict *d, size_t want);

#ifdef __cplusplus
}
#endif
#endif /* IMP_DICT_H */