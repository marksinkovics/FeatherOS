#ifndef FEATHEROS_USER_DEBUG_SYSTEM_TRACEE_H
#define FEATHEROS_USER_DEBUG_SYSTEM_TRACEE_H

#include "user/debug/tracee.h"

namespace FeatherOS::Debug
{

// A child of this process, controlled with the Trace syscall.
class SystemTracee : public Tracee
{
public:
    bool Start(const std::string& command_line) override;
    uint64_t ImageBase() override;
    bool GetRegisters(User::TraceRegisters* registers) override;
    bool SetRegisters(const User::TraceRegisters& registers) override;
    bool ReadMemory(uint64_t address, void* buffer, size_t length) override;
    bool WriteMemory(uint64_t address, const void* buffer, size_t length, bool force) override;
    bool Continue() override;
    bool Step() override;
    StopEvent Wait() override;
    void Kill() override;

private:
    uint64_t process_ = 0;
};

} // namespace FeatherOS::Debug

#endif
