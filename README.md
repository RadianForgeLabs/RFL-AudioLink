# RFL AudioLink

**RadianForgeLabs (RFL)** — Lightweight Windows 11 application for playing system audio simultaneously through multiple Bluetooth audio devices (2 required baseline, 3+ where hardware and Windows permit).

## Status

Active development — Phase 1 through Phase 7 progressive delivery.

- Target OS: Windows 11 x64 (Build 22000+, verified on Build 26300)
- Architecture: Modular C++20 WASAPI engine (`rfl_audio_core`, `rfl_audio_win`, `rfl_audio_engine.dll`, `rfl_audio_host.exe`, `rfl_audiolink_cli.exe`) + C# WinUI 3 Fluent desktop app (`RFL.AudioLink.App`) + SQLite settings & Named Pipe IPC (`RFL.AudioLink.Contracts`).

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
