/* imp_catalog.c —— 错误码目录（声明见 imp_catalog.h）
 *
 * 一条错误要同时回答四件事，缺一件模型就只能猜：
 *   是什么（exc + what） / 为什么（why） / 怎么改（fix） / 去哪查（doc#code）
 *
 * 注意 why 和 fix 的写法规矩：
 *   why 说**机制**——为什么这条规则存在，违反它会坏在哪；
 *   fix 说**动作**——照着能直接改出来的那种，不是「请检查语法」。
 * 一个只说「请检查」的修复建议，对人和对模型都等于没说。
 */
#include <string.h>

#include "imp_catalog.h"

#define C(code, match, exc, why, fix, layer) { code, match, exc, why, fix, layer }

static const ImpCatEntry k_cat[] = {
    /* ================= 编译期：表达式 ================= */
    C("E2003", "表达式不完整", "SyntaxError",
      "赋值号、运算符、逗号的右边必须有值；这里直接遇到行尾，编译器没法为它生成任何指令。",
      "在右边补一个值，例如 `var x = 0`；如果这一行本来就不该有等号，把等号删掉。", "core"),

    /* ================= 编译期：括号/引号/块未闭合 ================= */
    C("E2004", "缺少 ')'", "SyntaxError",
      "左括号没有对应的右括号。注意：括号没闭合时，词法器会把后面的换行都当成括号内的续行，"
      "所以真正的漏括号位置通常在这条报错行**之前**，越往后的行越像是「全错」。",
      "从这条报错往上找到最近一个没配对的 `(`，补上 `)`；一对一对地数，不要从报错行往后找。", "core"),
    C("E2004", "缺少 ']'", "SyntaxError",
      "下标或列表的方括号没有闭合。",
      "在报错位置补 `]`；如果跨行写下标，注意换行在括号内不算语句结束。", "core"),
    C("E2004", "缺少 '}'", "SyntaxError",
      "花括号没有闭合，块的范围因此没有结束位置。",
      "补上 `}`；块内还有嵌套块时，从最内层开始逐个闭合。", "core"),
    C("E2004", "def 后面缺少 '('", "SyntaxError",
      "函数名后面必须紧跟参数表，空参数也要写成 `()`。",
      "写成 `def f() {` 或 `def f(a, b) {`。", "core"),
    C("E2004", "catch 缺少 ')'", "SyntaxError",
      "`catch` 后面要跟异常变量，并包在圆括号里。",
      "写成 `catch (e) { ... }`。", "core"),

    /* ================= 编译期：期望其他记号 ================= */
    C("E2002", "var 后面要跟变量名", "SyntaxError",
      "`var` 是声明，必须给出被声明的名字；`var = 1` 没有名字可绑。",
      "写成 `var x = 1`；如果只是想给已有变量赋值，用 `set x = 1`。", "core"),
    C("E2002", "class 后面要跟类名", "SyntaxError",
      "`class` 后面必须先有类名，再写父类或类体。",
      "写成 `class Foo { ... }` 或 `class Foo(Base) { ... }`。", "core"),
    C("E2002", "def 后面要跟函数名", "SyntaxError",
      "`def` 后面必须先有函数名。",
      "写成 `def name(args) { ... }`。", "core"),
    C("E2002", "interface 后面要跟名字", "SyntaxError",
      "`interface` 后面必须先有接口名。",
      "写成 `interface Shape { def area() }`。", "core"),
    C("E2002", "exception 后面要跟名字", "SyntaxError",
      "`exception` 后面必须先有异常类型名。",
      "写成 `exception MyError { ... }`。", "core"),
    C("E2002", "abstract 后面要跟 class", "SyntaxError",
      "`abstract` 是修饰词，必须紧跟 `class`；它不能单独修饰方法。",
      "写成 `abstract class Base { ... }`。", "core"),
    C("E2002", "enum 后面要跟名字", "SyntaxError",
      "`enum` 后面必须先有枚举名。",
      "写成 `enum Color { RED }`。", "core"),
    C("E2002", "new 后面要跟类名", "SyntaxError",
      "`new` 后面必须是要实例化的类名。",
      "写成 `new Foo()`；构造参数放在括号里。", "core"),
    C("E2002", "as 后面要跟名字", "SyntaxError",
      "`as` 后面必须是要绑定的名字（`with ... as name` 或 `import ... as name`）。",
      "在 `as` 后面写一个合法标识符。", "core"),
    C("E2002", "import 后面要跟名字", "SyntaxError",
      "`import` 后面必须是被导入的模块名或名字。",
      "写成 `import math` 或 `from a import b`。", "core"),
    C("E2002", "import 后面要跟模块名", "SyntaxError",
      "`import` 后面要跟模块名，不是表达式。",
      "写成 `import 模块名`；模块名不加引号。", "core"),
    C("E2002", "from 后面要跟模块名", "SyntaxError",
      "`from` 后面必须是模块名。",
      "写成 `from math import sqrt`。", "core"),
    C("E2002", "from ... import 缺少 import", "SyntaxError",
      "`from X` 之后必须用 `import` 指定要导入的名字，缺了它整条语句不成立。",
      "补成 `from X import name`。", "core"),
    C("E2002", "for 后面要跟变量名", "SyntaxError",
      "`for` 后面必须先给循环变量。",
      "写成 `for i in seq { ... }`。", "core"),
    C("E2002", "for 语句缺少 in", "SyntaxError",
      "`for` 的迭代协议固定是「for 变量 in 序列」。",
      "补上 `in`：`for i in seq { ... }`。", "core"),
    C("E2002", "with 后面要跟 as 名字", "SyntaxError",
      "Impor 的 `with` 必须把资源绑到一个名字上，否则无法确保收尾。",
      "写成 `with f as h { ... }`。", "core"),
    C("E2002", "super 后面要跟 .方法名()", "SyntaxError",
      "`super` 只能用来调用父类方法，形式固定。",
      "写成 `super.method()`。", "core"),
    C("E2002", "super. 后面要跟方法名", "SyntaxError",
      "`super.` 后面必须跟父类里的方法名。",
      "写成 `super.method()`。", "core"),
    C("E2002", "super.方法 后面要跟 '('", "SyntaxError",
      "父类方法调用必须带括号，哪怕没有参数。",
      "写成 `super.method()`。", "core"),
    C("E2002", "'.' 后面要跟类名", "SyntaxError",
      "点号右边必须是成员名；这里期待的是一个类/类型名。",
      "检查点号右边拼写，或把点号前面的表达式补成对象。", "core"),
    C("E2002", "'.' 后面要跟属性名", "SyntaxError",
      "点号右边必须是一个属性名。",
      "在点号后面写属性名，例如 `obj.name`。", "core"),
    C("E2002", "点号后面要跟模块名", "SyntaxError",
      "`模块.成员` 这种写法里，点号右边必须是模块里的名字。",
      "检查模块名拼写，或改 `from 模块 import 成员`。", "core"),
    C("E2002", "这里不能出现这个关键字", "SyntaxError",
      "这个关键字在这一位置没有语法意义，解析器无法把它接进当前语句。",
      "把它挪到合法位置，或换用普通标识符；关键字表见 docs/errors.md。", "core"),
    C("E2002", "语句块要用 { } 或者换行 + 缩进", "SyntaxError",
      "Impor 的块只有两种合法引导方式：花括号，或换行加一级缩进。这里两种都没有。",
      "在条件/函数声明后面补 `{`，或换行后缩进 4 空格写块体。", "core"),
    C("E2002", "字典字面量缺少 ':'", "SyntaxError",
      "字典的每一对都是 `键: 值`，这里只有键没有冒号。",
      "在键后面补 `:`，例如 `{\"a\": 1}`。", "core"),
    C("E2002", "match 体里只能写 case / default", "SyntaxError",
      "`match` 分支只接受 `case` 和 `default`，其它语句无处安放。",
      "把这条语句移到某个 `case` 块里，或删掉。", "core"),
    C("E2002", "match 体要用 { } 或者换行 + 缩进", "SyntaxError",
      "`match` 后面必须给出分支块。",
      "在 `match` 表达式后面补 `{`，或换行缩进写 `case`。", "core"),
    C("E2002", "enum 成员表要用 { } 或者换行 + 缩进", "SyntaxError",
      "枚举声明后面必须给出成员块。",
      "补 `{ RED GREEN }`，或换行缩进写成员。", "core"),
    C("E2002", "缺少 '='", "SyntaxError",
      "声明语句的「名字」和「值」之间必须有等号。",
      "补 `=`：`var x = 1`。", "core"),

    /* ================= 编译期：控制流位置 ================= */
    C("E2009", "break 不在循环里", "SyntaxError",
      "`break` 的跳转目标是它所在的那层循环的出口；没有循环，就没有可跳的出口。",
      "把它放进 `while`/`for` 体内；如果想从函数里提前退出，用 `return`。", "core"),
    C("E2009", "continue 不在循环里", "SyntaxError",
      "`continue` 要跳到循环的下一轮起点；没有循环就没有起点可跳。",
      "把它放进 `while`/`for` 体内。", "core"),
    C("E2010", "循环嵌套过深", "SyntaxError",
      "嵌套层数超过编译器为跳转回填预留的表长度。",
      "把最内层循环抽成函数，或合并两层循环。", "core"),
    C("E2005", "", "IndentError",
      "同一代码块里的缩进必须一致；空格与 Tab 混用时，缩进量按字符算会让块的边界落在意想不到的位置。",
      "同一个代码块统一用 4 个空格，不要混用 Tab。", "core"),
    C("E2006", "", "SyntaxError",
      "赋值号左边必须是「可以写进去」的东西：变量、下标或属性。字面量和表达式没有存储位置。",
      "把左边改成 `x`、`a[i]` 或 `obj.field` 之一。", "core"),
    C("E2008", "", "SyntaxError",
      "继承只认括号写法。`class B : A` 里的冒号在 class 后只是块引导符，`A` 会被当成类体里的一个表达式，父类静默丢失——不报错但继承没了。",
      "写成 `class B(A) { ... }`。", "core"),

    /* ================= 编译期：默认参数 ================= */
    C("E2007", "带默认值的形参必须放在最后", "SyntaxError",
      "有默认值的形参如果排在没有默认值的形参之前，后面那些必填参数就没法按位置传了。",
      "把带默认值的形参挪到参数表末尾。", "core"),
    C("E2007", "默认值只支持字面量（数字、字符串、true/false/nil）", "SyntaxError",
      "默认值在函数定义时求值一次，只能是字面量；写成表达式会让人以为它每次调用都重算。",
      "把字面量写进参数表，复杂默认值改在函数体开头赋值。", "core"),
    C("E2007", "默认值只支持字面量（数字、字符串、true/false/nil），不能写表达式", "SyntaxError",
      "默认值在定义时求值一次，写表达式会被误读成「每次调用重新算」。",
      "参数表里只留字面量，表达式移到函数体第一行。", "core"),
    C("E2007", "默认值最多 8 个", "SyntaxError",
      "为默认值预留的槽位是定长的，超过就无法记录。",
      "参数超过 8 个带默认值时，改成传一个配置字典。", "core"),

    /* ================= 编译期：名字 ================= */
    C("E2101", "参数名不合法", "SyntaxError",
      "形参名必须是合法标识符，且不能是关键字——否则函数体里没法引用它。",
      "改成 `[A-Za-z_][A-Za-z0-9_]*` 形式，并避开关键字表。", "core"),
    C("E2101", "enum 成员名不合法", "SyntaxError",
      "枚举成员名必须在枚举作用域里唯一且是合法标识符。",
      "改名，或检查是否与已有成员重名。", "core"),
    C("E2102", "名字太长", "SyntaxError",
      "标识符长度超过编译器允许的上限。",
      "缩短名字；长描述放进注释或文档。", "core"),
    C("E2102", "模块名太长", "SyntaxError",
      "模块名长度超过允许上限。",
      "缩短模块文件名，同步改 `import`。", "core"),
    C("E2011", "enum 成员的值只支持整数字面量", "SyntaxError",
      "枚举的底层表示是整数，赋别的类型的值无法序列化。",
      "只给整数；需要附加信息就另建一张表。", "core"),

    /* ================= 编译期：内存 ================= */
    C("E1013", "内存不足", "MemoryError",
      "编译器在展开源码结构时申请内存失败。",
      "关掉其它占内存的程序后重试；单文件过大时拆成多个模块。", "core"),

    /* ================= 兜底 ================= */
    C("E2099", "未分类", "SyntaxError",
      "这条报错还没有归类。它不是「没问题」——是码表里缺了这类错误的条目。",
      "把文案和最小复现报上来，补一条码表条目，以后同类错误就能自动带着解释出现。", "core"),
    C("E2002", "后面要跟", "SyntaxError",
      "这个关键字/运算符后面必须跟一个具体的东西（名字、模块、类名等），这里没读到。",
      "按提示在它后面补上缺的那一项。", "core"),
    C("E2002", "缺少 '", "SyntaxError",
      "括号或引号没有闭合，导致这一行之后的记号被当成同一个结构的一部分。",
      "从这条报错往上找最近一个没配对的开放符，补上对应的闭合符。", "core"),

    /* ================= 运行期（原生核心已实现，供 explain 查询） ================= */
    C("E1001", "", "ZeroDivisionError", "除数为 0。", "先判断除数非零再除。", "core"),
    C("E1002", "", "TypeError", "两个值的类型不能这样做运算。", "先转换类型（`int()`/`str()`）再运算。", "core"),
    C("E1003", "", "IndexError", "下标超出容器长度。", "用 `len()` 检查范围，或改用 `getattr` 风格的带默认取值。", "core"),
    C("E1004", "", "KeyError", "字典里没有这个键。", "先用 `in` 判断，或改用带默认值的取值。", "core"),
    C("E1005", "", "ValueError", "值的取值范围不合法。", "按函数要求的范围修正入参。", "core"),
    C("E1006", "", "AttributeError", "对象上没有这个属性或方法。", "检查属性名拼写；用 `type()` 确认对象类型。", "core"),
    C("E1007", "", "AssertionError", "断言不成立。", "修正不变量，或确认断言条件写对了。", "core"),
    C("E1008", "", "NameError", "用到了一个没有声明过的名字。", "先用 `var` 声明，或检查拼写。", "core"),
    C("E1009", "", "ConstError", "试图给 `const` 声明的名字赋值。", "改用 `var` 声明，或不要修改常量。", "core"),
    C("E1010", "", "ImportError", "导入的模块或名字不存在。", "检查模块路径与名字拼写。", "core"),
    C("E1011", "", "RecursionError", "递归层数超过上限。", "补上终止条件，或改成迭代。", "core"),
    C("E1012", "", "OverflowError", "整数超出 64 位有符号范围。", "改用大整数路径，或重新设计数值范围。", "core"),
    C("E1014", "", "ContractError", "`implements` 声明的接口方法没有全部实现。", "补齐缺失的方法，或去掉这个 `implements`。", "core"),
    C("E1015", "", "ModuleNotFound", "模块文件不存在。", "确认文件名与搜索路径。", "core"),
    C("E1016", "", "NotSupportedError",
      "VM 后端的闭包捕获是按值拷贝，写 `nonlocal` 变量只会改闭包自己的副本，回不到外层函数——与其静默算错，不如当场拒绝。",
      "把要共享的状态放进字典或对象，用属性写回；或改用 `global`。", "core"),
    C("E1020", "", "StepLimit", "执行步数超过预算。", "加终止条件；确需长任务用 `--max-steps` 放宽。", "core"),
    C("E1021", "", "TimeLimit", "执行时间超过预算。", "缩短等待或拆分任务；用 `--max-ms` 放宽。", "core"),
    C("E1022", "", "MemoryLimit", "运行期内存超过预算。", "流式处理、及时释放；用 `--max-mem` 放宽。", "core"),
    C("E1023", "", "OutputLimit", "输出总量超过预算。", "改条件打印或写文件；用 `--max-out` 放宽。", "core"),
    C("E1024", "", "AllocLimit", "单次分配超过预算。", "分批分配；用 `--max-alloc` 放宽。", "core"),
    C("E1099", "", "RuntimeError", "未分类的运行期错误。", "看错误文案定位；必要时提 issue 带最小复现。", "core"),

    /* ================= 受约束 AST 入口 ================= */
    C("E2201", "", "AstError", "根结构不对：根必须是对象且带 `impor_ast`、`body`。", "写成 `{\"impor_ast\":1,\"body\":[...]}`。", "ast"),
    C("E2202", "", "AstError", "不认识的节点类型或运算符。", "对照节点表改。", "ast"),
    C("E2203", "", "AstError", "字段缺失或类型不对。", "按字段表补齐。", "ast"),
    C("E2204", "", "AstError", "名字不合法。", "用 `[A-Za-z_][A-Za-z0-9_]*`。", "ast"),
    C("E2205", "", "AstError", "已规划但本期不支持。", "这段逻辑交给宿主写。", "ast"),
    C("E2206", "", "AstError", "规模超限。", "拆成多个中间变量或多次提交。", "ast"),
    C("E2207", "", "AstError", "JSON 文本解析失败。", "用标准 JSON 序列化器生成。", "ast"),
    C("E2208", "", "AstError", "节点里有不认识的字段。", "字段是封闭集合，拼错不会被忽略。", "ast"),

    /* ================= 参考实现（原生侧不会报，标出来免得被当缺实现） ================= */
    C("E2001", "", "SyntaxError", "用了本语言未实现的关键字（如 `async`/`await`/`defer`）。", "删除该写法。", "python"),
    C("E2103", "", "SyntaxError", "构造函数名字写错，类里没有 `__init__`。", "写成 `def __init__(self, ...)`。", "python"),

    /* ================= 编辑器侧提示（LSP 报，命令行编译器不报） =================
       这两个不是编译错误：代码能跑，只是有东西没被用到。以前它们只有一句中文，
       没有码，于是同一份文件在编辑器里和在命令行里说的不是同一套话——
       AI 在 IDE 里看到「变量 x 声明后未被使用」，在命令行里看不到任何东西。
       给它们固定码，`imp --explain E3101` 也能查到，两处就对齐了。
       match 留空：没有对应的 fail() 文案，不参与消息匹配。 */
    C("E3101", "", "LintWarning",
      "声明了变量却一次都没读。它通常意味着改名改了一半，或者早先的逻辑被删了而声明忘了删。",
      "读它，或者删掉这条声明；确实只是占位就把名字改成以 `_` 开头。", "lsp"),

    { NULL, NULL, NULL, NULL, NULL, NULL }
};

