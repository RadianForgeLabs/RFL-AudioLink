using System.Text.Json;
using RFL.AudioLink.Contracts.Ipc;
using RFL.AudioLink.Contracts.Models;
using RFL.AudioLink.Contracts.Storage;
using Xunit;

namespace RFL.AudioLink.Contracts.Tests;

public sealed class ContractsTests
{
    [Fact]
    public void SettingsRepository_RoundTripsSettingsAndProfiles()
    {
        string tempDb = Path.Combine(Path.GetTempPath(), $"rfl_audiolink_test_{Guid.NewGuid():N}.db");
        try
        {
            var repo = new SettingsRepository(tempDb);
            repo.Initialize();

            repo.SaveSettings(new AppSettings
            {
                ThemeMode = "Dark",
                EngineMode = "TestTone",
                TargetBufferMs = 95.5,
                EnableDriftCompensation = false,
                MinimizeToTray = true,
                ShowHandsFreeEndpoints = true,
                StartWithWindows = true,
                AutoPromptDevices = false,
                HotkeyModifiers = 0x0003, // MOD_ALT | MOD_CONTROL
                HotkeyKey = "L"
            });

            var loaded = repo.LoadSettings();
            Assert.Equal("Dark", loaded.ThemeMode);
            Assert.Equal("TestTone", loaded.EngineMode);
            Assert.Equal(95.5, loaded.TargetBufferMs, 2);
            Assert.False(loaded.EnableDriftCompensation);
            Assert.True(loaded.MinimizeToTray);
            Assert.True(loaded.ShowHandsFreeEndpoints);
            Assert.True(loaded.StartWithWindows);
            Assert.False(loaded.AutoPromptDevices);
            Assert.Equal(0x0003u, loaded.HotkeyModifiers);
            Assert.Equal("L", loaded.HotkeyKey);

            repo.UpsertProfile(new SavedOutputProfile
            {
                EndpointId = "{0.0.0.00000000}.{test-id}",
                DisplayName = "Headphones (Test)",
                Selected = true,
                Volume = 0.72,
                IsMuted = false,
                ManualDelayMs = 45.0
            });

            // Update existing profile & verify clamping.
            repo.UpsertProfile(new SavedOutputProfile
            {
                EndpointId = "{0.0.0.00000000}.{test-id}",
                DisplayName = "Headphones (Test Updated)",
                Selected = true,
                Volume = 9.0, // clamps to 1.5
                IsMuted = true,
                ManualDelayMs = 2000.0 // clamps to 1000
            });

            var profiles = repo.LoadProfiles();
            Assert.Single(profiles);
            var p = profiles["{0.0.0.00000000}.{test-id}"];
            Assert.Equal("Headphones (Test Updated)", p.DisplayName);
            Assert.Equal(1.5, p.Volume, 3);
            Assert.True(p.IsMuted);
            Assert.Equal(1000.0, p.ManualDelayMs, 3);
        }
        finally
        {
            if (File.Exists(tempDb))
            {
                File.Delete(tempDb);
            }
        }
    }

    [Fact]
    public void IpcResponse_DeserializesNativePayload()
    {
        const string json = """
        {
          "ok": true,
          "devices": [
            {
              "id": "{0.0.0.00000000}.{abc}",
              "friendlyName": "Headphones (Airdopes 161)",
              "transport": "BluetoothClassicA2DP",
              "isBluetooth": true,
              "isActive": true,
              "batteryPercent": 50,
              "sampleRate": 44100,
              "channels": 2,
              "sampleFormat": "FLOAT32",
              "supportsAudioClient3": true
            }
          ]
        }
        """;

        var resp = JsonSerializer.Deserialize<IpcResponse>(json);
        Assert.NotNull(resp);
        Assert.True(resp!.Ok);
        Assert.NotNull(resp.Devices);
        Assert.Single(resp.Devices!);
        var dev = resp.Devices![0];
        Assert.True(dev.HasBattery);
        Assert.Equal(50, dev.BatteryPercent);
        Assert.Equal("Bluetooth Classic (A2DP)", dev.TransportDisplay);
        Assert.Equal(44100u, dev.SampleRate);
    }

    [Fact]
    public void AudioDeviceDto_BatteryNegativeMeansUnavailable()
    {
        var dev = new AudioDeviceDto { BatteryPercent = -1 };
        Assert.False(dev.HasBattery);
    }
}
