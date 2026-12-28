#include "user/debug/debugger.h"

#include <algorithm>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace FeatherOS::Debug
{

namespace
{

const char* const X86Names[] = {"rax", "rbx", "rcx", "rdx", "rsi", "rdi", "rbp", "rsp", "r8",
                                "r9",  "r10", "r11", "r12", "r13", "r14", "r15", "rip", "rflags"};
const char* const AArch64Names[] = {"x0",  "x1",  "x2",  "x3",  "x4",  "x5",  "x6",    "x7",  "x8",
                                    "x9",  "x10", "x11", "x12", "x13", "x14", "x15",   "x16", "x17",
                                    "x18", "x19", "x20", "x21", "x22", "x23", "x24",   "x25", "x26",
                                    "x27", "x28", "x29", "x30", "sp",  "pc",  "pstate"};

const uint8_t X86DwarfRegisters[] = {0, 3, 2, 1, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
const uint8_t AArch64DwarfRegisters[] = {0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10,
                                         11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21,
                                         22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};

const ArchInfo X86Info = {User::TraceRegisterCountX86_64,
                          User::TraceRip,
                          User::TraceRsp,
                          User::TraceRbp,
                          NoRegister,
                          {0xCC, 0, 0, 0},
                          1,
                          X86Names,
                          X86DwarfRegisters,
                          sizeof(X86DwarfRegisters)};
const ArchInfo AArch64Info = {User::TraceRegisterCountAArch64,
                              User::TraceAArch64Pc,
                              User::TraceAArch64Sp,
                              29,
                              30,
                              {0x00, 0x00, 0x20, 0xD4},
                              4,
                              AArch64Names,
                              AArch64DwarfRegisters,
                              sizeof(AArch64DwarfRegisters)};

constexpr uint64_t PageBytes = 4096;

std::string Trim(const std::string& text)
{
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && (text[begin] == ' ' || text[begin] == '\t'))
    {
        ++begin;
    }
    while (end > begin && (text[end - 1] == ' ' || text[end - 1] == '\t' || text[end - 1] == '\n' ||
                           text[end - 1] == '\r'))
    {
        --end;
    }
    return text.substr(begin, end - begin);
}

bool ParseNumber(const std::string& text, uint64_t* value)
{
    if (text.empty())
    {
        return false;
    }
    char* end = nullptr;
    const unsigned long long parsed = strtoull(text.c_str(), &end, 0);
    if (*end != '\0')
    {
        return false;
    }
    *value = parsed;
    return true;
}

} // namespace

const ArchInfo& ArchX86_64()
{
    return X86Info;
}

const ArchInfo& ArchAArch64()
{
    return AArch64Info;
}

const ArchInfo& NativeArch()
{
#if defined(__x86_64__)
    return X86Info;
#else
    return AArch64Info;
#endif
}

std::string Hex(uint64_t value)
{
    char text[24];
    snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(value));
    return text;
}

Debugger::Debugger(Tracee& tracee, const ArchInfo& arch, const SymbolTable& symbols, Output output)
    : tracee_(tracee), arch_(arch), symbols_(symbols), output_(std::move(output))
{
}

std::string Debugger::Describe(uint64_t address) const
{
    if (address < base_)
    {
        return "";
    }
    const Symbol* symbol = symbols_.Lookup(address - base_);
    if (symbol == nullptr)
    {
        return "";
    }
    const uint64_t offset = address - base_ - symbol->address;
    return offset == 0 ? "<" + symbol->name + ">"
                       : "<" + symbol->name + "+" + std::to_string(offset) + ">";
}

uint64_t Debugger::Runtime(const Breakpoint& breakpoint) const
{
    return breakpoint.relative ? base_ + breakpoint.address : breakpoint.address;
}

Breakpoint* Debugger::InsertedAt(uint64_t address)
{
    for (Breakpoint& breakpoint : breakpoints_)
    {
        if (breakpoint.inserted && Runtime(breakpoint) == address)
        {
            return &breakpoint;
        }
    }
    return nullptr;
}

