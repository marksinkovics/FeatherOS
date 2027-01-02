#!/bin/bash

set -e
# set -x

SCRIPT_PATH=$(realpath "$0")
SCRIPT_DIR=$(dirname "$SCRIPT_PATH")
ARCH="${ARCH:-}"
BUILD_TYPE="${BUILD_TYPE:-Debug}"
LIMINE_TAG="v8.7.0-binary"
# The Swift runtimes are built from the sources of the Swift release the pinned toolchain came
# from (src/user/swift_concurrency, src/user/swift_runtime).
NINJA_TAG="v1.12.1"
ZLIB_TAG="v1.3.1"
MBEDTLS_TAG="v3.6.8"
MBEDTLS_COMMIT="82e69999f91126589a28b70dd75b69fbcabe2711"
CACERT_SHA256="e356a5219f234da64b8589947e3a6f1ed9fc0906358c8d354d804bf3c0ff2f12"
GIT_TAG="v2.56.1"
MAKE_VERSION="4.4.1"
MAKE_SHA256="dd16fb1d67bfab79a72f5e8390735c49e3e8e70b4945a15ab1f81ddb78658fb3"
DROPBEAR_VERSION="2026.95"
DROPBEAR_SHA256="931b8ed5e8f5493951af656bf0e52164e7cc49a073f8942fabb580472680ad36"
CMAKE_VERSION="3.31.12"
CMAKE_SHA256="5f3fd5a54dfa65602bdbed64f981a72673cc19f2d304cc2955cf0dfa0cfd8272"
SWIFT_SOURCE_TAG="swift-$(cat "$SCRIPT_DIR/.swift-version")-RELEASE"
PATH="$HOME/.local/bin:$PATH"
export PATH

_print() {
    printf '[DEBUG] %s\n' "$*"
}

_err() {
    printf '[ERROR] %s\n' "$*" >&2
}

