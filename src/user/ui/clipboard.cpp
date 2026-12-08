#include "clipboard.h"

#include "../thread_safety.h"

#include <mutex>
#include <utility>

namespace FeatherOS::UI
{

namespace
{

struct ClipboardState
{
    std::mutex lock;
    std::string text GUARDED_BY(lock);
    bool unsent GUARDED_BY(lock) = false;
    ClipboardRemote* remote GUARDED_BY(lock) = nullptr;
    const void* owner GUARDED_BY(lock) = nullptr;
    std::function<void(const std::string&)> done GUARDED_BY(lock);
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
    ClipboardRemote* remote = nullptr;
    {
        std::lock_guard<std::mutex> guard(state.lock);
        state.text.assign(text);
        remote = state.remote;
    }
    const bool sent = remote != nullptr && text.size() <= RemoteLimit && remote->Send(text);
    {
        std::lock_guard<std::mutex> guard(state.lock);
        state.unsent = remote != nullptr && !sent;
    }
    if (remote != nullptr && !sent)
    {
        remote->NotShared();
    }
}

void Clipboard::FocusLost()
{
    ClipboardState& state = State();
    std::lock_guard<std::mutex> guard(state.lock);
    state.unsent = false;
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
    state.unsent = false;
}

std::optional<std::string> Clipboard::Ask(const void* owner,
                                          std::function<void(const std::string&)> done)
{
    ClipboardState& state = State();
    ClipboardRemote* remote = nullptr;
    {
        std::lock_guard<std::mutex> guard(state.lock);
        if (state.remote == nullptr || state.unsent)
        {
            return state.text;
        }
        remote = state.remote;
        state.owner = owner;
        state.done = std::move(done);
    }
    remote->Ask();
    return std::nullopt;
}

void Clipboard::Cancel(const void* owner)
{
    ClipboardState& state = State();
    std::lock_guard<std::mutex> guard(state.lock);
    if (state.owner == owner)
    {
        state.owner = nullptr;
        state.done = nullptr;
    }
}

void Clipboard::Deliver(const std::string& text)
{
    ClipboardState& state = State();
    std::function<void(const std::string&)> done;
    {
        std::lock_guard<std::mutex> guard(state.lock);
        if (!state.done)
        {
            return;
        }
        state.text = text;
        state.unsent = false;
        state.owner = nullptr;
        done = std::move(state.done);
        state.done = nullptr;
    }
    if (done)
    {
        done(text);
    }
}

void Clipboard::SetRemote(ClipboardRemote* remote)
{
    ClipboardState& state = State();
    std::lock_guard<std::mutex> guard(state.lock);
    state.remote = remote;
    if (remote == nullptr)
    {
        state.owner = nullptr;
        state.done = nullptr;
    }
}

} // namespace FeatherOS::UI
