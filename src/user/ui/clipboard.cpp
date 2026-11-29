#include "clipboard.h"

#include "../thread_safety.h"

#include <mutex>

namespace FeatherOS::UI
{

namespace
{

struct ClipboardState
{
    std::mutex lock;
    std::string text GUARDED_BY(lock);
};

ClipboardState& State()
{
    static ClipboardState state;
    return state;
}

} // namespace

void Clipboard::Set(std::string_view text)
{
    ClipboardState& state = State();
    std::lock_guard<std::mutex> guard(state.lock);
    state.text.assign(text);
}

std::string Clipboard::Get()
{
    ClipboardState& state = State();
    std::lock_guard<std::mutex> guard(state.lock);
    return state.text;
}

bool Clipboard::Empty()
{
    ClipboardState& state = State();
    std::lock_guard<std::mutex> guard(state.lock);
    return state.text.empty();
}

void Clipboard::Clear()
{
    ClipboardState& state = State();
    std::lock_guard<std::mutex> guard(state.lock);
    state.text.clear();
}

} // namespace FeatherOS::UI
