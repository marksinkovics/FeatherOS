#ifndef FEATHEROS_IPC_LOCAL_SOCKET_CALLS_H
#define FEATHEROS_IPC_LOCAL_SOCKET_CALLS_H

#include "kernel/files.h"
#include "kernel/ipc/local_socket.h"
#include "kernel/memory/user_copy.h"
#include "kernel/security/credentials.h"

#include <stdint.h>

// The socket syscalls for descriptors of Files::Kind::LocalSocket, which process.cpp hands over
// after it has looked at the descriptor's kind: each takes the syscall's arguments as they came,
// copies user memory only through Memory::UserCopy, in pieces of at most CopyChunkSize with no
// lock held, and returns the syscall's value. A call on another kind of descriptor is
// SyscallErrorNotSocket.
namespace FeatherOS::LocalSockets::Calls
{

// What a call needs of the process that made it.
struct Caller
{
    Files::Table* files;
    Memory::UserCopy::Target memory;
    uint64_t process_id;
    InterruptCheck interrupted;
    // Raises SIGPIPE for the calling process; may be null.
    void (*raise_pipe_signal)();
    // The caller's credentials, one snapshot the caller of the call keeps alive across it. Bind,
    // Connect and Listen need it (null is SyscallErrorNotPermitted); the others ignore it.
    const Security::Credentials* credentials = nullptr;
    // What the caller's new endpoints, names, rings and queued descriptors are charged to.
    Accounts::Payer payer = {};
};

// On the kernel stack, which is 16 KiB.
constexpr uint64_t CopyChunkSize = 2048;

// The Socket syscall for the local family: type may carry the close-on-exec and non-blocking
// flags and must otherwise be a stream, and protocol must be 0 (SyscallErrorProtocolNotSupported).
uint64_t CreateSocket(const Caller& caller, uint64_t type, uint64_t protocol);
// family must be local (SyscallErrorOperationNotSupported); descriptors points at two int32_t.
uint64_t CreatePair(const Caller& caller, uint64_t family, uint64_t type, uint64_t descriptors);
// The address is a User::LocalSocketAddress: the family is read first, then the rest. A name
// beginning "feather-" is reserved (D11 in docs/design/security.md): Bind needs the Service right,
// and for all but "feather-user-" names real and effective uid 0, and Connect is free. Any other
// name needs the Ipc right to bind or connect. SyscallErrorNotPermitted for a missing one. Connect
// and Listen give the peer a copy of the caller's credentials taken at the call.
uint64_t Bind(const Caller& caller, uint64_t descriptor, uint64_t address);
uint64_t Connect(const Caller& caller, uint64_t descriptor, uint64_t address);
uint64_t Listen(const Caller& caller, uint64_t descriptor, uint64_t backlog);
// address, if not 0, receives the peer's User::LocalSocketAddress.
uint64_t Accept(const Caller& caller, uint64_t descriptor, uint64_t address, uint64_t flags);
uint64_t Shutdown(const Caller& caller, uint64_t descriptor, uint64_t how);
// peer is 0 or 1; the address receives a User::LocalSocketAddress.
uint64_t SocketName(const Caller& caller, uint64_t descriptor, uint64_t address, uint64_t peer);
// message points at a User::SocketMessage, whose address must be 0 (SyscallErrorAlreadyConnected
// otherwise) for SendTo, and whose address ReceiveFrom does not store.
uint64_t SendTo(const Caller& caller, uint64_t descriptor, uint64_t message, uint64_t flags);
uint64_t ReceiveFrom(const Caller& caller, uint64_t descriptor, uint64_t message, uint64_t flags);
// message points at a User::SocketMessageHeader, whose descriptors travel with the bytes (D11,
// D12 in docs/design/M36.md). SendMessage pins them all first (SyscallErrorInvalidArgument for more
// than MaximumFiles, for any with no bytes, for a local socket or the framebuffer;
// SyscallErrorBadDescriptor; SyscallErrorTooManyReferences) and sends the bytes as SendTo does, the
// files with the first piece: they are queued exactly when the result is not an error, and every
// other pin is given back. ReceiveMessage checks every place it writes before it takes anything,
// installs the files of the first byte's message in the first descriptors, closes those that do
// not fit the array or the table and sets SocketMessageControlTruncated, copies out, and closes
// what it installed if a copy fails. Flags: SocketMessageNoSignal and SocketMessageDontWait for
// sending, SocketMessageDontWait and SocketMessageCloseOnExec for receiving.
uint64_t SendMessage(const Caller& caller, uint64_t descriptor, uint64_t message, uint64_t flags);
uint64_t ReceiveMessage(const Caller& caller, uint64_t descriptor, uint64_t message,
                        uint64_t flags);
// read and write on the descriptor; a write raises SIGPIPE on a broken connection.
uint64_t Read(const Caller& caller, uint64_t descriptor, uint64_t buffer, uint64_t length);
uint64_t Write(const Caller& caller, uint64_t descriptor, uint64_t buffer, uint64_t length);
// Only User::SocketOptionPeerProcess, User::SocketOptionPeerCredentials (a User::PeerCredentials)
// and User::SocketOptionError (always 0) can be read, and nothing can be set
// (SyscallErrorOptionNotSupported).
uint64_t GetOption(const Caller& caller, uint64_t descriptor, uint64_t option, uint64_t value);
uint64_t SetOption(const Caller& caller, uint64_t descriptor, uint64_t option, uint64_t value);

} // namespace FeatherOS::LocalSockets::Calls

#endif
