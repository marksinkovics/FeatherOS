#include "user/desktop/portal/server.h"

#include "user/syscall.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <utility>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif

namespace FeatherOS::Desktop::Portal
{

namespace
{

using UI::FileError;
using UI::PortalError;
using UI::PortalOp;

constexpr size_t MaxFrameBytes = sizeof(UI::PortalFrame) + UI::PortalChunkBytes;
constexpr size_t ReadsPerPoll = 64;
constexpr size_t AcceptsPerPoll = 4;
constexpr uint32_t ListenRetryEvery = 25;

int64_t NowMs()
{
    timespec now = {};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<int64_t>(now.tv_sec) * 1000 + now.tv_nsec / 1000000;
}

std::string Field(const char* field, size_t size)
{
    size_t length = 0;
    while (length < size && field[length] != '\0')
    {
        ++length;
    }
    return std::string(field, length);
}

std::vector<std::string> Extensions(const std::string& text)
{
    std::vector<std::string> list;
    for (size_t at = 0; at <= text.size();)
    {
        size_t end = text.find(',', at);
        end = end == std::string::npos ? text.size() : end;
        if (end > at)
        {
            list.push_back(text.substr(at, end - at));
        }
        at = end + 1;
    }
    return list;
}

std::string Join(const std::string& folder, const std::string& name)
{
    return folder == "/" ? "/" + name : folder + "/" + name;
}

std::string Parent(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == std::string::npos || slash == 0 ? "/" : path.substr(0, slash);
}

std::string Base(const std::string& path)
{
    return path.substr(path.rfind('/') + 1);
}

FileError FromErrno(int error)
{
    switch (error)
    {
    case ENOENT:
        return FileError::NotFound;
    case EACCES:
    case EPERM:
        return FileError::Denied;
    case ELOOP:
        return FileError::Loop;
    case EISDIR:
        return FileError::IsDirectory;
    case ENOTDIR:
        return FileError::NotDirectory;
    default:
        return FileError::Failed;
    }
}

PortalError FromDocument(UI::Document::Error error)
{
    switch (error)
    {
    case UI::Document::Error::None:
        return PortalError::None;
    case UI::Document::Error::NotFound:
        return PortalError::NotFound;
    case UI::Document::Error::NotPermitted:
        return PortalError::NotPermitted;
    case UI::Document::Error::TooLarge:
        return PortalError::TooLarge;
    default:
        return PortalError::Failed;
    }
}

} // namespace

FileError SystemPick::Resolve(const std::string& path, std::string* real)
{
    return UI::SystemDocumentFiles().Resolve(path, real);
}

FileError SystemPick::Stat(const std::string& path, bool follow, UI::FileStatus* status)
{
    return UI::SystemDocumentFiles().Stat(path, follow, status);
}

FileError SystemPick::OpenNoFollow(const std::string& path, int* descriptor)
{
    const int opened = open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (opened < 0)
    {
        return FromErrno(errno);
    }
    *descriptor = opened;
    return FileError::None;
}

FileError SystemPick::StatDescriptor(int descriptor, UI::FileStatus* status)
{
    struct stat info;
    if (fstat(descriptor, &info) != 0)
    {
        return FromErrno(errno);
    }
    status->kind = S_ISREG(info.st_mode)   ? UI::FileKind::File
                   : S_ISDIR(info.st_mode) ? UI::FileKind::Directory
                   : S_ISLNK(info.st_mode) ? UI::FileKind::Link
                                           : UI::FileKind::Other;
    status->mode = info.st_mode & 0777;
    status->owner = static_cast<uint32_t>(info.st_uid);
    status->size = static_cast<uint64_t>(info.st_size);
    status->volume = static_cast<uint64_t>(info.st_dev);
    status->node = static_cast<uint64_t>(info.st_ino);
    return FileError::None;
}

void SystemPick::CloseDescriptor(int descriptor)
{
    close(descriptor);
}

DialogFiles::DialogFiles(UI::DocumentFiles& base, std::string home)
    : m_base(base), m_home(std::move(home))
{
}

bool DialogFiles::Listed(const std::string& path, UI::FileStatus* status) const
{
    const auto found = m_listed.find(path);
    if (found == m_listed.end())
    {
        return false;
    }
    *status = found->second;
    return true;
}

FileError DialogFiles::Resolve(const std::string& path, std::string* real)
{
    const FileError error = m_base.Resolve(path, real);
    if (error == FileError::None && (InLibrary(m_home, *real) || InLibrary(m_home, path)))
    {
        real->clear();
        return FileError::Denied;
    }
    return error;
}

FileError DialogFiles::Stat(const std::string& path, bool follow, UI::FileStatus* status)
{
    if (InLibrary(m_home, path))
    {
        return FileError::Denied;
    }
    const FileError error = m_base.Stat(path, follow, status);
    if (error == FileError::None && !follow)
    {
        m_listed[path] = *status;
    }
    return error;
}

FileError DialogFiles::OpenRead(const std::string&, Handle*)
{
    return FileError::Denied;
}

FileError DialogFiles::Adopt(int descriptor, Handle*, UI::FileStatus*)
{
    close(descriptor);
    return FileError::Denied;
}

FileError DialogFiles::Read(Handle, char*, size_t, size_t*)
{
    return FileError::Denied;
}

FileError DialogFiles::CreateTemp(const std::string&, uint32_t, Handle*)
{
    return FileError::Denied;
}

FileError DialogFiles::Write(Handle, const char*, size_t, size_t*)
{
    return FileError::Denied;
}

FileError DialogFiles::SetMode(Handle, uint32_t)
{
    return FileError::Denied;
}

FileError DialogFiles::Sync(Handle)
{
    return FileError::Denied;
}

FileError DialogFiles::Close(Handle)
{
    return FileError::Denied;
}

FileError DialogFiles::Rename(const std::string&, const std::string&)
{
    return FileError::Denied;
}

FileError DialogFiles::Unlink(const std::string&)
{
    return FileError::Denied;
}

FileError DialogFiles::MakeDirectory(const std::string&, uint32_t)
{
    return FileError::Denied;
}

FileError DialogFiles::OpenDirectory(const std::string& path, Handle* handle)
{
    if (InLibrary(m_home, path))
    {
        return FileError::Denied;
    }
    // One listing at a time: a new folder starts a new record of identities.
    m_listed.clear();
    const FileError error = m_base.OpenDirectory(path, handle);
    if (error == FileError::None)
    {
        m_folders[*handle] = path;
    }
    return error;
}

FileError DialogFiles::ReadName(Handle handle, std::string* name, bool* end)
{
    const auto folder = m_folders.find(handle);
    if (folder == m_folders.end())
    {
        return FileError::Failed;
    }
    for (;;)
    {
        const FileError error = m_base.ReadName(handle, name, end);
        if (error != FileError::None || *end || ListedName(m_home, folder->second, *name))
        {
            return error;
        }
    }
}

FileError DialogFiles::CloseDirectory(Handle handle)
{
    m_folders.erase(handle);
    return m_base.CloseDirectory(handle);
}

uint32_t DialogFiles::ProcessId()
{
    return m_base.ProcessId();
}

uint32_t DialogFiles::CurrentUser()
{
    return m_base.CurrentUser();
}

PortalServer::PortalServer(PortalUi& ui, PickFiles& pick, UI::DocumentFiles& files,
                           FullAccessDesk& desk, std::string home, uint32_t uid)
    : m_ui(ui), m_pick(pick), m_files(files), m_desk(desk), m_home(std::move(home)), m_uid(uid)
{
}

PortalServer::~PortalServer()
{
    for (auto& connection : m_connections)
    {
        close(connection->descriptor);
    }
    if (m_listener >= 0)
    {
        close(m_listener);
    }
}

size_t PortalServer::Count() const
{
    return m_connections.size();
}

std::vector<int> PortalServer::Descriptors() const
{
    std::vector<int> all;
    if (m_listener >= 0)
    {
        all.push_back(m_listener);
    }
    for (const auto& connection : m_connections)
    {
        if (connection->descriptor >= 0)
        {
            all.push_back(connection->descriptor);
        }
    }
    return all;
}

bool PortalServer::Listen()
{
    const int made = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (made < 0)
    {
        return false;
    }
    sockaddr_un name;
    memset(&name, 0, sizeof(name));
    name.sun_family = AF_UNIX;
    const std::string text = "feather-user-portal-" + std::to_string(m_uid);
    memcpy(name.sun_path + 1, text.data(), text.size());
    const socklen_t length =
        static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + text.size());
    if (bind(made, reinterpret_cast<sockaddr*>(&name), length) != 0 || listen(made, 8) != 0 ||
        fcntl(made, F_SETFL, fcntl(made, F_GETFL) | O_NONBLOCK) != 0)
    {
        close(made);
        return false;
    }
    m_listener = made;
    return true;
}

