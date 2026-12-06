#ifndef FEATHEROS_LIBC_IDENTITY_H
#define FEATHEROS_LIBC_IDENTITY_H

#include "user/process.h"
#include "user/syscall_abi.h"

#include <stdint.h>

// The parts of the user and group calls (docs/design/security.md 4.4) that need no kernel.
namespace FeatherOS::LibC
{

// What issetugid reports: the kernel started the process through a set-id program.
bool ProgramIsSetId(const User::ProgramArguments* arguments);

// getgroups: the supplementary groups, not the effective one. Returns their number, or -1 when
// `size` is not 0 and too small for them; stores at most `size` of them in `list`.
int CopyGroups(const User::ProcessCredentials& credentials, int size, uint32_t* list);

// The arguments of SetUserIds and SetGroupIds that ask for setuid or setgid of `id`, or false for
// an id the kernel could not tell from "keep".
bool PosixSetArguments(uint32_t id, uint64_t* real);

} // namespace FeatherOS::LibC

#endif
