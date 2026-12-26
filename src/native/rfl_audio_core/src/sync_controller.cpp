#include "rfl/audio/sync_controller.hpp"

#include <algorithm>
#include <cmath>

namespace rfl::audio {

void SyncController::configure(const SyncConfig& config) noexcept {
    config_ = config;
    reset();
}

void SyncController::reset() noexcept {
    smoothed_fill_ms_ = config_.target_buffer_ms;
    integral_error_ = 0.0;
    initialized_ = false;
}

SyncUpdateResult SyncController::update(double current_fill_ms, double dt_seconds) noexcept {
    SyncUpdateResult result{};
    if (!std::isfinite(current_fill_ms) || !std::isfinite(dt_seconds) || dt_seconds <= 0.0) {
        return result;
    }

    if (current_fill_ms < config_.min_buffer_ms) {
        result.action = SyncAction::ReprimeLow;
        integral_error_ = 0.0;
        initialized_ = false;
        return result;
    }

    if (current_fill_ms > config_.max_buffer_ms) {
        result.action = SyncAction::ReprimeHigh;
        integral_error_ = 0.0;
        initialized_ = false;
        return result;
    }

    if (!initialized_) {
        smoothed_fill_ms_ = current_fill_ms;
        initialized_ = true;
    } else {
        // Low-pass smooth buffer occupancy (~150 ms time constant) to ignore jitter.
        const double alpha = std::clamp(dt_seconds / 0.150, 0.01, 0.5);
        smoothed_fill_ms_ += alpha * (current_fill_ms - smoothed_fill_ms_);
    }

    if (!config_.enable_drift_compensation) {
        return result;
    }

    // Positive error => buffer fuller than target => consume slightly faster (ratio > 1.0).
    const double error_ms = smoothed_fill_ms_ - config_.target_buffer_ms;
    const double max_corr = config_.max_drift_ppm * 1e-6;

    integral_error_ += error_ms * dt_seconds;
    if (config_.ki > 0.0) {
        const double max_integral = max_corr / config_.ki;
        integral_error_ = std::clamp(integral_error_, -max_integral, max_integral);
    }

    const double raw_corr = config_.kp * error_ms + config_.ki * integral_error_;
    const double clamped_corr = std::clamp(raw_corr, -max_corr, max_corr);

    result.action = SyncAction::Normal;
    result.drift_ppm = clamped_corr * 1e6;
    result.ratio_multiplier = 1.0 + clamped_corr;
    return result;
}

} // namespace rfl::audio
