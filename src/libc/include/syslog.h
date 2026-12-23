#ifndef FEATHEROS_LIBC_SYSLOG_H
#define FEATHEROS_LIBC_SYSLOG_H

#include <stdarg.h>
#include <sys/cdefs.h>

#define LOG_EMERG 0
#define LOG_ALERT 1
#define LOG_CRIT 2
#define LOG_ERR 3
#define LOG_WARNING 4
#define LOG_NOTICE 5
#define LOG_INFO 6
#define LOG_DEBUG 7

#define LOG_PID 0x01
#define LOG_CONS 0x02
#define LOG_NDELAY 0x08
#define LOG_ODELAY 0x04

#define LOG_USER (1 << 3)
#define LOG_DAEMON (3 << 3)
#define LOG_AUTH (4 << 3)

__BEGIN_DECLS
// There is no log daemon: all four do nothing.
void openlog(const char* identity, int options, int facility);
void syslog(int priority, const char* format, ...);
void vsyslog(int priority, const char* format, va_list arguments);
void closelog(void);
__END_DECLS

#endif
