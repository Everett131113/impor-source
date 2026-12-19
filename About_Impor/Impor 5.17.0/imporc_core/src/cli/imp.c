/* imp.c —— Impor 核心的命令行入口
 *
 * 用法：imp <脚本文件>           读文件 → 编译 → 跑
 *       imp -c <脚本文件>        只编译，不执行（语法一致性批量检查用）
 *       imp -s <脚本文件>        只编译并打印字节码长度（编译耗时基准用）
 *       imp --ast <ast.json>     受约束的 JSON AST → 直接执行（不经过源码文本）
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "imp_alloc.h"
#include "imp_catalog.h"
#include "imp_code.h"
#include "imp_diag.h"
#include "imp_gc.h"
#include "imp_int.h"
#include "imp_jsonast.h"
#include "imp_obj.h"
#include "imp_parse.h"
#include "imp_set.h"
#include "imp_vm.h"

/* imp_ctime.c：高精度计时。不引 imp_time.h —— 它带 windows.h，会和本文件自带的
 * SetUnhandledExceptionFilter 声明打架 */
long long imp_now_us(void);

/* ---------------- 命令行参数编码（2026-12-19） ----------------
 * Windows 上 argv 是**系统 ANSI 代码页**编的（中文机器上是 GBK），
 * 而本源码、诊断、码表全是 UTF-8。于是 `imp --explain "缺少 ')'"` 收到的是
 * 一串 GBK 字节，拿它去和 UTF-8 的文案比，永远比不中；中文文件名同理。
 * 这里把明显不是 UTF-8 的参数按 ACP 转成 UTF-8 再用。
 * 已经是 UTF-8 的一律原样返回（cmd 里 chcp 65001 的场景不能二次转）。 */
static int is_utf8(const char *s)
{
    const unsigned char *p = (const unsigned char *)s;
    while (*p) {
        if (*p < 0x80) { p++; continue; }
        if (*p >= 0xC2 && *p <= 0xDF) { if ((p[1] & 0xC0) != 0x80) return 0; p += 2; }
        else if (*p >= 0xE0 && *p <= 0xEF) { if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) return 0; p += 3; }
        else if (*p >= 0xF0 && *p <= 0xF4) { if ((p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80 || (p[3] & 0xC0) != 0x80) return 0; p += 4; }
        else return 0;
    }
    return 1;
}

#ifdef _WIN32
typedef int (__stdcall *WideCharToMultiByteFn)(unsigned, unsigned long, const void *, int, char *, int, const char *, int *);
typedef int (__stdcall *MultiByteToWideCharFn)(unsigned, unsigned long, const char *, int, void *, int);
__declspec(dllimport) void *__stdcall GetModuleHandleA(const char *name);
__declspec(dllimport) void *__stdcall GetProcAddress(void *mod, const char *name);
/* 直接按名字取 kernel32 的导出，不引 windows.h（见文件顶部注释） */
static const char *arg_utf8(const char *s)
{
    static char ring[16][1024];
    static int turn = 0;
    char *dst;
    void *k32;
    MultiByteToWideCharFn m2w;
    WideCharToMultiByteFn w2m;
    wchar_t wide[512];
    int nw;
    if (!s || !s[0] || is_utf8(s)) return s;
    k32 = (void *)GetModuleHandleA("kernel32.dll");
    if (!k32) return s;
    m2w = (MultiByteToWideCharFn)GetProcAddress(k32, "MultiByteToWideChar");
    w2m = (WideCharToMultiByteFn)GetProcAddress(k32, "WideCharToMultiByte");
    if (!m2w || !w2m) return s;
    nw = m2w(0 /* CP_ACP */, 0, s, -1, wide, 512);
    if (nw <= 0) return s;
    dst = ring[turn++ & 15];
    if (w2m(65001 /* CP_UTF8 */, 0, wide, -1, dst, 1024, NULL, NULL) <= 0) return s;
    return dst;
}
#else
static const char *arg_utf8(const char *s) { return s; }
#endif

#ifdef _WIN32
/* _wfopen 由 tcc 的 stdio.h 声明，这里不再重复声明（重复声明会 redefinition） */
#endif

