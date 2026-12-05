#ifndef FEATHEROS_USER_DESKTOP_SESSION_ROLES_H
#define FEATHEROS_USER_DESKTOP_SESSION_ROLES_H

#include "user/desktop/session/control.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop::Session
{

// Who holds which role (design 1.2, D2, I1). A role is `desktop`'s grant to a process, compared
// with the peer's process of the connection; no message of a client enters it. The table is the
// one place that answers, so security S1b can replace its inside by the peer's `Service` right.
class RoleTable
{
public:
    static constexpr size_t Capacity = 64;
    static constexpr size_t MaxShells = 1;
    static constexpr size_t MaxAssistive = 1;

    // A grant of no role names an app (D10).
    bool Grant(const Session::Grant& grant);

    void Revoke(uint64_t process);

    uint32_t Of(uint64_t process) const;
    bool Holds(uint64_t process, uint32_t role) const;
    const char* AppOf(uint64_t process) const;
    bool ByUser(uint64_t process) const;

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

} // namespace FeatherOS::Desktop::Session

#endif
