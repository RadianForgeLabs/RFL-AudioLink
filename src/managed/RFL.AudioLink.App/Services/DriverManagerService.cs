using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text.Json;

namespace RFL.AudioLink.App.Services;

public enum DriverSignatureState
{
    Missing,
    TestSigned,
    ProductionSigned,
    UnsignedOrInvalid
}

public sealed record DriverStatusSnapshot
{
    public bool IsInstalled { get; init; }
    public bool IsTestSigningEnabled { get; init; }
    public bool CanQueryTestSigning { get; init; }
    public string PackageDirectory { get; init; } = string.Empty;
    public string ScriptPath { get; init; } = string.Empty;
    public DriverSignatureState SignatureState { get; init; } = DriverSignatureState.Missing;
    public string SignerSubject { get; init; } = string.Empty;
    public string StatusSummary { get; init; } = "Checking…";
    public string SignatureSummary { get; init; } = "Checking…";
    public bool CanInstallDirectly { get; init; }
}

public sealed record DriverActionResult(bool Ok, int ExitCode, string Message);

// Inspects Windows Code Integrity / Test Signing state (no admin required via NtQuerySystemInformation),
// bundled driver Authenticode signature, and launches explicit UAC-elevated driver install/uninstall
// actions via scripts\driver-action.ps1. Never bypasses Windows Driver Signature Enforcement.
public sealed class DriverManagerService
{
    private const int SystemCodeIntegrityInformation = 103;
    private const uint CodeIntegrityOptionTestSign = 0x00000002;

