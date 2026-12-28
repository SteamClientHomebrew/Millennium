cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(MillenniumCdpConnectorTest LANGUAGES CXX)
  enable_testing()
  find_package(nlohmann_json CONFIG REQUIRED)
endif()

get_filename_component(_millennium_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
find_package(Threads REQUIRED)

add_executable(millennium_cdp_connector_test
  cdp_connector_test.cc
  "${_millennium_root}/src/engine/cdp_connector.cc"
  "${_millennium_root}/src/engine/cdp_api.cc"
  "${_millennium_root}/src/engine/thread_pool.cc"
)
target_compile_features(millennium_cdp_connector_test PRIVATE cxx_std_23)
# Run the real connector over real pipes without starting Steam.
target_include_directories(millennium_cdp_connector_test BEFORE PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/stubs"
  "${_millennium_root}/src/include"
)
target_link_libraries(millennium_cdp_connector_test PRIVATE Threads::Threads nlohmann_json::nlohmann_json)

foreach(_mode disconnect terminate)
  add_test(NAME cdp_connector_${_mode} COMMAND millennium_cdp_connector_test ${_mode})
  set_tests_properties(cdp_connector_${_mode} PROPERTIES TIMEOUT 15)
endforeach()