_usage() {
    printf 'Usage: %s [--arch <x86_64|aarch64>] <action> [actions...]\n' "$0"
    printf '   or: ARCH=<x86_64|aarch64> %s <action> [actions...]\n' "$0"
    printf 'BUILD_TYPE=Release builds at -O2 (Swift -O) in build/<arch>-release; the default, Debug, at -O0 -g\n'
    printf '(Swift -Onone) in build/<arch>. OUT_DIR puts the ISO, disk image and logs elsewhere than the build folder.\n'
    printf 'KERNEL_TESTS=ON builds the kernel test hooks (test, smoke, test-all and any *_TEST kernel toggle turn it on).\n'
    printf 'KERNEL_ROOT=vdaN puts root=vdaN on the kernel command line, naming the root partition (FAT16, ext2, ext3 or ext4);\n'
    printf 'SOUND_TEST=ON plays beep tones through virtio-sound (-audiodev wav) and checks their frequency and amplitude in the wav file.\n'
    printf 'ROOT_TEST=ON boots with it (vda3 by default) and checks the root.\n'
    printf 'KERNEL_ROOT also takes sdaN (AHCI) and nvme0n1pN (NVMe), a disk the run must attach with DISK_BUS=nvme|nvme4k|ahci\n'
    printf '(smoke tests: the test disk on an NVMe namespace, one of 4096-byte blocks holding its own root, or an AHCI disk;\n'
    printf 'virtio, the default, is virtio-blk); ROOT_DISK_TEST=ON boots with them and checks the root the kernel chose.\n'
    printf 'USB_STICK_TEST=ON X86_UEFI=ON boots the make_usb_stick.sh image from a USB drive and saves dmesg and a hwreport to its log partition;\nUSB_STICK_PART=text (the text console entry, the default) or dev (the DEV_STICK=1 toolchain stick builds its sample projects) or desktop (the desktop entry, then hwreport --save from a login on tty2) or tools (a stick with the TOOLS_MIB toolchain partition mounted at /opt) or crash (a fault, then the logs/crash-N.txt on the stick).\n'
    printf 'NODISK_TEST=ON boots with no virtio-blk device and checks the RAM root.\n'
    printf 'KERNEL_RECOVERY=ON puts the word recovery on the kernel command line (a uid 0 shell on tty1 and no services);\n'
    printf 'RECOVERY_TEST=ON boots with it and checks that.\n'
    printf 'KERNEL_USB=off|poll puts usb=off or usb=poll on the kernel command line (no USB, or controller events by timer).\n'
    printf 'KERNEL_USBHID=report puts usbhid=report on it (boot keyboards and mice through their report descriptors);\n'
    printf 'KERNEL_PS2=off puts ps2=off on it (no PS/2 or virtio keyboard); KERNEL_PS2=relative keeps a PS/2 touchpad a relative mouse.\n'
    printf 'KERNEL_APIC=x2apic puts apic=x2apic on it (x86-64: the local APIC in x2APIC mode; QEMU needs QEMU_CPU=qemu64,+x2apic or max).\n'
    printf 'KERNEL_KEYMAP=us|gb|hu puts keymap= on it (the consoles'"'"' layout); KEYMAP_TEST=ON types keys on QEMU'"'"'s keyboard at the shell and checks the text of KERNEL_KEYMAP (default gb).\n'
    printf 'EXPECT_APIC=x2apic|ignored (tests only) is the log line a run with KERNEL_APIC=x2apic must show: the mode entered, or the request ignored on a CPU without x2APIC.\n'
    printf 'KERNEL_CALIBRATE=cpuid|hpet|pmtimer|pit puts calibrate= on it (x86-64: the one source that calibrates the timers; an absent source falls back to the usual order with a log line).\n'
    printf 'EXPECT_CALIBRATE=hpet|pmtimer|pit|unavailable|agree|noarat (tests only) are the log lines a run must show before a TIMER run ends: the source that served the LAPIC timer (the LAPIC tick needs ARAT; QEMU_CPU=qemu64,+arat), that the one asked for was absent, or that without ARAT the PIT ticks.\n'
    printf 'KERNEL_STORAGE=ro|rw puts storage=ro or storage=rw on it (NVMe and AHCI disks read-only, or writable on real hardware too).\n'
    printf 'SCREEN=WxH sets the ISO'"'"'s Limine resolution (default 1024x768; each side 320 to 16384); the console and /dev/fb0 take the size the firmware grants.\n'
    printf 'DISPLAY_DEVICE=virtio-gpu (tests and the desktop run) gives QEMU a virtio-gpu PCI device instead of VGA (x86-64) or ramfb (AArch64).\n'
    printf 'SCREEN_SIZE_TEST=ON boots at 1920x1080 on both architectures unless SCREEN is set.\n'
    printf 'SCREEN_RESIZE_TEST=ON boots at 1920x1080 (or SCREEN), has fbtest change the display to 1024x768 and checks the console after it (needs DISPLAY_DEVICE=virtio-gpu).\n'
    printf 'SCREEN_GRANTED=WxH (tests only) is the size the guest is expected to have when SCREEN is refused.\n'
    printf 'COMPOSITOR_TEST=ON runs the compositor with a USB tablet and compares the screen with guirender desktop (needs ./build.sh unit-test first); COMPOSITOR_SCALE=2000 starts it with --scale 2000 and renders guirender with the same scale.\n'
    printf 'WM_TEST=ON runs the compositor'"'"'s window management (decorated windows, the window menu, Force Quit) and compares the screen with guirender desktop; WM_PART=frames (decorated windows and the window menu), forcequit (Force Quit of a hung client) or resize (the handles and the size requests) or zones (the snap zones, their preview, the Super arrows and the window menu rows) or motion (every transition held at 60 ms and at 200 ms, ended by Ctrl+Alt+End) or spaces (workspaces: the digit keys, the window menu Move to rows and the switch held at 60 ms) or switcher (Super+Tab: minimized windows brought back, the keys, a click, Escape, Hidden, a window that ends, a window that draws all the time) or overview (Super+O: the grid of three and of four windows, the fade held, hover, Tab, a drag to a workspace, Add, the x and clicks, Escape, Hidden, the switcher and a digit) or layers (a stand-in for the shell with a bar and a dock: their zones, boxes and the grace after its end) or shell (a stand-in for the shell that asks for what it must not get, and Force Quit of an app that answers and of one that hangs), or robust (50 clients killed mid-resize, the hostile modes under a drag, the switcher, the overview and held transitions, Alt+F2 in each; not part of the default run) or mode (a window snapped to the left half follows the work area when the display changes mode and back, needs DISPLAY_DEVICE=virtio-gpu; not part of the default run), the first ten when unset (needs ./build.sh unit-test first).\n'
    printf 'COMPOSITOR_STATS_TEST=ON drags a window 200 steps with compositor --stats, checks the picture and prints the timing lines; COMPOSITOR_STATS_ACTIVITY=drag|resize|transition|switcher|overview picks what the stretch holds (resize: 200 steps of a handle, transition: workspace switches, switcher and overview: 200 pointer steps over eight windows); BUILD_TYPE and SCREEN choose the build (needs ./build.sh unit-test first).\n'
    printf 'COMPOSITOR_HOSTILE_TEST=ON runs the compositor against misbehaving clients (wintest --crash, --flood, ...) and checks its picture and resources (needs ./build.sh unit-test first).\n'
    printf 'SPLASH_TEST=ON boots the splash with the kernel hook SPLASH_PART names (frames, the default: the boot holds each of\n'
    printf 'its pictures for a screendump, then ends in the console) and compares the screen with guirender boot (needs ./build.sh unit-test first).\n'
    printf 'The other parts: keys (Esc and the console switches), panic (inside the splash), stall, damaged, and the verbose boots\n'
    printf 'panic_early, panic_late, panic_tty2, panic_fb, panic_modes and panic_two, which panic before the console starts or on a byte from serial.\n'
    printf 'handover, handover_free, handover_early, handover_switch and handover_blank reboot once and run fbtest --handover on tty1 as a program taking the screen from the splash.\n'
    printf 'SPLASH=ON|OFF puts boot=splash on the kernel command line (and quiet: yes in Limine'"'"'s config when LIMINE_TIMEOUT is 0): the boot\n'
    printf 'animation plays until the text console or a program takes the screen. The default is ON for iso, run, debug and all, OFF\n'
    printf 'where a test runs (test, smoke, test-all, benchmark, or any *_TEST toggle on), so no test'"'"'s command line changes.\n'
    printf 'SCALE=100|125|150|200 is the desktop'"'"'s interface scale (default 100), staged as /etc/session in the initramfs and on the test disk.\n'
    printf 'SESSION=desktop|text puts session=desktop on the kernel command line, so init reads /system/init.desktop.conf (the desktop on tty1,\n'
    printf 'login on tty2 to tty4). The default is desktop for iso, run, debug and all, text where a test runs (as SPLASH); text writes nothing.\n'
    printf 'SECURITY_TEST=ON runs sectest, whose checks start as user 1000 with SpawnWith (refused operations, narrowing rights, descriptor limits, process IDs), and viewtest, whose children are confined to a view (file calls, SpawnWith errors, a link race, a passed descriptor, /proc/<pid>/view).\n'
    printf 'MEMFILL_TEST=ON runs memfill as uid 0: children map and fill 896 MiB each until three quarters of the memory is in use, then require every frame back; QEMU_MEMORY=16G (default 2G) sets the guest memory.\n'
    printf 'HEADROOM_TEST=ON runs sectest headroom as uid 0: 4 MiB of recursion on the main stack, 512 MiB of heap under a page limit that needs Identity, a heap just under the 1 GiB ceiling given back, an 8 KiB environment and a 16 KiB command line.\n'
    printf 'SWIFT_EMBEDDED_TEST=ON compiles an Embedded Swift file on the device with swift-frontend, links it with ld.lld and runs it (needs the lld and swift-frontend actions).\n'
    printf 'SWIFT_FULL_TEST=ON the same with a full (not Embedded) Swift hello file.\n'
    printf 'SWIFT_FULL_BIG_TEST=ON compiles a 150-line full-Swift program (SWIFT_FULL_BIG_OPT=O for -O) and compares its output with a host run.\n'
    printf 'SWIFT_INTEROP_TEST=ON compiles a Swift program that calls C++ headers (-cxx-interoperability-mode) on the device and runs it; SWIFT_GUI_DEVICE_TEST=ON does the same for a window program against the C++ toolkit and drives it under the desktop with uitest.\n'
    printf 'SWIFT_GAPS_TEST=ON compiles a full-Swift program with regex literals and no explicit _Concurrency import (async main, Task, actors, task groups) on the device and runs it.\n'
    printf 'SWIFT_TOOLKIT_DIRECT_TEST=ON compiles a Swift window program that uses the C++ toolkit classes directly (no shim) on the device and drives it under the desktop with uitest.\n'
    printf 'SWIFT_PACKAGE_TEST=ON builds a Swift library module (-emit-module, wmo) and an executable of two files (-primary-file per file) on the device, links and runs them.\n'
    printf 'SWIFTDIAG_TEST=ON runs swiftdiag_probe on the device: swift-frontend -typecheck of the hello-swift and hello-ui-swift projects with a deliberate error, the parsed diagnostic and a go-to-definition query.\n'
    printf 'SWIFT_LIMITS_TEST=ON compiles the hello-swift sample and a five-file module at -Onone and -O on the device under the page limits of docs/limits.md (SWIFT_LIMITS_PAGES=<n> and SWIFT_LIMITS_ONLY=<name> measure peaks).\n'
    printf 'SWIFT_FULL_PROBE_TEST=ON compiles three full-Swift probe programs (actors and task groups, regex literals, property wrappers and result builders) with -O.\n'
    printf 'SWIFT_EMBEDDED_BIG_TEST=ON the same with a 130-line file (protocols, generics, arrays).\n'
    printf 'SWIFT_PROFILE_TEST=ON compiles the toolkit window program with swift-frontend cold, then warm under fprof record, and prints /proc/perf around both (docs/plans/ondevice-perf.md).\n'
    printf 'SWIFT_FRONTEND_TEST=ON runs swift-frontend -version (built by the swift-frontend action) from a FEATHERTOOLS disk under a 512 MiB page limit.\n'
    printf 'SWIFT_MACRO_DEVICE_TEST=ON compiles a Swift file on the device with swift-frontend, which expands #stringify and a member macro by spawning the swift-syntax plugin.\n'
    printf 'SWIFT_PLUGIN_TEST=ON runs the swift-syntax macro plugin (built by the swift-syntax action, SWIFT_SYNTAX_OPT=Onone|O) from a FEATHERTOOLS disk: canned handshake and #stringify messages go in on stdin, the expanded source comes back.\n'
    printf 'LLVMTOOLS_TEST=ON puts ld.lld, llvm-ar and llvm-mc (from build/<arch>/, built by the lld and llvm-tools actions; LLVM_TOOLS_DIR=<dir> with <arch>/ overrides) on the FEATHERTOOLS disk and runs each with --version by name (/opt/bin is on the PATH); it skips when they are absent.\n'
    printf 'TOOLCHAIN_TEST=ON attaches a second ext4 disk labelled FEATHERTOOLS (tools/create_toolchain_disk.py), mounts it at /opt, runs a program from /opt/bin and writes to /opt/work.\n'
    printf 'LLD_TEST=ON runs ld.lld (built by the lld action, tools/llvm/build_lld.sh) from a FEATHERTOOLS disk under a 1 GiB page limit: --version, --help, and a link of two host-built objects on the device (--mmap-output-file) that is then run.\n'
    printf 'LLVM_AR_MC_TEST=ON runs llvm-ar (archive create, list, extract) and llvm-mc (assemble to an ELF object) from a FEATHERTOOLS disk under a 1 GiB page limit (built by the llvm-tools action, tools/llvm/build_tools.sh).\n'
    printf 'CXX_CORPUS_TEST=ON compiles and runs 14 of the tests/cxx programs on the device with clang++ -fexceptions -frtti.\n'
    printf 'CXX_EH_DEVICE_TEST=ON compiles the same test on the device with clang++ -fexceptions -frtti, links it with ld.lld and libfeatheros_eh.a, and runs it.\n'
    printf 'CXX_EH_TEST=ON builds tests/sdk/eh with -fexceptions -frtti against the SDK (libfeatheros_eh.a, needs a Swift toolchain'"'"'s clang) and runs it.\n'
    printf 'SDK_TEST=ON builds tests/sdk/hello (C and C++) against build/<arch>/sdk alone (the sdk action) and runs it from the FEATHERTOOLS disk; APP_TEST=ON runs the ELF files of FEATHER_APP_PROGRAMS (a : list) the same way, typing FEATHER_APP_COMMANDS and matching the lines of FEATHER_APP_EXPECT (tools/feather run).\n'
    printf 'GIT_TEST=ON puts git (built by the git action, tools/git/) on the FEATHERTOOLS disk and runs init, config, add, commit, log, status, diff, branch and checkout in a repository on that disk.\n'
    printf 'GIT_PART=https (with GIT_TEST=ON) runs git clone, push and pull over https and http against a host git http-backend instead (git-remote-https).\n'
    printf 'GIT_PART=ssh (with GIT_TEST=ON) runs git clone, push and pull over ssh against a host dropbear server (the ssh contract of docs/plans/d7-ssh.md).\n'
    printf 'SSH_TEST=ON puts /opt/bin/ssh and /opt/bin/ssh-keygen (built by the dropbear action) on the FEATHERTOOLS disk and checks the ssh contract against a host dropbear server: command output and exit status, a binary stdin round trip, a changed host key, the first-use prompt and a key made on the device.\n'
    printf 'ZLIB_TEST=ON puts ztest (built by the zlib action, tools/zlib/) on the FEATHERTOOLS disk and runs it: checksum vectors, compress and uncompress, a gzip header round trip, gzopen files and a 1 MiB deflate.\n'
    printf 'SH_TEST=ON runs the sh subset (src/user/sh/) in QEMU: quoting, substitution, control flow, pipes, redirects, functions, a shebang script and /bin/sh.\n'
    printf 'ONDEVICE_REAL_TEST=ON builds wc and calc from src/user on the device with ninja at ONDEVICE_REAL_OPT (default -O1) and compares them with the host-built programs.\n'
    printf 'DOCS_TEST=ON opens the docs app on the sdk book under the compositor and drives it with uitest (language switch, topic click, search).\n'
    printf 'CODE_TERMINAL_TEST=ON opens a project in the code app, shows its Terminal tab and runs a typed command in the project folder.\n'
    printf 'CODE_EDITOR_TEST=ON opens a C file in the code app under the compositor, edits it with uitest (typing, undo, find), saves it and opens it again.\n'
    printf 'DEV_UX_TEST=ON boots a FEATHERTOOLS disk laid out for daily use (create_toolchain_disk.py --dev-ux) and runs cc, c++, ar and ld.lld by name: C and C++ (with exceptions) compile, link and run with no page-limit prefix and no flags; swiftc reports a missing frontend.\n'
    printf 'BINTOOLS_TEST=ON boots a FEATHERTOOLS disk with the LLVM binary utilities (llvm-tools action) and runs nm, objdump, size, readelf, strip, ranlib and cxxfilt on an object compiled on the device, then symbolises a crash address with symbolizer and addr2line.\n'
    printf 'CODE_BUILD_TEST=ON builds a C project from the code editor on the device (ninja and cc), reads the error in Problems, fixes it and runs the program.\n'
    printf 'CODE_CMAKE_TEST=ON runs a CMake project from the code editor on the device: configure with cmake -G Ninja, build with ninja, run the first executable target.\n'
    printf 'CODE_DEBUG_CPP_TEST=ON debugs a CMake C++ project inside the code editor on the device: Debug configures with -DCMAKE_BUILD_TYPE=Debug, builds, and stops at a gutter breakpoint from .code/breakpoints.\n'
    printf 'CODE_DEBUG_CLICK_TEST=ON debugs the CMake C++ project after a Clean with a breakpoint set by a real gutter click.\n'
    printf 'CODE_SWIFT_UI_TEST=ON builds hello-ui-swift in the code editor with ninja and swift-frontend, runs it as a window and starts it under Debug (x86-64).\n'
    printf 'CODE_DEBUG_STEP_TEST=ON steps through hello-cpp in the code editor: Step Over line by line (over libc++ calls and a loop), Step Into, Finish, Continue.\n'
    printf 'CODE_DEBUG_WATCH_TEST=ON debugs hello-cpp in the code editor with a watch expression, an expanded local, a breakpoint set while the program runs and a hover value.\n'
    printf 'CODE_DEBUG_RELEASE_TEST=ON selects Release in the code editor, builds into build-release/ and checks that Debug still builds the Debug configuration and stops at a gutter breakpoint.\n'
    printf 'CODE_WORKSPACE_TEST=ON opens two folders and a loose file in one code editor workspace on the device, builds the folder of the focused file, switches the active root with the tab and closes a folder with Close Folder.\n'
    printf 'CODE_WINDOWS_TEST=ON opens two projects in two windows of one code process (File > Open Folder in New Window), adds a blank window with Super+N and closes it.\n'
    printf 'CODE_WINDOWS_RESTART_TEST=ON opens two projects in two windows, ends the session and starts code again with the same HOME to see both windows come back.\n'
    printf 'CODE_DEBUG_TEST=ON debugs a C project inside the code editor on the device: a breakpoint from .code/breakpoints, the Debug tab with call stack and locals, step over, continue to the exit status.\n'
    printf 'CODE_CHECK_TEST=ON runs the code editor'"'"'s check on save, project search, bookmarks and git panel on the device (cc -fsyntax-only, git status).\n'
    printf 'LSP_PROBE_TEST=ON runs the lsp_probe program on the device: clangd (the clangd action) on the FEATHERTOOLS disk, diagnostics of a broken C++ file, then hover and definition, and the peak pages (docs/plans/d3-editor.md).\n'
    printf 'CODE_LSP_TEST=ON opens a broken C file in the code editor on the device with clangd (the clangd action) on the FEATHERTOOLS disk and checks the error clangd publishes in the Problems list (docs/plans/lsp.md).\n'
    printf 'ONDEVICE_TOOLKIT_TEST=ON builds the GUI template (tools/sdk/templates/gui) on the device with ninja against the SDK toolkit library, starts it under the compositor and presses its button with uitest.\n'
    printf 'ONDEVICE_BUILD_TEST=ON builds a six-file C++ project (tests/ondevice, tools/smoke/ondevice_project.py) on the device: ninja -j1 drives clang++, llvm-ar and ld.lld, the two programs run, and a header edit rebuilds only its dependents.\n'
    printf 'USERLAND_TEST=ON extracts a zlib source tarball on the toolchain disk with the on-device tar and gzip, runs its configure, builds it with make and cc, and runs its tests (needs the make and zlib actions).\n'
    printf 'CMAKE_TEST=ON puts cmake (built by the cmake action, tools/cmake/), ninja and the dev-ux toolchain on the FEATHERTOOLS disk and configures and builds a C++ project (a library, an executable and a custom command) with cmake -G Ninja; CMAKE_C_TEST=ON does the same for a C project.\n'
    printf 'PARALLEL_BUILD_TEST=ON builds a nine-file C project on the FEATHERTOOLS disk with make and ninja at -j1 and -j4, compares the executables, prints the times and checks quotes through system, popen and posix_spawn.\n'
    printf 'MAKE_TEST=ON puts make (built by the make action, tools/make/) and the dev-ux toolchain on the FEATHERTOOLS disk and builds a three-file C program from a Makefile with make, then checks an incremental rebuild and make -j2.\n'
    printf 'NINJA_TEST=ON puts ninja (built by the ninja action, tools/ninja/) on the FEATHERTOOLS disk and runs it: --version, an exported build.ninja whose rules run cp and cat, a second run with nothing to do, and -t clean.\n'
    printf 'CLANG_BIG_TEST=ON is CLANG_LINK_TEST with a generated 2000-function C file.\n'
    printf 'CLANG_LINK_TEST=ON puts clang, ld.lld, the SDK (headers, libfeatheros_c.a, crt0.o) and clang'"'"'s freestanding headers on the FEATHERTOOLS disk, compiles a C file that includes <stdio.h> and <stdint.h> under a 1 GiB page limit, links it with ld.lld and runs it.\n'
    printf 'CLANGXX_TEST=ON is the same with a C++ file that uses our libcxx (std::string, std::vector, a lambda): clang compiles it with -nostdinc++ against the disk'"'"'s include/c++, ld.lld links it with libfeatheros_cxx.a and it runs.\n'
    printf 'CLANGXX_OPT_TEST=ON compiles one C++ file with clang++ at -O1, -O2, -O3, -Os and -g, links and runs each (CLANGXX_OPT_PAGES, CLANGXX_OPT_LINK_PAGES, CLANGXX_OPT_LEVELS: comma lists for measuring); CLANGXX_REAL_TEST=ON does it for calc from src/user with -O2.\n'
    printf 'PERF_TEST=ON runs clang++ --version and a C++ compile on the toolchain disk and prints /proc/perf (kernel counters: syscalls, program loading, heap growth, disk reads) after each step; the case checks page bounds (docs/plans/ondevice-perf.md).\n'
    printf 'LAZY_ELF_TEST=ON is the PERF_TEST session with bounds on the pages and bytes a big program loads on demand (docs/plans/lazy-elf.md).\n'
    printf 'CLANGD_TEST=ON runs clangd (built by the clangd action) from a FEATHERTOOLS disk under a 1 GiB page limit: --version and an initialize, shutdown and exit exchange read from a file (docs/plans/lsp.md).\n'
    printf 'CLANG_TEST=ON runs clang (built by the clang action, tools/llvm/build_clang.sh) from a FEATHERTOOLS disk under a 1 GiB page limit: --version.\n'
    printf 'LLVM_LIBCXX_TEST=ON runs l1test, a program built against LLVM'"'"'s libc++ and libc++abi (tools/llvm/) instead of src/libcxx: containers, threads, futures, atomics and random engines.\n'
    printf 'LOGIN_TEST=ON boots the ext4 root of the test disk with login on tty1 (init.d/login on the disk): wrong passwords refused, the right one gives a user shell, exit gives a new prompt.\n'
    printf 'LOGIN_FALLBACK_TEST=ON leaves /system/init.conf out of the initramfs: init must start /system/login on tty1 and no uid 0 shell.\n'
    printf 'FDB_TEST=ON runs fdb on fdbtarget: a breakpoint, backtrace, registers, memory, single step, finish and the exit status.\n'
    printf 'FDB_SOURCE_TEST=ON runs fdb on fdbtarget at source level: break file:line, list, info locals and args, print, next, finish and where.\n'
    printf 'FDB_ATTACH_TEST=ON runs fdb -p on a running two-thread fdbtarget that is not its child: breakpoint, info threads, thread, stepi and detach.\n'
    printf 'TRACE_TEST=ON runs tracetest: a traced child stops, registers and memory are read and written, untraceable processes are refused.\n'
    printf 'MIGRATION_TEST=ON boots twice on a root from before owners and modes were enforced: init lists what it would change and applies it after a key.\n'
    printf 'ACCESS_TEST=ON runs uitest with the Tester role against elements under the compositor and advances compositor time.\n'
    printf 'ELEMENTS_TEST=ON runs elements under the compositor and compares its window with guirender elements (needs ./build.sh unit-test first).\n'
    printf 'SCREENSHOT_TEST=ON presses the screenshot keys under desktop and reads the saved pictures from the disk.\n'
    printf 'APPS_TEST=ON runs the apps of M44 under desktop; APPS_PART=terminal (default), files, settings, settings-more (search, snap, wrap, 24-hour and Auto rows), notes, tasks, tasks-admin (Stop and Start in Services with the administrator dialog), settings-admin (Web server, Change Password and DNS in Settings), portal (a confined app opens and saves through the portal), portalnotes (Notes does), deliver (running apps are handed documents), viewer and viewer-jpeg (a PNG or JPEG opened from Files), files-usb (a stick ejected from Files), games (featherfall and wickdeep in a window), sound (Settings and Terminal play tones without root) or together (Terminal, Files and Settings at once).\nGAMES_DESKTOP=ON with GRAPHICS_TEST=ON or DUNGEON_TEST=ON plays that game in a window under desktop instead of on the console.\n'
    printf 'SHELL_UI_TEST=ON runs desktop with the shell process (deskshell) and checks its bar, its log lines and a restart; SHELL_UI_PART=bar (default) or dock adds the dock stand-in, feather the Feather popover, drag the drags to the dock and the desktop icons.\n'
    printf 'TIMEZONE_TEST=ON sets time zones with the timezone program in the shell and checks date and ls -l against the host.\n'
    printf 'NETWORK_TEST=ON NETWORK_PART=speedtest runs speedtest against the harness'\''s HTTP server instead of the network session.\n'
    printf 'PROBE_BUILD=ON builds the remote probe (probe, nicdbg, /proc/nicdbg; docs/development/build.md, "Remote probe") in build/<arch>-probe.\n'
    printf 'It runs what a remote Mac sends as administrator: never ship such an image. PROBE_ADDRESS=<ipv4>:<port> puts that server and a new secret\n'
    printf '(build/probe/secret) into its ISO; tools/make_usb_stick.sh PROBE=<ipv4>:<port> does the same for a stick.\n'
    printf 'NETWORK_TEST=ON NETWORK_PART=entropy runs entropytest: getrandom, /dev/urandom, arc4random and /proc/entropy.\n'
    printf 'NETWORK_TEST=ON NETWORK_PART=tls runs fetch over https against a host TLS server with a throwaway CA: TLS 1.3 and 1.2, refused certificates.\n'
    printf 'NETWORK_TEST=ON NETWORK_PART=probe NIC=e1000e PROBE_BUILD=ON: the started probe runs a command for the harness'\''s probe server.\n'
    printf 'POLISH_TEST=ON runs desktop with the shell and checks its notices; POLISH_PART=states (default): the almost-full disk and an app that quit; scale (with SCALE=200 SCREEN=1920x1080): the desktop, the gallery, a Terminal and the login screen against guirender.\n'
    printf 'SESSION_TEST=ON boots the session=desktop image headless with a password on the account (the disk'"'"'s feather) and checks the login and lock screens against guirender session (build it with ./build.sh unit-test first); SESSION_PART=lock (a wrong and a right password, Super+L, keys and a click that must not reach the window under the lock, the greeter, the compositor and desktop killed while locked; the default) session (no password and the desktop shell: log out, a hung window, log in again, restart, shut down) refuse (the same disk: an unsaved Notes cancels a log out, Log Out Anyway ends it) idle (the same disk with lock.idle=1: a key postpones the lock, then it locks and Enter opens) power (the same disk: the ACPI power button, pressed through QMP, opens the shell'"'"'s Shut Down dialog once, x86-64 only) zone (a password and /etc/timezone: the login and lock screens show local time) autologin (the password account with autologin=feather: the start-up login, lock, log out, a desktop restart and a second boot) restart (the compositor killed under the Calculator, also while locked: the window comes back with its digits) or mount (no password: T26, a hostile ext4 stick mounted, unmounted and ejected through desktop, and T30'"'"'s refused callers).\n'
    printf 'LIMINE_TIMEOUT=N makes the ISO'"'"'s Limine wait N seconds at its menu (default 0, which hides it).\n'
    printf 'Actions: build, llvm-runtime (libc++, libc++abi, builtins), lld (ld.lld in build/<arch>/), llvm-tools (llvm-ar, llvm-mc, nm, objdump, objcopy, size, readobj, symbolizer, cxxfilt), swift-syntax (the macro-plugin stack and the macroplugin program, SWIFT_SYNTAX_OPT=Onone|O), swift-in-swift (SwiftCompilerSources objects in build/<arch>/swift-compiler/), swift-frontend (the Swift compiler in build/<arch>/swift-frontend), swift-compiler-fetch (Swift compiler sources into deps/swift-compiler), ninja (build/<arch>/ninja), zlib (libz.a into build/<arch>/zlib and the SDK, build/<arch>/ztest), git (build/<arch>/git), make (build/<arch>/make), cmake (build/<arch>/cmake and cmake-share), dropbear (build/<arch>/dbclient and dropbearkey), clang (C-only clang in build/<arch>/), clangd (clangd in build/<arch>/, LSP spike), sdk (build/<arch>/sdk), iso, run, test, smoke (iso and test without building), test-all, unit-test, unit-test-tsan,\n'
    printf '         benchmark, debug, desktop, all, clean, fullclean, command-line (prints what iso, or with\n'
    printf '         command-line-smoke what smoke, would put on the kernel command line and in limine.conf)\n'
}

