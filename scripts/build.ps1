param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [switch]$SkipManaged,
    [switch]$SkipNative,
    [switch]$RunTests
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$Preset = if ($Configuration -eq "Debug") { "x64-debug" } else { "x64-release" }

function Import-VsDevEnvironment {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) {
        throw "Visual Studio Installer (vswhere.exe) not found."
    }
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) {
        throw "Visual Studio with C++ x64 build tools not found."
    }
    $vsDevCmd = Join-Path $vsPath "Common7\Tools\VsDevCmd.bat"
    $envDump = cmd /c "`"$vsDevCmd`" -no_logo -arch=amd64 -host_arch=amd64 && set"
    foreach ($line in $envDump) {
        if ($line -match "^([^=]+)=(.*)$") {
            [Environment]::SetEnvironmentVariable($matches[1], $matches[2], "Process")
        }
    }
}

Push-Location $RepoRoot
try {
    if (-not $SkipNative) {
        Write-Host "==> Configuring and building native engine ($Preset)..." -ForegroundColor Cyan
        Import-VsDevEnvironment
        cmake --preset $Preset
        if ($LASTEXITCODE -ne 0) { throw "CMake configure failed." }
        cmake --build --preset $Preset
        if ($LASTEXITCODE -ne 0) { throw "CMake build failed." }
    }

    if (-not $SkipManaged) {
        Write-Host "==> Building managed solution ($Configuration)..." -ForegroundColor Cyan
        $sln = Join-Path $RepoRoot "RFL-AudioLink.sln"
        if (Test-Path $sln) {
            dotnet build $sln -c $Configuration -p:Platform=x64 -p:NativeBuildDir="$RepoRoot\build\$Preset\bin"
            if ($LASTEXITCODE -ne 0) { throw "dotnet build failed." }
        }
    }

    if ($RunTests) {
        & (Join-Path $PSScriptRoot "test.ps1") -Configuration $Configuration -SkipNative:$SkipNative -SkipManaged:$SkipManaged
    }

    Write-Host "==> Build completed successfully." -ForegroundColor Green
}
finally {
    Pop-Location
}
