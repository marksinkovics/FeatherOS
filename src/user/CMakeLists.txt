set(CMAKE_C_FLAGS "")
set(CMAKE_CXX_FLAGS "")
set(CMAKE_EXE_LINKER_FLAGS "")

# Each entry is <program name>:<source file>. The build places <name>-<arch>.elf in
# build/<arch>/programs, and every program there goes into the initramfs.
set(FEATHEROS_PROGRAMS
    init:init shell:shell calc:calc beep:beep play:play echo:echo upper:upper date:date fanout:fanout
    memtest:memtest shmtest:shmtest unixtest:unixtest sleep:sleep hardening:hardening aslr:aslr uptime:uptime primes:primes
    filetest:filetest ls:ls cat:cat write:write rm:rm mkdir:mkdir rmdir:rmdir env:env
    fptest:fptest libctest:libctest kill:kill ps:ps top:top keys:keys clear:clear vi:vi threads:threads cp:cp mv:mv touch:touch head:head tail:tail wc:wc
    grep:grep sort:sort ping:ping dhcp:dhcp net:net host:host nc:nc fetch:fetch git-remote-https:git_remote_https speedtest:speedtest httpd:httpd
    entropytest:entropytest tracetest:tracetest fdb:fdb fdbtarget:fdbtarget fprof:fprof socktest:socktest ntp:ntp echod:echod script:script stty:stty cppbench:cppbench cxxtest:cxxtest mount:mount
    umount:umount ln:ln readlink:readlink df:df sync:sync fbtest:fbtest fbdemo:fbdemo fbbench:fbbench fontview:fontview
    uicard:uicard hwreport:hwreport lsusb:lsusb mousetest:mousetest dmesg:dmesg eject:eject shutdownrace:shutdownrace
    compositor:desktop/compositor/compositor wintest:wintest sleeptest:sleeptest elements:elements dragtest:dragtest
    chmod:chmod swiftdiag_probe:swiftdiag_probe chown:chown id:id whoami:whoami passwd:passwd login:login useradd:useradd sectest:sectest memfill:memfill mounttest:mounttest limittest:limittest viewtest:viewtest settest:settest sudo:sudo su:su service:service sysconf:sysconf withpages:withpages toolrun:toolrun swiftc:swiftc ldshim:ldshim
    trash:trash desktop:desktop_main launch:launch deskshell:shell_main greeter:greeter_main sessiontest:sessiontest notes:notes code:code docs:docs calculator:calculator_app viewer:viewer taskmanager:tasks_app settings:settings_app files:files_app terminal:terminal_app uitest:uitest screenshot:screenshot portal:desktop/portal/portal_main portaltest:portaltest grantprobe:grantprobe
    timezone:timezone sh:sh/main lsp_probe:lsp_probe
    sed:tools/sed awk:tools/awk find:tools/find xargs:tools/xargs diff:tools/diff cmp:tools/cmp patch:tools/patch tar:tools/tar gzip:tools/gzip uniq:tools/uniq tr:tools/tr cut:tools/cut basename:tools/basename dirname:tools/dirname expr:tools/expr true:tools/true false:tools/false tee:tools/tee uname:tools/uname which:tools/which realpath:tools/realpath mktemp:tools/mktemp stat:tools/stat du:tools/du install:tools/install gunzip:tools/gzip zcat:tools/gzip
)
if (FEATHEROS_PROBE)
    list(APPEND FEATHEROS_PROGRAMS probe:probe nicdbg:nicdbg)
endif ()
# Programs that define _start themselves instead of linking the C library's, which calls main.
# The kernel's own tests run test_program and read the raw arguments block; hardening runs
# entryregs to see the registers a new program and thread start with.
set(FEATHEROS_START_PROGRAMS
    test:test_program entryregs:entry_registers
)
# Programs written in Embedded Swift, <program name>:<source file> with a .swift source. They
# link against the C library like the others, and are skipped when no usable swiftc was found.
set(FEATHEROS_SWIFT_PROGRAMS
    hello:hello rev:rev json:json life:life swiftbench:swiftbench regex:regex
)
# Swift programs that use concurrency, built when deps/swift holds the runtime's sources (see
# swift_concurrency/). Their top-level code runs on MainActor.
set(FEATHEROS_SWIFT_CONCURRENCY_PROGRAMS
    tasks:tasks taskprimes:taskprimes executors:executors
)
# Swift programs that import C++ headers, the modules in swift_cxx/module.modulemap, built when
# deps/ holds the Cxx module's sources (see swift_cxx/). GCC builds the C++ they call
# like other user code; a program's own C++ sources are listed by program name.
set(FEATHEROS_SWIFT_CXX_PROGRAMS
    http:http cxxinterop:cxxinterop gfxcheck:gfxcheck featherfall:featherfall
    wickdeep:wickdeep
)
set(FEATHEROS_SWIFT_CXX_SOURCES_cxxinterop cxx_interop.cpp)
set(FEATHEROS_SWIFT_CXX_SOURCES_gfxcheck gfx_check.cpp)
set(FEATHEROS_SWIFT_CXX_SOURCES_wickdeep wickdeep/art.cpp)
# Programs in full Swift, with runtime type information (see swift_runtime/), built when deps/
# holds the runtime's sources. They import a FeatherSupport built in full mode, and cannot import
# the Embedded modules.
set(FEATHEROS_SWIFT_FULL_PROGRAMS
    fullhello:fullhello reflect:reflect fulltasks:tasks fullexecutors:executors
    fullregex:fullregex fullcodable:fullcodable fulljson:json fulllife:life
    fullswiftbench:swiftbench
)
# Full-Swift programs that import C++ headers, as FEATHEROS_SWIFT_CXX_PROGRAMS do.
set(FEATHEROS_SWIFT_FULL_CXX_PROGRAMS
    fullcxxinterop:cxxinterop fullhttp:http
)
set(FEATHEROS_SWIFT_CXX_SOURCES_fullcxxinterop cxx_interop.cpp)
# Macro plugin executables (swift-syntax, tools/swift/build_swift_syntax.sh), built when
# ./build.sh swift-syntax has run for the architecture.
set(FEATHEROS_SWIFT_PLUGIN_PROGRAMS macroplugin:macroplugin)
# Sources a Swift program compiles in from other programs' directories, by program name.
set(FEATHEROS_SWIFT_SHARED_SOURCES_swiftbench life/grid.swift)
set(FEATHEROS_SWIFT_SHARED_SOURCES_wickdeep featherfall/random.swift)
set(FEATHEROS_SWIFT_SHARED_SOURCES_fullswiftbench life/grid.swift)

