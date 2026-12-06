#ifndef FEATHEROS_LIBC_GRP_H
#define FEATHEROS_LIBC_GRP_H

#include <sys/cdefs.h>
#include <sys/types.h>

#define _PATH_GROUP "/etc/group"

struct group
{
    char* gr_name;
    char* gr_passwd;
    gid_t gr_gid;
    // A NULL-terminated list of the member names.
    char** gr_mem;
};

__BEGIN_DECLS

// As getpwnam: the storage is reused by the next call of either, and a missing or unreadable
// /etc/group gives NULL.
struct group* getgrnam(const char* name);
struct group* getgrgid(gid_t gid);

__END_DECLS

#endif
