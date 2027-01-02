#!/usr/bin/env python3
"""Runs the QEMU matrix: builds each architecture and build type once, then
boots the cases side by side, each with its own ISO, disk and session under
build/matrix/<case>/."""

import argparse
import concurrent.futures
import fcntl
import os
import subprocess
import sys
import threading
import time

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD_SCRIPT = os.path.join(REPO_ROOT, "build.sh")
MATRIX_DIR = os.path.join(REPO_ROOT, "build", "matrix")
TOGGLES = (
    "PANIC_TEST",
    "EXCEPTION_TEST",
    "INTERRUPT_TEST",
    "MEMORY_TEST",
    "IPC_TEST",
    "SECURITY_TEST",
    "HEADROOM_TEST",
    "MEMFILL_TEST",
    "TOOLCHAIN_TEST",
    "SDK_TEST",
    "SDK_GUI_TEST",
    "CXX_EH_TEST",
    "CXX_EH_DEVICE_TEST",
    "CXX_CORPUS_TEST",
    "APP_TEST",
    "LLVM_LIBCXX_TEST",
    "LLD_TEST",
    "LLVM_AR_MC_TEST",
    "CLANG_TEST",
    "CLANGD_TEST",
    "CLANG_LINK_TEST",
    "CLANG_BIG_TEST",
    "CLANGXX_TEST",
    "CLANGXX_OPT_TEST",
    "CLANGXX_REAL_TEST",
    "PERF_TEST",
    "LAZY_ELF_TEST",
    "LLVMTOOLS_TEST",
    "SWIFT_PLUGIN_TEST",
    "SWIFT_FRONTEND_TEST",
    "SWIFT_EMBEDDED_TEST",
    "SWIFT_EMBEDDED_BIG_TEST",
    "SWIFT_FULL_TEST",
    "SWIFT_FULL_BIG_TEST",
    "SWIFT_FULL_PROBE_TEST",
    "SWIFT_MACRO_DEVICE_TEST",
    "SWIFT_INTEROP_TEST",
    "SWIFT_PROFILE_TEST",
    "SWIFT_GUI_DEVICE_TEST",
    "CODE_SWIFT_UI_TEST",
    "SWIFT_GAPS_TEST",
    "SWIFT_TOOLKIT_DIRECT_TEST",
    "SWIFT_PACKAGE_TEST",
    "SWIFT_LIMITS_TEST",
    "SWIFTDIAG_TEST",
    "SWIFT_FULL_BIG_OPT",
    "NINJA_TEST",
    "ZLIB_TEST",
    "GIT_TEST",
    "SSH_TEST",
    "MAKE_TEST",
    "CMAKE_TEST",
    "CMAKE_C_TEST",
    "PARALLEL_BUILD_TEST",
    "USERLAND_TEST",
    "SH_TEST",
    "ONDEVICE_BUILD_TEST",
    "ONDEVICE_REAL_TEST",
    "ONDEVICE_TOOLKIT_TEST",
    "CODE_BUILD_TEST",
    "CODE_WORKSPACE_TEST",
    "CODE_WINDOWS_TEST",
    "CODE_WINDOWS_RESTART_TEST",
    "CODE_CHECK_TEST",
    "CODE_LSP_TEST",
    "LSP_PROBE_TEST",
    "CODE_CMAKE_TEST",
    "CODE_DEBUG_TEST",
    "CODE_DEBUG_CPP_TEST",
    "CODE_DEBUG_CLICK_TEST",
    "CODE_DEBUG_RELEASE_TEST",
    "CODE_DEBUG_STEP_TEST",
    "CODE_DEBUG_WATCH_TEST",
    "DEV_UX_TEST",
    "BINTOOLS_TEST",
    "CODE_EDITOR_TEST",
    "CODE_TERMINAL_TEST",
    "DOCS_TEST",
    "MIGRATION_TEST",
    "TRACE_TEST",
    "FDB_TEST",
    "FDB_SOURCE_TEST",
    "FDB_ATTACH_TEST",
    "TIMER_TEST",
    "SCHEDULER_TEST",
    "USER_PREEMPTION_TEST",
    "SMP_TEST",
    "STORAGE_TEST",
    "NETWORK_TEST",
    "CALC_TEST",
    "TIMEZONE_TEST",
    "SHELL_TEST",
    "INPUT_TEST",
    "KEYMAP_TEST",
    "ROOT_TEST",
    "ROOT_DISK_TEST",
    "GRAPHICS_TEST",
    "DUNGEON_TEST",
    "GAMES_DESKTOP",
    "FONTS_TEST",
    "PIXELS_TEST",
    "SPLASH_TEST",
    "COMPOSITOR_TEST",
    "COMPOSITOR_HOSTILE_TEST",
    "WM_TEST",
    "COMPOSITOR_STATS_TEST",
    "ELEMENTS_TEST",
    "ACCESS_TEST",
    "SHELL_UI_TEST",
    "POLISH_TEST",
    "SESSION_TEST",
    "APPS_TEST",
    "SCREENSHOT_TEST",
    "SCREEN_SIZE_TEST",
    "SCREEN_RESIZE_TEST",
    "PCI_TEST",
    "USB_TEST",
    "USB_KEYS_TEST",
    "USB_FALLBACK_TEST",
    "USB_HUB_TEST",
    "USB_TABLET_TEST",
    "USB_STORAGE_TEST",
    "USB_STORAGE_HOTPLUG_TEST",
    "USB_STORAGE_LARGE_TEST",
    "FAT32_TEST",
    "EXFAT_TEST",
    "USB_STICK_TEST",
    "NVME_TEST",
    "NVME_NAMESPACES_TEST",
    "AHCI_TEST",
    "STORAGE_POLICY_TEST",
    "NODISK_TEST",
    "RECOVERY_TEST",
    "LOGIN_TEST",
    "LOGIN_FALLBACK_TEST",
    "X86_UEFI",
)
# Rough minutes each kind of case takes, so the longest start first.
WEIGHTS = {
    "SHELL_TEST": 3,
    "NETWORK_TEST": 3,
    "STORAGE_TEST": 2,
    "POWER_TEST": 1,
    "DUNGEON_TEST": 2,
    "FONTS_TEST": 1,
    "PIXELS_TEST": 2,
    "SPLASH_TEST": 2,
    "COMPOSITOR_TEST": 3,
    "COMPOSITOR_HOSTILE_TEST": 4,
    "WM_TEST": 4,
    "COMPOSITOR_STATS_TEST": 3,
    "ELEMENTS_TEST": 3,
    "ACCESS_TEST": 2,
    "SHELL_UI_TEST": 3,
    "POLISH_TEST": 3,
    "SESSION_TEST": 4,
    "APPS_TEST": 3,
    "SCREENSHOT_TEST": 2,
    "SCREEN_SIZE_TEST": 1,
    "SCREEN_RESIZE_TEST": 1,
    "IPC_TEST": 2,
    "SECURITY_TEST": 2,
    "MEMFILL_TEST": 4,
    "LOGIN_TEST": 2,
    "LOGIN_FALLBACK_TEST": 2,
}


class Case:
    def __init__(self, name, arch, build_type="Debug", **settings):
        self.name = name
        self.arch = arch
        self.build_type = build_type
        self.settings = settings

    def Weight(self):
        return max(
            (WEIGHTS.get(key, 0) for key in self.settings), default=0
        ) + (1 if self.build_type == "Release" else 0)


def Both(number, name, **settings):
    return [
        Case(f"{number:02d}_x86_64_{name}", "x86_64", **settings),
        Case(f"{number + 1:02d}_aarch64_{name}", "aarch64", **settings),
    ]


def Each(number, x86_64_name, aarch64_name, **settings):
    return [
        Case(f"{number:02d}_x86_64_{x86_64_name}", "x86_64", **settings),
        Case(
            f"{number + 1:02d}_aarch64_{aarch64_name}", "aarch64", **settings
        ),
    ]


