# Hardware & API Compatibility Matrix

Status legend:
- **Tested & Working**: Verified directly on real hardware during this development cycle.
- **Documented API (Untested)**: Implemented using documented Windows APIs; awaiting hardware to test.
- **Partially Supported**: Works with documented limitations.
- **Unsupported**: Not exposed by Windows public APIs or hardware.

## Platform & API Capabilities

| Capability / API | Status | Measured / Verified Notes |
|---|---|---|
| Windows 11 x64 Core Audio (`IMMDeviceEnumerator`, `IAudioClient`) | Tested & Working | Verified on Windows 11 Pro Build 26300; enumerates active & inactive endpoints cleanly |
| `IAudioClient3::GetSharedModeEnginePeriod` (probe) | Tested & Working | Reports `yes` (10.00 ms period) on Airdopes 161, BUDS 2, and Realtek Speaker |
| `IAudioClient3::InitializeSharedAudioStream` (render) | Documented API (Untested) | Implemented with `--client3` opt-in; default uses `IAudioClient` for broadest BT compatibility |
| `IAudioClient3` + `AUDCLNT_STREAMFLAGS_LOOPBACK` | Unsupported | Returns `AUDCLNT_E_INVALID_STREAM_FLAG` per Microsoft docs; engine uses `IAudioClient::Initialize` |
| Process Loopback (`VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK`) | Tested & Working | Activated cleanly on Win11 Build 26300; captured 191,520 frames in 4 s at 0.0–0.2% CPU |
| Windows 11 "Shared Audio" programmatic control API | Unsupported | End-user Quick Settings feature only; no public third-party API |
| Bluetooth Classic A2DP simultaneous dual output | Tested & Working | `Airdopes 161` (44.1 kHz) + `BUDS 2` (48 kHz) streamed simultaneously: 0 underruns, 0 drops, 0.0–0.2% CPU, 13.9 MB RAM |
| 3-device simultaneous output (2 BT + 1 Integrated) | Tested & Working | `Airdopes 161` + `BUDS 2` + `Speaker (Realtek(R) Audio)` streamed simultaneously at 0.0–0.2% CPU, 15.0 MB RAM; Realtek speaker had 1.8 s wake-up delay (initial startup drops, then stable with 0 ongoing drops) |
| Bluetooth Classic A2DP 3-device simultaneous output | Tested & Working | User-verified 3 simultaneous devices working on Realtek RTL8852BE-VT via `Speakers (RFL AudioLink)` Virtual Endpoint mode (4th slot architected & ready, awaiting 4th paired headset) |
| Windows Master Volume & Mute Sync (`IAudioEndpointVolumeCallback` + 40 ms poll) | Tested & Working | Dedicated COM thread mirrors Quick Settings slider, taskbar mute, and laptop volume keys across both `Virtual Endpoint` and `Mirror System Audio` modes (follows `DefaultChanged`), using private event context GUID to prevent feedback loops |
| Acoustic Latency Auto-Sync (Chirp Cross-Correlation) | Removed in v1.0.0 | Removed per user feedback in favor of manual delay compensation sliders (0–500 ms + Reset) in both Dashboard and Overlay |
| Now Playing Media Controls (`GSMTC`) | Tested & Working | WinRT `GlobalSystemMediaTransportControlsSessionManager` in both Full App and compact Overlay (thumbnail, title, artist, Prev/Play-Pause/Next) |
| Custom Global Hotkey & Tray Menu Split | Tested & Working | Customizable modifier+key hotkey (default `Alt+A`, persisted in SQLite, live `RegisterHotKey`/`UnregisterHotKey`) opens only the compact Overlay; tray/overlay `Open Full App` restores instantly (no splash), while desktop shortcut always plays the RFL Studios splash |
| Smart Bluetooth Connect / Reconnect Prompt | Implemented (Verify Live) | Automatically prompts inside the compact Overlay with one-click `Connect & Play` / `Add & Play` when 2+ Bluetooth outputs are present, newly connected, or reconnected (toggleable in Settings) |
| In-App Virtual Driver Installer & Signing Inspection | Implemented (Verify Live) | Inspects Test Signing Mode via `NtQuerySystemInformation(SystemCodeIntegrityInformation)` (no admin required) and driver Authenticode signature; uses documented `SetupAPI` + `NewDev` (`UpdateDriverForPlugAndPlayDevicesW`) via explicit UAC helper (`scripts/driver-action.ps1`) so end-user PCs do not need WDK/devcon.exe. Never bypasses Windows Driver Signature Enforcement. |
| 4-pipeline scaling & hot add/remove (`1→2→3→4→2`) | Tested & Working | Hot-added `BUDS 2`, `Realtek Speaker`, and 4th slot while streaming; 0 underruns and 0 drops across all 4 pipelines at 0.0–0.4% CPU, 16.3 MB RAM |
| WinUI 3 Desktop App (`RFL.AudioLink.App.exe`) launch | Tested & Working | Launched cleanly on Win11 Build 26300; spawned `rfl_audio_host.exe`, created SQLite `settings.db`, 0 Application error events, 183.9 MB RSS |
| Fault isolation & reconnect backoff | Tested & Working | Missing endpoint (`0x80070490`) entered `Reconnecting` backoff while `BUDS 2` continued streaming with 0 underruns and 0 drops |
| Mirror mode default-endpoint echo guard | Tested & Working | Correctly flagged `BUDS 2` (`SkippedDefaultMirror`) while streaming `Airdopes 161` via Process Loopback |
| Bluetooth LE Audio (unicast / LC3) via Core Audio endpoint | Documented API (Untested) | Realtek BT LE Audio Driver `2.0.12.0` present on dev machine; no LE Audio headset paired yet |
| Bluetooth LE Audio Broadcast (Auracast) third-party control | Unsupported | No documented Win32/WinRT public API to manage broadcast streams |
| Bluetooth Battery Property (`{104EA319-6EE2-4701-BD47-8DDBF425BBE5} 2`) | Tested & Working | Read real levels via `CfgMgr32` container mapping: `Airdopes 161` = 50%, `BUDS 2` = 100%, `Realtek Speaker` = not reported |
| Virtual Audio Endpoint (`RflAudioLinkVad.sys`, WaveRT) | Tested & Working | Installed & verified live on Win11 Build 26300 (Test Signing mode): appears as **`Speakers (RFL AudioLink)`** in Sound output (`Win+Ctrl+V`), no fake mic, zero WAV disk writes; EV/Partner Center attestation signing required for Secure Boot production PCs |
| Virtual Endpoint Routing Mode (`IndependentSplit`) | Tested & Working | Verified end-to-end (`Speakers (RFL AudioLink)` → `Airdopes 161` + `BUDS 2`): exact `peak=0.06` signal passthrough on both headsets, 0 underruns, 0 drops, 0.19% avg CPU, 13.67 MB RSS, **0 skipped default devices** ([report](VIRTUAL_ENDPOINT_TEST_2026-12-26.md)) |
| Windows 10 x64 | Documented API (Untested) | `_WIN32_WINNT=0x0A00` targeted; endpoint loopback fallback implemented |
| Windows Default Output Switcher | Partially Supported | No public Win32 API exists to switch default audio endpoint (`IPolicyConfig` is undocumented); app provides a `Switch Output (Win+Ctrl+V)` button using `SendInput` + `Open Sound Settings` (`ms-settings:sound`) |

