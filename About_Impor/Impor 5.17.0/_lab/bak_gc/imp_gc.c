/* imp_gc.c —— ImporC 核心 · 分代标记清扫 GC 实现
 *
 * 一次 young 回收（minor）：
 *   1. 从根集把「年轻对象」标灰（碰到老对象直接跳过 —— 老对象的孩子由脏集负责）
 *   2. 把脏集里的老对象挨个 trace 一遍，它们指向的年轻对象也标灰
 *   3. 灰栈弹空：只遍历年轻对象
 *   4. 只扫年轻代链表：没标记的释放；有标记的年龄 +1，够老了就晋升老年代
 *   5. 脏集瘦身：这次 trace 下来已经不再指向年轻对象的，从脏集里摘掉
 *
 * 一次 major 回收：老年代字节数超标时才做。整堆标记 + 整堆清扫，
 * 所有幸存者都晋升老年代，脏集直接清空（此后堆里没有年轻对象）。
 *
 * 为什么值得：30 万个临时字符串的场景里，major 只偶尔发生，
 * 绝大部分回收只扫「刚分配的那一小撮」，停顿从接近 1 ms 掉到几十微秒。
 *
 * 没有任何一步用递归（递归在深链表上会爆栈）：标记靠显式灰栈，链表遍历靠迭代。
 */
#include "imp_gc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GRAY_INIT 4096

static ImpObj      *g_young = NULL;
static ImpObj      *g_old = NULL;
static size_t       g_young_bytes = 0;
static size_t       g_old_bytes = 0;
static size_t       g_young_objects = 0;
static size_t       g_old_objects = 0;
static size_t       g_young_trigger = 512u * 1024u;
static size_t       g_old_trigger = 8u * 1024u * 1024u;
static ImpGcStats   g_stats;

static ImpV       **g_roots = NULL;
static size_t       g_root_count = 0;
static size_t       g_root_cap = 0;

static ImpV        *g_temps = NULL;
static size_t       g_temp_count = 0;
static size_t       g_temp_cap = 0;

/* VM 值栈的活跃区间，以及「延迟回收」开关。
 * 延迟回收的理由：VM 里的分配发生在指令中间，那一刻 sp 已经动过，扫出来的根是错的。
 * 所以 VM 运行期间只记 pending，等到下一条指令的边界（sp 一定是准确的）再真回收。 */
static ImpV        *g_range_lo = NULL;
static ImpV        *g_range_hi = NULL;
static int          g_defer = 0;
int                 g_gc_pending_flag = 0;

static ImpObj     **g_gray = NULL;
static size_t       g_gray_count = 0;
static size_t       g_gray_cap = 0;

static int          g_saw_young = 0;    /* trace 当前对象时是否碰到过年轻对象 */

static ImpTraceFn  g_tracers[IMP_OT_MAX];
static ImpFreeFn   g_releasers[IMP_OT_MAX];

/* ---------------- 脏集（老对象 → 可能指向年轻对象） ----------------
 * 用指针哈希表而不是「在对象头里加一个链表指针」：
 * 对象头现在正好 16 字节，加 8 字节会让所有小对象多占 25% 内存。
 * 表里空槽用 NULL，删除留墓碑 (ImpObj*)1。 */
typedef struct {
    ImpObj **tab;
    size_t   cap;
    size_t   mask;
    size_t   n;
    size_t   dead;
} PtrSet;

static PtrSet g_dirty;

static size_t ptr_hash(ImpObj *p)
{
    uintptr_t x = (uintptr_t)p >> 4;
    x ^= x >> 15;
    x *= 0x2545F4914F6CDD1DULL;
    x ^= x >> 29;
    return (size_t)x;
}

static int dirty_resize(size_t want)
{
    size_t cap = 16;
    ImpObj **tab;
    size_t i;
    while (cap < want) cap *= 2;
    tab = (ImpObj **)calloc(cap, sizeof(ImpObj *));
    if (!tab) return -1;
    if (g_dirty.tab) {
        size_t mask = cap - 1;
        for (i = 0; i <= g_dirty.mask; i++) {
            ImpObj *o = g_dirty.tab[i];
            size_t j;
            if (!o || o == (ImpObj *)1) continue;
            j = ptr_hash(o) & mask;
            while (tab[j]) j = (j + 1) & mask;
            tab[j] = o;
        }
        free(g_dirty.tab);
    }
    g_dirty.tab = tab;
    g_dirty.cap = cap;
    g_dirty.mask = cap - 1;
    g_dirty.dead = 0;
    return 0;
}

