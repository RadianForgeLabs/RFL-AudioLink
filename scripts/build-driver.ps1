param(
    [ValidateSet("Debug", "Release")]
    [string]$Configuration = "Release",
    [string]$KmdfVersion = "1.15"
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
$DriverRoot = Join-Path $RepoRoot "src\driver\RflAudioLinkVad"
$OutRoot = Join-Path $RepoRoot "build\driver\$Configuration\x64"
$ObjDir = Join-Path $OutRoot "obj"
$PkgDir = Join-Path $OutRoot "package"

$WinKits = "${env:ProgramFiles(x86)}\Windows Kits\10"
$SdkVer = "10.0.26100.0"

function Import-VsDevEnvironment {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vsPath) { throw "Visual Studio C++ x64 build tools not found." }
    $vsDevCmd = Join-Path $vsPath "Common7\Tools\VsDevCmd.bat"
    $envDump = cmd /c "`"$vsDevCmd`" -no_logo -arch=amd64 -host_arch=amd64 && set"
    foreach ($line in $envDump) {
        if ($line -match "^([^=]+)=(.*)$") {
            [Environment]::SetEnvironmentVariable($matches[1], $matches[2], "Process")
        }
    }
}

Import-VsDevEnvironment

New-Item -ItemType Directory -Path $ObjDir, $PkgDir -Force | Out-Null

$IncKm = "$WinKits\Include\$SdkVer\km"
$IncKmCrt = "$WinKits\Include\$SdkVer\km\crt"
$IncShared = "$WinKits\Include\$SdkVer\shared"
$IncUm = "$WinKits\Include\$SdkVer\um"
$IncWdf = "$WinKits\Include\wdf\kmdf\$KmdfVersion"
$LibKm = "$WinKits\Lib\$SdkVer\km\x64"
$LibWdf = "$WinKits\Lib\wdf\kmdf\x64\$KmdfVersion"

$SrcMain = Join-Path $DriverRoot "Source\Main"
$SrcFilters = Join-Path $DriverRoot "Source\Filters"
$SrcUtilities = Join-Path $DriverRoot "Source\Utilities"
$SrcInc = Join-Path $DriverRoot "Source\Inc"

$OptFlags = if ($Configuration -eq "Debug") { @("/Od", "/Zi", "/DDBG=1") } else { @("/O2", "/Oi", "/DNDEBUG") }

$CommonCl = @(
    "/nologo", "/c", "/kernel", "/GS", "/Gy", "/GF", "/Zp8",
    "/Zc:wchar_t-", "/Zc:forScope", "/Zc:inline", "/GR-", "/EHs-c-",
    "/W4", "/wd4595", "/wd4127", "/wd4201", "/wd4214", "/wd4100",
    "/I$IncKm", "/I$IncKmCrt", "/I$IncShared", "/I$IncWdf",
    "/I$SrcInc", "/I$SrcFilters", "/I$SrcUtilities", "/I$SrcMain",
    "/D_AMD64_", "/DAMD64", "/D_WIN64", "/D_WIN32", "/DUNICODE", "/D_UNICODE",
    "/DPC_IMPLEMENTATION", "/DDEBUG_LEVEL=DEBUGLVL_TERSE",
    "/D_USE_WAVERT_", "/D_USE_IPortClsRuntimePower", "/D_NEW_DELETE_OPERATORS_",
    "/DPOOL_ZERO_DOWN_LEVEL_SUPPORT",
    "/DNTDDI_VERSION=0x0A00000C", "/D_WIN32_WINNT=0x0A00",
    "/DKMDF_VERSION_MAJOR=1", "/DKMDF_VERSION_MINOR=15"
) + $OptFlags

$Sources = @(
    (Join-Path $SrcMain "adapter.cpp"),
    (Join-Path $SrcMain "basetopo.cpp"),
    (Join-Path $SrcMain "common.cpp"),
    (Join-Path $SrcMain "mintopo.cpp"),
    (Join-Path $SrcMain "minwavert.cpp"),
    (Join-Path $SrcMain "minwavertstream.cpp"),
    (Join-Path $SrcMain "NewDelete.cpp"),
    (Join-Path $SrcFilters "speakertopo.cpp"),
    (Join-Path $SrcFilters "micarraytopo.cpp"),
    (Join-Path $SrcUtilities "hw.cpp"),
    (Join-Path $SrcUtilities "kshelper.cpp"),
    (Join-Path $SrcUtilities "savedata.cpp"),
    (Join-Path $SrcUtilities "ToneGenerator.cpp")
)

Write-Host "==> Compiling RflAudioLinkVad.sys kernel objects ($Configuration, x64, KMDF $KmdfVersion)..." -ForegroundColor Cyan
$Objs = @()
foreach ($src in $Sources) {
    $name = [System.IO.Path]::GetFileNameWithoutExtension($src)
    $obj = Join-Path $ObjDir "$name.obj"
    & cl.exe @CommonCl "/Fo$obj" $src
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed for $src" }
    $Objs += $obj
}

Write-Host "==> Compiling version resource..." -ForegroundColor Cyan
$ResFile = Join-Path $ObjDir "RflAudioLinkVad.res"
& rc.exe /nologo /i "$IncKm" /i "$IncShared" /i "$IncUm" /fo "$ResFile" (Join-Path $SrcMain "RflAudioLinkVad.rc")
if ($LASTEXITCODE -ne 0) { throw "Resource compilation failed." }

$SysPath = Join-Path $PkgDir "RflAudioLinkVad.sys"
Write-Host "==> Linking $SysPath..." -ForegroundColor Cyan
& link.exe /nologo /DRIVER:WDM /SUBSYSTEM:NATIVE,10.00 /ENTRY:FxDriverEntry /NODEFAULTLIB `
    /DYNAMICBASE /NXCOMPAT /INTEGRITYCHECK /RELEASE /OPT:REF /OPT:ICF /MANIFEST:NO `
    "/MERGE:_TEXT=.text;_PAGE=PAGE" `
    "/OUT:$SysPath" `
    "/PDB:$(Join-Path $OutRoot 'RflAudioLinkVad.pdb')" `
    @Objs $ResFile `
    "$LibWdf\WdfDriverEntry.lib" "$LibWdf\WdfLdr.lib" `
    "$LibKm\bufferoverflowfastfailk.lib" "$LibKm\ntoskrnl.lib" "$LibKm\hal.lib" `
    "$LibKm\wmilib.lib" "$LibKm\portcls.lib" "$LibKm\stdunk.lib" "$LibKm\libcntpr.lib"
if ($LASTEXITCODE -ne 0) { throw "Driver linking failed." }

Write-Host "==> Stamping and verifying INF..." -ForegroundColor Cyan
$InfDst = Join-Path $PkgDir "RflAudioLinkVad.inf"
Copy-Item (Join-Path $SrcMain "RflAudioLinkVad.inx") $InfDst -Force
$StampInf = "$WinKits\bin\$SdkVer\x64\stampinf.exe"
& $StampInf -f $InfDst -a amd64 -k $KmdfVersion -d "*" -v "1.0.0.0"
if ($LASTEXITCODE -ne 0) { throw "stampinf failed." }

$InfVerif = "$WinKits\Tools\$SdkVer\x64\infverif.exe"
if (-not (Test-Path $InfVerif)) { $InfVerif = "$WinKits\bin\$SdkVer\x64\infverif.exe" }
& $InfVerif /v /u $InfDst
if ($LASTEXITCODE -ne 0) { throw "infverif failed." }

Write-Host "==> Generating catalog (RflAudioLinkVad.cat)..." -ForegroundColor Cyan
$Inf2Cat = "$WinKits\bin\$SdkVer\x86\Inf2Cat.exe"
if (-not (Test-Path $Inf2Cat)) { $Inf2Cat = "$WinKits\bin\$SdkVer\x64\Inf2Cat.exe" }
& $Inf2Cat "/driver:$PkgDir" "/os:10_GE_X64" /verbose
if ($LASTEXITCODE -ne 0) { throw "Inf2Cat failed." }

Write-Host "==> Driver package built successfully:" -ForegroundColor Green
Get-ChildItem $PkgDir | Select-Object Name, Length | Format-Table -AutoSize
