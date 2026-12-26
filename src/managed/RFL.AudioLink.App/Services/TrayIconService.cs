using System.Runtime.InteropServices;

namespace RFL.AudioLink.App.Services;

// Lightweight Win32 Shell_NotifyIconW system tray integration:
// - Right-click menu has TWO clear options: "Open Overlay (Alt+R)" and "Open Full App"
// - Left-click toggles the compact Overlay popup
// - Global Alt+R hotkey toggles ONLY the compact Overlay popup
// - Explorer restart recovery + single-instance wake message
public sealed class TrayIconService : IDisposable
{
    public const string ShowWindowMessageName = "RFL.AudioLink.ShowWindow";

    private const uint WmUser = 0x0400;
    private const uint WmTrayIcon = WmUser + 42;
    private const uint WmHotKey = 0x0312;
    private const uint WmLButtonUp = 0x0202;
    private const uint WmLButtonDblClk = 0x0203;
    private const uint WmRButtonUp = 0x0205;

    private const uint NimAdd = 0x00000000;
    private const uint NimModify = 0x00000001;
    private const uint NimDelete = 0x00000002;
    private const uint NifMessage = 0x00000001;
    private const uint NifIcon = 0x00000002;
    private const uint NifTip = 0x00000004;

    private const uint MfString = 0x00000000;
    private const uint MfGrayed = 0x00000001;
    private const uint MfSeparator = 0x00000800;
    private const uint MfChecked = 0x00000008;
    private const uint TpmReturnCmd = 0x0100;
    private const uint TpmRightButton = 0x0002;

    private const uint CmdOpenOverlay = 1001;
    private const uint CmdOpenFullApp = 1002;
    private const uint CmdMute = 1003;
    private const uint CmdExit = 1004;

    private const int HotkeyId = 0x5246; // 'RF'
    public const uint ModAlt = 0x0001;
    public const uint ModControl = 0x0002;
    public const uint ModShift = 0x0004;
    private const uint ModNoRepeat = 0x4000;
    private const uint VkA = 0x41;

    private delegate nint WndProcDelegate(nint hWnd, uint msg, nint wParam, nint lParam);

    private readonly nint _ownerHwnd;
    private readonly Action _onToggleOverlay;
    private readonly Action _onOpenFullApp;
    private readonly Action _onShowFromDesktopLaunch;
    private readonly Action _onToggleMute;
    private readonly Action _onExit;
    private readonly Func<string> _statusTextProvider;
    private readonly Func<bool> _isMutedProvider;
    private readonly WndProcDelegate _wndProc;
    private readonly uint _wmTaskbarCreated;
    private readonly uint _wmShowWindow;

    private nint _prevWndProc;
    private nint _iconHandle;
    private bool _ownsIcon;
    private bool _added;
    private bool _hotkeyRegistered;
    private string _hotkeyLabel = "Alt+A";
    private bool _disposed;

    public TrayIconService(
        nint ownerHwnd,
        Func<string> statusTextProvider,
        Func<bool> isMutedProvider,
        Action onToggleOverlay,
        Action onOpenFullApp,
        Action onShowFromDesktopLaunch,
        Action onToggleMute,
        Action onExit,
        uint initialModifiers = ModAlt,
        uint initialVk = VkA,
        string initialLabel = "Alt+A")
    {
        _ownerHwnd = ownerHwnd;
        _statusTextProvider = statusTextProvider;
        _isMutedProvider = isMutedProvider;
        _onToggleOverlay = onToggleOverlay;
        _onOpenFullApp = onOpenFullApp;
        _onShowFromDesktopLaunch = onShowFromDesktopLaunch;
        _onToggleMute = onToggleMute;
        _onExit = onExit;
        _wndProc = WindowProc;

        _wmTaskbarCreated = RegisterWindowMessageW("TaskbarCreated");
        _wmShowWindow = RegisterWindowMessageW(ShowWindowMessageName);

        string iconPath = Path.Combine(AppContext.BaseDirectory, "Assets", "rfl-audiolink.ico");
        if (File.Exists(iconPath))
        {
            _iconHandle = LoadImageW(0, iconPath, 1 /* IMAGE_ICON */, 16, 16, 0x0010 /* LR_LOADFROMFILE */);
            _ownsIcon = _iconHandle != 0;
        }
        if (_iconHandle == 0)
        {
            _iconHandle = LoadIconW(0, 32512);
        }

        _prevWndProc = SetWindowLongPtrW(_ownerHwnd, -4, Marshal.GetFunctionPointerForDelegate(_wndProc));

        _hotkeyLabel = string.IsNullOrWhiteSpace(initialLabel) ? "Alt+A" : initialLabel;
        AddTrayIcon($"RFL AudioLink — {_hotkeyLabel} for overlay");
        _hotkeyRegistered = RegisterHotKey(_ownerHwnd, HotkeyId, initialModifiers | ModNoRepeat, initialVk);
    }

