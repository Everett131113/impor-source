# patch_iterkeys2.ps1 —— 用 IndexOf 定位插入（不依赖行尾），加 OP_ITERKEYS
$ErrorActionPreference = 'Stop'
Set-Location 'C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0'

function ReadText([string]$p) {
    $b = [IO.File]::ReadAllBytes($p)
    $script:bom = ($b[0] -eq 0xEF)
    return [IO.File]::ReadAllText($p)
}
function WriteText([string]$p, [string]$t) {
    [IO.File]::WriteAllText($p, $t, (New-Object Text.UTF8Encoding($script:bom)))
}
function Crlf([string]$s) { return ($s -replace "`r`n", "`n") -replace "`n", "`r`n" }

# ---- 1) imp_code.h：OP_COUNT 前插入 ----
$p = 'imporc_core\src\core\imp_code.h'
$t = ReadText $p
$anchor = "    OP_COUNT"
$i = $t.IndexOf($anchor)
if ($i -lt 0) { throw 'code.h anchor miss' }
if ($t.Contains('OP_ITERKEYS')) { Write-Output 'code.h already patched' } else {
    $ins = Crlf @'
    OP_ITERKEYS,        /* for-in 的取元素源：字典 → 键列表（插入顺序），其它容器原样。
                         * 没有这条，`for k in d` 会走 d[0]（查整数键 0）→ 静默 nil。
                         * 语义与自举侧 rt_iter_keys 同口径。 */

'@
    $t = $t.Substring(0, $i) + $ins + $t.Substring($i)
    WriteText $p $t
    Write-Output 'code.h patched'
}

# ---- 2) imp_parse.c：compile_for 里 compile_expr(C); 之后插入 ----
$p = 'imporc_core\src\core\imp_parse.c'
$t = ReadText $p
if ($t.Contains('OP_ITERKEYS')) { Write-Output 'parse.c already patched' } else {
    $fn = $t.IndexOf('static void compile_for(Comp *C)')
    if ($fn -lt 0) { throw 'compile_for miss' }
    $anchor = "    compile_expr(C);"
    $i = $t.IndexOf($anchor, $fn)
    if ($i -lt 0) { throw 'parse.c anchor miss' }
    $ins = Crlf "`r`n    imp_emit(chunk_of(C), OP_ITERKEYS, line);   /* 字典转键列表，其余容器原样 */"
    $j = $i + $anchor.Length
    $t = $t.Substring(0, $j) + $ins + $t.Substring($j)
    WriteText $p $t
    Write-Output 'parse.c patched'
}

# ---- 3) imp_vm.c：派发表两处 + 标签一处 ----
$p = 'imporc_core\src\core\imp_vm.c'
$t = ReadText $p
if ($t.Contains('OP_ITERKEYS')) { Write-Output 'vm.c already patched' } else {
    $a1 = '        tab[OP_SLICE] = &&L_SLICE;'
    $i1 = $t.IndexOf($a1)
    if ($i1 -lt 0) { throw 'vm tab anchor miss' }
    $t = $t.Substring(0, $i1 + $a1.Length) + (Crlf "`r`n        tab[OP_ITERKEYS] = &&L_ITERKEYS;") + $t.Substring($i1 + $a1.Length)

    $a2 = '    case OP_SLICE: goto L_SLICE;'
    $i2 = $t.IndexOf($a2)
    if ($i2 -lt 0) { throw 'vm switch anchor miss' }
    $t = $t.Substring(0, $i2 + $a2.Length) + (Crlf "`r`n    case OP_ITERKEYS: goto L_ITERKEYS;") + $t.Substring($i2 + $a2.Length)

    $a3 = "L_STORE_SUBSCR: {"
    $i3 = $t.IndexOf($a3)
    if ($i3 -lt 0) { throw 'vm label anchor miss' }
    $body = Crlf @'
L_ITERKEYS: {
    /* for-in 的取元素源。字典 → 键列表（插入顺序，与自举侧 rt_iter_keys 一致）；
     * 列表 / 字符串 / 集合原样交给后面的长度与下标。 */
    ImpV c = TOP();
    if (imp_v_is_ptr(c) && imp_obj_type(c) == IMP_OT_DICT) {
        ImpDictO *D = (ImpDictO *)imp_v_as_ptr(c);
        ImpV out = imp_list_obj_new(8);
        size_t cursor = 0, klen;
        const char *k;
        int64_t val;
        if (D) {
            while (imp_dict_iter(&D->d, &cursor, &k, &klen, &val))
                imp_list_obj_push(out, imp_str_new(k, klen));
        }
        TOP() = out;
    }
    NEXT();
}

'@
    $t = $t.Substring(0, $i3) + $body + $t.Substring($i3)
    WriteText $p $t
    Write-Output 'vm.c patched'
}