ON = "ON"
CASES = [
    *Each(1, "panic_reporting", "panic_reporting", PANIC_TEST=ON),
    *Each(
        3,
        "divide_error_reporting",
        "undefined_instruction_reporting",
        EXCEPTION_TEST=ON,
    ),
    Case("05_x86_64_normal_boot", "x86_64"),
    Case("06_x86_64_pit_interrupt", "x86_64", INTERRUPT_TEST=ON),
    Case("07_aarch64_normal_boot", "aarch64"),
    Case("08_aarch64_gic_interrupt", "aarch64", INTERRUPT_TEST=ON),
    *Both(9, "memory", MEMORY_TEST=ON),
    *Both(11, "timer", TIMER_TEST=ON),
    *Both(13, "input", INPUT_TEST=ON),
    *Both(15, "cooperative_scheduler", SCHEDULER_TEST=ON),
    *Both(17, "user_mode_preemption", USER_PREEMPTION_TEST=ON),
    *Both(19, "calculator_command", CALC_TEST=ON),
    *Both(21, "shell_programs", SHELL_TEST=ON),
    *Both(23, "smp_scheduling", SMP_TEST=ON),
    # QEMU's max CPU has SMEP/SMAP/RDRAND or PAN/RNDR, so user programs run
    # under them.
    *Both(25, "shell_with_cpu_protections", SHELL_TEST=ON, QEMU_CPU="max"),
    *Both(27, "storage_persistence", STORAGE_TEST=ON),
    *Both(29, "storage_on_gpt_disk", STORAGE_TEST=ON, DISK_LAYOUT="gpt"),
    *Both(31, "shutdown", POWER_TEST="shutdown"),
    *Both(33, "reboot", POWER_TEST="reboot"),
    *Both(35, "network", NETWORK_TEST=ON),
    *Both(540, "network_e1000e", NETWORK_TEST=ON, NIC="e1000e"),
    # Optimization can expose what -O0 hides, such as a missing volatile.
    *Both(37, "shell_release", SHELL_TEST=ON, build_type="Release"),
    *Both(39, "ext3_root", ROOT_TEST=ON, KERNEL_ROOT="vda3"),
    *Both(41, "unusable_root", ROOT_TEST=ON, KERNEL_ROOT="vda9"),
    *Both(43, "ext2_root", ROOT_TEST=ON, KERNEL_ROOT="vda6"),
    *Both(45, "empty_ext4_root", ROOT_TEST=ON, KERNEL_ROOT="vda1"),
    *Both(47, "graphics", GRAPHICS_TEST=ON),
    *Both(49, "dungeon", DUNGEON_TEST=ON),
    *Both(51, "fonts", FONTS_TEST=ON),
    *Both(53, "pci", PCI_TEST=ON),
    *Both(55, "usb", USB_TEST=ON),
    *Both(57, "usb_keys", USB_KEYS_TEST=ON),
    *Both(59, "usb_fallback", USB_FALLBACK_TEST=ON),
    *Both(61, "usb_hub", USB_HUB_TEST=ON),
    # OVMF instead of SeaBIOS; skipped when no edk2 x86-64 firmware is found.
    Case("63_x86_64_usb_uefi", "x86_64", USB_TEST=ON, X86_UEFI=ON),
    *Both(64, "nodisk", NODISK_TEST=ON),
    *Both(66, "usb_storage", USB_STORAGE_TEST=ON),
    *Both(68, "usb_storage_hotplug", USB_STORAGE_HOTPLUG_TEST=ON),
    *Both(70, "usb_storage_large", USB_STORAGE_LARGE_TEST=ON),
    *Both(420, "fat32", FAT32_TEST=ON),
    *Both(422, "exfat", EXFAT_TEST=ON),
    # The make_usb_stick.sh image booted from a USB drive; skipped like 63.
    Case("72_x86_64_usb_stick_uefi", "x86_64", USB_STICK_TEST=ON, X86_UEFI=ON),
    Case(
        "601_x86_64_usb_stick_tools_uefi",
        "x86_64",
        USB_STICK_TEST=ON,
        X86_UEFI=ON,
        USB_STICK_PART="tools",
    ),
    # The stick carries clang, ld.lld, the SDK and headers: compile, link, run.
    Case(
        "652_x86_64_usb_stick_clang_uefi",
        "x86_64",
        USB_STICK_TEST=ON,
        X86_UEFI=ON,
        USB_STICK_PART="clang",
    ),
    Case(
        "311_x86_64_usb_stick_desktop_uefi",
        "x86_64",
        USB_STICK_TEST=ON,
        X86_UEFI=ON,
        USB_STICK_PART="desktop",
    ),
    # The dev stick's default entry mounts the tools partition at /opt.
    Case(
        "836_x86_64_usb_stick_devdesktop_uefi",
        "x86_64",
        USB_STICK_TEST=ON,
        X86_UEFI=ON,
        USB_STICK_PART="devdesktop",
    ),
    *Both(74, "nvme", NVME_TEST=ON),
    *Both(76, "nvme_namespaces", NVME_NAMESPACES_TEST=ON),
    *Both(78, "nvme_without_usb", NVME_TEST=ON, KERNEL_USB="off"),
    *Both(80, "ahci", AHCI_TEST=ON),
    *Both(82, "storage_policy", STORAGE_POLICY_TEST=ON, KERNEL_STORAGE="ro"),
    *Both(84, "nvme_release", NVME_TEST=ON, build_type="Release"),
    # The root on NVMe and AHCI.
    *Both(
        86,
        "nvme_root",
        ROOT_DISK_TEST=ON,
        DISK_BUS="nvme",
        KERNEL_ROOT="nvme0n1p3",
    ),
    *Both(
        88, "ahci_root", ROOT_DISK_TEST=ON, DISK_BUS="ahci", KERNEL_ROOT="sda1"
    ),
    *Both(
        90,
        "nvme_4k_root",
        ROOT_DISK_TEST=ON,
        DISK_BUS="nvme4k",
        KERNEL_ROOT="nvme0n1p1",
    ),
    *Both(
        92,
        "nvme_root_readonly",
        ROOT_DISK_TEST=ON,
        DISK_BUS="nvme",
        KERNEL_ROOT="nvme0n1p1",
        KERNEL_STORAGE="ro",
    ),
    *Both(94, "nvme_no_default_root", ROOT_DISK_TEST=ON, DISK_BUS="nvme"),
    *Both(96, "missing_root_disk", ROOT_DISK_TEST=ON, KERNEL_ROOT="nvme0n1p3"),
    *Both(
        98,
        "nvme_unusable_root",
        ROOT_DISK_TEST=ON,
        DISK_BUS="nvme",
        KERNEL_ROOT="nvme0n1p9",
    ),
    # The desktop's test card at 1024x768 (100, 101), at 1920x1080 (116, 117).
    *Both(100, "pixels", PIXELS_TEST=ON),
    # A large screen; on AArch64 the kernel sets the mode through ramfb.
    Case(
        "102_x86_64_screen_size",
        "x86_64",
        SCREEN_SIZE_TEST=ON,
        SCREEN="1920x1080",
    ),
    Case(
        "103_aarch64_screen_size",
        "aarch64",
        SCREEN_SIZE_TEST=ON,
        SCREEN="1920x1080",
    ),
    # virtio-gpu 2D: the kernel sets the mode through the device (G1).
    Case(
        "860_x86_64_screen_virtio_gpu",
        "x86_64",
        SCREEN_SIZE_TEST=ON,
        SCREEN="1920x1080",
        DISPLAY_DEVICE="virtio-gpu",
    ),
    Case(
        "861_aarch64_screen_virtio_gpu",
        "aarch64",
        SCREEN_SIZE_TEST=ON,
        SCREEN="1920x1080",
        DISPLAY_DEVICE="virtio-gpu",
    ),
    Case(
        "862_aarch64_screen_virtio_gpu_odd",
        "aarch64",
        SCREEN_SIZE_TEST=ON,
        SCREEN="1366x768",
        DISPLAY_DEVICE="virtio-gpu",
    ),
    Case(
        "863_x86_64_screen_resize",
        "x86_64",
        SCREEN_RESIZE_TEST=ON,
        SCREEN="1920x1080",
        DISPLAY_DEVICE="virtio-gpu",
    ),
    Case(
        "864_aarch64_screen_resize",
        "aarch64",
        SCREEN_RESIZE_TEST=ON,
        SCREEN="1920x1080",
        DISPLAY_DEVICE="virtio-gpu",
    ),
    *Both(
        867,
        "screen_resize_top",
        SCREEN_RESIZE_TEST=ON,
        SCREEN_RESIZE_TOP="1",
        SCREEN="1920x1080",
        DISPLAY_DEVICE="virtio-gpu",
    ),
    *Both(
        879,
        "screen_resize_top_live",
        SCREEN_RESIZE_TEST=ON,
        SCREEN_RESIZE_TOP="live",
        SCREEN="1920x1080",
        DISPLAY_DEVICE="virtio-gpu",
    ),
    *Both(
        869,
        "panic_virtio_gpu",
        SPLASH_TEST=ON,
        SPLASH_PART="panic_late",
        SCREEN="1280x720",
        DISPLAY_DEVICE="virtio-gpu",
    ),
    *Both(
        865,
        "wm_mode",
        WM_TEST=ON,
        WM_PART="mode",
        SCREEN="1920x1080",
        DISPLAY_DEVICE="virtio-gpu",
    ),
    Case("104_x86_64_usb_tablet", "x86_64", USB_TABLET_TEST=ON),
    Case("105_aarch64_usb_tablet", "aarch64", USB_TABLET_TEST=ON),
    # The compositor's wallpaper and pointer against guirender desktop.
    *Both(106, "compositor", COMPOSITOR_TEST=ON),
    Case(
        "108_x86_64_compositor_1080p",
        "x86_64",
        COMPOSITOR_TEST=ON,
        SCREEN="1920x1080",
    ),
    # Interface scale 200% (M45 E3, T23): the same run at twice the size.
    Case(
        "108a_x86_64_compositor_1080p_scale2",
        "x86_64",
        COMPOSITOR_TEST=ON,
        COMPOSITOR_SCALE="2000",
        SCREEN="1920x1080",
    ),
    Case(
        "109_x86_64_compositor_release",
        "x86_64",
        build_type="Release",
        COMPOSITOR_TEST=ON,
    ),
    Case(
        "110_aarch64_screen_odd",
        "aarch64",
        SCREEN_SIZE_TEST=ON,
        SCREEN="1366x768",
    ),
    # Beyond QEMU's 12000 lines, so the kernel keeps the firmware's 800x600.
    Case(
        "111_aarch64_screen_fallback",
        "aarch64",
        SCREEN_SIZE_TEST=ON,
        SCREEN="16384x16384",
        SCREEN_GRANTED="800x600",
    ),
    Case(
        "112_aarch64_compositor_1080p",
        "aarch64",
        COMPOSITOR_TEST=ON,
        SCREEN="1920x1080",
    ),
    # Shared memory and local sockets: shmtest and unixtest in one boot.
    *Both(113, "ipc", IPC_TEST=ON),
    Case(
        "115_x86_64_ipc_release", "x86_64", build_type="Release", IPC_TEST=ON
    ),
    Case(
        "116_x86_64_pixels_1080p", "x86_64", PIXELS_TEST=ON, SCREEN="1920x1080"
    ),
    Case(
        "117_aarch64_pixels_1080p",
        "aarch64",
        PIXELS_TEST=ON,
        SCREEN="1920x1080",
    ),
    # Processes started while the shutdown stops the others must be refused.
    *Both(118, "shutdown_race", POWER_TEST="race"),
    # The compositor against clients that misbehave on purpose (M39 T14).
    *Both(120, "compositor_hostile", COMPOSITOR_HOSTILE_TEST=ON),
    # Window management (M40): the decorated windows and the window menu
    # (WM_PART=frames) at 1024x768 on both architectures, at 1920x1080 on both
    # and once in Release, Force Quit of a hung client (WM_PART=forcequit) and
    # the eight handles with clients that answer in their own ways
    # (WM_PART=resize) and the zones (WM_PART=zones) on both, all against
    # guirender desktop.
    *Both(180, "wm_frames", WM_TEST=ON, WM_PART="frames"),
    Case(
        "182_x86_64_wm_frames_1080p",
        "x86_64",
        WM_TEST=ON,
        WM_PART="frames",
        SCREEN="1920x1080",
    ),
    Case(
        "183_aarch64_wm_frames_1080p",
        "aarch64",
        WM_TEST=ON,
        WM_PART="frames",
        SCREEN="1920x1080",
    ),
    Case(
        "184_x86_64_wm_frames_release",
        "x86_64",
        build_type="Release",
        WM_TEST=ON,
        WM_PART="frames",
    ),
    *Both(185, "wm_forcequit", WM_TEST=ON, WM_PART="forcequit"),
    # The handles and the size requests of a client that is slow, keeps its
    # size, resizes itself or is silent (WM_PART=resize).
    *Both(187, "wm_resize", WM_TEST=ON, WM_PART="resize"),
    # A drag into each zone with its preview, the Super arrows and the menu's
    # zones (WM_PART=zones), at both sizes on both architectures.
    *Both(189, "wm_zones", WM_TEST=ON, WM_PART="zones"),
    Case(
        "191_x86_64_wm_zones_1080p",
        "x86_64",
        WM_TEST=ON,
        WM_PART="zones",
        SCREEN="1920x1080",
    ),
    Case(
        "192_aarch64_wm_zones_1080p",
        "aarch64",
        WM_TEST=ON,
        WM_PART="zones",
        SCREEN="1920x1080",
    ),
    # Every transition held at 60 ms and at 200 ms (WM_PART=motion, M40 T15):
    # the Working pointer's drawings, the preview's edges, the minimize flight
    # and the fade of a client that dies, on both architectures, at 1920x1080
    # on both and once in Release.
    *Both(193, "wm_motion", WM_TEST=ON, WM_PART="motion"),
    Case(
        "195_x86_64_wm_motion_1080p",
        "x86_64",
        WM_TEST=ON,
        WM_PART="motion",
        SCREEN="1920x1080",
    ),
    Case(
        "196_aarch64_wm_motion_1080p",
        "aarch64",
        WM_TEST=ON,
        WM_PART="motion",
        SCREEN="1920x1080",
    ),
    Case(
        "197_x86_64_wm_motion_release",
        "x86_64",
        build_type="Release",
        WM_TEST=ON,
        WM_PART="motion",
    ),
    # Workspaces (WM_PART=spaces, M40 T16, T17): the digit keys, the menu's
    # Move to and the switch held at 60 ms, on both architectures and at
    # 1920x1080 on both.
    *Both(198, "wm_spaces", WM_TEST=ON, WM_PART="spaces"),
    Case(
        "200_x86_64_wm_spaces_1080p",
        "x86_64",
        WM_TEST=ON,
        WM_PART="spaces",
        SCREEN="1920x1080",
    ),
    Case(
        "201_aarch64_wm_spaces_1080p",
        "aarch64",
        WM_TEST=ON,
        WM_PART="spaces",
        SCREEN="1920x1080",
    ),
    # The shell's layers (WM_PART=layers, M42 T6 and T7): the zones a stand-in
    # for the shell reserves, its boxes and shadows under the pointer, and the
    # grace after its end, on both architectures.
    *Both(202, "wm_layers", WM_TEST=ON, WM_PART="layers"),
    # The switcher (WM_PART=switcher, M40 T19, T20): minimized windows come
    # back through it, the keys, the click and the cancels, on both
    # architectures and at 1920x1080 on x86-64.
    *Both(204, "wm_switcher", WM_TEST=ON, WM_PART="switcher"),
    Case(
        "206_x86_64_wm_switcher_1080p",
        "x86_64",
        WM_TEST=ON,
        WM_PART="switcher",
        SCREEN="1920x1080",
    ),
    # The overview (WM_PART=overview, M40 T21, T22): Super+O over three and
    # over four windows, its fade held, and its closes, on both architectures
    # and at 1920x1080 on x86-64.
    *Both(207, "wm_overview", WM_TEST=ON, WM_PART="overview"),
    Case(
        "209_x86_64_wm_overview_1080p",
        "x86_64",
        WM_TEST=ON,
        WM_PART="overview",
        SCREEN="1920x1080",
    ),
    # Robustness (WM_PART=robust, M40 T23): 50 clients killed mid-resize and
    # the hostile modes under a drag, the switcher, the overview and held
    # transitions, Alt+F2 in each; on both architectures and once in Release.
    *Both(210, "wm_robust", WM_TEST=ON, WM_PART="robust"),
    # The switcher and the overview at 1920x1080 on AArch64 (x86-64 has them
    # in cases 206 and 209), and the parts that have no Release case yet.
    Case(
        "212_aarch64_wm_switcher_1080p",
        "aarch64",
        WM_TEST=ON,
        WM_PART="switcher",
        SCREEN="1920x1080",
    ),
    Case(
        "213_aarch64_wm_overview_1080p",
        "aarch64",
        WM_TEST=ON,
        WM_PART="overview",
        SCREEN="1920x1080",
    ),
    *[
        Case(
            f"{number}_x86_64_wm_{part}_release",
            "x86_64",
            build_type="Release",
            WM_TEST=ON,
            WM_PART=part,
        )
        for number, part in (
            (214, "robust"),
            (215, "switcher"),
            (216, "overview"),
            (217, "spaces"),
            (218, "zones"),
            (219, "resize"),
        )
    ],
    # The shell link and Force Quit (WM_PART=shell, M42 1.5, T8 and T9): a
    # stand-in for the shell asks for what it must not get, and Force Quit
    # meets an app that answers and one that hangs.
    *Both(220, "wm_shell", WM_TEST=ON, WM_PART="shell"),
    # The shell process under desktop (SHELL_UI_PART=bar and dock, M42 A1f,
    # T22): the bar's and the dock's layers, the window between them, a layer
    # refused to an app, and a killed shell started again.
    *Both(222, "shell_ui_bar", SHELL_UI_TEST=ON, SHELL_UI_PART="bar"),
    *Both(224, "shell_ui_dock", SHELL_UI_TEST=ON, SHELL_UI_PART="dock"),
    # The desk's icons and its root menu (SHELL_UI_PART=icons, M42b A7b, T19
    # and T29): three icons, a right press on the bare desk, a double click.
    *Both(350, "shell_ui_icons", SHELL_UI_TEST=ON, SHELL_UI_PART="icons"),
    # Customize mode (SHELL_UI_PART=customize, M42b A8b, T20 and T30): the
    # bar's cross and drag, the dock's cross, Escape, and the settings read
    # back.
    *Both(
        360, "shell_ui_customize", SHELL_UI_TEST=ON, SHELL_UI_PART="customize"
    ),
    # A dock that hides itself (SHELL_UI_PART=autohide, M42b).
    *Both(
        440, "shell_ui_autohide", SHELL_UI_TEST=ON, SHELL_UI_PART="autohide"
    ),
    # The battery item (SHELL_UI_PART=battery): listed in bar.items, with a
    # fixed value.
    *Both(890, "shell_ui_battery", SHELL_UI_TEST=ON, SHELL_UI_PART="battery"),
    # The Feather popover (SHELL_UI_PART=feather, M42 A4, T50).
    # Drags to the dock and the desk's icons (SHELL_UI_PART=drag, D7).
    *Both(460, "shell_ui_drag", SHELL_UI_TEST=ON, SHELL_UI_PART="drag"),
    *Both(346, "shell_ui_feather", SHELL_UI_TEST=ON, SHELL_UI_PART="feather"),
    # The almost-full and quit-unexpectedly notices (M45 N2, T42).
    *Both(254, "polish_states", POLISH_TEST=ON, POLISH_PART="states"),
    # The desktop at 200% against guirender (M45 Q4, T46).
    *Both(
        312,
        "polish_scale",
        POLISH_TEST=ON,
        POLISH_PART="scale",
        SCALE="200",
        SCREEN="1920x1080",
    ),
    # The same at 125% and 150% (M52.2).
    *Both(
        550,
        "polish_scale125",
        POLISH_TEST=ON,
        POLISH_PART="scale",
        SCALE="125",
        SCREEN="1920x1080",
    ),
    *Both(
        552,
        "polish_scale150",
        POLISH_TEST=ON,
        POLISH_PART="scale",
        SCALE="150",
        SCREEN="1920x1080",
    ),
    # The default screen at 1920x1080 against guirender (M42 A10, T33).
    Case(
        "226_x86_64_shell_ui_1080p",
        "x86_64",
        SHELL_UI_TEST=ON,
        SHELL_UI_PART="screen",
        SCREEN="1920x1080",
    ),
    # Notes and Calculator under desktop (APPS_PART=notes, M44 T47): 12 x 12 by
    # keys and 7 x 8 by clicks read from the calculator's --log file; Notes
    # saves, the file's bytes by debugfs; closing with changes asks.
    *Both(238, "apps_notes", APPS_TEST=ON, APPS_PART="notes"),
    # Task Manager under desktop (APPS_PART=tasks, D2b): the window opens, the
    # Performance tab is selected by keys, and Super+W closes the window.
    *Both(320, "apps_tasks", APPS_TEST=ON, APPS_PART="tasks"),
    # Task Manager's Services tab (APPS_PART=tasks-admin, admin-ui B1): Stop
    # with a wrong password shows "Not changed", then Stop dhcp and Start
    # httpd with the password typed into the real dialog; `service list` over
    # serial after the desktop ends.
    *Both(407, "apps_tasks_admin", APPS_TEST=ON, APPS_PART="tasks-admin"),
    # Settings' administrator rows (APPS_PART=settings-admin, admin-ui D1):
    # Web server on, Change Password and back, and a DNS server through the
    # real dialog; `fetch` and `sudo -S` over serial, resolv.conf by debugfs.
    *Both(
        405, "apps_settings_admin", APPS_TEST=ON, APPS_PART="settings-admin"
    ),
    # Files under desktop (APPS_PART=files, M44 B2): New Folder, Rename,
    # Move to the Trash and Delete Now (Shift+Delete and its question) by
    # keys; /home, the trash's files and info and the listings logged by
    # --log read by debugfs after e2fsck.
    *Both(888, "apps_files", APPS_TEST=ON, APPS_PART="files"),
    # Files New Window opens a window of the same process (APPS_PART=filesnew).
    *Both(453, "apps_filesnew", APPS_TEST=ON, APPS_PART="filesnew"),
    # Files View > as List and Sort By > Size from the bar's menus
    # (APPS_PART=fileslist).
    *Both(458, "apps_fileslist", APPS_TEST=ON, APPS_PART="fileslist"),
    # Settings panes pushed and popped by the back button, Go > Back and
    # Escape (APPS_PART=settings-nav, nav-controller N5).
    *Both(462, "apps_settings_nav", APPS_TEST=ON, APPS_PART="settings-nav"),
    # Settings' Display pane on the one-mode firmware framebuffer: the
    # resolution row is disabled with its note (APPS_PART=settings-display,
    # A4).
    *Both(
        875,
        "apps_settings_display",
        APPS_TEST=ON,
        APPS_PART="settings-display",
    ),
    *Both(
        877,
        "apps_settings_display_virtio",
        APPS_TEST=ON,
        APPS_PART="settings-display",
        SCREEN="1280x720",
        DISPLAY_DEVICE="virtio-gpu",
    ),
    *Both(
        871,
        "apps_settings_mode_keep",
        APPS_TEST=ON,
        APPS_PART="settings-mode-keep",
        SCREEN="1280x720",
        DISPLAY_DEVICE="virtio-gpu",
    ),
    *Both(
        873,
        "apps_settings_mode_revert",
        APPS_TEST=ON,
        APPS_PART="settings-mode-revert",
        SCREEN="1280x720",
        DISPLAY_DEVICE="virtio-gpu",
    ),
    # Files drag and drop (APPS_PART=files-drag): two windows, a move, a
    # Replace, a drop on the Trash, read back by debugfs.
    *Both(450, "apps_files_drag", APPS_TEST=ON, APPS_PART="files-drag"),
    # Viewer under desktop (APPS_PART=viewer, V2): a PNG on the disk is opened
    # from Files by a double click that uitest makes; the window's title and
    # its screenshot's pixels are checked, the screenshot read by debugfs.
    *Both(256, "apps_viewer", APPS_TEST=ON, APPS_PART="viewer"),
    # The same with a 4:2:0 baseline JPEG (viewer V4).
    *Both(430, "apps_viewer_jpeg", APPS_TEST=ON, APPS_PART="viewer-jpeg"),
    # Documents opened from Files while Notes and the Viewer run go to the
    # running process (APPS_PART=deliver, M51.2).
    *Both(520, "apps_deliver", APPS_TEST=ON, APPS_PART="deliver"),
    # A file dropped on a confined app through the portal, read-only, no
    # path, and no second take (docs/design/drag-and-drop.md 9).
    *Both(470, "apps_portaldrop", APPS_TEST=ON, APPS_PART="portaldrop"),
    *Both(500, "apps_grants", APPS_TEST=ON, APPS_PART="grants"),
    # folder-grants.md D8: injected input and accessibility actions cannot
    # answer the portal's Full Disk Access dialog.
    *Both(502, "apps_fullaccess", APPS_TEST=ON, APPS_PART="fullaccess"),
    # speedtest against the harness's HTTP server, over both versions, with a
    # body that never ends stopped by -t.
    *Both(570, "speedtest", NETWORK_TEST=ON, NETWORK_PART="speedtest"),
    # getrandom, /dev/urandom, arc4random and /proc/entropy (D7 stage 1).
    *Both(580, "entropy", NETWORK_TEST=ON, NETWORK_PART="entropy"),
    # the ssh contract (/opt/bin/ssh, ssh-keygen) against a host dropbear
    # server (D7 S1).
    *Both(582, "ssh", SSH_TEST=ON),
    # fetch over https against a host TLS server with a throwaway CA: TLS 1.3
    # and 1.2, a big body, an unknown root, a wrong host name and a downgrade
    # redirect refused (D7 stage 2).
    *Both(590, "tls", NETWORK_TEST=ON, NETWORK_PART="tls"),
    # The remote probe (a PROBE_BUILD=ON image) on an e1000e: init starts it,
    # it reaches the harness's probe server through slirp and runs nicdbg,
    # signed both ways.
    *Both(
        572,
        "network_probe",
        NETWORK_TEST=ON,
        NETWORK_PART="probe",
        NIC="e1000e",
        build_type="Probe",
    ),
    # Eject in Files under desktop (APPS_PART=files-usb, U2b): uitest
    # right-clicks the stick's row and takes Eject; the kernel's line, the
    # places line and the mounts line of Files' --log show the stick gone.
    *Both(258, "apps_files_usb", APPS_TEST=ON, APPS_PART="files-usb"),
    # The file portal (S8-2, S8-3): a confined program (portal) and Notes
    # (portalnotes) open and save through its dialog, driven by uitest.
    *Both(472, "apps_portal", APPS_TEST=ON, APPS_PART="portal"),
    *Both(474, "apps_portalnotes", APPS_TEST=ON, APPS_PART="portalnotes"),
    # Code started by desktop as the person: Open Folder shows the chooser and
    # Choose opens the folder (APPS_PART=codefolder).
    *Both(904, "apps_codefolder", APPS_TEST=ON, APPS_PART="codefolder"),
    # Settings under desktop (APPS_PART=settings, M44 C2, C4): the mode is set
    # to Light by keys (the window turns light and desktop.conf holds it, read
    # by debugfs), Super+W closes the window and Super+, opens it again.
    *Both(240, "apps_settings", APPS_TEST=ON, APPS_PART="settings"),
    # Sound for the person's own desktop programs (APPS_PART=sound).
    *Both(886, "apps_sound", APPS_TEST=ON, APPS_PART="sound"),
    # Settings' search, snapping, wrap, 24-hour and Auto rows
    # (APPS_PART=settings-more): each reached by search and changed by keys;
    # wm.snap, workspaces.wrap, clock.24h and theme.mode in desktop.conf.
    *Both(412, "apps_settings_more", APPS_TEST=ON, APPS_PART="settings-more"),
    # Terminal under desktop (APPS_PART=terminal, M44 A4): echo, vi, top, a
    # 1 MiB cat with a key typed, and a word copied by double click in one
    # window and pasted in the other; the screens logged by --log, read by
    # debugfs after e2fsck.
    *Both(250, "apps_terminal", APPS_TEST=ON, APPS_PART="terminal"),
    # Terminal, Files and Settings at once at 1920x1080 (APPS_PART=together,
    # M44 G1, T49): cat /dev/random for 10 s then Close, and the shell killed
    # under Settings.
    Case(
        "252_x86_64_apps_together_1080p",
        "x86_64",
        APPS_TEST=ON,
        APPS_PART="together",
        SCREEN="1920x1080",
    ),
    # The drag of M39 T15 at 1024x768 in Debug; the measuring runs are
    # tools/desktop_stats.py.
    *Both(122, "compositor_stats", COMPOSITOR_STATS_TEST=ON),
    # The boot splash's pictures against guirender boot, and its end in the
    # console (M38 T7, T8).
    *Both(124, "splash_frames", SPLASH_TEST=ON),
    Case(
        "126_x86_64_splash_frames_1080p",
        "x86_64",
        SPLASH_TEST=ON,
        SCREEN="1920x1080",
    ),
    Case(
        "127_aarch64_splash_frames_1080p",
        "aarch64",
        SPLASH_TEST=ON,
        SCREEN="1920x1080",
    ),
    Case(
        "128_x86_64_splash_frames_release",
        "x86_64",
        build_type="Release",
        SPLASH_TEST=ON,
    ),
    # Esc's log and the console switches (T9, T11), and what a panic shows
    # with the splash up, before the console starts, and from the timer with
    # the console, tty2 and a presenting program shown (T10).
    *Both(129, "splash_keys", SPLASH_TEST=ON, SPLASH_PART="keys"),
    *Both(131, "splash_panic", SPLASH_TEST=ON, SPLASH_PART="panic"),
    *Both(133, "panic_early", SPLASH_TEST=ON, SPLASH_PART="panic_early"),
    *Both(135, "panic_late", SPLASH_TEST=ON, SPLASH_PART="panic_late"),
    *Both(137, "panic_tty2", SPLASH_TEST=ON, SPLASH_PART="panic_tty2"),
    *Both(139, "panic_fb", SPLASH_TEST=ON, SPLASH_PART="panic_fb"),
    # A panic with the terminal left in a mess, and two CPUs panicking at once.
    *Both(143, "panic_modes", SPLASH_TEST=ON, SPLASH_PART="panic_modes"),
    *Both(145, "panic_two", SPLASH_TEST=ON, SPLASH_PART="panic_two"),
    # A program taking the screen from the splash, with the owner's end held
    # back, left free, and leaving before Shown (T12).
    *Both(147, "splash_handover", SPLASH_TEST=ON, SPLASH_PART="handover"),
    *Both(
        152,
        "splash_handover_free",
        SPLASH_TEST=ON,
        SPLASH_PART="handover_free",
    ),
    *Both(
        154,
        "splash_handover_early",
        SPLASH_TEST=ON,
        SPLASH_PART="handover_early",
    ),
    # The same with a console switch while the owner waits, and an owner that
    # did not ask to keep the screen.
    *Both(
        156,
        "splash_handover_switch",
        SPLASH_TEST=ON,
        SPLASH_PART="handover_switch",
    ),
    *Both(
        158,
        "splash_handover_blank",
        SPLASH_TEST=ON,
        SPLASH_PART="handover_blank",
    ),
    # A stalled boot before the console starts (x86-64), and a damaged
    # boot.ffbp (AArch64).
    Case(
        "141_x86_64_splash_stall",
        "x86_64",
        SPLASH_TEST=ON,
        SPLASH_PART="stall",
    ),
    Case(
        "142_aarch64_splash_damaged",
        "aarch64",
        SPLASH_TEST=ON,
        SPLASH_PART="damaged",
    ),
    # The toolkit's elements window under the compositor against guirender
    # elements (M41 T20).
    *Both(150, "elements", ELEMENTS_TEST=ON),
    # `uitest` with the Tester role against elements: dump, press, focus and a
    # toast ended by advanced time (C5b).
    *Both(315, "access", ACCESS_TEST=ON),
    # The screenshot keys, the selection, the toast's Show and the folder
    # setting (M49 T20, T23b, T24, T25).
    *Both(317, "screenshot", SCREENSHOT_TEST=ON),
    # The games in a full-screen window under desktop, with the console's
    # oracles (M44 T48): featherfall, wickdeep, then both in one session.
    *Both(340, "games_featherfall", GRAPHICS_TEST=ON, GAMES_DESKTOP=ON),
    *Both(342, "games_wickdeep", DUNGEON_TEST=ON, GAMES_DESKTOP=ON),
    *Both(344, "apps_games", APPS_TEST=ON, APPS_PART="games"),
    *Both(380, "timezone", TIMEZONE_TEST=ON),
    # The login and lock screens' clock in Asia/Kathmandu.
    *Both(400, "session_zone", SESSION_TEST=ON, SESSION_PART="zone"),
    # The same at 1920x1080 (M41 T23).
    *Both(170, "elements_1080p", ELEMENTS_TEST=ON, SCREEN="1920x1080"),
    # sectest's cases as user 1000 (security design T16 to T19, T21 to T23).
    *Both(881, "security", SECURITY_TEST=ON),
    Case(
        "883_x86_64_security_release",
        "x86_64",
        build_type="Release",
        SECURITY_TEST=ON,
    ),
    # A deep main stack, large page limits, an 8 KiB environment and a 16 KiB
    # command line, as uid 0.
    *Both(234, "headroom", HEADROOM_TEST=ON),
    # Children fill three quarters of 16 GiB, as uid 0, and give it all back.
    *Both(834, "memfill_16g", MEMFILL_TEST=ON, QEMU_MEMORY="16G"),
    # A second ext4 disk (FEATHERTOOLS) mounted at /opt (R3 plan).
    *Both(602, "toolchain", TOOLCHAIN_TEST=ON),
    # l1test against LLVM libc++ (tools/llvm/).
    *Both(604, "llvm_libcxx", LLVM_LIBCXX_TEST=ON),
    # A C and a C++ program built outside the tree against the SDK (H2).
    *Both(620, "sdk", SDK_TEST=ON),
    # C++ exceptions and RTTI in an SDK program (docs/plans/l3-eh.md).
    *Both(700, "cxx_eh", CXX_EH_TEST=ON),
    # The same test compiled and linked on the device by clang++ and ld.lld.
    *Both(702, "cxx_eh_device", CXX_EH_DEVICE_TEST=ON),
    # The same, compiled at -O2.
    *Both(780, "cxx_corpus", CXX_CORPUS_TEST=ON),
    *Both(704, "cxx_eh_device_o2", CXX_EH_DEVICE_TEST=ON, CXX_EH_OPT="-O2"),
    # The GUI template run under the desktop with uitest (H3).
    *Both(622, "sdk_gui", SDK_GUI_TEST=ON),
    # ld.lld, llvm-ar and llvm-mc by name from /opt/bin (on the PATH).
    *Both(606, "llvmtools", LLVMTOOLS_TEST=ON),
    # ld.lld on that disk links host-built objects; the result runs.
    *Both(608, "lld", LLD_TEST=ON),
    # llvm-ar round trip and llvm-mc assembling an object, on that disk.
    *Both(610, "llvm_ar_mc", LLVM_AR_MC_TEST=ON),
    # ninja runs an exported build.ninja on the toolchain disk (D2).
    *Both(640, "ninja", NINJA_TEST=ON),
    # zlib as libz.a: checksums, compress, gzip, a 1 MiB deflate (D4).
    *Both(740, "zlib", ZLIB_TEST=ON),
    # git runs local operations on a repository on the toolchain disk (D4).
    *Both(742, "git", GIT_TEST=ON),
    # git clone, push and pull over https and http through git-remote-https
    # against a host `git http-backend` with a throwaway CA (D7 stage 3).
    *Both(744, "git_https", GIT_TEST=ON, GIT_PART="https"),
    # git clone, push and pull over ssh against a host dropbear server (D7 S2).
    *Both(746, "git_ssh", GIT_TEST=ON, GIT_PART="ssh"),
    # make builds a C program from a Makefile with cc (B1 of the editor plan).
    *Both(804, "make", MAKE_TEST=ON),
    # cmake -G Ninja builds a C++ and a C project on the device (B2).
    *Both(806, "cmake", CMAKE_TEST=ON),
    *Both(832, "cmake_c", CMAKE_C_TEST=ON),
    *Both(820, "userland", USERLAND_TEST=ON),
    *Both(730, "sh", SH_TEST=ON),
    # ninja builds a C++ project on the device (D5 plan).
    *Both(720, "ondevice_build", ONDEVICE_BUILD_TEST=ON),
    *Both(722, "ondevice_real", ONDEVICE_REAL_TEST=ON),
    *Both(724, "ondevice_toolkit", ONDEVICE_TOOLKIT_TEST=ON),
    *Both(760, "devux", DEV_UX_TEST=ON),
    # The LLVM binary utilities on the device (nm, objdump, strip, symbolizer).
    *Both(830, "bintools", BINTOOLS_TEST=ON),
    *Both(800, "code_editor", CODE_EDITOR_TEST=ON),
    *Both(956, "code_terminal", CODE_TERMINAL_TEST=ON),
    *Both(1000, "docs_viewer", DOCS_TEST=ON),
    *Both(802, "code_build", CODE_BUILD_TEST=ON),
    # code editor: several folders in one workspace (multi-root).
    *Both(950, "code_workspace", CODE_WORKSPACE_TEST=ON),
    # code editor: one process, a window per project.
    *Both(952, "code_windows", CODE_WINDOWS_TEST=ON),
    # code editor: the window list comes back after the process ends.
    *Both(954, "code_windows_restart", CODE_WINDOWS_RESTART_TEST=ON),
    # code editor: check on save, search, bookmarks, git panel (E4, E5).
    # code editor: CMake configure, build and run of a project (hello-cpp).
    *Both(894, "code_cmake", CODE_CMAKE_TEST=ON),
    # code editor: the in-process debugger, x86-64 only (the debug
    # reader on the device is checked there).
    Case("906_x86_64_code_debug", "x86_64", CODE_DEBUG_TEST=ON),
    Case("908_x86_64_code_debug_cpp", "x86_64", CODE_DEBUG_CPP_TEST=ON),
    Case("912_x86_64_code_debug_click", "x86_64", CODE_DEBUG_CLICK_TEST=ON),
    Case(
        "913_x86_64_code_debug_release", "x86_64", CODE_DEBUG_RELEASE_TEST=ON
    ),
    Case("914_x86_64_code_debug_step", "x86_64", CODE_DEBUG_STEP_TEST=ON),
    Case("918_x86_64_code_debug_watch", "x86_64", CODE_DEBUG_WATCH_TEST=ON),
    Case("917_x86_64_code_swift_ui", "x86_64", CODE_SWIFT_UI_TEST=ON),
    *Both(808, "code_check", CODE_CHECK_TEST=ON),
    # clang from that disk (L2).
    *Both(612, "clang", CLANG_TEST=ON),
    # clangd (LSP spike P0, docs/plans/lsp.md): --version and initialize.
    *Both(940, "clangd", CLANGD_TEST=ON),
    # The code editor lists the diagnostics clangd publishes (lsp.md, P1).
    *Both(942, "code_lsp", CODE_LSP_TEST=ON),
    # clangd through the LanguageService library and lsp_probe: diagnostics,
    # hover, definition (x86-64 only; docs/plans/d3-editor.md).
    Case("960_x86_64_lsp_probe", "x86_64", LSP_PROBE_TEST=ON),
    # clang compiles C against the disk's headers, ld.lld links, it runs.
    *Both(614, "clang_link", CLANG_LINK_TEST=ON),
    # clang compiles 2000 functions, ld.lld links, it runs (95 s on AArch64).
    *Both(650, "clang_big", CLANG_BIG_TEST=ON),
    # clang compiles C++ against our libcxx, ld.lld links it, it runs (L3).
    *Both(616, "clangxx", CLANGXX_TEST=ON),
    # clang++ at -O1, -O2, -O3, -Os and -g; the same on a real program (L3).
    *Both(618, "clangxx_opt", CLANGXX_OPT_TEST=ON),
    *Both(680, "clangxx_real", CLANGXX_REAL_TEST=ON),
    # A profiled clang++ run, from /proc/perf (docs/plans/ondevice-perf.md).
    *Both(790, "perf", PERF_TEST=ON),
    # The same session, tools disk on a USB stick (interrupts, polled).
    *Both(900, "perf_usb", PERF_TEST=ON, PERF_USB="1"),
    Case(
        "902_x86_64_perf_usb_poll",
        "x86_64",
        PERF_TEST=ON,
        PERF_USB="1",
        KERNEL_USB="poll",
    ),
    # The dev stick on a throttled USB drive builds the Swift and C++ samples
    # and reports the disk reads of each (PERF_STICK_IMAGE: a dev stick).
    Case(
        "903_x86_64_dev_perf",
        "x86_64",
        USB_STICK_TEST=ON,
        X86_UEFI=ON,
        USB_STICK_PART="devperf",
        QEMU_MEMORY="8G",
    ),
    # A faulting program: /proc/crashes, hwreport's crash sections and init's
    # logs/crash-N.txt on the stick.
    Case(
        "916_x86_64_usb_stick_crash",
        "x86_64",
        USB_STICK_TEST=ON,
        X86_UEFI=ON,
        USB_STICK_PART="crash",
    ),
    # `validate quick` on a slow throttled dev stick: progress lines, an
    # incremental report, under 60 s (PERF_STICK_IMAGE: a dev stick).
    Case(
        "910_x86_64_validate_quick",
        "x86_64",
        USB_STICK_TEST=ON,
        X86_UEFI=ON,
        USB_STICK_PART="validatequick",
        QEMU_MEMORY="8G",
    ),
    # Big programs fill read-only segments from page faults.
    *Both(810, "lazy_elf", LAZY_ELF_TEST=ON),
    # make -j4 and ninja -j4 equal the serial build; quotes in arguments.
    *Both(812, "parallel_build", PARALLEL_BUILD_TEST=ON),
    # The swift-syntax macro plugin answers the plugin protocol (L4).
    *Both(690, "swift_plugin", SWIFT_PLUGIN_TEST=ON),
    # swift-frontend starts from the toolchain disk (L4 0c).
    *Both(710, "swift_frontend", SWIFT_FRONTEND_TEST=ON),
    # swift-frontend compiles an Embedded Swift file, ld.lld links it and
    # it runs (L4 1-2).
    *Both(712, "swift_emb", SWIFT_EMBEDDED_TEST=ON),
    *Both(714, "swift_emb_big", SWIFT_EMBEDDED_BIG_TEST=ON),
    *Both(716, "swift_full", SWIFT_FULL_TEST=ON),
    *Both(718, "swift_full_big", SWIFT_FULL_BIG_TEST=ON),
    *Both(750, "swift_macro_device", SWIFT_MACRO_DEVICE_TEST=ON),
    *Both(752, "swift_full_probe", SWIFT_FULL_PROBE_TEST=ON),
    # A Swift program calling C++ headers, compiled on the device (L4 stage 4).
    *Both(754, "swift_interop", SWIFT_INTEROP_TEST=ON),
    Case("919_x86_64_swift_profile", "x86_64", SWIFT_PROFILE_TEST=ON),
    # A Swift window program on the C++ toolkit, built on the device.
    *Both(756, "swift_gui_device", SWIFT_GUI_DEVICE_TEST=ON),
    # Regex literals and implicit _Concurrency, direct toolkit use, a library
    # module plus an executable, all built on the device (Swift gaps).
    *Both(770, "swift_gaps", SWIFT_GAPS_TEST=ON),
    *Both(772, "swift_toolkit_direct", SWIFT_TOOLKIT_DIRECT_TEST=ON),
    *Both(774, "swift_package", SWIFT_PACKAGE_TEST=ON),
    # Page limits of the on-device Swift compiles, -Onone and -O.
    *Both(776, "swift_limits", SWIFT_LIMITS_TEST=ON),
    *Both(970, "swiftdiag", SWIFTDIAG_TEST=ON),
    # An old disk tightened at its first boot (security design T27).
    *Both(884, "migration", MIGRATION_TEST=ON),
    # The Trace syscall: stop, registers, memory (debugger D0).
    *Both(892, "trace", TRACE_TEST=ON),
    # fdb: breakpoints and stepping on the Trace syscall (debugger D1, D2).
    *Both(896, "fdb", FDB_TEST=ON),
    # fdb at source level: DWARF lines, locals, print, next (debugger D3).
    *Both(898, "fdbsource", FDB_SOURCE_TEST=ON),
    # fdb attaches to a process that is not its child and selects a thread.
    *Both(930, "fdbattach", FDB_ATTACH_TEST=ON),
    # The recovery word: a uid 0 shell on tty1 and no services.
    *Both(228, "recovery", RECOVERY_TEST=ON),
    # login on tty1 of a root with a password (security design T25, T29).
    *Both(230, "login", LOGIN_TEST=ON),
    # init.conf unreadable: the fallback is a login (T29).
    *Both(232, "login_fallback", LOGIN_FALLBACK_TEST=ON),
    # The login and lock screens (M43 B7, T21, T24's three kills): the
    # greeter over the curtain against guirender session, a wrong and a right
    # password, Super+L, keys and a click that must not reach the window
    # under the lock, and the greeter, the compositor and desktop killed.
    *Both(244, "session_lock", SESSION_TEST=ON, SESSION_PART="lock"),
    # A person's session (M43 B8, T22): no password, log out with a hung
    # window, log in again, restart, shut down and the closed journal.
    *Both(246, "session_end", SESSION_TEST=ON, SESSION_PART="session"),
    # An app with unsaved work cancels a log out (M43 1.7a).
    *Both(480, "session_refuse", SESSION_TEST=ON, SESSION_PART="refuse"),
    # The lock after idle time (M44 D29): lock.idle=1 in the settings file, a
    # key postpones it, the idle desktop locks and Enter opens it.
    *Both(390, "session_idle", SESSION_TEST=ON, SESSION_PART="idle"),
    # The start-up login (C4): autologin=feather on a password account logs
    # in by itself once per boot; lock, log out and a desktop that restarts
    # ask for the password; the second boot logs in by itself again.
    *Both(403, "session_autologin", SESSION_TEST=ON, SESSION_PART="autologin"),
    # Apps survive a compositor restart, the Calculator, also while locked.
    *Both(410, "session_restart", SESSION_TEST=ON, SESSION_PART="restart"),
    # Security T26 and T30's removable cases: a hostile ext4 stick mounted
    # through desktop's request (docs/design/removable-mount.md).
    *Both(510, "session_mount", SESSION_TEST=ON, SESSION_PART="mount"),
    Case(
        "248_x86_64_session_lock_1080p",
        "x86_64",
        SESSION_TEST=ON,
        SESSION_PART="lock",
        SCREEN="1920x1080",
    ),
    # x2APIC forced on a CPU model that offers it, and asked of one that does
    # not (M45 T35, T53, I25).
    Case(
        "301_x86_64_x2apic_shell",
        "x86_64",
        SHELL_TEST=ON,
        KERNEL_APIC="x2apic",
        EXPECT_APIC="x2apic",
        QEMU_CPU="qemu64,+x2apic",
    ),
    Case(
        "302_x86_64_x2apic_smp",
        "x86_64",
        SMP_TEST=ON,
        KERNEL_APIC="x2apic",
        EXPECT_APIC="x2apic",
        QEMU_CPU="qemu64,+x2apic",
    ),
    Case(
        "303_x86_64_x2apic_unsupported_shell",
        "x86_64",
        SHELL_TEST=ON,
        KERNEL_APIC="x2apic",
        EXPECT_APIC="ignored",
        QEMU_CPU="qemu64,-x2apic",
    ),
    # One timer calibration source forced; QEMU offers the HPET and the ACPI
    # PM timer but no CPUID leaf 0x15 on qemu64, and qemu64 lacks ARAT, which
    # the local APIC timer needs to be the tick (M45 T36, H1c).
    Case(
        "304_x86_64_calibrate_hpet_shell",
        "x86_64",
        QEMU_CPU="qemu64,+arat",
        SHELL_TEST=ON,
        KERNEL_CALIBRATE="hpet",
        EXPECT_CALIBRATE="hpet",
    ),
    Case(
        "305_x86_64_calibrate_hpet_timer",
        "x86_64",
        QEMU_CPU="qemu64,+arat",
        TIMER_TEST=ON,
        KERNEL_CALIBRATE="hpet",
        EXPECT_CALIBRATE="hpet",
    ),
    Case(
        "306_x86_64_calibrate_pmtimer_timer",
        "x86_64",
        QEMU_CPU="qemu64,+arat",
        TIMER_TEST=ON,
        KERNEL_CALIBRATE="pmtimer",
        EXPECT_CALIBRATE="pmtimer",
    ),
    Case(
        "307_x86_64_calibrate_pit_timer",
        "x86_64",
        QEMU_CPU="qemu64,+arat",
        TIMER_TEST=ON,
        KERNEL_CALIBRATE="pit",
        EXPECT_CALIBRATE="pit",
    ),
    Case(
        "308_x86_64_calibrate_cpuid_unavailable_timer",
        "x86_64",
        QEMU_CPU="qemu64,+arat",
        TIMER_TEST=ON,
        KERNEL_CALIBRATE="cpuid",
        EXPECT_CALIBRATE="unavailable",
    ),
    Case(
        "309_x86_64_calibrate_agree_timer",
        "x86_64",
        QEMU_CPU="qemu64,+arat",
        TIMER_TEST=ON,
        EXPECT_CALIBRATE="agree",
    ),
    Case(
        "310_x86_64_calibrate_no_arat_timer",
        "x86_64",
        TIMER_TEST=ON,
        EXPECT_CALIBRATE="noarat",
    ),
    # Both bring-up words at once (M45 plan "Smoke modes and the matrix").
    Case(
        "314_x86_64_x2apic_calibrate_hpet_shell",
        "x86_64",
        QEMU_CPU="qemu64,+x2apic,+arat",
        SHELL_TEST=ON,
        KERNEL_APIC="x2apic",
        EXPECT_APIC="x2apic",
        KERNEL_CALIBRATE="hpet",
        EXPECT_CALIBRATE="hpet",
    ),
    # M45b keyboard layouts on the consoles: typed through QEMU's keyboard.
    *Both(370, "keymap_gb_console", KEYMAP_TEST=ON, KERNEL_KEYMAP="gb"),
    *Both(372, "keymap_hu_console", KEYMAP_TEST=ON, KERNEL_KEYMAP="hu"),
    # M53 virtio-sound: beep tones checked in the wav file QEMU writes.
    *Both(530, "sound", SOUND_TEST=ON),
    # M54.1: QMP system_powerdown presses the ACPI power button (x86-64 only).
    Case("850_x86_64_power_button", "x86_64", POWER_TEST="button"),
    # M54.1: QEMU has no ECDT embedded controller; /proc/battery reads absent.
    Case("854_x86_64_battery_absent", "x86_64", POWER_TEST="battery"),
    # The same press on the desktop opens the shell's Shut Down dialog.
    Case(
        "852_x86_64_power_button_desktop",
        "x86_64",
        SESSION_TEST=ON,
        SESSION_PART="power",
    ),
]


