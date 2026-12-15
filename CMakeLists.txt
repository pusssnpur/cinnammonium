cmake_minimum_required(VERSION 3.20)
project(cinnammonium VERSION 0.1.0 LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

option(CINNAMONIUM_BUILD_TESTS "Build Cinnammonium unit and integration tests" ON)
option(CINNAMONIUM_ENABLE_DYNARMIC "Link external Dynarmic JIT when available" OFF)
option(CINNAMONIUM_IOS_TARGET "Build static library for iOS host app" OFF)

set(CORE_SOURCES
    src/common/log.cpp
    src/profile/profile.cpp
    src/mem/soft_mmu.cpp
    src/jit/jit_wx.cpp
    src/jit/arm64_jit.cpp
    src/jit/arm32_jit.cpp
    src/loader/macho.cpp
    src/loader/watchos_patcher.cpp
    src/loader/shared_cache.cpp
    src/ipsw/ipsw_extractor.cpp
    src/ipsw/launchd_prune.cpp
    src/kern/ipc.cpp
    src/kern/iokit.cpp
    src/kern/vfs.cpp
    src/kern/syscalls.cpp
    src/kern/kernel.cpp
    src/kern/mig_server.cpp
    src/watch/nano_registry.cpp
    src/watch/watch_hid.cpp
    src/watch/watch_session.cpp
    src/gfx/surface.cpp
    src/gfx/gpu_accelerator.cpp
    src/vm/macos_vm.cpp
)

set(DMG_SOURCES)
set(TL_SOURCES)
if(APPLE)
    set(DMG_SOURCES
        src/dmg/udif.c
        src/dmg/volume.c
        src/dmg/apfs.c
        src/dmg/hfsplus.c
    )
    set(TL_SOURCES
        src/tl/loader/tl_loader.c
        src/tl/loader/tl_bundle.m
        src/tl/loader/tl_stubs.m
        src/tl/loader/tl_tlv.S
    )
    set_source_files_properties(src/tl/loader/tl_bundle.m src/tl/loader/tl_stubs.m PROPERTIES
        COMPILE_FLAGS "-fobjc-arc"
    )
endif()

add_library(cinnammonium_core STATIC ${CORE_SOURCES} ${DMG_SOURCES} ${TL_SOURCES})
target_include_directories(cinnammonium_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_options(cinnammonium_core PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wno-unused-parameter>
)

if(APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(cinnammonium_core PUBLIC
        Threads::Threads
        z bz2 compression
        "-framework Foundation"
        "-framework CoreFoundation"
    )
else()
    find_package(Threads REQUIRED)
    target_link_libraries(cinnammonium_core PUBLIC Threads::Threads dl)
endif()

if(NOT CINNAMONIUM_IOS_TARGET)
    add_executable(cinnammonium src/main.cpp)
    target_link_libraries(cinnammonium PRIVATE cinnammonium_core)
endif()

if(CINNAMONIUM_BUILD_TESTS AND NOT CINNAMONIUM_IOS_TARGET)
    enable_testing()
    add_executable(cinnammonium_tests tests/test_emulator.cpp)
    target_link_libraries(cinnammonium_tests PRIVATE cinnammonium_core)
    add_test(NAME cinnammonium_unit_tests COMMAND cinnammonium_tests)
endif()
