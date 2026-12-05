#include "user/desktop/session/registry.h"

#include "user/command_line.h"
#include "user/desktop/session/control.h"
#include "user/desktop/wire/glyphs.h"
#include "user/desktop/wire/messages.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::Desktop::Session
{

namespace
{

constexpr std::string_view Suffix = ".app";

// The order of security.md 4.6's list; a right's bit is its index.
constexpr std::string_view RightNames[RightCount] = {
    "identity",   "elevate", "signal", "mount", "net-admin", "net-client",
    "net-server", "time",    "power",  "seat",  "service",   "ipc",
};

enum Key : uint32_t
{
    KeyName,
    KeyShort,
    KeyDescription,
    KeyIcon,
    KeyColor,
    KeyCategory,
    KeyCommand,
    KeyKeywords,
    KeyFlags,
    KeyRole,
    KeyRights,
    KeyView,
    KeyCount,
};

constexpr std::string_view KeyNames[KeyCount] = {
    "name",    "short",    "description", "icon", "color",  "category",
    "command", "keywords", "flags",       "role", "rights", "view",
};

bool Fail(std::string* error, const char* text)
{
    if (error != nullptr)
    {
        *error = text;
    }
    return false;
}

std::string_view Trim(std::string_view text)
{
    while (!text.empty() && text.front() == ' ')
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && text.back() == ' ')
    {
        text.remove_suffix(1);
    }
    return text;
}

// The whole file: valid UTF-8, and no control character but the line ends.
bool PlainFile(std::string_view text)
{
    if (!Wire::ValidUtf8(text.data(), text.size()))
    {
        return false;
    }
    for (size_t at = 0; at < text.size(); ++at)
    {
        const auto byte = static_cast<uint8_t>(text[at]);
        if (byte == 0x7F || (byte < 0x20 && byte != '\n' && byte != '\r'))
        {
            return false;
        }
        if (byte == 0xC2 && static_cast<uint8_t>(text[at + 1]) < 0xA0)
        {
            return false;
        }
    }
    return true;
}

// The start of the name as a short name: without leading blanks, at most limit bytes, not ending
// inside a character. The name is valid UTF-8 with a character that is not blank.
std::string ShortFrom(const std::string& name, size_t limit)
{
    size_t start = 0;
    while (start < name.size())
    {
        const size_t used = Wire::Utf8SequenceLength(name.data() + start, name.size() - start);
        if (used == 0 || !Wire::IsBlank(Wire::Utf8CodePoint(name.data() + start, used)))
        {
            break;
        }
        start += used;
    }
    size_t end = start;
    while (end < name.size())
    {
        const size_t used = Wire::Utf8SequenceLength(name.data() + end, name.size() - end);
        if (used == 0 || end + used - start > limit)
        {
            break;
        }
        end += used;
    }
    return name.substr(start, end - start);
}

// Text a person reads in the shell: no character that turns it around or hides in it, and, if
// `shown`, at least one that is not a blank.
bool VisibleText(std::string_view value, bool shown)
{
    bool visible = false;
    for (size_t at = 0; at < value.size();)
    {
        const size_t used = Wire::Utf8SequenceLength(value.data() + at, value.size() - at);
        if (used == 0)
        {
            return false;
        }
        const uint32_t code = Wire::Utf8CodePoint(value.data() + at, used);
        if (Wire::IsDirectionOrInvisible(code))
        {
            return false;
        }
        visible = visible || !Wire::IsBlank(code);
        at += used;
    }
    return visible || !shown;
}

bool ParseColor(std::string_view value, uint32_t* color)
{
    if (value.size() != 7 || value[0] != '#')
    {
        return false;
    }
    uint32_t result = 0;
    for (size_t at = 1; at < 7; ++at)
    {
        const char digit = value[at];
        uint32_t number = 0;
        if (digit >= '0' && digit <= '9')
        {
            number = static_cast<uint32_t>(digit - '0');
        }
        else if (digit >= 'a' && digit <= 'f')
        {
            number = static_cast<uint32_t>(digit - 'a') + 10;
        }
        else if (digit >= 'A' && digit <= 'F')
        {
            number = static_cast<uint32_t>(digit - 'A') + 10;
        }
        else
        {
            return false;
        }
        result = result << 4 | number;
    }
    *color = result;
    return true;
}

bool ParseCategory(std::string_view value, Category* category)
{
    if (value == "System")
    {
        *category = Category::System;
    }
    else if (value == "Accessories")
    {
        *category = Category::Accessories;
    }
    else if (value == "Games")
    {
        *category = Category::Games;
    }
    else if (value == "Settings")
    {
        *category = Category::Settings;
    }
    else
    {
        return false;
    }
    return true;
}

// Words separated by spaces or commas.
template <typename Visit> bool ForEachWord(std::string_view value, Visit visit)
{
    size_t at = 0;
    while (at < value.size())
    {
        while (at < value.size() && (value[at] == ' ' || value[at] == ','))
        {
            ++at;
        }
        const size_t start = at;
        while (at < value.size() && value[at] != ' ' && value[at] != ',')
        {
            ++at;
        }
        if (at > start && !visit(value.substr(start, at - start)))
        {
            return false;
        }
    }
    return true;
}

bool ParseFlags(std::string_view value, uint32_t* flags)
{
    uint32_t result = 0;
    const bool ok = ForEachWord(value,
                                [&result](std::string_view word)
                                {
                                    if (word == "single")
                                    {
                                        result |= AppSingle;
                                    }
                                    else if (word == "hidden")
                                    {
                                        result |= AppHidden;
                                    }
                                    else if (word == "full-screen")
                                    {
                                        result |= AppFullScreen;
                                    }
                                    else
                                    {
                                        return false;
                                    }
                                    return true;
                                });
    *flags = result;
    return ok;
}

bool ParseRights(std::string_view value, uint32_t* rights)
{
    if (value == "all")
    {
        *rights = RightsAll;
        return true;
    }
    if (value == "none")
    {
        *rights = 0;
        return true;
    }
    uint32_t result = 0;
    size_t at = 0;
    while (at <= value.size())
    {
        size_t end = value.find(',', at);
        if (end == std::string_view::npos)
        {
            end = value.size();
        }
        const std::string_view name = value.substr(at, end - at);
        bool known = false;
        for (uint32_t bit = 0; bit < RightCount; ++bit)
        {
            if (name == RightNames[bit])
            {
                result |= 1U << bit;
                known = true;
                break;
            }
        }
        if (!known)
        {
            return false;
        }
        at = end + 1;
    }
    *rights = result;
    return true;
}

bool ValidCommand(std::string_view command)
{
    if (command.empty() || command.size() > MaxCommandBytes)
    {
        return false;
    }
    char line[MaxCommandBytes + 1];
    for (size_t at = 0; at < command.size(); ++at)
    {
        line[at] = command[at];
    }
    line[command.size()] = 0;
    char* words[MaxCommandWords + 1];
    size_t count = 0;
    if (User::SplitCommandLine(line, words, MaxCommandWords + 1, &count) !=
            User::SplitResult::Done ||
        count == 0)
    {
        return false;
    }
    return NormalAbsolutePath(words[0]);
}

// `<path>:<rwx>,...`: at most 8 entries, each an absolute path and one to three of r, w, x.
bool ValidView(std::string_view view)
{
    if (view.empty())
    {
        return true;
    }
    size_t entries = 0;
    size_t at = 0;
    while (at <= view.size())
    {
        size_t end = view.find(',', at);
        if (end == std::string_view::npos)
        {
            end = view.size();
        }
        const std::string_view entry = view.substr(at, end - at);
        const size_t colon = entry.rfind(':');
        if (++entries > MaxViewEntries || colon == std::string_view::npos || entry.empty() ||
            entry[0] != '/' || entry.find("..") != std::string_view::npos)
        {
            return false;
        }
        const std::string_view access = entry.substr(colon + 1);
        if (access.empty() || access.size() > 3)
        {
            return false;
        }
        uint32_t seen = 0;
        for (const char letter : access)
        {
            const uint32_t bit = letter == 'r' ? 1 : letter == 'w' ? 2 : letter == 'x' ? 4 : 0;
            if (bit == 0 || (seen & bit) != 0)
            {
                return false;
            }
            seen |= bit;
        }
        at = end + 1;
    }
    return true;
}

// Sets the entry's field for a known key. A text key's length is the key's bound.
bool Apply(Key key, std::string_view value, AppEntry* entry, const char** problem)
{
    const auto text = [&](std::string* field, size_t limit, const char* message)
    {
        if (value.size() > limit)
        {
            *problem = message;
            return false;
        }
        field->assign(value.data(), value.size());
        return true;
    };
    switch (key)
    {
    case KeyName:
        if (!VisibleText(value, true) && !value.empty())
        {
            *problem = "bad name";
            return false;
        }
        return text(&entry->name, MaxNameBytes, "name too long");
    case KeyShort:
        if (!VisibleText(value, true) && !value.empty())
        {
            *problem = "bad short name";
            return false;
        }
        return text(&entry->short_name, MaxShortBytes, "short name too long");
    case KeyDescription:
        if (!VisibleText(value, false))
        {
            *problem = "bad description";
            return false;
        }
        return text(&entry->description, MaxDescriptionBytes, "description too long");
    case KeyKeywords:
        return text(&entry->keywords, MaxKeywordsBytes, "keywords too long");
    case KeyIcon:
        if (!value.empty())
        {
            entry->glyph = Wire::GlyphByName(value.data(), value.size());
            if (entry->glyph == 0)
            {
                *problem = "unknown icon";
                return false;
            }
        }
        return true;
    case KeyColor:
        if (!value.empty() && !ParseColor(value, &entry->color))
        {
            *problem = "bad color";
            return false;
        }
        return true;
    case KeyCategory:
        if (!value.empty() && !ParseCategory(value, &entry->category))
        {
            *problem = "unknown category";
            return false;
        }
        return true;
    case KeyCommand:
        if (value.empty())
        {
            return true;
        }
        if (!ValidCommand(value))
        {
            *problem = "bad command";
            return false;
        }
        entry->command.assign(value.data(), value.size());
        return true;
    case KeyFlags:
        if (!ParseFlags(value, &entry->flags))
        {
            *problem = "unknown flag";
            return false;
        }
        return true;
    case KeyRole:
        if (value.empty())
        {
            entry->role = 0;
        }
        else if (value == "settings")
        {
            entry->role = RoleSettings;
        }
        else
        {
            *problem = "unknown role";
            return false;
        }
        return true;
    case KeyRights:
        // A present key names something; an absent one is `all`.
        if (!ParseRights(value, &entry->rights))
        {
            *problem = "bad rights";
            return false;
        }
        return true;
    case KeyView:
        if (value.size() > MaxViewBytes || !ValidView(value))
        {
            *problem = "bad view";
            return false;
        }
        entry->view.assign(value.data(), value.size());
        return true;
    case KeyCount:
        break;
    }
    return true;
}

} // namespace

