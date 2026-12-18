/* imp_jsonast.c —— 受约束的 JSON AST → 字节码
 *
 * 设计取舍（与"JSON 转成源码文本再编译"的区别）：
 *   那条路省事，但等于承认"模型还是在写源码，只是绕了一圈"，审计时讲不清。
 *   这里直接把每个节点翻译成指令，源码文本在整个链路里不存在。
 *
 * 节点集合刻意做小：语句 12 种、表达式 20 种。规则判定、日志清洗、编排
 * 这类"跑在宿主里的一段可信度未知的逻辑"用不到类、闭包、import、try，
 * 需要它们的时候应该由宿主写那部分，而不是让模型生成。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imp_jsonast.h"
#include "imp_cjson.h"
#include "imp_code.h"
#include "imp_dict.h"
#include "imp_gc.h"
#include "imp_int.h"
#include "imp_obj.h"
#include "imp_value.h"

#define JA_MAX_DEPTH   64
#define JA_MAX_NODES   100000
#define JA_MAX_LOOPS   16
#define JA_MAX_JUMPS   64
#define JA_NAME_MAX    64

typedef struct {
    char name[JA_NAME_MAX];
    int  slot;
} JaLocal;

typedef struct {
    uint32_t start, cont;
    uint32_t breaks[JA_MAX_JUMPS]; int nb;
    uint32_t conts[JA_MAX_JUMPS];  int nc;
} JaLoop;

typedef struct {
    ImpFunc *fn;
    JaLocal *locals;
    int      nlocals, clocals, maxlocals;
    int      is_top;
    int      failed;
    char     err[512];
    int      depth;
    int      budget;
    int      line;
    JaLoop   loops[JA_MAX_LOOPS];
    int      loop_depth;
} Ja;

/* ---------------- 错误 ---------------- */

/* 字段封闭集合：语句与表达式各一张。模型拼错字段名（naem、valeu）必须当场报错，
 * 不能静默忽略——"忽略未知字段"是这类入口最常见的静默算错来源。 */
static const char *const JA_STMT_FIELDS[] = {
    "k", "line", "name", "v", "obj", "idx", "c", "then", "else", "body", "params", "seq", NULL
};
static const char *const JA_EXPR_FIELDS[] = {
    "k", "line", "v", "l", "r", "op", "fn", "args", "obj", "idx", "name", NULL
};
static const char *const JA_ROOT_FIELDS[] = { "impor_ast", "body", "meta", NULL };

static int ja_check_fields(Ja *J, ImpV node, const char *const *allowed, const char *what);

static void jfail(Ja *J, const char *code, const char *exc, const char *what,
                  const char *why, const char *fix)
{
    if (J->failed) return;
    J->failed = 1;
    snprintf(J->err, sizeof(J->err),
             "第%d行: %s: %s [%s]\n  为什么： %s\n  修复： %s\n  文档： docs/errors.md#%s",
             J->line, exc, what, code, why, fix, code);
}

/* ---------------- 小工具 ---------------- */

static int ja_is_str(ImpV v)  { return imp_v_is_ptr(v) && imp_obj_type(v) == IMP_OT_STR; }
static int ja_is_list(ImpV v) { return imp_v_is_ptr(v) && imp_obj_type(v) == IMP_OT_LIST; }
static int ja_is_dict(ImpV v) { return imp_v_is_ptr(v) && imp_obj_type(v) == IMP_OT_DICT; }

static ImpDict *ja_dict_raw(ImpV v) { return &((ImpDictO *)imp_v_as_ptr(v))->d; }

static int ja_key_is(ImpV k, const char *lit)
{
    size_t n;
    if (!ja_is_str(k)) return 0;
    n = imp_str_bytes(k);
    return n == strlen(lit) && memcmp(imp_str_data(k), lit, n) == 0;
}

static int ja_get(ImpV d, const char *key, ImpV *out)
{
    return imp_dict_obj_get(d, key, strlen(key), out);
}

static ImpChunk *ja_ch(Ja *J) { return &J->fn->chunk; }

static void je(Ja *J, uint8_t op)                       { imp_emit(ja_ch(J), op, (uint32_t)J->line); }
static void je_u16(Ja *J, uint8_t op, uint16_t x)       { imp_emit(ja_ch(J), op, (uint32_t)J->line); imp_emit_u16(ja_ch(J), x, (uint32_t)J->line); }
static void je_u32(Ja *J, uint8_t op, uint32_t x)       { imp_emit(ja_ch(J), op, (uint32_t)J->line); imp_emit_u32(ja_ch(J), x, (uint32_t)J->line); }
static uint32_t je_jump(Ja *J, uint8_t op)              { return imp_emit_jump(ja_ch(J), op, (uint32_t)J->line); }
static uint32_t ja_const(Ja *J, ImpV v)                 { return imp_chunk_add_const(ja_ch(J), v); }

static uint32_t ja_name_const(Ja *J, const char *s, size_t n)
{
    return ja_const(J, imp_str_new(s, n));
}

/* ---------------- 名字与局部槽位 ---------------- */

