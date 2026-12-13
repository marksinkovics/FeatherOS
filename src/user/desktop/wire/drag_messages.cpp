#include "user/desktop/wire/messages.h"

#include <string.h>

namespace FeatherOS::Desktop::Wire
{

bool ValidDragStart(const DragStart& start)
{
    return start.id != 0 &&
           (start.kind == static_cast<uint32_t>(ClipboardKind::Text) ||
            start.kind == static_cast<uint32_t>(ClipboardKind::Files)) &&
           start.actions != 0 && (start.actions & ~DragActions) == 0;
}

bool ValidDragAccept(const DragAccept& accept)
{
    return accept.action == 0 || accept.action == DragCopy || accept.action == DragMove;
}

bool ValidDragChunk(const ClipboardSet& chunk)
{
    if ((chunk.flags & ClipboardDrag) == 0)
    {
        return false;
    }
    ClipboardSet plain = chunk;
    plain.flags &= ~ClipboardDrag;
    return ValidClipboardChunk(plain);
}

namespace
{

constexpr size_t MaxTypeBytes = 15;

char Lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

bool TypeCharacter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

} // namespace

bool ParseDragTypes(const DragTypes& types, std::vector<std::string>* extensions)
{
    const size_t length = strnlen(types.extensions, sizeof(types.extensions));
    if (length == sizeof(types.extensions))
    {
        return false;
    }
    std::vector<std::string> parsed;
    std::string current;
    for (size_t index = 0; index <= length; ++index)
    {
        const char c = index < length ? types.extensions[index] : ' ';
        if (c == ' ' || c == ',')
        {
            if (!current.empty())
            {
                parsed.push_back(current);
                current.clear();
            }
            continue;
        }
        if (!TypeCharacter(c) || current.size() == MaxTypeBytes || parsed.size() == MaxDragTypes)
        {
            return false;
        }
        current += Lower(c);
    }
    *extensions = std::move(parsed);
    return true;
}

bool PathHasType(std::string_view path, const std::vector<std::string>& extensions)
{
    const size_t slash = path.rfind('/');
    const std::string_view name = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const size_t dot = name.rfind('.');
    if (dot == std::string_view::npos || dot == 0 || dot + 1 == name.size())
    {
        return false;
    }
    const std::string_view type = name.substr(dot + 1);
    for (const std::string& extension : extensions)
    {
        if (extension.size() != type.size())
        {
            continue;
        }
        bool same = true;
        for (size_t index = 0; index < type.size() && same; ++index)
        {
            same = Lower(type[index]) == extension[index];
        }
        if (same)
        {
            return true;
        }
    }
    return false;
}

} // namespace FeatherOS::Desktop::Wire
