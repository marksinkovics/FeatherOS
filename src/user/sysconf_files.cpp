#include "sysconf_files.h"

#include "libc/address_text.h"
#include "user/auth/accounts.h"

#include <stdint.h>

namespace FeatherOS::User::Sysconf
{

namespace
{

constexpr std::string_view ProgramName = "dhcp";

std::string_view Trim(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r'))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
    {
        text.remove_suffix(1);
    }
    return text;
}

// Calls keep(line) for each line, without its newline, and appends the lines it keeps.
template <typename Keep> std::string Filtered(std::string_view text, Keep keep)
{
    std::string out;
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        const std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (keep(line))
        {
            out.append(line);
            out.push_back('\n');
        }
    }
    return out;
}

bool Fits(const std::string& out, size_t limit)
{
    return out.size() <= limit;
}

size_t KeyCount(std::string_view text)
{
    size_t keys = 0;
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        const std::string_view line = Trim(text.substr(0, end));
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        keys += !line.empty() && line.front() != '#';
    }
    return keys;
}

} // namespace

namespace
{

// Replaces every `key` line of /etc/session by one.
Edit SetSessionKey(std::string_view text, std::string_view key, std::string_view value,
                   std::string* out)
{
    if (text.size() > SessionLimit)
    {
        return Edit::TooLarge;
    }
    std::string next =
        Filtered(text, [key](std::string_view line) { return line.substr(0, key.size()) != key; });
    next.append(key);
    next.append(value);
    next.push_back('\n');
    if (!Fits(next, SessionLimit) || KeyCount(next) > SessionKeyLimit)
    {
        return Edit::TooLarge;
    }
    *out = std::move(next);
    return Edit::Done;
}

} // namespace

Edit SetAutologin(std::string_view text, std::string_view value, std::string* out)
{
    if (value != "off" && !Auth::ValidName(value.data(), value.size()))
    {
        return Edit::Refused;
    }
    return SetSessionKey(text, "autologin=", value, out);
}

Edit SetScale(std::string_view text, std::string_view value, std::string* out)
{
    if (value != "100" && value != "125" && value != "150" && value != "200")
    {
        return Edit::Refused;
    }
    return SetSessionKey(text, "scale=", value, out);
}

Edit SetNameserver(std::string_view text, std::string_view address, std::string* out)
{
    uint8_t bytes[16];
    if (!address.empty() && (address.size() >= LibC::Ipv6TextCapacity ||
                             LibC::ParseAddressText(address.data(), address.size(), bytes) == 0))
    {
        return Edit::Refused;
    }
    if (text.size() > ResolverLimit)
    {
        return Edit::TooLarge;
    }
    std::string next;
    if (!address.empty())
    {
        next = "nameserver ";
        next.append(address);
        next.push_back('\n');
    }
    next += Filtered(text,
                     [](std::string_view line)
                     {
                         const std::string_view trimmed = Trim(line);
                         return trimmed.substr(0, 10) != "nameserver" ||
                                (trimmed.size() > 10 && trimmed[10] != ' ' && trimmed[10] != '\t');
                     });
    if (!Fits(next, ResolverLimit))
    {
        return Edit::TooLarge;
    }
    *out = std::move(next);
    return Edit::Done;
}

Edit SetDhcp(std::string_view text, bool on, std::string* out)
{
    if (text.size() > DisabledLimit)
    {
        return Edit::TooLarge;
    }
    std::string next =
        Filtered(text, [](std::string_view line) { return Trim(line) != ProgramName; });
    if (!on)
    {
        next.append(ProgramName);
        next.push_back('\n');
    }
    if (!Fits(next, DisabledLimit))
    {
        return Edit::TooLarge;
    }
    *out = std::move(next);
    return Edit::Done;
}

std::string TemporaryPath(std::string_view path)
{
    std::string temporary(path);
    temporary.append(".sysconf");
    return temporary;
}

bool ReplaceFile(Files& files, const char* path, std::string_view text)
{
    const std::string temporary = TemporaryPath(path);
    files.Remove(temporary.c_str());
    if (!files.WriteNew(temporary.c_str(), text) || !files.Rename(temporary.c_str(), path))
    {
        files.Remove(temporary.c_str());
        return false;
    }
    return true;
}

Outcome Apply(Files& files, Command command, std::string_view value)
{
    const bool session = command == Command::Autologin || command == Command::Scale;
    const char* path = session                   ? SessionPath
                       : command == Command::Dns ? ResolverPath
                                                 : DisabledPath;
    const size_t limit = session                   ? SessionLimit
                         : command == Command::Dns ? ResolverLimit
                                                   : DisabledLimit;
    if (command == Command::Dhcp && value != "on" && value != "off")
    {
        return Outcome::BadValue;
    }
    if (command == Command::Dns)
    {
        // Only the word "auto" asks SetNameserver to remove every line; an empty argument stays a
        // refusal.
        if (value.empty())
        {
            return Outcome::BadValue;
        }
        if (value == "auto")
        {
            value = {};
        }
    }
    std::string text;
    switch (files.Read(path, limit, &text))
    {
    case ReadResult::Done:
        break;
    case ReadResult::Missing:
        text.clear();
        break;
    case ReadResult::TooLarge:
        return Outcome::TooLarge;
    case ReadResult::Failed:
        return Outcome::Unreadable;
    }
    std::string next;
    Edit edit = Edit::Refused;
    switch (command)
    {
    case Command::Autologin:
        edit = SetAutologin(text, value, &next);
        break;
    case Command::Dns:
        edit = SetNameserver(text, value, &next);
        break;
    case Command::Dhcp:
        edit = SetDhcp(text, value == "on", &next);
        break;
    case Command::Scale:
        edit = SetScale(text, value, &next);
        break;
    }
    if (edit == Edit::Refused)
    {
        return Outcome::BadValue;
    }
    if (edit == Edit::TooLarge)
    {
        return Outcome::TooLarge;
    }
    return ReplaceFile(files, path, next) ? Outcome::Done : Outcome::NotWritten;
}

} // namespace FeatherOS::User::Sysconf