const ImpCatEntry *imp_catalog_all(void) { return k_cat; }

const ImpCatEntry *imp_catalog_by_code(const char *code)
{
    int i;
    if (!code) return NULL;
    for (i = 0; k_cat[i].code; i++)
        if (strcmp(k_cat[i].code, code) == 0) return &k_cat[i];
    return NULL;
}

int imp_catalog_lookup(const char *msg, ImpDiag *d)
{
    int i;
    if (!msg || !d) return 0;

    /* 第一遍：逐字相同。文案是 C 里的字面量，精确匹配最可靠 */
    for (i = 0; k_cat[i].code; i++) {
        if (k_cat[i].match[0] && strcmp(k_cat[i].match, msg) == 0) goto hit;
    }
    /* 第二遍：包含。收口那些带变量拼出来的消息（例如「名字太长：xxx」） */
    for (i = 0; k_cat[i].code; i++) {
        if (k_cat[i].match[0] && strlen(k_cat[i].match) >= 4 && strstr(msg, k_cat[i].match))
            goto hit;
    }
    return 0;

hit:
    snprintf(d->code, sizeof(d->code), "%s", k_cat[i].code);
    snprintf(d->exc, sizeof(d->exc), "%s", k_cat[i].exc);
    snprintf(d->why, sizeof(d->why), "%s", k_cat[i].why);
    snprintf(d->fix, sizeof(d->fix), "%s", k_cat[i].fix);
    snprintf(d->doc, sizeof(d->doc), "docs/errors.md#%s", k_cat[i].code);
    return 1;
}

