#include "rfl/win/com_scope.hpp"
#include "rfl/win/ipc_server.hpp"
#include "rfl/win/multi_output_engine.hpp"

#include <Windows.h>

#include <atomic>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {

std::atomic<bool> g_exit_requested{false};
HANDLE g_exit_event = nullptr;

BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_CLOSE_EVENT || ctrl_type == CTRL_BREAK_EVENT) {
        g_exit_requested.store(true, std::memory_order_release);
        if (g_exit_event != nullptr) {
            SetEvent(g_exit_event);
        }
        return TRUE;
    }
    return FALSE;
}

} // namespace

int wmain(int argc, wchar_t* argv[]) {
    rfl::win::ComInitScope com;
    if (!com.ok()) {
        std::cerr << "Failed to initialize COM: " << rfl::win::format_hresult(com.hr()) << "\n";
        return 1;
    }

    DWORD parent_pid = 0;
    std::wstring pipe_name = rfl::win::IpcServer::default_pipe_name();

    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--parent-pid" && i + 1 < argc) {
            parent_pid = static_cast<DWORD>(_wtoi(argv[++i]));
        } else if (arg == L"--pipe" && i + 1 < argc) {
            pipe_name = argv[++i];
        }
    }

    g_exit_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);

    rfl::win::MultiOutputEngine engine;
    rfl::win::IpcServer server(engine);
    if (!server.start(pipe_name)) {
        std::cerr << "Failed to start IPC server.\n";
        return 1;
    }

    std::cout << "RFL AudioLink Host listening on " << rfl::win::wide_to_utf8(server.pipe_name()) << "\n";
    std::cout.flush();

    HANDLE parent_handle = nullptr;
    if (parent_pid != 0) {
        parent_handle = OpenProcess(SYNCHRONIZE, FALSE, parent_pid);
    }

    if (parent_handle != nullptr) {
        HANDLE wait_handles[2] = {g_exit_event, parent_handle};
        WaitForMultipleObjects(2, wait_handles, FALSE, INFINITE);
        CloseHandle(parent_handle);
    } else {
        WaitForSingleObject(g_exit_event, INFINITE);
    }

    server.stop();
    engine.stop();
    if (g_exit_event != nullptr) {
        CloseHandle(g_exit_event);
    }
    return 0;
}
