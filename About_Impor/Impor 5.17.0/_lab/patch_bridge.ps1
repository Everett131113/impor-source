# patch_bridge.ps1 —— 把 sqlite3 窄桥接进原生 VM（一次性脚本，可重复跑不报错）
$ErrorActionPreference = 'Stop'
Set-Location 'C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0'

function Patch([string]$p, [string]$old, [string]$new) {
    $b = [IO.File]::ReadAllBytes($p)
    $bom = ($b[0] -eq 0xEF)
    $t = [IO.File]::ReadAllText($p)
    if (-not $t.Contains($old)) { throw "miss in ${p}: " + $old.Substring(0, [Math]::Min(60, $old.Length)) }
    [IO.File]::WriteAllText($p, $t.Replace($old, $new), (New-Object Text.UTF8Encoding($bom)))
}

$vm = 'imporc_core\src\core\imp_vm.c'

# 1) include
$old = '#include "imp_int.h"'
$new = @'
#include "imp_int.h"
#include "imp_sqlite_bridge.h"   /* sqlite3 窄桥：std/db 在原生 VM 上的唯一出口 */
'@
Patch $vm $old ($new -replace "`r?`n", "`r`n")

# 2) 枚举
$old = '    BI_COUNT };'
$new = @'
    BI_FFI_ALLOC,       /* ffi_alloc(n)：登记一块 8 字节缓冲，返回 1..128 的槽号 */
    BI_FFI_READ_I64,    /* ffi_read_i64(slot)：读槽里的指针（sqlite 句柄） */
    BI_FFI_CALL,        /* ffi_call(lib, fn, args, ret, argtypes, cc)：sqlite3 白名单 */
    BI_COUNT };
'@
Patch $vm $old ($new -replace "`r?`n", "`r`n")

# 3) 名表（必须与枚举同序：FFI_ALLOC、FFI_READ_I64、FFI_CALL 排在最后）
$old = '    "exit", "copy", "args", "strbytes"'
$new = '    "exit", "copy", "args", "strbytes", "ffi_alloc", "ffi_read_i64", "ffi_call"'
Patch $vm $old $new

# 4) 工具函数：插在 vm_arg_str 之后
$old = @'
    return imp_str_new(s, strlen(s));
}
'@
$new = @'
    return imp_str_new(s, strlen(s));
}

/* ---------- 窄桥用的小工具 ---------- */

static int vm_streq(ImpV s, const char *lit)
{
    size_t n = strlen(lit);
    if (!imp_v_is_ptr(s) || imp_obj_type(s) != IMP_OT_STR) return 0;
    if (imp_str_bytes(s) != n) return 0;
    return memcmp(imp_str_data(s), lit, n) == 0;
}

/* 任意整数值（立即数或大整数）→ int64；bool 也认，非数字返回 0。 */
static int vm_to_i64(ImpV v, int64_t *out)
{
    if (imp_int_is_any(v)) return imp_int_fits_i64(v, out);
    if (imp_v_is_bool(v)) { *out = imp_v_truthy(v) ? 1 : 0; return 1; }
    return 0;
}
'@
Patch $vm ($old -replace "`r?`n", "`r`n") ($new -replace "`r?`n", "`r`n")

