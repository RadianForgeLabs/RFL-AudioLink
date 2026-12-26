using System.Text.Json.Serialization;

namespace RFL.AudioLink.Contracts.Models;

public sealed record AudioDeviceDto
{
    [JsonPropertyName("id")]
    public string Id { get; init; } = string.Empty;

    [JsonPropertyName("friendlyName")]
    public string FriendlyName { get; init; } = string.Empty;

    [JsonPropertyName("description")]
    public string Description { get; init; } = string.Empty;

    [JsonPropertyName("enumerator")]
    public string Enumerator { get; init; } = string.Empty;

    [JsonPropertyName("pnpInstanceId")]
    public string PnpInstanceId { get; init; } = string.Empty;

    [JsonPropertyName("bluetoothAddress")]
    public string BluetoothAddress { get; init; } = string.Empty;

    [JsonPropertyName("transport")]
    public string Transport { get; init; } = "Unknown";

    [JsonPropertyName("isBluetooth")]
    public bool IsBluetooth { get; init; }

    [JsonPropertyName("isActive")]
    public bool IsActive { get; init; }

    [JsonPropertyName("isDefaultConsole")]
    public bool IsDefaultConsole { get; init; }

    [JsonPropertyName("isDefaultMultimedia")]
    public bool IsDefaultMultimedia { get; init; }

    [JsonPropertyName("supportsAudioClient3")]
    public bool SupportsAudioClient3 { get; init; }

    [JsonPropertyName("batteryPercent")]
    public int BatteryPercent { get; init; } = -1;

    [JsonPropertyName("sampleRate")]
    public uint SampleRate { get; init; }

    [JsonPropertyName("channels")]
    public ushort Channels { get; init; }

    [JsonPropertyName("sampleFormat")]
    public string SampleFormat { get; init; } = "UNKNOWN";

    [JsonPropertyName("minPeriodFrames")]
    public uint MinPeriodFrames { get; init; }

    [JsonPropertyName("defaultPeriodFrames")]
    public uint DefaultPeriodFrames { get; init; }

    public bool HasBattery => BatteryPercent is >= 0 and <= 100;

    public string TransportDisplay => Transport switch
    {
        "BluetoothClassicA2DP" => "Bluetooth Classic (A2DP)",
        "BluetoothHandsFree" => "Bluetooth Hands-Free (HFP)",
        "BluetoothLEAudio" => "Bluetooth LE Audio",
        "WiredOrIntegrated" => "Wired / Integrated",
        "UsbAudio" => "USB Audio",
        "Virtual" => "Virtual Endpoint",
        _ => "Audio Endpoint"
    };

    public string FormatDisplay => SampleRate > 0 ? $"{SampleRate / 1000.0:0.#} kHz • {Channels} ch • {SampleFormat}" : "Unavailable";
}

public sealed record OutputMetricsDto
{
    [JsonPropertyName("endpointId")]
    public string EndpointId { get; init; } = string.Empty;

    [JsonPropertyName("friendlyName")]
    public string FriendlyName { get; init; } = string.Empty;

    [JsonPropertyName("transport")]
    public string Transport { get; init; } = "Unknown";

    [JsonPropertyName("state")]
    public string State { get; init; } = "Idle";

    [JsonPropertyName("sampleRate")]
    public uint SampleRate { get; init; }

    [JsonPropertyName("channels")]
    public ushort Channels { get; init; }

    [JsonPropertyName("usedAudioClient3")]
    public bool UsedAudioClient3 { get; init; }

    [JsonPropertyName("isMuted")]
    public bool IsMuted { get; init; }

    [JsonPropertyName("volume")]
    public double Volume { get; init; } = 1.0;

    [JsonPropertyName("peakLinear")]
    public double PeakLinear { get; init; }

    [JsonPropertyName("manualDelayMs")]
    public double ManualDelayMs { get; init; }

    [JsonPropertyName("bufferFillMs")]
    public double BufferFillMs { get; init; }

    [JsonPropertyName("targetBufferMs")]
    public double TargetBufferMs { get; init; }

    [JsonPropertyName("stackLatencyMs")]
    public double StackLatencyMs { get; init; }

    [JsonPropertyName("devicePeriodMs")]
    public double DevicePeriodMs { get; init; }

