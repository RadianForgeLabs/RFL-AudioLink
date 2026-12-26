#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>

namespace rfl::win {

using VolumeChangedCallback = std::function<void(float scalar_volume, bool muted)>;

// Watches and optionally writes the Windows IAudioEndpointVolume master level & mute
// for a given render endpoint (e.g., Speakers (RFL AudioLink)).
// Ensures Windows volume slider, taskbar mute, and keyboard volume keys control all
// routed Bluetooth outputs in real time.
class EndpointVolumeWatcher {
public:
    EndpointVolumeWatcher() = default;
    ~EndpointVolumeWatcher();

    EndpointVolumeWatcher(const EndpointVolumeWatcher&) = delete;
    EndpointVolumeWatcher& operator=(const EndpointVolumeWatcher&) = delete;

    bool start(const std::wstring& endpoint_id, VolumeChangedCallback on_change);
    void stop();

    bool set_volume(float scalar_0_to_1);
    bool set_mute(bool muted);

    [[nodiscard]] bool is_active() const noexcept { return active_.load(std::memory_order_acquire); }
    [[nodiscard]] float volume() const noexcept { return volume_.load(std::memory_order_relaxed); }
    [[nodiscard]] bool muted() const noexcept { return muted_.load(std::memory_order_relaxed); }

private:
    class CallbackImpl;

    mutable std::mutex mutex_;
    void* endpoint_vol_raw_ = nullptr; // IAudioEndpointVolume*
    CallbackImpl* callback_impl_ = nullptr;
    std::atomic<bool> active_{false};
    std::atomic<float> volume_{1.0f};
    std::atomic<bool> muted_{false};
};

} // namespace rfl::win
