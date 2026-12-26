#pragma once

#include "rfl/audio/types.hpp"

namespace rfl::audio {

enum class SyncAction : uint8_t {
    Normal = 0,
    ReprimeLow,
    ReprimeHigh
};

struct SyncUpdateResult {
    SyncAction action = SyncAction::Normal;
    double drift_ppm = 0.0;
    double ratio_multiplier = 1.0;
};

// PI clock-drift controller that gently adjusts resample ratio to maintain a
// target ring-buffer fill level across independent Bluetooth clock domains.
class SyncController {
public:
    SyncController() = default;

    void configure(const SyncConfig& config) noexcept;
    void reset() noexcept;

    [[nodiscard]] const SyncConfig& config() const noexcept { return config_; }

    // Updates controller with current observed ring-buffer fill in milliseconds
    // and elapsed interval `dt_seconds`.
    SyncUpdateResult update(double current_fill_ms, double dt_seconds) noexcept;

private:
    SyncConfig config_{};
    double smoothed_fill_ms_ = 0.0;
    double integral_error_ = 0.0;
    bool initialized_ = false;
};

} // namespace rfl::audio