def Environment(arch, build_type, settings=None, out_dir=None):
    environment = os.environ.copy()
    for toggle in TOGGLES:
        environment[toggle] = "OFF"
    for key in (
        "POWER_TEST",
        "QEMU_CPU",
        "QEMU_MEMORY",
        "DISK_LAYOUT",
        "OUT_DIR",
        "KERNEL_ROOT",
        "DISK_BUS",
        "NIC",
        "DISPLAY_DEVICE",
        "KERNEL_USB",
        "KERNEL_RECOVERY",
        "KERNEL_USBHID",
        "KERNEL_PS2",
        "KERNEL_STORAGE",
        "KERNEL_APIC",
        "EXPECT_APIC",
        "KERNEL_CALIBRATE",
        "EXPECT_CALIBRATE",
        "KERNEL_KEYMAP",
        "SCREEN",
        "SCREEN_GRANTED",
        "SCALE",
        "WM_PART",
        "GIT_PART",
        "SCREEN_RESIZE_TOP",
        "SHELL_UI_PART",
        "POLISH_PART",
        "SESSION",
        "SESSION_PART",
        "APPS_PART",
        "USB_STICK_PART",
        "COMPOSITOR_STATS_ACTIVITY",
        "COMPOSITOR_SCALE",
        "SPLASH",
        "SPLASH_PART",
    ):
        environment.pop(key, None)
    environment.update(settings or {})
    environment["ARCH"] = arch
    # "Probe" is a Debug build with the remote probe, in its own folder.
    environment["BUILD_TYPE"] = (
        "Debug" if build_type == "Probe" else build_type
    )
    environment["PROBE_BUILD"] = "ON" if build_type == "Probe" else "OFF"
    environment.pop("PROBE_ADDRESS", None)
    environment.pop("PROBE_SECRET_FILE", None)
    environment["KERNEL_TESTS"] = "ON"
    if out_dir is not None:
        environment["OUT_DIR"] = out_dir
    return environment


