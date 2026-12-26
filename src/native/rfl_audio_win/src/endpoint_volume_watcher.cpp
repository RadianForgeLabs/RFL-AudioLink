#include "rfl/win/endpoint_volume_watcher.hpp"
#include "rfl/win/com_scope.hpp"

#include <Windows.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace rfl::win {

namespace {

// Private GUID tagging writes initiated by RFL AudioLink itself to avoid echoing back.
constexpr GUID kRflVolumeContext = {
    0x7c8f92e1, 0x3b4d, 0x4f91, {0xa6, 0x2e, 0x51, 0x8a, 0x42, 0x9c, 0x10, 0x01}
};

} // namespace

class EndpointVolumeWatcher::CallbackImpl final : public IAudioEndpointVolumeCallback {
public:
    CallbackImpl(std::atomic<float>& vol, std::atomic<bool>& muted, VolumeChangedCallback cb)
        : vol_(vol), muted_(muted), cb_(std::move(cb)) {}

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(ref_count_.fetch_add(1, std::memory_order_relaxed) + 1);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const LONG c = ref_count_.fetch_sub(1, std::memory_order_acq_rel) - 1;
        if (c == 0) {
            delete this;
            return 0;
        }
        return static_cast<ULONG>(c);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (ppv == nullptr) return E_POINTER;
        if (IsEqualIID(riid, __uuidof(IUnknown)) || IsEqualIID(riid, __uuidof(IAudioEndpointVolumeCallback))) {
            *ppv = static_cast<IAudioEndpointVolumeCallback*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA pNotify) override {
        if (pNotify == nullptr) {
            return E_POINTER;
        }
        // Always update cached values even for our own writes; ignore echo callback.
        const float v = std::clamp(pNotify->fMasterVolume, 0.0f, 1.0f);
        const bool m = (pNotify->bMuted != FALSE);
        vol_.store(v, std::memory_order_relaxed);
        muted_.store(m, std::memory_order_relaxed);

        if (IsEqualGUID(pNotify->guidEventContext, kRflVolumeContext)) {
            return S_OK;
        }

        VolumeChangedCallback copy;
        {
            std::lock_guard<std::mutex> lock(cb_mutex_);
            copy = cb_;
        }
        if (copy) {
            copy(v, m);
        }
        return S_OK;
    }

    void detach() {
        std::lock_guard<std::mutex> lock(cb_mutex_);
        cb_ = nullptr;
    }

private:
    std::atomic<LONG> ref_count_{1};
    std::atomic<float>& vol_;
    std::atomic<bool>& muted_;
    std::mutex cb_mutex_;
    VolumeChangedCallback cb_;
};

EndpointVolumeWatcher::~EndpointVolumeWatcher() {
    stop();
}

bool EndpointVolumeWatcher::start(const std::wstring& endpoint_id, VolumeChangedCallback on_change) {
    stop();
    if (endpoint_id.empty()) {
        return false;
    }

    stop_requested_.store(false, std::memory_order_release);
    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    wake_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (stop_event_ == nullptr || wake_event_ == nullptr) {
        stop();
        return false;
    }

    // Do a quick synchronous read so callers immediately see the true initial OS volume & mute.
    {
        ComInitScope com;
        ComPtr<IMMDeviceEnumerator> enumerator;
        if (com.ok() &&
            SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator))) &&
            enumerator) {
            ComPtr<IMMDevice> device;
            if (SUCCEEDED(enumerator->GetDevice(endpoint_id.c_str(), &device)) && device) {
                ComPtr<IAudioEndpointVolume> ep_vol;
                if (SUCCEEDED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(ep_vol.GetAddressOf()))) &&
                    ep_vol) {
                    float init_vol = 1.0f;
                    BOOL init_mute = FALSE;
                    if (SUCCEEDED(ep_vol->GetMasterVolumeLevelScalar(&init_vol))) {
                        init_vol = std::clamp(init_vol, 0.0f, 1.0f);
                        volume_.store(init_vol, std::memory_order_relaxed);
                    }
                    if (SUCCEEDED(ep_vol->GetMute(&init_mute))) {
                        muted_.store(init_mute != FALSE, std::memory_order_relaxed);
                    }
                    if (on_change) {
                        on_change(volume_.load(std::memory_order_relaxed), muted_.load(std::memory_order_relaxed));
                    }
                }
            }
        }
    }

    worker_ = std::thread(&EndpointVolumeWatcher::worker_loop, this, endpoint_id, std::move(on_change));
    active_.store(true, std::memory_order_release);
    return true;
}

void EndpointVolumeWatcher::stop() {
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
    if (wake_event_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(wake_event_));
        wake_event_ = nullptr;
    }
    active_.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> lock(cmd_mutex_);
    pending_set_vol_ = false;
    pending_set_mute_ = false;
}

