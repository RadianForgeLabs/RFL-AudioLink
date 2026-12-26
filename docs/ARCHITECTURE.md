# RFL AudioLink — System Architecture

## 1. High-Level Overview

RFL AudioLink separates real-time native audio processing from the desktop presentation layer. All real-time buffers, format conversion, resampling, delay compensation, synchronization, and WASAPI interactions live in C++20 libraries with zero managed garbage collection pauses on audio threads.

```text
+-----------------------------------------------------------------------+
|  RFL.AudioLink.App (C# / WinUI 3 / Fluent / System Tray)              |
|  - Device list, status, battery (when exposed), volume, sync controls |
|  - Settings persistence via SQLite (RFL.AudioLink.Contracts)          |
+----------------------------------+------------------------------------+
                                   |
                         Named Pipe JSON IPC
                 (\\.\pipe\RFL.AudioLink.<UserSid>)
                  (same-user SID DACL, least privilege)
                                   |
+----------------------------------v------------------------------------+
|  rfl_audio_host.exe (optional headless host) / rfl_audio_engine.dll   |
|  +----------------------------------------------------------------+   |
|  |  MultiOutputEngine (rfl_audio_win)                             |   |
|  |  - DeviceEnumerator (IMMDeviceEnumerator + PnP + BT metadata)  |   |
|  |  - Capture Source:                                             |   |
|  |      (a) Process-exclude loopback (VIRTUAL_AUDIO_DEVICE_...)   |   |
|  |      (b) Endpoint loopback (IAudioClient + LOOPBACK)           |   |
|  |      (c) Built-in low-level test signal generator              |   |
|  |      (d) Future: Virtual Audio Endpoint (WaveRT / SysVAD)      |   |
|  +------------------------------+---------------------------------+   |
|                                 | normalized interleaved float32      |
|             +-------------------+-------------------+                 |
|             v                   v                   v                 |
|     +---------------+   +---------------+   +---------------+         |
|     | Output 1      |   | Output 2      |   | Output 3      |         |
|     | SPSC RingBuf  |   | SPSC RingBuf  |   | SPSC RingBuf  |         |
|     | DelayLine     |   | DelayLine     |   | DelayLine     |         |
|     | DriftResampler|   | DriftResampler|   | DriftResampler|         |
|     | FormatConvert |   | FormatConvert |   | FormatConvert |         |
|     | Gain / Mute   |   | Gain / Mute   |   | Gain / Mute   |         |
|     | IAudioClient  |   | IAudioClient  |   | IAudioClient  |         |
|     | (or Client3)  |   | (or Client3)  |   | (or Client3)  |         |
|     +-------+-------+   +-------+-------+   +-------+-------+         |
+-------------|-------------------|-------------------|-----------------+
              v                   v                   v
        BT Classic /        BT Classic /        BT Classic /
        LE Audio / Wired    LE Audio / Wired    LE Audio / Wired
```

## 2. Capture & Routing Modes

It is critical to distinguish **user-mode loopback capture** from a **virtual audio endpoint**:

1. **Loopback Mirror Mode (Phase 3–5, user-mode, no driver required)**
   - Uses Windows 10 2004+ / Windows 11 Process Loopback (`VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK` with `PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE`) when available, so RFL AudioLink never captures its own rendered audio (preventing feedback loops).
   - Falls back to standard endpoint loopback (`IAudioClient::Initialize` with `AUDCLNT_SHAREMODE_SHARED | AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK`).
   - **Important limitation**: When the user's existing Windows default playback endpoint is included in the selected outputs, Windows already sends system audio directly to that endpoint. To prevent double-play echo, Mirror Mode detects the default endpoint by stable endpoint ID and skips writing a duplicate render stream to it while continuing to stream to all other selected Bluetooth outputs. Because the default endpoint plays directly through Windows, Mirror Mode cannot add positive delay to that default device—only secondary outputs can be delayed/adjusted.
2. **Independent Split Mode (Test / Separate Capture Endpoint)**
   - When the capture source is NOT one of the selected output endpoints (or when running the built-in test signal generator), every selected output receives an independent WASAPI render client with full per-device delay compensation (0–1000 ms), gain, mute, and drift control.
3. **Virtual Audio Endpoint Mode (Phase 6, future WaveRT / SysVAD driver)**
   - For true system-wide routing with symmetric delay compensation across *all* outputs (including delaying faster headphones to match slower Bluetooth Classic headsets), a kernel-mode WaveRT virtual render endpoint (based on Microsoft SysVAD) is required.
   - Kernel driver work is intentionally deferred until the user-mode engine is validated across real hardware and signing/installation/uninstall workflows are planned.

## 3. Bluetooth Compatibility Strategy

