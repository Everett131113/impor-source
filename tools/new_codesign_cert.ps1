# new_codesign_cert.ps1 —— 生成 Impor 的自签名代码签名证书
# ---------------------------------------------------------------------------
# 为什么不用 New-SelfSignedCertificate：
#   本机（Windows 11 + pwsh 7.6 / powershell 5.1 都试过）会直接失败：
#     CertEnroll::CX509Enrollment::_CreateRequest: 提供程序类型未被定义。
#     0x80090017 (-2146893801 NTE_PROV_TYPE_NOT_DEF)
#   这是系统缺 CertEnroll 需要的加密服务提供程序，不是参数写错。
#   所以这里改成纯 .NET 的 CertificateRequest 生成，不碰 CertEnroll COM，
#   在同样的机器上直接成功（2026-12-16 实测）。
#
# 用法：
#   pwsh -File tools\new_codesign_cert.ps1                       # 复用已有证书，没有就建
#   pwsh -File tools\new_codesign_cert.ps1 -Force                # 强制重建
#   pwsh -File tools\new_codesign_cert.ps1 -OutDir dist -PfxPassword "自己定"
#
# 产出：
#   证书装进 Cert:\CurrentUser\My（当前用户，不需要管理员）
#   <OutDir>\impor-codesign.cer   公钥，给客户核对指纹用，可以随便发
#   <OutDir>\impor-codesign.pfx   私钥，绝对不要发出去、不要提交进 git
# ---------------------------------------------------------------------------

param(
    [string]$Subject = "CN=Impor Lang, O=Everett131113, C=CN",
    [int]$Years = 3,
    [string]$OutDir = ".",
    [string]$PfxPassword,
    [switch]$Force
)

$ErrorActionPreference = 'Stop'

function Write-Step($msg) { Write-Host "  $msg" }

# ---- 已经有一张同主题的有效证书就直接复用，避免每跑一次多一张 ----
if (-not $Force) {
    $existing = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert -ErrorAction SilentlyContinue |
                Where-Object { $_.Subject -eq $Subject -and $_.NotAfter -gt (Get-Date).AddDays(30) } |
                Select-Object -First 1
    if ($existing) {
        Write-Host "复用已有证书："
        Write-Step "主题 $($existing.Subject)"
        Write-Step "指纹 $($existing.Thumbprint)"
        Write-Step "到期 $($existing.NotAfter)"
        Write-Host ""
        Write-Host "要重新生成请加 -Force（旧证书不会自动吊销，需手工清理）。"
        return
    }
}

Write-Host "生成自签名代码签名证书（纯 .NET，不依赖 CertEnroll）"

# ---- 1. 建证书请求：RSA 2048 + SHA-256，扩展里挂 Code Signing EKU ----
$rsa = [System.Security.Cryptography.RSA]::Create(2048)
$req = [System.Security.Cryptography.X509Certificates.CertificateRequest]::new(
    $Subject,
    $rsa,
    [System.Security.Cryptography.HashAlgorithmName]::SHA256,
    [System.Security.Cryptography.RSASignaturePadding]::Pkcs1)

# 1.3.6.1.5.5.7.3.3 = Code Signing，没有这个 EKU，证书不能用来签 exe
$eku = [System.Security.Cryptography.OidCollection]::new()
[void]$eku.Add([System.Security.Cryptography.Oid]::new("1.3.6.1.5.5.7.3.3"))
$req.CertificateExtensions.Add(
    [System.Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]::new($eku, $false))
$req.CertificateExtensions.Add(
    [System.Security.Cryptography.X509Certificates.X509KeyUsageExtension]::new(
        [System.Security.Cryptography.X509Certificates.X509KeyUsageFlags]::DigitalSignature, $false))

# ---- 2. 自签（开始时间往前挪一天，免得时钟稍有偏差就被判未生效）----
$tmp = $req.CreateSelfSigned(
    [DateTimeOffset]::Now.AddDays(-1),
    [DateTimeOffset]::Now.AddYears($Years))

# ---- 3. 过一遍 PFX 再导入，让私钥真的落进用户的密钥容器 ----
# 直接用 CreateSelfSigned 的返回对象的话，私钥只在内存里，
# 一旦进程退出再 Get-ChildItem 就只剩公钥，签名时会报"找不到私钥"。
$pfxBytes = $tmp.Export(
    [System.Security.Cryptography.X509Certificates.X509ContentType]::Pfx, "tmp")
$flags = [System.Security.Cryptography.X509Certificates.X509KeyStorageFlags]"PersistKeySet, UserKeySet, Exportable"
$cert = [System.Security.Cryptography.X509Certificates.X509Certificate2]::new($pfxBytes, "tmp", $flags)

# ---- 4. 装进当前用户的个人证书库 ----
$store = [System.Security.Cryptography.X509Certificates.X509Store]::new("My", "CurrentUser")
$store.Open("ReadWrite")
$store.Add($cert)
$store.Close()

# ---- 5. 导出公钥（.cer）和私钥（.pfx）----
if (-not (Test-Path -LiteralPath $OutDir)) {
    New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
}
$cerPath = Join-Path $OutDir "impor-codesign.cer"
$cerBytes = $cert.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert)
[IO.File]::WriteAllBytes((Resolve-Path -LiteralPath $OutDir).Path + "\impor-codesign.cer", $cerBytes)

$generatedPwd = $false
if (-not $PfxPassword) {
    # 随机口令，只打印一次。丢了私钥就导不出来，重要。
    $PfxPassword = -join ((48..57) + (65..90) + (97..122) | Get-Random -Count 20 | ForEach-Object { [char]$_ })
    $generatedPwd = $true
}
$secure = ConvertTo-SecureString -String $PfxPassword -Force -AsPlainText
$pfxPath = Join-Path (Resolve-Path -LiteralPath $OutDir).Path "impor-codesign.pfx"
Export-PfxCertificate -Cert $cert -FilePath $pfxPath -Password $secure | Out-Null

Write-Host ""
Write-Host "完成："
Write-Step "主题   $($cert.Subject)"
Write-Step "指纹   $($cert.Thumbprint)"
Write-Step "到期   $($cert.NotAfter)"
Write-Step "私钥   $($cert.HasPrivateKey)"
Write-Step "公钥   $cerPath"
Write-Step "私钥   $pfxPath"
Write-Host ""
Write-Host "请记下指纹，交付文档里要写：$($cert.Thumbprint)"
if ($generatedPwd) {
    Write-Host "PFX 密码（只显示这一次）：$PfxPassword"
    Write-Host "丢了就导不出私钥，换机器前一定先备份 .pfx。"
}
Write-Host ""
Write-Host "注意：.pfx 是私钥，不要提交进 git，不要放进发布包。"
Write-Host "发布前自查：Get-ChildItem -Recurse -Include *.pfx | Select-Object FullName"
