/* imp_code.h —— ImporC 核心 · 字节码与函数对象
 *
 * 为什么要有自己的字节码：现在 `impor build` 的路线是「Python 编译 → 生成 C 源码 → tcc」，
 * 每次改一行都要重编整个 C 程序（几秒到几十秒）。有了字节码 + C 侧 VM，
 * 解释执行的启动成本是「编译到字节码 + 进主循环」，毫秒级。
 *
 * 指令编码刻意做成「1 字节操作码 + 定长操作数」，不做变长压缩：
 *   * 定长才能让取指只有一次内存读，派发快；
 *   * 常量池下标用 4 字节、局部变量用 2 字节，够用且对齐简单；
 *   * 操作数一律小端，读的时候 memcpy 进 uint32（避免未对齐读）。
 *
 * 每条指令都记一个行号（`lines` 与 `code` 并行增长），这是 traceback 的唯一来源。
 */
#ifndef IMP_CODE_H
#define IMP_CODE_H

#include <stddef.h>
#include <stdint.h>

#include "imp_gc.h"
#include "imp_value.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---------------- 指令集 ----------------
 * 命名规则：OP_<动作>。带操作数的在注释里写清宽度。 */
enum {
    OP_NOP = 0,
    OP_HALT,            /* 结束整个程序 */

    OP_CONST,           /* u32：压入常量池第 k 个值 */
    OP_INT,             /* i32：压入立即数整数（不进常量池，快） */
    OP_NIL,
    OP_TRUE,
    OP_FALSE,

    OP_LOAD_LOCAL,      /* u16：局部槽位 */
    OP_STORE_LOCAL,     /* u16：弹出并写入局部槽位 */
    OP_LOAD_GLOBAL,     /* u32：名字常量下标 */
    OP_STORE_GLOBAL,    /* u32：弹出并写入全局 */

    OP_POP,
    OP_DUP,
    OP_SWAP,

    OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD, OP_FLOORDIV, OP_POW,
    OP_NEG, OP_NOT,
    OP_BAND, OP_BOR, OP_BXOR, OP_BNOT, OP_SHL, OP_SHR,

    OP_EQ, OP_NE, OP_LT, OP_LE, OP_GT, OP_GE,

    OP_JUMP,            /* i32：相对跳转（相对本条指令末尾） */
    OP_JUMP_IF_FALSE,   /* i32：弹栈，为假则跳 */
    OP_JUMP_IF_FALSE_KEEP,  /* i32：不弹栈（and/or 用） */
    OP_JUMP_IF_TRUE_KEEP,   /* i32：不弹栈 */

