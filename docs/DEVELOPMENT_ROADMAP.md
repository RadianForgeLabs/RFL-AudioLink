# Development Roadmap

- **Phase 1 — Project Foundation**: CMake + Ninja + MSBuild solution layout, shared docs, build/test scripts, native & managed project scaffolding.
- **Phase 2 — Audio Endpoint Discovery**: `DeviceEnumerator` with stable endpoint IDs, Bluetooth transport classification (A2DP / HFP / LE Audio / Wired / USB / Virtual), battery level queries where exposed, hot-plug `IMMNotificationClient`, diagnostic CLI (`list`, `monitor`, `probe`).
- **Phase 3 — Multiple Audio Output Prototype**: Simultaneous WASAPI playback to 2+ Bluetooth outputs (and 3+ where hardware permits) using independent render clients, format conversion, error detection, and disconnect recovery (`play-tone` and `mirror` modes).
- **Phase 4 — Production Audio Engine**: Preallocated SPSC ring buffers, cubic Hermite drift resampler, delay line, MMCSS scheduling, `IAudioClient3` probe with `IAudioClient` fallback, zero RT allocations.
- **Phase 5 — Synchronization & Diagnostics**: Stack latency measurement, per-device delay compensation (0–1000 ms), clock-drift PI controller, underrun/overrun tracking, live telemetry metrics.
- **Phase 6 — Windows Integration**: Secure user-scoped Named Pipe IPC host (`rfl_audio_host.exe`), SQLite settings persistence, Windows Service / startup evaluation, and WaveRT/SysVAD virtual audio endpoint design study (kernel implementation gated on signing & validation).
- **Phase 7 — WinUI 3 Desktop Application**: Native Windows 11 Fluent interface (Mica, Light/Dark themes, responsive layout), master control, per-device cards with volume/delay/mute/status/battery (only when reported), sync settings, connection errors, and system tray integration.
- **Phase 8 — Packaging & Broad Hardware Validation**: Extended adapter/headphone compatibility matrix, long-duration soak testing, CPU/RAM profiling, installer/uninstaller workflow, and Windows 10 compatibility verification.
