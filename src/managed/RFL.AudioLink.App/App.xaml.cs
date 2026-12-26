using Microsoft.UI.Xaml;
using RFL.AudioLink.App.Services;
using RFL.AudioLink.Contracts.Storage;

namespace RFL.AudioLink.App;

public partial class App : Application
{
    private Mutex? _singleInstanceMutex;
    private MainWindow? _window;
    private SplashWindow? _splash;

    public App()
    {
        InitializeComponent();
    }

    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        _singleInstanceMutex = new Mutex(initiallyOwned: true, name: @"Local\RFL.AudioLink.App", out bool createdNew);
        if (!createdNew)
        {
            TrayIconService.BroadcastShowExistingInstance();
            Exit();
            return;
        }

        bool startMinimized = Environment.GetCommandLineArgs()
            .Any(a => string.Equals(a, "--minimized", StringComparison.OrdinalIgnoreCase));

        var settingsRepo = new SettingsRepository();
        settingsRepo.Initialize();
        var initialSettings = settingsRepo.LoadSettings();

        _window = new MainWindow(settingsRepo, initialSettings, startMinimized);

        if (startMinimized)
        {
            return;
        }

        bool useLightSplash = initialSettings.ThemeMode switch
        {
            "Light" => true,
            "Dark" => false,
            _ => RequestedTheme == ApplicationTheme.Light
        };

        _splash = new SplashWindow(useLightSplash, () =>
        {
            _splash = null;
            _window?.Activate();
        });
        _splash.Activate();
    }
}
