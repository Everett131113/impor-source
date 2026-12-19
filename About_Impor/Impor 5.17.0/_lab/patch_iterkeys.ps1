# patch_iterkeys.ps1 —— for-in 取元素源按容器分派：字典转键列表（对齐自举侧 rt_iter_keys）
$ErrorActionPreference = 'Stop'
Set-Location 'C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0'

function Patch([string]$p, [string]$old, [string]$new) {
    $b = [IO.File]::ReadAllBytes($p)
    $bom = ($b[0] -eq 0xEF)
    $t = [IO.File]::ReadAllText($p)
    if (-not $t.Contains($old)) { throw "miss in ${p}: " + $old.Substring(0, [Math]::Min(70, $old.Length)) }
    [IO.File]::WriteAllText($p, $t.Replace($old, $new), (New-Object Text.UTF8Encoding($bom)))
}

# 1) 指令集
Patch 'imporc_core\src\core\imp_code.h' '    OP_COUNT
' @'
    OP_ITERKEYS,        /* for-in 的取元素源：字典 → 键列表（插入顺序），其它容器原样。
                         * 没有这条，`for k in d` 会走 d[0]（查整数键 0）→ 静默 nil。
                         * 语义与自举侧 rt_iter_keys 同口径。 */

    OP_COUNT
'@

# 2) 前端：compile_for 里插入
Patch 'imporc_core\src\core\imp_parse.c' @'
    seq_slot = (uint16_t)C->fs.maxlocals++;
    idx_slot = (uint16_t)C->fs.maxlocals++;
    compile_expr(C);
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
'@ @'
    seq_slot = (uint16_t)C->fs.maxlocals++;
    idx_slot = (uint16_t)C->fs.maxlocals++;
    compile_expr(C);
    imp_emit(chunk_of(C), OP_ITERKEYS, line);   /* 字典转键列表，其余容器原样 */
    imp_emit(chunk_of(C), OP_STORE_LOCAL, line);
'@

# 3) VM：computed goto 派发表
Patch 'imporc_core\src\core\imp_vm.c' '        tab[OP_SLICE] = &&L_SLICE;' @'
        tab[OP_SLICE] = &&L_SLICE;
        tab[OP_ITERKEYS] = &&L_ITERKEYS;
'@

# 4) VM：switch 派发表
Patch 'imporc_core\src\core\imp_vm.c' '    case OP_SLICE: goto L_SLICE;' @'
    case OP_SLICE: goto L_SLICE;
    case OP_ITERKEYS: goto L_ITERKEYS;
'@

# 5) VM：标签实现（放在 L_SLICE 之后）
Patch 'imporc_core\src\core\imp_vm.c' @'
L_STORE_SUBSCR: {
    ImpV val = POP(), key = POP(), obj = POP();
'@ @'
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

L_STORE_SUBSCR: {
    ImpV val = POP(), key = POP(), obj = POP();
'@

Write-Output 'patch done'
