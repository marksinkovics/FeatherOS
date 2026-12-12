#include "kernel/ipc/local_socket_calls.h"

#include "kernel/string/memory_functions.h"

namespace FeatherOS::LocalSockets::Calls
{

namespace
{

namespace UserCopy = Memory::UserCopy;

constexpr uint64_t TypeFlags = User::SocketCloseOnExec | User::SocketNonBlocking;

uint64_t CheckType(uint64_t type, uint64_t protocol)
{
    return (type & ~TypeFlags) == User::SocketStream && protocol == 0
               ? 0
               : User::SyscallErrorProtocolNotSupported;
}

// The family comes first, so a wrong one is refused before the rest of the address is touched.
uint64_t ReadName(const Caller& caller, uint64_t address, char (&name)[MaximumNameLength],
                  uint32_t* length)
{
    uint16_t family;
    uint16_t size;
    if (!UserCopy::CopyIn(caller.memory, address + offsetof(User::LocalSocketAddress, family),
                          &family, sizeof(family)))
    {
        return User::SyscallErrorBadAddress;
    }
    if (family != User::SocketFamilyLocal)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (!UserCopy::CopyIn(caller.memory, address + offsetof(User::LocalSocketAddress, length),
                          &size, sizeof(size)))
    {
        return User::SyscallErrorBadAddress;
    }
    if (size == 0 || size > MaximumNameLength)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (!UserCopy::CopyIn(caller.memory, address + offsetof(User::LocalSocketAddress, name), name,
                          size))
    {
        return User::SyscallErrorBadAddress;
    }
    *length = size;
    return 0;
}

constexpr char ReservedPrefix[] = "feather-";
constexpr char UserPrefix[] = "feather-user-";

// The name starts with the zero byte of an abstract address.
bool StartsWith(const char* name, uint32_t length, const char* prefix, uint32_t prefix_length)
{
    return length > prefix_length && memcmp(name + 1, prefix, prefix_length) == 0;
}

enum class NameClass : uint8_t
{
    Ordinary,
    Reserved,
    ReservedForUsers,
};

NameClass Classify(const char* name, uint32_t length)
{
    if (StartsWith(name, length, UserPrefix, sizeof(UserPrefix) - 1))
    {
        return NameClass::ReservedForUsers;
    }
    return StartsWith(name, length, ReservedPrefix, sizeof(ReservedPrefix) - 1)
               ? NameClass::Reserved
               : NameClass::Ordinary;
}

// A name that does not start with the zero byte is no abstract name; the call refuses it later.
bool MayBind(const Security::Credentials& credentials, const char* name, uint32_t length)
{
    if (name[0] != '\0')
    {
        return true;
    }
    switch (Classify(name, length))
    {
    case NameClass::ReservedForUsers:
        return Security::Has(credentials, User::RightService);
    case NameClass::Reserved:
        return Security::Has(credentials, User::RightService) && credentials.user == 0 &&
               credentials.real_user == 0;
    case NameClass::Ordinary:
        break;
    }
    return Security::Has(credentials, User::RightIpc);
}

bool MayConnect(const Security::Credentials& credentials, const char* name, uint32_t length)
{
    if (name[0] != '\0')
    {
        return true;
    }
    return Classify(name, length) != NameClass::Ordinary ||
           Security::Has(credentials, User::RightIpc);
}

uint64_t WriteAddress(const Caller& caller, uint64_t address, const char* name, uint32_t length)
{
    User::LocalSocketAddress result = {};
    result.family = static_cast<uint16_t>(User::SocketFamilyLocal);
    result.length = static_cast<uint16_t>(length);
    memcpy(result.name, name, length);
    return UserCopy::CopyOut(caller.memory, address, &result, sizeof(result))
               ? 0
               : User::SyscallErrorBadAddress;
}

// With files (already pinned, at most MaximumFiles and only with length above 0) they go with the
// first piece. They are queued exactly when the result is not an error: the first piece is the
// first thing sent, and every error before it leaves them with the caller.
uint64_t SendUser(const Caller& caller, Endpoint* endpoint, uint64_t buffer, uint64_t length,
                  bool raise_signal, bool nonblocking, void* const* files = nullptr,
                  uint32_t file_count = 0)
{
    if (!UserCopy::RangeMapped(caller.memory, buffer, length, false))
    {
        return User::SyscallErrorBadAddress;
    }
    uint8_t chunk[CopyChunkSize];
    uint64_t total = 0;
    // Runs once for an empty write, which only reports a broken connection.
    do
    {
        const uint64_t wanted = length - total < sizeof(chunk) ? length - total : sizeof(chunk);
        if (!UserCopy::CopyIn(caller.memory, buffer + total, chunk, wanted))
        {
            return total > 0 ? total : User::SyscallErrorBadAddress;
        }
        const uint64_t sent = LocalSockets::Send(
            endpoint, chunk, wanted, total == 0 ? files : nullptr, total == 0 ? file_count : 0,
            caller.interrupted, nonblocking, caller.payer);
        if (sent == User::SyscallErrorBrokenPipe && raise_signal &&
            caller.raise_pipe_signal != nullptr)
        {
            caller.raise_pipe_signal();
        }
        if (User::IsSyscallError(sent))
        {
            return total > 0 ? total : sent;
        }
        total += sent;
        if (sent < wanted)
        {
            break;
        }
    } while (total < length);
    return total;
}

// One piece at most, as a stream read returns as soon as any data is there; the range is checked
// first so that a bad buffer does not consume data.
uint64_t ReceiveUser(const Caller& caller, Endpoint* endpoint, uint64_t buffer, uint64_t length,
                     bool nonblocking)
{
    const uint64_t capacity = length < CopyChunkSize ? length : CopyChunkSize;
    if (!UserCopy::RangeMapped(caller.memory, buffer, capacity, true))
    {
        return User::SyscallErrorBadAddress;
    }
    uint8_t chunk[CopyChunkSize];
    const uint64_t count = LocalSockets::Receive(endpoint, chunk, capacity, nullptr, nullptr,
                                                 caller.interrupted, nonblocking);
    if (User::IsSyscallError(count))
    {
        return count;
    }
    return UserCopy::CopyOut(caller.memory, buffer, chunk, count) ? count
                                                                  : User::SyscallErrorBadAddress;
}

} // namespace

uint64_t CreateSocket(const Caller& caller, uint64_t type, uint64_t protocol)
{
    const uint64_t checked = CheckType(type, protocol);
    return checked != 0 ? checked
                        : Files::CreateLocalSocket(caller.files, type & TypeFlags, caller.payer);
}

uint64_t CreatePair(const Caller& caller, uint64_t family, uint64_t type, uint64_t descriptors)
{
    if (family != User::SocketFamilyLocal)
    {
        return User::SyscallErrorOperationNotSupported;
    }
    const uint64_t checked = CheckType(type, 0);
    if (checked != 0)
    {
        return checked;
    }
    if (!UserCopy::RangeMapped(caller.memory, descriptors, 2 * sizeof(int32_t), true))
    {
        return User::SyscallErrorBadAddress;
    }
    uint64_t ends[2];
    const uint64_t created = Files::CreateLocalSocketPair(
        caller.files, type & TypeFlags, caller.process_id, &ends[0], &ends[1], caller.payer);
    if (User::IsSyscallError(created))
    {
        return created;
    }
    const int32_t pair[2] = {static_cast<int32_t>(ends[0]), static_cast<int32_t>(ends[1])};
    if (!UserCopy::CopyOut(caller.memory, descriptors, pair, sizeof(pair)))
    {
        Files::Close(caller.files, ends[0]);
        Files::Close(caller.files, ends[1]);
        return User::SyscallErrorBadAddress;
    }
    return 0;
}

uint64_t Bind(const Caller& caller, uint64_t descriptor, uint64_t address)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    const uint64_t found = Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    char name[MaximumNameLength];
    uint32_t length = 0;
    const uint64_t read = ReadName(caller, address, name, &length);
    if (User::IsSyscallError(read))
    {
        return read;
    }
    if (caller.credentials == nullptr || !MayBind(*caller.credentials, name, length))
    {
        return User::SyscallErrorNotPermitted;
    }
    return LocalSockets::Bind(endpoint, name, length, caller.payer);
}

