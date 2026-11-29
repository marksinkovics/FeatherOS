#ifndef FEATHEROS_LIBC_MESSAGE_CONTROL_H
#define FEATHEROS_LIBC_MESSAGE_CONTROL_H

#include "user/syscall_abi.h"

#include <stddef.h>
#include <stdint.h>

// The control data of struct msghdr as bytes, and the kernel's array of descriptors. A control
// buffer is a sequence of struct cmsghdr (LP64: size_t length, int level, int type, 16 bytes), each
// followed by its data and padded to 8 bytes, as <sys/socket.h>'s CMSG_* macros lay it out. Only
// SOL_SOCKET / SCM_RIGHTS exists.
namespace FeatherOS::LibC
{

constexpr size_t ControlAlignment = 8;
constexpr size_t ControlHeaderSize = 16;
constexpr int ControlLevelSocket = 1;
constexpr int ControlTypeRights = 1;
constexpr uint32_t MaximumRights = User::MaximumPassedDescriptors;

constexpr size_t ControlAlign(size_t length)
{
    return (length + ControlAlignment - 1) & ~(ControlAlignment - 1);
}

constexpr size_t ControlLength(size_t data)
{
    return ControlHeaderSize + data;
}

constexpr size_t ControlSpace(size_t data)
{
    return ControlAlign(data) + ControlHeaderSize;
}

enum class RightsStatus : uint8_t
{
    // No control data, or less than a header: nothing to send.
    None,
    // One SCM_RIGHTS message; its descriptors are in numbers and their count in count.
    Found,
    // Malformed (a length below the header or past the buffer, data that is not a whole number of
    // descriptors), a second SCM_RIGHTS, any other level or type, or over MaximumRights
    // descriptors.
    Invalid,
};

// numbers has room for MaximumRights.
RightsStatus FindRights(const void* control, size_t length, int32_t* numbers, uint32_t* count);

// How many descriptors a control buffer of this length can carry: what fits after the header,
// at most MaximumRights; 0 when not even the header fits.
uint32_t RightsCapacity(size_t length);

// Writes one SCM_RIGHTS message for count descriptors (count within MaximumRights and
// RightsCapacity of the buffer) and returns msg_controllen for it: ControlSpace of the data, or
// the buffer's length when that is smaller, as when the buffer holds the message but not its
// padding (CMSG_LEN). Never writes past length; the bytes of padding that fit are cleared.
size_t BuildRights(void* control, size_t length, const int32_t* numbers, uint32_t count);

// The offset of the control message after the one at offset, as CMSG_NXTHDR finds it; false when
// there is none: the current length is below a header or past the buffer, or no whole next
// message fits. Works in sizes, so a length near SIZE_MAX cannot wrap it.
bool NextControl(const void* control, size_t length, size_t offset, size_t* next);

// A struct iovec: the same two words.
struct Vector
{
    void* base;
    size_t length;
};

// Adds up the lengths of count vectors. False, with the sum not stored, when it passes limit,
// which no wrap of the addition can hide. non_empty, if not null, counts the vectors with bytes.
bool TotalLength(const Vector* vectors, size_t count, size_t limit, size_t* total,
                 size_t* non_empty = nullptr);

// Copies the vectors' bytes in order into destination, which holds TotalLength of them.
void GatherVectors(const Vector* vectors, size_t count, void* destination);

} // namespace FeatherOS::LibC

#endif
