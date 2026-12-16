/* imp_alloc.h —— ImporC 核心 · 池化分配器
 *
 * 为什么不用 malloc：动态语言的对象生命周期极短（临时字符串、临时列表），
 * glibc/msvcrt 的 malloc 每个块要维护 bin、合并、锁，一次几十纳秒；
 * 而这里按 size class 切好的块，分配就是「弹一个空闲链表头」，回收就是「压回去」，
 * 两次内存访问，没有锁、没有合并、没有元数据搜索。
 *
 * 结构：
 *      chunk（64 KB，来自 malloc，只在耗尽时才要新的）
 *        └─ 切成固定大小的 block： [16B 头][payload]
 *      每个 size class 一个空闲链表，链表指针就存在 block 头的 link 字段里
 *      —— 所以空闲块不占额外内存，也不用为每个块单独记账。
 *
 * 代价：块不会归还给操作系统（进程内复用）。这对解释器是正确的取舍，
 * 因为分配高峰过去后，空闲链表本身就是下次的缓存。
 */
#ifndef IMP_ALLOC_H
#define IMP_ALLOC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IMP_ALLOC_ALIGN 16
#define IMP_ALLOC_MAGIC 0x494D5041u   /* 'IMPA'，用来抓 use-after-free 和野指针 */

typedef struct {
    size_t os_bytes;      /* 向 malloc 要过的总字节（chunk 总量） */
    size_t live_bytes;    /* 当前在用 payload 字节 */
    size_t live_blocks;   /* 当前在用块数 */
    size_t total_allocs;
    size_t total_frees;
    size_t chunks;
    size_t peak_live_bytes;
    size_t large_allocs;  /* 超过最大档（1 MiB）、走独占 chunk 的次数 */
} ImpAllocStats;

/* 块大小档位：24 档，16 B ~ 1 MiB。超过 1 MiB 的对象独占一个 chunk，
 * 不退化到 malloc —— 落在 chunk 之外的指针 imp_alloc_owns() 认不出，
 * GC 标记时会当野指针跳过，把活对象回收掉。 */
#define IMP_ALLOC_NCLASS 24

void imp_alloc_init(void);
void imp_alloc_shutdown(void);

/* 分配 n 字节（payload 实际对齐 16，可能比 n 大；用 imp_alloc_usable 查真实可用） */
void  *imp_alloc(size_t n);
void  *imp_calloc(size_t n);
/* 需要旧长度才能正确搬运（省一次 header 查询）；旧长度为 0 时按新长度处理 */
void  *imp_realloc(void *p, size_t old_n, size_t new_n);
void   imp_free(void *p);
size_t imp_alloc_usable(const void *p);

/* 这个地址是否是本分配器发出的（调试用，O(1) 检查 magic） */
int imp_alloc_owns(const void *p);
int imp_alloc_alive(const void *p);
void imp_alloc_debug_dump(const void *q);

void imp_alloc_stats(ImpAllocStats *out);
void imp_alloc_reset_peak(void);
size_t imp_alloc_class_size(int cls);

#ifdef __cplusplus
}
#endif
#endif /* IMP_ALLOC_H */