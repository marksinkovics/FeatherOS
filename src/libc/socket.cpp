#include "libc/local_address.h"
#include "libc/message_control.h"
#include "libc/syscall_result.h"
#include "user/syscall.h"

#include <errno.h>
#include <featheros.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <sys/time.h>

using FeatherOS::LibC::Check;

namespace
{

bool ToKernelAddress(const struct sockaddr* address, socklen_t length,
                     FeatherOS::User::SocketAddress* result)
{
    *result = {};
    if (address == nullptr || length < sizeof(sa_family_t))
    {
        return false;
    }
    result->family = address->sa_family;
    if (address->sa_family == AF_INET)
    {
        if (length < sizeof(sockaddr_in))
        {
            return false;
        }
        const auto* ipv4 = reinterpret_cast<const sockaddr_in*>(address);
        const auto* bytes = reinterpret_cast<const uint8_t*>(&ipv4->sin_addr.s_addr);
        result->port = ntohs(ipv4->sin_port);
        for (int index = 0; index < 4; ++index)
        {
            result->address[index] = bytes[index];
        }
    }
    else if (address->sa_family == AF_INET6)
    {
        if (length < sizeof(sockaddr_in6))
        {
            return false;
        }
        const auto* ipv6 = reinterpret_cast<const sockaddr_in6*>(address);
        result->port = ntohs(ipv6->sin6_port);
        result->scope = ipv6->sin6_scope_id;
        for (int index = 0; index < 16; ++index)
        {
            result->address[index] = ipv6->sin6_addr.s6_addr[index];
        }
    }
    return true;
}

// Truncates to the caller's length and reports the full one, as POSIX asks.
void FromKernelAddress(const FeatherOS::User::SocketAddress& source, struct sockaddr* address,
                       socklen_t* length)
{
    sockaddr_storage storage = {};
    socklen_t size = sizeof(sa_family_t);
    storage.ss_family = static_cast<sa_family_t>(source.family);
    if (source.family == AF_INET)
    {
        auto* ipv4 = reinterpret_cast<sockaddr_in*>(&storage);
        auto* bytes = reinterpret_cast<uint8_t*>(&ipv4->sin_addr.s_addr);
        ipv4->sin_port = htons(source.port);
        for (int index = 0; index < 4; ++index)
        {
            bytes[index] = source.address[index];
        }
        size = sizeof(sockaddr_in);
    }
    else if (source.family == AF_INET6)
    {
        auto* ipv6 = reinterpret_cast<sockaddr_in6*>(&storage);
        ipv6->sin6_port = htons(source.port);
        ipv6->sin6_scope_id = source.scope;
        for (int index = 0; index < 16; ++index)
        {
            ipv6->sin6_addr.s6_addr[index] = source.address[index];
        }
        size = sizeof(sockaddr_in6);
    }
    memcpy(address, &storage, *length < size ? *length : size);
    *length = size;
}

// Room for either kind of address a call can store; both start with the family.
union KernelAddress
{
    FeatherOS::User::SocketAddress ip;
    FeatherOS::User::LocalSocketAddress local;
};

// Like FromKernelAddress, for an address of either family.
void FromKernelAddress(const KernelAddress& source, struct sockaddr* address, socklen_t* length)
{
    if (source.ip.family != AF_UNIX)
    {
        FromKernelAddress(source.ip, address, length);
        return;
    }
    *length =
        static_cast<socklen_t>(FeatherOS::LibC::FromLocalAddress(source.local, address, *length));
}

uint64_t KernelSocketFlags(int flags)
{
    uint64_t kernel_flags = 0;
    if ((flags & SOCK_CLOEXEC) != 0)
    {
        kernel_flags |= FeatherOS::User::SocketCloseOnExec;
    }
    if ((flags & SOCK_NONBLOCK) != 0)
    {
        kernel_flags |= FeatherOS::User::SocketNonBlocking;
    }
    return kernel_flags;
}

} // namespace

int socket(int family, int type, int protocol)
{
    const uint64_t kernel_type =
        (static_cast<unsigned>(type) & ~static_cast<unsigned>(SOCK_CLOEXEC | SOCK_NONBLOCK)) |
        KernelSocketFlags(type);
    return Check<int>(FeatherOS::User::CreateSocket(static_cast<uint64_t>(family), kernel_type,
                                                    static_cast<uint64_t>(protocol)));
}

