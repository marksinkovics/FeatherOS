#ifndef FEATHEROS_USER_EDITOR_DEBUG_BACKEND_H
#define FEATHEROS_USER_EDITOR_DEBUG_BACKEND_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::Editor
{

struct DebugFrame
{
    std::string function;
    // As the debug information names it; empty without line information.
    std::string file;
    // 1-based, 0 when unknown.
    size_t line = 0;
    uint64_t pc = 0;
};

struct DebugVariable
{
    std::string name;
    std::string type;
    std::string value;
    bool parameter = false;
    // The value has members, elements or a pointee that Children lists.
    bool expandable = false;
};

// A watch expression or one member of an expanded value; `expression` evaluates to it.
struct DebugValue
{
    std::string name;
    std::string expression;
    std::string type;
    std::string value;
    bool ok = true;
    bool expandable = false;
};

struct DebugRegister
{
    std::string name;
    uint64_t value = 0;
};

enum class DebugStop
{
    Breakpoint,
    Step,
    Signal,
    Exited,
    Signaled,
    Crashed,
    // The program could not be started or was lost.
    Lost,
};

struct DebugEvent
{
    DebugStop kind = DebugStop::Lost;
    // The exit status for Exited, the signal for Signaled.
    uint64_t value = 0;

    bool Alive() const
    {
        return kind == DebugStop::Breakpoint || kind == DebugStop::Step ||
               kind == DebugStop::Signal;
    }
};

// What a debug session needs of a debugger and its program. All calls but Interrupt,
// WriteInput and TakeOutput are made from the session's worker thread; the blocking ones return
// at the next stop. SystemDebugBackend implements it over the Debugger library; tests use a
// model.
class DebugBackend
{
public:
    virtual ~DebugBackend() = default;
    // Starts the program stopped before its first instruction.
    virtual bool Launch(std::string* error) = 0;
    // 1-based line. Applies at once while the program is stopped, and to the next Run otherwise.
    virtual bool SetBreakpoint(const std::string& file, size_t line, std::string* error) = 0;
    virtual void ClearBreakpoint(const std::string& file, size_t line) = 0;
    virtual DebugEvent Run() = 0;
    virtual DebugEvent Continue() = 0;
    virtual DebugEvent StepOver() = 0;
    virtual DebugEvent StepInto() = 0;
    virtual DebugEvent Finish() = 0;
    virtual DebugEvent RunTo(const std::string& file, size_t line, std::string* error) = 0;
    virtual std::vector<DebugFrame> Frames() = 0;
    virtual std::vector<DebugVariable> Variables(size_t frame) = 0;
    virtual std::vector<DebugRegister> Registers() = 0;
    // Expressions are evaluated in the frame (0 is the innermost) of the stopped program.
    virtual DebugValue Evaluate(size_t /*frame*/, const std::string& expression)
    {
        return {expression, expression, "", "<not supported>", false, false};
    }
    // `limit` members, elements or the pointee from `first`; `*total` is how many there are.
    virtual std::vector<DebugValue> Children(size_t /*frame*/, const std::string& /*expression*/,
                                             size_t /*first*/, size_t /*limit*/, size_t* total)
    {
        *total = 0;
        return {};
    }
    // Where a name is declared; the line is 1-based.
    virtual bool Definition(size_t /*frame*/, const std::string& /*name*/, std::string* /*file*/,
                            size_t* /*line*/)
    {
        return false;
    }
    virtual void Kill() = 0;
    // Thread-safe: ends the program so a blocked call returns.
    virtual void Interrupt() = 0;
    // Thread-safe; false when the program takes no input.
    virtual bool WriteInput(const std::string& text) = 0;
    // Thread-safe; what the program wrote since the last call.
    virtual std::string TakeOutput() = 0;
    // The debugger's own words since the last call (not the program's).
    virtual std::string TakeMessages() = 0;
};

} // namespace FeatherOS::Editor

#endif
