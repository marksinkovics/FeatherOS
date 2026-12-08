#include "user/desktop/session/accounts.h"

#include "user/syscall_abi.h"

#include <string.h>

namespace FeatherOS::Desktop::Session
{

namespace Auth = User::Auth;

namespace
{

template <typename Entry>
bool Clean(const Auth::AccountFile& file,
           Auth::Next (*next)(const char**, const char*, size_t*, Entry*))
{
    if (!file.whole)
    {
        return false;
    }
    const char* cursor = file.text;
    size_t lines = 0;
    Entry entry;
    for (;;)
    {
        switch (next(&cursor, file.text + file.length, &lines, &entry))
        {
        case Auth::Next::Entry:
            break;
        case Auth::Next::End:
            return true;
        case Auth::Next::Malformed:
        case Auth::Next::TooMany:
            return false;
        }
    }
}

} // namespace

bool LoadPerson(const Auth::AccountFile& passwd, const Auth::AccountFile& group,
                const Auth::AccountFile& shadow, Person* person, uint32_t uid)
{
    *person = Person{};
    if (!Clean(passwd, Auth::NextPasswd) || !Clean(group, Auth::NextGroup) ||
        !Clean(shadow, Auth::NextShadow))
    {
        return false;
    }
    const char* cursor = passwd.text;
    size_t lines = 0;
    Auth::PasswdEntry entry;
    bool found = false;
    while (Auth::NextPasswd(&cursor, passwd.text + passwd.length, &lines, &entry) ==
           Auth::Next::Entry)
    {
        const bool wanted = uid == User::KeepId ? !found || entry.uid < person->account.uid
                                                : !found && entry.uid == uid;
        if (entry.uid >= Auth::FirstPersonId && wanted)
        {
            person->account = entry;
            found = true;
        }
    }
    if (!found)
    {
        return false;
    }
    person->administrator = Auth::IsAdministrator(group, person->account);
    Auth::ShadowEntry stored;
    if (Auth::FindShadowByName(shadow.text, shadow.length, person->account.name, &stored) &&
        strcmp(stored.hash, "*") != 0)
    {
        person->password = stored.hash[0] == '\0' ? PersonPassword::None : PersonPassword::Set;
        memcpy(person->hash, stored.hash, sizeof(person->hash));
    }
    return true;
}

bool LoadIdentity(const Auth::AccountFile& passwd, const Auth::AccountFile& group, uint32_t uid,
                  SessionIdentity* identity)
{
    *identity = SessionIdentity{};
    if (uid < Auth::FirstPersonId || uid == User::KeepId || !Clean(passwd, Auth::NextPasswd) ||
        !Clean(group, Auth::NextGroup))
    {
        return false;
    }
    const char* cursor = passwd.text;
    size_t lines = 0;
    Auth::PasswdEntry entry;
    while (Auth::NextPasswd(&cursor, passwd.text + passwd.length, &lines, &entry) ==
           Auth::Next::Entry)
    {
        if (entry.uid != uid)
        {
            continue;
        }
        if (entry.gid == 0 || entry.gid == User::KeepId)
        {
            return false;
        }
        identity->account = entry;
        identity->group_count = Auth::SupplementaryGroups(group, entry, identity->groups);
        return true;
    }
    return false;
}

} // namespace FeatherOS::Desktop::Session
