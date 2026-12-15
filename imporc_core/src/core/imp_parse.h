/* imp_parse.h —— ImporC 核心 · 词法 + 语法 + 直接生成字节码
 *
 * 这里没有 AST：解析的同时就把指令发出去。表达式、控制流都是边解析边回填跳转，
 * 少一次中间结构，编译更快，代码也更短。代价是「编译期看不到整棵树」，
 * 所以常量折叠只能做在单个节点的局部（比如 `-1`、`2**10`），跨语句的优化留给以后的遍历器。
 *
 * 支持的语法（P2 子集，P3 再补齐）：
 *   var x = expr              表达式语句
 *   x = expr / a[i] = expr    赋值
 *   if cond { } else { } / else if
 *   while cond { }
 *   for v in seq { }
 *   def f(a, b) { return expr }
 *   break / continue / return
 *   + - * / % // **  == != < <= > >=  and or not  一元 - / not
 *   f(a, b)   a[i]   [1, 2, 3]   "str"   1  2.5  true  false  nil
 * 块一律用花括号（Impor 的花括号形式）；冒号+缩进形式留到 P3。
 */
#ifndef IMP_PARSE_H
#define IMP_PARSE_H

#include <stddef.h>

#include "imp_code.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 编译一段源码，成功返回顶层函数（无参数），失败返回 NULL 并写 err */
ImpFunc *imp_compile(const char *src, size_t len, char *err, size_t errcap);

/* 词法自检：把记号流打出来（调试/测试用） */
void imp_lex_dump(const char *src, size_t len);

#ifdef __cplusplus
}
#endif
#endif /* IMP_PARSE_H */