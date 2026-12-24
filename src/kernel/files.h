#ifndef FEATHEROS_FILES_H
#define FEATHEROS_FILES_H

#include "kernel/accounts.h"
#include "kernel/filesystem/vfs.h"
#include "kernel/ipc/local_socket.h"
#include "kernel/memory/memory_object.h"
#include "kernel/network/socket.h"
#include "kernel/pipe.h"
#include "kernel/security/credentials.h"
#include "kernel/security/derive.h"
#include "kernel/sync/mutex.h"
#include "user/syscall_abi.h"

#include <optional>
#include <stdint.h>

// Per-process file descriptors. A descriptor names an open file, which dup and Spawn can share
// between descriptors and processes; it keeps the offset and closes when its last descriptor
// does. Functions return the value a syscall hands back: a result, or a User::SyscallError code.
// Buffers are kernel memory. Paths are absolute, and may hold symbolic links, "." and "..": each
// call walks its paths (VFS::ResolvePath) holding no lock but one volume's at a time, following a
// link in the last component unless it says otherwise, and fails with SyscallErrorLoop past
// User::MaximumSymbolicLinks links.
//
// A call on a path then holds the lock of the volume the path is on for its whole check-then-act
// sequence, and a call on a descriptor the lock of its file's volume, so operations on different
// volumes run in parallel and those on one volume do not interleave. Mount, unmount, remount and
// chdir are serialized by a lock of their own, and the descriptor tables by a short one that is
// never held across a call into a driver. The order is in "Locking" in docs/development.md.
namespace FeatherOS::Terminals
{
class Terminal;
} // namespace FeatherOS::Terminals

namespace FeatherOS::PseudoTerminals
{
struct Pair;
} // namespace FeatherOS::PseudoTerminals

namespace FeatherOS::Files
{

struct OpenFile;

// Who a call is for: the credentials it decides on, held by the caller for the whole call, and the
// file mask it creates under, and the payer what it creates is charged to. The kernel's own calls
// use KernelCaller (uid 0, no mask, nothing refused).
struct Caller
{
    const Security::Credentials* credentials;
    uint32_t file_mask;
    Accounts::Payer payer = {};
};
extern const Caller KernelCaller;

// What a path call asks of the node it names, or of its parent for the calls that change a
// directory.
enum class Want : uint8_t
{
    Lookup,
    Stat,
    Search,
    List,
    Read,
    Write,
    Execute,
    CreateIn,
    RemoveFrom,
    Attributes,
};

enum class Kind : uint8_t
{
    None,
    Terminal,
    File,
    Pipe,
    Socket,
    // A pseudo-terminal's master; its slave is a Terminal.
    PseudoTerminalMaster,
    // /dev/fb0: only DeviceControl uses it, which makes it a console's owner. It is always
    // close-on-exec and never inherited, so one process at most refers to it.
    Framebuffer,
    // "/dev/mouse": reads whole User::InputEvent records from the pointer queue, from the cursor
    // the open file keeps; writes are discarded.
    PointerEvents,
    // A memory object (memfd_create): no data to read or write, only Truncate and, later, mapping.
    // The file holds one reference to the object and gives it up when its last descriptor closes.
    Memory,
    // A local (AF_UNIX) stream socket: Read and Write are Receive and Send.
    LocalSocket,
    // "/dev/audio": one playback stream; writes queue frames, DeviceControl takes the Audio
    // requests, and the last close lets the stream play out.
    Audio,
};

struct Slot
{
    OpenFile* file;
    bool close_on_exec;
};

// The slots are a heap array that starts at 32 entries the first time something is put in it and
// doubles, but never past the soft limit in force or User::MaximumDescriptorLimit, and is freed by
// CloseAll. A new descriptor gets a number below the soft limit; lowering the limit closes
// nothing. A zero-filled table has no descriptors at all, not even the console, and limits of 0
// until OpenConsole or Inherit sets them. Everything here runs under the table lock.
struct Table
{
    Table() = default;
    Table(const Table&) = delete;
    Table& operator=(const Table&) = delete;

