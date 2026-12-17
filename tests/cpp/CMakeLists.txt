set(TEST_SOURCES
  ffi_recorder_test.cc
  test_encoding.cc
  test_target_url.cc
  plugin_deps_test.cc
  test_theme_class_remapper.cc
  ${CMAKE_SOURCE_DIR}/src/mep/ffi_recorder.cc
  ${CMAKE_SOURCE_DIR}/src/engine/target_url.cc
  ${CMAKE_SOURCE_DIR}/src/engine/plugin_deps.cc
  ${CMAKE_SOURCE_DIR}/src/engine/theme_class_remapper.cc
  ${CMAKE_SOURCE_DIR}/src/util/semver.cc
)

add_executable(millennium_cpp_tests ${TEST_SOURCES})
target_compile_features(millennium_cpp_tests PRIVATE cxx_std_23)

target_include_directories(millennium_cpp_tests PRIVATE
  ${CMAKE_SOURCE_DIR}/src
  ${CMAKE_SOURCE_DIR}/src/include
)

target_link_libraries(millennium_cpp_tests PRIVATE Catch2::Catch2WithMain libcurl nlohmann_json::nlohmann_json)

include(Catch)
catch_discover_tests(millennium_cpp_tests)

add_subdirectory(cdp_shutdown)

if(UNIX)
  add_subdirectory(posix_lifecycle)
  add_subdirectory(logger_concurrency)
  add_subdirectory(child_shutdown)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND (MILLENNIUM_LINUX_X64 OR MILLENNIUM_NIX_64BIT))
  add_subdirectory(linux_rt3)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_subdirectory(linux_x86)
endif()

add_executable(sdk_health sdk_health.cc)
target_compile_features(sdk_health PRIVATE cxx_std_17)
target_link_libraries(sdk_health PRIVATE nlohmann_json::nlohmann_json)
