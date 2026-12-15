/* imp_unicode.h —— ImporC 核心 · Unicode 子系统公开接口
 *
 * 定位：Impor 语言字符串层唯一的 Unicode 真相来源。
 * 解释器（impor/*.py）和 C 后端（c_runtime.c）都应该只通过这层访问字符属性，
 * 不要再用 isalpha()/_wctomb() 这类受 locale 影响的东西。
 *
 * 依赖：src/ucd/ucd_tables.c（由 tools/gen_ucd.py 生成，Unicode 15.1.0）
 * 许可：与 Impor 项目一致
 */
#ifndef IMP_UNICODE_H
#define IMP_UNICODE_H

#include <stddef.h>
#include <stdint.h>
#include "ucd_tables.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef uint32_t ImpRune;          /* 一个码位（不是 UTF-16 码元） */
#define IMP_RUNE_ERROR 0xFFFFFFFFu /* 非法输入的统一返回值 */

/* ============ 一、UTF-8 编解码 ============ */

/* 解码 s 开头的字符，*consumed 写入吃掉的字节数。
   合法返回码位；非法返回 IMP_RUNE_ERROR，*consumed = 1（跳过坏字节）。
   接受标准 UTF-8，拒绝超长编码、代理码位、> U+10FFFF。 */
ImpRune imp_u8_decode(const char *s, size_t len, size_t *consumed);

/* 编码 cp 到 out（至少 4 字节）。返回字节数；非法码位返回 0。 */
size_t imp_u8_encode(ImpRune cp, char *out);

/* 字节数（非法字节按 1 个算），相当于 len(s.decode('utf-8', 'replace')) */
size_t imp_u8_len(const char *s, size_t len);

/* 是否整体是合法 UTF-8 */
int imp_u8_valid(const char *s, size_t len);

/* ============ 二、码位属性（O(log n) 二分） ============ */

/* 查表；未入表（未分配、无任何非默认属性）返回 NULL，调用方按默认值处理。 */
const ImpUcdRec *imp_ucd_find(ImpRune cp);

unsigned    imp_uc_category(ImpRune cp);        /* enum ImpCategory */
const char *imp_uc_category_name(unsigned cat); /* "Lu" / "Nd" … */
const char *imp_uc_category_long(unsigned cat); /* "Uppercase_Letter" … */
int         imp_uc_ccc(ImpRune cp);             /* 组合类 0..254 */
int         imp_uc_bidi(ImpRune cp);            /* enum ImpBidi */
int         imp_uc_width(ImpRune cp);           /* enum ImpWidth */
int         imp_uc_is_mirrored(ImpRune cp);
int         imp_uc_is_private(ImpRune cp);      /* 私用区 Co */
int         imp_uc_is_surrogate(ImpRune cp);    /* 代理区 Cs */
int         imp_uc_digit(ImpRune cp);           /* 十进制值 0..9，否则 -1 */
int         imp_uc_numeric(ImpRune cp, double *out); /* 数值 ½ → 0.5 */

/* ============ 三、类别谓词（对齐 Python str 方法语义） ============ */

int imp_uc_isalpha(ImpRune cp);      /* Lu Ll Lt Lm Lo */
int imp_uc_isdecimal(ImpRune cp);    /* Nd */
int imp_uc_isdigit(ImpRune cp);      /* Nd + 上标数字等 No */
int imp_uc_isnumeric(ImpRune cp);    /* Nd Nl No */
int imp_uc_isspace(ImpRune cp);      /* 含 U+00A0 之外的 Zs/Zl/Zp + 制表换行 */
int imp_uc_isupper(ImpRune cp);
int imp_uc_islower(ImpRune cp);
int imp_uc_istitle(ImpRune cp);      /* Lt */
int imp_uc_isalnum(ImpRune cp);
int imp_uc_isprintable(ImpRune cp);  /* 非 Cc/Cf/Cs/Co/Cn/Zl/Zp */
int imp_uc_is_ident_start(ImpRune cp);
int imp_uc_is_ident_cont(ImpRune cp);

/* ============ 四、大小写 ============ */

ImpRune imp_uc_toupper(ImpRune cp);
ImpRune imp_uc_tolower(ImpRune cp);
ImpRune imp_uc_totitle(ImpRune cp);

/* 全量大小写折叠（ß → ss，İ → i̇）。写入 out[0..2]，返回码位个数。 */
size_t imp_uc_tofold(ImpRune cp, ImpRune out[3]);

/* 整串操作：申请新缓冲区，调用方 free。返回码位数，失败返回 (size_t)-1。 */
char *imp_u8_upper(const char *s, size_t len, size_t *out_len);
char *imp_u8_lower(const char *s, size_t len, size_t *out_len);
char *imp_u8_casefold(const char *s, size_t len, size_t *out_len);

/* ============ 五、终端宽度 ============ */

/* 0 = 组合符（不占位），1 = 普通，2 = 全角，-1 = 控制符 */
int imp_uc_wcwidth(ImpRune cp);
/* 整串显示宽度 */
int imp_u8_display_width(const char *s, size_t len);

/* ============ 六、字符名 ============ */

/* 写入名称（不含尖括号），返回长度；无名称返回 0。
   算法名（CJK 统一汉字、谚文音节）在这里现场拼。 */
size_t imp_uc_name(ImpRune cp, char *buf, size_t cap);

/* 按名称反查（“LATIN CAPITAL LETTER A” → 0x41），找不到返回 IMP_RUNE_ERROR。
   走顺序扫描，调用频率低，不值得再维护一张倒排表。 */
ImpRune imp_uc_lookup_name(const char *name);

/* ============ 七、归一化（UAX #15） ============ */

enum { IMP_NFD = 0, IMP_NFC = 1, IMP_NFKD = 2, IMP_NFKC = 3 };

/* 归一化整串，申请新缓冲区，调用方 free。返回码位数。 */
char *imp_u8_normalize(const char *s, size_t len, int form, size_t *out_len);

/* 单码位折叠成 NFD 序列，写入 out（容量 cap），返回长度。
   用于单字符的快速查询（如正则的 case-insensitive 比较）。 */
size_t imp_uc_decompose(ImpRune cp, int compat, ImpRune *out, size_t cap);

/* ============ 八、自检 ============ */

/* 跑一遍内部一致性检查，返回失败项数，全部通过返回 0。
   msg 写入首个失败描述。 */
int imp_uc_selftest(char *msg, size_t cap);

#ifdef __cplusplus
}
#endif
#endif /* IMP_UNICODE_H */