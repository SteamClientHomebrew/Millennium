cmake_minimum_required(VERSION 3.16)
project(MacOSBootstrap LANGUAGES C CXX OBJC)

add_library(macos-bootstrap SHARED dylib_bootstrap.cc)
target_compile_definitions(macos-bootstrap PRIVATE
    __MILLENNIUM_OUTPUT_NAME__="${MILLENNIUM_OUTPUT_NAME}"
    __MILLENNIUM_HOOK_HELPER_OUTPUT_NAME__="${MILLENNIUM_HOOK_HELPER_OUTPUT_NAME}"
    __MILLENNIUM_CHILD_HOOK_OUTPUT_NAME__="${MILLENNIUM_CHILD_HOOK_OUTPUT_NAME}"
)
set_target_properties(macos-bootstrap PROPERTIES
    PREFIX ""
    OUTPUT_NAME "${MILLENNIUM_BOOTLOADER_OUTPUT_NAME}"
    SUFFIX ""
)

add_library(macos-child-hook SHARED child_hook.c)
set_target_properties(macos-child-hook PROPERTIES
    PREFIX ""
    OUTPUT_NAME "${MILLENNIUM_CHILD_HOOK_OUTPUT_NAME}"
    SUFFIX ""
)

# Inserted into every process steam_osx spawns, and dyld aborts a launch whose
# inserted library has no matching slice. On Apple silicon those processes can
# be arm64, arm64e (Apple system binaries) or x86_64 (under Rosetta).
if(CMAKE_OSX_ARCHITECTURES STREQUAL "arm64")
    set_target_properties(macos-child-hook PROPERTIES OSX_ARCHITECTURES "arm64;arm64e;x86_64")
endif()

add_executable(millennium-cli cli/millennium.c cli/native.m)
set_target_properties(millennium-cli PROPERTIES OUTPUT_NAME "millennium")
# The top-level project enables OBJCXX, which otherwise compiles .m files as Objective-C++.
set_source_files_properties(cli/native.m PROPERTIES LANGUAGE OBJC COMPILE_OPTIONS -fobjc-arc)
target_link_libraries(millennium-cli PRIVATE "-framework AppKit")
add_custom_command(TARGET millennium-cli POST_BUILD
    COMMAND codesign --force --entitlements "${CMAKE_CURRENT_SOURCE_DIR}/cli/millennium.entitlements" -s - "$<TARGET_FILE:millennium-cli>"
    COMMENT "Ad-hoc signing millennium with cs.debugger entitlement"
)
