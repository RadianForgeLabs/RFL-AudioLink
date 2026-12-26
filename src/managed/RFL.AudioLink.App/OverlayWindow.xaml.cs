using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Input;
using RFL.AudioLink.App.ViewModels;
using Windows.Graphics;
using Windows.System;
using WinRT.Interop;

namespace RFL.AudioLink.App;

public sealed partial class OverlayWindow : Window
{
    private const int OverlayWidth = 420;
    private const int OverlayHeight = 580;
    private const int SwRestore = 9;
    private static readonly nint HwndTopMost = new(-1);
    private const uint SwpNoSize = 0x0001;
    private const uint SwpNoMove = 0x0002;
    private const uint SwpShowWindow = 0x0040;

    private readonly nint _hwnd;
    private readonly AppWindow _appWindow;
    private readonly Action _onOpenFullApp;
    private bool _allowClose;

    public MainViewModel ViewModel { get; }

    public OverlayWindow(MainViewModel viewModel, Action onOpenFullApp)
    {
        ViewModel = viewModel;
        _onOpenFullApp = onOpenFullApp;

        InitializeComponent();

        _hwnd = WindowNative.GetWindowHandle(this);
        WindowId windowId = Win32Interop.GetWindowIdFromWindow(_hwnd);
        _appWindow = AppWindow.GetFromWindowId(windowId);

        ExtendsContentIntoTitleBar = true;
        if (_appWindow.Presenter is OverlappedPresenter presenter)
        {
            presenter.SetBorderAndTitleBar(hasBorder: true, hasTitleBar: false);
            presenter.IsResizable = false;
            presenter.IsMaximizable = false;
            presenter.IsMinimizable = false;
            presenter.IsAlwaysOnTop = true;
        }

        string iconPath = Path.Combine(AppContext.BaseDirectory, "Assets", "rfl-audiolink.ico");
        if (File.Exists(iconPath))
        {
            _appWindow.SetIcon(iconPath);
        }

        _appWindow.Closing += OnClosing;
        Activated += OnWindowActivated;
        PositionBottomRight();
    }

    public bool IsShown => _appWindow.IsVisible;

    public void ApplyTheme(ElementTheme theme)
    {
        RootBorder.RequestedTheme = theme;
    }

    public void ShowOverlay()
    {
        PositionBottomRight();
        _appWindow.Show();
        ShowWindow(_hwnd, SwRestore);
        SetWindowPos(_hwnd, HwndTopMost, 0, 0, 0, 0, SwpNoMove | SwpNoSize | SwpShowWindow);
        SetForegroundWindow(_hwnd);
        Activate();
    }

    public void HideOverlay()
    {
        _appWindow.Hide();
    }

    public void ToggleOverlay()
    {
        if (_appWindow.IsVisible)
        {
            HideOverlay();
        }
        else
        {
            ShowOverlay();
        }
    }

    public void ClosePermanently()
    {
        _allowClose = true;
        Close();
    }

    private void PositionBottomRight()
    {
        try
        {
            var display = DisplayArea.GetFromWindowId(_appWindow.Id, DisplayAreaFallback.Primary);
            var work = display.WorkArea;
            uint dpi = GetDpiForWindow(_hwnd);
            double scale = dpi > 0 ? dpi / 96.0 : 1.0;
            int w = (int)Math.Round(OverlayWidth * scale);
            int h = Math.Min((int)Math.Round(OverlayHeight * scale), work.Height - 24);
            int margin = (int)Math.Round(12 * scale);

            _appWindow.MoveAndResize(new RectInt32(
                work.X + work.Width - w - margin,
                work.Y + work.Height - h - margin,
                w,
                h));
        }
        catch
        {
            _appWindow.Resize(new SizeInt32(OverlayWidth, OverlayHeight));
        }
    }

    private void OnWindowActivated(object sender, WindowActivatedEventArgs args)
    {
        // Auto-dismiss compact overlay when user clicks elsewhere, unless waiting on a Smart Connect prompt.
        if (args.WindowActivationState == WindowActivationState.Deactivated && _appWindow.IsVisible && !ViewModel.HasSmartPrompt)
        {
            HideOverlay();
        }
    }

    private void OnClosing(AppWindow sender, AppWindowClosingEventArgs args)
    {
        if (!_allowClose)
        {
            args.Cancel = true;
            HideOverlay();
        }
    }

    private void OnRootKeyDown(object sender, KeyRoutedEventArgs e)
    {
        if (e.Key == VirtualKey.Escape)
        {
            if (ViewModel.HasSmartPrompt)
            {
                ViewModel.DismissSmartPromptCommand.Execute(null);
            }
            HideOverlay();
            e.Handled = true;
        }
    }

    private void OnOpenFullAppClick(object sender, RoutedEventArgs e)
    {
        HideOverlay();
        _onOpenFullApp();
    }

    private void OnHideClick(object sender, RoutedEventArgs e)
    {
        HideOverlay();
    }

    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(nint hwnd);

    [DllImport("user32.dll")]
    private static extern bool ShowWindow(nint hWnd, int nCmdShow);

    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(nint hWnd);

    [DllImport("user32.dll")]
    private static extern bool SetWindowPos(nint hWnd, nint hWndInsertAfter, int X, int Y, int cx, int cy, uint uFlags);
}
