#ifndef FEATHEROS_SECURITY_DERIVE_H
#define FEATHEROS_SECURITY_DERIVE_H

#include "kernel/security/credentials.h"

#include <stdint.h>

// How one process's credentials give rise to another's (docs/design/security.md D1, D2, D14, 5.2,
// 5.9). Every function is pure but for the allocation of its result, and is called with no
// spinlock held. On failure `credentials` is null and `error` is a User::SyscallError* value; on
// success the caller owns the one reference of the result.
namespace FeatherOS::Security
{

struct Derived
{
    const Credentials* credentials;
    uint64_t error;
};

// What SpawnWith asked for, already read out of the request (the flags are booleans here). `view`
// is a reference the caller holds; Derive adds its own.
struct SpawnChoice
{
    bool set_identity = false;
    uint32_t user = 0;
    uint32_t group = 0;
    uint32_t group_count = 0;
    uint32_t groups[User::MaximumGroups] = {};
    bool set_rights = false;
    uint64_t rights = 0;
    bool set_view = false;
    const View* view = nullptr;
};

// A plain Spawn: the parent's object shared, or for a real uid other than 0 a copy without
// Service and Identity (D14).
Derived DeriveForSpawn(const Credentials& parent);

// DeriveForSpawn without a choice, Derive with one: what Spawn runs at its start and again when the
// parent's credentials changed before the child was linked.
Derived DeriveForChild(const Credentials& parent, const SpawnChoice* choice);

// SpawnWith. Rights: a child's are the parent's, or the request's, which must name none the parent
// lacks. A new identity (anything but the parent's own six ids and groups) needs Identity, gives
// the child three equal ids and no SetId flag, and starts its permitted and base rights at the
// rights asked for, which is how a login or a sudo hands a session its rights; otherwise permitted
// and base are the parent's cut to the rights asked for. A child that gets a real uid other than 0
// and no rights of its own to ask for gets none of Service and Identity either (D14: it is the same
// as a plain Spawn by that user), whoever the parent is. A chosen view must be within the parent's
// (ViewWithin), else NotPermitted: it replaces an inherited one but a child cannot drop or widen
// it. Without a chosen view the child shares the parent's.
Derived Derive(const Credentials& parent, const SpawnChoice& choice);

// A program file as ProgramFile::Open found it under one volume hold: mode (type bits included),
// owner and group of that node, and whether its volume honours set-id bits (the initramfs, or an
// ext mount with MountSetuid).
struct ProgramNode
{
    uint32_t mode;
    uint32_t owner;
    uint32_t group;
    bool set_id_volume;
};

struct SetIdResult
{
    Derived derived;
    // Whether the child's real ids differ from its effective ones: everything the caller chose
    // that a set-id program must not inherit is then reset (5.9).
    bool reset;
};

// Whether the bits count: a regular file on a volume that honours them, 04000 with the owner's
// execute bit or 02000 with the group's, a child that holds Elevate and has no view, and a spawner
// that chose no identity, rights or view.
bool BitsCount(const Credentials& child, const ProgramNode& node, bool chosen);

// `child` is what Derive gave. Not counted: its object shared, reset false. Counted: the effective
// and saved uid become the owner's (04000 with 0100) and the group ones the group's (02000 with
// 0010); real ids and supplementary groups stay. An effective uid going from not 0 to 0 gets
// permitted = every right and base = the child's rights; no other change touches them, but once no
// uid is 0 permitted is cut to base as ChangeUserIds does. reset = a real id differs from its
// effective one; then CredentialSetId is set, for the process's life. Error: NoMemory.
SetIdResult WithBits(const Credentials& child, const ProgramNode& node, bool chosen);

// Whether two objects name the same three uids, the same three gids and the same supplementary
// groups and the same view: what a check made as one is worth for the other (Spawn's retry, S3c-2).
bool SameIds(const Credentials& first, const Credentials& second);

// SetUserIds and SetGroupIds: each argument may be User::KeepId. With effective uid 0 and
// Identity any ids; else only a rearrangement of the process's own three. A user id the process
// did not have, or a real uid that leaves 0, empties its supplementary groups. Once no uid is 0,
// permitted becomes permitted & base for good.
Derived ChangeUserIds(const Credentials& current, uint32_t real, uint32_t effective,
                      uint32_t saved);
Derived ChangeGroupIds(const Credentials& current, uint32_t real, uint32_t effective,
                       uint32_t saved);

// POSIX setuid and setgid on one snapshot: with effective uid 0 and Identity all three ids become
// `id`, else only the effective id changes, and only to one of the process's own. `id` is below
// User::KeepId.
Derived SetUserId(const Credentials& current, uint32_t id);
Derived SetGroupId(const Credentials& current, uint32_t id);

// Restrict: rights, permitted and base all cut to `mask`.
Derived Restrict(const Credentials& current, uint64_t mask);

} // namespace FeatherOS::Security

#endif
