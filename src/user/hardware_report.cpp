#include "user/hardware_report.h"

#include <stdio.h>
#include <string.h>

namespace FeatherOS::User::HardwareReport
{

namespace
{

constexpr char FirstLine[] = "Limine transferred control";
constexpr char Unknown[] = "unknown (the start of the log is gone)";
constexpr size_t MaximumWords = 8;

struct Word
{
    const char* text;
    size_t length;
};

bool Is(const Word& word, const char* text)
{
    return strlen(text) == word.length && memcmp(word.text, text, word.length) == 0;
}

size_t Split(const char* line, size_t length, Word* words)
{
    size_t count = 0;
    size_t at = 0;
    while (at < length && count < MaximumWords)
    {
        while (at < length && line[at] == ' ')
        {
            ++at;
        }
        const size_t start = at;
        while (at < length && line[at] != ' ' && line[at] != '\r')
        {
            ++at;
        }
        if (at == start)
        {
            break;
        }
        words[count++] = {line + start, at - start};
    }
    return count;
}

bool IsPartitionOf(const Word& name, const char* disk)
{
    const size_t length = strlen(disk);
    if (length == 0 || name.length <= length || name.length >= MaximumDiskName ||
        memcmp(name.text, disk, length) != 0)
    {
        return false;
    }
    for (size_t index = length; index < name.length; ++index)
    {
        if (name.text[index] < '0' || name.text[index] > '9')
        {
            return false;
        }
    }
    return true;
}

bool Contains(const char* line, size_t length, const char* text)
{
    const size_t wanted = strlen(text);
    for (size_t at = 0; at + wanted <= length; ++at)
    {
        if (memcmp(line + at, text, wanted) == 0)
        {
            return true;
        }
    }
    return false;
}

} // namespace

size_t FindLogCandidates(const char* partitions, Candidate* out, size_t capacity)
{
    char disk[MaximumDiskName] = {};
    bool removable = false;
    size_t count = 0;
    const char* line = partitions;
    while (*line != '\0' && count < capacity)
    {
        const char* end = strchr(line, '\n');
        const size_t length = end != nullptr ? static_cast<size_t>(end - line) : strlen(line);
        Word words[MaximumWords];
        const size_t found = Split(line, length, words);
        // A disk's line: name, KiB, sector size, kind, then its state. A writable disk that is
        // not removable has no state, so only its kind tells it from a partition's line.
        const bool partition_line = found >= 4 && disk[0] != '\0' && IsPartitionOf(words[0], disk);
        if (!partition_line && found >= 4 && words[0].length < MaximumDiskName &&
            (found >= 5 || Is(words[3], "usb")))
        {
            disk[0] = '\0';
            removable = found == 6 && Is(words[4], "removable") && Is(words[5], "rw");
            if (Is(words[3], "usb") && (found == 4 || removable))
            {
                memcpy(disk, words[0].text, words[0].length);
                disk[words[0].length] = '\0';
            }
        }
        else if (found == 4 && Is(words[3], "fat16") && partition_line)
        {
            Candidate& candidate = out[count++];
            candidate = {};
            memcpy(candidate.disk, disk, strlen(disk));
            memcpy(candidate.partition, words[0].text, words[0].length);
            candidate.removable = removable;
        }
        line += end != nullptr ? length + 1 : length;
    }
    return count;
}

void FormatSaved(char* out, size_t capacity, const char* report, const Candidate& chosen)
{
    if (chosen.removable)
    {
        snprintf(out, capacity, "hwreport: saved %s on %s and ejected %s", report, chosen.partition,
                 chosen.disk);
        return;
    }
    snprintf(out, capacity,
             "hwreport: saved %s on %s and unmounted it; %s is not removable, so it was not "
             "ejected",
             report, chosen.partition, chosen.disk);
}

bool IsHardwareLine(const char* line, size_t length)
{
    constexpr const char* Words[] = {"KERN/E",      "KERN/W", "PANIC",   "Display:", "Framebuffer",
                                     "Local APIC:", "Timer",  "Splash:", "SMP:",     "Keyboard",
                                     "ACPI:",       "USB",    "Storage:"};
    for (const char* word : Words)
    {
        if (Contains(line, length, word))
        {
            return true;
        }
    }
    return false;
}

bool IsFaultLine(const char* line, size_t length)
{
    return Contains(line, length, "KERN/USERFAULT") || Contains(line, length, "ended by signal");
}

size_t FaultExcerpt(const char* log, char* out, size_t capacity)
{
    if (capacity == 0)
    {
        return 0;
    }
    struct Span
    {
        const char* text;
        size_t length;
    };
    Span held[FaultContextLines] = {};
    size_t held_count = 0;
    size_t after = 0;
    size_t skipped = 0;
    bool emitted = false;
    size_t used = 0;
    bool full = false;
    auto emit = [&](const char* text, size_t length)
    {
        if (full || used + length + 1 >= capacity)
        {
            full = true;
            return;
        }
        memcpy(out + used, text, length);
        out[used + length] = '\n';
        used += length + 1;
        emitted = true;
        skipped = 0;
    };
    bool found = false;
    const char* line = log;
    while (*line != '\0' && !full)
    {
        const char* end = strchr(line, '\n');
        const size_t length = end != nullptr ? static_cast<size_t>(end - line) : strlen(line);
        if (IsFaultLine(line, length))
        {
            found = true;
            if (emitted && skipped > held_count)
            {
                emit("--", 2);
            }
            for (size_t index = 0; index < held_count; ++index)
            {
                emit(held[index].text, held[index].length);
            }
            held_count = 0;
            emit(line, length);
            after = FaultContextLines;
        }
        else if (after > 0)
        {
            emit(line, length);
            --after;
        }
        else
        {
            if (held_count == FaultContextLines)
            {
                for (size_t index = 1; index < held_count; ++index)
                {
                    held[index - 1] = held[index];
                }
                --held_count;
            }
            held[held_count++] = {line, length};
            ++skipped;
        }
        line += end != nullptr ? length + 1 : length;
    }
    out[used] = '\0';
    return found ? used : 0;
}

const char* TailLines(const char* text, size_t lines)
{
    const size_t length = strlen(text);
    const char* position = text + length;
    if (position > text && position[-1] == '\n')
    {
        --position;
    }
    while (lines > 0 && position > text)
    {
        while (position > text && position[-1] != '\n')
        {
            --position;
        }
        --lines;
        if (lines > 0 && position > text)
        {
            --position;
        }
    }
    return position;
}

bool NoCrashes(const char* text)
{
    return strncmp(text, "crashes 0\n", 10) == 0 || text[0] == '\0';
}

bool NameListed(const char* const* names, size_t count, const char* wanted)
{
    for (size_t index = 0; index < count; ++index)
    {
        if (names[index] != nullptr && strcmp(names[index], wanted) == 0)
        {
            return true;
        }
    }
    return false;
}

const char* ApicSummary(const char* log)
{
    if (strstr(log, "x2APIC mode kept from the firmware") != nullptr)
    {
        return "x2APIC, kept from the firmware";
    }
    if (strstr(log, "x2APIC mode (apic=x2apic)") != nullptr)
    {
        return "x2APIC, asked for by apic=x2apic";
    }
    return strstr(log, FirstLine) != nullptr ? "xAPIC" : Unknown;
}

const char* FramebufferSummary(const char* log)
{
    if (strstr(log, "Framebuffer: PAT write-combining window") != nullptr)
    {
        return "mapped write-combining through the PAT";
    }
    if (strstr(log, "PAT: a CPU did not keep") != nullptr)
    {
        return "not remapped: a CPU did not keep the PAT entry";
    }
    return strstr(log, FirstLine) != nullptr ? "the bootloader's mapping" : Unknown;
}

size_t SplitTables(const unsigned char* data, size_t size, TableFile* out, size_t capacity)
{
    constexpr size_t HeaderSize = 36;
    size_t count = 0;
    size_t offset = 0;
    while (count < capacity && size - offset >= HeaderSize)
    {
        const unsigned char* header = data + offset;
        const size_t length = header[4] | (header[5] << 8) | (header[6] << 16) |
                              (static_cast<size_t>(header[7]) << 24);
        if (length < HeaderSize || length > size - offset)
        {
            break;
        }
        char stem[5];
        for (size_t index = 0; index < 4; ++index)
        {
            const unsigned char byte = header[index];
            const bool alphanumeric = (byte >= '0' && byte <= '9') || (byte >= 'a' && byte <= 'z');
            const bool upper = byte >= 'A' && byte <= 'Z';
            stem[index] = upper ? static_cast<char>(byte - 'A' + 'a')
                                : (alphanumeric ? static_cast<char>(byte) : '_');
        }
        stem[4] = '\0';
        unsigned repeat = 1;
        for (size_t earlier = 0; earlier < count; ++earlier)
        {
            if (strncmp(out[earlier].name, stem, 4) == 0)
            {
                ++repeat;
            }
        }
        TableFile& file = out[count++];
        file.offset = offset;
        file.length = length;
        if (repeat == 1)
        {
            snprintf(file.name, sizeof(file.name), "%s.dat", stem);
        }
        else
        {
            snprintf(file.name, sizeof(file.name), "%s%u.dat", stem, repeat);
        }
        offset += length;
    }
    return count;
}

} // namespace FeatherOS::User::HardwareReport
