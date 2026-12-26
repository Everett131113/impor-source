/* imp_dict.c —— ImporC 核心 · 有序哈希表实现
 *
 * 关键不变量（改代码前先看这三条）：
 *   1. index[] 的容量永远是 2 的幂，mask = 容量 - 1，取槽只用 & mask。
 *   2. index 里存的是 items 下标 + 1；0 是空槽，所以 items[0] 的下标编码是 1。
 *   3. 只有 effective(有效 + 墓碑) 超过 70% 容量才重建；重建同时压实 items，
 *      所以墓碑不会无限堆积。
 */
#include "imp_dict.h"
#include "imp_hash.h"

#include <stdlib.h>
#include <string.h>

#define IMP_DICT_MIN_CAP   8
#define IMP_DICT_LOAD_NUM  7
#define IMP_DICT_LOAD_DEN 10

static size_t next_pow2(size_t v)
{
    size_t n = IMP_DICT_MIN_CAP;
    while (n < v) n <<= 1;
    return n;
}

int imp_dict_init(ImpDict *d, size_t hint)
{
    if (!d) return -1;
    memset(d, 0, sizeof(*d));
    d->icap = hint ? next_pow2(hint) : IMP_DICT_MIN_CAP;
    d->items = (ImpDictItem *)calloc(d->icap, sizeof(ImpDictItem));
    d->index = (uint32_t *)calloc(d->icap, sizeof(uint32_t));
    if (!d->items || !d->index) {
        free(d->items);
        free(d->index);
        memset(d, 0, sizeof(*d));
        return -1;
    }
    d->mask = d->icap - 1;
    d->seed = 0xcbf29ce484222325ULL;
    return 0;
}

ImpDict *imp_dict_new_sized(size_t hint)
{
    ImpDict *d = (ImpDict *)calloc(1, sizeof(ImpDict));
    if (!d) return NULL;
    d->icap = hint ? next_pow2(hint) : IMP_DICT_MIN_CAP;
    d->items = (ImpDictItem *)calloc(d->icap, sizeof(ImpDictItem));
    d->index = (uint32_t *)calloc(d->icap, sizeof(uint32_t));
    if (!d->items || !d->index) {
        free(d->items);
        free(d->index);
        free(d);
        return NULL;
    }
    d->mask = d->icap - 1;
    d->seed = 0xcbf29ce484222325ULL;
    return d;
}

ImpDict *imp_dict_new(void) { return imp_dict_new_sized(IMP_DICT_MIN_CAP); }

void imp_dict_clear(ImpDict *d)
{
    size_t i;
    if (!d) return;
    for (i = 0; i < d->n; i++) {
        free(d->items[i].key);
        d->items[i].key = NULL;
        d->items[i].dead = 0;
    }
    d->n = 0;
    d->dead = 0;
    if (d->index) memset(d->index, 0, d->icap * sizeof(uint32_t));
}

/* 只释放字典自己的两张表，不碰结构体本身。
 * 内嵌在 GC 对象里的字典（imp_dict_init 就地初始化）必须用这个：
 * 对 &obj->d 调 imp_dict_free 会把 GC 块内部地址交给 free()，
 * CRT 堆链表当场被写坏，之后任何一次分配/释放都可能随机崩。 */
void imp_dict_release(ImpDict *d)
{
    if (!d) return;
    imp_dict_clear(d);
    free(d->items);
    free(d->index);
    d->items = NULL;
    d->index = NULL;
    d->n = 0;
    d->icap = 0;
    d->mask = 0;
    d->dead = 0;
}

void imp_dict_free(ImpDict *d)
{
    if (!d) return;
    imp_dict_clear(d);
    free(d->items);
    free(d->index);
    free(d);
}

