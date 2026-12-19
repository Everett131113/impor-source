/* imp_cjson.h —— C 实现的 JSON 解析与序列化 */
#ifndef IMP_CJSON_H
#define IMP_CJSON_H

#include "imp_gc.h"
#include "imp_value.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 解析一段 JSON 文本，失败返回 nil */
ImpV imp_cjson_parse(const char *s, size_t n);
/* 最近一次 imp_cjson_parse 是否失败（合法 "null" 也返回 nil，只能用这个区分） */
int imp_cjson_last_error(void);
/* 把任意值序列化成 JSON 文本（dict / list / str / number / bool / nil） */
ImpV imp_cjson_dump(ImpV v);

#ifdef __cplusplus
}
#endif
#endif /* IMP_CJSON_H */