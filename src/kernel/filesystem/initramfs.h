#ifndef FEATHEROS_FILESYSTEM_INITRAMFS_H
#define FEATHEROS_FILESYSTEM_INITRAMFS_H

#include "user/syscall_abi.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Initramfs
{

constexpr size_t NameCapacity = User::MaximumNameLength + 1;

struct File
{
    const uint8_t* data;
    uint64_t size;
    // The file's data offset in the archive plus one: a stable number for stat that is no address.
    uint64_t serial;
    // Permission bits as the kernel reports them: 0555 when the header has the owner's execute bit
    // and 0444 when not, plus 04000 when the header has it. The header's owner and the other bits
    // belong to the build machine and are ignored.
    uint32_t mode;
    bool directory;
};

bool Mount(const void* archive, uint64_t size);
// The archive's top-level directories are mount points, such as "system" for /system.
bool Open(const char* directory, const char* name, File* file);
// A directory exists when the archive has an entry for it or for anything inside it; an empty name
// is the top-level directory itself. serial is as in File, and never that of a file.
bool FindDirectory(const char* directory, const char* name, uint64_t* serial);
// The file that Open reported with this serial number; false when no file's data starts there.
bool OpenSerial(uint64_t serial, File* file);
// The index-th file or directory directly inside directory's subdirectory path (empty for directory
// itself); false past the last one. A directory has no data and the serial FindDirectory gives.
bool ReadDirectory(const char* directory, const char* path, uint32_t index,
                   char (&name)[NameCapacity], File* file);

} // namespace FeatherOS::Initramfs

#endif