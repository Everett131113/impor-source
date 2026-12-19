# patch_general_ffi.ps1 —— 把 sqlite3 窄桥换成通用 FFI（imp_ffi.c/h）
$ErrorActionPreference = 'Stop'
Set-Location 'C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0'

function ReadT([string]$p) {
    $b = [IO.File]::ReadAllBytes($p)
    $script:bom = ($b[0] -eq 0xEF)
    return [IO.File]::ReadAllText($p)
}
function WriteT([string]$p, [string]$t) {
    [IO.File]::WriteAllText($p, $t, (New-Object Text.UTF8Encoding($script:bom)))
}
function Crlf([string]$s) { return (($s -replace "`r`n", "`n") -replace "`n", "`r`n") }

$vm = 'imporc_core\src\core\imp_vm.c'
$t = ReadT $vm

# --- 1) include 换掉 ---
$old = '#include "imp_sqlite_bridge.h"   /* sqlite3 窄桥：std/db 在原生 VM 上的唯一出口 */'
$new = '#include "imp_ffi.h"             /* 通用 FFI：与自举侧 rt_ffi_* 同契约 */'
if (-not $t.Contains($old)) { throw 'include anchor miss' }
$t = $t.Replace($old, $new)

# --- 2) 枚举段 ---
$s = $t.IndexOf('    BI_FFI_ALLOC,')
$e = $t.IndexOf('    BI_COUNT };')
if ($s -lt 0 -or $e -lt 0 -or $e -le $s) { throw 'enum segment miss' }
$enumNew = Crlf @'
    /* 通用 FFI：与自举侧 impor/c_runtime.c 的 rt_ffi_* 同契约（类型名同表、整数与浮点不混用） */
    BI_FFI_ALLOC,        /* ffi_alloc(n) → 缓冲区地址（真地址，与自举侧一致） */
    BI_FFI_ALLOC_STR,    /* ffi_alloc_str(s) → 缓冲区地址（带结尾 0） */
    BI_FFI_BUFFER_SIZE,  /* ffi_buffer_size(tok) → 字节数 */
    BI_FFI_READ_I64,     /* ffi_read_i64(tok[,off]) */
    BI_FFI_WRITE_I64,    /* ffi_write_i64(tok,v[,off]) */
    BI_FFI_READ_F64,     /* ffi_read_f64(tok[,off]) */
    BI_FFI_WRITE_F64,    /* ffi_write_f64(tok,v[,off]) */
    BI_FFI_READ_STR,     /* ffi_read_str(tok[,off])：读到 0 或缓冲结尾 */
    BI_FFI_WRITE_STR,    /* ffi_write_str(tok,s[,off])：写入但不写结尾 0 */
    BI_FFI_READ_STR_AT,  /* ffi_read_str_at(addr)：把任意地址当 C 字符串读 */
    BI_FFI_BUFFERS,      /* ffi_buffers()：已登记的块数 */
    BI_FFI_CALL,         /* ffi_call(lib, fn, args, ret, types[, cc]) */
    BI_MEM_GET8,         /* mem_get8(addr)：std.mem 的单字节读 */
    BI_MEM_PUT8,         /* mem_put8(addr, v) */
'@
$t = $t.Substring(0, $s) + $enumNew + $t.Substring($e)

# --- 3) 名表 ---
$old = '    "exit", "copy", "args", "strbytes", "ffi_alloc", "ffi_read_i64", "ffi_call"'
$new = '    "exit", "copy", "args", "strbytes",' + "`r`n" +
       '    "ffi_alloc", "ffi_alloc_str", "ffi_buffer_size", "ffi_read_i64", "ffi_write_i64",' + "`r`n" +
       '    "ffi_read_f64", "ffi_write_f64", "ffi_read_str", "ffi_write_str", "ffi_read_str_at",' + "`r`n" +
       '    "ffi_buffers", "ffi_call", "mem_get8", "mem_put8"'
if (-not $t.Contains($old)) { throw 'names anchor miss' }
$t = $t.Replace($old, $new)

# --- 4) case 段：从 case BI_FFI_ALLOC 到 case BI_ARGS ---
$s = $t.IndexOf('    case BI_FFI_ALLOC: {')
$e = $t.IndexOf('    case BI_ARGS: {')
if ($s -lt 0 -or $e -lt 0 -or $e -le $s) { throw 'case segment miss' }

