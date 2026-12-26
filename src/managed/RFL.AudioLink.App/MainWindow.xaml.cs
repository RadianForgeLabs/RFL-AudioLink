using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media;
using RFL.AudioLink.App.Services;
using RFL.AudioLink.App.ViewModels;
using RFL.AudioLink.Contracts.Models;
using RFL.AudioLink.Contracts.Storage;
using Windows.UI;
using WinRT.Interop;

namespace RFL.AudioLink.App;

public sealed partial class MainWindow : Window
{
    private const int SwRestore = 9;
    private static readonly nint HwndTopMost = new(-1);
    private static readonly nint HwndNoTopMost = new(-2);
    private const uint SwpNoSize = 0x0001;
    private const uint SwpNoMove = 0x0002;
    private const uint SwpShowWindow = 0x0040;

    private static readonly SolidColorBrush ActiveNavBrush = new(Color.FromArgb(32, 59, 130, 246));
    private static readonly SolidColorBrush TransparentNavBrush = new(Colors.Transparent);

    private readonly nint _hwnd;
    private readonly AppWindow _appWindow;
    private readonly TrayIconService _tray;
    private readonly OverlayWindow _overlay;
    private SplashWindow? _resumeSplash;
    private bool _exiting;
    private bool _initializingHotkeyCombo;

    public MainViewModel ViewModel { get; }

    public MainWindow(SettingsRepository settingsRepo, AppSettings initialSettings, bool startMinimized = false)
    {
        InitializeComponent();

        _hwnd = WindowNative.GetWindowHandle(this);
        Microsoft.UI.WindowId windowId = Win32Interop.GetWindowIdFromWindow(_hwnd);
        _appWindow = AppWindow.GetFromWindowId(windowId);
        _appWindow.Resize(new Windows.Graphics.SizeInt32(1180, 780));
        string iconPath = Path.Combine(AppContext.BaseDirectory, "Assets", "rfl-audiolink.ico");
        if (File.Exists(iconPath))
        {
            _appWindow.SetIcon(iconPath);
        }
        _appWindow.Closing += OnAppWindowClosing;
        _appWindow.Changed += OnAppWindowChanged;

        ViewModel = new MainViewModel(
            DispatcherQueue,
            settingsRepo,
            initialSettings,
            ApplyTheme,
            tip => _tray?.UpdateTooltip(tip),
            ApplyCustomHotkey,
            () => DispatcherQueue.TryEnqueue(() => _overlay?.ShowOverlay()),
            ConfirmDialogAsync);

        _overlay = new OverlayWindow(ViewModel, RestoreFullApp);

        uint initMods = initialSettings.HotkeyModifiers == 0 ? TrayIconService.ModAlt : initialSettings.HotkeyModifiers;
        string initKey = string.IsNullOrWhiteSpace(initialSettings.HotkeyKey) ? "A" : initialSettings.HotkeyKey.Trim().ToUpperInvariant();
        uint initVk = TrayIconService.ParseVirtualKey(initKey);
        string initLabel = TrayIconService.FormatHotkeyLabel(initMods, initKey);

        // Hotkey & tray left-click toggle ONLY the compact Overlay popup.
        // Tray right-click menu "Open Full App" opens immediately (no splash).
        // Clicking the desktop shortcut while already running shows the splash screen first.
        _tray = new TrayIconService(
            _hwnd,
            () => ViewModel.GetTrayStatusSummary(),
            () => ViewModel.IsMasterMuted,
            () => DispatcherQueue.TryEnqueue(() => _overlay.ToggleOverlay()),
            RestoreFullApp,
            () => DispatcherQueue.TryEnqueue(RestoreWithSplash),
            () => DispatcherQueue.TryEnqueue(() => _ = ViewModel.ToggleMasterMuteCommand.ExecuteAsync(null)),
            () => DispatcherQueue.TryEnqueue(() => _ = ExitApplicationAsync()),
            initMods,
            initVk,
            initLabel);

        if (!_tray.IsHotkeyRegistered)
        {
            ViewModel.HotkeyStatusMessage = $"Warning: {initLabel} is already in use by another app. Pick a different hotkey in Settings.";
        }

        // Populate key picker ComboBox cleanly (avoids TwoWay SelectedItem object-cast issues).
        _initializingHotkeyCombo = true;
        foreach (string k in ViewModel.AvailableHotkeyKeys)
        {
            HotkeyKeyCombo.Items.Add(k);
        }
        HotkeyKeyCombo.SelectedItem = initKey;
        if (HotkeyKeyCombo.SelectedIndex < 0)
        {
            HotkeyKeyCombo.SelectedItem = "A";
        }
        _initializingHotkeyCombo = false;

        SetActivePage(0);

        if (startMinimized)
        {
            _appWindow.Hide();
        }

        _ = ViewModel.InitializeAsync();
    }

    private bool ApplyCustomHotkey(uint modifiers, uint vk, string label)
        => _tray.UpdateHotkey(modifiers, vk, label);

    private void ApplyTheme(ElementTheme theme)
    {
        RootGrid.RequestedTheme = theme;
        _overlay?.ApplyTheme(theme);
    }

