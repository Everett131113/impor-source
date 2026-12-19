/* 由 Impor imporc --lib 生成，勿手改。 */
#ifndef IMPOR_LIB_H
#define IMPOR_LIB_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef IMPOR_API
#  define IMPOR_API __declspec(dllexport)
#endif


IMPOR_API void impor_free_str(const char *s);
IMPOR_API void impor_runtime_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
