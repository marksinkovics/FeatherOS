#ifndef FEATHEROS_LIBC_SYS_UTSNAME_H
#define FEATHEROS_LIBC_SYS_UTSNAME_H

#include <sys/cdefs.h>

#define _UTSNAME_LENGTH 65

struct utsname
{
    char sysname[_UTSNAME_LENGTH];
    char nodename[_UTSNAME_LENGTH];
    char release[_UTSNAME_LENGTH];
    char version[_UTSNAME_LENGTH];
    char machine[_UTSNAME_LENGTH];
};

__BEGIN_DECLS

// sysname "FeatherOS", nodename gethostname's, machine "x86_64" or "aarch64"; FeatherOS has no
// release numbers, so release and version are "0".
int uname(struct utsname* name);

__END_DECLS

#endif
