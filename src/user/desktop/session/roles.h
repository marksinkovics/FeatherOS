#ifndef FEATHEROS_USER_DESKTOP_SESSION_ROLES_H
#define FEATHEROS_USER_DESKTOP_SESSION_ROLES_H

#include "user/desktop/session/control.h"
#include "user/desktop/session/supervisor.h"
#include "user/syscall_abi.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Session
{

// The roles whose process may take one of the connections kept for roles (M42 I24, M43 1.10).
constexpr uint32_t RolesKeepingAPlace = RoleShell | RoleAssistive | RoleLock;

// Who holds which role (design 1.2, D2, I1). A role is `desktop`'s grant to a process, compared
// with the peer's process of the connection; no message of a client enters it. The compositor
// also asks the peer for the `Service` right where RolesNeedingService (session/control.h) says
// (security S1b-2). Uid 0 programs all have `Service`, so it cannot say which role: only the grant
// does.
class RoleTable
{
public:
    static constexpr size_t Capacity = 64;
    static constexpr size_t MaxShells = 1;
    static constexpr size_t MaxAssistive = 1;
    static constexpr size_t MaxLocks = 1;

    // A grant of no role names an app (D10).
    bool Grant(const Session::Grant& grant);

    void Revoke(uint64_t process);

    uint32_t Of(uint64_t process) const;
    bool Holds(uint64_t process, uint32_t role) const;
    const char* AppOf(uint64_t process) const;
    bool ByUser(uint64_t process) const;
    // The grant's session number, 0 for a process without a grant.
    uint32_t SessionOf(uint64_t process) const;

    size_t Count() const;

private:
    struct Entry
    {
        bool used = false;
        uint64_t process = 0;
        uint32_t roles = 0;
        uint32_t flags = 0;
        char app_id[ControlAppIdLength] = {};
    };

    size_t HolderCount(uint32_t role) const;

    Entry m_entries[Capacity];
};

// The rights a program of `kind` starts with when `desktop` holds `own`: an app has no `Service`,
// so a program of its own cannot pass the role test beside a grant it never got.
// `asked` is what the program's entry allows an app (`LaunchPlan::Rights`). `person` says the
// program runs as a session's user, which gets security 5.10's table: the shell
// `signal ipc power service`, a reader `ipc service`, an app at most an unconfined app's.
uint64_t RightsToStart(Kind kind, uint64_t own, uint64_t asked = User::RightsAll,
                       bool person = false);

// Whether `desktop` names the rights of a program of `kind` at all. An app's are named even when
// they equal `own.rights`: a caller whose effective uid is not 0 sees only `permitted & base`, and
// a child that inherits would take `permitted` with a Service in it.
bool SetsRightsOnStart(Kind kind, bool person = false);

// The uid a program of `kind` starts as; `own` is `desktop`'s. The greeter is `_greeter` (security
// 5.10 table, S7-3) and holds no right, whatever `desktop` has.
uint32_t StartUser(Kind kind, uint32_t own);

// Whether Force Quit may not end a peer with these credentials (security 5.10, S7-1): either uid
// 0 (a setuid-root program has the effective one, a process that dropped has the real one),
// `_greeter`, the right Service, or a set-id start (`set_id`, CredentialSetId). A peer whose
// credentials the kernel did not give is built with user 0 and so refused.
bool RefusesForceQuit(bool service, uint32_t user, uint32_t real_user, bool set_id);

} // namespace FeatherOS::Desktop::Session

#endif
