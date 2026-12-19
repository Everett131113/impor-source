/* imp_alloc.c —— ImporC 核心 · 池化分配器实现
 *
 * 三条不变量（改之前先确认）：
 *   1. 每个 payload 前面紧邻一个 16 字节的 Block 头，cls 指明 size class。
 *   2. chunk 一旦拿到就不还给系统，只在 imp_alloc_shutdown 时统一释放。
 *   3. 空闲链表用 Block.link 串起来，所以空闲块没有任何额外开销。
 */
#include "imp_alloc.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

#define CHUNK_BYTES (64u * 1024u)

typedef struct Block {
    uint32_t cls;      /* size class 下标 */
    uint32_t magic;    /* IMP_ALLOC_MAGIC */
    uint64_t link;     /* 空闲时指向下一个空闲块 */
} Block;

typedef struct Chunk {
    struct Chunk *next;
    size_t        used;    /* 已切走的字节 */
    size_t        size;
    unsigned char data[1]; /* 实际长度 = size */
} Chunk;

/* 24 档：小对象密集段更细，减少内部碎片；大对象按 2 的幂放大。
 * 大对象也走分档池（以前直接 malloc，GC 认不出它们，标记时被当野指针跳过，
 * 活对象会被回收；改走独占 chunk 又会在长跑时把 chunk 索引撑爆）。 */
static const uint32_t CLASS_SIZE[IMP_ALLOC_NCLASS] = {
    16, 24, 32, 48, 64, 80, 96, 112, 128, 192, 256, 384, 512, 1024,
    2048, 4096, 8192, 16384, 32768, 65536, 131072, 262144, 524288, 1048576
};

typedef struct {
    Block *free_list;
    Chunk *chunks;
    size_t chunk_left;
    size_t chunk_cursor_ofs;
} ClassPool;

static ClassPool    g_pool[IMP_ALLOC_NCLASS];
static Chunk       *g_all_chunks = NULL;

/* 按地址排序的 chunk 索引：用来把「这个指针到底是不是我分配的」变成一次二分。
 * 直接读 p-8 的 magic 是不安全的 —— 野指针可能落在任何地方，读它会访问未映射内存。 */
#define CHUNK_INDEX_MAX 65536
static Chunk  *g_chunk_idx[CHUNK_INDEX_MAX];
static size_t  g_chunk_n = 0;
static ImpAllocStats g_stats;
static int           g_inited = 0;

/* ---- 小工具 ---- */

static size_t align_up(size_t v, size_t a) { return (v + a - 1) & ~(a - 1); }

static int class_of(size_t n)
{
    int i;
    for (i = 0; i < IMP_ALLOC_NCLASS; i++) {
        if (n <= CLASS_SIZE[i]) return i;
    }
    return -1;
}

size_t imp_alloc_class_size(int cls)
{
    if (cls < 0 || cls >= IMP_ALLOC_NCLASS) return 0;
    return CLASS_SIZE[cls];
}

/* 向系统要一块 chunk，挂到 class 的链上 */
static Chunk *new_chunk(size_t need)
{
    size_t size = CHUNK_BYTES;
    Chunk *c;
    if (size < need) size = need;
    /* 多要一点保证 data 起点 16 字节对齐 */
    c = (Chunk *)malloc(sizeof(Chunk) + size + IMP_ALLOC_ALIGN);
    if (!c) return NULL;
    c->next = g_all_chunks;
    c->used = 0;
    c->size = size;
    g_all_chunks = c;
    if (g_chunk_n < CHUNK_INDEX_MAX) {
        size_t i = g_chunk_n;
        while (i > 0 && g_chunk_idx[i - 1] > c) { g_chunk_idx[i] = g_chunk_idx[i - 1]; i--; }
        g_chunk_idx[i] = c;
        g_chunk_n++;
    }
    g_stats.chunks++;
    g_stats.os_bytes += sizeof(Chunk) + size + IMP_ALLOC_ALIGN;
    return c;
}

/* 从 class 的当前 chunk 切一个块出来；不够就换新 chunk */
static Block *carve(int cls)
{
    ClassPool *cp = &g_pool[cls];
    size_t bsize = sizeof(Block) + CLASS_SIZE[cls];
    size_t off;
    Block *b;
    Chunk *c = cp->chunks;

    if (!c || cp->chunk_left < bsize) {
        size_t need = CHUNK_BYTES;
        /* 大块一次多要点，否则每个大对象都独占一个 chunk，索引很快爆 */
        if (bsize > CHUNK_BYTES / 4 && bsize * 4 > need) need = bsize * 4;
        size_t blocks;
        c = new_chunk(need);
        if (!c) return NULL;
        cp->chunks = c;
        /* 算出 data 的对齐起点，一次性把能切的块数算出来 */
        {
            uintptr_t base = (uintptr_t)c->data;
            size_t pad = (size_t)((IMP_ALLOC_ALIGN - (base & (IMP_ALLOC_ALIGN - 1))) & (IMP_ALLOC_ALIGN - 1));
            cp->chunk_cursor_ofs = pad;
            cp->chunk_left = c->size - pad;
        }
        blocks = cp->chunk_left / bsize;
        if (blocks == 0) return NULL;
    }

    off = cp->chunk_cursor_ofs;
    b = (Block *)(void *)(c->data + off);
    cp->chunk_cursor_ofs = off + bsize;
    cp->chunk_left -= bsize;

    b->cls = (uint32_t)cls;
    b->magic = IMP_ALLOC_MAGIC;
    b->link = 0;
    return b;
}

