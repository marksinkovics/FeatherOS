#ifndef FEATHEROS_USER_EDITOR_SYSTEM_DEBUG_BACKEND_H
#define FEATHEROS_USER_EDITOR_SYSTEM_DEBUG_BACKEND_H

#include "../debug/debugger.h"
#include "../debug/system_tracee.h"
#include "../thread_safety.h"
#include "debug_backend.h"

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace FeatherOS::Editor
{

// The Debugger library over the Trace syscall: the program is a traced child of this process,
// with its standard input and output on pipes.
class SystemDebugBackend : public DebugBackend
{
public:
    // argv[0] is the program, relative to `folder` when not absolute; it also becomes the
    // program's working directory.
    SystemDebugBackend(std::vector<std::string> argv, std::string folder);
    ~SystemDebugBackend() override;

    bool Launch(std::string* error) override;
    bool SetBreakpoint(const std::string& file, size_t line, std::string* error) override;
    void ClearBreakpoint(const std::string& file, size_t line) override;
    DebugEvent Run() override;
    DebugEvent Continue() override;
    DebugEvent StepOver() override;
    DebugEvent StepInto() override;
    DebugEvent Finish() override;
    DebugEvent RunTo(const std::string& file, size_t line, std::string* error) override;
    std::vector<DebugFrame> Frames() override;
    std::vector<DebugVariable> Variables(size_t frame) override;
    std::vector<DebugRegister> Registers() override;
    DebugValue Evaluate(size_t frame, const std::string& expression) override;
    std::vector<DebugValue> Children(size_t frame, const std::string& expression, size_t first,
                                     size_t limit, size_t* total) override;
    bool Definition(size_t frame, const std::string& name, std::string* file,
                    size_t* line) override;
    void Kill() override;
    void Interrupt() override;
    bool WriteInput(const std::string& text) override;
    std::string TakeOutput() override;
    std::string TakeMessages() override;

private:
    DebugEvent Event() const;
    void ClosePipes();

    std::vector<std::string> m_argv;
    std::string m_folder;
    std::string m_program;
    Debug::SymbolTable m_symbols;
    Debug::DwarfInfo m_dwarf;
    Debug::SystemTracee m_tracee;
    std::unique_ptr<Debug::Debugger> m_debugger;
    std::map<std::pair<std::string, size_t>, int> m_breakpoints;
    int m_output_read = -1;
    int m_input_write = -1;
    int m_child_input = -1;
    int m_child_output = -1;
    std::mutex m_lock;
    std::string m_messages GUARDED_BY(m_lock);
};

} // namespace FeatherOS::Editor

#endif
