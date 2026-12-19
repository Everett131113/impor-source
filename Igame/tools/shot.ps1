Add-Type -AssemblyName System.Drawing
Add-Type @"
using System; using System.Runtime.InteropServices; using System.Text;
public class Ws {
  delegate bool CB(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumWindows(CB cb, IntPtr l);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowTextW(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  public struct RECT { public int L, T, R, B; }
  public static IntPtr Find(string part) {
    IntPtr found = IntPtr.Zero;
    CB cb = (h, l) => { var t = new StringBuilder(256); GetWindowTextW(h, t, 256); if (t.Length > 0 && t.ToString().Contains(part)) { found = h; return false; } return true; };
    EnumWindows(cb, IntPtr.Zero); GC.KeepAlive(cb);
    return found;
  }
}
"@
[Ws]::SetProcessDPIAware() | Out-Null

$script = $args[0]
$title = $args[1]
$outName = $args[2]
$pyexe = 'D:\编程软件\python3.11\python.exe'
$py = 'C:\Users\41482\Desktop\Impor_Master_Files\About_Impor\Impor 5.17.0\Impor.py'
$root = 'C:\Users\41482\Desktop\Impor_Master_Files\Igame'
$p = $null
if ($script.EndsWith('.py')) {
    # 编译产物（Impor compile 出来的 .py）直接用 Python 跑；库也要编译才有意义
    $env:IMPOR_COMPILED = '1'
    $p = Start-Process -FilePath $pyexe -ArgumentList ('-X utf8 "' + $script + '"') -WorkingDirectory $root -PassThru
    Remove-Item Env:\IMPOR_COMPILED
} else {
    $p = Start-Process -FilePath $pyexe -ArgumentList ('-X utf8 "' + $py + '" run "' + $script + '"') -WorkingDirectory $root -PassThru
}
Start-Sleep -Seconds 4
$h = [Ws]::Find($title)
if ($h -eq [IntPtr]::Zero) { 'NO WINDOW'; Stop-Process -Id $p.Id -Force; exit 1 }
[Ws]::ShowWindow($h, 9) | Out-Null
[Ws]::SetWindowPos($h, [IntPtr](-1), 40, 20, 0, 0, 0x0041) | Out-Null
[Ws]::SetForegroundWindow($h) | Out-Null
Start-Sleep -Milliseconds 1500
$r = New-Object Ws+RECT
[Ws]::GetWindowRect($h, [ref]$r) | Out-Null
$w = $r.R - $r.L; $hh = $r.B - $r.T
"rect $($r.L),$($r.T) ${w}x${hh}"
$bmp = New-Object System.Drawing.Bitmap $w, $hh
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.CopyFromScreen($r.L, $r.T, 0, 0, (New-Object System.Drawing.Size($w, $hh)))
$out = Join-Path $root ('screenshots\' + $outName)
$bmp.Save($out, [System.Drawing.Imaging.ImageFormat]::Png)
$g.Dispose(); $bmp.Dispose()
"saved $out"
Start-Sleep -Milliseconds 300
Stop-Process -Id $p.Id -Force
'stopped'