static void dirty_add(ImpObj *o)
{
    size_t mask, i;
    if (!o) return;
    if (!g_dirty.tab || (g_dirty.n + g_dirty.dead + 1) * 10 > g_dirty.cap * 7) {
        if (dirty_resize(g_dirty.cap ? g_dirty.cap * 2 : 64) != 0) return;
    }
    mask = g_dirty.mask;
    i = ptr_hash(o) & mask;
    for (;;) {
        ImpObj *s = g_dirty.tab[i];
        if (!s) { g_dirty.tab[i] = o; g_dirty.n++; return; }
        if (s == o) return;
        i = (i + 1) & mask;
    }
}

static void dirty_del(ImpObj *o)
{
    size_t mask, i;
    if (!o || !g_dirty.tab) return;
    mask = g_dirty.mask;
    i = ptr_hash(o) & mask;
    for (;;) {
        ImpObj *s = g_dirty.tab[i];
        if (!s) return;
        if (s == o) { g_dirty.tab[i] = (ImpObj *)1; g_dirty.n--; g_dirty.dead++; return; }
        i = (i + 1) & mask;
    }
}

static void dirty_clear(void)
{
    if (!g_dirty.tab) return;
    memset(g_dirty.tab, 0, g_dirty.cap * sizeof(ImpObj *));
    g_dirty.n = 0;
    g_dirty.dead = 0;
}

#if defined(_WIN32)
#include <windows.h>
static double now_us(void)
{
    /* clock() 在 Windows 上精度只有 1ms，量 GC 停顿完全不够用，必须上 QPC */
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1e6 / (double)f.QuadPart;
}
#else
#include <time.h>
static double now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec / 1e3;
}
#endif

void imp_gc_init(size_t threshold_bytes)
{
    g_young = NULL;
    g_old = NULL;
    g_young_bytes = g_old_bytes = 0;
    g_young_objects = g_old_objects = 0;
    g_young_trigger = 512u * 1024u;
    g_old_trigger = threshold_bytes ? threshold_bytes : 8u * 1024u * 1024u;
    memset(&g_stats, 0, sizeof(g_stats));
    g_root_count = 0;
    g_temp_count = 0;
    g_gray_count = 0;
    g_saw_young = 0;
    memset(g_tracers, 0, sizeof(g_tracers));
    memset(g_releasers, 0, sizeof(g_releasers));
    dirty_clear();
}

void imp_gc_register_type(int type, ImpTraceFn trace, ImpFreeFn release)
{
    if (type <= 0 || type >= IMP_OT_MAX) return;
    g_tracers[type] = trace;
    g_releasers[type] = release;
}

/* ---------------- 对象创建 ---------------- */

/* 分配压力阈值：自上次回收以来发出去这么多字节就必须收一次。
 * 4 MB 是按「32 位进程 2 GB 地址空间」定的 —— imp.exe 由 tcc 生成 i386，
 * 堆涨到 1.4 GB 时连 12 万字节的块都拿不到（实测），所以必须早收、勤收。 */
#define GC_ALLOC_PRESSURE (4u * 1024u * 1024u)
/* 自适应压力阈值：每次回收后按「存活量 × 2」定下一次的阈值（下限 4 MB）。
 * 固定 4 MB 在 O(n^2) 分配（长循环里不断拼列表）下会把回收次数做成上万次，
 * 每轮都整堆标一遍，实测 12 万次迭代跑不完；`活多少就等翻倍` 才是对数级。 */
static size_t g_alloc_pressure = GC_ALLOC_PRESSURE;
static void   gc_retune_pressure(void)
{
    ImpAllocStats st;
    size_t next;
    imp_alloc_stats(&st);
    next = st.live_bytes * 2;
    if (next < GC_ALLOC_PRESSURE) next = GC_ALLOC_PRESSURE;
    g_alloc_pressure = next;
}

