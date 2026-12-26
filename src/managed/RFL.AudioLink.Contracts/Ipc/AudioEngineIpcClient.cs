using System.IO.Pipes;
using System.Security.Principal;
using System.Text;
using System.Text.Json;
using System.Text.Json.Serialization;
using RFL.AudioLink.Contracts.Models;

namespace RFL.AudioLink.Contracts.Ipc;

public sealed record IpcResponse
{
    [JsonPropertyName("ok")]
    public bool Ok { get; init; }

    [JsonPropertyName("error")]
    public string? Error { get; init; }

    [JsonPropertyName("version")]
    public string? Version { get; init; }

    [JsonPropertyName("service")]
    public string? Service { get; init; }

    [JsonPropertyName("devices")]
    public List<AudioDeviceDto>? Devices { get; init; }

    [JsonPropertyName("status")]
    public EngineStatusDto? Status { get; init; }

    [JsonPropertyName("message")]
    public string? Message { get; init; }

    [JsonPropertyName("results")]
    public List<CalibrationDeviceResultDto>? Results { get; init; }
}

public sealed class AudioEngineIpcClient : IDisposable
{
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNameCaseInsensitive = true
    };

    private readonly string _pipeName;
    private readonly SemaphoreSlim _ioLock = new(1, 1);
    private NamedPipeClientStream? _pipe;
    private StreamReader? _reader;
    private StreamWriter? _writer;
    private bool _disposed;

    public AudioEngineIpcClient(string? pipeName = null)
    {
        _pipeName = pipeName ?? GetDefaultPipeName();
    }

    public string PipeName => _pipeName;

    public static string GetDefaultPipeName()
    {
        string sid = OperatingSystem.IsWindows()
            ? (WindowsIdentity.GetCurrent().User?.Value ?? "local")
            : "local";
        return $"RFL.AudioLink.{sid}";
    }

    public bool IsConnected => _pipe is { IsConnected: true };

    public async Task ConnectAsync(int timeoutMs = 4000, CancellationToken cancellationToken = default)
    {
        await _ioLock.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            if (_pipe is { IsConnected: true })
            {
                return;
            }
            DisposeConnection();
            var client = new NamedPipeClientStream(".", _pipeName, PipeDirection.InOut, PipeOptions.Asynchronous);
            await client.ConnectAsync(timeoutMs, cancellationToken).ConfigureAwait(false);
            _pipe = client;
            _reader = new StreamReader(client, new UTF8Encoding(false), false, 8192, leaveOpen: true);
            _writer = new StreamWriter(client, new UTF8Encoding(false), 4096, leaveOpen: true)
            {
                NewLine = "\n",
                AutoFlush = true
            };
        }
        finally
        {
            _ioLock.Release();
        }
    }

    public async Task<IpcResponse> SendCommandAsync(object payload, CancellationToken cancellationToken = default)
    {
        string json = JsonSerializer.Serialize(payload, JsonOptions);
        await _ioLock.WaitAsync(cancellationToken).ConfigureAwait(false);
        try
        {
            if (_pipe is not { IsConnected: true } || _reader is null || _writer is null)
            {
                throw new InvalidOperationException("Not connected to RFL AudioLink engine host.");
            }
            await _writer.WriteLineAsync(json.AsMemory(), cancellationToken).ConfigureAwait(false);
            string? line = await _reader.ReadLineAsync(cancellationToken).ConfigureAwait(false);
            if (string.IsNullOrWhiteSpace(line))
            {
                throw new IOException("Engine host closed the IPC connection.");
            }
            return JsonSerializer.Deserialize<IpcResponse>(line, JsonOptions)
                   ?? new IpcResponse { Ok = false, Error = "Empty IPC JSON response" };
        }
        catch
        {
            DisposeConnection();
            throw;
        }
        finally
        {
            _ioLock.Release();
        }
    }

    public Task<IpcResponse> PingAsync(CancellationToken ct = default)
        => SendCommandAsync(new { cmd = "ping" }, ct);

    public async Task<List<AudioDeviceDto>> ListDevicesAsync(bool activeOnly = true, bool probeClient3 = true, CancellationToken ct = default)
    {
        var resp = await SendCommandAsync(new { cmd = "list_devices", activeOnly, probeClient3 }, ct).ConfigureAwait(false);
        if (!resp.Ok)
        {
            throw new InvalidOperationException(resp.Error ?? "Failed to list audio devices.");
        }
        return resp.Devices ?? [];
    }

    public async Task<EngineStatusDto> GetStatusAsync(CancellationToken ct = default)
    {
        var resp = await SendCommandAsync(new { cmd = "get_status" }, ct).ConfigureAwait(false);
        if (!resp.Ok || resp.Status is null)
        {
            throw new InvalidOperationException(resp.Error ?? "Failed to query engine status.");
        }
        return resp.Status;
    }

    public async Task<EngineStatusDto> StartAsync(
        string mode,
        IEnumerable<string> endpointIds,
        double targetBufferMs = 60.0,
        bool enableDriftCompensation = true,
        string? captureEndpointId = null,
        CancellationToken ct = default)
    {
        var resp = await SendCommandAsync(new
        {
            cmd = "start",
            mode,
            endpointIds = endpointIds.ToArray(),
            targetBufferMs,
            enableDriftCompensation,
            captureEndpointId = captureEndpointId ?? string.Empty
        }, ct).ConfigureAwait(false);
        if (!resp.Ok || resp.Status is null)
        {
            throw new InvalidOperationException(resp.Error ?? "Failed to start audio routing.");
        }
        return resp.Status;
    }

    public Task<IpcResponse> StopAsync(CancellationToken ct = default)
        => SendCommandAsync(new { cmd = "stop" }, ct);

    public Task<IpcResponse> AddOutputAsync(string endpointId, double volume = 1.0, bool muted = false, double delayMs = 0.0, CancellationToken ct = default)
        => SendCommandAsync(new { cmd = "add_output", endpointId, volume, muted, delayMs }, ct);

    public Task<IpcResponse> RemoveOutputAsync(string endpointId, CancellationToken ct = default)
        => SendCommandAsync(new { cmd = "remove_output", endpointId }, ct);

    public Task<IpcResponse> SetVolumeAsync(string endpointId, double volume, CancellationToken ct = default)
        => SendCommandAsync(new { cmd = "set_volume", endpointId, volume = Math.Clamp(volume, 0.0, 1.5) }, ct);

    public Task<IpcResponse> SetMutedAsync(string endpointId, bool muted, CancellationToken ct = default)
        => SendCommandAsync(new { cmd = "set_muted", endpointId, muted }, ct);

    public Task<IpcResponse> SetDelayMsAsync(string endpointId, double delayMs, CancellationToken ct = default)
        => SendCommandAsync(new { cmd = "set_delay", endpointId, delayMs = Math.Clamp(delayMs, 0.0, 1000.0) }, ct);

    public Task<IpcResponse> SetMasterVolumeAsync(double volume, CancellationToken ct = default)
        => SendCommandAsync(new { cmd = "set_master_volume", volume = Math.Clamp(volume, 0.0, 1.0) }, ct);

    public Task<IpcResponse> SetMasterMuteAsync(bool muted, CancellationToken ct = default)
        => SendCommandAsync(new { cmd = "set_master_mute", muted }, ct);

    public async Task<AutoSyncResponseDto> AutoSyncAsync(CancellationToken ct = default)
    {
        var resp = await SendCommandAsync(new { cmd = "auto_sync" }, ct).ConfigureAwait(false);
        return new AutoSyncResponseDto
        {
            Ok = resp.Ok,
            Message = resp.Message ?? resp.Error ?? string.Empty,
            Results = resp.Results ?? []
        };
    }

    private void DisposeConnection()
    {
        _writer?.Dispose();
        _reader?.Dispose();
        _pipe?.Dispose();
        _writer = null;
        _reader = null;
        _pipe = null;
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        DisposeConnection();
        _ioLock.Dispose();
    }
}
