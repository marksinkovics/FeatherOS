#ifndef FEATHEROS_LIBC_PWD_H
#define FEATHEROS_LIBC_PWD_H

#include <sys/cdefs.h>
#include <sys/types.h>

#define _PATH_PASSWD "/etc/passwd"

// pw_passwd is always "x": the hash is in /etc/shadow, which only uid 0 reads.
struct passwd
{
    char* pw_name;
    char* pw_passwd;
    uid_t pw_uid;
    gid_t pw_gid;
    char* pw_gecos;
    char* pw_dir;
    char* pw_shell;
};

__BEGIN_DECLS

// Both return storage that the next call of either overwrites, or NULL when there is no such user
// or /etc/passwd cannot be read; errno is not set. Only the first 64 lines are read, and a
// malformed line is passed over.
struct passwd* getpwnam(const char* name);
struct passwd* getpwuid(uid_t uid);
// The strings go into buffer: ERANGE when they do not fit. *result is null and 0 is returned for
// an unknown name or user.
int getpwnam_r(const char* name, struct passwd* entry, char* buffer, size_t size,
               struct passwd** result);
int getpwuid_r(uid_t uid, struct passwd* entry, char* buffer, size_t size, struct passwd** result);

__END_DECLS

#endif
