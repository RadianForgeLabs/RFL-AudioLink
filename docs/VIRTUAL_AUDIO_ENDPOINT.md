# Phase 6 — Virtual Audio Endpoint Design (WaveRT / SysVAD)

## 1. Current Status (Updated 2026-12-26)

- **WDK `10.0.26100.6584`**: Installed and verified (`km`, `wdf/kmdf/1.15`, `stampinf.exe`, `infverif.exe`, `Inf2Cat.exe`, `signtool.exe`, `devcon.exe`).
- **Driver Build**: `src/driver/RflAudioLinkVad/` (customized speaker-only WaveRT driver derived from Microsoft's `SimpleAudioSample`, hardware ID `ROOT\RFLAudioLinkVirtualAudio`, friendly name **`RFL AudioLink`**, `g_DoNotCreateDataFiles = 1`, `g_DisableToneGenerator = 1`, DCH DriverStore `DIRID 13`, `PnpLockDown = 1`).
- **Verification**:
  - `RflAudioLinkVad.sys`: **73,216 bytes**, compiled & linked with KMDF 1.15 (0 errors).
  - `RflAudioLinkVad.inf`: Passed `infverif /v /u` (**INF is VALID** — Universal DCH compliant).
  - `rflaudiolinkvad.cat`: Passed `Inf2Cat /os:10_GE_X64` (**Errors: None, Warnings: None**).
  - Test-signed (SHA-256) with local dev certificate `CN=RadianForgeLabs Test Signing (RFL AudioLink)` (`RflAudioLinkTest.cer`).
- **App Integration**: **Virtual Endpoint (Full Sync)** mode is implemented and built in `RFL.AudioLink.App` (`IndependentSplit` + auto-detects `RFL AudioLink` / virtual endpoints, hides the capture sink from output checkboxes to prevent feedback).
- **Load Status on Dev Laptop (Verified 2026-12-26)**: Installed cleanly via `.\scripts\install-driver-dev.ps1` with Test Signing Mode ON!
  - PnP device: `ROOT\MEDIA\0000` (`Status: OK`, `FriendlyName: RFL AudioLink`).
  - Sound output endpoint: **`Speakers (RFL AudioLink)`** (`SWD\MMDEVAPI\{0.0.0.00000000}.{96970AB6-1BFD-43C4-8024-4C21FC8FC9B6}`, visible and selectable in Windows 11 `Win + Ctrl + V`).
  - Verified no fake microphone endpoint created and `C:\DriverData\Audio_Samples` does not exist.
  - Verified live end-to-end routing (`play-tone` → `Speakers (RFL AudioLink)` → `split` → `Airdopes 161` + `BUDS 2`): `peak=0.06` on both Bluetooth headsets, **0 underruns, 0 drops, 0.19% avg CPU, 13.67 MB RSS**, **0 default-mirror skipped** ([VIRTUAL_ENDPOINT_TEST_2026-12-26.md](VIRTUAL_ENDPOINT_TEST_2026-12-26.md)).
  - To revert anytime: `.\scripts\uninstall-driver-dev.ps1` and `bcdedit /set testsigning off` (then reboot).
- **Production Note**: For public Windows 11 users (especially with Secure Boot ON), submit `RflAudioLinkVad.inf` + `.sys` + `.cat` to Microsoft Partner Center Hardware Dashboard with an EV code-signing certificate for Attestation Signing.

Note: Windows 11's built-in **Share audio >** row in Sound output is private to Microsoft LE Audio Quick Settings; third-party apps appear under **Output device** instead.

## 2. Why a Virtual Audio Endpoint Is Needed

In user-mode Mirror Mode:
- Windows routes system audio directly to the OS default playback endpoint (`e.g., BUDS 2`).
- RFL AudioLink skips duplicating that stream to avoid echo and mirrors audio to outputs 2, 3, and 4.
- **Limitation**: If the OS default headset has *lower* wireless latency than a secondary headset, Mirror Mode cannot delay the default headset—only secondary outputs can be delayed.

An **RFL AudioLink Virtual Speaker** render endpoint eliminates this limitation:
```text
Windows Applications
        │
        ▼
RFL AudioLink Virtual Speaker (WaveRT virtual render endpoint, silent to hardware)
        │  (kernel -> user shared ring / KS loopback capture)
        ▼
rfl_audio_host.exe (MultiOutputEngine)
        ├── Output 1 (BT Headset 1): independent Delay + Drift Resampler + Volume
        ├── Output 2 (BT Headset 2): independent Delay + Drift Resampler + Volume
        ├── Output 3 (BT Headset 3): independent Delay + Drift Resampler + Volume
        └── Output 4 (BT Headset 4): independent Delay + Drift Resampler + Volume
```
All 2–4 outputs become symmetric peers with independent positive delay compensation, mute, and volume.

## 3. Recommended Architecture

1. **Driver Model**: KMDF / WaveRT (or ACX Audio Class eXtension on Windows 11) modeled on Microsoft's official **SysVAD (`SimpleAudioSample` / `TabletAudioSample`)** sample.
2. **Data Path**:
   - Simplest & safest initial path: standard virtual **render endpoint + hidden loopback / paired virtual capture pin** consumed by `rfl_audio_host.exe` using existing `WasapiCapture` (`EndpointLoopback`)—reuses our tested user-mode pipeline and avoids custom IOCTL marshaling!
   - Optimized path (optional later): `METHOD_NEITHER` or MDL-mapped WaveRT cyclic buffer shared read-only with a single authorized host handle guarded by user-SID / admin DACL.
3. **Supported Formats**: Advertise 48 kHz / 2 ch / Float32 (and PCM16/PCM24 fallback) matching the `MultiOutputEngine` internal bus.
4. **Device Identity**: Distinct INF hardware ID (`ROOT\RFLAudioLinkVirtualAudio`), friendly name `RFL AudioLink Virtual Speaker`, excluded from `MultiOutputEngine` output selection list (preventing accidental routing loops).

## 4. Prerequisites Before Coding

1. Install **Windows Driver Kit (WDK)** matching Windows SDK `10.0.26100.0` (plus Visual Studio WDK extension).
2. Provision an isolated Windows 11 Hyper-V VM (with Test Signing enabled during dev only) — never test unsigned audio kernel drivers directly on the primary dev OS.
3. Acquire a **Microsoft Partner Center Hardware Dashboard** account and an **EV Code Signing Certificate** for Windows Hardware Compatibility / Attestation Signing (required for Secure Boot production Windows 11 machines).

## 5. Install, Upgrade, Recovery & Uninstall Strategy

- **Privilege boundary**: Normal app execution remains standard-user (`rfl_audio_host.exe` + `RFL.AudioLink.App.exe`). Elevate **only** during optional virtual driver install/uninstall via a dedicated signed helper executable.
- **Install**: `pnputil /add-driver RflAudioLinkVad.inf /install` (verify exit code and capture assigned `oemXX.inf`). Never silently switch the Windows default playback device—prompt the user explicitly.
- **Recovery**: If `rfl_audio_host.exe` exits or crashes, the virtual speaker simply acts as a silent sink; the user's real speakers/headphones remain untouched and selectable in Sound Settings.
- **Uninstall**: Restore default device guidance if selected, remove root-enumerated devnode, and run `pnputil /delete-driver oemXX.inf /uninstall /force`.
