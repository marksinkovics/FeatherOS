#include "system_rows.h"

#include "user/auth/accounts.h"
#include "user/desktop/session/autologin.h"
#include "user/desktop/session/session_config.h"

#include <utility>

namespace FeatherOS::SettingsApp
{

namespace Admin = User::Admin;
namespace Init = User::Init;

namespace
{

constexpr std::string_view ServicePrefix = "service:";
constexpr size_t TokenLimit = 64;
constexpr std::string_view SystemAccount =
    "Change this account's password with passwd in Terminal.";
constexpr std::string_view NotFirstPerson =
    "Only the first person of this computer can log in automatically.";

std::string_view Word(std::string_view* line)
{
    while (!line->empty() && (line->front() == ' ' || line->front() == '\t'))
    {
        line->remove_prefix(1);
    }
    size_t end = 0;
    while (end < line->size() && (*line)[end] != ' ' && (*line)[end] != '\t' &&
           (*line)[end] != '\r')
    {
        ++end;
    }
    const std::string_view word = line->substr(0, end);
    line->remove_prefix(end);
    return word;
}

bool Printable(std::string_view text)
{
    for (const char c : text)
    {
        if (c < 0x21 || c > 0x7e)
        {
            return false;
        }
    }
    return true;
}

std::string FirstNameServer(std::string_view text)
{
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
        if (Word(&line) != "nameserver")
        {
            continue;
        }
        const std::string_view address = Word(&line);
        if (!address.empty() && address.size() <= TokenLimit && Printable(address))
        {
            return std::string(address);
        }
    }
    return {};
}

uint32_t FirstPersonOf(std::string_view passwd)
{
    uint32_t first = 0xffffffffu;
    const char* cursor = passwd.data();
    size_t lines = 0;
    User::Auth::PasswdEntry entry;
    for (;;)
    {
        const User::Auth::Next next =
            User::Auth::NextPasswd(&cursor, passwd.data() + passwd.size(), &lines, &entry);
        if (next == User::Auth::Next::End || next == User::Auth::Next::TooMany)
        {
            return first;
        }
        if (next == User::Auth::Next::Entry && entry.uid >= User::Auth::FirstPersonId &&
            entry.uid < first)
        {
            first = entry.uid;
        }
    }
}

std::string_view Trimmed(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
    {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
    {
        text.remove_suffix(1);
    }
    return text;
}

} // namespace

SystemFacts MakeSystemFacts(const Facts& facts, bool services_known,
                            std::vector<Init::Entry> services)
{
    SystemFacts system;
    system.services_known = services_known;
    system.services = std::move(services);
    system.root = Admin::RootKindOf(facts.mounts);
    system.name_server = FirstNameServer(facts.resolv_conf);
    // The session's own reader, so that the switch agrees with what logs in.
    const Desktop::Session::AutologinSetting setting =
        Desktop::Session::ParseAutologin(facts.session);
    if (setting.key == Desktop::Session::AutologinKey::Name)
    {
        system.autologin = setting.name;
    }
    system.scale = std::to_string(Desktop::Session::SessionScale(facts.session) / 10);
    system.uid = facts.uid;
    system.first_person = FirstPersonOf(facts.passwd);
    User::Auth::PasswdEntry entry;
    if (User::Auth::FindPasswdById(facts.passwd.data(), facts.passwd.size(), facts.uid, &entry))
    {
        system.person_known = true;
        system.person = entry.name;
        system.full_name = entry.full_name;
        User::Auth::GroupEntry group;
        system.administrator = entry.gid == User::Auth::AdminGroup ||
                               (User::Auth::FindGroupById(facts.group.data(), facts.group.size(),
                                                          User::Auth::AdminGroup, &group) &&
                                User::Auth::HasMember(group, entry.name));
    }
    return system;
}

const Init::Entry* FindService(const SystemFacts& facts, std::string_view name)
{
    for (const Init::Entry& entry : facts.services)
    {
        if (std::string_view(entry.name) == name)
        {
            return &entry;
        }
    }
    return nullptr;
}

std::string_view ServiceOf(std::string_view admin)
{
    for (const std::string_view fixed : {"dhcp", "httpd", "ntp"})
    {
        if (admin == fixed)
        {
            return fixed;
        }
    }
    if (admin.substr(0, ServicePrefix.size()) == ServicePrefix)
    {
        const std::string_view name = admin.substr(ServicePrefix.size());
        if (Admin::ValidValue(Admin::ValueKind::ServiceName, name))
        {
            return name;
        }
    }
    return {};
}

RowShow RowValue(std::string_view admin, const SystemFacts& facts)
{
    RowShow show;
    Admin::Action probe = Admin::Action::ServiceOn;
    const std::string_view service = ServiceOf(admin);
    if (!service.empty())
    {
        show.known = true;
        const Init::Entry* entry = FindService(facts, service);
        show.value =
            entry != nullptr && (entry->flags & Init::FlagEnabledAtBoot) != 0 ? "on" : "off";
        if (!facts.services_known)
        {
            show.reason = "init did not answer.";
        }
        else if (entry == nullptr)
        {
            show.reason = "The service " + std::string(service) + " is not installed.";
        }
        else if ((entry->flags & Init::FlagCore) != 0)
        {
            show.reason = "Needed by the system.";
        }
    }
    else if (admin == "dns")
    {
        show.known = true;
        show.value = facts.name_server;
        probe = Admin::Action::DnsSet;
    }
    else if (admin == "autologin")
    {
        show.known = true;
        const bool first = facts.uid == facts.first_person;
        show.value = first && facts.person_known && facts.autologin == facts.person ? "on" : "off";
        probe = Admin::Action::AutologinSet;
        if (facts.uid < User::Auth::FirstPersonId)
        {
            show.reason = SystemAccount;
        }
        else if (!facts.person_known)
        {
            show.reason = "Your account was not found.";
        }
        else if (!first)
        {
            show.reason = NotFirstPerson;
        }
    }
    else if (admin == "timezone")
    {
        show.known = true;
        probe = Admin::Action::ZoneSet;
    }
    else if (admin == "scale")
    {
        show.known = true;
        show.value = facts.scale;
        probe = Admin::Action::ScaleSet;
    }
    else if (admin == "password")
    {
        show.known = true;
        probe = Admin::Action::ChangePassword;
        // `passwd -S` as root reads no current password, so the feed would be taken wrongly.
        if (facts.uid < User::Auth::FirstPersonId)
        {
            show.reason = SystemAccount;
        }
    }
    if (!show.known)
    {
        return show;
    }
    const Admin::Availability availability = Admin::AvailabilityOf(probe, facts.root);
    if (!availability.allowed)
    {
        if (show.reason.empty())
        {
            show.reason = std::string(availability.note);
        }
    }
    else if (show.reason.empty())
    {
        show.note = std::string(availability.note);
    }
    return show;
}

RowAsk RowRequest(std::string_view admin, bool on, std::string_view text)
{
    RowAsk ask;
    const std::string_view service = ServiceOf(admin);
    if (!service.empty())
    {
        ask.action = on ? Admin::Action::ServiceOn : Admin::Action::ServiceOff;
        ask.value = std::string(service);
        ask.ok = true;
    }
    else if (admin == "dns")
    {
        const std::string_view address = Trimmed(text);
        if (address.empty())
        {
            ask.action = Admin::Action::DnsAutomatic;
            ask.ok = true;
        }
        else if (Admin::ValidValue(Admin::ValueKind::Address, address))
        {
            ask.action = Admin::Action::DnsSet;
            ask.value = std::string(address);
            ask.ok = true;
        }
        else
        {
            ask.error = "Not an IPv4 or IPv6 address.";
        }
    }
    else if (admin == "timezone")
    {
        if (Admin::ValidValue(Admin::ValueKind::ZoneName, text))
        {
            ask.action = Admin::Action::ZoneSet;
            ask.value = std::string(text);
            ask.ok = true;
        }
        else
        {
            ask.error = "Choose a zone from the list.";
        }
    }
    else if (admin == "scale")
    {
        if (Admin::ValidValue(Admin::ValueKind::Scale, text))
        {
            ask.action = Admin::Action::ScaleSet;
            ask.value = std::string(text);
            ask.ok = true;
        }
        else
        {
            ask.error = "Choose a scale from the list.";
        }
    }
    else if (admin == "password")
    {
        ask.action = Admin::Action::ChangePassword;
        ask.ok = true;
    }
    else if (admin == "autologin")
    {
        if (!on)
        {
            ask.action = Admin::Action::AutologinOff;
            ask.ok = true;
        }
        else if (Admin::ValidValue(Admin::ValueKind::AccountName, text))
        {
            ask.action = Admin::Action::AutologinSet;
            ask.value = std::string(text);
            ask.ok = true;
        }
        else
        {
            ask.error = "Your account was not found.";
        }
    }
    return ask;
}

} // namespace FeatherOS::SettingsApp