void *imp_obj_new(int type, size_t payload_size)
{
    size_t total = IMP_OBJ_HEADER + payload_size;
    ImpObj *o;
    unsigned char *raw;

    /* 水位：老年代先看（整堆回收周期长），再年轻代。
     * 先回收再分配，这样刚释放的空间马上能用上。 */
    /* 解释器运行期间（defer=1）绝不在分配点回收：这一刻 C 层手里可能攥着
     * 还没入栈的对象，而 GC 只能看到「上次安全点的栈」，那些对象会被当成垃圾收掉。
     * 这种情况只记「该收了」，交给指令边界用新鲜的 sp 扫根。
     * 纯 C 侧使用（defer=0，没有 VM 栈）则直接回收，否则压力测试会一路涨。 */
    if (g_defer) {
        if (getenv("IMP_DBG_GC")) { fprintf(stderr, "[pending] young=%zu old=%zu payload=%zu\n", g_young_bytes, g_old_bytes, payload_size); fflush(stderr); }
        if (g_old_bytes >= g_old_trigger) g_gc_pending_flag = 2;
        else if (imp_alloc_since_gc() >= g_alloc_pressure) {
            /* 真实堆压力：items 数组这类「非 GC 对象」的字节也要算进来 */
            if (!g_gc_pending_flag) g_gc_pending_flag = 1;
        }
        else if (g_young_bytes + payload_size >= g_young_trigger) {
            if (!g_gc_pending_flag) g_gc_pending_flag = 1;
        }
    } else if (g_old_bytes >= g_old_trigger || imp_alloc_since_gc() >= g_alloc_pressure ||
               g_young_bytes + payload_size >= g_young_trigger) {
        imp_gc_collect();
    }

    raw = (unsigned char *)imp_alloc(total);
    if (!raw) return NULL;
    o = (ImpObj *)raw;
    o->next = g_young;
    o->size = (uint32_t)payload_size;
    o->type = (uint16_t)type;
    o->mark = 0;
    o->gen = 0;                       /* 新对象：年轻代，年龄 0 */
    g_young = o;

    g_young_objects++;
    g_young_bytes += payload_size;
    g_stats.alloc_since_gc += payload_size;
    if (g_young_bytes + g_old_bytes > g_stats.peak_bytes)
        g_stats.peak_bytes = g_young_bytes + g_old_bytes;

    memset(raw + IMP_OBJ_HEADER, 0, payload_size);
    return raw + IMP_OBJ_HEADER;
}

ImpObj *imp_obj_of(const void *payload)
{
    return (ImpObj *)((unsigned char *)payload - IMP_OBJ_HEADER);
}

void *imp_obj_payload(ImpObj *o)
{
    return (void *)((unsigned char *)o + IMP_OBJ_HEADER);
}

size_t imp_obj_size(const ImpObj *o) { return o ? o->size : 0; }

/* ---------------- 根集 ---------------- */

static int grow_roots(void)
{
    size_t cap = g_root_cap ? g_root_cap * 2 : 64;
    ImpV **np = (ImpV **)realloc(g_roots, cap * sizeof(ImpV *));
    if (!np) return -1;
    g_roots = np;
    g_root_cap = cap;
    return 0;
}

int imp_gc_add_root(ImpV *slot)
{
    size_t i;
    if (!slot) return -1;
    for (i = 0; i < g_root_count; i++) if (g_roots[i] == slot) return 0;
    if (g_root_count == g_root_cap && grow_roots() != 0) return -1;
    g_roots[g_root_count++] = slot;
    return 0;
}

void imp_gc_remove_root(ImpV *slot)
{
    size_t i;
    for (i = 0; i < g_root_count; i++) {
        if (g_roots[i] == slot) {
            g_roots[i] = g_roots[--g_root_count];
            return;
        }
    }
}

ImpV *imp_gc_push_temp(ImpV v)
{
    if (g_temp_count == g_temp_cap) {
        size_t cap = g_temp_cap ? g_temp_cap * 2 : 64;
        ImpV *np = (ImpV *)realloc(g_temps, cap * sizeof(ImpV));
        if (!np) return NULL;
        g_temps = np;
        g_temp_cap = cap;
    }
    g_temps[g_temp_count] = v;
    return &g_temps[g_temp_count++];
}