bool ValidAppId(std::string_view id)
{
    if (id.empty() || id.size() > MaxIdLength || id[0] == '.')
    {
        return false;
    }
    for (const char letter : id)
    {
        const bool ok = (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9') ||
                        letter == '-' || letter == '.';
        if (!ok)
        {
            return false;
        }
    }
    return true;
}

bool NormalAbsolutePath(std::string_view path)
{
    if (path.size() < 2 || path[0] != '/' || path.back() == '/')
    {
        return false;
    }
    size_t at = 1;
    while (at <= path.size())
    {
        size_t end = path.find('/', at);
        if (end == std::string_view::npos)
        {
            end = path.size();
        }
        const std::string_view part = path.substr(at, end - at);
        if (part.empty() || part == "." || part == "..")
        {
            return false;
        }
        at = end + 1;
    }
    return true;
}

bool ParseAppEntry(std::string_view id, std::string_view text, AppEntry* entry, std::string* error)
{
    if (!ValidAppId(id))
    {
        return Fail(error, "bad id");
    }
    if (text.size() > MaxEntryBytes)
    {
        return Fail(error, "file too long");
    }
    if (!PlainFile(text))
    {
        return Fail(error, "not plain UTF-8 text");
    }
    AppEntry result;
    result.id.assign(id.data(), id.size());
    result.glyph = Wire::GlyphByName("shapes", 6);
    uint32_t seen = 0;
    size_t lines = 0;
    size_t at = 0;
    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos)
        {
            end = text.size();
        }
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        if (++lines > MaxEntryLines)
        {
            return Fail(error, "too many lines");
        }
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1);
        }
        if (line.size() > MaxEntryLineBytes)
        {
            return Fail(error, "line too long");
        }
        if (line.find('\r') != std::string_view::npos)
        {
            return Fail(error, "stray carriage return");
        }
        if (line.empty() || line[0] == '#')
        {
            continue;
        }
        const size_t equals = line.find('=');
        if (equals == std::string_view::npos || equals == 0)
        {
            return Fail(error, "line without a key");
        }
        const std::string_view name = line.substr(0, equals);
        const std::string_view value = Trim(line.substr(equals + 1));
        for (uint32_t key = 0; key < KeyCount; ++key)
        {
            if (name != KeyNames[key])
            {
                continue;
            }
            if ((seen & (1U << key)) != 0)
            {
                return Fail(error, "duplicate key");
            }
            seen |= 1U << key;
            const char* problem = "bad value";
            if (!Apply(static_cast<Key>(key), value, &result, &problem))
            {
                return Fail(error, problem);
            }
            break;
        }
    }
    if (result.name.empty())
    {
        return Fail(error, "missing name");
    }
    if (result.command.empty())
    {
        return Fail(error, "missing command");
    }
    if (result.short_name.empty())
    {
        result.short_name = ShortFrom(result.name, MaxShortBytes);
    }
    *entry = std::move(result);
    return true;
}

