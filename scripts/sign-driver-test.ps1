param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [string]$Subject = "CN=RadianForgeLabs Test Signing (RFL AudioLink)"
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$PkgDir = Join-Path $RepoRoot "build\driver\$Configuration\x64\package"
$SysPath = Join-Path $PkgDir "RflAudioLinkVad.sys"
$CatPath = Join-Path $PkgDir "rflaudiolinkvad.cat"
$CerPath = Join-Path $PkgDir "RflAudioLinkTest.cer"
$SignTool = "${env:ProgramFiles(x86)}\Windows Kits\10\bin\10.0.26100.0\x64\signtool.exe"

if (-not (Test-Path $SysPath)) { throw "Driver binary not found: $SysPath. Run build-driver.ps1 first." }
if (-not (Test-Path $CatPath)) { throw "Catalog file not found: $CatPath. Run build-driver.ps1 first." }
if (-not (Test-Path $SignTool)) { throw "signtool.exe not found at $SignTool" }

# Reuse existing dev test cert in CurrentUser\My if valid; otherwise create one.
$cert = Get-ChildItem Cert:\CurrentUser\My -CodeSigningCert |
    Where-Object { $_.Subject -eq $Subject -and $_.NotAfter -gt (Get-Date).AddDays(7) } |
    Sort-Object NotAfter -Descending |
    Select-Object -First 1

if (-not $cert) {
    Write-Host "==> Creating self-signed development code-signing certificate..." -ForegroundColor Cyan
    $cert = New-SelfSignedCertificate `
        -Type CodeSigningCert `
        -Subject $Subject `
        -CertStoreLocation "Cert:\CurrentUser\My" `
        -KeyAlgorithm RSA `
        -KeyLength 2048 `
        -HashAlgorithm SHA256 `
        -NotAfter (Get-Date).AddYears(2)
}

Export-Certificate -Cert $cert -FilePath $CerPath -Force | Out-Null

Write-Host "==> Signing RflAudioLinkVad.sys and rflaudiolinkvad.cat (SHA-256)..." -ForegroundColor Cyan
& $SignTool sign /v /fd sha256 /sha1 $cert.Thumbprint $SysPath
if ($LASTEXITCODE -ne 0) { throw "signtool failed for $SysPath" }

& $SignTool sign /v /fd sha256 /sha1 $cert.Thumbprint $CatPath
if ($LASTEXITCODE -ne 0) { throw "signtool failed for $CatPath" }

Write-Host "==> Test-signed driver package ready:" -ForegroundColor Green
Write-Host "    Thumbprint: $($cert.Thumbprint)"
Write-Host "    Cert file:  $CerPath"
Get-AuthenticodeSignature $SysPath, $CatPath | Select-Object Path, Status, @{N='Signer';E={$_.SignerCertificate.Subject}} | Format-Table -AutoSize
