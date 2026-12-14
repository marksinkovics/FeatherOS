#include "fonts.h"

#include "../thread_safety.h"

#include <stddef.h>
#include <string.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

namespace FeatherOS::UI
{

namespace
{

using Graphics::Font;

constexpr size_t DirectoryCapacity = 128;
constexpr size_t PathCapacity = 160;

constexpr uint16_t SansSizes[] = {16, 20, 24, 30, 32, 36, 40, 48, 64};
constexpr uint16_t MonoSizes[] = {16, 20, 24, 32};
// Each is also a regular sans size; a bold style of another size draws regular.
constexpr uint16_t BoldSizes[] = {20, 24, 30, 32, 36, 40, 48};
constexpr size_t SansCount = sizeof(SansSizes) / sizeof(SansSizes[0]);
constexpr size_t MonoCount = sizeof(MonoSizes) / sizeof(MonoSizes[0]);
constexpr size_t BoldCount = sizeof(BoldSizes) / sizeof(BoldSizes[0]);
constexpr size_t SlotCount = SansCount + MonoCount + BoldCount;

// The nearest size of the family not above `wanted`, as an index into its list.
size_t SizeIndex(Text::Family family, int64_t wanted)
{
    const uint16_t* sizes = family == Text::Family::Mono ? MonoSizes : SansSizes;
    const size_t count = family == Text::Family::Mono ? MonoCount : SansCount;
    size_t found = 0;
    for (size_t index = 0; index < count; ++index)
    {
        if (sizes[index] <= wanted)
        {
            found = index;
        }
    }
    return found;
}

size_t SlotOf(const Text::Style& style)
{
    const size_t index = SizeIndex(style.family, style.line_px);
    if (style.family == Text::Family::Mono)
    {
        return SansCount + index;
    }
    for (size_t bold = 0; style.weight == Text::Weight::Bold && bold < BoldCount; ++bold)
    {
        if (BoldSizes[bold] == SansSizes[index])
        {
            return SansCount + MonoCount + bold;
        }
    }
    return index;
}

const char* NameOfSlot(size_t slot, char (&buffer)[16])
{
    const bool bold = slot >= SansCount + MonoCount;
    const bool mono = !bold && slot >= SansCount;
    const uint16_t size = bold   ? BoldSizes[slot - SansCount - MonoCount]
                          : mono ? MonoSizes[slot - SansCount]
                                 : SansSizes[slot];
    const char* family = bold ? "sans-bold-" : mono ? "mono-" : "sans-";
    strcpy(buffer, family);
    char* at = buffer + strlen(buffer);
    char digits[8];
    size_t count = 0;
    for (uint16_t rest = size; rest != 0; rest = static_cast<uint16_t>(rest / 10))
    {
        digits[count++] = static_cast<char>('0' + rest % 10);
    }
    while (count != 0)
    {
        *at++ = digits[--count];
    }
    *at = '\0';
    return buffer;
}

struct Entry
{
    const Font* font;
    Text::FontSet set;
};

struct FontState
{
    std::mutex lock;
    char directory[DirectoryCapacity] GUARDED_BY(lock) = "/system/fonts/";
    bool usable GUARDED_BY(lock) = true;
    // Slots whose font is a file; the console font needs no storage.
    std::unique_ptr<Font> owned[SlotCount] GUARDED_BY(lock);
    std::unique_ptr<Entry> entries[SlotCount] GUARDED_BY(lock);
    // Replaced fonts stay alive, so a reference handed out earlier never dangles.
    std::vector<std::unique_ptr<Font>> retired GUARDED_BY(lock);
    std::vector<std::unique_ptr<Entry>> retired_entries GUARDED_BY(lock);
    std::atomic<const Entry*> entry[SlotCount] = {};
};

FontState& State()
{
    static FontState state;
    return state;
}

const Entry* Load(FontState& state, size_t slot) REQUIRES(state.lock)
{
    const Font* font = nullptr;
    char name[16];
    NameOfSlot(slot, name);
    char path[PathCapacity];
    const size_t directory = strlen(state.directory);
    if (state.usable && directory + strlen(name) + 6 <= sizeof(path))
    {
        memcpy(path, state.directory, directory);
        strcpy(path + directory, name);
        strcat(path, ".ffnt");
        auto file = std::make_unique<Font>();
        if (file->Load(path) == Text::FontStatus::Ok)
        {
            font = file.get();
            state.owned[slot] = std::move(file);
        }
    }
    if (font == nullptr)
    {
        font = Font::Console();
    }
    state.entries[slot] = std::unique_ptr<Entry>(new Entry{font, Text::FontSet(font->View())});
    return state.entries[slot].get();
}

const Entry& EntryOf(size_t slot)
{
    FontState& state = State();
    if (const Entry* ready = state.entry[slot].load(std::memory_order_acquire))
    {
        return *ready;
    }
    const std::lock_guard<std::mutex> guard(state.lock);
    const Entry* ready = state.entry[slot].load(std::memory_order_relaxed);
    if (ready == nullptr)
    {
        ready = Load(state, slot);
        state.entry[slot].store(ready, std::memory_order_release);
    }
    return *ready;
}

} // namespace

Text::Style StyleOf(TypeRole role, int32_t scale)
{
    const char* name = FontName(role);
    Text::Style style;
    style.family = strncmp(name, "mono", 4) == 0 ? Text::Family::Mono : Text::Family::Sans;
    if (strstr(name, "-bold-") != nullptr)
    {
        style.weight = Text::Weight::Bold;
    }
    const char* dash = strrchr(name, '-');
    int64_t line = 0;
    for (const char* digit = dash != nullptr ? dash + 1 : name; *digit >= '0' && *digit <= '9';
         ++digit)
    {
        line = line * 10 + (*digit - '0');
    }
    const int64_t wanted = line * (scale > 0 ? scale : 1000) / 1000;
    const uint16_t* sizes = style.family == Text::Family::Mono ? MonoSizes : SansSizes;
    style.line_px = sizes[SizeIndex(style.family, wanted)];
    return style;
}

const Text::FontSet& FontSetOf(const Text::Style& style)
{
    return EntryOf(SlotOf(style)).set;
}

const Font& FontOf(TypeRole role, int32_t scale)
{
    if (static_cast<size_t>(role) >= TypeRoleCount)
    {
        return *Font::Console();
    }
    return *EntryOf(SlotOf(StyleOf(role, scale))).font;
}

void SetFontDirectory(const char* directory)
{
    FontState& state = State();
    const std::lock_guard<std::mutex> guard(state.lock);
    const size_t length = directory == nullptr ? 0 : strlen(directory);
    const bool fits = directory != nullptr && length < DirectoryCapacity;
    if (fits && state.usable && strcmp(state.directory, directory) == 0)
    {
        return;
    }
    if (!fits && !state.usable)
    {
        return;
    }
    state.usable = fits;
    state.directory[0] = '\0';
    if (fits)
    {
        memcpy(state.directory, directory, length + 1);
    }
    for (size_t slot = 0; slot < SlotCount; ++slot)
    {
        state.entry[slot].store(nullptr, std::memory_order_release);
        if (state.owned[slot] != nullptr)
        {
            state.retired.push_back(std::move(state.owned[slot]));
        }
        if (state.entries[slot] != nullptr)
        {
            state.retired_entries.push_back(std::move(state.entries[slot]));
        }
    }
}

} // namespace FeatherOS::UI
