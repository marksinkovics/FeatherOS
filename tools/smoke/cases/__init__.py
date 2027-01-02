import os

from smoke.cases.access import Access
from smoke.cases.ahci import Ahci
from smoke.cases.app import App, Sdk, SdkEh, SdkGui
from smoke.cases.apps import Apps
from smoke.cases.bintools import Bintools
from smoke.cases.calc import Calc
from smoke.cases.clang import Clang
from smoke.cases.clang_link import ClangBig, ClangLink
from smoke.cases.clangd import Clangd
from smoke.cases.clangxx import Clangxx
from smoke.cases.clangxx_eh import ClangxxEh
from smoke.cases.clangxx_opt import ClangxxOpt, ClangxxReal
from smoke.cases.cmake import Cmake, CmakeC
from smoke.cases.code_build import CodeBuild
from smoke.cases.code_check import CodeCheck
from smoke.cases.code_cmake import CodeCmake
from smoke.cases.code_debug import (
    CodeDebug,
    CodeDebugClick,
    CodeDebugCpp,
    CodeDebugRelease,
    CodeDebugStep,
    CodeDebugWatch,
)
from smoke.cases.code_editor import CodeEditor
from smoke.cases.code_lsp import CodeLsp
from smoke.cases.code_swift_ui import CodeSwiftUi
from smoke.cases.code_terminal import CodeTerminal
from smoke.cases.code_windows import CodeWindows
from smoke.cases.code_windows_restart import CodeWindowsRestart
from smoke.cases.code_workspace import CodeWorkspace
from smoke.cases.compositor import Compositor
from smoke.cases.compositor_hostile import CompositorHostile
from smoke.cases.compositor_stats import CompositorStats
from smoke.cases.cxx_corpus import CxxCorpus
from smoke.cases.devux import DevUx
from smoke.cases.docs_viewer import DocsViewer
from smoke.cases.dungeon import Dungeon
from smoke.cases.elements import Elements
from smoke.cases.entropy import Entropy
from smoke.cases.exception import CpuException
from smoke.cases.exfat import ExFat
from smoke.cases.fat32 import Fat32
from smoke.cases.fdb import Fdb
from smoke.cases.fdbattach import FdbAttach
from smoke.cases.fdbsource import FdbSource
from smoke.cases.fonts import Fonts
from smoke.cases.git import Git
from smoke.cases.git_https import GitHttps
from smoke.cases.git_ssh import GitSsh
from smoke.cases.graphics import Graphics
from smoke.cases.headroom import Headroom
from smoke.cases.interrupt import Interrupt
from smoke.cases.ipc import Ipc
from smoke.cases.keyboard import Keyboard
from smoke.cases.keymap import Keymap
from smoke.cases.lazy_elf import LazyElf
from smoke.cases.lld import Lld
from smoke.cases.llvm_ar_mc import LlvmArMc
from smoke.cases.llvm_libcxx import LlvmLibcxx
from smoke.cases.llvmtools import LlvmTools
from smoke.cases.login import Login, LoginFallback
from smoke.cases.lsp_probe import LspProbe
from smoke.cases.make import Make
from smoke.cases.memfill import Memfill
from smoke.cases.memory import Memory
from smoke.cases.migration import Migration
from smoke.cases.network import Network
from smoke.cases.ninja import Ninja
from smoke.cases.no_disk import NoDisk
from smoke.cases.normal_boot import NormalBoot
from smoke.cases.nvme import Nvme
from smoke.cases.nvme_namespaces import NvmeNamespaces
from smoke.cases.ondevice_build import OndeviceBuild
from smoke.cases.ondevice_real import OndeviceReal
from smoke.cases.ondevice_toolkit import OndeviceToolkit
from smoke.cases.panic import Panic
from smoke.cases.parallel_build import ParallelBuild
from smoke.cases.pci import Pci
from smoke.cases.perf import Perf
from smoke.cases.pixels import Pixels
from smoke.cases.polish import PolishCase
from smoke.cases.power import Power
from smoke.cases.probe import Probe
from smoke.cases.recovery import Recovery
from smoke.cases.root import RootOption
from smoke.cases.root_disk import RootDisk
from smoke.cases.scheduler import Scheduler
from smoke.cases.screen import DEFAULT_SCREEN, ScreenCase
from smoke.cases.screen_size import ScreenResizeCase, ScreenSize
from smoke.cases.screenshot import Screenshot
from smoke.cases.security import Security
from smoke.cases.session import SessionCase
from smoke.cases.sh import Sh
from smoke.cases.shell import Shell
from smoke.cases.shell_ui import ShellUi
from smoke.cases.smp import Smp
from smoke.cases.sound import Sound
from smoke.cases.speedtest import Speedtest
from smoke.cases.splash import PARTS as SPLASH_PARTS
from smoke.cases.splash import CaseFor as SplashCase
from smoke.cases.ssh import Ssh
from smoke.cases.storage import Storage
from smoke.cases.storage_policy import StoragePolicy
from smoke.cases.swiftdiag import SwiftDiag
from smoke.cases.swiftemb import (
    SwiftEmbedded,
    SwiftEmbeddedBig,
    SwiftFull,
    SwiftFullBig,
    SwiftFullProbe,
    SwiftMacroDevice,
)
from smoke.cases.swiftfrontend import SwiftFrontend
from smoke.cases.swiftgaps import SwiftGaps, SwiftPackage, SwiftToolkitDirect
from smoke.cases.swiftinterop import SwiftGuiDevice, SwiftInteropRun
from smoke.cases.swiftlimits import SwiftLimits
from smoke.cases.swiftplugin import SwiftPlugin
from smoke.cases.swiftprofile import SwiftProfile
from smoke.cases.timer import Timer
from smoke.cases.timezone import Timezone
from smoke.cases.tls import Tls
from smoke.cases.toolchain import Toolchain
from smoke.cases.trace import Trace
from smoke.cases.usb import Usb
from smoke.cases.usb_hub import UsbHub
from smoke.cases.usb_keys import UsbFallback, UsbKeys
from smoke.cases.usb_stick import UsbStickPart
from smoke.cases.usb_storage import UsbStorage
from smoke.cases.usb_storage_hotplug import UsbStorageHotplug
from smoke.cases.usb_storage_large import UsbStorageLarge
from smoke.cases.usb_tablet import UsbTablet
from smoke.cases.user_preemption import UserPreemption
from smoke.cases.userland import Userland
from smoke.cases.wm import Wm
from smoke.cases.zlib import Zlib


