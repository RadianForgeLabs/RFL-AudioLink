using Microsoft.UI.Xaml;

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
            Exit();
            return;
        }

        _window = new MainWindow();
        _window.Activate();
    }
}
