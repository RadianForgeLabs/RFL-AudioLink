#pragma once

#include "rfl/win/multi_output_engine.hpp"

#include <atomic>
#include <string>
#include <thread>

namespace rfl::win {

// Lightweight user-scoped Named Pipe JSON-Lines IPC server.
// Pipe name: \\.\pipe\RFL.AudioLink.<UserSid>
// DACL grants access strictly to the current user SID (least privilege).
class IpcServer {
public:
    explicit IpcServer(MultiOutputEngine& engine);
    ~IpcServer();

    IpcServer(const IpcServer&) = delete;
    IpcServer& operator=(const IpcServer&) = delete;

    // Returns the full pipe path created for the current user session.
    static std::wstring default_pipe_name();

    bool start(std::wstring pipe_name = default_pipe_name());
    void stop();
    [[nodiscard]] bool is_running() const noexcept { return running_.load(std::memory_order_acquire); }
    [[nodiscard]] const std::wstring& pipe_name() const noexcept { return pipe_name_; }

private:
    void accept_loop();
    void handle_client(void* pipe_handle);
    std::string process_command(const std::string& json_line);

    MultiOutputEngine& engine_;
    std::wstring pipe_name_;
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> running_{false};
    std::thread accept_thread_;
};

} // namespace rfl::win
