# sign_artifact.ps1 —— 给交付产物签 Authenticode 签名，并生成验收材料
# ---------------------------------------------------------------------------
# 用法：
#   pwsh -File tools\sign_artifact.ps1 -Artifact apps\modbus_poll\modbus_poll.exe
#   pwsh -File tools\sign_artifact.ps1 -Artifact x.exe -TimestampServer http://timestamp.digicert.com
#   pwsh -File tools\sign_artifact.ps1 -Artifact x.exe -DryRun
#
# 做什么：
#   1. 从证书库找 Impor 的自签代码签名证书（没有就直接报错，让你先跑 new_codesign_cert.ps1）
#   2. 签名（默认 SHA-256）
#   3. 写出 <产物>.sha256 清单（**签名之后**的哈希）
#   4. 写出 SIGNATURE.txt：指纹、哈希、校验命令、会看到什么提示
#
# 一条重要顺序：签名必须最后一步。
# 签完再改文件（哪怕只是重新 build）签名立刻失效，Get-AuthenticodeSignature
# 会返回 HashMismatch。所以哈希清单也是在签名之后算的。
#
# 关于时间戳：加了时间戳，证书过期后签名仍然有效（证明"签的时候证书还有效"）。
# 不加也能签，但证书一到期，所有旧产物的签名都失效。有网就加上。
# ---------------------------------------------------------------------------

param(
    [Parameter(Mandatory)][string]$Artifact,
    [string]$Thumbprint = "",
    [string]$TimestampServer = "",
    [string]$Note = "",
    [switch]$DryRun
)

$ErrorActionPreference = 'Stop'

function Line($k, $v) { Write-Host ("  {0,-14}{1}" -f $k, $v) }

if (-not (Test-Path -LiteralPath $Artifact)) {
    Write-Host "找不到文件：$Artifact"
    exit 1
}

# ---- 1. 找证书 ----
if ($Thumbprint) {
    $cert = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert |
            Where-Object { $_.Thumbprint -eq ($Thumbprint -replace '\s','').ToUpperInvariant() } |
            Select-Object -First 1
} else {
    # 同名多张时取到期最晚的，避免拿一张快过期的去签
    $cert = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert -ErrorAction SilentlyContinue |
            Where-Object { $_.Subject -like "*Impor Lang*" } |
            Sort-Object NotAfter -Descending | Select-Object -First 1
}

if (-not $cert) {
    Write-Host "证书库里没有 Impor 的代码签名证书。"
    Write-Host "先跑：pwsh -File tools\new_codesign_cert.ps1"
    exit 1
}

Write-Host "签名：$([IO.Path]::GetFileName($Artifact))"
Line "证书主题" $cert.Subject
Line "证书指纹" $cert.Thumbprint
Line "证书到期" $cert.NotAfter
Line "哈希算法" "SHA-256"
Line "时间戳" $(if ($TimestampServer) { $TimestampServer } else { "不加（证书过期后签名会失效）" })

if ($cert.NotAfter -lt (Get-Date).AddDays(60)) {
    Write-Host "  ! 证书不到 60 天就到期了，考虑先 renewal 再签。"
}

if ($DryRun) {
    Write-Host ""
    Write-Host "-DryRun：不写入，到此为止。"
    exit 0
}

# ---- 2. 签名 ----
$signArgs = @{
    FilePath      = $Artifact
    Certificate   = $cert
    HashAlgorithm = 'SHA256'
}
if ($TimestampServer) { $signArgs.TimestampServer = $TimestampServer }

try {
    $sig = Set-AuthenticodeSignature @signArgs -ErrorAction Stop
} catch {
    Write-Host "签名失败：$($_.Exception.Message)"
    exit 1
}

Write-Host ""
Write-Host "签名结果："
Line "Status" ([string]$sig.Status)
Line "Message" ([string]$sig.StatusMessage)
if ($sig.SignerCertificate) {
    Line "签名者" ([string]$sig.SignerCertificate.Subject)
}

# 自签名必然不是 Valid，这是预期；真正的判断交给 verify_artifact.ps1
if ([string]$sig.Status -eq 'Valid') {
    Write-Host "  （这台机器信任了这张证书，所以状态是 Valid）"
} elseif ([string]$sig.SignerCertificate -and [string]$sig.Status -ne 'HashMismatch') {
    Write-Host "  （证书自签、不在信任链里，状态不是 Valid 是正常的）"
} else {
    Write-Host "  ! 签名状态异常，交付前请用 verify_artifact.ps1 复查。"
}

# ---- 3. 哈希清单：签名之后再算 ----
$file = Get-Item -LiteralPath $Artifact
$sha = (Get-FileHash -LiteralPath $Artifact -Algorithm SHA256).Hash
$shaPath = "$Artifact.sha256"
$shaLine = "$sha  $($file.Name)"
[IO.File]::WriteAllText($shaPath, $shaLine + "`n", (New-Object System.Text.UTF8Encoding($false)))

# ---- 4. SIGNATURE.txt ----
$sigTxt = @"
产物      : $($file.Name)
大小      : $($file.Length) 字节
SHA-256   : $sha
签名方式  : 自签名代码签名证书（Authenticode / SHA-256）
证书主题  : $($cert.Subject)
证书指纹  : $($cert.Thumbprint)
证书到期  : $($cert.NotAfter.ToString('yyyy-MM-dd'))
时间戳    : $(if ($TimestampServer) { $TimestampServer } else { '无（证书到期后签名即失效）' })
生成时间  : $(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')
$(if ($Note) { "备注      : $Note`n" })
校验方法
--------
1) 哈希（不依赖任何证书，最可靠）：
     powershell -c "(Get-FileHash '$($file.Name)' -Algorithm SHA256).Hash"
   应与上面的 SHA-256 完全一致。

2) 签名状态：
     powershell -c "Get-AuthenticodeSignature '$($file.Name)' | Format-List Status,SignerCertificate"
   Status 很可能不是 Valid，而是 UnknownError，提示"证书链在不受信任的根证书终止"。
   这是**预期的**：证书是我们自己签的，没花钱买商业证书。
   请改看 SignerCertificate.Thumbprint 是否等于上面的证书指纹。

3) 本仓库的完整验收脚本：
     pwsh -File tools\verify_artifact.ps1 -Artifact '$($file.Name)' -ExpectedThumbprint $($cert.Thumbprint)

会看到什么
----------
双击这个 exe，Windows 可能仍然弹"未知发布者"或"Windows 已保护你的电脑"。
自签名证书消不掉这一屏，只有购买商业代码签名证书（OV/EV）才行。
签名在这里的作用是：证明这个文件从签出到现在没有被改过，并且签名者是
上面那个证书指纹对应的私钥持有者。请以 SHA-256 和证书指纹核对来源，
不要以"有没有蓝色警告框"判断文件是否可信。
"@
$sigTxtPath = Join-Path $file.DirectoryName "SIGNATURE.txt"
[IO.File]::WriteAllText($sigTxtPath, $sigTxt + "`n", (New-Object System.Text.UTF8Encoding($false)))

Write-Host ""
Write-Host "已写出："
Line "哈希清单" $shaPath
Line "验收说明" $sigTxtPath
Write-Host ""
Write-Host "自检一遍："
& (Join-Path $PSScriptRoot "verify_artifact.ps1") -Artifact $Artifact -ExpectedThumbprint $cert.Thumbprint
