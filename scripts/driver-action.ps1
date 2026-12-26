param(
    [Parameter(Mandatory = $true)]
    [ValidateSet("Install", "Uninstall", "EnableTestMode", "DisableTestMode")]
    [string]$Action,
    [string]$PackageDir = "",
    [string]$LogPath = ""
)

$ErrorActionPreference = "Stop"

function Write-Log([string]$msg) {
    $line = "[{0:u}] {1}" -f (Get-Date), $msg
    Write-Host $line
    if (-not [string]::IsNullOrWhiteSpace($LogPath)) {
        $dir = Split-Path -Parent $LogPath
        if ($dir -and -not (Test-Path $dir)) {
            New-Item -ItemType Directory -Path $dir -Force | Out-Null
        }
        Add-Content -Path $LogPath -Value $line -Encoding UTF8
    }
}

$isAdmin = ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if (-not $isAdmin) {
    Write-Log "ERROR: Administrator privileges are required."
    exit 1
}

$HardwareId = "ROOT\RFLAudioLinkVirtualAudio"

# Documented Windows SetupAPI / NewDev wrapper so root-enumerated virtual audio driver installation
# works on standard end-user Windows 11 machines without requiring WDK or devcon.exe.
$setupHelperCode = @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;

public static class RflSetupApi
{
    private const uint DIGCF_ALLCLASSES = 0x00000004;
    private const uint SPDRP_HARDWAREID = 0x00000001;
    private const uint DIF_REGISTERDEVICE = 0x00000019;
    private const uint DIF_REMOVE = 0x00000005;
    private const uint INSTALLFLAG_FORCE = 0x00000001;
    private const int MAX_CLASS_NAME_LEN = 32;

