using System.Diagnostics;
using RFL.AudioLink.Contracts.Ipc;

namespace RFL.AudioLink.App.Services;

public sealed class HostProcessService : IDisposable
{
    private Process? _hostProcess;
    private readonly AudioEngineIpcClient _client = new();

    public AudioEngineIpcClient Client => _client;
    public string PipeName => _client.PipeName;

    public async Task EnsureConnectedAsync(CancellationToken ct = default)
    {
        if (_client.IsConnected)
        {
            return;
        }

        // First try connecting to an already-running host in this user session.
        try
        {
            await _client.ConnectAsync(500, ct).ConfigureAwait(false);
            await _client.PingAsync(ct).ConfigureAwait(false);
            return;
        }
        catch
        {
            // Host not running yet; spawn our local host binary below.
        }

        string hostPath = ResolveHostExecutablePath()
            ?? throw new FileNotFoundException(
                "rfl_audio_host.exe was not found next to the application or in build\\x64-release\\bin.");

        int currentPid = Environment.ProcessId;
        var psi = new ProcessStartInfo
        {
            FileName = hostPath,
            Arguments = $"--parent-pid {currentPid} --pipe \"\\\\.\\pipe\\{_client.PipeName}\"",
            UseShellExecute = false,
            CreateNoWindow = true,
            WindowStyle = ProcessWindowStyle.Hidden,
            WorkingDirectory = Path.GetDirectoryName(hostPath) ?? AppContext.BaseDirectory
        };

        _hostProcess = Process.Start(psi)
            ?? throw new InvalidOperationException("Failed to launch rfl_audio_host.exe.");

        Exception? lastErr = null;
        for (int attempt = 0; attempt < 25; ++attempt)
        {
            try
            {
                await Task.Delay(120, ct).ConfigureAwait(false);
                await _client.ConnectAsync(500, ct).ConfigureAwait(false);
                var ping = await _client.PingAsync(ct).ConfigureAwait(false);
                if (ping.Ok)
                {
                    return;
                }
            }
            catch (Exception ex)
            {
                lastErr = ex;
            }
        }

        throw new TimeoutException($"Timed out connecting to rfl_audio_host.exe IPC pipe ({_client.PipeName}).", lastErr);
    }

    private static string? ResolveHostExecutablePath()
    {
        string baseDir = AppContext.BaseDirectory;
        string[] candidates =
        [
            Path.Combine(baseDir, "rfl_audio_host.exe"),
            Path.GetFullPath(Path.Combine(baseDir, "..", "..", "..", "..", "..", "..", "build", "x64-release", "bin", "rfl_audio_host.exe")),
            Path.GetFullPath(Path.Combine(baseDir, "..", "..", "..", "..", "..", "..", "build", "x64-debug", "bin", "rfl_audio_host.exe"))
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

    public async Task ShutdownAsync()
    {
        try
        {
            if (_client.IsConnected)
            {
                await _client.StopAsync().ConfigureAwait(false);
            }
        }
        catch
        {
            // Ignore errors while tearing down.
        }

        _client.Dispose();

        if (_hostProcess is { HasExited: false })
        {
            try
            {
                _hostProcess.Kill(entireProcessTree: true);
                _hostProcess.WaitForExit(1000);
            }
            catch
            {
                // Host already exited via --parent-pid monitor.
            }
        }
        _hostProcess?.Dispose();
        _hostProcess = null;
    }

    public void Dispose()
    {
        _client.Dispose();
        if (_hostProcess is { HasExited: false })
        {
            try
            {
                _hostProcess.Kill(entireProcessTree: true);
            }
            catch
            {
                // Best effort cleanup.
            }
        }
        _hostProcess?.Dispose();
        _hostProcess = null;
    }
}
