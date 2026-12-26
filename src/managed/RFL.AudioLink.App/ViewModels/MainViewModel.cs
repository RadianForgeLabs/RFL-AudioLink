using System.Collections.ObjectModel;
using System.Diagnostics;
using System.Text;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media.Imaging;
using RFL.AudioLink.App.Services;
using RFL.AudioLink.Contracts.Models;
using RFL.AudioLink.Contracts.Storage;

namespace RFL.AudioLink.App.ViewModels;

public sealed partial class MainViewModel : ObservableObject, IDisposable
{
    private readonly HostProcessService _host = new();
    private readonly SettingsRepository _settingsRepo = new();
    private readonly MediaControlService _media;
    private readonly DispatcherQueue _dispatcher;
    private readonly Action<ElementTheme> _applyTheme;
    private readonly Action<string> _updateTrayTooltip;

    private CancellationTokenSource? _pollCts;
    private readonly Dictionary<string, CancellationTokenSource> _profileSaveTimers = new(StringComparer.OrdinalIgnoreCase);
    private readonly object _profileLock = new();
    private Dictionary<string, SavedOutputProfile> _profiles = new(StringComparer.OrdinalIgnoreCase);
    private AppSettings _settings = new();
    private bool _loadingSettings;
    private bool _updatingMasterFromEngine;
    private bool _disposed;

    public MainViewModel(
        DispatcherQueue dispatcher,
        Action<ElementTheme> applyTheme,
        Action<string> updateTrayTooltip)
    {
        _dispatcher = dispatcher;
        _applyTheme = applyTheme;
        _updateTrayTooltip = updateTrayTooltip;
        _media = new MediaControlService(dispatcher, ApplyMediaSnapshot);
        DatabasePath = _settingsRepo.DatabasePath;
        PipeName = _host.PipeName;
    }

    public ObservableCollection<DeviceItemViewModel> Devices { get; } = [];

    public string DatabasePath { get; }
    public string PipeName { get; }

    [ObservableProperty]
    public partial bool IsConnected { get; set; }

    [ObservableProperty]
    public partial bool IsRunning { get; set; }

    [ObservableProperty]
    public partial bool IsMasterMuted { get; set; }

    [ObservableProperty]
    public partial double MasterVolumePercent { get; set; } = 100.0;

    [ObservableProperty]
    public partial bool OsVolumeLinked { get; set; }

    [ObservableProperty]
    public partial bool IsCalibrating { get; set; }

    [ObservableProperty]
    public partial string MediaTitle { get; set; } = "No media playing";

    [ObservableProperty]
    public partial string MediaArtist { get; set; } = "Play music or video to control it here";

    [ObservableProperty]
    public partial string MediaSourceApp { get; set; } = string.Empty;

    [ObservableProperty]
    public partial bool IsMediaPlaying { get; set; }

    [ObservableProperty]
    public partial bool HasMediaSession { get; set; }

    [ObservableProperty]
    public partial BitmapImage? MediaThumbnail { get; set; }

    [ObservableProperty]
    public partial string StatusHeadline { get; set; } = "Starting engine host…";

    [ObservableProperty]
    public partial string CaptureInfoLine { get; set; } = "Idle";

    [ObservableProperty]
    public partial string BannerMessage { get; set; } = string.Empty;

    [ObservableProperty]
    public partial string ErrorMessage { get; set; } = string.Empty;

    [ObservableProperty]
    public partial int SelectedModeIndex { get; set; } // 0 = MirrorLoopback, 1 = TestTone, 2 = VirtualEndpoint

    [ObservableProperty]
    public partial string VirtualEndpointId { get; set; } = string.Empty;

    [ObservableProperty]
    public partial string VirtualEndpointName { get; set; } = string.Empty;

    [ObservableProperty]
    public partial int SelectedThemeIndex { get; set; } // 0 = System, 1 = Light, 2 = Dark

    [ObservableProperty]
    public partial double TargetBufferMs { get; set; } = 60.0;

    [ObservableProperty]
    public partial bool EnableDriftCompensation { get; set; } = true;

    [ObservableProperty]
    public partial bool ShowHandsFreeEndpoints { get; set; }