    [StructLayout(LayoutKind.Sequential)]
    public struct SP_DEVINFO_DATA
    {
        public uint cbSize;
        public Guid ClassGuid;
        public uint DevInst;
        public IntPtr Reserved;
    }

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool SetupDiGetINFClassW(string infName, out Guid classGuid, System.Text.StringBuilder className, int classNameSize, out int requiredSize);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid classGuid, IntPtr hwndParent);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool SetupDiCreateDeviceInfoW(IntPtr deviceInfoSet, string deviceName, ref Guid classGuid, string deviceDescription, IntPtr hwndParent, uint creationFlags, ref SP_DEVINFO_DATA deviceInfoData);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool SetupDiSetDeviceRegistryPropertyW(IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData, uint property, byte[] propertyBuffer, uint propertyBufferSize);

    [DllImport("setupapi.dll", SetLastError = true)]
    private static extern bool SetupDiCallClassInstaller(uint installFunction, IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr SetupDiGetClassDevsW(IntPtr classGuid, string enumerator, IntPtr hwndParent, uint flags);

    [DllImport("setupapi.dll", SetLastError = true)]
    private static extern bool SetupDiEnumDeviceInfo(IntPtr deviceInfoSet, uint memberIndex, ref SP_DEVINFO_DATA deviceInfoData);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool SetupDiGetDeviceRegistryPropertyW(IntPtr deviceInfoSet, ref SP_DEVINFO_DATA deviceInfoData, uint property, out uint regDataType, byte[] propertyBuffer, uint propertyBufferSize, out uint requiredSize);

    [DllImport("setupapi.dll", SetLastError = true)]
    private static extern bool SetupDiDestroyDeviceInfoList(IntPtr deviceInfoSet);

    [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr hwndParent, string hardwareId, string fullInfPath, uint installFlags, out bool rebootRequired);

    public static int RemoveByHardwareId(string targetHwId)
    {
        int removed = 0;
        IntPtr set = SetupDiGetClassDevsW(IntPtr.Zero, "ROOT", IntPtr.Zero, DIGCF_ALLCLASSES);
        if (set == new IntPtr(-1)) return 0;
        try
        {
            uint idx = 0;
            while (true)
            {
                var data = new SP_DEVINFO_DATA { cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVINFO_DATA)) };
                if (!SetupDiEnumDeviceInfo(set, idx++, ref data)) break;
                uint regType, reqSize;
                byte[] buf = new byte[1024];
                if (!SetupDiGetDeviceRegistryPropertyW(set, ref data, SPDRP_HARDWAREID, out regType, buf, (uint)buf.Length, out reqSize)) continue;
                string multi = System.Text.Encoding.Unicode.GetString(buf, 0, (int)Math.Min(reqSize, (uint)buf.Length));
                foreach (string entry in multi.Split(new[] { '\0' }, StringSplitOptions.RemoveEmptyEntries))
                {
                    if (string.Equals(entry, targetHwId, StringComparison.OrdinalIgnoreCase))
                    {
                        if (SetupDiCallClassInstaller(DIF_REMOVE, set, ref data))
                        {
                            removed++;
                        }
                        break;
                    }
                }
            }
        }
        finally
        {
            SetupDiDestroyDeviceInfoList(set);
        }
        return removed;
    }

    public static bool InstallRootDevice(string infPath, string hardwareId, out bool rebootRequired)
    {
        Guid classGuid;
        var className = new System.Text.StringBuilder(MAX_CLASS_NAME_LEN);
        int req;
        if (!SetupDiGetINFClassW(infPath, out classGuid, className, className.Capacity, out req))
            throw new Win32Exception(Marshal.GetLastWin32Error(), "SetupDiGetINFClassW failed");

        IntPtr set = SetupDiCreateDeviceInfoList(ref classGuid, IntPtr.Zero);
        if (set == new IntPtr(-1))
            throw new Win32Exception(Marshal.GetLastWin32Error(), "SetupDiCreateDeviceInfoList failed");
        try
        {
            var data = new SP_DEVINFO_DATA { cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVINFO_DATA)) };
            if (!SetupDiCreateDeviceInfoW(set, className.ToString(), ref classGuid, null, IntPtr.Zero, 0x00000001 /* DICD_GENERATE_ID */, ref data))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "SetupDiCreateDeviceInfoW failed");

            // REG_MULTI_SZ requires double null terminator.
            byte[] hwIdBytes = System.Text.Encoding.Unicode.GetBytes(hardwareId + "\0\0");
            if (!SetupDiSetDeviceRegistryPropertyW(set, ref data, SPDRP_HARDWAREID, hwIdBytes, (uint)hwIdBytes.Length))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "SetupDiSetDeviceRegistryPropertyW failed");

            if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, set, ref data))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "SetupDiCallClassInstaller(DIF_REGISTERDEVICE) failed");
        }
        finally
        {
            SetupDiDestroyDeviceInfoList(set);
        }

        if (!UpdateDriverForPlugAndPlayDevicesW(IntPtr.Zero, hardwareId, infPath, INSTALLFLAG_FORCE, out rebootRequired))
            throw new Win32Exception(Marshal.GetLastWin32Error(), "UpdateDriverForPlugAndPlayDevicesW failed");
        return true;
    }
}
'@

