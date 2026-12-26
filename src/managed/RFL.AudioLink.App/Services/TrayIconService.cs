using System.Runtime.InteropServices;

namespace RFL.AudioLink.App.Services;

// Lightweight Win32 Shell_NotifyIconW system tray integration with zero external dependencies.
public sealed class TrayIconService : IDisposable
{
    private const uint WmUser = 0x0400;
    private const uint WmTrayIcon = WmUser + 42;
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
    private const uint CmdOpen = 1001;
    private const uint CmdMute = 1002;
    private const uint CmdExit = 1003;

    private delegate nint WndProcDelegate(nint hWnd, uint msg, nint wParam, nint lParam);

    private readonly nint _ownerHwnd;
    private readonly Action _onOpen;
    private readonly Action _onToggleMute;
    private readonly Action _onExit;
    private readonly Func<string> _statusTextProvider;
    private readonly Func<bool> _isMutedProvider;
    private readonly WndProcDelegate _wndProc;

    private nint _prevWndProc;
    private nint _iconHandle;
    private bool _ownsIcon;
    private bool _added;
    private bool _disposed;

    public TrayIconService(
        nint ownerHwnd,
        Func<string> statusTextProvider,
        Func<bool> isMutedProvider,
        Action onOpen,
        Action onToggleMute,
        Action onExit)
    {
        _ownerHwnd = ownerHwnd;
        _statusTextProvider = statusTextProvider;
        _isMutedProvider = isMutedProvider;
        _onOpen = onOpen;
        _onToggleMute = onToggleMute;
        _onExit = onExit;
        _wndProc = WindowProc;

        string iconPath = Path.Combine(AppContext.BaseDirectory, "Assets", "rfl-audiolink.ico");
        if (File.Exists(iconPath))
        {
            _iconHandle = LoadImageW(0, iconPath, 1 /* IMAGE_ICON */, 16, 16, 0x0010 /* LR_LOADFROMFILE */);
            _ownsIcon = _iconHandle != 0;
        }
        if (_iconHandle == 0)
        {
            _iconHandle = LoadIconW(0, 32512); // IDI_APPLICATION fallback icon
        }
        _prevWndProc = SetWindowLongPtrW(_ownerHwnd, -4, Marshal.GetFunctionPointerForDelegate(_wndProc));

        var data = CreateNotifyData("RFL AudioLink — Idle");
        _added = Shell_NotifyIconW(NimAdd, ref data);
    }

    public void UpdateTooltip(string tooltip)
    {
        if (!_added || _disposed) return;
        var data = CreateNotifyData(tooltip.Length > 120 ? tooltip[..120] : tooltip);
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
        if (msg == WmTrayIcon)
        {
            uint mouseMsg = (uint)(lParam.ToInt64() & 0xFFFF);
            if (mouseMsg is WmLButtonUp or WmLButtonDblClk)
            {
                _onOpen();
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
            bool muted = _isMutedProvider();
            AppendMenuW(menu, MfString | (muted ? MfChecked : 0), CmdMute, muted ? "Unmute Master" : "Quick Mute");
            AppendMenuW(menu, MfString, CmdOpen, "Open RFL AudioLink");
            AppendMenuW(menu, MfSeparator, 0, string.Empty);
            AppendMenuW(menu, MfString, CmdExit, "Exit");

            GetCursorPos(out var pt);
            SetForegroundWindow(_ownerHwnd);
            uint cmd = TrackPopupMenu(menu, TpmReturnCmd | TpmRightButton, pt.X, pt.Y, 0, _ownerHwnd, 0);
            switch (cmd)
            {
                case CmdOpen: _onOpen(); break;
                case CmdMute: _onToggleMute(); break;
                case CmdExit: _onExit(); break;
            }
        }
        finally
        {
            DestroyMenu(menu);
        }
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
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
