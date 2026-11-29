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

struct FontState
{
    std::mutex lock;
    char directory[DirectoryCapacity] GUARDED_BY(lock) = "/system/fonts/";
    bool usable GUARDED_BY(lock) = true;
    // Roles whose font is a file; the console font needs no storage.
    std::unique_ptr<Font> owned[TypeRoleCount] GUARDED_BY(lock);
    // Replaced fonts stay alive, so a reference handed out earlier never dangles.
    std::vector<std::unique_ptr<Font>> retired GUARDED_BY(lock);
    std::atomic<const Font*> font[TypeRoleCount] = {};
};

FontState& State()
{
    static FontState state;
    return state;
}

const Font* Load(FontState& state, TypeRole role) REQUIRES(state.lock)
{
    const char* name = FontName(role);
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
            const Font* loaded = file.get();
            state.owned[static_cast<size_t>(role)] = std::move(file);
            return loaded;
        }
    }
    return Font::Console();
}

} // namespace

const Font& FontOf(TypeRole role)
{
    FontState& state = State();
    const size_t index = static_cast<size_t>(role);
    if (index >= TypeRoleCount)
    {
        return *Font::Console();
    }
    if (const Font* ready = state.font[index].load(std::memory_order_acquire))
    {
        return *ready;
    }
    const std::lock_guard<std::mutex> guard(state.lock);
    const Font* ready = state.font[index].load(std::memory_order_relaxed);
    if (ready == nullptr)
    {
        ready = Load(state, role);
        state.font[index].store(ready, std::memory_order_release);
    }
    return *ready;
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
    for (size_t role = 0; role < TypeRoleCount; ++role)
    {
        state.font[role].store(nullptr, std::memory_order_release);
        if (state.owned[role] != nullptr)
        {
            state.retired.push_back(std::move(state.owned[role]));
        }
    }
}

} // namespace FeatherOS::UI