_require_arch() {
    case "$ARCH" in
        x86_64 | aarch64)
            ;;
        "")
            _err "Architecture is required; use --arch <x86_64|aarch64> or set ARCH."
            exit 1
            ;;
        *)
            _err "Unsupported ARCH='$ARCH'. Choose x86_64 or aarch64."
            exit 1
            ;;
    esac
}

# Verifies the external tools a given action depends on are on PATH, exiting
# with a single clear error instead of failing deep inside that action.
_require_tools() {
    local missing=()
    for tool in "$@"; do
        command -v "$tool" >/dev/null 2>&1 || missing+=("$tool")
    done

    if [ "${#missing[@]}" -gt 0 ]; then
        _err "Missing required tool(s): ${missing[*]}"
        _err "See docs/development.md for prerequisites."
        exit 1
    fi
}

_build_dir() {
    local suffix=""
    if [ "$BUILD_TYPE" = Release ]; then
        suffix=-release
    fi
    # A probe build never shares a folder with an image that may leave the machine.
    if _is_on "${PROBE_BUILD:-OFF}"; then
        suffix="$suffix-probe"
    fi
    printf '%s/build/%s%s\n' "$SCRIPT_DIR" "$ARCH" "$suffix"
}

# Where an image and what runs it go, so runs of one build can happen side by side.
_out_dir() {
    printf '%s\n' "${OUT_DIR:-$(_build_dir)}"
}

_kernel_iso() {
    printf '%s/featheros.iso\n' "$(_out_dir)"
}

_disk_image() {
    printf '%s/virtio-disk.img\n' "$(_out_dir)"
}

# Control and Alt together count as Super on a Mac host (docs/design/M39.md), where Command is taken.
_desktop_compositor_arguments() {
    local arguments=--dev
    if [ "$(uname -s)" = Darwin ]; then
        arguments="$arguments --ctrl-alt-super"
    fi
    printf '%s\n' "$arguments"
}

_is_on() {
    [[ "${1:-OFF}" == ON || "${1:-OFF}" == 1 ]]
}

# The kernel test hook a run selects, from the *_TEST toggles, as the kernel's test= option.
_kernel_test_mode() {
    local -a modes=()
    local toggle variable
    for toggle in PANIC EXCEPTION INTERRUPT MEMORY TIMER SCHEDULER USER_PREEMPTION SMP STORAGE \
        NETWORK INPUT PCI USB_STORAGE NVME AHCI STORAGE_POLICY; do
        variable="${toggle}_TEST"
        if _is_on "${!variable:-OFF}"; then
            modes+=("$(printf '%s' "$toggle" | tr '[:upper:]_' '[:lower:]-')")
        fi
    done
    if _is_on "${SPLASH_TEST:-OFF}"; then
        case "${SPLASH_PART:-frames}" in
            frames)
                modes+=(splash)
                ;;
            keys)
                modes+=(splash_keys)
                ;;
            panic)
                modes+=(splash_panic)
                ;;
            stall)
                modes+=(splash_stall)
                ;;
            damaged)
                modes+=(splash_damaged)
                ;;
            handover | handover_early | handover_switch | handover_blank)
                modes+=(splash_handover)
                ;;
            handover_free) ;;
            panic_early)
                modes+=(panic_early)
                ;;
            panic_late | panic_tty2 | panic_fb | panic_modes | panic_two)
                modes+=(panic_late)
                ;;
            *)
                _err "SPLASH_PART must be frames, keys, panic, stall, damaged, handover, handover_free, handover_early, handover_switch, handover_blank, panic_early, panic_late, panic_tty2, panic_fb, panic_modes or panic_two, not '${SPLASH_PART}'."
                return 1
                ;;
        esac
    fi
    if ((${#modes[@]} > 1)); then
        _err "Choose one kernel test toggle, not ${modes[*]}."
        return 1
    fi
    if ((${#modes[@]} == 1)); then
        printf '%s\n' "${modes[0]}"
    fi
}

# SCREEN=WxH, each number 320 to 16384, as Limine's resolution and the kernel's screen=. The
# default is 1024x768, or 1920x1080 with SCREEN_SIZE_TEST; AArch64 reaches sizes its ramfb
# firmware does not list through the kernel's own ramfb mode set.
_screen_size() {
    local default=1024x768
    if _is_on "${SCREEN_SIZE_TEST:-OFF}" || _is_on "${SCREEN_RESIZE_TEST:-OFF}"; then
        default=1920x1080
    fi
    local screen="${SCREEN:-$default}"
    local width height
    if [[ ! "$screen" =~ ^([0-9]+)x([0-9]+)$ ]]; then
        _err "SCREEN must be WIDTHxHEIGHT, not '$screen'."
        return 1
    fi
    width=$((10#${BASH_REMATCH[1]}))
    height=$((10#${BASH_REMATCH[2]}))
    if ((width < 320 || width > 16384 || height < 320 || height > 16384)); then
        _err "SCREEN $screen is out of range: each side must be 320 to 16384."
        return 1
    fi
    printf '%dx%d\n' "$width" "$height"
}

# Whether this run asks for a test: one of the test actions, a *_TEST toggle that is on, or
# POWER_TEST, which takes shutdown, reboot, race, button or battery instead of ON.
_test_run() {
    local action name
    for action in "${ACTIONS[@]}"; do
        case "$action" in
            test | smoke | command-line-smoke | test-all | benchmark)
                return 0
                ;;
        esac
    done
    if [ -n "${POWER_TEST:-}" ] && [ "$POWER_TEST" != OFF ]; then
        return 0
    fi
    while IFS= read -r name; do
        if [[ "$name" == *_TEST ]] && _is_on "${!name}"; then
            return 0
        fi
    done < <(compgen -e)
    return 1
}

# SPLASH=ON|OFF, else on for an interactive run and for SPLASH_TEST, off for any other test (see
# _usage).
_splash_wanted() {
    if _is_on "${SPLASH_TEST:-OFF}"; then
        # The panic parts that need no splash boot verbose, as the screen a panic shows does not depend on one.
        case "${SPLASH_PART:-frames}" in
            panic_early | panic_late | panic_tty2 | panic_fb | panic_modes | panic_two)
                return 1
                ;;
        esac
    fi
    case "${SPLASH:-}" in
        "")
            if _is_on "${SPLASH_TEST:-OFF}"; then
                return 0
            fi
            # The session's lock part checks the handover from the splash.
            if _is_on "${SESSION_TEST:-OFF}" && [ "${SESSION_PART:-lock}" = lock ]; then
                return 0
            fi
            ! _test_run
            ;;
        ON | 1)
            return 0
            ;;
        OFF | 0)
            if _is_on "${SPLASH_TEST:-OFF}"; then
                _err "SPLASH_TEST=ON needs the splash, not SPLASH=$SPLASH."
                exit 1
            fi
            return 1
            ;;
        *)
            _err "SPLASH must be ON or OFF, not '$SPLASH'."
            exit 1
            ;;
    esac
}

# SCALE=100|125|150|200: the desktop's interface scale, staged as /etc/session.
_interface_scale() {
    case "${SCALE:-100}" in
        100 | 125 | 150 | 200)
            printf '%s' "${SCALE:-100}"
            ;;
        *)
            _err "SCALE must be 100, 125, 150 or 200, not '$SCALE'."
            exit 1
            ;;
    esac
}

# SESSION=desktop|text; the default is as SPLASH's.
_session_wanted() {
    if _is_on "${SESSION_TEST:-OFF}"; then
        return 0
    fi
    case "${SESSION:-}" in
        "")
            ! _test_run
            ;;
        text)
            return 1
            ;;
        desktop)
            return 0
            ;;
        *)
            _err "SESSION must be desktop or text, not '$SESSION'."
            exit 1
            ;;
    esac
}

_kernel_command_line() {
    local test_mode="$1"
    local screen="$2"
    local root="${KERNEL_ROOT:-}"
    local -a words=("screen=$screen")
    if [ -z "$root" ] && _is_on "${ROOT_TEST:-OFF}"; then
        root=vda3
    fi
    if [ -n "$root" ]; then
        words+=("root=$root")
    fi
    if [ -n "${KERNEL_USB:-}" ]; then
        words+=("usb=$KERNEL_USB")
    fi
    if _is_on "${KERNEL_RECOVERY:-OFF}" || _is_on "${RECOVERY_TEST:-OFF}"; then
        words+=(recovery)
    fi
    local usbhid="${KERNEL_USBHID:-}"
    if [ -z "$usbhid" ] && _is_on "${USB_FALLBACK_TEST:-OFF}"; then
        usbhid=report
    fi
    if [ -n "$usbhid" ]; then
        words+=("usbhid=$usbhid")
    fi
    if [ -n "${KERNEL_PS2:-}" ]; then
        words+=("ps2=$KERNEL_PS2")
    fi
    if [ -n "${KERNEL_STORAGE:-}" ]; then
        words+=("storage=$KERNEL_STORAGE")
    fi
    if [ -n "${KERNEL_APIC:-}" ]; then
        words+=("apic=$KERNEL_APIC")
    fi
    if [ -n "${KERNEL_CALIBRATE:-}" ]; then
        words+=("calibrate=$KERNEL_CALIBRATE")
    fi
    if [ -n "${KERNEL_KEYMAP:-}" ]; then
        words+=("keymap=$KERNEL_KEYMAP")
    elif _is_on "${KEYMAP_TEST:-OFF}"; then
        words+=("keymap=gb")
    fi
    if [ -n "$test_mode" ]; then
        words+=("test=$test_mode")
    fi
    if _splash_wanted; then
        words+=("boot=splash")
    fi
    if _session_wanted; then
        words+=("session=desktop")
    fi
    printf '%s' "${words[*]}"
}

# Limine's quiet: yes, which hides its loading lines, goes with the splash and no menu.
_limine_quiet() {
    _splash_wanted && [ "$1" = 0 ]
}

# What iso writes into limine.conf for the kernel's command line and quiet, as two lines, for
# tools/check_command_lines.py: the matrix runs its cases as smoke, which makes them tests.
command_line() {
    local test_mode screen
    test_mode=$(_kernel_test_mode) || exit 1
    screen=$(_screen_size) || exit 1
    printf 'cmdline: %s\n' "$(_kernel_command_line "$test_mode" "$screen")"
    if _limine_quiet "${LIMINE_TIMEOUT:-0}"; then
        printf 'quiet: yes\n'
    else
        printf 'quiet: no\n'
    fi
}

_aarch64_firmware() {
    if [ -n "${QEMU_EFI:-}" ] && [ -f "$QEMU_EFI" ]; then
        printf '%s\n' "$QEMU_EFI"
        return
    fi

    local firmware
    for firmware in \
        /opt/homebrew/share/qemu/edk2-aarch64-code.fd \
        /usr/share/AAVMF/AAVMF_CODE.fd \
        /usr/share/qemu-efi-aarch64/QEMU_EFI.fd; do
        if [ -f "$firmware" ]; then
            printf '%s\n' "$firmware"
            return
        fi
    done

    return 1
}

_x86_64_firmware() {
    if [ -n "${QEMU_OVMF:-}" ] && [ -f "$QEMU_OVMF" ]; then
        printf '%s\n' "$QEMU_OVMF"
        return
    fi

    local firmware
    for firmware in \
        /opt/homebrew/share/qemu/edk2-x86_64-code.fd \
        /usr/local/share/qemu/edk2-x86_64-code.fd \
        /usr/share/OVMF/OVMF_CODE.fd \
        /usr/share/OVMF/OVMF_CODE_4M.fd \
        /usr/share/edk2/ovmf/OVMF_CODE.fd \
        /usr/share/qemu/OVMF.fd; do
        if [ -f "$firmware" ]; then
            printf '%s\n' "$firmware"
            return
        fi
    done

    return 1
}

# swiftc from a swift.org toolchain: SWIFTC if set, otherwise the toolchain swiftly selects for
# this checkout (.swift-version). Xcode's swiftc does not reliably target ELF, so it is not used.
_swift_compiler() {
    if [ -n "${SWIFTC:-}" ]; then
        printf '%s\n' "$SWIFTC"
        return
    fi
    command -v swiftly >/dev/null 2>&1 || return 1
    local toolchain
    toolchain=$(cd "$SCRIPT_DIR" && swiftly use --print-location 2>/dev/null) || return 1
    [ -x "$toolchain/usr/bin/swiftc" ] || return 1
    printf '%s\n' "$toolchain/usr/bin/swiftc"
}

# Shallow, sparse clones of what the runtime build reads. The Swift sources get
# src/user/swift_concurrency/swift.patch, applied again from a clean tree whenever it changes.
_fetch_swift_runtime_sources() {
    local swift="$SCRIPT_DIR/deps/swift"
    local string_processing="$SCRIPT_DIR/deps/swift-experimental-string-processing"
    local patch="$SCRIPT_DIR/src/user/swift_concurrency/swift.patch"
    local applied="$SCRIPT_DIR/deps/swift.patch.applied"
    if [ ! -d "$swift/.git" ]; then
        _print "Fetching the Swift sources ($SWIFT_SOURCE_TAG)"
        rm -f "$applied"
        git clone --branch="$SWIFT_SOURCE_TAG" --depth=1 --filter=blob:none --no-checkout \
            https://github.com/swiftlang/swift.git "$swift"
    fi
    # Set every time, so a clone made with an older list gets what is added to it.
    git -C "$swift" sparse-checkout set --no-cone /include/swift/ /lib/Demangling/ \
        /lib/Threading/ /stdlib/include/ /stdlib/public/Concurrency/ \
        /stdlib/public/CommandLineSupport/ /stdlib/public/CompatibilityOverride/ \
        /stdlib/public/Cxx/ /stdlib/public/LLVMSupport/ \
        /stdlib/public/SwiftOnoneSupport/ /stdlib/public/SwiftShims/ /stdlib/public/core/ \
        /stdlib/public/runtime/ /stdlib/public/stubs/ /utils/gyb.py /utils/SwiftIntTypes.py \
        /utils/SwiftFloatingPointTypes.py /utils/availability-macros.def
    git -C "$swift" checkout --quiet
    if ! cmp -s "$patch" "$applied"; then
        _print "Patching the Swift sources"
        git -C "$swift" checkout --quiet -- .
        git -C "$swift" apply "$patch"
        cp "$patch" "$applied"
    fi
    if [ ! -d "$string_processing/.git" ]; then
        _print "Fetching swift-experimental-string-processing ($SWIFT_SOURCE_TAG)"
        git clone --branch="$SWIFT_SOURCE_TAG" --depth=1 --filter=blob:none --no-checkout \
            https://github.com/swiftlang/swift-experimental-string-processing.git \
            "$string_processing"
        git -C "$string_processing" sparse-checkout set --no-cone /Sources/_CUnicode/ \
            /Sources/_RegexParser/ /Sources/_StringProcessing/ /Sources/RegexBuilder/
        git -C "$string_processing" checkout --quiet
    fi
}

# The Swift compiler's own sources (L4, spike 0a), a second sparse clone of the same tag next to the
# runtime clone. tools/swift/swift-compiler.patch is applied again from a clean tree when it changes.
_fetch_swift_compiler_sources() {
    local swift="$SCRIPT_DIR/deps/swift-compiler"
    local patch="$SCRIPT_DIR/tools/swift/swift-compiler.patch"
    local applied="$SCRIPT_DIR/deps/swift-compiler.patch.applied"
    if [ ! -d "$swift/.git" ]; then
        _print "Fetching the Swift compiler sources ($SWIFT_SOURCE_TAG)"
        rm -f "$applied"
        git clone --branch="$SWIFT_SOURCE_TAG" --depth=1 --filter=blob:none --no-checkout \
            https://github.com/swiftlang/swift.git "$swift"
    fi
    git -C "$swift" sparse-checkout set --no-cone /include/ /lib/ /tools/ /stdlib/include/ \
        /stdlib/public/SwiftShims/ /stdlib/public/runtime/ /SwiftCompilerSources/ /cmake/ /utils/ /bindings/ /CMakeLists.txt
    git -C "$swift" checkout --quiet
    if [ -f "$patch" ] && ! cmp -s "$patch" "$applied"; then
        _print "Patching the Swift compiler sources"
        git -C "$swift" checkout --quiet -- .
        git -C "$swift" apply "$patch"
        cp "$patch" "$applied"
    fi
    if [ ! -d "$SCRIPT_DIR/deps/swift-cmark/.git" ]; then
        _print "Fetching swift-cmark ($SWIFT_SOURCE_TAG)"
        git clone --branch="$SWIFT_SOURCE_TAG" --depth=1 \
            https://github.com/swiftlang/swift-cmark.git "$SCRIPT_DIR/deps/swift-cmark"
    fi
}

