/* imp_catalog.h —— 错误码目录：码表与文案的**唯一真源**
 *
 * 为什么把码表放进 C 而不放在文档里（2026-12-19）：
 *   改之前统计过一次：docs/errors.md 写了 39 个码，原生核心里只有 27 个，
 *   自举侧只有 10 个，Python 参考 29 个。四个数字互不相同，谁也不是真源。
 *   文档里 E2001–E2008 整段语法码都有表格，原生核心一个都没实现。
 *
 *   现在反过来：表在这个文件里，编译进 imp.exe。
 *     imp --dump-catalog   → JSON（给工具链、给 CI、给宿主）
 *     imp --explain E2003 → 单条解释（给人、也给 AI 查）
 *   docs/errors.md 的码表由 tools/gen_errors_doc.py 从 --dump-catalog 生成，
 *   CI 一比就知道文档和二进制有没有漂。文档漂了，是文档错，不是实现错。
 *
 * layer 字段说明这一条归谁管：
 *   "core"   原生核心 imp_parse.c / imp_vm.c 会真的报出来
 *   "ast"    imp_jsonast.c 的受约束 AST 入口会报
 *   "python" 只有 Python 参考实现报（原生侧不该出现，标出来免得被当成缺实现）
 *   "planned" 已规划、还没实现；CI 允许存在，但必须显式标 planned，不能装成已有
 */
#ifndef IMP_CATALOG_H
#define IMP_CATALOG_H

#include <stddef.h>
#include <stdio.h>

#include "imp_diag.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *code;
    const char *match;   /* 与 fail() 的消息逐字相同；"" 表示只供查询、不参与匹配 */
    const char *exc;
    const char *why;
    const char *fix;
    const char *layer;
} ImpCatEntry;

/* 按消息查表，命中则填 code/exc/why/fix（doc 由 code 拼出）。返回 1 = 命中 */
int imp_catalog_lookup(const char *msg, ImpDiag *d);

/* 按码查表。返回条目，没找到返回 NULL */
const ImpCatEntry *imp_catalog_by_code(const char *code);

/* 所有条目（以 code 为 NULL 的哨兵结尾） */
const ImpCatEntry *imp_catalog_all(void);

/* 整表 → JSON */
void imp_catalog_json(FILE *fp);

#ifdef __cplusplus
}
#endif
#endif /* IMP_CATALOG_H */