static void cat_json_str(FILE *fp, const char *s)
{
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    fputc('"', fp);
    for (; *p; p++) {
        switch (*p) {
        case '"':  fputs("\\\"", fp); break;
        case '\\': fputs("\\\\", fp); break;
        case '\n': fputs("\\n", fp); break;
        case '\r': fputs("\\r", fp); break;
        case '\t': fputs("\\t", fp); break;
        default:
            if (*p < 0x20) fprintf(fp, "\\u%04x", (unsigned)*p);
            else fputc((int)*p, fp);
        }
    }
    fputc('"', fp);
}

void imp_catalog_json(FILE *fp)
{
    int i, first = 1;
    if (!fp) return;
    fprintf(fp, "{\"schema\":\"impor.error-catalog/1\",\"entries\":[");
    for (i = 0; k_cat[i].code; i++) {
        if (!first) fputc(',', fp);
        first = 0;
        fputs("{\"code\":", fp);      cat_json_str(fp, k_cat[i].code);
        fputs(",\"match\":", fp);     cat_json_str(fp, k_cat[i].match);
        fputs(",\"exc\":", fp);       cat_json_str(fp, k_cat[i].exc);
        fputs(",\"why\":", fp);       cat_json_str(fp, k_cat[i].why);
        fputs(",\"fix\":", fp);       cat_json_str(fp, k_cat[i].fix);
        fputs(",\"layer\":", fp);     cat_json_str(fp, k_cat[i].layer);
        fputc('}', fp);
    }
    fputs("]}\n", fp);
}