# 5) 三个 case：插在 BI_ARGS case 之前
$old = '    case BI_ARGS: {'
$new = @'
    case BI_FFI_ALLOC: {
        /* ffi_alloc(n)：登记一块缓冲，返回 1..128 的槽号。
         * 与自举侧同口径（每进程 128 块、不释放）：std/db 一个实例只占 1 块。 */
        int64_t want = 8;
        if (argc > 0) { int64_t x = 8; if (vm_to_i64(args[0], &x)) want = x; }
        return imp_int_from_i64((int64_t)imp_bridge_alloc((long long)want));
    }
    case BI_FFI_READ_I64: {
        int64_t slot = 0;
        long long out = 0;
        if (argc > 0) vm_to_i64(args[0], &slot);
        if (!imp_bridge_read_i64((long long)slot, &out)) {
            g_line = VM_LINE();
            set_rt_error(g_line, "FFIError", "E1099",
                "ffi_read_i64 拿到的是没登记的槽号：槽号由 ffi_alloc 发出，范围 1..128。",
                "先 var s = ffi_alloc(8)，再把同一个 s 传给 ffi_call 与 ffi_read_i64。",
                "ffi_read_i64：槽号 %lld 无效", (long long)slot);
            goto vm_error;
        }
        return imp_int_from_i64((int64_t)out);
    }
    case BI_FFI_CALL: {
        /* sqlite3 专用窄桥，不是通用 FFI：
         *   名字走白名单（见 imp_sqlite_bridge.c），参数最多 5 个，
         *   参数类型来自第 5 个实参的字符串列表（"cstr" / "float" / 其余按整数），
         *   不认识的类型或函数一律 E1099 报错，不做"尽力而为"。 */
        ImpBrArg br[5];
        char err[240];
        int n = 0, i, ret_kind;
        int64_t ri = 0;
        double rd = 0.0;
        const char *rs = 0;
        ImpV fnv, plist, rt, tlist, v, t;

        if (argc < 2 || !imp_v_is_ptr(args[1]) || imp_obj_type(args[1]) != IMP_OT_STR) {
            g_line = VM_LINE();
            set_rt_error(g_line, "FFIError", "E1099",
                "ffi_call 的第 2 个参数必须是函数名字符串。",
                "写成 ffi_call(lib, \"sqlite3_open\", [path, slot], \"int\", [\"cstr\", \"addr\"])。",
                "ffi_call 少了函数名");
            goto vm_error;
        }
        fnv   = args[1];
        plist = (argc > 2 && imp_v_is_ptr(args[2]) && imp_obj_type(args[2]) == IMP_OT_LIST) ? args[2] : imp_v_nil();
        rt    = (argc > 3) ? args[3] : imp_v_nil();
        tlist = (argc > 4 && imp_v_is_ptr(args[4]) && imp_obj_type(args[4]) == IMP_OT_LIST) ? args[4] : imp_v_nil();
        if (!imp_v_is_nil(plist)) n = (int)imp_list_obj_len(plist);
        if (n > 5) n = 5;
        for (i = 0; i < n; i++) {
            br[i].kind = 0; br[i].i = 0; br[i].d = 0.0; br[i].s = 0;
            v = imp_list_obj_get(plist, (size_t)i);
            t = imp_v_is_nil(tlist) ? imp_v_nil() : imp_list_obj_get(tlist, (size_t)i);
            if (vm_streq(t, "cstr")) {
                br[i].kind = 1;
                br[i].s = imp_str_data(to_str(v));
            } else if (vm_streq(t, "float")) {
                br[i].kind = 2;
                br[i].d = imp_v_as_double(v);
            } else {
                int64_t x = 0;
                if (!vm_to_i64(v, &x)) {
                    g_line = VM_LINE();
                    set_rt_error(g_line, "FFIError", "E1099",
                        "这个位置要整数或地址：窄桥只按整数寄存器传参。",
                        "句柄用 ffi_read_i64 读出来再传；字符串位置在参数类型表里写 \"cstr\"。",
                        "ffi_call：第 %d 个参数不可转成整数", i);
                    goto vm_error;
                }
                br[i].i = x;
            }
        }
        if (vm_streq(rt, "int64")) ret_kind = IMP_BR_I64;
        else if (vm_streq(rt, "cstr")) ret_kind = IMP_BR_CSTR;
        else if (vm_streq(rt, "float") || vm_streq(rt, "double")) ret_kind = IMP_BR_DOUBLE;
        else ret_kind = IMP_BR_INT;

        if (!imp_bridge_call(imp_str_data(fnv), br, n, ret_kind, &ri, &rd, &rs, err, (int)sizeof(err))) {
            g_line = VM_LINE();
            set_rt_error(g_line, "FFIError", "E1099",
                "原生 VM 只带 sqlite3 窄桥，不是通用 FFI：函数名不在白名单或库加载失败。",
                "调数据库用 std/db（已封装 sqlite3_*）；要调别的库请用自举编译器生成的产物。",
                "%s", err);
            goto vm_error;
        }
        if (ret_kind == IMP_BR_DOUBLE) return imp_v_double(rd);
        if (ret_kind == IMP_BR_CSTR) {
            if (!rs) return imp_str_new("", 0);
            return imp_str_new(rs, strlen(rs));
        }
        return imp_int_from_i64(ri);
    }
    case BI_ARGS: {
'@
Patch $vm $old ($new -replace "`r?`n", "`r`n")

# 6) build.ps1 源文件列表加入桥
Patch 'imporc_core\build.ps1' "'src/core/imp_ctime.c')" "'src/core/imp_ctime.c', 'src/core/imp_sqlite_bridge.c')"

Write-Output 'patch done'
