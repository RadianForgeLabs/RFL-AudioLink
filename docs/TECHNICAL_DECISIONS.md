# Technical Decisions Log (ADR)

## ADR-001: Native C++20 Audio Engine + C# WinUI 3 Desktop App
- **Status**: Accepted
- **Context**: Real-time WASAPI audio routing requires deterministic latency, zero GC pauses, direct access to COM/Core Audio/CfgMgr32/MMCSS, and low CPU/RAM overhead. WinUI 3 provides native Windows 11 Fluent UI.
- **Decision**: Build core DSP and WASAPI layers in C++20 (`rfl_audio_core`, `rfl_audio_win`, `rfl_audio_engine.dll`, `rfl_audio_host.exe`), and the desktop UI in C# WinUI 3 (`RFL.AudioLink.App`) communicating over a user-scoped Named Pipe (`\\.\pipe\RFL.AudioLink.<UserSid>`).
- **Consequences**: UI restarts/crashes need not tear down audio streaming if run via `rfl_audio_host.exe`; CLI and tests exercise the exact same native engine library.

## ADR-002: Process Loopback (`VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK`) with Endpoint Fallback
- **Status**: Accepted
- **Context**: Standard WASAPI endpoint loopback captures all audio mixed into an endpoint — including RFL AudioLink's own playback if the capture endpoint overlaps an output endpoint. Also, `IAudioClient3::InitializeSharedAudioStream` does not support `AUDCLNT_STREAMFLAGS_LOOPBACK` (fails with `AUDCLNT_E_INVALID_STREAM_FLAG`).
- **Decision**: Use `IAudioClient::Initialize` with `AUDCLNT_SHAREMODE_SHARED | AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK` for endpoint loopback, and prefer Win10 2004+/Win11 `ActivateAudioInterfaceAsync(VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK, ...)` with `PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE` for system-wide Mirror Mode to avoid feedback loops. Keep `IAudioClient3` probing strictly for render pipelines.
- **Consequences**: Reliable loopback on Windows 11 without feedback; transparent fallback when process loopback is unavailable.

## ADR-003: Capability-Based Bluetooth Compatibility (Not LE Audio Only)
- **Status**: Accepted
- **Context**: Windows 11 Shared Audio (LE Audio multicast/broadcast) has no documented public third-party API to programmatically initiate or manage streams. Most deployed consumer headphones remain Bluetooth Classic A2DP.
- **Decision**: Treat all Bluetooth endpoints (A2DP, HFP, LE Audio) as standard Windows Core Audio `IMMDevice` endpoints augmented with PnP transport/capability/battery metadata. Never restrict discovery or playback to LE Audio.
- **Consequences**: Broad hardware compatibility across built-in and USB Bluetooth adapters; clear reporting of unsupported API capabilities.

## ADR-004: Zero-External-Dependency Native Unit Test Harness (Optional GoogleTest)
- **Status**: Accepted
- **Context**: Visual Studio 2026 + CMake + Ninja + Windows SDK 10.0.26100 are installed, while GoogleTest is not pre-installed in the local offline environment.
- **Decision**: Implement a tiny, self-contained CTest-compatible C++20 test harness (`tests/native/rfl_test.hpp`) with optional `-DRFL_ENABLE_GTEST=ON` support for environments where GoogleTest is installed via vcpkg. Avoid network fetches during default builds.
- **Consequences**: Reproducible, fast, offline builds and automated unit testing immediately; zero bloat.

## ADR-005: Unpackaged WinUI 3 with Windows App SDK 1.8 (Self-Contained Friendly)
- **Status**: Accepted
- **Context**: Local NuGet cache contains `Microsoft.WindowsAppSDK 1.8.260804001`, `Microsoft.Windows.SDK.BuildTools 10.0.28000.2705`, `CommunityToolkit.Mvvm 8.4.2`, `Microsoft.Data.Sqlite 8.0.0`, and `xunit 2.9.3`.
- **Decision**: Target `net10.0-windows10.0.26100.0` (LTS) with `WindowsPackageType=None` during development so `RFL.AudioLink.App.exe` runs directly without requiring MSIX sideloading or developer mode certs. MSIX / WiX installer packaging is a Phase 6/7 delivery step.

## ADR-006: Defer Kernel-Mode Virtual Audio Driver (WaveRT / SysVAD)
- **Status**: Accepted
- **Context**: True symmetric delay compensation across all outputs requires a virtual audio render endpoint. Kernel drivers require WDK, EV code signing, and careful install/uninstall/recovery tooling.
- **Decision**: Validate the complete user-mode WASAPI engine, sync controller, IPC host, and WinUI 3 app first. Evaluate WaveRT/SysVAD in Phase 6 after real-device multi-output behavior is measured.

## ADR-007: JSON-Lines Protocol over Secure Named Pipes
- **Status**: Accepted
- **Context**: Control plane messages (device lists, selection, volume, delay, metrics) are low-frequency (< 10 Hz) while audio stays strictly inside native C++ memory.
- **Decision**: Use UTF-8 newline-delimited JSON requests/responses/events over `\\.\pipe\RFL.AudioLink.<UserSid>` with an explicit SDDL DACL allowing only the current user SID.
- **Consequences**: Easy to inspect, test, version, and integrate from C#, C++, or future tooling without IDL compilation overhead.
