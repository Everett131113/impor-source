/* imp_bi_pack.h —— VM 内建扩展包
 *
 * 自举侧（impor/c_runtime.c）有 285 个内建名，原生 VM 主表只有 101 个，
 * 差集 224。本包先补「把一段真实业务脚本搬过来能不能跑」最要紧的五组：
 * 文件 / 字符串 / 数组 / 随机 / 时间。
 *
 * 设计为什么不改进主表：
 *   BI_ 是一串 enum，主表 g_bi_names[BI_COUNT] 与 call_builtin 的 switch 三处
 *   必须一一对应。往里插 47 项要同时改三处、还要挪 101 个下标，一改就碰到
 *   已验收的路径。这里改用「id 偏移」：函数对象的 bi 存 PACK_BASE + id，
 *   call_builtin 在 switch 之前分流到 imp_bi_pack_call。
 *   主表一行没动，回退只需把 imp_bi_pack_init 的调用删掉。
 */
#ifndef IMP_BI_PACK_H
#define IMP_BI_PACK_H

#include <stddef.h>
#include "imp_value.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 包内建在 func->bi 里的起始偏移。主表 BI_COUNT 是个小几百的 enum，
 * 取一个远大于它的数，靠 int16 上限 32767 以内。 */
#define IMP_BI_PACK_BASE 20000

/* 报错回调：VM 侧接进来，带行号与固定三段式。
 * pack 自己不知道当前执行到第几行，也不该知道。 */
typedef void (*ImpBiPackErr)(const char *exc, const char *code,
                             const char *why, const char *fix,
                             const char *msg);

/* 必须在 imp_vm_init 里调用一次：造函数对象并挂 GC 根。 */
void  imp_bi_pack_init(void);
void  imp_bi_pack_set_err(ImpBiPackErr fn);

/* 名字 → id，未命中返回 -1。len 用字节数，不依赖 NUL。 */
int   imp_bi_pack_lookup(const char *name, size_t len);
/* id → 可调用值（Func 对象，已挂根）。越界返回 nil。 */
ImpV  imp_bi_pack_value(int id);
/* 真正执行。bi 传 func->bi - IMP_BI_PACK_BASE。 */
ImpV  imp_bi_pack_call(int id, ImpV *args, int argc);
/* 表里的名字（供文档/自检），id 越界返回 NULL。 */
const char *imp_bi_pack_name(int id);
int   imp_bi_pack_count(void);

/* str / repr 口径（实现在 imp_vm.c，与 print 完全同一份）。
 * 扩展包里要「照自举 to_str 的样子」处理元素时用它，不要自己再写一份 ——
 * 浮点格式、-0.0、容器内引号都只有一处实现才不会再漂移。 */
ImpV  imp_vm_str_of(ImpV v);
ImpV  imp_vm_repr_of(ImpV v);

#ifdef __cplusplus
}
#endif

#endif /* IMP_BI_PACK_H */