    private void SetActivePage(int index)
    {
        DashboardPage.Visibility = index == 0 ? Visibility.Visible : Visibility.Collapsed;
        SettingsPage.Visibility = index == 1 ? Visibility.Visible : Visibility.Collapsed;
        AboutPage.Visibility = index == 2 ? Visibility.Visible : Visibility.Collapsed;

        NavDashboardPill.Opacity = index == 0 ? 1.0 : 0.0;
        NavSettingsPill.Opacity = index == 1 ? 1.0 : 0.0;
        NavAboutPill.Opacity = index == 2 ? 1.0 : 0.0;

        NavDashboardBtn.Background = index == 0 ? ActiveNavBrush : TransparentNavBrush;
        NavSettingsBtn.Background = index == 1 ? ActiveNavBrush : TransparentNavBrush;
        NavAboutBtn.Background = index == 2 ? ActiveNavBrush : TransparentNavBrush;
    }

    private void OnNavDashboardClick(object sender, RoutedEventArgs e) => SetActivePage(0);
    private void OnNavSettingsClick(object sender, RoutedEventArgs e)
    {
        SetActivePage(1);
        _ = ViewModel.RefreshDriverStatusCommand.ExecuteAsync(null);
    }
    private void OnNavAboutClick(object sender, RoutedEventArgs e) => SetActivePage(2);

    private void OnHotkeyKeySelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_initializingHotkeyCombo) return;
        if (HotkeyKeyCombo.SelectedItem is string key)
        {
            ViewModel.HotkeyKeyName = key;
        }
    }

    private async Task<bool> ConfirmDialogAsync(string title, string message, string primaryButtonText)
    {
        if (RootGrid.XamlRoot is null) return false;
        var dialog = new ContentDialog
        {
            Title = title,
            Content = new TextBlock
            {
                Text = message,
                TextWrapping = TextWrapping.Wrap,
                MaxWidth = 460
            },
            PrimaryButtonText = primaryButtonText,
            CloseButtonText = "Cancel",
            DefaultButton = ContentDialogButton.Close,
            XamlRoot = RootGrid.XamlRoot,
            RequestedTheme = RootGrid.RequestedTheme
        };
        var result = await dialog.ShowAsync();
        return result == ContentDialogResult.Primary;
    }

    private async void OnViewLicenseClick(object sender, RoutedEventArgs e)
    {
        await ShowTextDialogAsync("MIT License — RFL AudioLink", ViewModel.LoadLicenseText());
    }

    private async void OnViewThirdPartyLicensesClick(object sender, RoutedEventArgs e)
    {
        await ShowTextDialogAsync("Third-Party Open Source Licenses", ViewModel.GetThirdPartyLicensesText());
    }

    private async Task ShowTextDialogAsync(string title, string content)
    {
        if (RootGrid.XamlRoot is null) return;
        var dialog = new ContentDialog
        {
            Title = title,
            Content = new ScrollViewer
            {
                MaxHeight = 400,
                Width = 520,
                Content = new TextBlock
                {
                    Text = content,
                    TextWrapping = TextWrapping.Wrap,
                    IsTextSelectionEnabled = true,
                    FontFamily = new FontFamily("Consolas"),
                    FontSize = 12
                }
            },
            CloseButtonText = "Close",
            XamlRoot = RootGrid.XamlRoot,
            RequestedTheme = RootGrid.RequestedTheme
        };
        await dialog.ShowAsync();
    }

    private void RestoreWithSplash()
    {
        if (_resumeSplash is not null)
        {
            return;
        }
        _overlay.HideOverlay();
        bool useLightSplash = ViewModel.SelectedThemeIndex switch
        {
            1 => true,
            2 => false,
            _ => Application.Current.RequestedTheme == ApplicationTheme.Light
        };
        _resumeSplash = new SplashWindow(useLightSplash, () =>
        {
            _resumeSplash = null;
            RestoreFullApp();
        });
        _resumeSplash.Activate();
    }

    private void RestoreFullApp()
    {
        DispatcherQueue.TryEnqueue(() =>
        {
            _overlay.HideOverlay();
            _appWindow.Show();
            ShowWindow(_hwnd, SwRestore);
            SetWindowPos(_hwnd, HwndTopMost, 0, 0, 0, 0, SwpNoMove | SwpNoSize | SwpShowWindow);
            SetWindowPos(_hwnd, HwndNoTopMost, 0, 0, 0, 0, SwpNoMove | SwpNoSize | SwpShowWindow);
            SetForegroundWindow(_hwnd);
            Activate();
        });
    }

    private void OnAppWindowChanged(AppWindow sender, AppWindowChangedEventArgs args)
    {
        if (args.DidPresenterChange &&
            ViewModel.MinimizeToTray &&
            sender.Presenter is OverlappedPresenter { State: OverlappedPresenterState.Minimized })
        {
            sender.Hide();
        }
    }

    private void OnAppWindowClosing(AppWindow sender, AppWindowClosingEventArgs args)
    {
        if (!_exiting && ViewModel.MinimizeToTray)
        {
            args.Cancel = true;
            _appWindow.Hide();
            return;
        }
        if (!_exiting)
        {
            args.Cancel = true;
            _ = ExitApplicationAsync();
        }
    }

    private async Task ExitApplicationAsync()
    {
        if (_exiting) return;
        _exiting = true;
        _overlay.ClosePermanently();
        _tray.Dispose();
        await ViewModel.ShutdownAsync();
        ViewModel.Dispose();
        Close();
    }

    [DllImport("user32.dll")]
    private static extern bool ShowWindow(nint hWnd, int nCmdShow);

    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(nint hWnd);

    [DllImport("user32.dll")]
    private static extern bool SetWindowPos(nint hWnd, nint hWndInsertAfter, int X, int Y, int cx, int cy, uint uFlags);
}
