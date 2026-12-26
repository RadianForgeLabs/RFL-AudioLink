param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [switch]$Force
)

$ErrorActionPreference = "Stop"

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    throw "Run this script from an elevated (Administrator) PowerShell prompt."
}

$RepoRoot = Split-Path -Parent $PSScriptRoot
$PkgDir = Join-Path $RepoRoot "build\driver\$Configuration\x64\package"
$InfPath = Join-Path $PkgDir "RflAudioLinkVad.inf"
$CerPath = Join-Path $PkgDir "RflAudioLinkTest.cer"
$DevCon = "${env:ProgramFiles(x86)}\Windows Kits\10\Tools\10.0.26100.0\x64\devcon.exe"

if (-not (Test-Path $InfPath)) { throw "INF not found: $InfPath. Run build-driver.ps1 first." }
if (-not (Test-Path $CerPath)) { throw "Test certificate not found: $CerPath. Run sign-driver-test.ps1 first." }
if (-not (Test-Path $DevCon)) { throw "devcon.exe not found at $DevCon" }

$bcd = bcdedit /enum '{current}' 2>&1 | Out-String
$testSigningOn = ($bcd -match 'testsigning\s+Yes')
if (-not $testSigningOn -and -not $Force) {
    Write-Warning "Windows Test Signing Mode is currently OFF."
    Write-Host "A self-signed dev driver cannot load until Test Signing is enabled and Windows reboots."
    Write-Host "To enable for development testing on this PC (Secure Boot must remain Off):" -ForegroundColor Yellow
    Write-Host "  bcdedit /set testsigning on"
    Write-Host "  (reboot Windows)"
    Write-Host "Then re-run: .\scripts\install-driver-dev.ps1"
    Write-Host "(To revert later: .\scripts\uninstall-driver-dev.ps1 && bcdedit /set testsigning off)"
    exit 2
}

Write-Host "==> Trusting development test certificate in LocalMachine\Root and TrustedPublisher..." -ForegroundColor Cyan
Import-Certificate -FilePath $CerPath -CertStoreLocation "Cert:\LocalMachine\Root" | Out-Null
Import-Certificate -FilePath $CerPath -CertStoreLocation "Cert:\LocalMachine\TrustedPublisher" | Out-Null

# Remove any prior instance to ensure clean reinstall.
& $DevCon remove "ROOT\RFLAudioLinkVirtualAudio" | Out-Null

Write-Host "==> Installing RFL AudioLink Virtual Speaker (ROOT\RFLAudioLinkVirtualAudio)..." -ForegroundColor Cyan
& $DevCon install $InfPath "ROOT\RFLAudioLinkVirtualAudio"
if ($LASTEXITCODE -ne 0) { throw "devcon install failed (exit $LASTEXITCODE)." }

Start-Sleep -Seconds 2
Write-Host "==> Checking PnP status and Sound output endpoints..." -ForegroundColor Cyan
Get-PnpDevice -InstanceId "ROOT\MEDIA\*" -ErrorAction SilentlyContinue | Where-Object { $_.FriendlyName -match 'RFL' } | Select-Object Status, Class, FriendlyName, InstanceId | Format-Table -AutoSize
Get-PnpDevice -Class AudioEndpoint -Status OK -ErrorAction SilentlyContinue | Where-Object { $_.FriendlyName -match 'RFL' } | Select-Object Status, FriendlyName, InstanceId | Format-Table -AutoSize
