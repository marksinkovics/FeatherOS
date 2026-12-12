#include "user/ui/file_list.h"

#include <utility>

namespace FeatherOS::UI
{

namespace
{

constexpr size_t MaxPathBytes = 1023;
constexpr size_t MaxComponentBytes = 255;

bool SafeComponent(std::string_view name)
{
    return !name.empty() && name != "." && name != ".." && name.size() <= MaxComponentBytes;
}

bool ValidPath(std::string_view path)
{
    if (path.size() < 1 || path.size() > MaxPathBytes || path[0] != '/')
    {
        return false;
    }
    for (const char c : path)
    {
        const auto byte = static_cast<unsigned char>(c);
        if (byte < 0x20 || byte == 0x7F)
        {
            return false;
        }
    }
    if (path == "/")
    {
        return true;
    }
    size_t start = 1;
    while (start <= path.size())
    {
        size_t end = path.find('/', start);
        if (end == std::string_view::npos)
        {
            end = path.size();
        }
        if (!SafeComponent(path.substr(start, end - start)))
        {
            return false;
        }
        start = end + 1;
    }
    return true;
}

// Digits only, and the value must fit.
bool ParseNumber(std::string_view text, uint64_t* value)
{
    if (text.empty())
    {
        return false;
    }
    uint64_t result = 0;
    for (const char c : text)
    {
        if (c < '0' || c > '9')
        {
            return false;
        }
        const uint64_t digit = static_cast<uint64_t>(c - '0');
        if (result > (UINT64_MAX - digit) / 10)
        {
            return false;
        }
        result = result * 10 + digit;
    }
    *value = result;
    return true;
}

bool ParseLine(std::string_view line, FileListEntry* entry)
{
    const size_t colon = line.find(':');
    const size_t space = line.find(' ');
    if (colon == std::string_view::npos || space == std::string_view::npos || colon > space)
    {
        return false;
    }
    FileListEntry parsed;
    const std::string_view path = line.substr(space + 1);
    if (!ParseNumber(line.substr(0, colon), &parsed.volume) ||
        !ParseNumber(line.substr(colon + 1, space - colon - 1), &parsed.node) || !ValidPath(path))
    {
        return false;
    }
    parsed.path = std::string(path);
    *entry = std::move(parsed);
    return true;
}

} // namespace

std::string EncodeFileList(const std::vector<FileListEntry>& entries)
{
    if (entries.empty() || entries.size() > MaxFileListLines)
    {
        return {};
    }
    std::string text;
    for (const FileListEntry& entry : entries)
    {
        if (!ValidPath(entry.path))
        {
            return {};
        }
        text += std::to_string(entry.volume);
        text += ':';
        text += std::to_string(entry.node);
        text += ' ';
        text += entry.path;
        text += '\n';
        if (text.size() > MaxFileListBytes)
        {
            return {};
        }
    }
    return text;
}

bool DecodeFileList(std::string_view text, std::vector<FileListEntry>* entries)
{
    if (entries == nullptr || text.empty() || text.size() > MaxFileListBytes || text.back() != '\n')
    {
        return false;
    }
    std::vector<FileListEntry> parsed;
    size_t start = 0;
    while (start < text.size())
    {
        if (parsed.size() == MaxFileListLines)
        {
            return false;
        }
        const size_t end = text.find('\n', start);
        FileListEntry entry;
        if (!ParseLine(text.substr(start, end - start), &entry))
        {
            return false;
        }
        parsed.push_back(std::move(entry));
        start = end + 1;
    }
    *entries = std::move(parsed);
    return true;
}

} // namespace FeatherOS::UI