def GitCase(args):
    part = os.environ.get("GIT_PART", "")
    if part not in ("", "https", "ssh"):
        raise ValueError(f"GIT_PART={part} is not https or ssh")
    if part == "ssh":
        return GitSsh(args)
    return GitHttps(args) if part else Git(args)


def NetworkCase(args):
    part = os.environ.get("NETWORK_PART", "")
    if part not in ("", "speedtest", "probe", "entropy", "tls"):
        raise ValueError(
            f"NETWORK_PART={part} is not speedtest, probe, entropy or tls"
        )
    if part == "probe":
        return Probe(args)
    if part == "entropy":
        return Entropy(args)
    if part == "tls":
        return Tls(args)
    return Speedtest(args) if part else Network(args)


# Each --expect-<name> switch: its case and help text.
SWITCHES = {
    "panic": (Panic, "Expect the intentional panic test"),
    "exception": (CpuException, "Expect an intentional CPU exception"),
    "interrupt": (
        Interrupt,
        "Expect the architecture-specific hardware interrupt test",
    ),
    "memory": (Memory, "Expect the physical and virtual memory tests to pass"),
    "ipc": (
        Ipc,
        "Run shmtest (shared memory objects mapped by several processes, "
        "faults, killed mappers, exit order and leaks) and unixtest (local "
        "stream sockets)",
    ),
    "fdb": (
        Fdb,
        "Run fdb on fdbtarget: a breakpoint, backtrace, registers, memory, "
        "single step, finish and the exit status",
    ),
    "fdbattach": (
        FdbAttach,
        "Run fdb on a running two-thread fdbtarget that is not its child: "
        "attach, a breakpoint, info threads, thread, stepi and detach",
    ),
    "fdbsource": (
        FdbSource,
        "Run fdb on fdbtarget at source level: break file:line, list, info "
        "locals and args, print, next, finish and where",
    ),
    "trace": (
        Trace,
        "Run tracetest: a traced child stops, registers and memory are read "
        "and written through the Trace syscall, and untraceable processes "
        "are refused",
    ),
    "migration": (
        Migration,
        "Boot twice on a root from before owners and modes were enforced: "
        "init lists what it would change and applies it after a key",
    ),
    "security": (
        Security,
        "Run sectest, which starts its checks as user 1000 with SpawnWith: "
        "refused operations, narrowing rights, descriptor limits and process "
        "IDs",
    ),
    "memfill": (
        Memfill,
        "Run memfill as uid 0 under QEMU_MEMORY: children fill 896 MiB each "
        "until three quarters of memory is in use, then give every frame back",
    ),
    "headroom": (
        Headroom,
        "Run sectest headroom as uid 0: a 4 MiB deep stack, 512 MiB and 1 GiB "
        "page limits, an 8 KiB environment and a 16 KiB command line",
    ),
    "llvm-libcxx": (
        LlvmLibcxx,
        "Run l1test, a program built against LLVM's libc++, libc++abi and "
        "compiler-rt builtins instead of src/libcxx: containers, threads, "
        "futures, atomics and random engines",
    ),
    "lld": (
        Lld,
        "Run ld.lld (./build.sh lld) from the FEATHERTOOLS disk under a "
        "1 GiB page limit: --version and --help",
    ),
    "clang": (
        Clang,
        "Run clang (./build.sh clang) from the FEATHERTOOLS disk under a "
        "1 GiB page limit: --version",
    ),
    "clangd": (
        Clangd,
        "Run clangd (./build.sh clangd) from the FEATHERTOOLS disk under a "
        "1 GiB page limit: --version and an initialize / shutdown exchange",
    ),
    "clang-link": (
        ClangLink,
        "Compile a C file with clang on the FEATHERTOOLS disk against the "
        "disk's headers, link it with ld.lld and run it",
    ),
    "clang-big": (
        ClangBig,
        "Compile a 2000-function C file with clang on the FEATHERTOOLS "
        "disk, link it with ld.lld and run it",
    ),
    "clangxx": (
        Clangxx,
        "Compile a C++ file with clang on the FEATHERTOOLS disk against our "
        "libcxx, link it with ld.lld and run it",
    ),
    "cxx-corpus": (
        CxxCorpus,
        "Compile and run a subset of tests/cxx with clang++ on the "
        "FEATHERTOOLS disk",
    ),
    "clangxx-eh": (
        ClangxxEh,
        "Compile tests/sdk/eh with clang++ -fexceptions -frtti on the "
        "FEATHERTOOLS disk, link it with libfeatheros_eh.a and run it",
    ),
    "clangxx-opt": (
        ClangxxOpt,
        "Compile a C++ file with clang++ at -O1, -O2, -O3, -Os and -g on the "
        "FEATHERTOOLS disk, link each with ld.lld and run it",
    ),
    "clangxx-real": (
        ClangxxReal,
        "Compile calc (calculator.cpp, calc.cpp, command_line.cpp of "
        "src/user) with clang++ -O2 on the FEATHERTOOLS disk, link it and "
        "run it",
    ),
    "perf": (
        Perf,
        "Profile clang++ starting and compiling a C++ file on the "
        "FEATHERTOOLS disk from /proc/perf, inside page bounds",
    ),
    "lazy-elf": (
        LazyElf,
        "Start clang++ from page faults on its read-only segments and "
        "compile a C++ file, with the pages and bytes read bounded",
    ),
    "llvm-ar-mc": (
        LlvmArMc,
        "Run llvm-ar (./build.sh llvm-tools) to create, list and extract an "
        "archive, and llvm-mc to assemble an object, from the toolchain disk",
    ),
    "sdk": (
        Sdk,
        "Build tests/sdk/hello against build/<arch>/sdk alone (./build.sh "
        "sdk) and run its C and C++ programs from the toolchain disk",
    ),
    "sdk-eh": (
        SdkEh,
        "Build tests/sdk/eh (throw, catch, dynamic_cast, typeid) with "
        "-fexceptions -frtti against the SDK and run it from the toolchain "
        "disk",
    ),
    "sdk-gui": (
        SdkGui,
        "Build the GUI template against the SDK alone, start it under the "
        "compositor and press its button with uitest",
    ),
    "app": (
        App,
        "Run the executables of FEATHER_APP_PROGRAMS from the toolchain disk "
        "(tools/feather run)",
    ),
    "toolchain": (
        Toolchain,
        "Mount the ext4 partition of a second NVMe disk (FEATHERTOOLS) at "
        "/opt, run a program from /opt/bin, write to /opt/work and read it "
        "back after a remount",
    ),
    "llvmtools": (
        LlvmTools,
        "Run ld.lld, llvm-ar and llvm-mc --version from the toolchain disk "
        "by name (built into build/<arch>/; LLVM_TOOLS_DIR/<arch>/ overrides)",
    ),
    "swiftplugin": (
        SwiftPlugin,
        "Run the swift-syntax macro plugin (./build.sh swift-syntax) from the "
        "FEATHERTOOLS disk: canned handshake and macro expansion messages on "
        "stdin, the replies in a file",
    ),
    "swiftemb": (
        SwiftEmbedded,
        "swift-frontend compiles an Embedded Swift file on the toolchain "
        "disk, ld.lld links it, and it runs",
    ),
    "swiftembbig": (
        SwiftEmbeddedBig,
        "swift-frontend compiles a 130-line Embedded Swift file (protocols, "
        "generics, arrays) on the toolchain disk, ld.lld links it, it runs",
    ),
    "swiftfull": (
        SwiftFull,
        "swift-frontend compiles a full-Swift (not Embedded) hello file on "
        "the toolchain disk, ld.lld links it, it runs (experiment)",
    ),
    "swiftfullbig": (
        SwiftFullBig,
        "swift-frontend compiles a 150-line full-Swift program on the "
        "toolchain disk, ld.lld links it, its output matches the host run",
    ),
    "swiftmacro": (
        SwiftMacroDevice,
        "swift-frontend expands a freestanding and a member macro on the "
        "toolchain disk through the swift-syntax plugin executable, ld.lld "
        "links the result, it runs",
    ),
    "swiftfullprobe": (
        SwiftFullProbe,
        "swift-frontend compiles three full-Swift probe programs (actors, "
        "regex, wrappers/builders/key paths), ld.lld links them, they run",
    ),
    "swiftinterop": (
        SwiftInteropRun,
        "swift-frontend compiles a Swift program that calls C++ headers "
        "(C++ interoperability) on the toolchain disk, ld.lld links it, "
        "it runs",
    ),
    "swiftprofile": (
        SwiftProfile,
        "swift-frontend compiles the toolkit window program cold and warm; "
        "fprof samples the warm compile and /proc/perf is printed around both",
    ),
    "swiftgaps": (
        SwiftGaps,
        "swift-frontend compiles regex literals and async code with no "
        "explicit _Concurrency import on the toolchain disk, ld.lld links it, "
        "it runs",
    ),
    "swifttoolkitdirect": (
        SwiftToolkitDirect,
        "swift-frontend compiles a Swift window program that calls the "
        "toolkit's C++ classes directly on the toolchain disk, ld.lld links "
        "it, uitest drives it under the desktop",
    ),
    "swiftdiag": (
        SwiftDiag,
        "swiftdiag_probe type-checks the hello-swift and hello-ui-swift "
        "projects with swift-frontend on the device, parses the deliberate "
        "error and answers a go-to-definition query",
    ),
    "swiftlimits": (
        SwiftLimits,
        "swift-frontend compiles the hello-swift sample and a five-file "
        "module at -Onone and -O on the toolchain disk within their page "
        "limits, ld.lld links them, they run",
    ),
    "swiftpackage": (
        SwiftPackage,
        "swift-frontend builds a library module and a two-file executable "
        "on the toolchain disk, ld.lld links them, it runs",
    ),
    "swiftguidevice": (
        SwiftGuiDevice,
        "swift-frontend compiles a Swift window program against the C++ "
        "toolkit on the toolchain disk, ld.lld links it, uitest drives it "
        "under the desktop",
    ),
    "swiftfrontend": (
        SwiftFrontend,
        "Run swift-frontend (./build.sh swift-frontend) from the FEATHERTOOLS "
        "disk under a 512 MiB page limit: -version",
    ),
    "sh": (
        Sh,
        "Run the sh subset: quoting, substitution, control flow, pipes, "
        "redirects, functions, a shebang script and /bin/sh.",
    ),
    "ninja": (
        Ninja,
        "Run ninja (./build.sh ninja) from the toolchain disk: --version, an "
        "exported build.ninja that runs cp and cat, and a second run with "
        "nothing to do",
    ),
    "git": (
        GitCase,
        "Run git (./build.sh git) from the toolchain disk: init, config, add, "
        "commit, log, status, diff, branch and checkout in a repository; "
        "GIT_PART=https clones, pushes and pulls over https and http against "
        "a host git http-backend, GIT_PART=ssh over ssh against a host "
        "dropbear",
    ),
    "userland": (
        Userland,
        "Extract a zlib source tarball with the on-device tar and gzip, run "
        "its configure with sh, sed and grep, build it with make and cc, and "
        "run its tests (./build.sh make, zlib)",
    ),
    "make": (
        Make,
        "Run make (./build.sh make) on the toolchain disk: a Makefile "
        "builds a three-file C program with cc, an incremental rebuild "
        "touches one file, recipes run through sh, and make -j2",
    ),
    "cmake": (
        Cmake,
        "Run cmake -G Ninja (./build.sh cmake, ninja) on the toolchain disk: "
        "configure and build a C++ project with a library, an executable and "
        "a custom command, then run it",
    ),
    "cmakec": (CmakeC, "The same with a C project (./build.sh cmake, ninja)"),
    "parallel-build": (
        ParallelBuild,
        "Build a nine-file C project with make and ninja at -j1 and -j4 on "
        "the toolchain disk: equal executables, timings, and quotes passed "
        "through system, popen and posix_spawn",
    ),
    "ssh": (
        Ssh,
        "Run /opt/bin/ssh and /opt/bin/ssh-keygen (./build.sh dropbear) "
        "against a host dropbear server: command output and exit status, a "
        "binary stdin round trip, a changed host key, the first-use prompt "
        "and a key made on the device (only the ssh contract of "
        "docs/plans/d7-ssh.md, so any implementation can be checked)",
    ),
    "zlib": (
        Zlib,
        "Run ztest (./build.sh zlib) from the toolchain disk: checksum "
        "vectors, compress and uncompress, a gzip header round trip, gzopen "
        "files and a 1 MiB deflate",
    ),
    "ondevice-build": (
        OndeviceBuild,
        "Build a multi-file C++ project on the device with ninja, clang++, "
        "llvm-ar and ld.lld, run it, edit a header and rebuild",
    ),
    "ondevice-real": (
        OndeviceReal,
        "Build wc and calc from src/user on the device with ninja, compare "
        "their output with the host-built programs, edit a header and rebuild",
    ),
    "ondevice-toolkit": (
        OndeviceToolkit,
        "Build the GUI template on the device against the SDK toolkit with "
        "ninja, start it under the compositor and press its button",
    ),
    "code-build": (
        CodeBuild,
        "Build a C project from the code editor on the device, read the "
        "error in Problems, fix it, build again and run the program",
    ),
    "code-workspace": (
        CodeWorkspace,
        "Open two folders and a loose file in the code editor, build the "
        "folder of the focused file, switch roots with the tab, close one",
    ),
    "code-windows": (
        CodeWindows,
        "Open two projects in two windows of one code process, add and "
        "close a blank window, start code again and see both come back",
    ),
    "code-windows-restart": (
        CodeWindowsRestart,
        "Open two projects in two windows, end the compositor session and "
        "start code again with the same HOME: both windows come back",
    ),
    "code-debug": (
        CodeDebug,
        "Debug a C project inside the code editor on the device: a "
        "breakpoint, the Debug tab, call stack, locals, step over, exit",
    ),
    "code-debug-cpp": (
        CodeDebugCpp,
        "Debug a CMake C++ project from the code editor on the device: Debug "
        "configures a debug build, stops at a breakpoint, exit status",
    ),
    "code-debug-click": (
        CodeDebugClick,
        "Debug a CMake C++ project from the code editor after a Clean, with "
        "a breakpoint set by a real click in the gutter",
    ),
    "code-debug-release": (
        CodeDebugRelease,
        "Select Release in the code editor, build it into build-release, "
        "then Debug builds the Debug configuration and stops at a breakpoint",
    ),
    "code-swift-ui": (
        CodeSwiftUi,
        "Build hello-ui-swift in the code editor with ninja and "
        "swift-frontend, run it as a window and start it under Debug",
    ),
    "code-debug-watch": (
        CodeDebugWatch,
        "Watch expressions in the code editor's Debug tab on hello-cpp, "
        "kept across a step",
    ),
    "code-debug-step": (
        CodeDebugStep,
        "Step Over, Step Into, Finish and Continue in the code editor on "
        "hello-cpp, checking the current line after every step",
    ),
    "code-cmake": (
        CodeCmake,
        "Run a CMake project from the code editor on the device: configure "
        "with cmake -G Ninja, build with ninja, run the first executable",
    ),
    "code-check": (
        CodeCheck,
        "Save a broken C file in the code editor on the device, read the "
        "check's problem, search the project, bookmark a line, list the git "
        "changes and reopen the editor",
    ),
    "code-lsp": (
        CodeLsp,
        "Open a broken C file in the code editor on the device with clangd "
        "on the FEATHERTOOLS disk and list the error clangd publishes",
    ),
    "lsp-probe": (
        LspProbe,
        "Run lsp_probe on the device: clangd starts, publishes the error of "
        "a C++ file and answers hover and definition",
    ),
    "code-editor": (
        CodeEditor,
        "Edit, find, save and reopen a C file in the code editor "
        "under the compositor",
    ),
    "code-terminal": (
        CodeTerminal,
        "Open the Terminal tab of the code editor and run a command in the "
        "project folder",
    ),
    "docs-viewer": (
        DocsViewer,
        "Open the docs app on the sdk book, switch the code language, open "
        "a topic and filter the topics by a search under the compositor",
    ),
    "devux": (
        DevUx,
        "Compile, link and run C and C++ (with exceptions) on the device with "
        "cc, c++, ar and ld.lld typed by name, no page-limit prefix, no flags",
    ),
    "bintools": (
        Bintools,
        "Run nm, objdump, size, readelf, strip, ranlib and cxxfilt on an "
        "object compiled on the device, and symbolise a crash address",
    ),
    "timer": (Timer, "Expect the architecture-specific periodic timer test"),
    "scheduler": (Scheduler, "Expect cooperative task switching to pass"),
    "smp": (Smp, "Expect tasks to run concurrently on several CPUs"),
    "network": (
        NetworkCase,
        "Expect the network device to resolve the gateway with ARP; with "
        "NETWORK_PART=speedtest, run speedtest against the harness's HTTP "
        "server; NETWORK_PART=entropy checks the random sources; "
        "NETWORK_PART=tls runs fetch over https",
    ),
    "user-preemption": (
        UserPreemption,
        "Expect timer-driven user-task switching to pass",
    ),
    "input": (
        Keyboard,
        "Send serial input and expect the kernel to accept a line",
    ),
    "keymap": (
        Keymap,
        "Type on QEMU's keyboard with the kernel's keymap= and expect the "
        "layout's characters, dead keys and third level at the shell",
    ),
    "graphics": (
        Graphics,
        "Run fbdemo and check the screen with QEMU's screendump",
    ),
    "dungeon": (Dungeon, "Run wickdeep's self-test and demo runs"),
    "fonts": (
        Fonts,
        "Print UTF-8 text and compare the screen with the font's glyphs",
    ),
    "pixels": (
        Pixels,
        "Run uicard's test card pages and compare the screen with the host "
        "render",
    ),
    "screen-size": (
        ScreenSize,
        "Boot at the SCREEN size and check the console, fbdemo's pattern and "
        "the status bar against QEMU's screendump",
    ),
    "screen-resize": (
        ScreenResizeCase,
        "Boot at the SCREEN size, change the display to 1024x768 with "
        "FB_SET_MODE and check the console against QEMU's screendump",
    ),
    "compositor": (
        Compositor,
        "Run the compositor with a USB tablet and compare the screen with "
        "the host render of the same picture",
    ),
    "compositor-hostile": (
        CompositorHostile,
        "Run the compositor against clients that crash, lie, flood, stop "
        "reading or answering and send bad messages, and expect it to keep "
        "serving, draw the right picture and leak nothing",
    ),
    "wm": (
        Wm,
        "Run the compositor's window management (decorated windows, "
        "the window menu, Force Quit) on a USB keyboard and tablet and "
        "compare the screen with the host render of the same picture",
    ),
    "shell-ui": (
        ShellUi,
        "Run desktop with the shell process (a bar, and with "
        "SHELL_UI_PART=dock a dock's stand-in) and check the layers it "
        "reserves, the window between them, a refused layer and a killed "
        "shell started again",
    ),
    "polish": (
        PolishCase(),
        "Run desktop with the shell on a full home volume and kill an app "
        "(POLISH_PART=states): the almost-full and quit notices and their "
        "buttons; or, with SCALE=125, 150 or 200 (POLISH_PART=scale), "
        "compare the desktop, two windows and the login screen with guirender",
    ),
    "session": (
        SessionCase(),
        "Boot session=desktop; SESSION_PART=restart kills the compositor "
        "under an app, also while locked. SESSION_PART=session logs a person "
        "without a "
        "password out and in, restarts and shuts down, and lock (default) "
        "has a password on the account and checks the "
        "login and lock pictures against guirender session, a wrong and the "
        "right password, keys and a click under the lock, and the greeter, "
        "the compositor and desktop killed while locked",
    ),
    "apps": (
        Apps,
        "Boot a session of feather under desktop for APPS_PART=terminal, "
        "files, settings, notes or together and reach the shell's bar; the "
        "apps' own steps are added as each lands",
    ),
    "screenshot": (
        Screenshot,
        "Press the screenshot keys under desktop: the screen, a rectangle, a "
        "window, Print and the toast's Show, then the Pictures folder",
    ),
    "compositor-stats": (
        CompositorStats,
        "Drag a window over another 200 steps with compositor --stats, "
        "check the picture and the stats lines, and print them",
    ),
    "access": (
        Access,
        "Run uitest with the Assistive and Tester roles against elements "
        "under the compositor: dump, press, focus, and a toast that ends by "
        "advanced time",
    ),
    "elements": (
        Elements,
        "Run elements under the compositor and compare its window with the "
        "host render of the same toolkit page",
    ),
    "pci": (Pci, "Expect edu to deliver an MSI and a DMA round trip"),
    "usb": (
        Usb,
        "Expect the xHCI controller to address a keyboard and a mouse",
    ),
    "usb-keys": (
        UsbKeys,
        "Type on a USB keyboard and expect the shell to receive it",
    ),
    "usb-fallback": (
        UsbFallback,
        "Type on a full-speed USB keyboard through the report parser, "
        "without MSI",
    ),
    "usb-tablet": (
        UsbTablet,
        "Move a USB tablet to the corners and the centre and expect "
        "absolute positions on /dev/mouse",
    ),
    "usb-hub": (
        UsbHub,
        "Type and move the mouse behind a USB hub, and hot-plug a keyboard "
        "into one of its ports",
    ),
    "usb-storage": (
        UsbStorage,
        "Read and write four USB mass-storage drives through the kernel's "
        "test hook and the shell, then check their images on the host",
    ),
    "usb-storage-hotplug": (
        UsbStorageHotplug,
        "Plug USB drives in and pull them out through QMP, also while "
        "mounted and mid-transfer, and expect dead mounts to fail with EIO "
        "and unmount",
    ),
    "usb-storage-large": (
        UsbStorageLarge,
        "Mount a sparse 3 TiB USB drive, a 4096-byte-sector drive and a "
        "drive behind a hub, write them and check their images on the host",
    ),
    "fat32": (
        Fat32,
        "Mount a FAT32 USB drive read-only, read long names, deep folders "
        "and long chains, and expect writes refused and the image unchanged",
    ),
    "exfat": (
        ExFat,
        "Mount an exFAT USB drive read-only, read long names, deep folders, "
        "long and chainless files, and expect writes refused and the image "
        "unchanged",
    ),
    "nvme": (
        Nvme,
        "Mount, write and check the four volumes of an NVMe namespace "
        "through the kernel's test hook and the shell, then check its image "
        "on the host",
    ),
    "ahci": (
        Ahci,
        "Mount, write and check the four volumes of an AHCI disk through "
        "the kernel's test hook and the shell, refuse an ATAPI drive, then "
        "check the disk's image on the host",
    ),
    "nvme-namespaces": (
        NvmeNamespaces,
        "Probe a 4096-byte and a 512-byte NVMe namespace, refuse one with "
        "metadata, write the first two and check their images on the host",
    ),
    "storage-policy": (
        StoragePolicy,
        "Boot with storage=ro and expect the NVMe and AHCI disks read-only "
        "through the VFS and the disk, with no write or flush command sent",
    ),
    "root-disk": (
        RootDisk,
        "Boot with the root the kernel options and --disk-bus decide (any "
        "disk, a warning and the default, or the RAM root), write to it or "
        "see the write refused, and check the image on the host",
    ),
    "usb-stick": (
        UsbStickPart,
        "Boot from the make_usb_stick.sh image on a USB drive, save dmesg "
        "to its FAT16 log partition and check the image on the host",
    ),
    "nodisk": (
        NoDisk,
        "Boot with no disk and expect a RAM root, a shell and a shutdown",
    ),
    "recovery": (
        Recovery,
        "Boot with the word recovery and expect a uid 0 shell on tty1, "
        "no /tmp/.auth and no DHCP client",
    ),
    "login": (
        Login,
        "Boot with login on tty1 of the ext4 root and check wrong and right "
        "passwords, the user's shell, and a new prompt after exit",
    ),
    "login-fallback": (
        LoginFallback,
        "Boot without /system/init.conf and expect init's fallback to be "
        "login, with no uid 0 shell",
    ),
    "calc": (Calc, "Send a calculator command and expect its result"),
    "sound": (
        Sound,
        "Play tones through virtio-sound and check the wav file QEMU wrote",
    ),
    "shell": (Shell, "Run shell commands and expect their output"),
    "timezone": (
        Timezone,
        "Set time zones with the timezone program and expect date and ls -l "
        "to show local time",
    ),
}