static int ja_ident_ok(const char *s, size_t n)
{
    size_t i;
    if (n == 0 || n >= JA_NAME_MAX) return 0;
    if (!((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z') || s[0] == '_')) return 0;
    for (i = 1; i < n; i++) {
        char c = s[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
            return 0;
    }
    return 1;
}

/* 读一个"名字"字段。不是标识符就 E2204，绝不把奇怪字符放进名字常量里 */
static int ja_name_field(Ja *J, ImpV node, const char *key, char *buf, size_t cap, int required)
{
    ImpV v;
    if (!ja_get(node, key, &v)) {
        if (!required) { buf[0] = 0; return 0; }
        jfail(J, "E2203", "AstError", "节点缺少名字字段",
              "语句节点必须带 name，编译期拿不到变量名就没法分配槽位",
              "补上 name，例如 {\"k\":\"var\",\"name\":\"x\",\"v\":...}");
        return -1;
    }
    if (!ja_is_str(v)) {
        jfail(J, "E2203", "AstError", "name 必须是字符串",
              "JSON 数字或对象不能当变量名",
              "写成 \"name\":\"x\"");
        return -1;
    }
    if (!ja_ident_ok(imp_str_data(v), imp_str_bytes(v))) {
        jfail(J, "E2204", "AstError", "变量名不合法",
              "名字只允许字母、数字、下划线，且不能以数字开头（限 63 字节）",
              "换一个合法名字，别用空格、点号或中文标点");
        return -1;
    }
    {
        size_t n = imp_str_bytes(v);
        if (n >= cap) n = cap - 1;
        memcpy(buf, imp_str_data(v), n);
        buf[n] = 0;
    }
    return 1;
}

static int ja_local_find(Ja *J, const char *name)
{
    int i;
    for (i = 0; i < J->nlocals; i++)
        if (strcmp(J->locals[i].name, name) == 0) return J->locals[i].slot;
    return -1;
}

static int ja_local_declare(Ja *J, const char *name)
{
    int slot = ja_local_find(J, name);
    if (slot >= 0) return slot;
    if (J->nlocals == J->clocals) {
        int cap = J->clocals ? J->clocals * 2 : 16;
        JaLocal *nl = (JaLocal *)realloc(J->locals, (size_t)cap * sizeof(JaLocal));
        if (!nl) {
            jfail(J, "E2206", "AstError", "内存不足", "编译期分配局部表失败", "减小脚本规模");
            return 0;
        }
        J->locals = nl;
        J->clocals = cap;
    }
    slot = J->maxlocals++;
    snprintf(J->locals[J->nlocals].name, JA_NAME_MAX, "%s", name);
    J->locals[J->nlocals].slot = slot;
    J->nlocals++;
    return slot;
}

/* 读名字：局部 → 全局。顶层没有局部，全走全局（与源码编译一致） */
static void ja_load_name(Ja *J, const char *name)
{
    int slot = ja_local_find(J, name);
    if (slot >= 0) {
        je_u16(J, OP_LOAD_LOCAL, (uint16_t)slot);
    } else {
        je_u32(J, OP_LOAD_GLOBAL, ja_name_const(J, name, strlen(name)));
    }
}

/* 写名字：顶层写全局，函数体里没声明过就新建局部（绝不悄悄改全局） */
static void ja_store_name(Ja *J, const char *name)
{
    int slot = ja_local_find(J, name);
    if (slot < 0 && !J->is_top) slot = ja_local_declare(J, name);
    if (slot >= 0) {
        je_u16(J, OP_STORE_LOCAL, (uint16_t)slot);
    } else {
        je_u32(J, OP_STORE_GLOBAL, ja_name_const(J, name, strlen(name)));
    }
}

/* ---------------- 数字与字面量 ---------------- */

static void ja_int_literal(Ja *J, int64_t x)
{
    if (x >= -2147483647LL - 1 && x <= 2147483647LL) {
        je(J, OP_INT);
        imp_emit_i32(ja_ch(J), (int32_t)x, (uint32_t)J->line);
    } else {
        je_u32(J, OP_CONST, ja_const(J, imp_int_from_i64(x)));
    }
}

/* ---------------- 循环 ---------------- */

static void ja_loop_push(Ja *J, uint32_t start)
{
    if (J->loop_depth >= JA_MAX_LOOPS) {
        jfail(J, "E2206", "AstError", "循环嵌套过深", "超过 16 层", "拆分循环");
        return;
    }
    J->loops[J->loop_depth].start = start;
    J->loops[J->loop_depth].cont = start;
    J->loops[J->loop_depth].nb = 0;
    J->loops[J->loop_depth].nc = 0;
    J->loop_depth++;
}

static void ja_loop_add(Ja *J, int is_break, uint32_t at)
{
    JaLoop *lp = &J->loops[J->loop_depth - 1];
    if (is_break) {
        if (lp->nb < JA_MAX_JUMPS) lp->breaks[lp->nb++] = at;
    } else {
        if (lp->nc < JA_MAX_JUMPS) lp->conts[lp->nc++] = at;
    }
}

static void ja_loop_pop(Ja *J, uint32_t end)
{
    JaLoop *lp;
    int i;
    if (J->loop_depth <= 0) return;
    lp = &J->loops[--J->loop_depth];
    for (i = 0; i < lp->nb; i++) imp_patch_jump_to(ja_ch(J), lp->breaks[i], end);
    for (i = 0; i < lp->nc; i++) imp_patch_jump_to(ja_ch(J), lp->conts[i], lp->cont);
}

/* ---------------- 表达式 ---------------- */

static void ja_expr(Ja *J, ImpV node);
static void ja_stmt(Ja *J, ImpV node);
static void ja_block(Ja *J, ImpV arr);

static int ja_enter(Ja *J)
{
    if (J->failed) return 0;
    if (J->depth >= JA_MAX_DEPTH) {
        jfail(J, "E2206", "AstError", "AST 嵌套过深",
              "表达式层级超过 64 层，正常业务逻辑用不到这么深",
              "把长表达式拆成几个中间变量（var t1 = ...）");
        return 0;
    }
    if (J->budget <= 0) {
        jfail(J, "E2206", "AstError", "AST 节点过多",
              "单次提交的节点上限是 100000",
              "拆成多个脚本，或把循环写进 Impor 而不是展开");
        return 0;
    }
    J->budget--;
    J->depth++;
    return 1;
}

static void ja_leave(Ja *J) { J->depth--; }

/* 取子节点并校验它是对象 */
static int ja_obj_field(Ja *J, ImpV node, const char *key, ImpV *out, int required)
{
    if (!ja_get(node, key, out)) {
        if (!required) return 0;
        jfail(J, "E2203", "AstError", "节点缺少必需字段",
              "这个节点少了一个子表达式字段",
              "对照 docs/AST-受约束执行.md 的字段表补齐");
        return -1;
    }
    if (!ja_is_dict(*out)) {
        jfail(J, "E2203", "AstError", "子节点必须是对象",
              "每个节点都要写成 {\"k\":...} 形式的 JSON 对象",
              "把数组或字面量包成节点，例如 {\"k\":\"list\",\"v\":[...]}");
        return -1;
    }
    return 1;
}

static const char *ja_kind(ImpV node)
{
    ImpV k;
    if (!ja_is_dict(node)) return NULL;
    if (!ja_get(node, "k", &k)) return NULL;
    if (!ja_is_str(k)) return NULL;
    return imp_str_data(k);
}

static int ja_kind_is(ImpV node, const char *lit)
{
    const char *k = ja_kind(node);
    return k && strcmp(k, lit) == 0;
}

static void ja_binop(Ja *J, ImpV node, uint8_t op)
{
    ImpV l, r;
    if (ja_obj_field(J, node, "l", &l, 1) <= 0) return;
    if (ja_obj_field(J, node, "r", &r, 1) <= 0) return;
    if (J->failed) return;
    ja_expr(J, l);
    ja_expr(J, r);
    je(J, op);
}

static void ja_cmpop(Ja *J, ImpV node, uint8_t op)
{
    ja_binop(J, node, op);
}

static void ja_expr(Ja *J, ImpV node)
{
    const char *k;
    ImpV v;

    if (!ja_enter(J)) return;

    if (!ja_check_fields(J, node, JA_EXPR_FIELDS,
                         "表达式节点可用字段：k line v l r op fn args obj idx name")) { ja_leave(J); return; }

    k = ja_kind(node);
    if (!k) {
        jfail(J, "E2202", "AstError", "节点缺少 k（类型）字段",
              "每个表达式节点都必须有字符串字段 k",
              "例如 {\"k\":\"name\",\"v\":\"x\"}");
        ja_leave(J);
        return;
    }

    if (strcmp(k, "int") == 0 || strcmp(k, "float") == 0) {
        if (!ja_get(node, "v", &v)) {
            jfail(J, "E2203", "AstError", "数字节点缺少 v", "v 必须是 JSON 数字", "{\"k\":\"int\",\"v\":1}");
        } else if (imp_v_is_number(v)) {
            if (strcmp(k, "float") == 0) {
                je_u32(J, OP_CONST, ja_const(J, imp_v_double(imp_v_as_double(v))));
            } else if (imp_v_is_int(v) || imp_v_is_big(v)) {
                int64_t x = 0;
                if (imp_int_fits_i64(v, &x)) ja_int_literal(J, x);
                else je_u32(J, OP_CONST, ja_const(J, v));
            } else {
                double d = imp_v_as_double(v);
                int64_t x = (int64_t)d;
                if ((double)x == d && d > -9.0e15 && d < 9.0e15) ja_int_literal(J, x);
                else je_u32(J, OP_CONST, ja_const(J, imp_v_double(d)));
            }
        } else {
            jfail(J, "E2203", "AstError", "数字节点的 v 不是数字", "字符串 \"1\" 不等于整数 1", "去掉引号");
        }
    } else if (strcmp(k, "str") == 0) {
        if (!ja_get(node, "v", &v) || !ja_is_str(v)) {
            jfail(J, "E2203", "AstError", "字符串节点的 v 必须是字符串", "v 字段缺失或不是 JSON 字符串", "{\"k\":\"str\",\"v\":\"abc\"}");
        } else {
            je_u32(J, OP_CONST, ja_const(J, v));
        }
    } else if (strcmp(k, "bool") == 0) {
        if (!ja_get(node, "v", &v) || !imp_v_is_bool(v)) {
            jfail(J, "E2203", "AstError", "bool 节点的 v 必须是 true/false", "不要写成 1/0 或字符串", "{\"k\":\"bool\",\"v\":true}");
        } else {
            je(J, imp_v_truthy(v) ? OP_TRUE : OP_FALSE);
        }
    } else if (strcmp(k, "nil") == 0) {
        je(J, OP_NIL);
    } else if (strcmp(k, "name") == 0) {
        char nm[JA_NAME_MAX];
        if (ja_name_field(J, node, "v", nm, sizeof(nm), 1) == 1) ja_load_name(J, nm);
    } else if (strcmp(k, "list") == 0) {
        uint16_t n = 0;
        if (!ja_get(node, "v", &v) || !ja_is_list(v)) {
            jfail(J, "E2203", "AstError", "list 节点的 v 必须是数组", "v 字段缺失或不是 JSON 数组", "{\"k\":\"list\",\"v\":[1,2]}");
        } else {
            size_t i, len = imp_list_obj_len(v);
            if (len > 65535) {
                jfail(J, "E2206", "AstError", "字面量元素过多", "单个字面量最多 65535 个元素", "用循环构造");
            } else {
                for (i = 0; i < len && !J->failed; i++) ja_expr(J, imp_list_obj_get(v, i));
                n = (uint16_t)len;
                je_u16(J, OP_BUILD_LIST, n);
            }
        }
    } else if (strcmp(k, "dict") == 0) {
        /* v 是对象：键按插入序进常量，值逐个求值。JSON 对象序即字典序（Impor 字典有序） */
        if (!ja_get(node, "v", &v) || !ja_is_dict(v)) {
            jfail(J, "E2203", "AstError", "dict 节点的 v 必须是对象", "v 字段缺失或不是 JSON 对象", "{\"k\":\"dict\",\"v\":{\"a\":1}}");
        } else if (imp_dict_obj_len(v) > 65535) {
            jfail(J, "E2206", "AstError", "字典字面量过大", "单个字面量最多 65535 个键", "用循环构造");
        } else {
            /* 单趟遍历：键按插入序发常量，值就地求值。dict 本身在根上，值不会被收走 */
            ImpDict *d = ja_dict_raw(v);
            size_t cur = 0, n = 0;
            const char *key; size_t klen; int64_t raw;
            imp_gc_push_temp(v);
            while (imp_dict_iter(d, &cur, &key, &klen, &raw) && !J->failed) {
                ImpV val;
                je_u32(J, OP_CONST, ja_const(J, imp_str_new(key, klen)));
                if (!imp_dict_obj_get(v, key, klen, &val)) {
                    jfail(J, "E2203", "AstError", "字典取值失败", "键在遍历期间消失", "重试一次");
                    break;
                }
                ja_expr(J, val);
                n++;
            }
            imp_gc_pop_temps(1);
            if (!J->failed) je_u16(J, OP_BUILD_DICT, (uint16_t)n);
        }
    } else if (strcmp(k, "bin") == 0) {
        ImpV op;
        const char *o = NULL;
        if (!ja_get(node, "op", &op) || !ja_is_str(op)) {
            jfail(J, "E2203", "AstError", "bin 节点缺少 op", "op 必须是字符串", "{\"k\":\"bin\",\"op\":\"+\",...}");
        } else {
            o = imp_str_data(op);
            if (strcmp(o, "+") == 0) ja_binop(J, node, OP_ADD);
            else if (strcmp(o, "-") == 0) ja_binop(J, node, OP_SUB);
            else if (strcmp(o, "*") == 0) ja_binop(J, node, OP_MUL);
            else if (strcmp(o, "/") == 0) ja_binop(J, node, OP_DIV);
            else if (strcmp(o, "%") == 0) ja_binop(J, node, OP_MOD);
            else if (strcmp(o, "//") == 0) ja_binop(J, node, OP_FLOORDIV);
            else if (strcmp(o, "**") == 0) ja_binop(J, node, OP_POW);
            else if (strcmp(o, "&") == 0) ja_binop(J, node, OP_BAND);
            else if (strcmp(o, "|") == 0) ja_binop(J, node, OP_BOR);
            else if (strcmp(o, "^") == 0) ja_binop(J, node, OP_BXOR);
            else if (strcmp(o, "<<") == 0) ja_binop(J, node, OP_SHL);
            else if (strcmp(o, ">>") == 0) ja_binop(J, node, OP_SHR);
            else jfail(J, "E2202", "AstError", "不认识的二元运算符", "op 不在封闭集合里", "可用：+ - * / % // ** & | ^ << >>");
        }
    } else if (strcmp(k, "cmp") == 0) {
        ImpV op;
        const char *o;
        if (!ja_get(node, "op", &op) || !ja_is_str(op)) {
            jfail(J, "E2203", "AstError", "cmp 节点缺少 op", "op 必须是字符串", "{\"k\":\"cmp\",\"op\":\"<\",...}");
        } else {
            o = imp_str_data(op);
            if (strcmp(o, "==") == 0) ja_cmpop(J, node, OP_EQ);
            else if (strcmp(o, "!=") == 0) ja_cmpop(J, node, OP_NE);
            else if (strcmp(o, "<") == 0) ja_cmpop(J, node, OP_LT);
            else if (strcmp(o, "<=") == 0) ja_cmpop(J, node, OP_LE);
            else if (strcmp(o, ">") == 0) ja_cmpop(J, node, OP_GT);
            else if (strcmp(o, ">=") == 0) ja_cmpop(J, node, OP_GE);
            else if (strcmp(o, "in") == 0) ja_cmpop(J, node, OP_IN);
            else jfail(J, "E2202", "AstError", "不认识的比较运算符", "op 不在封闭集合里", "可用：== != < <= > >= in");
        }
    } else if (strcmp(k, "and") == 0 || strcmp(k, "or") == 0) {
        ImpV l, r;
        int is_and = (k[0] == 'a');
        if (ja_obj_field(J, node, "l", &l, 1) <= 0) { ja_leave(J); return; }
        if (ja_obj_field(J, node, "r", &r, 1) <= 0) { ja_leave(J); return; }
        ja_expr(J, l);
        {
            uint32_t j = je_jump(J, is_and ? OP_JUMP_IF_FALSE_KEEP : OP_JUMP_IF_TRUE_KEEP);
            ja_expr(J, r);
            imp_patch_jump(ja_ch(J), j);
        }
    } else if (strcmp(k, "not") == 0 || strcmp(k, "neg") == 0 || strcmp(k, "bnot") == 0) {
        ImpV sub;
        if (ja_obj_field(J, node, "v", &sub, 1) <= 0) { ja_leave(J); return; }
        ja_expr(J, sub);
        je(J, k[0] == 'n' ? (k[1] == 'o' ? OP_NOT : OP_NEG) : OP_BNOT);
    } else if (strcmp(k, "call") == 0) {
        ImpV fn, args;
        if (ja_obj_field(J, node, "fn", &fn, 1) <= 0) { ja_leave(J); return; }
        ja_expr(J, fn);
        if (!ja_get(node, "args", &args)) {
            je_u16(J, OP_CALL, 0);
        } else if (!ja_is_list(args)) {
            jfail(J, "E2203", "AstError", "call 的 args 必须是数组", "args 字段写成了非数组", "{\"k\":\"call\",\"fn\":...,\"args\":[1,2]}");
        } else {
            size_t i, len = imp_list_obj_len(args);
            if (len > 255) {
                jfail(J, "E2206", "AstError", "实参过多", "单次调用最多 255 个参数", "改成传列表");
            } else {
                for (i = 0; i < len && !J->failed; i++) ja_expr(J, imp_list_obj_get(args, i));
                je_u16(J, OP_CALL, (uint16_t)len);
            }
        }
    } else if (strcmp(k, "method") == 0) {
        ImpV obj, args;
        char nm[JA_NAME_MAX];
        uint32_t ci;
        size_t len = 0, i;
        if (ja_name_field(J, node, "name", nm, sizeof(nm), 1) != 1) { ja_leave(J); return; }
        if (ja_obj_field(J, node, "obj", &obj, 1) <= 0) { ja_leave(J); return; }
        ja_expr(J, obj);
        if (ja_get(node, "args", &args)) {
            if (!ja_is_list(args)) {
                jfail(J, "E2203", "AstError", "method 的 args 必须是数组", "args 字段写成了非数组", "\"args\":[1]");
                ja_leave(J);
                return;
            }
            len = imp_list_obj_len(args);
            if (len > 255) {
                jfail(J, "E2206", "AstError", "实参过多", "单次调用最多 255 个参数", "改成传列表");
                ja_leave(J);
                return;
            }
            for (i = 0; i < len && !J->failed; i++) ja_expr(J, imp_list_obj_get(args, i));
        }
        /* OP_CALL_METHOD 操作数：名字常量 u16 + 实参个数 u16（连续两个 u16，不各带操作码） */
        ci = ja_name_const(J, nm, strlen(nm));
        imp_emit(ja_ch(J), OP_CALL_METHOD, (uint32_t)J->line);
        imp_emit_u16(ja_ch(J), (uint16_t)ci, (uint32_t)J->line);
        imp_emit_u16(ja_ch(J), (uint16_t)len, (uint32_t)J->line);
    } else if (strcmp(k, "attr") == 0) {
        ImpV obj;
        char nm[JA_NAME_MAX];
        if (ja_name_field(J, node, "name", nm, sizeof(nm), 1) != 1) { ja_leave(J); return; }
        if (ja_obj_field(J, node, "obj", &obj, 1) <= 0) { ja_leave(J); return; }
        ja_expr(J, obj);
        je_u32(J, OP_GET_ATTR, ja_name_const(J, nm, strlen(nm)));
    } else if (strcmp(k, "index") == 0) {
        ImpV obj, idx;
        if (ja_obj_field(J, node, "obj", &obj, 1) <= 0) { ja_leave(J); return; }
        if (ja_obj_field(J, node, "idx", &idx, 1) <= 0) { ja_leave(J); return; }
        ja_expr(J, obj);
        ja_expr(J, idx);
        je(J, OP_SUBSCR);
    } else if (strcmp(k, "len") == 0) {
        ImpV sub;
        if (ja_obj_field(J, node, "v", &sub, 1) <= 0) { ja_leave(J); return; }
        ja_expr(J, sub);
        je(J, OP_LEN);
    } else {
        jfail(J, "E2202", "AstError", "不认识的节点类型",
              "k 不在封闭集合里（这是白名单，不是可扩展语法）",
              "表达式可用：int float str bool nil name list dict bin cmp and or not neg bnot call method attr index len");
    }

    ja_leave(J);
}

/* ---------------- 语句 ---------------- */

static void ja_block(Ja *J, ImpV arr)
{
    size_t i, len;
    if (!ja_is_list(arr)) {
        jfail(J, "E2203", "AstError", "语句块必须是数组",
              "then / else / body 这类字段必须是节点数组",
              "写成 \"then\":[{\"k\":\"return\",...}]");
        return;
    }
    len = imp_list_obj_len(arr);
    for (i = 0; i < len && !J->failed; i++) ja_stmt(J, imp_list_obj_get(arr, i));
}

static void ja_stmt_if(Ja *J, ImpV node)
{
    ImpV c, thenb, elseb;
    uint32_t jelse, jend = 0;
    int has_end = 0;

    if (ja_obj_field(J, node, "c", &c, 1) <= 0) return;
    ja_expr(J, c);
    jelse = je_jump(J, OP_JUMP_IF_FALSE);

    if (ja_get(node, "then", &thenb)) ja_block(J, thenb);

    if (ja_get(node, "else", &elseb)) {
        jend = je_jump(J, OP_JUMP);
        has_end = 1;
        imp_patch_jump(ja_ch(J), jelse);
        ja_block(J, elseb);
    } else {
        imp_patch_jump(ja_ch(J), jelse);
    }
    if (has_end) imp_patch_jump(ja_ch(J), jend);
}

static void ja_stmt_while(Ja *J, ImpV node)
{
    ImpV c, body;
    uint32_t start, jexit, jback;

    if (ja_obj_field(J, node, "c", &c, 1) <= 0) return;
    start = ja_ch(J)->len;
    ja_loop_push(J, start);
    ja_expr(J, c);
    jexit = je_jump(J, OP_JUMP_IF_FALSE);
    if (ja_get(node, "body", &body)) ja_block(J, body);
    jback = je_jump(J, OP_JUMP);
    imp_patch_jump_to(ja_ch(J), jback, start);
    imp_patch_jump(ja_ch(J), jexit);
    ja_loop_pop(J, ja_ch(J)->len);
}

static void ja_stmt_for(Ja *J, ImpV node)
{
    char nm[JA_NAME_MAX];
    ImpV seq, body;
    uint16_t seq_slot, idx_slot, var_slot;
    uint32_t start, jexit, jback, jto_cond;

    if (ja_name_field(J, node, "name", nm, sizeof(nm), 1) != 1) return;
    if (ja_obj_field(J, node, "seq", &seq, 1) <= 0) return;

    seq_slot = (uint16_t)J->maxlocals++;
    idx_slot = (uint16_t)J->maxlocals++;

    ja_expr(J, seq);
    je_u16(J, OP_STORE_LOCAL, seq_slot);
    je(J, OP_INT);
    imp_emit_i32(ja_ch(J), 0, (uint32_t)J->line);
    je_u16(J, OP_STORE_LOCAL, idx_slot);

    jto_cond = je_jump(J, OP_JUMP);
    start = ja_ch(J)->len;
    ja_loop_push(J, start);

    var_slot = (uint16_t)ja_local_declare(J, nm);
    je_u16(J, OP_LOAD_LOCAL, seq_slot);
    je_u16(J, OP_LOAD_LOCAL, idx_slot);
    je(J, OP_SUBSCR);
    je_u16(J, OP_STORE_LOCAL, var_slot);

    if (ja_get(node, "body", &body)) ja_block(J, body);

    if (J->loop_depth > 0) J->loops[J->loop_depth - 1].cont = ja_ch(J)->len;
    je_u16(J, OP_LOAD_LOCAL, idx_slot);
    je(J, OP_INT);
    imp_emit_i32(ja_ch(J), 1, (uint32_t)J->line);
    je(J, OP_ADD);
    je_u16(J, OP_STORE_LOCAL, idx_slot);

    imp_patch_jump_to(ja_ch(J), jto_cond, ja_ch(J)->len);
    je_u16(J, OP_LOAD_LOCAL, idx_slot);
    je_u16(J, OP_LOAD_LOCAL, seq_slot);
    je(J, OP_LEN);
    je(J, OP_LT);
    jexit = je_jump(J, OP_JUMP_IF_FALSE);
    jback = je_jump(J, OP_JUMP);
    imp_patch_jump_to(ja_ch(J), jback, start);
    imp_patch_jump(ja_ch(J), jexit);
    ja_loop_pop(J, ja_ch(J)->len);
}

/* def：只支持无捕获的普通函数（不接父链）。需要闭包就说明这段逻辑该由宿主写 */
static void ja_stmt_def(Ja *J, ImpV node)
{
    char nm[JA_NAME_MAX];
    ImpV params, body;
    ImpFunc *child;
    ImpV childv;
    ImpFunc *saved_fn;
    JaLocal *saved_locals;
    int saved_n, saved_c, saved_max, saved_top, saved_depth;
    int i;

    if (ja_name_field(J, node, "name", nm, sizeof(nm), 1) != 1) return;

    child = imp_func_new(nm, 0);
    if (!child) {
        jfail(J, "E2206", "AstError", "内存不足", "建函数对象失败", "减小脚本规模");
        return;
    }
    childv = imp_func_value(child);
    imp_gc_push_temp(childv);

    saved_fn = J->fn; saved_locals = J->locals;
    saved_n = J->nlocals; saved_c = J->clocals; saved_max = J->maxlocals;
    saved_top = J->is_top; saved_depth = J->depth;

    J->fn = child;
    J->locals = NULL; J->nlocals = J->clocals = J->maxlocals = 0;
    J->is_top = 0;
    J->depth = 0;

    if (ja_get(node, "params", &params)) {
        if (!ja_is_list(params)) {
            jfail(J, "E2203", "AstError", "params 必须是名字数组", "形参列表写成了非数组", "\"params\":[\"a\",\"b\"]");
        } else {
            size_t len = imp_list_obj_len(params);
            if (len > 16) {
                jfail(J, "E2206", "AstError", "形参过多", "最多 16 个形参", "改成传字典");
            } else {
                for (i = 0; i < (int)len && !J->failed; i++) {
                    ImpV pv = imp_list_obj_get(params, (size_t)i);
                    if (!ja_is_str(pv) || !ja_ident_ok(imp_str_data(pv), imp_str_bytes(pv))) {
                        jfail(J, "E2204", "AstError", "形参名不合法", "形参必须是合法标识符字符串", "\"params\":[\"x\"]");
                        break;
                    }
                    ja_local_declare(J, imp_str_data(pv));
                    child->arity = (uint16_t)(child->arity + 1);
                }
            }
        }
    }
    if (!J->failed && ja_get(node, "body", &body)) ja_block(J, body);
    if (!J->failed) {
        je(J, OP_NIL);
        je(J, OP_RET);
    }
    child->nlocals = (uint16_t)(J->maxlocals > 0 ? J->maxlocals : 1);
    child->nupvals = 0;

    free(J->locals);
    J->fn = saved_fn; J->locals = saved_locals;
    J->nlocals = saved_n; J->clocals = saved_c; J->maxlocals = saved_max;
    J->is_top = saved_top; J->depth = saved_depth;

    imp_gc_pop_temps(1);
    if (J->failed) return;

    je_u32(J, OP_BUILD_FUNC, ja_const(J, childv));
    ja_store_name(J, nm);
}

static void ja_stmt(Ja *J, ImpV node)
{
    const char *k;
    ImpV v;

    if (!ja_enter(J)) return;

    if (!ja_is_dict(node)) {
        jfail(J, "E2203", "AstError", "语句必须是对象", "语句数组里出现了非对象元素", "每条语句都写成 {\"k\":...}");
        ja_leave(J);
        return;
    }
    /* 可选行号：只影响运行期报错里的行号显示，不影响语义 */
    if (ja_get(node, "line", &v) && imp_v_is_number(v)) {
        int32_t l = imp_v_as_int(v);
        if (l > 0) J->line = (int)l;
    }
    if (!ja_check_fields(J, node, JA_STMT_FIELDS,
                         "语句节点可用字段：k line name v obj idx c then else body params seq")) { ja_leave(J); return; }

    k = ja_kind(node);
    if (!k) {
        jfail(J, "E2202", "AstError", "语句缺少 k（类型）字段", "每条语句都必须有字符串字段 k", "例如 {\"k\":\"var\",\"name\":\"x\",\"v\":{\"k\":\"int\",\"v\":1}}");
        ja_leave(J);
        return;
    }

    if (strcmp(k, "var") == 0) {
        char nm[JA_NAME_MAX];
        if (ja_name_field(J, node, "name", nm, sizeof(nm), 1) != 1) { ja_leave(J); return; }
        if (ja_get(node, "v", &v)) {
            if (!ja_is_dict(v)) { jfail(J, "E2203", "AstError", "var 的 v 必须是节点", "值不是 {k:...} 对象", "{\"k\":\"int\",\"v\":1}"); }
            else ja_expr(J, v);
        } else {
            je(J, OP_NIL);
        }
        ja_store_name(J, nm);
    } else if (strcmp(k, "assign") == 0) {
        char nm[JA_NAME_MAX];
        if (ja_name_field(J, node, "name", nm, sizeof(nm), 1) != 1) { ja_leave(J); return; }
        if (ja_obj_field(J, node, "v", &v, 1) <= 0) { ja_leave(J); return; }
        ja_expr(J, v);
        ja_store_name(J, nm);
    } else if (strcmp(k, "setidx") == 0) {
        ImpV obj, idx, val;
        if (ja_obj_field(J, node, "obj", &obj, 1) <= 0) { ja_leave(J); return; }
        if (ja_obj_field(J, node, "idx", &idx, 1) <= 0) { ja_leave(J); return; }
        if (ja_obj_field(J, node, "v", &val, 1) <= 0) { ja_leave(J); return; }
        ja_expr(J, obj);
        ja_expr(J, idx);
        ja_expr(J, val);
        je(J, OP_STORE_SUBSCR);
    } else if (strcmp(k, "if") == 0) {
        ja_stmt_if(J, node);
    } else if (strcmp(k, "while") == 0) {
        ja_stmt_while(J, node);
    } else if (strcmp(k, "for") == 0) {
        ja_stmt_for(J, node);
    } else if (strcmp(k, "return") == 0) {
        if (ja_get(node, "v", &v)) {
            if (!ja_is_dict(v)) { jfail(J, "E2203", "AstError", "return 的 v 必须是节点", "值不是 {k:...} 对象", "{\"k\":\"name\",\"v\":\"x\"}"); }
            else ja_expr(J, v);
        } else {
            je(J, OP_NIL);
        }
        je(J, OP_RET);
    } else if (strcmp(k, "break") == 0) {
        if (J->loop_depth <= 0) jfail(J, "E2203", "AstError", "break 不在循环里", "循环外不能 break", "把它放进 while/for 的 body");
        else ja_loop_add(J, 1, je_jump(J, OP_JUMP));
    } else if (strcmp(k, "continue") == 0) {
        if (J->loop_depth <= 0) jfail(J, "E2203", "AstError", "continue 不在循环里", "循环外不能 continue", "把它放进 while/for 的 body");
        else ja_loop_add(J, 0, je_jump(J, OP_JUMP));
    } else if (strcmp(k, "def") == 0) {
        ja_stmt_def(J, node);
    } else if (strcmp(k, "expr") == 0) {
        if (ja_obj_field(J, node, "v", &v, 1) <= 0) { ja_leave(J); return; }
        ja_expr(J, v);
        je(J, OP_POP);          /* 表达式语句的值不留栈：栈必须平衡，否则长脚本会撑爆栈 */
    } else if (strcmp(k, "pass") == 0) {
        /* 空语句：什么都不发 */
    } else {
        jfail(J, "E2202", "AstError", "不认识的语句类型",
              "k 不在封闭集合里。这个入口不支持 class / import / try / with / lambda / 闭包",
              "可用语句：var assign setidx if while for return break continue def expr pass");
    }

    ja_leave(J);
}

/* ---------------- 入口 ---------------- */

/* 字段白名单：模型写错字段名（拼错、多写）必须当场报错，不能静默忽略。
 * 以前"不认识的字段悄悄忽略"是这类入口最常见的静默算错来源。 */
static int ja_check_fields(Ja *J, ImpV node, const char *const *allowed, const char *what)
{
    ImpDict *d = ja_dict_raw(node);
    size_t cur = 0;
    const char *key; size_t klen; int64_t raw;
    while (imp_dict_iter(d, &cur, &key, &klen, &raw)) {
        int i, ok = 0;
        for (i = 0; allowed[i]; i++) {
            if (strlen(allowed[i]) == klen && memcmp(allowed[i], key, klen) == 0) { ok = 1; break; }
        }
        if (!ok) {
            char buf[160];
            snprintf(buf, sizeof(buf), "不认识的字段 \"%.*s\"", (int)(klen > 40 ? 40 : klen), key);
            jfail(J, "E2208", "AstError", buf,
                  "节点字段是封闭集合，拼错的字段不会被忽略——忽略就会变成静默算错",
                  what);
            return 0;
        }
    }
    return 1;
}

ImpFunc *imp_jsonast_compile(const char *json, size_t len, char *err, size_t errcap)
{
    Ja J;
    ImpV root, body;
    ImpFunc *top;
    ImpV topv;

    memset(&J, 0, sizeof(J));
    J.line = 1;
    J.budget = JA_MAX_NODES;

    root = imp_cjson_parse(json, len);
    if (!ja_is_dict(root)) {
        snprintf(J.err, sizeof(J.err),
                 "第1行: AstError: JSON 解析失败或根不是对象 [E2207]\n"
                 "  为什么： 输入必须是 JSON 对象，形如 {\"impor_ast\":1,\"body\":[...]}\n"
                 "  修复： 检查 JSON 语法；根节点写成对象而不是数组\n"
                 "  文档： docs/errors.md#E2207");
        J.failed = 1;
        goto done;
    }
    imp_gc_push_temp(root);

    {
        ImpV ver;
        if (!ja_get(root, "impor_ast", &ver) || !imp_v_is_number(ver) || imp_v_as_int(ver) != 1) {
            snprintf(J.err, sizeof(J.err),
                     "第1行: AstError: 缺少或错误的 impor_ast 版本 [E2201]\n"
                     "  为什么： 根对象必须声明 impor_ast:1，版本不对时字段语义可能变\n"
                     "  修复： 根对象加 \"impor_ast\":1\n"
                     "  文档： docs/errors.md#E2201");
            J.failed = 1;
            imp_gc_pop_temps(1);
            goto done;
        }
    }
    if (!ja_check_fields(&J, root, JA_ROOT_FIELDS,
                         "根对象只允许 impor_ast / body / meta 三个字段")) {
        imp_gc_pop_temps(1);
        goto done;
    }
    if (!ja_get(root, "body", &body) || !ja_is_list(body)) {
        snprintf(J.err, sizeof(J.err),
                 "第1行: AstError: body 必须是语句数组 [E2201]\n"
                 "  为什么： 根对象的 body 是整段程序的语句列表\n"
                 "  修复： 写成 \"body\":[{\"k\":\"pass\"}]\n"
                 "  文档： docs/errors.md#E2201");
        J.failed = 1;
        imp_gc_pop_temps(1);
        goto done;
    }

    top = imp_func_new("<ast>", 0);
    if (!top) {
        J.failed = 1;
        snprintf(J.err, sizeof(J.err), "第1行: AstError: 内存不足 [E2206]\n  为什么： 建顶层函数失败\n  修复： 减小脚本规模\n  文档： docs/errors.md#E2206");
        imp_gc_pop_temps(1);
        goto done;
    }
    J.fn = top;
    J.is_top = 1;
    J.maxlocals = 1;                    /* 槽位 0 = 脚本结果 */

    ja_block(&J, body);
    if (!J.failed) {
        je(&J, OP_NIL);
        je(&J, OP_RET);
    }
    top->nlocals = (uint16_t)(J.maxlocals > 0 ? J.maxlocals : 1);
    top->nupvals = 0;

    free(J.locals);
    J.locals = NULL;
    imp_gc_pop_temps(1);

    if (J.failed) {
        if (err && errcap) snprintf(err, errcap, "%s", J.err);
        return NULL;
    }
    if (err && errcap) err[0] = 0;
    (void)topv;
    return top;

done:
    if (err && errcap) snprintf(err, errcap, "%s", J.err);
    return NULL;
}
