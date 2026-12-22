#ifndef FEATHEROS_LIBC_TEMPORARY_NAME_H
#define FEATHEROS_LIBC_TEMPORARY_NAME_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::LibC
{

// Replaces the six trailing 'X' of a mkstemp or mkdtemp template with letters and digits taken
// from six random bytes. Returns false, leaving the text alone, when the template is shorter than
// six characters or does not end in "XXXXXX".
bool FillTemporaryName(char* path, const uint8_t (&random)[6]);

} // namespace FeatherOS::LibC

#endif
