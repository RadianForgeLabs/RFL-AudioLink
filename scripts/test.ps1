param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [switch]$SkipNative,
    [switch]$SkipManaged
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$Preset = if ($Configuration -eq "Debug") { "x64-debug" } else { "x64-release" }

function Import-VsDevEnvironment {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($vsPath) {
            $vsDevCmd = Join-Path $vsPath "Common7\Tools\VsDevCmd.bat"
            $envDump = cmd /c "`"$vsDevCmd`" -no_logo -arch=amd64 -host_arch=amd64 && set"
            foreach ($line in $envDump) {
                if ($line -match "^([^=]+)=(.*)$") {
                    [Environment]::SetEnvironmentVariable($matches[1], $matches[2], "Process")
                }
            }
        }
    }
}

Push-Location $RepoRoot
try {
    if (-not $SkipNative) {
        Write-Host "==> Running native unit tests ($Preset)..." -ForegroundColor Cyan
        Import-VsDevEnvironment
        ctest --preset $Preset --output-on-failure
        if ($LASTEXITCODE -ne 0) { throw "Native unit tests failed." }
    }

    if (-not $SkipManaged) {
        $testProj = Join-Path $RepoRoot "tests\managed\RFL.AudioLink.Contracts.Tests\RFL.AudioLink.Contracts.Tests.csproj"
        if (Test-Path $testProj) {
            Write-Host "==> Running managed unit tests ($Configuration)..." -ForegroundColor Cyan
            dotnet test $testProj -c $Configuration --no-restore
            if ($LASTEXITCODE -ne 0) { throw "Managed unit tests failed." }
        }
    }

    Write-Host "==> All tests passed." -ForegroundColor Green
}
finally {
    Pop-Location
}
