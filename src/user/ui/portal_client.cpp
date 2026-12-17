#include "portal_client.h"

#include "portal_wire.h"
#include "window.h"

#include "user/desktop/portal/grants.h"
#include "user/syscall.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stddef.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace FeatherOS::UI
{

namespace
{

constexpr uint32_t PollMs = 20;
constexpr int SaveTimeoutMs = 15000;
constexpr size_t AnswerBytes = sizeof(PortalFrame) + sizeof(PortalAnswer);

void CopyField(char* field, size_t size, const std::string& text)
{
    memset(field, 0, size);
    std::copy_n(text.data(), std::min(text.size(), size - 1), field);
}

std::string Joined(const std::vector<std::string>& extensions)
{
    std::string joined;
    for (const std::string& extension : extensions)
    {
        joined += joined.empty() ? "" : ",";
        joined += extension;
    }
    return joined;
}

Document::Error ToDocument(PortalError error)
{
    switch (error)
    {
    case PortalError::None:
        return Document::Error::None;
    case PortalError::NotPermitted:
        return Document::Error::NotPermitted;
    case PortalError::NotFound:
        return Document::Error::NotFound;
    case PortalError::TooLarge:
        return Document::Error::TooLarge;
    case PortalError::Cancelled:
        return Document::Error::ReadOnly;
    case PortalError::Changed:
        return Document::Error::Busy;
    case PortalError::Link:
        return Document::Error::NotAFile;
    case PortalError::Failed:
        return Document::Error::NoSpace;
    }
    return Document::Error::Failed;
}

// One connection per process: the grants it brings end with it (P5).
class Link
{
public:
    ~Link()
    {
        Close();
    }

    bool Connected() const
    {
        return m_socket >= 0;
    }

    bool Connect()
    {
        Close();
        const uint32_t uid = static_cast<uint32_t>(getuid());
        const int made = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (made < 0)
        {
            return false;
        }
        sockaddr_un name;
        memset(&name, 0, sizeof(name));
        name.sun_family = AF_UNIX;
        const std::string text = "feather-user-portal-" + std::to_string(uid);
        memcpy(name.sun_path + 1, text.data(), text.size());
        const socklen_t length =
            static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + text.size());
        User::PeerCredentials credentials = {};
        socklen_t size = sizeof(credentials);
        const int result =
            connect(made, reinterpret_cast<sockaddr*>(&name), length) == 0
                ? getsockopt(made, SOL_SOCKET, SO_PEERCRED_FEATHER, &credentials, &size)
                : -1;
        if (Desktop::Portal::CheckListener(result, credentials, size, uid) !=
                Desktop::Portal::PeerVerdict::Accepted ||
            fcntl(made, F_SETFL, fcntl(made, F_GETFL) | O_NONBLOCK) != 0)
        {
            close(made);
            return false;
        }
        m_socket = made;
        ++m_epoch;
        return true;
    }

    void Close()
    {
        if (m_socket >= 0)
        {
            close(m_socket);
            m_socket = -1;
        }
        DropAnswer();
    }

    uint32_t Epoch() const
    {
        return m_epoch;
    }

    bool Send(PortalOp op, const void* record, size_t length)
    {
        PortalFrame frame = {static_cast<uint32_t>(op), static_cast<uint32_t>(length)};
        return WriteAll(&frame, sizeof(frame)) && (length == 0 || WriteAll(record, length));
    }

    enum class Got : uint8_t
    {
        Waiting,
        Answer,
        Lost,
    };

    // Takes what has arrived; the descriptor of an Open comes with the first bytes.
    Got Receive(int timeout_ms)
    {
        if (m_socket < 0)
        {
            return Got::Lost;
        }
        while (m_have < AnswerBytes)
        {
            if (timeout_ms != 0)
            {
                pollfd entry = {m_socket, POLLIN, 0};
                if (poll(&entry, 1, timeout_ms) <= 0)
                {
                    return timeout_ms < 0 ? Got::Waiting : Got::Lost;
                }
            }
            iovec vector = {m_answer + m_have, AnswerBytes - m_have};
            alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
            msghdr message = {};
            message.msg_iov = &vector;
            message.msg_iovlen = 1;
            message.msg_control = control;
            message.msg_controllen = sizeof(control);
            const ssize_t got = recvmsg(m_socket, &message, 0);
            if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            {
                return Got::Waiting;
            }
            if (got <= 0)
            {
                if (got < 0 && errno == EINTR)
                {
                    continue;
                }
                Close();
                return Got::Lost;
            }
            for (cmsghdr* header = CMSG_FIRSTHDR(&message); header != nullptr;
                 header = CMSG_NXTHDR(&message, header))
            {
                if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS)
                {
                    int received = -1;
                    memcpy(&received, CMSG_DATA(header), sizeof(received));
                    if (m_descriptor >= 0)
                    {
                        close(m_descriptor);
                    }
                    m_descriptor = received;
                }
            }
            m_have += static_cast<size_t>(got);
        }
        return Got::Answer;
    }

    bool TakeAnswer(PortalAnswer* answer, int* descriptor)
    {
        PortalFrame frame;
        memcpy(&frame, m_answer, sizeof(frame));
        const bool good = frame.op == static_cast<uint32_t>(PortalOp::Answer) &&
                          frame.length == sizeof(PortalAnswer);
        memcpy(answer, m_answer + sizeof(frame), sizeof(*answer));
        answer->name[PortalNameBytes - 1] = '\0';
        *descriptor = m_descriptor;
        m_descriptor = -1;
        m_have = 0;
        if (!good && *descriptor >= 0)
        {
            close(*descriptor);
            *descriptor = -1;
        }
        return good;
    }

private:
    void DropAnswer()
    {
        m_have = 0;
        if (m_descriptor >= 0)
        {
            close(m_descriptor);
            m_descriptor = -1;
        }
    }

    bool WriteAll(const void* data, size_t length)
    {
        const char* bytes = static_cast<const char*>(data);
        while (length > 0 && m_socket >= 0)
        {
            const ssize_t put = send(m_socket, bytes, length, MSG_NOSIGNAL);
            if (put > 0)
            {
                bytes += put;
                length -= static_cast<size_t>(put);
                continue;
            }
            if (put < 0 && errno == EINTR)
            {
                continue;
            }
            if (put < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
            {
                pollfd entry = {m_socket, POLLOUT, 0};
                if (poll(&entry, 1, SaveTimeoutMs) > 0)
                {
                    continue;
                }
            }
            Close();
            return false;
        }
        return length == 0;
    }

    int m_socket = -1;
    uint32_t m_epoch = 0;
    char m_answer[AnswerBytes] = {};
    size_t m_have = 0;
    int m_descriptor = -1;
};

struct PortalState
{
    Link link;
    bool waiting = false;
    std::weak_ptr<void> alive;
    // A Full Disk Access request whose answer has not been read.
    bool asking = false;
};

PortalState& Process()
{
    static PortalState state;
    return state;
}

class Grant final : public DocumentGrant
{
public:
    Grant(uint32_t number, uint32_t epoch) : m_number(number), m_epoch(epoch) {}

    Document::Error Save(std::string_view bytes) override
    {
        PortalState& state = Process();
        if (state.asking || (state.waiting && !state.alive.expired()))
        {
            return Document::Error::Busy;
        }
        if (!state.link.Connected() || state.link.Epoch() != m_epoch)
        {
            return Document::Error::NotFound;
        }
        if (bytes.size() > DocumentReadLimit)
        {
            return Document::Error::TooLarge;
        }
        const PortalSaveBegin begin = {m_number, static_cast<uint32_t>(bytes.size())};
        bool sent = state.link.Send(PortalOp::SaveBegin, &begin, sizeof(begin));
        for (size_t at = 0; sent && at < bytes.size(); at += PortalChunkBytes)
        {
            const size_t count = std::min(PortalChunkBytes, bytes.size() - at);
            sent = state.link.Send(PortalOp::SaveChunk, bytes.data() + at, count);
        }
        sent = sent && state.link.Send(PortalOp::SaveEnd, nullptr, 0);
        PortalAnswer answer = {};
        int descriptor = -1;
        if (!sent || state.link.Receive(SaveTimeoutMs) != Link::Got::Answer ||
            !state.link.TakeAnswer(&answer, &descriptor))
        {
            state.link.Close();
            return Document::Error::Failed;
        }
        if (descriptor >= 0)
        {
            close(descriptor);
        }
        return ToDocument(static_cast<PortalError>(answer.error));
    }

private:
    uint32_t m_number;
    uint32_t m_epoch;
};

std::unique_ptr<Document> Made(const PortalAnswer& answer, int descriptor, bool save,
                               uint32_t epoch)
{
    std::string content;
    Document::Error error = Document::Error::None;
    if (descriptor >= 0)
    {
        char buffer[4096];
        for (;;)
        {
            const ssize_t got = read(descriptor, buffer, sizeof(buffer));
            if (got < 0 && errno == EINTR)
            {
                continue;
            }
            if (got < 0)
            {
                error = Document::Error::Failed;
                break;
            }
            if (got == 0)
            {
                break;
            }
            content.append(buffer, static_cast<size_t>(got));
            if (content.size() > DocumentReadLimit)
            {
                error = Document::Error::TooLarge;
                break;
            }
        }
        close(descriptor);
        if (error != Document::Error::None)
        {
            content.clear();
        }
    }
    return DocumentFactory::FromGrant(answer.name, std::move(content), error, save,
                                      std::make_shared<Grant>(answer.grant, epoch));
}

} // namespace

