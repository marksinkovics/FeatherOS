#ifndef FEATHEROS_USER_DEBUG_DEBUGGER_H
#define FEATHEROS_USER_DEBUG_DEBUGGER_H

#include "user/debug/dwarf.h"
#include "user/debug/elf_symbols.h"
#include "user/debug/expression.h"
#include "user/debug/tracee.h"

#include <functional>
#include <map>
#include <memory>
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

struct FrameInfo
{
    uint64_t pc;
    // The frame's own frame pointer, which the locals of an outer frame are read through.
    uint64_t frame_pointer;
    std::string function;
    std::string file;
    uint32_t line;
};

struct VariableInfo
{
    std::string name;
    std::string type;
    std::string value;
    bool parameter;
    // The value has members, elements or a pointee to show.
    bool expandable = false;
};

// One row of a watch or of an expanded value. `expression` evaluates to it in its frame.
struct ValueInfo
{
    std::string name;
    std::string expression;
    std::string type;
    std::string value;
    bool ok = true;
    bool expandable = false;
};

struct RegisterInfo
{
    std::string name;
    uint64_t value;
};

enum class StopReason
{
    None,
    Breakpoint,
    Step,
    Signal,
    Exited,
    Signaled,
    Crashed,
    Lost,
};

struct LastStop
{
    StopReason reason = StopReason::None;
    // The exit status for Exited, the signal number for Signaled.
    uint64_t value = 0;
    int breakpoint = 0;
};

class Debugger : private EvalContext
{
public:
    using Output = std::function<void(const std::string&)>;
    // Reads a source file as text; false when it cannot be read.
    using SourceReader = std::function<bool(const std::string& path, std::string* text)>;

    Debugger(Tracee& tracee, const ArchInfo& arch, const SymbolTable& symbols, Output output);

    // Returns false when the user asked to quit.
    bool Execute(const std::string& line);

    // Runs each line of `script` as Execute does, echoing it after the prompt; blank lines and
    // lines starting with '#' are skipped. Returns false when a line quit.
    bool ExecuteScript(const std::string& script);

    void SetDebugInfo(const DwarfInfo* dwarf)
    {
        dwarf_ = dwarf;
    }
    void SetSourceReader(SourceReader reader)
    {
        source_reader_ = std::move(reader);
    }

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

    // The frames of the stopped program: program counters, innermost first. frame_pointers, when
    // given, receives each frame's frame pointer.
    std::vector<uint64_t> Backtrace(std::vector<uint64_t>* frame_pointers = nullptr);

    // Structured access for a front end; the commands above stay the text interface.
    bool Start();
    bool ContinueProgram();
    // Logs every decision of next, step and finish ([step] lines) through the output.
    void SetTrace(bool on)
    {
        trace_ = on;
    }
    void StepOver();
    // Steps to the next source line, into a call that has line information.
    void StepInto();
    void FinishFrame();
    // Runs until `file`:`line` (1-based) or another stop; false when the line has no code.
    bool RunToLine(const std::string& file, uint32_t line, std::string* error);
    // The id of the new breakpoint, 0 with `*error` set.
    int AddLineBreakpoint(const std::string& file, uint32_t line, std::string* error);
    bool RemoveBreakpoint(int id)
    {
        return DeleteBreakpoint(id);
    }
    void Kill();
    bool Attach(uint64_t process);
    void Detach();
    std::vector<FrameInfo> Frames();
    // The arguments and locals visible at the frame's program counter; frame 0 is the innermost.
    std::vector<VariableInfo> Variables(size_t frame);
    std::vector<RegisterInfo> RegisterValues();
    ValueInfo EvaluateExpression(size_t frame, const std::string& expression);
    // The members, elements or pointee of an expression's value, `limit` of them from `first`;
    // `*total` is how many there are.
    std::vector<ValueInfo> Children(size_t frame, const std::string& expression, size_t first,
                                    size_t limit, size_t* total);
    // Where a variable visible in the frame, a global or a function is declared.
    bool Definition(size_t frame, const std::string& name, std::string* file, size_t* line);
    const LastStop& Stop() const
    {
        return last_stop_;
    }
    // Reads what the program sees: the breakpoint instructions inserted in its text are hidden.
    bool ReadMemory(uint64_t address, void* buffer, size_t length) override;
    // The text of "name+offset" for a runtime address, or empty.
    std::string Describe(uint64_t address) const override;

private:
    class OuterFrame;
    bool ScopeAt(size_t frame, Scope* scope, std::unique_ptr<EvalContext>* hold);
    bool Run();
    bool Resume(bool single);
    void Report(const StopEvent& event, bool single);
    bool ParseAddress(const std::string& text, uint64_t* address, std::string* error);
    int AddBreakpoint(const std::string& location, bool temporary, std::string* error);
    int InsertNew(Breakpoint breakpoint, bool temporary, std::string* error);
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
    void InfoThreads();
    void SelectThread(const std::string& argument);

    // Source-level commands and helpers (debugger_source.cpp).
    bool ReadRegister(uint32_t dwarf_register, uint64_t* value) override;
    bool NamedRegister(const std::string& name, uint64_t* value) override;
    bool ParseLineLocation(const std::string& text, LineLocation* location, std::string* error);
    std::string Where(uint64_t pc, bool caller) const;
    void PrintSource(uint64_t pc);
    void PrintStop(uint64_t pc);
    bool SourceLines(uint32_t file, const std::vector<std::string>** lines);
    void List(const std::string& argument);
    bool DefaultFile(std::string* file) const;
    void InfoLine(const std::string& argument);
    void InfoVariables(bool parameters);
    void PrintExpression(const std::string& format, const std::string& expression);
    void Next(bool into = false);
    bool FrameScope(Scope* scope);
    void Print(const std::string& text)
    {
        output_(text);
    }
    void Trace(const std::string& text)
    {
        if (trace_)
        {
            output_("[step] " + text + "\n");
        }
    }
    std::string Position(uint64_t pc);

    Tracee& tracee_;
    const ArchInfo& arch_;
    const SymbolTable& symbols_;
    Output output_;
    std::string command_line_;
    std::vector<Breakpoint> breakpoints_;
    int next_id_ = 1;
    bool running_ = false;
    bool attached_ = false;
    uint64_t base_ = 0;
    // The last stop was a trap the debugger did not set; it is skipped on resuming.
    bool foreign_trap_ = false;
    int stopped_breakpoint_ = 0;
    const DwarfInfo* dwarf_ = nullptr;
    SourceReader source_reader_;
    std::vector<std::string> directories_;
    std::map<uint32_t, std::vector<std::string>> sources_;
    // Suppresses the "Stopped at" line while next steps instruction by instruction.
    bool quiet_ = false;
    bool trace_ = false;
    uint32_t list_file_ = 0;
    uint32_t list_next_ = 0;
    // The next bare list centres on the stop; set at every stop.
    bool list_center_ = false;
    int history_ = 0;
    LastStop last_stop_;
};

std::string Hex(uint64_t value);
// A value text cut to what one row can hold.
std::string ClipValue(const std::string& text);
// Whether a value has members, elements or a pointee to show (children are listed lazily).
bool ExpandableValue(const Scope& scope, const Value& value);

} // namespace FeatherOS::Debug

#endif
