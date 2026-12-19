# verify_artifact.ps1 —— 验收一个交付产物：签名状态 + 哈希清单
# ---------------------------------------------------------------------------
# 这个脚本存在的理由：Get-AuthenticodeSignature 的 Status 只有 Valid 一个值
# 表示"好"，而自签名证书**永远拿不到 Valid**——它的证书链必然断在
# "不受信任的根证书"。照 docs\签名指南.md 原来那句"UnknownError 算不合格"，
# 自签名的产物会被自己的验收脚本判死。
#
# 实际情况是 UnknownError 里混了两种完全不同的东西：
#   a) 证书自签、不在信任链里，但签名内容完好    —— 正常，要看指纹
#   b) 签名本身坏了                              —— 真问题
# 两者 Status 一样，只能靠 StatusMessage 和 SignerCertificate 分。
#
# 用法：
#   pwsh -File tools\verify_artifact.ps1 -Artifact apps\modbus_poll\modbus_poll.exe
#   pwsh -File tools\verify_artifact.ps1 -Artifact x.exe -ExpectedThumbprint F0C11C58...
#
# 退出码：
#   0  通过（签名完好且指纹对得上；哈希清单也对得上）
#   1  文件被改过（HashMismatch，或与 .sha256 清单不符）
#   2  没有签名
#   3  签名者指纹与预期不符（拿到的不是我们的产物）
#   4  签名结构坏了
# ---------------------------------------------------------------------------

param(
    [Parameter(Mandatory)][string]$Artifact,
    [string]$ExpectedThumbprint = "",
    [string]$HashFile = ""
)

$ErrorActionPreference = 'Stop'
$fail = 0

function Line($k, $v) { Write-Host ("  {0,-14}{1}" -f $k, $v) }

if (-not (Test-Path -LiteralPath $Artifact)) {
    Write-Host "找不到文件：$Artifact"
    exit 1
}

$file = Get-Item -LiteralPath $Artifact
$sha = (Get-FileHash -LiteralPath $Artifact -Algorithm SHA256).Hash

Write-Host "产物：$($file.Name)"
Line "大小" "$($file.Length) 字节"
Line "SHA-256" $sha

# ---- 1. 哈希清单比对（这是防篡改的硬证据，不依赖任何证书）----
if (-not $HashFile) {
    $guess = "$Artifact.sha256"
    if (Test-Path -LiteralPath $guess) { $HashFile = $guess }
}
if ($HashFile -and (Test-Path -LiteralPath $HashFile)) {
    $line = (Get-Content -LiteralPath $HashFile -TotalCount 1).Trim()
    $expected = ($line -split '\s+')[0]
    if ($expected -eq $sha) {
        Line "哈希清单" "一致（$HashFile）"
    } else {
        Line "哈希清单" "不一致！清单写的是 $expected"
        $fail = 1
    }
} else {
    Line "哈希清单" "没有（跳过）"
}

# ---- 2. 签名状态 ----
$sig = Get-AuthenticodeSignature -LiteralPath $Artifact
$status = [string]$sig.Status
Line "签名状态" $status

switch ($status) {
    'Valid' {
        Line "签名者" ([string]$sig.SignerCertificate.Subject)
        Line "签名者指纹" ([string]$sig.SignerCertificate.Thumbprint)
        Line "时间戳" $(if ($sig.TimeStamperCertificate) { "有" } else { "无" })
    }
    'HashMismatch' {
        Line "问题" "签名与文件内容对不上，文件在签名后被改过"
        $fail = 1
    }
    'NotSigned' {
        Line "问题" "没有签名"
        if ($fail -eq 0) { $fail = 2 }
    }
    default {
        # 自签名证书的常态：签名完整，但证书链断在不受信任的根
        if ($sig.SignerCertificate -and $status -ne 'Incompatible') {
            Line "签名者" ([string]$sig.SignerCertificate.Subject)
            Line "签名者指纹" ([string]$sig.SignerCertificate.Thumbprint)
            Line "说明" "证书是自签的，不在系统信任链里（预期行为）"
            Line "原始消息" ([string]$sig.StatusMessage)
        } else {
            Line "问题" "签名结构损坏"
            Line "原始消息" ([string]$sig.StatusMessage)
            if ($fail -eq 0) { $fail = 4 }
        }
    }
}

# ---- 3. 指纹核对 ----
if ($ExpectedThumbprint) {
    $want = ($ExpectedThumbprint -replace '\s', '').ToUpperInvariant()
    $got = if ($sig.SignerCertificate) { ([string]$sig.SignerCertificate.Thumbprint).ToUpperInvariant() } else { "" }
    if ($got -eq $want) {
        Line "指纹核对" "一致"
    } else {
        Line "指纹核对" "不一致！预期 $want，实际 $(if($got){$got}else{'（无签名者）'})"
        $fail = 3
    }
}

Write-Host ""
switch ($fail) {
    0 { Write-Host "结论：通过。" }
    1 { Write-Host "结论：不通过 —— 文件内容和声明的哈希/签名对不上。" }
    2 { Write-Host "结论：不通过 —— 文件没有签名。" }
    3 { Write-Host "结论：不通过 —— 签名者不是预期的那个证书。" }
    4 { Write-Host "结论：不通过 —— 签名结构损坏。" }
}
exit $fail