/* 重建：新容量 cap，压实 items（丢掉墓碑），重算全部槽位 */
static int rebuild(ImpDict *d, size_t cap)
{
    ImpDictItem *ni;
    uint32_t *nidx;
    size_t i, j = 0;

    ni = (ImpDictItem *)calloc(cap, sizeof(ImpDictItem));
    nidx = (uint32_t *)calloc(cap, sizeof(uint32_t));
    if (!ni || !nidx) { free(ni); free(nidx); return -1; }

    for (i = 0; i < d->n; i++) {
        size_t slot;
        if (d->items[i].dead || !d->items[i].key) continue;
        ni[j] = d->items[i];
        slot = (size_t)(ni[j].hash & (uint64_t)(cap - 1));
        while (nidx[slot]) slot = (slot + 1) & (cap - 1);
        nidx[slot] = (uint32_t)(j + 1);
        j++;
    }

    /* 剩下没搬走的都是墓碑，先释放它们的键，再让整块旧 items 退役 */
    for (i = 0; i < d->n; i++) {
        if (d->items[i].dead || !d->items[i].key) free(d->items[i].key);
    }
    free(d->items);
    free(d->index);
    d->items = ni;
    d->index = nidx;
    d->icap = cap;
    d->mask = cap - 1;
    d->n = j;
    d->dead = 0;
    return 0;
}

static int grow_if_needed(ImpDict *d, size_t extra)
{
    size_t effective = d->n + extra;
    size_t cap = d->mask + 1;
    if ((effective + d->dead) * IMP_DICT_LOAD_DEN < cap * IMP_DICT_LOAD_NUM &&
        effective + d->dead < cap)
        return 0;
    return rebuild(d, cap * 2);
}

/* 查找槽位：返回槽下标，*found 表示是否命中 */
static size_t find_slot(const ImpDict *d, const void *key, size_t klen,
                        uint64_t hash, int *found)
{
    size_t slot = (size_t)(hash & (uint64_t)d->mask);
    for (;;) {
        uint32_t enc = d->index[slot];
        if (!enc) { *found = 0; return slot; }
        {
            const ImpDictItem *it = &d->items[enc - 1];
            if (it->hash == hash && it->klen == klen && !it->dead &&
                memcmp(it->key, key, klen) == 0) {
                *found = 1;
                return slot;
            }
        }
        slot = (slot + 1) & d->mask;
    }
}

int imp_dict_reserve(ImpDict *d, size_t want)
{
    size_t cap;
    if (!d) return -1;
    cap = d->mask + 1;
    if (want * IMP_DICT_LOAD_DEN / IMP_DICT_LOAD_NUM < cap) return 0;
    return rebuild(d, next_pow2(want * IMP_DICT_LOAD_DEN / IMP_DICT_LOAD_NUM + 1));
}

int imp_dict_set(ImpDict *d, const void *key, size_t klen, int64_t val)
{
    uint64_t h;
    size_t slot;
    int found;

    if (!d || (!key && klen)) return -1;
    h = imp_hash_str_seed(key, klen, d->seed);

    /* 已存在：原地改值，不改变插入序 */
    if (d->n) {
        slot = find_slot(d, key, klen, h, &found);
        if (found) {
            d->items[d->index[slot] - 1].val = val;
            return 0;
        }
    }

    if (grow_if_needed(d, 1) != 0) return -1;

    if (d->n == d->icap) {
        if (rebuild(d, d->icap * 2) != 0) return -1;
    }

    {
        char *copy = (char *)malloc(klen + 1);
        ImpDictItem *it;
        size_t i;
        if (!copy) return -1;
        if (klen) memcpy(copy, key, klen);
        copy[klen] = '\0';

        /* 插入序是语义的一部分：新键一律排到末尾。
           唯一的例外是“末尾正好是墓碑”，这时复用它不改变顺序，也不长表。 */
        if (d->n > 0 && d->items[d->n - 1].dead) {
            it = &d->items[d->n - 1];
            free(it->key);
            it->key = copy;
            it->klen = klen;
            it->hash = h;
            it->val = val;
            it->dead = 0;
            d->dead--;
        } else {
            it = &d->items[d->n++];
            it->key = copy;
            it->klen = klen;
            it->hash = h;
            it->val = val;
            it->dead = 0;
        }

        slot = (size_t)(h & (uint64_t)d->mask);
        while (d->index[slot]) slot = (slot + 1) & d->mask;
        d->index[slot] = (uint32_t)((size_t)(it - d->items) + 1);
    }
    return 0;
}

