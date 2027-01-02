cmake_minimum_required(VERSION 3.20)
project(FeatherOSUnitTests LANGUAGES C CXX)

include(CTest)

get_filename_component(FEATHEROS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

option(FEATHEROS_SANITIZERS "Build the unit tests with AddressSanitizer and UBSan" ON)
option(FEATHEROS_THREAD_SANITIZER "Build the unit tests with ThreadSanitizer, without ASan" OFF)
if (FEATHEROS_SANITIZERS AND FEATHEROS_THREAD_SANITIZER)
    message(FATAL_ERROR "FEATHEROS_SANITIZERS and FEATHEROS_THREAD_SANITIZER exclude each other")
endif ()
if (FEATHEROS_THREAD_SANITIZER)
    add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
    add_link_options(-fsanitize=thread)
endif ()
if (FEATHEROS_SANITIZERS)
    # Applied before Catch2 is added so it is instrumented too; a library built without ASan can
    # report false container overflows in std::string and std::vector shared with the tests.
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all
        -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif ()

include("${FEATHEROS_ROOT}/deps/cmake/Catch2.cmake")
featheros_fetch_catch2()

list(APPEND CMAKE_MODULE_PATH "${FEATHEROS_CATCH2_SOURCE_DIR}/extras")
include(Catch)

# The shared filesystem core builds its own library and tests, which leave with it at the split.
set(FEATHERDISK_CATCH2_TARGET Catch2::Catch2WithMain)
add_subdirectory("${FEATHEROS_ROOT}/src/fs/core" "${CMAKE_CURRENT_BINARY_DIR}/fs_core")

add_executable(featheros_unit_tests
    kernel/filesystem/access_enforcement_tests.cpp
    kernel/filesystem/access_rules_tests.cpp
    kernel/filesystem/boot_disk_tests.cpp
    kernel/filesystem/concurrency_tests.cpp
    kernel/filesystem/disk_volumes_tests.cpp
    kernel/filesystem/filesystem_tests.cpp
    kernel/filesystem/mount_table_tests.cpp
    kernel/filesystem/path_tests.cpp
    kernel/filesystem/symbolic_link_tests.cpp
    kernel/filesystem/resource_charge_tests.cpp
    kernel/filesystem/pin_tests.cpp
    kernel/filesystem/pipe_tests.cpp
    kernel/filesystem/recording_driver.cpp
    kernel/filesystem/recording_driver_tests.cpp
    kernel/filesystem/virtual_files_tests.cpp
    kernel/audio/audio_tests.cpp
    kernel/elf/elf_loader_tests.cpp
    kernel/virtio/virtqueue_tests.cpp
    kernel/entropy/entropy_tests.cpp
    kernel/framebuffer/framebuffer_tests.cpp
    kernel/framebuffer/graphics_mode_tests.cpp
    kernel/input/input_tests.cpp
    repro/process_lifetime_repro_tests.cpp
    repro/wakeups_repro_tests.cpp
    repro/arch_entry_repro_tests.cpp
    repro/vfs_proc_repro_tests.cpp
    repro/usb_repro_tests.cpp
    repro/block_repro_tests.cpp
    repro/network_repro_tests.cpp
    kernel/network/address_tests.cpp
    kernel/network/arp_tests.cpp
    kernel/network/checksum_tests.cpp
    kernel/network/e1000e_tests.cpp
    kernel/network/e1000e_debug_tests.cpp
    kernel/network/ethernet_tests.cpp
    kernel/network/icmp_tests.cpp
    kernel/network/icmpv6_tests.cpp
    kernel/network/ipv4_tests.cpp
    kernel/network/ipv6_tests.cpp
    kernel/network/name_servers_tests.cpp
    kernel/network/neighbor_cache_tests.cpp
    kernel/network/socket_tests.cpp
    kernel/network/tcp_connection_tests.cpp
    kernel/network/tcp_socket_tests.cpp
    kernel/network/tcp_tests.cpp
    kernel/network/udp_tests.cpp
    kernel/pci/msi_tests.cpp
    kernel/pci/pci_device_tree_tests.cpp
    kernel/pci/pci_tests.cpp
    kernel/process/futex_tests.cpp
    kernel/storage/ahci_fis_tests.cpp
    kernel/storage/ahci_hba_tests.cpp
    kernel/storage/ahci_port_tests.cpp
    kernel/storage/ahci_recovery_tests.cpp
    kernel/storage/ata_identify_tests.cpp
    kernel/storage/controllers_tests.cpp
    kernel/storage/completion_deadline_tests.cpp
    kernel/storage/disk_tests.cpp
    kernel/storage/model_disk.cpp
    kernel/storage/fake_ahci.cpp
    kernel/storage/fake_nvme.cpp
    kernel/storage/model_disk_tests.cpp
    kernel/storage/nvme_command_tests.cpp
    kernel/storage/nvme_controller_tests.cpp
    kernel/storage/nvme_identify_tests.cpp
    kernel/storage/nvme_recovery_tests.cpp
    kernel/storage/page_cache_tests.cpp
    kernel/storage/storage_rig_tests.cpp
    kernel/storage/virtio_disk_tests.cpp
    kernel/storage/write_policy_tests.cpp
    kernel/usb/bot_tests.cpp
    kernel/usb/bulk_tests.cpp
    kernel/usb/context_tests.cpp
    kernel/usb/controller_tests.cpp
    kernel/usb/descriptor_tests.cpp
    kernel/usb/device_tests.cpp
    kernel/usb/fake_device.cpp
    kernel/usb/fake_hardware.cpp
    kernel/usb/fake_xhci.cpp
    kernel/usb/hid_driver_tests.cpp
    kernel/usb/hid_keyboard_tests.cpp
    kernel/usb/hid_report_tests.cpp
    kernel/usb/hub_tests.cpp
    kernel/usb/ring_tests.cpp
    kernel/usb/recording_host.cpp
    kernel/usb/scsi_tests.cpp
    kernel/usb/service_tests.cpp
    kernel/usb/storage_driver_tests.cpp
    kernel/accounts_tests.cpp
    kernel/security/access_tests.cpp
    kernel/security/derive_tests.cpp
    kernel/security/files_source_tests.cpp
    kernel/security/rights_tests.cpp
    kernel/security/set_id_spawn_tests.cpp
    kernel/security/set_id_tests.cpp
    kernel/security/signal_tests.cpp
    kernel/security/trace_tests.cpp
    kernel/security/spawn_request_tests.cpp
    kernel/security/view_tests.cpp
    kernel/sync/volume_mutex_tests.cpp
    kernel/support/physical_memory.cpp
    support/network_stubs.cpp
    support/page_cache_host.cpp
    support/scheduler_stubs.cpp
    support/terminal_device.cpp
    support/legacy_term.cpp
    user/debugger_tests.cpp
    user/dwarf_tests.cpp
    user/profile_report_tests.cpp
    user/formatter_tests.cpp
    user/power_button_tests.cpp
    user/probe_protocol_tests.cpp
    user/vt/vt_bounds_tests.cpp
    user/vt/vt_differential_tests.cpp
    user/vt/vt_fixture_tests.cpp
    user/vt/vt_fuzz_tests.cpp
    user/vt/vt_history_tests.cpp
    user/vt/vt_keys_tests.cpp
    user/vt/vt_paste_tests.cpp
    user/vt/vt_screen_tests.cpp
    kernel/input/keyboard_tests.cpp
    kernel/input/pointer_tests.cpp
    kernel/ipc/local_socket_tests.cpp
    kernel/backtrace_tests.cpp
    kernel/crash_log_tests.cpp
    kernel/boot_options_tests.cpp
    kernel/display/display_tests.cpp
    kernel/display/presenter_tests.cpp
    kernel/display/virtio_gpu_tests.cpp
    kernel/display/ramfb_tests.cpp
    kernel/firmware/fake_fw_cfg.cpp
    kernel/firmware/fw_cfg_tests.cpp
    kernel/memory/device_tree_tests.cpp
    kernel/input/i8042_tests.cpp
    kernel/input/synaptics_tests.cpp
    kernel/kernel_test/kernel_test_mode_tests.cpp
    kernel/klogger/klogger_tests.cpp
    kernel/klogger/log_ring_tests.cpp
    kernel/memory/dma_tests.cpp
    kernel/memory/paging_tests.cpp
    kernel/arch/acpi_tables_tests.cpp
    kernel/arch/acpi_wake_tests.cpp
    kernel/arch/embedded_controller_tests.cpp
    kernel/arch/local_apic_tests.cpp
    kernel/arch/timer_calibration_tests.cpp
    kernel/memory/kernel_stack_tests.cpp
    kernel/memory/memory_map_tests.cpp
    kernel/memory/memory_object_tests.cpp
    kernel/memory/regions_tests.cpp
    kernel/memory/user_copy_tests.cpp
    kernel/memory/user_mappings_tests.cpp
    kernel/process/calculator_tests.cpp
    kernel/process/command_line_tests.cpp
    kernel/process/dhcp_lease_tests.cpp
    kernel/process/dhcp_message_tests.cpp
    kernel/process/git_remote_tests.cpp
    kernel/process/http_message_tests.cpp
    user/tls/clock_gate_tests.cpp
    kernel/process/transfer_rate_tests.cpp
    kernel/process/line_editor_tests.cpp
    kernel/process/ntp_message_tests.cpp
    kernel/process/text_tools_tests.cpp
    kernel/process/tool_launcher_tests.cpp
    kernel/process/swiftc_plan_tests.cpp
    kernel/process/link_shim_tests.cpp
    kernel/process/compile_split_tests.cpp
    kernel/process/thread_local_storage_tests.cpp
    kernel/process/thread_stacks_tests.cpp
    kernel/process/vi_editor_tests.cpp
    kernel/process/init_config_tests.cpp
    kernel/process/init_control_tests.cpp
    kernel/process/process_arguments_tests.cpp
    kernel/process/process_accounts_source_tests.cpp
    kernel/process/process_table_tests.cpp
    kernel/process/signals_tests.cpp
    kernel/splash/log_view_tests.cpp
    kernel/splash/player_tests.cpp
    kernel/syscall/syscall_tests.cpp
    kernel/terminal/pseudo_terminal_tests.cpp
    kernel/terminal/switch_hold_tests.cpp
    kernel/terminal/terminal_tests.cpp
    kernel/time/calendar_tests.cpp
    kernel/time/monotonic_tests.cpp
    kernel/time/wall_clock_tests.cpp
    kernel/string/copy_forward_tests.cpp
    kernel/string/format_tests.cpp
    support/device_tree_builder.cpp
    support/font_builder.cpp
    support/outline_builder.cpp
    user/apps/files_copy_tests.cpp
    user/apps/files_format_tests.cpp
    user/apps/files_info_tests.cpp
    user/apps/files_model_tests.cpp
    user/apps/files_operations_tests.cpp
    user/apps/files_move_tests.cpp
    user/apps/files_open_tests.cpp
    user/apps/files_preferences_tests.cpp
    user/apps/files_real_tests.cpp
    user/apps/files_transfer_ui_tests.cpp
    user/apps/files_view_tests.cpp
    user/apps/calc_view_tests.cpp
    user/apps/keypad_tests.cpp
    user/apps/notes_markdown_tests.cpp
    user/apps/notes_model_tests.cpp
    user/apps/viewer_load_tests.cpp
    user/apps/viewer_model_tests.cpp
    user/apps/code_tests.cpp
    user/apps/code_tree_tests.cpp
    user/apps/docs_book_tests.cpp
    user/apps/docs_library_tests.cpp
    user/apps/notes_view_tests.cpp
    user/apps/ntp_tests.cpp
    user/apps/settings_facts_tests.cpp
    user/zone_list_tests.cpp
    user/apps/settings_model_tests.cpp
    user/apps/settings_privacy_tests.cpp
    user/apps/settings_system_rows_tests.cpp
    user/apps/settings_view_tests.cpp
    user/apps/sysconf_files_tests.cpp
    user/apps/tasks_end_tests.cpp
    user/apps/tasks_model_tests.cpp
    user/apps/tasks_sampler_tests.cpp
    user/apps/tasks_samples_tests.cpp
    user/apps/tasks_view_tests.cpp
    user/desktop/panes_tests.cpp
    user/auth_accounts_tests.cpp
    user/auth_backoff_tests.cpp
    user/auth_elevate_tests.cpp
    user/auth_first_accounts_tests.cpp
    user/auth_hash_tests.cpp
    user/tools/tools_tests.cpp
    user/auth_job_tests.cpp
    user/auth_login_tests.cpp
    user/auth_migration_tests.cpp
    user/auth_new_user_tests.cpp
    user/auth_shadow_file_tests.cpp
    user/auth_shadow_tests.cpp
    user/auth_ticket_tests.cpp
    user/auth_vector_tests.cpp
    user/auth_verifier_tests.cpp
    user/auth_test_disk_tests.cpp
    user/security_names_tests.cpp
    user/file_copy_tests.cpp
    user/sh_interpreter_tests.cpp
    user/sh_syntax_tests.cpp
    user/sh_words_tests.cpp
    user/file_mode_tests.cpp
    support/picture_dump.cpp
    user/font_data_tests.cpp
    user/font_tests.cpp
    user/apps/terminal/terminal_grid_tests.cpp
    user/apps/terminal/terminal_session_tests.cpp
    user/art_tests.cpp
    user/boot_picture/frame_file_tests.cpp
    user/boot_picture/painter_tests.cpp
    user/card_tests.cpp
    user/desktop/bar_tests.cpp
    user/desktop/calendar_tests.cpp
    user/desktop/bar_menus_tests.cpp
    user/desktop/dialogs_tests.cpp
    user/desktop/capture_overlay_tests.cpp
    user/desktop/client_tests.cpp
    user/desktop/window_display_tests.cpp
    user/desktop/clipboard_tests.cpp
    user/desktop/drag_tests.cpp
    user/desktop/clock_tests.cpp
    user/desktop/cursor_tests.cpp
    user/desktop/decoration_tests.cpp
    user/desktop/desk_tests.cpp
    user/desktop/dock_tests.cpp
    user/desktop/dock_view_tests.cpp
    user/desktop/pacer_tests.cpp
    user/desktop/effects_tests.cpp
    user/desktop/feather_lists_tests.cpp
    user/desktop/feather_tests.cpp
    user/desktop/icons_tests.cpp
    user/desktop/drops_tests.cpp
    user/desktop/frame_menu_tests.cpp
    user/desktop/frame_stats_tests.cpp
    user/desktop/log_budget_tests.cpp
    user/desktop/overview_tests.cpp
    user/desktop/notices_tests.cpp
    user/desktop/disk_watch_tests.cpp
    user/desktop/notice_view_tests.cpp
    user/desktop/placement_tests.cpp
    user/desktop/quill_tests.cpp
    user/desktop/quill_view_tests.cpp
    user/desktop/scene_tests.cpp
    user/desktop/veil_tests.cpp
    user/desktop/removable_tests.cpp
    user/desktop/round_time_tests.cpp
    user/desktop/idle_lock_tests.cpp
    user/desktop/injector_tests.cpp
    user/desktop/start_role_tests.cpp
    user/desktop/seat_tests.cpp
    user/desktop/server_tests.cpp
    user/desktop/mode_switch_tests.cpp
    user/desktop/settings_tests.cpp
    user/desktop/session_accounts_tests.cpp
    user/desktop/autologin_tests.cpp
    user/desktop/session_config_tests.cpp
    user/desktop/settings_relay_tests.cpp
    user/desktop/access_relay_tests.cpp
    user/desktop/access_client_tests.cpp
    user/desktop/access_reader_tests.cpp
    user/desktop/shell_app_tests.cpp
    user/desktop/session_server_tests.cpp
    user/desktop/console_keeper_tests.cpp
    user/desktop/greeter_link_tests.cpp
    user/desktop/greeter_tests.cpp
    user/desktop/session_state_tests.cpp
    user/desktop/session_tests.cpp
    user/desktop/grant_store_tests.cpp
    user/desktop/shell_link_tests.cpp
    user/desktop/tasks_link_tests.cpp
    user/desktop/stage_tests.cpp
    user/desktop/supervisor_tests.cpp
    user/desktop/switcher_tests.cpp
    user/desktop/thumbnails_tests.cpp
    user/desktop/transport_tests.cpp
    user/desktop/trash_tests.cpp
    user/desktop/wire_tests.cpp
    user/desktop/wm_animation_tests.cpp
    user/desktop/wm_geometry_tests.cpp
    user/desktop/wm_manager_tests.cpp
    user/desktop/wm_resize_tests.cpp
    user/desktop/wm_menu_tests.cpp
    user/desktop/wm_shortcuts_tests.cpp
    user/ui/admin_tests.cpp
    user/ui/animation_tests.cpp
    user/ui/contrast_tests.cpp
    user/ui/controls_tests.cpp
    user/ui/dialog_tests.cpp
    user/ui/document_tests.cpp
    user/ui/error_text_tests.cpp
    user/ui/file_dialog_tests.cpp
    user/ui/file_list_tests.cpp
    user/ui/event_tests.cpp
    user/ui/fonts_tests.cpp
    user/ui/gallery_tests.cpp
    user/ui/hub_tests.cpp
    user/keymap/keymap_tests.cpp
    user/ui/keymap_tests.cpp
    user/ui/layout_tests.cpp
    user/ui/drag_tests.cpp
    user/ui/list_tests.cpp
    user/ui/combo_box_tests.cpp
    user/ui/menu_tests.cpp
    user/ui/navigation_stack_tests.cpp
    user/ui/bar_tests.cpp
    user/ui/paint_tests.cpp
    user/ui/scroll_tests.cpp
    user/ui/semantic_tests.cpp
    user/ui/sparkline_tests.cpp
    user/ui/tab_view_tests.cpp
    user/ui/table_tests.cpp
    user/ui/text_area_tests.cpp
    user/ui/text_buffer_tests.cpp
    user/ui/text_input_tests.cpp
    user/ui/text_field_tests.cpp
    user/ui/window_host_tests.cpp
    scene/bridge.cpp
    scene/bar_switch_tests.cpp
    scene/calculator_scene_tests.cpp
    scene/code_layout_scene_tests.cpp
    scene/tasks_scene_tests.cpp
    scene/viewer_scene_tests.cpp
    scene/zone_tests.cpp
    scene/capture_tests.cpp
    scene/screenshot_keys_tests.cpp
    scene/diff.cpp
    scene/access_reader_tests.cpp
    scene/elements_twin_tests.cpp
    scene/golden.cpp
    scene/golden_tests.cpp
    scene/clock_popover_tests.cpp
    scene/desk_icons_tests.cpp
    scene/feather_popover_tests.cpp
    scene/dock_position_tests.cpp
    scene/guest_tests.cpp
    scene/picture.cpp
    scene/picture_tests.cpp
    scene/scene.cpp
    scene/scene_tests.cpp
    scene/shell_fixture.cpp
    scene/shell_tests.cpp
    uitest/commands_tests.cpp
    uitest/finder_tests.cpp
    uitest/guest_backend_tests.cpp
    user/blend_tests.cpp
    user/canvas_tests.cpp
    user/shape_tests.cpp
    user/nine_slice_tests.cpp
    user/outlines_tests.cpp
    user/portal_tests.cpp
    user/outline_renderer_tests.cpp
    user/graphics/deflate_tests.cpp
    user/graphics/png_tests.cpp
    user/graphics_tests.cpp
    user/image/bmp_decode_tests.cpp
    user/image/hostile_tests.cpp
    user/image/inflate_tests.cpp
    user/image/jpeg_decode_tests.cpp
    user/image/png_decode_tests.cpp
    user/screenshot/note_tests.cpp
    user/screenshot/run_tests.cpp
    user/screenshot/saver_tests.cpp
    user/hardware_report_tests.cpp
    user/init_query_tests.cpp
    user/service_tests.cpp
    user/region_tests.cpp
    user/tile_sheet_tests.cpp
    user/tokens_tests.cpp
    user/text/flow_tests.cpp
    user/text/layout_tests.cpp
    user/text/segment_tests.cpp
    user/text/shape_tests.cpp
    user/text/text_support.cpp
    user/editor/document_tests.cpp
    user/editor/code_view_tests.cpp
    user/editor/lexer_tests.cpp
    user/editor/search_tests.cpp
    user/editor/diagnostics_tests.cpp
    user/editor/build_session_tests.cpp
    user/editor/build_timing_tests.cpp
    user/editor/build_history_tests.cpp
    user/editor/debug_session_tests.cpp
    user/editor/value_tree_tests.cpp
    user/editor/project_root_tests.cpp
    user/editor/checker_tests.cpp
    user/editor/project_search_tests.cpp
    user/editor/git_status_tests.cpp
    user/editor/bookmarks_tests.cpp
    user/editor/workspace_tests.cpp
    user/editor/background_command_tests.cpp
    user/editor/commands_tests.cpp
    user/editor/highlight_tests.cpp
    user/editor/lsp_tests.cpp
    user/lsp/clang_flags_tests.cpp
    user/lsp/clangd_service_tests.cpp
    user/lsp/diagnostic_map_tests.cpp
    user/swiftdiag/swift_tokens_tests.cpp
    user/swiftdiag/swift_index_tests.cpp
    user/swiftdiag/swift_diagnostics_tests.cpp
    user/swiftdiag/swift_check_tests.cpp
    user/utf8_tests.cpp
    user/wickdeep_art_tests.cpp
    libc/address_text_tests.cpp
    libc/local_address_tests.cpp
    libc/message_control_tests.cpp
    libc/copy_bytes_tests.cpp
    libc/string_scan_tests.cpp
    libc/directory_stream_tests.cpp
    libc/dns_message_tests.cpp
    libc/environment_table_tests.cpp
    libc/file_mode_tests.cpp
    libc/vector_io_tests.cpp
    libc/locale_data_tests.cpp
    libc/float_parse_tests.cpp
    libc/fsstat_table_tests.cpp
    libc/heap_allocator_tests.cpp
    libc/heap_sort_tests.cpp
    libc/rwlock_state_tests.cpp
    libc/clock_ticks_tests.cpp
    libc/temporary_name_tests.cpp
    libc/alloc_limits_tests.cpp
    libc/hosts_file_tests.cpp
    libc/identity_tests.cpp
    libc/integer_parse_tests.cpp
    libc/math_tests.cpp
    libc/printf_tests.cpp
    libc/regex_tests.cpp
    libc/path_name_tests.cpp
    libc/resolv_conf_tests.cpp
    libc/scanf_tests.cpp
    libc/spawn_request_tests.cpp
    libc/time_format_tests.cpp
    libc/tz_tests.cpp
    libc/unicode_conversion_tests.cpp
    libc/wide_division_tests.cpp
    libc/bit_count_tests.cpp
    libcxx/algorithm_tests.cpp
    libcxx/array_span_tests.cpp
    libcxx/atomic_tests.cpp
    libcxx/bitset_adaptor_tests.cpp
    libcxx/charconv_tests.cpp
    libcxx/chrono_format_tests.cpp
    libcxx/chrono_tests.cpp
    libcxx/cmath_exception_tests.cpp
    libcxx/deque_tests.cpp
    libcxx/eh_type_name_tests.cpp
    libcxx/expected_tests.cpp
    libcxx/format_range_tests.cpp
    libcxx/format_tests.cpp
    libcxx/functional_tests.cpp
    libcxx/iterator_functional_tests.cpp
    libcxx/limits_bit_tests.cpp
    libcxx/list_random_tests.cpp
    libcxx/map_set_tests.cpp
    libcxx/memory_tests.cpp
    libcxx/numeric_tests.cpp
    libcxx/optional_tests.cpp
    libcxx/string_tests.cpp
    libcxx/string_view_tests.cpp
    libcxx/thread_tests.cpp
    libcxx/ranges_tests.cpp
    libcxx/regex_tests.cpp
    libcxx/filesystem_tests.cpp
    libcxx/future_tests.cpp
    libcxx/tuple_tests.cpp
    libcxx/type_traits_tests.cpp
    libcxx/unordered_tests.cpp
    libcxx/utility_tests.cpp
    libcxx/variant_tests.cpp
    libcxx/vector_tests.cpp
    libcxx/wait_tests.cpp
    libcxx/host_futex.cpp
    "${FEATHEROS_ROOT}/src/kernel/filesystem/core_driver.cpp"
    "${FEATHEROS_ROOT}/src/kernel/filesystem/path.cpp"
    "${FEATHEROS_ROOT}/src/kernel/filesystem/path_walk.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/cache_sizing.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/completion_deadline.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/core_block_device.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/disk.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/ahci/fis.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/ahci/hba.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/ahci/port.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/ahci/register_wait.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/ata/identify.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/nvme/command.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/nvme/controller.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/nvme/identify.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/nvme/namespace.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/nvme/queue.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/page_cache.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/probe_wait.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/virtio_disk.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/worker.cpp"
    "${FEATHEROS_ROOT}/src/kernel/storage/write_policy.cpp"
    "${FEATHEROS_ROOT}/src/kernel/filesystem/initramfs.cpp"
    "${FEATHEROS_ROOT}/src/kernel/filesystem/devices.cpp"
    "${FEATHEROS_ROOT}/src/kernel/filesystem/procfs.cpp"
    "${FEATHEROS_ROOT}/src/kernel/filesystem/tmpfs.cpp"
    "${FEATHEROS_ROOT}/src/kernel/filesystem/drivers.cpp"
    "${FEATHEROS_ROOT}/src/kernel/filesystem/filesystem.cpp"
    "${FEATHEROS_ROOT}/src/kernel/filesystem/mount_table.cpp"
    "${FEATHEROS_ROOT}/src/kernel/filesystem/type_registry.cpp"
    "${FEATHEROS_ROOT}/src/kernel/filesystem/vfs.cpp"
    "${FEATHEROS_ROOT}/src/kernel/elf/elf_loader.cpp"
    "${FEATHEROS_ROOT}/src/kernel/framebuffer/console_font.c"
    "${FEATHEROS_ROOT}/src/kernel/framebuffer/framebuffer.cpp"
    "${FEATHEROS_ROOT}/src/kernel/framebuffer/graphics_mode.cpp"
    "${FEATHEROS_ROOT}/src/kernel/framebuffer/term.cpp"
    "${FEATHEROS_ROOT}/src/kernel/input/input.cpp"
    "${FEATHEROS_ROOT}/src/kernel/input/keyboard.cpp"
    "${FEATHEROS_ROOT}/src/kernel/input/pointer.cpp"
    "${FEATHEROS_ROOT}/src/kernel/boot_options.cpp"
    "${FEATHEROS_ROOT}/src/kernel/kernel_test_mode.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/address.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/arp.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/checksum.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/e1000e/controller.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/e1000e/debug_request.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/e1000e/rings.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/ethernet.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/icmp.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/icmpv6.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/ipv4.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/ipv6.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/name_servers.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/neighbor_cache.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/socket.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/tcp.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/tcp_connection.cpp"
    "${FEATHEROS_ROOT}/src/kernel/network/udp.cpp"
    "${FEATHEROS_ROOT}/src/libc/address_text.cpp"
    "${FEATHEROS_ROOT}/src/libc/local_address.cpp"
    "${FEATHEROS_ROOT}/src/libc/message_control.cpp"
    "${FEATHEROS_ROOT}/src/libc/big_integer.cpp"
    "${FEATHEROS_ROOT}/src/libc/dns_message.cpp"
    "${FEATHEROS_ROOT}/src/libc/environment_table.cpp"
    "${FEATHEROS_ROOT}/src/libc/file_mode.cpp"
    "${FEATHEROS_ROOT}/src/libc/vector_io.cpp"
    "${FEATHEROS_ROOT}/src/libc/locale_data.cpp"
    "${FEATHEROS_ROOT}/src/libc/temporary_name.cpp"
    "${FEATHEROS_ROOT}/src/libc/alloc_limits.cpp"
    "${FEATHEROS_ROOT}/src/libc/fsstat_table.cpp"
    "${FEATHEROS_ROOT}/src/libc/copy_bytes.cpp"
    "${FEATHEROS_ROOT}/src/libc/string_scan.cpp"
    "${FEATHEROS_ROOT}/src/libc/directory_stream.cpp"
    "${FEATHEROS_ROOT}/src/libc/float_bits.cpp"
    "${FEATHEROS_ROOT}/src/libc/float_format.cpp"
    "${FEATHEROS_ROOT}/src/libc/float_parse.cpp"
    "${FEATHEROS_ROOT}/src/libc/format.cpp"
    "${FEATHEROS_ROOT}/src/libc/heap_allocator.cpp"
    "${FEATHEROS_ROOT}/src/libc/heap_sort.cpp"
    "${FEATHEROS_ROOT}/src/libc/rwlock_state.cpp"
    "${FEATHEROS_ROOT}/src/libc/clock_ticks.cpp"
    "${FEATHEROS_ROOT}/src/libc/hosts_file.cpp"
    "${FEATHEROS_ROOT}/src/libc/identity.cpp"
    "${FEATHEROS_ROOT}/src/libc/math_functions.cpp"
    "${FEATHEROS_ROOT}/src/libc/path_name.cpp"
    "${FEATHEROS_ROOT}/src/libc/regex_engine.cpp"
    "${FEATHEROS_ROOT}/src/libc/resolv_conf.cpp"
    "${FEATHEROS_ROOT}/src/libc/scan.cpp"
    "${FEATHEROS_ROOT}/src/libc/spawn_request.cpp"
    "${FEATHEROS_ROOT}/src/libc/time_format.cpp"
    "${FEATHEROS_ROOT}/src/libc/tz.cpp"
    "${FEATHEROS_ROOT}/src/libc/unicode_conversion.cpp"
    "${FEATHEROS_ROOT}/src/libc/wide_division.cpp"
    "${FEATHEROS_ROOT}/src/libc/bit_count.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/atomic_wait.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/charconv.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/chrono.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/chrono_format.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/condition_variable.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/exception.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/filesystem.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/regex.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/system_error.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/eh/type_name.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/format.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/mutex.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/print.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/stop_token.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/string.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/thread.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/tree.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/copy.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/delete_now.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/folder_watch.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/format.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/host_files.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/model.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/open_with.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/operations.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/places.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/preferences.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/properties.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/transfer_ui.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/files/view.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/calc/app.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/calc/keypad.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/calc/view.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/notes/markdown.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/docs/book.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/docs/library.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/docs/samples.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/docs/rich_text.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/docs/view.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/code/model.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/code/windows.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/code/tree.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/code/tree_view.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/code/debug_panel.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/code/view.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/notes/model.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/notes/view.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/viewer/app.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/viewer/host_source.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/viewer/load.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/viewer/model.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/viewer/view.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/settings/facts.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/settings/model.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/settings/privacy.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/settings/system_rows.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/settings/view.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/tasks/app.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/tasks/end_task.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/tasks/feed.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/tasks/model.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/tasks/sampler.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/tasks/samples.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/tasks/services.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/tasks/system.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/tasks/view.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/terminal/app.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/terminal/emulator.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/terminal/grid_view.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/terminal/palette.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/terminal/pane.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/terminal/session.cpp"
    "${FEATHEROS_ROOT}/src/user/boot_picture/frame_file.cpp"
    "${FEATHEROS_ROOT}/src/user/boot_picture/layout.cpp"
    "${FEATHEROS_ROOT}/src/user/boot_picture/painter.cpp"
    "${FEATHEROS_ROOT}/src/user/calculator.cpp"
    "${FEATHEROS_ROOT}/src/user/calendar.cpp"
    "${FEATHEROS_ROOT}/src/user/command_line.cpp"
    "${FEATHEROS_ROOT}/src/user/sh/builtins.cpp"
    "${FEATHEROS_ROOT}/src/user/sh/interpreter.cpp"
    "${FEATHEROS_ROOT}/src/user/sh/syntax.cpp"
    "${FEATHEROS_ROOT}/src/user/sh/test_command.cpp"
    "${FEATHEROS_ROOT}/src/user/sh/words.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/client/access_provider.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/client/access_reader.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/client/connection.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/client/layer.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/client/popup.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/client/shell.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/client/static_tree.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/client/test_pattern.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/client/window.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/client/window_display.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/access_relay.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/clipboard.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/drag.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/drag_image.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/settings_relay.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/clock.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/cursor.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/curtain.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/decoration.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/desk.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/effects.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/frame_menu.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/overview_view.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/scene_file.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/frame_stats.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/injector.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/log_budget.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/pacer.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/time_policy.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/capture_policy.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/start_role.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/round.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/idle_lock.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/seat.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/server.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/server_access.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/server_time.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/server_display.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/mode_switch.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/server_guard.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/server_inject.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/server_capture.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/server_drag.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/shell_link.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/tasks_link.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/stage.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/veil.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/switcher_view.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/thumbnails.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/transport.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/greeter/model.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/greeter/shake.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/greeter/view.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/placement.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/scene/scene.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/portal/drops.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/portal/full_access.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/portal/grants.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/accounts.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/console_keeper.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/control.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/control_reader.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/directory_source.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/frame.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/gate.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/greeter_link.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/greeter_wire.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/grant_store.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/launch_plan.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/password_feed.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/registry.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/removable.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/lock.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/autologin.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/session_config.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/roles.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/session_client.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/session_server.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/session_state.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/session_wire.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/supervisor.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/bar_controller.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/bar_menus.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/bar_model.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/bar_tracking.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/capture_overlay.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/dialogs.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/bar_view.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/commands.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/disk_watch.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/dock_model.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/dock_view.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/feather_lists.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/feather_model.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/icons_view.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/feather_popover.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/settings/panes.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/notices.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/calendar.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/customize.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/popover.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/quill_state.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/quill_view.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/results.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/score.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/settings.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/shell_app.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/drops.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/status.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/toast_layer.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/trash_state.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/trash/system_files.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/trash/trash.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/access_messages.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/clipboard_messages.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/drag_messages.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/time_messages.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/display_messages.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/capture_messages.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/inject_messages.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/decoder.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/descriptor_slot.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/encoder.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/glyphs.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/messages.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/shell_messages.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wm/animation.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wm/geometry.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wm/manager.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wm/menu.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wm/overview.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wm/resize.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wm/shortcuts.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wm/switcher.cpp"
    "${FEATHEROS_ROOT}/src/user/dhcp_lease.cpp"
    "${FEATHEROS_ROOT}/src/user/dhcp_message.cpp"
    "${FEATHEROS_ROOT}/src/user/admin_actions.cpp"
    "${FEATHEROS_ROOT}/src/user/zone_list.cpp"
    "${FEATHEROS_ROOT}/src/user/debug/debugger.cpp"
    "${FEATHEROS_ROOT}/src/user/debug/debugger_source.cpp"
    "${FEATHEROS_ROOT}/src/user/debug/debugger_threads.cpp"
    "${FEATHEROS_ROOT}/src/user/debug/debugger_values.cpp"
    "${FEATHEROS_ROOT}/src/user/debug/value_formatters.cpp"
    "${FEATHEROS_ROOT}/src/user/debug/dwarf.cpp"
    "${FEATHEROS_ROOT}/src/user/debug/swift_reflection.cpp"
    "${FEATHEROS_ROOT}/src/user/debug/elf_symbols.cpp"
    "${FEATHEROS_ROOT}/src/user/profile_report.cpp"
    "${FEATHEROS_ROOT}/src/user/debug/expression.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/account_files.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/accounts.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/attempts.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/backoff.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/elevate.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/first_accounts.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/held_file.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/job.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/login.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/migration.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/new_user.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/sha256.cpp"
    "${FEATHEROS_ROOT}/src/user/power_button.cpp"
    "${FEATHEROS_ROOT}/src/user/probe_protocol.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/shadow.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/shadow_file.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/ticket.cpp"
    "${FEATHEROS_ROOT}/src/user/auth/verifier.cpp"
    "${FEATHEROS_ROOT}/src/user/file_copy.cpp"
    "${FEATHEROS_ROOT}/src/user/file_mode.cpp"
    "${FEATHEROS_ROOT}/src/user/gfx_check.cpp"
    "${FEATHEROS_ROOT}/src/user/screenshot/note.cpp"
    "${FEATHEROS_ROOT}/src/user/screenshot/run.cpp"
    "${FEATHEROS_ROOT}/src/user/screenshot/saver.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/canvas.cpp"
    "${FEATHEROS_ROOT}/src/user/hardware_report.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/corner_mask.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/deflate.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/dirty_region.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/display.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/font.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/font_console.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/mask.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/nine_slice.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/outline_cache.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/outline_renderer.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/outlines.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/png.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/region.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/surface.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/tile_sheet.cpp"
    "${FEATHEROS_ROOT}/src/user/git_pktline.cpp"
    "${FEATHEROS_ROOT}/src/user/git_remote_support.cpp"
    "${FEATHEROS_ROOT}/src/user/http_message.cpp"
    "${FEATHEROS_ROOT}/src/user/tls/clock_gate.cpp"
    "${FEATHEROS_ROOT}/src/user/transfer_rate.cpp"
    "${FEATHEROS_ROOT}/src/user/image/bmp_decode.cpp"
    "${FEATHEROS_ROOT}/src/user/image/image.cpp"
    "${FEATHEROS_ROOT}/src/user/image/inflate.cpp"
    "${FEATHEROS_ROOT}/src/user/image/jpeg_decode.cpp"
    "${FEATHEROS_ROOT}/src/user/image/pixels.cpp"
    "${FEATHEROS_ROOT}/src/user/image/png_decode.cpp"
    "${FEATHEROS_ROOT}/src/user/image/reader.cpp"
    "${FEATHEROS_ROOT}/src/user/init_config.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/document.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/lexer.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/search.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/diagnostics.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/builder.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/project_root.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/process_run.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/build_session.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/build_timing.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/build_history.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/debug_session.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/value_tree.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/background_command.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/checker.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/project_search.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/git_status.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/bookmarks.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/workspace.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/commands.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/highlight.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/lsp/json.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/lsp/json_rpc.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/lsp/lsp_process.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/lsp/lsp_client.cpp"
    "${FEATHEROS_ROOT}/src/user/editor/lsp/lsp_session.cpp"
    "${FEATHEROS_ROOT}/src/user/lsp/clang_flags.cpp"
    "${FEATHEROS_ROOT}/src/user/lsp/clangd_service.cpp"
    "${FEATHEROS_ROOT}/src/user/lsp/diagnostic_map.cpp"
    "${FEATHEROS_ROOT}/src/user/swiftdiag/swift_tokens.cpp"
    "${FEATHEROS_ROOT}/src/user/swiftdiag/swift_symbols.cpp"
    "${FEATHEROS_ROOT}/src/user/swiftdiag/swift_index.cpp"
    "${FEATHEROS_ROOT}/src/user/swiftdiag/swift_diagnostics.cpp"
    "${FEATHEROS_ROOT}/src/user/swiftdiag/swift_check.cpp"
    "${FEATHEROS_ROOT}/src/user/swiftdiag/swift_check_process.cpp"
    "${FEATHEROS_ROOT}/src/user/init_control.cpp"
    "${FEATHEROS_ROOT}/src/user/init_query.cpp"
    "${FEATHEROS_ROOT}/src/user/sysconf_files.cpp"
    "${FEATHEROS_ROOT}/src/user/security_names.cpp"
    "${FEATHEROS_ROOT}/src/user/key_decoder.cpp"
    "${FEATHEROS_ROOT}/src/user/line_editor.cpp"
    "${FEATHEROS_ROOT}/src/user/ntp_message.cpp"
    "${FEATHEROS_ROOT}/src/user/ntp_schedule.cpp"
    "${FEATHEROS_ROOT}/src/user/process_table.cpp"
    "${FEATHEROS_ROOT}/src/user/text/face.cpp"
    "${FEATHEROS_ROOT}/src/user/text/flow.cpp"
    "${FEATHEROS_ROOT}/src/user/text/font_data.cpp"
    "${FEATHEROS_ROOT}/src/user/text/foreign.cpp"
    "${FEATHEROS_ROOT}/src/user/text/layout.cpp"
    "${FEATHEROS_ROOT}/src/user/text/lines.cpp"
    "${FEATHEROS_ROOT}/src/user/text/segment.cpp"
    "${FEATHEROS_ROOT}/src/user/text/shape.cpp"
    "${FEATHEROS_ROOT}/src/user/text/utf8.cpp"
    "${FEATHEROS_ROOT}/src/user/vt/keys.cpp"
    "${FEATHEROS_ROOT}/src/user/vt/paste.cpp"
    "${FEATHEROS_ROOT}/src/user/vt/screen.cpp"
    "${FEATHEROS_ROOT}/src/user/vt/scrollback.cpp"
    "${FEATHEROS_ROOT}/src/user/vt/selection.cpp"
    "${FEATHEROS_ROOT}/src/user/compile_split.cpp"
    "${FEATHEROS_ROOT}/src/user/link_shim.cpp"
    "${FEATHEROS_ROOT}/src/user/swiftc_plan.cpp"
    "${FEATHEROS_ROOT}/src/user/text_tools.cpp"
    "${FEATHEROS_ROOT}/src/user/tools/sed_engine.cpp"
    "${FEATHEROS_ROOT}/src/user/tools/awk_engine.cpp"
    "${FEATHEROS_ROOT}/src/user/tools/gzip_codec.cpp"
    "${FEATHEROS_ROOT}/src/user/tools/diff_engine.cpp"
    "${FEATHEROS_ROOT}/src/user/tools/tar_format.cpp"
    "${FEATHEROS_ROOT}/src/user/tools/find_expr.cpp"
    "${FEATHEROS_ROOT}/src/user/tools/text_ops.cpp"
    "${FEATHEROS_ROOT}/src/user/tool_launcher.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/admin_dialog.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/admin_runner.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/animation.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/application.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/art.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/card.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/clipboard.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/connection_hub.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/bar.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/bottombar.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/button.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/combo_box.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/icon_grid.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/label.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/list_view.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/navigation_stack.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/progress.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/scroll_view.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/segmented.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/simple.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/slider.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/sparkline.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/table_view.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/tab_view.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/tabs.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/code_view.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/activity_button.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/doc_tab.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/panel.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/divider.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/text_area.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/text_field.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/toggle.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/toolbar.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/dialog.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/directory_lister.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/document.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/error_text.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/document_path.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/fade.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/file_dialog.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/file_places.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/drag.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/file_list.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/fonts.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/gallery.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/host.cpp"
    "${FEATHEROS_ROOT}/src/user/keymap/keymap.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/keymap.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/layer_host.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/layout.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/menu.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/menu_bar_model.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/offscreen_host.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/popup_surface.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/root.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/semantic.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/text_buffer.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/text_cache.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/timer.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/toast.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/tokens.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/tooltip.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/widget.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/window.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/window_access.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/window_host.cpp"
    "${FEATHEROS_ROOT}/src/user/uitest/chord.cpp"
    "${FEATHEROS_ROOT}/src/user/uitest/commands.cpp"
    "${FEATHEROS_ROOT}/src/user/uitest/finder.cpp"
    "${FEATHEROS_ROOT}/src/user/uitest/guest_backend.cpp"
    "${FEATHEROS_ROOT}/src/user/uitest/path.cpp"
    "${FEATHEROS_ROOT}/src/user/uitest/run.cpp"
    "${FEATHEROS_ROOT}/src/user/vi_editor.cpp"
    "${FEATHEROS_ROOT}/src/user/wickdeep/art.cpp"
    "${FEATHEROS_ROOT}/src/kernel/arch/aarch64/device_tree.cpp"
    "${FEATHEROS_ROOT}/src/kernel/arch/aarch64/pci_device_tree.cpp"
    "${FEATHEROS_ROOT}/src/kernel/display/backend.cpp"
    "${FEATHEROS_ROOT}/src/kernel/display/display.cpp"
    "${FEATHEROS_ROOT}/src/kernel/display/presenter.cpp"
    "${FEATHEROS_ROOT}/src/kernel/display/virtio_gpu.cpp"
    "${FEATHEROS_ROOT}/src/kernel/display/virtio_gpu_protocol.cpp"
    "${FEATHEROS_ROOT}/src/kernel/display/ramfb.cpp"
    "${FEATHEROS_ROOT}/src/kernel/firmware/fw_cfg.cpp"
    "${FEATHEROS_ROOT}/src/kernel/arch/x86_64/acpi_tables.cpp"
    "${FEATHEROS_ROOT}/src/kernel/arch/x86_64/acpi_wake.cpp"
    "${FEATHEROS_ROOT}/src/kernel/arch/x86_64/embedded_controller.cpp"
    "${FEATHEROS_ROOT}/src/kernel/arch/x86_64/calibration.cpp"
    "${FEATHEROS_ROOT}/src/kernel/arch/x86_64/i8042.cpp"
    "${FEATHEROS_ROOT}/src/kernel/arch/x86_64/synaptics.cpp"
    "${FEATHEROS_ROOT}/src/kernel/arch/x86_64/local_apic_registers.cpp"
    "${FEATHEROS_ROOT}/src/kernel/arch/x86_64/page_attributes.cpp"
    "${FEATHEROS_ROOT}/src/kernel/klogger.cpp"
    "${FEATHEROS_ROOT}/src/kernel/log_ring.cpp"
    "${FEATHEROS_ROOT}/src/kernel/crash_log.cpp"
    "${FEATHEROS_ROOT}/src/kernel/memory/dma.cpp"
    "${FEATHEROS_ROOT}/src/kernel/memory/kernel_stack.cpp"
    "${FEATHEROS_ROOT}/src/kernel/memory/memory_map.cpp"
    "${FEATHEROS_ROOT}/src/kernel/memory/memory_object.cpp"
    "${FEATHEROS_ROOT}/src/kernel/memory/page_allocator.cpp"
    "${FEATHEROS_ROOT}/src/kernel/memory/regions.cpp"
    "${FEATHEROS_ROOT}/src/kernel/memory/user_copy.cpp"
    "${FEATHEROS_ROOT}/src/kernel/memory/user_mappings.cpp"
    "${FEATHEROS_ROOT}/src/kernel/pci/msi.cpp"
    "${FEATHEROS_ROOT}/src/kernel/pci/pci.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/descriptors.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/device.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/driver.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/hub.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/hub_state.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/hid/driver.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/hid/keyboard.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/hid/report.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/manager.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/storage/bot.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/storage/drive.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/storage/driver.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/storage/scsi.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/text.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/xhci/context.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/xhci/controller.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/xhci/registers.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/xhci/ring.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/xhci/td.cpp"
    "${FEATHEROS_ROOT}/src/kernel/usb/xhci/transfer.cpp"
    "${FEATHEROS_ROOT}/src/kernel/process_arguments.cpp"
    "${FEATHEROS_ROOT}/src/kernel/accounts.cpp"
    "${FEATHEROS_ROOT}/src/kernel/security/access.cpp"
    "${FEATHEROS_ROOT}/src/kernel/security/credentials.cpp"
    "${FEATHEROS_ROOT}/src/kernel/security/derive.cpp"
    "${FEATHEROS_ROOT}/src/kernel/security/rights.cpp"
    "${FEATHEROS_ROOT}/src/kernel/security/signal_rule.cpp"
    "${FEATHEROS_ROOT}/src/kernel/security/trace_rule.cpp"
    "${FEATHEROS_ROOT}/src/kernel/security/spawn_request.cpp"
    "${FEATHEROS_ROOT}/src/kernel/security/view.cpp"
    "${FEATHEROS_ROOT}/src/kernel/splash/log_view.cpp"
    "${FEATHEROS_ROOT}/src/kernel/splash/player.cpp"
    "${FEATHEROS_ROOT}/src/kernel/sync/volume_mutex.cpp"
    "${FEATHEROS_ROOT}/src/kernel/syscall.cpp"
    "${FEATHEROS_ROOT}/src/kernel/time/monotonic.cpp"
    "${FEATHEROS_ROOT}/src/kernel/time/wall_clock.cpp"
    "${FEATHEROS_ROOT}/src/kernel/thread_local_storage.cpp"
    "${FEATHEROS_ROOT}/src/kernel/thread_stacks.cpp"
    "${FEATHEROS_ROOT}/src/kernel/files.cpp"
    "${FEATHEROS_ROOT}/src/kernel/ipc/local_socket.cpp"
    "${FEATHEROS_ROOT}/src/kernel/ipc/local_socket_calls.cpp"
    "${FEATHEROS_ROOT}/src/kernel/futex.cpp"
    "${FEATHEROS_ROOT}/src/kernel/pipe.cpp"
    "${FEATHEROS_ROOT}/src/kernel/audio/engine.cpp"
    "${FEATHEROS_ROOT}/src/kernel/audio/mixer.cpp"
    "${FEATHEROS_ROOT}/src/kernel/audio/streams.cpp"
    "${FEATHEROS_ROOT}/src/kernel/virtio/virtqueue.cpp"
    "${FEATHEROS_ROOT}/src/kernel/entropy/blake2s.cpp"
    "${FEATHEROS_ROOT}/src/kernel/entropy/chacha20.cpp"
    "${FEATHEROS_ROOT}/src/kernel/entropy/csprng.cpp"
    "${FEATHEROS_ROOT}/src/kernel/poll.cpp"
    "${FEATHEROS_ROOT}/src/kernel/signals.cpp"
    "${FEATHEROS_ROOT}/src/kernel/frame_walk.cpp"
    "${FEATHEROS_ROOT}/src/kernel/symbol_table.cpp"
    "${FEATHEROS_ROOT}/src/kernel/terminal/pseudo_terminal.cpp"
    "${FEATHEROS_ROOT}/src/kernel/terminal/switch_hold.cpp"
    "${FEATHEROS_ROOT}/src/kernel/terminal/terminal.cpp"
    "${FEATHEROS_ROOT}/src/kernel/string/copy_forward.cpp"
    "${FEATHEROS_ROOT}/src/kernel/string/format.cpp"
)
target_compile_features(featheros_unit_tests PRIVATE cxx_std_23)
# FeatherOS's C++ library is tested in a namespace of its own, beside the host's std, and with
# the warnings its usual place as a system include directory hides.
target_compile_definitions(featheros_unit_tests PRIVATE FEATHEROS_HOST_TEST FEATHEROS_TEST_BUILD=1
    FEATHEROS_STD_NAMESPACE=featheros_std
    FEATHEROS_FONT_DIRECTORY="${FEATHEROS_ROOT}/initramfs/fonts"
    FEATHEROS_DWARF_FIXTURES="${FEATHEROS_ROOT}/tests/unit/user/dwarf"
    FEATHEROS_APPS_DIRECTORY="${FEATHEROS_ROOT}/initramfs/apps"
    FEATHEROS_ZONEINFO_DIRECTORY="${FEATHEROS_ROOT}/initramfs/zoneinfo"
    FEATHEROS_SYSCALL_ABI_HEADER="${FEATHEROS_ROOT}/src/user/syscall_abi.h"
    FEATHEROS_FILES_SOURCE="${FEATHEROS_ROOT}/src/kernel/files.cpp"
    FEATHEROS_PROCESS_SOURCE="${FEATHEROS_ROOT}/src/kernel/process.cpp"
    FEATHEROS_INIT_CONF="${FEATHEROS_ROOT}/initramfs/init.conf"
    FEATHEROS_INIT_DESKTOP_CONF="${FEATHEROS_ROOT}/initramfs/init.desktop.conf"
    FEATHEROS_OUTLINES_FILE="${FEATHEROS_ROOT}/initramfs/gui/outlines.fvo"
    FEATHEROS_BOOT_FILE="${FEATHEROS_ROOT}/initramfs/gui/boot.ffbp"
    FEATHEROS_BOOT_SAMPLES="${FEATHEROS_ROOT}/tools/gui/boot_samples.txt"
    FEATHEROS_FONT_REFERENCE="${CMAKE_CURRENT_SOURCE_DIR}/user/data/font_reference.txt"
    FEATHEROS_FONT_CASES="${CMAKE_CURRENT_SOURCE_DIR}/user/data/ffnt_cases.txt"
    FEATHEROS_TREE_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}/user/data"
    FEATHEROS_SCENE_GOLDEN_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}/scene/golden"
    FEATHEROS_SCENE_ACTUAL_DIRECTORY="${CMAKE_CURRENT_BINARY_DIR}/scene"
    FEATHEROS_APPS_DIRECTORY="${FEATHEROS_ROOT}/initramfs/apps"
    FEATHEROS_APPS_TEST_DIRECTORY="${CMAKE_CURRENT_SOURCE_DIR}/user/data/apps")
