/* imp_obj.h —— ImporC 核心 · 字符串 / 列表 / 字典对象
 *
 * 三种对象的 public 接口。所有返回值都是 ImpV（NaN-boxed），
 * 拿到的指针指向 GC 管理的 payload —— 所以调用期间必须持有根（临时根或全局槽位）。
 *
 * 布局注意：字符串把字符数据直接接在头部后面（一次分配，一次 cache line），
 * 不做「头指向另一块 buffer」——那样每次读字符串都是两次跳转。
 */
#ifndef IMP_OBJ_H
#define IMP_OBJ_H

#include "imp_gc.h"
#include "imp_dict.h"
#include "imp_value.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 注册三种对象的 trace / release 回调；进程启动时调用一次 */
void imp_obj_init(void);

/* ---------------- 字符串 ---------------- */

/* flags 位 */
#define IMP_STR_ASCII  0x01u   /* 全部是 ASCII：码位下标 == 字节下标，不用建表 */
#define IMP_STR_CPOK   0x02u   /* ncp 已算好 */

typedef struct {
    uint32_t  len;     /* 字节数 */
    uint32_t  hash;    /* 惰性哈希：0 表示还没算过 */
    uint32_t  ncp;     /* 码位数（仅当 IMP_STR_CPOK 置位时有效） */
    uint32_t  flags;
    uint32_t *cps;     /* 惰性构建的码位数组；NULL = 还没建（ASCII 串永远不会建） */
    char      data[1]; /* 紧跟其后，NUL 结尾（方便和 C 接口互操作） */
} ImpStr;

ImpV        imp_str_new(const char *s, size_t len);
ImpV        imp_str_new_cstr(const char *s);
size_t      imp_str_bytes(ImpV v);
const char *imp_str_data(ImpV v);
uint32_t    imp_str_hash(ImpV v);
int         imp_str_equal(ImpV a, ImpV b);
/* 从码位下标切子串（负下标按 Python 语义） */
ImpV        imp_str_slice_cp(ImpV v, long start, long end);

/* 码位视图：第一次调用时把 UTF-8 解成 uint32 数组缓存起来。
 * ASCII 串不建表（下标直接当字节偏移用），因为现实里绝大多数字符串都是 ASCII，
 * 给它们建一张表只是白花内存。 */
size_t      imp_str_len_cp(ImpV v);                  /* 码位数，O(1)（除首次） */
uint32_t    imp_str_cp_at(ImpV v, size_t i);         /* 第 i 个码位，越界返回 0 */
const uint32_t *imp_str_cps(ImpV v, size_t *n);      /* 整张表，O(1)（除首次） */
ImpV        imp_str_from_cps(const uint32_t *cps, size_t n);
/* 码位下标 → 字节偏移（越界返回字节长度） */
size_t      imp_str_byte_off(ImpV v, size_t cp_index);

/* ---------------- 列表 ---------------- */

typedef struct {
    size_t len;
    size_t cap;
    ImpV  *items;
} ImpListO;

ImpV   imp_list_obj_new(size_t cap);
int    imp_list_obj_push(ImpV list, ImpV v);
ImpV   imp_list_obj_get(ImpV list, size_t i);
int    imp_list_obj_set(ImpV list, size_t i, ImpV v);
size_t imp_list_obj_len(ImpV list);
int    imp_list_obj_reserve(ImpV list, size_t want);

/* ---------------- 字典 ---------------- */

typedef struct {
    ImpDict d;         /* 值存的是 ImpV 的位型，键是字节串 */
} ImpDictO;

ImpV imp_dict_obj_new(void);
int  imp_dict_obj_set(ImpV dict, const char *key, size_t klen, ImpV val);
int  imp_dict_obj_get(ImpV dict, const char *key, size_t klen, ImpV *out);
int  imp_dict_obj_del(ImpV dict, const char *key, size_t klen);
size_t imp_dict_obj_len(ImpV dict);
/* 按插入序遍历：*cur 初值 0，取到一项返回 1；用于字典的深比较 */
int  imp_dict_obj_key_at(ImpV dict, size_t *cur,
                         const char **key, size_t *klen, ImpV *val);

/* ---------------- 类与实例 ---------------- */

/* 类：成员表把方法和字段默认值放在一起（键是名字），父类为 nil 表示根类。
 * 实例：字段表 + 指向自己的类。方法不进实例，省内存也省创建时间。 */
typedef struct {
    ImpV name;      /* str */
    ImpV members;   /* dict：方法（FUNC）与字段默认值混放 */
    ImpV parent;    /* CLASS 或 nil */
} ImpClassO;

typedef struct {
    ImpV cls;       /* CLASS */
    ImpV fields;    /* dict：字段名 → 值 */
} ImpInstO;

ImpV imp_class_obj_new(ImpV name, ImpV parent);
ImpV imp_inst_obj_new(ImpV cls, ImpV defaults);
/* 沿父类链查成员；返回 1 表示找到 */
int  imp_class_lookup(ImpV cls, const char *name, size_t len, ImpV *out);
int  imp_class_set_member(ImpV cls, const char *name, size_t len, ImpV val);

/* ---------------- 通用 ---------------- */

/* 值语义哈希 / 相等：给 set、dict 的键用。
 * 数字按数值（1 == 1.0 == bigint(1) 且同哈希），字符串按内容，
 * 其余对象按身份（指针）。这是 Python 的规则。 */
uint32_t    imp_v_hash(ImpV v);
int         imp_v_equal(ImpV a, ImpV b);

int         imp_obj_type(ImpV v);        /* IMP_OT_*，非指针返回 IMP_OT_NONE */
const char *imp_obj_type_name(ImpV v);
/* 内存意义上的引用计数不提供，但可以查对象大小 */
size_t      imp_obj_payload_size(ImpV v);

#ifdef __cplusplus
}
#endif
#endif /* IMP_OBJ_H */