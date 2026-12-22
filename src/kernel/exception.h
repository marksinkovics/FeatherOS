#ifndef FEATHEROS_EXCEPTION_H
#define FEATHEROS_EXCEPTION_H

#include <stdint.h>

namespace FeatherOS
{

enum class ExceptionArchitecture : uint8_t
{
    X86_64,
    AArch64,
};

struct ExceptionReport
{
    ExceptionArchitecture architecture;
    const char* name;
    uint64_t vector;
    uint64_t instruction_pointer;
    uint64_t error_code;
    uint64_t syndrome;
    uint64_t fault_address;
    uint64_t frame_pointer;
    // The return address register on AArch64; 0 on x86-64.
    uint64_t link_register;
};

void InitializeExceptions();
void InitializeSecondaryCpuExceptions(uint32_t cpu_index);
[[noreturn]] void ReportFatalException(const ExceptionReport& report);

#if defined(FEATHEROS_KERNEL_TESTS)
using TestExceptionHandler = bool (*)(ExceptionReport* report);
void SetTestExceptionHandler(TestExceptionHandler handler);
bool TryRecoverTestException(ExceptionReport* report);
#endif

} // namespace FeatherOS

#endif