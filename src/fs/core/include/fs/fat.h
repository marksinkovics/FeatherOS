// SPDX-License-Identifier: MIT OR Apache-2.0
#ifndef FEATHERDISK_FAT_H
#define FEATHERDISK_FAT_H

#include "fs/filesystem.h"

namespace FeatherDisk::Fat
{

// FAT16 on 512-byte sectors ("fat16"), with subdirectories and VFAT long names of up to 63
// printable ASCII characters; names match ignoring case. Every change goes straight to the
// volume, ordered so that an interrupted operation can leak clusters but never leaves an entry
// pointing at clusters it does not own. A mounted volume keeps nothing in memory that changes, so
// it takes no lock; the host runs operations that change it one at a time.
FilesystemType& Fat16Type();

// FAT32 ("fat32"), read only, on 512- to 4096-byte sectors, with VFAT long names of up to 255
// UTF-8 bytes; names match ignoring ASCII case. A request to mount it writable fails with
// Error::ReadOnly. Every on-disk number is checked against the volume, and cluster chains and
// directories are walked a bounded number of steps, so a damaged volume gives Error::Corrupt.
FilesystemType& Fat32Type();

// exFAT ("exfat"), read only, on 512- to 4096-byte sectors, with names of up to 255 UTF-16 units
// matched through the volume's up-case table; a name longer than 255 bytes of UTF-8 is not
// listed. Entry sets, the boot region and the up-case table are checked against their checksums,
// and a request to mount it writable fails with Error::ReadOnly. Like fat32, a damaged volume
// gives Error::Corrupt, never a hang. A mounted volume holds a 128 KiB up-case table.
FilesystemType& ExFatType();

// Whether FAT[1] of the volume has both of its status bits set (bit 15, a clean shutdown, and
// bit 14, no disk error found); the volume is only read. The core never writes these bits. A
// volume that is no FAT16 gives Error::Unsupported.
Result<bool> StatusBitsClean(BlockDevice& volume);

} // namespace FeatherDisk::Fat

#endif
