#ifndef FEATHEROS_LIBC_LIBGEN_H
#define FEATHEROS_LIBC_LIBGEN_H

#include <sys/cdefs.h>

__BEGIN_DECLS
// The POSIX versions: both may modify their argument and return a pointer into it or to a static
// ".". The GNU basename of string.h is not provided.
char* basename(char* path);
char* dirname(char* path);
__END_DECLS

#endif
