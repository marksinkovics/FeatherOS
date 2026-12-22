cmake_minimum_required(VERSION 3.20)

if (NOT DEFINED ARCH)
    set(ARCH "x86_64" CACHE STRING "Kernel target architecture")
endif()

set_property(CACHE ARCH PROPERTY STRINGS x86_64 aarch64)

if (ARCH STREQUAL "x86_64")
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_LIST_DIR}/toolchains/x86_64.cmake")
    project(FeatherOS LANGUAGES C CXX ASM_NASM)
    set(CMAKE_ASM_NASM_OBJECT_FORMAT elf64)
    add_compile_definitions(ARCH_x86_64)
elseif (ARCH STREQUAL "aarch64")
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_LIST_DIR}/toolchains/aarch64.cmake")
    project(FeatherOS LANGUAGES C CXX ASM)
    add_compile_definitions(ARCH_aarch64)
else ()
    message(FATAL_ERROR "Unsupported ARCH='${ARCH}'. Choose x86_64 or aarch64.")
endif ()

set(KERNEL_BINARY "kernel.elf")
set(CMAKE_EXPORT_COMPILE_COMMANDS 1)
# The smoke test's hooks, which test=<mode> on the kernel command line selects; build.sh turns this
# on for its test actions.
option(FEATHEROS_KERNEL_TESTS "Build the kernel test hooks" OFF)
add_executable(${KERNEL_BINARY})
if (FEATHEROS_KERNEL_TESTS)
    target_compile_definitions(${KERNEL_BINARY} PRIVATE FEATHEROS_KERNEL_TESTS)
endif ()
# The remote probe (docs/development/build.md, "Remote probe"): it runs what a Mac sends as
# administrator, so it is never in a default image.
option(FEATHEROS_PROBE "Build the remote probe, nicdbg and /proc/nicdbg" OFF)
if (FEATHEROS_PROBE)
    add_compile_definitions(FEATHEROS_PROBE=1)
endif ()

set(SRCROOT ${PROJECT_SOURCE_DIR})

target_include_directories(${KERNEL_BINARY} PRIVATE ${SRCROOT} ${SRCROOT}/deps/stivale ${SRCROOT}/src)

add_subdirectory(${SRCROOT}/deps)
add_subdirectory(${SRCROOT}/src)

target_link_libraries(${KERNEL_BINARY} PRIVATE limine)

# Backtraces walk frame pointers; -fno-shrink-wrap keeps a function's frame set up on every path
# (at -O2 a fault before the prologue would drop the faulting function's caller); the symbol table is filled into the linked image in place.
target_compile_options(${KERNEL_BINARY} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:-fno-omit-frame-pointer;-fno-shrink-wrap>")
add_custom_command(TARGET ${KERNEL_BINARY} POST_BUILD
    COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/tools/embed_symbols.py $<TARGET_FILE:${KERNEL_BINARY}>
    VERBATIM)
