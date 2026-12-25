#include "user/debug/system_tracee.h"

#include "user/syscall.h"

#include <algorithm>
#include <signal.h>

namespace FeatherOS::Debug
{

bool SystemTracee::Start(const std::string& command_line)
{
    process_ = User::Spawn(command_line.c_str(), User::SpawnTraced);
    if (process_ >= User::SyscallErrorBase)
    {
        process_ = 0;
        return false;
    }
    uint64_t signal = 0;
    if (User::Wait(process_, &signal, User::WaitStopped) != User::WaitResultStopped)
    {
        process_ = 0;
        return false;
    }
    return true;
}

uint64_t SystemTracee::ImageBase()
{
    User::TraceBlock block = {};
    const uint64_t base = User::Trace(User::TraceRequest::ImageBase, process_, &block);
    return base >= User::SyscallErrorBase ? 0 : base;
}

bool SystemTracee::GetRegisters(User::TraceRegisters* registers)
{
    User::TraceBlock block = {};
    block.buffer = reinterpret_cast<uint64_t>(registers);
    return User::Trace(User::TraceRequest::GetRegisters, process_, &block) == 0;
}

bool SystemTracee::SetRegisters(const User::TraceRegisters& registers)
{
    User::TraceBlock block = {};
    block.buffer = reinterpret_cast<uint64_t>(&registers);
    return User::Trace(User::TraceRequest::SetRegisters, process_, &block) == 0;
}

bool SystemTracee::ReadMemory(uint64_t address, void* buffer, size_t length)
{
    auto* bytes = static_cast<uint8_t*>(buffer);
    for (size_t done = 0; done < length; done += User::MaximumTraceTransfer)
    {
        User::TraceBlock block = {};
        block.address = address + done;
        block.buffer = reinterpret_cast<uint64_t>(bytes + done);
        block.length = std::min<size_t>(User::MaximumTraceTransfer, length - done);
        if (User::Trace(User::TraceRequest::ReadMemory, process_, &block) != 0)
        {
            return false;
        }
    }
    return true;
}

bool SystemTracee::WriteMemory(uint64_t address, const void* buffer, size_t length, bool force)
{
    const auto* bytes = static_cast<const uint8_t*>(buffer);
    for (size_t done = 0; done < length; done += User::MaximumTraceTransfer)
    {
        User::TraceBlock block = {};
        block.address = address + done;
        block.buffer = reinterpret_cast<uint64_t>(bytes + done);
        block.length = std::min<size_t>(User::MaximumTraceTransfer, length - done);
        block.value = force ? User::TraceForce : 0;
        if (User::Trace(User::TraceRequest::WriteMemory, process_, &block) != 0)
        {
            return false;
        }
    }
    return true;
}

bool SystemTracee::Continue()
{
    User::TraceBlock block = {};
    return User::Trace(User::TraceRequest::Continue, process_, &block) == 0;
}

bool SystemTracee::Step()
{
    User::TraceBlock block = {};
    return User::Trace(User::TraceRequest::Step, process_, &block) == 0;
}

StopEvent SystemTracee::Wait()
{
    uint64_t status = 0;
    const uint64_t result = User::Wait(process_, &status, User::WaitStopped);
    if (result == User::WaitResultStopped)
    {
        return {StopKind::Trap, status};
    }
    if (result == User::WaitResultExited)
    {
        process_ = 0;
        return {StopKind::Exited, status};
    }
    return {StopKind::Failed, result};
}

void SystemTracee::Kill()
{
    if (process_ == 0)
    {
        return;
    }
    kill(static_cast<pid_t>(process_), SIGKILL);
    uint64_t status = 0;
    User::Wait(process_, &status, 0);
    process_ = 0;
}

} // namespace FeatherOS::Debug
