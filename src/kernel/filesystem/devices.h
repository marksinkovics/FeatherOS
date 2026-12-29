#ifndef FEATHEROS_FILESYSTEM_DEVICES_H
#define FEATHEROS_FILESYSTEM_DEVICES_H

#include "kernel/filesystem/filesystem.h"

#include <stdint.h>

namespace FeatherOS::Terminals
{
class Terminal;
} // namespace FeatherOS::Terminals

// The character devices mounted at /dev. Every device accepts and discards writes, and has no
// size, so seeking does nothing.
namespace FeatherOS::Devices
{

enum class Device : uint8_t
{
    // Reads end at once.
    Null,
    // Reads return zero bytes.
    Zero,
    // Reads return random bytes, from RDRAND or RNDR when the CPU has it.
    Random,
    // "tty": Files opens the caller's controlling terminal in its place.
    ControllingTerminal,
    // "ptmx": Files creates a pseudo-terminal pair and opens its master.
    PseudoTerminalMaster,
    // "pts/N": Files opens the slave of pair N, listed while the pair is in use.
    PseudoTerminalSlave,
    // "ttyN": the terminal of virtual console N, from 1, listed once SetConsoles named it.
    Console,
    // "fb0": the framebuffer of the caller's virtual console, listed once SetFramebuffer says
    // there is one. Files opens it as a file of its own kind, which only DeviceControl uses.
    Framebuffer,
    // "mouse": Files opens a pointer-event cursor, which reads whole User::InputEvent records.
    Mouse,
    // "audio": Files opens a playback stream of its own kind (Audio::Streams).
    Audio,
    // "kmsg": a write adds its lines to the kernel log as `KERN/I:` lines.
    KernelLog,
};

// What /dev reports (docs/design/security.md 4.7): the permission bits and the owner. Nothing
// enforces them yet.
struct Attributes
{
    uint32_t mode;
    uint32_t owner;
    uint32_t group;
};

void SetFramebuffer(bool present);
void SetConsoles(Terminals::Terminal* const* terminals, uint32_t count);
// path is relative to the mount, such as "null" or "pts/0". node receives the device and, for a
// slave or a console, its number, as the VFS keeps them.
bool Find(const char* path, uint32_t* node);
Device DeviceOf(uint32_t node);
uint32_t PairOf(uint32_t node);
Terminals::Terminal* ConsoleOf(uint32_t node);
// "" and "pts".
bool IsDirectory(const char* path);
// Numbers for stat: a device's comes from its node, and the two directories have their own.
uint64_t SerialNumber(uint32_t node);
uint64_t DirectorySerialNumber(const char* path);
Attributes AttributesOf(uint32_t node);
Attributes DirectoryAttributes();
// The owner of /dev/pts/number, from the user and group that opened its master.
void SetSlaveOwner(uint32_t number, uint32_t user, uint32_t group);
// The uid SetSlaveOwner stored; 0 for a number no pair has.
uint32_t SlaveOwner(uint32_t number);
// True for the terminal of a virtual console SetConsoles named.
bool IsConsole(const Terminals::Terminal* terminal);
void Read(Device device, void* buffer, uint64_t length, uint64_t* bytes_read);
// Every device discards what it is given except kmsg, which logs at most 8 lines of 200
// characters, with anything unprintable turned into '?' so a writer cannot forge a line.
void Write(Device device, const void* buffer, uint64_t length);
bool ReadDirectory(const char* path, uint32_t index, Filesystem::DirectoryEntry* entry);
// Whether path is the directory whose entries come and go, listed by ReadSlavesFrom.
bool IsSlaveDirectory(const char* path);
// Driver::ReadDirectoryFrom for it; the cursor is the terminal number to look at next.
void ReadSlavesFrom(uint64_t* cursor, Filesystem::DirectoryEntry* entries, uint32_t capacity,
                    uint32_t* count);

} // namespace FeatherOS::Devices

#endif
