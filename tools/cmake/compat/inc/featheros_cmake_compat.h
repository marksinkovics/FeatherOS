// Forced into every CMake source (-include): what the bundled libraries expect from system headers.
#ifndef FEATHEROS_CMAKE_COMPAT_H
#define FEATHEROS_CMAKE_COMPAT_H
#include <stdio.h>
#include <sys/select.h>
#include <netdb.h>

typedef long fpos_t;
struct hostent
{
    char* h_name;
    char** h_aliases;
    int h_addrtype;
    int h_length;
    char** h_addr_list;
};
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#ifndef SA_NOCLDSTOP
#define SA_NOCLDSTOP 1
#endif
#ifndef MSG_TRUNC
#define MSG_TRUNC 0x20
#endif
#define IP_ADD_MEMBERSHIP 35
#define IP_DROP_MEMBERSHIP 36
#define IP_ADD_SOURCE_MEMBERSHIP 39
#define IP_DROP_SOURCE_MEMBERSHIP 40
#define IPV6_MULTICAST_IF 17
#define IPV6_ADD_MEMBERSHIP 20
#define IPV6_DROP_MEMBERSHIP 21
struct ip_mreq
{
    struct in_addr imr_multiaddr;
    struct in_addr imr_interface;
};
struct ip_mreq_source
{
    struct in_addr imr_multiaddr;
    struct in_addr imr_interface;
    struct in_addr imr_sourceaddr;
};
struct group_source_req
{
    unsigned int gsr_interface;
    struct sockaddr_storage gsr_group;
    struct sockaddr_storage gsr_source;
};
struct ipv6_mreq
{
    struct in6_addr ipv6mr_multiaddr;
    unsigned int ipv6mr_interface;
};
#include <limits.h>
#include <math.h>
#include <stdlib.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifndef SSIZE_MAX
#define SSIZE_MAX LONG_MAX
#endif
#ifndef MB_CUR_MAX
#define MB_CUR_MAX 4
#endif
#ifndef ONLCR
#define ONLCR 0x0004
#endif
#define SO_BROADCAST 6
#define SO_SNDBUF 7
#define SO_RCVBUF 8
#define SO_LINGER 13
#define SO_TYPE 3
#define IP_TTL 2
#define IP_MULTICAST_IF 32
#define IP_MULTICAST_TTL 33
#define IP_MULTICAST_LOOP 34
#define IPV6_UNICAST_HOPS 16
#define IPV6_MULTICAST_HOPS 18
#define IPV6_MULTICAST_LOOP 19
#define MCAST_JOIN_SOURCE_GROUP 46
#define MCAST_LEAVE_SOURCE_GROUP 47
#define PRIO_PROCESS 0
#define _PC_PATH_MAX 4
#include <dirent.h>
struct linger
{
    int l_onoff;
    int l_linger;
};
#ifdef __cplusplus
extern "C" {
#endif
double difftime(time_t end, time_t start);
int fchdir(int fd);
int setgroups(size_t count, const gid_t* groups);
long pathconf(const char* path, int name);
int scandir(const char* path, struct dirent*** list, int (*filter)(const struct dirent*),
            int (*compare)(const struct dirent**, const struct dirent**));
int alphasort(const struct dirent** a, const struct dirent** b);
int ttyname_r(int fd, char* name, size_t size);
int pthread_atfork(void (*prepare)(void), void (*parent)(void), void (*child)(void));
int getpriority(int which, int who);
int setpriority(int which, int who, int priority);
unsigned int if_nametoindex(const char* name);
char* if_indextoname(unsigned int index, char* name);
#ifdef __cplusplus
}
#include <cmath>
namespace std {
using ::lround;
}
#endif
#ifdef __cplusplus
extern "C" {
#endif
int fgetpos(FILE* file, fpos_t* position);
int fsetpos(FILE* file, const fpos_t* position);
#ifdef __cplusplus
}
#endif
#endif