    [ObservableProperty]
    public partial bool MinimizeToTray { get; set; } = true;

    [ObservableProperty]
    public partial bool StartWithWindows { get; set; }

    [ObservableProperty]
    public partial string DiagnosticStatus { get; set; } = string.Empty;

    [ObservableProperty]
    public partial string HotkeyLabel { get; set; } = "Alt+R";

    public string PrimaryButtonText => IsRunning ? "Stop Streaming" : "Start Multi-Audio";
    public string PrimaryButtonGlyph => IsRunning ? "\uE71A" : "\uE768";
    public string MasterMuteLabel => IsMasterMuted ? "Unmute" : "Mute All";
    public string MasterMuteGlyph => IsMasterMuted ? "\uE74F" : "\uE767";
    public string MasterVolumeLabel => $"{Math.Round(MasterVolumePercent)}%";
    public string AutoSyncLabel => IsCalibrating ? "Syncing…" : "Auto Sync";
    public string MediaPlayPauseGlyph => IsMediaPlaying ? "\uE769" : "\uE768";
    public Visibility MediaThumbVisibility => MediaThumbnail is not null ? Visibility.Visible : Visibility.Collapsed;
    public Visibility MediaFallbackIconVisibility => MediaThumbnail is null ? Visibility.Visible : Visibility.Collapsed;
    public Visibility MediaSourceVisibility => string.IsNullOrWhiteSpace(MediaSourceApp) ? Visibility.Collapsed : Visibility.Visible;
    public string TargetBufferLabel => $"{Math.Round(TargetBufferMs)} ms";
    public string OutputSlotSummary
    {
        get
        {
            int count = Devices.Count(d => d.IsSelected);
            return count <= 4 ? $"{count} / 4 slots" : $"{count} / 8 max";
        }
    }
    public Visibility BannerVisibility => string.IsNullOrWhiteSpace(BannerMessage) ? Visibility.Collapsed : Visibility.Visible;
    public Visibility ErrorVisibility => string.IsNullOrWhiteSpace(ErrorMessage) ? Visibility.Collapsed : Visibility.Visible;

    public string GetTrayStatusSummary()
    {
        if (!IsConnected) return "RFL AudioLink — Disconnected";
        if (!IsRunning) return "RFL AudioLink — Ready (Idle)";
        int count = Devices.Count(d => d.IsSelected);
        return $"RFL AudioLink — Streaming to {count} output(s)" + (IsMasterMuted ? " (Muted)" : string.Empty);
    }

    public async Task InitializeAsync()
    {
        _loadingSettings = true;
        try
        {
            _settingsRepo.Initialize();
            _settings = _settingsRepo.LoadSettings();
            _profiles = _settingsRepo.LoadProfiles();

            SelectedModeIndex = _settings.EngineMode switch
            {
                "TestTone" => 1,
                "IndependentSplit" => 2,
                _ => 0
            };
            SelectedThemeIndex = _settings.ThemeMode switch
            {
                "Light" => 1,
                "Dark" => 2,
                _ => 0
            };
            TargetBufferMs = _settings.TargetBufferMs;
            EnableDriftCompensation = _settings.EnableDriftCompensation;
            ShowHandsFreeEndpoints = _settings.ShowHandsFreeEndpoints;
            MinimizeToTray = _settings.MinimizeToTray;
            StartWithWindows = _settings.StartWithWindows;
            ApplyCurrentTheme();
        }
        finally
        {
            _loadingSettings = false;
        }

        try
        {
            await _host.EnsureConnectedAsync();
            IsConnected = true;
            ErrorMessage = string.Empty;
            StatusHeadline = "Ready — Select 2 to 4 audio outputs (up to 8 max)";
            await RefreshDevicesAsync();
            // Auto-select Virtual Endpoint (Full Sync) if the RFL AudioLink virtual speaker is currently
            // the active Windows default output device so users get symmetric multi-BT routing in one click.
            if (SelectedModeIndex == 0 && !string.IsNullOrWhiteSpace(VirtualEndpointId))
            {
                var all = await _host.Client.ListDevicesAsync(activeOnly: true, probeClient3: false);
                var virt = all.FirstOrDefault(d => string.Equals(d.Id, VirtualEndpointId, StringComparison.OrdinalIgnoreCase));
                if (virt is { IsDefaultMultimedia: true } or { IsDefaultConsole: true })
                {
                    SelectedModeIndex = 2;
                }
            }
            StartPollingLoop();
        }
        catch (Exception ex)
        {
            IsConnected = false;
            StatusHeadline = "Engine host unavailable";
            ErrorMessage = ex.Message;
        }

        _ = _media.InitializeAsync();
    }

