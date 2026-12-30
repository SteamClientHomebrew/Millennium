cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(MillenniumLinuxX86Tests LANGUAGES C)
    enable_testing()
endif()

get_filename_component(_millennium_root "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
find_path(_x11_include_dir X11/extensions/XTest.h REQUIRED)

add_library(millennium_x86_test_payload SHARED "${_millennium_root}/tests/cpp/linux_rt3/payload.c")
add_executable(millennium_x86_test_client "${_millennium_root}/tests/cpp/linux_rt3/client.c")

add_library(millennium_x86_test_proxy SHARED "${_millennium_root}/src/bootstrap/linux/libmillennium_bootstrap.c")
target_include_directories(millennium_x86_test_proxy PRIVATE "${_x11_include_dir}")
target_link_libraries(millennium_x86_test_proxy PRIVATE ${CMAKE_DL_LIBS})
add_dependencies(millennium_x86_test_proxy millennium_x86_test_payload)
target_compile_definitions(millennium_x86_test_proxy PRIVATE MILLENNIUM_RUNTIME_PATH="$<TARGET_FILE:millennium_x86_test_payload>")

set(_x86_fixtures "${CMAKE_CURRENT_BINARY_DIR}/fixtures")
set(_x86_steam "${_x86_fixtures}/home/.steam/steam/ubuntu12_32/steam")
add_custom_command(TARGET millennium_x86_test_client POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${_x86_fixtures}/home/.steam/steam/ubuntu12_32"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:millennium_x86_test_client>" "${_x86_steam}"
    COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:millennium_x86_test_client>" "${_x86_fixtures}/other")

function(millennium_add_x86_bootstrap_test _name _executable _pass_regex)
    add_test(NAME ${_name}
        COMMAND ${CMAKE_COMMAND} -E env "HOME=${_x86_fixtures}/home" "LD_PRELOAD=$<TARGET_FILE:millennium_x86_test_proxy>" "${_executable}" ${ARGN})
    set_tests_properties(${_name} PROPERTIES TIMEOUT 15 PASS_REGULAR_EXPRESSION "${_pass_regex}")
endfunction()

millennium_add_x86_bootstrap_test(x86_bootstrap_client "${_x86_steam}" "MILLENNIUM_TEST_SUMMARY starts=1 stops=1")
millennium_add_x86_bootstrap_test(x86_bootstrap_updater-ui "${_x86_steam}" "Skipping Millennium setup for Steam update UI child process" -child-update-ui)
millennium_add_x86_bootstrap_test(x86_bootstrap_updater-socket "${_x86_steam}" "Skipping Millennium setup for Steam update UI child process" -child-update-ui-socket)
millennium_add_x86_bootstrap_test(x86_bootstrap_non-steam "${_x86_fixtures}/other" "Skipping Millennium setup for non-Steam process")
set_tests_properties(x86_bootstrap_updater-ui x86_bootstrap_updater-socket x86_bootstrap_non-steam
    PROPERTIES FAIL_REGULAR_EXPRESSION "MILLENNIUM_TEST_STARTED;MILLENNIUM_TEST_STOPPED")
