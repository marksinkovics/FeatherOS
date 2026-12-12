#include "clipboard.h"

#include "../thread_safety.h"
#include "../text/utf8.h"

#include <mutex>
#include <utility>
#include <vector>

namespace FeatherOS::UI
{

namespace
{

struct ClipboardState
{
    std::mutex lock;
    ClipboardContent content GUARDED_BY(lock);
    bool unsent GUARDED_BY(lock) = false;
    ClipboardRemote* remote GUARDED_BY(lock) = nullptr;
    const void* owner GUARDED_BY(lock) = nullptr;
    std::function<void(const ClipboardContent&)> done GUARDED_BY(lock);
};

ClipboardState& State()
{
    static ClipboardState state;
    return state;
}

std::string TextOf(const ClipboardContent& content)
{
    if (content.kind != Desktop::Wire::ClipboardKind::Files)
    {
        return content.bytes;
    }
    std::vector<FileListEntry> entries;
    std::string paths;
    if (!DecodeFileList(content.bytes, &entries))
    {
        return paths;
    }
    for (const FileListEntry& entry : entries)
    {
        if (!Text::IsValidUtf8(entry.path.data(), entry.path.size()))
        {
            continue;
        }
        if (!paths.empty())
        {
            paths += '\n';
        }
        paths += entry.path;
    }
    return paths;
}

void Store(const ClipboardContent& content)
{
    ClipboardState& state = State();
    ClipboardRemote* remote = nullptr;
    {
        std::lock_guard<std::mutex> guard(state.lock);
        state.content = content;
        remote = state.remote;
    }
    const bool sent = remote != nullptr && content.bytes.size() <= Clipboard::RemoteLimit &&
                      remote->Send(content.kind, content.bytes);
    {
        std::lock_guard<std::mutex> guard(state.lock);
        state.unsent = remote != nullptr && !sent;
    }
    if (remote != nullptr && !sent)
    {
        remote->NotShared();
    }
}

} // namespace

void Clipboard::Set(std::string_view text)
{
    Store({Desktop::Wire::ClipboardKind::Text, std::string(text)});
}

bool Clipboard::SetFiles(const std::vector<FileListEntry>& entries)
{
    std::string bytes = EncodeFileList(entries);
    if (bytes.empty())
    {
        return false;
    }
    Store({Desktop::Wire::ClipboardKind::Files, std::move(bytes)});
    return true;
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
    return TextOf(state.content);
}

bool Clipboard::Empty()
{
    ClipboardState& state = State();
    std::lock_guard<std::mutex> guard(state.lock);
    return state.content.bytes.empty();
}

void Clipboard::Clear()
{
    ClipboardState& state = State();
    std::lock_guard<std::mutex> guard(state.lock);
    state.content = {};
    state.unsent = false;
}

std::optional<std::string> Clipboard::Ask(const void* owner,
                                          std::function<void(const std::string&)> done)
{
    const std::optional<ClipboardContent> content = AskContent(
        owner, [done = std::move(done)](const ClipboardContent& answer) { done(TextOf(answer)); });
    if (!content)
    {
        return std::nullopt;
    }
    return TextOf(*content);
}

std::optional<ClipboardContent>
Clipboard::AskContent(const void* owner, std::function<void(const ClipboardContent&)> done)
{
    ClipboardState& state = State();
    ClipboardRemote* remote = nullptr;
    {
        std::lock_guard<std::mutex> guard(state.lock);
        if (state.remote == nullptr || state.unsent)
        {
            return state.content;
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

void Clipboard::Deliver(Desktop::Wire::ClipboardKind kind, const std::string& bytes)
{
    ClipboardState& state = State();
    std::function<void(const ClipboardContent&)> done;
    ClipboardContent content{kind, bytes};
    if (kind == Desktop::Wire::ClipboardKind::Files)
    {
        std::vector<FileListEntry> entries;
        if (!DecodeFileList(bytes, &entries))
        {
            content = {};
        }
    }
    {
        std::lock_guard<std::mutex> guard(state.lock);
        if (!state.done)
        {
            return;
        }
        state.content = content;
        state.unsent = false;
        state.owner = nullptr;
        done = std::move(state.done);
        state.done = nullptr;
    }
    if (done)
    {
        done(content);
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
