using Microsoft.UI.Xaml;
using RFL.AudioLink.App.Services;

namespace RFL.AudioLink.App;

public partial class App : Application
{
    private Mutex? _singleInstanceMutex;
    private MainWindow? _window;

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

        _window = new MainWindow(startMinimized);
        if (!startMinimized)
        {
            _window.Activate();
        }
    }
}
