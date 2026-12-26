#include "rfl/win/wasapi_capture.hpp"
#include "rfl/audio/format_converter.hpp"
#include "rfl/win/com_scope.hpp"

#include <Windows.h>
#include <audioclient.h>
#include <audioclientactivationparams.h>
#include <mmdeviceapi.h>
#include <wrl/implements.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace rfl::win {

namespace {

class ProcessLoopbackCompletionHandler final
    : public Microsoft::WRL::RuntimeClass<
          Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>,
          IActivateAudioInterfaceCompletionHandler,
          Microsoft::WRL::FtmBase> {
public:
    explicit ProcessLoopbackCompletionHandler(HANDLE done_event) : done_event_(done_event) {}

    HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation* operation) override {
        if (operation == nullptr) {
            activate_hr_ = E_POINTER;
            SetEvent(done_event_);
            return E_POINTER;
        }
        HRESULT hr_result = E_FAIL;
        ComPtr<IUnknown> unk;
        const HRESULT hr = operation->GetActivateResult(&hr_result, &unk);
        if (SUCCEEDED(hr) && SUCCEEDED(hr_result) && unk) {
            activate_hr_ = unk.As(&audio_client_);
        } else {
            activate_hr_ = FAILED(hr) ? hr : hr_result;
        }
        SetEvent(done_event_);
        return S_OK;
    }

    [[nodiscard]] HRESULT activate_hr() const noexcept { return activate_hr_; }
    [[nodiscard]] ComPtr<IAudioClient> audio_client() const noexcept { return audio_client_; }

private:
    HANDLE done_event_ = nullptr;
    HRESULT activate_hr_ = E_FAIL;
    ComPtr<IAudioClient> audio_client_;
};

void build_float_format(uint32_t sample_rate, uint16_t channels, WAVEFORMATEXTENSIBLE& wfx) noexcept {
    std::memset(&wfx, 0, sizeof(wfx));
    wfx.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wfx.Format.nChannels = channels;
    wfx.Format.nSamplesPerSec = sample_rate;
    wfx.Format.wBitsPerSample = 32;
    wfx.Format.nBlockAlign = static_cast<WORD>(channels * 4);
    wfx.Format.nAvgBytesPerSec = sample_rate * wfx.Format.nBlockAlign;
    wfx.Format.cbSize = sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX);
    wfx.Samples.wValidBitsPerSample = 32;
    wfx.dwChannelMask = (channels == 1) ? SPEAKER_FRONT_CENTER : (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT);
    wfx.SubFormat = KSDATAFORMAT_SUBTYPE_IEEE_FLOAT;
}