int TakeDroppedFile(uint32_t drag, std::string* name)
{
    PortalState& state = Process();
    // An answer the dialog waits for could be taken for this one.
    if (!UsesPortal() || state.waiting || state.asking ||
        (!state.link.Connected() && !state.link.Connect()))
    {
        return -1;
    }
    const PortalTakeDrop request = {drag};
    if (!state.link.Send(PortalOp::TakeDrop, &request, sizeof(request)) ||
        state.link.Receive(DropAnswerMs) != Link::Got::Answer)
    {
        state.link.Close();
        return -1;
    }
    PortalAnswer answer = {};
    int descriptor = -1;
    if (!state.link.TakeAnswer(&answer, &descriptor) ||
        static_cast<PortalError>(answer.error) != PortalError::None || answer.grant != 0)
    {
        if (descriptor >= 0)
        {
            close(descriptor);
        }
        return -1;
    }
    if (name != nullptr)
    {
        *name = answer.name;
    }
    return descriptor;
}

bool AskFullAccess(const std::string& app_id)
{
    PortalState& state = Process();
    PortalAskFullAccess request = {};
    if (app_id.empty() || app_id.size() >= sizeof(request.app_id) || !UsesPortal() ||
        state.waiting || state.asking || (!state.link.Connected() && !state.link.Connect()))
    {
        return false;
    }
    memcpy(request.app_id, app_id.data(), app_id.size());
    if (!state.link.Send(PortalOp::AskFullAccess, &request, sizeof(request)))
    {
        state.link.Close();
        return false;
    }
    state.asking = true;
    return true;
}