static char *read_file(const char *path, size_t *out_len)
{
#ifdef _WIN32
    /* 中文文件名：Windows 的 fopen 走 ANSI 代码页，UTF-8 的路径直接打不开
     * （实测 `imp 中文脚本.impor` 报「打不开文件」，而文件就在那儿）。
     * 这里先把 UTF-8 路径换成宽字符，再用 _wfopen —— 与系统代码页无关。 */
    wchar_t wpath[520];
    FILE *fp;
    {
        void *k32 = (void *)GetModuleHandleA("kernel32.dll");
        MultiByteToWideCharFn m2w = k32 ? (MultiByteToWideCharFn)GetProcAddress(k32, "MultiByteToWideChar") : NULL;
        if (!m2w || m2w(65001, 0, path, -1, wpath, 520) <= 0) return NULL;
        fp = _wfopen(wpath, L"rb");
    }
#else
    FILE *fp = fopen(path, "rb");
#endif
    char *buf;
    long n;
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    n = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (n < 0) { fclose(fp); return NULL; }
    buf = (char *)malloc((size_t)n + 1);
    if (!buf) { fclose(fp); return NULL; }
    if (n > 0 && fread(buf, 1, (size_t)n, fp) != (size_t)n) { free(buf); fclose(fp); return NULL; }
    buf[n] = 0;
    fclose(fp);
    *out_len = (size_t)n;
    return buf;
}

typedef struct { int build_only; int dump_size; int diag_mode; } CliOpt;

/* 递归反汇编：BUILD_FUNC 的常量里存的是 ImpFunc，只有把子函数也打出来
 * 才能看清方法体到底编译成了什么。打印顺序是主 chunk → 各子函数 → 孙函数。 */
static ImpFunc *g_seen[512];
static int g_nseen = 0;

static void disasm_deep(ImpFunc *f, const char *label)
{
    uint32_t i;
    if (!f || g_nseen >= 512) return;
    {
        int k, dup = 0;
        for (k = 0; k < g_nseen; k++) if (g_seen[k] == f) dup = 1;
        if (dup) return;
        g_seen[g_nseen++] = f;
    }
    printf("\n===== %s：%s（%u 个局部槽，%u 字节）=====\n",
           label, f->name ? f->name : "?", (unsigned)f->nlocals, (unsigned)f->chunk.len);
    imp_chunk_disasm(&f->chunk, f->name ? f->name : "?");
    for (i = 0; i < f->chunk.nconst; i++) {
        ImpV c = f->chunk.consts[i];
        if (imp_v_is_ptr(c) && imp_obj_type(c) == IMP_OT_FUNC) {
            ImpFunc *sub = imp_v_as_func(c);
            char buf[128];
            snprintf(buf, sizeof(buf), "%s/%s", label, sub->name ? sub->name : "?");
            disasm_deep(sub, buf);
        }
    }
}


/* ---- 崩溃探针：只用于定位内存破坏，正式发布可删 ---- */
__declspec(dllimport) void *__stdcall SetUnhandledExceptionFilter(void *fn);
static long __stdcall win_crash_filter(void *info)
{
    fprintf(stderr, "[crash] fired raw=%p\n", info); fflush(stderr);
    unsigned *p = (unsigned *)info;      /* EXCEPTION_POINTERS* */
    unsigned *r = (unsigned *)p[0];      /* EXCEPTION_RECORD* */
    unsigned code = r[0];
    void *addr = (void *)r[3];
    unsigned nparam = r[4];
    unsigned *ei = (unsigned *)r[5];
    fprintf(stderr, "\n[crash] code=0x%08X pc=%p nparam=%u", code, addr, nparam);
    if (code == 0xC0000005u && nparam >= 2) {
        fprintf(stderr, " %s at %p", ei[0] ? "WRITE" : "READ", (void *)ei[1]);
        imp_alloc_debug_dump((void *)ei[1]);
    }
    fprintf(stderr, "\n");
    fflush(stderr);
    return 0;
}

/* 把一整集诊断按六段式打到 stdout。默认路径和 --diag=text 共用这一份，
 * 免得「平时报的」和「加 --diag 报的」又变成两种格式。 */
static void print_diag_text(const ImpDiagSet *s)
{
    int i;
    char buf[1024];
    if (s->n == 0) {
        printf("没有诊断：源码可以编译通过\n");
        return;
    }
    printf("编译错误（共 %d 条%s）：\n\n", s->n, s->truncated ? "，已达上限，后面还有" : "");
    for (i = 0; i < s->n; i++)
        printf("%d) %s\n\n", i + 1, imp_diag_render(&s->it[i], buf, sizeof(buf)));
}

