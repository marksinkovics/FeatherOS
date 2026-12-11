#include "user/desktop/session/launch_plan.h"

#include "user/command_line.h"
#include "user/desktop/session/control.h"
#include "user/desktop/wire/messages.h"

namespace FeatherOS::Desktop::Session
{

namespace
{

bool Reject(uint32_t* status, LaunchStatus value)
{
    *status = static_cast<uint32_t>(value);
    return false;
}

} // namespace

size_t LaunchPlan::WordCount() const
{
    return m_words;
}

const char* LaunchPlan::Word(size_t index) const
{
    return index < m_words ? m_command + m_offsets[index] : nullptr;
}

const char* LaunchPlan::AppId() const
{
    return m_app_id;
}

uint32_t LaunchPlan::Roles() const
{
    return m_roles;
}

uint64_t LaunchPlan::Rights() const
{
    return m_rights;
}

bool LaunchPlan::Single() const
{
    return m_single;
}

size_t CleanNote(std::string_view name, char* out)
{
    size_t used = 0;
    for (size_t at = 0; at < name.size();)
    {
        const size_t length = Wire::Utf8SequenceLength(name.data() + at, name.size() - at);
        if (length == 0)
        {
            ++at;
            continue;
        }
        const uint32_t code = Wire::Utf8CodePoint(name.data() + at, length);
        const bool drop =
            code < 0x20 || (code >= 0x7F && code <= 0x9F) || Wire::IsDirectionOrInvisible(code);
        if (!drop)
        {
            if (used + length > MaxNoteBytes)
            {
                break;
            }
            for (size_t index = 0; index < length; ++index)
            {
                out[used + index] = name[at + index];
            }
            used += length;
        }
        at += length;
    }
    out[used] = 0;
    return used;
}

uint64_t AppRights(const AppEntry& entry)
{
    const uint64_t cap =
        entry.view.empty() ? UnconfinedAppRights : UnconfinedAppRights & ~User::RightElevate;
    return entry.rights & cap;
}

bool PlanLaunch(const AppEntry& entry, size_t documents, size_t running, LaunchPlan* plan,
                uint32_t* status)
{
    if (documents > MaxDocuments || !ValidAppId(entry.id) || entry.command.size() > MaxCommandBytes)
    {
        return Reject(status, LaunchStatus::Refused);
    }
    if ((entry.flags & AppFullScreen) != 0)
    {
        return Reject(status, LaunchStatus::NoScreen);
    }
    if (running >= MaxChildren)
    {
        return Reject(status, LaunchStatus::TooManyPrograms);
    }
    LaunchPlan made;
    for (size_t at = 0; at < entry.command.size(); ++at)
    {
        made.m_command[at] = entry.command[at];
    }
    char* words[MaxCommandWords + 1];
    size_t count = 0;
    if (User::SplitCommandLine(made.m_command, words, MaxCommandWords + 1, &count) !=
            User::SplitResult::Done ||
        count == 0 || !NormalAbsolutePath(words[0]))
    {
        return Reject(status, LaunchStatus::Refused);
    }
    for (size_t index = 0; index < count; ++index)
    {
        made.m_offsets[index] = static_cast<uint16_t>(words[index] - made.m_command);
    }
    made.m_words = count;
    for (size_t at = 0; at < entry.id.size(); ++at)
    {
        made.m_app_id[at] = entry.id[at];
    }
    // The only roles an entry can ask for. The compositor honours Capture only for a launch the
    // user made (GrantByUser).
    made.m_roles = entry.role & (RoleSettings | RoleCapture);
    made.m_rights = AppRights(entry);
    made.m_single = (entry.flags & AppSingle) != 0;
    *plan = made;
    *status = static_cast<uint32_t>(LaunchStatus::Started);
    return true;
}

} // namespace FeatherOS::Desktop::Session