    private void ApplyMediaSnapshot(MediaSessionSnapshot snap)
    {
        HasMediaSession = snap.HasSession;
        MediaTitle = snap.Title;
        MediaArtist = snap.Artist;
        MediaSourceApp = snap.SourceApp;
        IsMediaPlaying = snap.IsPlaying;
        MediaThumbnail = snap.Thumbnail;
        OnPropertyChanged(nameof(MediaPlayPauseGlyph));
        OnPropertyChanged(nameof(MediaThumbVisibility));
        OnPropertyChanged(nameof(MediaFallbackIconVisibility));
        OnPropertyChanged(nameof(MediaSourceVisibility));
    }

    [RelayCommand]
    private Task MediaPlayPauseAsync() => _media.TogglePlayPauseAsync();

    [RelayCommand]
    private Task MediaNextAsync() => _media.NextAsync();

    [RelayCommand]
    private Task MediaPreviousAsync() => _media.PreviousAsync();

    [RelayCommand]
    private async Task AutoSyncAsync()
    {
        if (!IsConnected || !IsRunning || IsCalibrating)
        {
            if (!IsRunning)
            {
                ErrorMessage = "Start streaming first, then click Auto Sync to measure headset latencies.";
            }
            return;
        }

        ErrorMessage = string.Empty;
        IsCalibrating = true;
        OnPropertyChanged(nameof(AutoSyncLabel));
        BannerMessage = "Auto Sync listening via microphone — playing short quiet chirps through each headset one at a time…";

        try
        {
            var resp = await _host.Client.AutoSyncAsync();
            if (resp.Ok)
            {
                BannerMessage = resp.Message;
                foreach (var r in resp.Results.Where(x => x.Detected))
                {
                    var vm = Devices.FirstOrDefault(d => string.Equals(d.EndpointId, r.EndpointId, StringComparison.OrdinalIgnoreCase));
                    if (vm is not null)
                    {
                        vm.DelayMs = Math.Round(r.AppliedDelayMs);
                    }
                }
            }
            else
            {
                ErrorMessage = resp.Message;
            }
        }
        catch (Exception ex)
        {
            ErrorMessage = $"Auto Sync failed: {ex.Message}";
        }
        finally
        {
            IsCalibrating = false;
            OnPropertyChanged(nameof(AutoSyncLabel));
        }
    }

    partial void OnMasterVolumePercentChanged(double value)
    {
        OnPropertyChanged(nameof(MasterVolumeLabel));
        if (!_updatingMasterFromEngine && IsConnected)
        {
            double scalar = Math.Clamp(value / 100.0, 0.0, 1.0);
            _ = Task.Run(async () =>
            {
                try { await _host.Client.SetMasterVolumeAsync(scalar); } catch { }
            });
        }
    }

    private AudioDeviceDto? FindVirtualCaptureEndpoint(IEnumerable<AudioDeviceDto> list)
    {
        return list.FirstOrDefault(d =>
                   d.Transport == "Virtual" &&
                   d.FriendlyName.Contains("RFL AudioLink", StringComparison.OrdinalIgnoreCase))
               ?? list.FirstOrDefault(d =>
                   d.Transport == "Virtual" &&
                   d.FriendlyName.Contains("CABLE", StringComparison.OrdinalIgnoreCase))
               ?? list.FirstOrDefault(d => d.Transport == "Virtual");
    }