int imp_dict_get(const ImpDict *d, const void *key, size_t klen, int64_t *out)
{
    uint64_t h;
    size_t slot;
    int found;
    if (!d || d->n == d->dead) return 0;
    h = imp_hash_str_seed(key, klen, d->seed);
    slot = find_slot(d, key, klen, h, &found);
    if (!found) return 0;
    if (out) *out = d->items[d->index[slot] - 1].val;
    return 1;
}

int imp_dict_lookup(const ImpDict *d, const void *key, size_t klen,
                    size_t *item_index, uint64_t *hash, int64_t *out)
{
    uint64_t h;
    size_t slot;
    int found;
    if (!d || d->n == d->dead) return 0;
    h = imp_hash_str_seed(key, klen, d->seed);
    slot = find_slot(d, key, klen, h, &found);
    if (!found) return 0;
    if (item_index) *item_index = (size_t)(d->index[slot] - 1);
    if (hash) *hash = h;
    if (out) *out = d->items[d->index[slot] - 1].val;
    return 1;
}

int imp_dict_del(ImpDict *d, const void *key, size_t klen){
    uint64_t h;
    size_t slot;
    int found;
    ImpDictItem *it;

    if (!d || d->n == d->dead) return 0;
    h = imp_hash_str_seed(key, klen, d->seed);
    slot = find_slot(d, key, klen, h, &found);
    if (!found) return 0;

    it = &d->items[d->index[slot] - 1];
    it->dead = 1;
    d->index[slot] = 0;

    /* 删掉一个槽会在探测链上开个洞，后面的键就查不到了。
       做法：把从 slot 到链尾（第一个空槽）这一整段元素全部摘下来，
       再按各自的理想槽位重新插回去。段很短（负载 0.7 时平均 2~3 个），
       代价可忽略，但正确性一眼能看明白 —— 比各种“向后移位”的花活好验证。 */
    {
        uint32_t stackbuf[128];
        uint32_t *encs = stackbuf;
        size_t cnt = 0, capn = 128, s = (slot + 1) & d->mask, i;

        while (d->index[s]) {
            if (cnt == capn) {
                size_t ncap = capn * 2;
                uint32_t *nb;
                if (encs == stackbuf) {
                    nb = (uint32_t *)malloc(ncap * sizeof(uint32_t));
                    if (nb) memcpy(nb, encs, cnt * sizeof(uint32_t));
                } else {
                    nb = (uint32_t *)realloc(encs, ncap * sizeof(uint32_t));
                }
                if (!nb) break;                        /* 内存不足就退化成墓碑模式 */
                encs = nb;
                capn = ncap;
            }
            encs[cnt++] = d->index[s];
            d->index[s] = 0;
            s = (s + 1) & d->mask;
        }

        for (i = 0; i < cnt; i++) {
            uint32_t enc = encs[i];
            size_t want = (size_t)(d->items[enc - 1].hash & (uint64_t)d->mask);
            size_t w = want;
            while (d->index[w]) w = (w + 1) & d->mask;
            d->index[w] = enc;
        }
        if (encs != stackbuf) free(encs);
    }

    d->dead++;                                  /* n 是“已用槽数”，删一项只加墓碑 */

    /* 墓碑相对有效项过多就压实：把 items 里的空洞收掉，index 全量重建 */
    if (d->dead > 4 && d->dead * 2 > (d->n - d->dead)) rebuild(d, d->mask + 1);
    return 1;
}

size_t imp_dict_size(const ImpDict *d) { return d ? d->n - d->dead : 0; }

int imp_dict_iter(const ImpDict *d, size_t *cursor,
                  const char **key, size_t *klen, int64_t *val)
{
    if (!d || !cursor) return 0;
    while (*cursor < d->n) {
        const ImpDictItem *it = &d->items[(*cursor)++];
        if (it->dead || !it->key) continue;
        if (key) *key = it->key;
        if (klen) *klen = it->klen;
        if (val) *val = it->val;
        return 1;
    }
    return 0;
}