uint64_t Connect(const Caller& caller, uint64_t descriptor, uint64_t address)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    bool nonblocking = false;
    const uint64_t found =
        Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint, &nonblocking);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    char name[MaximumNameLength];
    uint32_t length = 0;
    const uint64_t read = ReadName(caller, address, name, &length);
    if (User::IsSyscallError(read))
    {
        return read;
    }
    if (caller.credentials == nullptr || !MayConnect(*caller.credentials, name, length))
    {
        return User::SyscallErrorNotPermitted;
    }
    const User::PeerCredentials owner =
        Security::ToPeerCredentials(*caller.credentials, caller.process_id);
    return LocalSockets::Connect(endpoint, name, length, owner, caller.interrupted, nonblocking,
                                 caller.payer);
}

uint64_t Listen(const Caller& caller, uint64_t descriptor, uint64_t backlog)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    const uint64_t found = Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    if (caller.credentials == nullptr)
    {
        return User::SyscallErrorNotPermitted;
    }
    return LocalSockets::Listen(
        endpoint, backlog, Security::ToPeerCredentials(*caller.credentials, caller.process_id));
}

uint64_t Accept(const Caller& caller, uint64_t descriptor, uint64_t address, uint64_t flags)
{
    Files::FileHold hold;
    Endpoint* listener = nullptr;
    bool nonblocking = false;
    const uint64_t found =
        Files::FindLocalSocket(caller.files, descriptor, &hold, &listener, &nonblocking);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    if ((flags & ~TypeFlags) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (address != 0 &&
        !UserCopy::RangeMapped(caller.memory, address, sizeof(User::LocalSocketAddress), true))
    {
        return User::SyscallErrorBadAddress;
    }
    Endpoint* connection = nullptr;
    const uint64_t accepted =
        LocalSockets::Accept(listener, &connection, caller.interrupted, nonblocking);
    if (User::IsSyscallError(accepted))
    {
        return accepted;
    }
    char name[MaximumNameLength];
    uint32_t length = 0;
    // Read now: once the descriptor exists another thread may close the connection.
    LocalSockets::Name(connection, true, name, &length);
    const uint64_t added = Files::AddLocalSocket(caller.files, connection, flags);
    if (User::IsSyscallError(added) || address == 0)
    {
        return added;
    }
    const uint64_t written = WriteAddress(caller, address, name, length);
    if (User::IsSyscallError(written))
    {
        Files::Close(caller.files, added);
        return written;
    }
    return added;
}

uint64_t Shutdown(const Caller& caller, uint64_t descriptor, uint64_t how)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    const uint64_t found = Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint);
    return User::IsSyscallError(found) ? found : LocalSockets::Shutdown(endpoint, how);
}

