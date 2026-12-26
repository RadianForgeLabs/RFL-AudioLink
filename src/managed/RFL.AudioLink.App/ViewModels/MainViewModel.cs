using System.Collections.ObjectModel;
using System.Runtime.InteropServices;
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
    public const string AppVersion = "1.0.0-beta.1";
    public const string GitHubRepoUrl = "https://github.com/RadianForgeLabs/RFL-AudioLink";
    public const string GitHubIssuesUrl = "https://github.com/RadianForgeLabs/RFL-AudioLink/issues";

    private readonly HostProcessService _host = new();
    private readonly SettingsRepository _settingsRepo;
    private readonly DriverManagerService _driverManager = new();
    private readonly MediaControlService _media;
    private readonly DispatcherQueue _dispatcher;
    private readonly Action<ElementTheme> _applyTheme;
    private readonly Action<string> _updateTrayTooltip;
    private readonly Func<uint, uint, string, bool> _applyHotkey;
    private readonly Action _showOverlayForPrompt;
    private readonly Func<string, string, string, Task<bool>>? _confirmAsync;

    private readonly HashSet<string> _knownBtIds = new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> _dismissedBtIds = new(StringComparer.OrdinalIgnoreCase);
    private readonly List<string> _pendingPromptIds = [];
    private bool _pendingPromptIsAdd;
    private bool _initialPromptChecked;

    private CancellationTokenSource? _pollCts;
    private readonly CancellationTokenSource _volumeLoopCts = new();
    private readonly SemaphoreSlim _volumeSignal = new(0);
    private readonly object _volumeQueueLock = new();
    private double? _pendingMasterVolume;
    private bool? _pendingMasterMute;
    private readonly Dictionary<string, double> _pendingDeviceVolumes = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<string, bool> _pendingDeviceMutes = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<string, double> _pendingDeviceDelays = new(StringComparer.OrdinalIgnoreCase);
    private DateTimeOffset _lastMasterVolumeWriteUtc = DateTimeOffset.MinValue;
    private DateTimeOffset _lastMasterMuteWriteUtc = DateTimeOffset.MinValue;

    private readonly Dictionary<string, CancellationTokenSource> _profileSaveTimers = new(StringComparer.OrdinalIgnoreCase);
    private readonly object _profileLock = new();
    private Dictionary<string, SavedOutputProfile> _profiles = new(StringComparer.OrdinalIgnoreCase);
    private AppSettings _settings;
    private bool _loadingSettings;
    private bool _updatingMasterFromEngine;
    private bool _disposed;

    public MainViewModel(
        DispatcherQueue dispatcher,
        SettingsRepository settingsRepo,
        AppSettings initialSettings,
        Action<ElementTheme> applyTheme,
        Action<string> updateTrayTooltip,
        Func<uint, uint, string, bool> applyHotkey,
        Action showOverlayForPrompt,
        Func<string, string, string, Task<bool>>? confirmAsync = null)
    {
        _dispatcher = dispatcher;
        _settingsRepo = settingsRepo;
        _settings = initialSettings;
        _applyTheme = applyTheme;
        _updateTrayTooltip = updateTrayTooltip;
        _applyHotkey = applyHotkey;
        _showOverlayForPrompt = showOverlayForPrompt;
        _confirmAsync = confirmAsync;
        _media = new MediaControlService(dispatcher, ApplyMediaSnapshot);

        DatabasePath = _settingsRepo.DatabasePath;
        PipeName = _host.PipeName;
        RuntimePlatformLine = $"{RuntimeInformation.FrameworkDescription} • {RuntimeInformation.OSArchitecture} • {Environment.OSVersion.VersionString}";

        LoadInitialSettingsIntoProperties();
        StartVolumeSenderLoop();
    }

    public ObservableCollection<DeviceItemViewModel> Devices { get; } = [];

    public string[] AvailableHotkeyKeys { get; } =
    [
        "A", "B", "C", "D", "E", "F", "G", "H", "I", "J", "K", "L", "M",
        "N", "O", "P", "Q", "R", "S", "T", "U", "V", "W", "X", "Y", "Z",
        "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12"
    ];

    public string DatabasePath { get; }
    public string PipeName { get; }
    public string VersionString => AppVersion;
    public string RuntimePlatformLine { get; }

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
    public partial string CurrentDefaultOutputName { get; set; } = "Unknown";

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
    public partial int SelectedModeIndex { get; set; } // 0 = MirrorLoopback, 1 = VirtualEndpoint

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
    public partial bool AutoPromptDevices { get; set; } = true;

    [ObservableProperty]
    public partial bool HasSmartPrompt { get; set; }

    [ObservableProperty]
    public partial string SmartPromptTitle { get; set; } = string.Empty;

    [ObservableProperty]
    public partial string SmartPromptMessage { get; set; } = string.Empty;

    [ObservableProperty]
    public partial string SmartPromptActionLabel { get; set; } = "Connect & Play";

    [ObservableProperty]
    public partial string DiagnosticStatus { get; set; } = string.Empty;

    // Custom Global Hotkey properties
    [ObservableProperty]
    public partial bool HotkeyAlt { get; set; } = true;

    [ObservableProperty]
    public partial bool HotkeyCtrl { get; set; }

    [ObservableProperty]
    public partial bool HotkeyShift { get; set; }

    [ObservableProperty]
    public partial string HotkeyKeyName { get; set; } = "A";

    [ObservableProperty]
    public partial string HotkeyLabel { get; set; } = "Alt+A";

    [ObservableProperty]
    public partial string HotkeyStatusMessage { get; set; } = string.Empty;

    // Virtual Audio Driver Installer properties
    [ObservableProperty]
    public partial string DriverStatusSummary { get; set; } = "Checking…";

    [ObservableProperty]
    public partial string DriverSignatureSummary { get; set; } = "Checking…";

    [ObservableProperty]
    public partial string DriverTestModeLabel { get; set; } = "Unknown";

    [ObservableProperty]
    public partial string DriverActionMessage { get; set; } = string.Empty;

    [ObservableProperty]
    public partial bool IsDriverBusy { get; set; }

    [ObservableProperty]
    public partial bool IsDriverInstalled { get; set; }

    [ObservableProperty]
    public partial bool IsTestSigningEnabled { get; set; }

    [ObservableProperty]
    public partial bool CanDirectInstallDriver { get; set; }

    public string PrimaryButtonText => IsRunning ? "Stop Streaming" : "Start Multi-Audio";
    public string PrimaryButtonGlyph => IsRunning ? "\uE71A" : "\uE768";
    public string MasterMuteLabel => IsMasterMuted ? "Unmute" : "Mute All";
    public string MasterMuteGlyph => IsMasterMuted ? "\uE74F" : "\uE767";
    public string MasterVolumeLabel => $"{Math.Round(MasterVolumePercent)}%";
    public string MasterVolumeHint => OsVolumeLinked
        ? "Synced with Windows volume slider"
        : (SelectedModeIndex == 0 ? "Controls mirrored secondary outputs" : "Master output gain");
    public string MediaPlayPauseGlyph => IsMediaPlaying ? "\uE769" : "\uE768";
    public Visibility MediaThumbVisibility => MediaThumbnail is not null ? Visibility.Visible : Visibility.Collapsed;
    public Visibility MediaFallbackIconVisibility => MediaThumbnail is null ? Visibility.Visible : Visibility.Collapsed;
    public Visibility MediaSourceVisibility => string.IsNullOrWhiteSpace(MediaSourceApp) ? Visibility.Collapsed : Visibility.Visible;
    public string TargetBufferLabel => $"{Math.Round(TargetBufferMs)} ms";
    public string HotkeyBadgeText => $"{HotkeyLabel} (Overlay)";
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
    public Visibility SmartPromptVisibility => HasSmartPrompt ? Visibility.Visible : Visibility.Collapsed;
    public Visibility DriverActionVisibility => string.IsNullOrWhiteSpace(DriverActionMessage) ? Visibility.Collapsed : Visibility.Visible;
    public Visibility HotkeyStatusVisibility => string.IsNullOrWhiteSpace(HotkeyStatusMessage) ? Visibility.Collapsed : Visibility.Visible;
    public bool CanClickInstallDriver => !IsDriverBusy && !string.IsNullOrEmpty(DriverManagerService.ResolvePackageDirectory());
    public bool CanClickUninstallDriver => !IsDriverBusy && IsDriverInstalled;
    public bool CanClickEnableTestMode => !IsDriverBusy && !IsTestSigningEnabled;
    public bool CanClickDisableTestMode => !IsDriverBusy && IsTestSigningEnabled;

    public string GetTrayStatusSummary()
    {
        if (!IsConnected) return "RFL AudioLink — Disconnected";
        if (!IsRunning) return "RFL AudioLink — Ready (Idle)";
        int count = Devices.Count(d => d.IsSelected);
        return $"RFL AudioLink — Streaming to {count} output(s)" + (IsMasterMuted ? " (Muted)" : string.Empty);
    }

    public string LoadLicenseText()
    {
        try
        {
            string licensePath = Path.Combine(AppContext.BaseDirectory, "LICENSE");
            if (File.Exists(licensePath))
            {
                return File.ReadAllText(licensePath);
            }
        }
        catch { }
        return """
            MIT License

            Copyright (c) 2026 RadianForgeLabs / RFL Studios

            Permission is hereby granted, free of charge, to any person obtaining a copy
            of this software and associated documentation files (the "Software"), to deal
            in the Software without restriction, including without limitation the rights
            to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
            copies of the Software, and to permit persons to whom the Software is
            furnished to do so, subject to the following conditions:

            The above copyright notice and this permission notice shall be included in all
            copies or substantial portions of the Software.

            THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
            IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
            FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
            """;
    }

    public string GetThirdPartyLicensesText() => """
        RFL AudioLink uses the following third-party libraries and toolchains:

        • Microsoft Windows App SDK (WinUI 3) — Microsoft Software License Terms
          https://github.com/microsoft/WindowsAppSDK

        • CommunityToolkit.Mvvm — MIT License
          Copyright (c) .NET Foundation and Contributors

        • Microsoft.Data.Sqlite & SQLitePCLRaw.bundle_e_sqlite3 — MIT / Apache-2.0 License
          SQLite core library is in the Public Domain.

        • xUnit — Apache License 2.0
          Copyright (c) .NET Foundation and Contributors

        • Microsoft Windows Driver Kit (SysVAD architectural reference) — MS-PL / MIT
          https://github.com/microsoft/Windows-driver-samples

        • Inno Setup 7 (Installer packaging) — Inno Setup License
          Copyright (c) Jordan Russell / Martijn Laan
        """;

    private void LoadInitialSettingsIntoProperties()
    {
        _loadingSettings = true;
        try
        {
            SelectedModeIndex = _settings.EngineMode == "IndependentSplit" ? 1 : 0;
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
            AutoPromptDevices = _settings.AutoPromptDevices;

            uint mods = _settings.HotkeyModifiers == 0 ? TrayIconService.ModAlt : _settings.HotkeyModifiers;
            HotkeyAlt = (mods & TrayIconService.ModAlt) != 0;
            HotkeyCtrl = (mods & TrayIconService.ModControl) != 0;
            HotkeyShift = (mods & TrayIconService.ModShift) != 0;
            HotkeyKeyName = string.IsNullOrWhiteSpace(_settings.HotkeyKey) ? "A" : _settings.HotkeyKey.Trim().ToUpperInvariant();
            HotkeyLabel = TrayIconService.FormatHotkeyLabel(mods, HotkeyKeyName);
            OnPropertyChanged(nameof(HotkeyBadgeText));
            ApplyCurrentTheme();
        }
        finally
        {
            _loadingSettings = false;
        }
    }

    public async Task InitializeAsync()
    {
        _profiles = _settingsRepo.LoadProfiles();

        try
        {
            await _host.EnsureConnectedAsync();
            IsConnected = true;
            ErrorMessage = string.Empty;
            StatusHeadline = "Ready — Select 2 to 4 audio outputs (up to 8 max)";
            await RefreshDevicesAsync();

            // Auto-select Virtual Endpoint mode if Speakers (RFL AudioLink) is already the OS default.
            if (SelectedModeIndex == 0 && !string.IsNullOrWhiteSpace(VirtualEndpointId))
            {
                var all = await _host.Client.ListDevicesAsync(activeOnly: true, probeClient3: false);
                var virt = all.FirstOrDefault(d => string.Equals(d.Id, VirtualEndpointId, StringComparison.OrdinalIgnoreCase));
                if (virt is { IsDefaultMultimedia: true } or { IsDefaultConsole: true })
                {
                    SelectedModeIndex = 1;
                }
            }
            EvaluateSmartDevicePrompt(isInitial: true);
            StartPollingLoop();
        }
        catch (Exception ex)
        {
            IsConnected = false;
            StatusHeadline = "Engine host unavailable";
            ErrorMessage = ex.Message;
        }

        _ = RefreshDriverStatusAsync();
        _ = _media.InitializeAsync();
    }

    // Coalescing, strictly ordered sender for Master Volume, Master Mute, and per-device Volume/Mute/Delay.
    // Eliminates IPC pile-up, out-of-order overwrites, and dropped slider drags.
    private void StartVolumeSenderLoop()
    {
        var token = _volumeLoopCts.Token;
        _ = Task.Run(async () =>
        {
            while (!token.IsCancellationRequested)
            {
                try
                {
                    await _volumeSignal.WaitAsync(token).ConfigureAwait(false);
                    // Tiny coalescing pause batches rapid drag ticks into one crisp IPC send.
                    await Task.Delay(16, token).ConfigureAwait(false);
                }
                catch (OperationCanceledException)
                {
                    break;
                }

                double? masterVol;
                bool? masterMute;
                List<(string Id, double Vol)> devVols;
                List<(string Id, bool Muted)> devMutes;
                List<(string Id, double Delay)> devDelays;

                lock (_volumeQueueLock)
                {
                    masterVol = _pendingMasterVolume;
                    _pendingMasterVolume = null;
                    masterMute = _pendingMasterMute;
                    _pendingMasterMute = null;

                    devVols = _pendingDeviceVolumes.Select(kv => (kv.Key, kv.Value)).ToList();
                    _pendingDeviceVolumes.Clear();
                    devMutes = _pendingDeviceMutes.Select(kv => (kv.Key, kv.Value)).ToList();
                    _pendingDeviceMutes.Clear();
                    devDelays = _pendingDeviceDelays.Select(kv => (kv.Key, kv.Value)).ToList();
                    _pendingDeviceDelays.Clear();
                }

                if (!IsConnected) continue;

                try
                {
                    if (masterVol.HasValue)
                    {
                        await _host.Client.SetMasterVolumeAsync(masterVol.Value, token).ConfigureAwait(false);
                    }
                    if (masterMute.HasValue)
                    {
                        await _host.Client.SetMasterMuteAsync(masterMute.Value, token).ConfigureAwait(false);
                    }
                    if (IsRunning)
                    {
                        foreach (var (id, vol) in devVols)
                        {
                            await _host.Client.SetVolumeAsync(id, vol, token).ConfigureAwait(false);
                        }
                        foreach (var (id, muted) in devMutes)
                        {
                            await _host.Client.SetMutedAsync(id, muted, token).ConfigureAwait(false);
                        }
                        foreach (var (id, delay) in devDelays)
                        {
                            await _host.Client.SetDelayMsAsync(id, delay, token).ConfigureAwait(false);
                        }
                    }
                }
                catch (OperationCanceledException)
                {
                    break;
                }
                catch (Exception ex)
                {
                    _dispatcher.TryEnqueue(() => ErrorMessage = $"Audio control error: {ex.Message}");
                }
            }
        }, token);
    }

    private void SignalVolumeSender()
    {
        if (_volumeSignal.CurrentCount == 0)
        {
            _volumeSignal.Release();
        }
    }

    partial void OnMasterVolumePercentChanged(double value)
    {
        OnPropertyChanged(nameof(MasterVolumeLabel));
        if (!_updatingMasterFromEngine)
        {
            _lastMasterVolumeWriteUtc = DateTimeOffset.UtcNow;
            double scalar = Math.Clamp(value / 100.0, 0.0, 1.0);
            lock (_volumeQueueLock)
            {
                _pendingMasterVolume = scalar;
            }
            SignalVolumeSender();
        }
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
    private void SwitchOutputFlyout()
    {
        if (!SystemAudioHelper.OpenSoundOutputFlyout())
        {
            SystemAudioHelper.OpenSoundSettings();
            BannerMessage = "Opened Windows Sound Settings (press Win+Ctrl+V anytime to switch Output device quickly).";
        }
    }

    [RelayCommand]
    private void OpenSoundSettings()
    {
        try
        {
            SystemAudioHelper.OpenSoundSettings();
        }
        catch (Exception ex)
        {
            ErrorMessage = $"Could not open Windows Sound Settings: {ex.Message}";
        }
    }

    [RelayCommand]
    private void OpenGitHub() => SystemAudioHelper.OpenUrl(GitHubRepoUrl);

    [RelayCommand]
    private void ReportIssue() => SystemAudioHelper.OpenUrl(GitHubIssuesUrl);

    [RelayCommand]
    private void ApplyHotkey()
    {
        uint mods = 0;
        if (HotkeyCtrl) mods |= TrayIconService.ModControl;
        if (HotkeyAlt) mods |= TrayIconService.ModAlt;
        if (HotkeyShift) mods |= TrayIconService.ModShift;

        if (mods == 0)
        {
            HotkeyStatusMessage = "Select at least one modifier (Ctrl, Alt, or Shift).";
            return;
        }

        string key = string.IsNullOrWhiteSpace(HotkeyKeyName) ? "A" : HotkeyKeyName.Trim().ToUpperInvariant();
        uint vk = TrayIconService.ParseVirtualKey(key);
        string label = TrayIconService.FormatHotkeyLabel(mods, key);

        bool ok = _applyHotkey(mods, vk, label);
        if (ok)
        {
            HotkeyLabel = label;
            OnPropertyChanged(nameof(HotkeyBadgeText));
            _settings.HotkeyModifiers = mods;
            _settings.HotkeyKey = key;
            PersistSettings();
            HotkeyStatusMessage = $"Overlay hotkey active: {label}";
            _updateTrayTooltip(GetTrayStatusSummary());
        }
        else
        {
            HotkeyStatusMessage = $"Could not register {label} (already used by another app). Choose a different combination.";
        }
    }

    [RelayCommand]
    private async Task RefreshDriverStatusAsync()
    {
        bool virtPresent = !string.IsNullOrWhiteSpace(VirtualEndpointId);
        var snap = await _driverManager.QueryStatusAsync(virtPresent);
        IsDriverInstalled = snap.IsInstalled;
        IsTestSigningEnabled = snap.IsTestSigningEnabled;
        CanDirectInstallDriver = snap.CanInstallDirectly;
        DriverStatusSummary = snap.StatusSummary;
        DriverSignatureSummary = snap.SignatureSummary;
        DriverTestModeLabel = snap.CanQueryTestSigning
            ? (snap.IsTestSigningEnabled ? "ON (Dev Test Signing enabled)" : "OFF (Standard Windows Mode)")
            : "Unknown";
        NotifyDriverButtons();
    }

    [RelayCommand]
    private async Task InstallDriverAsync()
    {
        if (IsDriverBusy) return;
        DriverActionMessage = string.Empty;
        ErrorMessage = string.Empty;
        IsDriverBusy = true;
        NotifyDriverButtons();
        try
        {
            var res = await _driverManager.InstallAsync();
            DriverActionMessage = res.Message;
            if (!res.Ok)
            {
                ErrorMessage = res.Message;
            }
            else
            {
                await Task.Delay(1200);
                await RefreshDevicesAsync();
            }
        }
        finally
        {
            IsDriverBusy = false;
            await RefreshDriverStatusAsync();
        }
    }

    [RelayCommand]
    private async Task UninstallDriverAsync()
    {
        if (IsDriverBusy) return;
        if (_confirmAsync is not null)
        {
            bool confirmed = await _confirmAsync(
                "Uninstall Virtual Speaker Driver",
                "This removes Speakers (RFL AudioLink) and its driver package from Windows DriverStore (administrator prompt required). Active Virtual Endpoint streaming will stop.",
                "Uninstall");
            if (!confirmed) return;
        }

        DriverActionMessage = string.Empty;
        ErrorMessage = string.Empty;
        IsDriverBusy = true;
        NotifyDriverButtons();
        try
        {
            if (IsRunning && SelectedModeIndex == 1)
            {
                await ToggleStreamingAsync();
            }
            var res = await _driverManager.UninstallAsync();
            DriverActionMessage = res.Message;
            if (!res.Ok)
            {
                ErrorMessage = res.Message;
            }
            else
            {
                await Task.Delay(800);
                await RefreshDevicesAsync();
            }
        }
        finally
        {
            IsDriverBusy = false;
            await RefreshDriverStatusAsync();
        }
    }

    [RelayCommand]
    private async Task EnableTestModeAsync()
    {
        if (IsDriverBusy) return;
        if (_confirmAsync is not null)
        {
            bool confirmed = await _confirmAsync(
                "Enable Windows Test Signing Mode (Developer Option)",
                "The bundled virtual audio driver is currently signed with a self-signed development certificate. Enabling Test Signing Mode allows Windows to load it after a reboot (Secure Boot must be OFF in UEFI).\n\nFor standard non-Test-Mode Windows 11 distribution, a Microsoft Partner Center EV Attestation/WHQL-signed driver package is required.",
                "Enable Test Mode");
            if (!confirmed) return;
        }
        IsDriverBusy = true;
        NotifyDriverButtons();
        try
        {
            var res = await _driverManager.SetTestSigningAsync(true);
            DriverActionMessage = res.Message;
            if (!res.Ok) ErrorMessage = res.Message;
        }
        finally
        {
            IsDriverBusy = false;
            await RefreshDriverStatusAsync();
        }
    }

    [RelayCommand]
    private async Task DisableTestModeAsync()
    {
        if (IsDriverBusy) return;
        if (_confirmAsync is not null)
        {
            bool confirmed = await _confirmAsync(
                "Disable Windows Test Signing Mode",
                "Disabling Test Signing restores standard Windows driver verification after reboot. Note: a test-signed virtual speaker driver will stop loading until replaced with a WHQL-signed package.",
                "Disable Test Mode");
            if (!confirmed) return;
        }
        IsDriverBusy = true;
        NotifyDriverButtons();
        try
        {
            var res = await _driverManager.SetTestSigningAsync(false);
            DriverActionMessage = res.Message;
            if (!res.Ok) ErrorMessage = res.Message;
        }
        finally
        {
            IsDriverBusy = false;
            await RefreshDriverStatusAsync();
        }
    }

    [RelayCommand]
    private void OpenDriverFolder()
    {
        string? dir = DriverManagerService.ResolvePackageDirectory();
        if (!string.IsNullOrEmpty(dir))
        {
            SystemAudioHelper.OpenFolder(dir);
        }
        else
        {
            DriverActionMessage = "Driver folder not found in this build.";
        }
    }

    private void NotifyDriverButtons()
    {
        OnPropertyChanged(nameof(CanClickInstallDriver));
        OnPropertyChanged(nameof(CanClickUninstallDriver));
        OnPropertyChanged(nameof(CanClickEnableTestMode));
        OnPropertyChanged(nameof(CanClickDisableTestMode));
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

        var defaultDev = list.FirstOrDefault(d => d.IsDefaultMultimedia) ?? list.FirstOrDefault(d => d.IsDefaultConsole);
        CurrentDefaultOutputName = defaultDev?.FriendlyName ?? "None detected";

        return list.Where(d =>
        {
            if (!ShowHandsFreeEndpoints && d.Transport == "BluetoothHandsFree")
            {
                return false;
            }
            if (SelectedModeIndex == 1 && virt is not null &&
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

            for (int i = Devices.Count - 1; i >= 0; --i)
            {
                if (!activeIds.Contains(Devices[i].EndpointId))
                {
                    Devices.RemoveAt(i);
                }
            }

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
            string mode = SelectedModeIndex == 1 ? "IndependentSplit" : "MirrorLoopback";
            string? captureId = null;
            if (SelectedModeIndex == 1)
            {
                if (string.IsNullOrWhiteSpace(VirtualEndpointId))
                {
                    ErrorMessage = "No virtual audio output endpoint detected. Open Settings → Virtual Audio Driver to install Speakers (RFL AudioLink), or switch to Mirror System Audio.";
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

            // Immediately push persisted per-device volume, mute, and delay.
            foreach (var d in selected)
            {
                await _host.Client.SetVolumeAsync(d.EndpointId, d.VolumePercent / 100.0);
                await _host.Client.SetMutedAsync(d.EndpointId, d.IsMuted);
                await _host.Client.SetDelayMsAsync(d.EndpointId, d.DelayMs);
            }

            // Re-push master volume if not linked to OS endpoint slider (otherwise OS volume is authoritative on start).
            if (!status.OsVolumeLinked)
            {
                await _host.Client.SetMasterVolumeAsync(Math.Clamp(MasterVolumePercent / 100.0, 0.0, 1.0));
                await _host.Client.SetMasterMuteAsync(IsMasterMuted);
            }

            status = await _host.Client.GetStatusAsync();
            ApplyEngineStatus(status);
        }
        catch (Exception ex)
        {
            ErrorMessage = ex.Message;
        }
    }

    [RelayCommand]
    private Task ToggleMasterMuteAsync()
    {
        _lastMasterMuteWriteUtc = DateTimeOffset.UtcNow;
        IsMasterMuted = !IsMasterMuted;
        OnPropertyChanged(nameof(MasterMuteLabel));
        OnPropertyChanged(nameof(MasterMuteGlyph));
        lock (_volumeQueueLock)
        {
            _pendingMasterMute = IsMasterMuted;
        }
        SignalVolumeSender();
        _updateTrayTooltip(GetTrayStatusSummary());
        return Task.CompletedTask;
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

    private Task HandleVolumeChangedAsync(DeviceItemViewModel vm)
    {
        SaveProfile(vm);
        if (IsRunning && vm.IsSelected)
        {
            lock (_volumeQueueLock)
            {
                _pendingDeviceVolumes[vm.EndpointId] = vm.VolumePercent / 100.0;
            }
            SignalVolumeSender();
        }
        return Task.CompletedTask;
    }

    private Task HandleMuteChangedAsync(DeviceItemViewModel vm)
    {
        SaveProfile(vm);
        if (IsRunning && vm.IsSelected)
        {
            lock (_volumeQueueLock)
            {
                _pendingDeviceMutes[vm.EndpointId] = vm.IsMuted;
            }
            SignalVolumeSender();
        }
        return Task.CompletedTask;
    }

    private Task HandleDelayChangedAsync(DeviceItemViewModel vm)
    {
        SaveProfile(vm);
        if (IsRunning && vm.IsSelected)
        {
            lock (_volumeQueueLock)
            {
                _pendingDeviceDelays[vm.EndpointId] = vm.DelayMs;
            }
            SignalVolumeSender();
        }
        return Task.CompletedTask;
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

    [RelayCommand]
    private async Task AcceptSmartPromptAsync()
    {
        var ids = _pendingPromptIds.ToList();
        bool isAdd = _pendingPromptIsAdd;
        HasSmartPrompt = false;
        _pendingPromptIds.Clear();

        if (!IsConnected || ids.Count == 0)
        {
            return;
        }

        if (isAdd && IsRunning)
        {
            foreach (string id in ids)
            {
                var vm = Devices.FirstOrDefault(d => string.Equals(d.EndpointId, id, StringComparison.OrdinalIgnoreCase));
                if (vm is not null && !vm.IsSelected)
                {
                    vm.IsSelected = true;
                }
            }
            BannerMessage = "Connected newly detected Bluetooth device(s) to the live stream.";
            return;
        }

        // Select all prompted Bluetooth outputs cleanly (prefer Virtual Endpoint when available).
        foreach (var d in Devices)
        {
            if (ids.Contains(d.EndpointId, StringComparer.OrdinalIgnoreCase))
            {
                if (!d.IsSelected)
                {
                    d.IsSelected = true;
                }
            }
        }
        if (!string.IsNullOrWhiteSpace(VirtualEndpointId) && SelectedModeIndex != 1)
        {
            SelectedModeIndex = 1;
            await RefreshDevicesAsync();
        }
        if (!IsRunning)
        {
            await ToggleStreamingAsync();
        }
    }

    [RelayCommand]
    private void DismissSmartPrompt()
    {
        foreach (string id in _pendingPromptIds)
        {
            _dismissedBtIds.Add(id);
        }
        _pendingPromptIds.Clear();
        HasSmartPrompt = false;
    }

    private void EvaluateSmartDevicePrompt(bool isInitial)
    {
        var btDevices = Devices
            .Where(d => d.IsBluetooth && (ShowHandsFreeEndpoints || !d.TransportDisplay.Contains("Hands-Free", StringComparison.OrdinalIgnoreCase)))
            .ToList();
        var currentIds = btDevices.Select(d => d.EndpointId).ToHashSet(StringComparer.OrdinalIgnoreCase);

        // Forget disconnected devices so reconnecting them later triggers a fresh prompt cleanly.
        _dismissedBtIds.RemoveWhere(id => !currentIds.Contains(id));
        var newlyArrived = btDevices
            .Where(d => !_knownBtIds.Contains(d.EndpointId) && !_dismissedBtIds.Contains(d.EndpointId))
            .ToList();

        _knownBtIds.Clear();
        foreach (string id in currentIds)
        {
            _knownBtIds.Add(id);
        }

        if (!AutoPromptDevices || !IsConnected)
        {
            return;
        }

        if (isInitial)
        {
            if (_initialPromptChecked) return;
            _initialPromptChecked = true;
            if (!IsRunning && btDevices.Count >= 2)
            {
                _pendingPromptIds.Clear();
                _pendingPromptIds.AddRange(btDevices.Select(d => d.EndpointId));
                _pendingPromptIsAdd = false;
                SmartPromptTitle = $"{btDevices.Count} Bluetooth devices ready";
                SmartPromptMessage = $"Connect & play to {string.Join(" + ", btDevices.Take(3).Select(d => d.FriendlyName))}{(btDevices.Count > 3 ? $" (+{btDevices.Count - 3})" : "")}?";
                SmartPromptActionLabel = "Connect & Play";
                HasSmartPrompt = true;
                _showOverlayForPrompt();
            }
            return;
        }

        if (newlyArrived.Count == 0)
        {
            return;
        }

        var firstNew = newlyArrived[0];
        if (IsRunning)
        {
            // Ask before adding newly connected / reconnected Bluetooth device to live stream.
            var notSelected = newlyArrived.Where(d => !d.IsSelected).ToList();
            if (notSelected.Count > 0)
            {
                _pendingPromptIds.Clear();
                _pendingPromptIds.AddRange(notSelected.Select(d => d.EndpointId));
                _pendingPromptIsAdd = true;
                SmartPromptTitle = notSelected.Count == 1
                    ? $"{notSelected[0].FriendlyName} connected"
                    : $"{notSelected.Count} new Bluetooth devices connected";
                SmartPromptMessage = "Add to your active multi-Bluetooth audio stream now?";
                SmartPromptActionLabel = "Add & Play";
                HasSmartPrompt = true;
                _showOverlayForPrompt();
            }
        }
        else if (btDevices.Count >= 2)
        {
            _pendingPromptIds.Clear();
            _pendingPromptIds.AddRange(btDevices.Select(d => d.EndpointId));
            _pendingPromptIsAdd = false;
            SmartPromptTitle = $"{firstNew.FriendlyName} connected";
            SmartPromptMessage = $"{btDevices.Count} Bluetooth devices are ready — connect and play together?";
            SmartPromptActionLabel = "Connect & Play";
            HasSmartPrompt = true;
            _showOverlayForPrompt();
        }
    }

    private void PersistSettings()
    {
        if (_loadingSettings) return;
        _settings.EngineMode = SelectedModeIndex == 1 ? "IndependentSplit" : "MirrorLoopback";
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
        _settings.AutoPromptDevices = AutoPromptDevices;
        try
        {
            _settingsRepo.SaveSettings(_settings);
        }
        catch { }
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
            sb.AppendLine($"# RFL AudioLink v{AppVersion} Diagnostics Report");
            sb.AppendLine();
            sb.AppendLine($"- **Generated**: {DateTimeOffset.Now:O}");
            sb.AppendLine($"- **OS**: {RuntimePlatformLine}");
            sb.AppendLine($"- **Windows Default Output**: {CurrentDefaultOutputName}");
            sb.AppendLine($"- **Engine Connected**: {IsConnected}");
            sb.AppendLine($"- **Engine Running**: {IsRunning}");
            sb.AppendLine($"- **Capture Info**: {CaptureInfoLine}");
            sb.AppendLine($"- **Driver Status**: {DriverStatusSummary}");
            sb.AppendLine($"- **Driver Signature**: {DriverSignatureSummary}");
            sb.AppendLine($"- **Test Signing Mode**: {DriverTestModeLabel}");
            sb.AppendLine($"- **Overlay Hotkey**: {HotkeyLabel}");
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
                    sb.AppendLine($"- **{o.FriendlyName}** (`{o.State}`): frames={o.FramesWritten}, vol={o.Volume:0.00}, muted={o.IsMuted}, fill={o.BufferFillMs:0.0}/{o.TargetBufferMs:0.0} ms, drift={o.DriftPpm:+0.0;-0.0;0.0} ppm, UR={o.UnderrunEvents}, OR={o.OverrunEvents}, drops={o.DroppedFrames}, reconnects={o.ReconnectAttempts}");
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
        OnPropertyChanged(nameof(MasterVolumeHint));
        if (!_loadingSettings)
        {
            if (value == 1)
            {
                BannerMessage = string.IsNullOrWhiteSpace(VirtualEndpointId)
                    ? "Virtual Endpoint mode: RFL AudioLink Virtual Speaker driver is not installed yet. Open Settings → Virtual Audio Driver to install it, or switch to Mirror System Audio."
                    : $"Virtual Endpoint ready — click \"Switch Output (Win+Ctrl+V)\" and choose \"{VirtualEndpointName}\" for symmetric routing and manual delay across every Bluetooth headset.";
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

    partial void OnAutoPromptDevicesChanged(bool value) => PersistSettings();
    partial void OnHasSmartPromptChanged(bool value) => OnPropertyChanged(nameof(SmartPromptVisibility));
    partial void OnShowHandsFreeEndpointsChanged(bool value)
    {
        PersistSettings();
        if (!_loadingSettings)
        {
            _ = RefreshDevicesAsync();
        }
    }

    partial void OnIsRunningChanged(bool value) => NotifyStateProperties();
    partial void OnOsVolumeLinkedChanged(bool value) => OnPropertyChanged(nameof(MasterVolumeHint));
    partial void OnBannerMessageChanged(string value) => OnPropertyChanged(nameof(BannerVisibility));
    partial void OnErrorMessageChanged(string value) => OnPropertyChanged(nameof(ErrorVisibility));
    partial void OnDriverActionMessageChanged(string value) => OnPropertyChanged(nameof(DriverActionVisibility));
    partial void OnHotkeyStatusMessageChanged(string value) => OnPropertyChanged(nameof(HotkeyStatusVisibility));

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
                    await Task.Delay(IsRunning ? 250 : 1000, token).ConfigureAwait(false);
                    var status = await _host.Client.GetStatusAsync(token).ConfigureAwait(false);
                    bool shouldRefreshDevices = (tick % (IsRunning ? 8 : 2) == 0);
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

        // Protect local slider drags from stale 250 ms poll snapshots (900 ms grace window).
        var now = DateTimeOffset.UtcNow;
        bool protectVol = (now - _lastMasterVolumeWriteUtc).TotalMilliseconds < 900;
        bool protectMute = (now - _lastMasterMuteWriteUtc).TotalMilliseconds < 900;

        _updatingMasterFromEngine = true;
        try
        {
            if (!protectVol)
            {
                double pct = Math.Round(Math.Clamp(status.MasterVolume, 0.0, 1.0) * 100.0);
                if (Math.Abs(MasterVolumePercent - pct) >= 1.0)
                {
                    MasterVolumePercent = pct;
                }
            }
            if (!protectMute && IsMasterMuted != status.MasterMuted)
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

        if (!string.IsNullOrEmpty(status.Note))
        {
            BannerMessage = status.Note;
        }
        if (status.IsRunning)
        {
            string source = status.Mode == "IndependentSplit"
                ? (!string.IsNullOrWhiteSpace(VirtualEndpointName) ? $"Virtual: {VirtualEndpointName}" : "Virtual Endpoint")
                : status.CaptureKind;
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
        // Only recompute Slot summary if selection changed (avoids redundant binding churn during polls).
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
        EvaluateSmartDevicePrompt(isInitial: false);
    }

    public async Task ShutdownAsync()
    {
        _pollCts?.Cancel();
        _volumeLoopCts.Cancel();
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
        _volumeLoopCts.Cancel();
        _volumeLoopCts.Dispose();
        _volumeSignal.Dispose();
        _pollCts?.Cancel();
        _pollCts?.Dispose();
        _host.Dispose();
    }
}
