find_package(Threads REQUIRED)
add_executable(millennium_remove_directory_test
  remove_directory_test.cc
  "${CMAKE_SOURCE_DIR}/src/system/filesystem.cc"
  "${CMAKE_SOURCE_DIR}/src/system/logger.cc"
  "${CMAKE_SOURCE_DIR}/src/engine/cmdline_api.cc"
)
target_compile_features(millennium_remove_directory_test PRIVATE cxx_std_23)
target_compile_definitions(millennium_remove_directory_test PRIVATE GIT_COMMIT_HASH="test" MILLENNIUM_VERSION="test")
target_include_directories(millennium_remove_directory_test PRIVATE "${CMAKE_SOURCE_DIR}/src/include")
target_link_libraries(millennium_remove_directory_test PRIVATE Threads::Threads nlohmann_json::nlohmann_json ${CMAKE_DL_LIBS})

add_test(NAME remove_directory COMMAND millennium_remove_directory_test)
set_tests_properties(remove_directory PROPERTIES TIMEOUT 15)