def RunLogged(command, environment, log_path):
    with open(log_path, "w", encoding="utf-8") as log:
        return subprocess.run(
            command,
            cwd=REPO_ROOT,
            env=environment,
            stdout=log,
            stderr=subprocess.STDOUT,
            check=False,
        ).returncode


def Build(arch, build_type):
    log_path = os.path.join(MATRIX_DIR, f"build-{arch}-{build_type}.log")
    started = time.monotonic()
    status = RunLogged(
        ["bash", BUILD_SCRIPT, "--arch", arch, "build"],
        Environment(arch, build_type),
        log_path,
    )
    seconds = time.monotonic() - started
    if status != 0:
        print(f"FAIL  build {arch} {build_type} (log: {log_path})")
        return False
    print(f"ok    build {arch} {build_type} ({seconds:.0f} s)", flush=True)
    return True


LLVM_TOOL_ACTIONS = (
    ("SDK_TEST", "sdk"),
    ("SDK_GUI_TEST", "sdk"),
    ("CXX_EH_TEST", "sdk"),
    ("CXX_EH_DEVICE_TEST", "sdk"),
    ("CXX_EH_DEVICE_TEST", "clang"),
    ("CXX_EH_DEVICE_TEST", "lld"),
    ("CXX_CORPUS_TEST", "sdk"),
    ("CXX_CORPUS_TEST", "clang"),
    ("CXX_CORPUS_TEST", "lld"),
    ("LLD_TEST", "lld"),
    ("LLVM_AR_MC_TEST", "llvm-tools"),
    ("CLANG_TEST", "clang"),
    ("CLANGD_TEST", "sdk"),
    ("CLANGD_TEST", "clangd"),
    ("CODE_LSP_TEST", "sdk"),
    ("CODE_LSP_TEST", "clangd"),
    ("LSP_PROBE_TEST", "sdk"),
    ("LSP_PROBE_TEST", "clangd"),
    ("CLANG_LINK_TEST", "sdk"),
    ("CLANG_LINK_TEST", "clang"),
    ("CLANG_LINK_TEST", "lld"),
    ("CLANG_BIG_TEST", "sdk"),
    ("CLANG_BIG_TEST", "clang"),
    ("CLANG_BIG_TEST", "lld"),
    ("CLANGXX_TEST", "sdk"),
    ("CLANGXX_TEST", "clang"),
    ("CLANGXX_TEST", "lld"),
    ("CLANGXX_OPT_TEST", "sdk"),
    ("CLANGXX_OPT_TEST", "clang"),
    ("CLANGXX_OPT_TEST", "lld"),
    ("CLANGXX_REAL_TEST", "sdk"),
    ("CLANGXX_REAL_TEST", "clang"),
    ("CLANGXX_REAL_TEST", "lld"),
    ("PERF_TEST", "sdk"),
    ("PERF_TEST", "clang"),
    ("PERF_TEST", "lld"),
    ("LAZY_ELF_TEST", "sdk"),
    ("LAZY_ELF_TEST", "clang"),
    ("LAZY_ELF_TEST", "lld"),
    ("LLVMTOOLS_TEST", "lld"),
    ("LLVMTOOLS_TEST", "llvm-tools"),
    ("SWIFT_PLUGIN_TEST", "swift-syntax"),
    ("SWIFT_FRONTEND_TEST", "swift-frontend"),
    ("SWIFT_EMBEDDED_TEST", "lld"),
    ("SWIFT_EMBEDDED_TEST", "swift-frontend"),
    ("SWIFT_EMBEDDED_BIG_TEST", "lld"),
    ("SWIFT_EMBEDDED_BIG_TEST", "swift-frontend"),
    ("SWIFT_FULL_TEST", "lld"),
    ("SWIFT_FULL_TEST", "swift-frontend"),
    ("SWIFT_FULL_BIG_TEST", "lld"),
    ("SWIFT_FULL_BIG_TEST", "swift-frontend"),
    ("SWIFT_FULL_PROBE_TEST", "lld"),
    ("SWIFT_FULL_PROBE_TEST", "swift-frontend"),
    ("SWIFT_MACRO_DEVICE_TEST", "lld"),
    ("SWIFT_MACRO_DEVICE_TEST", "swift-frontend"),
    ("SWIFT_MACRO_DEVICE_TEST", "swift-syntax"),
    ("SWIFT_INTEROP_TEST", "lld"),
    ("SWIFT_INTEROP_TEST", "swift-frontend"),
    ("SWIFT_INTEROP_TEST", "sdk"),
    ("SWIFT_PROFILE_TEST", "lld"),
    ("SWIFT_PROFILE_TEST", "swift-frontend"),
    ("SWIFT_PROFILE_TEST", "sdk"),
    ("SWIFT_GUI_DEVICE_TEST", "lld"),
    ("SWIFT_GUI_DEVICE_TEST", "swift-frontend"),
    ("SWIFT_GUI_DEVICE_TEST", "sdk"),
    ("CODE_SWIFT_UI_TEST", "lld"),
    ("CODE_SWIFT_UI_TEST", "swift-frontend"),
    ("CODE_SWIFT_UI_TEST", "sdk"),
    ("CODE_SWIFT_UI_TEST", "ninja"),
    ("SWIFT_GAPS_TEST", "lld"),
    ("SWIFT_GAPS_TEST", "swift-frontend"),
    ("SWIFT_TOOLKIT_DIRECT_TEST", "lld"),
    ("SWIFT_TOOLKIT_DIRECT_TEST", "swift-frontend"),
    ("SWIFT_TOOLKIT_DIRECT_TEST", "sdk"),
    ("SWIFT_PACKAGE_TEST", "lld"),
    ("SWIFT_PACKAGE_TEST", "swift-frontend"),
    ("SWIFT_LIMITS_TEST", "lld"),
    ("SWIFT_LIMITS_TEST", "swift-frontend"),
    ("SWIFTDIAG_TEST", "lld"),
    ("SWIFTDIAG_TEST", "swift-frontend"),
    ("NINJA_TEST", "ninja"),
    ("ZLIB_TEST", "zlib"),
    ("GIT_TEST", "git"),
    ("SSH_TEST", "dropbear"),
    ("MAKE_TEST", "sdk"),
    ("MAKE_TEST", "clang"),
    ("MAKE_TEST", "lld"),
    ("MAKE_TEST", "llvm-tools"),
    ("MAKE_TEST", "make"),
    ("CMAKE_TEST", "sdk"),
    ("CMAKE_TEST", "clang"),
    ("CMAKE_TEST", "lld"),
    ("CMAKE_TEST", "llvm-tools"),
    ("CMAKE_TEST", "ninja"),
    ("CMAKE_TEST", "cmake"),
    ("CODE_DEBUG_TEST", "sdk"),
    ("CODE_DEBUG_TEST", "clang"),
    ("CODE_DEBUG_TEST", "lld"),
    ("CODE_DEBUG_TEST", "llvm-tools"),
    ("CODE_DEBUG_TEST", "ninja"),
    ("CODE_DEBUG_CPP_TEST", "sdk"),
    ("CODE_DEBUG_CPP_TEST", "clang"),
    ("CODE_DEBUG_CPP_TEST", "lld"),
    ("CODE_DEBUG_CPP_TEST", "llvm-tools"),
    ("CODE_DEBUG_CPP_TEST", "ninja"),
    ("CODE_DEBUG_CPP_TEST", "cmake"),
    ("CODE_DEBUG_CLICK_TEST", "sdk"),
    ("CODE_DEBUG_CLICK_TEST", "clang"),
    ("CODE_DEBUG_CLICK_TEST", "lld"),
    ("CODE_DEBUG_CLICK_TEST", "llvm-tools"),
    ("CODE_DEBUG_CLICK_TEST", "ninja"),
    ("CODE_DEBUG_CLICK_TEST", "cmake"),
    ("CODE_DEBUG_RELEASE_TEST", "sdk"),
    ("CODE_DEBUG_RELEASE_TEST", "clang"),
    ("CODE_DEBUG_RELEASE_TEST", "lld"),
    ("CODE_DEBUG_RELEASE_TEST", "llvm-tools"),
    ("CODE_DEBUG_RELEASE_TEST", "ninja"),
    ("CODE_DEBUG_RELEASE_TEST", "cmake"),
    ("CODE_DEBUG_STEP_TEST", "sdk"),
    ("CODE_DEBUG_STEP_TEST", "clang"),
    ("CODE_DEBUG_STEP_TEST", "lld"),
    ("CODE_DEBUG_STEP_TEST", "llvm-tools"),
    ("CODE_DEBUG_STEP_TEST", "ninja"),
    ("CODE_DEBUG_STEP_TEST", "cmake"),
    ("CODE_DEBUG_WATCH_TEST", "sdk"),
    ("CODE_DEBUG_WATCH_TEST", "clang"),
    ("CODE_DEBUG_WATCH_TEST", "lld"),
    ("CODE_DEBUG_WATCH_TEST", "llvm-tools"),
    ("CODE_DEBUG_WATCH_TEST", "ninja"),
    ("CODE_DEBUG_WATCH_TEST", "cmake"),
    ("CODE_CMAKE_TEST", "sdk"),
    ("CODE_CMAKE_TEST", "clang"),
    ("CODE_CMAKE_TEST", "lld"),
    ("CODE_CMAKE_TEST", "llvm-tools"),
    ("CODE_CMAKE_TEST", "ninja"),
    ("CODE_CMAKE_TEST", "cmake"),
    ("CMAKE_C_TEST", "sdk"),
    ("CMAKE_C_TEST", "clang"),
    ("CMAKE_C_TEST", "lld"),
    ("CMAKE_C_TEST", "llvm-tools"),
    ("CMAKE_C_TEST", "ninja"),
    ("CMAKE_C_TEST", "cmake"),
    ("PARALLEL_BUILD_TEST", "sdk"),
    ("PARALLEL_BUILD_TEST", "clang"),
    ("PARALLEL_BUILD_TEST", "lld"),
    ("PARALLEL_BUILD_TEST", "llvm-tools"),
    ("PARALLEL_BUILD_TEST", "ninja"),
    ("PARALLEL_BUILD_TEST", "make"),
    ("USERLAND_TEST", "sdk"),
    ("USERLAND_TEST", "clang"),
    ("USERLAND_TEST", "lld"),
    ("USERLAND_TEST", "llvm-tools"),
    ("USERLAND_TEST", "make"),
    ("USERLAND_TEST", "zlib"),
    ("ONDEVICE_BUILD_TEST", "sdk"),
    ("ONDEVICE_BUILD_TEST", "clang"),
    ("ONDEVICE_BUILD_TEST", "lld"),
    ("ONDEVICE_BUILD_TEST", "llvm-tools"),
    ("ONDEVICE_BUILD_TEST", "ninja"),
    ("ONDEVICE_REAL_TEST", "sdk"),
    ("ONDEVICE_REAL_TEST", "clang"),
    ("ONDEVICE_REAL_TEST", "lld"),
    ("ONDEVICE_REAL_TEST", "llvm-tools"),
    ("ONDEVICE_REAL_TEST", "ninja"),
    ("ONDEVICE_TOOLKIT_TEST", "sdk"),
    ("ONDEVICE_TOOLKIT_TEST", "clang"),
    ("ONDEVICE_TOOLKIT_TEST", "lld"),
    ("ONDEVICE_TOOLKIT_TEST", "llvm-tools"),
    ("ONDEVICE_TOOLKIT_TEST", "ninja"),
    ("DEV_UX_TEST", "sdk"),
    ("DEV_UX_TEST", "clang"),
    ("DEV_UX_TEST", "lld"),
    ("DEV_UX_TEST", "llvm-tools"),
    ("DEV_UX_TEST", "ninja"),
    ("BINTOOLS_TEST", "sdk"),
    ("BINTOOLS_TEST", "clang"),
    ("BINTOOLS_TEST", "lld"),
    ("BINTOOLS_TEST", "llvm-tools"),
)