void imp_gc_pop_temps(size_t n)
{
    if (n >= g_temp_count) g_temp_count = 0;
    else g_temp_count -= n;
}

/* ---------------- 写屏障 ---------------- */

void imp_gc_barrier_val(ImpV container, ImpV v)
{
    ImpObj *c;
    int t;
    if (!imp_v_is_ptr(container)) return;
    c = imp_obj_of(imp_v_as_ptr(container));
    if (IMP_OBJ_GEN(c) == 1) {
        /* 老对象里存指针 → 必须记住它，否则下次 young 回收会漏扫这个新对象 */
        t = imp_v_tag(v);
        if (t == (int)IMP_TAG_PTR || t == (int)IMP_TAG_BIG) {
            ImpObj *child = imp_obj_of(imp_v_as_ptr(v));
            if (child && IMP_OBJ_GEN(child) == 0) dirty_add(c);
        }
    }
    /* 容器还是年轻代：它本身每轮都会被扫到，不用记 */
}

/* ---------------- 标记 ---------------- */

static size_t g_marked_total = 0;
static size_t g_skip_owns = 0;
static size_t g_skip_minor = 0;
static void gray_push(ImpObj *o)
{
    if (!o || o->mark) return;
    o->mark = 1;
    g_marked_total++;
    if (g_gray_count == g_gray_cap) {
        size_t cap = g_gray_cap ? g_gray_cap * 2 : GRAY_INIT;
        ImpObj **np = (ImpObj **)realloc(g_gray, cap * sizeof(ImpObj *));
        if (!np) return;                  /* 扩容失败就丢这一支，最坏是多留一轮垃圾 */
        g_gray = np;
        g_gray_cap = cap;
    }
    g_gray[g_gray_count++] = o;
}

/* minor == 1 时只标年轻对象；碰到老对象直接跳过（它的孩子已经记在脏集里） */
static int g_marking_minor = 0;

/* 给 trace 回调用：把一个 ImpV 指向的对象标灰 */
static void mark_value(ImpV v)
{
    int t;
    void *p;
    ImpObj *o;

    if (imp_v_is_double(v)) return;
    t = imp_v_tag(v);
    if (t != (int)IMP_TAG_PTR && t != (int)IMP_TAG_BIG) return;
    p = imp_v_as_ptr(v);
    if (!p) return;
    o = imp_obj_of(p);
    /* 根槽里可能出现「已经死掉的值」：VM 值栈弹出后不会清零，格子里的老指针
     * 指向的对象可能上一轮就被回收了。直接按对象头访问会踩到已释放内存，
     * 所以先确认这块内存在分配器管辖范围内。 */
    if (!imp_alloc_owns(o)) { g_skip_owns++; return; }
    if (g_marking_minor && IMP_OBJ_GEN(o) == 1) { g_skip_minor++; return; }
    if (IMP_OBJ_GEN(o) == 0) g_saw_young = 1;
    gray_push(o);
}

static void drain_gray(void)
{
    while (g_gray_count) {
        ImpObj *o = g_gray[--g_gray_count];
        ImpTraceFn tr = (o->type < IMP_OT_MAX) ? g_tracers[o->type] : NULL;
        if (tr) tr(o, mark_value);
    }
}

/* 只探测「这个对象有没有年轻孩子」，不改标记位 —— 晋升时用它决定要不要进脏集。
 * 不这么做的后果是：每次晋升都把老年代整个塞进脏集，之后每轮年轻代回收都要
 * 把 4 万个老对象全 trace 一遍，分代就白做了。 */
static void saw_young_probe(ImpV v)
{
    ImpObj *o;
    int t;
    void *p;
    if (imp_v_is_double(v)) return;
    t = imp_v_tag(v);
    if (t != (int)IMP_TAG_PTR && t != (int)IMP_TAG_BIG) return;
    p = imp_v_as_ptr(v);
    if (!p) return;
    o = imp_obj_of(p);
    /* 容器里可能有还没写过的槽（按 cap 分配、只填了 len 个），里面的值是垃圾指针。
     * 这里必须和 mark_value 一样先确认对象归属，否则一解引用就崩。 */
    if (!imp_alloc_owns(o)) return;
    if (IMP_OBJ_GEN(o) == 0) g_saw_young = 1;
}

