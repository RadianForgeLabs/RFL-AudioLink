using System.Diagnostics;
using System.Runtime.InteropServices;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using Windows.Foundation;
using Windows.Graphics;
using Windows.UI;
using WinRT.Interop;

namespace RFL.AudioLink.App;

public sealed partial class SplashWindow : Window
{
    private const int SplashWidth = 540;
    private const int SplashHeight = 350;
    private const double DurationMs = 1100.0;
    private const double FadeMs = 220.0;
    private const double HoldRatio = 0.14;
    private const double TrackWidth = 290.0;

    private readonly nint _hwnd;
    private readonly AppWindow _appWindow;
    private readonly Action _onCompleted;
    private readonly Stopwatch _clock = new();
    private bool _fading;
    private double _fadeStartMs;
    private bool _finished;

    public SplashWindow(bool useLightTheme, Action onCompleted)
    {
        _onCompleted = onCompleted;
        InitializeComponent();

        _hwnd = WindowNative.GetWindowHandle(this);
        Microsoft.UI.WindowId windowId = Win32Interop.GetWindowIdFromWindow(_hwnd);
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

        ApplySplashTheme(useLightTheme);
        CenterOnPrimary();

        // Start RFL -> RFL Studios animation on first rendered frame.
        CompositionTarget.Rendering += OnRenderFrame;
        _clock.Start();
    }

    private void ApplySplashTheme(bool light)
    {
        if (light)
        {
            RootGrid.Background = new SolidColorBrush(Color.FromArgb(255, 255, 255, 255));
            AppTitleText.Foreground = new SolidColorBrush(Color.FromArgb(255, 17, 24, 39));
            ProgressTrack.Background = new SolidColorBrush(Color.FromArgb(255, 229, 231, 235));
            StatusLabelText.Foreground = new SolidColorBrush(Color.FromArgb(255, 75, 85, 99));
            PercentText.Foreground = new SolidColorBrush(Color.FromArgb(255, 17, 24, 39));
            AmbientGlow.Opacity = 0.25;
        }
        else
        {
            RootGrid.Background = new SolidColorBrush(Color.FromArgb(255, 7, 9, 17));
            AppTitleText.Foreground = new SolidColorBrush(Color.FromArgb(255, 226, 232, 240));
            ProgressTrack.Background = new SolidColorBrush(Color.FromArgb(31, 255, 255, 255));
            StatusLabelText.Foreground = new SolidColorBrush(Color.FromArgb(255, 148, 163, 184));
            PercentText.Foreground = new SolidColorBrush(Color.FromArgb(255, 248, 250, 252));
            AmbientGlow.Opacity = 0.50;
        }
    }

    private void CenterOnPrimary()
    {
        try
        {
            var display = DisplayArea.GetFromWindowId(_appWindow.Id, DisplayAreaFallback.Primary);
            var work = display.WorkArea;
            uint dpi = GetDpiForWindow(_hwnd);
            double scale = dpi > 0 ? dpi / 96.0 : 1.0;
            int w = (int)Math.Round(SplashWidth * scale);
            int h = (int)Math.Round(SplashHeight * scale);
            _appWindow.MoveAndResize(new RectInt32(
                work.X + (work.Width - w) / 2,
                work.Y + (work.Height - h) / 2,
                w,
                h));
        }
        catch
        {
            _appWindow.Resize(new SizeInt32(SplashWidth, SplashHeight));
        }
    }

    private void OnRenderFrame(object? sender, object e)
    {
        if (_finished) return;
        double elapsed = _clock.Elapsed.TotalMilliseconds;

        if (!_fading)
        {
            double t = Math.Clamp(elapsed / DurationMs, 0.0, 1.0);
            double pct = EaseOutCubic(t);
            ProgressFill.Width = TrackWidth * pct;
            PercentText.Text = $"{(int)Math.Round(pct * 100.0)}%";

            double wipeT = t <= HoldRatio ? 0.0 : Math.Clamp((t - HoldRatio) / (1.0 - HoldRatio), 0.0, 1.0);
            double eased = EaseInOutCubic(wipeT);
            ApplyWipe(eased);

            if (t >= 1.0)
            {
                _fading = true;
                _fadeStartMs = elapsed;
            }
        }
        else
        {
            double ft = Math.Clamp((elapsed - _fadeStartMs) / FadeMs, 0.0, 1.0);
            RootGrid.Opacity = 1.0 - EaseInOutCubic(ft);
            if (ft >= 1.0)
            {
                _finished = true;
                CompositionTarget.Rendering -= OnRenderFrame;
                _onCompleted();
                Close();
            }
        }
    }

    private void ApplyWipe(double eased)
    {
        // Sweep split coordinate across the rotated 1000x505 stage (-220 -> 1220).
        double splitX = -220.0 + eased * 1440.0;
        const double leftBound = -300.0;
        const double rightBound = 1300.0;
        const double topY = -120.0;
        const double height = 760.0;

        double toWidth = Math.Clamp(splitX - leftBound, 0.0, rightBound - leftBound);
        double fromX = Math.Clamp(splitX, leftBound, rightBound);
        double fromWidth = Math.Clamp(rightBound - fromX, 0.0, rightBound - leftBound);

        ToClipRect.Rect = new Rect(leftBound, topY, toWidth, height);
        FromClipRect.Rect = new Rect(fromX, topY, fromWidth, height);

        double s = 1.02 - 0.02 * EaseOutCubic(eased);
        ToScale.ScaleX = s;
        ToScale.ScaleY = s;

        ShimmerTransform.TranslateX = splitX;
        ShimmerBeam.Opacity = Math.Sin(eased * Math.PI) * 0.45;
        AmbientGlow.Opacity = 0.35 + 0.35 * eased;
    }

    private static double EaseOutCubic(double t) => 1.0 - Math.Pow(1.0 - t, 3.0);
    private static double EaseInOutCubic(double t) => t < 0.5 ? 4.0 * t * t * t : 1.0 - Math.Pow(-2.0 * t + 2.0, 3.0) / 2.0;

    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(nint hwnd);
}