Microsoft does **not** expose a public third-party API to programmatically enable or control Windows 11 "Shared Audio" (LE Audio broadcast/multistream in Quick Settings). RFL AudioLink therefore uses a capability-based architecture on documented APIs:

- **Endpoint Discovery**: `IMMDeviceEnumerator` enumerates all `eRender` endpoints keyed strictly by stable endpoint ID (`SWD\MMDEVAPI\...`), never by friendly name alone.
- **Transport Classification**: Queries `DEVPKEY_Device_EnumeratorName`, `DEVPKEY_Device_InstanceId`, `DEVPKEY_DeviceContainer_Category`, and related parent PnP device properties via `CfgMgr32` (`CM_Locate_DevNodeW`, `CM_Get_Parent`, `CM_Get_DevNode_PropertyW`) to classify:
  - `BluetoothClassicA2dp` (`BTHENUM\{0000110B-...}` / `BTHENUM`)
  - `BluetoothHandsFree` (`BTHHFENUM` / `Hands-Free`)
  - `BluetoothLeAudio` (`BTHLE` / `BTHLEDEVICE` / LE Audio service GUIDs)
  - `WiredOrIntegrated`, `UsbAudio`, `Virtual`, `Unknown`
- **Battery Reporting**: Queries `DEVPROPKEY` `{104EA319-6EE2-4701-BD47-8DDBF425BBE5} 2` across the PnP device node and its Bluetooth parent/container siblings when exposed by the driver. If unavailable, reports "Not reported" (never fabricated).
- **Audio Client Negotiation**: Probes `IAudioClient3::GetSharedModeEnginePeriod` for low-latency wired/supporting render endpoints when requested, falling back cleanly to `IAudioClient::Initialize` with `AUDCLNT_SHAREMODE_SHARED | AUDCLNT_STREAMFLAGS_EVENTCALLBACK` and `AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY` only if native conversion is needed.

## 4. Independent Output Pipelines & Fault Isolation

Each output runs on its own dedicated thread boosted via MMCSS (`AvSetMmThreadCharacteristicsW(L"Pro Audio", ...)`).

- Preallocated lock-free Single-Producer Single-Consumer (`SpscRingBuffer`) decouples the capture/producer thread from each output thread.
- Zero heap allocations occur inside the steady-state audio render or capture callbacks.
- Each pipeline owns its own:
  - `IMMDevice`, `IAudioClient` (or `IAudioClient3`), `IAudioRenderClient`, `IAudioClock`, `IAudioEndpointVolume`
  - `DelayLine` (preallocated for up to 1000 ms)
  - `StreamingResampler` (cubic Hermite interpolation with dynamic drift ratio)
  - `SyncController` (smoothed buffer fill PI controller, initial latency reporting, underrun/overrun counters)
  - Reconnect state machine (exponential backoff on `AUDCLNT_E_DEVICE_INVALIDATED`, `AUDCLNT_E_RESOURCES_INVALIDATED`, etc.)
- A disconnect or error on Device 2 or Device 3 transitions *only that pipeline* to `Reconnecting` / `Error`; all other active pipelines continue uninterrupted.

## 5. Synchronization Model

- **Initial Latency Measurement**: Queries `IAudioClient::GetStreamLatency` and `GetDevicePeriod` plus `IAudioClock` position delta to estimate host-to-driver latency. Note: Bluetooth Classic A2DP codec/controller wireless delay beyond the Windows audio stack is not uniformly reported by all Bluetooth drivers, so manual per-device delay adjustment (`0–1000 ms`) is exposed alongside measured stack latency.
- **Clock Drift Compensation**: Each Bluetooth endpoint has an independent hardware clock domain. `SyncController` tracks smoothed ring-buffer fill error relative to the target buffer depth (plus configured delay) and applies micro-ratio adjustments (`±0.5%` clamped, e.g., `0.995` to `1.005`) to the streaming resampler—preventing audible periodic glitches from underruns/overruns.
- **Large Excursions**: On startup or severe overrun/underrun (> 2× target hysteresis), the pipeline performs a clean re-prime with a short fade-in/fade-out rather than stalling other streams.

## 6. Security & Privilege Model

- Runs entirely under the signed-in user account — **no administrator privileges** required for normal operation.
- Named Pipe IPC (`\\.\pipe\RFL.AudioLink.<UserSid>`) applies an explicit SDDL DACL restricting access to the current user SID (plus `SYSTEM` if elevated/service mode is ever added).
- Never modifies the Windows default playback device, system volume, or mute state without explicit user action.
- SQLite configuration lives in `%LocalAppData%\RadianForgeLabs\RFLAudioLink\settings.db`.
