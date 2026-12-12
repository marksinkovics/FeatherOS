#include "admin.h"

#include "libc/address_text.h"
#include "user/auth/accounts.h"
#include "user/init_control.h"

namespace FeatherOS::SettingsApp
{

namespace
{

constexpr char Sudo[] = "/system/sudo";
constexpr char Service[] = "/system/service";
constexpr char Sysconf[] = "/system/sysconf";

constexpr AdminRow Rows[AdminActionCount] = {
    {AdminAction::StartService, ValueKind::ServiceName, Service, "start", nullptr, false},
    {AdminAction::StopService, ValueKind::ServiceName, Service, "stop", nullptr, false},
    {AdminAction::RestartService, ValueKind::ServiceName, Service, "restart", nullptr, false},
    {AdminAction::AutologinSet, ValueKind::AccountName, Sysconf, "autologin", nullptr, true},
    {AdminAction::AutologinOff, ValueKind::None, Sysconf, "autologin", "off", true},
    {AdminAction::DnsSet, ValueKind::Address, Sysconf, "dns", nullptr, true},
    {AdminAction::DhcpOn, ValueKind::None, Sysconf, "dhcp", "on", true},
    {AdminAction::DhcpOff, ValueKind::None, Sysconf, "dhcp", "off", true},
};

bool ServiceNameChar(char c, bool first)
{
    const bool alphanumeric =
        (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    return alphanumeric || (!first && (c == '.' || c == '_' || c == '-'));
}

bool ValidServiceName(std::string_view value)
{
    if (value.empty() || value.size() >= User::Init::NameSize)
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

const AdminRow& AdminRowOf(AdminAction action)
{
    return Rows[static_cast<size_t>(action)];
}

bool ValidAdminValue(ValueKind kind, std::string_view value)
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
    }
    return false;
}

bool BuildAdminCommand(AdminAction action, std::string_view value, std::vector<std::string>* argv)
{
    if (static_cast<size_t>(action) >= AdminActionCount)
    {
        return false;
    }
    const AdminRow& row = AdminRowOf(action);
    if (!ValidAdminValue(row.value, value))
    {
        return false;
    }
    argv->assign({Sudo, "-S", row.program, row.verb});
    argv->emplace_back(row.fixed != nullptr ? std::string_view(row.fixed) : value);
    return true;
}

std::string AdminMeaning(AdminAction action, std::string_view value)
{
    const AdminRow& row = AdminRowOf(action);
    const bool named = row.value != ValueKind::None && ValidAdminValue(row.value, value);
    const std::string name(named ? value : std::string_view());
    switch (action)
    {
    case AdminAction::StartService:
        return named ? "Start the service " + name : "Start a service";
    case AdminAction::StopService:
        return named ? "Stop the service " + name : "Stop a service";
    case AdminAction::RestartService:
        return named ? "Restart the service " + name : "Restart a service";
    case AdminAction::AutologinSet:
        return named ? "Log in " + name + " automatically at start"
                     : "Log in a person automatically at start";
    case AdminAction::AutologinOff:
        return "Turn automatic login off";
    case AdminAction::DnsSet:
        return named ? "Use the DNS server " + name : "Use a DNS server";
    case AdminAction::DhcpOn:
        return "Ask DHCP for the network address at start";
    case AdminAction::DhcpOff:
        return "Stop asking DHCP for the network address at start";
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

AdminAvailability AdminAvailabilityOf(AdminAction action, RootKind root)
{
    if (!AdminRowOf(action).persistent)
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

AdminResult AdminConclude(int status, std::string_view output)
{
    AdminResult result;
    if (status == 0)
    {
        result.ok = true;
        return result;
    }
    while (!output.empty() && result.line.empty())
    {
        const size_t end = output.find('\n');
        std::string_view line = output.substr(0, end);
        output.remove_prefix(end == std::string_view::npos ? output.size() : end + 1);
        for (const char c : line)
        {
            if (c >= ' ' && c <= '~' && result.line.size() < AdminLineLimit)
            {
                result.line.push_back(c);
            }
        }
        while (!result.line.empty() && result.line.back() == ' ')
        {
            result.line.pop_back();
        }
        while (!result.line.empty() && result.line.front() == ' ')
        {
            result.line.erase(0, 1);
        }
    }
    if (result.line.empty())
    {
        result.line = status < 0 ? "The command did not finish." : "The command failed.";
    }
    return result;
}

} // namespace FeatherOS::SettingsApp