# LLVM's libc++, libc++abi and compiler-rt builtins (and, in later steps, lld), from the tag of the
# Swift release the pinned toolchain came from. tools/llvm/llvm.patch is applied again from a clean
# tree whenever it changes.
_fetch_llvm_sources() {
    local llvm="$SCRIPT_DIR/deps/llvm"
    local patch="$SCRIPT_DIR/tools/llvm/llvm.patch"
    local applied="$SCRIPT_DIR/deps/llvm.patch.applied"
    if [ ! -d "$llvm/.git" ]; then
        _print "Fetching the LLVM sources ($SWIFT_SOURCE_TAG)"
        rm -f "$applied"
        git clone --branch="$SWIFT_SOURCE_TAG" --depth=1 --filter=blob:none --no-checkout \
            https://github.com/swiftlang/llvm-project.git "$llvm"
    fi
    # Set every time, so a clone made with an older list gets what is added to it.
    git -C "$llvm" sparse-checkout set --no-cone /cmake/ /third-party/ /llvm/ /lld/ /libcxx/ \
        /libcxxabi/ /runtimes/ /compiler-rt/ /libunwind/ /libc/ /clang/ /clang-tools-extra/
    git -C "$llvm" checkout --quiet
    if ! cmp -s "$patch" "$applied"; then
        _print "Patching the LLVM sources"
        git -C "$llvm" checkout --quiet -- .
        git -C "$llvm" clean -fdq
        git -C "$llvm" apply "$patch"
        cp "$patch" "$applied"
    fi
}

# The LLVM runtime archives for ARCH, in build/<arch>/llvm-runtime (CMake runs the same script
# when a program that links them is built).
llvm_runtime() {
    _require_arch
    _require_tools git cmake ninja
    local swiftc
    if ! swiftc=$(_swift_compiler); then
        _err "The LLVM runtime needs a Swift toolchain's clang (swiftly or SWIFTC)."
        exit 1
    fi
    _fetch_llvm_sources
    "$SCRIPT_DIR/tools/llvm/build_runtime.sh" "$ARCH" "$(dirname "$swiftc")" \
        "$(_build_dir)/llvm-runtime"
}

# An ELF-only ld.lld for ARCH in build/<arch>/ld.lld, built from deps/llvm against our libc and the
# LLVM runtime (a stripped binary; it is on no image by default).
lld() {
    _require_arch
    _require_tools git cmake ninja
    local swiftc
    if ! swiftc=$(_swift_compiler); then
        _err "ld.lld needs a Swift toolchain's clang (swiftly or SWIFTC)."
        exit 1
    fi
    build
    llvm_runtime
    "$SCRIPT_DIR/tools/llvm/build_lld.sh" "$ARCH" "$(dirname "$swiftc")" "$(_build_dir)"
    "$SCRIPT_DIR/tools/llvm/build_linktest.sh" "$ARCH" "$(dirname "$swiftc")" "$(_build_dir)"
}

# libfeatheros_eh.a (unwinder and exception runtime) in build/<arch>/llvm-runtime, when a Swift
# toolchain's clang and cmake are there; without it the SDK builds programs without exceptions.
llvm_eh_if_possible() {
    local swiftc
    if ! swiftc=$(_swift_compiler) || ! command -v cmake >/dev/null 2>&1; then
        _print "No Swift toolchain: the SDK gets no exception runtime"
        return 0
    fi
    _fetch_llvm_sources
    "$SCRIPT_DIR/tools/llvm/build_eh.sh" "$ARCH" "$(dirname "$swiftc")" \
        "$(_build_dir)/llvm-runtime"
}

# The SDK for ARCH in build/<arch>/sdk: headers, static libraries, crt0.o, the linker script and a
# CMake toolchain file, for programs built outside this tree (docs/development/build.md, "SDK").
sdk() {
    _require_arch
    build
    llvm_eh_if_possible
    (cd "$(_build_dir)" && cmake --build . --target featheros_sdk)
}

# llvm-ar, llvm-mc and the binary utilities for ARCH in build/<arch>/ (stripped, ELF only, no lld; on no image by default).
llvm_tools() {
    _require_arch
    _require_tools git cmake ninja
    local swiftc
    if ! swiftc=$(_swift_compiler); then
        _err "llvm-ar and llvm-mc need a Swift toolchain's clang (swiftly or SWIFTC)."
        exit 1
    fi
    build
    llvm_runtime
    "$SCRIPT_DIR/tools/llvm/build_tools.sh" "$ARCH" "$(dirname "$swiftc")" "$(_build_dir)"
}

# SwiftCompilerSources (the compiler's Swift code) for ARCH in build/<arch>/swift-compiler/, compile only.
# Needs the generated LLVM and clang headers of the clang action and the full-Swift standard library.
swift_in_swift() {
    _require_arch
    local swiftc
    if ! swiftc=$(_swift_compiler); then
        _err "swift-in-swift needs a Swift toolchain (swiftly or SWIFTC)."
        exit 1
    fi
    build
    llvm_runtime
    if [ ! -d "$(_build_dir)/clang-work/build/include" ]; then
        _err "swift-in-swift needs the generated clang headers: run the clang action first."
        exit 1
    fi
    "$SCRIPT_DIR/tools/swift/build_swift_in_swift.sh" "$ARCH" "$swiftc" "$(_build_dir)"
}

# swift-frontend for ARCH in build/<arch>/ (stripped; swift-frontend.unstripped beside it): the compiler's C++
# libraries and cmark (-Os, SWIFT_CXX_OPT), SwiftCompilerSources at -O (SWIFT_OPT), linked with the clang
# libraries and the full-Swift runtime. On no image by default. SWIFT_FRONTEND_MACROS=OFF leaves out ASTGen and
# swift-syntax (10 MB smaller, no macros, no #isolation).
swift_frontend() {
    _require_arch
    local swiftc
    if ! swiftc=$(_swift_compiler); then
        _err "swift-frontend needs a Swift toolchain (swiftly or SWIFTC)."
        exit 1
    fi
    _require_tools git cmake ninja
    _fetch_swift_compiler_sources
    SWIFT_OPT="${SWIFT_OPT:--O}" swift_in_swift
    if _is_on "${SWIFT_FRONTEND_MACROS:-ON}"; then
        # The macro half (ASTGen, swift-syntax, SWIFT_BUILD_SWIFT_SYNTAX) is a second C++ tree in swift-compiler-cxx-syntax.
        SWIFT_SYNTAX_OPT=O swift_syntax
        "$SCRIPT_DIR/tools/swift/build_astgen.sh" "$ARCH" "$swiftc" "$(_build_dir)"
        SWIFT_SYNTAX_BUILT_IN=1 SWIFT_CXX_DIR=swift-compiler-cxx-syntax \
            "$SCRIPT_DIR/tools/swift/build_swift_cxx.sh" "$ARCH" "$(dirname "$swiftc")" "$(_build_dir)"
        SWIFT_SYNTAX_BUILT_IN=1 SWIFT_CXX_DIR=swift-compiler-cxx-syntax SWIFT_SYNTAX_OPT=O \
            "$SCRIPT_DIR/tools/swift/link_swift_frontend.sh" "$ARCH" "$(dirname "$swiftc")" "$(_build_dir)"
        return
    fi
    "$SCRIPT_DIR/tools/swift/build_swift_cxx.sh" "$ARCH" "$(dirname "$swiftc")" "$(_build_dir)"
    "$SCRIPT_DIR/tools/swift/link_swift_frontend.sh" "$ARCH" "$(dirname "$swiftc")" "$(_build_dir)"
}

# swift-syntax's macro-plugin stack for ARCH in build/<arch>/swift-syntax/<opt>/ (SWIFT_SYNTAX_OPT=Onone
# or O), then the macroplugin program that links it.
swift_syntax() {
    _require_arch
    local swiftc
    if ! swiftc=$(_swift_compiler); then
        _err "swift-syntax needs a Swift toolchain (swiftly or SWIFTC)."
        exit 1
    fi
    if [ ! -d "$SCRIPT_DIR/deps/swift-syntax/Sources" ]; then
        _print "Fetching swift-syntax ($SWIFT_SOURCE_TAG)"
        git clone --quiet --branch="$SWIFT_SOURCE_TAG" --depth=1 \
            https://github.com/swiftlang/swift-syntax.git "$SCRIPT_DIR/deps/swift-syntax"
    fi
    build
    "$SCRIPT_DIR/tools/swift/build_swift_syntax.sh" "$ARCH" "$swiftc" "$(_build_dir)" \
        "${SWIFT_SYNTAX_OPT:-Onone}"
    build
}

# mbedTLS (unpatched, pinned tag and commit) and curl's CA bundle (pinned sha256) in deps/, for fetch's
# https. A failed download leaves the build without TLS, with a note; a hash mismatch is an error.
_fetch_tls_sources() {
    local src="$SCRIPT_DIR/deps/mbedtls"
    if [ ! -d "$src/.git" ]; then
        _print "Fetching mbedTLS ($MBEDTLS_TAG)"
        if ! git clone --quiet --branch="$MBEDTLS_TAG" --depth=1 \
            https://github.com/Mbed-TLS/mbedtls.git "$src"; then
            _print "mbedTLS could not be fetched, so https is left out"
            rm -rf "$src"
            return 0
        fi
    fi
    if [ "$(git -C "$src" rev-parse HEAD)" != "$MBEDTLS_COMMIT" ]; then
        _err "deps/mbedtls is not at $MBEDTLS_COMMIT ($MBEDTLS_TAG)"
        exit 1
    fi
    local bundle="$SCRIPT_DIR/deps/cacert.pem"
    if [ ! -f "$bundle" ]; then
        _print "Fetching the CA bundle"
        curl -sSfL -o "$bundle.part" https://curl.se/ca/cacert.pem || {
            _print "The CA bundle could not be fetched, so the image has none"
            rm -f "$bundle.part"
            return 0
        }
        mv "$bundle.part" "$bundle"
    fi
    local hash
    hash=$(python3 -c 'import hashlib,sys; print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest())' "$bundle")
    if [ "$hash" != "$CACERT_SHA256" ]; then
        _err "deps/cacert.pem has sha256 $hash, not the pinned $CACERT_SHA256 (tools/tls/update_ca.sh)"
        exit 1
    fi
}

# Ninja, from the pinned release tag in deps/ninja; tools/ninja/ninja.patch is applied again from a
# clean tree whenever it changes.
_fetch_ninja_sources() {
    local src="$SCRIPT_DIR/deps/ninja"
    local patch="$SCRIPT_DIR/tools/ninja/ninja.patch"
    local applied="$SCRIPT_DIR/deps/ninja.patch.applied"
    if [ ! -d "$src/.git" ]; then
        _print "Fetching Ninja ($NINJA_TAG)"
        rm -f "$applied"
        git clone --quiet --branch="$NINJA_TAG" --depth=1 \
            https://github.com/ninja-build/ninja.git "$src"
    fi
    if ! cmp -s "$patch" "$applied"; then
        _print "Patching Ninja"
        git -C "$src" checkout --quiet -- .
        git -C "$src" clean -fdq
        git -C "$src" apply "$patch"
        cp "$patch" "$applied"
    fi
}

# Ninja for ARCH in build/<arch>/ninja (stripped; on no image by default), built against the SDK.
ninja_port() {
    _require_arch
    _require_tools git
    sdk
    _fetch_ninja_sources
    "$SCRIPT_DIR/tools/ninja/build_ninja.sh" "$ARCH" "$(_build_dir)"
}

# zlib, from the pinned release tag in deps/zlib (unpatched), as libz.a in build/<arch>/zlib/; the SDK
# is regenerated so that it carries libz.a, zlib.h and zconf.h, and ztest is built against it.
zlib_port() {
    _require_arch
    _require_tools git
    local src="$SCRIPT_DIR/deps/zlib"
    if [ ! -d "$src/.git" ]; then
        _print "Fetching zlib ($ZLIB_TAG)"
        git clone --quiet --branch="$ZLIB_TAG" --depth=1 https://github.com/madler/zlib.git "$src"
    fi
    sdk
    "$SCRIPT_DIR/tools/zlib/build_zlib.sh" "$ARCH" "$(_build_dir)" lib
    (cd "$(_build_dir)" && cmake --build . --target featheros_sdk)
    "$SCRIPT_DIR/tools/zlib/build_zlib.sh" "$ARCH" "$(_build_dir)" test
}

# git, from the pinned release tag in deps/git; tools/git/git.patch is applied again from a clean
# tree whenever it changes. Needs zlib. Writes build/<arch>/git (stripped; on no image by default).
git_port() {
    _require_arch
    _require_tools git make
    local src="$SCRIPT_DIR/deps/git"
    local patch="$SCRIPT_DIR/tools/git/git.patch"
    local applied="$SCRIPT_DIR/deps/git.patch.applied"
    if [ ! -d "$src/.git" ]; then
        _print "Fetching git ($GIT_TAG)"
        rm -f "$applied"
        git clone --quiet --branch="$GIT_TAG" --depth=1 https://github.com/git/git.git "$src"
    fi
    if ! cmp -s "$patch" "$applied"; then
        _print "Patching git"
        git -C "$src" checkout --quiet -- .
        git -C "$src" clean -fdxq
        if [ -s "$patch" ]; then git -C "$src" apply "$patch"; fi
        cp "$patch" "$applied"
    fi
    zlib_port
    "$SCRIPT_DIR/tools/git/build_git.sh" "$ARCH" "$(_build_dir)"
}

# Dropbear (ssh client and dropbearkey), from the pinned release tarball unpacked into deps/dropbear
# with its own git repository; tools/dropbear/dropbear.patch is applied again from a clean tree
# whenever it changes. Writes build/<arch>/dbclient and dropbearkey (stripped; on no image by default).
dropbear_port() {
    _require_arch
    _require_tools git curl tar openssl
    local src="$SCRIPT_DIR/deps/dropbear"
    local tarball="$SCRIPT_DIR/deps/dropbear-$DROPBEAR_VERSION.tar.bz2"
    local patch="$SCRIPT_DIR/tools/dropbear/dropbear.patch"
    local applied="$SCRIPT_DIR/deps/dropbear.patch.applied"
    if [ ! -d "$src/.git" ]; then
        _print "Fetching Dropbear ($DROPBEAR_VERSION)"
        rm -f "$applied"
        if [ ! -f "$tarball" ]; then
            curl -fsSL -o "$tarball" "https://matt.ucc.asn.au/dropbear/releases/dropbear-$DROPBEAR_VERSION.tar.bz2"
        fi
        local sum
        sum="$(openssl dgst -sha256 "$tarball" | sed 's/^.*= //')"
        if [ "$sum" != "$DROPBEAR_SHA256" ]; then
            rm -f "$tarball"
            _err "dropbear tarball: sha256 mismatch ($sum)"
            exit 1
        fi
        rm -rf "$src"
        mkdir -p "$src"
        tar -xjf "$tarball" -C "$src" --strip-components=1
        git -C "$src" init --quiet
        git -C "$src" add -A
        git -C "$src" -c user.name=deps -c user.email=deps@localhost commit --quiet -m "dropbear $DROPBEAR_VERSION"
    fi
    if ! cmp -s "$patch" "$applied"; then
        _print "Patching Dropbear"
        git -C "$src" checkout --quiet -- .
        git -C "$src" clean -fdxq
        if [ -s "$patch" ]; then git -C "$src" apply "$patch"; fi
        cp "$patch" "$applied"
    fi
    sdk
    "$SCRIPT_DIR/tools/dropbear/build_dropbear.sh" "$ARCH" "$(_build_dir)"
}

