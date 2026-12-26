using Microsoft.UI.Dispatching;
using Microsoft.UI.Xaml.Media.Imaging;
using Windows.Media.Control;
using Windows.Storage.Streams;

namespace RFL.AudioLink.App.Services;

public sealed record MediaSessionSnapshot(
    bool HasSession,
    string Title,
    string Artist,
    string SourceApp,
    bool IsPlaying,
    BitmapImage? Thumbnail);

// Reads and controls the active Windows media session (Spotify, Chrome/YouTube, Edge, VLC, etc.)
// via the official WinRT GlobalSystemMediaTransportControlsSessionManager (GSMTC) API.
public sealed class MediaControlService : IDisposable
{
    private readonly DispatcherQueue _dispatcher;
    private readonly Action<MediaSessionSnapshot> _onUpdated;
    private GlobalSystemMediaTransportControlsSessionManager? _manager;
    private GlobalSystemMediaTransportControlsSession? _currentSession;
    private bool _disposed;

    public MediaControlService(DispatcherQueue dispatcher, Action<MediaSessionSnapshot> onUpdated)
    {
        _dispatcher = dispatcher;
        _onUpdated = onUpdated;
    }

    public async Task InitializeAsync()
    {
        try
        {
            _manager = await GlobalSystemMediaTransportControlsSessionManager.RequestAsync();
            if (_manager is null || _disposed) return;

            _manager.CurrentSessionChanged += OnCurrentSessionChanged;
            AttachSession(_manager.GetCurrentSession());
            await RefreshAsync();
        }
        catch
        {
            // Media controls stay gracefully idle if GSMTC is unavailable.
        }
    }

    private void OnCurrentSessionChanged(GlobalSystemMediaTransportControlsSessionManager sender, CurrentSessionChangedEventArgs args)
    {
        AttachSession(sender.GetCurrentSession());
        _ = RefreshAsync();
    }

    private void AttachSession(GlobalSystemMediaTransportControlsSession? session)
    {
        if (_currentSession is not null)
        {
            try
            {
                _currentSession.MediaPropertiesChanged -= OnSessionChanged;
                _currentSession.PlaybackInfoChanged -= OnPlaybackChanged;
            }
            catch { }
        }

        _currentSession = session;
        if (_currentSession is not null)
        {
            try
            {
                _currentSession.MediaPropertiesChanged += OnSessionChanged;
                _currentSession.PlaybackInfoChanged += OnPlaybackChanged;
            }
            catch { }
        }
    }

    private void OnSessionChanged(GlobalSystemMediaTransportControlsSession sender, MediaPropertiesChangedEventArgs args)
        => _ = RefreshAsync();

    private void OnPlaybackChanged(GlobalSystemMediaTransportControlsSession sender, PlaybackInfoChangedEventArgs args)
        => _ = RefreshAsync();

    public async Task RefreshAsync()
    {
        if (_disposed) return;
        var session = _currentSession ?? _manager?.GetCurrentSession();
        if (session is null)
        {
            _dispatcher.TryEnqueue(() => _onUpdated(new MediaSessionSnapshot(false, "No media playing", "Play music or video to control it here", string.Empty, false, null)));
            return;
        }

        try
        {
            var props = await session.TryGetMediaPropertiesAsync();
            var playback = session.GetPlaybackInfo();
            bool isPlaying = playback.PlaybackStatus == GlobalSystemMediaTransportControlsSessionPlaybackStatus.Playing;
            string title = string.IsNullOrWhiteSpace(props?.Title) ? "Media Session" : props.Title;
            string artist = string.IsNullOrWhiteSpace(props?.Artist) ? (props?.AlbumTitle ?? string.Empty) : props.Artist;
            string app = CleanAppName(session.SourceAppUserModelId);

            byte[]? thumbBytes = null;
            if (props?.Thumbnail is not null)
            {
                try
                {
                    using var stream = await props.Thumbnail.OpenReadAsync();
                    if (stream.Size > 0 && stream.Size < 2 * 1024 * 1024)
                    {
                        using var reader = new DataReader(stream.GetInputStreamAt(0));
                        await reader.LoadAsync((uint)stream.Size);
                        thumbBytes = new byte[stream.Size];
                        reader.ReadBytes(thumbBytes);
                    }
                }
                catch { }
            }

            _dispatcher.TryEnqueue(async () =>
            {
                if (_disposed) return;
                BitmapImage? bitmap = null;
                if (thumbBytes is { Length: > 0 })
                {
                    try
                    {
                        using var ms = new MemoryStream(thumbBytes);
                        using var ras = ms.AsRandomAccessStream();
                        bitmap = new BitmapImage { DecodePixelWidth = 96 };
                        await bitmap.SetSourceAsync(ras);
                    }
                    catch
                    {
                        bitmap = null;
                    }
                }
                _onUpdated(new MediaSessionSnapshot(true, title, artist, app, isPlaying, bitmap));
            });
        }
        catch
        {
            // Transient GSMTC session teardown; safe to ignore.
        }
    }

    public async Task TogglePlayPauseAsync()
    {
        var session = _currentSession ?? _manager?.GetCurrentSession();
        if (session is null) return;
        try { await session.TryTogglePlayPauseAsync(); } catch { }
        await Task.Delay(120);
        await RefreshAsync();
    }

    public async Task NextAsync()
    {
        var session = _currentSession ?? _manager?.GetCurrentSession();
        if (session is null) return;
        try { await session.TrySkipNextAsync(); } catch { }
        await Task.Delay(150);
        await RefreshAsync();
    }

    public async Task PreviousAsync()
    {
        var session = _currentSession ?? _manager?.GetCurrentSession();
        if (session is null) return;
        try { await session.TrySkipPreviousAsync(); } catch { }
        await Task.Delay(150);
        await RefreshAsync();
    }

    private static string CleanAppName(string? aumid)
    {
        if (string.IsNullOrWhiteSpace(aumid)) return string.Empty;
        string name = aumid.Split('!').FirstOrDefault() ?? aumid;
        if (name.EndsWith(".exe", StringComparison.OrdinalIgnoreCase))
        {
            name = name[..^4];
        }
        return name.Length > 24 ? name[..24] : name;
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        AttachSession(null);
        if (_manager is not null)
        {
            try { _manager.CurrentSessionChanged -= OnCurrentSessionChanged; } catch { }
            _manager = null;
        }
    }
}
