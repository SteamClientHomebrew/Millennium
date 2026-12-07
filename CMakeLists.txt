cmake_minimum_required(VERSION 3.21)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "Static MSVC Runtime Library" FORCE)
set(MILLENNIUM_BASE            ${CMAKE_SOURCE_DIR})

project(MillenniumBuildSlave)
add_compile_definitions(MILLENNIUM_$<IF:$<CONFIG:Debug>,DEBUG,RELEASE> MILLENNIUM_64BIT)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_linux_x64_default ON)
else()
    set(_linux_x64_default OFF)
endif()
option(MILLENNIUM_NIX_64BIT           "Build only the 64-bit Nix targets (hhx64 + bootstrap64 + pvs64)" OFF)
option(MILLENNIUM_LINUX_X64           "Build the 64-bit Linux client tree (SteamRT3): main lib, lua host, x64 proxy" ${_linux_x64_default})

if(MILLENNIUM_NIX_64BIT)
    set(MILLENNIUM_LINUX_X64 OFF)
    message(STATUS "[MLNM] MILLENNIUM_NIX_64BIT=ON builds only the 64-bit helpers; MILLENNIUM_LINUX_X64 is disabled")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND MILLENNIUM_LINUX_X64 AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    message(FATAL_ERROR
        "MILLENNIUM_LINUX_X64 is enabled, but the compiler targets a 32-bit ABI (CMAKE_SIZEOF_VOID_P=4). "
        "This usually means an existing build directory was configured for the 32-bit client or a cached -m32 flag. "
        "Configure a fresh build directory, or build the 32-bit tree with -DMILLENNIUM_LINUX_X64=OFF.")
endif()

if(WIN32)
    # Windows build names
    set(MILLENNIUM_OUTPUT_NAME                     "millennium.dll"                )
    set(MILLENNIUM_HOOK_HELPER_OUTPUT_NAME         "millennium.hhx64.dll"          )
    set(MILLENNIUM_BOOTLOADER_OUTPUT_NAME          "millennium.bootstrap64.dll"    )
elseif(APPLE)
    # macOS build names
    set(MILLENNIUM_OUTPUT_NAME                     "libmillennium.dylib"           )
    set(MILLENNIUM_HOOK_HELPER_OUTPUT_NAME         "libmillennium_hhx64.dylib"     )
    set(MILLENNIUM_BOOTLOADER_OUTPUT_NAME          "libmillennium_bootstrap.dylib" )
    set(MILLENNIUM_CHILD_HOOK_OUTPUT_NAME          "libmillennium_child_hook.dylib")
else()
    # Linux build names
    if(MILLENNIUM_LINUX_X64)
        set(MILLENNIUM_OUTPUT_NAME                 "libmillennium_x64.so"          )
        set(MILLENNIUM_BOOTLOADER_OUTPUT_NAME      "libmillennium_bootstrap_x64.so")
    else()
        set(MILLENNIUM_OUTPUT_NAME                 "libmillennium_x86.so"          )
        set(MILLENNIUM_BOOTLOADER_OUTPUT_NAME      "libmillennium_bootstrap_x86.so")
    endif()
    set(MILLENNIUM_HOOK_HELPER_OUTPUT_NAME         "libmillennium_hhx64.so"        )
endif()

# Millennium lua host that runs the backend in a sandbox.
if(WIN32)
    set(MILLENNIUM_RTB_NAME "millennium.luavm64")
    set(MILLENNIUM_CRASH_HANDLER_NAME "millennium.crashhandler64")
elseif(MILLENNIUM_LINUX_X64)
    set(MILLENNIUM_RTB_NAME "libmillennium_luavm_x64")
else()
    set(MILLENNIUM_RTB_NAME "libmillennium_luavm_x86")
endif()

add_compile_definitions(__MILLENNIUM_RTB_NAME__="${MILLENNIUM_RTB_NAME}")

add_compile_definitions(__MILLENNIUM_OUTPUT_NAME__="${MILLENNIUM_OUTPUT_NAME}")
add_compile_definitions(__MILLENNIUM_HOOK_HELPER_OUTPUT_NAME__="${MILLENNIUM_HOOK_HELPER_OUTPUT_NAME}")
add_compile_definitions(__MILLENNIUM_BOOTLOADER_OUTPUT_NAME__="${MILLENNIUM_BOOTLOADER_OUTPUT_NAME}")
if(DEFINED MILLENNIUM_CHILD_HOOK_OUTPUT_NAME)
    add_compile_definitions(__MILLENNIUM_CHILD_HOOK_OUTPUT_NAME__="${MILLENNIUM_CHILD_HOOK_OUTPUT_NAME}")
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

include(FetchContent)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    include("${MILLENNIUM_BASE}/scripts/cmake/linux_runtime_paths.cmake")
endif()
set(snare_SOURCE_DIR "${CMAKE_SOURCE_DIR}/thirdparty")

option(MILLENNIUM_BUILD_MAIN          "Build main Millennium library and tools"            ON)
option(MILLENNIUM_BUILD_TESTS         "Build testing suite for Millennium"                 ON)
option(MILLENNIUM_RUN_TESTS_ON_BUILD  "Run native tests automatically after building them" ON)
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(_build_to_steam_default ON)
else()
    set(_build_to_steam_default OFF)
endif()
option(MILLENNIUM_BUILD_TO_STEAM_PATH "Build Millennium to Steam path" ${_build_to_steam_default})

if(MILLENNIUM_LINUX_X64)
    add_compile_definitions(MILLENNIUM_LINUX_X64)
endif()

if(MILLENNIUM_BUILD_MAIN)
    if(NOT MILLENNIUM_NIX_64BIT)
        add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src)
    endif()

    if(NOT DISTRO_NIX OR MILLENNIUM_NIX_64BIT OR MILLENNIUM_LINUX_X64)
        add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/instrumentation/loopback)
    endif()

    if(MILLENNIUM_NIX_64BIT)
        add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/src/bootstrap/linux)
    endif()

    if(APPLE)
        set(macos_runtime_targets Millennium hhx64 macos-child-hook macos-bootstrap millennium-cli ${MILLENNIUM_RTB_NAME})
        add_custom_target(macos_runtime DEPENDS ${macos_runtime_targets})
        install(TARGETS ${macos_runtime_targets} DESTINATION . COMPONENT macos-runtime)
    endif()
endif()

if(MILLENNIUM_BUILD_TESTS)
    enable_testing()
    add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/tests)
endif()
