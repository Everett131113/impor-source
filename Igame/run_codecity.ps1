$root = "C:\Users\41482\Desktop\Impor_Master_Files\Igame"
Set-Location $root
$py = "D:\编程软件\python3.11\python.exe"
$imp = "D:\ImporWork\impor471\Impor.py"
& $py -X utf8 $imp run "games\codecity\game.impor"
Write-Host ""
Write-Host "已退出，按回车关闭。"
Read-Host | Out-Null