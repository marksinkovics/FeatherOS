#include "user/apps/files/preferences.h"

#include <algorithm>
#include <charconv>

namespace FeatherOS::FilesApp
{

namespace
{

bool Flag(std::string_view value, bool* out)
{
    if (value == "on" || value == "off")
    {
        *out = value == "on";
        return true;
    }
    return false;
}

} // namespace

Preferences ParsePreferences(std::string_view text)
{
    Preferences result;
    if (text.size() > PreferencesLimit)
    {
        return result;
    }
    while (!text.empty())
    {
        const size_t end = std::min(text.find('\n'), text.size());
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        const size_t equals = line.find('=');
        if (equals == std::string_view::npos)
        {
            continue;
        }
        const std::string_view key = line.substr(0, equals);
        const std::string_view value = line.substr(equals + 1);
        if (key == "files.toolbar")
        {
            Flag(value, &result.toolbar);
        }
        else if (key == "files.statusbar")
        {
            Flag(value, &result.statusbar);
        }
        else if (key == "files.show_count")
        {
            Flag(value, &result.show_count);
        }
        else if (key == "files.show_free")
        {
            Flag(value, &result.show_free);
        }
        else if (key == "files.show_path")
        {
            Flag(value, &result.show_path);
        }
        else if (key == "files.show_size")
        {
            Flag(value, &result.show_size);
        }
        else if (key == "files.view")
        {
            if (value == "icons" || value == "list")
            {
                result.list = value == "list";
            }
        }
        else if (key == "files.sort")
        {
            if (value == "name" || value == "size" || value == "modified")
            {
                result.sort = value == "name"   ? SortKey::Name
                              : value == "size" ? SortKey::Size
                                                : SortKey::Modified;
            }
        }
        else if (key == "files.sort_desc")
        {
            Flag(value, &result.sort_descending);
        }
        else if (key == "files.icon_size")
        {
            int32_t pixels = 0;
            const auto parsed = std::from_chars(value.data(), value.data() + value.size(), pixels);
            if (parsed.ec == std::errc() && parsed.ptr == value.data() + value.size())
            {
                for (size_t index = 0; index < IconSizeCount; ++index)
                {
                    if (IconSizes[index] == pixels)
                    {
                        result.icon_size = index;
                    }
                }
            }
        }
    }
    return result;
}

std::string WithSetting(std::string_view text, std::string_view key, std::string_view value)
{
    std::string out;
    bool replaced = false;
    while (!text.empty())
    {
        const size_t end = std::min(text.find('\n'), text.size());
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        if (line.substr(0, key.size() + 1) == std::string(key) + "=")
        {
            if (!replaced)
            {
                out.append(key).append("=").append(value).append("\n");
            }
            replaced = true;
        }
        else if (!line.empty())
        {
            out.append(line).append("\n");
        }
    }
    if (!replaced)
    {
        out.append(key).append("=").append(value).append("\n");
    }
    return out.size() > PreferencesLimit ? std::string() : out;
}

} // namespace FeatherOS::FilesApp
