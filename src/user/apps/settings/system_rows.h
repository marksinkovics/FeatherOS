#ifndef FEATHEROS_USER_APPS_SETTINGS_SYSTEM_ROWS_H
#define FEATHEROS_USER_APPS_SETTINGS_SYSTEM_ROWS_H

#include "facts.h"

#include "user/admin_actions.h"
#include "user/init_control.h"

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::SettingsApp
{

// What the administrator's rows show (design admin-ui.md (c)): `init`'s list, the root's kind, and
// the texts of the files the rows change. Pure: the program reads the system, the tests bring their
// own.
struct SystemFacts
{
    bool services_known = false;
    std::vector<User::Init::Entry> services;
    User::Admin::RootKind root = User::Admin::RootKind::Writable;
    std::string name_server;    // the first `nameserver` of /etc/resolv.conf, empty for DHCP's
    uint32_t uid = 0xffffffffu; // Facts::uid
    uint32_t first_person = 0xffffffffu; // the lowest person's uid in passwd: who can log in
    bool person_known = false;
    std::string person; // the account of Facts::uid
    std::string full_name;
    bool administrator = false;
    std::string autologin; // `autologin=` of /etc/session, empty for off or none
    std::string scale;     // the percentage of /etc/session's `scale=`
};

SystemFacts MakeSystemFacts(const Facts& facts, bool services_known,
                            std::vector<User::Init::Entry> services);

const User::Init::Entry* FindService(const SystemFacts& facts, std::string_view name);

// The row ids of the design's table: dhcp, dns, httpd, ntp, service:NAME, password, autologin,
// timezone, scale. The name of the service a row switches, empty for a row of another kind.
std::string_view ServiceOf(std::string_view admin);

struct RowShow
{
    // False for an id that is not in the table.
    bool known = false;
    // "on" or "off" for a switch, the field's text for an entry, empty for a button.
    std::string value;
    // Why the control is disabled; empty when it is enabled.
    std::string reason;
    // A sentence for an enabled row whose change is lost on restart.
    std::string note;
};

RowShow RowValue(std::string_view admin, const SystemFacts& facts);

struct RowAsk
{
    bool ok = false;
    User::Admin::Action action = User::Admin::Action::StopService;
    std::string value;
    // For a refused value, the sentence to show on the row.
    std::string error;
};

// `on` is a switch's new value; `text` the field's text, or for `autologin` the person's name.
RowAsk RowRequest(std::string_view admin, bool on, std::string_view text);

} // namespace FeatherOS::SettingsApp

#endif
