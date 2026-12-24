#ifndef FEATHEROS_LIBC_SYS_SOCKET_H
#define FEATHEROS_LIBC_SYS_SOCKET_H

#include <stddef.h>
#include <sys/cdefs.h>
#include <sys/types.h>
#include <sys/uio.h>

typedef unsigned int socklen_t;
typedef unsigned short sa_family_t;

struct sockaddr
{
    sa_family_t sa_family;
    char sa_data[14];
};

// Large and aligned enough for any address the library knows.
struct sockaddr_storage
{
    sa_family_t ss_family;
    char __ss_padding[118];
    unsigned long __ss_align;
};

// Linux's values.
#define AF_UNSPEC 0
#define AF_UNIX 1
#define AF_LOCAL AF_UNIX
#define AF_INET 2
#define AF_INET6 10
#define PF_UNSPEC AF_UNSPEC
#define PF_UNIX AF_UNIX
#define PF_LOCAL AF_UNIX
#define PF_INET AF_INET
#define PF_INET6 AF_INET6

#define SOCK_STREAM 1
#define SOCK_DGRAM 2
#define SOCK_NONBLOCK 04000
#define SOCK_CLOEXEC 02000000

#define SOL_SOCKET 1
// Accepted and ignored: TCP ports are always bound as if it were set.
#define SO_REUSEADDR 2
// getsockopt only: the error a non-blocking connect ended with, or a connected UDP socket's from
// an ICMP message, which reading clears; 0 for none.
#define SO_ERROR 4
// The name exists so that programs compile; setsockopt fails with ENOPROTOOPT.
#define SO_KEEPALIVE 9
// getsockopt only, on local sockets: struct ucred with the process ID of whoever made the peer, and
// the effective user and group they had when they called connect, listen or socketpair. A
// socketpair end reports 0xFFFFFFFF for both: the pair says nothing about who holds the other end.
// A setuid program looks like its file's owner here; only feather_peer tells (its SETID flag).
#define SO_PEERCRED 17
// getsockopt only, on local sockets: the same as a struct feather_peer_credentials (see
// <featheros/security.h>), which feather_peer reads.
#define SO_PEERCRED_FEATHER 0x10011
#define SO_RCVTIMEO 20
#define SO_SNDTIMEO 21

#define SOMAXCONN 16
#define MSG_PEEK 0x2
#define MSG_DONTWAIT 0x40
#define MSG_WAITALL 0x100
#define MSG_NOSIGNAL 0x4000
// recvmsg's flags: descriptors came with the message that the control buffer had no room for, or
// that the table could not take, and were closed; and, as a flag to recvmsg, close-on-exec for the
// descriptors it receives.
#define MSG_CTRUNC 8
#define MSG_CMSG_CLOEXEC 0x40000000

// Control messages: only SCM_RIGHTS, descriptors over a local socket.
#define SCM_RIGHTS 1

#define SHUT_RD 0
#define SHUT_WR 1
#define SHUT_RDWR 2

// Linux's 64-bit layout. msg_name and msg_namelen are only for IP sendmsg with no descriptors
// (a datagram's destination); recvmsg sets msg_namelen to 0.
struct msghdr
{
    void* msg_name;
    socklen_t msg_namelen;
    struct iovec* msg_iov;
    size_t msg_iovlen;
    void* msg_control;
    size_t msg_controllen;
    int msg_flags;
};

struct cmsghdr
{
    size_t cmsg_len;
    int cmsg_level;
    int cmsg_type;
};

#define CMSG_ALIGN(length) (((length) + sizeof(size_t) - 1) & ~(sizeof(size_t) - 1))
#define CMSG_DATA(cmsg) ((unsigned char*)((struct cmsghdr*)(cmsg) + 1))
#define CMSG_LEN(length) (CMSG_ALIGN(sizeof(struct cmsghdr)) + (length))
#define CMSG_SPACE(length) (CMSG_ALIGN(length) + CMSG_ALIGN(sizeof(struct cmsghdr)))
#define CMSG_FIRSTHDR(message)                                                                     \
    ((message)->msg_controllen >= sizeof(struct cmsghdr) ? (struct cmsghdr*)(message)->msg_control \
                                                         : (struct cmsghdr*)0)
#define CMSG_NXTHDR(message, cmsg) __cmsg_nxthdr((message), (cmsg))

struct ucred
{
    pid_t pid;
    uid_t uid;
    gid_t gid;
};

__BEGIN_DECLS

int socket(int family, int type, int protocol);
// Local sockets only (EOPNOTSUPP for another family), stream type, protocol 0.
int socketpair(int family, int type, int protocol, int descriptors[2]);
int bind(int socket, const struct sockaddr* address, socklen_t length);
int connect(int socket, const struct sockaddr* address, socklen_t length);
int listen(int socket, int backlog);
int accept(int socket, struct sockaddr* address, socklen_t* length);
int accept4(int socket, struct sockaddr* address, socklen_t* length, int flags);
int shutdown(int socket, int how);
int getsockname(int socket, struct sockaddr* address, socklen_t* length);
int getpeername(int socket, struct sockaddr* address, socklen_t* length);
ssize_t send(int socket, const void* buffer, size_t length, int flags);
ssize_t recv(int socket, void* buffer, size_t length, int flags);
ssize_t sendto(int socket, const void* buffer, size_t length, int flags,
               const struct sockaddr* address, socklen_t address_length);
ssize_t recvfrom(int socket, void* buffer, size_t length, int flags, struct sockaddr* address,
                 socklen_t* address_length);
// Several non-empty buffers that together are at most 64 KiB are gathered and sent as one
// message: one datagram on a datagram socket, and for a stream the bytes in order with the
// descriptors on the first. A larger total goes as one kernel call per buffer, in order, stopping
// at the first partial one (on a datagram socket each buffer is then a datagram), and an error
// after some bytes went is not reported. Descriptors need bytes (EINVAL for none). The control data
// is at most one SCM_RIGHTS message of up to 8 descriptors, on a local socket (anything else is
// EINVAL).
ssize_t sendmsg(int socket, const struct msghdr* message, int flags);
// Fills the first buffer that is not empty. The descriptors that came with the first byte are
// installed and returned as one SCM_RIGHTS message in the control buffer, msg_controllen set to
// its size (0 for none; at most the buffer's length, so a buffer of CMSG_LEN(n * 4) receives n
// descriptors without their padding); those that do not fit the buffer, or the descriptor table,
// are closed and msg_flags gets MSG_CTRUNC.
ssize_t recvmsg(int socket, struct msghdr* message, int flags);
struct cmsghdr* __cmsg_nxthdr(struct msghdr* message, struct cmsghdr* cmsg);
int setsockopt(int socket, int level, int option, const void* value, socklen_t length);
int getsockopt(int socket, int level, int option, void* value, socklen_t* length);

__END_DECLS

#endif