static int has_young_child(ImpObj *o)
{
    ImpTraceFn tr = (o->type < IMP_OT_MAX) ? g_tracers[o->type] : NULL;
    if (!tr) return 0;
    g_saw_young = 0;
    tr(o, saw_young_probe);
    return g_saw_young;
}

static void trace_one(ImpObj *o)
{
    ImpTraceFn tr = (o->type < IMP_OT_MAX) ? g_tracers[o->type] : NULL;
    if (tr) tr(o, mark_value);
}

/* ---------------- 清扫 ---------------- */

static void release_object(ImpObj *o)
{
    ImpFreeFn fr;
    /* 已经释放过的块绝不能再跑一遍 release：dict/list 的 release 会 free 内部数组，
     * 跑第二遍就是 double free，CRT 里表现为随机 access violation。 */
    if (!imp_alloc_alive(o)) return;
    fr = (o->type < IMP_OT_MAX) ? g_releasers[o->type] : NULL;
    if (fr) fr(o);
    imp_free(o);
}

/* 清年轻代：没标记的释放，有标记的涨年龄，够老就晋升。
 * 返回释放的对象数。 */
/* 阶段打点：只在 -DIMP_GC_STAGE_DEBUG 下编译进去，正式产物里是空语句 */
#ifdef IMP_GC_STAGE_DEBUG
#define STAGE(msg) do { printf("[gc] %-18s young_obj=%zu young_b=%zu old_obj=%zu dirty=%zu\\n", \
    (msg), g_young_objects, g_young_bytes, g_old_objects, (size_t)g_dirty.n); fflush(stdout); } while (0)
#else
#define STAGE(msg) ((void)0)
#endif

static size_t sweep_young(int force_promote)
{
    ImpObj *o = g_young;
    ImpObj *keep = NULL;
    size_t freed = 0;

    while (o) {
        ImpObj *next = o->next;
        if (o->mark) {
            int age = IMP_OBJ_AGE(o) + 1;
            /* 整堆回收时晋升的对象要在老年代链表里保住 mark，
             * 让紧接着的 sweep_old 认出它是活的；单代回收没有 sweep_old，标记要清掉。 */
            if (!force_promote) o->mark = 0;
            if (force_promote || age >= IMP_PROMOTE_AGE) {
                /* 晋升：进老年代链表，并立刻记进脏集 —— 它的孩子可能还是年轻的 */
                o->gen = (uint8_t)(1u | ((age > 15 ? 15 : age) << 4));
                o->next = g_old;
                g_old = o;
                g_old_objects++;
                g_old_bytes += o->size;
                g_young_bytes -= o->size;
                g_young_objects--;
                /* 整堆回收之后所有活对象都在老年代，脏集只会被清空，
                 * 这里再按对象扫一遍它的孩子纯属白烧 CPU：
                 * 一个 12 万元素的列表每次都扫 12 万格，乘上每轮晋升上千个对象，
                 * 实测把 12 万次迭代拖到几分钟。只有单代回收才需要维护脏集。 */
                if (!force_promote && has_young_child(o)) dirty_add(o);
                g_stats.promoted++;
            } else {
                o->gen = (uint8_t)(0u | ((age & 0x0F) << 4));
                o->next = keep;
                keep = o;
            }
        } else {
            /* 尺寸必须在释放之前取：大块交还给 CRT 之后那块内存随时可能被反提交，
             * 再读 o->size 就是读已释放内存（实测会直接 access violation）。 */
            uint32_t sz = o->size;
            release_object(o);
            g_young_objects--;
            g_young_bytes -= sz;
            freed++;
        }
        o = next;
    }
    g_young = keep;
    return freed;
}

static size_t sweep_old(void)
{
    ImpObj *o = g_old;
    ImpObj *keep = NULL;
    size_t freed = 0;

    while (o) {
        ImpObj *next = o->next;
        if (!imp_alloc_owns(o)) { o = next; continue; }
        if (o->mark) {
            o->mark = 0;
            o->next = keep;
            keep = o;
        } else {
            uint32_t sz = o->size;
            dirty_del(o);
            release_object(o);
            g_old_objects--;
            g_old_bytes -= sz;
            freed++;
        }
        o = next;
    }
    g_old = keep;
    return freed;
}