uint64_t SocketName(const Caller& caller, uint64_t descriptor, uint64_t address, uint64_t peer)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    const uint64_t found = Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    if (peer > 1)
    {
        return User::SyscallErrorInvalidArgument;
    }
    char name[MaximumNameLength];
    uint32_t length = 0;
    const uint64_t named = LocalSockets::Name(endpoint, peer == 1, name, &length);
    return User::IsSyscallError(named) ? named : WriteAddress(caller, address, name, length);
}

uint64_t SendTo(const Caller& caller, uint64_t descriptor, uint64_t message, uint64_t flags)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    bool nonblocking = false;
    const uint64_t found =
        Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint, &nonblocking);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    User::SocketMessage request;
    if (!UserCopy::CopyIn(caller.memory, message, &request, sizeof(request)))
    {
        return User::SyscallErrorBadAddress;
    }
    if ((flags & ~(User::SocketMessageNoSignal | User::SocketMessageDontWait)) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    if (request.address != 0)
    {
        return User::SyscallErrorAlreadyConnected;
    }
    return SendUser(caller, endpoint, request.buffer, request.length,
                    (flags & User::SocketMessageNoSignal) == 0,
                    nonblocking || (flags & User::SocketMessageDontWait) != 0);
}

uint64_t ReceiveFrom(const Caller& caller, uint64_t descriptor, uint64_t message, uint64_t flags)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    bool nonblocking = false;
    const uint64_t found =
        Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint, &nonblocking);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    User::SocketMessage request;
    if (!UserCopy::CopyIn(caller.memory, message, &request, sizeof(request)))
    {
        return User::SyscallErrorBadAddress;
    }
    if ((flags & ~User::SocketMessageDontWait) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    return ReceiveUser(caller, endpoint, request.buffer, request.length,
                       nonblocking || (flags & User::SocketMessageDontWait) != 0);
}

