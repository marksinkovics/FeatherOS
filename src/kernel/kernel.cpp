#include "kernel/config.h"
#include "kernel/boot_options.h"
#include "kernel/arch/cpu_features.h"
#include "kernel/arch/floating_point.h"
#include "kernel/arch/serial.h"
#include "kernel/cpu.h"
#include "kernel/exception.h"
#include "kernel/halt.h"
#include "kernel/input/keyboard.h"
#include "kernel/kernel_runtime.h"
#include "kernel/klogger.h"
#include "kernel/memory/heap.h"
#include "kernel/memory/memory_map.h"
#include "kernel/memory/page_allocator.h"
#include "kernel/memory/virtual_memory.h"
#include "kernel/panic.h"
#if defined(FEATHEROS_KERNEL_TESTS)
#include "kernel/kernel_test.h"
#endif

#include <stdint.h>
#include <stddef.h>
#include <limine.h>

#if defined(ARCH_x86_64)
#include "kernel/arch/x86_64/acpi.h"
#endif

// AArch64 uses revision 0 temporarily for the identity map needed by early PL011 MMIO.
#if defined(ARCH_aarch64)
__attribute__((used, section(".limine_requests"))) volatile LIMINE_BASE_REVISION(0);
#elif defined(ARCH_x86_64)
// Revision 3 is the latest revision supported by the x86-64 boot path.
__attribute__((used, section(".limine_requests"))) volatile LIMINE_BASE_REVISION(3);
#else
#error "Unsupported architecture: define ARCH_x86_64 or ARCH_aarch64"
#endif

// The Limine requests can be placed anywhere, but it is important that
// the compiler does not optimise them away, so, usually, they should
// be made volatile or equivalent, _and_ they should be accessed at least
// once or marked as used with the "used" attribute as done here.

namespace
{

__attribute__((used, section(".limine_requests"))) volatile limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST, .revision = 0, .response = nullptr};

__attribute__((
    used, section(".limine_requests"))) volatile limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST, .revision = 0, .response = nullptr};

__attribute__((used,
               section(".limine_requests"))) volatile limine_module_request initramfs_request = {
    .id = LIMINE_MODULE_REQUEST,
    .revision = 0,
    .response = nullptr,
    .internal_module_count = 0,
    .internal_modules = nullptr};

__attribute__((used, section(".limine_requests"))) volatile limine_smp_request smp_request = {
    .id = LIMINE_SMP_REQUEST, .revision = 0, .response = nullptr, .flags = 0};

__attribute__((used, section(".limine_requests"))) volatile limine_rsdp_request rsdp_request = {
    .id = LIMINE_RSDP_REQUEST, .revision = 0, .response = nullptr};

__attribute__((
    used, section(".limine_requests"))) volatile limine_kernel_file_request kernel_file_request = {
    .id = LIMINE_KERNEL_FILE_REQUEST, .revision = 0, .response = nullptr};

#if defined(ARCH_aarch64)
__attribute__((used, section(".limine_requests"))) volatile limine_dtb_request dtb_request = {
    .id = LIMINE_DTB_REQUEST, .revision = 0, .response = nullptr};
#endif

} // namespace

// Finally, define the start and end markers for the Limine requests.
// These can also be moved anywhere, to any .cpp file, as seen fit.

namespace
{

__attribute__((used, section(".limine_requests_start"))) volatile LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests_end"))) volatile LIMINE_REQUESTS_END_MARKER;

} // namespace

static FeatherOS::KLogger klogger;

// Extern declarations for global constructors array.
extern void (*__init_array[])();
extern void (*__init_array_end[])();

