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
#include "imp_code.h"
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

static char *read_file(const char *path, size_t *out_len)
{
    FILE *fp = fopen(path, "rb");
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

typedef struct { int build_only; int dump_size; } CliOpt;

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

int main(int argc, char **argv)
{
    SetUnhandledExceptionFilter((void *)win_crash_filter);
    CliOpt extra;
    char err[512];
    char *src;
    size_t len = 0;
    ImpFunc *f;

    long long max_steps = 0, max_ms = 0, max_mem = 0, max_out = 0, max_alloc = 0;
    int ast_mode = 0;

    extra.build_only = 0;
    extra.dump_size = 0;
    /* 5.19：契约 E1020–E1024 必须对命令行用户可达，所以把预算开关放到 CLI 上。
       单位：--max-steps 指令条数 / --max-ms 毫秒 / --max-mem MB / --max-out 字节 / --max-alloc 字节。
       0 或不写 = 不限。 */
    while (argc >= 2 && argv[1][0] == '-' && argv[1][1]) {
        if (strcmp(argv[1], "-c") == 0) extra.build_only = 1;
        else if (strcmp(argv[1], "--ast") == 0) ast_mode = 1;
        else if (strcmp(argv[1], "-s") == 0) { extra.build_only = 1; extra.dump_size = 1; }
        else if (strcmp(argv[1], "--max-steps") == 0 && argc >= 3) { max_steps = atoll(argv[2]); argv++; argc--; }
        else if (strcmp(argv[1], "--max-ms") == 0 && argc >= 3) { max_ms = atoll(argv[2]); argv++; argc--; }
        else if (strcmp(argv[1], "--max-mem") == 0 && argc >= 3) { max_mem = atoll(argv[2]) * 1024LL * 1024LL; argv++; argc--; }
        else if (strcmp(argv[1], "--max-out") == 0 && argc >= 3) { max_out = atoll(argv[2]); argv++; argc--; }
        else if (strcmp(argv[1], "--max-alloc") == 0 && argc >= 3) { max_alloc = atoll(argv[2]); argv++; argc--; }
        else { printf("未知选项：%s\n", argv[1]);
               printf("可用：-c 只编译 / -s 编译并打印字节码 / --ast 读 JSON AST / --max-steps N / --max-ms N / --max-mem MB / --max-out BYTES / --max-alloc BYTES\n");
               return 2; }
        argv++;
        argc--;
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

    f = ast_mode ? imp_jsonast_compile(src, len, err, sizeof(err))
                 : imp_compile(src, len, err, sizeof(err));
    if (!f) {
        printf("%s错误：%s\n", ast_mode ? "AST " : "编译", err);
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