void PortalServer::Poll()
{
    if (m_listener < 0)
    {
        if (++m_listen_tries % ListenRetryEvery == 1)
        {
            Listen();
        }
    }
    else
    {
        Accept();
    }
    for (size_t index = 0; index < m_connections.size(); ++index)
    {
        Serve(*m_connections[index]);
    }
    ServeDrops();
    for (size_t index = 0; index < m_connections.size();)
    {
        if (m_connections[index]->dead && !m_connections[index]->waiting)
        {
            Drop(*m_connections[index]);
            m_connections.erase(m_connections.begin() + static_cast<ptrdiff_t>(index));
        }
        else
        {
            ++index;
        }
    }
}

void PortalServer::Accept()
{
    for (size_t round = 0; round < AcceptsPerPoll; ++round)
    {
        const int accepted = accept4(m_listener, nullptr, nullptr, SOCK_CLOEXEC);
        if (accepted < 0)
        {
            return;
        }
        User::PeerCredentials credentials = {};
        socklen_t size = sizeof(credentials);
        const int result =
            getsockopt(accepted, SOL_SOCKET, SO_PEERCRED_FEATHER, &credentials, &size);
        const int flags = fcntl(accepted, F_GETFL);
        const PeerRole role =
            ClassifyPeer(result, credentials, size, m_uid, static_cast<uint64_t>(getppid()));
        if (m_connections.size() >= MaxConnections || role == PeerRole::None || flags < 0 ||
            fcntl(accepted, F_SETFL, flags | O_NONBLOCK) != 0)
        {
            close(accepted);
            continue;
        }
        auto made = std::make_unique<Connection>();
        made->descriptor = accepted;
        made->id = m_book.Open();
        made->role = role;
        made->process = credentials.process;
        m_connections.push_back(std::move(made));
    }
}