uint64_t SendMessage(const Caller& caller, uint64_t descriptor, uint64_t message, uint64_t flags)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    bool nonblocking = false;
    const uint64_t found =
        Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint, &nonblocking);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    User::SocketMessageHeader header;
    if (!UserCopy::CopyIn(caller.memory, message, &header, sizeof(header)))
    {
        return User::SyscallErrorBadAddress;
    }
    if ((flags & ~(User::SocketMessageNoSignal | User::SocketMessageDontWait)) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint32_t count = header.descriptor_count;
    if (count > MaximumFiles || (count > 0 && header.length == 0))
    {
        return User::SyscallErrorInvalidArgument;
    }
    int32_t numbers[MaximumFiles];
    if (count > 0 &&
        (header.descriptors == 0 ||
         !UserCopy::CopyIn(caller.memory, header.descriptors, numbers, count * sizeof(int32_t))))
    {
        return User::SyscallErrorBadAddress;
    }
    if (!UserCopy::RangeMapped(caller.memory, header.buffer, header.length, false))
    {
        return User::SyscallErrorBadAddress;
    }
    // Pinned one by one; any failure gives every pin back, so nothing is sent or left pinned.
    Files::OpenFile* pinned[MaximumFiles];
    uint32_t pinned_count = 0;
    uint64_t result = 0;
    while (pinned_count < count && result == 0)
    {
        result = numbers[pinned_count] < 0
                     ? User::SyscallErrorBadDescriptor
                     : Files::Pin(caller.files, static_cast<uint64_t>(numbers[pinned_count]),
                                  &pinned[pinned_count]);
        pinned_count += result == 0 ? 1 : 0;
    }
    if (result == 0)
    {
        void* queued[MaximumFiles];
        for (uint32_t index = 0; index < count; ++index)
        {
            queued[index] = pinned[index];
        }
        result = SendUser(caller, endpoint, header.buffer, header.length,
                          (flags & User::SocketMessageNoSignal) == 0,
                          nonblocking || (flags & User::SocketMessageDontWait) != 0, queued, count);
    }
    // A successful send queued the files; they belong to the queue now.
    if (User::IsSyscallError(result))
    {
        for (uint32_t index = 0; index < pinned_count; ++index)
        {
            Files::Unpin(pinned[index]);
        }
    }
    return result;
}

uint64_t ReceiveMessage(const Caller& caller, uint64_t descriptor, uint64_t message, uint64_t flags)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    bool nonblocking = false;
    const uint64_t found =
        Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint, &nonblocking);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    User::SocketMessageHeader header;
    if (!UserCopy::CopyIn(caller.memory, message, &header, sizeof(header)))
    {
        return User::SyscallErrorBadAddress;
    }
    if ((flags & ~(User::SocketMessageDontWait | User::SocketMessageCloseOnExec)) != 0)
    {
        return User::SyscallErrorInvalidArgument;
    }
    const uint32_t room = header.descriptors == 0                  ? 0
                          : header.descriptor_count < MaximumFiles ? header.descriptor_count
                                                                   : MaximumFiles;
    const uint64_t capacity = header.length < CopyChunkSize ? header.length : CopyChunkSize;
    // Every place the call writes is checked before it takes anything from the queue.
    if (!UserCopy::RangeMapped(caller.memory,
                               message + offsetof(User::SocketMessageHeader, descriptor_count),
                               2 * sizeof(uint32_t), true) ||
        !UserCopy::RangeMapped(caller.memory, header.buffer, capacity, true) ||
        (room > 0 &&
         !UserCopy::RangeMapped(caller.memory, header.descriptors, room * sizeof(int32_t), true)))
    {
        return User::SyscallErrorBadAddress;
    }
    uint8_t chunk[CopyChunkSize];
    void* taken[MaximumFiles];
    uint32_t taken_count = 0;
    const uint64_t count =
        LocalSockets::Receive(endpoint, chunk, capacity, taken, &taken_count, caller.interrupted,
                              nonblocking || (flags & User::SocketMessageDontWait) != 0);
    if (User::IsSyscallError(count))
    {
        return count;
    }
    // The taken files are pinned and ours: each is installed or unpinned from here on.
    int32_t numbers[MaximumFiles];
    uint32_t installed = 0;
    uint32_t outcome[2] = {0, 0};
    const uint64_t install_flags =
        (flags & User::SocketMessageCloseOnExec) != 0 ? User::DescriptorCloseOnExec : 0;
    for (uint32_t index = 0; index < taken_count; ++index)
    {
        auto* const file = static_cast<Files::OpenFile*>(taken[index]);
        if (installed == index && index < room)
        {
            const uint64_t added = Files::Install(caller.files, file, install_flags);
            if (!User::IsSyscallError(added))
            {
                numbers[installed++] = static_cast<int32_t>(added);
                continue;
            }
        }
        Files::Unpin(file);
        outcome[1] = User::SocketMessageControlTruncated;
    }
    outcome[0] = installed;
    if (!UserCopy::CopyOut(caller.memory, header.buffer, chunk, count) ||
        (installed > 0 && !UserCopy::CopyOut(caller.memory, header.descriptors, numbers,
                                             installed * sizeof(int32_t))) ||
        !UserCopy::CopyOut(caller.memory,
                           message + offsetof(User::SocketMessageHeader, descriptor_count), outcome,
                           sizeof(outcome)))
    {
        for (uint32_t index = 0; index < installed; ++index)
        {
            Files::Close(caller.files, static_cast<uint64_t>(numbers[index]));
        }
        return User::SyscallErrorBadAddress;
    }
    return count;
}

