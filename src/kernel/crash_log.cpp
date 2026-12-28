#include "crash_log.h"

#include "kernel/sync/spinlock.h"
#include "user/thread_safety.h"

namespace FeatherOS::CrashLog
{
namespace
{

Sync::SpinLock lock;
Record records[MaximumRecords] GUARDED_BY(lock);
uint64_t total GUARDED_BY(lock) = 0;

struct Writer
{
    char* buffer;
    size_t capacity;
    size_t length = 0;
    bool full = false;

    void Text(const char* text)
    {
        for (; *text != '\0'; ++text)
        {
            Character(*text);
        }
    }

    void Character(char value)
    {
        if (length + 1 >= capacity)
        {
            full = true;
            return;
        }
        buffer[length++] = value;
    }

    void Decimal(uint64_t value)
    {
        char digits[20];
        size_t count = 0;
        do
        {
            digits[count++] = static_cast<char>('0' + value % 10);
            value /= 10;
        } while (value != 0);
        while (count > 0)
        {
            Character(digits[--count]);
        }
    }

    void Hex(uint64_t value)
    {
        Text("0x");
        for (int shift = 60; shift >= 0; shift -= 4)
        {
            Character("0123456789abcdef"[(value >> shift) & 0xF]);
        }
    }
};

void WriteRecord(Writer& out, uint64_t serial, const Record& record)
{
    out.Text("crash ");
    out.Decimal(serial);
    out.Text(" pid ");
    out.Decimal(record.process_id);
    out.Text(" ");
    out.Text(record.name);
    out.Text(" at ");
    out.Decimal(record.uptime_milliseconds);
    out.Text(" ms\n signal ");
    out.Decimal(static_cast<uint64_t>(record.signal));
    out.Text(" pc ");
    out.Hex(record.program_counter);
    out.Text(" sp ");
    out.Hex(record.stack_pointer);
    out.Text(" address ");
    out.Hex(record.fault_address);
    out.Text("\n fp ");
    out.Hex(record.frame_pointer);
    out.Text(" lr ");
    out.Hex(record.link_register);
    if (record.image_base != 0)
    {
        out.Text(" image ");
        out.Hex(record.image_base);
        out.Text(" pc-image ");
        out.Hex(record.program_counter - record.image_base);
    }
    out.Text("\n");
    for (uint32_t index = 0; index < record.frame_count; ++index)
    {
        out.Text(" #");
        out.Decimal(index);
        out.Text(" ");
        out.Hex(record.frames[index]);
        if (record.image_base != 0)
        {
            out.Text(" image+");
            out.Hex(record.frames[index] - record.image_base);
        }
        out.Text("\n");
    }
}

} // namespace

void Add(const Record& record)
{
    Sync::SpinLockGuard guard(lock);
    records[total % MaximumRecords] = record;
    ++total;
}

uint64_t Total()
{
    Sync::SpinLockGuard guard(lock);
    return total;
}

size_t Format(char* buffer, size_t capacity)
{
    if (capacity == 0)
    {
        return 0;
    }
    Writer out{buffer, capacity};
    Sync::SpinLockGuard guard(lock);
    out.Text("crashes ");
    out.Decimal(total);
    out.Text("\n");
    const uint64_t kept = total < MaximumRecords ? total : MaximumRecords;
    for (uint64_t back = 0; back < kept; ++back)
    {
        const uint64_t serial = total - back;
        const size_t before = out.length;
        WriteRecord(out, serial, records[(serial - 1) % MaximumRecords]);
        if (out.full)
        {
            out.length = before;
            break;
        }
    }
    buffer[out.length] = '\0';
    return out.length;
}

void Reset()
{
    Sync::SpinLockGuard guard(lock);
    total = 0;
}

} // namespace FeatherOS::CrashLog
