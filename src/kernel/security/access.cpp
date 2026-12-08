#include "kernel/security/access.h"

#include "user/syscall_abi.h"

namespace FeatherOS::Security
{

namespace
{

constexpr uint32_t Sticky = 01000;
constexpr uint32_t OtherWrite = 0002;

bool IsRegular(const ChainNode& node)
{
    return (node.mode & User::ModeTypeMask) == User::ModeRegular;
}

bool StickyAndOpen(const ChainNode& directory)
{
    return (directory.mode & Sticky) != 0 && (directory.mode & OtherWrite) != 0;
}

bool OwnsLinkOrDirectory(const Credentials& credentials, const ChainNode& directory,
                         const ChainNode& entry)
{
    return entry.owner == credentials.user || entry.owner == directory.owner;
}

} // namespace

bool MayAccess(const Credentials& credentials, const ChainNode& node, uint32_t bits)
{
    if (credentials.user == 0)
    {
        return true;
    }
    uint32_t shift = 0;
    if (credentials.user == node.owner)
    {
        shift = 6;
    }
    else if (InGroup(credentials, node.group))
    {
        shift = 3;
    }
    return ((node.mode >> shift) & bits) == bits;
}

bool MayRemoveEntry(const Credentials& credentials, const ChainNode& directory,
                    const ChainNode& entry)
{
    if ((directory.mode & Sticky) == 0)
    {
        return true;
    }
    return credentials.user == 0 || credentials.user == entry.owner ||
           credentials.user == directory.owner;
}

bool MayFollowLink(const Credentials& credentials, const ChainNode& directory,
                   const ChainNode& link)
{
    return !StickyAndOpen(directory) || OwnsLinkOrDirectory(credentials, directory, link);
}

bool MayOpenCreateExisting(const Credentials& credentials, const ChainNode& directory,
                           const ChainNode& file)
{
    return !IsRegular(file) || !StickyAndOpen(directory) ||
           OwnsLinkOrDirectory(credentials, directory, file);
}

bool MayLinkHard(const Credentials& credentials, const ChainNode& file)
{
    return credentials.user == 0 || credentials.user == file.owner ||
           (IsRegular(file) && MayAccess(credentials, file, MayRead | MayWrite));
}

bool ViewAllows(const View* view, const char* /*physical*/, uint32_t /*view_bits*/)
{
    return view == nullptr;
}

} // namespace FeatherOS::Security