def AddArguments(parser):
    for name, (_, help_text) in SWITCHES.items():
        parser.add_argument(
            f"--expect-{name}", action="store_true", help=help_text
        )
    parser.add_argument(
        "--expect-power",
        choices=("shutdown", "reboot", "race", "button", "battery"),
        help="Run the shell's shutdown or reboot, or shutdownrace, or press "
        "the ACPI power button through QMP (x86-64), or read /proc/battery "
        "then shut down, and expect QEMU to exit or boot again",
    )
    parser.add_argument(
        "--expect-splash",
        choices=SPLASH_PARTS,
        help="Boot with the boot splash and a kernel hook, and compare the "
        "screen with guirender boot (frames: every picture, then the end "
        "in the console; keys: Esc and the console switches; panic*, "
        "stall and damaged: what the screen shows then; handover*: a program "
        "taking the screen from the splash, over two boots)",
    )
    parser.add_argument(
        "--expect-root",
        metavar="vdaN",
        help="The kernel was given root=vdaN: expect that ext2 or ext3 "
        "partition mounted and written, or a warning and the default root "
        "for any other name",
    )
    parser.add_argument(
        "--kernel-root",
        metavar="NAME",
        help="With --expect-root-disk: the kernel was given root=NAME",
    )
    parser.add_argument(
        "--kernel-storage",
        choices=("ro", "rw"),
        help="With --expect-root-disk: the kernel was given storage=ro or rw",
    )
    parser.add_argument(
        "--expect-storage-boot",
        type=int,
        default=0,
        help="Expect a verified disk write that counts this many boots",
    )


def Select(parser, args):
    chosen = [
        case
        for name, (case, _) in SWITCHES.items()
        if getattr(args, "expect_" + name.replace("-", "_"))
    ]
    if args.expect_power:
        chosen.append(Power)
    if args.expect_splash:
        chosen.append(SplashCase(args.expect_splash))
    if args.expect_root:
        chosen.append(RootOption)
    if args.expect_storage_boot:
        chosen.append(Storage)
    if len(chosen) > 1:
        parser.error("select at most one expected result")
    case = chosen[0] if chosen else NormalBoot
    if (
        isinstance(case, type)
        and issubclass(case, ScreenCase)
        and not case.any_screen
        and args.screen != DEFAULT_SCREEN
    ):
        parser.error(
            f"{case.__name__} checks a {DEFAULT_SCREEN} screen, not "
            f"{args.screen}"
        )
    return case(args)
