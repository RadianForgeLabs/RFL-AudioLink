using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Microsoft.UI.Xaml;
using RFL.AudioLink.Contracts.Models;

namespace RFL.AudioLink.App.ViewModels;

public sealed partial class DeviceItemViewModel : ObservableObject
{
    private readonly Func<DeviceItemViewModel, Task> _onSelectionChanged;
    private readonly Func<DeviceItemViewModel, Task> _onVolumeChanged;
    private readonly Func<DeviceItemViewModel, Task> _onMuteChanged;
    private readonly Func<DeviceItemViewModel, Task> _onDelayChanged;
    private bool _suppressCallbacks;

    public DeviceItemViewModel(
        AudioDeviceDto dto,
        Func<DeviceItemViewModel, Task> onSelectionChanged,
        Func<DeviceItemViewModel, Task> onVolumeChanged,
        Func<DeviceItemViewModel, Task> onMuteChanged,
        Func<DeviceItemViewModel, Task> onDelayChanged)
    {
        EndpointId = dto.Id;
        _onSelectionChanged = onSelectionChanged;
        _onVolumeChanged = onVolumeChanged;
        _onMuteChanged = onMuteChanged;
        _onDelayChanged = onDelayChanged;
        UpdateMetadata(dto);
    }

    public string EndpointId { get; }

    [ObservableProperty]
    public partial string FriendlyName { get; set; } = string.Empty;

    [ObservableProperty]
    public partial string TransportDisplay { get; set; } = string.Empty;

    [ObservableProperty]
    public partial string FormatDisplay { get; set; } = string.Empty;

    [ObservableProperty]
    public partial string BluetoothAddress { get; set; } = string.Empty;

    [ObservableProperty]
    public partial bool IsBluetooth { get; set; }

    [ObservableProperty]
    public partial bool IsDefault { get; set; }

    [ObservableProperty]
    public partial bool SupportsAudioClient3 { get; set; }

    [ObservableProperty]
    public partial int BatteryPercent { get; set; } = -1;

    [ObservableProperty]
    public partial bool IsSelected { get; set; }

    [ObservableProperty]
    public partial double VolumePercent { get; set; } = 100.0;

    [ObservableProperty]
    public partial bool IsMuted { get; set; }

    [ObservableProperty]
    public partial double DelayMs { get; set; }

    [ObservableProperty]
    public partial string PipelineState { get; set; } = "Idle";

    [ObservableProperty]
    public partial double PeakPercent { get; set; }

    [ObservableProperty]
    public partial string TelemetryLine { get; set; } = string.Empty;

    [ObservableProperty]
    public partial string LastError { get; set; } = string.Empty;

    public Visibility BatteryVisibility => BatteryPercent is >= 0 and <= 100 ? Visibility.Visible : Visibility.Collapsed;
    public string BatteryLabel => BatteryPercent is >= 0 and <= 100 ? $"{BatteryPercent}%" : string.Empty;
    public Visibility DefaultBadgeVisibility => IsDefault ? Visibility.Visible : Visibility.Collapsed;
    public Visibility AddressVisibility => string.IsNullOrEmpty(BluetoothAddress) ? Visibility.Collapsed : Visibility.Visible;
    public Visibility ErrorVisibility => string.IsNullOrWhiteSpace(LastError) ? Visibility.Collapsed : Visibility.Visible;
    public Visibility TelemetryVisibility => string.IsNullOrWhiteSpace(TelemetryLine) ? Visibility.Collapsed : Visibility.Visible;
    public string VolumeLabel => $"{Math.Round(VolumePercent)}%";
    public string DelayLabel => $"{Math.Round(DelayMs)} ms";
    public string MuteGlyph => IsMuted ? "\uE74F" : "\uE767";

    [RelayCommand]
    private void ResetDelay()
    {
        DelayMs = 0.0;
    }

    public string StateBadgeLabel => PipelineState switch
    {
        "Running" => "Streaming",
        "SkippedDefaultMirror" => "OS Default (Direct)",
        "Reconnecting" => "Reconnecting…",
        "Error" => "Error",
        "Starting" => "Starting…",
        _ => IsSelected ? "Ready" : "Available"
    };

