#include "user/auth/login.h"

#include "user/auth/shadow.h"

namespace FeatherOS::User::Auth
{

Verdict Authenticate(const AccountFile& passwd, const AccountFile& shadow, const char* name,
                     const char* password, size_t password_length, PasswdEntry* account)
{
    if (!passwd.whole || !shadow.whole)
    {
        return Verdict::Unreadable;
    }
    PasswdEntry found;
    if (!FindPasswdByName(passwd.text, passwd.length, name, &found) || found.uid == RootUser)
    {
        return Verdict::Refused;
    }
    ShadowEntry stored;
    if (!FindShadowByName(shadow.text, shadow.length, name, &stored))
    {
        return Verdict::Refused;
    }
    const Check verdict = CheckPassword(stored.hash, password, password_length);
    if (verdict == Check::Malformed)
    {
        return Verdict::Unreadable;
    }
    if (verdict != Check::Match && !(verdict == Check::NoPassword && password_length == 0))
    {
        return Verdict::Refused;
    }
    *account = found;
    return Verdict::Accepted;
}

bool IsAdministrator(const AccountFile& group, const PasswdEntry& account)
{
    if (account.gid == AdminGroup)
    {
        return true;
    }
    GroupEntry entry;
    return FindGroupById(group.text, group.length, AdminGroup, &entry) &&
           HasMember(entry, account.name);
}

Step Decide(Verdict verdict)
{
    switch (verdict)
    {
    case Verdict::Accepted:
        return Step::Start;
    case Verdict::Unreadable:
        return Step::AskAgainUnreadable;
    case Verdict::Refused:
        break;
    }
    return Step::AskAgain;
}

size_t SupplementaryGroups(const AccountFile& group, const PasswdEntry& account, uint32_t* groups)
{
    size_t count = 0;
    if (!group.whole)
    {
        return 0;
    }
    const char* cursor = group.text;
    const char* const end = group.text + group.length;
    size_t lines = 0;
    GroupEntry entry;
    for (;;)
    {
        const Next next = NextGroup(&cursor, end, &lines, &entry);
        if (next == Next::End || next == Next::TooMany)
        {
            break;
        }
        if (next == Next::Entry && entry.gid != account.gid && HasMember(entry, account.name))
        {
            bool known = false;
            for (size_t index = 0; index < count; ++index)
            {
                known = known || groups[index] == entry.gid;
            }
            if (!known)
            {
                groups[count++] = entry.gid;
                if (count == SessionGroupLimit)
                {
                    break;
                }
            }
        }
    }
    return count;
}

} // namespace FeatherOS::User::Auth
