#ifndef FEATHEROS_ARCH_CPU_FEATURES_H
#define FEATHEROS_ARCH_CPU_FEATURES_H

#include <stdint.h>

namespace FeatherOS::Arch::CpuFeatures
{

struct Protections
{
    // x86-64 SMEP; AArch64 already marks every user page PXN.
    bool execute_protection;
    // x86-64 SMAP or AArch64 PAN: kernel accesses to user pages fault outside an access window.
    bool access_protection;
    // x86-64 RDRAND or AArch64 RNDR.
    bool hardware_random;
};

void InitializeCurrentCpu();
Protections Enabled();
// x86-64 only: the PAT holds write-combining on every CPU. False on AArch64 and on CPUs without
// PAT.
bool WriteCombiningAvailable();
// x86-64 only: a CPU reported PAT but one did not keep the write-combining entry.
bool WriteCombiningRefused();
#if defined(FEATHEROS_KERNEL_TESTS)
// x86-64: the PAT each CPU held when its start-up finished; 0 for a CPU that did not run it.
uint64_t PageAttributeTableOf(uint32_t cpu);
#endif
bool ReadHardwareRandom(uint64_t* value);
// x86-64 RDSEED or AArch64 RNDRRS: a conditioned entropy source, not a DRBG output.
bool ReadHardwareSeed(uint64_t* value);
// "rdseed", "rdrand", "rndr" or nullptr: what ReadHardwareSeed or ReadHardwareRandom reaches.
const char* HardwareRandomName();
void AllowUserAccess();
void ForbidUserAccess();

class UserAccessWindow
{
public:
    UserAccessWindow()
    {
        AllowUserAccess();
    }
    ~UserAccessWindow()
    {
        ForbidUserAccess();
    }
    UserAccessWindow(const UserAccessWindow&) = delete;
    UserAccessWindow& operator=(const UserAccessWindow&) = delete;
};

} // namespace FeatherOS::Arch::CpuFeatures

#endif