int socketpair(int family, int type, int protocol, int descriptors[2])
{
    if (protocol != 0)
    {
        errno = EPROTONOSUPPORT;
        return -1;
    }
    if (descriptors == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    const uint64_t kernel_type =
        (static_cast<unsigned>(type) & ~static_cast<unsigned>(SOCK_CLOEXEC | SOCK_NONBLOCK)) |
        KernelSocketFlags(type);
    return Check<int>(FeatherOS::User::SocketPair(static_cast<uint64_t>(family), kernel_type,
                                                  reinterpret_cast<int32_t*>(descriptors)));
}

int bind(int socket, const struct sockaddr* address, socklen_t length)
{
    FeatherOS::User::LocalSocketAddress local_address;
    if (address != nullptr && length >= sizeof(sa_family_t) && address->sa_family == AF_UNIX)
    {
        FeatherOS::LibC::ToLocalAddress(address, length, &local_address);
        return Check<int>(FeatherOS::User::Bind(static_cast<uint64_t>(socket), &local_address));
    }
    FeatherOS::User::SocketAddress kernel_address;
    if (!ToKernelAddress(address, length, &kernel_address))
    {
        errno = EINVAL;
        return -1;
    }
    return Check<int>(FeatherOS::User::Bind(static_cast<uint64_t>(socket), &kernel_address));
}

int connect(int socket, const struct sockaddr* address, socklen_t length)
{
    FeatherOS::User::LocalSocketAddress local_address;
    if (address != nullptr && length >= sizeof(sa_family_t) && address->sa_family == AF_UNIX)
    {
        FeatherOS::LibC::ToLocalAddress(address, length, &local_address);
        return Check<int>(FeatherOS::User::Connect(static_cast<uint64_t>(socket), &local_address));
    }
    FeatherOS::User::SocketAddress kernel_address;
    if (!ToKernelAddress(address, length, &kernel_address))
    {
        errno = EINVAL;
        return -1;
    }
    return Check<int>(FeatherOS::User::Connect(static_cast<uint64_t>(socket), &kernel_address));
}

int listen(int socket, int backlog)
{
    return Check<int>(FeatherOS::User::Listen(static_cast<uint64_t>(socket),
                                              backlog < 0 ? 0 : static_cast<uint64_t>(backlog)));
}

int accept4(int socket, struct sockaddr* address, socklen_t* length, int flags)
{
    if ((address != nullptr && length == nullptr) || (flags & ~(SOCK_CLOEXEC | SOCK_NONBLOCK)) != 0)
    {
        errno = EINVAL;
        return -1;
    }
    KernelAddress kernel_address = {};
    const int accepted = Check<int>(FeatherOS::User::Accept(
        static_cast<uint64_t>(socket), &kernel_address, KernelSocketFlags(flags)));
    if (accepted >= 0 && address != nullptr)
    {
        FromKernelAddress(kernel_address, address, length);
    }
    return accepted;
}

int accept(int socket, struct sockaddr* address, socklen_t* length)
{
    return accept4(socket, address, length, 0);
}

int shutdown(int socket, int how)
{
    return Check<int>(
        FeatherOS::User::ShutdownSocket(static_cast<uint64_t>(socket), static_cast<uint64_t>(how)));
}

namespace
{

int SocketName(int socket, struct sockaddr* address, socklen_t* length, bool peer)
{
    if (address == nullptr || length == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    KernelAddress kernel_address = {};
    if (Check<int>(
            FeatherOS::User::SocketName(static_cast<uint64_t>(socket), &kernel_address, peer)) < 0)
    {
        return -1;
    }
    FromKernelAddress(kernel_address, address, length);
    return 0;
}

} // namespace

int getsockname(int socket, struct sockaddr* address, socklen_t* length)
{
    return SocketName(socket, address, length, false);
}

int getpeername(int socket, struct sockaddr* address, socklen_t* length)
{
    return SocketName(socket, address, length, true);
}

ssize_t send(int socket, const void* buffer, size_t length, int flags)
{
    return sendto(socket, buffer, length, flags, nullptr, 0);
}

ssize_t recv(int socket, void* buffer, size_t length, int flags)
{
    return recvfrom(socket, buffer, length, flags, nullptr, nullptr);
}

ssize_t sendto(int socket, const void* buffer, size_t length, int flags,
               const struct sockaddr* address, socklen_t address_length)
{
    FeatherOS::User::SocketAddress kernel_address;
    if (address != nullptr && !ToKernelAddress(address, address_length, &kernel_address))
    {
        errno = EINVAL;
        return -1;
    }
    const FeatherOS::User::SocketMessage message = {
        .buffer = reinterpret_cast<uint64_t>(buffer),
        .length = length,
        .address = address == nullptr ? 0 : reinterpret_cast<uint64_t>(&kernel_address),
    };
    return Check<ssize_t>(FeatherOS::User::SendTo(static_cast<uint64_t>(socket), &message,
                                                  static_cast<uint64_t>(flags)));
}

ssize_t recvfrom(int socket, void* buffer, size_t length, int flags, struct sockaddr* address,
                 socklen_t* address_length)
{
    if (address != nullptr && address_length == nullptr)
    {
        errno = EINVAL;
        return -1;
    }
    if ((flags & MSG_PEEK) != 0)
    {
        errno = EOPNOTSUPP;
        return -1;
    }
    // Looping is only safe for a stream: a datagram socket would wait for a second datagram.
    const bool wait_all = (flags & MSG_WAITALL) != 0 && address == nullptr;
    flags &= ~MSG_WAITALL;
    if (wait_all)
    {
        size_t done = 0;
        while (done < length)
        {
            const ssize_t part = recvfrom(socket, static_cast<char*>(buffer) + done, length - done,
                                          flags, nullptr, nullptr);
            if (part < 0)
            {
                return done > 0 && errno != EBADF ? static_cast<ssize_t>(done) : -1;
            }
            if (part == 0)
            {
                break;
            }
            done += static_cast<size_t>(part);
        }
        return static_cast<ssize_t>(done);
    }
    FeatherOS::User::SocketAddress kernel_address = {};
    const FeatherOS::User::SocketMessage message = {
        .buffer = reinterpret_cast<uint64_t>(buffer),
        .length = length,
        .address = reinterpret_cast<uint64_t>(&kernel_address),
    };
    const ssize_t received = Check<ssize_t>(FeatherOS::User::ReceiveFrom(
        static_cast<uint64_t>(socket), &message, static_cast<uint64_t>(flags)));
    if (received >= 0 && address != nullptr)
    {
        FromKernelAddress(kernel_address, address, address_length);
    }
    return received;
}

namespace
{

// The CMSG_* macros and the helper that parses control data lay a message out the same way.
static_assert(CMSG_LEN(0) == FeatherOS::LibC::ControlLength(0) &&
                  CMSG_LEN(12) == FeatherOS::LibC::ControlLength(12) &&
                  CMSG_SPACE(0) == FeatherOS::LibC::ControlSpace(0) &&
                  CMSG_SPACE(4) == FeatherOS::LibC::ControlSpace(4) &&
                  CMSG_SPACE(32) == FeatherOS::LibC::ControlSpace(32) &&
                  CMSG_ALIGN(13) == FeatherOS::LibC::ControlAlign(13) &&
                  sizeof(struct cmsghdr) == FeatherOS::LibC::ControlHeaderSize &&
                  sizeof(struct msghdr) == 56,
              "the control-message macros match message_control.h");

constexpr size_t MaximumVectors = 1024;
// A datagram with a destination goes out whole, gathered into one buffer of at most this size.
constexpr size_t MaximumGathered = 1048576;
// Without a destination, vectors are gathered into one send up to this size, so a connected
// datagram socket sends one datagram; above it each vector is its own kernel call.
constexpr size_t MaximumJoined = 65536;

static_assert(sizeof(FeatherOS::LibC::Vector) == sizeof(struct iovec) &&
                  offsetof(FeatherOS::LibC::Vector, length) == offsetof(struct iovec, iov_len),
              "Vector is a struct iovec");

bool ValidVectors(const struct msghdr* message)
{
    return message->msg_iovlen <= MaximumVectors &&
           (message->msg_iovlen == 0 || message->msg_iov != nullptr);
}

const FeatherOS::LibC::Vector* VectorsOf(const struct msghdr* message)
{
    return reinterpret_cast<const FeatherOS::LibC::Vector*>(message->msg_iov);
}

// Gathers every buffer into one allocation of at most limit bytes; null with errno set on failure.
void* GatherAll(const struct msghdr* message, size_t limit, size_t* total)
{
    if (!FeatherOS::LibC::TotalLength(VectorsOf(message), message->msg_iovlen, limit, total))
    {
        errno = EMSGSIZE;
        return nullptr;
    }
    void* buffer = malloc(*total == 0 ? 1 : *total);
    if (buffer == nullptr)
    {
        errno = ENOMEM;
        return nullptr;
    }
    FeatherOS::LibC::GatherVectors(VectorsOf(message), message->msg_iovlen, buffer);
    return buffer;
}

} // namespace

ssize_t sendmsg(int socket, const struct msghdr* message, int flags)
{
    if (message == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    if (!ValidVectors(message))
    {
        errno = EINVAL;
        return -1;
    }
    int32_t numbers[FeatherOS::LibC::MaximumRights] = {};
    uint32_t count = 0;
    if (FeatherOS::LibC::FindRights(message->msg_control, message->msg_controllen, numbers,
                                    &count) == FeatherOS::LibC::RightsStatus::Invalid)
    {
        errno = EINVAL;
        return -1;
    }
    if (message->msg_name != nullptr && message->msg_namelen != 0)
    {
        if (count != 0)
        {
            errno = EINVAL;
            return -1;
        }
        size_t total = 0;
        void* buffer = GatherAll(message, MaximumGathered, &total);
        if (buffer == nullptr)
        {
            return -1;
        }
        const ssize_t sent =
            sendto(socket, buffer, total, flags,
                   static_cast<const struct sockaddr*>(message->msg_name), message->msg_namelen);
        free(buffer);
        return sent;
    }
    // Several buffers that fit are one message: one datagram on a datagram socket, and the
    // descriptors with the first byte on a stream.
    size_t joined = 0;
    size_t non_empty = 0;
    if (FeatherOS::LibC::TotalLength(VectorsOf(message), message->msg_iovlen, MaximumJoined,
                                     &joined, &non_empty) &&
        non_empty > 1)
    {
        void* buffer = GatherAll(message, MaximumJoined, &joined);
        if (buffer == nullptr)
        {
            return -1;
        }
        const FeatherOS::User::SocketMessageHeader header = {
            .buffer = reinterpret_cast<uint64_t>(buffer),
            .length = joined,
            .descriptors = count > 0 ? reinterpret_cast<uint64_t>(numbers) : 0,
            .descriptor_count = count,
            .result_flags = 0,
        };
        const ssize_t sent = Check<ssize_t>(FeatherOS::User::SendMessage(
            static_cast<uint64_t>(socket), &header, static_cast<uint64_t>(flags)));
        free(buffer);
        return sent;
    }
    ssize_t total = 0;
    bool first = true;
    for (size_t index = 0; index < message->msg_iovlen; ++index)
    {
        const struct iovec& vector = message->msg_iov[index];
        if (vector.iov_len == 0)
        {
            continue;
        }
        const FeatherOS::User::SocketMessageHeader header = {
            .buffer = reinterpret_cast<uint64_t>(vector.iov_base),
            .length = vector.iov_len,
            .descriptors = first && count > 0 ? reinterpret_cast<uint64_t>(numbers) : 0,
            .descriptor_count = first ? count : 0,
            .result_flags = 0,
        };
        const uint64_t result = FeatherOS::User::SendMessage(static_cast<uint64_t>(socket), &header,
                                                             static_cast<uint64_t>(flags));
        if (FeatherOS::User::IsSyscallError(result))
        {
            if (total > 0)
            {
                return total;
            }
            return Check<ssize_t>(result);
        }
        total += static_cast<ssize_t>(result);
        first = false;
        if (result < vector.iov_len)
        {
            break;
        }
    }
    if (first)
    {
        // Nothing to send: with descriptors that is EINVAL, without them an empty send, which only
        // reports a broken connection.
        const FeatherOS::User::SocketMessageHeader header = {
            .buffer = 0,
            .length = 0,
            .descriptors = count > 0 ? reinterpret_cast<uint64_t>(numbers) : 0,
            .descriptor_count = count,
            .result_flags = 0,
        };
        return Check<ssize_t>(FeatherOS::User::SendMessage(static_cast<uint64_t>(socket), &header,
                                                           static_cast<uint64_t>(flags)));
    }
    return total;
}

ssize_t recvmsg(int socket, struct msghdr* message, int flags)
{
    if (message == nullptr)
    {
        errno = EFAULT;
        return -1;
    }
    if (!ValidVectors(message))
    {
        errno = EINVAL;
        return -1;
    }
    const struct iovec* target = nullptr;
    for (size_t index = 0; index < message->msg_iovlen && target == nullptr; ++index)
    {
        target = message->msg_iov[index].iov_len > 0 ? &message->msg_iov[index] : nullptr;
    }
    int32_t numbers[FeatherOS::LibC::MaximumRights] = {};
    const uint32_t capacity = message->msg_control == nullptr
                                  ? 0
                                  : FeatherOS::LibC::RightsCapacity(message->msg_controllen);
    FeatherOS::User::SocketMessageHeader header = {
        .buffer = target != nullptr ? reinterpret_cast<uint64_t>(target->iov_base) : 0,
        .length = target != nullptr ? target->iov_len : 0,
        .descriptors = capacity > 0 ? reinterpret_cast<uint64_t>(numbers) : 0,
        .descriptor_count = capacity,
        .result_flags = 0,
    };
    const ssize_t received = Check<ssize_t>(FeatherOS::User::ReceiveMessage(
        static_cast<uint64_t>(socket), &header, static_cast<uint64_t>(flags)));
    if (received < 0)
    {
        return -1;
    }
    message->msg_flags = (header.result_flags & FeatherOS::User::SocketMessageControlTruncated) != 0
                             ? MSG_CTRUNC
                             : 0;
    message->msg_namelen = 0;
    message->msg_controllen =
        header.descriptor_count > 0 && capacity > 0
            ? FeatherOS::LibC::BuildRights(message->msg_control, message->msg_controllen, numbers,
                                           header.descriptor_count)
            : 0;
    return received;
}

struct cmsghdr* __cmsg_nxthdr(struct msghdr* message, struct cmsghdr* cmsg)
{
    auto* const base = static_cast<unsigned char*>(message->msg_control);
    auto* const here = reinterpret_cast<unsigned char*>(cmsg);
    size_t next = 0;
    if (base == nullptr || here < base ||
        !FeatherOS::LibC::NextControl(base, message->msg_controllen,
                                      static_cast<size_t>(here - base), &next))
    {
        return nullptr;
    }
    return reinterpret_cast<struct cmsghdr*>(base + next);
}

int setsockopt(int socket, int level, int option, const void* value, socklen_t length)
{
    const bool accepted_only =
        (level == SOL_SOCKET &&
         (option == SO_REUSEADDR || option == SO_KEEPALIVE || option == SO_SNDTIMEO)) ||
        (level == IPPROTO_TCP && option == TCP_NODELAY);
    if (!accepted_only && (level != SOL_SOCKET || option != SO_RCVTIMEO))
    {
        errno = ENOPROTOOPT;
        return -1;
    }
    if (accepted_only)
    {
        if (value == nullptr || length < sizeof(int))
        {
            errno = EINVAL;
            return -1;
        }
        return 0;
    }
    const auto* timeout = static_cast<const timeval*>(value);
    if (timeout == nullptr || length < sizeof(timeval) || timeout->tv_sec < 0 ||
        timeout->tv_usec < 0 || timeout->tv_usec >= 1000000)
    {
        errno = EINVAL;
        return -1;
    }
    // Rounded up, so a short timeout never turns into "wait forever".
    const uint64_t milliseconds =
        static_cast<uint64_t>(timeout->tv_sec) * 1000 + (timeout->tv_usec + 999) / 1000;
    return Check<int>(FeatherOS::User::SetSocketOption(
        static_cast<uint64_t>(socket), FeatherOS::User::SocketOptionReceiveTimeout, milliseconds));
}

int getsockopt(int socket, int level, int option, void* value, socklen_t* length)
{
    if (level != SOL_SOCKET || (option != SO_ERROR && option != SO_RCVTIMEO &&
                                option != SO_PEERCRED && option != SO_PEERCRED_FEATHER))
    {
        errno = ENOPROTOOPT;
        return -1;
    }
    if (option == SO_PEERCRED || option == SO_PEERCRED_FEATHER)
    {
        const socklen_t wanted =
            option == SO_PEERCRED ? sizeof(ucred) : sizeof(FeatherOS::User::PeerCredentials);
        if (value == nullptr || length == nullptr || *length < wanted)
        {
            errno = EINVAL;
            return -1;
        }
        FeatherOS::User::PeerCredentials peer;
        if (Check<int>(FeatherOS::User::GetSocketOption(
                static_cast<uint64_t>(socket), FeatherOS::User::SocketOptionPeerCredentials,
                &peer)) < 0)
        {
            return -1;
        }
        if (option == SO_PEERCRED)
        {
            *static_cast<ucred*>(value) = {
                .pid = static_cast<pid_t>(peer.process), .uid = peer.user, .gid = peer.group};
        }
        else
        {
            memcpy(value, &peer, sizeof(peer));
        }
        *length = wanted;
        return 0;
    }
    const socklen_t size = option == SO_ERROR ? sizeof(int) : sizeof(timeval);
    if (value == nullptr || length == nullptr || *length < size)
    {
        errno = EINVAL;
        return -1;
    }
    uint64_t result = 0;
    if (Check<int>(FeatherOS::User::GetSocketOption(
            static_cast<uint64_t>(socket),
            option == SO_ERROR ? FeatherOS::User::SocketOptionError
                               : FeatherOS::User::SocketOptionReceiveTimeout,
            &result)) < 0)
    {
        return -1;
    }
    if (option == SO_ERROR)
    {
        *static_cast<int*>(value) = result == 0 ? 0 : FeatherOS::LibC::ErrorNumber(result);
    }
    else
    {
        *static_cast<timeval*>(value) = {.tv_sec = static_cast<time_t>(result / 1000),
                                         .tv_usec = static_cast<suseconds_t>(result % 1000 * 1000)};
    }
    *length = size;
    return 0;
}

int featheros_network_settings(const struct featheros_network* new_settings,
                               struct featheros_network* old_settings, int changes)
{
    FeatherOS::User::NetworkSettings request = {};
    if (changes != 0)
    {
        if (new_settings == nullptr ||
            new_settings->name_server_count > FeatherOS::User::MaximumNameServers)
        {
            errno = EINVAL;
            return -1;
        }
        request.link_up = new_settings->link_up != 0 ? 1 : 0;
        request.ipv4_prefix_length = new_settings->ipv4_prefix_length;
        memcpy(request.ipv4_address, &new_settings->ipv4_address, 4);
        memcpy(request.ipv4_gateway, &new_settings->ipv4_gateway, 4);
        request.name_server_count = new_settings->name_server_count;
        for (unsigned int index = 0; index < request.name_server_count; ++index)
        {
            if (!ToKernelAddress(
                    reinterpret_cast<const sockaddr*>(&new_settings->name_servers[index]),
                    sizeof(sockaddr_storage), &request.name_servers[index]))
            {
                errno = EINVAL;
                return -1;
            }
        }
    }
    FeatherOS::User::NetworkSettings current = {};
    if (Check<int>(FeatherOS::User::ExchangeNetworkSettings(
            changes == 0 ? nullptr : &request, old_settings == nullptr ? nullptr : &current,
            static_cast<uint64_t>(changes))) < 0)
    {
        return -1;
    }
    if (old_settings == nullptr)
    {
        return 0;
    }
    *old_settings = {};
    memcpy(old_settings->mac, current.mac, sizeof(current.mac));
    old_settings->ipv4_prefix_length = current.ipv4_prefix_length;
    old_settings->ipv6_prefix_length = current.ipv6_prefix_length;
    memcpy(&old_settings->ipv4_address, current.ipv4_address, 4);
    memcpy(&old_settings->ipv4_gateway, current.ipv4_gateway, 4);
    memcpy(&old_settings->ipv6_link_local, current.ipv6_link_local, 16);
    memcpy(&old_settings->ipv6_global, current.ipv6_global, 16);
    memcpy(&old_settings->ipv6_router, current.ipv6_router, 16);
    old_settings->link_up = current.link_up != 0 ? 1 : 0;
    old_settings->name_server_count = current.name_server_count;
    for (unsigned int index = 0; index < current.name_server_count; ++index)
    {
        socklen_t length = sizeof(sockaddr_storage);
        FromKernelAddress(current.name_servers[index],
                          reinterpret_cast<sockaddr*>(&old_settings->name_servers[index]), &length);
    }
    return 0;
}