    private List<AudioDeviceDto> FilterDisplayDevices(List<AudioDeviceDto> list)
    {
        var virt = FindVirtualCaptureEndpoint(list);
        VirtualEndpointId = virt?.Id ?? string.Empty;
        VirtualEndpointName = virt?.FriendlyName ?? string.Empty;

        return list.Where(d =>
        {
            if (!ShowHandsFreeEndpoints && d.Transport == "BluetoothHandsFree")
            {
                return false;
            }
            // Hide the virtual capture sink from output checkboxes when using Virtual Endpoint mode
            // (prevents accidental self-routing feedback loops).
            if (SelectedModeIndex == 2 && virt is not null &&
                string.Equals(d.Id, virt.Id, StringComparison.OrdinalIgnoreCase))
            {
                return false;
            }
            return true;
        }).ToList();
    }

    [RelayCommand]
    private async Task RefreshDevicesAsync()
    {
        if (!IsConnected) return;
        try
        {
            var list = await _host.Client.ListDevicesAsync(activeOnly: true, probeClient3: true);
            var filtered = FilterDisplayDevices(list);

            var activeIds = filtered.Select(d => d.Id).ToHashSet(StringComparer.OrdinalIgnoreCase);

            // Remove disappeared endpoints.
            for (int i = Devices.Count - 1; i >= 0; --i)
            {
                if (!activeIds.Contains(Devices[i].EndpointId))
                {
                    Devices.RemoveAt(i);
                }
            }

            // Upsert existing/new endpoints while preserving user settings.
            bool autoSelectedDefaults = Devices.Count == 0 && _profiles.Count == 0;
            foreach (var dto in filtered)
            {
                var existing = Devices.FirstOrDefault(d => string.Equals(d.EndpointId, dto.Id, StringComparison.OrdinalIgnoreCase));
                if (existing is not null)
                {
                    existing.UpdateMetadata(dto);
                    continue;
                }

                var vm = new DeviceItemViewModel(
                    dto,
                    HandleSelectionChangedAsync,
                    HandleVolumeChangedAsync,
                    HandleMuteChangedAsync,
                    HandleDelayChangedAsync);

                if (_profiles.TryGetValue(dto.Id, out var saved))
                {
                    vm.ApplySavedProfile(saved);
                }
                else if (autoSelectedDefaults && (dto.Transport is "BluetoothClassicA2DP" or "BluetoothLEAudio"))
                {
                    vm.ApplySavedProfile(new SavedOutputProfile
                    {
                        EndpointId = dto.Id,
                        DisplayName = dto.FriendlyName,
                        Selected = true,
                        Volume = 1.0,
                        IsMuted = false,
                        ManualDelayMs = 0.0
                    });
                }

                Devices.Add(vm);
            }

            _updateTrayTooltip(GetTrayStatusSummary());
            OnPropertyChanged(nameof(OutputSlotSummary));
        }
        catch (Exception ex)
        {
            ErrorMessage = ex.Message;
        }
    }

    [RelayCommand]
    private async Task ToggleStreamingAsync()
    {
        if (!IsConnected) return;
        ErrorMessage = string.Empty;

        if (IsRunning)
        {
            try
            {
                await _host.Client.StopAsync();
                IsRunning = false;
                BannerMessage = string.Empty;
                CaptureInfoLine = "Stopped";
                StatusHeadline = "Stopped";
                foreach (var d in Devices)
                {
                    d.ApplyTelemetry(null);
                }
                NotifyStateProperties();
            }
            catch (Exception ex)
            {
                ErrorMessage = ex.Message;
            }
            return;
        }

        var selected = Devices.Where(d => d.IsSelected).ToList();
        if (selected.Count == 0)
        {
            ErrorMessage = "Select at least one output device before starting.";
            return;
        }

        try
        {
            string mode = SelectedModeIndex switch
            {
                1 => "TestTone",
                2 => "IndependentSplit",
                _ => "MirrorLoopback"
            };
            string? captureId = null;
            if (SelectedModeIndex == 2)
            {
                if (string.IsNullOrWhiteSpace(VirtualEndpointId))
                {
                    ErrorMessage = "No virtual audio output endpoint detected. Install RFL AudioLink Virtual Speaker (or switch to Mirror System Audio).";
                    return;
                }
                captureId = VirtualEndpointId;
            }
            var status = await _host.Client.StartAsync(
                mode,
                selected.Select(s => s.EndpointId),
                TargetBufferMs,
                EnableDriftCompensation,
                captureId);

            // Push persisted per-device volume, mute, and delay immediately.
            foreach (var d in selected)
            {
                await _host.Client.SetVolumeAsync(d.EndpointId, d.VolumePercent / 100.0);
                await _host.Client.SetMutedAsync(d.EndpointId, d.IsMuted);
                await _host.Client.SetDelayMsAsync(d.EndpointId, d.DelayMs);
            }

            ApplyEngineStatus(status);
        }
        catch (Exception ex)
        {
            ErrorMessage = ex.Message;
        }
    }