# Compositor time and its Tester role exist only in test images (docs/design/compositor-time.md 7).
if (FEATHEROS_KERNEL_TESTS)
    add_compile_definitions(FEATHEROS_TEST_BUILD=1)
endif ()

set(USER_LINKER_SCRIPT ${CMAKE_CURRENT_SOURCE_DIR}/linker_${ARCH}.ld)

# Helpers the programs share; each program links only the parts it uses.
set(FEATHEROS_USER_C_FLAGS_NO_WERROR ${FEATHEROS_USER_FLAGS})
list(REMOVE_ITEM FEATHEROS_USER_C_FLAGS_NO_WERROR -fno-rtti -Werror -Wall -Wextra)
# mbedTLS (deps/mbedtls, tools/tls/): built here at -O2 from its own sources with the trimmed
# configuration; build.sh fetches it. Without it, https URLs fail with a message.
set(FEATHEROS_MBEDTLS_DIR ${PROJECT_SOURCE_DIR}/deps/mbedtls)
if (EXISTS ${FEATHEROS_MBEDTLS_DIR}/library/ssl_tls.c)
    file(GLOB FEATHEROS_MBEDTLS_SOURCES ${FEATHEROS_MBEDTLS_DIR}/library/*.c)
    add_library(featheros_mbedtls STATIC ${FEATHEROS_MBEDTLS_SOURCES})
    target_compile_options(featheros_mbedtls PRIVATE ${FEATHEROS_USER_C_FLAGS_NO_WERROR}
        -std=gnu11 -O2 -g0 -ffunction-sections -fdata-sections -w)
    target_compile_definitions(featheros_mbedtls PUBLIC
        MBEDTLS_CONFIG_FILE="mbedtls_featheros_config.h")
    target_include_directories(featheros_mbedtls SYSTEM PUBLIC
        ${FEATHEROS_MBEDTLS_DIR}/include ${PROJECT_SOURCE_DIR}/tools/tls)
    target_include_directories(featheros_mbedtls PRIVATE ${FEATHEROS_MBEDTLS_DIR}/library)
    target_link_libraries(featheros_mbedtls PRIVATE featheros_c)
    set(FEATHEROS_TLS_SOURCES tls/tls_client.cpp tls/clock_gate.cpp)
else ()
    set(FEATHEROS_TLS_SOURCES tls/tls_unavailable.cpp tls/clock_gate.cpp)
endif ()

add_library(featheros_user_support STATIC
    account_names.cpp
    debug/debugger.cpp
    debug/debugger_source.cpp
    debug/debugger_threads.cpp
    debug/debugger_values.cpp
    debug/value_formatters.cpp
    debug/dwarf.cpp
    debug/swift_reflection.cpp
    debug/elf_symbols.cpp
    profile_report.cpp
    debug/expression.cpp
    debug/system_tracee.cpp
    power_button.cpp
    admin_actions.cpp
    apps/files/copy.cpp
    editor/debug_session.cpp
    editor/value_tree.cpp
    editor/document.cpp
    editor/system_debug_backend.cpp
    editor/lexer.cpp
    editor/search.cpp
    editor/diagnostics.cpp
    editor/builder.cpp
    editor/project_root.cpp
    editor/process_run.cpp
    editor/build_session.cpp
    editor/build_timing.cpp
    editor/build_history.cpp
    editor/background_command.cpp
    editor/checker.cpp
    editor/project_search.cpp
    editor/git_status.cpp
    editor/bookmarks.cpp
    editor/workspace.cpp
    editor/commands.cpp
    editor/highlight.cpp
    editor/lsp/json.cpp
    editor/lsp/json_rpc.cpp
    editor/lsp/lsp_process.cpp
    editor/lsp/lsp_client.cpp
    editor/lsp/lsp_session.cpp
    lsp/clang_flags.cpp
    lsp/clangd_service.cpp
    lsp/diagnostic_map.cpp
    swiftdiag/swift_tokens.cpp
    swiftdiag/swift_symbols.cpp
    swiftdiag/swift_index.cpp
    swiftdiag/swift_diagnostics.cpp
    swiftdiag/swift_check.cpp
    swiftdiag/swift_check_process.cpp
    apps/files/delete_now.cpp
    apps/files/folder_watch.cpp
    apps/files/format.cpp
    apps/files/host_files.cpp
    apps/files/model.cpp
    apps/files/open_with.cpp
    apps/files/operations.cpp
    apps/files/places.cpp
    apps/files/preferences.cpp
    apps/files/properties.cpp
    apps/files/transfer_ui.cpp
    apps/files/view.cpp
    apps/calc/app.cpp
    apps/calc/keypad.cpp
    apps/calc/view.cpp
    apps/notes/markdown.cpp
    apps/docs/book.cpp
    apps/docs/library.cpp
    apps/docs/samples.cpp
    apps/docs/rich_text.cpp
    apps/docs/view.cpp
    apps/code/model.cpp
    apps/code/windows.cpp
    apps/code/tree.cpp
    apps/code/tree_view.cpp
    apps/code/debug_panel.cpp
    apps/code/view.cpp
    apps/notes/model.cpp
    apps/notes/view.cpp
    apps/viewer/app.cpp
    apps/viewer/host_source.cpp
    apps/viewer/load.cpp
    apps/viewer/model.cpp
    apps/viewer/view.cpp
    apps/settings/facts.cpp
    apps/settings/model.cpp
    apps/settings/privacy.cpp
    apps/settings/system_rows.cpp
    apps/settings/view.cpp
    apps/tasks/app.cpp
    apps/tasks/end_task.cpp
    apps/tasks/feed.cpp
    apps/tasks/model.cpp
    apps/tasks/sampler.cpp
    apps/tasks/samples.cpp
    apps/tasks/services.cpp
    apps/tasks/system.cpp
    apps/tasks/view.cpp
    auth/account_files.cpp
    auth/attempts.cpp
    auth/backoff.cpp
    auth/elevate.cpp
    auth/first_accounts.cpp
    auth/held_file.cpp
    auth/job.cpp
    auth/login.cpp
    auth/migration.cpp
    auth/migration_files.cpp
    auth/new_user.cpp
    auth/run_as.cpp
    auth/sha256.cpp
    auth/shadow.cpp
    auth/shadow_file.cpp
    auth/terminal_prompt.cpp
    auth/ticket.cpp
    auth/verifier.cpp
    boot_picture/frame_file.cpp
    boot_picture/layout.cpp
    boot_picture/painter.cpp
    apps/terminal/app.cpp
    apps/terminal/emulator.cpp
    apps/terminal/grid_view.cpp
    apps/terminal/palette.cpp
    apps/terminal/pane.cpp
    apps/terminal/session.cpp
    apps/terminal/system_pty.cpp
    calculator.cpp
    command_line.cpp
    compile_split.cpp
    link_shim.cpp
    run_limited.cpp
    swiftc_plan.cpp
    tool_launcher.cpp
    sh/builtins.cpp
    sh/interpreter.cpp
    sh/syntax.cpp
    sh/test_command.cpp
    sh/words.cpp
    desktop/client/access_provider.cpp
    desktop/client/access_reader.cpp
    desktop/client/connection.cpp
    desktop/client/layer.cpp
    desktop/client/popup.cpp
    desktop/client/shell.cpp
    desktop/client/socket_peer.cpp
    desktop/client/static_tree.cpp
    desktop/client/test_pattern.cpp
    desktop/client/window.cpp
    desktop/client/window_display.cpp
    desktop/compositor/access_relay.cpp
    desktop/compositor/clipboard.cpp
    desktop/compositor/drag.cpp
    desktop/compositor/drag_image.cpp
    desktop/compositor/settings_relay.cpp
    desktop/compositor/clock.cpp
    desktop/compositor/cursor.cpp
    desktop/compositor/curtain.cpp
    desktop/compositor/decoration.cpp
    desktop/compositor/desk.cpp
    desktop/compositor/effects.cpp
    desktop/compositor/frame_menu.cpp
    desktop/compositor/frame_stats.cpp
    desktop/compositor/injector.cpp
    desktop/compositor/log_budget.cpp
    desktop/compositor/output.cpp
    desktop/compositor/pacer.cpp
    desktop/compositor/time_policy.cpp
    desktop/compositor/capture_policy.cpp
    desktop/compositor/start_role.cpp
    desktop/compositor/overview_view.cpp
    desktop/compositor/round.cpp
    desktop/compositor/idle_lock.cpp
    desktop/compositor/scene_file.cpp
    desktop/compositor/seat.cpp
    desktop/compositor/server.cpp
    desktop/compositor/server_access.cpp
    desktop/compositor/server_time.cpp
    desktop/compositor/server_display.cpp
    desktop/compositor/mode_switch.cpp
    desktop/compositor/server_guard.cpp
    desktop/compositor/server_inject.cpp
    desktop/compositor/server_capture.cpp
    desktop/compositor/server_drag.cpp
    desktop/compositor/shell_link.cpp
    desktop/compositor/tasks_link.cpp
    desktop/compositor/stage.cpp
    desktop/compositor/switcher_view.cpp
    desktop/compositor/thumbnails.cpp
    desktop/compositor/transport.cpp
    desktop/compositor/veil.cpp
    desktop/greeter/app.cpp
    desktop/greeter/model.cpp
    desktop/greeter/shake.cpp
    desktop/greeter/view.cpp
    desktop/placement.cpp
    desktop/scene/scene.cpp
    desktop/session/accounts.cpp
    desktop/session/console_keeper.cpp
    desktop/session/control.cpp
    desktop/portal/drops.cpp
    desktop/portal/full_access.cpp
    desktop/portal/grants.cpp
    desktop/portal/server.cpp
    desktop/session/control_reader.cpp
    desktop/session/directory_source.cpp
    desktop/session/frame.cpp
    desktop/session/gate.cpp
    desktop/session/greeter_link.cpp
    desktop/session/greeter_wire.cpp
    desktop/session/grant_store.cpp
    desktop/session/launch_plan.cpp
    desktop/session/password_feed.cpp
    desktop/session/registry.cpp
    desktop/session/removable.cpp
    desktop/session/lock.cpp
    desktop/session/autologin.cpp
    desktop/session/session_config.cpp
    desktop/session/roles.cpp
    desktop/session/session_client.cpp
    desktop/session/session_server.cpp
    desktop/session/session_sockets.cpp
    desktop/session/session_state.cpp
    desktop/session/session_wire.cpp
    desktop/session/supervisor.cpp
    desktop/settings/panes.cpp
    desktop/sound_device.cpp
    desktop/shell/bar_controller.cpp
    desktop/shell/bar_menus.cpp
    desktop/shell/bar_model.cpp
    desktop/shell/bar_tracking.cpp
    desktop/shell/capture_overlay.cpp
    desktop/shell/dialogs.cpp
    desktop/shell/bar_view.cpp
    desktop/shell/calendar.cpp
    desktop/shell/commands.cpp
    desktop/shell/customize.cpp
    desktop/shell/disk_watch.cpp
    desktop/shell/dock_model.cpp
    desktop/shell/dock_view.cpp
    desktop/shell/drops.cpp
    desktop/shell/feather_lists.cpp
    desktop/shell/feather_model.cpp
    desktop/shell/icons_view.cpp
    desktop/shell/feather_popover.cpp
    desktop/shell/notices.cpp
    desktop/shell/popover.cpp
    desktop/shell/quill_state.cpp
    desktop/shell/quill_view.cpp
    desktop/shell/results.cpp
    desktop/shell/score.cpp
    desktop/shell/settings.cpp
    desktop/shell/shell_app.cpp
    desktop/shell/status.cpp
    desktop/shell/toast_layer.cpp
    desktop/shell/trash_state.cpp
    desktop/trash/system_files.cpp
    desktop/trash/trash.cpp
    desktop/wire/access_messages.cpp
    desktop/wire/clipboard_messages.cpp
    desktop/wire/drag_messages.cpp
    desktop/wire/time_messages.cpp
    desktop/wire/display_messages.cpp
    desktop/wire/capture_messages.cpp
    desktop/wire/inject_messages.cpp
    desktop/wire/decoder.cpp
    desktop/wire/descriptor_slot.cpp
    desktop/wire/encoder.cpp
    desktop/wire/glyphs.cpp
    desktop/wire/messages.cpp
    desktop/wire/shell_messages.cpp
    desktop/wm/animation.cpp
    desktop/wm/geometry.cpp
    desktop/wm/manager.cpp
    desktop/wm/menu.cpp
    desktop/wm/overview.cpp
    desktop/wm/resize.cpp
    desktop/wm/shortcuts.cpp
    desktop/wm/switcher.cpp
    dhcp_lease.cpp
    dhcp_message.cpp
    file_copy.cpp
    file_mode.cpp
    hardware_report.cpp
    graphics/canvas.cpp
    graphics/corner_mask.cpp
    graphics/deflate.cpp
    graphics/dirty_region.cpp
    graphics/display.cpp
    graphics/font.cpp
    graphics/font_console.cpp
    graphics/mask.cpp
    graphics/nine_slice.cpp
    graphics/outline_cache.cpp
    graphics/outline_renderer.cpp
    graphics/outlines.cpp
    graphics/png.cpp
    graphics/region.cpp
    graphics/surface.cpp
    graphics/tile_sheet.cpp
    git_pktline.cpp
    git_remote_support.cpp
    http_download.cpp
    http_message.cpp
    image/bmp_decode.cpp
    image/image.cpp
    image/inflate.cpp
    image/jpeg_decode.cpp
    image/pixels.cpp
    image/png_decode.cpp
    image/reader.cpp
    init_config.cpp
    init_control.cpp
    init_query.cpp
    key_decoder.cpp
    line_editor.cpp
    ntp_message.cpp
    ntp_schedule.cpp
    prime_count.cpp
    proc_values.cpp
    process_table.cpp
    raw_terminal.cpp
    security_names.cpp
    sysconf_files.cpp
    tcp_client.cpp
    transfer_rate.cpp
    wintest_hostile.cpp
    wintest_layer.cpp
    wintest_session.cpp
    wintest_shell.cpp
    text/face.cpp
    text/flow.cpp
    text/font_data.cpp
    text/foreign.cpp
    text/layout.cpp
    text/lines.cpp
    text/segment.cpp
    text/shape.cpp
    text/utf8.cpp
    vt/keys.cpp
    vt/paste.cpp
    vt/screen.cpp
    vt/scrollback.cpp
    vt/selection.cpp
    text_tools.cpp
    tools/sed_engine.cpp
    tools/awk_engine.cpp
    tools/gzip_codec.cpp
    tools/diff_engine.cpp
    tools/tar_format.cpp
    tools/find_expr.cpp
    tools/text_ops.cpp
    tools/tool_io.cpp
    ui/admin_dialog.cpp
    ui/admin_runner.cpp
    ui/animation.cpp
    ui/application.cpp
    ui/art.cpp
    ui/card.cpp
    ui/clipboard.cpp
    ui/connection_hub.cpp
    ui/controls/bar.cpp
    ui/controls/bottombar.cpp
    ui/controls/button.cpp
    ui/controls/combo_box.cpp
    ui/controls/icon_grid.cpp
    ui/controls/label.cpp
    ui/controls/list_view.cpp
    ui/controls/navigation_stack.cpp
    ui/controls/progress.cpp
    ui/controls/scroll_view.cpp
    ui/controls/segmented.cpp
    ui/controls/simple.cpp
    ui/controls/slider.cpp
    ui/controls/sparkline.cpp
    ui/controls/table_view.cpp
    ui/controls/tab_view.cpp
    ui/controls/tabs.cpp
    ui/controls/code_view.cpp
    ui/controls/activity_button.cpp
    ui/controls/doc_tab.cpp
    ui/controls/panel.cpp
    ui/controls/divider.cpp
    ui/controls/text_area.cpp
    ui/controls/text_field.cpp
    ui/controls/toggle.cpp
    ui/controls/toolbar.cpp
    ui/dialog.cpp
    ui/directory_lister.cpp
    ui/document.cpp
    ui/error_text.cpp
    ui/document_path.cpp
    ui/portal_client.cpp
    ui/fade.cpp
    ui/file_dialog.cpp
    ui/file_places.cpp
    ui/drag.cpp
    ui/file_list.cpp
    ui/fonts.cpp
    ui/gallery.cpp
    ui/host.cpp
    keymap/keymap.cpp
    ui/keymap.cpp
    ui/layer_host.cpp
    ui/layout.cpp
    ui/menu.cpp
    ui/menu_bar_model.cpp
    ui/offscreen_host.cpp
    ui/popup_surface.cpp
    ui/root.cpp
    ui/semantic.cpp
    ui/text_buffer.cpp
    ui/text_cache.cpp
    ui/timer.cpp
    ui/toast.cpp
    ui/tokens.cpp
    ui/tooltip.cpp
    ui/widget.cpp
    ui/window.cpp
    ui/window_access.cpp
    ui/window_host.cpp
    screenshot/note.cpp
    screenshot/run.cpp
    screenshot/saver.cpp
    uitest/chord.cpp
    uitest/commands.cpp
    uitest/finder.cpp
    uitest/guest_backend.cpp
    uitest/path.cpp
    uitest/run.cpp
    vi_editor.cpp
    window_size.cpp
    ${SRCROOT}/kernel/framebuffer/console_font.c
    zone_list.cpp
    ${FEATHEROS_TLS_SOURCES}
)
if (TARGET featheros_mbedtls)
    target_link_libraries(featheros_user_support PUBLIC featheros_mbedtls)
endif ()
if (FEATHEROS_PROBE)
    target_sources(featheros_user_support PRIVATE probe_protocol.cpp)
endif ()
set(FEATHEROS_USER_C_FLAGS ${FEATHEROS_USER_FLAGS})
list(REMOVE_ITEM FEATHEROS_USER_C_FLAGS -fno-rtti)
target_compile_options(featheros_user_support PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:${FEATHEROS_USER_FLAGS}> $<$<COMPILE_LANGUAGE:C>:${FEATHEROS_USER_C_FLAGS}>)
target_include_directories(featheros_user_support PRIVATE ${SRCROOT})
target_link_libraries(featheros_user_support PRIVATE featheros_c)

# The desktop's painting is per pixel: at -O0 a drag frame with decorations takes four to five
# times its Release time (design M39 section 8, M39 D1 rule), most of it the shadows' blends. These
# sources compile at -O2 in Debug too; -g and the toolchain's ISA flags stay.
if (CMAKE_BUILD_TYPE STREQUAL "Debug")
    set(FEATHEROS_DESKTOP_PAINTING_SOURCES
        desktop/scene/scene.cpp
        desktop/compositor/decoration.cpp
        desktop/compositor/drag_image.cpp
        desktop/compositor/effects.cpp
        desktop/compositor/frame_menu.cpp
        desktop/compositor/overview_view.cpp
        desktop/compositor/scene_file.cpp
        desktop/compositor/stage.cpp
        desktop/compositor/switcher_view.cpp
        desktop/compositor/thumbnails.cpp
        desktop/compositor/veil.cpp
        boot_picture/painter.cpp
        graphics/canvas.cpp
        graphics/corner_mask.cpp
        graphics/deflate.cpp
        graphics/dirty_region.cpp
        graphics/mask.cpp
        graphics/nine_slice.cpp
        graphics/outline_cache.cpp
        graphics/outline_renderer.cpp
        graphics/png.cpp
        graphics/region.cpp
        graphics/surface.cpp
        image/bmp_decode.cpp
        image/image.cpp
        image/inflate.cpp
        image/jpeg_decode.cpp
        image/pixels.cpp
        image/png_decode.cpp
        image/reader.cpp)
    set_source_files_properties(${FEATHEROS_DESKTOP_PAINTING_SOURCES}
        PROPERTIES COMPILE_OPTIONS "-O2")
endif ()

set_source_files_properties(fdbtarget.cpp PROPERTIES COMPILE_OPTIONS "-fno-omit-frame-pointer;-g;-O0")

function(featheros_link_program name source)
    set(target user_${name})
    add_executable(${target} ${source})
    target_compile_options(${target} PRIVATE ${FEATHEROS_USER_FLAGS})
    target_include_directories(${target} PRIVATE ${SRCROOT})
    target_link_options(${target} PRIVATE ${FEATHEROS_USER_FLAGS}
        -Wl,-pie -Wl,--no-dynamic-linker -Wl,-z,text -Wl,--eh-frame-hdr -Wl,-T,${USER_LINKER_SCRIPT}
        -Wl,-e,_start -Wl,--build-id=none -Wl,-z,max-page-size=0x1000)
    target_link_libraries(${target} PRIVATE ${ARGN} featheros_user_support featheros_cxx featheros_c)
    set_target_properties(${target} PROPERTIES
        OUTPUT_NAME ${name}-${ARCH}
        SUFFIX .elf
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/programs
        LINK_DEPENDS ${USER_LINKER_SCRIPT}
        LINKER_LANGUAGE CXX
    )
endfunction()

function(featheros_add_program entry)
    string(REPLACE ":" ";" parts ${entry})
    list(GET parts 0 name)
    list(GET parts 1 source)
    featheros_link_program(${name} ${source}.cpp ${ARGN})
endfunction()

# The Swift programs' shared code, the FeatherSupport module. Embedded Swift serializes every
# function body into the .swiftmodule, so programs compile in the parts they use; the archive is
# only a fallback for symbols they do not.
set(FEATHEROS_SWIFT_SUPPORT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/swift/support)
function(featheros_add_swift_support)
    file(GLOB sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/swift_support/*.swift)
    set(object ${FEATHEROS_SWIFT_SUPPORT_DIRECTORY}/FeatherSupport.o)
    set(module ${FEATHEROS_SWIFT_SUPPORT_DIRECTORY}/FeatherSupport.swiftmodule)
    add_custom_command(
        OUTPUT ${object} ${module}
        COMMAND ${FEATHEROS_SWIFTC} ${FEATHEROS_SWIFT_FLAGS} -parse-as-library
            -module-name FeatherSupport -emit-module -emit-module-path ${module}
            -c ${sources} -o ${object}
        DEPENDS ${sources} ${FEATHEROS_SWIFT_LIBC_FILES}
        COMMENT "Building Swift module FeatherSupport"
        VERBATIM
    )
    set_source_files_properties(${object} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    add_library(featheros_swift_support STATIC ${object})
    set_target_properties(featheros_swift_support PROPERTIES LINKER_LANGUAGE CXX)
    set(FEATHEROS_SWIFT_SUPPORT_MODULE ${module} PARENT_SCOPE)
endfunction()

# Each Swift program is one module compiled whole (-wmo, which Embedded Swift requires) into one
# object, with the parts of the standard library and FeatherSupport it uses.
function(featheros_add_swift_program entry)
    cmake_parse_arguments(PARSE_ARGV 1 program "CONCURRENCY;CXX" "" "")
    string(REPLACE ":" ";" parts ${entry})
    list(GET parts 0 name)
    list(GET parts 1 source)
    set(source ${CMAKE_CURRENT_SOURCE_DIR}/${source})
    # A program of several files is a directory, with its top-level code in main.swift.
    if (IS_DIRECTORY ${source})
        file(GLOB sources CONFIGURE_DEPENDS ${source}/*.swift)
    else ()
        set(sources ${source}.swift)
    endif ()
    list(TRANSFORM FEATHEROS_SWIFT_SHARED_SOURCES_${name} PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/
        OUTPUT_VARIABLE shared_sources)
    list(APPEND sources ${shared_sources})
    set(object ${CMAKE_CURRENT_BINARY_DIR}/swift/${name}.o)
    if (program_CONCURRENCY)
        set(mode -I ${FEATHEROS_SWIFT_CONCURRENCY_MODULE_DIRECTORY})
        set(module_dependency ${FEATHEROS_SWIFT_CONCURRENCY_MODULE})
        set(libraries featheros_swift_concurrency)
    elseif (program_CXX)
        set(mode ${FEATHEROS_SWIFT_CXX_INCLUDES} -cxx-interoperability-mode=default
            ${FEATHEROS_SWIFT_CXX_CLANG_FLAGS} -I ${FEATHEROS_SWIFT_CXX_MODULE_DIRECTORY}
            -I ${CMAKE_CURRENT_SOURCE_DIR}/swift_cxx)
        set(module_dependency ${FEATHEROS_SWIFT_CXX_MODULE} ${FEATHEROS_SWIFT_CXX_HEADERS})
    endif ()
    add_custom_command(
        OUTPUT ${object}
        COMMAND ${FEATHEROS_SWIFTC} ${FEATHEROS_SWIFT_FLAGS}
            ${FEATHEROS_SWIFT_PROGRAM_DEBUG} ${mode} -I ${FEATHEROS_SWIFT_SUPPORT_DIRECTORY}
            -module-name ${name} -c ${sources} -o ${object}
        DEPENDS ${sources} ${FEATHEROS_SWIFT_LIBC_FILES} ${FEATHEROS_SWIFT_SUPPORT_MODULE}
            ${module_dependency}
        COMMENT "Building Swift object swift/${name}.o"
        VERBATIM
    )
    set_source_files_properties(${object} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    featheros_link_program(${name} ${object} featheros_crt0 featheros_swift_support
        ${FEATHEROS_SWIFT_UNICODE_TABLES} ${libraries})
    target_sources(user_${name} PRIVATE ${FEATHEROS_SWIFT_CXX_SOURCES_${name}})
endfunction()

# FeatherSupport again for full-Swift programs, from the same sources: codable_containers.swift
# gives its JSON coders the EncoderBase and DecoderBase that Embedded Swift's library has. Unlike
# Embedded Swift, full Swift links the module's code from its object rather than compiling it into
# each program.
set(FEATHEROS_SWIFT_FULL_SUPPORT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/swift_full/support)
function(featheros_add_full_swift_support)
    file(GLOB sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/swift_support/*.swift)
    set(object ${FEATHEROS_SWIFT_FULL_SUPPORT_DIRECTORY}/FeatherSupport.o)
    set(module ${FEATHEROS_SWIFT_FULL_SUPPORT_DIRECTORY}/FeatherSupport.swiftmodule)
    add_custom_command(
        OUTPUT ${object} ${module}
        COMMAND ${FEATHEROS_SWIFTC} ${FEATHEROS_SWIFT_FULL_FLAGS} ${FEATHEROS_SWIFT_OPTIMIZATION}
            -parse-as-library -module-name FeatherSupport -emit-module -emit-module-path ${module}
            -c ${sources} -o ${object}
        DEPENDS ${sources} ${FEATHEROS_SWIFT_LIBC_FILES} ${FEATHEROS_SWIFT_FULL_MODULES}
        COMMENT "Building full Swift module FeatherSupport"
        VERBATIM
    )
    set_source_files_properties(${object} PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    add_library(featheros_swift_full_support STATIC ${object})
    set_target_properties(featheros_swift_full_support PROPERTIES LINKER_LANGUAGE CXX)
    add_dependencies(featheros_swift_full_support featheros_swift_full)
    set(FEATHEROS_SWIFT_FULL_SUPPORT_MODULE ${module} PARENT_SCOPE)
endfunction()

# A full-Swift program links the standard library's object, the runtime and the C library with
# the toolchain's ld.lld, which also does the link-time optimization of Release builds. GCC
# cannot drive it here: the cross compilers ignore -fuse-ld=lld.
function(featheros_add_full_swift_program entry)
    cmake_parse_arguments(PARSE_ARGV 1 program "CXX;SYNTAX" "" "")
    string(REPLACE ":" ";" parts ${entry})
    list(GET parts 0 name)
    list(GET parts 1 source)
    set(source ${CMAKE_CURRENT_SOURCE_DIR}/${source})
    if (IS_DIRECTORY ${source})
        file(GLOB sources CONFIGURE_DEPENDS ${source}/*.swift)
    else ()
        set(sources ${source}.swift)
    endif ()
    list(TRANSFORM FEATHEROS_SWIFT_SHARED_SOURCES_${name} PREPEND ${CMAKE_CURRENT_SOURCE_DIR}/
        OUTPUT_VARIABLE shared_sources)
    list(APPEND sources ${shared_sources})
    set(object ${CMAKE_CURRENT_BINARY_DIR}/swift_full/${name}.o)
    set(mode)
    set(module_dependency)
    set(cxx_objects)
    set(cxx_libraries)
    set(syntax_libraries)
    if (program_SYNTAX)
        set(syntax_directory ${CMAKE_BINARY_DIR}/swift-syntax/${FEATHEROS_SWIFT_SYNTAX_OPTIMIZATION})
        set(syntax_sources ${PROJECT_SOURCE_DIR}/deps/swift-syntax/Sources/_SwiftSyntaxCShims/include)
        set(mode -I ${syntax_directory}/module -I ${syntax_sources}
            -Xcc -fmodule-map-file=${syntax_sources}/module.modulemap -swift-version 5)
        file(GLOB syntax_libraries ${syntax_directory}/lib/*.a)
        set(module_dependency ${syntax_directory}/stamp)
    endif ()
    if (program_CXX)
        # The link names the Cxx and CxxStdlib archives. Left in, the compiler's requests for
        # them become ELF dependent libraries in Release's bitcode, which ld.lld fails to find.
        set(mode ${FEATHEROS_SWIFT_CXX_INCLUDES} ${FEATHEROS_SWIFT_FULL_CXX_SHIM}
            -cxx-interoperability-mode=default ${FEATHEROS_SWIFT_CXX_CLANG_FLAGS}
            -I ${CMAKE_CURRENT_SOURCE_DIR}/swift_cxx
            -Xfrontend -disable-autolink-library -Xfrontend swiftCxx
            -Xfrontend -disable-autolink-library -Xfrontend swiftCxxStdlib)
        set(module_dependency ${FEATHEROS_SWIFT_CXX_HEADERS})
        set(cxx_libraries $<TARGET_FILE:featheros_swift_full_cxx>
            $<TARGET_FILE:featheros_swift_full_cxx_stdlib> $<TARGET_FILE:featheros_user_support>)
        if (FEATHEROS_SWIFT_CXX_SOURCES_${name})
            add_library(user_${name}_cxx OBJECT ${FEATHEROS_SWIFT_CXX_SOURCES_${name}})
            target_compile_options(user_${name}_cxx PRIVATE ${FEATHEROS_USER_FLAGS})
            target_link_libraries(user_${name}_cxx PRIVATE featheros_c)
            set(cxx_objects $<TARGET_OBJECTS:user_${name}_cxx>)
        endif ()
    endif ()
    add_custom_command(
        OUTPUT ${object}
        COMMAND ${FEATHEROS_SWIFTC} ${FEATHEROS_SWIFT_FULL_FLAGS}
            ${FEATHEROS_SWIFT_OPTIMIZATION} ${FEATHEROS_SWIFT_PROGRAM_DEBUG} ${mode}
            -I ${FEATHEROS_SWIFT_FULL_SUPPORT_DIRECTORY}
            -enable-bare-slash-regex -module-name ${name} -c ${sources} -o ${object}
        DEPENDS ${sources} ${FEATHEROS_SWIFT_LIBC_FILES} ${FEATHEROS_SWIFT_FULL_MODULES}
            ${FEATHEROS_SWIFT_FULL_SUPPORT_MODULE} ${module_dependency}
        COMMENT "Building full Swift object swift_full/${name}.o"
        VERBATIM
    )
    set(program ${CMAKE_BINARY_DIR}/programs/${name}-${ARCH}.elf)
    add_custom_command(
        OUTPUT ${program}
        COMMAND ${FEATHEROS_SWIFT_LLD} -pie --no-dynamic-linker -z text --eh-frame-hdr -T ${USER_LINKER_SCRIPT}
            -e _start --build-id=none -z max-page-size=0x1000 --gc-sections
            ${FEATHEROS_SWIFT_FULL_LINK_FLAGS}
            ${object} ${cxx_objects} $<TARGET_OBJECTS:featheros_crt0>
            ${FEATHEROS_SWIFT_FULL_OBJECTS} --start-group ${cxx_libraries} ${syntax_libraries}
            $<TARGET_FILE:featheros_swift_full_support>
            $<TARGET_FILE:featheros_swift_full_string_processing>
            $<TARGET_FILE:featheros_swift_full_concurrency>
            $<TARGET_FILE:featheros_swift_runtime> $<TARGET_FILE:featheros_cxx>
            $<TARGET_FILE:featheros_c> --end-group -o ${program}
        DEPENDS ${object} ${cxx_objects} ${cxx_libraries} ${syntax_libraries}
            ${FEATHEROS_SWIFT_FULL_OBJECTS}
            $<TARGET_OBJECTS:featheros_crt0> featheros_swift_full_support
            featheros_swift_full_string_processing
            featheros_swift_full_concurrency
            featheros_swift_runtime featheros_cxx featheros_c ${USER_LINKER_SCRIPT}
        COMMENT "Linking full Swift program ${name}-${ARCH}.elf"
        COMMAND_EXPAND_LISTS
        VERBATIM
    )
    add_custom_target(user_${name} ALL DEPENDS ${program})
    add_dependencies(user_${name} featheros_swift_full)
    if (program_CXX)
        add_dependencies(user_${name} featheros_swift_full_cxx featheros_swift_full_cxx_stdlib
            featheros_user_support)
    endif ()
    if (cxx_objects)
        add_dependencies(user_${name} user_${name}_cxx)
    endif ()
endfunction()

foreach (entry ${FEATHEROS_PROGRAMS})
    featheros_add_program(${entry} featheros_crt0)
endforeach ()
foreach (entry ${FEATHEROS_START_PROGRAMS})
    featheros_add_program(${entry})
endforeach ()

# Programs built against LLVM's libc++ (tools/llvm/build_runtime.sh) instead of src/libcxx, so
# they need a Swift toolchain's clang and the sources build.sh fetches into deps/llvm.
set(FEATHEROS_LLVM_PROGRAMS
    l1test:l1test
)
set(FEATHEROS_LLVM_RUNTIME_DIR ${CMAKE_BINARY_DIR}/llvm-runtime)
if (FEATHEROS_SWIFTC AND EXISTS ${PROJECT_SOURCE_DIR}/deps/llvm/runtimes)
    get_filename_component(llvm_toolchain_bin ${FEATHEROS_SWIFTC} DIRECTORY)
    set(llvm_tools ${PROJECT_SOURCE_DIR}/tools/llvm)
    file(GLOB_RECURSE llvm_libc_headers CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/src/libc/include/*.h)
    set(llvm_archives ${FEATHEROS_LLVM_RUNTIME_DIR}/libc++.a
        ${FEATHEROS_LLVM_RUNTIME_DIR}/libc++abi.a
        ${FEATHEROS_LLVM_RUNTIME_DIR}/libclang_rt.builtins.a)
    add_custom_command(OUTPUT ${llvm_archives}
        COMMAND ${llvm_tools}/build_runtime.sh ${ARCH} ${llvm_toolchain_bin}
            ${FEATHEROS_LLVM_RUNTIME_DIR}
        DEPENDS ${llvm_tools}/build_runtime.sh ${llvm_tools}/common.sh ${llvm_tools}/llvm.patch
            ${llvm_libc_headers}
        COMMENT "LLVM libc++, libc++abi and compiler-rt builtins"
        VERBATIM)
    add_custom_target(featheros_llvm_runtime DEPENDS ${llvm_archives})
    # clang and ld.lld build these: LLVM's headers need clang, and the featheros_* targets are
    # GCC's. build_program.sh adds libc++'s include directory ahead of the C library's.
    foreach (entry ${FEATHEROS_LLVM_PROGRAMS})
        string(REPLACE ":" ";" parts ${entry})
        list(GET parts 0 name)
        list(GET parts 1 source)
        set(elf ${CMAKE_BINARY_DIR}/programs/${name}-${ARCH}.elf)
        add_custom_command(OUTPUT ${elf}
            COMMAND ${llvm_tools}/build_program.sh ${ARCH} ${llvm_toolchain_bin}
                ${FEATHEROS_LLVM_RUNTIME_DIR} ${CMAKE_BUILD_TYPE}
                ${CMAKE_CURRENT_SOURCE_DIR}/${source}.cpp ${elf}
                ${USER_LINKER_SCRIPT} $<TARGET_OBJECTS:featheros_crt0> $<TARGET_FILE:featheros_c>
            DEPENDS ${llvm_tools}/build_program.sh ${llvm_tools}/common.sh
                ${CMAKE_CURRENT_SOURCE_DIR}/${source}.cpp ${llvm_archives} ${USER_LINKER_SCRIPT}
                featheros_crt0 featheros_c
            DEPFILE ${elf}.d
            COMMENT "Building ${name} against LLVM libc++"
            VERBATIM)
        add_custom_target(user_${name} ALL DEPENDS ${elf})
    endforeach ()
endif ()

set(FEATHEROS_SWIFTC "" CACHE FILEPATH "swiftc from a swift.org toolchain, for Swift programs")
set(FEATHEROS_SWIFT_SOURCE ${PROJECT_SOURCE_DIR}/deps/swift CACHE PATH
    "The Swift sources, patched, for the standard library, the concurrency runtime and Cxx")
set(FEATHEROS_STRING_PROCESSING_SOURCE
    ${PROJECT_SOURCE_DIR}/deps/swift-experimental-string-processing CACHE PATH
    "swift-experimental-string-processing's sources, for full Swift's regular expressions")
if (ARCH STREQUAL "x86_64")
    set(FEATHEROS_SWIFT_TARGET x86_64-unknown-none-elf)
else ()
    set(FEATHEROS_SWIFT_TARGET aarch64-none-none-elf)
endif ()
# The kernel leaves a red zone below the user stack pointer for signal frames, so Swift code may
# use it, unlike the C++ programs built with -mno-red-zone.
# Programs import the C library as the FeatherLibC module, described by src/libc/swift.
set(libc_source ${PROJECT_SOURCE_DIR}/src/libc)
# The optimization follows the C++ code's: -Onone -g for Debug, -O for Release. Programs compile
# in the FeatherSupport code they use, so only they need -g, which swiftc also cannot combine with
# -emit-module for ELF (it wraps the module into the same object).
if (CMAKE_BUILD_TYPE STREQUAL "Release")
    set(FEATHEROS_SWIFT_OPTIMIZATION -O)
else ()
    set(FEATHEROS_SWIFT_OPTIMIZATION -Onone)
    set(FEATHEROS_SWIFT_PROGRAM_DEBUG -g)
endif ()
set(FEATHEROS_SWIFT_FLAGS
    -target ${FEATHEROS_SWIFT_TARGET} -enable-experimental-feature Embedded -wmo
    ${FEATHEROS_SWIFT_OPTIMIZATION}
    -Xfrontend -disable-stack-protector
    -I ${libc_source}/swift -Xcc -I${libc_source}/include -Xcc -ffreestanding
    -module-cache-path ${CMAKE_CURRENT_BINARY_DIR}/swift/module-cache
)
# swiftc's dependency files name the module map but not the headers behind it. The list also
# gets the standard library module once it is built from source.
file(GLOB_RECURSE FEATHEROS_SWIFT_LIBC_FILES CONFIGURE_DEPENDS ${libc_source}/include/*.h)
list(APPEND FEATHEROS_SWIFT_LIBC_FILES ${libc_source}/swift/module.modulemap)
# Swift's C++ programs and the CxxStdlib overlay read FeatherOS's C++ library, its headers as the
# Clang module std; the concurrency runtime and the full runtime read the same headers.
set(libcxx_source ${PROJECT_SOURCE_DIR}/src/libcxx)
set(FEATHEROS_SWIFT_CXX_INCLUDES -Xcc -nostdinc++ -Xcc -isystem${libcxx_source}/include
    -I ${libcxx_source}/swift)
set(FEATHEROS_SWIFT_CXX_CLANG_FLAGS -Xcc -std=gnu++23 -Xcc -fno-exceptions -Xcc -fno-rtti)
file(GLOB FEATHEROS_CXX_HEADER_FILES CONFIGURE_DEPENDS ${libcxx_source}/include/*)
list(APPEND FEATHEROS_CXX_HEADER_FILES ${libcxx_source}/swift/module.modulemap)
file(GLOB FEATHEROS_SWIFT_CXX_HEADERS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.h
    ${CMAKE_CURRENT_SOURCE_DIR}/graphics/*.h ${CMAKE_CURRENT_SOURCE_DIR}/text/*.h)
list(APPEND FEATHEROS_SWIFT_CXX_HEADERS ${CMAKE_CURRENT_SOURCE_DIR}/swift_cxx/module.modulemap
    ${FEATHEROS_CXX_HEADER_FILES})
set(swift_usable FALSE)
if (FEATHEROS_SWIFTC)
    set(probe ${CMAKE_CURRENT_BINARY_DIR}/swift/probe.swift)
    file(WRITE ${probe} "print(\"probe\")\n")
    execute_process(
        COMMAND ${FEATHEROS_SWIFTC} ${FEATHEROS_SWIFT_FLAGS} -module-name probe -c ${probe}
            -o ${CMAKE_CURRENT_BINARY_DIR}/swift/probe.o
        WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/swift
        RESULT_VARIABLE probe_result
        OUTPUT_QUIET ERROR_VARIABLE probe_error
    )
    # String hashing and Characters need the toolchain's Unicode tables; the linker takes only the
    # parts a program uses.
    get_filename_component(swift_bin ${FEATHEROS_SWIFTC} DIRECTORY)
    set(swift_libraries ${swift_bin}/../lib/swift/embedded/${FEATHEROS_SWIFT_TARGET})
    set(FEATHEROS_SWIFT_UNICODE_TABLES ${swift_libraries}/libswiftUnicodeDataTables.a)
    if (NOT EXISTS ${FEATHEROS_SWIFT_UNICODE_TABLES})
        set(probe_result "no ${FEATHEROS_SWIFT_UNICODE_TABLES}")
    endif ()
    if (probe_result EQUAL 0)
        set(swift_usable TRUE)
    else ()
        message(WARNING "${FEATHEROS_SWIFTC} cannot build Embedded Swift for "
            "${FEATHEROS_SWIFT_TARGET} (${probe_result}), so the Swift programs are skipped\n"
            "${probe_error}")
    endif ()
else ()
    message(STATUS "No Swift toolchain found, so the Swift programs are skipped")
endif ()
if (swift_usable AND NOT (EXISTS ${FEATHEROS_SWIFT_SOURCE}/stdlib/public/core AND
        EXISTS ${FEATHEROS_STRING_PROCESSING_SOURCE}/Sources/_StringProcessing))
    set(swift_usable FALSE)
    message(STATUS "No Swift or string-processing sources in ${FEATHEROS_SWIFT_SOURCE} and "
        "${FEATHEROS_STRING_PROCESSING_SOURCE}, so the Swift programs are skipped")
endif ()
if (swift_usable)
    # The probe used the toolchain's standard library; everything else uses ours.
    add_subdirectory(swift_stdlib)
    list(APPEND FEATHEROS_SWIFT_FLAGS -I ${FEATHEROS_SWIFT_STDLIB_MODULE_DIRECTORY})
    list(APPEND FEATHEROS_SWIFT_LIBC_FILES ${FEATHEROS_SWIFT_STDLIB_MODULE})
    featheros_add_swift_support()
    foreach (entry ${FEATHEROS_SWIFT_PROGRAMS})
        featheros_add_swift_program(${entry})
    endforeach ()
    add_subdirectory(swift_concurrency)
    add_subdirectory(swift_cxx)
    foreach (entry ${FEATHEROS_SWIFT_CONCURRENCY_PROGRAMS})
        featheros_add_swift_program(${entry} CONCURRENCY)
    endforeach ()
    foreach (entry ${FEATHEROS_SWIFT_CXX_PROGRAMS})
        featheros_add_swift_program(${entry} CXX)
    endforeach ()
    add_subdirectory(swift_runtime)
    featheros_add_full_swift_support()
    foreach (entry ${FEATHEROS_SWIFT_FULL_PROGRAMS})
        featheros_add_full_swift_program(${entry})
    endforeach ()
    foreach (entry ${FEATHEROS_SWIFT_FULL_CXX_PROGRAMS})
        featheros_add_full_swift_program(${entry} CXX)
    endforeach ()
    # Macro plugins link the swift-syntax archives that ./build.sh swift-syntax builds.
    set(FEATHEROS_SWIFT_SYNTAX_OPTIMIZATION "$ENV{SWIFT_SYNTAX_OPT}")
    if (NOT FEATHEROS_SWIFT_SYNTAX_OPTIMIZATION)
        set(FEATHEROS_SWIFT_SYNTAX_OPTIMIZATION Onone)
    endif ()
    if (EXISTS ${CMAKE_BINARY_DIR}/swift-syntax/${FEATHEROS_SWIFT_SYNTAX_OPTIMIZATION}/stamp)
        foreach (entry ${FEATHEROS_SWIFT_PLUGIN_PROGRAMS})
            featheros_add_full_swift_program(${entry} SYNTAX)
        endforeach ()
    endif ()
endif ()

# The games and fontview open their Display in a window when they were not started on a console
# (D40); the file registers the backend from a static constructor, and names the program's window.
foreach (name featherfall wickdeep fontview)
    if (TARGET user_${name})
        target_sources(user_${name} PRIVATE desktop/client/window_display_register.cpp)
        target_compile_definitions(user_${name} PRIVATE FEATHEROS_DISPLAY_NAME="${name}")
    endif ()
endforeach ()
