#ifndef FEATHEROS_USER_DEBUG_SYSTEM_TRACEE_H
#define FEATHEROS_USER_DEBUG_SYSTEM_TRACEE_H

#include "user/debug/tracee.h"

#include <atomic>

namespace FeatherOS::Debug
{

// A child of this process, controlled with the Trace syscall.
class SystemTracee : public Tracee
{
public:
    // Descriptors the program gets as standard input (read) and as standard output and error
    // (write), and the directory it starts in; -1 and empty keep this process's own.
    void SetStdio(int input, int output)
    {
        input_ = input;
        output_ = output;
    }
    void SetDirectory(const std::string& directory)
    {
        directory_ = directory;
    }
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
    void Interrupt() override;

private:
    std::atomic<uint64_t> process_{0};
    int input_ = -1;
    int output_ = -1;
    std::string directory_;
};

} // namespace FeatherOS::Debug

#endif