PortalServer::Connection* PortalServer::Find(GrantBook::Connection id)
{
    for (auto& connection : m_connections)
    {
        if (connection->id == id)
        {
            return connection.get();
        }
    }
    return nullptr;
}

void PortalServer::Drop(Connection& connection)
{
    close(connection.descriptor);
    connection.descriptor = -1;
    m_book.Close(connection.id);
}

void PortalServer::Serve(Connection& connection)
{
    for (size_t round = 0; round < ReadsPerPoll && !connection.dead; ++round)
    {
        bool worked = false;
        if (connection.input.size() < MaxFrameBytes)
        {
            char buffer[MaxFrameBytes];
            const ssize_t got =
                recv(connection.descriptor, buffer, MaxFrameBytes - connection.input.size(), 0);
            if (got > 0)
            {
                connection.input.append(buffer, static_cast<size_t>(got));
                worked = true;
            }
            else if (got == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR))
            {
                connection.dead = true;
                return;
            }
        }
        while (!connection.dead && !connection.waiting && Take(connection))
        {
            worked = true;
        }
        if (!worked)
        {
            return;
        }
    }
}

bool PortalServer::Take(Connection& connection)
{
    if (connection.input.size() < sizeof(UI::PortalFrame))
    {
        return false;
    }
    UI::PortalFrame frame;
    memcpy(&frame, connection.input.data(), sizeof(frame));
    if (frame.length > UI::PortalChunkBytes)
    {
        connection.dead = true;
        return false;
    }
    const size_t total = sizeof(frame) + frame.length;
    if (connection.input.size() < total)
    {
        return false;
    }
    const PortalOp op = static_cast<PortalOp>(frame.op);
    const char* record = connection.input.data() + sizeof(frame);
    if (!PeerMaySend(connection.role, op))
    {
        connection.dead = true;
        return false;
    }
    switch (op)
    {
    case PortalOp::DropGrant:
    {
        UI::PortalDropGrant grant;
        DropRecord made;
        if (frame.length != sizeof(grant))
        {
            connection.dead = true;
            return false;
        }
        memcpy(&grant, record, sizeof(grant));
        if (!ReadDropGrant(grant, NowMs(), &made))
        {
            connection.dead = true;
            return false;
        }
        m_drops.Add(std::move(made));
        break;
    }
    case PortalOp::TakeDrop:
    {
        UI::PortalTakeDrop take;
        if (frame.length != sizeof(take))
        {
            connection.dead = true;
            return false;
        }
        memcpy(&take, record, sizeof(take));
        if (!ValidTakeDrop(take))
        {
            connection.dead = true;
            return false;
        }
        connection.waiting = true;
        connection.drop = take.drag;
        connection.drop_until = NowMs() + DropWaitMs;
        break;
    }
    case PortalOp::AskFullAccess:
    {
        UI::PortalAskFullAccess request;
        if (frame.length != sizeof(request))
        {
            connection.dead = true;
            return false;
        }
        memcpy(&request, record, sizeof(request));
        const std::string app_id = RequestedAppId(request);
        if (app_id.empty())
        {
            connection.dead = true;
            return false;
        }
        connection.waiting = true;
        const GrantBook::Connection id = connection.id;
        AskFullAccess(m_desk, m_ui, app_id, connection.process,
                      [this, id](PortalError error) { AskedFullAccess(id, error); });
        break;
    }
    case PortalOp::Open:
    case PortalOp::SaveAs:
        if (frame.length !=
            (op == PortalOp::Open ? sizeof(UI::PortalOpen) : sizeof(UI::PortalSaveAs)))
        {
            connection.dead = true;
            return false;
        }
        if (m_ui.Busy())
        {
            return false;
        }
        Request(connection, op, record);
        break;
    case PortalOp::SaveBegin:
        if (frame.length != sizeof(UI::PortalSaveBegin))
        {
            connection.dead = true;
            return false;
        }
        UI::PortalSaveBegin begin;
        memcpy(&begin, record, sizeof(begin));
        Begin(connection, begin);
        break;
    case PortalOp::SaveChunk:
        if (!connection.saving)
        {
            connection.dead = true;
            return false;
        }
        if (connection.error == PortalError::None)
        {
            connection.data.append(record, frame.length);
            if (connection.data.size() > connection.bytes)
            {
                connection.error = PortalError::TooLarge;
                connection.data.clear();
            }
        }
        break;
    case PortalOp::SaveEnd:
        if (!connection.saving || frame.length != 0)
        {
            connection.dead = true;
            return false;
        }
        End(connection);
        break;
    case PortalOp::Answer:
    default:
        connection.dead = true;
        return false;
    }
    connection.input.erase(0, total);
    return true;
}

