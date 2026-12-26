# 注册/注销 .impor 文件关联（仅当前用户，HKCU，不动系统级 HKCR）
# 用法：
#   pwsh -File tools\register-impor-filetype.ps1              # 安装关联 + 图标
#   pwsh -File tools\register-impor-filetype.ps1 -Uninstall    # 撤销
param([switch]$Uninstall)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$ico  = Join-Path $root 'impor-lang.ico'
$gui  = Join-Path $root 'ImporStudio.exe'      # Python/Tk 编辑器（经 Impor.exe → pythonw）
$cli  = Join-Path $root 'impor_native.exe'
$prog = 'Impor.Source'
$ext  = 'Registry::HKEY_CURRENT_USER\Software\Classes\.impor'
$cls  = "Registry::HKEY_CURRENT_USER\Software\Classes\$prog"

if ($Uninstall) {
    foreach ($k in @($ext, $cls)) {
        if (Test-Path $k) { Remove-Item -Path $k -Recurse -Force; "已删除 $k" }
    }
    & ie4uinit.exe -show 2>$null
    "已撤销 .impor 关联。"
    return
}

if (-not (Test-Path -LiteralPath $ico)) { throw "缺少图标文件：$ico" }

New-Item -Path $ext -Force | Out-Null
Set-ItemProperty -Path $ext -Name '(default)' -Value $prog
Set-ItemProperty -Path $ext -Name 'Content Type' -Value 'text/plain'
Set-ItemProperty -Path $ext -Name 'PerceivedType' -Value 'text'
New-Item -Path "$ext\OpenWithProgids" -Force | Out-Null
New-ItemProperty -Path "$ext\OpenWithProgids" -Name $prog -PropertyType None -Value ([byte[]]@()) -Force | Out-Null

New-Item -Path $cls -Force | Out-Null
Set-ItemProperty -Path $cls -Name '(default)' -Value 'Impor 源文件'
New-Item -Path "$cls\DefaultIcon" -Force | Out-Null
Set-ItemProperty -Path "$cls\DefaultIcon" -Name '(default)' -Value "$ico,0"

foreach ($verb in @(@{n='open';   c="`"$cli`" editor `"%1`""; d='用 Impor 编辑器打开'},
                    @{n='studio'; c="`"$gui`" `"%1`"";         d='用 Impor Studio（图形界面）打开'},
                    @{n='run';    c="`"$cli`" run `"%1`"";      d='运行这个 .impor'})) {
    $kp = "$cls\shell\$($verb.n)"
    New-Item -Path $kp -Force | Out-Null
    Set-ItemProperty -Path $kp -Name '(default)' -Value $verb.d
    New-Item -Path "$kp\command" -Force | Out-Null
    Set-ItemProperty -Path "$kp\command" -Name '(default)' -Value $verb.c
}

# 让资源管理器立刻刷新图标缓存
& ie4uinit.exe -show 2>$null
Write-Host "已注册 .impor → $prog"
Write-Host "  图标      : $ico,0"
Write-Host "  双击/打开 : $cli editor （载入该文件）"
Write-Host "  右键 Studio: $gui （图形界面，不载入文件）"
Write-Host "  右键 运行 : $cli run"
