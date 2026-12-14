#include "user/desktop/session/session_client.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace FeatherOS::Desktop::Session
{

namespace
{

constexpr int ConnectRetryMs = 100;
constexpr int MinimumDescriptor = 16;

int64_t NowMilliseconds()
{
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

// 0 when the descriptor is ready, -1 on the time running out.
int WaitFor(int descriptor, short events, int64_t until)
{
    for (;;)
    {
        const int64_t left = until - NowMilliseconds();
        if (left <= 0)
        {
            return -1;
        }
        pollfd entry = {descriptor, events, 0};
        const int ready = poll(&entry, 1, static_cast<int>(std::min<int64_t>(left, 1000)));
        if (ready > 0)
        {
            return 0;
        }
        if (ready < 0 && errno != EINTR)
        {
            return 0;
        }
    }
}

} // namespace

int ConnectSession(int timeout_ms)
{
    const char* name = getenv("FEATHER_SESSION");
    if (name == nullptr || name[0] == '\0')
    {
        name = DefaultSessionName;
    }
    sockaddr_un address = {};
    const size_t length = strlen(name);
    if (length + 1 >= sizeof(address.sun_path))
    {
        errno = EINVAL;
        return -1;
    }
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path + 1, name, length);
    const auto size = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + length);
    const int64_t until = NowMilliseconds() + timeout_ms;
    for (;;)
    {
        const int descriptor = socket(AF_UNIX, SOCK_STREAM, 0);
        if (descriptor < 0)
        {
            return -1;
        }
        // A connection to a listener whose backlog is full would wait for ever otherwise.
        const int connect_flags = fcntl(descriptor, F_GETFL);
        if (connect_flags < 0 || fcntl(descriptor, F_SETFL, connect_flags | O_NONBLOCK) != 0)
        {
            close(descriptor);
            return -1;
        }
        if (connect(descriptor, reinterpret_cast<sockaddr*>(&address), size) == 0)
        {
            const int moved = fcntl(descriptor, F_DUPFD_CLOEXEC, MinimumDescriptor);
            const int reason = errno;
            close(descriptor);
            if (moved < 0)
            {
                errno = reason;
                return -1;
            }
            const int flags = fcntl(moved, F_GETFL);
            if (flags < 0 || fcntl(moved, F_SETFL, flags | O_NONBLOCK) != 0)
            {
                close(moved);
                return -1;
            }
            return moved;
        }
        const int reason = errno;
        close(descriptor);
        if (NowMilliseconds() + ConnectRetryMs >= until)
        {
            errno = reason;
            return -1;
        }
        usleep(ConnectRetryMs * 1000);
    }
}

namespace
{

AskError SendFrame(int descriptor, const uint8_t* frame, size_t size, int rights, int64_t until)
{
    size_t sent = 0;
    if (rights >= 0)
    {
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
        iovec vector = {const_cast<uint8_t*>(frame), size};
        msghdr message = {};
        message.msg_iov = &vector;
        message.msg_iovlen = 1;
        message.msg_control = control;
        message.msg_controllen = sizeof(control);
        cmsghdr* header = CMSG_FIRSTHDR(&message);
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(header), &rights, sizeof(int));
        for (;;)
        {
            const ssize_t count = sendmsg(descriptor, &message, MSG_NOSIGNAL);
            if (count > 0)
            {
                sent = static_cast<size_t>(count);
                break;
            }
            if (count < 0 && errno == EINTR)
            {
                continue;
            }
            if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            {
                if (WaitFor(descriptor, POLLOUT, until) != 0)
                {
                    return AskError::TimedOut;
                }
                continue;
            }
            return AskError::Failed;
        }
    }
    while (sent < size)
    {
        const ssize_t count = send(descriptor, frame + sent, size - sent, MSG_NOSIGNAL);
        if (count > 0)
        {
            sent += static_cast<size_t>(count);
        }
        else if (count < 0 && errno == EINTR)
        {
            continue;
        }
        else if (count < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
        {
            if (WaitFor(descriptor, POLLOUT, until) != 0)
            {
                return AskError::TimedOut;
            }
        }
        else
        {
            return AskError::Failed;
        }
    }
    return AskError::None;
}

AskError ReadAnswer(int descriptor, int64_t until, Answer* answer)
{
    SessionDecoder decoder(SessionDirection::Replies);
    for (;;)
    {
        uint8_t buffer[64];
        const ssize_t count = recv(descriptor, buffer, sizeof(buffer), 0);
        if (count > 0)
        {
            size_t offset = 0;
            while (offset < static_cast<size_t>(count))
            {
                const size_t taken =
                    decoder.Feed(buffer + offset, static_cast<size_t>(count) - offset);
                offset += taken;
                SessionMessage message;
                const Wire::DecodeStatus status = decoder.Next(&message);
                if (status == Wire::DecodeStatus::Need && taken == 0)
                {
                    return AskError::Failed;
                }
                if (status == Wire::DecodeStatus::Bad)
                {
                    return AskError::Failed;
                }
                if (status == Wire::DecodeStatus::Ready)
                {
                    answer->status = static_cast<LaunchStatus>(message.body.result.status);
                    answer->process = static_cast<uint64_t>(message.body.result.process_low) |
                                      static_cast<uint64_t>(message.body.result.process_high) << 32;
                    return AskError::None;
                }
            }
        }
        else if (count == 0)
        {
            return AskError::Failed;
        }
        else if (errno == EAGAIN || errno == EWOULDBLOCK)
        {
            if (WaitFor(descriptor, POLLIN, until) != 0)
            {
                return AskError::TimedOut;
            }
        }
        else if (errno != EINTR)
        {
            return AskError::Failed;
        }
    }
}

} // namespace

