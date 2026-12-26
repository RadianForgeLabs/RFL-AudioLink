#pragma once

#include "rfl/audio/types.hpp"

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace rfl::win {

enum class DeviceChangeKind : uint8_t {
    Added = 0,
    Removed,
    StateChanged,
    DefaultChanged,
    PropertyChanged
};

struct DeviceChangeEvent {
    DeviceChangeKind kind = DeviceChangeKind::StateChanged;
    std::wstring endpoint_id;
    uint32_t new_state = 0;
    int32_t default_role = -1;
};

using DeviceChangeCallback = std::function<void(const DeviceChangeEvent&)>;

class DeviceEnumerator {
public:
    DeviceEnumerator();
    ~DeviceEnumerator();

    DeviceEnumerator(const DeviceEnumerator&) = delete;
    DeviceEnumerator& operator=(const DeviceEnumerator&) = delete;

    // Enumerates render endpoints with Bluetooth transport, battery, and format metadata.
    // When active_only is true, only DEVICE_STATE_ACTIVE endpoints are returned.
    std::vector<rfl::audio::DeviceEndpointInfo> enumerate_render_endpoints(bool active_only = true, bool probe_client3 = true) const;

    // Returns current default render endpoint ID for eMultimedia (or eConsole fallback).
    std::wstring get_default_render_endpoint_id() const;

    // Queries full metadata for a single endpoint ID.
    bool get_endpoint_info(const std::wstring& endpoint_id, rfl::audio::DeviceEndpointInfo& out, bool probe_client3 = true) const;

    // Starts/stops live IMMNotificationClient monitoring.
    bool start_monitoring(DeviceChangeCallback callback);
    void stop_monitoring();

private:
    class NotificationClient;

    mutable std::mutex monitor_mutex_;
    NotificationClient* notification_client_ = nullptr;
    void* enumerator_raw_ = nullptr; // IMMDeviceEnumerator* stored opaquely to keep header lean
};

} // namespace rfl::win
