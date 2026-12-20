// Spike stubs: ENOSYS bodies for libc names LLVM Support calls but never needs for a plain link.
#include <errno.h>
#include <stddef.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <pwd.h>
#include <pthread.h>
#include <unistd.h>
#include <sys/wait.h>
struct rusage;
#include <dlfcn.h>
#include <sys/utsname.h>
#include <math.h>
extern "C" {
void* dlopen(const char*, int) { return nullptr; }
void* dlsym(void*, const char*) { return nullptr; }
int dlclose(void*) { return -1; }
char* dlerror(void) { return (char*)"dynamic loading is not supported"; }
int uname(struct utsname* u) { for (int i = 0; i < 5; ++i) u->sysname[i] = "Feath"[i]; u->sysname[5] = 0; u->nodename[0] = 0; u->release[0] = 0; u->version[0] = 0; u->machine[0] = 0; return 0; }
double erf(double x) { return x; }
double logb(double x) { return x; }
double log1p(double x) { return log(1.0 + x); }
int dladdr(const void*, Dl_info*) { return 0; }
unsigned alarm(unsigned) { return 0; }
int pthread_sigmask(int, const sigset_t*, sigset_t*) { return 0; }
int pthread_attr_setstacksize(pthread_attr_t*, size_t) { return 0; }
int msync(void*, size_t, int) { errno = ENOSYS; return -1; }
int madvise(void*, size_t, int) { errno = ENOSYS; return -1; }
int mprotect(void*, size_t, int) { errno = ENOSYS; return -1; }
int getpwnam_r(const char*, struct passwd*, char*, size_t, struct passwd** r) { *r = nullptr; return ENOSYS; }
pid_t fork(void) { errno = ENOSYS; return -1; }
int execve(const char*, char* const[], char* const[]) { errno = ENOSYS; return -1; }
int execv(const char*, char* const[]) { errno = ENOSYS; return -1; }
pid_t wait4(pid_t pid, int* status, int options, struct rusage*) { return waitpid(pid, status, options); }
int gethostname(char* name, size_t len) { if (len < 2) { errno = ENAMETOOLONG; return -1; } name[0] = 'f'; name[1] = 0; return 0; }
int fstatvfs(int, struct statvfs*) { errno = ENOSYS; return -1; }
int fchmod(int, mode_t) { errno = ENOSYS; return -1; }
int fchown(int, uid_t, gid_t) { errno = ENOSYS; return -1; }
int getpwuid_r(uid_t, struct passwd*, char*, size_t, struct passwd** r) { *r = nullptr; return 0; }
}
#include <dlfcn.h>
