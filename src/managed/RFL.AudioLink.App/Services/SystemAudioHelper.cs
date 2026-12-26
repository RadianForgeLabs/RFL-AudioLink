using System.Diagnostics;
using System.Runtime.InteropServices;

namespace RFL.AudioLink.App.Services;

// Documented Win32 helpers for opening Windows 11's Sound output flyout (Win+Ctrl+V),
// Sound Settings, and external URLs. Never uses undocumented audio policy COM interfaces.
public static class SystemAudioHelper
{
    private const uint InputKeyboard = 1;
    private const uint KeyEventFKeyUp = 0x0002;
    private const ushort VkLWin = 0x5B;
    private const ushort VkControl = 0x11;
    private const ushort VkV = 0x56;

    public static bool OpenSoundOutputFlyout()
    {
        if (!OperatingSystem.IsWindows())
        {
            return false;
        }

        // Send Win+Ctrl+V directly using documented SendInput to open Windows 11's Sound output switcher.
        var inputs = new Input[]
        {
            MakeKey(VkLWin, keyUp: false),
            MakeKey(VkControl, keyUp: false),
            MakeKey(VkV, keyUp: false),
            MakeKey(VkV, keyUp: true),
            MakeKey(VkControl, keyUp: true),
            MakeKey(VkLWin, keyUp: true),
        };
        uint sent = SendInput((uint)inputs.Length, inputs, Marshal.SizeOf<Input>());
        return sent == inputs.Length;
    }

    public static void OpenSoundSettings()
    {
        Process.Start(new ProcessStartInfo("ms-settings:sound") { UseShellExecute = true });
    }

    public static void OpenUrl(string url)
    {
        Process.Start(new ProcessStartInfo(url) { UseShellExecute = true });
    }

    public static void OpenFolder(string path)
    {
        if (Directory.Exists(path))
        {
            Process.Start(new ProcessStartInfo("explorer.exe", $"\"{path}\"") { UseShellExecute = true });
        }
    }

    private static Input MakeKey(ushort vk, bool keyUp) => new()
    {
        type = InputKeyboard,
        u = new InputUnion
        {
            ki = new KeyboardInput
            {
                wVk = vk,
                wScan = 0,
                dwFlags = keyUp ? KeyEventFKeyUp : 0,
                time = 0,
                dwExtraInfo = 0
            }
        }
    };

    [StructLayout(LayoutKind.Sequential)]
    private struct Input
    {
        public uint type;
        public InputUnion u;
    }

    [StructLayout(LayoutKind.Explicit)]
    private struct InputUnion
    {
        [FieldOffset(0)]
        public MouseInput mi;
        [FieldOffset(0)]
        public KeyboardInput ki;
        [FieldOffset(0)]
        public HardwareInput hi;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct MouseInput
    {
        public int dx;
        public int dy;
        public uint mouseData;
        public uint dwFlags;
        public uint time;
        public nint dwExtraInfo;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct KeyboardInput
    {
        public ushort wVk;
        public ushort wScan;
        public uint dwFlags;
        public uint time;
        public nint dwExtraInfo;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct HardwareInput
    {
        public uint uMsg;
        public ushort wParamL;
        public ushort wParamH;
    }

    [DllImport("user32.dll", SetLastError = true)]
    private static extern uint SendInput(uint nInputs, Input[] pInputs, int cbSize);
}
