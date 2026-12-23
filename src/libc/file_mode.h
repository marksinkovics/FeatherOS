#ifndef FEATHEROS_LIBC_FILE_MODE_H
#define FEATHEROS_LIBC_FILE_MODE_H

#include <stdint.h>

// How the C library fills the mode arguments of Open, MakeDirectory, ChangeMode and SetFileMask
// (docs/design/security-S2a.md 2, S2a-4).
namespace FeatherOS::LibC
{

// Open's third argument. A call that does not create has no mode argument (open's is variadic and
// reads none), so it passes 0, whatever the caller's register held.
uint64_t OpenModeArgument(bool creating, uint32_t mode);

// OpenCreate, plus OpenExclusive when O_EXCL came with O_CREAT; O_EXCL alone is ignored, as on
// Linux, since the kernel refuses OpenExclusive without OpenCreate.
uint64_t CreateFlags(bool creating, bool exclusive);

// MakeDirectory's second argument.
uint64_t DirectoryModeArgument(uint32_t mode);

// ChangeMode's: the permission bits, with the file type bits of a mode that came from stat cut.
uint64_t ChangeModeArgument(uint32_t mode);

// SetFileMask's.
uint64_t FileMaskArgument(uint32_t mask);

// dup3's Duplicate flags: DuplicateExact, plus DuplicateCloseOnExec for O_CLOEXEC. False (EINVAL)
// for the same source and target, a negative target, or any other flag.
bool DuplicateThreeFlags(int source, int target, int flags, uint64_t* kernel_flags);

// The flags of fchownat: only AT_SYMLINK_NOFOLLOW is allowed; sets *no_follow. False for others.
bool OwnerAtFlags(int flags, bool* no_follow);

} // namespace FeatherOS::LibC

#endif