bool Debugger::Insert(Breakpoint* breakpoint)
{
    const uint64_t address = Runtime(*breakpoint);
    if (breakpoint->inserted)
    {
        return true;
    }
    if (!tracee_.ReadMemory(address, breakpoint->saved, arch_.breakpoint_size) ||
        !tracee_.WriteMemory(address, arch_.breakpoint, arch_.breakpoint_size, true))
    {
        return false;
    }
    breakpoint->inserted = true;
    return true;
}

bool Debugger::Remove(Breakpoint* breakpoint)
{
    if (!breakpoint->inserted)
    {
        return true;
    }
    breakpoint->inserted = false;
    return tracee_.WriteMemory(Runtime(*breakpoint), breakpoint->saved, arch_.breakpoint_size,
                               true);
}

bool Debugger::ReadMemory(uint64_t address, void* buffer, size_t length)
{
    auto* bytes = static_cast<uint8_t*>(buffer);
    for (size_t done = 0; done < length; done += PageBytes)
    {
        const size_t count = std::min<size_t>(PageBytes, length - done);
        if (!tracee_.ReadMemory(address + done, bytes + done, count))
        {
            return false;
        }
    }
    for (const Breakpoint& breakpoint : breakpoints_)
    {
        const uint64_t at = Runtime(breakpoint);
        for (size_t index = 0; breakpoint.inserted && index < arch_.breakpoint_size; ++index)
        {
            if (at + index >= address && at + index - address < length)
            {
                bytes[at + index - address] = breakpoint.saved[index];
            }
        }
    }
    return true;
}

bool Debugger::ParseAddress(const std::string& input, uint64_t* address, std::string* error)
{
    std::string text = Trim(input);
    if (!text.empty() && text[0] == '*')
    {
        text = Trim(text.substr(1));
    }
    const size_t sign = text.find_first_of("+-", 1);
    const std::string term = Trim(sign == std::string::npos ? text : text.substr(0, sign));
    uint64_t offset = 0;
    if (sign != std::string::npos && !ParseNumber(Trim(text.substr(sign + 1)), &offset))
    {
        *error = "Bad offset in \"" + text + "\".";
        return false;
    }
    uint64_t value = 0;
    if (!term.empty() && term[0] == '$')
    {
        const std::string name = term.substr(1);
        uint32_t index = NoRegister;
        for (uint32_t candidate = 0; candidate < arch_.register_count; ++candidate)
        {
            if (name == arch_.names[candidate])
            {
                index = candidate;
            }
        }
        index = name == "pc" ? arch_.pc : name == "sp" ? arch_.sp : name == "fp" ? arch_.fp : index;
        User::TraceRegisters registers;
        if (index == NoRegister)
        {
            *error = "Unknown register \"" + term + "\".";
            return false;
        }
        if (!running_ || !tracee_.GetRegisters(&registers))
        {
            *error = "No registers: the program is not stopped.";
            return false;
        }
        value = registers.values[index];
    }
    else if (const Symbol* symbol = symbols_.Find(term); symbol != nullptr)
    {
        value = base_ + symbol->address;
    }
    else if (!ParseNumber(term, &value))
    {
        *error = "No symbol \"" + term + "\" in the program.";
        return false;
    }
    *address = sign != std::string::npos && text[sign] == '-' ? value - offset : value + offset;
    return true;
}