void build_pcm16_format(uint32_t sample_rate, uint16_t channels, WAVEFORMATEX& wfx) noexcept {
    std::memset(&wfx, 0, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = channels;
    wfx.nSamplesPerSec = sample_rate;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = static_cast<WORD>(channels * 2);
    wfx.nAvgBytesPerSec = sample_rate * wfx.nBlockAlign;
    wfx.cbSize = 0;
}

bool capture_loop_common(
    IAudioClient* client,
    const rfl::audio::AudioFormat& fmt,
    bool event_driven,
    HANDLE audio_event,
    HANDLE stop_event,
    const std::atomic<bool>& stop_requested,
    std::atomic<uint64_t>& frames_captured,
    const CaptureAudioCallback& on_audio,
    uint32_t& out_hr,
    std::string& out_error) {
    ComPtr<IAudioCaptureClient> capture_client;
    HRESULT hr = client->GetService(IID_PPV_ARGS(&capture_client));
    if (FAILED(hr) || !capture_client) {
        out_hr = static_cast<uint32_t>(hr);
        out_error = "GetService(IAudioCaptureClient) failed: " + format_hresult(hr);
        return false;
    }

    UINT32 buffer_frames = 0;
    client->GetBufferSize(&buffer_frames);
    const size_t scratch_frames = std::max<size_t>(buffer_frames, fmt.sample_rate / 10);
    std::vector<float> float_scratch(scratch_frames * fmt.channels, 0.0f);

    hr = client->Start();
    if (FAILED(hr)) {
        out_hr = static_cast<uint32_t>(hr);
        out_error = "IAudioClient::Start (capture) failed: " + format_hresult(hr);
        return false;
    }

    MmcssScope mmcss(L"Pro Audio");

    while (!stop_requested.load(std::memory_order_acquire)) {
        if (event_driven && audio_event != nullptr) {
            HANDLE handles[2] = {stop_event, audio_event};
            const DWORD wait_res = WaitForMultipleObjects(2, handles, FALSE, 250);
            if (wait_res == WAIT_OBJECT_0) {
                break;
            }
        } else {
            const DWORD wait_res = WaitForSingleObject(stop_event, 10);
            if (wait_res == WAIT_OBJECT_0) {
                break;
            }
        }

        UINT32 packet_frames = 0;
        hr = capture_client->GetNextPacketSize(&packet_frames);
        if (FAILED(hr)) {
            out_hr = static_cast<uint32_t>(hr);
            out_error = "GetNextPacketSize failed: " + format_hresult(hr);
            client->Stop();
            return false;
        }

        while (packet_frames > 0 && !stop_requested.load(std::memory_order_acquire)) {
            BYTE* data = nullptr;
            UINT32 num_frames = 0;
            DWORD flags = 0;
            hr = capture_client->GetBuffer(&data, &num_frames, &flags, nullptr, nullptr);
            if (FAILED(hr)) {
                out_hr = static_cast<uint32_t>(hr);
                out_error = "IAudioCaptureClient::GetBuffer failed: " + format_hresult(hr);
                client->Stop();
                return false;
            }

            if (num_frames > 0) {
                if (num_frames > float_scratch.size() / std::max<uint16_t>(1, fmt.channels)) {
                    float_scratch.resize(static_cast<size_t>(num_frames) * fmt.channels, 0.0f);
                }

                if ((flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || data == nullptr) {
                    std::fill_n(float_scratch.data(), static_cast<size_t>(num_frames) * fmt.channels, 0.0f);
                } else {
                    rfl::audio::FormatConverter::convert_to_float32(
                        data, fmt, float_scratch.data(), fmt.channels, num_frames);
                }

                if (on_audio) {
                    on_audio(float_scratch.data(), num_frames, fmt);
                }
                frames_captured.fetch_add(num_frames, std::memory_order_relaxed);
            }

            capture_client->ReleaseBuffer(num_frames);
            hr = capture_client->GetNextPacketSize(&packet_frames);
            if (FAILED(hr)) {
                out_hr = static_cast<uint32_t>(hr);
                out_error = "GetNextPacketSize failed: " + format_hresult(hr);
                client->Stop();
                return false;
            }
        }
    }

    client->Stop();
    return true;
}

} // namespace

WasapiCapture::~WasapiCapture() {
    stop();
}

bool WasapiCapture::start(
    CaptureSourceKind preferred_kind,
    const std::wstring& endpoint_id,
    uint32_t preferred_sample_rate,
    uint16_t preferred_channels,
    CaptureAudioCallback on_audio,
    CaptureErrorCallback on_error) {
    stop();

    HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (ev == nullptr) {
        if (on_error) {
            on_error(static_cast<uint32_t>(HRESULT_FROM_WIN32(GetLastError())), "Failed to create capture stop event");
        }
        return false;
    }

    stop_event_ = ev;
    stop_requested_.store(false, std::memory_order_release);
    frames_captured_.store(0, std::memory_order_relaxed);
    running_.store(true, std::memory_order_release);

    worker_ = std::thread(
        &WasapiCapture::run_thread,
        this,
        preferred_kind,
        endpoint_id,
        preferred_sample_rate > 0 ? preferred_sample_rate : static_cast<uint32_t>(48000),
        preferred_channels > 0 ? preferred_channels : static_cast<uint16_t>(2),
        std::move(on_audio),
        std::move(on_error));
    return true;
}

void WasapiCapture::stop() {
    stop_requested_.store(true, std::memory_order_release);
    if (stop_event_ != nullptr) {
        SetEvent(static_cast<HANDLE>(stop_event_));
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    if (stop_event_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(stop_event_));
        stop_event_ = nullptr;
    }
    running_.store(false, std::memory_order_release);
}

void WasapiCapture::run_thread(
    CaptureSourceKind preferred_kind,
    std::wstring endpoint_id,
    uint32_t preferred_sample_rate,
    uint16_t preferred_channels,
    CaptureAudioCallback on_audio,
    CaptureErrorCallback on_error) {
    ComInitScope com;
    if (!com.ok()) {
        if (on_error) {
            on_error(static_cast<uint32_t>(com.hr()), "CoInitializeEx failed on capture thread");
        }
        running_.store(false, std::memory_order_release);
        return;
    }

    uint32_t hr = 0;
    std::string err;

    if (preferred_kind == CaptureSourceKind::ProcessExcludeLoopback) {
        active_kind_.store(CaptureSourceKind::ProcessExcludeLoopback, std::memory_order_release);
        const bool ok = run_process_loopback(preferred_sample_rate, preferred_channels, on_audio, on_error, hr, err);
        if (ok || stop_requested_.load(std::memory_order_acquire)) {
            running_.store(false, std::memory_order_release);
            return;
        }
        // Fallback transparently to endpoint loopback if process loopback is unavailable.
    }

    active_kind_.store(CaptureSourceKind::EndpointLoopback, std::memory_order_release);
    if (!run_endpoint_loopback(endpoint_id, on_audio, on_error, hr, err) &&
        !stop_requested_.load(std::memory_order_acquire)) {
        if (on_error) {
            on_error(hr, err);
        }
    }

    running_.store(false, std::memory_order_release);
}

bool WasapiCapture::run_process_loopback(
    uint32_t sample_rate,
    uint16_t channels,
    const CaptureAudioCallback& on_audio,
    const CaptureErrorCallback& /*on_error*/,
    uint32_t& out_hr,
    std::string& out_error) {
    UniqueHandle activated_event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!activated_event) {
        out_hr = static_cast<uint32_t>(HRESULT_FROM_WIN32(GetLastError()));
        out_error = "Failed to create activation event for process loopback";
        return false;
    }

    AUDIOCLIENT_ACTIVATION_PARAMS params{};
    params.ActivationType = AUDIOCLIENT_ACTIVATION_TYPE_PROCESS_LOOPBACK;
    params.ProcessLoopbackParams.ProcessLoopbackMode = PROCESS_LOOPBACK_MODE_EXCLUDE_TARGET_PROCESS_TREE;
    params.ProcessLoopbackParams.TargetProcessId = GetCurrentProcessId();

    PROPVARIANT propvar{};
    PropVariantInit(&propvar);
    propvar.vt = VT_BLOB;
    propvar.blob.cbSize = sizeof(params);
    propvar.blob.pBlobData = reinterpret_cast<BYTE*>(&params);

    auto handler = Microsoft::WRL::Make<ProcessLoopbackCompletionHandler>(activated_event.get());
    ComPtr<IActivateAudioInterfaceAsyncOperation> async_op;
    HRESULT hr = ActivateAudioInterfaceAsync(
        VIRTUAL_AUDIO_DEVICE_PROCESS_LOOPBACK,
        __uuidof(IAudioClient),
        &propvar,
        handler.Get(),
        &async_op);
    if (FAILED(hr)) {
        out_hr = static_cast<uint32_t>(hr);
        out_error = "ActivateAudioInterfaceAsync(PROCESS_LOOPBACK) failed: " + format_hresult(hr);
        return false;
    }

    HANDLE wait_handles[2] = {static_cast<HANDLE>(stop_event_), activated_event.get()};
    const DWORD wait_res = WaitForMultipleObjects(2, wait_handles, FALSE, 5000);
    if (wait_res == WAIT_OBJECT_0) {
        return true;
    }
    if (wait_res != WAIT_OBJECT_0 + 1) {
        out_hr = static_cast<uint32_t>(E_FAIL);
        out_error = "Timed out waiting for process loopback activation";
        return false;
    }

    if (FAILED(handler->activate_hr()) || !handler->audio_client()) {
        out_hr = static_cast<uint32_t>(handler->activate_hr());
        out_error = "Process loopback activation result failed: " + format_hresult(handler->activate_hr());
        return false;
    }

    ComPtr<IAudioClient> client = handler->audio_client();
    UniqueHandle audio_event(CreateEventW(nullptr, FALSE, FALSE, nullptr));

    WAVEFORMATEXTENSIBLE wfx_float{};
    build_float_format(sample_rate, channels, wfx_float);

    constexpr REFERENCE_TIME kBufferDuration = 200000; // 20 ms
    const DWORD base_flags = AUDCLNT_STREAMFLAGS_LOOPBACK | (audio_event ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0);

    bool using_pcm16 = false;
    hr = client->Initialize(
        AUDCLNT_SHAREMODE_SHARED,
        base_flags,
        kBufferDuration,
        0,
        &wfx_float.Format,
        nullptr);

    if (FAILED(hr)) {
        // Retry with PCM16 stereo (documented fallback for process loopback on some builds).
        WAVEFORMATEX wfx_pcm16{};
        build_pcm16_format(sample_rate, channels, wfx_pcm16);
        hr = client->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            base_flags,
            kBufferDuration,
            0,
            &wfx_pcm16,
            nullptr);
        using_pcm16 = SUCCEEDED(hr);
    }

    if (FAILED(hr)) {
        out_hr = static_cast<uint32_t>(hr);
        out_error = "Process loopback IAudioClient::Initialize failed: " + format_hresult(hr);
        return false;
    }

    bool event_driven = false;
    if (audio_event && SUCCEEDED(client->SetEventHandle(audio_event.get()))) {
        event_driven = true;
    }

    if (using_pcm16) {
        WAVEFORMATEX wfx_pcm16{};
        build_pcm16_format(sample_rate, channels, wfx_pcm16);
        active_format_ = parse_wave_format(&wfx_pcm16);
    } else {
        active_format_ = parse_wave_format(&wfx_float.Format);
    }

    return capture_loop_common(
        client.Get(),
        active_format_,
        event_driven,
        audio_event.get(),
        static_cast<HANDLE>(stop_event_),
        stop_requested_,
        frames_captured_,
        on_audio,
        out_hr,
        out_error);
}

