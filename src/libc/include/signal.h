#ifndef FEATHEROS_LIBC_SIGNAL_H
#define FEATHEROS_LIBC_SIGNAL_H

#include <stddef.h>
#include <sys/cdefs.h>
#include <sys/types.h>

// Linux's numbers. SIGSTOP, SIGTSTP, SIGTTIN and SIGTTOU stop the process by default, and
// SIGCONT continues it.
#define SIGHUP 1
#define SIGINT 2
#define SIGQUIT 3
#define SIGILL 4
#define SIGTRAP 5
#define SIGABRT 6
#define SIGBUS 7
#define SIGFPE 8
#define SIGKILL 9
#define SIGUSR1 10
#define SIGSEGV 11
#define SIGUSR2 12
#define SIGPIPE 13
#define SIGALRM 14
#define SIGTERM 15
#define SIGCHLD 17
#define SIGCONT 18
#define SIGSTOP 19
#define SIGTSTP 20
#define SIGTTIN 21
#define SIGTTOU 22
#define SIGWINCH 28
// Defined for programs that name them; nothing in FeatherOS raises them, and a default action
// ends the process.
#define SIGSTKFLT 16
#define SIGURG 23
#define SIGXCPU 24
#define SIGXFSZ 25
#define SIGVTALRM 26
#define SIGPROF 27
#define SIGIO 29
#define SIGPOLL SIGIO
#define SIGPWR 30
#define SIGSYS 31
#define NSIG 32

typedef int sig_atomic_t;
// Bit n stands for signal n.
typedef unsigned long sigset_t;
typedef void (*sighandler_t)(int);

#define SIG_DFL ((sighandler_t)0)
#define SIG_IGN ((sighandler_t)1)
#define SIG_ERR ((sighandler_t) - 1)

#define SIG_BLOCK 0
#define SIG_UNBLOCK 1
#define SIG_SETMASK 2

// Linux's values. SA_RESTART is accepted, but an interrupted call still fails with EINTR.
#define SA_RESTART 0x10000000
#define SA_NODEFER 0x40000000
#define SA_RESETHAND 0x80000000
// A handler with three arguments; libc calls it with a siginfo_t that holds only si_signo and
// SI_USER, and a null context.
#define SA_SIGINFO 4
// Accepted; handlers always run on the thread's own stack.
#define SA_ONSTACK 0x08000000

#define SI_USER 0

union sigval
{
    int sival_int;
    void* sival_ptr;
};

typedef struct
{
    int si_signo;
    int si_errno;
    int si_code;
    pid_t si_pid;
    uid_t si_uid;
    int si_status;
    void* si_addr;
    union sigval si_value;
} siginfo_t;

struct sigaction
{
    union
    {
        sighandler_t sa_handler;
        void (*sa_sigaction)(int, siginfo_t*, void*);
    };
    sigset_t sa_mask;
    int sa_flags;
    // Filled in by sigaction; the kernel returns from a handler through it.
    void (*sa_restorer)(void);
};

#define SS_ONSTACK 1
#define SS_DISABLE 2
#define MINSIGSTKSZ 2048
#define SIGSTKSZ 8192

typedef struct
{
    void* ss_sp;
    int ss_flags;
    size_t ss_size;
} stack_t;

__BEGIN_DECLS

// Handlers run when the program next returns from the kernel: after a syscall, or when a timer
// tick preempts it. A blocked syscall gives up with EINTR first. CPU faults still end the
// program with SIGSEGV without running a handler.
int sigaction(int signal, const struct sigaction* action, struct sigaction* old_action);
// Sets a handler that stays installed and runs with the signal blocked, as BSD and glibc do.
sighandler_t signal(int signal, sighandler_t handler);
// pid as POSIX: a process, 0 for the caller's group, -1 for every process but init and the
// caller, or -group. init cannot be signaled (EPERM).
int kill(pid_t pid, int signal);
int raise(int signal);
int sigprocmask(int how, const sigset_t* set, sigset_t* old_set);
// Returns the error number instead of setting errno. The mask is the calling thread's.
int pthread_sigmask(int how, const sigset_t* set, sigset_t* old_set);
int sigemptyset(sigset_t* set);
int sigfillset(sigset_t* set);
int sigaddset(sigset_t* set, int signal);
int sigdelset(sigset_t* set, int signal);
int sigismember(const sigset_t* set, int signal);
// Remembers the stack and reports it back, but handlers never switch to it. EINVAL for flags
// other than 0 and SS_DISABLE, ENOMEM for a stack below MINSIGSTKSZ.
int sigaltstack(const stack_t* stack, stack_t* old_stack);

__END_DECLS

#endif
