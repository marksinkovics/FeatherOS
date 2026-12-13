#include "user/desktop/shell/trash_state.h"

#include <vector>

namespace FeatherOS::Desktop::Shell
{

TrashContents ReadTrashContents(Trash::Files& files, std::string_view home)
{
    if (home.empty())
    {
        return TrashContents::Unknown;
    }
    Trash::Trash trash(files, std::string(home));
    std::vector<Trash::Entry> entries;
    if (!trash.List(1, &entries).Ok())
    {
        return TrashContents::Unknown;
    }
    return entries.empty() ? TrashContents::Empty : TrashContents::Full;
}

std::string TrashAlreadyEmptyText()
{
    return "Trash is empty\nNothing to delete";
}

std::string TrashEmptiedText()
{
    return "Trash emptied";
}

std::string TrashEmptyFailedText()
{
    return "Trash not emptied\nSome items could not be deleted.";
}

std::string TrashDropFailedText(std::string_view name, std::string_view reason)
{
    return "Could not move " + std::string(name) + " to the Trash\n" + std::string(reason);
}

} // namespace FeatherOS::Desktop::Shell
