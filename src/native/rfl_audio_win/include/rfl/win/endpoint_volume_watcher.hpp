#pragma once

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace rfl::win {

using VolumeChangedCallback = std::function<void(float scalar_volume, bool muted)>;

// Watches and writes the Windows IAudioEndpointVolume master level & mute
// for a render endpoint (e.g., Speakers (RFL AudioLink) or active default output).
// Uses a dedicated COM-initialized (MTA) thread with BOTH IAudioEndpointVolumeCallback
// for instant updates AND a lightweight 40 ms safety poll so Windows Quick Settings,
// taskbar slider, and keyboard media keys never drop volume or mute changes.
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

    void worker_loop(std::wstring endpoint_id, VolumeChangedCallback on_change);

    mutable std::mutex cmd_mutex_;
    void* stop_event_ = nullptr; // HANDLE
    void* wake_event_ = nullptr; // HANDLE
    std::thread worker_;

    bool pending_set_vol_ = false;
    float pending_vol_value_ = 1.0f;
    bool pending_set_mute_ = false;
    bool pending_mute_value_ = false;

    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> active_{false};
    std::atomic<float> volume_{1.0f};
    std::atomic<bool> muted_{false};
};

} // namespace rfl::win