# GNU make (GPL-3, a separate program, linked into nothing), from the pinned release tarball unpacked
# into deps/make with its own git repository; tools/make/make.patch is applied again from a clean
# tree whenever it changes. Writes build/<arch>/make (stripped; on no image by default).
make_port() {
    _require_arch
    _require_tools git curl tar
    local src="$SCRIPT_DIR/deps/make"
    local tarball="$SCRIPT_DIR/deps/make-$MAKE_VERSION.tar.gz"
    local patch="$SCRIPT_DIR/tools/make/make.patch"
    local applied="$SCRIPT_DIR/deps/make.patch.applied"
    if [ ! -d "$src/.git" ]; then
        _print "Fetching make ($MAKE_VERSION)"
        rm -f "$applied"
        if [ ! -f "$tarball" ]; then
            curl -fsSL -o "$tarball" "https://ftp.gnu.org/gnu/make/make-$MAKE_VERSION.tar.gz"
        fi
        local sum
        sum="$(openssl dgst -sha256 "$tarball" | sed 's/^.*= //')"
        if [ "$sum" != "$MAKE_SHA256" ]; then
            rm -f "$tarball"
            _err "make tarball: sha256 mismatch ($sum)"
            exit 1
        fi
        rm -rf "$src"
        mkdir -p "$src"
        tar -xzf "$tarball" -C "$src" --strip-components=1
        git -C "$src" init --quiet
        git -C "$src" add -A
        git -C "$src" -c user.name=deps -c user.email=deps@localhost commit --quiet -m "make $MAKE_VERSION"
    fi
    if ! cmp -s "$patch" "$applied"; then
        _print "Patching make"
        git -C "$src" checkout --quiet -- .
        git -C "$src" clean -fdxq
        if [ -s "$patch" ]; then git -C "$src" apply "$patch"; fi
        cp "$patch" "$applied"
    fi
    sdk
    "$SCRIPT_DIR/tools/make/build_make.sh" "$ARCH" "$(_build_dir)"
}

# CMake (BSD-3, a separate program), from the pinned release tarball unpacked into deps/cmake-src
# (deps/cmake holds Catch2.cmake) with its own git repository; tools/cmake/cmake.patch is applied
# again from a clean tree whenever it changes. Needs a host cmake and ninja. Writes
# build/<arch>/cmake (stripped) and build/<arch>/cmake-share/ (on no image by default).
cmake_port() {
    _require_arch
    _require_tools git curl tar cmake ninja
    local src="$SCRIPT_DIR/deps/cmake-src"
    local tarball="$SCRIPT_DIR/deps/cmake-$CMAKE_VERSION.tar.gz"
    local patch="$SCRIPT_DIR/tools/cmake/cmake.patch"
    local applied="$SCRIPT_DIR/deps/cmake-src.patch.applied"
    if [ ! -d "$src/.git" ]; then
        _print "Fetching cmake ($CMAKE_VERSION)"
        rm -f "$applied"
        if [ ! -f "$tarball" ]; then
            curl -fsSL -o "$tarball" "https://github.com/Kitware/CMake/releases/download/v$CMAKE_VERSION/cmake-$CMAKE_VERSION.tar.gz"
        fi
        local sum
        sum="$(openssl dgst -sha256 "$tarball" | sed 's/^.*= //')"
        if [ "$sum" != "$CMAKE_SHA256" ]; then
            rm -f "$tarball"
            _err "cmake tarball: sha256 mismatch ($sum)"
            exit 1
        fi
        rm -rf "$src"
        mkdir -p "$src"
        tar -xzf "$tarball" -C "$src" --strip-components=1
        git -C "$src" init --quiet
        git -C "$src" add -A
        git -C "$src" -c user.name=deps -c user.email=deps@localhost commit --quiet -m "cmake $CMAKE_VERSION"
    fi
    if ! cmp -s "$patch" "$applied"; then
        _print "Patching cmake"
        git -C "$src" checkout --quiet -- .
        git -C "$src" clean -fdxq
        if [ -s "$patch" ]; then git -C "$src" apply "$patch"; fi
        cp "$patch" "$applied"
    fi
    sdk
    "$SCRIPT_DIR/tools/cmake/build_cmake.sh" "$ARCH" "$(_build_dir)"
}

# A C-only clang for ARCH in build/<arch>/clang (stripped; on no image by default).
clang() {
    _require_arch
    _require_tools git cmake ninja
    local swiftc
    if ! swiftc=$(_swift_compiler); then
        _err "clang needs a Swift toolchain's clang (swiftly or SWIFTC)."
        exit 1
    fi
    build
    llvm_runtime
    "$SCRIPT_DIR/tools/llvm/build_clang.sh" "$ARCH" "$(dirname "$swiftc")" "$(_build_dir)"
}

# clangd (LSP spike, docs/plans/lsp.md) in build/<arch>/clangd; needs the clang-tools-extra sources.
clangd() {
    _require_arch
    _require_tools git cmake ninja
    local swiftc
    if ! swiftc=$(_swift_compiler); then
        _err "clangd needs a Swift toolchain's clang (swiftly or SWIFTC)."
        exit 1
    fi
    build
    llvm_runtime
    CLANGD=1 "$SCRIPT_DIR/tools/llvm/build_clang.sh" "$ARCH" "$(dirname "$swiftc")" "$(_build_dir)"
}

build() {
    _require_arch
    _require_tools git make cmake ninja
    case "$BUILD_TYPE" in
        Debug | Release) ;;
        *)
            _err "Unsupported BUILD_TYPE='$BUILD_TYPE'. Choose Debug or Release."
            exit 1
            ;;
    esac
    case "$ARCH" in
        x86_64)
            _require_tools x86_64-elf-gcc x86_64-elf-g++ x86_64-elf-ld x86_64-elf-ar nasm
            ;;
        aarch64)
            _require_tools aarch64-elf-gcc aarch64-elf-g++ aarch64-elf-ld aarch64-elf-ar
            ;;
        *)
            _err "Unsupported ARCH='$ARCH'. Choose x86_64 or aarch64."
            exit 1
            ;;
    esac
    if [ ! -d "$SCRIPT_DIR/deps/limine" ]; then
        _print "Fetching limine"
        git clone --branch="$LIMINE_TAG" --depth=1 https://github.com/limine-bootloader/limine.git deps/limine
        make -C deps/limine
    fi

    _fetch_tls_sources

    local swiftc
    if ! swiftc=$(_swift_compiler); then
        swiftc=""
        _print "No Swift toolchain (swiftly or SWIFTC), so the Swift programs are skipped"
    else
        _fetch_swift_runtime_sources
        _fetch_llvm_sources
    fi

    local build_dir
    build_dir=$(_build_dir)
    mkdir -p "$build_dir"
    cd "$build_dir"

    local kernel_tests=OFF test_mode
    test_mode=$(_kernel_test_mode) || exit 1
    if _is_on "${KERNEL_TESTS:-OFF}" || [ -n "$test_mode" ]; then
        kernel_tests=ON
    fi
    local probe=OFF
    if _is_on "${PROBE_BUILD:-OFF}"; then
        probe=ON
    fi
    _print "Build $ARCH ($BUILD_TYPE, kernel test hooks $kernel_tests, remote probe $probe)"
    cmake --fresh "$SCRIPT_DIR" -G Ninja -DARCH="$ARCH" -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
        -DFEATHEROS_SWIFTC="$swiftc" -DFEATHEROS_KERNEL_TESTS="$kernel_tests" \
        -DFEATHEROS_PROBE="$probe"

    time cmake --build . --parallel
    _image_inputs
}

# What every image of a build shares: the initramfs, Limine's tool and, on AArch64, QEMU's device
# tree.
_image_inputs() {
    _require_tools make cc python3 tar "$ARCH-elf-strip"

    local build_dir
    build_dir=$(_build_dir)
    local initramfs_path="$build_dir/initramfs.tar"
    # The CMake build compiles the programs (src/user/CMakeLists.txt) into this directory.
    local programs_dir="$build_dir/programs"
    local -a programs=("$programs_dir"/*-"$ARCH".elf)
    if [ ! -f "${programs[0]}" ]; then
        _err "No user programs in $programs_dir."
        exit 1
    fi
    # The initramfs holds /system, where each program is a file named after it, as "ls", and /etc.
    local root_dir="$build_dir/initramfs"
    local system_dir="$root_dir/system"
    # The programs the test disk's root gets in /bin, and the administrative programs in /sbin (tools/create_test_disk.py).
    local disk_programs_dir="$build_dir/disk-programs"
    rm -rf "$root_dir" "$build_dir/system" "$disk_programs_dir"
    mkdir -p "$system_dir" "$disk_programs_dir/bin" "$disk_programs_dir/sbin"
    cp "$SCRIPT_DIR/initramfs/hello.txt" "$SCRIPT_DIR/initramfs/init.conf" \
        "$SCRIPT_DIR/initramfs/init.desktop.conf" \
        "$SCRIPT_DIR/initramfs/sample.json" "$SCRIPT_DIR/initramfs/http-request.txt" \
        "$SCRIPT_DIR/initramfs/http-response.txt" "$system_dir/"
    # The probe idles until an image's /system/probe.conf names a server; the initramfs's etc/
    # subfolders never reach /etc, so it is a built-in service.
    if _is_on "${PROBE_BUILD:-OFF}"; then
        printf 'respawn probe\n' | tee -a "$system_dir/init.conf" >>"$system_dir/init.desktop.conf"
    fi
    # LOGIN_FALLBACK_TEST: init must find no /system/init.conf and start its own fallback.
    if _is_on "${LOGIN_FALLBACK_TEST:-OFF}"; then
        rm "$system_dir/init.conf"
    fi
    cp -R "$SCRIPT_DIR/initramfs/etc" "$root_dir/"
    if [ -f "$SCRIPT_DIR/deps/cacert.pem" ]; then
        mkdir -p "$system_dir/etc/ssl"
        cp "$SCRIPT_DIR/deps/cacert.pem" "$system_dir/etc/ssl/cert.pem"
    fi
    cp -R "$SCRIPT_DIR/initramfs/srv" "$root_dir/"
    cp -R "$SCRIPT_DIR/initramfs/fonts" "$SCRIPT_DIR/initramfs/gui" "$SCRIPT_DIR/initramfs/apps" \
        "$SCRIPT_DIR/initramfs/zoneinfo" "$system_dir/"
    mkdir -p "$system_dir/share/doc"
    cp -R "$SCRIPT_DIR/docs/books/." "$system_dir/share/doc/"
    # Debug builds keep their debug information and symbols in build/<arch>/programs for gdb; the
    # copies the system runs leave both out, so they stay small (Embedded Swift's mangled names
    # alone take a quarter of a Swift program, and debug information three quarters of a
    # full-Swift one).
    local program
    for program in "${programs[@]}"; do
        local name="${program##*/}"
        if [ "$name" = "fdbtarget-$ARCH.elf" ]; then
            # fdb reads function names from the program's own symbol table; its smoke test needs them.
            cp "$program" "$system_dir/${name%-"$ARCH".elf}"
            cp "$SCRIPT_DIR/src/user/fdbtarget.cpp" "$system_dir/"
        else
            "$ARCH-elf-strip" --strip-all -o "$system_dir/${name%-"$ARCH".elf}" "$program"
        fi
        cp "$system_dir/${name%-"$ARCH".elf}" "$disk_programs_dir/bin/"
    done
    for program in init mount umount eject sync net dhcp service; do
        mv "$disk_programs_dir/bin/$program" "$disk_programs_dir/sbin/$program"
    done
    # The set-user-ID programs (docs/design/security.md 5.9) exist only here, after the strip, so the
    # bit is on the initramfs's copies alone; a /bin one would come before /system in PATH.
    for program in sudo su passwd; do
        if [ ! -f "$system_dir/$program" ]; then
            _err "$program is not among the programs in $programs_dir."
            exit 1
        fi
        rm -f "$disk_programs_dir/bin/$program"
        chmod 4755 "$system_dir/$program"
    done
    python3 "$SCRIPT_DIR/tools/create_bad_elf.py" --arch "$ARCH" "$system_dir/badelf"
    python3 "$SCRIPT_DIR/tools/create_bad_elf.py" --arch "$ARCH" --stack-window "$system_dir/stackelf"
    # macOS tar would otherwise add a "._name" AppleDouble entry for each file's metadata.
    export COPYFILE_DISABLE=1
    (cd "$root_dir" && tar -cf "$initramfs_path" -- system etc srv)
    python3 "$SCRIPT_DIR/tools/check_set_id.py" --archive "$initramfs_path"
    if ! _is_on "${PROBE_BUILD:-OFF}"; then
        python3 "$SCRIPT_DIR/tools/probe_config.py" check-absent "$initramfs_path" \
            "$build_dir/kernel.elf" || exit 1
    fi
    make -B -C "$SCRIPT_DIR/deps/limine" limine

    if [ "$ARCH" = "aarch64" ]; then
        _require_tools qemu-system-aarch64
        local dtb_path="$build_dir/virt.dtb"
        local dtb_disk="$build_dir/dtb-disk.img"
        python3 "$SCRIPT_DIR/tools/create_test_disk.py" "$dtb_disk" "$SCRIPT_DIR/initramfs/block.txt"
        qemu-system-aarch64 \
            -machine "virt,dumpdtb=$dtb_path" \
            -cpu cortex-a72 \
            -m 2G \
            -global virtio-mmio.force-legacy=false \
            -device virtio-keyboard-device \
            -drive "if=none,id=featheros_disk,file=$dtb_disk,format=raw" \
            -device virtio-blk-device,drive=featheros_disk \
            -netdev user,id=featheros_net \
            -device virtio-net-device,netdev=featheros_net
        rm -f "$dtb_disk"
        if [ ! -s "$dtb_path" ]; then
            _err "QEMU did not generate the AArch64 device tree."
            exit 1
        fi
    fi
}

clean() {
    if [ -d "$SCRIPT_DIR/build" ]; then
        _print "Removing build folder"
        rm -rf "$SCRIPT_DIR/build"
    fi

    if [ -d "$SCRIPT_DIR/iso_root" ]; then
        _print "Removing ISO folder"
        rm -rf "$SCRIPT_DIR/iso_root"
    fi

    rm -f "$SCRIPT_DIR"/barebones*.iso
}

clean_deps() {
    if [ -d "$SCRIPT_DIR/deps/stivale" ]; then
        _print "Cleaning stivale"
        rm -rf "$SCRIPT_DIR/deps/stivale"
    fi

    if [ -d "$SCRIPT_DIR/deps/limine" ]; then
        _print "Cleaning limine"
        rm -rf "$SCRIPT_DIR/deps/limine"
    fi

    if [ -d "$SCRIPT_DIR/deps/swift" ] || [ -d "$SCRIPT_DIR/deps/llvm-project" ] \
        || [ -d "$SCRIPT_DIR/deps/swift-experimental-string-processing" ]; then
        _print "Cleaning the Swift and string-processing sources"
        rm -rf "$SCRIPT_DIR/deps/swift" "$SCRIPT_DIR/deps/llvm-project" \
            "$SCRIPT_DIR/deps/swift-experimental-string-processing"
        rm -f "$SCRIPT_DIR/deps/swift.patch.applied"
    fi
}

