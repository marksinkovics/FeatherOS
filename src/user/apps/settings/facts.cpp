#include "facts.h"

#include "system_rows.h"

#include "user/apps/files/format.h"
#include "user/desktop/session/removable.h"

#include <stdio.h>

#include <algorithm>
#include <array>
#include <string_view>

namespace FeatherOS::SettingsApp
{

namespace SP = Desktop::SettingsPanes;

namespace
{

constexpr std::string_view Unavailable = SP::NotAvailableYet;

std::vector<std::string_view> Words(std::string_view line)
{
    std::vector<std::string_view> words;
    size_t at = 0;
    while (at < line.size())
    {
        while (at < line.size() && (line[at] == ' ' || line[at] == '\t'))
        {
            ++at;
        }
        const size_t start = at;
        while (at < line.size() && line[at] != ' ' && line[at] != '\t')
        {
            ++at;
        }
        if (at > start)
        {
            words.push_back(line.substr(start, at - start));
        }
    }
    return words;
}

std::vector<std::string_view> Lines(const std::string& text)
{
    std::vector<std::string_view> lines;
    std::string_view rest = text;
    while (!rest.empty())
    {
        const size_t end = rest.find('\n');
        lines.push_back(rest.substr(0, end));
        rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
    }
    return lines;
}

bool Number(std::string_view text, uint64_t* value)
{
    if (text.empty() || text.size() > 18)
    {
        return false;
    }
    uint64_t result = 0;
    for (const char digit : text)
    {
        if (digit < '0' || digit > '9')
        {
            return false;
        }
        result = result * 10 + static_cast<uint64_t>(digit - '0');
    }
    *value = result;
    return true;
}

bool IsKind(std::string_view word)
{
    constexpr std::array<std::string_view, 4> Kinds = {"virtio", "usb", "nvme", "ahci"};
    return std::find(Kinds.begin(), Kinds.end(), word) != Kinds.end();
}

struct Mount
{
    std::string_view source;
    std::string point;
    std::string_view type;
    bool read_only = false;
};

std::vector<Mount> ParseMounts(const std::string& text)
{
    std::vector<Mount> mounts;
    for (const std::string_view line : Lines(text))
    {
        const auto words = Words(line);
        if (words.size() >= 4)
        {
            mounts.push_back({words[0], Desktop::Session::UnescapeWord(words[1]), words[2],
                              words[3].substr(0, 2) == "ro"});
        }
    }
    return mounts;
}

std::string Sized(uint64_t kibibytes)
{
    return FilesApp::FormatSize(kibibytes * 1024);
}

std::string Joined(const std::vector<std::string>& items)
{
    std::string text;
    for (const std::string& item : items)
    {
        text += text.empty() ? "" : ", ";
        text += item;
    }
    return text;
}

} // namespace

bool FactValue(const std::string& text, std::string_view key, uint64_t* value)
{
    for (const std::string_view line : Lines(text))
    {
        const size_t colon = line.find(':');
        if (colon != std::string_view::npos && line.substr(0, colon) == key)
        {
            const auto words = Words(line.substr(colon + 1));
            return !words.empty() && Number(words[0], value);
        }
    }
    return false;
}

std::vector<InfoRow> DiskRows(const Facts& facts)
{
    std::vector<InfoRow> rows;
    const std::vector<Mount> mounts = ParseMounts(facts.mounts);
    bool removable_disk = false;
    for (const std::string_view line : Lines(facts.partitions))
    {
        const auto words = Words(line);
        uint64_t kibibytes = 0;
        if (words.size() < 4 || !Number(words[1], &kibibytes))
        {
            continue;
        }
        const std::string name(words[0]);
        if (IsKind(words[3]))
        {
            std::string state = std::string(words[3]) + ", " + Sized(kibibytes);
            for (size_t at = 4; at < words.size(); ++at)
            {
                if (words[at] != "rw")
                {
                    state += words[at] == "ro" ? ", read only" : ", " + std::string(words[at]);
                }
            }
            const bool removable = words.size() > 4 && words[4] == "removable" &&
                                   std::find(words.begin(), words.end(), "ejected") == words.end();
            removable_disk = removable;
            rows.push_back({name, state, true, removable ? name : std::string()});
            continue;
        }
        std::string state =
            (words[3] == "-" ? std::string("unknown file system") : std::string(words[3])) + ", " +
            Sized(kibibytes) + ", ";
        const auto found = std::find_if(mounts.begin(), mounts.end(),
                                        [&](const Mount& mount) { return mount.source == name; });
        state += found == mounts.end() ? "not mounted"
                                       : "mounted on " + found->point +
                                             (found->read_only ? ", read only" : ", read-write");
        InfoRow row{name, state, false};
        if (removable_disk && words[3] != "-")
        {
            if (found == mounts.end())
            {
                row.mount = name;
            }
            else if (Desktop::Session::IsMediaMountPoint(found->point))
            {
                row.unmount = name;
            }
        }
        rows.push_back(row);
    }
    if (rows.empty())
    {
        rows.push_back(
            {"Disks", facts.partitions.empty() ? std::string(Unavailable) : "None found", false});
    }
    return rows;
}

std::vector<InfoRow> DisplayRows(const Facts& facts)
{
    std::vector<InfoRow> rows;
    rows.push_back({"Resolution",
                    facts.width == 0 || facts.height == 0
                        ? std::string(Unavailable)
                        : std::to_string(facts.width) + " x " + std::to_string(facts.height),
                    false});
    rows.push_back(
        {"Interface scale",
         facts.scale == 0 ? std::string(Unavailable) : std::to_string(facts.scale / 10) + "%",
         false});
    rows.push_back({"Night tint", std::string(Unavailable), false});
    return rows;
}

std::vector<InfoRow> NetworkRows(const Facts& facts)
{
    const NetworkState& network = facts.network;
    if (!network.known)
    {
        return {{"Ethernet", std::string(Unavailable), false}};
    }
    std::vector<InfoRow> rows;
    rows.push_back({"Ethernet", network.link_up ? "Connected" : "Not connected", true});
    rows.push_back(
        {"Addresses", network.addresses.empty() ? "None" : Joined(network.addresses), false});
    if (!network.gateway.empty())
    {
        rows.push_back({"Gateway", network.gateway, false});
    }
    if (!network.name_servers.empty())
    {
        rows.push_back({"DNS", Joined(network.name_servers), false});
    }
    if (!network.mac.empty())
    {
        rows.push_back({"MAC address", network.mac, false});
    }
    return rows;
}

std::vector<InfoRow> AboutRows(const Facts& facts)
{
    std::vector<InfoRow> rows;
    rows.push_back({"System", "FeatherOS", false});
    rows.push_back({"Version", std::string(Unavailable), false});
    rows.push_back({"Architecture",
                    facts.architecture.empty() ? std::string(Unavailable) : facts.architecture,
                    false});
    uint64_t value = 0;
    rows.push_back(
        {"Processors",
         FactValue(facts.stat, "Cpus", &value) ? std::to_string(value) : std::string(Unavailable),
         false});
    std::string memory(Unavailable);
    if (FactValue(facts.meminfo, "MemTotal", &value))
    {
        memory = Sized(value);
        uint64_t free = 0;
        if (FactValue(facts.meminfo, "MemFree", &free))
        {
            memory += ", " + Sized(free) + " free";
        }
    }
    rows.push_back({"Memory", memory, false});
    std::string root(Unavailable);
    for (const Mount& mount : ParseMounts(facts.mounts))
    {
        if (mount.point == "/")
        {
            root = std::string(mount.source) + ", " + std::string(mount.type);
            break;
        }
    }
    rows.push_back({"Root file system", root, false});
    rows.push_back({"Display", DisplayRows(facts)[0].value, false});
    return rows;
}

std::vector<InfoRow> DateTimeRows(const Facts& facts)
{
    std::vector<InfoRow> rows;
    if (!facts.zone_known)
    {
        rows.push_back({"Time zone", std::string(Unavailable), false});
        return rows;
    }
    rows.push_back({"Time zone", facts.zone.empty() ? std::string("UTC") : facts.zone, false});
    rows.push_back({"Abbreviation", facts.zone_abbreviation, false});
    const int32_t minutes = (facts.zone_offset < 0 ? -facts.zone_offset : facts.zone_offset) / 60;
    char offset[16];
    snprintf(offset, sizeof(offset), "UTC%c%02d:%02d", facts.zone_offset < 0 ? '-' : '+',
             static_cast<int>(minutes / 60), static_cast<int>(minutes % 60));
    rows.push_back({"Offset", offset, false});
    return rows;
}

std::vector<InfoRow> UsersRows(const Facts& facts)
{
    const SystemFacts system = MakeSystemFacts(facts, false, {});
    const std::string unknown(Unavailable);
    std::string full_name = unknown;
    std::string type = unknown;
    if (system.person_known)
    {
        full_name = system.full_name.empty() ? std::string("Not set") : system.full_name;
        type = system.administrator ? "Administrator" : "Standard";
    }
    return {{"Name", system.person_known ? system.person : unknown, false},
            {"Full name", full_name, false},
            {"Account type", type, false}};
}

std::vector<InfoRow> SoundRows(const Facts& facts)
{
    return {{"Output device", facts.sound.present ? "Sound card" : facts.sound.reason}};
}

std::vector<InfoRow> InfoRows(SP::Info info, const Facts& facts)
{
    switch (info)
    {
    case SP::Info::Display:
        return DisplayRows(facts);
    case SP::Info::Disks:
        return DiskRows(facts);
    case SP::Info::Network:
        return NetworkRows(facts);
    case SP::Info::Sound:
        return SoundRows(facts);
    case SP::Info::About:
        return AboutRows(facts);
    case SP::Info::DateTime:
        return DateTimeRows(facts);
    case SP::Info::Users:
        return UsersRows(facts);
    case SP::Info::Services:
    case SP::Info::Privacy:
    case SP::Info::None:
        break;
    }
    return {};
}

} // namespace FeatherOS::SettingsApp