def BuildLlvmTools(cases):
    wanted = sorted(
        {
            (case.arch, action)
            for case in cases
            for toggle, action in LLVM_TOOL_ACTIONS
            if (case.settings or {}).get(toggle) == "ON"
        }
        | {
            (case.arch, action)
            for case in cases
            for action in ("sdk", "clang", "lld")
            if (case.settings or {}).get("USB_STICK_PART") == "clang"
        }
        | {
            (case.arch, action)
            for case in cases
            for action in ("dropbear",)
            if (case.settings or {}).get("GIT_PART") == "ssh"
        }
    )
    for arch, action in wanted:
        log_path = os.path.join(MATRIX_DIR, f"build-{arch}-{action}.log")
        status = RunLogged(
            ["bash", BUILD_SCRIPT, "--arch", arch, action],
            Environment(arch, "Debug"),
            log_path,
        )
        if status != 0:
            print(f"FAIL  {action} {arch} (log: {log_path})")
            return False
        print(f"ok    {action} {arch}", flush=True)
    return True


def FailureLines(log_path):
    with open(log_path, encoding="utf-8", errors="replace") as log:
        lines = log.read().splitlines()
    picked = [
        line
        for line in lines
        if line.startswith(("FAIL", "ERROR", "[ERROR]", "Traceback"))
    ]
    return picked or lines[-5:]