iso() {
    _require_arch
    _require_tools mcopy mformat python3 xorriso

    local build_dir out_dir test_mode
    build_dir=$(_build_dir)
    out_dir=$(_out_dir)
    if [ ! -f "$build_dir/kernel.elf" ] || [ ! -f "$build_dir/initramfs.tar" ]; then
        _err "No kernel or initramfs in $build_dir; run './build.sh build' first."
        exit 1
    fi
    test_mode=$(_kernel_test_mode) || exit 1
    if [ -n "$test_mode" ] && ! grep -q '^FEATHEROS_KERNEL_TESTS:BOOL=ON$' "$build_dir/CMakeCache.txt"; then
        _err "$build_dir has no kernel test hooks for test=$test_mode; build with KERNEL_TESTS=ON."
        exit 1
    fi
    mkdir -p "$out_dir"
    local -a disk_args=()
    if _session_wanted && ! _test_run && [ "$(uname -s)" = Darwin ]; then
        disk_args+=(--mac-super-key)
    fi
    if _is_on "${SESSION_TEST:-OFF}"; then
        disk_args+=(--session-test --session-part "${SESSION_PART:-lock}"
            --desktop-compositor "$(_desktop_compositor_arguments)")
    fi
    local scale
    scale=$(_interface_scale)
    disk_args+=(--interface-scale "$scale")
    if _is_on "${LOGIN_TEST:-OFF}"; then
        disk_args+=(--login-service --second-root)
    fi
    if _is_on "${LOGIN_FALLBACK_TEST:-OFF}"; then
        disk_args+=(--second-root)
    fi
    if _is_on "${APPS_TEST:-OFF}" && [[ "${APPS_PART:-}" == viewer* || "${APPS_PART:-}" == deliver ]]; then
        disk_args+=(--apps-picture)
    fi
    python3 "$SCRIPT_DIR/tools/create_test_disk.py" "$(_disk_image)" \
        "$SCRIPT_DIR/initramfs/block.txt" --programs "$build_dir/disk-programs" \
        --layout "${DISK_LAYOUT:-mbr}" "${disk_args[@]}"
    python3 "$SCRIPT_DIR/tools/check_set_id.py" --image "$(_disk_image)"

    local iso_root="$out_dir/iso_root"
    local iso_path
    iso_path=$(_kernel_iso)
    rm -rf "$iso_root"
    mkdir -p "$iso_root/EFI/BOOT"
    local limine_timeout="${LIMINE_TIMEOUT:-0}"
    case "$limine_timeout" in
        *[!0-9]*)
            _err "LIMINE_TIMEOUT must be a number of seconds, not '$limine_timeout'."
            exit 1
            ;;
    esac
    local screen
    screen=$(_screen_size) || exit 1
    # quiet hides Limine's "Loading executable/module" lines, which a splash would sit under; the
    # firmware's own logo and text stay. With a menu (a timeout) the lines are the owner's to see.
    : >"$iso_root/limine.conf"
    if _limine_quiet "$limine_timeout"; then
        printf 'quiet: yes\n' >>"$iso_root/limine.conf"
    fi
    sed -e "s/^timeout: .*/timeout: $limine_timeout/" \
        -e "s/^\([[:space:]]*\(interface_\)\{0,1\}resolution:\) .*/\1 $screen/" \
        "$SCRIPT_DIR/configs/$ARCH/limine.conf" >>"$iso_root/limine.conf"
    local command_line
    command_line=$(_kernel_command_line "$test_mode" "$screen")
    if [ -n "$command_line" ]; then
        printf '\n    cmdline: %s\n' "$command_line" >>"$iso_root/limine.conf"
    fi
    cp "$build_dir/kernel.elf" "$SCRIPT_DIR/deps/limine/limine-uefi-cd.bin" "$iso_root/"
    # LOGIN_FALLBACK_TEST: init must find no /system/init.conf; SCALE adds /etc/session. The shared
    # archive stays as built.
    local scale
    scale=$(_interface_scale)
    local probe_secret="${PROBE_SECRET_FILE:-$SCRIPT_DIR/build/probe/secret}"
    if _is_on "${NETWORK_TEST:-OFF}" && [ "${NETWORK_PART:-}" = probe ]; then
        # The harness's probe server listens on this port; slirp's 10.0.2.2 is the host.
        PROBE_PORT=$(python3 "$SCRIPT_DIR/tools/probe_config.py" port)
        PROBE_ADDRESS="10.0.2.2:$PROBE_PORT"
        probe_secret="$out_dir/probe/secret"
        export PROBE_PORT PROBE_SECRET_FILE="$probe_secret"
    fi
    if [ -n "${PROBE_ADDRESS:-}" ]; then
        if ! grep -q '^FEATHEROS_PROBE:BOOL=ON$' "$build_dir/CMakeCache.txt"; then
            _err "PROBE_ADDRESS needs a PROBE_BUILD=ON build; $build_dir has no remote probe."
            exit 1
        fi
        python3 "$SCRIPT_DIR/tools/probe_config.py" secret "$probe_secret"
    fi
    if _is_on "${LOGIN_FALLBACK_TEST:-OFF}" || [ "$scale" != 100 ] || [ -n "${PROBE_ADDRESS:-}" ]; then
        local repack_dir="$out_dir/initramfs-repack"
        rm -rf "$repack_dir"
        mkdir -p "$repack_dir"
        tar -xpf "$build_dir/initramfs.tar" -C "$repack_dir"
        if _is_on "${LOGIN_FALLBACK_TEST:-OFF}"; then
            rm "$repack_dir/system/init.conf"
        fi
        if [ "$scale" != 100 ]; then
            printf 'scale=%s\n' "$scale" >"$repack_dir/etc/session"
        fi
        if [ -n "${PROBE_ADDRESS:-}" ]; then
            python3 "$SCRIPT_DIR/tools/probe_config.py" conf "$repack_dir/system/probe.conf" \
                "$PROBE_ADDRESS" "$probe_secret"
        fi
        export COPYFILE_DISABLE=1
        (cd "$repack_dir" && tar -cf "$iso_root/initramfs.tar" -- system etc srv)
        python3 "$SCRIPT_DIR/tools/check_set_id.py" --archive "$iso_root/initramfs.tar"
        rm -rf "$repack_dir"
    else
        cp "$build_dir/initramfs.tar" "$iso_root/"
    fi

    if [ "$ARCH" = "aarch64" ]; then
        _require_tools mdel
        local arm_uefi_image="$iso_root/limine-uefi-aarch64.bin"
        _print "Creating AArch64 UEFI ISO${test_mode:+ (test=$test_mode)}"
        cp "$build_dir/virt.dtb" "$iso_root/virt.dtb"
        cp "$SCRIPT_DIR/deps/limine/limine-uefi-cd.bin" "$arm_uefi_image"
        mcopy -o -i "$arm_uefi_image" "$SCRIPT_DIR/deps/limine/BOOTAA64.EFI" \
            ::/EFI/BOOT/BOOTAA64.EFI
        mdel -i "$arm_uefi_image" \
            ::/EFI/BOOT/BOOTIA32.EFI \
            ::/EFI/BOOT/BOOTX64.EFI \
            ::/EFI/BOOT/BOOTRISCV64.EFI \
            ::/EFI/BOOT/BOOTLOONGARCH64.EFI
        xorriso -as mkisofs -R -r -J --efi-boot limine-uefi-aarch64.bin \
            -efi-boot-part --efi-boot-image --protective-msdos-label \
            "$iso_root" -o "$iso_path"
    elif [ "$ARCH" = "x86_64" ]; then
        _print "Creating ISO${test_mode:+ (test=$test_mode)}"
        cp "$SCRIPT_DIR/deps/limine/limine-bios.sys" "$SCRIPT_DIR/deps/limine/limine-bios-cd.bin" \
            "$iso_root/"
        cp "$SCRIPT_DIR/deps/limine/BOOTX64.EFI" "$SCRIPT_DIR/deps/limine/BOOTIA32.EFI" \
            "$iso_root/EFI/BOOT/"
        xorriso -as mkisofs -R -r -J -b limine-bios-cd.bin \
            -no-emul-boot -boot-load-size 4 -boot-info-table -hfsplus \
            -apm-block-size 2048 --efi-boot limine-uefi-cd.bin \
            -efi-boot-part --efi-boot-image --protective-msdos-label \
            "$iso_root" -o "$iso_path"
        "$SCRIPT_DIR/deps/limine/limine" bios-install "$iso_path"
    else
        _err "ISO creation is not supported for ARCH='$ARCH'."
        exit 1
    fi
    rm -rf "$iso_root"
}

run() {
    _require_arch
    local iso_path
    iso_path=$(_kernel_iso)

    if [ ! -f "$iso_path" ]; then
        _err "$(basename "$iso_path") not found, run './build.sh iso' first."
        exit 1
    fi

    if [ "$ARCH" = "aarch64" ]; then
        _require_tools qemu-system-aarch64
        local firmware
        firmware=$(_aarch64_firmware) || {
            _err "Set QEMU_EFI to an AArch64 UEFI firmware image."
            exit 1
        }
        _require_tools python3
        local out_dir
        out_dir=$(_out_dir)
        _print "Run AArch64 in QEMU (serial log: $out_dir/serial.log)"
        local run_args=()
        if [[ "${QEMU_NO_REBOOT:-OFF}" == ON || "${QEMU_NO_REBOOT:-OFF}" == 1 ]]; then
            run_args+=(--no-reboot)
        fi
        if [[ "${QEMU_ZOOM:-ON}" != OFF && "${QEMU_ZOOM:-ON}" != 0 ]]; then
            run_args+=(--zoom)
        fi
        if _session_wanted; then
            run_args+=(--usb-input)
        fi
        if [[ "${DISPLAY_DEVICE:-default}" == virtio-gpu ]]; then
            run_args+=(--display-device virtio-gpu)
        fi
        python3 "$SCRIPT_DIR/tools/qemu_run.py" \
            --arch aarch64 \
            --firmware "$firmware" \
            --disk "$(_disk_image)" \
            --log-file "$out_dir/serial.log" \
            "${run_args[@]}" "$iso_path"
    elif [ "$ARCH" = "x86_64" ]; then
        _require_tools qemu-system-x86_64 python3
        local out_dir
        out_dir=$(_out_dir)
        _print "Run x86_64 in QEMU (serial log: $out_dir/serial.log)"
        local run_args=()
        if [[ "${QEMU_NO_REBOOT:-OFF}" == ON || "${QEMU_NO_REBOOT:-OFF}" == 1 ]]; then
            run_args+=(--no-reboot)
        fi
        if [[ "${QEMU_ZOOM:-ON}" != OFF && "${QEMU_ZOOM:-ON}" != 0 ]]; then
            run_args+=(--zoom)
        fi
        if _session_wanted; then
            run_args+=(--usb-input)
        fi
        if [[ "${DISPLAY_DEVICE:-default}" == virtio-gpu ]]; then
            run_args+=(--display-device virtio-gpu)
        fi
        python3 "$SCRIPT_DIR/tools/qemu_run.py" \
            --arch x86_64 \
            --disk "$(_disk_image)" \
            --log-file "$out_dir/serial.log" \
            "${run_args[@]}" "$iso_path"
    else
        _err "QEMU launch is not supported for ARCH='$ARCH'."
        exit 1
    fi
}