    Slot* slots = nullptr;
    uint32_t capacity = 0;
    uint32_t soft_limit = User::DefaultDescriptorLimit;
    uint32_t hard_limit = User::MaximumDescriptorLimit;
};

// The lock that guards every descriptor table, for a caller that counts a table while it holds a
// spinlock of its own: it is taken before such a lock, never after.
extern Sync::Mutex table_lock;

// Keeps an open file, and the pipe, socket or pair behind it, from being closed or freed for the
// length of one call, though another thread closes its descriptor meanwhile. Once the last
// descriptor is closed, calls that would wait on it fail with SyscallErrorBadDescriptor; the file
// closes when the last hold ends. Lives on the stack of one call: not copyable or movable.
class FileHold
{
public:
    FileHold() = default;
    ~FileHold();
    FileHold(const FileHold&) = delete;
    FileHold& operator=(const FileHold&) = delete;

    // Ends the hold early; the last reference closes the file here.
    void Release() EXCLUDES(table_lock);
    // Null unless FindSocket filled the hold.
    Network::Sockets::Socket* Socket() const;

private:
    friend struct HoldAccess;
    OpenFile* file = nullptr;
};

// Puts the console, whose terminal is console, at descriptors 0, 1, and 2, and gives the table the
// default limits. False if the table could not be allocated.
bool OpenConsole(Table* table, Terminals::Terminal* console);
// No bound: Inherit gives every descriptor.
constexpr uint32_t InheritAll = UINT32_MAX;
// Distinct disk files open at once, and the pool the DiskFiles account shares.
constexpr uint32_t MaximumOpenDiskFiles = 1024;
// Gives child every descriptor of parent below bound that is not close-on-exec, and parent's
// limits, except Framebuffer ones. A bound of 3 keeps descriptors 0 to 2, one of 0 none. False,
// with child empty and nothing shared, if the child's table could not be allocated.
bool Inherit(Table* child, const Table* parent, uint32_t bound = InheritAll);
// Inherit for a set-ID program (docs/design/security.md 5.9): only descriptors below the lower of
// bound and 3, the default limits, and /dev/null, opened read-write, at each of 0 to 2 that is
// missing. 0, or the error that stopped it; the child's table is then left for CloseAll.
uint64_t InheritSetId(Table* child, const Table* parent, uint32_t bound);
// Stores the table's limits in previous and then, if requested is not null, sets them:
// SyscallErrorInvalidArgument if soft is above hard, and SyscallErrorNotPermitted if hard is above
// User::MaximumDescriptorLimit.
uint64_t DescriptorLimits(Table* table, const User::ResourceLimits* requested,
                          User::ResourceLimits* previous);
// Called, with the open file as its identity, when the last descriptor of a Framebuffer file
// closes, to end its ownership of a console. Without one, closing does nothing more.
using FramebufferRelease = void (*)(const void* owner);
void SetFramebufferRelease(FramebufferRelease release);
// The open file behind a Framebuffer descriptor, which stays open until DropFramebuffer even if a
// thread closes the descriptor meanwhile. SyscallErrorBadDescriptor, or SyscallErrorNotTerminal
// for another kind. nonblocking, if not null, receives whether the file is O_NONBLOCK.
uint64_t HoldFramebuffer(Table* table, uint64_t descriptor, const void** owner,
                         bool* nonblocking = nullptr);
// Ends a hold; the last reference runs the release hook.
void DropFramebuffer(const void* owner);
// Reads and writes on terminals go through the process instead of this table.
Kind KindOf(const Table* table, uint64_t descriptor);
// The caller's controlling terminal and the generation it saw it at, from one look at the process
// (docs/design/security-S3a-2.md 1.6). A bare terminal stands for its present generation.
struct Controlling
{
    Controlling(Terminals::Terminal* found = nullptr, uint64_t seen = 0)
        : terminal(found), generation(seen)
    {
    }
    Terminals::Terminal* terminal;
    uint64_t generation;
};
// What a terminal call needs of the open file behind a descriptor. generation is 0 (Exempt) for a
// file no hang-up ends.
struct TerminalUse
{
    Terminals::Terminal* terminal;
    uint64_t generation;
    bool readable;
};
// "/dev/tty" opens controlling.terminal, or fails with SyscallErrorNoDevice if it is null.
// "/dev/ptmx" creates a pseudo-terminal pair and opens its master, and "/dev/pts/N" opens a slave.
// With User::OpenNoFollow a link in the last component fails with SyscallErrorLoop. mode is 0 (a
// new file gets 0666) or User::ModeGiven plus the bits, else SyscallErrorInvalidArgument; a new
// file gets caller's user and group and the mode less its mask. User::OpenExclusive with
// OpenCreate: a name that exists is SyscallErrorExists. A file opened for writing has its set-ID
// bits cleared on the medium before the descriptor exists (docs/design/security-S2a.md 4); a
// refused open changes nothing. The caller's uid 0 gives the open file the right to take the
// blocks a volume keeps for it.
// A device is opened by the rules of docs/design/security-S3a-2.md 2: SyscallErrorAccessDenied for
// a console the caller's effective uid is not 0 for, or another user's pty slave, and
// SyscallErrorNotPermitted for fb0 and mouse without RightSeat, and for audio without RightSound
// by an effective uid other than 0. A console file is stamped with the
// console's generation, except one opened without OpenRead by a real uid of 0.
uint64_t Open(Table* table, const char* path, uint64_t flags, const Caller& caller,
              const Controlling& controlling = {}, uint64_t mode = 0);
// The terminal behind a descriptor, or SyscallErrorNotTerminal for another kind. Terminals live
// as long as the kernel.
uint64_t FindTerminal(Table* table, uint64_t descriptor, Terminals::Terminal** terminal);
// The same with the open file's stamp and whether it can read.
uint64_t FindTerminal(Table* table, uint64_t descriptor, TerminalUse* use);
// The same, for a call that reads or writes the terminal: a pseudo-terminal slave stays open, and
// its pair and output pipe stay allocated, until hold ends, though another thread closes the
// descriptor meanwhile. hold stays empty for the console. A write waiting for the master to read
// fails with SyscallErrorBadDescriptor once the last descriptor of the slave is closed.
uint64_t FindTerminal(Table* table, uint64_t descriptor, Terminals::Terminal** terminal,
                      FileHold* hold);
uint64_t FindTerminal(Table* table, uint64_t descriptor, TerminalUse* use, FileHold* hold);
// The pair behind a master descriptor, or SyscallErrorNotTerminal for another kind. It stays in
// use while the caller's descriptor holds it.
uint64_t FindPseudoTerminal(Table* table, uint64_t descriptor, PseudoTerminals::Pair** pair);
// A pipe or pty master read waits for data and a write for space, without holding a lock, until
// interrupted says to stop, unless the open file is User::OpenNonBlocking.
uint64_t Read(Table* table, uint64_t descriptor, void* buffer, uint64_t length,
              Pipes::InterruptCheck interrupted = nullptr);
uint64_t Write(Table* table, uint64_t descriptor, const void* buffer, uint64_t length,
               Pipes::InterruptCheck interrupted = nullptr);
// A User::Audio* request on an Audio file; GetInfo fills info.
uint64_t AudioControl(Table* table, uint64_t descriptor, uint64_t request, uint64_t argument,
                      User::AudioInfo* info, Pipes::InterruptCheck interrupted = nullptr);
// Puts a new pipe's read end and write end at the two lowest free descriptors. A full table fails
// with SyscallErrorTooManyOpenFiles, and one that cannot grow with SyscallErrorNoMemory.
uint64_t CreatePipe(Table* table, uint64_t flags, uint64_t* read_end, uint64_t* write_end,
                    const Accounts::Payer& payer = {});
// Puts a new socket at the lowest free descriptor.
uint64_t CreateSocket(Table* table, uint64_t family, uint64_t type, uint64_t protocol,
                      const Accounts::Payer& payer = {});
// Puts an open socket, such as a connection Accept returned, at the lowest free descriptor; on
// failure the socket is closed. flags are User::SocketCloseOnExec and User::SocketNonBlocking.
uint64_t AddSocket(Table* table, Network::Sockets::Socket* socket, uint64_t flags);
// User::Poll* events for a descriptor other than a terminal, or PollInvalid if it is not open.
int16_t PollEvents(Table* table, uint64_t descriptor);
// Fills hold, which must be empty: the socket stays allocated and open while the hold lasts, though
// another thread closes the descriptor meanwhile. SyscallErrorBadDescriptor, or
// SyscallErrorNotSocket for another kind of descriptor, leave it empty. nonblocking, if not null,
// receives whether the open file is User::OpenNonBlocking.
uint64_t FindSocket(Table* table, uint64_t descriptor, FileHold* hold, bool* nonblocking = nullptr);
// Puts a new unconnected local socket at the lowest free descriptor; flags are
// User::SocketCloseOnExec and User::SocketNonBlocking.
uint64_t CreateLocalSocket(Table* table, uint64_t flags, const Accounts::Payer& payer = {});
// Puts an open local socket, such as a connection Accept returned, at the lowest free descriptor;
// on failure it is closed, with no lock held. flags as for CreateLocalSocket.
uint64_t AddLocalSocket(Table* table, LocalSockets::Endpoint* endpoint, uint64_t flags);
// Puts two connected local sockets at the two lowest free descriptors, as CreatePipe does; owner
// is the process ID each reports as its peer.
uint64_t CreateLocalSocketPair(Table* table, uint64_t flags, uint64_t owner, uint64_t* first,
                               uint64_t* second, const Accounts::Payer& payer = {});
// As FindSocket, for a local socket: the endpoint stays open while the hold lasts, though another
// thread closes the descriptor meanwhile, and a call that would wait on it then fails with
// SyscallErrorBadDescriptor. SyscallErrorNotSocket for another kind of descriptor.
uint64_t FindLocalSocket(Table* table, uint64_t descriptor, FileHold* hold,
                         LocalSockets::Endpoint** endpoint, bool* nonblocking = nullptr);
// Descriptor passing (D11, D12 in docs/design/M36.md). Pin adds a reference to the file behind a
// descriptor, counted as a descriptor of its own, so the file stays whole, with its object and its
// pipe ends, while it travels, even if every real descriptor closes. It refuses local sockets and
// the framebuffer with SyscallErrorInvalidArgument (a queue could then hold itself: no other kind
// can hold a file), SyscallErrorBadDescriptor, and SyscallErrorTooManyReferences past
// User::MaximumInFlightDescriptors pins in the whole system. A pinned file ends exactly once:
// Install takes the pin over into a new descriptor, or Unpin drops it, closing the file if it was
// the last reference, with no lock held (a disk file takes its volume's lock). Install gives the
// lowest free descriptor, close-on-exec if flags has User::DescriptorCloseOnExec; on failure
// (SyscallErrorTooManyOpenFiles, SyscallErrorNoMemory) the file is still pinned and the caller
// unpins it.
uint64_t Pin(Table* table, uint64_t descriptor, OpenFile** file);
void Unpin(OpenFile* file);
uint64_t Install(Table* table, OpenFile* file, uint64_t flags);
// For tests: files pinned now.
uint32_t PinnedCount();
// Puts a new, empty memory object at the lowest free descriptor. flags is 0 or
// User::MemoryObjectCloseOnExec, else SyscallErrorInvalidArgument.
uint64_t CreateMemoryObject(Table* table, uint64_t flags);
// The object behind a Kind::Memory descriptor, with a reference added for the caller to give back
// with Memory::ReleaseObject, though another thread closes the descriptor meanwhile.
// SyscallErrorBadDescriptor, or SyscallErrorNoDevice for another kind.
uint64_t FindMemoryObject(Table* table, uint64_t descriptor, Memory::Object** object);
// Sizes the memory object once (Memory::SizeObject), charging owner, the sizing process's ID:
// length is rounded up to pages. SyscallErrorBadDescriptor; SyscallErrorInvalidArgument for any
// other kind of descriptor, a length above INT64_MAX or a size that differs from the first.
uint64_t Truncate(Table* table, uint64_t descriptor, uint64_t length, uint64_t owner);
// offset is signed, added to the origin whence names; returns the new offset.
uint64_t Seek(Table* table, uint64_t descriptor, uint64_t offset, uint64_t whence);
uint64_t Close(Table* table, uint64_t descriptor);
// With User::DuplicateExact, makes target name descriptor's file, closing what target named, and
// fails with SyscallErrorBadDescriptor for a target at or above the soft limit; otherwise uses the
// lowest free descriptor at or above target, and fails with SyscallErrorInvalidArgument for a
// target at or above the soft limit and SyscallErrorTooManyOpenFiles when none is free. Returns
// the new descriptor.
uint64_t Duplicate(Table* table, uint64_t descriptor, uint64_t target, uint64_t flags);
// Returns the descriptor's User::Descriptor* flags, after setting them to value if set is true.
uint64_t DescriptorFlags(Table* table, uint64_t descriptor, bool set, uint64_t value);
// Returns the open file's access, User::OpenAppend and User::OpenNonBlocking flags, after setting
// the last two from value if set is true; value's access flags are ignored.
uint64_t StatusFlags(Table* table, uint64_t descriptor, bool set, uint64_t value);
uint64_t CountOpen(const Table* table);
uint64_t CountOpenLocked(const Table* table) REQUIRES(table_lock);
// A file or a symbolic link, not followed.
uint64_t Remove(const char* path, const Caller& caller);
uint64_t ReadDirectory(const char* path, uint64_t index, User::DirectoryEntry* entry,
                       const Caller& caller);
// VFS::ReadDirectoryEntries after following path: the entries written, at most capacity and at
// most MaximumDirectoryBatch, or a syscall error. *cursor moves only with a success. Wants to list
// path and holds its volume from that check to the last entry read.
uint64_t ReadDirectoryEntries(const char* path, uint64_t* cursor, User::DirectoryEntry* entries,
                              uint32_t capacity, const Caller& caller);
// A link at path, not followed, makes it SyscallErrorExists. mode as for Open, 0 being 0777.
uint64_t MakeDirectory(const char* path, const Caller& caller, uint64_t mode = 0);
// 0 for a directory, otherwise SyscallErrorNotDirectory or SyscallErrorNotFound.
uint64_t CheckDirectory(const char* path, const Caller& caller);
// Checks the directory and copies its physical path, without links, into working_directory under
// the namespace lock, so an unmount sees either the old working directory or the new one.
uint64_t ChangeDirectory(const char* path, char (&working_directory)[User::MaximumPathLength],
                         const Caller& caller);
// Mounts the instance of type named source at point, which must be a directory or not exist, in an
// existing directory. SyscallErrorUnknownFilesystemType for a type nothing registered,
// SyscallErrorNotFound for an unknown source, SyscallErrorBusy if the point is taken or the
// instance is mounted elsewhere, SyscallErrorInputOutput if its volume could not be reopened. A
// filesystem that refuses writes mounts read-only whatever mode asks. SyscallErrorInvalidArgument
// for setuid on anything but ext or with owned, and for owned on a driver that cannot squash.
uint64_t Mount(const char* source, const char* point, const char* type, const Caller& caller,
               Filesystem::MountMode mode = Filesystem::MountMode::ReadWrite,
               const VFS::MountFlags& flags = {});
// True if some process's working directory is point or lies inside it.
using WorkingDirectoryCheck = bool (*)(const char* point);
// SyscallErrorNotFound if point does not exist, SyscallErrorInvalidArgument if it is not a mount
// point, SyscallErrorBusy while a file on it is open, a working directory is inside it or another
// mount point lies inside it, and SyscallErrorInputOutput if its data could not be synced.
uint64_t Unmount(const char* point, WorkingDirectoryCheck in_use, const Caller& caller);
// Unmounts every mount of the removable disk called disk, flushes the drive and stops it.
// SyscallErrorNotFound for an unknown disk, SyscallErrorOperationNotSupported for one that is not
// removable (vda), SyscallErrorBusy while any of its mounts is in use, with nothing unmounted, and
// SyscallErrorInputOutput if a sync or the flush failed. 0 for a disk already ejected.
uint64_t Eject(const char* disk, WorkingDirectoryCheck in_use);
// Changes the mode of the mount at point; it follows links, and the mount's own mode only changes,
// not the mounts inside it. SyscallErrorInvalidArgument if point is not a mount point or is /dev,
// SyscallErrorNotFound if it does not exist, SyscallErrorBusy while a file on it is open for
// writing (to read-only) or when the remount would replay a journal and any file on it is open,
// SyscallErrorReadOnly for read-write on /system, /proc or a filesystem that refuses writes, and
// SyscallErrorInputOutput if it could not be made read-only (it stays mounted and refusing
// writes if its journal aborted). With flags, the mount's noexec and setuid become as given, so a
// remount that asks for neither clears them; SyscallErrorInvalidArgument for owned flags, and for
// setuid on a mount that is not ext or is squashed.
uint64_t Remount(const char* point, Filesystem::MountMode mode, const Caller& caller,
                 const VFS::MountFlags* flags = nullptr);
// SyscallErrorInputOutput if a mounted filesystem could not write its changes.
uint64_t SyncAll();
// What the writeback task calls: syncs the mounts that want it, SyscallErrorInputOutput if one
// failed.
uint64_t SyncPeriodic();
// Fails unless the directory is empty; a link is SyscallErrorNotDirectory.
uint64_t RemoveDirectory(const char* path, const Caller& caller);
// Within one filesystem; replaces a file or link at to, but neither a directory nor an open file.
// Links in the last components are not followed. With User::RenameNoReplace, any entry at to,
// whatever it is, gives SyscallErrorExists under the same volume lock, and nothing is replaced.
uint64_t Rename(const char* from, const char* to, const Caller& caller, uint64_t flags = 0);
uint64_t Stat(const char* path, User::FileStatus* status, const Caller& caller);
// 0 if the caller's real uid and gid (the supplementary groups too) may do all of wanted
// (User::AccessRead, AccessWrite, AccessExecute or 0 for existence) on the file at path, which
// is followed. The path itself is walked as the real ids too. SyscallErrorAccessDenied for the
// first bit missing; SyscallErrorReadOnly for Write on a read-only mount, and Execute on a noexec
// one is SyscallErrorAccessDenied. SyscallErrorInvalidArgument for other bits.
uint64_t Access(const char* path, uint64_t wanted, const Caller& caller);
// Stat that describes a link in the last component itself, as lstat does.
uint64_t LinkStat(const char* path, User::FileStatus* status, const Caller& caller);
// Copies at most capacity bytes of the target of the link at path (not followed), without a
// terminator, and returns how many. SyscallErrorInvalidArgument for something else than a link.
uint64_t ReadLink(const char* path, char* buffer, uint64_t capacity, const Caller& caller);
// Makes path (not followed) a symbolic link to target, stored as given and not checked; an empty
// target fails with SyscallErrorNotFound. SyscallErrorExists if path exists, SyscallErrorReadOnly
// on a read-only filesystem, SyscallErrorNotPermitted where the filesystem cannot hold links
// (FAT16 and the virtual filesystems, as Linux's vfat answers).
uint64_t SymbolicLink(const char* target, const char* path, const Caller& caller);
// A second name, to, for the file from; neither is followed, as on Linux. SyscallErrorCrossDevice
// across filesystems, SyscallErrorNotPermitted for a directory or where the filesystem cannot hold
// hard links (every writable one so far), and the other errors as SymbolicLink.
uint64_t Link(const char* from, const char* to, const Caller& caller);
// Sets the permission bits of what path names (a final link followed unless User::ChangeNoFollow,
// which makes a link SyscallErrorOperationNotSupported), at most 07777 else
// SyscallErrorInvalidArgument. SyscallErrorNotPermitted unless the caller owns it or is uid 0, and
// where the filesystem stores no owners; SyscallErrorReadOnly on a read-only mount (after the
// owner test); a regular file keeps 07777 and anything else 01777; 02000 needs a group the caller
// is in or uid 0; a set-ID bit added to a file with an open writer is SyscallErrorBusy.
uint64_t ChangeMode(const char* path, uint64_t mode, uint64_t flags, const Caller& caller);
// Gives what path names the user in bits 0 to 31 of ids and the group in bits 32 to 63
// (User::KeepId leaves one). The user only by uid 0 or, naming the present one, by the owner; the
// group by uid 0 or by the owner to a group it is in. Naming either takes a regular file's set-ID
// bits in the same write; both kept does nothing. Errors as ChangeMode, and flags too.
uint64_t ChangeOwner(const char* path, uint64_t ids, uint64_t flags, const Caller& caller);
// ChangeMode and ChangeOwner for the open disk or /tmp file at descriptor, with the same rules and
// errors. SyscallErrorBadDescriptor for a bad descriptor; SyscallErrorNotPermitted for a pipe,
// socket, terminal, device or memory object, which store none; SyscallErrorReadOnly on a read-only
// mount such as /system.
uint64_t FileChangeMode(Table* table, uint64_t descriptor, uint64_t mode, const Caller& caller);
uint64_t FileChangeOwner(Table* table, uint64_t descriptor, uint64_t ids, const Caller& caller);
// Sets the access and modification times of what path names (a final link is not followed with
// User::ChangeNoFollow); a null request is both User::TimeNow. The owner and uid 0 may give any
// time, anyone else only TimeNow or TimeOmit and with write access (SyscallErrorAccessDenied
// otherwise, SyscallErrorNotPermitted for an explicit time); a nanosecond count past 999999999
// that is not one of those is SyscallErrorInvalidArgument. SyscallErrorReadOnly on a read-only
// mount, before the permission checks; SyscallErrorNotPermitted where times are not stored (FAT,
// devices). The status-change time becomes now. Nothing changes when both are TimeOmit.
uint64_t SetFileTimes(const char* path, const User::FileTimeChange* request, uint64_t flags,
                      const Caller& caller);
// The same for the open disk or /tmp file at descriptor (write access means opened for writing);
// errors as FileChangeMode.
uint64_t FileSetFileTimes(Table* table, uint64_t descriptor, const User::FileTimeChange* request,
                          const Caller& caller);
// The pure part: what SetFileTimes writes for request given the current time (absent when the clock
// cannot be read, which fails TimeNow), or the error. owner false refuses explicit times.
uint64_t ResolveFileTimes(const User::FileTimeChange* request,
                          const std::optional<Filesystem::Timestamp>& now, bool owner,
                          Filesystem::AttributeChange* change);
// Copies the physical path of what path names, with its terminator, as realpath gives it.
// SyscallErrorNotFound if it does not exist, SyscallErrorRange if it does not fit; returns its
// length.
uint64_t ResolvePath(const char* path, char* buffer, uint64_t capacity, const Caller& caller);
uint64_t StatDescriptor(Table* table, uint64_t descriptor, User::FileStatus* status);
void CloseAll(Table* table);

// A program file for Spawn, open for reading while it is loaded, so it cannot be written,
// replaced or removed meanwhile.
class ProgramFile
{
public:
    ProgramFile() = default;
    ~ProgramFile();
    ProgramFile(const ProgramFile&) = delete;
    ProgramFile& operator=(const ProgramFile&) = delete;

