#pragma once
// Spike: declarations the LLVM Support/Unix files use and src/libc lacks (FeatherOS main as of 2026-12-19).
#include <stddef.h>
#include <stdint.h>
#include <signal.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/time.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <sys/statvfs.h>
#include <pwd.h>
#include <pthread.h>
#ifdef __cplusplus
extern "C" {
#endif
#ifndef RLIMIT_CORE
#define RLIMIT_CORE 4
#define RLIMIT_DATA 2
#define RLIMIT_STACK 3
#define RLIMIT_RSS 5
#endif
#ifndef _SC_ARG_MAX
#define _SC_ARG_MAX 100
#define _SC_GETPW_R_SIZE_MAX 101
#endif
#ifndef _POSIX_ARG_MAX
#define _POSIX_ARG_MAX 4096
#endif
#ifndef MS_SYNC
#define MS_SYNC 4
#endif
#ifndef MADV_DONTNEED
#define MADV_DONTNEED 4
#endif
#ifndef F_SETLK
#define F_GETLK 5
#define F_SETLK 6
#define F_SETLKW 7
#define F_RDLCK 0
#define F_WRLCK 1
#define F_UNLCK 2
struct flock { short l_type; short l_whence; long l_start; long l_len; int l_pid; };
#endif
struct rusage { struct timeval ru_utime, ru_stime; long ru_maxrss; };
unsigned alarm(unsigned);
int pthread_sigmask(int, const sigset_t*, sigset_t*);
int pthread_attr_setstacksize(pthread_attr_t*, size_t);
int msync(void*, size_t, int);
int madvise(void*, size_t, int);
int mprotect(void*, size_t, int);
int getpwnam_r(const char*, struct passwd*, char*, size_t, struct passwd**);
pid_t fork(void);
int execve(const char*, char* const[], char* const[]);
int execv(const char*, char* const[]);
pid_t wait4(pid_t, int*, int, struct rusage*);
int gethostname(char*, size_t);
int fstatvfs(int, struct statvfs*);
int fchmod(int, mode_t);
int fchown(int, uid_t, gid_t);
int getpwuid_r(uid_t, struct passwd*, char*, size_t, struct passwd**);
#ifdef __cplusplus
}
#endif
