set(CMAKE_CXX_FLAGS "")

add_library(featheros_c STATIC
    account_database.cpp
    address_text.cpp
    local_address.cpp
    message_control.cpp
    arc4random.cpp
    select.cpp
    random.cpp
    ctype.cpp
    bit_count.cpp
    compiler_runtime.cpp
    copy_bytes.cpp
    string_scan.cpp
    cxx_runtime.cpp
    cxx_throw_fallback.cpp
    dirent.cpp
    directory_stream.cpp
    dns_message.cpp
    hosts_file.cpp
    resolv_conf.cpp
    environment.cpp
    errno.cpp
    exit.cpp
    featheros.cpp
    inet.cpp
    ioctl.cpp
    lock.cpp
    big_integer.cpp
    environment_table.cpp
    file_mode.cpp
    vector_io.cpp
    locale.cpp
    locale_data.cpp
    fsstat_table.cpp
    statvfs.cpp
    float_bits.cpp
    float_format.cpp
    float_parse.cpp
    format.cpp
    heap_allocator.cpp
    heap_sort.cpp
    rwlock_state.cpp
    clock_ticks.cpp
    temporary_file.cpp
    temporary_name.cpp
    alloc_limits.cpp
    identity.cpp
    math_functions.cpp
    scan.cpp
    spawn_request.cpp
    time_format.cpp
    tz.cpp
    ../user/auth/accounts.cpp
    ../user/calendar.cpp
    pseudo_terminal.cpp
    termios.cpp
    malloc.cpp
    netdb.cpp
    libgen.cpp
    path_name.cpp
    poll.cpp
    pthread.cpp
    regex.cpp
    getopt.cpp
    process_stream.cpp
    regex_engine.cpp
    resource.cpp
    thread_keys.cpp
    signal.cpp
    socket.cpp
    math.cpp
    mman.cpp
    mount.cpp
    disk.cpp
    spawn.cpp
    stat.cpp
    stdio.cpp
    stdlib.cpp
    string.cpp
    time.cpp
    uchar.cpp
    unicode_conversion.cpp
    unistd.cpp
    user_ids.cpp
    wide_division.cpp
    dlfcn.cpp
    posix_stubs.cpp
    arch/${ARCH}/setjmp.cpp
    arch/${ARCH}/signal_return.cpp
)
if (ARCH STREQUAL "x86_64")
    target_sources(featheros_c PRIVATE arch/x86_64/long_double.cpp)
endif ()
# Program startup (_start, which calls main) is linked only into programs that have a main.
add_library(featheros_crt0 OBJECT start.cpp)

# Frames that call back into program code (qsort's comparator, atexit handlers, thread keys'
# destructors, a thread's start routine) need unwind tables so an exception can pass through them.
set_source_files_properties(exit.cpp heap_sort.cpp pthread.cpp stdlib.cpp thread_keys.cpp
    PROPERTIES COMPILE_OPTIONS -fasynchronous-unwind-tables)

# The C library is optimised in every build type: a debug build of a program still runs memcpy,
# malloc and printf for the whole run. -g stays, and frame pointers stay so fdb and fprof can walk
# through libc frames.
set(FEATHEROS_LIBRARY_OPTIMIZATION -O2 -g -fno-omit-frame-pointer)

foreach (target featheros_c featheros_crt0)
    target_compile_options(${target} PRIVATE ${FEATHEROS_USER_FLAGS} ${FEATHEROS_LIBRARY_OPTIMIZATION})
    target_include_directories(${target} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
    target_include_directories(${target} PRIVATE ${PROJECT_SOURCE_DIR}/src)
    target_link_libraries(${target} PUBLIC featheros_cxx_headers)
endforeach ()
