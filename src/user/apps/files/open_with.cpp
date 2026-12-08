#include "user/apps/files/open_with.h"

#include "user/text/utf8.h"

namespace FeatherOS::FilesApp
{

namespace
{

bool EndsWithAnyCase(std::string_view name, std::string_view ending)
{
    if (name.size() < ending.size())
    {
        return false;
    }
    const std::string_view tail = name.substr(name.size() - ending.size());
    for (size_t index = 0; index < ending.size(); ++index)
    {
        const char letter = tail[index] >= 'A' && tail[index] <= 'Z'
                                ? static_cast<char>(tail[index] + 32)
                                : tail[index];
        if (letter != ending[index])
        {
            return false;
        }
    }
    return true;
}

bool PlainText(std::string_view head)
{
    Text::Utf8Units units;
    Text::Utf8Unit out[Text::Utf8Units::MaximumUnits];
    for (const char byte : head)
    {
        if (byte == '\0')
        {
            return false;
        }
        const size_t count = units.Push(static_cast<uint8_t>(byte), out);
        for (size_t index = 0; index < count; ++index)
        {
            if (!out[index].valid)
            {
                return false;
            }
        }
    }
    return !units.Pending() || head.size() >= HeadBytes;
}

} // namespace

OpenKind Classify(std::string_view name, std::string_view head)
{
    for (const std::string_view ending : {".txt", ".conf", ".md", ".log"})
    {
        if (EndsWithAnyCase(name, ending) && name.size() > ending.size())
        {
            return OpenKind::Text;
        }
    }
    if (name.find('.') == std::string_view::npos && !name.empty() && PlainText(head))
    {
        return OpenKind::Text;
    }
    return OpenKind::None;
}

const char* NoAppSentence()
{
    return "No app opens this file";
}

} // namespace FeatherOS::FilesApp