uint64_t Read(const Caller& caller, uint64_t descriptor, uint64_t buffer, uint64_t length)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    bool nonblocking = false;
    const uint64_t found =
        Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint, &nonblocking);
    return User::IsSyscallError(found) ? found
                                       : ReceiveUser(caller, endpoint, buffer, length, nonblocking);
}

uint64_t Write(const Caller& caller, uint64_t descriptor, uint64_t buffer, uint64_t length)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    bool nonblocking = false;
    const uint64_t found =
        Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint, &nonblocking);
    return User::IsSyscallError(found)
               ? found
               : SendUser(caller, endpoint, buffer, length, true, nonblocking);
}

uint64_t GetOption(const Caller& caller, uint64_t descriptor, uint64_t option, uint64_t value)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    const uint64_t found = Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint);
    if (User::IsSyscallError(found))
    {
        return found;
    }
    if (option == User::SocketOptionPeerCredentials)
    {
        if (!UserCopy::RangeMapped(caller.memory, value, sizeof(User::PeerCredentials), true))
        {
            return User::SyscallErrorBadAddress;
        }
        User::PeerCredentials peer;
        const uint64_t read = LocalSockets::PeerCredentials(endpoint, &peer);
        if (User::IsSyscallError(read))
        {
            return read;
        }
        return UserCopy::CopyOut(caller.memory, value, &peer, sizeof(peer))
                   ? 0
                   : User::SyscallErrorBadAddress;
    }
    if (option != User::SocketOptionPeerProcess && option != User::SocketOptionError)
    {
        return User::SyscallErrorOptionNotSupported;
    }
    if (!UserCopy::RangeMapped(caller.memory, value, sizeof(uint64_t), true))
    {
        return User::SyscallErrorBadAddress;
    }
    uint64_t result = 0;
    if (option == User::SocketOptionPeerProcess)
    {
        const uint64_t peer = LocalSockets::PeerProcess(endpoint, &result);
        if (User::IsSyscallError(peer))
        {
            return peer;
        }
    }
    return UserCopy::CopyOut(caller.memory, value, &result, sizeof(result))
               ? 0
               : User::SyscallErrorBadAddress;
}

uint64_t SetOption(const Caller& caller, uint64_t descriptor, uint64_t, uint64_t)
{
    Files::FileHold hold;
    Endpoint* endpoint = nullptr;
    const uint64_t found = Files::FindLocalSocket(caller.files, descriptor, &hold, &endpoint);
    return User::IsSyscallError(found) ? found : User::SyscallErrorOptionNotSupported;
}

} // namespace FeatherOS::LocalSockets::Calls