    // 0, or SyscallErrorAccessDenied without the execute bit (uid 0 needs none) or on a noexec
    // mount, SyscallErrorNotFound, SyscallErrorIsDirectory, SyscallErrorNotExecutable for a device
    // or an empty file, SyscallErrorBusy while it is open for writing,
    // SyscallErrorTooManyFilesInSystem or SyscallErrorNoMemory.
    uint64_t Open(const char* path, const Caller& caller);
    // The mode, owner, group and set-ID volume flag of the node Open opened, read under the one
    // hold of its volume that opened it; valid after Open returned 0.
    const Security::ProgramNode& Program() const;
    uint64_t Size() const;
    // Fills the whole buffer or fails; also fails when the task holds another volume's lock.
    bool ReadAt(uint64_t offset, void* buffer, uint64_t size);
    // Hands the open file, with its use count, to an empty ProgramFile; this one is then closed.
    void MoveTo(ProgramFile* destination);

private:
    VFS::FileHandle handle = {};
    Security::ProgramNode program = {};
    bool open = false;
    bool tracked = false;
};
#ifdef FEATHEROS_HOST_TEST
// Frees the disk-file table, if no file is open, so a test sees it grow from its first size.
bool ResetDiskFileTable();

namespace Testing
{
// Takes the volume lock of the mount holding path, and a user of that mount, until ReleaseVolume,
// as the task would in the middle of a call on that volume.
void* HoldVolume(const char* path);
void ReleaseVolume(void* hold);
// Holds the descriptor-table lock, which no call holds across a driver call or while waiting for a
// volume lock.
void LockTable();
void UnlockTable();
// Called, with a name, at the points inside a call where it holds a volume lock between two
// driver calls ("open.created": a file Open found or created, before it is counted as in use) or
// between pinning a file and taking its volume lock ("read.pinned": Read). "enter.walked" and
// "walk.link" come before the hold of a check, "enter.held", "list.held", "link.held" and
// "remount.held" inside it. "program.opened": ProgramFile::Open, after its hold ended.
using PauseHook = void (*)(const char* point);
void SetPauseHook(PauseHook hook);
} // namespace Testing
#endif
// Waits for the filesystem calls in progress on every mount, blocks all later ones and detaches
// every mount (a journalled volume is closed), for shutdown; false if one did not close cleanly.
bool Quiesce();

} // namespace FeatherOS::Files

#endif
