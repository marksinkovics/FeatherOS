set(KERNEL_BINARY "kernel.elf")
set(SRCROOT ${PROJECT_SOURCE_DIR}/src/kernel)

if (ARCH STREQUAL "x86_64")
    set(SERIAL_SRC ${SRCROOT}/arch/x86_64/serial.cpp)
    set(TIMER_SRC ${SRCROOT}/arch/x86_64/timer.cpp)
    set(VIRTUAL_MEMORY_SRC ${SRCROOT}/arch/x86_64/virtual_memory.cpp)
    set(EXCEPTION_SRC
        ${SRCROOT}/arch/x86_64/exceptions.cpp
        ${SRCROOT}/arch/x86_64/exceptions.asm
        ${SRCROOT}/arch/x86_64/interrupts.cpp
        ${SRCROOT}/arch/x86_64/calibration.cpp
        ${SRCROOT}/arch/x86_64/timer_sources.cpp
        ${SRCROOT}/arch/x86_64/local_apic.cpp
        ${SRCROOT}/arch/x86_64/local_apic_registers.cpp
        ${SRCROOT}/arch/x86_64/msi.cpp
        ${SRCROOT}/arch/x86_64/cpu_features.cpp
        ${SRCROOT}/arch/x86_64/page_attributes.cpp
        ${SRCROOT}/arch/x86_64/fine_counter.cpp
        ${SRCROOT}/arch/x86_64/floating_point.cpp
        ${SRCROOT}/arch/x86_64/thread_pointer.cpp
        ${SRCROOT}/arch/x86_64/acpi.cpp
        ${SRCROOT}/arch/x86_64/acpi_tables.cpp
        ${SRCROOT}/arch/x86_64/i8042.cpp
        ${SRCROOT}/arch/x86_64/synaptics.cpp
        ${SRCROOT}/arch/x86_64/keyboard.cpp
        ${SRCROOT}/arch/x86_64/block_device.cpp
        ${SRCROOT}/arch/x86_64/pci.cpp
        ${SRCROOT}/arch/x86_64/port_io.cpp
        ${SRCROOT}/arch/x86_64/virtio_net.cpp
        ${SRCROOT}/arch/x86_64/rtc.cpp
        ${SRCROOT}/arch/x86_64/acpi_wake.cpp
        ${SRCROOT}/arch/x86_64/power.cpp
        ${SRCROOT}/arch/x86_64/battery.cpp
        ${SRCROOT}/arch/x86_64/embedded_controller.cpp
        ${SRCROOT}/arch/x86_64/display.cpp
    )
    set(SCHEDULER_CONTEXT_SRC ${SRCROOT}/arch/x86_64/context_switch.asm)
elseif (ARCH STREQUAL "aarch64")
    set(SERIAL_SRC ${SRCROOT}/arch/aarch64/serial.cpp)
    set(TIMER_SRC ${SRCROOT}/arch/aarch64/timer.cpp)
    set(VIRTUAL_MEMORY_SRC ${SRCROOT}/arch/aarch64/virtual_memory.cpp)
    set(EXCEPTION_SRC
        ${SRCROOT}/arch/aarch64/exceptions.cpp
        ${SRCROOT}/arch/aarch64/exceptions.S
        ${SRCROOT}/arch/aarch64/interrupts.cpp
        ${SRCROOT}/arch/aarch64/cpu_features.cpp
        ${SRCROOT}/arch/aarch64/fine_counter.cpp
        ${SRCROOT}/arch/aarch64/floating_point.cpp
        ${SRCROOT}/arch/aarch64/thread_pointer.cpp
        ${SRCROOT}/arch/aarch64/keyboard.cpp
        ${SRCROOT}/arch/aarch64/block_device.cpp
        ${SRCROOT}/arch/aarch64/virtio_mmio.cpp
        ${SRCROOT}/arch/aarch64/virtio_net.cpp
        ${SRCROOT}/arch/aarch64/gicv2m.cpp
        ${SRCROOT}/arch/aarch64/device_tree.cpp
        ${SRCROOT}/arch/aarch64/pci_device_tree.cpp
        ${SRCROOT}/arch/aarch64/pci_ecam.cpp
        ${SRCROOT}/arch/aarch64/rtc.cpp
        ${SRCROOT}/arch/aarch64/power.cpp
        ${SRCROOT}/arch/aarch64/display.cpp
    )
    set(SCHEDULER_CONTEXT_SRC ${SRCROOT}/arch/aarch64/context_switch.S)
