#include "user/admin_actions.h"

#include "libc/address_text.h"
#include "libc/tz.h"
#include "user/auth/accounts.h"
#include "user/desktop/session/removable.h"
#include "user/init_control.h"

namespace FeatherOS::User::Admin
{

namespace
{

constexpr char Sudo[] = "/system/sudo";
constexpr char Service[] = "/system/service";
constexpr char Sysconf[] = "/system/sysconf";
constexpr char Passwd[] = "/system/passwd";
constexpr char Eject[] = "/system/eject";
constexpr char Timezone[] = "/system/timezone";

constexpr Row Rows[ActionCount] = {
    {Action::StartService, ValueKind::ServiceName, Service, "start", nullptr, false, true},
    {Action::StopService, ValueKind::ServiceName, Service, "stop", nullptr, false, true},
    {Action::RestartService, ValueKind::ServiceName, Service, "restart", nullptr, false, true},
    {Action::ServiceOn, ValueKind::ServiceName, Service, "on", nullptr, true, true},
    {Action::ServiceOff, ValueKind::ServiceName, Service, "off", nullptr, true, true},
    {Action::AutologinSet, ValueKind::AccountName, Sysconf, "autologin", nullptr, true, true},
    {Action::AutologinOff, ValueKind::None, Sysconf, "autologin", "off", true, true},
    {Action::DnsSet, ValueKind::Address, Sysconf, "dns", nullptr, true, true},
    {Action::DnsAutomatic, ValueKind::None, Sysconf, "dns", "auto", true, true},
    {Action::ChangePassword, ValueKind::None, Passwd, "-S", nullptr, true, false},
    {Action::EjectDisk, ValueKind::DiskName, Eject, nullptr, nullptr, false, true},
    {Action::ZoneSet, ValueKind::ZoneName, Timezone, nullptr, nullptr, true, true},
    {Action::ScaleSet, ValueKind::Scale, Sysconf, "scale", nullptr, true, true},
};

bool ServiceNameChar(char c, bool first)
{
    const bool alphanumeric =
        (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    return alphanumeric || (!first && (c == '.' || c == '_' || c == '-'));
}

bool ValidServiceName(std::string_view value)
{
    if (value.empty() || value.size() >= Init::NameSize)
    {
        return false;
    }
    for (size_t at = 0; at < value.size(); ++at)
    {
        if (!ServiceNameChar(value[at], at == 0))
        {
            return false;
        }
    }
    return true;
}

bool ValidAddress(std::string_view value)
{
    uint8_t bytes[16];
    return value.size() < LibC::Ipv6TextCapacity &&
           LibC::ParseAddressText(value.data(), value.size(), bytes) != 0;
}

// `list` and an option are what `timezone` would take as something other than a zone.
bool ValidZone(std::string_view value)
{
    return value != "list" && !value.starts_with('-') &&
           value.find('\0') == std::string_view::npos &&
           LibC::Tz::ValidZoneName(std::string(value).c_str());
}

std::string_view Word(std::string_view* line)
{
    while (!line->empty() && (line->front() == ' ' || line->front() == '\t'))
    {
        line->remove_prefix(1);
    }
    size_t end = 0;
    while (end < line->size() && (*line)[end] != ' ' && (*line)[end] != '\t')
    {
        ++end;
    }
    const std::string_view word = line->substr(0, end);
    line->remove_prefix(end);
    return word;
}

} // namespace

const Row& RowOf(Action action)
{
    return Rows[static_cast<size_t>(action)];
}

bool ValidValue(ValueKind kind, std::string_view value)
{
    switch (kind)
    {
    case ValueKind::None:
        return value.empty();
    case ValueKind::ServiceName:
        return ValidServiceName(value);
    case ValueKind::AccountName:
        return value != "off" && User::Auth::ValidName(value.data(), value.size());
    case ValueKind::Address:
        return ValidAddress(value);
    case ValueKind::DiskName:
        return Desktop::Session::ValidDiskName(value);
    case ValueKind::ZoneName:
        return ValidZone(value);
    case ValueKind::Scale:
        return value == "100" || value == "125" || value == "150" || value == "200";
    }
    return false;
}

bool BuildCommand(Action action, std::string_view value, std::vector<std::string>* argv)
{
    if (static_cast<size_t>(action) >= ActionCount)
    {
        return false;
    }
    const Row& row = RowOf(action);
    if (!ValidValue(row.value, value))
    {
        return false;
    }
    argv->clear();
    if (row.elevated)
    {
        argv->assign({Sudo, "-S"});
    }
    argv->emplace_back(row.program);
    if (row.verb != nullptr)
    {
        argv->emplace_back(row.verb);
    }
    if (row.fixed != nullptr)
    {
        argv->emplace_back(row.fixed);
    }
    else if (row.value != ValueKind::None)
    {
        argv->emplace_back(value);
    }
    return true;
}

std::string Meaning(Action action, std::string_view value)
{
    const Row& row = RowOf(action);
    const bool named = row.value != ValueKind::None && ValidValue(row.value, value);
    const std::string name(named ? value : std::string_view());
    switch (action)
    {
    case Action::StartService:
        return named ? "Start the service " + name : "Start a service";
    case Action::StopService:
        return named ? "Stop the service " + name : "Stop a service";
    case Action::RestartService:
        return named ? "Restart the service " + name : "Restart a service";
    case Action::ServiceOn:
        return named ? "Turn on the service " + name + " now and at start"
                     : "Turn on a service now and at start";
    case Action::ServiceOff:
        return named ? "Turn off the service " + name + " now and at start"
                     : "Turn off a service now and at start";
    case Action::AutologinSet:
        return named ? "Log in " + name + " automatically at start"
                     : "Log in a person automatically at start";
    case Action::AutologinOff:
        return "Turn automatic login off";
    case Action::DnsSet:
        return named ? "Use the DNS server " + name : "Use a DNS server";
    case Action::DnsAutomatic:
        return "Use the DNS server that DHCP gives";
    case Action::ChangePassword:
        return "Change your password";
    case Action::EjectDisk:
        return named ? "Eject the disk " + name : "Eject a disk";
    case Action::ZoneSet:
        return named ? "Set the time zone to " + name : "Set the time zone";
    case Action::ScaleSet:
        return named ? "Set the interface scale to " + name + "%" : "Set the interface scale";
    }
    return {};
}

RootKind RootKindOf(std::string_view mounts)
{
    RootKind kind = RootKind::Writable;
    while (!mounts.empty())
    {
        const size_t end = mounts.find('\n');
        std::string_view line = mounts.substr(0, end);
        mounts.remove_prefix(end == std::string_view::npos ? mounts.size() : end + 1);
        Word(&line);
        const std::string_view point = Word(&line);
        const std::string_view type = Word(&line);
        const std::string_view options = Word(&line);
        if (point != "/")
        {
            continue;
        }
        if (type == "tmpfs")
        {
            kind = RootKind::Ram;
        }
        else
        {
            kind = options.substr(0, 2) == "ro" ? RootKind::ReadOnly : RootKind::Writable;
        }
    }
    return kind;
}

Availability AvailabilityOf(Action action, RootKind root)
{
    if (!RowOf(action).persistent)
    {
        return {true, {}};
    }
    switch (root)
    {
    case RootKind::Writable:
        return {true, {}};
    case RootKind::Ram:
        return {true, "The change is lost when the computer restarts."};
    case RootKind::ReadOnly:
        return {false, "The system disk is read only, so the change is refused."};
    }
    return {false, {}};
}

} // namespace FeatherOS::User::Admin
