# Coding Standards & Multi-Agent Rules

## 1. General Principles
- Production-quality, modular code with clear ownership boundaries.
- No fabricated metrics, battery levels, or stub implementations presented as complete.
- Never assume a Windows API behavior without verifying headers/docs and testing on real hardware.
- Update `docs/COMPATIBILITY.md` and `docs/TASKS.md` whenever behavior or status changes.

## 2. C++20 Standards (`src/native/**`)
- Standard: C++20 (`/std:c++20`, `/W4`, `/permissive-`, `/utf-8`, `/EHsc`).
- Warnings should be kept at zero on our own source files.
- Use RAII wrappers (`ComPtr`, `UniqueHandle`, `PropVariantScope`, `MmcssScope`) for all COM/Win32 resources.
- Real-time audio threads:
  - **No** heap allocations (`new`, `std::vector::push_back`, `std::string`).
  - **No** blocking mutex locks (`std::mutex`) across capture/render callbacks where lock-free atomics or SPSC ring buffers suffice.
  - **No** console/file I/O or IPC calls on the audio thread.
- Identify devices strictly by immutable endpoint ID (`std::wstring`), never friendly display name.
- Check every `HRESULT` explicitly; log structured error details including hex `HRESULT`.

## 3. C# / WinUI 3 Standards (`src/managed/**`)
- Nullable reference types enabled (`<Nullable>enable</Nullable>`).
- MVVM via `CommunityToolkit.Mvvm` (`ObservableObject`, `[ObservableProperty]`, `[RelayCommand]`).
- No Win32/audio thread work on the UI dispatcher thread; marshal updates via `DispatcherQueue`.
- Respect Fluent light/dark system themes and avoid hardcoded contrast-breaking colors.
- Persist user preferences in SQLite under `%LocalAppData%\RadianForgeLabs\RFLAudioLink\`.

## 4. Multi-Agent Coordination
- **Antigravity**: Primary architect, core integration owner, build/verification gatekeeper.
- **Devin**: Independent feature branches & hardware/integration testing tasks.
- **VS Code Copilot**: Local refactoring, review, and additional test generation.
- Never edit the same core file across multiple agents concurrently; use task-scoped Git branches (`feat/...`, `fix/...`, `test/...`).
- Every change merged to `main` must pass `.\scripts\build.ps1 -Configuration Release -RunTests`.