else ()
    message(FATAL_ERROR "Unsupported kernel ARCH='${ARCH}'. Choose x86_64 or aarch64.")
endif ()

set(SRC
    ${SRCROOT}/backtrace.cpp
    ${SRCROOT}/crash_log.cpp
    ${SRCROOT}/exception.cpp
    ${SRCROOT}/frame_walk.cpp
    ${SRCROOT}/symbol_blob.cpp
    ${SRCROOT}/symbol_table.cpp
    ${SRCROOT}/halt.cpp
    ${SRCROOT}/klogger.cpp
    ${SRCROOT}/log_ring.cpp
    ${SRCROOT}/memory/memory_map.cpp
    ${SRCROOT}/memory/heap.cpp
    ${SRCROOT}/memory/kernel_stack.cpp
    ${SRCROOT}/memory/device_memory.cpp
    ${SRCROOT}/memory/dma.cpp
    ${SRCROOT}/memory/page_allocator.cpp
    ${SRCROOT}/memory/memory_object.cpp
    ${SRCROOT}/memory/regions.cpp
    ${SRCROOT}/memory/user_copy.cpp
    ${SRCROOT}/memory/user_mappings.cpp
    ${SRCROOT}/memory/virtual_memory.cpp
    ${SRCROOT}/panic.cpp
    ${SRCROOT}/pci/msi.cpp
    ${SRCROOT}/pci/pci.cpp
    ${SRCROOT}/usb/descriptors.cpp
    ${SRCROOT}/usb/device.cpp
    ${SRCROOT}/usb/driver.cpp
    ${SRCROOT}/usb/hub.cpp
    ${SRCROOT}/usb/hub_state.cpp
    ${SRCROOT}/usb/hid/driver.cpp
    ${SRCROOT}/usb/hid/keyboard.cpp
    ${SRCROOT}/usb/hid/report.cpp
    ${SRCROOT}/usb/manager.cpp
    ${SRCROOT}/usb/storage/bot.cpp
    ${SRCROOT}/usb/storage/drive.cpp
    ${SRCROOT}/usb/storage/driver.cpp
    ${SRCROOT}/storage/kernel_environment.cpp
    ${SRCROOT}/usb/storage/scsi.cpp
    ${SRCROOT}/usb/text.cpp
    ${SRCROOT}/usb/usb.cpp
    ${SRCROOT}/usb/xhci/context.cpp
    ${SRCROOT}/usb/xhci/controller.cpp
    ${SRCROOT}/usb/xhci/probe.cpp
    ${SRCROOT}/usb/xhci/registers.cpp
    ${SRCROOT}/usb/xhci/ring.cpp
    ${SRCROOT}/usb/xhci/td.cpp
    ${SRCROOT}/usb/xhci/transfer.cpp
    ${SRCROOT}/console.cpp
    ${SRCROOT}/display/backend.cpp
    ${SRCROOT}/display/display.cpp
    ${SRCROOT}/display/presenter.cpp
    ${SRCROOT}/display/virtio_gpu.cpp
    ${SRCROOT}/display/virtio_gpu_pci.cpp
    ${SRCROOT}/display/virtio_gpu_protocol.cpp
    ${SRCROOT}/display/ramfb.cpp
    ${SRCROOT}/firmware/fw_cfg.cpp
    ${SRCROOT}/writeback.cpp
    ${SRCROOT}/terminal/pseudo_terminal.cpp
    ${SRCROOT}/terminal/switch_hold.cpp
    ${SRCROOT}/terminal/terminal.cpp
    ${SRCROOT}/files.cpp
    ${SRCROOT}/ipc/local_socket.cpp
    ${SRCROOT}/ipc/local_socket_calls.cpp
    ${SRCROOT}/futex.cpp
    ${SRCROOT}/pipe.cpp
    ${SRCROOT}/audio/audio.cpp
    ${SRCROOT}/audio/engine.cpp
    ${SRCROOT}/audio/mixer.cpp
    ${SRCROOT}/audio/streams.cpp
    ${SRCROOT}/audio/virtio_sound.cpp
    ${SRCROOT}/poll.cpp
    ${SRCROOT}/signals.cpp
    ${SRCROOT}/power.cpp
    ${SRCROOT}/perf.cpp
    ${SRCROOT}/process.cpp
    ${SRCROOT}/process_arguments.cpp
    ${SRCROOT}/scheduler.cpp
    ${SRCROOT}/accounts.cpp
    ${SRCROOT}/security/access.cpp
    ${SRCROOT}/security/credentials.cpp
    ${SRCROOT}/security/derive.cpp
    ${SRCROOT}/security/rights.cpp
    ${SRCROOT}/security/signal_rule.cpp
    ${SRCROOT}/security/trace_rule.cpp
    ${SRCROOT}/security/spawn_request.cpp
    ${SRCROOT}/security/view.cpp
    ${SRCROOT}/splash/log_view.cpp
    ${SRCROOT}/splash/player.cpp
    ${SRCROOT}/sync/volume_mutex.cpp
    ${SRCROOT}/sync/volume_violation.cpp
    ${SRCROOT}/smp.cpp
    ${SRCROOT}/random.cpp
    ${SRCROOT}/entropy/blake2s.cpp
    ${SRCROOT}/entropy/chacha20.cpp
    ${SRCROOT}/entropy/csprng.cpp
    ${SRCROOT}/entropy/virtio_rng.cpp
    ${SRCROOT}/cpu.cpp
    ${SRCROOT}/syscall.cpp
    ${SRCROOT}/string/copy_forward.cpp
    ${SRCROOT}/string/format.cpp
    ${SRCROOT}/string/memory_functions.cpp
    ${SRCROOT}/thread_local_storage.cpp
    ${SRCROOT}/thread_stacks.cpp
    ${SRCROOT}/../user/boot_picture/frame_file.cpp
    ${SRCROOT}/../user/boot_picture/layout.cpp
    ${SRCROOT}/../user/boot_picture/painter.cpp
    ${SRCROOT}/../user/calendar.cpp
    ${SRCROOT}/../user/text/font_data.cpp
    ${SRCROOT}/../user/text/utf8.cpp
    ${SRCROOT}/../user/keymap/keymap.cpp
    ${SRCROOT}/../user/vt/screen.cpp
    ${SRCROOT}/time/monotonic.cpp
    ${SRCROOT}/time/timer.cpp
    ${SRCROOT}/time/wall_clock.cpp
    ${SERIAL_SRC}
    ${TIMER_SRC}
    ${VIRTUAL_MEMORY_SRC}
    ${EXCEPTION_SRC}
    ${SCHEDULER_CONTEXT_SRC}
    ${SRCROOT}/framebuffer/console_font.c
    ${SRCROOT}/framebuffer/framebuffer.cpp
    ${SRCROOT}/framebuffer/graphics_mode.cpp
    ${SRCROOT}/framebuffer/term.cpp
    ${SRCROOT}/filesystem/initramfs.cpp
    ${SRCROOT}/filesystem/core_driver.cpp
    ${SRCROOT}/filesystem/core_host.cpp
    ${SRCROOT}/filesystem/path.cpp
    ${SRCROOT}/filesystem/path_walk.cpp
    ${SRCROOT}/storage/cache_sizing.cpp
    ${SRCROOT}/storage/controllers.cpp
    ${SRCROOT}/storage/completion_deadline.cpp
    ${SRCROOT}/storage/core_block_device.cpp
    ${SRCROOT}/storage/disk.cpp
    ${SRCROOT}/storage/page_cache.cpp
    ${SRCROOT}/storage/ahci/fis.cpp
    ${SRCROOT}/storage/ahci/hba.cpp
    ${SRCROOT}/storage/ahci/port.cpp
    ${SRCROOT}/storage/ahci/probe.cpp
    ${SRCROOT}/storage/ahci/register_wait.cpp
    ${SRCROOT}/storage/ata/identify.cpp
    ${SRCROOT}/storage/nvme/command.cpp
    ${SRCROOT}/storage/nvme/controller.cpp
    ${SRCROOT}/storage/nvme/identify.cpp
    ${SRCROOT}/storage/nvme/namespace.cpp
    ${SRCROOT}/storage/nvme/probe.cpp
    ${SRCROOT}/storage/nvme/queue.cpp
    ${SRCROOT}/storage/pci_hardware.cpp
    ${SRCROOT}/storage/probe_wait.cpp
    ${SRCROOT}/storage/virtio_disk.cpp
    ${SRCROOT}/storage/write_policy.cpp
    ${SRCROOT}/storage/worker.cpp
    ${SRCROOT}/network/address.cpp
    ${SRCROOT}/network/arp.cpp
    ${SRCROOT}/network/checksum.cpp
    ${SRCROOT}/network/device.cpp
    ${SRCROOT}/network/e1000e/controller.cpp
    ${SRCROOT}/network/e1000e/nic.cpp
    ${SRCROOT}/network/e1000e/rings.cpp
    ${SRCROOT}/network/ethernet.cpp
    ${SRCROOT}/network/icmp.cpp
    ${SRCROOT}/network/icmpv6.cpp
    ${SRCROOT}/network/interface.cpp
    ${SRCROOT}/network/ip.cpp
    ${SRCROOT}/network/ipv4.cpp
    ${SRCROOT}/network/ipv6.cpp
    ${SRCROOT}/network/name_servers.cpp
    ${SRCROOT}/network/neighbor_cache.cpp
    ${SRCROOT}/network/neighbor_discovery.cpp
    ${SRCROOT}/network/settings.cpp
    ${SRCROOT}/network/socket.cpp
    ${SRCROOT}/network/tcp.cpp
    ${SRCROOT}/network/tcp_connection.cpp
    ${SRCROOT}/network/udp.cpp
    ${SRCROOT}/virtio/pci_transport.cpp
    ${SRCROOT}/network/virtio_nic.cpp
    ${SRCROOT}/virtio/virtqueue.cpp
    ${SRCROOT}/filesystem/devices.cpp
    ${SRCROOT}/filesystem/procfs.cpp
    ${SRCROOT}/filesystem/tmpfs.cpp
    ${SRCROOT}/filesystem/drivers.cpp
    ${SRCROOT}/filesystem/filesystem.cpp
    ${SRCROOT}/filesystem/mount_table.cpp
    ${SRCROOT}/filesystem/type_registry.cpp
    ${SRCROOT}/filesystem/vfs.cpp
    ${SRCROOT}/elf/elf_loader.cpp
    ${SRCROOT}/input/input.cpp
    ${SRCROOT}/input/keyboard.cpp
    ${SRCROOT}/input/pointer.cpp
    ${SRCROOT}/boot_options.cpp
    ${SRCROOT}/kernel_runtime.cpp
    ${SRCROOT}/kernel.cpp
)

if (FEATHEROS_PROBE)
    list(APPEND SRC ${SRCROOT}/network/e1000e/debug_request.cpp)
endif ()

if (FEATHEROS_KERNEL_TESTS)
    list(APPEND SRC ${SRCROOT}/kernel_test.cpp ${SRCROOT}/kernel_test_mode.cpp)
endif ()

target_sources(${KERNEL_BINARY} PRIVATE ${SRC})
target_link_libraries(${KERNEL_BINARY} PRIVATE featheros_cxx_headers featherdisk_core)

# The splash paints under display_lock from the timer tick, so its per-pixel code and the row copy
# it ends in are optimized in Debug too (design M38, section 8); the toolchain's ISA flags stay.
if (CMAKE_BUILD_TYPE STREQUAL "Debug")
    set_source_files_properties(
        ${SRCROOT}/../user/boot_picture/frame_file.cpp
        ${SRCROOT}/../user/boot_picture/layout.cpp
        ${SRCROOT}/../user/boot_picture/painter.cpp
        ${SRCROOT}/string/copy_forward.cpp
        TARGET_DIRECTORY ${KERNEL_BINARY}
        PROPERTIES COMPILE_OPTIONS "-O2")
endif ()
