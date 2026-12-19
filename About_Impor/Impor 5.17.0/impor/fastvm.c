/* Impor 快速循环虚拟机（第二轮加速：把热路径下沉到 C；5.17.8 升到 v2）
 *
 * 解释器把「纯算术循环」编译成一张线性指令表，整段交给这里执行：
 * 值全部待在本文件的 int64 寄存器数组里，一次 C 循环跑完 N 圈，
 * 中途不回到 Python，也不做任何字典查找。
 *
 * v2 新增：
 *   - 比较 + 条件跳转（VM_LT…VM_NE / VM_JMP / VM_JZ）：循环体里可以带 if
 *     （此前带 if 的循环 2971 ms，与树遍历完全相同，一点没被优化）；
 *   - 整型数组缓冲（VM_LOAD / VM_STORE）：a[i] 读写直接在 C 里做，
 *     越界返回 2，由 Python 侧按 IndexError 的原文案抛错。
 *
 * 语义与解释器严格一致：
 *   - 每条 + - * 都做溢出检查，越界立刻停下，返回出错指令下标
 *     （Python 侧据此取该节点的行号/列号抛 E1012）；
 *   - 循环变量在寄存器里随圈推进，退出后等于「第一个越过界的值」，
 *     与 while 版本一致；出错那一圈不写目的寄存器。
 *
 * 这份文件只在首次使用时由 gcc/tcc 编成 DLL 缓存起来，编不出来就静默回退
 * Python 路径，不影响任何功能。
 */

#include <stdint.h>
#include <stddef.h>

#ifdef _WIN32
#define VM_API __declspec(dllexport)
#else
#define VM_API
#endif

typedef struct {
    int32_t op;
    int32_t dst;
    int32_t s1;
    int32_t s2;
} vm_ins;

enum {
    VM_MOV_IMM = 0,   /* dst = imm[s1] */
    VM_MOV_REG = 1,   /* dst = reg[s1] */
    VM_ADD = 2,       /* dst = reg[s1] + reg[s2] */
    VM_SUB = 3,
    VM_MUL = 4,
    VM_LT = 5,        /* dst = (reg[s1] <  reg[s2]) ? 1 : 0 */
    VM_LE = 6,
    VM_GT = 7,
    VM_GE = 8,
    VM_EQ = 9,
    VM_NE = 10,
    VM_JMP = 11,      /* 跳到 dst */
    VM_JZ = 12,       /* reg[s1] == 0 时跳到 dst */
    VM_LOAD = 13,     /* dst = 值寄存器, s1 = 下标寄存器, s2 = 数组号 */
    VM_STORE = 14     /* dst = 数组号,    s1 = 下标寄存器, s2 = 值寄存器 */
};

VM_API int fastvm_version(void) { return 2; }

/* 溢出检查：不用 __builtin_*_overflow（Dev-Cpp 自带的 GCC 4.x 没有），
 * 手写等价判断，任何 C99 编译器都能编。 */
static int add_ovf(int64_t a, int64_t b, int64_t *out)
{
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b)) return 1;
    *out = a + b;
    return 0;
}

static int sub_ovf(int64_t a, int64_t b, int64_t *out)
{
    if ((b < 0 && a > INT64_MAX + b) || (b > 0 && a < INT64_MIN + b)) return 1;
    *out = a - b;
    return 0;
}

static int mul_ovf(int64_t a, int64_t b, int64_t *out)
{
    int64_t r;
    if (a == 0 || b == 0) { *out = 0; return 0; }
    if ((a == -1 && b == INT64_MIN) || (b == -1 && a == INT64_MIN)) return 1;
    r = (int64_t)((uint64_t)a * (uint64_t)b);
    if (r / b != a) return 1;
    *out = r;
    return 0;
}

/* 负数下标按 Python 语义回绕；越界返回 -1。
 * adesc 每两个 int32 描述一个数组：(起始位置, 长度)。 */