    public bool IsHotkeyRegistered => _hotkeyRegistered;
    public string HotkeyDisplayLabel => _hotkeyLabel;

    public bool UpdateHotkey(uint modifiers, uint vk, string label)
    {
        if (_disposed || _ownerHwnd == 0)
        {
            return false;
        }
        if (_hotkeyRegistered)
        {
            UnregisterHotKey(_ownerHwnd, HotkeyId);
            _hotkeyRegistered = false;
        }
        _hotkeyLabel = string.IsNullOrWhiteSpace(label) ? FormatHotkeyLabel(modifiers, vk) : label;
        _hotkeyRegistered = modifiers != 0 && vk != 0 && RegisterHotKey(_ownerHwnd, HotkeyId, modifiers | ModNoRepeat, vk);
        UpdateTooltip(_statusTextProvider());
        return _hotkeyRegistered;
    }

    public static string FormatHotkeyLabel(uint modifiers, string keyName)
    {
        var parts = new List<string>(4);
        if ((modifiers & ModControl) != 0) parts.Add("Ctrl");
        if ((modifiers & ModAlt) != 0) parts.Add("Alt");
        if ((modifiers & ModShift) != 0) parts.Add("Shift");
        parts.Add(string.IsNullOrWhiteSpace(keyName) ? "A" : keyName.Trim().ToUpperInvariant());
        return string.Join("+", parts);
    }

    public static string FormatHotkeyLabel(uint modifiers, uint vk)
        => FormatHotkeyLabel(modifiers, vk is >= 0x41 and <= 0x5A ? ((char)vk).ToString() : $"0x{vk:X}");

    public static uint ParseVirtualKey(string keyName)
    {
        string k = (keyName ?? "A").Trim().ToUpperInvariant();
        if (k.Length == 1 && k[0] is >= 'A' and <= 'Z')
        {
            return k[0];
        }
        if (k.Length == 1 && k[0] is >= '0' and <= '9')
        {
            return k[0];
        }
        if (k.StartsWith('F') && int.TryParse(k[1..], out int fn) && fn is >= 1 and <= 12)
        {
            return (uint)(0x70 + (fn - 1));
        }
        return VkA;
    }

    private void AddTrayIcon(string tip)
    {
        var data = CreateNotifyData(tip);
        _added = Shell_NotifyIconW(NimAdd, ref data);
    }

    public void UpdateTooltip(string tooltip)
    {
        if (!_added || _disposed) return;
        string full = tooltip.Contains(_hotkeyLabel, StringComparison.Ordinal) ? tooltip : $"{tooltip} ({_hotkeyLabel})";
        var data = CreateNotifyData(full.Length > 120 ? full[..120] : full);
        Shell_NotifyIconW(NimModify, ref data);
    }

    private NotifyIconData CreateNotifyData(string tip) => new()
    {
        cbSize = (uint)Marshal.SizeOf<NotifyIconData>(),
        hWnd = _ownerHwnd,
        uID = 1,
        uFlags = NifMessage | NifIcon | NifTip,
        uCallbackMessage = WmTrayIcon,
        hIcon = _iconHandle,
        szTip = tip
    };

    private nint WindowProc(nint hWnd, uint msg, nint wParam, nint lParam)
    {
        if (msg == WmHotKey && wParam.ToInt32() == HotkeyId)
        {
            _onToggleOverlay();
            return 0;
        }

        if (_wmShowWindow != 0 && msg == _wmShowWindow)
        {
            // Desktop icon clicked while already running: play splash screen before revealing full app.
            _onShowFromDesktopLaunch();
            return 0;
        }

        if (_wmTaskbarCreated != 0 && msg == _wmTaskbarCreated)
        {
            AddTrayIcon(_statusTextProvider());
            return 0;
        }

        if (msg == WmTrayIcon)
        {
            uint mouseMsg = (uint)(lParam.ToInt64() & 0xFFFF);
            if (mouseMsg is WmLButtonUp or WmLButtonDblClk)
            {
                _onToggleOverlay();
                return 0;
            }
            if (mouseMsg == WmRButtonUp)
            {
                ShowContextMenu();
                return 0;
            }
        }
        return CallWindowProcW(_prevWndProc, hWnd, msg, wParam, lParam);
    }

