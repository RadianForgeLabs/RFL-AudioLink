# Testing Strategy

## 1. Automated Unit Tests

- **Native (`tests/native`)**: Run via `ctest --preset x64-release`:
  - `SpscRingBuffer`: wraparound, full/empty boundaries, partial read/write, overflow/drop metrics, clear.
  - `FormatConverter`: PCM16, PCM24 (packed 3-byte), PCM32, Float32, mono/stereo/5.1/7.1 downmix & upmix, saturation clamping.
  - `StreamingResampler`: unity passthrough, 44.1 kHz ↔ 48 kHz ratio accuracy, dynamic drift adjustment (`±0.5%`), frame continuity across chunk boundaries.
  - `DelayLine`: 0 ms bypass, exact sample delay accuracy, runtime delay ramp/change without clicks or out-of-bounds.
  - `SyncController`: initial latency calculation, steady-state zero error, positive/negative drift clamping, large excursion re-prime trigger.
  - `SignalGenerator`: amplitude calibration (`dBFS`), smooth phase continuity, mute/fade envelope.
- **Managed (`tests/managed/RFL.AudioLink.Contracts.Tests`)**: Run via `dotnet test`:
  - IPC JSON request/response serialization round-trips.
  - SQLite settings repository create/migrate/save/load/update/delete.
  - Device selection validation & volume/delay clamping.

## 2. Real-Device Integration Tests (CLI + Engine)

Run with `rfl_audiolink_cli.exe`:
1. Endpoint discovery (`list`) — verify IDs, transport classifications, mix formats, default roles, and battery property reporting (empty when unavailable).
2. Endpoint capability probe (`probe`) — verify `IAudioClient` and `IAudioClient3` shared-mode period results.
3. Single Bluetooth playback (`play-tone` to 1 endpoint).
4. Dual Bluetooth simultaneous playback (`play-tone` to 2 endpoints, verifying both clocks advance, underruns/overruns, CPU, RSS memory).
5. Dual Bluetooth loopback mirror (`mirror` capturing system audio excluding self and routing to secondary endpoint).
6. Three-device simultaneous playback (2 BT + 1 wired speaker as baseline for 3-pipeline isolation; 3 BT when 3rd headset is paired/connected).
7. Fault isolation & disconnect/reconnect test (unpair/disconnect one device during playback; verify remaining stream stays alive).
8. Long-duration stability soak & clock drift tracking.

## 3. Manual UI & System Integration Tests

- Launch `RFL.AudioLink.App.exe`, verify `rfl_audio_host.exe` starts cleanly without admin prompt.
- Verify Fluent light/dark theme switching, responsive layout, system tray actions (status, quick mute, open, exit).
- Verify no fabricated battery values appear when driver returns empty.
- Verify closing the app terminates audio cleanly and leaves Windows default audio unchanged.
