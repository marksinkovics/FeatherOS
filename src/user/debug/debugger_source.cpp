#include "user/debug/debugger.h"

#include <algorithm>
#include <stdio.h>
#include <string.h>

namespace FeatherOS::Debug
{

namespace
{

constexpr int MaximumNextSteps = 50000;
constexpr uint32_t ListLines = 10;

std::string Trimmed(const std::string& text)
{
    const size_t begin = text.find_first_not_of(" \t");
    if (begin == std::string::npos)
    {
        return "";
    }
    return text.substr(begin, text.find_last_not_of(" \t") - begin + 1);
}

bool ParseLineNumber(const std::string& text, uint32_t* line)
{
    if (text.empty() || text.size() > 9 ||
        text.find_first_not_of("0123456789") != std::string::npos)
    {
        return false;
    }
    *line = static_cast<uint32_t>(std::stoul(text));
    return *line != 0;
}

bool SplitFileLine(const std::string& text, std::string* file, uint32_t* line)
{
    const size_t colon = text.rfind(':');
    if (colon == std::string::npos || colon == 0 || text[0] == '*' || text[0] == '$')
    {
        return false;
    }
    *file = Trimmed(text.substr(0, colon));
    return ParseLineNumber(Trimmed(text.substr(colon + 1)), line);
}

} // namespace

bool Debugger::ReadRegister(uint32_t dwarf_register, uint64_t* value)
{
    User::TraceRegisters registers;
    if (!running_ || dwarf_register >= arch_.dwarf_register_count ||
        !tracee_.GetRegisters(&registers))
    {
        return false;
    }
    *value = registers.values[arch_.dwarf_registers[dwarf_register]];
    return true;
}

bool Debugger::NamedRegister(const std::string& name, uint64_t* value)
{
    User::TraceRegisters registers;
    if (!running_ || !tracee_.GetRegisters(&registers))
    {
        return false;
    }
    uint32_t index = NoRegister;
    if (name == "pc")
    {
        index = arch_.pc;
    }
    else if (name == "sp")
    {
        index = arch_.sp;
    }
    else if (name == "fp")
    {
        index = arch_.fp;
    }
    for (uint32_t at = 0; index == NoRegister && at < arch_.register_count; ++at)
    {
        if (name == arch_.names[at])
        {
            index = at;
        }
    }
    if (index == NoRegister)
    {
        return false;
    }
    *value = registers.values[index];
    return true;
}

bool Debugger::FrameScope(Scope* scope)
{
    User::TraceRegisters registers;
    const bool stopped = running_ && tracee_.GetRegisters(&registers);
    const uint64_t pc = stopped ? registers.values[arch_.pc] - base_ : 0;
    *scope = Scope{dwarf_, stopped ? dwarf_->FunctionAt(pc) : nullptr, pc, base_, this};
    return stopped;
}

std::string Debugger::Where(uint64_t pc, bool caller) const
{
    LineInfo info;
    if (dwarf_ == nullptr || pc < base_ + (caller ? 1 : 0) ||
        !dwarf_->LookupLine(pc - base_ - (caller ? 1 : 0), &info) || info.line == 0)
    {
        return "";
    }
    return " at " + DwarfInfo::BaseName(dwarf_->FilePath(info.file)) + ":" +
           std::to_string(info.line);
}

bool Debugger::SourceLines(uint32_t file, const std::vector<std::string>** lines)
{
    auto cached = sources_.find(file);
    if (cached != sources_.end())
    {
        *lines = &cached->second;
        return true;
    }
    if (!source_reader_ || dwarf_ == nullptr)
    {
        return false;
    }
    const std::string path = dwarf_->FilePath(file);
    const std::string name = DwarfInfo::BaseName(path);
    std::vector<std::string> candidates = {path};
    for (const std::string& directory : directories_)
    {
        candidates.push_back(directory);
        candidates.back() += "/" + name;
    }
    candidates.push_back(name);
    std::string text;
    for (const std::string& candidate : candidates)
    {
        if (!candidate.empty() && source_reader_(candidate, &text))
        {
            std::vector<std::string> split;
            size_t begin = 0;
            while (begin < text.size())
            {
                size_t end = text.find('\n', begin);
                end = end == std::string::npos ? text.size() : end;
                size_t length = end - begin;
                if (length > 0 && text[begin + length - 1] == '\r')
                {
                    --length;
                }
                split.push_back(text.substr(begin, length));
                begin = end + 1;
            }
            *lines = &(sources_[file] = std::move(split));
            return true;
        }
    }
    return false;
}

void Debugger::PrintSource(uint64_t pc)
{
    LineInfo info;
    if (dwarf_ == nullptr || pc < base_ || !dwarf_->LookupLine(pc - base_, &info) || info.line == 0)
    {
        return;
    }
    list_file_ = info.file;
    list_next_ = info.line;
    list_center_ = true;
    const std::vector<std::string>* lines = nullptr;
    if (SourceLines(info.file, &lines) && info.line <= lines->size())
    {
        Print(std::to_string(info.line) + "\t" + (*lines)[info.line - 1] + "\n");
    }
}

void Debugger::PrintStop(uint64_t pc)
{
    Print("Stopped at " + Hex(pc) + " " + Describe(pc) + Where(pc, false) + "\n");
    PrintSource(pc);
}

bool Debugger::ParseLineLocation(const std::string& text, LineLocation* location,
                                 std::string* error)
{
    std::string file;
    uint32_t line = 0;
    if (dwarf_ == nullptr || !SplitFileLine(text, &file, &line))
    {
        return false;
    }
    if (!dwarf_->FindLine(file, line, location))
    {
        *error = "No line " + std::to_string(line) + " in file \"" + file + "\".";
        uint32_t first = 0;
        uint32_t last = 0;
        const size_t rows = dwarf_->FileRows(file, &first, &last);
        *error += rows == 0 ? " The debug info has " + std::to_string(dwarf_->RowCount()) +
                                  " line rows and none for that file."
                            : " Code on lines " + std::to_string(first) + " to " +
                                  std::to_string(last) + " (" + std::to_string(rows) + " rows).";
        location->address = 0;
    }
    return true;
}

void Debugger::List(const std::string& argument)
{
    if (dwarf_ == nullptr || !dwarf_->Loaded())
    {
        Print("No line information: the program was not built with -g.\n");
        return;
    }
    const std::string text = Trimmed(argument);
    uint32_t file = list_file_;
    uint32_t first = 0;
    uint32_t line = 0;
    auto around_function = [&](const std::string& name)
    {
        const Function* function = dwarf_->FindFunction(name);
        LineInfo info;
        if (function == nullptr || !dwarf_->LookupLine(function->low, &info))
        {
            return false;
        }
        file = info.file;
        line = info.line;
        return true;
    };
    User::TraceRegisters registers;
    if (text.empty())
    {
        if (list_center_ || list_next_ == 0)
        {
            LineInfo info;
            if (running_ && tracee_.GetRegisters(&registers) &&
                dwarf_->LookupLine(registers.values[arch_.pc] - base_, &info) && info.line != 0)
            {
                file = info.file;
                line = info.line;
            }
            else if (list_next_ != 0)
            {
                line = list_next_;
            }
            else if (!around_function("main"))
            {
                Print("No default source: use list <file:line> or list <function>.\n");
                return;
            }
        }
        else
        {
            first = list_next_;
        }
    }
    else if (ParseLineNumber(text, &line))
    {
        if (file == 0 && list_next_ == 0 && !around_function("main"))
        {
            Print("No default source file.\n");
            return;
        }
        line = std::stoul(text);
    }
    else if (std::string name; SplitFileLine(text, &name, &line))
    {
        LineLocation location;
        if (!dwarf_->FindLine(name, line, &location))
        {
            Print("No line " + std::to_string(line) + " in file \"" + name + "\".\n");
            return;
        }
        file = location.file;
    }
    else if (!around_function(text))
    {
        Print("Function \"" + text + "\" not defined.\n");
        return;
    }
    if (first == 0)
    {
        first = line > 5 ? line - 5 : 1;
    }
    const std::vector<std::string>* lines = nullptr;
    if (!SourceLines(file, &lines))
    {
        Print("Cannot read " + dwarf_->FilePath(file) +
              "; use directory <dir> to name where it is.\n");
        return;
    }
    if (first > lines->size())
    {
        Print("Line number " + std::to_string(first) + " out of range; \"" +
              DwarfInfo::BaseName(dwarf_->FilePath(file)) + "\" has " +
              std::to_string(lines->size()) + " lines.\n");
        return;
    }
    const uint32_t last = std::min<uint32_t>(first + ListLines - 1, lines->size());
    for (uint32_t at = first; at <= last; ++at)
    {
        Print(std::to_string(at) + "\t" + (*lines)[at - 1] + "\n");
    }
    list_file_ = file;
    list_next_ = last + 1;
    list_center_ = false;
}

bool Debugger::DefaultFile(std::string* file) const
{
    *file = DwarfInfo::BaseName(dwarf_->FilePath(list_file_));
    return !file->empty();
}

void Debugger::InfoLine(const std::string& argument)
{
    if (dwarf_ == nullptr || !dwarf_->Loaded())
    {
        Print("No line information: the program was not built with -g.\n");
        return;
    }
    const std::string text = Trimmed(argument);
    LineLocation location = {};
    uint32_t line = 0;
    std::string file;
    User::TraceRegisters registers;
    if (text.empty())
    {
        LineInfo info;
        if (running_ && tracee_.GetRegisters(&registers) &&
            dwarf_->LookupLine(registers.values[arch_.pc] - base_, &info) && info.line != 0)
        {
            location = {info.begin, info.file, info.line};
            line = info.line;
        }
        else
        {
            Print("No line number information available.\n");
            return;
        }
    }
    else if (SplitFileLine(text, &file, &line) ||
             (ParseLineNumber(text, &line) && DefaultFile(&file)))
    {
        if (!dwarf_->FindLine(file, line, &location))
        {
            Print("Line " + std::to_string(line) + " of \"" + file + "\" is out of range.\n");
            return;
        }
    }
    else
    {
        const Function* function = dwarf_->FindFunction(text);
        LineInfo info;
        if (function == nullptr || !dwarf_->LookupLine(function->low, &info))
        {
            Print("Function \"" + text + "\" not defined.\n");
            return;
        }
        location = {info.begin, info.file, info.line};
        line = info.line;
    }
    LineInfo info;
    dwarf_->LookupLine(location.address, &info);
    const std::string name = DwarfInfo::BaseName(dwarf_->FilePath(location.file));
    const uint64_t start = base_ + location.address;
    const std::string start_text = Hex(start) + " " + Describe(start);
    if (location.line != line)
    {
        Print("Line " + std::to_string(line) + " of \"" + name + "\" is at address " + start_text +
              " but contains no code.\n");
        return;
    }
    Print("Line " + std::to_string(line) + " of \"" + name + "\" starts at address " + start_text +
          " and ends at " + Hex(base_ + info.end) + " " + Describe(base_ + info.end) + ".\n");
}

void Debugger::InfoVariables(bool parameters)
{
    Scope scope;
    if (!FrameScope(&scope))
    {
        Print("No frame: the program is not stopped.\n");
        return;
    }
    if (scope.function == nullptr)
    {
        Print("No symbol table info available.\n");
        return;
    }
    bool any = false;
    for (const Variable& variable : dwarf_->Variables(*scope.function, scope.pc))
    {
        if (variable.parameter != parameters)
        {
            continue;
        }
        any = true;
        Value value;
        std::string error;
        if (ReadVariable(scope, variable, &value, &error))
        {
            Print(variable.name + " = " + FormatValue(scope, value, 0, false) + "\n");
        }
        else
        {
            Print(variable.name + " = <" + error + ">\n");
        }
    }
    if (!any)
    {
        Print(parameters ? "No arguments.\n" : "No locals.\n");
    }
}

void Debugger::PrintExpression(const std::string& format, const std::string& expression)
{
    if (dwarf_ == nullptr)
    {
        Print("No symbol table is loaded.\n");
        return;
    }
    Scope scope;
    FrameScope(&scope);
    Value value;
    std::string error;
    if (!Evaluate(expression, scope, &value, &error))
    {
        Print(error + "\n");
        return;
    }
    const char letter = format.empty() ? 0 : format.back();
    Print("$" + std::to_string(++history_) + " = " +
          FormatValue(scope, value, letter == 'x' || letter == 'd' ? letter : 0, true) + "\n");
}

std::string Debugger::Position(uint64_t pc)
{
    return "pc=" + Hex(pc) + " " + Describe(pc) + Where(pc, false);
}

void Debugger::Next(bool into)
{
    User::TraceRegisters registers;
    if (!running_ || !tracee_.GetRegisters(&registers))
    {
        Print("The program is not being run.\n");
        return;
    }
    uint64_t pc = registers.values[arch_.pc];
    LineInfo range;
    if (dwarf_ == nullptr || pc < base_ || !dwarf_->LineRange(pc - base_, &range) ||
        range.line == 0)
    {
        Print("No line information here; use stepi.\n");
        return;
    }
    const Function* function = dwarf_->FunctionAt(pc - base_);
    uint64_t begin = base_ + range.begin;
    uint64_t end = base_ + range.end;
    uint32_t line = range.line;
    bool entering = false;
    quiet_ = true;
    Trace(std::string(into ? "step into" : "step over") + " from " + Position(pc) + " line " +
          std::to_string(line) + " range " + Hex(begin) + "-" + Hex(end));
    [&]
    {
        for (int steps = 0; steps < MaximumNextSteps; ++steps)
        {
            const uint64_t before = pc;
            if (!Resume(true) || !tracee_.GetRegisters(&registers))
            {
                return;
            }
            pc = registers.values[arch_.pc];
            Trace("single-step to " + Position(pc) +
                  (stopped_breakpoint_ != 0 ? " (breakpoint)" : ""));
            if (stopped_breakpoint_ != 0)
            {
                return;
            }
            const bool inside = function != nullptr && pc >= base_ + function->low &&
                                pc < base_ + function->high && pc != base_ + function->low;
            const Function* entered =
                into && !inside && pc >= base_ ? dwarf_->FunctionAt(pc - base_) : nullptr;
            if (entered != nullptr && dwarf_->LineRange(pc - base_, &range) && range.line != 0)
            {
                // Run through the prologue's line to the first line of the body.
                function = entered;
                entering = true;
                begin = base_ + range.begin;
                end = base_ + range.end;
                line = range.line;
                continue;
            }
            if (!inside)
            {
                uint64_t ret = 0;
                if (arch_.link != NoRegister)
                {
                    ret = registers.values[arch_.link];
                }
                else if (!ReadMemory(registers.values[arch_.sp], &ret, sizeof(ret)))
                {
                    ret = 0;
                }
                if (ret > before && ret <= before + 16)
                {
                    const uint64_t call_sp = registers.values[arch_.sp];
                    Trace("call: run to return address " + Hex(ret) + " (temporary breakpoint)");
                    std::string error;
                    if (AddBreakpoint(Hex(ret), true, &error) == 0)
                    {
                        Print(error + "\n");
                        return;
                    }
                    bool returned = false;
                    while (!returned)
                    {
                        if (!Resume(false) || !tracee_.GetRegisters(&registers))
                        {
                            return;
                        }
                        pc = registers.values[arch_.pc];
                        Trace("stopped at " + Position(pc) +
                              " sp=" + Hex(registers.values[arch_.sp]));
                        if (pc != ret || stopped_breakpoint_ != 0)
                        {
                            DeleteBreakpoint(0);
                            return;
                        }
                        returned = registers.values[arch_.sp] >= call_sp;
                    }
                    DeleteBreakpoint(0);
                }
                else
                {
                    Trace("left the function, no call recognised: return address " + Hex(ret));
                }
            }
            LineInfo here;
            // A new function stops where its body starts, also when the whole function is one
            // line.
            if (entering && pc >= base_ && dwarf_->LookupLine(pc - base_, &here) &&
                here.prologue_end && here.begin == pc - base_)
            {
                Trace("body of " + Position(pc));
                PrintStop(pc);
                return;
            }
            if (pc >= begin && pc < end)
            {
                continue;
            }
            if (pc < base_ || !dwarf_->LookupLine(pc - base_, &here) || here.line == 0)
            {
                // Compiler-generated code (line 0, e.g. between two calls of a statement) belongs
                // to the line being stepped; only leaving the function ends the stepping.
                if (function != nullptr && pc >= base_ + function->low &&
                    pc < base_ + function->high)
                {
                    Trace("line 0 at " + Position(pc) + ": still in the line");
                    continue;
                }
                quiet_ = false;
                Trace("no line information at " + Position(pc) + ": continuing");
                Resume(false);
                return;
            }
            const Function* current = dwarf_->FunctionAt(pc - base_);
            if (current != function ||
                (here.begin == pc - base_ && here.statement && here.line != line))
            {
                Trace("new line " + std::to_string(here.line) + " at " + Position(pc));
                PrintStop(pc);
                return;
            }
            dwarf_->LineRange(pc - base_, &range);
            begin = base_ + range.begin;
            end = base_ + range.end;
            line = range.line;
        }
        Print("next: gave up after " + std::to_string(MaximumNextSteps) + " steps.\n");
    }();
    quiet_ = false;
}

bool Debugger::Start()
{
    return Run();
}

bool Debugger::ContinueProgram()
{
    return Resume(false);
}

void Debugger::StepOver()
{
    Next(false);
}

void Debugger::StepInto()
{
    Next(true);
}

void Debugger::FinishFrame()
{
    if (running_)
    {
        Finish();
    }
}

void Debugger::Kill()
{
    if (attached_)
    {
        Detach();
    }
    else if (running_)
    {
        tracee_.Kill();
        running_ = false;
        for (Breakpoint& breakpoint : breakpoints_)
        {
            breakpoint.inserted = false;
        }
    }
}

int Debugger::AddLineBreakpoint(const std::string& file, uint32_t line, std::string* error)
{
    return AddBreakpoint(file + ":" + std::to_string(line), false, error);
}

bool Debugger::RunToLine(const std::string& file, uint32_t line, std::string* error)
{
    LineLocation location;
    if (!running_ || dwarf_ == nullptr || !dwarf_->FindLine(file, line, &location))
    {
        *error = "No code at " + file + ":" + std::to_string(line) + ".";
        return false;
    }
    Breakpoint breakpoint = {};
    breakpoint.address = location.address;
    breakpoint.relative = true;
    breakpoint.temporary = true;
    if (InsertNew(breakpoint, true, error) == 0)
    {
        return false;
    }
    Resume(false);
    while (DeleteBreakpoint(0))
    {
    }
    return true;
}

std::vector<FrameInfo> Debugger::Frames()
{
    std::vector<uint64_t> pointers;
    const std::vector<uint64_t> pcs = Backtrace(&pointers);
    std::vector<FrameInfo> frames;
    for (size_t index = 0; index < pcs.size(); ++index)
    {
        FrameInfo frame = {pcs[index], pointers[index], "", "", 0};
        // A caller's return address can already belong to the next line.
        const uint64_t look = pcs[index] - (index > 0 ? 1 : 0);
        if (dwarf_ != nullptr && look >= base_)
        {
            if (const Function* function = dwarf_->FunctionAt(look - base_))
            {
                frame.function = function->name;
            }
            LineInfo info;
            if (dwarf_->LookupLine(look - base_, &info) && info.line != 0)
            {
                frame.file = dwarf_->FilePath(info.file);
                frame.line = info.line;
            }
        }
        if (frame.function.empty() && look >= base_)
        {
            if (const Symbol* symbol = symbols_.Lookup(look - base_))
            {
                frame.function = symbol->name;
            }
        }
        frames.push_back(std::move(frame));
    }
    return frames;
}

std::vector<VariableInfo> Debugger::Variables(size_t frame)
{
    std::vector<VariableInfo> rows;
    const std::vector<FrameInfo> frames = Frames();
    if (dwarf_ == nullptr || frame >= frames.size())
    {
        return rows;
    }
    // An outer frame is read through its frame pointer; the registers are the innermost
    // frame's.
    class OuterFrame : public EvalContext
    {
    public:
        OuterFrame(Debugger& debugger, uint64_t frame_pointer)
            : debugger_(debugger), frame_pointer_(frame_pointer)
        {
        }
        bool ReadMemory(uint64_t address, void* buffer, size_t length) override
        {
            return debugger_.ReadMemory(address, buffer, length);
        }
        bool ReadRegister(uint32_t number, uint64_t* value) override
        {
            if (number < debugger_.arch_.dwarf_register_count &&
                (debugger_.arch_.dwarf_registers[number] == debugger_.arch_.fp ||
                 debugger_.arch_.dwarf_registers[number] == debugger_.arch_.sp))
            {
                *value = frame_pointer_;
                return true;
            }
            return debugger_.ReadRegister(number, value);
        }
        bool NamedRegister(const std::string& name, uint64_t* value) override
        {
            return debugger_.NamedRegister(name, value);
        }
        std::string Describe(uint64_t address) const override
        {
            return debugger_.Describe(address);
        }

    private:
        Debugger& debugger_;
        uint64_t frame_pointer_;
    };
    OuterFrame outer(*this, frames[frame].frame_pointer);
    const uint64_t pc = frames[frame].pc - base_ - (frame > 0 ? 1 : 0);
    const Scope scope{dwarf_, dwarf_->FunctionAt(pc), pc, base_,
                      frame > 0 ? static_cast<EvalContext*>(&outer) : this};
    if (scope.function == nullptr)
    {
        return rows;
    }
    for (const Variable& variable : dwarf_->Variables(*scope.function, pc))
    {
        VariableInfo row = {variable.name, TypeName(*dwarf_, variable.type), "",
                            variable.parameter};
        Value value;
        std::string error;
        if (ReadVariable(scope, variable, &value, &error))
        {
            row.value = FormatValue(scope, value, 0, false);
        }
        else
        {
            row.value = !error.empty() && error[0] == '<' ? error : "<" + error + ">";
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

std::vector<RegisterInfo> Debugger::RegisterValues()
{
    std::vector<RegisterInfo> rows;
    User::TraceRegisters registers;
    if (!running_ || !tracee_.GetRegisters(&registers))
    {
        return rows;
    }
    for (uint32_t index = 0; index < arch_.register_count; ++index)
    {
        rows.push_back({arch_.names[index], registers.values[index]});
    }
    return rows;
}

} // namespace FeatherOS::Debug
