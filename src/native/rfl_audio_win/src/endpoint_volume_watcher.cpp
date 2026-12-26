#include "rfl/win/endpoint_volume_watcher.hpp"
#include "rfl/win/com_scope.hpp"

#include <Windows.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>

#include <algorithm>
#include <atomic>

namespace rfl::win {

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
        const float v = std::clamp(pNotify->fMasterVolume, 0.0f, 1.0f);
        const bool m = (pNotify->bMuted != FALSE);
        vol_.store(v, std::memory_order_relaxed);
        muted_.store(m, std::memory_order_relaxed);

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

    ComInitScope com;
    if (!com.ok()) {
        return false;
    }

    ComPtr<IMMDeviceEnumerator> enumerator;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&enumerator))) || !enumerator) {
        return false;
    }

    ComPtr<IMMDevice> device;
    if (FAILED(enumerator->GetDevice(endpoint_id.c_str(), &device)) || !device) {
        return false;
    }

    IAudioEndpointVolume* ep_vol = nullptr;
    if (FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr, reinterpret_cast<void**>(&ep_vol))) || ep_vol == nullptr) {
        return false;
    }

    float initial_vol = 1.0f;
    BOOL initial_mute = FALSE;
    ep_vol->GetMasterVolumeLevelScalar(&initial_vol);
    ep_vol->GetMute(&initial_mute);
    initial_vol = std::clamp(initial_vol, 0.0f, 1.0f);
    const bool muted = (initial_mute != FALSE);

    volume_.store(initial_vol, std::memory_order_relaxed);
    muted_.store(muted, std::memory_order_relaxed);

    auto* cb_impl = new CallbackImpl(volume_, muted_, on_change);
    if (FAILED(ep_vol->RegisterControlChangeNotify(cb_impl))) {
        cb_impl->Release();
        ep_vol->Release();
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        endpoint_vol_raw_ = ep_vol;
        callback_impl_ = cb_impl;
    }
    active_.store(true, std::memory_order_release);

    if (on_change) {
        on_change(initial_vol, muted);
    }
    return true;
}

void EndpointVolumeWatcher::stop() {
    IAudioEndpointVolume* ep_vol = nullptr;
    CallbackImpl* cb_impl = nullptr;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ep_vol = static_cast<IAudioEndpointVolume*>(endpoint_vol_raw_);
        cb_impl = callback_impl_;
        endpoint_vol_raw_ = nullptr;
        callback_impl_ = nullptr;
    }
    active_.store(false, std::memory_order_release);
    if (cb_impl != nullptr) {
        cb_impl->detach();
    }
    if (ep_vol != nullptr) {
        if (cb_impl != nullptr) {
            ep_vol->UnregisterControlChangeNotify(cb_impl);
            cb_impl->Release();
        }
        ep_vol->Release();
    }
}

bool EndpointVolumeWatcher::set_volume(float scalar_0_to_1) {
    const float v = std::clamp(scalar_0_to_1, 0.0f, 1.0f);
    std::lock_guard<std::mutex> lock(mutex_);
    auto* ep_vol = static_cast<IAudioEndpointVolume*>(endpoint_vol_raw_);
    if (ep_vol == nullptr) {
        return false;
    }
    ComInitScope com;
    if (SUCCEEDED(ep_vol->SetMasterVolumeLevelScalar(v, nullptr))) {
        volume_.store(v, std::memory_order_relaxed);
        return true;
    }
    return false;
}

bool EndpointVolumeWatcher::set_mute(bool muted) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto* ep_vol = static_cast<IAudioEndpointVolume*>(endpoint_vol_raw_);
    if (ep_vol == nullptr) {
        return false;
    }
    ComInitScope com;
    if (SUCCEEDED(ep_vol->SetMute(muted ? TRUE : FALSE, nullptr))) {
        muted_.store(muted, std::memory_order_relaxed);
        return true;
    }
    return false;
}

} // namespace rfl::win
