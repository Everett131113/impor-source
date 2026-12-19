/* imp_diag.h —— ImporC 核心 · 结构化诊断
 *
 * 为什么要有这个文件（2026-12-19）：
 *   以前编译器的错误出口是一个 char err[256]。256 字节装不下六段式契约，
 *   实测 E1014 的「修复：」被截成「补齐这」；而且它是单槽位，一次编译
 *   只留有第一个错，宿主拿到的是一条中文句子，没有码、没有列、没有类别，
 *   想路由、想统计、想给模型重试都做不到。
 *
 *   这里把错误从「一段文字」改成「一个结构」：
 *     ImpDiag     —— 一条诊断的全部字段（码/位置/类别/是什么/为什么/怎么改）
 *     ImpDiagSet  —— 一次编译的多条诊断
 *   文本输出一律由结构渲染出来（imp_diag_render），不再各处 snprintf，
 *   所以「屏幕上写的」和「JSON 里给的」永远不可能对不上。
 */
#ifndef IMP_DIAG_H
#define IMP_DIAG_H

#include <stddef.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 一次编译最多收集多少条。取 24：够覆盖一个真实文件里的全部独立错误，
 * 又不会让「逐轮消错」的重编译次数失控（每轮一次编译）。 */
#define IMP_DIAG_MAX 24

typedef struct {
    int  line;        /* 1 基行号；0 = 未知 */
    int  col;         /* 1 基列号；0 = 未知（词法器目前不记列） */
    int  end_line;
    int  end_col;
    char code[8];     /* "E1014"；绝不为空，未分类落 E2099 */
    char exc[24];     /* "ContractError" —— 异常类别 */
    char what[192];   /* 是什么 */
    char why[288];    /* 为什么 */
    char fix[288];    /* 怎么改 */
    char doc[80];     /* 文档锚点，如 "docs/errors.md#E1014" */
} ImpDiag;

typedef struct {
    ImpDiag it[IMP_DIAG_MAX];
    int     n;
    int     truncated;   /* 达到上限还有错没收集到 */
} ImpDiagSet;

/* 清空 */
void imp_diag_set_clear(ImpDiagSet *s);

/* 已经在集合里（同码同行）返回 1：用来判断「这一轮没有新错，可以停」 */
int imp_diag_set_has(const ImpDiagSet *s, int line, const char *code);

/* 一条诊断 → 六段式文本：行号/类别/是什么/码/为什么/修复/文档。
 * 返回 buf；buf 不够长时按 snprintf 语义截断（调用方给 1024 就够）。 */
const char *imp_diag_render(const ImpDiag *d, char *buf, size_t cap);

/* 一条诊断 → 单行摘要（列表用）：第N行: 类别: 是什么 [码] */
const char *imp_diag_render_line(const ImpDiag *d, char *buf, size_t cap);

/* 整集 → JSON 数组，写进 fp。schema_version 用于宿主向后兼容判断。 */
void imp_diag_json(const ImpDiagSet *s, FILE *fp);

/* 同一份 JSON 写进内存。返回完整长度（不含结尾 0），写法同 snprintf：
 * cap 不够就截断、buf 永远以 0 结尾。嵌入 API 用它，避免 tmpfile 依赖。 */
size_t imp_diag_json_buf(const ImpDiagSet *s, char *buf, size_t cap);

/* 一次编译拿回全部独立错误。
 *
 * 做法：imp_compile_set 在解析器顶层做 panic 恢复 —— 出错后把这条语句
 * 剩下的记号吃掉，停在下一行行首，继续解析后面的语句。因此拿到的每条
 * 都是**真实首错**，位置就是源码里的真实行号，不做任何重编译。
 *
 * 刻意做过的取舍（别再走回头路）：
 *   1. 抹行重编译已废弃。那会把词法器的换行吞掉，行号漂移，一个
 *      `print(add(1, 2)` 报出 8 条「缺少 ')'」，其中 6 条指向正确代码。
 *      多报假错比少报错更坏。
 *   2. 括号未闭合时不恢复（paren_depth > 0 直接收尾），只报这一条。
 *   3. 同一行只报第一条：同一行上的第二处错误多半是第一条的连带，
 *      两行互相矛盾的提示会让人改错行。
 *
 * 返回：0 = 源码本来就干净；1 = 收集到至少一条错误（或无法继续）。
 * 注意：收集模式下编出来的字节码可能只有半截回填，**不可执行**，所以
 * 这里只返回状态、不返回 ImpFunc，从签名上就杜绝误用。
 */
int imp_diag_collect(const char *src, size_t len, ImpDiagSet *set);

#ifdef __cplusplus
}
#endif
#endif /* IMP_DIAG_H */