int Debugger::AddBreakpoint(const std::string& location, bool temporary, std::string* error)
{
    std::string text = Trim(location);
    Breakpoint breakpoint = {};
    breakpoint.id = temporary ? 0 : next_id_;
    breakpoint.temporary = temporary;
    if (LineLocation line; !temporary && ParseLineLocation(text, &line, error))
    {
        if (!error->empty())
        {
            return 0;
        }
        breakpoint.address = line.address;
        breakpoint.relative = true;
        breakpoint.label = Describe(base_ + line.address) + Where(base_ + line.address, false);
        return InsertNew(breakpoint, false, error);
    }
    const size_t sign = text.find_first_of("+-", 1);
    const Symbol* symbol = symbols_.Find(sign == std::string::npos ? text : text.substr(0, sign));
    if (symbol != nullptr && text[0] != '*' && text[0] != '$')
    {
        uint64_t absolute;
        const uint64_t saved_base = base_;
        base_ = 0;
        const bool parsed = ParseAddress(text, &absolute, error);
        base_ = saved_base;
        if (!parsed)
        {
            return 0;
        }
        breakpoint.address = absolute;
        breakpoint.relative = true;
        breakpoint.label = Describe(base_ + absolute);
    }
    else
    {
        if (!ParseAddress(text, &breakpoint.address, error))
        {
            return 0;
        }
        breakpoint.relative = false;
        breakpoint.label = Describe(breakpoint.address);
    }
    return InsertNew(breakpoint, temporary, error);
}

int Debugger::InsertNew(Breakpoint breakpoint, bool temporary, std::string* error)
{
    if (running_ && !Insert(&breakpoint))
    {
        *error = "Cannot insert a breakpoint at " + Hex(Runtime(breakpoint)) + ".";
        return 0;
    }
    breakpoints_.push_back(breakpoint);
    if (!temporary)
    {
        ++next_id_;
    }
    return temporary ? -1 : breakpoint.id;
}

bool Debugger::DeleteBreakpoint(int id)
{
    for (auto at = breakpoints_.begin(); at != breakpoints_.end(); ++at)
    {
        if (at->id == id)
        {
            if (running_)
            {
                Remove(&*at);
            }
            breakpoints_.erase(at);
            return true;
        }
    }
    return false;
}

std::vector<uint64_t> Debugger::Backtrace(std::vector<uint64_t>* frame_pointers)
{
    std::vector<uint64_t> frames;
    std::vector<uint64_t> pointers;
    User::TraceRegisters registers;
    if (!running_ || !tracee_.GetRegisters(&registers))
    {
        return frames;
    }
    const uint64_t pc = registers.values[arch_.pc];
    const uint64_t stack = registers.values[arch_.sp];
    uint64_t frame = registers.values[arch_.fp];
    frames.push_back(pc);
    pointers.push_back(frame);
    const Symbol* symbol = pc >= base_ ? symbols_.Lookup(pc - base_) : nullptr;
    const uint64_t offset = symbol != nullptr ? pc - base_ - symbol->address : 0;
    uint64_t pending = 0;
    bool have_pending = false;
    if (symbol != nullptr && arch_.link != NoRegister && offset == 0)
    {
        pending = registers.values[arch_.link];
        have_pending = true;
    }
    else if (symbol != nullptr && arch_.link != NoRegister)
    {
        // A function that never saves x29/x30 in its first instructions is a leaf: x30 holds the
        // return address throughout. After a pre-index stp x29, x30, [sp, #-n]! the address is
        // at [sp, #8] while x29 still belongs to the caller.
        uint32_t code[4] = {};
        if (ReadMemory(base_ + symbol->address, code, sizeof(code)))
        {
            bool saves = false;
            for (const uint32_t word : code)
            {
                saves =
                    saves || (word & 0xFFC07FFF) == 0xA9007BFD || (word & 0xFFC07FFF) == 0xA9807BFD;
            }
            if (!saves)
            {
                pending = registers.values[arch_.link];
                have_pending = true;
            }
            else if (offset == 4 && (code[0] & 0xFFC07FFF) == 0xA9807BFD)
            {
                have_pending = ReadMemory(stack + 8, &pending, sizeof(pending));
            }
        }
    }
    else if (symbol != nullptr && arch_.link == NoRegister)
    {
        // push rbp; mov rbp, rsp, optionally behind endbr64: until the mov has run, rbp is still
        // the caller's.
        uint8_t code[8] = {};
        const uint64_t start = base_ + symbol->address;
        const size_t skip =
            ReadMemory(start, code, sizeof(code)) && memcmp(code, "\xf3\x0f\x1e\xfa", 4) == 0 ? 4
                                                                                              : 0;
        if (ReadMemory(start + skip, code, 4) && memcmp(code, "\x55\x48\x89\xe5", 4) == 0 &&
            offset <= skip + 3)
        {
            const uint64_t slot = offset <= skip ? stack : stack + 8;
            have_pending = ReadMemory(slot, &pending, sizeof(pending));
        }
    }
    if (have_pending && pending != 0)
    {
        frames.push_back(pending);
        pointers.push_back(frame);
    }
    while (frames.size() < MaximumBacktraceFrames && frame != 0 && (frame & 7) == 0)
    {
        uint64_t pair[2];
        if (!ReadMemory(frame, pair, sizeof(pair)) || pair[1] == 0)
        {
            break;
        }
        frames.push_back(pair[1]);
        pointers.push_back(pair[0]);
        if (pair[0] <= frame)
        {
            break;
        }
        frame = pair[0];
    }
    if (frame_pointers != nullptr)
    {
        *frame_pointers = std::move(pointers);
    }
    return frames;
}

