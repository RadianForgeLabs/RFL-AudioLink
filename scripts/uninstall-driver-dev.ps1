$ErrorActionPreference = "Stop"

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    throw "Run this script from an elevated (Administrator) PowerShell prompt."
}

$DevCon = "${env:ProgramFiles(x86)}\Windows Kits\10\Tools\10.0.26100.0\x64\devcon.exe"
if (Test-Path $DevCon) {
    Write-Host "==> Removing ROOT\RFLAudioLinkVirtualAudio device node..." -ForegroundColor Cyan
    & $DevCon remove "ROOT\RFLAudioLinkVirtualAudio"
}

Write-Host "==> Removing RflAudioLinkVad.inf packages from DriverStore..." -ForegroundColor Cyan
$drivers = pnputil /enum-drivers | Out-String
$blocks = $drivers -split "(?=Published Name\s*:)"
foreach ($b in $blocks) {
    if ($b -match "Original Name\s*:\s*rflaudiolinkvad\.inf" -and $b -match "Published Name\s*:\s*(oem\d+\.inf)") {
        $oem = $matches[1]
        Write-Host "    Deleting $oem..."
        pnputil /delete-driver $oem /uninstall /force
    }
}

Write-Host "==> Cleanup complete." -ForegroundColor Green
Write-Host "If you also enabled Test Signing Mode for dev testing, disable it and reboot:"
Write-Host "  bcdedit /set testsigning off"
