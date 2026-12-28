#include "user/debug/system_tracee.h"

#include "user/syscall.h"

#include <algorithm>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>

namespace FeatherOS::Debug
{

namespace
{

// Spawn hands the child this process's descriptors and directory, so they are swapped for the
// call. Only the debugger's own thread spawns, and the others never touch descriptors 0-2.
class SpawnEnvironment
{
public:
    SpawnEnvironment(int input, int output, const std::string& directory)
    {
        if (input >= 0)
        {
            Redirect(STDIN_FILENO, input, 0);
        }
        if (output >= 0)
        {
            Redirect(STDOUT_FILENO, output, 1);
            Redirect(STDERR_FILENO, output, 2);
        }
        if (!directory.empty() && getcwd(previous_, sizeof(previous_)) != nullptr &&
            chdir(directory.c_str()) == 0)
        {
            moved_ = true;
        }
    }
    SpawnEnvironment(const SpawnEnvironment&) = delete;
    SpawnEnvironment& operator=(const SpawnEnvironment&) = delete;
    ~SpawnEnvironment()
    {
        if (moved_ && chdir(previous_) != 0)
        {
            chdir("/");
        }
        for (int index = 0; index < 3; ++index)
        {
            if (saved_[index] >= 0)
            {
                dup2(saved_[index], index);
                close(saved_[index]);
            }
        }
    }

private:
    void Redirect(int target, int source, int slot)
    {
        saved_[slot] = dup(target);
        if (saved_[slot] >= 0)
        {
            fcntl(saved_[slot], F_SETFD, FD_CLOEXEC);
        }
        dup2(source, target);
    }

    int saved_[3] = {-1, -1, -1};
    char previous_[1024] = {};
    bool moved_ = false;
};

} // namespace

bool SystemTracee::Start(const std::string& command_line)
{
    thread_ = 1;
    thread_chosen_ = false;
    {
        SpawnEnvironment environment(input_, output_, directory_);
        process_ = User::Spawn(command_line.c_str(), User::SpawnTraced);
    }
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
    block.thread = thread_;
    return User::Trace(User::TraceRequest::GetRegisters, process_, &block) == 0;
}

bool SystemTracee::SetRegisters(const User::TraceRegisters& registers)
{
    User::TraceBlock block = {};
    block.buffer = reinterpret_cast<uint64_t>(&registers);
    block.thread = thread_;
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
    block.thread = thread_;
    block.address = thread_chosen_ ? User::TraceOnlyThread : 0;
    return User::Trace(User::TraceRequest::Step, process_, &block) == 0;
}

StopEvent SystemTracee::Wait()
{
    if (attached_)
    {
        for (;;)
        {
            User::TraceBlock block = {};
            const uint64_t state = User::Trace(User::TraceRequest::Status, process_, &block);
            if (state == User::TraceStopped)
            {
                thread_ = block.thread;
                thread_chosen_ = false;
                return {StopKind::Trap, block.value};
            }
            if (state == User::TraceGone || state == User::SyscallErrorNotChild)
            {
                process_ = 0;
                attached_ = false;
                return {StopKind::Exited, state == User::TraceGone ? block.value : 0};
            }
            if (state >= User::SyscallErrorBase)
            {
                return {StopKind::Failed, state};
            }
            User::Sleep(5);
        }
    }
    uint64_t status = 0;
    const uint64_t result = User::Wait(process_, &status, User::WaitStopped);
    if (result == User::WaitResultStopped)
    {
        User::TraceBlock block = {};
        if (User::Trace(User::TraceRequest::Status, process_, &block) == User::TraceStopped)
        {
            thread_ = block.thread;
            thread_chosen_ = false;
        }
        return {StopKind::Trap, status};
    }
    if (result == User::WaitResultExited)
    {
        process_ = 0;
        return {StopKind::Exited, status};
    }
    return {StopKind::Failed, result};
}

bool SystemTracee::Attach(uint64_t process)
{
    User::TraceBlock block = {};
    if (User::Trace(User::TraceRequest::Attach, process, &block) != 0)
    {
        return false;
    }
    process_ = process;
    attached_ = true;
    thread_ = 1;
    thread_chosen_ = false;
    const StopEvent event = Wait();
    if (event.kind != StopKind::Trap)
    {
        process_ = 0;
        attached_ = false;
        return false;
    }
    return true;
}

void SystemTracee::Detach()
{
    User::TraceBlock block = {};
    User::Trace(User::TraceRequest::Detach, process_, &block);
    process_ = 0;
    attached_ = false;
}

bool SystemTracee::Threads(std::vector<uint32_t>* threads)
{
    uint32_t ids[User::MaximumThreads];
    User::TraceBlock block = {};
    block.buffer = reinterpret_cast<uint64_t>(ids);
    block.length = User::MaximumThreads;
    const uint64_t count = User::Trace(User::TraceRequest::Threads, process_, &block);
    if (count > User::MaximumThreads)
    {
        return false;
    }
    threads->assign(ids, ids + count);
    return true;
}

bool SystemTracee::SelectThread(uint32_t thread)
{
    std::vector<uint32_t> known;
    if (!Threads(&known) || std::find(known.begin(), known.end(), thread) == known.end())
    {
        return false;
    }
    thread_ = thread;
    thread_chosen_ = true;
    return true;
}

void SystemTracee::Kill()
{
    if (process_ == 0)
    {
        return;
    }
    kill(static_cast<pid_t>(process_), SIGKILL);
    if (!attached_)
    {
        uint64_t status = 0;
        User::Wait(process_, &status, 0);
    }
    process_ = 0;
    attached_ = false;
}

void SystemTracee::Interrupt()
{
    if (const uint64_t process = process_; process != 0)
    {
        kill(static_cast<pid_t>(process), SIGKILL);
    }
}

} // namespace FeatherOS::Debug
