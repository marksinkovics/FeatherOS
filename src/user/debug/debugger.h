#ifndef FEATHEROS_USER_DEBUG_DEBUGGER_H
#define FEATHEROS_USER_DEBUG_DEBUGGER_H

#include "user/debug/elf_symbols.h"
#include "user/debug/tracee.h"

#include <functional>
#include <stdint.h>
#include <string>
#include <vector>

namespace FeatherOS::Debug
{

constexpr size_t MaximumBacktraceFrames = 32;

struct Breakpoint
{
    int id;
    // A symbol's address is link-time (relative to the image base); a number the user typed is
    // an address in the running program.
    uint64_t address;
    bool relative;
    std::string label;
    bool inserted;
    uint8_t saved[4];
    uint64_t hits;
    bool temporary;
};

class Debugger
{
public:
    using Output = std::function<void(const std::string&)>;

    Debugger(Tracee& tracee, const ArchInfo& arch, const SymbolTable& symbols, Output output);

    // Returns false when the user asked to quit.
    bool Execute(const std::string& line);

    void SetCommandLine(const std::string& command_line)
    {
        command_line_ = command_line;
    }
    bool Running() const
    {
        return running_;
    }
    uint64_t Base() const
    {
        return base_;
    }
    const std::vector<Breakpoint>& Breakpoints() const
    {
        return breakpoints_;
    }

    // The frames of the stopped program: program counters, innermost first.
    std::vector<uint64_t> Backtrace();
    // Reads what the program sees: the breakpoint instructions inserted in its text are hidden.
    bool ReadMemory(uint64_t address, void* buffer, size_t length);
    // The text of "name+offset" for a runtime address, or empty.
    std::string Describe(uint64_t address) const;

private:
    bool Run();
    bool Resume(bool single);
    void Report(const StopEvent& event, bool single);
    bool ParseAddress(const std::string& text, uint64_t* address, std::string* error);
    int AddBreakpoint(const std::string& location, bool temporary, std::string* error);
    bool DeleteBreakpoint(int id);
    bool Insert(Breakpoint* breakpoint);
    bool Remove(Breakpoint* breakpoint);
    Breakpoint* InsertedAt(uint64_t address);
    uint64_t Runtime(const Breakpoint& breakpoint) const;
    void Finish();
    void Examine(const std::string& spec, const std::string& expression);
    void PrintRegisters();
    void PrintBacktrace();
    void PrintBreakpoints();
    void Print(const std::string& text)
    {
        output_(text);
    }

    Tracee& tracee_;
    const ArchInfo& arch_;
    const SymbolTable& symbols_;
    Output output_;
    std::string command_line_;
    std::vector<Breakpoint> breakpoints_;
    int next_id_ = 1;
    bool running_ = false;
    uint64_t base_ = 0;
    // The last stop was a trap the debugger did not set; it is skipped on resuming.
    bool foreign_trap_ = false;
    int stopped_breakpoint_ = 0;
};

std::string Hex(uint64_t value);

} // namespace FeatherOS::Debug

#endif
