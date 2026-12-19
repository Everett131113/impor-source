$ErrorActionPreference = 'Stop'
$subject = "CN=Impor Lang, O=Everett131113, C=CN"
$rsa = [System.Security.Cryptography.RSA]::Create(2048)
$req = [System.Security.Cryptography.X509Certificates.CertificateRequest]::new(
    $subject, $rsa,
    [System.Security.Cryptography.HashAlgorithmName]::SHA256,
    [System.Security.Cryptography.RSASignaturePadding]::Pkcs1)

$eku = [System.Security.Cryptography.OidCollection]::new()
[void]$eku.Add([System.Security.Cryptography.Oid]::new("1.3.6.1.5.5.7.3.3"))
$req.CertificateExtensions.Add([System.Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension]::new($eku, $false))
$req.CertificateExtensions.Add([System.Security.Cryptography.X509Certificates.X509KeyUsageExtension]::new(
    [System.Security.Cryptography.X509Certificates.X509KeyUsageFlags]::DigitalSignature, $false))

$tmp = $req.CreateSelfSigned([DateTimeOffset]::Now.AddDays(-1), [DateTimeOffset]::Now.AddYears(3))
$pfxBytes = $tmp.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Pfx, "tmp")
$flags = [System.Security.Cryptography.X509Certificates.X509KeyStorageFlags]"PersistKeySet, UserKeySet, Exportable"
$cert = [System.Security.Cryptography.X509Certificates.X509Certificate2]::new($pfxBytes, "tmp", $flags)

$store = [System.Security.Cryptography.X509Certificates.X509Store]::new("My", "CurrentUser")
$store.Open("ReadWrite")
$store.Add($cert)
$store.Close()

Write-Output "THUMB=$($cert.Thumbprint)"
Write-Output "SUBJ=$($cert.Subject)"
Write-Output "NOTAFTER=$($cert.NotAfter)"
Write-Output "HASPRIV=$($cert.HasPrivateKey)"