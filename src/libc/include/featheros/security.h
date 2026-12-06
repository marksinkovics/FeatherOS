#ifndef FEATHEROS_LIBC_FEATHEROS_SECURITY_H
#define FEATHEROS_LIBC_FEATHEROS_SECURITY_H

#include <stdint.h>
#include <sys/cdefs.h>

// Who the calling process is and what the kernel lets it ask for (docs/design/security.md).

// What feather_credentials stores. user and group are the effective ids; rights are the rights
// checks see now (docs/design/security.md 3): while the effective uid is not 0 only those the
// process keeps by its base.
struct feather_credentials
{
    uint32_t user;
    uint32_t group;
    uint32_t real_user;
    uint32_t real_group;
    uint32_t saved_user;
    uint32_t saved_group;
    uint32_t group_count;
    uint32_t file_mask;
    uint32_t groups[4];
    uint64_t rights;
    uint32_t flags;
    uint32_t view_count;
};

// feather_credentials::flags and feather_peer_credentials::flags.
#define FEATHER_CREDENTIAL_CONFINED 0x1
#define FEATHER_CREDENTIAL_PAIR 0x2
#define FEATHER_CREDENTIAL_SETID 0x4

// What feather_peer stores: a copy of the credentials of the process that made the other end of a
// local socket, taken when it called connect or listen (docs/design/security.md 5.7). It names
// that process, not whoever holds the end now: an end inherited or passed on acts in its maker's
// name. For a socketpair end only process is meaningful: user, group and real_user are
// 0xFFFFFFFF, rights 0 and flags FEATHER_CREDENTIAL_PAIR. A peer with FEATHER_CREDENTIAL_SETID is
// to be trusted with nothing.
struct feather_peer_credentials
{
    uint64_t process;
    uint64_t rights;
    uint32_t user;
    uint32_t group;
    uint32_t flags;
    uint32_t real_user;
};

// Rights, in the bit order of the design's table.
#define FEATHER_RIGHT_IDENTITY (1ULL << 0)
#define FEATHER_RIGHT_ELEVATE (1ULL << 1)
#define FEATHER_RIGHT_SIGNAL (1ULL << 2)
#define FEATHER_RIGHT_MOUNT (1ULL << 3)
#define FEATHER_RIGHT_NET_ADMIN (1ULL << 4)
#define FEATHER_RIGHT_NET_CLIENT (1ULL << 5)
#define FEATHER_RIGHT_NET_SERVER (1ULL << 6)
#define FEATHER_RIGHT_TIME (1ULL << 7)
#define FEATHER_RIGHT_POWER (1ULL << 8)
#define FEATHER_RIGHT_SEAT (1ULL << 9)
#define FEATHER_RIGHT_SERVICE (1ULL << 10)
#define FEATHER_RIGHT_IPC (1ULL << 11)
#define FEATHER_RIGHTS_ALL ((1ULL << 12) - 1)

__BEGIN_DECLS

// Stores the caller's own credentials.
int feather_credentials(struct feather_credentials* credentials);
// Keeps only the caller's rights that are also in rights, for good: nothing it starts has more,
// and seteuid(0) does not bring them back. 0 always works.
int feather_restrict(uint64_t rights);
// Stores the peer credentials of a connected local socket; -1 with errno ENOTSOCK, ENOTCONN or
// ENOPROTOOPT (not a local socket).
int feather_peer(int descriptor, struct feather_peer_credentials* credentials);

__END_DECLS

#endif