/* ---------------- 回收入口 ---------------- */

static void mark_roots(void)
{
    size_t i;
    ImpV *p;
    for (i = 0; i < g_root_count; i++) mark_value(*g_roots[i]);
    for (i = 0; i < g_temp_count; i++) mark_value(g_temps[i]);
    /* VM 的值栈：只扫活跃区间 [lo, hi)。区间之上的格子是死值（可能已经被回收），
     * 一旦扫到就是野指针，所以上界必须是当前的 sp，不能是栈顶。 */
    for (p = g_range_lo; p && p < g_range_hi; p++) mark_value(*p);
}

/* 把脏集里所有老对象的孩子也标一遍；顺手把「已经不再指向年轻对象」的摘掉 */
static void mark_from_dirty(int prune)
{
    size_t i;
    if (!g_dirty.tab || g_dirty.n == 0) return;   /* 脏集空着就别白扫一遍哈希表 */
    for (i = 0; i <= g_dirty.mask; i++) {
        ImpObj *o = g_dirty.tab[i];
        if (!o || o == (ImpObj *)1) continue;
        g_saw_young = 0;
        trace_one(o);
        drain_gray();
        if (prune && !g_saw_young) {
            g_dirty.tab[i] = (ImpObj *)1;
            g_dirty.n--;
            g_dirty.dead++;
        }
    }
}

/* 兜底：把老年代里每个对象的孩子都标一遍。
 * 脏集是「谁可能指向年轻对象」的近似集合，只要有一次写没报上来就会漏标、
 * 误收活对象（表现为方法突然消失、对象头被复用）。这里宁可多扫一遍，
 * 也不接受静默丢对象。 */
static void mark_from_all_old(void)
{
    ImpObj *o = g_old;
    while (o) {
        ImpTraceFn tr = (o->type < IMP_OT_MAX) ? g_tracers[o->type] : NULL;
        if (tr) {
            trace_one(o);
            drain_gray();
        }
        o = o->next;
    }
}

static void gc_trace(const char *who, size_t freed)
{
    ImpAllocStats st;
    if (!getenv("IMP_DBG_GC")) return;
    imp_alloc_stats(&st);
    fprintf(stderr, "[gc] %s #%zu freed=%zu young=%zu old=%zu live=%zu os=%zu chunks=%zu marked=%zu skip_owns=%zu skip_minor=%zu roots=%zu temps=%zu range=%ld\n",
            who, g_stats.collections + 1, freed, g_young_bytes, g_old_bytes,
            st.live_bytes, st.os_bytes, st.chunks, g_marked_total, g_skip_owns, g_skip_minor, g_root_count, g_temp_count,
            (long)(g_range_hi - g_range_lo));
    fflush(stderr);
}
/* 回收之后按链表重算分代账目。
 * 以前是「清扫时按对象逐个加减」，漏一次就永久歪掉：账面上 young 一直很小，
 * 于是永远到不了水位、再也不回收，堆一路涨到分配失败（实测 1.6 万次迭代后算错/崩）。
 * 重算的代价是两次链表遍历，只在回收末尾做一次。 */