    [RelayCommand]
    private async Task ToggleMasterMuteAsync()
    {
        IsMasterMuted = !IsMasterMuted;
        OnPropertyChanged(nameof(MasterMuteLabel));
        OnPropertyChanged(nameof(MasterMuteGlyph));
        if (IsConnected)
        {
            try
            {
                await _host.Client.SetMasterMuteAsync(IsMasterMuted);
            }
            catch (Exception ex)
            {
                ErrorMessage = ex.Message;
            }
        }
        _updateTrayTooltip(GetTrayStatusSummary());
    }

    private async Task HandleSelectionChangedAsync(DeviceItemViewModel vm)
    {
        OnPropertyChanged(nameof(OutputSlotSummary));
        SaveProfile(vm, immediate: true);
        if (!IsConnected || !IsRunning)
        {
            _updateTrayTooltip(GetTrayStatusSummary());
            return;
        }

        try
        {
            if (vm.IsSelected)
            {
                await _host.Client.AddOutputAsync(vm.EndpointId, vm.VolumePercent / 100.0, vm.IsMuted, vm.DelayMs);
            }
            else
            {
                await _host.Client.RemoveOutputAsync(vm.EndpointId);
                vm.ApplyTelemetry(null);
            }
        }
        catch (Exception ex)
        {
            ErrorMessage = ex.Message;
        }
        _updateTrayTooltip(GetTrayStatusSummary());
    }

    private async Task HandleVolumeChangedAsync(DeviceItemViewModel vm)
    {
        SaveProfile(vm);
        if (IsConnected && IsRunning && vm.IsSelected)
        {
            try
            {
                await _host.Client.SetVolumeAsync(vm.EndpointId, vm.VolumePercent / 100.0);
            }
            catch { /* Polling reports errors cleanly */ }
        }
    }

    private async Task HandleMuteChangedAsync(DeviceItemViewModel vm)
    {
        SaveProfile(vm);
        if (IsConnected && IsRunning && vm.IsSelected)
        {
            try
            {
                await _host.Client.SetMutedAsync(vm.EndpointId, vm.IsMuted);
            }
            catch { }
        }
    }

    private async Task HandleDelayChangedAsync(DeviceItemViewModel vm)
    {
        SaveProfile(vm);
        if (IsConnected && IsRunning && vm.IsSelected)
        {
            try
            {
                await _host.Client.SetDelayMsAsync(vm.EndpointId, vm.DelayMs);
            }
            catch { }
        }
    }

    private void SaveProfile(DeviceItemViewModel vm, bool immediate = false)
    {
        var profile = new SavedOutputProfile
        {
            EndpointId = vm.EndpointId,
            DisplayName = vm.FriendlyName,
            Selected = vm.IsSelected,
            Volume = vm.VolumePercent / 100.0,
            IsMuted = vm.IsMuted,
            ManualDelayMs = vm.DelayMs
        };

        CancellationTokenSource? cts = null;
        lock (_profileLock)
        {
            _profiles[vm.EndpointId] = profile;
            if (!immediate)
            {
                if (_profileSaveTimers.TryGetValue(vm.EndpointId, out var prev))
                {
                    prev.Cancel();
                    prev.Dispose();
                }
                cts = new CancellationTokenSource();
                _profileSaveTimers[vm.EndpointId] = cts;
            }
        }

        if (immediate)
        {
            _ = Task.Run(() =>
            {
                try { _settingsRepo.UpsertProfile(profile); } catch { }
            });
            return;
        }

        var token = cts!.Token;
        _ = Task.Run(async () =>
        {
            try
            {
                await Task.Delay(250, token).ConfigureAwait(false);
                _settingsRepo.UpsertProfile(profile);
            }
            catch (OperationCanceledException) { }
            catch { }
        }, token);
    }