void PortalServer::Request(Connection& connection, PortalOp op, const char* record)
{
    connection.waiting = true;
    const GrantBook::Connection id = connection.id;
    if (op == PortalOp::Open)
    {
        UI::PortalOpen request;
        memcpy(&request, record, sizeof(request));
        m_ui.Pick(false, Field(request.title, sizeof(request.title)),
                  Extensions(Field(request.extensions, sizeof(request.extensions))), "",
                  [this, id](const PickedFile& picked) { Opened(id, picked); });
        return;
    }
    UI::PortalSaveAs request;
    memcpy(&request, record, sizeof(request));
    m_ui.Pick(true, Field(request.title, sizeof(request.title)),
              Extensions(Field(request.extensions, sizeof(request.extensions))),
              SuggestedName(request.name, sizeof(request.name)),
              [this, id](const PickedFile& picked) { Named(id, picked); });
}

void PortalServer::Refuse(GrantBook::Connection id, PortalError error, const std::string& text)
{
    m_ui.Notice(text,
                [this, id, error]
                {
                    if (Connection* connection = Find(id))
                    {
                        Answer(*connection, 0, error, "", -1);
                    }
                });
}

void PortalServer::AskedFullAccess(GrantBook::Connection id, PortalError error)
{
    Connection* connection = Find(id);
    if (connection == nullptr)
    {
        return;
    }
    if (connection->dead)
    {
        connection->waiting = false;
        return;
    }
    Answer(*connection, 0, error, "", -1);
}

