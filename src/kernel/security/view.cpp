#include "kernel/security/view.h"

#include "kernel/memory/heap.h"
#include "kernel/string/memory_functions.h"

#include <new>

namespace FeatherOS::Security
{

namespace
{

constexpr uint32_t AllViewBits = User::ViewRead | User::ViewWrite | User::ViewExecute;

std::atomic<uint64_t> live_views{0};

uint32_t TrimmedLength(const char* path, uint32_t length)
{
    while (length > 1 && path[length - 1] == '/')
    {
        --length;
    }
    return length;
}

bool HasNul(const char* path, uint32_t length)
{
    for (uint32_t index = 0; index < length; ++index)
    {
        if (path[index] == '\0')
        {
            return true;
        }
    }
    return false;
}

size_t Length(const char* text)
{
    size_t length = 0;
    while (text[length] != '\0')
    {
        ++length;
    }
    return length;
}

bool ValidEntry(const ViewPath& entry)
{
    return entry.path != nullptr && entry.length != 0 && entry.path[0] == '/' &&
           entry.access != 0 && (entry.access & ~AllViewBits) == 0 &&
           !HasNul(entry.path, entry.length);
}

// The entry is the path or a directory prefix of it; "/" holds every absolute path.
bool Holds(const ViewPath& entry, const char* path, size_t length)
{
    if (entry.length == 1)
    {
        return true;
    }
    return length >= entry.length && memcmp(path, entry.path, entry.length) == 0 &&
           (length == entry.length || path[entry.length] == '/');
}

bool IsAbove(const ViewPath& entry, const char* path, size_t length)
{
    if (entry.length <= length || memcmp(entry.path, path, length) != 0)
    {
        return false;
    }
    return length == 1 || entry.path[length] == '/';
}

} // namespace

const View* MakeView(const ViewPath* entries, uint32_t count)
{
    if (entries == nullptr || count == 0 || count > User::MaximumViewEntries)
    {
        return nullptr;
    }
    uint64_t text = 0;
    for (uint32_t index = 0; index < count; ++index)
    {
        if (!ValidEntry(entries[index]))
        {
            return nullptr;
        }
        text += uint64_t{TrimmedLength(entries[index].path, entries[index].length)} + 1;
    }
    const uint64_t size = sizeof(View) + uint64_t{count} * sizeof(ViewPath) + text;
    void* memory = Memory::Allocate(size);
    if (memory == nullptr)
    {
        return nullptr;
    }
    auto* view = new (memory) View;
    view->references.store(1, std::memory_order_relaxed);
    view->count = count;
    auto* cursor = reinterpret_cast<char*>(&view->entries[count]);
    for (uint32_t index = 0; index < count; ++index)
    {
        const uint32_t length = TrimmedLength(entries[index].path, entries[index].length);
        memcpy(cursor, entries[index].path, length);
        cursor[length] = '\0';
        view->entries[index] = {cursor, length, entries[index].access};
        cursor += length + 1;
    }
    live_views.fetch_add(1, std::memory_order_relaxed);
    return view;
}

const View* Acquire(const View* view)
{
    if (view != nullptr)
    {
        view->references.fetch_add(1, std::memory_order_relaxed);
    }
    return view;
}

void Release(const View* view)
{
    if (view != nullptr && view->references.fetch_sub(1, std::memory_order_acq_rel) == 1)
    {
        auto* block = const_cast<View*>(view);
        block->~View();
        Memory::Deallocate(block);
        live_views.fetch_sub(1, std::memory_order_relaxed);
    }
}

uint64_t LiveViewCount()
{
    return live_views.load(std::memory_order_relaxed);
}

ViewResult CheckView(const View* view, const char* physical, uint32_t view_bits)
{
    if (view == nullptr)
    {
        return ViewResult::Allowed;
    }
    if (physical[0] != '/')
    {
        return ViewResult::Outside;
    }
    const size_t length = Length(physical);
    uint32_t given = 0;
    bool inside = false;
    bool above = false;
    for (uint32_t index = 0; index < view->count; ++index)
    {
        const ViewPath& entry = view->entries[index];
        if (Holds(entry, physical, length))
        {
            inside = true;
            given |= entry.access;
        }
        else if (IsAbove(entry, physical, length))
        {
            above = true;
        }
    }
    if (!inside && !above)
    {
        return ViewResult::Outside;
    }
    if (view_bits == 0 || (inside && (given & view_bits) == view_bits))
    {
        return ViewResult::Allowed;
    }
    return ViewResult::Denied;
}

bool ViewAllows(const View* view, const char* physical, uint32_t view_bits)
{
    return CheckView(view, physical, view_bits) == ViewResult::Allowed;
}

bool ViewWithin(const View* inner, const View* outer)
{
    if (outer == nullptr)
    {
        return true;
    }
    if (inner == nullptr)
    {
        return false;
    }
    for (uint32_t index = 0; index < inner->count; ++index)
    {
        const ViewPath& entry = inner->entries[index];
        if (!ViewAllows(outer, entry.path, entry.access))
        {
            return false;
        }
    }
    return true;
}

uint64_t FormatView(const View* view, char* buffer, uint64_t capacity)
{
    if (view == nullptr)
    {
        return 0;
    }
    uint64_t needed = 0;
    for (uint32_t index = 0; index < view->count; ++index)
    {
        needed += 4 + view->entries[index].length + 1;
    }
    if (needed > capacity)
    {
        return 0;
    }
    char* out = buffer;
    for (uint32_t index = 0; index < view->count; ++index)
    {
        const ViewPath& entry = view->entries[index];
        *out++ = (entry.access & User::ViewRead) != 0 ? 'r' : '-';
        *out++ = (entry.access & User::ViewWrite) != 0 ? 'w' : '-';
        *out++ = (entry.access & User::ViewExecute) != 0 ? 'x' : '-';
        *out++ = ' ';
        memcpy(out, entry.path, entry.length);
        out += entry.length;
        *out++ = '\n';
    }
    return needed;
}

} // namespace FeatherOS::Security