$cases = Crlf @'
    case BI_FFI_ALLOC: {
        int64_t want = 8;
        if (argc > 0) { int64_t x = 8; if (vm_to_i64(args[0], &x)) want = x; }
        {
            int64_t a = imp_ffi_alloc(want);
            if (!a) {
                set_rt_error(0, "FFIError", "E1099",
                    "ffi_alloc 失败：单次分配失败，或已登记的缓冲区到了 128 块上限（登记后不释放）。",
                    "复用同一块缓冲；确实要更多块就先停掉不用的模块（每进程上限 128）。",
                    "ffi_alloc(%lld) 返回 0", (long long)want);
                return imp_v_nil();
            }
            return imp_int_from_i64(a);
        }
    }
    case BI_FFI_ALLOC_STR: {
        ImpV s = (argc > 0) ? to_str(args[0]) : imp_str_new("", 0);
        int64_t a = imp_ffi_alloc_str(imp_str_data(s));
        if (!a) {
            set_rt_error(0, "FFIError", "E1099",
                "ffi_alloc_str 失败：已登记的缓冲区到了 128 块上限。",
                "复用缓冲；每进程上限 128 块且不释放。",
                "ffi_alloc_str 返回 0");
            return imp_v_nil();
        }
        return imp_int_from_i64(a);
    }
    case BI_FFI_BUFFER_SIZE: {
        int64_t addr = 0, sz = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (!imp_ffi_buffer_size(addr, &sz)) {
            set_rt_error(0, "FFIError", "E1099",
                "这个句柄不是 ffi_alloc / ffi_alloc_str 发出来的缓冲区地址。",
                "用 ffi_alloc 的返回值当句柄；想把任意地址当串读用 ffi_read_str_at。",
                "ffi_buffer_size：句柄无效");
            return imp_v_nil();
        }
        return imp_int_from_i64(sz);
    }
    case BI_FFI_READ_I64: case BI_FFI_READ_F64: {
        int64_t addr = 0, off = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (argc > 1) vm_to_i64(args[1], &off);
        if (bi == BI_FFI_READ_I64) {
            int64_t v = 0;
            if (!imp_ffi_read(addr, off, &v, 8)) {
                set_rt_error(0, "FFIError", "E1099",
                    "读越界或句柄无效：ffi_read_i64 只读 ffi_alloc 出来的块。",
                    "确认句柄来自 ffi_alloc，并让 offset + 8 不超过块大小（ffi_buffer_size 可查）。",
                    "ffi_read_i64：offset=%lld 越界", (long long)off);
                return imp_v_nil();
            }
            return imp_int_from_i64(v);
        } else {
            double dv = 0.0;
            if (!imp_ffi_read(addr, off, &dv, 8)) {
                set_rt_error(0, "FFIError", "E1099",
                    "读越界或句柄无效：ffi_read_f64 只读 ffi_alloc 出来的块。",
                    "确认句柄来自 ffi_alloc，并让 offset + 8 不超过块大小（ffi_buffer_size 可查）。",
                    "ffi_read_f64：offset=%lld 越界", (long long)off);
                return imp_v_nil();
            }
            return imp_v_double(dv);
        }
    }
    case BI_FFI_WRITE_I64: case BI_FFI_WRITE_F64: {
        int64_t addr = 0, off = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (argc > 2) vm_to_i64(args[2], &off);
        if (bi == BI_FFI_WRITE_I64) {
            int64_t v = 0;
            if (argc > 1) vm_to_i64(args[1], &v);
            if (!imp_ffi_write(addr, off, &v, 8)) {
                set_rt_error(0, "FFIError", "E1099",
                    "写越界或句柄无效：ffi_write_i64 只写 ffi_alloc 出来的块。",
                    "确认句柄来自 ffi_alloc，并让 offset + 8 不超过块大小。",
                    "ffi_write_i64：offset=%lld 越界", (long long)off);
                return imp_v_nil();
            }
            return imp_int_from_i64(v);
        } else {
            double dv = (argc > 1) ? imp_v_as_double(args[1]) : 0.0;
            if (!imp_ffi_write(addr, off, &dv, 8)) {
                set_rt_error(0, "FFIError", "E1099",
                    "写越界或句柄无效：ffi_write_f64 只写 ffi_alloc 出来的块。",
                    "确认句柄来自 ffi_alloc，并让 offset + 8 不超过块大小。",
                    "ffi_write_f64：offset=%lld 越界", (long long)off);
                return imp_v_nil();
            }
            return imp_v_double(dv);
        }
    }
    case BI_FFI_READ_STR: {
        int64_t addr = 0, off = 0, sz = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (argc > 1) vm_to_i64(args[1], &off);
        if (!imp_ffi_buffer_size(addr, &sz) || off < 0 || off >= sz) {
            set_rt_error(0, "FFIError", "E1099",
                "ffi_read_str 的句柄无效或 offset 超出块范围。",
                "句柄用 ffi_alloc / ffi_alloc_str 的返回值；offset 从 0 到 size-1。",
                "ffi_read_str：offset=%lld", (long long)off);
            return imp_v_nil();
        }
        {
            size_t room = (size_t)(sz - off);
            char *buf = (char *)malloc(room + 1);
            size_t n = 0;
            if (!buf) return imp_str_new("", 0);
            if (!imp_ffi_read(addr, off, buf, (int64_t)room)) { free(buf); return imp_str_new("", 0); }
            while (n < room && buf[n]) n++;
            {
                ImpV r = imp_str_new(buf, n);
                free(buf);
                return r;
            }
        }
    }
    case BI_FFI_WRITE_STR: {
        int64_t addr = 0, off = 0;
        ImpV s = (argc > 1) ? to_str(args[1]) : imp_str_new("", 0);
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (argc > 2) vm_to_i64(args[2], &off);
        if (!imp_ffi_write(addr, off, imp_str_data(s), (int64_t)imp_str_bytes(s))) {
            set_rt_error(0, "FFIError", "E1099",
                "字符串写越界或句柄无效（ffi_write_str 不写结尾 0，块里要自己留位置）。",
                "用 ffi_alloc_str 或把块开大一点，让 offset + 串长不超过块大小。",
                "ffi_write_str：offset=%lld 越界", (long long)off);
            return imp_v_nil();
        }
        return s;
    }
    case BI_FFI_READ_STR_AT: {
        int64_t addr = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        {
            const char *p = imp_ffi_str_at(addr);
            return imp_str_new(p, strlen(p));
        }
    }
    case BI_FFI_BUFFERS:
        return imp_int_from_i64((int64_t)imp_ffi_count());
    case BI_MEM_GET8: {
        int64_t addr = 0;
        int b = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (!imp_ffi_mem_get8(addr, &b)) {
            set_rt_error(0, "FFIError", "E1099",
                "mem_get8 的地址是 0：空指针不能解引用。",
                "先 mem.alloc 拿一个非零地址；释放后不要再读。",
                "mem_get8(0)");
            return imp_v_nil();
        }
        return imp_int_from_i64((int64_t)b);
    }
    case BI_MEM_PUT8: {
        int64_t addr = 0, v = 0;
        if (argc > 0) vm_to_i64(args[0], &addr);
        if (argc > 1) vm_to_i64(args[1], &v);
        if (!imp_ffi_mem_put8(addr, (int)v)) {
            set_rt_error(0, "FFIError", "E1099",
                "mem_put8 的地址是 0：空指针不能写。",
                "先 mem.alloc 拿一个非零地址。",
                "mem_put8(0)");
            return imp_v_nil();
        }
        return imp_int_from_i64(addr);
    }
    case BI_FFI_CALL: {
        /* ffi_call(lib, fn, args, ret, argtypes[, cc])
         * 类型名表与自举侧 rt_ffi_kind 完全一致；整数与浮点混用两边都拒。 */
        ImpFfiArg br[6];
        char err[320];
        int n = 0, i, ret_kind;
        int64_t ri = 0;
        double rd = 0.0;
        const char *rs = 0;
        ImpV fnv, libv, plist, rt, tlist;

        if (argc < 2 || !imp_v_is_ptr(args[1]) || imp_obj_type(args[1]) != IMP_OT_STR) {
            set_rt_error(0, "FFIError", "E1099",
                "ffi_call 的第 2 个参数必须是函数名字符串。",
                "写成 ffi_call(lib, \"VirtualAlloc\", [0, size, 12288, 4], \"int\", [\"int\",\"int\",\"int\",\"int\"])。",
                "ffi_call 少了函数名");
            return imp_v_nil();
        }
        libv  = args[0];
        fnv   = args[1];
        plist = (argc > 2 && imp_v_is_ptr(args[2]) && imp_obj_type(args[2]) == IMP_OT_LIST) ? args[2] : imp_v_nil();
        rt    = (argc > 3 && imp_v_is_ptr(args[3]) && imp_obj_type(args[3]) == IMP_OT_STR) ? args[3] : imp_v_nil();
        tlist = (argc > 4 && imp_v_is_ptr(args[4]) && imp_obj_type(args[4]) == IMP_OT_LIST) ? args[4] : imp_v_nil();

        if (!imp_v_is_ptr(libv) || imp_obj_type(libv) != IMP_OT_STR) {
            set_rt_error(0, "FFIError", "E1099",
                "ffi_call 的第 1 个参数必须是库名字符串（可以是全路径，也可以是裸名）。",
                "写成 ffi_call(\"C:/Windows/System32/msvcrt.dll\", \"memset\", [...], \"int\", [...])。",
                "ffi_call 少了库名");
            return imp_v_nil();
        }
        if (!imp_v_is_nil(plist)) n = (int)imp_list_obj_len(plist);
        {
            int tn = imp_v_is_nil(tlist) ? 0 : (int)imp_list_obj_len(tlist);
            if (tn < n) n = tn;      /* 类型表比实参短：按自举侧口径取小 */
        }
        if (n > 6) n = 6;
        for (i = 0; i < n; i++) {
            ImpV v = imp_list_obj_get(plist, (size_t)i);
            ImpV tv = imp_list_obj_get(tlist, (size_t)i);
            char tname[32];
            const char *tp;
            br[i].kind = 0; br[i].i = 0; br[i].d = 0.0; br[i].s = 0;
            if (!imp_v_is_ptr(tv) || imp_obj_type(tv) != IMP_OT_STR) {
                set_rt_error(0, "FFIError", "E1099",
                    "参数类型表里每一项都必须是字符串（\"int\" / \"cstr\" / \"addr\" / \"float\"）。",
                    "第 5 个参数写成 [\"int\", \"cstr\"] 这样的列表，长度与实参一致。",
                    "ffi_call：第 %d 个类型不是字符串", i);
                return imp_v_nil();
            }
            {
                size_t tl = imp_str_bytes(tv);
                const char *td = imp_str_data(tv);
                if (tl >= sizeof(tname)) tl = sizeof(tname) - 1;
                memcpy(tname, td, tl);
                tname[tl] = '\0';
            }
            tp = tname;
            br[i].kind = imp_ffi_arg_kind(tp);
            if (!br[i].kind) {
                set_rt_error(0, "FFIError", "E1099",
                    "不认识的参数类型名。",
                    "只用 int / int32 / int64 / bool / addr / ptr / void* / cstr / str / float / double / f64。",
                    "ffi_call：不认识的参数类型 \"%s\"", tp);
                return imp_v_nil();
            }
            if (br[i].kind == IMP_FFI_ARG_CSTR) {
                ImpV sv = to_str(v);
                br[i].s = imp_str_data(sv);
            } else if (br[i].kind == IMP_FFI_ARG_DOUBLE) {
                br[i].d = imp_v_as_double(v);
            } else {
                int64_t x = 0;
                if (!vm_to_i64(v, &x)) {
                    set_rt_error(0, "FFIError", "E1099",
                        "这个位置要整数或地址：FFI 只按整数寄存器传参。",
                        "句柄/地址用整数一路传；字符串位置在类型表里写 \"cstr\"。",
                        "ffi_call：第 %d 个参数不可转成整数", i);
                    return imp_v_nil();
                }
                br[i].i = x;
            }
        }
        {
            char rname[32];
            const char *rp = "int";
            if (!imp_v_is_nil(rt)) {
                size_t rl = imp_str_bytes(rt);
                const char *rd2 = imp_str_data(rt);
                if (rl >= sizeof(rname)) rl = sizeof(rname) - 1;
                memcpy(rname, rd2, rl);
                rname[rl] = '\0';
                rp = rname;
            }
            ret_kind = imp_ffi_ret_kind(rp);
        }

        if (!imp_ffi_call(imp_str_data(libv), imp_str_data(fnv), br, n, ret_kind,
                          &ri, &rd, &rs, err, (int)sizeof(err))) {
            {
                /* rs 指向库自己的内存：立刻复制，别留指针 */
                ImpV why = imp_str_new(err, strlen(err));
                set_rt_error(0, "FFIError", "E1099",
                    "FFI 调用被拒绝或失败：库不在白名单 / 符号不存在 / 签名不支持（详见下面的原因）。",
                    "库名写进 .impor/ffi_allow.json 的 allow 数组（按文件名匹配）；"
                    "符号名核对导出表；整数与浮点参数不要混用。",
                    "%s", imp_str_data(why));
            }
            return imp_v_nil();
        }
        if (ret_kind == IMP_FFI_RET_DOUBLE) return imp_v_double(rd);
        if (ret_kind == IMP_FFI_RET_CSTR) {
            if (!rs) return imp_str_new("", 0);
            return imp_str_new(rs, strlen(rs));
        }
        return imp_int_from_i64(ri);
    }
'@
$t = $t.Substring(0, $s) + $cases + $t.Substring($e)

WriteT $vm $t
Write-Output 'vm patched'

# --- 6) build.ps1 换源文件 ---
$bp = 'imporc_core\build.ps1'
$t2 = ReadT $bp
$t2 = $t2.Replace("'src/core/imp_sqlite_bridge.c'", "'src/core/imp_ffi.c'")
WriteT $bp $t2
Write-Output 'build.ps1 patched'