bool EndpointVolumeWatcher::set_volume(float scalar_0_to_1) {
    if (!active_.load(std::memory_order_acquire)) {
        return false;
    }
    const float v = std::clamp(scalar_0_to_1, 0.0f, 1.0f);
    volume_.store(v, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(cmd_mutex_);
        pending_set_vol_ = true;
        pending_vol_value_ = v;
    }
    if (wake_event_ != nullptr) {
        SetEvent(static_cast<HANDLE>(wake_event_));
    }
    return true;
}

bool EndpointVolumeWatcher::set_mute(bool muted) {
    if (!active_.load(std::memory_order_acquire)) {
        return false;
    }
    muted_.store(muted, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(cmd_mutex_);
        pending_set_mute_ = true;
        pending_mute_value_ = muted;
    }
    if (wake_event_ != nullptr) {
        SetEvent(static_cast<HANDLE>(wake_event_));
    }
    return true;
}

void EndpointVolumeWatcher::worker_loop(std::wstring endpoint_id, VolumeChangedCallback on_change) {
    ComInitScope com;
    if (!com.ok()) {
        active_.store(false, std::memory_order_release);
        return;
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        active_.store(false, std::memory_order_release);
        return;
    }

    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDevice(endpoint_id.c_str(), &device)) || !device) {
        active_.store(false, std::memory_order_release);
        return;
    }

    ComPtr<IAudioEndpointVolume> ep_vol;
    if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(ep_vol.GetAddressOf()))) || !ep_vol) {
        active_.store(false, std::memory_order_release);
        return;
    }

    float last_vol = volume_.load(std::memory_order_relaxed);
    bool last_mute = muted_.load(std::memory_order_relaxed);
    ep_vol->GetMasterVolumeLevelScalar(&last_vol);
    BOOL m = FALSE;
    if (SUCCEEDED(ep_vol->GetMute(&m))) {
        last_mute = (m != FALSE);
    }
    last_vol = std::clamp(last_vol, 0.0f, 1.0f);
    volume_.store(last_vol, std::memory_order_relaxed);
    muted_.store(last_mute, std::memory_order_relaxed);

    auto* cb_impl = new CallbackImpl(volume_, muted_, on_change);
    const bool registered = SUCCEEDED(ep_vol->RegisterControlChangeNotify(cb_impl));

    HANDLE handles[2] = {static_cast<HANDLE>(stop_event_), static_cast<HANDLE>(wake_event_)};

    // Wait on stop/wake with 40 ms timeout so we ALSO poll OS volume & mute directly as a rock-solid fallback.
    while (!stop_requested_.load(std::memory_order_acquire)) {
        const DWORD wait_res = WaitForMultipleObjects(2, handles, FALSE, 40);
        if (stop_requested_.load(std::memory_order_acquire) || wait_res == WAIT_OBJECT_0) {
            break;
        }

        // Apply any queued writes initiated from the app's UI slider on this COM thread.
        bool do_vol = false;
        float write_vol = 1.0f;
        bool do_mute = false;
        bool write_mute = false;
        {
            std::lock_guard<std::mutex> lock(cmd_mutex_);
            if (pending_set_vol_) {
                do_vol = true;
                write_vol = pending_vol_value_;
                pending_set_vol_ = false;
            }
            if (pending_set_mute_) {
                do_mute = true;
                write_mute = pending_mute_value_;
                pending_set_mute_ = false;
            }
        }
        if (do_vol) {
            if (SUCCEEDED(ep_vol->SetMasterVolumeLevelScalar(write_vol, &kRflVolumeContext))) {
                last_vol = write_vol;
            }
        }
        if (do_mute) {
            if (SUCCEEDED(ep_vol->SetMute(write_mute ? TRUE : FALSE, &kRflVolumeContext))) {
                last_mute = write_mute;
            }
        }

        // Safety-net direct read from Windows Core Audio in case any callback was skipped.
        float cur_vol = last_vol;
        BOOL cur_mute_b = last_mute ? TRUE : FALSE;
        const HRESULT hv = ep_vol->GetMasterVolumeLevelScalar(&cur_vol);
        const HRESULT hm = ep_vol->GetMute(&cur_mute_b);
        if (SUCCEEDED(hv) && SUCCEEDED(hm)) {
            cur_vol = std::clamp(cur_vol, 0.0f, 1.0f);
            const bool cur_mute = (cur_mute_b != FALSE);
            if (std::fabs(cur_vol - last_vol) > 0.002f || cur_mute != last_mute) {
                last_vol = cur_vol;
                last_mute = cur_mute;
                volume_.store(cur_vol, std::memory_order_relaxed);
                muted_.store(cur_mute, std::memory_order_relaxed);
                if (on_change) {
                    on_change(cur_vol, cur_mute);
                }
            }
        }
    }

    cb_impl->detach();
    if (registered) {
        ep_vol->UnregisterControlChangeNotify(cb_impl);
    }
    cb_impl->Release();
}

} // namespace rfl::win
