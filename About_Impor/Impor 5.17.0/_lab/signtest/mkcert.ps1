$cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject "CN=Impor Lang, O=Everett131113, C=CN" -KeyUsage DigitalSignature -KeyExportPolicy Exportable -FriendlyName "Impor codesign self-signed" -CertStoreLocation "Cert:\CurrentUser\My" -NotAfter (Get-Date).AddYears(3)
Write-Output "THUMB=$($cert.Thumbprint)"
Write-Output "SUBJ=$($cert.Subject)"
Write-Output "NOTAFTER=$($cert.NotAfter)"