bool WasapiCapture::run_endpoint_loopback(
    const std::wstring& endpoint_id,
    const CaptureAudioCallback& on_audio,
    const CaptureErrorCallback& /*on_error*/,
    uint32_t& out_hr,
    std::string& out_error) {
    ComPtr<IMMDeviceEnumerator> enumerator;
    HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator));
    if (FAILED(hr) || !enumerator) {
        out_hr = static_cast<uint32_t>(hr);
        out_error = "CoCreateInstance(MMDeviceEnumerator) failed: " + format_hresult(hr);
        return false;
    }

    ComPtr<IMMDevice> device;
    if (!endpoint_id.empty()) {
        hr = enumerator->GetDevice(endpoint_id.c_str(), &device);
    } else {
        hr = enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device);
        if (FAILED(hr)) {
            hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        }
    }
    if (FAILED(hr) || !device) {
        out_hr = static_cast<uint32_t>(hr);
        out_error = "Failed to acquire capture loopback device: " + format_hresult(hr);
        return false;
    }

    ComPtr<IAudioClient> client;
    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(client.GetAddressOf()));
    if (FAILED(hr) || !client) {
        out_hr = static_cast<uint32_t>(hr);
        out_error = "IMMDevice::Activate(IAudioClient) failed for loopback: " + format_hresult(hr);
        return false;
    }

    CoTaskMemScope<WAVEFORMATEX> mix_format;
    hr = client->GetMixFormat(mix_format.put());
    if (FAILED(hr) || !mix_format) {
        out_hr = static_cast<uint32_t>(hr);
        out_error = "GetMixFormat failed for loopback: " + format_hresult(hr);
        return false;
    }

    active_format_ = parse_wave_format(mix_format.get());
    if (!active_format_.is_valid()) {
        out_hr = static_cast<uint32_t>(AUDCLNT_E_UNSUPPORTED_FORMAT);
        out_error = "Unsupported loopback mix format";
        return false;
    }

    UniqueHandle audio_event(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    constexpr REFERENCE_TIME kBufferDuration = 500000; // 50 ms
    bool event_driven = false;

    // Standard IAudioClient::Initialize supports LOOPBACK | EVENTCALLBACK on Win10 1703+ / Win11.
    // (Note: IAudioClient3::InitializeSharedAudioStream does NOT support LOOPBACK.)
    hr = client->Initialize(
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_LOOPBACK | (audio_event ? AUDCLNT_STREAMFLAGS_EVENTCALLBACK : 0),
        kBufferDuration,
        0,
        mix_format.get(),
        nullptr);

    if (SUCCEEDED(hr) && audio_event && SUCCEEDED(client->SetEventHandle(audio_event.get()))) {
        event_driven = true;
    } else if (FAILED(hr)) {
        // Fallback: polling loopback without EVENTCALLBACK.
        hr = client->Initialize(
            AUDCLNT_SHAREMODE_SHARED,
            AUDCLNT_STREAMFLAGS_LOOPBACK,
            kBufferDuration,
            0,
            mix_format.get(),
            nullptr);
        if (FAILED(hr)) {
            out_hr = static_cast<uint32_t>(hr);
            out_error = "Loopback IAudioClient::Initialize failed: " + format_hresult(hr);
            return false;
        }
    }

    return capture_loop_common(
        client.Get(),
        active_format_,
        event_driven,
        audio_event.get(),
        static_cast<HANDLE>(stop_event_),
        stop_requested_,
        frames_captured_,
        on_audio,
        out_hr,
        out_error);
}

} // namespace rfl::win