extern "C" void kmain()
{
    FeatherOS::Cpu::InstallLocalState(0);
    if (hhdm_request.response == nullptr)
    {
        FeatherOS::HaltForever();
    }

    FeatherOS::Serial::Init(hhdm_request.response->offset);
    if (LIMINE_BASE_REVISION_SUPPORTED == false)
    {
        FeatherOS::Panic("Unsupported Limine base revision");
    }
    const char* command_line = nullptr;
    if (kernel_file_request.response != nullptr &&
        kernel_file_request.response->kernel_file != nullptr)
    {
        command_line = kernel_file_request.response->kernel_file->cmdline;
    }
    FeatherOS::BootOptions::SelectRoot(FeatherOS::BootOptions::ParseRoot(command_line));
    FeatherOS::BootOptions::SelectUsb(FeatherOS::BootOptions::ParseUsb(command_line));
    FeatherOS::BootOptions::SelectUsbHid(FeatherOS::BootOptions::ParseUsbHid(command_line));
    FeatherOS::BootOptions::SelectPs2(FeatherOS::BootOptions::ParsePs2(command_line));
    FeatherOS::BootOptions::SelectStorage(FeatherOS::BootOptions::ParseStorage(command_line));
    FeatherOS::BootOptions::SelectScreen(FeatherOS::BootOptions::ParseScreen(command_line));
    FeatherOS::BootOptions::SelectBoot(FeatherOS::BootOptions::ParseBoot(command_line));
    FeatherOS::BootOptions::SelectApic(FeatherOS::BootOptions::ParseApic(command_line));
    FeatherOS::BootOptions::SelectCalibrate(FeatherOS::BootOptions::ParseCalibrate(command_line));
    FeatherOS::Input::Keyboard::SetLayout(FeatherOS::BootOptions::ParseKeymap(command_line));
    FeatherOS::BootOptions::SelectRecovery(FeatherOS::BootOptions::ParseRecovery(command_line));
    FeatherOS::BootOptions::SelectSession(FeatherOS::BootOptions::ParseSession(command_line));
#if defined(FEATHEROS_KERNEL_TESTS)
    FeatherOS::KernelTest::Mode test_mode = FeatherOS::KernelTest::Mode::None;
    if (!FeatherOS::KernelTest::ParseCommandLine(command_line, &test_mode))
    {
        FeatherOS::Panic("Unknown test= mode on the kernel command line");
    }
    FeatherOS::KernelTest::SelectMode(test_mode);
#endif

    const void* platform_data = nullptr;
#if defined(ARCH_aarch64)
    if (dtb_request.response == nullptr || dtb_request.response->dtb_ptr == nullptr)
    {
        FeatherOS::Panic("Limine did not provide the AArch64 device tree");
    }
    const auto* device_tree = static_cast<const uint8_t*>(dtb_request.response->dtb_ptr);
    const uint32_t device_tree_magic = (static_cast<uint32_t>(device_tree[0]) << 24) |
                                       (static_cast<uint32_t>(device_tree[1]) << 16) |
                                       (static_cast<uint32_t>(device_tree[2]) << 8) |
                                       device_tree[3];
    if (device_tree_magic != 0xD00DFEED)
    {
        FeatherOS::Panic("Limine provided an invalid AArch64 device tree");
    }
    platform_data = device_tree;
#endif

    if (!FeatherOS::Memory::InitializeMemoryMap())
    {
        FeatherOS::Panic("Limine memory map is missing or invalid");
    }
    FeatherOS::Memory::Summary memory_summary;
    if (!FeatherOS::Memory::GetSummary(&memory_summary))
    {
        FeatherOS::Panic("Limine memory map summary is unavailable");
    }
    if (!FeatherOS::Memory::InitializePageAllocator(hhdm_request.response->offset))
    {
        FeatherOS::Panic("Physical page-frame allocator initialization failed");
    }
    if (!FeatherOS::Memory::InitializeVirtualMemory(hhdm_request.response->offset))
    {
        FeatherOS::Panic("Virtual-memory initialization failed");
    }
    FeatherOS::Serial::InitializeMapping();
    if (!FeatherOS::Memory::InitializeHeap())
    {
        FeatherOS::Panic("Kernel heap initialization failed");
    }

    FeatherOS::InitializeExceptions();
    FeatherOS::Arch::CpuFeatures::InitializeCurrentCpu();
    FeatherOS::Arch::FloatingPoint::InitializeCurrentCpu();

    for (size_t i = 0; &__init_array[i] != __init_array_end; i++)
    {
        __init_array[i]();
    }

    klogger.Init(hhdm_request.response->offset);
    klogger.Info("Limine transferred control to the kernel");

#if defined(ARCH_x86_64)
    // The timer calibration runs before Power::Initialize, and the test modes before the runtime.
    FeatherOS::Arch::X86_64::Acpi::SetRootPointer(
        rsdp_request.response == nullptr
            ? 0
            : reinterpret_cast<uintptr_t>(rsdp_request.response->address));
#endif

#if defined(FEATHEROS_KERNEL_TESTS)
    FeatherOS::KernelTest::Run(platform_data);
#endif

    limine_framebuffer* framebuffer = nullptr;
    if (framebuffer_request.response != nullptr &&
        framebuffer_request.response->framebuffer_count > 0)
    {
        framebuffer = framebuffer_request.response->framebuffers[0];
    }

    limine_file* initramfs_module = nullptr;
    if (initramfs_request.response != nullptr && initramfs_request.response->module_count > 0 &&
        initramfs_request.response->modules != nullptr)
    {
        initramfs_module = initramfs_request.response->modules[0];
    }

    const FeatherOS::KernelRuntime::BootInfo boot_info = {
        .platform_data = platform_data,
        .hhdm_offset = hhdm_request.response->offset,
        .memory_summary = memory_summary,
        .framebuffer = framebuffer,
        .initramfs_data = initramfs_module == nullptr ? nullptr : initramfs_module->address,
        .initramfs_size = initramfs_module == nullptr ? 0 : initramfs_module->size,
        .smp = smp_request.response,
        // Base revision 3 reports the RSDP's physical address in this pointer-typed field.
        .acpi_rsdp_physical = rsdp_request.response == nullptr
                                  ? 0
                                  : reinterpret_cast<uintptr_t>(rsdp_request.response->address),
    };
    FeatherOS::KernelRuntime::Run(klogger, boot_info);
}