void Debugger::Report(const StopEvent& event, bool single)
{
    if (event.kind != StopKind::Trap)
    {
        running_ = false;
        attached_ = false;
        for (Breakpoint& breakpoint : breakpoints_)
        {
            breakpoint.inserted = false;
        }
        last_stop_ = {StopReason::Lost, event.value, 0};
        if (event.kind == StopKind::Failed)
        {
            Print("Lost the program (error " + Hex(event.value) + ").\n");
        }
        else if (User::IsSignalExit(event.value))
        {
            last_stop_ = {StopReason::Signaled, event.value - User::ExitStatusSignalBase, 0};
            Print("Program terminated by signal " +
                  std::to_string(event.value - User::ExitStatusSignalBase) + ".\n");
        }
        else if (event.value == User::ExitStatusFault ||
                 event.value == User::ExitStatusKernelAccessFault)
        {
            last_stop_ = {StopReason::Crashed, event.value, 0};
            Print("Program crashed (CPU fault).\n");
        }
        else
        {
            last_stop_ = {StopReason::Exited, event.value, 0};
            Print("Program exited with status " + std::to_string(event.value) + ".\n");
        }
        return;
    }
    User::TraceRegisters registers;
    last_stop_ = {StopReason::Step, 0, 0};
    if (!tracee_.GetRegisters(&registers))
    {
        Print("Program stopped; registers unavailable.\n");
        return;
    }
    const uint64_t pc = registers.values[arch_.pc];
    const std::string where = Hex(pc) + " " + Describe(pc) + Where(pc, false);
    Breakpoint* hit = InsertedAt(pc);
    foreign_trap_ = false;
    if (hit != nullptr)
    {
        ++hit->hits;
        stopped_breakpoint_ = hit->id;
        if (!hit->temporary)
        {
            last_stop_ = {StopReason::Breakpoint, 0, hit->id};
        }
        if (!hit->temporary)
        {
            Print("Breakpoint " + std::to_string(hit->id) + ", " + where + "\n");
            PrintSource(pc);
        }
    }
    else if (single)
    {
        if (!quiet_)
        {
            Print("Stopped at " + where + "\n");
            PrintSource(pc);
        }
    }
    else
    {
        foreign_trap_ = true;
        last_stop_ = {StopReason::Signal, 0, 0};
        Print("Program received SIGTRAP at " + where + "\n");
        PrintSource(pc);
    }
}