    public void ApplySavedProfile(SavedOutputProfile profile)
    {
        _suppressCallbacks = true;
        try
        {
            IsSelected = profile.Selected;
            VolumePercent = Math.Clamp(profile.Volume * 100.0, 0.0, 150.0);
            IsMuted = profile.IsMuted;
            DelayMs = Math.Clamp(profile.ManualDelayMs, 0.0, 500.0);
        }
        finally
        {
            _suppressCallbacks = false;
        }
    }

    public void UpdateMetadata(AudioDeviceDto dto)
    {
        // ObservableProperty only raises PropertyChanged when values actually change.
        FriendlyName = dto.FriendlyName;
        TransportDisplay = dto.TransportDisplay;
        FormatDisplay = dto.FormatDisplay;
        BluetoothAddress = dto.BluetoothAddress;
        IsBluetooth = dto.IsBluetooth;
        IsDefault = dto.IsDefaultMultimedia || dto.IsDefaultConsole;
        SupportsAudioClient3 = dto.SupportsAudioClient3;
        BatteryPercent = dto.BatteryPercent;
    }

    public void ApplyTelemetry(OutputMetricsDto? m)
    {
        if (m is null)
        {
            PipelineState = "Idle";
            PeakPercent = 0.0;
            TelemetryLine = string.Empty;
            LastError = string.Empty;
            return;
        }

        PipelineState = m.State;
        // Scale subtle peaks visually with sqrt curve for crisp meter readability.
        double peak = Math.Round(Math.Clamp(Math.Sqrt(Math.Max(0.0, m.PeakLinear)) * 100.0, 0.0, 100.0), 1);
        PeakPercent = peak;
        LastError = m.State == "SkippedDefaultMirror" ? string.Empty : m.LastError;
        TelemetryLine = m.State == "Running"
            ? $"Frames {m.FramesWritten:N0}  •  Fill {m.BufferFillMs:0.0}/{m.TargetBufferMs:0.0} ms  •  Drift {m.DriftPpm:+0.0;-0.0;0.0} ppm  •  UR {m.UnderrunEvents}  •  Drop {m.DroppedFrames}"
            : (m.ReconnectAttempts > 0 ? $"Reconnect attempts: {m.ReconnectAttempts}" : string.Empty);
    }

    partial void OnBatteryPercentChanged(int value)
    {
        OnPropertyChanged(nameof(BatteryVisibility));
        OnPropertyChanged(nameof(BatteryLabel));
    }

    partial void OnIsDefaultChanged(bool value) => OnPropertyChanged(nameof(DefaultBadgeVisibility));
    partial void OnBluetoothAddressChanged(string value) => OnPropertyChanged(nameof(AddressVisibility));
    partial void OnLastErrorChanged(string value) => OnPropertyChanged(nameof(ErrorVisibility));
    partial void OnTelemetryLineChanged(string value) => OnPropertyChanged(nameof(TelemetryVisibility));
    partial void OnPipelineStateChanged(string value) => OnPropertyChanged(nameof(StateBadgeLabel));

    partial void OnIsSelectedChanged(bool value)
    {
        OnPropertyChanged(nameof(StateBadgeLabel));
        if (!_suppressCallbacks)
        {
            _ = _onSelectionChanged(this);
        }
    }

    partial void OnVolumePercentChanged(double value)
    {
        OnPropertyChanged(nameof(VolumeLabel));
        if (!_suppressCallbacks)
        {
            _ = _onVolumeChanged(this);
        }
    }

    partial void OnIsMutedChanged(bool value)
    {
        OnPropertyChanged(nameof(MuteGlyph));
        if (!_suppressCallbacks)
        {
            _ = _onMuteChanged(this);
        }
    }

    partial void OnDelayMsChanged(double value)
    {
        OnPropertyChanged(nameof(DelayLabel));
        if (!_suppressCallbacks)
        {
            _ = _onDelayChanged(this);
        }
    }
}