def Skipped(log_path):
    with open(log_path, encoding="utf-8", errors="replace") as log:
        for line in log:
            if "SKIP:" in line:
                return line.strip()
    return None


def RunCase(case, print_lock):
    out_dir = os.path.join(MATRIX_DIR, case.name)
    subprocess.run(["rm", "-rf", out_dir], check=False)
    os.makedirs(out_dir)
    log_path = os.path.join(out_dir, "log.txt")
    started = time.monotonic()
    status = RunLogged(
        ["bash", BUILD_SCRIPT, "--arch", case.arch, "smoke"],
        Environment(case.arch, case.build_type, case.settings, out_dir),
        log_path,
    )
    seconds = time.monotonic() - started
    with print_lock:
        if status == 0 and (skipped := Skipped(log_path)):
            print(
                f"skip  {case.name}: {skipped.removeprefix('SKIP:').strip()}",
                flush=True,
            )
        elif status == 0:
            print(f"ok    {case.name} ({seconds:.0f} s)", flush=True)
        else:
            session = os.path.join(out_dir, "smoke-output.txt")
            print(f"FAIL  {case.name} ({seconds:.0f} s)")
            for line in FailureLines(log_path):
                print(f"      {line}")
            print(
                f"      log: {os.path.relpath(log_path, REPO_ROOT)}, "
                f"session: {os.path.relpath(session, REPO_ROOT)}",
                flush=True,
            )
    return status == 0