bool FullAccessAnswered(PortalError* error)
{
    PortalState& state = Process();
    if (!state.asking)
    {
        return false;
    }
    const Link::Got got = state.link.Receive(0);
    if (got == Link::Got::Waiting)
    {
        return false;
    }
    state.asking = false;
    PortalAnswer answer = {};
    int descriptor = -1;
    const bool taken = got == Link::Got::Answer && state.link.TakeAnswer(&answer, &descriptor);
    if (descriptor >= 0)
    {
        close(descriptor);
    }
    if (!taken)
    {
        state.link.Close();
    }
    *error =
        taken && answer.grant == 0 ? static_cast<PortalError>(answer.error) : PortalError::Failed;
    return true;
}

bool UsesPortal()
{
    static const bool uses = []
    {
        User::ProcessCredentials own = {};
        return !User::IsSyscallError(User::ReadCredentials(&own)) && own.view_count > 0;
    }();
    return uses;
}

void ShowPortalFileDialog(Window& window, const FileDialogOptions& options, bool save,
                          std::function<void(std::unique_ptr<Document>)> done)
{
    PortalState& state = Process();
    if (state.asking)
    {
        done(nullptr);
        return;
    }
    if (state.waiting)
    {
        if (!state.alive.expired())
        {
            done(nullptr);
            return;
        }
        // The window that asked is gone, and its answer will arrive for nobody.
        state.link.Close();
        state.waiting = false;
    }
    if (!state.link.Connected() && !state.link.Connect())
    {
        done(nullptr);
        return;
    }
    bool sent = false;
    if (save)
    {
        PortalSaveAs request = {};
        CopyField(request.title, sizeof(request.title), options.title);
        CopyField(request.extensions, sizeof(request.extensions), Joined(options.extensions));
        CopyField(request.name, sizeof(request.name), options.name);
        sent = state.link.Send(PortalOp::SaveAs, &request, sizeof(request));
    }
    else
    {
        PortalOpen request = {};
        CopyField(request.title, sizeof(request.title), options.title);
        CopyField(request.extensions, sizeof(request.extensions), Joined(options.extensions));
        sent = state.link.Send(PortalOp::Open, &request, sizeof(request));
    }
    if (!sent)
    {
        state.link.Close();
        done(nullptr);
        return;
    }
    // The timer owns the callback, so it lives as long as the window that asked.
    auto token = std::make_shared<uint32_t>(0);
    state.alive = token;
    state.waiting = true;
    const uint32_t epoch = state.link.Epoch();
    Window* asking = &window;
    *token = window.AddRepeating(
        PollMs,
        [token, asking, save, epoch, done = std::move(done)]
        {
            PortalState& current = Process();
            const Link::Got got = current.link.Receive(0);
            if (got == Link::Got::Waiting)
            {
                return;
            }
            asking->CancelTimer(*token);
            current.waiting = false;
            PortalAnswer answer = {};
            int descriptor = -1;
            if (got != Link::Got::Answer || !current.link.TakeAnswer(&answer, &descriptor) ||
                static_cast<PortalError>(answer.error) != PortalError::None)
            {
                if (descriptor >= 0)
                {
                    close(descriptor);
                }
                done(nullptr);
                return;
            }
            done(Made(answer, descriptor, save, epoch));
        });
}

} // namespace FeatherOS::UI