    private void PersistSettings()
    {
        if (_loadingSettings) return;
        _settings.EngineMode = SelectedModeIndex switch
        {
            1 => "TestTone",
            2 => "IndependentSplit",
            _ => "MirrorLoopback"
        };
        _settings.ThemeMode = SelectedThemeIndex switch
        {
            1 => "Light",
            2 => "Dark",
            _ => "Default"
        };
        _settings.TargetBufferMs = TargetBufferMs;
        _settings.EnableDriftCompensation = EnableDriftCompensation;
        _settings.ShowHandsFreeEndpoints = ShowHandsFreeEndpoints;
        _settings.MinimizeToTray = MinimizeToTray;
        _settings.StartWithWindows = StartWithWindows;
        try
        {
            _settingsRepo.SaveSettings(_settings);
        }
        catch { }
    }

    [RelayCommand]
    private void OpenSoundSettings()
    {
        try
        {
            Process.Start(new ProcessStartInfo("ms-settings:sound") { UseShellExecute = true });
        }
        catch (Exception ex)
        {
            ErrorMessage = $"Could not open Windows Sound Settings: {ex.Message}";
        }
    }

    [RelayCommand]
    private async Task ExportDiagnosticsAsync()
    {
        try
        {
            string dir = Path.GetDirectoryName(DatabasePath) ?? AppContext.BaseDirectory;
            Directory.CreateDirectory(dir);
            string path = Path.Combine(dir, $"diagnostics-{DateTime.Now:yyyyMMdd-HHmmss}.md");

            var sb = new StringBuilder();
            sb.AppendLine("# RFL AudioLink Diagnostics Report");
            sb.AppendLine();
            sb.AppendLine($"- **Generated**: {DateTimeOffset.Now:O}");
            sb.AppendLine($"- **OS**: {Environment.OSVersion.VersionString} (64-bit: {Environment.Is64BitOperatingSystem})");
            sb.AppendLine($"- **Engine Connected**: {IsConnected}");
            sb.AppendLine($"- **Engine Running**: {IsRunning}");
            sb.AppendLine($"- **Capture Info**: {CaptureInfoLine}");
            sb.AppendLine($"- **Selected Outputs**: {Devices.Count(d => d.IsSelected)}");
            sb.AppendLine($"- **Settings DB**: `{DatabasePath}`");
            sb.AppendLine($"- **IPC Pipe**: `{PipeName}`");
            sb.AppendLine();
            sb.AppendLine("| Device | Transport | Format | Battery | Selected | State | Vol | Delay | Error |");
            sb.AppendLine("|---|---|---|---|---|---|---|---|---|");
            foreach (var d in Devices)
            {
                string batt = d.BatteryPercent is >= 0 and <= 100 ? $"{d.BatteryPercent}%" : "N/A";
                sb.AppendLine($"| {d.FriendlyName} | {d.TransportDisplay} | {d.FormatDisplay} | {batt} | {d.IsSelected} | {d.PipelineState} | {d.VolumeLabel} | {d.DelayLabel} | {d.LastError} |");
            }

            if (IsConnected)
            {
                var st = await _host.Client.GetStatusAsync();
                sb.AppendLine();
                sb.AppendLine("## Live Output Pipelines");
                foreach (var o in st.Outputs)
                {
                    sb.AppendLine($"- **{o.FriendlyName}** (`{o.State}`): frames={o.FramesWritten}, fill={o.BufferFillMs:0.0}/{o.TargetBufferMs:0.0} ms, drift={o.DriftPpm:+0.0;-0.0;0.0} ppm, UR={o.UnderrunEvents}, OR={o.OverrunEvents}, drops={o.DroppedFrames}, reconnects={o.ReconnectAttempts}");
                }
            }

            await File.WriteAllTextAsync(path, sb.ToString(), new UTF8Encoding(false));
            DiagnosticStatus = $"Saved: {Path.GetFileName(path)}";
            BannerMessage = $"Diagnostics exported to {path}";
        }
        catch (Exception ex)
        {
            ErrorMessage = $"Failed to export diagnostics: {ex.Message}";
        }
    }