AskError AskOn(int descriptor, SessionOp op, const void* body, size_t body_size, int timeout_ms,
               Answer* answer)
{
    uint8_t frame[MaxFrameSize];
    const size_t size = EncodeSession(op, body, body_size, frame, sizeof(frame));
    if (size == 0)
    {
        return AskError::Failed;
    }
    const int64_t until = NowMilliseconds() + timeout_ms;
    const AskError sent = SendFrame(descriptor, frame, size, -1, until);
    return sent != AskError::None ? sent : ReadAnswer(descriptor, until, answer);
}

AskError AskLaunchOn(int descriptor, const Launch& request, const LaunchWith& with, int timeout_ms,
                     Answer* answer)
{
    const int64_t until = NowMilliseconds() + timeout_ms;
    uint8_t frame[MaxFrameSize];
    size_t size = EncodeSession(request, frame, sizeof(frame));
    if (size == 0)
    {
        return AskError::Failed;
    }
    AskError sent = SendFrame(descriptor, frame, size, -1, until);
    if (sent == AskError::None && (request.flags & LaunchHasNote) != 0)
    {
        LaunchNote note = {};
        strncpy(note.text, with.note.c_str(), NoteLength - 1);
        size = EncodeSession(note, frame, sizeof(frame));
        sent = size == 0 ? AskError::Failed : SendFrame(descriptor, frame, size, -1, until);
    }
    for (uint32_t index = 0; sent == AskError::None && index < request.documents; ++index)
    {
        LaunchDocument document = {};
        document.index = index;
        strncpy(document.name, with.documents[index].path.c_str(), DocumentNameLength - 1);
        size = EncodeSession(document, frame, sizeof(frame));
        sent = size == 0
                   ? AskError::Failed
                   : SendFrame(descriptor, frame, size, with.documents[index].descriptor, until);
    }
    return sent != AskError::None ? sent : ReadAnswer(descriptor, until, answer);
}

namespace
{

AskError AskAfterConnecting(SessionOp op, const void* body, size_t body_size, Answer* answer)
{
    const int descriptor = ConnectSession(SessionConnectMs);
    if (descriptor < 0)
    {
        return AskError::NoConnection;
    }
    const AskError result = AskOn(descriptor, op, body, body_size, SessionAnswerMs, answer);
    close(descriptor);
    return result;
}

} // namespace

AskError AskLaunch(const char* app_id, bool new_instance, Answer* answer)
{
    Launch request = {};
    request.flags = new_instance ? LaunchNewInstance : 0;
    strncpy(request.app_id, app_id, SessionAppIdLength - 1);
    return AskAfterConnecting(SessionOp::Launch, &request, sizeof(request), answer);
}

AskError AskLaunchWith(const char* app_id, bool new_instance, const LaunchWith& with,
                       Answer* answer)
{
    if (with.documents.size() > MaxDocuments)
    {
        return AskError::Failed;
    }
    for (const LaunchWithDocument& document : with.documents)
    {
        if (!ValidDocumentName(document.path) || document.descriptor < 0)
        {
            return AskError::Failed;
        }
    }
    Launch request = {};
    request.flags = (new_instance ? LaunchNewInstance : 0) | (with.has_note ? LaunchHasNote : 0);
    request.documents = static_cast<uint32_t>(with.documents.size());
    strncpy(request.app_id, app_id, SessionAppIdLength - 1);
    const int descriptor = ConnectSession(SessionConnectMs);
    if (descriptor < 0)
    {
        return AskError::NoConnection;
    }
    const AskError result = AskLaunchOn(descriptor, request, with, SessionAnswerMs, answer);
    close(descriptor);
    return result;
}

AskError AskEndSession(uint32_t kind, Answer* answer)
{
    EndSession request = {};
    request.kind = kind;
    return AskAfterConnecting(SessionOp::EndSession, &request, sizeof(request), answer);
}

AskError AskGrantChange(const GrantChange& change, Answer* answer)
{
    return AskAfterConnecting(SessionOp::GrantChange, &change, sizeof(change), answer);
}

AskError AskRemovable(uint32_t action, std::string_view disk, Answer* answer)
{
    Removable request = {};
    request.action = action;
    if (disk.size() >= RemovableDiskLength)
    {
        return AskError::Failed;
    }
    memcpy(request.disk, disk.data(), disk.size());
    if (!ValidRemovable(request))
    {
        return AskError::Failed;
    }
    return AskAfterConnecting(SessionOp::Removable, &request, sizeof(request), answer);
}

int RemovableError(uint32_t action, std::string_view disk)
{
    Answer answer;
    if (AskRemovable(action, disk, &answer) != AskError::None)
    {
        return ECONNREFUSED;
    }
    switch (answer.status)
    {
    case LaunchStatus::Started:
        return 0;
    case LaunchStatus::Failed:
        return answer.process != 0 ? static_cast<int>(answer.process) : EIO;
    default:
        return EPERM;
    }
}

const char* LaunchStatusText(LaunchStatus status)
{
    switch (status)
    {
    case LaunchStatus::Started:
        return "started";
    case LaunchStatus::UnknownApp:
        return "unknown app";
    case LaunchStatus::AlreadyRunning:
        return "already running";
    case LaunchStatus::TooManyPrograms:
        return "too many programs";
    case LaunchStatus::CannotStart:
        return "cannot start";
    case LaunchStatus::Refused:
        return "refused";
    case LaunchStatus::NoScreen:
        return "needs the screen";
    case LaunchStatus::Failed:
        return "failed";
    }
    return "unknown status";
}

} // namespace FeatherOS::Desktop::Session