void Registry::Load(FileSource& source)
{
    m_entries.clear();
    m_problems.clear();
    std::vector<std::string> names;
    if (!source.List(&names, MaxListedNames))
    {
        m_problems.push_back("the app folder cannot be read");
        return;
    }
    if (names.size() > MaxListedNames)
    {
        names.resize(MaxListedNames);
        m_problems.push_back("more names than the registry reads");
    }
    std::vector<std::string> files;
    size_t foreign = 0;
    for (const std::string& name : names)
    {
        const bool app = name.size() > Suffix.size() &&
                         std::string_view(name).substr(name.size() - Suffix.size()) == Suffix;
        if (app && ValidAppId(std::string_view(name).substr(0, name.size() - Suffix.size())))
        {
            files.push_back(name);
        }
        else if (app)
        {
            ++foreign;
        }
    }
    if (foreign != 0)
    {
        m_problems.push_back("files with a bad id were skipped");
    }
    std::sort(files.begin(), files.end());
    files.erase(std::unique(files.begin(), files.end()), files.end());
    for (size_t index = 0; index < files.size(); ++index)
    {
        if (m_entries.size() == MaxRegistryEntries)
        {
            m_problems.push_back("more apps than the registry holds");
            break;
        }
        const std::string& file = files[index];
        const std::string id = file.substr(0, file.size() - Suffix.size());
        std::string bytes;
        std::string error;
        AppEntry entry;
        if (!source.Read(file, &bytes, MaxEntryBytes))
        {
            m_problems.push_back(id + ".app: cannot be read");
        }
        else if (!ParseAppEntry(id, bytes, &entry, &error))
        {
            std::string line = id;
            line += ".app: ";
            line += error;
            m_problems.push_back(std::move(line));
        }
        else
        {
            m_entries.push_back(std::move(entry));
        }
    }
}

const std::vector<AppEntry>& Registry::Entries() const
{
    return m_entries;
}

const AppEntry* Registry::Find(std::string_view id) const
{
    for (const AppEntry& entry : m_entries)
    {
        if (entry.id == id)
        {
            return &entry;
        }
    }
    return nullptr;
}

const std::vector<std::string>& Registry::Problems() const
{
    return m_problems;
}

} // namespace FeatherOS::Desktop::Session