    partial void OnSelectedModeIndexChanged(int value)
    {
        PersistSettings();
        if (!_loadingSettings)
        {
            if (value == 2)
            {
                BannerMessage = string.IsNullOrWhiteSpace(VirtualEndpointId)
                    ? "Virtual Endpoint mode: RFL AudioLink Virtual Speaker driver is not installed yet. Switch to Mirror System Audio or install the driver."
                    : $"Virtual Endpoint ready — choose \"{VirtualEndpointName}\" in Windows Sound output (Win+Ctrl+V) to route all system audio with independent delay on every Bluetooth headset.";
            }
            else if (!IsRunning)
            {
                BannerMessage = string.Empty;
            }
            _ = RefreshDevicesAsync();
        }
    }
    partial void OnSelectedThemeIndexChanged(int value)
    {
        PersistSettings();
        ApplyCurrentTheme();
    }
    partial void OnTargetBufferMsChanged(double value)
    {
        OnPropertyChanged(nameof(TargetBufferLabel));
        PersistSettings();
    }
    partial void OnEnableDriftCompensationChanged(bool value) => PersistSettings();
    partial void OnMinimizeToTrayChanged(bool value) => PersistSettings();
    partial void OnStartWithWindowsChanged(bool value)
    {
        PersistSettings();
        if (!_loadingSettings)
        {
            try
            {
                StartupService.SetEnabled(value);
            }
            catch (Exception ex)
            {
                ErrorMessage = $"Could not update startup setting: {ex.Message}";
            }
        }
    }
    partial void OnShowHandsFreeEndpointsChanged(bool value)
    {
        PersistSettings();
        if (!_loadingSettings)
        {
            _ = RefreshDevicesAsync();
        }
    }

    partial void OnIsRunningChanged(bool value) => NotifyStateProperties();
    partial void OnBannerMessageChanged(string value) => OnPropertyChanged(nameof(BannerVisibility));
    partial void OnErrorMessageChanged(string value) => OnPropertyChanged(nameof(ErrorVisibility));

    private void ApplyCurrentTheme()
    {
        var theme = SelectedThemeIndex switch
        {
            1 => ElementTheme.Light,
            2 => ElementTheme.Dark,
            _ => ElementTheme.Default
        };
        _applyTheme(theme);
    }

    private void NotifyStateProperties()
    {
        OnPropertyChanged(nameof(PrimaryButtonText));
        OnPropertyChanged(nameof(PrimaryButtonGlyph));
        OnPropertyChanged(nameof(MasterMuteLabel));
        _updateTrayTooltip(GetTrayStatusSummary());
    }

    private void StartPollingLoop()
    {
        _pollCts?.Cancel();
        _pollCts = new CancellationTokenSource();
        var token = _pollCts.Token;

        _ = Task.Run(async () =>
        {
            int tick = 0;
            while (!token.IsCancellationRequested)
            {
                try
                {
                    await Task.Delay(IsRunning ? 250 : 1200, token).ConfigureAwait(false);
                    var status = await _host.Client.GetStatusAsync(token).ConfigureAwait(false);
                    bool shouldRefreshDevices = (tick % (IsRunning ? 12 : 3) == 0);
                    List<AudioDeviceDto>? refreshed = null;
                    if (shouldRefreshDevices)
                    {
                        refreshed = await _host.Client.ListDevicesAsync(true, true, token).ConfigureAwait(false);
                    }

                    _dispatcher.TryEnqueue(() =>
                    {
                        ApplyEngineStatus(status);
                        if (refreshed is not null)
                        {
                            MergeDevicesOnUi(refreshed);
                        }
                    });
                    ++tick;
                }
                catch (OperationCanceledException)
                {
                    break;
                }
                catch (Exception ex)
                {
                    _dispatcher.TryEnqueue(() =>
                    {
                        IsConnected = false;
                        StatusHeadline = "Lost connection to engine host";
                        ErrorMessage = ex.Message;
                    });
                    break;
                }
            }
        }, token);
    }