    OP_BUILD_LIST,      /* u16：弹出 n 个元素建列表 */
    OP_BUILD_DICT,      /* u16：弹出 2n 个值（键值交替）建字典 */
    OP_BUILD_CLASS,     /* u32 名字：弹出成员表 → 建类（根类） */
    OP_BUILD_CLASS_EXT, /* u32 名字：栈 [父类, 成员表] → 建子类 */
    OP_NEW,             /* u16 实参个数：栈 [类, 实参...] → [实例, 实例, 实参...] */
    OP_GET_ATTR,        /* u32 名字：弹出对象 → 压属性值 */
    OP_SET_ATTR,        /* u32 名字：栈 [对象, 值] → 写属性，无返回值 */
    OP_CALL_METHOD,     /* u16 名字 + u16 实参个数：栈 [对象, 实参...] → 返回值 */
    OP_CALL_SUPER,      /* u16 名字 + u16 实参个数：同上，但从父类开始查 */
    OP_BUILD_SET,       /* u16：弹出 n 个元素建集合 */
    OP_SUBSCR,          /* 取下标 / 取键 */
    OP_STORE_SUBSCR,    /* 栈：[容器, 键, 值] → 写入，无返回值 */
    OP_IN,              /* 成员判断：栈 [容器, 元素] → bool */
    OP_LEN,
    OP_CALL,            /* u16：参数个数，被调函数在参数下面 */
    OP_RET,
    OP_BUILD_FUNC,      /* u32：常量池里的函数对象 → 压栈 */
    OP_LOAD_UPVAL,      /* u16：读第 k 个捕获值（闭包按值捕获） */
    OP_STORE_UPVAL,     /* u16：写第 k 个捕获值 */
    OP_CLOSURE,         /* u32 函数常量 + u32 捕获表常量（每项 u16 源槽位）→ 压入闭包 */
    OP_TRY,             /* u32：异常时跳到的绝对位置（catch 起点），并把当前 sp 记下来 */
    OP_END_TRY,         /* 撤掉最近一个 try 记录 */
    OP_THROW,           /* 弹栈顶值当异常抛出 */
    OP_INSTANCE_OF,     /* 栈 [值, 类] → bool（沿父链比类指针） */
    OP_WITH_ENTER,      /* 栈 [对象] → [对象.__enter__()]（没有 __enter__ 就原样留下对象） */
    OP_WITH_EXIT,       /* 栈 [对象] → 调 __exit__(nil,nil,nil) 或 close()，返回值压栈（调用者 POP） */
    OP_SLICE,           /* 切片：栈 [容器, 起点, 终点, 步长]（缺省位置压 nil）→ 新的串/列表。
                         * 语义对齐自举后端的 rt_slice：负下标回绕、缺省端点按方向取边界、
                         * step==0 抛 ValueError。以前 VM 没有这条指令，`s[1:3]` 直接编译不过，
                         * 同一份源码在两套后端上一边能跑一边报错。 */

    OP_ITERKEYS,        /* for-in 的取元素源：字典 → 键列表（插入顺序），其它容器原样。
                         * 没有这条，`for k in d` 会走 d[0]（查整数键 0）→ 静默 nil。
                         * 语义与自举侧 rt_iter_keys 同口径。 */

    /* ---- 超指令（2026-12-22）----
     * 不改字节码长度、不动跳转偏移：融合后的指令自己把后面几条的字节吃下去。
     * 于是 -s 的偏移表、所有 JUMP 的相对位移、TRY 的绝对位置全部保持原样。 */
    OP_SUPER_INC_G,     /* global[name] += imm（吃掉 LOAD_GLOBAL/INT/ADD|SUB/STORE_GLOBAL）*/
    OP_SUPER_LT_JIF,    /* if !(global[name] < imm) 跳（吃掉 LOAD_GLOBAL/INT/LT/JUMP_IF_FALSE）*/
    OP_SUPER_INC_L,     /* base[slot] += imm（吃掉 LOAD_LOCAL/INT/ADD|SUB/STORE_LOCAL）*/

    /* ---- 调用点融合（2026-12-22 第二轮）----
     * 递归函数（fib/quicksort/树遍历）每次调用要跑十几条指令，其中 8 条是
     * 「取函数名 + 取形参 + 减常量 + CALL」的固定套路。下面三条把它压成一条。
     * CALL 类融合只认 nargs == 1 且实参直接来自当前帧槽位或槽位减常量：
     * 这两种写法覆盖了绝大多数递归调用点，其余照旧走通用 CALL。 */
    OP_SUPER_LCMP_JIF,  /* if !(base[slot] CMP imm) 跳（吃掉 LOAD_LOCAL/INT/CMP/JUMP_IF_FALSE）*/
    OP_SUPER_CALLG_L1,  /* f(base[slot])      （吃掉 LOAD_GLOBAL/LOAD_LOCAL/CALL 1）*/
    OP_SUPER_CALLG_LS1, /* f(base[slot]-imm)  （吃掉 LOAD_GLOBAL/LOAD_LOCAL/INT/SUB/CALL 1）*/
    OP_SUPER_RET_L,     /* return base[slot]  （吃掉 LOAD_LOCAL/RET）*/
    OP_SUPER_LCMPL_JIF, /* if !(base[a] CMP base[b]) 跳（吃掉两条 LOAD_LOCAL/CMP/JUMP_IF_FALSE）*/

