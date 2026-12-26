# Tasks & Ownership

| ID | Phase | Task | Owner | Status | Notes |
|---|---|---|---|---|---|
| T-001 | P1 | Inspect workspace, toolchain, SDKs, and connected BT hardware | Antigravity | Done | VS2026 Pro, MSVC 14.52, .NET 11, WinSDK 26100, 2 BT headsets connected |
| T-002 | P1 | Create CMake, MSBuild, NuGet, and repo configuration | Antigravity | Done | Zero-warning Release build via `scripts/build.ps1` |
| T-003 | P1 | Author shared engineering docs | Antigravity | Done | 7 core docs + README |
| T-004 | P2 | Implement `DeviceEnumerator` + PnP BT/battery metadata + hot-plug monitor | Antigravity | Done | Stable `SWD\MMDEVAPI` IDs; real battery read (50% / 100%) |
| T-005 | P2 | Deliver `rfl_audiolink_cli.exe` (`list`, `monitor`, `probe`, `play-tone`, `mirror`, `split`) | Antigravity | Done | Verified on real hardware |
| T-006 | P4 | Implement `rfl_audio_core` (SPSC ring buffer, format converter, resampler, delay line, sync controller, signal generator) | Antigravity | Done | 7/7 native unit tests passing via CTest |
| T-007 | P3/P4 | Implement `WasapiCapture` (process-exclude + endpoint loopback) & `OutputPipeline` | Antigravity | Done | `IAudioClient3` opt-in + `IAudioClient` fallback |
| T-008 | P3/P5 | Implement `MultiOutputEngine` with independent failure isolation & reconnection | Antigravity | Done | Up to 8 outputs; verified fault isolation (`0x80070490`) |
| T-009 | P3/P5 | Test real 2-device BT playback (`Airdopes 161` + `BUDS 2`) & 3-device playback | Antigravity | Done | 0 underruns, 0 drops, 0.0–0.2% CPU, 13.9–15.0 MB RAM |
| T-010 | P6 | Implement `rfl_audio_engine.dll` C ABI + `rfl_audio_host.exe` secure Named Pipe IPC | Antigravity | Done | User-SID DACL; end-to-end IPC verification in progress |
| T-011 | P6 | Implement `RFL.AudioLink.Contracts` (IPC client, DTOs, SQLite store) + xUnit tests | Antigravity | Done | 3/3 xUnit tests passing |
| T-012 | P7 | Build & smoke-test `RFL.AudioLink.App` (WinUI 3 Fluent UI + tray + 4-slot UI) | Antigravity | Done | Launched cleanly, spawned host, created SQLite DB, 0 error events |
| T-013 | P6 | Build, DCH-verify, test-sign & live-verify WaveRT driver (`RflAudioLinkVad.sys`) + Virtual Endpoint mode | Antigravity | Done | Live in Win11 Sound output as `Speakers (RFL AudioLink)`; end-to-end dual-BT routing verified (0 drops, 0.19% CPU, 13.67 MB RSS) |
| T-014 | P8 | Test 3 and 4 simultaneous BT devices & multiple USB BT adapters | Antigravity | In Progress | 3 simultaneous devices user-confirmed working; 4th paired headset & USB BT adapter open |
| T-015 | P8 | Long-duration soak test and acoustic sync measurement | Antigravity | In Progress | 60.5 s dual-BT soak passed (0.09% avg CPU, 14.66 MB peak, 0 drops — see `docs/SOAK_REPORT_2026-12-26.md`); 60-min soak & acoustic test open |
| T-016 | P8 | Installer packaging, lifecycle test, and Windows 10 verification | Antigravity | In Progress | Per-user Inno Setup 7 installer (`37.01 MB`) verified end-to-end (install/launch/uninstall exit 0) & portable ZIP (`53.23 MB`); Win10 testing open |
| T-017 | P7 | Custom multi-size app/window/tray/installer icon (`rfl-audiolink.ico`) | Antigravity | Done | 16/32/48/256 px PNG-backed ICO wired cleanly |
| T-018 | P6 | Native C ABI integration test (`rfl_audio_engine_capi_tests`) | Antigravity | Done | 2/2 CTest suites passing |
| T-019 | P7 | v1.0.0-beta.1 polish: remove Auto Sync & Test Chime, Alt+A default hotkey, desktop-only splash, Dashboard/Settings/About sidebar, MIT License, in-app driver manager, smart BT auto-prompt, dedicated-thread OS volume/mute sync, Program Files installer, size/runtime optimizations | Antigravity | Done | 0 warnings, 0 errors; 2/2 CTest + 3/3 xUnit passing; bundled `driver\`, `scripts\driver-action.ps1`, and `LICENSE` |
