/* imp_set.h —— ImporC 核心 · 集合
 *
 * 为什么不用「字典 + 空值」凑一个集合：字典的键是字节串（为了跨 C 边界传键），
 * 而集合的键必须是任意 ImpV —— 数字、字符串、布尔、None 都得能进。
 * 硬凑会让每个整数键都先转成字符串，`{1, 2, 3}` 变成三次 malloc。
 *
 * 实现是标准开放寻址：线性探测、2 的幂容量、装载因子 0.7、墓碑删除。
 * 键的哈希与相等走 imp_v_hash / imp_v_equal（数字按值，字符串按内容）。
 */
#ifndef IMP_SET_H
#define IMP_SET_H

#include <stddef.h>
#include <stdint.h>

#include "imp_gc.h"
#include "imp_value.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    ImpV   *slots;    /* 槽位数组，容量是 2 的幂 */
    size_t  cap;
    size_t  mask;
    size_t  n;        /* 有效元素数 */
    size_t  dead;     /* 墓碑数 */
    size_t  cursor;   /* 迭代游标（迭代按槽位顺序，不保证插入序） */
} ImpSetO;

/* 注册 IMP_OT_SET 的 GC 回调；进程启动调用一次 */
void   imp_set_init(void);

ImpV   imp_set_obj_new(size_t hint);
/* 返回 1 = 新加入，0 = 已存在，-1 = 内存不足 */
int    imp_set_obj_add(ImpV set, ImpV v);
int    imp_set_obj_has(ImpV set, ImpV v);
/* 返回 1 = 删掉了，0 = 本来没有 */
int    imp_set_obj_del(ImpV set, ImpV v);
size_t imp_set_obj_len(ImpV set);
void   imp_set_obj_clear(ImpV set);

/* 按槽位遍历。*cursor 初值 0；返回 1 表示取到元素，0 表示结束。
 * 遍历期间不要改动集合（和 Python 的 RuntimeError 同理，这里只是不保证结果）。 */
int    imp_set_obj_iter(ImpV set, size_t *cursor, ImpV *out);

#ifdef __cplusplus
}
#endif
#endif /* IMP_SET_H */