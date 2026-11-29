#ifndef FEATHEROS_LIBC_LOCAL_ADDRESS_H
#define FEATHEROS_LIBC_LOCAL_ADDRESS_H

#include "user/syscall_abi.h"

#include <stddef.h>
#include <stdint.h>

// struct sockaddr_un, as bytes, and the kernel's LocalSocketAddress. A sockaddr_un is the family
// (two bytes) and a path of up to 108 bytes; only the first `length - 2` bytes of a given address
// count, and an abstract name starts with a zero byte, which is part of it.
namespace FeatherOS::LibC
{

constexpr size_t LocalAddressPathOffset = 2;
constexpr size_t LocalAddressPathSize = 108;

// False for fewer bytes than the family. A path longer than the kernel's names is passed on at
// 108 bytes, for the kernel to refuse, and an empty one with length 0.
bool ToLocalAddress(const void* address, size_t length, User::LocalSocketAddress* result);
// Stores the family and the name's bytes, truncated to capacity, and returns the size the whole
// address needs, as getsockname reports it.
size_t FromLocalAddress(const User::LocalSocketAddress& source, void* address, size_t capacity);

} // namespace FeatherOS::LibC

#endif
