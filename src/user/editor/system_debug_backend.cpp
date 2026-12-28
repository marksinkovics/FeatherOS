#include "system_debug_backend.h"

#include <algorithm>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace FeatherOS::Editor
{

namespace
{

constexpr size_t MaximumProgramBytes = 256U << 20;

bool ReadFile(const std::string& path, std::vector<uint8_t>* contents)
{
    const int file = open(path.c_str(), O_RDONLY);
    if (file < 0)
    {
        return false;
    }
    struct stat info;
    if (fstat(file, &info) == 0 && info.st_size > 0)
    {
        contents->reserve(std::min<size_t>(static_cast<size_t>(info.st_size), MaximumProgramBytes));
    }
    uint8_t chunk[16384];
    ssize_t count;
    while (contents->size() < MaximumProgramBytes && (count = read(file, chunk, sizeof(chunk))) > 0)
    {
        contents->insert(contents->end(), chunk, chunk + count);
    }
    close(file);
    return !contents->empty();
}

// The debug information may name a file relative to the compiler's directory, the editor knows
// it by its full path: try the path and then ever shorter tails of it.
std::vector<std::string> Spellings(const std::string& path)
{
    std::vector<std::string> spellings = {path};
    size_t slash = path.find('/', 1);
    while (slash != std::string::npos && slash + 1 < path.size())
    {
        spellings.push_back(path.substr(slash + 1));
        slash = path.find('/', slash + 1);
    }
    return spellings;
}

} // namespace

SystemDebugBackend::SystemDebugBackend(std::vector<std::string> argv, std::string folder)
    : m_argv(std::move(argv)), m_folder(std::move(folder))
{
}

SystemDebugBackend::~SystemDebugBackend()
{
    if (m_debugger != nullptr)
    {
        m_debugger->Kill();
    }
    ClosePipes();
}

void SystemDebugBackend::ClosePipes()
{
    for (int* descriptor : {&m_output_read, &m_input_write, &m_child_input, &m_child_output})
    {
        if (*descriptor >= 0)
        {
            close(*descriptor);
            *descriptor = -1;
        }
    }
}

bool SystemDebugBackend::Launch(std::string* error)
{
    if (m_argv.empty())
    {
        *error = "nothing to run";
        return false;
    }
    m_program = m_argv[0];
    if (m_program[0] != '/' && !m_folder.empty())
    {
        m_program = m_folder + "/" + m_program;
    }
    std::vector<uint8_t> image;
    if (!ReadFile(m_program, &image))
    {
        *error = "cannot read " + m_program;
        return false;
    }
    if (!m_symbols.Load(image.data(), image.size()))
    {
        std::lock_guard<std::mutex> guard(m_lock);
        m_messages += "No symbols in " + m_program + "\n";
    }
    else if (m_symbols.Dropped() != 0)
    {
        std::lock_guard<std::mutex> guard(m_lock);
        m_messages += "symbols truncated: kept " + std::to_string(m_symbols.Count()) +
                      ", left out " + std::to_string(m_symbols.Dropped()) + " of " + m_program +
                      " (function names in the call stack may be missing)\n";
    }
    const bool has_lines = m_dwarf.Load(std::move(image));
    if (!has_lines)
    {
        std::lock_guard<std::mutex> guard(m_lock);
        m_messages += "no debug info in " + m_program +
                      ": build is Release or lacks -g (CMake: -DCMAKE_BUILD_TYPE=Debug)\n";
    }
    int output[2];
    int input[2];
    if (pipe(output) != 0)
    {
        *error = "no pipe";
        return false;
    }
    if (pipe(input) != 0)
    {
        close(output[0]);
        close(output[1]);
        *error = "no pipe";
        return false;
    }
    m_output_read = output[0];
    m_child_output = output[1];
    m_child_input = input[0];
    m_input_write = input[1];
    for (const int descriptor : {m_output_read, m_child_output, m_child_input, m_input_write})
    {
        fcntl(descriptor, F_SETFD, FD_CLOEXEC);
    }
    fcntl(m_output_read, F_SETFL, fcntl(m_output_read, F_GETFL) | O_NONBLOCK);
    fcntl(m_input_write, F_SETFL, fcntl(m_input_write, F_GETFL) | O_NONBLOCK);
    m_tracee.SetStdio(m_child_input, m_child_output);
    m_tracee.SetDirectory(m_folder);
    m_debugger = std::make_unique<Debug::Debugger>(m_tracee, Debug::NativeArch(), m_symbols,
                                                   [this](const std::string& text)
                                                   {
                                                       std::lock_guard<std::mutex> guard(m_lock);
                                                       m_messages += text;
                                                   });
    m_debugger->SetTrace(true);
    std::string command_line = m_program;
    for (size_t index = 1; index < m_argv.size(); ++index)
    {
        command_line += " " + m_argv[index];
    }
    m_debugger->SetCommandLine(command_line);
    if (has_lines)
    {
        m_debugger->SetDebugInfo(&m_dwarf);
        m_debugger->SetSourceReader(
            [](const std::string& path, std::string* text)
            {
                std::vector<uint8_t> contents;
                if (!ReadFile(path, &contents))
                {
                    return false;
                }
                text->assign(contents.begin(), contents.end());
                return true;
            });
    }
    return true;
}

bool SystemDebugBackend::SetBreakpoint(const std::string& file, size_t line, std::string* error)
{
    if (m_debugger == nullptr || m_breakpoints.count({file, line}) != 0)
    {
        return m_debugger != nullptr;
    }
    std::string last;
    for (const std::string& spelling : Spellings(file))
    {
        std::string failure;
        const int id =
            m_debugger->AddLineBreakpoint(spelling, static_cast<uint32_t>(line), &failure);
        if (id > 0)
        {
            m_breakpoints[{file, line}] = id;
            return true;
        }
        last = failure;
    }
    *error = last.empty() ? "no code on that line" : last;
    return false;
}

void SystemDebugBackend::ClearBreakpoint(const std::string& file, size_t line)
{
    const auto found = m_breakpoints.find({file, line});
    if (m_debugger != nullptr && found != m_breakpoints.end())
    {
        m_debugger->RemoveBreakpoint(found->second);
        m_breakpoints.erase(found);
    }
}

DebugEvent SystemDebugBackend::Event() const
{
    const Debug::LastStop& stop = m_debugger->Stop();
    switch (stop.reason)
    {
    case Debug::StopReason::Breakpoint:
        return {DebugStop::Breakpoint, 0};
    case Debug::StopReason::Step:
        return {DebugStop::Step, 0};
    case Debug::StopReason::Signal:
        return {DebugStop::Signal, 0};
    case Debug::StopReason::Exited:
        return {DebugStop::Exited, stop.value};
    case Debug::StopReason::Signaled:
        return {DebugStop::Signaled, stop.value};
    case Debug::StopReason::Crashed:
        return {DebugStop::Crashed, stop.value};
    default:
        return {DebugStop::Lost, 0};
    }
}

DebugEvent SystemDebugBackend::Run()
{
    m_debugger->Start();
    return Event();
}

DebugEvent SystemDebugBackend::Continue()
{
    m_debugger->ContinueProgram();
    return Event();
}

DebugEvent SystemDebugBackend::StepOver()
{
    m_debugger->StepOver();
    return Event();
}

DebugEvent SystemDebugBackend::StepInto()
{
    m_debugger->StepInto();
    return Event();
}

DebugEvent SystemDebugBackend::Finish()
{
    m_debugger->FinishFrame();
    return Event();
}

DebugEvent SystemDebugBackend::RunTo(const std::string& file, size_t line, std::string* error)
{
    std::string last;
    for (const std::string& spelling : Spellings(file))
    {
        std::string failure;
        if (m_debugger->RunToLine(spelling, static_cast<uint32_t>(line), &failure))
        {
            return Event();
        }
        last = failure;
    }
    *error = last;
    return Event();
}

std::vector<DebugFrame> SystemDebugBackend::Frames()
{
    std::vector<DebugFrame> frames;
    for (const Debug::FrameInfo& info : m_debugger->Frames())
    {
        frames.push_back({info.function, info.file, info.line, info.pc});
    }
    return frames;
}

std::vector<DebugVariable> SystemDebugBackend::Variables(size_t frame)
{
    std::vector<DebugVariable> rows;
    for (const Debug::VariableInfo& info : m_debugger->Variables(frame))
    {
        rows.push_back({info.name, info.type, info.value, info.parameter, info.expandable});
    }
    return rows;
}

std::vector<DebugRegister> SystemDebugBackend::Registers()
{
    std::vector<DebugRegister> rows;
    for (const Debug::RegisterInfo& info : m_debugger->RegisterValues())
    {
        rows.push_back({info.name, info.value});
    }
    return rows;
}

namespace
{

DebugValue Convert(const Debug::ValueInfo& info)
{
    return {info.name, info.expression, info.type, info.value, info.ok, info.expandable};
}

} // namespace

DebugValue SystemDebugBackend::Evaluate(size_t frame, const std::string& expression)
{
    if (m_debugger == nullptr)
    {
        return {expression, expression, "", "<not stopped>", false, false};
    }
    return Convert(m_debugger->EvaluateExpression(frame, expression));
}

std::vector<DebugValue> SystemDebugBackend::Children(size_t frame, const std::string& expression,
                                                     size_t first, size_t limit, size_t* total)
{
    std::vector<DebugValue> rows;
    *total = 0;
    if (m_debugger == nullptr)
    {
        return rows;
    }
    for (const Debug::ValueInfo& info :
         m_debugger->Children(frame, expression, first, limit, total))
    {
        rows.push_back(Convert(info));
    }
    return rows;
}

bool SystemDebugBackend::Definition(size_t frame, const std::string& name, std::string* file,
                                    size_t* line)
{
    return m_debugger != nullptr && m_debugger->Definition(frame, name, file, line);
}

void SystemDebugBackend::Kill()
{
    if (m_debugger != nullptr)
    {
        m_debugger->Kill();
    }
}

void SystemDebugBackend::Interrupt()
{
    m_tracee.Interrupt();
}

bool SystemDebugBackend::WriteInput(const std::string& text)
{
    if (m_input_write < 0)
    {
        return false;
    }
    return write(m_input_write, text.data(), text.size()) == static_cast<ssize_t>(text.size());
}

std::string SystemDebugBackend::TakeOutput()
{
    std::string text;
    if (m_output_read < 0)
    {
        return text;
    }
    char chunk[4096];
    ssize_t count;
    while ((count = read(m_output_read, chunk, sizeof(chunk))) > 0)
    {
        text.append(chunk, static_cast<size_t>(count));
    }
    return text;
}

std::string SystemDebugBackend::TakeMessages()
{
    std::lock_guard<std::mutex> guard(m_lock);
    std::string text = std::move(m_messages);
    m_messages.clear();
    return text;
}

} // namespace FeatherOS::Editor
