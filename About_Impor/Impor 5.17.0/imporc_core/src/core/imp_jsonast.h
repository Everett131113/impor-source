/* imp_jsonast.h —— 受约束的 JSON AST 执行入口
 *
 * 为什么要有这个东西：宿主（AI 应用、规则平台）不该把模型吐出来的**源码文本**
 * 直接喂给编译器。文本入口的语法面有多大，攻击面就有多大；而模型真正需要的
 * 表达力只有那一小组节点。所以这里定义一套**封闭**的节点集合，输入是 JSON，
 * 输出是字节码 —— 中间没有任何一行 Impor 源码被拼出来。
 *
 * 三条硬约束（缺一条这个入口就没有产品意义）：
 *   1. 封闭集合：不认识的 k 一律 E2202，不认识的字段一律 E2208。模型写错就是错，
 *      不会"碰巧被当成别的意思跑过去"。
 *   2. 有限规模：表达式深度、节点总数都有上限，构造式攻击（一万层嵌套 JSON）
 *      在解析阶段就被挡住，不会变成栈溢出。
 *   3. 同一套预算：出来的字节码和源码编出来的是同一种东西，--max-steps /
 *      --max-ms / --max-mem / --max-out / --max-alloc 全部照常生效，
 *      错误码也照常是 E1013 这一套，不另开一套。
 *
 * 语法见 docs/AST-受约束执行.md，机读定义见 ai/impor-ast.schema.json。
 */
#ifndef IMP_JSONAST_H
#define IMP_JSONAST_H

#include <stddef.h>

#include "imp_code.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 编译一段 JSON AST 文本，成功返回顶层函数（无参数），失败返回 NULL 并写 err。
 * err 里是六段式契约文本：第N行: Exception: 什么 [码] / 为什么 / 修复 / 文档 */
ImpFunc *imp_jsonast_compile(const char *json, size_t len, char *err, size_t errcap);

#ifdef __cplusplus
}
#endif
#endif /* IMP_JSONAST_H */