void PortalServer::Opened(GrantBook::Connection id, const PickedFile& picked)
{
    Connection* connection = Find(id);
    if (connection == nullptr)
    {
        return;
    }
    if (connection->dead)
    {
        connection->waiting = false;
        return;
    }
    if (!picked.chosen)
    {
        Answer(*connection, 0, PortalError::Cancelled, "", -1);
        return;
    }
    const std::string folder = Parent(picked.path);
    UI::FileStatus identity;
    if (picked.path.empty() || picked.path[0] != '/' || InLibrary(m_home, picked.path))
    {
        Refuse(id, PortalError::NotPermitted, "That file cannot be opened from here.");
        return;
    }
    int descriptor = -1;
    UI::FileError error = UI::FileError::None;
    switch (OpenPicked(m_pick, picked.path, picked.listed, &descriptor, &error))
    {
    case PickVerdict::Opened:
        break;
    case PickVerdict::Link:
        Refuse(id, PortalError::Link, "That name is a link, and links are not opened here.");
        return;
    case PickVerdict::Changed:
        Refuse(id, PortalError::Changed, "The file changed after it was listed. Choose it again.");
        return;
    case PickVerdict::NotAFile:
    case PickVerdict::Failed:
        Refuse(id, PortalError::Failed, "That file cannot be opened.");
        return;
    }
    const std::string name = Base(picked.path);
    const uint32_t grant = m_pick.Stat(folder, true, &identity) == UI::FileError::None
                               ? m_book.Add(id, folder, name, identity, picked.listed)
                               : 0;
    if (grant == 0)
    {
        m_pick.CloseDescriptor(descriptor);
        Refuse(id, PortalError::Failed, "That file cannot be opened.");
        return;
    }
    Answer(*connection, grant, PortalError::None, name, descriptor);
    m_pick.CloseDescriptor(descriptor);
}

void PortalServer::Named(GrantBook::Connection id, const PickedFile& picked)
{
    Connection* connection = Find(id);
    if (connection == nullptr)
    {
        return;
    }
    if (connection->dead)
    {
        connection->waiting = false;
        return;
    }
    if (!picked.chosen)
    {
        Answer(*connection, 0, PortalError::Cancelled, "", -1);
        return;
    }
    const std::string folder = Parent(picked.path);
    const std::string name = Base(picked.path);
    std::string real;
    UI::FileStatus folder_identity;
    UI::FileStatus file_identity;
    file_identity.kind = UI::FileKind::Other;
    file_identity.volume = 0;
    file_identity.node = 0;
    if (picked.path.empty() || picked.path[0] != '/' || !ValidSaveName(name) ||
        InLibrary(m_home, picked.path) || m_pick.Resolve(folder, &real) != UI::FileError::None ||
        real != folder || m_pick.Stat(folder, true, &folder_identity) != UI::FileError::None ||
        folder_identity.kind != UI::FileKind::Directory)
    {
        Refuse(id, PortalError::NotPermitted, "That file cannot be saved here.");
        return;
    }
    const UI::FileError found = m_pick.Stat(picked.path, false, &file_identity);
    if (found == UI::FileError::None && file_identity.kind != UI::FileKind::File)
    {
        Refuse(id, PortalError::Link, "That name is not a file that can be replaced.");
        return;
    }
    if (found == UI::FileError::NotFound)
    {
        file_identity = UI::FileStatus();
        file_identity.kind = UI::FileKind::Other;
    }
    const uint32_t grant = m_book.Add(id, folder, name, folder_identity, file_identity);
    if (grant == 0)
    {
        Refuse(id, PortalError::Failed, "Too many files are open for this program.");
        return;
    }
    Answer(*connection, grant, PortalError::None, name, -1);
}

void PortalServer::Begin(Connection& connection, const UI::PortalSaveBegin& begin)
{
    connection.saving = true;
    connection.grant = begin.grant;
    connection.bytes = begin.bytes;
    connection.data.clear();
    connection.error = PortalError::None;
    if (m_book.Find(connection.id, begin.grant) == nullptr)
    {
        connection.error = PortalError::NotFound;
    }
    else if (!SaveSizeAllowed(begin.bytes))
    {
        connection.error = PortalError::TooLarge;
    }
}

