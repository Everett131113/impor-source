/* imp_cregex.h —— C 实现的正则引擎 */
#ifndef IMP_CREGEX_H
#define IMP_CREGEX_H

#include "imp_gc.h"
#include "imp_value.h"

#ifdef __cplusplus
extern "C" {
#endif

long  imp_cregex_find(const char *pat, size_t pn, const char *s, size_t sn);
int   imp_cregex_match(const char *pat, size_t pn, const char *s, size_t sn);
ImpV  imp_cregex_find_all(const char *pat, size_t pn, const char *s, size_t sn, int limit);
ImpV  imp_cregex_spans(const char *pat, size_t pn, const char *s, size_t sn, int limit);
ImpV  imp_cregex_split(const char *pat, size_t pn, const char *s, size_t sn, int limit);
ImpV  imp_cregex_replace(const char *pat, size_t pn, const char *s, size_t sn,
                         const char *rep, size_t rn, int limit);
int   imp_cregex_is_literal(const char *pat, size_t pn);

#ifdef __cplusplus
}
#endif
#endif /* IMP_CREGEX_H */