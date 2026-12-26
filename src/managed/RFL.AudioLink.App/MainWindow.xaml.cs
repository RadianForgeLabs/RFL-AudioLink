using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using RFL.AudioLink.App.Services;
using RFL.AudioLink.App.ViewModels;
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

    private readonly nint _hwnd;
    private readonly AppWindow _appWindow;
    private readonly TrayIconService _tray;
    private bool _exiting;

    public MainViewModel ViewModel { get; }

    public MainWindow(bool startMinimized = false)
    {
        InitializeComponent();

        _hwnd = WindowNative.GetWindowHandle(this);
        WindowId windowId = Win32Interop.GetWindowIdFromWindow(_hwnd);
        _appWindow = AppWindow.GetFromWindowId(windowId);
        _appWindow.Resize(new Windows.Graphics.SizeInt32(980, 740));
        string iconPath = Path.Combine(AppContext.BaseDirectory, "Assets", "rfl-audiolink.ico");
        if (File.Exists(iconPath))
        {
            _appWindow.SetIcon(iconPath);
        }
        _appWindow.Closing += OnAppWindowClosing;
        _appWindow.Changed += OnAppWindowChanged;

        ViewModel = new MainViewModel(
            DispatcherQueue,
            ApplyTheme,
            tip => _tray?.UpdateTooltip(tip));

        _tray = new TrayIconService(
            _hwnd,
            () => ViewModel.GetTrayStatusSummary(),
            () => ViewModel.IsMasterMuted,
            RestoreFromTray,
            TogglePopup,
            () => DispatcherQueue.TryEnqueue(() => _ = ViewModel.ToggleMasterMuteCommand.ExecuteAsync(null)),
            () => DispatcherQueue.TryEnqueue(() => _ = ExitApplicationAsync()));

        ViewModel.HotkeyLabel = _tray.IsHotkeyRegistered
            ? "Alt+R"
            : "Alt+R in use";

        if (startMinimized)
        {
            _appWindow.Hide();
        }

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
            ShowWindow(_hwnd, SwRestore);
            // Brief topmost toggle reliably pops the popup above the active app on Alt+R.
            SetWindowPos(_hwnd, HwndTopMost, 0, 0, 0, 0, SwpNoMove | SwpNoSize | SwpShowWindow);
            SetWindowPos(_hwnd, HwndNoTopMost, 0, 0, 0, 0, SwpNoMove | SwpNoSize | SwpShowWindow);
            SetForegroundWindow(_hwnd);
            Activate();
        });
    }

    private void TogglePopup()
    {
        DispatcherQueue.TryEnqueue(() =>
        {
            if (_appWindow.IsVisible && GetForegroundWindow() == _hwnd)
            {
                _appWindow.Hide();
            }
            else
            {
                RestoreFromTray();
            }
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
    private static extern nint GetForegroundWindow();

    [DllImport("user32.dll")]
    private static extern bool SetWindowPos(nint hWnd, nint hWndInsertAfter, int X, int Y, int cx, int cy, uint uFlags);
}
