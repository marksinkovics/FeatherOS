#ifndef FEATHEROS_SECURITY_ACCESS_H
#define FEATHEROS_SECURITY_ACCESS_H

#include "kernel/security/credentials.h"

#include <stdint.h>

// The mode rules for files (docs/design/security.md 5.3, D4). Pure: the caller hands over the
// nodes a driver reported.
namespace FeatherOS::Security
{

// A node's owner, group and mode as FileInfo holds them, type bits included.
struct ChainNode
{
    uint32_t mode;
    uint32_t owner;
    uint32_t group;
};

enum Bits : uint32_t
{
    MayRead = 4,
    MayWrite = 2,
    MayExecute = 1,
};

// Effective uid 0 passes every check, the execute bit included (D4). Otherwise exactly one class
// of bits applies: the owner's, else the group's, else the others'. A class that matches does not
// fall through to the next, so 0707 gives a group member nothing. InGroup is in credentials.h.
bool MayAccess(const Credentials& credentials, const ChainNode& node, uint32_t bits);

// A sticky directory lets only the entry's owner, the directory's owner or uid 0 remove or rename
// the entry. Whether the caller may write the directory is a separate check.
bool MayRemoveEntry(const Credentials& credentials, const ChainNode& directory,
                    const ChainNode& entry);

// A link in a sticky directory that others can write is followed only if the caller or the
// directory's owner owns the link. uid 0 is not exempt.
bool MayFollowLink(const Credentials& credentials, const ChainNode& directory,
                   const ChainNode& link);

// The same for opening an existing regular file with a creating open; other kinds pass.
bool MayOpenCreateExisting(const Credentials& credentials, const ChainNode& directory,
                           const ChainNode& file);

// A file that the caller owns, or a regular file it may both read and write, or uid 0: a second
// name never gives more than the caller already had. Directories are refused by the call itself.
bool MayLinkHard(const Credentials& credentials, const ChainNode& file);

// Whether a process's view lets it name physical, a path with no links, with view_bits
// (User::View*). No view allows everything. S4 defines View; until then any view refuses every
// path, so nothing outside it is ever reached.
bool ViewAllows(const View* view, const char* physical, uint32_t view_bits);

} // namespace FeatherOS::Security

#endif
