#include "backtrace.h"

#include "kernel/arch/serial.h"
#include "kernel/crash_log.h"
#include "kernel/log_ring.h"
#include "kernel/memory/kernel_stack.h"
#include "kernel/process.h"
#include "kernel/time/timer.h"
#include "symbol_table.h"

namespace FeatherOS::Backtrace
{
namespace
{

bool printed = false;

void WriteHex(uint64_t value)
{
    static constexpr char digits[] = "0123456789abcdef";
    char text[] = "0x0000000000000000";
    for (size_t index = 0; index < 16; ++index)
    {
        text[index + 2] = digits[(value >> ((15 - index) * 4)) & 0xF];
    }
    Serial::Write(text);
}

// One line of no more than 191 characters, written to the serial port and the kernel log.
class LineBuffer
{
public:
    void Text(const char* text)
    {
        for (; *text != '\0'; ++text)
        {
            if (length < sizeof(buffer) - 1)
            {
                buffer[length++] = *text;
            }
        }
    }

    void Hex(uint64_t value)
    {
        Text("0x");
        for (int shift = 60; shift >= 0; shift -= 4)
        {
            const char digit[2] = {"0123456789abcdef"[(value >> shift) & 0xF], '\0'};
            Text(digit);
        }
    }

    void Decimal(uint64_t value)
    {
        char digits[21];
        size_t count = sizeof(digits) - 1;
        digits[count] = '\0';
        do
        {
            digits[--count] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value != 0);
        Text(digits + count);
    }

    void Flush()
    {
        buffer[length] = '\0';
        KernelLog::Append(buffer);
        Serial::Write(buffer);
        Serial::Write("\n");
        length = 0;
    }

private:
    char buffer[192];
    size_t length = 0;
};

void WriteFrame(size_t index, uint64_t address, bool is_return_address)
{
    Serial::Write("KERN/BACKTRACE #");
    char number[3] = {static_cast<char>('0' + index / 10), static_cast<char>('0' + index % 10), 0};
    Serial::Write(number);
    Serial::Write(" ");
    WriteHex(address);
    const char* name = nullptr;
    uint64_t offset = 0;
    // A call that ends a function leaves its return address in the next one.
    if (Symbols::LookupKernel(is_return_address ? address - 1 : address, &name, &offset))
    {
        Serial::Write(" ");
        Serial::Write(name);
        Serial::Write("+");
        WriteHex(is_return_address ? offset + 1 : offset);
    }
    Serial::Write("\n");
}

void PrintFrames(uint64_t instruction_pointer, uint64_t link_register, uint64_t frame_pointer)
{
    if (printed)
    {
        return;
    }
    printed = true;
    size_t index = 0;
    if (instruction_pointer != 0)
    {
        WriteFrame(index++, instruction_pointer, false);
    }
    uint64_t addresses[MaximumFrames];
    size_t count = 0;
    StackWindow window;
    if (KernelWindow(frame_pointer, &window))
    {
        count = WalkFrames(frame_pointer, window, addresses, MaximumFrames);
    }
    if (link_register != 0 && (count == 0 || addresses[0] != link_register))
    {
        WriteFrame(index++, link_register, true);
    }
    for (size_t frame = 0; frame < count && index < MaximumFrames; ++frame)
    {
        WriteFrame(index++, addresses[frame], true);
    }
    Serial::Write("KERN/BACKTRACE end\n");
}

} // namespace

bool KernelWindow(uint64_t frame_pointer, StackWindow* window)
{
    if (frame_pointer < 0xFFFF000000000000)
    {
        return false;
    }
    if (Memory::KernelStackBounds(frame_pointer, &window->low, &window->high))
    {
        return true;
    }
    // Any other stack (boot, double fault): its own page is mapped because the pointer was in use.
    window->low = frame_pointer;
    window->high = (frame_pointer | 0xFFF) + 1;
    return true;
}

void PrintFault(uint64_t instruction_pointer, uint64_t link_register, uint64_t frame_pointer)
{
    PrintFrames(instruction_pointer, link_register, frame_pointer);
}

void PrintCurrent()
{
    PrintFrames(0, 0, reinterpret_cast<uint64_t>(__builtin_frame_address(0)));
}

void PrintUserFault(UserExecutionContext* context, uint64_t program_counter, uint64_t stack_pointer,
                    uint64_t frame_pointer, uint64_t link_register, uint64_t fault_address,
                    int signal)
{
    constexpr uint64_t UserLimit = 0x0000800000000000;
    constexpr size_t UserFrames = 16;
    const uint64_t image_base = Process::UserImageBase(context);
    CrashLog::Record record = {};
    Process::DescribeUserProcess(context, &record.process_id, record.name, sizeof(record.name));
    record.signal = signal;
    record.uptime_milliseconds = Time::UptimeMilliseconds();
    record.program_counter = program_counter;
    record.stack_pointer = stack_pointer;
    record.frame_pointer = frame_pointer;
    record.link_register = link_register;
    record.fault_address = fault_address;
    record.image_base = image_base;

    // The kernel log keeps these lines too, so that dmesg and hwreport show them without the serial
    // console.
    LineBuffer line;
    line.Text("KERN/USERFAULT pc ");
    line.Hex(program_counter);
    line.Text(" sp ");
    line.Hex(stack_pointer);
    line.Text(" address ");
    line.Hex(fault_address);
    line.Text(" signal ");
    line.Decimal(static_cast<uint64_t>(signal));
    line.Text(" pid ");
    line.Decimal(record.process_id);
    line.Text(" ");
    line.Text(record.name);
    if (image_base != 0)
    {
        line.Text(" image ");
        line.Hex(image_base);
        line.Text(" (symbolizer -e <program> <address minus image>)");
    }
    line.Flush();
    size_t index = 0;
    auto write = [&index, &record](uint64_t address)
    {
        if (index < CrashLog::MaximumFrames)
        {
            record.frames[record.frame_count++] = address;
        }
        LineBuffer frame;
        frame.Text("KERN/USERFAULT #");
        frame.Decimal(index);
        frame.Text(" ");
        frame.Hex(address);
        frame.Flush();
        ++index;
    };
    if (link_register != 0)
    {
        write(link_register);
    }
    while (index < UserFrames && (frame_pointer & 7) == 0 && frame_pointer != 0 &&
           frame_pointer < UserLimit)
    {
        uint64_t frame[2];
        if (!Process::CopyFromCurrentUser(context, frame_pointer, frame, sizeof(frame)) ||
            frame[1] == 0)
        {
            break;
        }
        write(frame[1]);
        if (frame[0] <= frame_pointer)
        {
            break;
        }
        frame_pointer = frame[0];
    }
    CrashLog::Add(record);
}

bool IsCrashSignal(int signal)
{
    return signal == 4 || signal == 6 || signal == 7 || signal == 8 || signal == 11;
}

} // namespace FeatherOS::Backtrace