try {
    switch ($Action) {
        "EnableTestMode" {
            Write-Log "Enabling Windows Test Signing Mode (explicit user action)..."
            $out = bcdedit /set testsigning on 2>&1 | Out-String
            Write-Log $out.Trim()
            if ($LASTEXITCODE -ne 0) {
                Write-Log "ERROR: bcdedit failed. Ensure Secure Boot is disabled in UEFI before enabling Test Signing Mode."
                exit 2
            }
            Write-Log "OK: Test Signing Mode enabled. Reboot Windows to activate."
            exit 0
        }
        "DisableTestMode" {
            Write-Log "Disabling Windows Test Signing Mode (explicit user action)..."
            $out = bcdedit /set testsigning off 2>&1 | Out-String
            Write-Log $out.Trim()
            if ($LASTEXITCODE -ne 0) {
                exit 2
            }
            Write-Log "OK: Test Signing Mode disabled. Reboot Windows to apply."
            exit 0
        }
        "Uninstall" {
            Add-Type -TypeDefinition $setupHelperCode -Language CSharp
            Write-Log "Removing device node $HardwareId..."
            $count = [RflSetupApi]::RemoveByHardwareId($HardwareId)
            Write-Log "Removed $count device node(s)."

            Write-Log "Removing rflaudiolinkvad.inf from Windows DriverStore..."
            $drivers = pnputil /enum-drivers | Out-String
            $blocks = $drivers -split "(?=Published Name\s*:)"
            foreach ($b in $blocks) {
                if ($b -match "Original Name\s*:\s*rflaudiolinkvad\.inf" -and $b -match "Published Name\s*:\s*(oem\d+\.inf)") {
                    $oem = $matches[1]
                    Write-Log "Deleting $oem..."
                    $out = pnputil /delete-driver $oem /uninstall /force 2>&1 | Out-String
                    Write-Log $out.Trim()
                }
            }
            Write-Log "OK: Uninstall complete."
            exit 0
        }
        "Install" {
            if ([string]::IsNullOrWhiteSpace($PackageDir)) {
                Write-Log "ERROR: PackageDir is required."
                exit 1
            }
            $infPath = Join-Path $PackageDir "RflAudioLinkVad.inf"
            $sysPath = Join-Path $PackageDir "RflAudioLinkVad.sys"
            $cerPath = Join-Path $PackageDir "RflAudioLinkTest.cer"
            if (-not (Test-Path $infPath) -or -not (Test-Path $sysPath)) {
                Write-Log "ERROR: Driver package missing RflAudioLinkVad.inf or RflAudioLinkVad.sys in $PackageDir"
                exit 1
            }

            $sig = Get-AuthenticodeSignature -FilePath $sysPath
            $subject = if ($sig.SignerCertificate) { $sig.SignerCertificate.Subject } else { "" }
            $issuer = if ($sig.SignerCertificate) { $sig.SignerCertificate.Issuer } else { "" }
            $isTestCert = ($subject -match "Test Signing") -or (-not [string]::IsNullOrEmpty($subject) -and $subject -eq $issuer)
            $isProductionTrusted = ($sig.Status -eq "Valid") -and (-not $isTestCert)

            $bcd = bcdedit /enum '{current}' 2>&1 | Out-String
            $testSigningOn = ($bcd -match 'testsigning\s+Yes')

            if (-not $isProductionTrusted -and -not $testSigningOn) {
                Write-Log "ERROR: Driver is test-signed (self-signed dev certificate) and Windows Test Signing Mode is OFF."
                Write-Log "Windows blocks self-signed kernel drivers unless either Microsoft Attestation/WHQL signing is used or Test Signing Mode is enabled and Windows reboots."
                exit 3
            }

            if ($isTestCert -and (Test-Path $cerPath)) {
                Write-Log "Trusting development test certificate in LocalMachine\Root and TrustedPublisher..."
                Import-Certificate -FilePath $cerPath -CertStoreLocation "Cert:\LocalMachine\Root" | Out-Null
                Import-Certificate -FilePath $cerPath -CertStoreLocation "Cert:\LocalMachine\TrustedPublisher" | Out-Null
            }

            Add-Type -TypeDefinition $setupHelperCode -Language CSharp
            Write-Log "Removing any previous $HardwareId node..."
            [void][RflSetupApi]::RemoveByHardwareId($HardwareId)

            Write-Log "Installing RflAudioLinkVad.inf via SetupAPI + NewDev..."
            $reboot = $false
            [void][RflSetupApi]::InstallRootDevice($infPath, $HardwareId, [ref]$reboot)
            if ($reboot) {
                Write-Log "OK: Driver installed. A reboot is recommended."
            } else {
                Write-Log "OK: Driver installed successfully."
            }
            exit 0
        }
    }
}
catch {
    Write-Log ("ERROR: " + $_.Exception.Message)
    exit 1
}