set_source_files_properties(libcxx/algorithm_tests.cpp libcxx/array_span_tests.cpp
    libcxx/atomic_tests.cpp libcxx/charconv_tests.cpp libcxx/chrono_tests.cpp libcxx/deque_tests.cpp
    libcxx/map_set_tests.cpp libcxx/string_tests.cpp libcxx/unordered_tests.cpp
    "${FEATHEROS_ROOT}/src/libcxx/src/charconv.cpp" "${FEATHEROS_ROOT}/src/libcxx/src/chrono.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/string.cpp" "${FEATHEROS_ROOT}/src/libcxx/src/tree.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/condition_variable.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/mutex.cpp" "${FEATHEROS_ROOT}/src/libcxx/src/stop_token.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/thread.cpp" libcxx/thread_tests.cpp
    "${FEATHEROS_ROOT}/src/libcxx/src/filesystem.cpp" "${FEATHEROS_ROOT}/src/libcxx/src/regex.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/system_error.cpp" libcxx/regex_tests.cpp
    libcxx/filesystem_tests.cpp libcxx/future_tests.cpp
    "${FEATHEROS_ROOT}/src/libcxx/src/atomic_wait.cpp" libcxx/wait_tests.cpp
    "${FEATHEROS_ROOT}/src/libcxx/src/format.cpp" "${FEATHEROS_ROOT}/src/libcxx/src/print.cpp"
    "${FEATHEROS_ROOT}/src/libcxx/src/chrono_format.cpp" libcxx/chrono_format_tests.cpp
    libcxx/format_range_tests.cpp libcxx/format_tests.cpp libcxx/bitset_adaptor_tests.cpp
    libcxx/cmath_exception_tests.cpp "${FEATHEROS_ROOT}/src/libcxx/src/exception.cpp"
    libcxx/expected_tests.cpp libcxx/functional_tests.cpp libcxx/iterator_functional_tests.cpp
    libcxx/limits_bit_tests.cpp libcxx/list_random_tests.cpp libcxx/memory_tests.cpp libcxx/numeric_tests.cpp
    libcxx/optional_tests.cpp libcxx/string_view_tests.cpp
    libcxx/tuple_tests.cpp libcxx/type_traits_tests.cpp libcxx/utility_tests.cpp
    libcxx/variant_tests.cpp libcxx/vector_tests.cpp
    PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra;-Wshadow;-Werror")
# process.h picks its address constants by architecture; the mapping code uses none of the ones
# that differ.
set_source_files_properties(kernel/memory/user_mappings_tests.cpp
    "${FEATHEROS_ROOT}/src/kernel/memory/user_mappings.cpp"
    PROPERTIES COMPILE_DEFINITIONS ARCH_x86_64)
target_include_directories(featheros_unit_tests PRIVATE
    "${FEATHEROS_ROOT}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${FEATHEROS_ROOT}/deps/limine"
)
target_link_libraries(featheros_unit_tests PRIVATE Catch2::Catch2WithMain featherdisk_core
    featherdisk_standard_host)
# document_path.cpp asks the host for the user that FeatherOS does not have yet.
target_compile_definitions(featheros_unit_tests PRIVATE FEATHEROS_DOCUMENT_HOST_USER)
# The VFS reads the core's 1 KiB ext2, ext3 and ext4 images as partitions, when e2fsprogs made
# them.
if (TARGET featherdisk_ext_test_images)
    add_dependencies(featheros_unit_tests featherdisk_ext_test_images)
    target_compile_definitions(featheros_unit_tests PRIVATE
        FEATHEROS_EXT2_TEST_IMAGE="${CMAKE_CURRENT_BINARY_DIR}/fs_core/ext-images/1k.img"
        FEATHEROS_EXT3_TEST_IMAGE="${CMAKE_CURRENT_BINARY_DIR}/fs_core/ext-images/ext3.img"
        FEATHEROS_EXT4_TEST_IMAGE="${CMAKE_CURRENT_BINARY_DIR}/fs_core/ext-images/ext4.img")
endif ()

if (FEATHERDISK_E2FSCK)
    target_compile_definitions(featheros_unit_tests PRIVATE FEATHEROS_E2FSCK="${FEATHERDISK_E2FSCK}")
endif ()
# Only the set-ID tests read an image back with debugfs, and a target-wide definition would
# rebuild every test.
if (FEATHERDISK_DEBUGFS)
    set_property(SOURCE kernel/filesystem/filesystem_tests.cpp APPEND PROPERTY
        COMPILE_DEFINITIONS FEATHEROS_DEBUGFS="${FEATHERDISK_DEBUGFS}")
endif ()

# The frame file's test re-renders the frames from the outlines boot.py makes; without Python it
# skips that part.
find_program(FEATHEROS_PYTHON python3)
if (FEATHEROS_PYTHON)
    set(boot_outlines "${CMAKE_CURRENT_BINARY_DIR}/boot_outlines.fvo")
    add_custom_command(OUTPUT "${boot_outlines}"
        COMMAND "${FEATHEROS_PYTHON}" "${FEATHEROS_ROOT}/tools/gui/boot.py" --outlines "${boot_outlines}"
        DEPENDS "${FEATHEROS_ROOT}/tools/gui/boot.py" "${FEATHEROS_ROOT}/tools/gui/art/boot.json"
            "${FEATHEROS_ROOT}/tools/gui/fvol.py" "${FEATHEROS_ROOT}/tools/gui/outlines.py"
        VERBATIM)
    add_custom_target(boot_outlines_file DEPENDS "${boot_outlines}")
    add_dependencies(featheros_unit_tests boot_outlines_file)
    target_compile_definitions(featheros_unit_tests PRIVATE FEATHEROS_BOOT_OUTLINES="${boot_outlines}")
endif ()

# The test disk's account files (tools/disk_accounts.py), parsed by the code `login` runs.
if (FEATHEROS_PYTHON)
    set(disk_accounts_directory "${CMAKE_CURRENT_BINARY_DIR}/disk_accounts")
    set(disk_accounts_second_root_directory "${CMAKE_CURRENT_BINARY_DIR}/disk_accounts_second_root")
    set(disk_accounts_stamp "${CMAKE_CURRENT_BINARY_DIR}/disk_accounts.stamp")
    add_custom_command(OUTPUT "${disk_accounts_stamp}"
        COMMAND "${FEATHEROS_PYTHON}" "${FEATHEROS_ROOT}/tools/disk_accounts.py"
            --write "${disk_accounts_directory}"
        COMMAND "${FEATHEROS_PYTHON}" "${FEATHEROS_ROOT}/tools/disk_accounts.py"
            --write "${disk_accounts_second_root_directory}" --second-root
        COMMAND "${CMAKE_COMMAND}" -E touch "${disk_accounts_stamp}"
        DEPENDS "${FEATHEROS_ROOT}/tools/disk_accounts.py"
        VERBATIM)
    add_custom_target(disk_accounts_files DEPENDS "${disk_accounts_stamp}")
    add_dependencies(featheros_unit_tests disk_accounts_files)
    target_compile_definitions(featheros_unit_tests PRIVATE
        FEATHEROS_DISK_ACCOUNTS="${disk_accounts_directory}"
        FEATHEROS_DISK_ACCOUNTS_SECOND_ROOT="${disk_accounts_second_root_directory}")
endif ()

catch_discover_tests(featheros_unit_tests)

# The production half of compositor time's security (design 7, I7): the same policy file built
# without FEATHEROS_TEST_BUILD must refuse Wait and Advance.
add_executable(featheros_time_production_tests
    user/desktop/time_production_tests.cpp
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/time_policy.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/start_role.cpp")
target_compile_features(featheros_time_production_tests PRIVATE cxx_std_23)
target_include_directories(featheros_time_production_tests PRIVATE
    "${FEATHEROS_ROOT}/src" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(featheros_time_production_tests PRIVATE Catch2::Catch2WithMain)
catch_discover_tests(featheros_time_production_tests)

# A production build gives the Tester no capture (docs/design/screenshot.md I1).
add_executable(featheros_capture_production_tests
    user/desktop/capture_production_tests.cpp
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/capture_policy.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/time_policy.cpp")
target_compile_features(featheros_capture_production_tests PRIVATE cxx_std_23)
target_include_directories(featheros_capture_production_tests PRIVATE
    "${FEATHEROS_ROOT}/src" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(featheros_capture_production_tests PRIVATE Catch2::Catch2WithMain)
catch_discover_tests(featheros_capture_production_tests)

# The host renderer of the desktop's artwork, which the gui.* checks compare with the design. It
# draws with the code the programs run.
add_executable(guirender
    tools/guirender.cpp
    tools/boot_frames.cpp
    "${FEATHEROS_ROOT}/src/user/apps/terminal/emulator.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/terminal/grid_view.cpp"
    "${FEATHEROS_ROOT}/src/user/apps/terminal/palette.cpp"
    "${FEATHEROS_ROOT}/src/user/boot_picture/frame_file.cpp"
    "${FEATHEROS_ROOT}/src/user/boot_picture/layout.cpp"
    "${FEATHEROS_ROOT}/src/user/boot_picture/painter.cpp"
    "${FEATHEROS_ROOT}/src/kernel/framebuffer/console_font.c"
    "${FEATHEROS_ROOT}/src/user/desktop/client/test_pattern.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/cursor.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/greeter/model.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/greeter/shake.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/greeter/view.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/curtain.cpp"
    "${FEATHEROS_ROOT}/src/user/command_line.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/client/shell.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/session/registry.cpp"
    "${FEATHEROS_ROOT}/src/user/security_names.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/bar_model.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/bar_view.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/commands.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/dock_model.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/dock_view.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/feather_model.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/capture_overlay.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/notices.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/calendar.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/customize.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/popover.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/status.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/shell/toast_layer.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/glyphs.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/messages.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wire/shell_messages.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/decoration.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/effects.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/frame_menu.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/overview_view.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/scene_file.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/stage.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/veil.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/switcher_view.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/compositor/thumbnails.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/placement.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/scene/scene.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wm/geometry.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wm/menu.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wm/overview.cpp"
    "${FEATHEROS_ROOT}/src/user/desktop/wm/switcher.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/canvas.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/corner_mask.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/dirty_region.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/font.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/font_console.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/mask.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/nine_slice.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/outline_cache.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/outline_renderer.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/outlines.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/region.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/surface.cpp"
    "${FEATHEROS_ROOT}/src/user/text/face.cpp"
    "${FEATHEROS_ROOT}/src/user/text/flow.cpp"
    "${FEATHEROS_ROOT}/src/user/text/font_data.cpp"
    "${FEATHEROS_ROOT}/src/user/text/foreign.cpp"
    "${FEATHEROS_ROOT}/src/user/text/layout.cpp"
    "${FEATHEROS_ROOT}/src/user/text/lines.cpp"
    "${FEATHEROS_ROOT}/src/user/text/segment.cpp"
    "${FEATHEROS_ROOT}/src/user/text/shape.cpp"
    "${FEATHEROS_ROOT}/src/user/text/utf8.cpp"
    "${FEATHEROS_ROOT}/src/user/vt/screen.cpp"
    "${FEATHEROS_ROOT}/src/user/vt/scrollback.cpp"
    "${FEATHEROS_ROOT}/src/user/vt/selection.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/animation.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/art.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/card.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/clipboard.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/drag.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/file_list.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/bar.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/bottombar.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/button.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/combo_box.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/icon_grid.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/label.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/list_view.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/navigation_stack.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/progress.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/scroll_view.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/segmented.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/simple.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/slider.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/sparkline.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/table_view.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/tab_view.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/tabs.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/text_area.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/text_field.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/toggle.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/controls/toolbar.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/dialog.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/directory_lister.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/document.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/error_text.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/document_path.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/fade.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/file_dialog.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/file_places.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/fonts.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/gallery.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/host.cpp"
    "${FEATHEROS_ROOT}/src/user/keymap/keymap.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/keymap.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/layout.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/menu.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/offscreen_host.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/popup_surface.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/root.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/semantic.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/text_buffer.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/text_cache.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/timer.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/toast.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/tokens.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/tooltip.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/widget.cpp"
    "${FEATHEROS_ROOT}/src/user/ui/window.cpp")
target_compile_features(guirender PRIVATE cxx_std_23)
target_compile_definitions(guirender PRIVATE FEATHEROS_HOST_TEST FEATHEROS_DOCUMENT_HOST_USER)
target_include_directories(guirender PRIVATE "${FEATHEROS_ROOT}/src" "${CMAKE_CURRENT_SOURCE_DIR}")

# The host scene harness compares its screen with guirender's.
add_dependencies(featheros_unit_tests guirender)
target_compile_definitions(featheros_unit_tests PRIVATE
    FEATHEROS_GUIRENDER="$<TARGET_FILE:guirender>"
    FEATHEROS_SYSTEM_DIRECTORY="${FEATHEROS_ROOT}/initramfs"
    FEATHEROS_SCENE_OUTPUT="${CMAKE_CURRENT_BINARY_DIR}")

# The PNG writer's pictures, decoded by an outside inflater (design screenshot T10).
add_executable(png_dump
    tools/png_dump.cpp
    "${FEATHEROS_ROOT}/src/user/graphics/deflate.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/png.cpp")
target_include_directories(png_dump PRIVATE "${FEATHEROS_ROOT}/src")
add_dependencies(featheros_unit_tests png_dump)
add_test(NAME graphics.png_oracle
    COMMAND python3 -I "${FEATHEROS_ROOT}/tools/png_check.py" "$<TARGET_FILE:png_dump>"
        "${CMAKE_CURRENT_BINARY_DIR}/png-oracle")

add_test(NAME tools.toolchain_disk
    COMMAND python3 "${FEATHEROS_ROOT}/tools/check_toolchain_disk.py")

# The image decoder against tools/image_corpus.py: Python writes the files and the expected pixels.
add_executable(image_decode
    tools/image_decode.cpp
    "${FEATHEROS_ROOT}/src/kernel/framebuffer/console_font.c"
    "${FEATHEROS_ROOT}/src/user/graphics/canvas.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/corner_mask.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/deflate.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/font.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/font_console.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/mask.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/nine_slice.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/outline_cache.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/outline_renderer.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/outlines.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/png.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/region.cpp"
    "${FEATHEROS_ROOT}/src/user/graphics/surface.cpp"
    "${FEATHEROS_ROOT}/src/user/image/bmp_decode.cpp"
    "${FEATHEROS_ROOT}/src/user/image/image.cpp"
    "${FEATHEROS_ROOT}/src/user/image/inflate.cpp"
    "${FEATHEROS_ROOT}/src/user/image/jpeg_decode.cpp"
    "${FEATHEROS_ROOT}/src/user/image/pixels.cpp"
    "${FEATHEROS_ROOT}/src/user/image/png_decode.cpp"
    "${FEATHEROS_ROOT}/src/user/image/reader.cpp"
    "${FEATHEROS_ROOT}/src/user/text/face.cpp"
    "${FEATHEROS_ROOT}/src/user/text/flow.cpp"
    "${FEATHEROS_ROOT}/src/user/text/font_data.cpp"
    "${FEATHEROS_ROOT}/src/user/text/foreign.cpp"
    "${FEATHEROS_ROOT}/src/user/text/layout.cpp"
    "${FEATHEROS_ROOT}/src/user/text/lines.cpp"
    "${FEATHEROS_ROOT}/src/user/text/segment.cpp"
    "${FEATHEROS_ROOT}/src/user/text/shape.cpp"
    "${FEATHEROS_ROOT}/src/user/text/utf8.cpp")
target_compile_features(image_decode PRIVATE cxx_std_23)
target_include_directories(image_decode PRIVATE "${FEATHEROS_ROOT}/src")
add_dependencies(featheros_unit_tests image_decode)
add_test(NAME image.oracle
    COMMAND python3 -I "${FEATHEROS_ROOT}/tools/image_corpus.py" "$<TARGET_FILE:image_decode>"
        "${CMAKE_CURRENT_BINARY_DIR}/image-oracle")

# tools/text/repin.py, the picture pins' review and rewrite, on a fabricated run.
add_test(NAME text.repin COMMAND python3 "${FEATHEROS_ROOT}/tools/text/test_repin.py")

# tools/demangle_backtrace.py, the host-side demangler of KERN/BACKTRACE lines.
add_test(NAME tools.demangle_backtrace
    COMMAND python3 "${FEATHEROS_ROOT}/tools/test_demangle_backtrace.py")

# The committed fonts: their checksums and files, and byte-identical regeneration, which needs
# freetype-py (tools/fonts/requirements.txt) and is skipped without it.
add_test(NAME fonts.files COMMAND python3 "${FEATHEROS_ROOT}/tools/fonts/check.py")
add_test(NAME fonts.reproducible
    COMMAND python3 "${FEATHEROS_ROOT}/tools/fonts/generate.py" --check)
set_tests_properties(fonts.reproducible PROPERTIES SKIP_RETURN_CODE 77)
# opentype.py against synthetic tables and the HarfBuzz reference; needs neither freetype-py nor
# hb-shape. fonts.kerning_hb checks every pair of the repertoire against hb-shape itself and skips
# (77) without hb-shape or with another HarfBuzz version than the reference's. fonts.cases is the
# mutated-file list being what ffnt_cases.py writes; font_data_tests.cpp checks the parser on it.
add_test(NAME fonts.kerning COMMAND python3 "${FEATHEROS_ROOT}/tools/fonts/test_opentype.py"
    WORKING_DIRECTORY "${FEATHEROS_ROOT}/tools/fonts")
add_test(NAME fonts.shape COMMAND python3 "${FEATHEROS_ROOT}/tools/fonts/test_ffnt_text.py"
    WORKING_DIRECTORY "${FEATHEROS_ROOT}/tools/fonts")
add_test(NAME fonts.kerning_hb
    COMMAND python3 "${FEATHEROS_ROOT}/tools/fonts/kerning_reference.py" --verify-hb
    WORKING_DIRECTORY "${FEATHEROS_ROOT}/tools/fonts")
set_tests_properties(fonts.kerning_hb PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME fonts.cases COMMAND python3 "${FEATHEROS_ROOT}/tools/fonts/ffnt_cases.py" --check
    WORKING_DIRECTORY "${FEATHEROS_ROOT}/tools/fonts")
# The design tokens: the generated C++ is current, the prototype equals tools/gui/tokens.json, and
# every theme and accent passes the contrast pairs.
add_test(NAME gui.tokens COMMAND python3 "${FEATHEROS_ROOT}/tools/gui/check.py")
# The toolkit and the pixel library stay integer: no float or double token in src/user/ui or
# src/user/graphics (design M41 D2, I1).
add_test(NAME gui.no_float COMMAND python3 "${FEATHEROS_ROOT}/tools/gui/no_float.py")
# The artwork: initramfs/gui's checksums and outlines file, the byte-identical regeneration from
# tools/gui/art/, and icons.json and feather.json against the prototype's P table and featherSvg.
# gui.prototype also checks boot.json against boot() and its CSS, and boot_samples.txt (the splash's
# animation, tools/gui/boot.py) against boot.json, an exact-arithmetic reading of the CSS, and the
# design's pins (M38 T1).
add_test(NAME gui.files COMMAND python3 "${FEATHEROS_ROOT}/tools/gui/check_art.py" files)
add_test(NAME gui.reproducible COMMAND python3 "${FEATHEROS_ROOT}/tools/gui/outlines.py" --check)
add_test(NAME gui.prototype COMMAND python3 "${FEATHEROS_ROOT}/tools/gui/check_art.py" prototype)
# initramfs/gui/boot.ffbp is what boot.py and guirender boot-frames make of boot.json: the frames,
# shadows, text lines and caps rendered again, byte for byte, and its line in SHA256SUMS.
add_test(NAME gui.boot
    COMMAND python3 "${FEATHEROS_ROOT}/tools/gui/boot.py" --check
        --guirender "$<TARGET_FILE:guirender>")
# Each pointer at 24, 32 and 48 px from guirender against the design's PNG renders.
add_test(NAME gui.pointers
    COMMAND python3 "${FEATHEROS_ROOT}/tools/gui/pointers_check.py"
        --guirender "$<TARGET_FILE:guirender>" --system "${FEATHEROS_ROOT}/initramfs")
# The same tree at 100% and at 200%: every node's edges within a pixel of the 100% edges times the
# scale (M45 I14, T21). The elements gallery has text, so its left and right edges also get 2% of
# their position for the glyph advances that do not double exactly.
add_test(NAME gui.scale
    COMMAND python3 "${FEATHEROS_ROOT}/tools/gui/scale_check.py"
        --guirender "$<TARGET_FILE:guirender>" --system "${FEATHEROS_ROOT}/initramfs"
        --target layout)
add_test(NAME gui.scale_elements
    COMMAND python3 "${FEATHEROS_ROOT}/tools/gui/scale_check.py"
        --guirender "$<TARGET_FILE:guirender>" --system "${FEATHEROS_ROOT}/initramfs"
        --target elements)
# `guirender desktop --scene` draws a scene file's decorated windows (it fails on a bad file); the
# pictures themselves are pinned by the decoration tests.
add_test(NAME gui.scene
    COMMAND guirender desktop --size 1024x768 --system "${FEATHEROS_ROOT}/initramfs"
        --scene "${CMAKE_CURRENT_SOURCE_DIR}/user/data/desktop_scene.txt"
        --out "${CMAKE_CURRENT_BINARY_DIR}/gui-scene-check.ppm")
# No matrix case but the splash's, and no *_TEST run, gets boot=splash or Limine's quiet (M38 T13).
add_test(NAME build.command_lines
    COMMAND python3 "${FEATHEROS_ROOT}/tools/check_command_lines.py")
add_test(NAME docs.sdk_book
    COMMAND python3 "${FEATHEROS_ROOT}/tools/check_sdk_book.py")
# The Swift programs' host-testable parts, as one host executable per program built with the
# toolchain's own standard library rather than Embedded Swift. Skipped without a Swift toolchain.
set(FEATHEROS_SWIFTC "" CACHE FILEPATH "swiftc from a swift.org toolchain, for the Swift tests")
if (FEATHEROS_SWIFTC)
    set(sdk_flags)
    if (APPLE)
        execute_process(COMMAND xcrun --show-sdk-path OUTPUT_VARIABLE sdk
            OUTPUT_STRIP_TRAILING_WHITESPACE)
        set(sdk_flags -sdk ${sdk})
    endif ()
    set(swift_flags -O -parse-as-library ${sdk_flags})
    # Each program directory's sources but main.swift, with tests/unit/swift/<name>_tests.swift.
    file(GLOB FEATHEROS_SWIFT_TEST_SOURCES_json CONFIGURE_DEPENDS
        "${FEATHEROS_ROOT}/src/user/swift_support/json_*.swift")
    list(FILTER FEATHEROS_SWIFT_TEST_SOURCES_json EXCLUDE REGEX "json_(en|de)coder\\.swift$")
    foreach (program json life)
        file(GLOB sources CONFIGURE_DEPENDS "${FEATHEROS_ROOT}/src/user/${program}/*.swift")
        list(REMOVE_ITEM sources "${FEATHEROS_ROOT}/src/user/${program}/main.swift")
        list(APPEND sources ${FEATHEROS_SWIFT_TEST_SOURCES_${program}}
            "${CMAKE_CURRENT_SOURCE_DIR}/swift/${program}_tests.swift")
        set(tests ${CMAKE_CURRENT_BINARY_DIR}/swift/${program}_tests)
        add_custom_command(
            OUTPUT ${tests}
            COMMAND ${FEATHEROS_SWIFTC} ${swift_flags} -module-name ${program}_tests ${sources}
                -module-cache-path ${CMAKE_CURRENT_BINARY_DIR}/swift/module-cache -o ${tests}
            DEPENDS ${sources}
            COMMENT "Building Swift test swift/${program}_tests"
            VERBATIM
        )
        add_custom_target(swift_${program}_tests ALL DEPENDS ${tests})
        add_test(NAME swift.${program} COMMAND ${tests})
    endforeach ()

    # FeatherOS's Codable and FeatherSupport's JSON coders. The toolchain's standard library has
    # upstream's Codable, so these are built with Embedded Swift for the host against the module
    # FeatherOS's programs use (src/user/swift_stdlib/), at -Onone and -O as in Debug and Release.
    set(FEATHEROS_SWIFT_SOURCE ${FEATHEROS_ROOT}/deps/swift)
    execute_process(COMMAND ${FEATHEROS_SWIFTC} -print-target-info OUTPUT_VARIABLE target_info)
    string(JSON host_triple GET ${target_info} target triple)
    string(JSON host_module_triple GET ${target_info} target moduleTriple)
    get_filename_component(swift_bin ${FEATHEROS_SWIFTC} DIRECTORY)
    set(unicode_tables
        ${swift_bin}/../lib/swift/embedded/${host_module_triple}/libswiftUnicodeDataTables.a)
    if (NOT EXISTS ${FEATHEROS_SWIFT_SOURCE}/stdlib/public/core)
        message(STATUS "No Swift sources in deps/swift, so the Codable tests are skipped")
    elseif (NOT EXISTS ${unicode_tables})
        message(STATUS "No Embedded Swift libraries for ${host_module_triple}, "
            "so the Codable tests are skipped")
    else ()
        include(${FEATHEROS_ROOT}/src/user/swift_stdlib/swift_stdlib.cmake)
        featheros_add_swift_stdlib(${host_triple} ${host_module_triple}
            ${CMAKE_CURRENT_BINARY_DIR}/swift/stdlib swift_host_stdlib)
        file(GLOB sources CONFIGURE_DEPENDS "${FEATHEROS_ROOT}/src/user/swift_support/json_*.swift")
        list(APPEND sources "${CMAKE_CURRENT_SOURCE_DIR}/swift/codable_tests.swift")
        foreach (optimization Onone O)
            set(tests ${CMAKE_CURRENT_BINARY_DIR}/swift/codable_tests_${optimization})
            add_custom_command(
                OUTPUT ${tests}
                COMMAND ${FEATHEROS_SWIFTC} -target ${host_triple} ${sdk_flags}
                    -enable-experimental-feature Embedded -wmo -${optimization} -parse-as-library
                    -I ${FEATHEROS_SWIFT_STDLIB_MODULE_DIRECTORY} -module-name codable_tests
                    ${sources} -module-cache-path ${CMAKE_CURRENT_BINARY_DIR}/swift/module-cache
                    -o ${tests} -Xlinker ${unicode_tables}
                DEPENDS ${sources} ${FEATHEROS_SWIFT_STDLIB_MODULE}
                COMMENT "Building Swift test swift/codable_tests_${optimization}"
                VERBATIM
            )
            add_custom_target(swift_codable_tests_${optimization} ALL DEPENDS ${tests})
            add_test(NAME swift.codable.${optimization} COMMAND ${tests})
        endforeach ()
    endif ()
    # The same tests in full Swift, as FeatherOS's full-Swift programs use the JSON coders:
    # through the host library's Codable and FeatherSupport's codable_containers.swift.
    file(GLOB sources CONFIGURE_DEPENDS "${FEATHEROS_ROOT}/src/user/swift_support/json_*.swift")
    list(APPEND sources "${FEATHEROS_ROOT}/src/user/swift_support/codable_containers.swift"
        "${CMAKE_CURRENT_SOURCE_DIR}/swift/codable_tests.swift")
    set(tests ${CMAKE_CURRENT_BINARY_DIR}/swift/codable_tests_full)
    add_custom_command(
        OUTPUT ${tests}
        COMMAND ${FEATHEROS_SWIFTC} ${swift_flags} -module-name codable_tests ${sources}
            -module-cache-path ${CMAKE_CURRENT_BINARY_DIR}/swift/module-cache -o ${tests}
        DEPENDS ${sources}
        COMMENT "Building Swift test swift/codable_tests_full"
        VERBATIM
    )
    add_custom_target(swift_codable_tests_full ALL DEPENDS ${tests})
    add_test(NAME swift.codable.full COMMAND ${tests})
else ()
    message(STATUS "No Swift toolchain found, so the Swift tests are skipped")
endif ()
