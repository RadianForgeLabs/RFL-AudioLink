cmake_minimum_required(VERSION 3.24)

if(RFL_ENABLE_GTEST)
    find_package(GTest CONFIG QUIET)
endif()

add_executable(rfl_audio_core_tests
    test_core.cpp
)

target_include_directories(rfl_audio_core_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(rfl_audio_core_tests PRIVATE rfl_audio_core)
target_compile_features(rfl_audio_core_tests PRIVATE cxx_std_20)

add_test(NAME rfl_audio_core_tests COMMAND rfl_audio_core_tests)

add_executable(rfl_audio_engine_capi_tests
    test_c_api.cpp
)

target_include_directories(rfl_audio_engine_capi_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(rfl_audio_engine_capi_tests PRIVATE rfl_audio_engine)
target_compile_features(rfl_audio_engine_capi_tests PRIVATE cxx_std_20)

add_test(NAME rfl_audio_engine_capi_tests COMMAND rfl_audio_engine_capi_tests)

add_executable(rfl_calibrator_tests
    test_calibrator.cpp
)

target_include_directories(rfl_calibrator_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(rfl_calibrator_tests PRIVATE rfl_audio_win rfl_audio_core)
target_compile_features(rfl_calibrator_tests PRIVATE cxx_std_20)

add_test(NAME rfl_calibrator_tests COMMAND rfl_calibrator_tests)