/* ---- 公开接口 ---- */

void imp_alloc_init(void)
{
    if (g_inited) return;
    memset(g_pool, 0, sizeof(g_pool));
    memset(&g_stats, 0, sizeof(g_stats));
    g_all_chunks = NULL;
    g_inited = 1;
}

/* 自上次回收以来总共发出去多少字节（含 churn）。
 * 为什么需要它：GC 的水位一直只看「GC 对象的 payload 字节」，而列表的 items 数组
 * 是 imp_alloc 直接发的，不是 GC 对象 —— 一个往长循环里累加列表的程序，
 * 账面 young 只有几十 KB，真实堆却涨到 1.4 GB，GC 一次都不触发（实测 25000 次迭代只回收 1 次）。
 * 现在 GC 额外按这个计数器施压。 */
static size_t g_alloc_since_gc = 0;
size_t imp_alloc_since_gc(void) { return g_alloc_since_gc; }
void   imp_alloc_reset_since_gc(void) { g_alloc_since_gc = 0; }

static size_t g_max_single = 0;
static size_t g_single_limit = 0;                  /* 0 = 不限 */
static ImpAllocOverflowFn g_overflow_fn = NULL;

size_t imp_alloc_max_single(void) { return g_max_single; }

void imp_alloc_set_single_limit(size_t bytes) { g_single_limit = bytes; }
void imp_alloc_set_overflow_fn(ImpAllocOverflowFn fn) { g_overflow_fn = fn; }

void *imp_alloc(size_t n)
{
    int cls;
    Block *b;

    if (n == 0) n = 1;
    if (n > g_max_single) g_max_single = n;
    /* 超限时先记尺寸再叫宿主：宿主只负责定错误，这里照常把块要下来，
     * 让 VM 走到下一个检查点干净收尾（返回 NULL 会让所有调用点崩）。 */
    if (g_single_limit && n > g_single_limit && g_overflow_fn) g_overflow_fn(n);
    if (!g_inited) imp_alloc_init();

    cls = class_of(n);
    if (cls < 0) {
        /* 大对象独占一个 chunk。
         * 以前这里直接 malloc：结果是这些对象落在所有 chunk 之外，
         * imp_alloc_owns() 认不出它们，GC 标记时被当成野指针跳过 → 活对象被回收 → 随机崩溃。
         * 现在统一走 chunk，owns 的二分覆盖到全部对象。 */
        size_t bsize = sizeof(Block) + n;
        size_t pad;
        Chunk *c = new_chunk(bsize + IMP_ALLOC_ALIGN);
        if (!c) return NULL;
        pad = (size_t)((IMP_ALLOC_ALIGN - ((uintptr_t)c->data & (IMP_ALLOC_ALIGN - 1))) & (IMP_ALLOC_ALIGN - 1));
        b = (Block *)(void *)(c->data + pad);
        c->used = pad + bsize;
        b->cls = 0xFFFFFFFFu;
        b->magic = IMP_ALLOC_MAGIC;
        b->link = (uint64_t)n;                 /* 大对象把长度记在 link 里，free 才对得上账 */
        g_stats.large_allocs++;
        g_alloc_since_gc += n;
        g_stats.live_bytes += n;
        g_stats.live_blocks++;
        g_stats.total_allocs++;
        if (g_stats.live_bytes > g_stats.peak_live_bytes)
            g_stats.peak_live_bytes = g_stats.live_bytes;
        return (void *)(b + 1);
    }

    if (g_pool[cls].free_list) {
        b = g_pool[cls].free_list;
        g_pool[cls].free_list = (Block *)(uintptr_t)b->link;
    } else {
        b = carve(cls);
        if (!b) return NULL;
    }
    b->magic = IMP_ALLOC_MAGIC;

    g_alloc_since_gc += CLASS_SIZE[cls];
    g_stats.live_bytes += CLASS_SIZE[cls];
    g_stats.live_blocks++;
    g_stats.total_allocs++;
    if (g_stats.live_bytes > g_stats.peak_live_bytes)
        g_stats.peak_live_bytes = g_stats.live_bytes;
    return (void *)(b + 1);
}

