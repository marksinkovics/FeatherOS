#include "user/debug/debugger.h"

#include <stdlib.h>

namespace FeatherOS::Debug
{

bool Debugger::Attach(uint64_t process)
{
    if (running_)
    {
        Print("The program is already being run.\n");
        return false;
    }
    if (!tracee_.Attach(process))
    {
        Print("Cannot attach to process " + std::to_string(process) + ".\n");
        return false;
    }
    running_ = true;
    attached_ = true;
    foreign_trap_ = false;
    last_stop_ = {StopReason::Signal, 0, 0};
    base_ = tracee_.ImageBase();
    for (Breakpoint& breakpoint : breakpoints_)
    {
        breakpoint.inserted = false;
        if (!Insert(&breakpoint))
        {
            Print("Cannot insert breakpoint " + std::to_string(breakpoint.id) + ".\n");
        }
    }
    Print("Attached to process " + std::to_string(process) + "\n");
    User::TraceRegisters registers;
    if (tracee_.GetRegisters(&registers))
    {
        const uint64_t pc = registers.values[arch_.pc];
        Print("Stopped at " + Hex(pc) + " " + Describe(pc) + Where(pc, false) + "\n");
        PrintSource(pc);
    }
    return true;
}

void Debugger::Detach()
{
    if (!running_)
    {
        Print("The program is not being run.\n");
        return;
    }
    for (Breakpoint& breakpoint : breakpoints_)
    {
        Remove(&breakpoint);
    }
    User::TraceRegisters registers;
    if (foreign_trap_ && tracee_.GetRegisters(&registers))
    {
        registers.values[arch_.pc] += arch_.breakpoint_size;
        tracee_.SetRegisters(registers);
    }
    tracee_.Detach();
    running_ = false;
    attached_ = false;
    foreign_trap_ = false;
    Print("Detached.\n");
}

void Debugger::InfoThreads()
{
    std::vector<uint32_t> threads;
    if (!running_ || !tracee_.Threads(&threads))
    {
        Print("No threads.\n");
        return;
    }
    const uint32_t selected = tracee_.SelectedThread();
    for (const uint32_t thread : threads)
    {
        std::string line = thread == selected ? "* " : "  ";
        line += std::to_string(thread);
        const uint32_t before = selected;
        User::TraceRegisters registers;
        if (tracee_.SelectThread(thread) && tracee_.GetRegisters(&registers))
        {
            const uint64_t pc = registers.values[arch_.pc];
            line += "  " + Hex(pc) + " " + Describe(pc);
        }
        tracee_.SelectThread(before);
        Print(line + "\n");
    }
}

void Debugger::SelectThread(const std::string& argument)
{
    if (!running_)
    {
        Print("The program is not being run.\n");
        return;
    }
    if (argument.empty())
    {
        Print("Current thread is " + std::to_string(tracee_.SelectedThread()) + ".\n");
        return;
    }
    char* end = nullptr;
    const unsigned long thread = strtoul(argument.c_str(), &end, 10);
    if (end == argument.c_str() || *end != '\0' || !tracee_.SelectThread(thread))
    {
        Print("No thread " + argument + ".\n");
        return;
    }
    Print("Switched to thread " + std::to_string(thread) + ".\n");
    User::TraceRegisters registers;
    if (tracee_.GetRegisters(&registers))
    {
        const uint64_t pc = registers.values[arch_.pc];
        Print(Hex(pc) + " " + Describe(pc) + Where(pc, false) + "\n");
        PrintSource(pc);
    }
}

} // namespace FeatherOS::Debug
