#ifndef FEATHEROS_SECURITY_SPAWN_REQUEST_H
#define FEATHEROS_SECURITY_SPAWN_REQUEST_H

#include "kernel/security/credentials.h"
#include "kernel/security/derive.h"

#include <stdint.h>

// What SpawnWith's request says and what a child's cap on children may be (docs/design/security.md
// 4.1, 4.2, 5.9). Pure: the syscall copies the request from the caller once and everything below
// works on that copy.
namespace FeatherOS::Security
{

struct SpawnWithRequest
{
    // SpawnBackground, SpawnSessionLeader, SpawnSetGroup and the group in bits 32-63: what a plain
    // Spawn takes as its flags.
    uint64_t spawn_flags = 0;
    SpawnChoice choice;
    bool set_file_mask = false;
    uint32_t file_mask = 0;
    bool limit_descriptors = false;
    // The child inherits only descriptors numbered below this.
    uint32_t descriptors = 0;
    bool set_directory = false;
    // The user address of the path, for the caller that resolves it.
    uint64_t directory = 0;
    // With choice.set_view: the user address of the User::ViewEntry array and its length, 1 to
    // MaximumViewEntries. choice.view stays null: the syscall builds the view from the entries.
    uint64_t view = 0;
    uint32_t view_count = 0;
    // 0 for the default, else at most User::MaximumPageLimit.
    uint32_t page_limit = 0;
};

// 0, or SyscallErrorInvalidArgument for a bit or field that is reserved, unused without its flag,
// out of range or too large, or for the view's flag without 1 to MaximumViewEntries entries at a
// non-null address (and either field without the flag), for a page_limit above MaximumPageLimit
// or a reserved field that is not 0. `parsed` is untouched on failure. The
// rights asked for are not compared with the caller's: Derive does.
uint64_t ParseSpawnRequest(const User::SpawnRequest& request, SpawnWithRequest* parsed);

// 0 if the caller may give a child page_limit pages (0 is the default), else
// SyscallErrorNotPermitted: more than the default needs Identity.
uint64_t CheckPageLimit(const Credentials& credentials, uint64_t page_limit);

// The most children (alive or not yet waited for) the caller may allow itself: 128 with Identity,
// else the default of 16.
uint64_t ChildLimitCeiling(const Credentials& credentials);

// What a Spawn enforces: the cap the process set, but never above what its credentials allow now,
// so losing Identity lowers it.
uint64_t EffectiveChildLimit(uint64_t cap, const Credentials& credentials);

// 0 if `requested` is a valid pair of limits for the caller, else SyscallErrorInvalidArgument
// (current above maximum) or SyscallErrorNotPermitted (either above the ceiling).
uint64_t CheckChildLimits(const Credentials& credentials, const User::ResourceLimits& requested);

} // namespace FeatherOS::Security

#endif
