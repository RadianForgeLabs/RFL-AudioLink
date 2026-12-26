# RFL AudioLink

**RadianForgeLabs (RFL)** — Lightweight Windows 11 application for playing system audio simultaneously through multiple Bluetooth audio devices (2 required baseline, 3+ where hardware and Windows permit).

## Status

Active release **v1.0.0-beta.1** (Beta, MIT License) — RadianForgeLabs / RFL Studios.

- Target OS: Windows 11 x64 (Build 22000+, verified on Build 26300)
- Verified: **3 simultaneous Bluetooth devices** working via `Speakers (RFL AudioLink)` virtual endpoint mode (4th slot ready, architected up to 8 outputs).
- Features: **RFL → RFL Studios** animated splash screen (shown on desktop shortcut launch, skipped from tray/overlay), Dashboard / Settings / About sidebar shell, compact Overlay with custom global hotkey (default `Alt+A`), smart auto-prompt for 2+ / newly connected / reconnected Bluetooth devices, routing mode selector & per-device delay sliders in Overlay, `GSMTC` Now Playing media controls, bidirectional Windows OS volume & mute sync across modes, `Switch Output (Win+Ctrl+V)` button, Windows startup option, and explicit UAC in-app virtual driver installer (supports WHQL/Attestation-signed packages or dev Test Signing mode — never bypasses KMCS).
- Architecture: Modular C++20 WASAPI engine (`rfl_audio_core`, `rfl_audio_win`, `rfl_audio_engine.dll`, `rfl_audio_host.exe`, `rfl_audiolink_cli.exe`) + C# WinUI 3 Fluent desktop app (`RFL.AudioLink.App`) + SQLite settings & Named Pipe IPC (`RFL.AudioLink.Contracts`) + optional WaveRT virtual speaker driver (`RflAudioLinkVad.sys`).

## Repository Layout

```text
RFL-AudioLink/
├── CMakeLists.txt
├── CMakePresets.json
├── Directory.Build.props
├── Directory.Packages.props
├── RFL-AudioLink.sln
├── docs/                           # Shared engineering & multi-agent documentation
├── scripts/                        # build.ps1, test.ps1
├── src/
│   ├── native/
│   │   ├── rfl_audiolink_capi/     # Stable C ABI header
│   │   ├── rfl_audio_core/         # RT-safe DSP, ring buffer, resampler, delay, sync
│   │   ├── rfl_audio_win/          # WASAPI discovery, loopback, output pipelines, IPC server
│   │   ├── rfl_audio_engine/       # Shared engine DLL + standalone IPC host
│   │   └── rfl_audiolink_cli/      # Diagnostic & multi-output prototype CLI
│   └── managed/
│       ├── RFL.AudioLink.Contracts/# IPC client, DTOs, SQLite settings store
│       └── RFL.AudioLink.App/      # WinUI 3 Fluent desktop application + tray icon
└── tests/
    ├── native/                     # C++20 DSP & sync unit tests (CTest)
    └── managed/                    # xUnit tests for contracts, IPC, SQLite
```

## Quick Build

```powershell
# Build native engine + managed solution + run unit tests
.\scripts\build.ps1 -Configuration Release -RunTests

# Package portable ZIP and Inno Setup 7 installer (installs to Program Files\RadianForgeLabs\RFL Studios\RFL AudioLink)
.\scripts\package.ps1 -Configuration Release -Version 1.0.0-beta.1
```

## Diagnostic CLI Usage

```powershell
# List all active audio endpoints with transport, format, battery, and IDs
.\build\x64-release\bin\rfl_audiolink_cli.exe list

# Monitor hot-plug / connection / default-device events
.\build\x64-release\bin\rfl_audiolink_cli.exe monitor

# Probe IAudioClient3 / shared-mode capabilities for an endpoint (or all BT endpoints)
.\build\x64-release\bin\rfl_audiolink_cli.exe probe

# Test simultaneous playback of a gentle -24 dBFS chime/tone to 2 or 3 devices
.\build\x64-release\bin\rfl_audiolink_cli.exe play-tone --seconds 5 --db -24 --endpoints "<id1>" "<id2>"

# Mirror system audio from current default endpoint to secondary Bluetooth endpoints
.\build\x64-release\bin\rfl_audiolink_cli.exe mirror --seconds 15 --endpoints "<id2>" "<id3>"
```

## Documentation

- [ARCHITECTURE.md](docs/ARCHITECTURE.md)
- [TECHNICAL_DECISIONS.md](docs/TECHNICAL_DECISIONS.md)
- [DEVELOPMENT_ROADMAP.md](docs/DEVELOPMENT_ROADMAP.md)
- [TASKS.md](docs/TASKS.md)
- [TESTING_STRATEGY.md](docs/TESTING_STRATEGY.md)
- [COMPATIBILITY.md](docs/COMPATIBILITY.md)
- [CODING_STANDARDS.md](docs/CODING_STANDARDS.md)