bool Debugger::Resume(bool single)
{
    if (!running_)
    {
        Print("The program is not being run.\n");
        return false;
    }
    stopped_breakpoint_ = 0;
    User::TraceRegisters registers;
    if (tracee_.GetRegisters(&registers))
    {
        if (foreign_trap_)
        {
            registers.values[arch_.pc] += arch_.breakpoint_size;
            tracee_.SetRegisters(registers);
            foreign_trap_ = false;
        }
        Breakpoint* at = InsertedAt(registers.values[arch_.pc]);
        if (at != nullptr)
        {
            Remove(at);
            const StopEvent stepped =
                tracee_.Step() ? tracee_.Wait() : StopEvent{StopKind::Failed, 0};
            if (stepped.kind == StopKind::Trap)
            {
                Insert(at);
            }
            if (single || stepped.kind != StopKind::Trap)
            {
                Report(stepped, true);
                return running_;
            }
            User::TraceRegisters after;
            if (tracee_.GetRegisters(&after) && InsertedAt(after.values[arch_.pc]) != nullptr)
            {
                Report(stepped, false);
                return true;
            }
        }
    }
    if (!(single ? tracee_.Step() : tracee_.Continue()))
    {
        Print(single ? "Cannot step yet: the program has not run; use continue.\n"
                     : "Cannot continue the program.\n");
        return false;
    }
    Report(tracee_.Wait(), single);
    return running_;
}

bool Debugger::Run()
{
    if (running_)
    {
        Print("The program is already being run.\n");
        return false;
    }
    if (!tracee_.Start(command_line_))
    {
        Print("Cannot start \"" + command_line_ + "\".\n");
        return false;
    }
    running_ = true;
    foreign_trap_ = false;
    last_stop_ = {};
    base_ = tracee_.ImageBase();
    for (Breakpoint& breakpoint : breakpoints_)
    {
        breakpoint.inserted = false;
        if (!Insert(&breakpoint))
        {
            Print("Cannot insert breakpoint " + std::to_string(breakpoint.id) + ".\n");
        }
    }
    Print("Starting program: " + command_line_ + "\n");
    return Resume(false);
}

void Debugger::Finish()
{
    const std::vector<uint64_t> frames = Backtrace();
    User::TraceRegisters registers;
    if (frames.size() < 2 || !tracee_.GetRegisters(&registers))
    {
        Print("Cannot finish: no caller frame.\n");
        return;
    }
    const uint64_t stack = registers.values[arch_.sp];
    std::string error;
    if (AddBreakpoint(Hex(frames[1]), true, &error) == 0)
    {
        Print(error + "\n");
        return;
    }
    Trace("finish: run to return address " + Hex(frames[1]) + " from " + Position(frames[0]));
    Print("Run till exit from #0 " + Hex(frames[0]) + " " + Describe(frames[0]) +
          Where(frames[0], false) + "\n");
    while (Resume(false) && tracee_.GetRegisters(&registers) &&
           registers.values[arch_.pc] == frames[1])
    {
        // A deeper call of the same function reaches the address first; the frame is done only
        // once the stack is above where it was.
        if (registers.values[arch_.sp] > stack)
        {
            PrintStop(frames[1]);
            break;
        }
    }
    DeleteBreakpoint(0);
}

void Debugger::PrintRegisters()
{
    User::TraceRegisters registers;
    if (!running_ || !tracee_.GetRegisters(&registers))
    {
        Print("No registers: the program is not stopped.\n");
        return;
    }
    for (uint32_t index = 0; index < arch_.register_count; ++index)
    {
        char line[96];
        snprintf(line, sizeof(line), "%-7s0x%016llx", arch_.names[index],
                 static_cast<unsigned long long>(registers.values[index]));
        std::string text = line;
        if (index == arch_.pc)
        {
            text += " " + Describe(registers.values[index]);
        }
        Print(text + "\n");
    }
}

void Debugger::PrintBacktrace()
{
    const std::vector<uint64_t> frames = Backtrace();
    if (frames.empty())
    {
        Print("No stack: the program is not stopped.\n");
        return;
    }
    for (size_t index = 0; index < frames.size(); ++index)
    {
        Print("#" + std::to_string(index) + "  " + Hex(frames[index]) + " " +
              Describe(frames[index]) + Where(frames[index], index > 0) + "\n");
    }
}

void Debugger::PrintBreakpoints()
{
    if (breakpoints_.empty())
    {
        Print("No breakpoints.\n");
        return;
    }
    Print("Num  Address            What\n");
    for (const Breakpoint& breakpoint : breakpoints_)
    {
        char line[128];
        snprintf(line, sizeof(line), "%-4d %-18s %s (hit %llu times)\n", breakpoint.id,
                 Hex(Runtime(breakpoint)).c_str(), breakpoint.label.c_str(),
                 static_cast<unsigned long long>(breakpoint.hits));
        Print(line);
    }
}