## Tested Development Environment

- **OS**: Microsoft Windows 11 Pro, Version 10.0.26300 (64-bit)
- **CPU**: 13th Gen Intel Core i3-1315U (6 cores / 8 logical processors)
- **RAM**: 8 GB (8,216,444,928 bytes)
- **Bluetooth Adapter**: Realtek Wireless Bluetooth Adapter (`USB\VID_0BDA&PID_B86A`, Driver `246.4047.2605.1803`, Realtek RTL8852BE-VT hardware)
- **LE Audio Driver Present**: Realtek Bluetooth LE Audio Driver `2.0.12.0`

## Measured Test Results (Release x64, 2026-12-26)

| Scenario | Endpoints | Duration | CPU | RSS | Underruns | Ongoing Drops | Result |
|---|---|---|---|---|---|---|---|
| Dual BT A2DP (`play-tone`) | Airdopes 161 (44.1 kHz) + BUDS 2 (48 kHz) | 15 s | 0.0–0.4% | 14.7 MB (flat) | 0 / 0 | 0 / 0 | Pass (`drift -13.2 / +5.6 ppm`) |
| 4-Pipeline Scaling (`play-tone`) | Airdopes 161 + BUDS 2 + Realtek Speaker + Slot 4 (`0x80070490`) | 5 s | 0.0–0.4% | 16.3 MB | 0 / 0 / 0 / 0 | 0 / 0 / 0 / 0 | Pass (zero stale drops after gate fix) |
| Dynamic Hot Add/Remove (`IPC`) | `1 → 2 → 3 → 4 → 2` live while streaming | ~5 s | — | — | 0 all | 0 all | Pass |
| 3-Device (`play-tone`, pre-gate baseline) | Airdopes 161 + BUDS 2 + Realtek Speaker | 5 s | 0.0–0.2% | 15.0 MB | 0 / 0 / 0 | 0 / 0 / 0 after wake-up | Pass |
| Mirror Loopback (`mirror`) | ProcessLoopback -> Airdopes 161 (BUDS 2 skipped default) | 4 s | 0.0–0.2% | 14.2 MB | 0 | 0 | Pass |
| Fault Isolation (`play-tone`) | BUDS 2 + invalid ID (`0x80070490`) | 4 s | 0.0–0.4% | 13.4 MB | 0 (BUDS 2) | 0 (BUDS 2) | Pass |
| WinUI 3 App Launch Smoke Test | `RFL.AudioLink.App.exe` + child `rfl_audio_host.exe` | 4 s | — | 183.9 MB (UI) | — | — | Pass (0 error events) |
| 60 s Dual BT Soak ([report](SOAK_REPORT_2026-12-26.md)) | Airdopes 161 (44.1 kHz) + BUDS 2 (48 kHz) | 60.5 s | avg 0.09%, max 0.98% | 14.66 MB peak (flat from t=2s) | 0 / 0 | 0 / 0 | Pass (`-100.6 / +144.4 ppm`, 0 reprimes/reconnects) |
| Virtual Speaker End-to-End ([report](VIRTUAL_ENDPOINT_TEST_2026-12-26.md)) | `Speakers (RFL AudioLink)` → Airdopes 161 + BUDS 2 | 7.1 s | avg 0.19%, max 0.58% | 13.67 MB peak | 0 / 0 | 0 / 0 | Pass (`peak=0.06` both headsets, 0 skipped) |
| Native C ABI Test (`rfl_audio_engine.dll`) | `rfl_audio_engine_capi_tests` via CTest | 0.26 s | — | — | — | — | Pass (create/list/status/mute/error/destroy) |
| Per-User Installer Lifecycle (Inno Setup 7) | Silent install → launch → silent uninstall | 13 s | — | — | — | — | Pass (exit 0/0, 0 error events, clean folder/shortcut removal) |

## Known Limitations

1. **Per-device wireless A2DP latency**: Windows `IAudioClient::GetStreamLatency` returned `0.00 ms` on these shared-mode Bluetooth endpoints, so true over-the-air codec latency must be tuned with the manual delay slider (0–500 ms in UI, 0–1000 ms in engine).
2. **Mirror mode symmetry**: Without a virtual audio endpoint (Phase 6 WaveRT/SysVAD driver), the existing Windows default device plays directly via the OS and cannot be delayed—only secondary outputs can be delayed/adjusted.
3. **Physical acoustic confirmation**: Automated tests verify frame flow, clocks, underruns, drops, drift correction, and error isolation. Physical listening checks for A/V sync, Bluetooth interference, and 3rd-headset coexistence remain manual QA items.