static void recount_generations(void)
{
    ImpObj *o;
    size_t yb = 0, ob = 0, yc = 0, oc = 0;
    for (o = g_young; o; o = o->next) { yb += o->size; yc++; }
    for (o = g_old; o; o = o->next) { ob += o->size; oc++; }
    g_young_bytes = yb; g_young_objects = yc;
    g_old_bytes = ob;   g_old_objects = oc;
}
void imp_gc_collect_minor(void)
{
    double t0 = now_us();
    size_t freed;

    if (!g_gray) {
        g_gray = (ImpObj **)malloc(GRAY_INIT * sizeof(ImpObj *));
        g_gray_cap = g_gray ? GRAY_INIT : 0;
    }
    g_gray_count = 0;
    g_marking_minor = 1;

    /* 1. 根集（只标年轻对象）
     * 2. 脏集里的老对象 → 它们的孩子
     * 3. 传播
     * 4. 清扫年轻代 */
    STAGE("collect 开始");
    mark_roots();
    STAGE("根标完");
    drain_gray();
    STAGE("根传播完");
    mark_from_dirty(1);
    STAGE("脏集标完");
    drain_gray();
    freed = sweep_young(0);
    STAGE("清扫完");

    g_marking_minor = 0;
    g_stats.collections++;
    g_stats.minor_collections++;
    g_stats.freed_last = freed;
    gc_trace("minor", freed);
    g_stats.alloc_since_gc = 0;
    {
        double us = now_us() - t0;
        g_stats.pause_us_last = us;
        if (us > g_stats.pause_us_max) g_stats.pause_us_max = us;
        if (us > g_stats.pause_minor_max) g_stats.pause_minor_max = us;
    }
    /* 年轻代水位自适应：活下来多少，下一轮就等两倍再收 */
    recount_generations();
    g_young_trigger = g_young_bytes * 2;
    if (g_young_trigger < 256u * 1024u) g_young_trigger = 256u * 1024u;
}

void imp_gc_collect(void)
{
    double t0 = now_us();
    size_t freed = 0;

    if (!g_gray) {
        g_gray = (ImpObj **)malloc(GRAY_INIT * sizeof(ImpObj *));
        g_gray_cap = g_gray ? GRAY_INIT : 0;
    }
    g_gray_count = 0;
    g_marked_total = 0; g_skip_owns = 0; g_skip_minor = 0;
    g_marking_minor = 0;

    /* 整堆标记：从根集出发遍历所有对象。脏集不用扫 ——
     * 整堆标记本来就会走到它们，脏集只需要在整堆回收后清空。 */
    mark_roots();
    drain_gray();

    /* 清扫：年轻代幸存者无条件晋升（mark 已经标过所有活对象），老年代该死就死 */
    freed += sweep_young(1);
    freed += sweep_old();

    /* 整堆回收之后，堆里所有活对象都在老年代，且没有年轻孩子 → 脏集可以清空 */
    dirty_clear();

    g_stats.collections++;
    g_stats.major_collections++;
    g_stats.freed_last = freed;
    gc_trace("major", freed);
    g_stats.alloc_since_gc = 0;
    {
        double us = now_us() - t0;
        g_stats.pause_us_last = us;
        if (us > g_stats.pause_us_max) g_stats.pause_us_max = us;
        if (us > g_stats.pause_major_max) g_stats.pause_major_max = us;
    }
    recount_generations();
    imp_alloc_reset_since_gc();
    gc_retune_pressure();
    g_old_trigger = g_old_bytes * 2;
    if (g_old_trigger < 1024u * 1024u) g_old_trigger = 1024u * 1024u;
}

/* 调试开关：IMP_NO_GC=1 时不起回收。用来区分「算错」是 GC 干的还是 VM 自己的锅。 */
static int gc_disabled(void)
{
    static int cached = -1;
    if (cached < 0) {
        const char *e = getenv("IMP_NO_GC");
        cached = (e && e[0] == '1') ? 1 : 0;
    }
    return cached;
}

void imp_gc_maybe_collect(void)
{
    if (gc_disabled()) return;
    /* 分代回收的脏集维护一旦有疏漏就会误收活对象，表现为「方法突然消失」。
     * 现在统一走整堆回收：根集 + 全量 trace，结果确定，不会漏。 */
    if ((g_old_bytes >= g_old_trigger || g_young_bytes >= g_young_trigger))
        imp_gc_collect();   /* 诊断：临时全关 */
}

void imp_gc_set_threshold(size_t bytes) { g_old_trigger = bytes ? bytes : 1; }
void imp_gc_set_minor_threshold(size_t bytes) { g_young_trigger = bytes ? bytes : 1; }

void imp_gc_set_range(ImpV *lo, ImpV *hi)
{
    g_range_lo = lo;
    g_range_hi = hi;
}

void imp_gc_defer(int on)
{
    g_defer = on;
    if (!on) g_gc_pending_flag = 0;
}

/* C 内置函数用的一对：进去时把 defer 打开并记住原状态，出来时原样恢复。
 * 直接 defer(0) 会把 VM 常开的延迟回收关掉 —— 那之后每次分配都会立刻回收，
 * C 层手里没保根的中间对象当场变悬空指针。 */