void PortalServer::End(Connection& connection)
{
    connection.saving = false;
    PortalError error = connection.error;
    const Grant* grant = m_book.Find(connection.id, connection.grant);
    if (error == PortalError::None && connection.data.size() != connection.bytes)
    {
        error = PortalError::Failed;
    }
    if (error == PortalError::None && grant != nullptr)
    {
        UI::FileError reason = UI::FileError::None;
        switch (CheckFolder(m_pick, m_home, *grant, &reason))
        {
        case FolderVerdict::Same:
        {
            auto document =
                UI::DocumentFactory::FromPath(m_files, Join(grant->folder, grant->name), false);
            error = FromDocument(document->Save(connection.data));
            break;
        }
        case FolderVerdict::Changed:
            error = PortalError::Changed;
            break;
        case FolderVerdict::Failed:
            error = reason == UI::FileError::NotFound ? PortalError::NotFound : PortalError::Failed;
            break;
        }
    }
    const uint32_t number = connection.grant;
    connection.data.clear();
    Answer(connection, number, error, "", -1);
}

void PortalServer::ServeDrops()
{
    const int64_t now = NowMs();
    m_drops.Expire(now);
    for (auto& connection : m_connections)
    {
        if (connection->drop == 0)
        {
            continue;
        }
        DropRecord record;
        if (connection->dead)
        {
            connection->drop = 0;
            connection->waiting = false;
        }
        else if (m_drops.Take(connection->process, connection->drop, now, &record))
        {
            connection->drop = 0;
            Dropped(*connection, record);
        }
        else if (now >= connection->drop_until)
        {
            connection->drop = 0;
            Answer(*connection, 0, PortalError::NotFound, "", -1);
        }
    }
}

// No dialog and no notice: the user's release was the choice, and the app learns only whether
// the file came.
void PortalServer::Dropped(Connection& connection, const DropRecord& record)
{
    int descriptor = -1;
    UI::FileError error = UI::FileError::None;
    switch (OpenDropped(m_pick, m_home, record, &descriptor, &error))
    {
    case DropVerdict::Opened:
        // No grant: the app holds a read-only file and its name, nothing else (G4).
        Answer(connection, 0, PortalError::None, DropName(record), descriptor);
        m_pick.CloseDescriptor(descriptor);
        return;
    case DropVerdict::Link:
        Answer(connection, 0, PortalError::Link, "", -1);
        return;
    case DropVerdict::Changed:
        Answer(connection, 0, PortalError::Changed, "", -1);
        return;
    case DropVerdict::InLibrary:
        Answer(connection, 0, PortalError::NotPermitted, "", -1);
        return;
    case DropVerdict::NotAFile:
    case DropVerdict::Failed:
    default:
        Answer(connection, 0, PortalError::Failed, "", -1);
        return;
    }
}

void PortalServer::Answer(Connection& connection, uint32_t grant, PortalError error,
                          const std::string& name, int descriptor)
{
    connection.waiting = false;
    UI::PortalFrame frame = {static_cast<uint32_t>(PortalOp::Answer), sizeof(UI::PortalAnswer)};
    UI::PortalAnswer answer = {};
    answer.grant = grant;
    answer.error = static_cast<uint32_t>(error);
    memcpy(answer.name, name.data(), std::min(name.size(), sizeof(answer.name) - 1));
    char bytes[sizeof(frame) + sizeof(answer)];
    memcpy(bytes, &frame, sizeof(frame));
    memcpy(bytes + sizeof(frame), &answer, sizeof(answer));
    iovec vector = {bytes, sizeof(bytes)};
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))] = {};
    msghdr message = {};
    message.msg_iov = &vector;
    message.msg_iovlen = 1;
    if (descriptor >= 0)
    {
        message.msg_control = control;
        message.msg_controllen = sizeof(control);
        cmsghdr* header = CMSG_FIRSTHDR(&message);
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(header), &descriptor, sizeof(int));
    }
    if (sendmsg(connection.descriptor, &message, MSG_NOSIGNAL) !=
        static_cast<ssize_t>(sizeof(bytes)))
    {
        connection.dead = true;
    }
}

} // namespace FeatherOS::Desktop::Portal
