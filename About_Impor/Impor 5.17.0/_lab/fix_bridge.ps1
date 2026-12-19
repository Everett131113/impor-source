# fix_bridge.ps1 —— call_builtin 里不能用 VM_LINE / goto vm_error，就地改成 set_rt_error(0,…) + return nil
$ErrorActionPreference = 'Stop'
Set-Location 'C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0'
$p = 'imporc_core\src\core\imp_vm.c'
$b = [IO.File]::ReadAllBytes($p)
$bom = ($b[0] -eq 0xEF)
$t = [IO.File]::ReadAllText($p)

$s = $t.IndexOf('    case BI_FFI_ALLOC: {')
$e = $t.IndexOf('    case BI_ARGS: {')
if ($s -lt 0 -or $e -lt 0) { throw 'segment not found' }
$seg = $t.Substring($s, $e - $s)

$seg = $seg.Replace("            g_line = VM_LINE();`r`n", '')
$seg = $seg.Replace("            g_line = VM_LINE();`n", '')
$seg = $seg.Replace('set_rt_error(g_line,', 'set_rt_error(0,')
$seg = $seg.Replace('goto vm_error;', 'return imp_v_nil();')

$t = $t.Substring(0, $s) + $seg + $t.Substring($e)
[IO.File]::WriteAllText($p, $t, (New-Object Text.UTF8Encoding($bom)))
Write-Output 'fixed'
