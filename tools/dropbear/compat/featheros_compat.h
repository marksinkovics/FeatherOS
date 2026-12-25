#ifndef FEATHEROS_DROPBEAR_COMPAT_H
#define FEATHEROS_DROPBEAR_COMPAT_H

#include <strings.h>
#include <sys/select.h>
#include <termios.h>

/* libc gaps found by this port (docs/plans/d7-ssh.md): the sys/types.h to sys/select.h include and the
   termios constants below. Flags the line discipline lacks are 0, so they never match; the control
   characters all alias the unused c_cc slot 6 (NCCS is 8). */
#define VQUIT 6
#define VKILL 6
#define VSTART 6
#define VSTOP 6
#define VEOL 6
#define ECHOE 0
#define ECHOK 0
#define NOFLSH 0
#define TOSTOP 0
#define IGNPAR 0
#define IXANY 0
#define IXOFF 0
#define ONLCR 0
#define PARODD 0

#define HAVE_NETINET_TCP_H 1

#endif
