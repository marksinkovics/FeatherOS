#ifndef FEATHEROS_AARCH64_DEVICE_TREE_H
#define FEATHEROS_AARCH64_DEVICE_TREE_H

#include <stdint.h>

namespace FeatherOS::Arch::AArch64::DeviceTree
{

struct Range
{
    uint64_t base;
    uint64_t size;
};

// The first register range of the first enabled child of the root whose "compatible" list holds
// the string. Deeper nodes are skipped: their addresses would need "ranges". The tree is checked
// against its own header before any of it is used; a malformed one, or a node whose "reg" cannot
// be read, gives false.
bool FindRange(const void* tree, const char* compatible, Range* range);

} // namespace FeatherOS::Arch::AArch64::DeviceTree

#endif
