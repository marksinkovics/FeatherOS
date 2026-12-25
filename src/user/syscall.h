#ifndef FEATHEROS_USER_SYSCALL_H
#define FEATHEROS_USER_SYSCALL_H

#include "syscall_abi.h"

#include <stdint.h>

namespace FeatherOS::User
{

inline uint64_t Syscall(SyscallNumber number, uint64_t first = 0, uint64_t second = 0,
                        uint64_t third = 0)
{
#if defined(__x86_64__)
    uint64_t result = static_cast<uint64_t>(number);
    asm volatile("int $0x80" : "+a"(result) : "D"(first), "S"(second), "d"(third) : "memory", "cc");
    return result;
#elif defined(__aarch64__)
    register uint64_t syscall_number asm("x8") = static_cast<uint64_t>(number);
    register uint64_t result asm("x0") = first;
    register uint64_t argument1 asm("x1") = second;
    register uint64_t argument2 asm("x2") = third;
    asm volatile("svc #0"
                 : "+r"(result)
                 : "r"(syscall_number), "r"(argument1), "r"(argument2)
                 : "memory", "cc");
    return result;
#else
#error "Unsupported userspace syscall architecture"
#endif
}

inline uint64_t WriteCharacter(uint64_t character)
{
    return Syscall(SyscallNumber::WriteCharacter, character);
}

[[noreturn]] inline void Exit(uint64_t status)
{
    Syscall(SyscallNumber::Exit, status);
    __builtin_trap();
}

// Blocks until the user presses Enter; returns the line length or a syscall error.
inline uint64_t ReadLine(char* buffer, uint64_t capacity, const char* prompt)
{
    return Syscall(SyscallNumber::ReadLine, reinterpret_cast<uint64_t>(buffer), capacity,
                   reinterpret_cast<uint64_t>(prompt));
}

// Starts the program named by the first word of command_line; returns its process ID.
inline uint64_t Spawn(const char* command_line, uint64_t flags = 0,
                      const char* environment = nullptr)
{
    return Syscall(SyscallNumber::Spawn, reinterpret_cast<uint64_t>(command_line), flags,
                   reinterpret_cast<uint64_t>(environment));
}

// Spawn with a SpawnRequest: the child's identity, rights, descriptors, directory and file mask as
// the request asks and the caller's own rights allow.
inline uint64_t SpawnWith(const char* command_line, const SpawnRequest* request,
                          const char* environment = nullptr)
{
    return Syscall(SyscallNumber::SpawnWith, reinterpret_cast<uint64_t>(command_line),
                   reinterpret_cast<uint64_t>(request), reinterpret_cast<uint64_t>(environment));
}

// Waits for a child started with Spawn and stores its exit status.
inline uint64_t Wait(uint64_t process_id, uint64_t* status, uint64_t flags = 0)
{
    return Syscall(SyscallNumber::Wait, process_id, reinterpret_cast<uint64_t>(status), flags);
}

// Returns the current UTC time in nanoseconds since 1970-01-01, or a syscall error.
inline uint64_t ReadClock()
{
    return Syscall(SyscallNumber::ReadClock);
}

inline uint64_t ExtendHeap(uint64_t increment)
{
    return Syscall(SyscallNumber::ExtendHeap, increment);
}

inline uint64_t Sleep(uint64_t milliseconds)
{
    return Syscall(SyscallNumber::Sleep, milliseconds);
}

inline uint64_t ReadUptime()
{
    return Syscall(SyscallNumber::ReadUptime);
}

inline uint64_t ReadMonotonic()
{
    return Syscall(SyscallNumber::ReadMonotonic);
}

inline uint64_t MemoryMap(const MemoryMapRequest* request)
{
    return Syscall(SyscallNumber::MemoryMap, reinterpret_cast<uint64_t>(request));
}

inline uint64_t MemoryUnmap(uint64_t address, uint64_t length)
{
    return Syscall(SyscallNumber::MemoryUnmap, address, length);
}

inline uint64_t MemoryObjectCreate(uint64_t flags)
{
    return Syscall(SyscallNumber::MemoryObjectCreate, flags);
}

inline uint64_t Truncate(uint64_t descriptor, uint64_t length)
{
    return Syscall(SyscallNumber::Truncate, descriptor, length);
}

inline uint64_t CurrentCpu()
{
    return Syscall(SyscallNumber::CurrentCpu);
}

inline uint64_t OpenFile(const char* path, uint64_t flags, uint64_t mode = 0)
{
    return Syscall(SyscallNumber::Open, reinterpret_cast<uint64_t>(path), flags, mode);
}

inline uint64_t ReadFile(uint64_t descriptor, void* buffer, uint64_t length)
{
    return Syscall(SyscallNumber::Read, descriptor, reinterpret_cast<uint64_t>(buffer), length);
}

inline uint64_t WriteFile(uint64_t descriptor, const void* buffer, uint64_t length)
{
    return Syscall(SyscallNumber::Write, descriptor, reinterpret_cast<uint64_t>(buffer), length);
}

inline uint64_t CloseFile(uint64_t descriptor)
{
    return Syscall(SyscallNumber::Close, descriptor);
}

inline uint64_t SeekFile(uint64_t descriptor, uint64_t offset, uint64_t whence = SeekFromStart)
{
    return Syscall(SyscallNumber::Seek, descriptor, offset, whence);
}

inline uint64_t RemoveFile(const char* path)
{
    return Syscall(SyscallNumber::Remove, reinterpret_cast<uint64_t>(path));
}

inline uint64_t MakeDirectory(const char* path, uint64_t mode = 0)
{
    return Syscall(SyscallNumber::MakeDirectory, reinterpret_cast<uint64_t>(path), mode);
}

inline uint64_t ChangeMode(const char* path, uint64_t mode, uint64_t flags = 0)
{
    return Syscall(SyscallNumber::ChangeMode, reinterpret_cast<uint64_t>(path), mode, flags);
}

// A half of ids that is KeepId stays as it is.
inline uint64_t ChangeOwner(const char* path, uint32_t user, uint32_t group, uint64_t flags = 0)
{
    return Syscall(SyscallNumber::ChangeOwner, reinterpret_cast<uint64_t>(path),
                   user | (static_cast<uint64_t>(group) << 32), flags);
}

inline uint64_t FileChangeMode(uint64_t descriptor, uint64_t mode)
{
    return Syscall(SyscallNumber::FileChangeMode, descriptor, mode);
}

inline uint64_t FileChangeOwner(uint64_t descriptor, uint32_t user, uint32_t group)
{
    return Syscall(SyscallNumber::FileChangeOwner, descriptor,
                   user | (static_cast<uint64_t>(group) << 32));
}

inline uint64_t SetFileTimes(const char* path, const FileTimeChange* times, uint64_t flags)
{
    return Syscall(SyscallNumber::SetFileTimes, reinterpret_cast<uint64_t>(path),
                   reinterpret_cast<uint64_t>(times), flags);
}

inline uint64_t GetRandom(void* buffer, uint64_t length, uint64_t flags)
{
    return Syscall(SyscallNumber::GetRandom, reinterpret_cast<uint64_t>(buffer), length, flags);
}

inline uint64_t Trace(TraceRequest request, uint64_t process_id, TraceBlock* block)
{
    return Syscall(SyscallNumber::Trace, static_cast<uint64_t>(request), process_id,
                   reinterpret_cast<uint64_t>(block));
}

inline uint64_t FileSetFileTimes(uint64_t descriptor, const FileTimeChange* times)
{
    return Syscall(SyscallNumber::FileSetFileTimes, descriptor, reinterpret_cast<uint64_t>(times));
}

inline uint64_t SetFileMask(uint64_t mask)
{
    return Syscall(SyscallNumber::SetFileMask, mask);
}

inline uint64_t Access(const char* path, uint64_t wanted)
{
    return Syscall(SyscallNumber::Access, reinterpret_cast<uint64_t>(path), wanted);
}

inline uint64_t RemoveDirectory(const char* path)
{
    return Syscall(SyscallNumber::RemoveDirectory, reinterpret_cast<uint64_t>(path));
}

inline uint64_t Rename(const char* from, const char* to, uint64_t flags = 0)
{
    return Syscall(SyscallNumber::Rename, reinterpret_cast<uint64_t>(from),
                   reinterpret_cast<uint64_t>(to), flags);
}

inline uint64_t Shutdown(uint64_t action)
{
    return Syscall(SyscallNumber::Shutdown, action);
}

inline uint64_t ChangeDirectory(const char* path)
{
    return Syscall(SyscallNumber::ChangeDirectory, reinterpret_cast<uint64_t>(path));
}

inline uint64_t CurrentDirectory(char* buffer, uint64_t capacity)
{
    return Syscall(SyscallNumber::CurrentDirectory, reinterpret_cast<uint64_t>(buffer), capacity);
}

inline uint64_t ReadDirectory(const char* path, uint64_t index, DirectoryEntry* entry)
{
    return Syscall(SyscallNumber::ReadDirectory, reinterpret_cast<uint64_t>(path), index,
                   reinterpret_cast<uint64_t>(entry));
}

inline uint64_t ReadDirectoryEntries(const char* path, DirectoryRead* read)
{
    return Syscall(SyscallNumber::ReadDirectoryEntries, reinterpret_cast<uint64_t>(path),
                   reinterpret_cast<uint64_t>(read));
}

inline uint64_t Stat(const char* path, FileStatus* status)
{
    return Syscall(SyscallNumber::Stat, reinterpret_cast<uint64_t>(path),
                   reinterpret_cast<uint64_t>(status));
}

inline uint64_t LinkStat(const char* path, FileStatus* status)
{
    return Syscall(SyscallNumber::LinkStat, reinterpret_cast<uint64_t>(path),
                   reinterpret_cast<uint64_t>(status));
}

inline uint64_t ReadLink(const char* path, char* buffer, uint64_t capacity)
{
    return Syscall(SyscallNumber::ReadLink, reinterpret_cast<uint64_t>(path),
                   reinterpret_cast<uint64_t>(buffer), capacity);
}

inline uint64_t SymbolicLink(const char* target, const char* path)
{
    return Syscall(SyscallNumber::SymbolicLink, reinterpret_cast<uint64_t>(target),
                   reinterpret_cast<uint64_t>(path));
}

inline uint64_t Link(const char* from, const char* to)
{
    return Syscall(SyscallNumber::Link, reinterpret_cast<uint64_t>(from),
                   reinterpret_cast<uint64_t>(to));
}

inline uint64_t ResolvePath(const char* path, char* buffer, uint64_t capacity)
{
    return Syscall(SyscallNumber::ResolvePath, reinterpret_cast<uint64_t>(path),
                   reinterpret_cast<uint64_t>(buffer), capacity);
}

inline uint64_t SyncFilesystems()
{
    return Syscall(SyscallNumber::Sync);
}

inline uint64_t ResourceLimit(uint64_t resource, const ResourceLimits* requested,
                              ResourceLimits* previous)
{
    return Syscall(SyscallNumber::ResourceLimit, resource, reinterpret_cast<uint64_t>(requested),
                   reinterpret_cast<uint64_t>(previous));
}

inline uint64_t DeviceControl(uint64_t descriptor, uint64_t request, uint64_t argument)
{
    return Syscall(SyscallNumber::DeviceControl, descriptor, request, argument);
}

inline uint64_t StatDescriptor(uint64_t descriptor, FileStatus* status)
{
    return Syscall(SyscallNumber::StatDescriptor, descriptor, reinterpret_cast<uint64_t>(status));
}

inline uint64_t Duplicate(uint64_t descriptor, uint64_t target, uint64_t flags)
{
    return Syscall(SyscallNumber::Duplicate, descriptor, target, flags);
}

inline uint64_t DescriptorFlags(uint64_t descriptor, bool set, uint64_t flags)
{
    return Syscall(SyscallNumber::DescriptorFlags, descriptor, set ? 1 : 0, flags);
}

inline uint64_t FileStatusFlags(uint64_t descriptor, bool set, uint64_t flags)
{
    return Syscall(SyscallNumber::FileStatusFlags, descriptor, set ? 1 : 0, flags);
}

inline uint64_t CreatePipe(uint64_t (&descriptors)[2], uint64_t flags)
{
    return Syscall(SyscallNumber::Pipe, reinterpret_cast<uint64_t>(descriptors), flags);
}

inline uint64_t ProcessGroup(uint64_t process_id)
{
    return Syscall(SyscallNumber::ProcessGroup, process_id);
}

inline uint64_t ForegroundGroup(uint64_t descriptor, bool set, uint64_t group)
{
    return Syscall(SyscallNumber::ForegroundGroup, descriptor, set ? 1 : 0, group);
}

inline uint64_t CreateSession()
{
    return Syscall(SyscallNumber::CreateSession);
}

inline uint64_t SessionId(uint64_t process_id)
{
    return Syscall(SyscallNumber::SessionId, process_id);
}

inline uint64_t TerminalControl(uint64_t descriptor, uint64_t request, uint64_t argument)
{
    return Syscall(SyscallNumber::TerminalControl, descriptor, request, argument);
}

inline uint64_t Mount(const char* source, const char* target, const char* type, uint64_t flags,
                      uint32_t owner = 0)
{
    const MountOwnerRequest request = {reinterpret_cast<uint64_t>(type), flags, owner, 0};
    return Syscall(SyscallNumber::Mount, reinterpret_cast<uint64_t>(source),
                   reinterpret_cast<uint64_t>(target), reinterpret_cast<uint64_t>(&request));
}

inline uint64_t Unmount(const char* target)
{
    return Syscall(SyscallNumber::Unmount, reinterpret_cast<uint64_t>(target));
}

inline uint64_t Eject(const char* disk)
{
    return Syscall(SyscallNumber::Eject, reinterpret_cast<uint64_t>(disk));
}

inline uint64_t ReadCredentials(ProcessCredentials* credentials)
{
    return Syscall(SyscallNumber::Credentials, reinterpret_cast<uint64_t>(credentials));
}

inline uint64_t Restrict(uint64_t rights)
{
    return Syscall(SyscallNumber::Restrict, rights);
}

inline uint64_t SetUserIds(uint64_t real, uint64_t effective, uint64_t saved)
{
    return Syscall(SyscallNumber::SetUserIds, real, effective, saved);
}

inline uint64_t SetGroupIds(uint64_t real, uint64_t effective, uint64_t saved)
{
    return Syscall(SyscallNumber::SetGroupIds, real, effective, saved);
}

inline uint64_t ProcessId()
{
    return Syscall(SyscallNumber::ProcessId);
}

inline uint64_t ParentProcessId()
{
    return Syscall(SyscallNumber::ParentProcessId);
}

inline uint64_t CreateSocket(uint64_t family, uint64_t type, uint64_t protocol)
{
    return Syscall(SyscallNumber::Socket, family, type, protocol);
}

// address is a SocketAddress, or a LocalSocketAddress for a local socket.
inline uint64_t Bind(uint64_t descriptor, const void* address)
{
    return Syscall(SyscallNumber::Bind, descriptor, reinterpret_cast<uint64_t>(address));
}

inline uint64_t SendTo(uint64_t descriptor, const SocketMessage* message, uint64_t flags)
{
    return Syscall(SyscallNumber::SendTo, descriptor, reinterpret_cast<uint64_t>(message), flags);
}

inline uint64_t ReceiveFrom(uint64_t descriptor, const SocketMessage* message, uint64_t flags)
{
    return Syscall(SyscallNumber::ReceiveFrom, descriptor, reinterpret_cast<uint64_t>(message),
                   flags);
}

inline uint64_t SetSocketOption(uint64_t descriptor, uint64_t option, uint64_t value)
{
    return Syscall(SyscallNumber::SetSocketOption, descriptor, option, value);
}

inline uint64_t GetSocketOption(uint64_t descriptor, uint64_t option, void* value)
{
    return Syscall(SyscallNumber::GetSocketOption, descriptor, option,
                   reinterpret_cast<uint64_t>(value));
}

inline uint64_t ExchangeNetworkSettings(const NetworkSettings* new_settings,
                                        NetworkSettings* old_settings, uint64_t changes)
{
    return Syscall(SyscallNumber::NetworkSettings, reinterpret_cast<uint64_t>(new_settings),
                   reinterpret_cast<uint64_t>(old_settings), changes);
}

inline uint64_t Connect(uint64_t descriptor, const void* address)
{
    return Syscall(SyscallNumber::Connect, descriptor, reinterpret_cast<uint64_t>(address));
}

inline uint64_t Listen(uint64_t descriptor, uint64_t backlog)
{
    return Syscall(SyscallNumber::Listen, descriptor, backlog);
}

inline uint64_t Accept(uint64_t descriptor, void* address, uint64_t flags)
{
    return Syscall(SyscallNumber::Accept, descriptor, reinterpret_cast<uint64_t>(address), flags);
}

inline uint64_t ShutdownSocket(uint64_t descriptor, uint64_t how)
{
    return Syscall(SyscallNumber::ShutdownSocket, descriptor, how);
}

inline uint64_t SocketName(uint64_t descriptor, void* address, bool peer)
{
    return Syscall(SyscallNumber::SocketName, descriptor, reinterpret_cast<uint64_t>(address),
                   peer ? 1 : 0);
}

inline uint64_t SocketPair(uint64_t family, uint64_t type, int32_t* descriptors)
{
    return Syscall(SyscallNumber::SocketPair, family, type,
                   reinterpret_cast<uint64_t>(descriptors));
}

inline uint64_t SendMessage(uint64_t descriptor, const SocketMessageHeader* header, uint64_t flags)
{
    return Syscall(SyscallNumber::SendMessage, descriptor, reinterpret_cast<uint64_t>(header),
                   flags);
}

inline uint64_t ReceiveMessage(uint64_t descriptor, SocketMessageHeader* header, uint64_t flags)
{
    return Syscall(SyscallNumber::ReceiveMessage, descriptor, reinterpret_cast<uint64_t>(header),
                   flags);
}

inline uint64_t PollDescriptors(PollDescriptor* descriptors, uint64_t count, uint64_t milliseconds)
{
    return Syscall(SyscallNumber::Poll, reinterpret_cast<uint64_t>(descriptors), count,
                   milliseconds);
}

inline uint64_t SetClock(uint64_t nanoseconds)
{
    return Syscall(SyscallNumber::SetClock, nanoseconds);
}

} // namespace FeatherOS::User

#endif
