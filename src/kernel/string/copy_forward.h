#ifndef FEATHEROS_STRING_COPY_FORWARD_H
#define FEATHEROS_STRING_COPY_FORWARD_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::String
{

// Copies in the widest units both addresses allow, lowest address first, so the ranges may overlap
// when destination is below source.
void CopyForward(uint8_t* destination, const uint8_t* source, size_t size);

} // namespace FeatherOS::String

#endif