void Debugger::Examine(const std::string& spec, const std::string& expression)
{
    uint64_t count = 1;
    size_t unit = 8;
    bool decimal = false;
    bool is_signed = false;
    size_t at = 0;
    if (!spec.empty() && spec[0] == '/')
    {
        at = 1;
        if (at < spec.size() && spec[at] >= '0' && spec[at] <= '9')
        {
            count = strtoull(spec.c_str() + at, nullptr, 10);
            while (at < spec.size() && spec[at] >= '0' && spec[at] <= '9')
            {
                ++at;
            }
        }
        for (; at < spec.size(); ++at)
        {
            const char letter = spec[at];
            unit = letter == 'b'   ? 1
                   : letter == 'h' ? 2
                   : letter == 'w' ? 4
                   : letter == 'g' ? 8
                                   : unit;
            decimal = decimal || letter == 'd' || letter == 'u';
            is_signed = is_signed || letter == 'd';
        }
    }
    if (count == 0 || count > 256)
    {
        Print("The count must be 1 to 256.\n");
        return;
    }
    uint64_t address;
    std::string error;
    if (!ParseAddress(expression, &address, &error))
    {
        Print(error + "\n");
        return;
    }
    std::vector<uint8_t> bytes(count * unit);
    if (!running_ || !ReadMemory(address, bytes.data(), bytes.size()))
    {
        Print(running_ ? "Cannot access memory at " + Hex(address) + ".\n"
                       : "The program is not being run.\n");
        return;
    }
    const size_t per_line = 16 / unit;
    for (uint64_t index = 0; index < count; ++index)
    {
        std::string line;
        if (index % per_line == 0)
        {
            line = Hex(address + index * unit);
            const std::string symbol = Describe(address + index * unit);
            line += (symbol.empty() ? "" : " " + symbol) + ":";
        }
        uint64_t value = 0;
        memcpy(&value, bytes.data() + index * unit, unit);
        char text[40];
        if (decimal)
        {
            const int shift = static_cast<int>(64 - unit * 8);
            const int64_t extended = static_cast<int64_t>(value << shift) >> shift;
            if (is_signed)
            {
                snprintf(text, sizeof(text), " %lld", static_cast<long long>(extended));
            }
            else
            {
                snprintf(text, sizeof(text), " %llu", static_cast<unsigned long long>(value));
            }
        }
        else
        {
            snprintf(text, sizeof(text), " 0x%0*llx", static_cast<int>(unit * 2),
                     static_cast<unsigned long long>(value));
        }
        line += text;
        if ((index + 1) % per_line == 0 || index + 1 == count)
        {
            line += '\n';
        }
        Print(line);
    }
}

bool Debugger::ExecuteScript(const std::string& script)
{
    size_t begin = 0;
    while (begin < script.size())
    {
        size_t end = script.find('\n', begin);
        end = end == std::string::npos ? script.size() : end;
        const std::string line = Trim(script.substr(begin, end - begin));
        begin = end + 1;
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        Print("(fdb) " + line + "\n");
        if (!Execute(line))
        {
            return false;
        }
    }
    return true;
}