    /* ---- 第六刀（2026-12-22）----
     * 累加/累减就地融合：`total = total + x` 在热循环里是 4 条指令（两次局部读、
     * 一次算术、一次写回），融合后一条。写回槽位必须与第一个读的槽位相同，
     * 也就是只认「读-算-写回同一个变量」这种累加器写法。*/
    OP_SUPER_LABIN_L,   /* base[dst] = base[dst] ADD|SUB base[src] */

    OP_COUNT
};

/* 操作数字节数（不含操作码本身） */
int imp_op_operand_size(uint8_t op);
const char *imp_op_name(uint8_t op);

/* ---------------- 常量池 + 代码段 ---------------- */

typedef struct {
    uint8_t  *code;
    uint32_t  len, cap;
    uint32_t *lines;          /* 与 code 并行：每个字节所属行号 */
    ImpV     *consts;
    uint32_t  nconst, cconst;
} ImpChunk;

void     imp_chunk_init(ImpChunk *c);
void     imp_chunk_free(ImpChunk *c);
/* 超指令融合：把常见的四指令序列就地改写（幂等，长度不变） */
void     imp_chunk_superopt(ImpChunk *c);
uint32_t imp_chunk_add_const(ImpChunk *c, ImpV v);   /* 返回下标，重复值复用 */
ImpV     imp_chunk_const(ImpChunk *c, uint32_t k);

/* 发射：先 op，再按宽度跟操作数 */
void     imp_emit(ImpChunk *c, uint8_t op, uint32_t line);
void     imp_emit_u8(ImpChunk *c, uint8_t x, uint32_t line);
void     imp_emit_u16(ImpChunk *c, uint16_t x, uint32_t line);
void     imp_emit_u32(ImpChunk *c, uint32_t x, uint32_t line);
void     imp_emit_i32(ImpChunk *c, int32_t x, uint32_t line);
/* 发射一条带 i32 占位的跳转，返回占位处的位置（供 imp_patch_jump） */
uint32_t imp_emit_jump(ImpChunk *c, uint8_t op, uint32_t line);
void     imp_patch_jump(ImpChunk *c, uint32_t at);   /* 跳到当前位置 */
void     imp_patch_jump_to(ImpChunk *c, uint32_t at, uint32_t target);

/* ---------------- 函数对象 ---------------- */

typedef struct ImpFunc {
    ImpChunk chunk;
    uint16_t arity;      /* 形参个数 */
    uint16_t nlocals;    /* 局部槽位总数（含形参） */
    int16_t  bi;         /* >= 0 表示内置函数（下标进内置表），无字节码 */
    char    *name;
    ImpV    *upvals;     /* 闭包捕获的值（按值捕获，创建时拷贝） */
    uint16_t nupvals;
    uint8_t  ndefs;      /* 带默认值的尾部形参个数（<=8） */
    uint32_t defc[8];    /* 每个默认值在 chunk.consts 里的下标：第 k 个对应形参 arity-ndefs+k。
                          * 存常量池下标而不是 ImpV，是为了让 GC 顺着 chunk 的常量池跟到它，
                          * 不必给函数对象再加一条跟踪路径。 */
    ImpV     mod;        /* 所属模块的全局表；nil 表示就是主程序的 g_globals。
                          * 标准库函数不能靠「调用时的 g_globals」找自己的兄弟函数，
                          * 否则 import 一结束 g_globals 复原，函数里的 LOAD_GLOBAL 全落空。 */
} ImpFunc;

/* 新建函数对象（进 GC 堆）。名字会拷一份。 */
ImpFunc *imp_func_new(const char *name, int arity);
void     imp_chunk_superopt_deep(ImpFunc *f);   /* 递归处理常量池里的所有函数 */
void     imp_func_register(void);          /* 把 FUNC 类型登记进 GC 回调表 */
ImpV     imp_func_value(ImpFunc *f);
ImpFunc *imp_v_as_func(ImpV v);       /* 非函数返回 NULL */

/* 反汇编（调试用，输出到 stdout） */
void imp_chunk_disasm(const ImpChunk *c, const char *title);

#ifdef __cplusplus
}
#endif
#endif /* IMP_CODE_H */