    [JsonPropertyName("estimatedTotalLatencyMs")]
    public double EstimatedTotalLatencyMs { get; init; }

    [JsonPropertyName("resampleRatio")]
    public double ResampleRatio { get; init; } = 1.0;

    [JsonPropertyName("driftPpm")]
    public double DriftPpm { get; init; }

    [JsonPropertyName("framesWritten")]
    public ulong FramesWritten { get; init; }

    [JsonPropertyName("underrunEvents")]
    public ulong UnderrunEvents { get; init; }

    [JsonPropertyName("overrunEvents")]
    public ulong OverrunEvents { get; init; }

    [JsonPropertyName("droppedFrames")]
    public ulong DroppedFrames { get; init; }

    [JsonPropertyName("reprimeEvents")]
    public ulong ReprimeEvents { get; init; }

    [JsonPropertyName("reconnectAttempts")]
    public uint ReconnectAttempts { get; init; }

    [JsonPropertyName("lastHresult")]
    public uint LastHresult { get; init; }

    [JsonPropertyName("lastError")]
    public string LastError { get; init; } = string.Empty;
}

public sealed record EngineStatusDto
{
    [JsonPropertyName("isRunning")]
    public bool IsRunning { get; init; }

    [JsonPropertyName("mode")]
    public string Mode { get; init; } = "Idle";

    [JsonPropertyName("captureKind")]
    public string CaptureKind { get; init; } = "EndpointLoopback";

    [JsonPropertyName("defaultEndpointId")]
    public string DefaultEndpointId { get; init; } = string.Empty;

    [JsonPropertyName("engineSampleRate")]
    public uint EngineSampleRate { get; init; } = 48000;

    [JsonPropertyName("engineChannels")]
    public ushort EngineChannels { get; init; } = 2;

    [JsonPropertyName("captureFrames")]
    public ulong CaptureFrames { get; init; }

    [JsonPropertyName("masterVolume")]
    public double MasterVolume { get; init; } = 1.0;

    [JsonPropertyName("masterMuted")]
    public bool MasterMuted { get; init; }

    [JsonPropertyName("osVolumeLinked")]
    public bool OsVolumeLinked { get; init; }

    [JsonPropertyName("note")]
    public string Note { get; init; } = string.Empty;

    [JsonPropertyName("outputs")]
    public List<OutputMetricsDto> Outputs { get; init; } = [];
}

public sealed record CalibrationDeviceResultDto
{
    [JsonPropertyName("endpointId")]
    public string EndpointId { get; init; } = string.Empty;

    [JsonPropertyName("friendlyName")]
    public string FriendlyName { get; init; } = string.Empty;

    [JsonPropertyName("detected")]
    public bool Detected { get; init; }

    [JsonPropertyName("measuredLatencyMs")]
    public double MeasuredLatencyMs { get; init; }

    [JsonPropertyName("appliedDelayMs")]
    public double AppliedDelayMs { get; init; }

    [JsonPropertyName("snr")]
    public double Snr { get; init; }

    [JsonPropertyName("note")]
    public string Note { get; init; } = string.Empty;
}

public sealed record AutoSyncResponseDto
{
    [JsonPropertyName("ok")]
    public bool Ok { get; init; }

    [JsonPropertyName("message")]
    public string Message { get; init; } = string.Empty;

    [JsonPropertyName("results")]
    public List<CalibrationDeviceResultDto> Results { get; init; } = [];
}

public sealed record SavedOutputProfile
{
    public string EndpointId { get; set; } = string.Empty;
    public string DisplayName { get; set; } = string.Empty;
    public bool Selected { get; set; }
    public double Volume { get; set; } = 1.0;
    public bool IsMuted { get; set; }
    public double ManualDelayMs { get; set; }
}

public sealed record AppSettings
{
    public string ThemeMode { get; set; } = "Default"; // Default, Light, Dark
    public string EngineMode { get; set; } = "MirrorLoopback"; // MirrorLoopback, TestTone
    public double TargetBufferMs { get; set; } = 60.0;
    public bool EnableDriftCompensation { get; set; } = true;
    public bool MinimizeToTray { get; set; } = true;
    public bool ShowHandsFreeEndpoints { get; set; } = false;
    public bool StartWithWindows { get; set; } = false;
}
