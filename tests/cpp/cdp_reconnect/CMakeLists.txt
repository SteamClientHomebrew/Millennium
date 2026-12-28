cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(MillenniumCdpReconnectTest LANGUAGES CXX)
  enable_testing()
  find_package(nlohmann_json CONFIG REQUIRED)
endif()

get_filename_component(_millennium_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
find_package(Threads REQUIRED)

add_executable(millennium_cdp_reconnect_test
  cdp_reconnect_test.cc
  "${_millennium_root}/src/engine/plugin_loader.cc"
  "${_millennium_root}/src/engine/cdp_api.cc"
  "${_millennium_root}/src/engine/thread_pool.cc"
  "${_millennium_root}/src/engine/plugin_webkit_store.cc"
  "${_millennium_root}/src/mep/console_capture.cc"
  "${_millennium_root}/src/mep/exception_capture.cc"
  "${_millennium_root}/src/mep/crash_event_bus.cc"
)
target_compile_features(millennium_cdp_reconnect_test PRIVATE cxx_std_23)
target_compile_definitions(millennium_cdp_reconnect_test PRIVATE MILLENNIUM_VERSION="test")
# Stub logger and curl only; exercise real plugin_loader, cdp_client, thread_pool, and capture services.
target_include_directories(millennium_cdp_reconnect_test BEFORE PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/stubs"
  "${_millennium_root}/src/include"
)
target_link_libraries(millennium_cdp_reconnect_test PRIVATE Threads::Threads nlohmann_json::nlohmann_json)

foreach(_mode reload stale-script lifecycle exception-capture new-pipe)
  add_test(NAME cdp_reconnect_${_mode} COMMAND millennium_cdp_reconnect_test ${_mode})
  set_tests_properties(cdp_reconnect_${_mode} PROPERTIES TIMEOUT 15)
endforeach()
