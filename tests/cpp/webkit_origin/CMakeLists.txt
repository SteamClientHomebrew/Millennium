# Runs the real CDP client and FFI binder against a scripted browser. Only the plugin backend is stubbed.
add_executable(millennium_webkit_origin_tests
  test_webkit_origin.cc
  ${CMAKE_SOURCE_DIR}/src/engine/cdp_api.cc
  ${CMAKE_SOURCE_DIR}/src/engine/ffi_access.cc
  ${CMAKE_SOURCE_DIR}/src/engine/ffi_binder.cc
  ${CMAKE_SOURCE_DIR}/src/engine/plugin_webkit_store.cc
  ${CMAKE_SOURCE_DIR}/src/engine/target_url.cc
  ${CMAKE_SOURCE_DIR}/src/engine/thread_pool.cc
  ${CMAKE_SOURCE_DIR}/src/mep/ffi_recorder.cc
  ${CMAKE_SOURCE_DIR}/src/mep/sdk_ready_bus.cc
)
target_compile_features(millennium_webkit_origin_tests PRIVATE cxx_std_23)
target_include_directories(millennium_webkit_origin_tests BEFORE PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/stubs
  ${CMAKE_SOURCE_DIR}/src
  ${CMAKE_SOURCE_DIR}/src/include
)
find_package(Threads REQUIRED)
target_link_libraries(millennium_webkit_origin_tests PRIVATE Catch2::Catch2WithMain Threads::Threads libcurl nlohmann_json::nlohmann_json)
catch_discover_tests(millennium_webkit_origin_tests PROPERTIES TIMEOUT 30)