    public string LogPath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "RadianForgeLabs",
        "RFLAudioLink",
        "driver-action.log");

    public static string? ResolvePackageDirectory()
    {
        string baseDir = AppContext.BaseDirectory;
        string[] candidates =
        [
            Path.Combine(baseDir, "driver"),
            Path.GetFullPath(Path.Combine(baseDir, "..", "..", "..", "..", "..", "..", "build", "driver", "Release", "x64", "package")),
            Path.GetFullPath(Path.Combine(baseDir, "..", "..", "..", "..", "..", "..", "build", "driver", "Debug", "x64", "package"))
        ];
        foreach (string dir in candidates)
        {
            if (File.Exists(Path.Combine(dir, "RflAudioLinkVad.inf")) &&
                File.Exists(Path.Combine(dir, "RflAudioLinkVad.sys")))
            {
                return dir;
            }
        }
        return null;
    }

    public static string? ResolveScriptPath()
    {
        string baseDir = AppContext.BaseDirectory;
        string[] candidates =
        [
            Path.Combine(baseDir, "scripts", "driver-action.ps1"),
            Path.GetFullPath(Path.Combine(baseDir, "..", "..", "..", "..", "..", "..", "scripts", "driver-action.ps1"))
        ];
        foreach (string path in candidates)
        {
            if (File.Exists(path))
            {
                return path;
            }
        }
        return null;
    }

    public Task<DriverStatusSnapshot> QueryStatusAsync(bool virtualEndpointPresent) => Task.Run(() =>
    {
        string pkgDir = ResolvePackageDirectory() ?? string.Empty;
        string scriptPath = ResolveScriptPath() ?? string.Empty;
        bool testSign = false;
        bool canQueryCi = TryQueryTestSigning(out testSign);

        bool driverStoreInstalled = IsDriverInStore();
        bool installed = virtualEndpointPresent || driverStoreInstalled;

        var sigState = DriverSignatureState.Missing;
        string signer = string.Empty;
        if (!string.IsNullOrEmpty(pkgDir))
        {
            (sigState, signer) = InspectDriverSignature(Path.Combine(pkgDir, "RflAudioLinkVad.sys"));
        }

        string sigSummary = sigState switch
        {
            DriverSignatureState.ProductionSigned => $"Production-Signed (Microsoft/WHQL trusted) — {ShortSubject(signer)}",
            DriverSignatureState.TestSigned => $"Test-Signed (Dev cert: {ShortSubject(signer)}) — requires Test Mode or EV WHQL signing for standard Windows",
            DriverSignatureState.UnsignedOrInvalid => "Unsigned or untrusted signature",
            _ => "Driver package not bundled in this build"
        };

        bool canDirectInstall =
            !string.IsNullOrEmpty(pkgDir) &&
            !string.IsNullOrEmpty(scriptPath) &&
            (sigState == DriverSignatureState.ProductionSigned || (sigState == DriverSignatureState.TestSigned && testSign));

        string statusSummary;
        if (installed)
        {
            statusSummary = virtualEndpointPresent
                ? "Installed & Active (Speakers (RFL AudioLink) ready)"
                : "Installed in DriverStore (endpoint hidden or disabled)";
        }
        else if (canDirectInstall)
        {
            statusSummary = "Not installed — Ready to install (UAC prompt)";
        }
        else if (sigState == DriverSignatureState.TestSigned && canQueryCi && !testSign)
        {
            statusSummary = "Not installed — Test Signing Mode is OFF on this PC";
        }
        else if (string.IsNullOrEmpty(pkgDir))
        {
            statusSummary = "Driver package missing";
        }
        else
        {
            statusSummary = "Not installed";
        }

        return new DriverStatusSnapshot
        {
            IsInstalled = installed,
            IsTestSigningEnabled = testSign,
            CanQueryTestSigning = canQueryCi,
            PackageDirectory = pkgDir,
            ScriptPath = scriptPath,
            SignatureState = sigState,
            SignerSubject = signer,
            StatusSummary = statusSummary,
            SignatureSummary = sigSummary,
            CanInstallDirectly = canDirectInstall
        };
    });

    public Task<DriverActionResult> InstallAsync() => RunElevatedActionAsync("Install");
    public Task<DriverActionResult> UninstallAsync() => RunElevatedActionAsync("Uninstall");
    public Task<DriverActionResult> SetTestSigningAsync(bool enable) =>
        RunElevatedActionAsync(enable ? "EnableTestMode" : "DisableTestMode");

    private Task<DriverActionResult> RunElevatedActionAsync(string action) => Task.Run(() =>
    {
        string? scriptPath = ResolveScriptPath();
        if (string.IsNullOrEmpty(scriptPath))
        {
            return new DriverActionResult(false, -1, "driver-action.ps1 was not found in the application directory.");
        }

        string pkgDir = ResolvePackageDirectory() ?? string.Empty;
        if (action == "Install" && string.IsNullOrEmpty(pkgDir))
        {
            return new DriverActionResult(false, -1, "Bundled driver package (RflAudioLinkVad.inf / .sys) was not found.");
        }

        string log = LogPath;
        try
        {
            if (File.Exists(log))
            {
                File.Delete(log);
            }
        }
        catch { }

        string psExe = FindPowerShellExecutable();
        string args = $"-NoProfile -ExecutionPolicy Bypass -File \"{scriptPath}\" -Action {action} -PackageDir \"{pkgDir}\" -LogPath \"{log}\"";

        try
        {
            var psi = new ProcessStartInfo
            {
                FileName = psExe,
                Arguments = args,
                UseShellExecute = true,
                Verb = "runas",
                WindowStyle = ProcessWindowStyle.Hidden
            };

            using var proc = Process.Start(psi);
            if (proc is null)
            {
                return new DriverActionResult(false, -1, "Failed to start elevated driver helper.");
            }
            proc.WaitForExit();
            string tail = ReadLogTail(log);
            bool ok = proc.ExitCode == 0;
            string msg = !string.IsNullOrWhiteSpace(tail)
                ? tail
                : (ok ? $"{action} completed." : $"{action} failed (exit {proc.ExitCode}).");
            return new DriverActionResult(ok, proc.ExitCode, msg);
        }
        catch (System.ComponentModel.Win32Exception ex) when (ex.NativeErrorCode == 1223)
        {
            return new DriverActionResult(false, 1223, "Administrator prompt was cancelled.");
        }
        catch (Exception ex)
        {
            return new DriverActionResult(false, -1, ex.Message);
        }
    });

    private static string FindPowerShellExecutable()
    {
        string sysPs = Path.Combine(Environment.SystemDirectory, "WindowsPowerShell", "v1.0", "powershell.exe");
        return File.Exists(sysPs) ? sysPs : "powershell.exe";
    }

    private static string ReadLogTail(string path)
    {
        try
        {
            if (!File.Exists(path)) return string.Empty;
            var lines = File.ReadAllLines(path);
            for (int i = lines.Length - 1; i >= 0; --i)
            {
                if (lines[i].Contains("OK:", StringComparison.Ordinal) ||
                    lines[i].Contains("ERROR:", StringComparison.Ordinal))
                {
                    int idx = lines[i].IndexOf(']');
                    return idx >= 0 && idx + 1 < lines[i].Length ? lines[i][(idx + 1)..].Trim() : lines[i].Trim();
                }
            }
            return lines.Length > 0 ? lines[^1].Trim() : string.Empty;
        }
        catch
        {
            return string.Empty;
        }
    }

    private static bool TryQueryTestSigning(out bool enabled)
    {
        enabled = false;
        if (!OperatingSystem.IsWindows())
        {
            return false;
        }
        var info = new SystemCodeIntegrityInfo
        {
            Length = (uint)Marshal.SizeOf<SystemCodeIntegrityInfo>()
        };
        int status = NtQuerySystemInformation(SystemCodeIntegrityInformation, ref info, info.Length, out _);
        if (status != 0)
        {
            return false;
        }
        enabled = (info.CodeIntegrityOptions & CodeIntegrityOptionTestSign) != 0;
        return true;
    }

    private static bool IsDriverInStore()
    {
        try
        {
            var psi = new ProcessStartInfo
            {
                FileName = Path.Combine(Environment.SystemDirectory, "pnputil.exe"),
                Arguments = "/enum-drivers",
                UseShellExecute = false,
                RedirectStandardOutput = true,
                CreateNoWindow = true
            };
            using var p = Process.Start(psi);
            if (p is null) return false;
            string output = p.StandardOutput.ReadToEnd();
            p.WaitForExit(3000);
            return output.Contains("rflaudiolinkvad.inf", StringComparison.OrdinalIgnoreCase);
        }
        catch
        {
            return false;
        }
    }

    private static (DriverSignatureState State, string Subject) InspectDriverSignature(string sysPath)
    {
        try
        {
            string escaped = sysPath.Replace("'", "''");
            var psi = new ProcessStartInfo
            {
                FileName = FindPowerShellExecutable(),
                Arguments = $"-NoProfile -Command \"$s=Get-AuthenticodeSignature -LiteralPath '{escaped}'; [pscustomobject]@{{Status=[string]$s.Status;Subject=if($s.SignerCertificate){{$s.SignerCertificate.Subject}}else{{''}};Issuer=if($s.SignerCertificate){{$s.SignerCertificate.Issuer}}else{{''}}}} | ConvertTo-Json -Compress\"",
                UseShellExecute = false,
                RedirectStandardOutput = true,
                CreateNoWindow = true
            };
            using var p = Process.Start(psi);
            if (p is null) return (DriverSignatureState.UnsignedOrInvalid, string.Empty);
            string json = p.StandardOutput.ReadToEnd().Trim();
            p.WaitForExit(5000);
            if (string.IsNullOrWhiteSpace(json))
            {
                return (DriverSignatureState.UnsignedOrInvalid, string.Empty);
            }
            using var doc = JsonDocument.Parse(json);
            var root = doc.RootElement;
            string status = root.TryGetProperty("Status", out var st) ? (st.GetString() ?? "") : "";
            string subject = root.TryGetProperty("Subject", out var su) ? (su.GetString() ?? "") : "";
            string issuer = root.TryGetProperty("Issuer", out var isr) ? (isr.GetString() ?? "") : "";

            bool selfOrTest = subject.Contains("Test Signing", StringComparison.OrdinalIgnoreCase) ||
                              (!string.IsNullOrEmpty(subject) && string.Equals(subject, issuer, StringComparison.OrdinalIgnoreCase));
            if (string.Equals(status, "Valid", StringComparison.OrdinalIgnoreCase) && !selfOrTest)
            {
                return (DriverSignatureState.ProductionSigned, subject);
            }
            if (!string.IsNullOrEmpty(subject) && selfOrTest)
            {
                return (DriverSignatureState.TestSigned, subject);
            }
            return (DriverSignatureState.UnsignedOrInvalid, subject);
        }
        catch
        {
            return (DriverSignatureState.UnsignedOrInvalid, string.Empty);
        }
    }

    private static string ShortSubject(string subject)
    {
        if (string.IsNullOrWhiteSpace(subject)) return "Unknown";
        foreach (string part in subject.Split(',', StringSplitOptions.TrimEntries))
        {
            if (part.StartsWith("CN=", StringComparison.OrdinalIgnoreCase))
            {
                return part[3..].Trim();
            }
        }
        return subject.Length > 48 ? subject[..48] + "…" : subject;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct SystemCodeIntegrityInfo
    {
        public uint Length;
        public uint CodeIntegrityOptions;
    }

    [DllImport("ntdll.dll")]
    private static extern int NtQuerySystemInformation(
        int systemInformationClass,
        ref SystemCodeIntegrityInfo systemInformation,
        uint systemInformationLength,
        out uint returnLength);
}