int main(int argc, char **argv)
{
    int ai;
    SetUnhandledExceptionFilter((void *)win_crash_filter);
    /* 参数先统一成 UTF-8：见 arg_utf8 上的说明（Windows argv 是 ANSI 代码页） */
    for (ai = 1; ai < argc; ai++) argv[ai] = (char *)arg_utf8(argv[ai]);
    CliOpt extra;
    char err[512];
    char *src;
    size_t len = 0;
    ImpFunc *f;

    long long max_steps = 0, max_ms = 0, max_mem = 0, max_out = 0, max_alloc = 0;
    int ast_mode = 0;
    int dump_catalog = 0;
    const char *explain_code = NULL;

    extra.build_only = 0;
    extra.dump_size = 0;
    extra.diag_mode = 0;   /* 0 = 关，1 = 文本，2 = JSON */
    /* 5.19：契约 E1020–E1024 必须对命令行用户可达，所以把预算开关放到 CLI 上。
       单位：--max-steps 指令条数 / --max-ms 毫秒 / --max-mem MB / --max-out 字节 / --max-alloc 字节。
       0 或不写 = 不限。 */
    while (argc >= 2 && argv[1][0] == '-' && argv[1][1]) {
        if (strcmp(argv[1], "-c") == 0) extra.build_only = 1;
        else if (strcmp(argv[1], "--ast") == 0) ast_mode = 1;
        else if (strcmp(argv[1], "-s") == 0) { extra.build_only = 1; extra.dump_size = 1; }
        /* 2026-12-19：诊断出口。--diag=json 给宿主/模型，--diag=text 给人。
           两者都不跑脚本：这是「编译期静态检查」的口，不是运行口。 */
        else if (strcmp(argv[1], "--diag=json") == 0) { extra.diag_mode = 2; extra.build_only = 1; }
        else if (strcmp(argv[1], "--diag=text") == 0 || strcmp(argv[1], "--diag") == 0) { extra.diag_mode = 1; extra.build_only = 1; }
        /* 码表出口：--dump-catalog 给工具链/CI，--explain 给人也给 AI */
        else if (strcmp(argv[1], "--dump-catalog") == 0) dump_catalog = 1;
        else if (strcmp(argv[1], "--explain") == 0 && argc >= 3) { explain_code = argv[2]; argv++; argc--; }
        else if (strcmp(argv[1], "--max-steps") == 0 && argc >= 3) { max_steps = atoll(argv[2]); argv++; argc--; }
        else if (strcmp(argv[1], "--max-ms") == 0 && argc >= 3) { max_ms = atoll(argv[2]); argv++; argc--; }
        else if (strcmp(argv[1], "--max-mem") == 0 && argc >= 3) { max_mem = atoll(argv[2]) * 1024LL * 1024LL; argv++; argc--; }
        else if (strcmp(argv[1], "--max-out") == 0 && argc >= 3) { max_out = atoll(argv[2]); argv++; argc--; }
        else if (strcmp(argv[1], "--max-alloc") == 0 && argc >= 3) { max_alloc = atoll(argv[2]); argv++; argc--; }
        else { printf("未知选项：%s\n", argv[1]);
               printf("可用：-c 只编译 / -s 编译并打印字节码 / --ast 读 JSON AST / --diag=json|--diag=text 出全部诊断 / --max-steps N / --max-ms N / --max-mem MB / --max-out BYTES / --max-alloc BYTES\n");
               return 2; }
        argv++;
        argc--;
    }
    if (dump_catalog) {
        imp_catalog_json(stdout);
        return 0;
    }
    if (explain_code) {
        const ImpCatEntry *e = imp_catalog_by_code(explain_code);
        if (!e) {
            /* 按文案反查（2026-12-19）：AI 手上常常只有一句话——「缺少 ')'」
             * ——而没有码。以前这里只会回一句「没有这个错误码」，等于把最有
             * 用的信息丢掉。现在先按子串双向匹配，命中就按单条格式打印。 */
            const ImpCatEntry *p;
            const ImpCatEntry *hit = NULL;
            int nhit = 0;
            for (p = imp_catalog_all(); p->code; p++) {
                if (!p->match[0]) continue;
                if (strstr(p->match, explain_code) || strstr(explain_code, p->match)) {
                    if (!hit || strcmp(hit->code, p->code) != 0) {
                        if (nhit < 5) {
                            printf("%s  %s  [%s]  触发文案：%s\n", p->code, p->exc, p->layer, p->match);
                        }
                        nhit++;
                        if (!hit) hit = p;
                    }
                }
            }
            if (hit) {
                printf("\n按文案「%s」命中 %d 条。第一条的完整解释：\n", explain_code, nhit);
                printf("  为什么： %s\n", hit->why);
                printf("  修复： %s\n", hit->fix);
                printf("  文档： docs/errors.md#%s\n", hit->code);
                return 0;
            }
            /* 查不到就明说查不到，并且把可查的码列出来——不要让调用方以为「没这回事」。
             * 码表里同一个码可能有多条（一个码对应多种触发文案），这里去重。 */
            printf("没有这个错误码或文案：%s\n已有：", explain_code);
            for (p = imp_catalog_all(); p->code; p++) {
                const ImpCatEntry *q;
                int dup = 0;
                for (q = imp_catalog_all(); q < p; q++)
                    if (strcmp(q->code, p->code) == 0) { dup = 1; break; }
                if (!dup) printf("%s ", p->code);
            }
            printf("\n");
            return 2;
        }
        printf("%s  %s  [%s]\n", e->code, e->exc, e->layer);
        if (e->match[0]) printf("  触发文案：%s\n", e->match);
        printf("  为什么： %s\n", e->why);
        printf("  修复： %s\n", e->fix);
        printf("  文档： docs/errors.md#%s\n", e->code);
        return 0;
    }

    if (argc < 2) {
        printf("用法：imp [选项] <脚本文件>\n");
        return 2;
    }
    src = read_file(argv[1], &len);
    if (!src) {
        printf("打不开文件：%s\n", argv[1]);
        return 2;
    }

    imp_alloc_init();
    imp_gc_init(8u * 1024u * 1024u);
    imp_obj_init();
    imp_int_init();
    imp_set_init();
    imp_vm_init();

    if (extra.diag_mode) {
        ImpDiagSet set;
        int bad = imp_diag_collect(src, len, &set);
        if (extra.diag_mode == 2) imp_diag_json(&set, stdout);
        else print_diag_text(&set);
        free(src);
        return bad ? 1 : 0;
    }

    f = ast_mode ? imp_jsonast_compile(src, len, err, sizeof(err))
                 : imp_compile(src, len, err, sizeof(err));
    if (!f) {
        /* 默认路径也要一次报全：失败之后再收一遍诊断（成功路径不多花一毫秒，
         * 因为只有失败才走这里）。以前默认只报第一条，模型改一行再编一次，
         * 一个 7 行文件要来回 3 轮；现在一轮就拿到全部真实错误。 */
        if (ast_mode) {
            printf("AST 错误：%s\n", err);
        } else {
            ImpDiagSet set;
            imp_diag_collect(src, len, &set);
            if (set.n > 0) print_diag_text(&set);
            else printf("编译错误：%s\n", err);
        }
        free(src);
        return 1;
    }
    if (extra.build_only) {
        printf("编译通过：%u 字节字节码，%u 个常量\n",
               (unsigned)f->chunk.len, (unsigned)f->chunk.nconst);
        disasm_deep(f, "main");
        free(src);
        return 0;
    }
    /* import 的搜索根要先知道主脚本在哪，必须在 run 之前设好 */
    imp_vm_set_script_path(argv[1]);
    /* 脚本之后的才是脚本参数：imp run a.impor x y -> args() == [x, y] */
    imp_vm_set_args(argc - 2, (argc > 2) ? (argv + 2) : NULL);
    if (max_steps > 0) imp_vm_set_budget(max_steps);    if (max_ms > 0) imp_vm_set_deadline_us(imp_now_us() + max_ms * 1000LL);
    if (max_mem > 0) imp_vm_set_mem_limit(max_mem);
    if (max_out > 0) imp_vm_set_out_limit(max_out);
    if (max_alloc > 0) imp_vm_set_alloc_limit(max_alloc);
    imp_vm_run(f);
    {
        const char *e = imp_vm_last_error();
        if (e && e[0]) {
            if (!imp_vm_error_reported()) printf("运行错误：%s\n", e);
            free(src);
            /* 运行期错误必须以非 0 退出：宿主/脚本靠退出码判断成败，
             * 以前这里恒返回 0，"程序崩了"和"算完了"在调用方眼里没有区别。 */
            return 1;
        }
    }
    /* 脚本自己 exit(n)：退出码原样透给调用方（自举侧产物就是这么做的） */
    if (imp_vm_exited()) {
        int ec = imp_vm_exit_code();
        free(src);
        return ec;
    }
    free(src);
    return 0;
}
