#ifndef FEATHEROS_LIBCXX_EH_TYPE_NAME_H
#define FEATHEROS_LIBCXX_EH_TYPE_NAME_H

#include <stddef.h>

namespace FeatherOS::Eh
{

// Writes the readable form of an Itanium-mangled type name (`St13runtime_error` becomes
// `std::runtime_error`) into out. Handles builtin types, pointers, const and (nested) class names
// without template arguments; any other name is copied unchanged. Always terminates out.
void DemangleTypeName(const char* mangled, char* out, size_t capacity);

} // namespace FeatherOS::Eh

#endif
