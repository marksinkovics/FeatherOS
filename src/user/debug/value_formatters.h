#ifndef FEATHEROS_USER_DEBUG_VALUE_FORMATTERS_H
#define FEATHEROS_USER_DEBUG_VALUE_FORMATTERS_H

#include "user/debug/expression.h"

#include <stddef.h>
#include <stdint.h>
#include <string>

namespace FeatherOS::Debug
{

// A synthetic row of a library or Swift value: a typed place in the program's memory.
struct LibraryChild
{
    std::string name;
    uint64_t type = 0;
    uint64_t address = 0;
};

// What a formatter says about one value. `count` rows are reachable through LibraryChildAt;
// `elements` (a contiguous run of `count` values of `element_type`) is previewed inline.
struct LibraryValue
{
    std::string summary;
    size_t count = 0;
    uint64_t element_type = 0;
    uint64_t element_address = 0;
    uint64_t element_stride = 0;
    // A single payload inside the value's own bytes (optional): element_address is 0.
    bool payload_inside = false;
    size_t payload_offset = 0;
};

// Name of the member that selects a synthetic child: `value.__child_<n>`.
constexpr const char* LibraryChildPrefix = "__child_";

// Reads at most this many elements, nodes or bytes for one value.
constexpr size_t MaximumLibraryElements = 1 << 20;
constexpr size_t MaximumLibraryWalk = 256;

// True for the types FormatLibraryValue handles, decided by name only.
bool IsLibraryType(const TypeInfo& type);
// False when the type is not one a formatter knows (the generic struct form applies).
bool FormatLibraryValue(const Scope& scope, uint64_t type_id, const TypeInfo& type,
                        const uint8_t* data, size_t size, LibraryValue* out);
bool LibraryChildAt(const Scope& scope, uint64_t type_id, const TypeInfo& type, const uint8_t* data,
                    size_t size, uint64_t address, size_t index, LibraryChild* child);

} // namespace FeatherOS::Debug

#endif