smoke_test() {
    _require_arch
    _require_tools python3

    local iso_path build_dir out_dir
    build_dir=$(_build_dir)
    out_dir=$(_out_dir)
    local -a smoke_args=(--arch "$ARCH" --build-dir "$build_dir" --disk "$(_disk_image)"
    --session-output "$out_dir/smoke-output.txt")
    if [[ "${PANIC_TEST:-OFF}" == ON || "${PANIC_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-panic)
    fi
    if [[ "${EXCEPTION_TEST:-OFF}" == ON || "${EXCEPTION_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-exception)
    fi
    if [[ "${INTERRUPT_TEST:-OFF}" == ON || "${INTERRUPT_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-interrupt)
    fi
    if [[ "${MEMORY_TEST:-OFF}" == ON || "${MEMORY_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-memory)
    fi
    if _is_on "${IPC_TEST:-OFF}"; then
        smoke_args+=(--expect-ipc)
    fi
    if [[ "${TIMER_TEST:-OFF}" == ON || "${TIMER_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-timer)
    fi
    if [[ "${SCHEDULER_TEST:-OFF}" == ON || "${SCHEDULER_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-scheduler)
    fi
    if [[ "${SMP_TEST:-OFF}" == ON || "${SMP_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-smp)
    fi
    if [[ "${NETWORK_TEST:-OFF}" == ON || "${NETWORK_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-network)
    fi
    if [[ "${USER_PREEMPTION_TEST:-OFF}" == ON || "${USER_PREEMPTION_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-user-preemption)
    fi
    if [[ "${CALC_TEST:-OFF}" == ON || "${CALC_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-calc)
    fi
    if [[ "${SOUND_TEST:-OFF}" == ON || "${SOUND_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-sound)
    fi
    if [[ "${SHELL_TEST:-OFF}" == ON || "${SHELL_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-shell)
    fi
    if _is_on "${TIMEZONE_TEST:-OFF}"; then
        smoke_args+=(--expect-timezone)
    fi
    if [[ "${INPUT_TEST:-OFF}" == ON || "${INPUT_TEST:-OFF}" == 1 ]]; then
        smoke_args+=(--expect-input)
    fi
    if _is_on "${KEYMAP_TEST:-OFF}"; then
        smoke_args+=(--expect-keymap --keymap "${KERNEL_KEYMAP:-gb}")
    fi
    # GAMES_DESKTOP=ON plays the same games in a window under desktop: the apps case, part games.
    if _is_on "${GAMES_DESKTOP:-OFF}" && { _is_on "${GRAPHICS_TEST:-OFF}" || _is_on "${DUNGEON_TEST:-OFF}"; }; then
        smoke_args+=(--expect-apps)
    else
        if _is_on "${GRAPHICS_TEST:-OFF}"; then
            smoke_args+=(--expect-graphics)
        fi
        if _is_on "${DUNGEON_TEST:-OFF}"; then
            smoke_args+=(--expect-dungeon)
        fi
    fi
    if _is_on "${SCREEN_SIZE_TEST:-OFF}"; then
        smoke_args+=(--expect-screen-size)
    fi
    if _is_on "${SCREEN_RESIZE_TEST:-OFF}"; then
        smoke_args+=(--expect-screen-resize)
    fi
    if _is_on "${FONTS_TEST:-OFF}"; then
        smoke_args+=(--expect-fonts)
    fi
    if _is_on "${PIXELS_TEST:-OFF}"; then
        smoke_args+=(--expect-pixels)
    fi
    if _is_on "${SPLASH_TEST:-OFF}"; then
        smoke_args+=(--expect-splash "${SPLASH_PART:-frames}")
    fi
    if _is_on "${COMPOSITOR_TEST:-OFF}"; then
        smoke_args+=(--expect-compositor)
    fi
    if _is_on "${COMPOSITOR_STATS_TEST:-OFF}"; then
        smoke_args+=(--expect-compositor-stats)
    fi
    if _is_on "${COMPOSITOR_HOSTILE_TEST:-OFF}"; then
        smoke_args+=(--expect-compositor-hostile)
    fi
    if _is_on "${WM_TEST:-OFF}"; then
        smoke_args+=(--expect-wm)
    fi
    if _is_on "${ELEMENTS_TEST:-OFF}"; then
        smoke_args+=(--expect-elements)
    fi
    if _is_on "${ACCESS_TEST:-OFF}"; then
        smoke_args+=(--expect-access)
    fi
    if _is_on "${TRACE_TEST:-OFF}"; then
        smoke_args+=(--expect-trace)
    fi
    if _is_on "${FDB_TEST:-OFF}"; then
        smoke_args+=(--expect-fdb)
    fi
    if _is_on "${FDB_ATTACH_TEST:-OFF}"; then
        smoke_args+=(--expect-fdbattach)
    fi
    if _is_on "${FDB_SOURCE_TEST:-OFF}"; then
        smoke_args+=(--expect-fdbsource)
    fi
    if _is_on "${MIGRATION_TEST:-OFF}"; then
        smoke_args+=(--expect-migration)
    fi
    if _is_on "${SECURITY_TEST:-OFF}"; then
        smoke_args+=(--expect-security)
    fi
    if _is_on "${MEMFILL_TEST:-OFF}"; then
        smoke_args+=(--expect-memfill)
    fi
    if _is_on "${HEADROOM_TEST:-OFF}"; then
        smoke_args+=(--expect-headroom)
    fi
    if _is_on "${TOOLCHAIN_TEST:-OFF}"; then
        smoke_args+=(--expect-toolchain)
    fi
    if _is_on "${SDK_TEST:-OFF}"; then
        smoke_args+=(--expect-sdk)
    fi
    if _is_on "${SDK_GUI_TEST:-OFF}"; then
        smoke_args+=(--expect-sdk-gui)
    fi
    if _is_on "${CXX_EH_TEST:-OFF}"; then
        smoke_args+=(--expect-sdk-eh)
    fi
    if _is_on "${APP_TEST:-OFF}"; then
        smoke_args+=(--expect-app)
    fi
    if _is_on "${LLVM_LIBCXX_TEST:-OFF}"; then
        smoke_args+=(--expect-llvm-libcxx)
    fi
    if _is_on "${LLD_TEST:-OFF}"; then
        smoke_args+=(--expect-lld)
    fi
    if _is_on "${LLVM_AR_MC_TEST:-OFF}"; then
        smoke_args+=(--expect-llvm-ar-mc)
    fi
    if _is_on "${CLANG_TEST:-OFF}"; then
        smoke_args+=(--expect-clang)
    fi
    if _is_on "${CLANGD_TEST:-OFF}"; then
        smoke_args+=(--expect-clangd)
    fi
    if _is_on "${CLANG_LINK_TEST:-OFF}"; then
        smoke_args+=(--expect-clang-link)
    fi
    if _is_on "${CLANG_BIG_TEST:-OFF}"; then
        smoke_args+=(--expect-clang-big)
    fi
    if _is_on "${CLANGXX_TEST:-OFF}"; then
        smoke_args+=(--expect-clangxx)
    fi
    if _is_on "${CXX_EH_DEVICE_TEST:-OFF}"; then
        smoke_args+=(--expect-clangxx-eh)
    fi
    if _is_on "${CXX_CORPUS_TEST:-OFF}"; then
        smoke_args+=(--expect-cxx-corpus)
    fi
    if _is_on "${CLANGXX_OPT_TEST:-OFF}"; then
        smoke_args+=(--expect-clangxx-opt)
    fi
    if _is_on "${CLANGXX_REAL_TEST:-OFF}"; then
        smoke_args+=(--expect-clangxx-real)
    fi
    if _is_on "${PERF_TEST:-OFF}"; then
        smoke_args+=(--expect-perf)
    fi
    if _is_on "${LAZY_ELF_TEST:-OFF}"; then
        smoke_args+=(--expect-lazy-elf)
    fi
    if _is_on "${LLVMTOOLS_TEST:-OFF}"; then
        smoke_args+=(--expect-llvmtools)
    fi
    if _is_on "${SWIFT_PLUGIN_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftplugin)
    fi
    if _is_on "${SWIFT_FRONTEND_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftfrontend)
    fi
    if _is_on "${SWIFT_EMBEDDED_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftemb)
    fi
    if _is_on "${SWIFT_EMBEDDED_BIG_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftembbig)
    fi
    if _is_on "${SWIFT_FULL_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftfull)
    fi
    if _is_on "${SWIFT_FULL_BIG_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftfullbig)
    fi
    if _is_on "${SWIFT_FULL_PROBE_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftfullprobe)
    fi
    if _is_on "${SWIFT_MACRO_DEVICE_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftmacro)
    fi
    if _is_on "${SWIFT_INTEROP_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftinterop)
    fi
    if _is_on "${SWIFT_GUI_DEVICE_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftguidevice)
    fi
    if _is_on "${CODE_SWIFT_UI_TEST:-OFF}"; then
        smoke_args+=(--expect-code-swift-ui)
    fi
    if _is_on "${SWIFT_PROFILE_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftprofile)
    fi
    if _is_on "${SWIFT_GAPS_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftgaps)
    fi
    if _is_on "${SWIFT_TOOLKIT_DIRECT_TEST:-OFF}"; then
        smoke_args+=(--expect-swifttoolkitdirect)
    fi
    if _is_on "${SWIFT_PACKAGE_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftpackage)
    fi
    if _is_on "${SWIFT_LIMITS_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftlimits)
    fi
    if _is_on "${SWIFTDIAG_TEST:-OFF}"; then
        smoke_args+=(--expect-swiftdiag)
    fi
    if _is_on "${NINJA_TEST:-OFF}"; then
        smoke_args+=(--expect-ninja)
    fi
    if _is_on "${ZLIB_TEST:-OFF}"; then
        smoke_args+=(--expect-zlib)
    fi
    if _is_on "${GIT_TEST:-OFF}"; then
        smoke_args+=(--expect-git)
    fi
    if _is_on "${SSH_TEST:-OFF}"; then
        smoke_args+=(--expect-ssh)
    fi
    if _is_on "${MAKE_TEST:-OFF}"; then
        smoke_args+=(--expect-make)
    fi
    if _is_on "${CMAKE_TEST:-OFF}"; then
        smoke_args+=(--expect-cmake)
    fi
    if _is_on "${CMAKE_C_TEST:-OFF}"; then
        smoke_args+=(--expect-cmakec)
    fi
    if _is_on "${PARALLEL_BUILD_TEST:-OFF}"; then
        smoke_args+=(--expect-parallel-build)
    fi
    if _is_on "${USERLAND_TEST:-OFF}"; then
        smoke_args+=(--expect-userland)
    fi
    if _is_on "${SH_TEST:-OFF}"; then
        smoke_args+=(--expect-sh)
    fi
    if _is_on "${ONDEVICE_BUILD_TEST:-OFF}"; then
        smoke_args+=(--expect-ondevice-build)
    fi
    if _is_on "${ONDEVICE_REAL_TEST:-OFF}"; then
        smoke_args+=(--expect-ondevice-real)
    fi
    if _is_on "${ONDEVICE_TOOLKIT_TEST:-OFF}"; then
        smoke_args+=(--expect-ondevice-toolkit)
    fi
    if _is_on "${CODE_EDITOR_TEST:-OFF}"; then
        smoke_args+=(--expect-code-editor)
    fi
    if _is_on "${CODE_TERMINAL_TEST:-OFF}"; then
        smoke_args+=(--expect-code-terminal)
    fi
    if _is_on "${DOCS_TEST:-OFF}"; then
        smoke_args+=(--expect-docs-viewer)
    fi
    if _is_on "${CODE_BUILD_TEST:-OFF}"; then
        smoke_args+=(--expect-code-build)
    fi
    if _is_on "${CODE_WORKSPACE_TEST:-OFF}"; then
        smoke_args+=(--expect-code-workspace)
    fi
    if _is_on "${CODE_WINDOWS_TEST:-OFF}"; then
        smoke_args+=(--expect-code-windows)
    fi
    if _is_on "${CODE_WINDOWS_RESTART_TEST:-OFF}"; then
        smoke_args+=(--expect-code-windows-restart)
    fi
    if _is_on "${CODE_CMAKE_TEST:-OFF}"; then
        smoke_args+=(--expect-code-cmake)
    fi
    if _is_on "${CODE_DEBUG_TEST:-OFF}"; then
        smoke_args+=(--expect-code-debug)
    fi
    if _is_on "${CODE_DEBUG_CPP_TEST:-OFF}"; then
        smoke_args+=(--expect-code-debug-cpp)
    fi
    if _is_on "${CODE_DEBUG_CLICK_TEST:-OFF}"; then
        smoke_args+=(--expect-code-debug-click)
    fi
    if _is_on "${CODE_DEBUG_RELEASE_TEST:-OFF}"; then
        smoke_args+=(--expect-code-debug-release)
    fi
    if _is_on "${CODE_DEBUG_STEP_TEST:-OFF}"; then
        smoke_args+=(--expect-code-debug-step)
    fi
    if _is_on "${CODE_DEBUG_WATCH_TEST:-OFF}"; then
        smoke_args+=(--expect-code-debug-watch)
    fi
    if _is_on "${CODE_CHECK_TEST:-OFF}"; then
        smoke_args+=(--expect-code-check)
    fi
    if _is_on "${CODE_LSP_TEST:-OFF}"; then
        smoke_args+=(--expect-code-lsp)
    fi
    if _is_on "${LSP_PROBE_TEST:-OFF}"; then
        smoke_args+=(--expect-lsp-probe)
    fi
    if _is_on "${DEV_UX_TEST:-OFF}"; then
        smoke_args+=(--expect-devux)
    fi
    if _is_on "${BINTOOLS_TEST:-OFF}"; then
        smoke_args+=(--expect-bintools)
    fi
    if _is_on "${SHELL_UI_TEST:-OFF}"; then
        smoke_args+=(--expect-shell-ui)
    fi
    if _is_on "${POLISH_TEST:-OFF}"; then
        smoke_args+=(--expect-polish)
    fi
    if _is_on "${SESSION_TEST:-OFF}"; then
        smoke_args+=(--expect-session)
    fi
    if _is_on "${APPS_TEST:-OFF}"; then
        smoke_args+=(--expect-apps)
    fi
    if _is_on "${SCREENSHOT_TEST:-OFF}"; then
        smoke_args+=(--expect-screenshot)
    fi
    if _is_on "${PCI_TEST:-OFF}"; then
        smoke_args+=(--expect-pci)
    fi
    if _is_on "${USB_TEST:-OFF}"; then
        smoke_args+=(--expect-usb)
    fi
    if _is_on "${USB_KEYS_TEST:-OFF}"; then
        smoke_args+=(--expect-usb-keys)
    fi
    if _is_on "${USB_FALLBACK_TEST:-OFF}"; then
        smoke_args+=(--expect-usb-fallback)
    fi
    if _is_on "${USB_HUB_TEST:-OFF}"; then
        smoke_args+=(--expect-usb-hub)
    fi
    if _is_on "${USB_TABLET_TEST:-OFF}"; then
        smoke_args+=(--expect-usb-tablet)
    fi
    if _is_on "${USB_STORAGE_TEST:-OFF}"; then
        smoke_args+=(--expect-usb-storage)
    fi
    if _is_on "${USB_STORAGE_HOTPLUG_TEST:-OFF}"; then
        smoke_args+=(--expect-usb-storage-hotplug)
    fi
    if _is_on "${USB_STORAGE_LARGE_TEST:-OFF}"; then
        smoke_args+=(--expect-usb-storage-large)
    fi
    if _is_on "${FAT32_TEST:-OFF}"; then
        smoke_args+=(--expect-fat32)
    fi
    if _is_on "${EXFAT_TEST:-OFF}"; then
        smoke_args+=(--expect-exfat)
    fi
    if _is_on "${NVME_TEST:-OFF}"; then
        smoke_args+=(--expect-nvme)
    fi
    if _is_on "${AHCI_TEST:-OFF}"; then
        smoke_args+=(--expect-ahci)
    fi
    if _is_on "${NVME_NAMESPACES_TEST:-OFF}"; then
        smoke_args+=(--expect-nvme-namespaces)
    fi
    if _is_on "${STORAGE_POLICY_TEST:-OFF}"; then
        smoke_args+=(--expect-storage-policy)
    fi
    if _is_on "${USB_STICK_TEST:-OFF}"; then
        smoke_args+=(--expect-usb-stick)
    fi
    if _is_on "${NODISK_TEST:-OFF}"; then
        smoke_args+=(--expect-nodisk)
    fi
    if _is_on "${RECOVERY_TEST:-OFF}"; then
        smoke_args+=(--expect-recovery)
    fi
    if _is_on "${LOGIN_TEST:-OFF}"; then
        smoke_args+=(--expect-login)
    fi
    if _is_on "${LOGIN_FALLBACK_TEST:-OFF}"; then
        smoke_args+=(--expect-login-fallback)
    fi
    if [[ -n "${SCREEN_GRANTED:-}" ]]; then
        smoke_args+=(--screen "$SCREEN_GRANTED" --screen-requested "$(_screen_size)")
    else
        smoke_args+=(--screen "$(_screen_size)")
    fi
    if [[ -n "${QEMU_CPU:-}" ]]; then
        smoke_args+=(--cpu "$QEMU_CPU")
    fi
    if [[ -n "${EXPECT_APIC:-}" ]]; then
        smoke_args+=(--expect-apic "$EXPECT_APIC")
    fi
    if [[ -n "${EXPECT_CALIBRATE:-}" ]]; then
        smoke_args+=(--expect-calibrate "$EXPECT_CALIBRATE")
    fi
    if [[ -n "${POWER_TEST:-}" ]]; then
        smoke_args+=(--expect-power "$POWER_TEST")
    fi
    if _is_on "${ROOT_TEST:-OFF}"; then
        smoke_args+=(--expect-root "${KERNEL_ROOT:-vda3}")
    fi
    if _is_on "${ROOT_DISK_TEST:-OFF}"; then
        smoke_args+=(--expect-root-disk)
        if [ -n "${KERNEL_ROOT:-}" ]; then
            smoke_args+=(--kernel-root "$KERNEL_ROOT")
        fi
        if [ -n "${KERNEL_STORAGE:-}" ]; then
            smoke_args+=(--kernel-storage "$KERNEL_STORAGE")
        fi
    fi
    case "${NIC:-virtio}" in
        virtio | e1000e)
            smoke_args+=(--nic "${NIC:-virtio}")
            ;;
        *)
            _err "NIC must be virtio or e1000e, not '$NIC'."
            exit 1
            ;;
    esac
    case "${DISPLAY_DEVICE:-default}" in
        default | virtio-gpu)
            smoke_args+=(--display-device "${DISPLAY_DEVICE:-default}")
            ;;
        *)
            _err "DISPLAY_DEVICE must be default or virtio-gpu, not '$DISPLAY_DEVICE'."
            exit 1
            ;;
    esac
    case "${DISK_BUS:-virtio}" in
        virtio | nvme | nvme4k | ahci)
            smoke_args+=(--disk-bus "${DISK_BUS:-virtio}")
            ;;
        *)
            _err "DISK_BUS must be virtio, nvme, nvme4k or ahci, not '$DISK_BUS'."
            exit 1
            ;;
    esac

    iso_path=$(_kernel_iso)
    if [ ! -f "$iso_path" ]; then
        _err "$(basename "$iso_path") not found, run './build.sh test' to build and test."
        exit 1
    fi

    if [ "$ARCH" = "aarch64" ]; then
        _require_tools qemu-system-aarch64
        local firmware
        firmware=$(_aarch64_firmware) || {
            _err "Set QEMU_EFI to an AArch64 UEFI firmware image."
            exit 1
        }
        smoke_args+=(--firmware "$firmware")
    elif [ "$ARCH" = "x86_64" ]; then
        _require_tools qemu-system-x86_64
        if _is_on "${X86_UEFI:-OFF}"; then
            local firmware
            firmware=$(_x86_64_firmware) || {
                _print "SKIP: no x86-64 UEFI firmware (edk2/OVMF); set QEMU_OVMF to an OVMF_CODE image"
                exit 0
            }
            smoke_args+=(--firmware "$firmware")
        fi
    else
        _err "Smoke test is not supported for ARCH='$ARCH'."
        exit 1
    fi

    if [[ "${STORAGE_TEST:-OFF}" == ON || "${STORAGE_TEST:-OFF}" == 1 ]]; then
        # Booting the same disk image twice shows that writes persist across a restart.
        local boot
        for boot in 1 2; do
            python3 "$SCRIPT_DIR/tools/smoke_test.py" "${smoke_args[@]}" \
                --expect-storage-boot "$boot" "$iso_path" || exit 1
        done
    else
        python3 "$SCRIPT_DIR/tools/smoke_test.py" "${smoke_args[@]}" "$iso_path"
    fi
}

benchmark() {
    _require_arch
    _require_tools python3 "qemu-system-$ARCH"

    local iso_path
    iso_path=$(_kernel_iso)
    local -a benchmark_args=(--arch "$ARCH" --disk "$(_out_dir)/virtio-disk.img"
    --programs "$(_build_dir)/programs" --seconds "${BENCHMARK_SECONDS:-1}" --rounds "${BENCHMARK_ROUNDS:-2}")
    if [ "$ARCH" = "aarch64" ]; then
        local firmware
        firmware=$(_aarch64_firmware) || {
            _err "Set QEMU_EFI to an AArch64 UEFI firmware image."
            exit 1
        }
        benchmark_args+=(--firmware "$firmware")
    fi
    python3 "$SCRIPT_DIR/tools/benchmark.py" "${benchmark_args[@]}" "$iso_path"
}

unit_test() {
    _require_tools cmake git ninja

    local sanitize="${SANITIZE:-OFF}"
    local unit_build_dir="$SCRIPT_DIR/build/unit-tests-ninja"
    [ "$sanitize" = ON ] && unit_build_dir="$SCRIPT_DIR/build/unit-tests-asan"
    local cmake_args=(-DFEATHEROS_SANITIZERS="$sanitize")
    # Apple clang 17's AddressSanitizer runtime deadlocks before main on macOS 26, and its <atomic>
    # redefines macros the libcxx tests also define, so macOS builds use Homebrew LLVM, which
    # quality.sh already needs for clang-tidy.
    if [ "$(uname -s)" = Darwin ]; then
        local llvm_bin
        llvm_bin="$(brew --prefix llvm 2>/dev/null)/bin"
        if [ ! -x "$llvm_bin/clang++" ]; then
            _err "The unit tests need Homebrew LLVM (brew install llvm)."
            exit 1
        fi
        cmake_args+=(-DCMAKE_C_COMPILER="$llvm_bin/clang" -DCMAKE_CXX_COMPILER="$llvm_bin/clang++")
    fi
    local swiftc
    if swiftc=$(_swift_compiler); then
        cmake_args+=(-DFEATHEROS_SWIFTC="$swiftc")
        _fetch_swift_runtime_sources
    else
        _print "No Swift toolchain (swiftly or SWIFTC), so the Swift tests are skipped"
    fi
    cmake --fresh -S "$SCRIPT_DIR/tests/unit" -B "$unit_build_dir" -G Ninja "${cmake_args[@]}"
    cmake --build "$unit_build_dir" --parallel
    # The ext suites rerun over the page cache double the run; only FULL_UNIT_TESTS=1 includes them.
    local ctest_filter=()
    if [ "${FULL_UNIT_TESTS:-0}" != 1 ]; then
        ctest_filter=(--exclude-regex '^fs\.core\.page-cache')
        _print "Skipping the fs.core.page-cache suites (FULL_UNIT_TESTS=1 runs them)"
    fi
    ctest --test-dir "$unit_build_dir" --output-on-failure "${ctest_filter[@]}" \
        --parallel "${CTEST_PARALLEL_LEVEL:-$(getconf _NPROCESSORS_ONLN)}"
}

unit_test_tsan() {
    _require_tools cmake git ninja

    local unit_build_dir="$SCRIPT_DIR/build/unit-tsan"
    local cmake_args=(-DFEATHEROS_SANITIZERS=OFF -DFEATHEROS_THREAD_SANITIZER=ON)
    if [ "$(uname -s)" = Darwin ]; then
        local llvm_bin
        llvm_bin="$(brew --prefix llvm 2>/dev/null)/bin"
        if [ ! -x "$llvm_bin/clang++" ]; then
            _err "The ThreadSanitizer tests need Homebrew LLVM (brew install llvm)."
            exit 1
        fi
        cmake_args+=(-DCMAKE_C_COMPILER="$llvm_bin/clang" -DCMAKE_CXX_COMPILER="$llvm_bin/clang++")
    fi
    cmake --fresh -S "$SCRIPT_DIR/tests/unit" -B "$unit_build_dir" -G Ninja "${cmake_args[@]}"
    cmake --build "$unit_build_dir" --parallel --target featheros_unit_tests featherdisk_core_tests
    TSAN_OPTIONS="halt_on_error=1" "$unit_build_dir/featheros_unit_tests" "[concurrency]"
    TSAN_OPTIONS="halt_on_error=1" "$unit_build_dir/fs_core/featherdisk_core_tests" "[concurrency]"
}

__exit() {
    cd "$SCRIPT_DIR" || return
}

trap __exit EXIT

declare -a ACTIONS=()
while (($# > 0)); do
    case "$1" in
        --arch | -a)
            if (($# < 2)); then
                _err "Missing value for $1."
                _usage >&2
                exit 1
            fi
            ARCH="$2"
            shift 2
            ;;
        --arch=*)
            ARCH="${1#*=}"
            shift
            ;;
        --help | -h)
            _usage
            exit 0
            ;;
        *)
            ACTIONS+=("$1")
            shift
            ;;
    esac
done

if ((${#ACTIONS[@]} == 0)); then
    _err "An action and architecture must be specified."
    _usage >&2
    exit 1
fi

_screen_size >/dev/null || exit 1
_splash_wanted || true
_session_wanted || true

for action in "${ACTIONS[@]}"; do
    case "$action" in
        clean)
            clean
            ;;
        fullclean)
            clean
            clean_deps
            ;;
        build)
            build
            ;;
        swift-compiler-fetch)
            _fetch_swift_compiler_sources
            ;;
        llvm-runtime)
            llvm_runtime
            ;;
        sdk)
            sdk
            ;;
        lld)
            lld
            ;;
        llvm-tools)
            llvm_tools
            ;;
        swift-in-swift)
            swift_in_swift
            ;;
        swift-frontend)
            swift_frontend
            ;;
        swift-syntax)
            swift_syntax
            ;;
        ninja)
            ninja_port
            ;;
        zlib)
            zlib_port
            ;;
        git)
            git_port
            ;;
        make)
            make_port
            ;;
        cmake)
            cmake_port
            ;;
        dropbear)
            dropbear_port
            ;;
        clangd)
            clangd
            ;;
        clang)
            clang
            ;;
        iso)
            iso
            ;;
        run)
            run
            ;;
        test)
            KERNEL_TESTS=ON
            build
            if _is_on "${SDK_TEST:-OFF}" || _is_on "${SDK_GUI_TEST:-OFF}" \
                || _is_on "${SWIFT_INTEROP_TEST:-OFF}" \
                || _is_on "${SWIFT_PROFILE_TEST:-OFF}" \
                || _is_on "${SWIFT_GUI_DEVICE_TEST:-OFF}" \
                || _is_on "${CODE_SWIFT_UI_TEST:-OFF}" \
                || _is_on "${SWIFT_TOOLKIT_DIRECT_TEST:-OFF}" \
                || _is_on "${CXX_EH_TEST:-OFF}"; then
                sdk
            fi
            if _is_on "${ZLIB_TEST:-OFF}"; then
                zlib_port
            fi
            if _is_on "${GIT_TEST:-OFF}" || _is_on "${CODE_CHECK_TEST:-OFF}"; then
                git_port
            fi
            if _is_on "${SSH_TEST:-OFF}" || [ "${GIT_PART:-}" = ssh ]; then
                dropbear_port
            fi
            if _is_on "${MAKE_TEST:-OFF}" || _is_on "${USERLAND_TEST:-OFF}" \
                || _is_on "${PARALLEL_BUILD_TEST:-OFF}"; then
                make_port
            fi
            if _is_on "${CMAKE_TEST:-OFF}" || _is_on "${CMAKE_C_TEST:-OFF}" \
                || _is_on "${CODE_CMAKE_TEST:-OFF}" || _is_on "${CODE_DEBUG_TEST:-OFF}" || _is_on "${CODE_DEBUG_CPP_TEST:-OFF}" || _is_on "${CODE_DEBUG_CLICK_TEST:-OFF}" || _is_on "${CODE_DEBUG_RELEASE_TEST:-OFF}" || _is_on "${CODE_DEBUG_STEP_TEST:-OFF}" || _is_on "${CODE_DEBUG_WATCH_TEST:-OFF}"; then
                cmake_port
            fi
            if _is_on "${LLD_TEST:-OFF}" || _is_on "${SWIFT_EMBEDDED_TEST:-OFF}" \
                || _is_on "${SWIFT_EMBEDDED_BIG_TEST:-OFF}" \
                || _is_on "${SWIFT_FULL_TEST:-OFF}" \
                || _is_on "${SWIFT_FULL_BIG_TEST:-OFF}" \
                || _is_on "${SWIFT_FULL_PROBE_TEST:-OFF}" \
                || _is_on "${SWIFT_MACRO_DEVICE_TEST:-OFF}" \
                || _is_on "${SWIFT_INTEROP_TEST:-OFF}" \
                || _is_on "${SWIFT_PROFILE_TEST:-OFF}" \
                || _is_on "${SWIFT_GUI_DEVICE_TEST:-OFF}" \
                || _is_on "${CODE_SWIFT_UI_TEST:-OFF}" \
                || _is_on "${SWIFT_GAPS_TEST:-OFF}" \
                || _is_on "${SWIFT_TOOLKIT_DIRECT_TEST:-OFF}" \
                || _is_on "${SWIFT_PACKAGE_TEST:-OFF}" \
                || _is_on "${SWIFT_LIMITS_TEST:-OFF}" \
                || _is_on "${SWIFTDIAG_TEST:-OFF}"; then
                lld
            fi
            if _is_on "${SWIFT_PLUGIN_TEST:-OFF}" || _is_on "${SWIFT_MACRO_DEVICE_TEST:-OFF}"; then
                swift_syntax
            fi
            if _is_on "${SWIFT_FRONTEND_TEST:-OFF}" || _is_on "${SWIFT_EMBEDDED_TEST:-OFF}" \
                || _is_on "${SWIFT_EMBEDDED_BIG_TEST:-OFF}" \
                || _is_on "${SWIFT_FULL_TEST:-OFF}" \
                || _is_on "${SWIFT_FULL_BIG_TEST:-OFF}" \
                || _is_on "${SWIFT_FULL_PROBE_TEST:-OFF}" \
                || _is_on "${SWIFT_MACRO_DEVICE_TEST:-OFF}" \
                || _is_on "${SWIFT_INTEROP_TEST:-OFF}" \
                || _is_on "${SWIFT_PROFILE_TEST:-OFF}" \
                || _is_on "${SWIFT_GUI_DEVICE_TEST:-OFF}" \
                || _is_on "${CODE_SWIFT_UI_TEST:-OFF}" \
                || _is_on "${SWIFT_GAPS_TEST:-OFF}" \
                || _is_on "${SWIFT_TOOLKIT_DIRECT_TEST:-OFF}" \
                || _is_on "${SWIFT_PACKAGE_TEST:-OFF}" \
                || _is_on "${SWIFT_LIMITS_TEST:-OFF}" \
                || _is_on "${SWIFTDIAG_TEST:-OFF}"; then
                clang
                swift_frontend
            fi
            if _is_on "${LLVM_AR_MC_TEST:-OFF}"; then
                llvm_tools
            fi
            if _is_on "${CLANGD_TEST:-OFF}" || _is_on "${CODE_LSP_TEST:-OFF}" || _is_on "${LSP_PROBE_TEST:-OFF}"; then
                clangd
            fi
            if _is_on "${CLANG_TEST:-OFF}" || _is_on "${CLANG_LINK_TEST:-OFF}" \
                || _is_on "${CLANG_BIG_TEST:-OFF}" || _is_on "${CLANGXX_TEST:-OFF}" \
                || _is_on "${CLANGXX_OPT_TEST:-OFF}" || _is_on "${CLANGXX_REAL_TEST:-OFF}" \
                || _is_on "${CXX_EH_DEVICE_TEST:-OFF}" || _is_on "${CXX_CORPUS_TEST:-OFF}" \
                || _is_on "${ONDEVICE_BUILD_TEST:-OFF}" || _is_on "${ONDEVICE_REAL_TEST:-OFF}" \
                || _is_on "${ONDEVICE_TOOLKIT_TEST:-OFF}" || _is_on "${DEV_UX_TEST:-OFF}" \
                || _is_on "${CODE_BUILD_TEST:-OFF}" || _is_on "${CODE_WORKSPACE_TEST:-OFF}" || _is_on "${CODE_CHECK_TEST:-OFF}" || _is_on "${CODE_CMAKE_TEST:-OFF}" || _is_on "${CODE_DEBUG_TEST:-OFF}" || _is_on "${CODE_DEBUG_CPP_TEST:-OFF}" || _is_on "${CODE_DEBUG_CLICK_TEST:-OFF}" || _is_on "${CODE_DEBUG_RELEASE_TEST:-OFF}" || _is_on "${CODE_DEBUG_STEP_TEST:-OFF}" || _is_on "${CODE_DEBUG_WATCH_TEST:-OFF}" \
                || _is_on "${BINTOOLS_TEST:-OFF}" || _is_on "${PERF_TEST:-OFF}" \
                || _is_on "${LAZY_ELF_TEST:-OFF}" || _is_on "${PARALLEL_BUILD_TEST:-OFF}"; then
                clang
            fi
            if _is_on "${BINTOOLS_TEST:-OFF}"; then
                llvm_tools
            fi
            if _is_on "${ONDEVICE_BUILD_TEST:-OFF}" || _is_on "${ONDEVICE_REAL_TEST:-OFF}" || _is_on "${ONDEVICE_TOOLKIT_TEST:-OFF}" \
                || _is_on "${DEV_UX_TEST:-OFF}" || _is_on "${CODE_BUILD_TEST:-OFF}" || _is_on "${CODE_WORKSPACE_TEST:-OFF}" || _is_on "${CODE_SWIFT_UI_TEST:-OFF}" \
                || _is_on "${CODE_CHECK_TEST:-OFF}" || _is_on "${CODE_CMAKE_TEST:-OFF}" || _is_on "${CODE_DEBUG_TEST:-OFF}" || _is_on "${CODE_DEBUG_CPP_TEST:-OFF}" || _is_on "${CODE_DEBUG_CLICK_TEST:-OFF}" || _is_on "${CODE_DEBUG_RELEASE_TEST:-OFF}" || _is_on "${CODE_DEBUG_STEP_TEST:-OFF}" || _is_on "${CODE_DEBUG_WATCH_TEST:-OFF}" || _is_on "${PARALLEL_BUILD_TEST:-OFF}"; then
                llvm_tools
                ninja_port
            fi
            if _is_on "${CLANG_LINK_TEST:-OFF}" || _is_on "${CLANG_BIG_TEST:-OFF}" \
                || _is_on "${CLANGD_TEST:-OFF}" || _is_on "${CODE_LSP_TEST:-OFF}" || _is_on "${LSP_PROBE_TEST:-OFF}" \
                || _is_on "${CLANGXX_TEST:-OFF}" || _is_on "${CLANGXX_OPT_TEST:-OFF}" \
                || _is_on "${CLANGXX_REAL_TEST:-OFF}" || _is_on "${CXX_EH_DEVICE_TEST:-OFF}" \
                || _is_on "${CXX_CORPUS_TEST:-OFF}" || _is_on "${ONDEVICE_BUILD_TEST:-OFF}" \
                || _is_on "${ONDEVICE_REAL_TEST:-OFF}" || _is_on "${ONDEVICE_TOOLKIT_TEST:-OFF}" \
                || _is_on "${DEV_UX_TEST:-OFF}" || _is_on "${BINTOOLS_TEST:-OFF}" \
                || _is_on "${CODE_BUILD_TEST:-OFF}" || _is_on "${CODE_WORKSPACE_TEST:-OFF}" || _is_on "${CODE_CHECK_TEST:-OFF}" || _is_on "${CODE_CMAKE_TEST:-OFF}" || _is_on "${CODE_DEBUG_TEST:-OFF}" || _is_on "${CODE_DEBUG_CPP_TEST:-OFF}" || _is_on "${CODE_DEBUG_CLICK_TEST:-OFF}" || _is_on "${CODE_DEBUG_RELEASE_TEST:-OFF}" || _is_on "${CODE_DEBUG_STEP_TEST:-OFF}" || _is_on "${CODE_DEBUG_WATCH_TEST:-OFF}" || _is_on "${PERF_TEST:-OFF}" \
                || _is_on "${LAZY_ELF_TEST:-OFF}" || _is_on "${PARALLEL_BUILD_TEST:-OFF}"; then
                sdk
                lld
            fi
            iso
            smoke_test
            ;;
        smoke)
            iso
            smoke_test
            ;;
        command-line | command-line-smoke)
            command_line
            ;;
        test-all)
            _require_tools python3
            python3 "$SCRIPT_DIR/tools/matrix.py"
            ;;
        unit-test)
            unit_test
            ;;
        unit-test-tsan)
            unit_test_tsan
            ;;
        benchmark)
            BUILD_TYPE=Release
            build
            iso
            benchmark
            ;;
        debug)
            build
            iso
            run
            ;;
        all)
            clean
            build
            iso
            run
            ;;
        *)
            _err "Unknown action: $action"
            _usage >&2
            exit 1
            ;;
    esac
done