    private void ApplyEngineStatus(EngineStatusDto status)
    {
        IsRunning = status.IsRunning;
        OsVolumeLinked = status.OsVolumeLinked;
        _updatingMasterFromEngine = true;
        try
        {
            double pct = Math.Round(Math.Clamp(status.MasterVolume, 0.0, 1.0) * 100.0);
            if (Math.Abs(MasterVolumePercent - pct) >= 1.0)
            {
                MasterVolumePercent = pct;
            }
            if (IsMasterMuted != status.MasterMuted)
            {
                IsMasterMuted = status.MasterMuted;
                OnPropertyChanged(nameof(MasterMuteLabel));
                OnPropertyChanged(nameof(MasterMuteGlyph));
            }
        }
        finally
        {
            _updatingMasterFromEngine = false;
        }
        if (!IsCalibrating && !string.IsNullOrEmpty(status.Note))
        {
            BannerMessage = status.Note;
        }
        if (status.IsRunning)
        {
            string source = status.Mode switch
            {
                "TestTone" => "Test Chime (-24 dBFS)",
                "IndependentSplit" => !string.IsNullOrWhiteSpace(VirtualEndpointName) ? $"Virtual: {VirtualEndpointName}" : "Virtual Endpoint",
                _ => status.CaptureKind
            };
            CaptureInfoLine = $"{source}  •  {status.EngineSampleRate / 1000.0:0.#} kHz  •  Frames {status.CaptureFrames:N0}";
            int streaming = status.Outputs.Count(o => o.State == "Running");
            int direct = status.Outputs.Count(o => o.State == "SkippedDefaultMirror");
            StatusHeadline = direct > 0
                ? $"Active — {streaming} mirrored + {direct} OS direct"
                : $"Active — {streaming} streaming output(s)";
        }
        else
        {
            CaptureInfoLine = "Idle";
            StatusHeadline = "Ready — Select 2 to 4 audio outputs (up to 8 max)";
        }

        var byId = status.Outputs.ToDictionary(o => o.EndpointId, StringComparer.OrdinalIgnoreCase);
        foreach (var d in Devices)
        {
            d.ApplyTelemetry(byId.TryGetValue(d.EndpointId, out var m) ? m : null);
        }
        OnPropertyChanged(nameof(OutputSlotSummary));
        _updateTrayTooltip(GetTrayStatusSummary());
    }

    private void MergeDevicesOnUi(List<AudioDeviceDto> list)
    {
        var filtered = FilterDisplayDevices(list);
        var ids = filtered.Select(d => d.Id).ToHashSet(StringComparer.OrdinalIgnoreCase);

        for (int i = Devices.Count - 1; i >= 0; --i)
        {
            if (!ids.Contains(Devices[i].EndpointId))
            {
                Devices.RemoveAt(i);
            }
        }
        foreach (var dto in filtered)
        {
            var existing = Devices.FirstOrDefault(d => string.Equals(d.EndpointId, dto.Id, StringComparison.OrdinalIgnoreCase));
            if (existing is not null)
            {
                existing.UpdateMetadata(dto);
            }
            else
            {
                var vm = new DeviceItemViewModel(
                    dto,
                    HandleSelectionChangedAsync,
                    HandleVolumeChangedAsync,
                    HandleMuteChangedAsync,
                    HandleDelayChangedAsync);
                if (_profiles.TryGetValue(dto.Id, out var saved))
                {
                    vm.ApplySavedProfile(saved);
                }
                Devices.Add(vm);
            }
        }
    }

    public async Task ShutdownAsync()
    {
        _pollCts?.Cancel();
        await _host.ShutdownAsync();
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        _media.Dispose();
        lock (_profileLock)
        {
            foreach (var cts in _profileSaveTimers.Values)
            {
                cts.Cancel();
                cts.Dispose();
            }
            _profileSaveTimers.Clear();
        }
        _pollCts?.Cancel();
        _pollCts?.Dispose();
        _host.Dispose();
    }
}
