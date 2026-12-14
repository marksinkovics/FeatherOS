#ifndef FEATHEROS_USER_ADMIN_ACTIONS_H
#define FEATHEROS_USER_ADMIN_ACTIONS_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::User::Admin
{

// What Settings may ask of the administrator (design M44 1.6, D27, I17): a fixed table, each row a
// program, a verb and at most one value that its own parser accepted. No field is ever joined into
// a command line.
enum class Action : uint8_t
{
    StartService,
    StopService,
    RestartService,
    ServiceOn,
    ServiceOff,
    AutologinSet,
    AutologinOff,
    DnsSet,
    DnsAutomatic,
    ChangePassword,
    EjectDisk,
    ZoneSet,
    ScaleSet,
};

constexpr size_t ActionCount = 13;

enum class ValueKind : uint8_t
{
    None,
    ServiceName,
    AccountName,
    Address,
    DiskName,
    ZoneName,
    Scale,
};

struct Row
{
    Action action;
    ValueKind value;
    const char* program;
    // Null for a program that takes only the value.
    const char* verb;
    // The one fixed argument of a row without a value; null otherwise.
    const char* fixed;
    // Whether the change is kept in a file, and so lost with a RAM root.
    bool persistent;
    // Whether the program runs under `sudo -S`; false runs it as the person.
    bool elevated;
};

const Row& RowOf(Action action);

bool ValidValue(ValueKind kind, std::string_view value);

// sudo -S (for an elevated row), the row's program, its verb and the value (or the fixed argument,
// if any). False for a value the row's parser refuses, or one given to a row that takes none.
bool BuildCommand(Action action, std::string_view value, std::vector<std::string>* argv);

// "Stop the service dhcp": the words the dialog shows for the command.
std::string Meaning(Action action, std::string_view value);

enum class RootKind : uint8_t
{
    Writable,
    Ram,
    ReadOnly,
};

// From the text of /proc/mounts: the line whose mount point is "/".
RootKind RootKindOf(std::string_view mounts);

struct Availability
{
    bool allowed;
    std::string_view note;
};

Availability AvailabilityOf(Action action, RootKind root);

} // namespace FeatherOS::User::Admin

#endif