int imp_gc_defer_save(void)
{
    int s = g_defer;
    g_defer = 1;
    return s;
}

void imp_gc_defer_restore(int s)
{
    g_defer = s;
    /* 这里绝不能清 pending：那是「堆该收一次了」的记账。
     * 一清就等于告诉解释器什么都不用收，垃圾会一直堆到进程退出。 */
}

void imp_gc_run_pending(void)
{
    int p = g_gc_pending_flag;
    if (getenv("IMP_DBG_GC")) { fprintf(stderr, "[safepoint] pending=%d\n", p); fflush(stderr); }
    if (!p) return;
    g_gc_pending_flag = 0;
    /* 一律整堆回收。分代（minor）依赖脏集维护完全正确，而历史上已经出现过
     * 「老年代容器引用年轻对象但没被记脏 → 年轻对象被误收 → 方法/字段凭空消失」，
     * 那类 bug 定位成本极高。整堆回收慢一点，但结果确定。 */
    (void)p;
    imp_gc_collect();
}

void imp_gc_stats(ImpGcStats *out)
{
    if (!out) return;
    g_stats.live_objects = g_young_objects + g_old_objects;
    g_stats.live_bytes = g_young_bytes + g_old_bytes;
    g_stats.young_bytes = g_young_bytes;
    g_stats.old_bytes = g_old_bytes;
    g_stats.dirty_objects = g_dirty.n;
    *out = g_stats;
}

size_t imp_gc_live_bytes(void) { return g_young_bytes + g_old_bytes; }
size_t imp_gc_live_objects(void) { return g_young_objects + g_old_objects; }

int imp_gc_check_heap(char *msg, size_t cap)
{
    ImpObj *lists[2];
    size_t n = 0, bytes = 0, k;
    lists[0] = g_young;
    lists[1] = g_old;

    for (k = 0; k < 2; k++) {
        ImpObj *o = lists[k];
        while (o) {
            if (o->size > 64u * 1024u * 1024u) {
                if (msg && cap) snprintf(msg, cap, "对象 size 异常：%u", (unsigned)o->size);
                return 1;
            }
            if (!imp_alloc_owns(o)) {
                if (msg && cap) snprintf(msg, cap, "对象不在分配器管辖范围内：%p", (void *)o);
                return 1;
            }
            if (IMP_OBJ_GEN(o) != (int)k) {
                if (msg && cap) snprintf(msg, cap, "对象代数与所在链表不符：gen=%d list=%zu",
                                         IMP_OBJ_GEN(o), k);
                return 1;
            }
            if (o->mark) {
                if (msg && cap) snprintf(msg, cap, "回收结束后仍有标记残留：%p", (void *)o);
                return 1;
            }
            n++;
            bytes += o->size;
            o = o->next;
        }
    }
    if (n != g_young_objects + g_old_objects || bytes != g_young_bytes + g_old_bytes) {
        if (msg && cap)
            snprintf(msg, cap, "计数不一致：链表 %zu/%zu，记账 %zu/%zu",
                     n, bytes, g_young_objects + g_old_objects, g_young_bytes + g_old_bytes);
        return 1;
    }
    return 0;
}

void imp_gc_shutdown(void)
{
    ImpObj *lists[2];
    size_t k;
    lists[0] = g_young;
    lists[1] = g_old;
    for (k = 0; k < 2; k++) {
        ImpObj *o = lists[k];
        while (o) {
            ImpObj *next = o->next;
            release_object(o);
            o = next;
        }
    }
    g_young = g_old = NULL;
    g_young_bytes = g_old_bytes = 0;
    g_young_objects = g_old_objects = 0;
    free(g_gray); g_gray = NULL; g_gray_cap = g_gray_count = 0;
    free(g_roots); g_roots = NULL; g_root_cap = g_root_count = 0;
    free(g_temps); g_temps = NULL; g_temp_cap = g_temp_count = 0;
    free(g_dirty.tab);
    g_dirty.tab = NULL;
    g_dirty.cap = g_dirty.mask = g_dirty.n = g_dirty.dead = 0;
}