void *imp_calloc(size_t n)
{
    void *p = imp_alloc(n);
    if (p) memset(p, 0, n);
    return p;
}

void *imp_realloc(void *p, size_t old_n, size_t new_n)
{
    void *np;
    if (!p) return imp_alloc(new_n);
    if (new_n == 0) { imp_free(p); return NULL; }

    /* 同一个 size class 内原地返回：绝大多数 realloc 都命中这条 */
    if (old_n && class_of(old_n) == class_of(new_n)) {
        size_t cap = imp_alloc_usable(p);
        if (cap >= new_n) return p;
    }
    np = imp_alloc(new_n);
    if (!np) return NULL;
    memcpy(np, p, old_n && old_n < new_n ? old_n : new_n);
    imp_free(p);
    return np;
}

void imp_free(void *p)
{
    Block *b;
    uint32_t cls;

    if (!p) return;
    b = (Block *)p - 1;
    if (b->magic != IMP_ALLOC_MAGIC) return;   /* 野指针/重复释放：直接忽略，别崩 */

    cls = b->cls;
    b->magic = 0;                              /* 释放后立刻失效，重复释放能挡住 */

    if (cls == 0xFFFFFFFFu) {
        /* 大对象独占 chunk，块本身不还（chunk 只在 shutdown 释放），只记账 */
        g_stats.live_bytes -= (size_t)b->link;  /* 分配时把长度存在 link 里 */
        b->link = 0;
        g_stats.live_blocks--;
        g_stats.total_frees++;
        return;
    }

    g_stats.live_bytes -= CLASS_SIZE[cls];
    g_stats.live_blocks--;
    g_stats.total_frees++;

    b->link = (uint64_t)(uintptr_t)g_pool[cls].free_list;
    g_pool[cls].free_list = b;
}

size_t imp_alloc_usable(const void *p)
{
    const Block *b;
    if (!p) return 0;
    b = (const Block *)p - 1;
    if (b->magic != IMP_ALLOC_MAGIC) return 0;
    if (b->cls == 0xFFFFFFFFu) return 0;
    return CLASS_SIZE[b->cls];
}

/* 这块内存现在是不是一个「还活着」的块：在管辖范围内且 magic 有效。
 * sweep 用它挡重复释放：链表里混进已释放的块时，release 回调不能再跑第二遍。 */
int imp_alloc_alive(const void *p)
{
    const unsigned char *q = (const unsigned char *)p;
    size_t lo = 0, hi = g_chunk_n;
    if (!p) return 0;
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        const Chunk *c = g_chunk_idx[mid];
        if (q < c->data) hi = mid;
        else if (q >= c->data + c->size) lo = mid + 1;
        else {
            const Block *b = (const Block *)q - 1;
            return b->magic == IMP_ALLOC_MAGIC;
        }
    }
    return 0;
}

int imp_alloc_owns(const void *p)
{
    const unsigned char *q = (const unsigned char *)p;
    size_t lo = 0, hi = g_chunk_n;
    if (!p) return 0;
    /* 二分定位到包含 q 的 chunk；落在 chunk 之外直接判否，绝不读那块内存 */
    while (lo < hi) {
        size_t mid = (lo + hi) / 2;
        const Chunk *c = g_chunk_idx[mid];
        if (q < c->data) {
            hi = mid;
        } else if (q >= c->data + c->size) {
            lo = mid + 1;
        } else {
            const Block *b = (const Block *)q - 1;
            return b->magic == IMP_ALLOC_MAGIC;
        }
    }
    return 0;
}

void imp_alloc_stats(ImpAllocStats *out)
{
    if (out) *out = g_stats;
}

void imp_alloc_reset_peak(void)
{
    g_stats.peak_live_bytes = g_stats.live_bytes;
}

void imp_alloc_shutdown(void)
{
    Chunk *c = g_all_chunks;
    while (c) {
        Chunk *n = c->next;
        free(c);
        c = n;
    }
    g_all_chunks = NULL;
    memset(g_pool, 0, sizeof(g_pool));
    memset(&g_stats, 0, sizeof(g_stats));
    g_inited = 0;
}
void imp_alloc_debug_dump(const void *q)
{
    size_t i;
    fprintf(stderr, "[chunks] n=%llu q=%p\n", (unsigned long long)g_chunk_n, q);
    for (i = 0; i < g_chunk_n && i < 24; i++) {
        Chunk *c = g_chunk_idx[i];
        fprintf(stderr, "  #%llu c=%p data=%p..%p size=%llu\n",
                (unsigned long long)i, (void*)c, (void*)c->data,
                (void*)(c->data + c->size), (unsigned long long)c->size);
    }
    fflush(stderr);
}
