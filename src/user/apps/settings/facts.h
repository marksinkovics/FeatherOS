#ifndef FEATHEROS_USER_APPS_SETTINGS_FACTS_H
#define FEATHEROS_USER_APPS_SETTINGS_FACTS_H

#include "user/desktop/sound_device.h"
#include "user/desktop/settings/panes.h"

#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::SettingsApp
{

// What the read-only panes show (design M44 1.6): the text of the /proc files they use, the
// interface's state as text, and the output's size. Empty or zero means unreadable. Pure: the
// program reads the system, the tests bring their own.
struct NetworkState
{
    bool known = false;
    bool link_up = false;
    std::string mac;
    std::vector<std::string> addresses;
    std::string gateway;
    std::vector<std::string> name_servers;

    bool operator==(const NetworkState&) const = default;
};

struct Facts
{
    std::string partitions; // /proc/partitions
    std::string mounts;     // /proc/mounts
    std::string meminfo;    // /proc/meminfo
    std::string stat;       // /proc/stat
    NetworkState network;
    Desktop::SoundState sound;
    // The texts the system rows read (bounded by the program).
    std::string resolv_conf;    // /etc/resolv.conf
    std::string passwd;         // /etc/passwd
    std::string group;          // /etc/group
    std::string session;        // /etc/session
    uint32_t uid = 0xffffffffu; // the person running the program
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t scale = 0; // thousandths
    std::string architecture;
    std::string zone;              // /etc/timezone or TZ, empty for UTC
    std::string zone_abbreviation; // "CET"
    int32_t zone_offset = 0;       // seconds east of UTC now
    bool zone_known = false;

    bool operator==(const Facts&) const = default;
};

struct InfoRow
{
    std::string label;
    std::string value;
    bool heading = false;
    // A removable disk's heading that can be ejected: the disk's name.
    std::string eject = {};
    // A volume of such a disk that `desktop` can mount, or unmount from /media/<name>: its name.
    std::string mount = {};
    std::string unmount = {};

    bool operator==(const InfoRow&) const = default;
};

// A disk is a heading row, each volume of it a row below: its type, size and where it is mounted.
std::vector<InfoRow> DiskRows(const Facts& facts);
std::vector<InfoRow> DisplayRows(const Facts& facts);
std::vector<InfoRow> NetworkRows(const Facts& facts);
std::vector<InfoRow> SoundRows(const Facts& facts);
std::vector<InfoRow> AboutRows(const Facts& facts);
std::vector<InfoRow> DateTimeRows(const Facts& facts);
std::vector<InfoRow> UsersRows(const Facts& facts);
std::vector<InfoRow> InfoRows(Desktop::SettingsPanes::Info info, const Facts& facts);

// The number after `key:` in a /proc text, false when the key is missing.
bool FactValue(const std::string& text, std::string_view key, uint64_t* value);

} // namespace FeatherOS::SettingsApp

#endif