static int64_t arr_index(const int32_t *adesc, int32_t narr, int32_t a, int64_t idx)
{
    int32_t len;
    if (a < 0 || a >= narr) return -1;
    len = adesc[2 * a + 1];
    if (idx < 0) idx += len;
    if (idx < 0 || idx >= len) return -1;
    return (int64_t)adesc[2 * a] + idx;
}

/* 返回 0 表示跑完（*out_iters 写迭代次数）；
 * 返回 k+1 表示第 k 条指令出错，*out_err 说明错误种类（1 溢出 / 2 下标越界）。 */
VM_API int fastvm_run(int64_t *regs, int32_t nregs,
                      const vm_ins *code, int32_t ncode,
                      const int64_t *imm, int32_t nimm,
                      int64_t *arr, const int32_t *adesc, int32_t narr,
                      int32_t lv, int64_t start, int64_t stop, int32_t step,
                      int64_t *out_iters, int32_t *out_err)
{
    int64_t i = start;
    int64_t iters = 0;
    int64_t r, x, y, slot;
    int32_t k, a;

    (void)nimm;
    *out_err = 0;
    if (nregs <= 0 || lv < 0 || lv >= nregs) { *out_iters = 0; return 0; }

    for (;;) {
        if (step > 0) { if (i >= stop) break; }
        else { if (i <= stop) break; }
        regs[lv] = i;
        k = 0;
        while (k < ncode) {
            const vm_ins *in = &code[k];
            switch (in->op) {
            case VM_MOV_IMM:
                regs[in->dst] = imm[in->s1];
                break;
            case VM_MOV_REG:
                regs[in->dst] = regs[in->s1];
                break;
            case VM_ADD:
                x = regs[in->s1]; y = regs[in->s2];
                if (add_ovf(x, y, &r)) { *out_err = 1; goto fail; }
                regs[in->dst] = r;
                break;
            case VM_SUB:
                x = regs[in->s1]; y = regs[in->s2];
                if (sub_ovf(x, y, &r)) { *out_err = 1; goto fail; }
                regs[in->dst] = r;
                break;
            case VM_MUL:
                x = regs[in->s1]; y = regs[in->s2];
                if (mul_ovf(x, y, &r)) { *out_err = 1; goto fail; }
                regs[in->dst] = r;
                break;
            case VM_LT: regs[in->dst] = (regs[in->s1] <  regs[in->s2]) ? 1 : 0; break;
            case VM_LE: regs[in->dst] = (regs[in->s1] <= regs[in->s2]) ? 1 : 0; break;
            case VM_GT: regs[in->dst] = (regs[in->s1] >  regs[in->s2]) ? 1 : 0; break;
            case VM_GE: regs[in->dst] = (regs[in->s1] >= regs[in->s2]) ? 1 : 0; break;
            case VM_EQ: regs[in->dst] = (regs[in->s1] == regs[in->s2]) ? 1 : 0; break;
            case VM_NE: regs[in->dst] = (regs[in->s1] != regs[in->s2]) ? 1 : 0; break;
            case VM_JMP:
                k = in->dst;
                continue;
            case VM_JZ:
                if (regs[in->s1] == 0) { k = in->dst; continue; }
                break;
            case VM_LOAD:
                a = in->s2;
                slot = arr_index(adesc, narr, a, regs[in->s1]);
                if (slot < 0) { *out_err = 2; goto fail; }
                regs[in->dst] = arr[slot];
                break;
            case VM_STORE:
                a = in->dst;
                slot = arr_index(adesc, narr, a, regs[in->s1]);
                if (slot < 0) { *out_err = 2; goto fail; }
                arr[slot] = regs[in->s2];
                break;
            default:
                break;
            }
            k++;
        }
        iters++;
        i += (step > 0 ? 1 : -1);
    }
    regs[lv] = i;
    *out_iters = iters;
    return 0;

fail:
    regs[lv] = i;
    *out_iters = iters;
    return k + 1;
}