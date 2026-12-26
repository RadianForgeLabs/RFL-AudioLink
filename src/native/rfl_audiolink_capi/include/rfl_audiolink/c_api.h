#pragma once

#include <stdint.h>

#if defined(_WIN32)
    #if defined(RFL_AUDIO_ENGINE_EXPORTS)
        #define RFL_API __declspec(dllexport)
    #else
        #define RFL_API __declspec(dllimport)
    #endif
#else
    #define RFL_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RflEngineHandle RflEngineHandle;

RFL_API RflEngineHandle* rfl_engine_create(void);
RFL_API void rfl_engine_destroy(RflEngineHandle* handle);

// Returns UTF-8 JSON listing active/all audio endpoints. Caller frees with rfl_free_string().
RFL_API char* rfl_engine_list_devices_json(RflEngineHandle* handle, int active_only, int probe_client3);

// Starts TestTone (0), MirrorLoopback (1), or IndependentSplit (2) with up to `count` UTF-8 endpoint IDs.
RFL_API int rfl_engine_start(
    RflEngineHandle* handle,
    int mode,
    const char** endpoint_ids_utf8,
    int endpoint_count,
    double target_buffer_ms,
    char* error_buf,
    int error_buf_size);

RFL_API void rfl_engine_stop(RflEngineHandle* handle);
RFL_API int rfl_engine_set_volume(RflEngineHandle* handle, const char* endpoint_id_utf8, float volume);
RFL_API int rfl_engine_set_muted(RflEngineHandle* handle, const char* endpoint_id_utf8, int muted);
RFL_API int rfl_engine_set_delay_ms(RflEngineHandle* handle, const char* endpoint_id_utf8, double delay_ms);
RFL_API void rfl_engine_set_master_mute(RflEngineHandle* handle, int muted);
RFL_API char* rfl_engine_get_status_json(RflEngineHandle* handle);
RFL_API void rfl_free_string(char* str);

#ifdef __cplusplus
}
#endif