    private void ShowContextMenu()
    {
        nint menu = CreatePopupMenu();
        if (menu == 0) return;

        try
        {
            AppendMenuW(menu, MfString | MfGrayed, 0, _statusTextProvider());
            AppendMenuW(menu, MfSeparator, 0, string.Empty);
            AppendMenuW(menu, MfString, CmdOpenOverlay, _hotkeyRegistered ? $"Open Overlay  ({_hotkeyLabel})" : "Open Overlay");
            AppendMenuW(menu, MfString, CmdOpenFullApp, "Open Full App");
            AppendMenuW(menu, MfSeparator, 0, string.Empty);
            bool muted = _isMutedProvider();
            AppendMenuW(menu, MfString | (muted ? MfChecked : 0), CmdMute, muted ? "Unmute Master" : "Quick Mute");
            AppendMenuW(menu, MfSeparator, 0, string.Empty);
            AppendMenuW(menu, MfString, CmdExit, "Exit");

            GetCursorPos(out var pt);
            SetForegroundWindow(_ownerHwnd);
            uint cmd = TrackPopupMenu(menu, TpmReturnCmd | TpmRightButton, pt.X, pt.Y, 0, _ownerHwnd, 0);
            switch (cmd)
            {
                case CmdOpenOverlay: _onToggleOverlay(); break;
                case CmdOpenFullApp: _onOpenFullApp(); break;
                case CmdMute: _onToggleMute(); break;
                case CmdExit: _onExit(); break;
            }
        }
        finally
        {
            DestroyMenu(menu);
        }
    }

    public static void BroadcastShowExistingInstance()
    {
        uint msg = RegisterWindowMessageW(ShowWindowMessageName);
        if (msg != 0)
        {
            PostMessageW(0xFFFF /* HWND_BROADCAST */, msg, 0, 0);
        }
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        if (_hotkeyRegistered && _ownerHwnd != 0)
        {
            UnregisterHotKey(_ownerHwnd, HotkeyId);
            _hotkeyRegistered = false;
        }
        if (_added)
        {
            var data = CreateNotifyData(string.Empty);
            Shell_NotifyIconW(NimDelete, ref data);
            _added = false;
        }
        if (_prevWndProc != 0 && _ownerHwnd != 0)
        {
            SetWindowLongPtrW(_ownerHwnd, -4, _prevWndProc);
            _prevWndProc = 0;
        }
        if (_ownsIcon && _iconHandle != 0)
        {
            DestroyIcon(_iconHandle);
            _iconHandle = 0;
            _ownsIcon = false;
        }
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct NotifyIconData
    {
        public uint cbSize;
        public nint hWnd;
        public uint uID;
        public uint uFlags;
        public uint uCallbackMessage;
        public nint hIcon;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        public string szTip;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Point
    {
        public int X;
        public int Y;
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    private static extern bool Shell_NotifyIconW(uint dwMessage, ref NotifyIconData lpData);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern nint LoadIconW(nint hInstance, nint lpIconName);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern nint LoadImageW(nint hInst, string name, uint type, int cx, int cy, uint fuLoad);

    [DllImport("user32.dll")]
    private static extern bool DestroyIcon(nint hIcon);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern nint SetWindowLongPtrW(nint hWnd, int nIndex, nint dwNewLong);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern nint CallWindowProcW(nint lpPrevWndFunc, nint hWnd, uint Msg, nint wParam, nint lParam);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern uint RegisterWindowMessageW(string lpString);

    [DllImport("user32.dll")]
    private static extern bool PostMessageW(nint hWnd, uint Msg, nint wParam, nint lParam);

    [DllImport("user32.dll")]
    private static extern bool RegisterHotKey(nint hWnd, int id, uint fsModifiers, uint vk);

    [DllImport("user32.dll")]
    private static extern bool UnregisterHotKey(nint hWnd, int id);

    [DllImport("user32.dll")]
    private static extern nint CreatePopupMenu();

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern bool AppendMenuW(nint hMenu, uint uFlags, uint uIDNewItem, string lpNewItem);

    [DllImport("user32.dll")]
    private static extern uint TrackPopupMenu(nint hMenu, uint uFlags, int x, int y, int nReserved, nint hWnd, nint prcRect);

    [DllImport("user32.dll")]
    private static extern bool DestroyMenu(nint hMenu);

    [DllImport("user32.dll")]
    private static extern bool GetCursorPos(out Point lpPoint);

    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(nint hWnd);
}
