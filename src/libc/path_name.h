#ifndef FEATHEROS_LIBC_PATH_NAME_H
#define FEATHEROS_LIBC_PATH_NAME_H

#include <stddef.h>

// The POSIX rules of basename and dirname, shared by libgen.h and the host tests.
namespace FeatherOS::LibC
{

// Cuts path in place and returns the final component, "/" for a path of slashes, "." for an empty
// one. The result points into path or at a static ".".
char* PathBaseName(char* path);

// Cuts path in place and returns everything before the final component, "." when there is none.
char* PathDirName(char* path);

} // namespace FeatherOS::LibC

#endif
