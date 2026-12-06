#ifndef FEATHEROS_USER_AUTH_NEW_USER_H
#define FEATHEROS_USER_AUTH_NEW_USER_H

#include "user/auth/login.h"

#include <stddef.h>
#include <stdint.h>

// What `useradd` decides (docs/design/security.md 4.7), from the text of the account files.
namespace FeatherOS::User::Auth
{

struct NewUser
{
    const char* name;
    // May be empty.
    const char* full_name;
    // Used when has_uid; else the first free number from FirstPersonId on.
    uint32_t uid;
    bool has_uid;
};

enum class AddUser
{
    Done,
    BadName,
    BadFullName,
    // The name is in passwd, group or shadow, other than as what a stopped run of useradd leaves.
    NameTaken,
    // The number is 0, too large, or a user or group has it.
    IdTaken,
    NoId,
    // A file was not read whole, has a malformed line or has no line left.
    BadFiles,
};

// The three files with the new user's line added, each in AccountFileCapacity bytes.
struct NewFiles
{
    char* passwd;
    char* group;
    char* shadow;
    size_t passwd_length;
    size_t group_length;
    size_t shadow_length;
    uint32_t uid;
};

// The user gets a group of its own with the same number, the home /home/<name>, the shell
// /system/shell and no login ("*") until a password is set. A group "name:x:N:" and a shadow
// "name:*" without a passwd line are taken as a stopped run's and completed with the number N.
AddUser PlanNewUser(const AccountFile& passwd, const AccountFile& group, const AccountFile& shadow,
                    const NewUser& user, NewFiles* files);

} // namespace FeatherOS::User::Auth

#endif
