/* imp_gc.h —— ImporC 核心 · 堆对象与分代标记清扫 GC
 *
 * 为什么不用引用计数：动态语言里每次赋值、每次传参都可能改计数，
 * 那是遍布全程序的写屏障和原子操作；而标记清扫只在真正需要时扫一遍。
 * CPython 用引用计数是因为它要和 C 扩展共存（对象可能被 C 代码长期持有），
 * Impor 的自研核心没有这个包袱，直接上 tracing GC 更快。
 *
 * 分代假设：绝大多数对象活不过一次回收（临时字符串、临时列表）。
 * 所以堆分成两代：
 *   * 年轻代（gen=0）：新对象都在这；回收只扫年轻代，几乎不花时间；
 *     活过 2 次回收的，晋升为老年代。
 *   * 老年代（gen=1）：只有「老年代字节数超标」时才做整堆回收（major）。
 *
 * 分代最危险的地方是「老对象指向新对象」：只扫年轻代时，这个新对象会
 * 因为没人扫它而被误回收。解决办法是写屏障 + 脏集（remembered set）：
 * 任何把年轻对象写进老对象的动作，都要通过 imp_gc_barrier_val 报告一声，
 * 之后回收年轻代时把这些老对象的子节点也当作根。
 * 用 imp_list_obj_push / imp_dict_obj_set / imp_set_obj_add 就是安全的；
 * 直接往 items[] 里写则绕过屏障 —— 这是本设计的硬约束，写新代码要记住。
 *
 * 根集是「显式」的：C 栈上的 ImpV 不会被自动扫描（那需要保守扫描，会误留垃圾）。
 * 规则 ——
 *   * 全局槽位用 imp_gc_add_root(&slot) 注册；
 *   * 函数内的临时值用 imp_gc_push_temp/pop_temps 括起来。
 * 这两条没做对，对象就会被提前回收，测试里专门有一组用例打这个。
 */
#ifndef IMP_GC_H
#define IMP_GC_H

#include <stddef.h>
#include <stdint.h>

#include "imp_alloc.h"
#include "imp_value.h"

#ifdef __cplusplus
extern "C" {
#endif

#define IMP_OBJ_HEADER 16

typedef struct ImpObj {
    struct ImpObj *next;   /* 所在代的对象链表（年轻代 / 老年代各一条） */
    uint32_t       size;   /* payload 字节数 */
    uint16_t       type;   /* IMP_OT_* */
    uint8_t        mark;   /* 标记位（每轮回收开始时全为 0，扫描时置 1） */
    uint8_t        gen;    /* 低 4 位：代数（0 年轻 / 1 老）；高 4 位：存活年龄 */
} ImpObj;

/* 对象类型号：1 起，0 保留。这些号同时是 GC 回调表的索引，改动要两头一起改 */
enum {
    IMP_OT_NONE = 0,
    IMP_OT_STR  = 1,
    IMP_OT_LIST = 2,
    IMP_OT_DICT = 3,
    IMP_OT_CELL = 4,
    IMP_OT_INT  = 5,   /* 大整数（小整数走立即数，不建对象） */
    IMP_OT_SET  = 6,
    IMP_OT_FUNC  = 7,  /* 字节码函数（P2） */
    IMP_OT_INST  = 8,  /* 实例：字段表 + 所属类（P3） */
    IMP_OT_CLASS = 9,  /* 类：名字 + 父类 + 成员表（方法/字段默认值）（P3） */
    IMP_OT_MAX   = 10
};

/* 晋升年龄：活过这么多次年轻代回收就进老年代 */
#define IMP_PROMOTE_AGE 2

#define IMP_OBJ_GEN(o)   ((int)((o)->gen & 0x0Fu))
#define IMP_OBJ_AGE(o)   ((int)(((o)->gen >> 4) & 0x0Fu))

typedef void (*ImpTraceFn)(ImpObj *o, void (*mark)(ImpV));
typedef void (*ImpFreeFn)(ImpObj *o);

typedef struct {
    size_t collections;        /* 回收总次数 */
    size_t minor_collections;  /* 只扫年轻代的次数 */
    size_t major_collections;  /* 整堆扫的次数 */
    size_t live_objects;       /* 当前存活对象数（两代合计） */
    size_t live_bytes;         /* 当前存活 payload 字节 */
    size_t young_bytes;
    size_t old_bytes;
    size_t promoted;           /* 累计晋升对象数 */
    size_t peak_bytes;
    size_t freed_last;         /* 上一次回收释放的对象数 */
    size_t dirty_objects;      /* 脏集里记着的老对象数 */
    size_t alloc_since_gc;
    double pause_us_last;
    double pause_us_max;
    double pause_minor_max;    /* 年轻代回收的最长停顿 */
    double pause_major_max;    /* 整堆回收的最长停顿 */
} ImpGcStats;

void   imp_gc_init(size_t threshold_bytes);
void   imp_gc_shutdown(void);

/* 分配一个对象（头 + payload 一次成型），返回 payload 指针。新对象进年轻代。 */
void  *imp_obj_new(int type, size_t payload_size);
ImpObj *imp_obj_of(const void *payload);          /* payload → 头 */
void   *imp_obj_payload(ImpObj *o);               /* 头 → payload */
size_t  imp_obj_size(const ImpObj *o);

/* 每种对象的遍历/释放回调，进程启动时注册一次 */
void imp_gc_register_type(int type, ImpTraceFn trace, ImpFreeFn release);

/* 根集 */
int   imp_gc_add_root(ImpV *slot);
void  imp_gc_remove_root(ImpV *slot);
ImpV *imp_gc_push_temp(ImpV v);
void  imp_gc_pop_temps(size_t n);

/* 写屏障：把 v 存进容器 container 之后必须调一次。
 * 容器在一份临时根里也算安全 —— 内部会先确认它是不是老对象。 */
void  imp_gc_barrier_val(ImpV container, ImpV v);

/* 回收。collect = 整堆（major），collect_minor = 只扫年轻代 */
void  imp_gc_collect(void);
void  imp_gc_collect_minor(void);
void  imp_gc_set_threshold(size_t bytes);        /* 设老年代触发水位 */
void  imp_gc_set_minor_threshold(size_t bytes);  /* 设年轻代触发水位 */
void  imp_gc_maybe_collect(void);

/* ---- VM 值栈当根 + 延迟回收 ----
 * VM 运行期的分配发生在指令中间，那一刻的 sp 不是稳定值，用它当根扫会漏对象。
 * 所以 VM 开着 defer，分配只置 pending；虚拟机在每条指令边界调 imp_gc_run_pending()，
 * 那时 sp 一定停在指令之间的干净位置。 */
extern int  g_gc_pending_flag;                   /* 1 = 待做 minor，2 = 待做 major */
void  imp_gc_set_range(ImpV *lo, ImpV *hi);      /* 只扫 [lo, hi)：hi 必须是当前 sp */
void  imp_gc_defer(int on);
int   imp_gc_defer_save(void);     /* 置 defer=1，返回原状态 */
void  imp_gc_defer_restore(int s); /* 恢复原状态 */
void  imp_gc_run_pending(void);

void  imp_gc_stats(ImpGcStats *out);
size_t imp_gc_live_bytes(void);
size_t imp_gc_live_objects(void);

/* 调试：检查堆链表是否自洽（对象头被踩坏会立刻暴露） */
int imp_gc_check_heap(char *msg, size_t cap);

/* 工作线程退出前调用：让出扫根区间槽，避免 GC 扫到马上要释放的栈 */
void imp_gc_range_detach(void);

#ifdef __cplusplus
}
#endif
#endif /* IMP_GC_H */