bool Debugger::Execute(const std::string& input)
{
    const std::string line = Trim(input);
    if (line.empty())
    {
        return true;
    }
    const size_t space = line.find_first_of(" \t");
    std::string command = space == std::string::npos ? line : line.substr(0, space);
    const std::string rest = space == std::string::npos ? "" : Trim(line.substr(space));
    if (command == "x" || command.compare(0, 2, "x/") == 0)
    {
        Examine(command.substr(1), rest);
    }
    else if (command == "quit" || command == "q")
    {
        if (attached_)
        {
            Detach();
        }
        else if (running_)
        {
            tracee_.Kill();
            running_ = false;
        }
        return false;
    }
    else if (command == "run" || command == "r")
    {
        if (!rest.empty())
        {
            command_line_ = command_line_.substr(0, command_line_.find(' ')) + " " + rest;
        }
        Run();
    }
    else if (command == "break" || command == "b")
    {
        std::string error;
        const int id = rest.empty() ? 0 : AddBreakpoint(rest, false, &error);
        if (id > 0)
        {
            const Breakpoint& added = breakpoints_.back();
            Print("Breakpoint " + std::to_string(id) + " at " + Hex(Runtime(added)) + " " +
                  added.label + "\n");
        }
        else
        {
            Print((error.empty() ? "break needs a symbol or an address." : error) + "\n");
        }
    }
    else if (command == "delete" || command == "d")
    {
        if (rest.empty())
        {
            while (!breakpoints_.empty())
            {
                DeleteBreakpoint(breakpoints_.back().id);
            }
        }
        else if (uint64_t id; !ParseNumber(rest, &id) || !DeleteBreakpoint(static_cast<int>(id)))
        {
            Print("No breakpoint " + rest + ".\n");
        }
    }
    else if (command == "continue" || command == "c")
    {
        Resume(false);
    }
    else if (command == "step" || command == "s" || command == "stepi" || command == "si")
    {
        Resume(true);
    }
    else if (command == "next" || command == "n")
    {
        Next();
    }
    else if (command == "stepin")
    {
        Next(true);
    }
    else if (command == "finish" || command == "fin")
    {
        if (!running_)
        {
            Print("The program is not being run.\n");
        }
        else
        {
            Finish();
        }
    }
    else if (command == "bt" || command == "backtrace" || command == "where")
    {
        PrintBacktrace();
    }
    else if (command == "list" || command == "l")
    {
        List(rest);
    }
    else if (command == "directory" || command == "dir")
    {
        if (!rest.empty())
        {
            directories_.push_back(rest);
            sources_.clear();
        }
        std::string joined;
        for (const std::string& directory : directories_)
        {
            joined += (joined.empty() ? "" : ":") + directory;
        }
        Print("Source directories: " + (joined.empty() ? std::string("none") : joined) + "\n");
    }
    else if (command == "print" || command == "p" || command.compare(0, 6, "print/") == 0 ||
             command.compare(0, 2, "p/") == 0)
    {
        const size_t slash = command.find('/');
        PrintExpression(slash == std::string::npos ? "" : command.substr(slash + 1), rest);
    }
    else if (command == "info" && (rest == "locals" || rest == "args"))
    {
        InfoVariables(rest == "args");
    }
    else if (command == "info" && (rest == "line" || rest.compare(0, 5, "line ") == 0))
    {
        InfoLine(rest.substr(4));
    }
    else if (command == "regs" || (command == "info" && (rest == "registers" || rest == "regs")))
    {
        PrintRegisters();
    }
    else if (command == "info" && (rest == "breakpoints" || rest == "b" || rest == "break"))
    {
        PrintBreakpoints();
    }
    else if (command == "attach")
    {
        if (uint64_t process; ParseNumber(rest, &process))
        {
            Attach(process);
        }
        else
        {
            Print("attach needs a process ID.\n");
        }
    }
    else if (command == "detach")
    {
        Detach();
    }
    else if (command == "thread")
    {
        SelectThread(rest);
    }
    else if (command == "info" && (rest == "threads" || rest == "thread"))
    {
        InfoThreads();
    }
    else if (command == "help" || command == "h")
    {
        Print(
            "run [args], break <symbol|addr|file:line>, delete [n], continue, step, next,\n"
            "finish, bt, regs, x/<n><b|h|w|g><x|d|u> <addr>, print[/x|/d] <expr>, list [spec],\n"
            "info breakpoints|locals|args|line [spec]|threads, thread <n>, attach <pid>, detach,\n"
            "directory <dir>, quit\n");
    }
    else
    {
        Print("Unknown command \"" + command + "\"; try help.\n");
    }
    return true;
}

} // namespace FeatherOS::Debug
