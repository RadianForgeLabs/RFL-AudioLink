#include "rfl_test.hpp"
#include "rfl_audiolink/c_api.h"

#include <cstring>
#include <string>

RFL_TEST(CApi_CreateListStatusDestroy) {
    RflEngineHandle* handle = rfl_engine_create();
    RFL_EXPECT_TRUE(handle != nullptr);

    char* devices_json = rfl_engine_list_devices_json(handle, 1, 1);
    RFL_EXPECT_TRUE(devices_json != nullptr);
    const std::string devices(devices_json);
    rfl_free_string(devices_json);
    RFL_EXPECT_TRUE(!devices.empty() && devices.front() == '[' && devices.back() == ']');

    char* status_json = rfl_engine_get_status_json(handle);
    RFL_EXPECT_TRUE(status_json != nullptr);
    const std::string status(status_json);
    rfl_free_string(status_json);
    RFL_EXPECT_TRUE(status.find("\"isRunning\":false") != std::string::npos);

    rfl_engine_set_master_mute(handle, 1);
    rfl_engine_set_master_mute(handle, 0);

    // Invalid start arguments must return 0 cleanly with an error string.
    char err[128]{};
    const int started = rfl_engine_start(handle, 0, nullptr, 0, 60.0, err, static_cast<int>(sizeof(err)));
    RFL_EXPECT_EQ(started, 0);
    RFL_EXPECT_TRUE(std::strlen(err) > 0);

    rfl_engine_stop(handle);
    rfl_engine_destroy(handle);
}

int main() {
    return rfl::test::run_all();
}
