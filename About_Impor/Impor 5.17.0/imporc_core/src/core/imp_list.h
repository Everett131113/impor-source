/* imp_list.h —— ImporC 核心 · 动态数组
 *
 * 存 int64_t。看起来窄，其实是故意的：Impor 的 zval 是 64 位标签值，
 * 列表里放的就是它；指针、整数、浮点位模式都能无损穿过。
 * 需要存结构体时存指针，不要改这个元素的宽度（改了会牵动 VM 的缓存行布局）。
 */
#ifndef IMP_LIST_H
#define IMP_LIST_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int64_t *v;
    size_t   len;
    size_t   cap;
    int      oom;
} ImpList;

void   imp_list_init(ImpList *l);
void   imp_list_free(ImpList *l);
void   imp_list_clear(ImpList *l);
size_t imp_list_len(const ImpList *l);

int    imp_list_reserve(ImpList *l, size_t want);
int    imp_list_push(ImpList *l, int64_t v);
int64_t imp_list_pop(ImpList *l, int64_t dflt);
int64_t imp_list_get(const ImpList *l, size_t i, int64_t dflt);
int    imp_list_set(ImpList *l, size_t i, int64_t v);
int    imp_list_insert(ImpList *l, size_t i, int64_t v);
int    imp_list_remove(ImpList *l, size_t i, int64_t *out);
int    imp_list_extend(ImpList *l, const int64_t *src, size_t n);
void   imp_list_reverse(ImpList *l);

/* 切片：写入 dst（覆盖），Python 语义（负下标从尾部算，越界夹住） */
int    imp_list_slice(ImpList *dst, const ImpList *src, long start, long end);

/* 查找：从头 or 从 from 开始，找不到返回 (size_t)-1 */
size_t imp_list_index_of(const ImpList *l, int64_t v, size_t from);

/* 排序：cmp 语义同 qsort；传 NULL 用内置的升序 */
void   imp_list_sort(ImpList *l, int (*cmp)(const void *, const void *));

#ifdef __cplusplus
}
#endif
#endif /* IMP_LIST_H */