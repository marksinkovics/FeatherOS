#include "user/screenshot/note.h"

#include <iterator>

namespace FeatherOS::Screenshot
{

namespace
{

namespace Wire = Desktop::Wire;

std::string_view NextWord(std::string_view* rest)
{
    const size_t start = rest->find_first_not_of(' ');
    if (start == std::string_view::npos)
    {
        *rest = {};
        return {};
    }
    rest->remove_prefix(start);
    const size_t end = rest->find(' ');
    const std::string_view word = rest->substr(0, end);
    rest->remove_prefix(word.size());
    return word;
}

bool Number(std::string_view word, int64_t lowest, int64_t highest, int64_t* value)
{
    const bool negative = !word.empty() && word.front() == '-';
    if (negative)
    {
        word.remove_prefix(1);
    }
    if (word.empty() || word.size() > 10)
    {
        return false;
    }
    int64_t sum = 0;
    for (const char digit : word)
    {
        if (digit < '0' || digit > '9')
        {
            return false;
        }
        sum = sum * 10 + (digit - '0');
    }
    *value = negative ? -sum : sum;
    return *value >= lowest && *value <= highest;
}

bool Signed(std::string_view word, int32_t* value)
{
    int64_t read = 0;
    if (!Number(word, INT32_MIN, INT32_MAX, &read))
    {
        return false;
    }
    *value = static_cast<int32_t>(read);
    return true;
}

constexpr const char* FolderNames[] = {"screenshots", "pictures", "documents", "home"};

} // namespace

const char* FolderName(Folder folder)
{
    return FolderNames[static_cast<size_t>(folder)];
}

bool FolderNamed(std::string_view name, Folder* folder)
{
    for (size_t i = 0; i < std::size(FolderNames); ++i)
    {
        if (name == FolderNames[i])
        {
            *folder = static_cast<Folder>(i);
            return true;
        }
    }
    return false;
}

bool ParseNote(std::string_view text, Note* note)
{
    Note parsed;
    std::string_view rest = text;
    std::string_view word = NextWord(&rest);
    if (word.empty())
    {
        parsed.what.kind = Wire::CaptureScreen;
        *note = parsed;
        return true;
    }
    if (word == "screen")
    {
        parsed.what.kind = Wire::CaptureScreen;
        word = NextWord(&rest);
    }
    else if (word == "rect")
    {
        parsed.what.kind = Wire::CaptureRectangle;
        for (int32_t* field :
             {&parsed.what.x, &parsed.what.y, &parsed.what.width, &parsed.what.height})
        {
            if (!Signed(NextWord(&rest), field))
            {
                return false;
            }
        }
        word = NextWord(&rest);
    }
    else if (word == "window")
    {
        parsed.what.kind = Wire::CaptureWindow;
        int64_t id = 0;
        if (!Number(NextWord(&rest), 0, UINT32_MAX, &id))
        {
            return false;
        }
        parsed.what.window = static_cast<uint32_t>(id);
        word = NextWord(&rest);
        if (word == "noshadow")
        {
            parsed.what.flags = Wire::CaptureNoShadow;
            word = NextWord(&rest);
        }
    }
    else
    {
        return false;
    }
    if (word.starts_with("to="))
    {
        FolderNamed(word.substr(3), &parsed.folder);
        word = NextWord(&rest);
    }
    if (!word.empty() || !Wire::ValidCapture(parsed.what))
    {
        return false;
    }
    *note = parsed;
    return true;
}

std::string FolderPath(std::string_view home, Folder folder)
{
    if (home.empty() || home.front() != '/')
    {
        return {};
    }
    std::string path(home);
    switch (folder)
    {
    case Folder::Screenshots:
        path += "/Screenshots";
        break;
    case Folder::Pictures:
        path += "/Pictures";
        break;
    case Folder::Documents:
        path += "/Documents";
        break;
    case Folder::Home:
        break;
    }
    return path;
}

} // namespace FeatherOS::Screenshot
