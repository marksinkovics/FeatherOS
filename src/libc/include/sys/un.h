#ifndef FEATHEROS_LIBC_SYS_UN_H
#define FEATHEROS_LIBC_SYS_UN_H

#include <sys/cdefs.h>
#include <sys/socket.h>

// Local sockets here have abstract names only: sun_path starts with a zero byte, as on Linux, and
// the name is the bytes the address length covers (offsetof(struct sockaddr_un, sun_path) plus its
// size, at most 107 of them, the zero byte included). A path that names a file is EINVAL, and so
// is the address length sizeof(struct sockaddr_un), which would make the name 108 bytes.
struct sockaddr_un
{
    sa_family_t sun_family;
    char sun_path[108];
};

#endif