def LockPath():
    common = subprocess.run(
        [
            "git",
            "-C",
            REPO_ROOT,
            "rev-parse",
            "--path-format=absolute",
            "--git-common-dir",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    folder = common.stdout.strip() if common.returncode == 0 else MATRIX_DIR
    return os.path.join(folder, "featheros-matrix.lock")


def TakeLock():
    """Waits until no other worktree of this repository runs the matrix: two
    at once slow each other past the smoke tests' time limits. The kernel
    drops the lock when the process ends, however it ends."""
    lock = open(LockPath(), "a+", encoding="utf-8")
    try:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        lock.seek(0)
        holder = lock.read().strip() or "another process"
        print(f"Waiting for the matrix of {holder}", flush=True)
        fcntl.flock(lock, fcntl.LOCK_EX)
    lock.truncate(0)
    lock.write(f"{REPO_ROOT} (pid {os.getpid()})\n")
    lock.flush()
    return lock


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "-j",
        "--jobs",
        type=int,
        default=int(os.environ.get("MATRIX_JOBS", "3")),
        help="cases run at once (default 3, or MATRIX_JOBS)",
    )
    parser.add_argument(
        "-k",
        "--select",
        action="append",
        default=[],
        help="run only cases whose name contains this; may repeat",
    )
    parser.add_argument(
        "--no-build", action="store_true", help="use the builds already made"
    )
    parser.add_argument(
        "--list", action="store_true", help="print the case names and stop"
    )
    args = parser.parse_args()
    cases = [
        case
        for case in CASES
        if not args.select or any(text in case.name for text in args.select)
    ]
    if not cases:
        parser.error("no case matches")
    if args.list:
        print("\n".join(case.name for case in cases))
        return 0
    os.makedirs(MATRIX_DIR, exist_ok=True)
    # Held until the process ends.
    _lock = TakeLock()
    started = time.monotonic()
    if not args.no_build:
        builds = sorted({(case.arch, case.build_type) for case in cases})
        if not all(Build(arch, build_type) for arch, build_type in builds):
            return 1
        if not BuildLlvmTools(cases):
            return 1
    print_lock = threading.Lock()
    ordered = sorted(cases, key=lambda case: -case.Weight())
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = list(
            pool.map(lambda case: RunCase(case, print_lock), ordered)
        )
    failures = results.count(False)
    print(f"Ran {len(cases)} cases in {time.monotonic() - started:.1f} s")
    print(f"FAILED (failures={failures})" if failures else "OK")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
