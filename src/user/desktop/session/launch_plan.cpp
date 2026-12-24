#include "user/desktop/session/launch_plan.h"

#include "user/command_line.h"
#include "user/desktop/session/control.h"
#include "user/desktop/wire/messages.h"
#include "user/security_names.h"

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

const char* LaunchPlan::View() const
{
    return m_view;
}

bool LaunchPlan::Confined() const
{
    return m_confined;
}

bool LaunchPlan::OpensFiles() const
{
    return m_opens_files;
}

bool LaunchPlan::Single() const
{
    return m_single;
}

std::vector<ViewGrant> GreeterView()
{
    return {{"/system", User::ViewRead | User::ViewExecute}};
}

std::vector<ViewGrant> CompositorView(bool tester)
{
    std::vector<ViewGrant> view = {{"/system", User::ViewRead | User::ViewExecute},
                                   {"/proc", User::ViewRead},
                                   {"/dev/fb0", User::ViewRead | User::ViewWrite},
                                   {"/dev/mouse", User::ViewRead}};
#if FEATHEROS_TEST_BUILD
    if (tester)
    {
        view.push_back({"/tmp", User::ViewRead});
    }
#else
    (void)tester;
#endif
    return view;
}

bool StartsTester(const std::vector<std::string>& compositor_words)
{
    for (size_t index = 0; index + 1 < compositor_words.size(); ++index)
    {
        if (compositor_words[index] == "--start-role" && compositor_words[index + 1] == "tester")
        {
            return true;
        }
    }
    return false;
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
    const uint64_t cap = entry.confined
                             ? UnconfinedAppRights & ~(User::RightElevate | User::RightSound)
                             : UnconfinedAppRights;
    const uint64_t pages = entry.rights == User::RightsAll ? 0 : User::RightPages;
    return entry.rights & (cap | pages);
}

bool PlanLaunch(const AppEntry& entry, size_t documents, size_t running, LaunchPlan* plan,
                uint32_t* status)
{
    if (documents > MaxDocuments || !ValidAppId(entry.id) || entry.command.size() > MaxCommandBytes)
    {
        return Reject(status, LaunchStatus::Refused);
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
    made.m_roles = entry.role & (RoleSettings | RoleTasks | RoleCapture);
    made.m_rights = AppRights(entry);
    for (size_t at = 0; at < entry.view.size() && at < MaxViewBytes; ++at)
    {
        made.m_view[at] = entry.view[at];
    }
    made.m_confined = entry.confined;
    made.m_single = (entry.flags & AppSingle) != 0;
    made.m_opens_files = (entry.flags & AppOpensFiles) != 0;
    *plan = made;
    *status = static_cast<uint32_t>(LaunchStatus::Started);
    return true;
}

bool AppView(const LaunchPlan& plan, std::string_view home, const AppGrants& grants,
             std::vector<ViewGrant>* view, std::vector<std::string>* folders)
{
    User::ViewText parsed;
    if (!plan.Confined() ||
        !User::ParseView(plan.View(), std::char_traits<char>::length(plan.View()), &parsed))
    {
        return false;
    }
    view->clear();
    folders->clear();
    view->push_back({"/system", User::ViewRead | User::ViewExecute});
    while (home.size() > 1 && home.back() == '/')
    {
        home.remove_suffix(1);
    }
    const bool has_home = !home.empty();
    if (has_home)
    {
        const std::string library = (home == "/" ? "" : std::string(home)) + "/Library";
        const std::string folder = library + "/" + plan.AppId();
        // D1: every other app's data stays hidden, whatever a grant or a link names.
        view->push_back({folder, User::ViewRead | User::ViewWrite | User::ViewLift});
        view->push_back({library, User::ViewHide});
        *folders = {library, folder, folder + "/tmp"};
    }
    for (uint32_t index = 0; index < parsed.count; ++index)
    {
        view->push_back({parsed.entries[index].path, parsed.entries[index].access});
    }
    if (has_home)
    {
        const std::string downloads = DownloadsOf(home);
        for (const GrantEntry& granted : grants.folders)
        {
            if (!ValidGrantFolder(granted.path, home))
            {
                continue;
            }
            if (granted.path == downloads)
            {
                folders->push_back(downloads);
            }
            view->push_back(
                {granted.path, User::ViewRead | (granted.changes ? User::ViewWrite : 0U)});
        }
        if (grants.full_access)
        {
            for (const std::string& root : grants.full_roots)
            {
                view->push_back(
                    {root, User::ViewRead | (grants.full_changes ? User::ViewWrite : 0U)});
            }
        }
    }
    return view->size() + LibcViewDevices <= User::MaximumViewEntries;
}

} // namespace FeatherOS::Desktop::Session
