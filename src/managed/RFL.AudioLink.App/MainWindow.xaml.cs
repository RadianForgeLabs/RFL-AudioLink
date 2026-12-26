using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using RFL.AudioLink.App.Services;
using RFL.AudioLink.App.ViewModels;
using WinRT.Interop;

namespace RFL.AudioLink.App;

public sealed partial class MainWindow : Window
{
    private readonly AppWindow _appWindow;
    private readonly TrayIconService _tray;
    private bool _exiting;

    public MainViewModel ViewModel { get; }

    public MainWindow()
    {
        InitializeComponent();

        nint hwnd = WindowNative.GetWindowHandle(this);
        WindowId windowId = Win32Interop.GetWindowIdFromWindow(hwnd);
        _appWindow = AppWindow.GetFromWindowId(windowId);
        _appWindow.Resize(new Windows.Graphics.SizeInt32(980, 740));
        string iconPath = Path.Combine(AppContext.BaseDirectory, "Assets", "rfl-audiolink.ico");
        if (File.Exists(iconPath))
        {
            _appWindow.SetIcon(iconPath);
        }
        _appWindow.Closing += OnAppWindowClosing;

        ViewModel = new MainViewModel(
            DispatcherQueue,
            ApplyTheme,
            tip => _tray?.UpdateTooltip(tip));

        _tray = new TrayIconService(
            hwnd,
            () => ViewModel.GetTrayStatusSummary(),
            () => ViewModel.IsMasterMuted,
            RestoreFromTray,
            () => DispatcherQueue.TryEnqueue(() => _ = ViewModel.ToggleMasterMuteCommand.ExecuteAsync(null)),
            () => DispatcherQueue.TryEnqueue(() => _ = ExitApplicationAsync()));

        _ = ViewModel.InitializeAsync();
    }

    private void ApplyTheme(ElementTheme theme)
    {
        RootGrid.RequestedTheme = theme;
    }

    private void RestoreFromTray()
    {
        DispatcherQueue.TryEnqueue(() =>
        {
            _appWindow.Show();
            Activate();
        });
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
        _tray.Dispose();
        await ViewModel.ShutdownAsync();
        ViewModel.Dispose();
        Close();
    }
}
