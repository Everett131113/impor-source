/* imp_list.c —— ImporC 核心 · 动态数组实现
 *
 * 取舍说明：插入/删除是 memmove，O(n)。这不是懒 ——
 * 列表的正确用法就是尾部追加；要在中间频繁插删，该用 deque 或链表，
 * 而不是把 list 做成一个什么都慢的混合体（这条也是 CPython 的结论）。
 */
#include "imp_list.h"

#include <stdlib.h>
#include <string.h>

#define IMP_LIST_MIN_CAP 8

void imp_list_init(ImpList *l)
{
    if (!l) return;
    l->v = NULL;
    l->len = 0;
    l->cap = 0;
    l->oom = 0;
}

void imp_list_free(ImpList *l)
{
    if (!l) return;
    free(l->v);
    imp_list_init(l);
}

void imp_list_clear(ImpList *l)
{
    if (!l) return;
    l->len = 0;
    l->oom = 0;
}

size_t imp_list_len(const ImpList *l) { return l ? l->len : 0; }

int imp_list_reserve(ImpList *l, size_t want)
{
    size_t cap;
    int64_t *nv;
    if (!l || l->oom) return -1;
    if (want <= l->cap) return 0;
    cap = l->cap ? l->cap : IMP_LIST_MIN_CAP;
    while (cap < want) {
        if (cap > (size_t)-1 / 2 / sizeof(int64_t)) { l->oom = 1; return -1; }
        cap *= 2;
    }
    nv = (int64_t *)realloc(l->v, cap * sizeof(int64_t));
    if (!nv) { l->oom = 1; return -1; }
    l->v = nv;
    l->cap = cap;
    return 0;
}

int imp_list_push(ImpList *l, int64_t v)
{
    if (!l || l->oom) return -1;
    if (imp_list_reserve(l, l->len + 1) != 0) return -1;
    l->v[l->len++] = v;
    return 0;
}

int64_t imp_list_pop(ImpList *l, int64_t dflt)
{
    if (!l || l->len == 0) return dflt;
    return l->v[--l->len];
}

int64_t imp_list_get(const ImpList *l, size_t i, int64_t dflt)
{
    if (!l || i >= l->len) return dflt;
    return l->v[i];
}

int imp_list_set(ImpList *l, size_t i, int64_t v)
{
    if (!l || i >= l->len) return -1;
    l->v[i] = v;
    return 0;
}

int imp_list_insert(ImpList *l, size_t i, int64_t v)
{
    if (!l || l->oom) return -1;
    if (i > l->len) i = l->len;
    if (imp_list_reserve(l, l->len + 1) != 0) return -1;
    memmove(l->v + i + 1, l->v + i, (l->len - i) * sizeof(int64_t));
    l->v[i] = v;
    l->len++;
    return 0;
}

int imp_list_remove(ImpList *l, size_t i, int64_t *out)
{
    if (!l || i >= l->len) return -1;
    if (out) *out = l->v[i];
    memmove(l->v + i, l->v + i + 1, (l->len - i - 1) * sizeof(int64_t));
    l->len--;
    return 0;
}

int imp_list_extend(ImpList *l, const int64_t *src, size_t n)
{
    if (!l || !src || n == 0) return 0;
    if (imp_list_reserve(l, l->len + n) != 0) return -1;
    memcpy(l->v + l->len, src, n * sizeof(int64_t));
    l->len += n;
    return 0;
}

void imp_list_reverse(ImpList *l)
{
    size_t i, j;
    if (!l || l->len < 2) return;
    for (i = 0, j = l->len - 1; i < j; i++, j--) {
        int64_t t = l->v[i];
        l->v[i] = l->v[j];
        l->v[j] = t;
    }
}

int imp_list_slice(ImpList *dst, const ImpList *src, long start, long end)
{
    long total;
    if (!dst) return -1;
    imp_list_clear(dst);
    if (!src) return 0;

    total = (long)src->len;
    if (start < 0) start += total;
    if (end < 0) end += total;
    if (start < 0) start = 0;
    if (end < 0) end = 0;
    if (start > total) start = total;
    if (end > total) end = total;
    if (end <= start) return 0;

    return imp_list_extend(dst, src->v + start, (size_t)(end - start));
}

size_t imp_list_index_of(const ImpList *l, int64_t v, size_t from)
{
    size_t i;
    if (!l) return (size_t)-1;
    for (i = from; i < l->len; i++) if (l->v[i] == v) return i;
    return (size_t)-1;
}

static int cmp_i64(const void *a, const void *b)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

void imp_list_sort(ImpList *l, int (*cmp)(const void *, const void *))
{
    if (!l || l->len < 2) return;
    qsort(l->v, l->len, sizeof(int64_t), cmp ? cmp : cmp_i64);
}