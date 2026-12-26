param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [string]$Version = "1.0.0-beta.1",
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$Preset = if ($Configuration -eq "Debug") { "x64-debug" } else { "x64-release" }
$NativeBin = Join-Path $RepoRoot "build\$Preset\bin"
$AppOut = Join-Path $RepoRoot "src\managed\RFL.AudioLink.App\bin\x64\$Configuration\net10.0-windows10.0.26100.0\win-x64"
$ArtifactsDir = Join-Path $RepoRoot "artifacts"
$StagingDir = Join-Path $ArtifactsDir "staging"
$ZipPath = Join-Path $ArtifactsDir "RFL-AudioLink-$Version-win-x64-portable.zip"

Push-Location $RepoRoot
try {
    if (-not $SkipBuild) {
        & (Join-Path $PSScriptRoot "build.ps1") -Configuration $Configuration -RunTests
        if ($LASTEXITCODE -ne 0) { throw "Build or tests failed." }
    }

    if (Test-Path $StagingDir) {
        Remove-Item $StagingDir -Recurse -Force
    }
    New-Item -ItemType Directory -Path $StagingDir -Force | Out-Null

    Write-Host "==> Staging RFL AudioLink v$Version ($Configuration)..." -ForegroundColor Cyan
    Copy-Item "$AppOut\*" -Destination $StagingDir -Recurse -Force
    Copy-Item (Join-Path $NativeBin "rfl_audio_host.exe") -Destination $StagingDir -Force
    Copy-Item (Join-Path $NativeBin "rfl_audio_engine.dll") -Destination $StagingDir -Force
    Copy-Item (Join-Path $NativeBin "rfl_audiolink_cli.exe") -Destination $StagingDir -Force
    Copy-Item (Join-Path $RepoRoot "LICENSE") -Destination $StagingDir -Force

    # Strip unused bloat (debug symbols, XML docs, unused non-English locale MUI folders,
    # and unused Windows AI/ML runtime binaries that WinAppSDK 1.8 bundles by default).
    Get-ChildItem $StagingDir -Recurse -Include "*.pdb","*.xml" | Remove-Item -Force -ErrorAction SilentlyContinue
    Get-ChildItem $StagingDir -Directory | Where-Object {
        $_.Name -match '^[a-z]{2,3}(-[A-Za-z0-9]+){1,2}$' -and $_.Name -ne 'en-US'
    } | Remove-Item -Recurse -Force -ErrorAction SilentlyContinue
    foreach ($unused in @("onnxruntime.dll", "DirectML.dll", "Microsoft.Windows.AI.MachineLearning.dll", "NpuDetect")) {
        $target = Join-Path $StagingDir $unused
        if (Test-Path $target) {
            Remove-Item $target -Recurse -Force -ErrorAction SilentlyContinue
        }
    }

    $ScriptsStage = Join-Path $StagingDir "scripts"
    New-Item -ItemType Directory -Path $ScriptsStage -Force | Out-Null
    Copy-Item (Join-Path $RepoRoot "scripts\driver-action.ps1") -Destination $ScriptsStage -Force
    Copy-Item (Join-Path $RepoRoot "scripts\install-driver-dev.ps1") -Destination $ScriptsStage -Force
    Copy-Item (Join-Path $RepoRoot "scripts\uninstall-driver-dev.ps1") -Destination $ScriptsStage -Force

    $DriverPkg = Join-Path $RepoRoot "build\driver\$Configuration\x64\package"
    if (Test-Path (Join-Path $DriverPkg "RflAudioLinkVad.inf")) {
        $DriverStage = Join-Path $StagingDir "driver"
        New-Item -ItemType Directory -Path $DriverStage -Force | Out-Null
        Copy-Item "$DriverPkg\*" -Destination $DriverStage -Force
    }

    @"
RFL AudioLink v$Version (Windows 11 x64)
RadianForgeLabs / RFL Studios

Quick Start:
1. Pair and connect 2 to 4 Bluetooth headphones/speakers in Windows Settings.
2. Launch RFL.AudioLink.App.exe (no administrator rights required).
   - Press your overlay hotkey (default Alt+A) or click the tray icon for the compact Overlay.
   - Right-click the tray icon to choose "Open Overlay" or "Open Full App" (no splash screen).
   - Clicking the desktop shortcut always plays the RFL Studios splash screen before opening the app.
3. Choose a routing mode:
   - "Virtual Endpoint (Full Sync)": open Settings -> Virtual Audio Driver to install Speakers (RFL AudioLink), then click "Switch Output (Win+Ctrl+V)" and pick Speakers (RFL AudioLink).
   - "Mirror System Audio": routes system audio to secondary Bluetooth outputs (your Windows default plays directly via OS).
   - Smart Auto-Prompt automatically offers one-click Connect & Play when 2+ Bluetooth devices connect or reconnect.
4. Optional diagnostics CLI:
   rfl_audiolink_cli.exe list
   rfl_audiolink_cli.exe play-tone --bt-only --seconds 15 --db -28 --report report.md

Settings are stored in:
%LocalAppData%\RadianForgeLabs\RFLAudioLink\settings.db
"@ | Set-Content -Path (Join-Path $StagingDir "README.txt") -Encoding UTF8

    if (Test-Path $ZipPath) {
        Remove-Item $ZipPath -Force
    }
    Write-Host "==> Creating portable archive: $ZipPath" -ForegroundColor Cyan
    Compress-Archive -Path "$StagingDir\*" -DestinationPath $ZipPath -CompressionLevel Optimal

    $iscc = Get-Command "iscc" -ErrorAction SilentlyContinue
    if (-not $iscc -and (Test-Path "C:\Program_Files\Inno Setup 7\ISCC.exe")) {
        $iscc = Get-Item "C:\Program_Files\Inno Setup 7\ISCC.exe"
    }
    if ($iscc) {
        $isccPath = if ($iscc.Source) { $iscc.Source } else { $iscc.FullName }
        Write-Host "==> Building Inno Setup per-user installer..." -ForegroundColor Cyan
        & $isccPath (Join-Path $RepoRoot "installer\RFL-AudioLink.iss")
        if ($LASTEXITCODE -ne 0) { throw "Inno Setup compilation failed." }
    } else {
        Write-Warning "Inno Setup (ISCC.exe) not found; portable ZIP created only."
    }

    Write-Host "==> Packaging complete:" -ForegroundColor Green
    Get-ChildItem $ArtifactsDir -File | Select-Object Name, @{N='SizeMB';E={[math]::Round($_.Length / 1MB, 2)}} | Format-Table -AutoSize
}
finally {
    Pop-Location
}
