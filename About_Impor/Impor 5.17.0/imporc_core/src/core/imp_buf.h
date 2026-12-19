/* imp_buf.h —— ImporC 核心 · 字节缓冲与字符串构造
 *
 * 为什么需要它：Impor 里 `s = s + "x"` 在循环里跑一万次，
 * 如果每次都 malloc 一个新串再把旧内容拷一遍，就是 O(n²)。
 * 所有「边算边长」的地方（编译器的输出、join、格式化、UTF-8 拼装）
 * 都必须走 ImpBuf：容量翻倍增长，摊还 O(1)。
 */
#ifndef IMP_BUF_H
#define IMP_BUF_H

#include <stddef.h>
#include <stdint.h>
#include "imp_unicode.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char  *p;      /* 始终 NUL 结尾（哪怕 len == 0） */
    size_t len;    /* 有效字节数，不含结尾 NUL */
    size_t cap;    /* 已分配容量，至少 len + 1 */
    int    oom;    /* 一旦置 1，后续写入全部静默失败 */
} ImpBuf;

void imp_buf_init(ImpBuf *b);
void imp_buf_free(ImpBuf *b);
void imp_buf_clear(ImpBuf *b);

/* 预留 extra 字节。成功 0，失败 -1（并置 oom）。 */
int imp_buf_reserve(ImpBuf *b, size_t extra);

int imp_buf_put(ImpBuf *b, const void *data, size_t n);
int imp_buf_putc(ImpBuf *b, char c);
int imp_buf_puts(ImpBuf *b, const char *s);
int imp_buf_putrune(ImpBuf *b, ImpRune cp);          /* UTF-8 编码后追加 */
int imp_buf_put_int(ImpBuf *b, long long v);         /* 十进制，不依赖 locale */
int imp_buf_printf(ImpBuf *b, const char *fmt, ...); /* 简易 %s %d %u %x %c %% */

/* 保证 NUL 结尾并返回指针；b 为空时返回 ""。 */
const char *imp_buf_cstr(ImpBuf *b);

/* 从缓冲里摘走字符串（所有权转移给调用方，缓冲清空）。失败返回 NULL。 */
char *imp_buf_detach(ImpBuf *b);

/* ---- 字符串查询（全部按字节，调用方保证是合法 UTF-8 时结果才有意义） ---- */

/* 子串查找，返回偏移；找不到返回 (size_t)-1 */
size_t imp_str_find(const char *hay, size_t hlen, const char *needle, size_t nlen);
int    imp_str_startswith(const char *s, size_t len, const char *prefix);
int    imp_str_endswith(const char *s, size_t len, const char *suffix);

/* 按码位取子串范围 [start, end)，写入 b（覆盖写入，先 clear）。
   start/end 越界会自动夹住，不报错 —— 和 Python 切片一致。 */
int imp_str_slice(ImpBuf *b, const char *s, size_t len, long start, long end);

#ifdef __cplusplus
}
#endif
#endif /* IMP_BUF_H */