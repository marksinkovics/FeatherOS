#include "user/desktop/portal/grants.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace FeatherOS::Desktop::Portal
{

namespace
{

bool SameTextNoCase(std::string_view a, std::string_view b)
{
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(),
                      [](char left, char right)
                      {
                          return std::tolower(static_cast<unsigned char>(left)) ==
                                 std::tolower(static_cast<unsigned char>(right));
                      });
}

bool Untrusted(const User::PeerCredentials& credentials)
{
    return (credentials.flags & (User::CredentialSetId | User::CredentialPair)) != 0;
}

} // namespace

bool ValidSaveName(std::string_view name)
{
    return !name.empty() && name != "." && name != ".." &&
           name.size() <= UI::DocumentTempNameBytes &&
           name.find_first_of(std::string_view("/\0", 2)) == std::string_view::npos;
}

std::string SuggestedName(const char* field, size_t size)
{
    size_t length = 0;
    while (length < size && field[length] != '\0')
    {
        ++length;
    }
    if (length == size)
    {
        return {};
    }
    const std::string_view name(field, length);
    return ValidSaveName(name) ? std::string(name) : std::string();
}

bool SaveSizeAllowed(uint64_t bytes)
{
    return bytes <= UI::DocumentReadLimit;
}

bool SameNode(const UI::FileStatus& listed, const UI::FileStatus& now)
{
    return (listed.volume != 0 || listed.node != 0) && listed.volume == now.volume &&
           listed.node == now.node;
}

bool InLibrary(std::string_view home, std::string_view path)
{
    // Without a home to measure from, nothing is outside.
    if (home.empty() || home[0] != '/')
    {
        return true;
    }
    while (home.size() > 1 && home.back() == '/')
    {
        home.remove_suffix(1);
    }
    std::string library(home == "/" ? "" : home);
    library += "/Library";
    if (path.size() < library.size() || !SameTextNoCase(path.substr(0, library.size()), library))
    {
        return false;
    }
    return path.size() == library.size() || path[library.size()] == '/';
}

bool PlaceAllowed(std::string_view home, std::string_view place)
{
    return !InLibrary(home, place);
}

bool ListedName(std::string_view home, std::string_view folder, std::string_view name)
{
    std::string path(folder);
    if (path.empty() || path.back() != '/')
    {
        path += '/';
    }
    path += name;
    return !InLibrary(home, path);
}

PickVerdict OpenPicked(PickFiles& files, const std::string& path, const UI::FileStatus& listed,
                       int* descriptor, UI::FileError* error)
{
    *error = UI::FileError::None;
    if (listed.kind == UI::FileKind::Link)
    {
        return PickVerdict::Link;
    }
    if (listed.kind != UI::FileKind::File)
    {
        return PickVerdict::NotAFile;
    }
    UI::FileStatus before;
    *error = files.Stat(path, false, &before);
    if (*error != UI::FileError::None)
    {
        return PickVerdict::Failed;
    }
    if (before.kind == UI::FileKind::Link)
    {
        return PickVerdict::Link;
    }
    int opened = -1;
    *error = files.OpenNoFollow(path, &opened);
    if (*error == UI::FileError::Loop)
    {
        *error = UI::FileError::None;
        return PickVerdict::Link;
    }
    if (*error != UI::FileError::None)
    {
        return PickVerdict::Failed;
    }
    UI::FileStatus now;
    *error = files.StatDescriptor(opened, &now);
    if (*error != UI::FileError::None)
    {
        files.CloseDescriptor(opened);
        return PickVerdict::Failed;
    }
    if (now.kind != UI::FileKind::File)
    {
        files.CloseDescriptor(opened);
        return PickVerdict::NotAFile;
    }
    if (!SameNode(listed, now))
    {
        files.CloseDescriptor(opened);
        return PickVerdict::Changed;
    }
    *descriptor = opened;
    return PickVerdict::Opened;
}

FolderVerdict CheckFolder(PickFiles& files, std::string_view home, const Grant& grant,
                          UI::FileError* error)
{
    std::string real;
    *error = files.Resolve(grant.folder, &real);
    if (*error != UI::FileError::None)
    {
        return FolderVerdict::Failed;
    }
    if (real != grant.folder || InLibrary(home, real))
    {
        return FolderVerdict::Changed;
    }
    UI::FileStatus now;
    *error = files.Stat(real, true, &now);
    if (*error != UI::FileError::None)
    {
        return FolderVerdict::Failed;
    }
    if (now.kind != UI::FileKind::Directory || !SameNode(grant.folder_identity, now))
    {
        return FolderVerdict::Changed;
    }
    return FolderVerdict::Same;
}

GrantBook::Connection GrantBook::Open()
{
    const Connection connection = m_next_connection++;
    m_open.push_back(connection);
    return connection;
}

void GrantBook::Close(Connection connection)
{
    m_open.erase(std::remove(m_open.begin(), m_open.end(), connection), m_open.end());
    m_grants.erase(std::remove_if(m_grants.begin(), m_grants.end(), [connection](const Entry& entry)
                                  { return entry.connection == connection; }),
                   m_grants.end());
}

uint32_t GrantBook::Add(Connection connection, std::string folder, std::string name,
                        const UI::FileStatus& folder_identity, const UI::FileStatus& file_identity)
{
    if (!IsOpen(connection) || Count(connection) >= MaxGrantsPerConnection || m_next_grant == 0)
    {
        return 0;
    }
    Entry entry;
    entry.connection = connection;
    entry.grant.number = m_next_grant++;
    entry.grant.folder = std::move(folder);
    entry.grant.name = std::move(name);
    entry.grant.folder_identity = folder_identity;
    entry.grant.file_identity = file_identity;
    m_grants.push_back(std::move(entry));
    return m_grants.back().grant.number;
}

const Grant* GrantBook::Find(Connection connection, uint32_t number) const
{
    for (const Entry& entry : m_grants)
    {
        if (entry.connection == connection && entry.grant.number == number && number != 0)
        {
            return &entry.grant;
        }
    }
    return nullptr;
}

size_t GrantBook::Count(Connection connection) const
{
    return static_cast<size_t>(std::count_if(m_grants.begin(), m_grants.end(),
                                             [connection](const Entry& entry)
                                             { return entry.connection == connection; }));
}

bool GrantBook::IsOpen(Connection connection) const
{
    return std::find(m_open.begin(), m_open.end(), connection) != m_open.end();
}

PeerVerdict CheckListener(int result, const User::PeerCredentials& credentials, size_t size,
                          uint32_t uid)
{
    if (result != 0 || size < sizeof(credentials))
    {
        return PeerVerdict::Unreadable;
    }
    if (Untrusted(credentials))
    {
        return PeerVerdict::Untrusted;
    }
    if ((credentials.rights & User::RightService) == 0)
    {
        return PeerVerdict::NoService;
    }
    if (credentials.user != uid || credentials.real_user != uid)
    {
        return PeerVerdict::WrongUser;
    }
    if ((credentials.flags & User::CredentialConfined) != 0)
    {
        return PeerVerdict::HasView;
    }
    return PeerVerdict::Accepted;
}

PeerVerdict CheckApp(int result, const User::PeerCredentials& credentials, size_t size,
                     uint32_t uid)
{
    if (result != 0 || size < sizeof(credentials))
    {
        return PeerVerdict::Unreadable;
    }
    if (Untrusted(credentials))
    {
        return PeerVerdict::Untrusted;
    }
    if (credentials.real_user != uid)
    {
        return PeerVerdict::WrongUser;
    }
    if ((credentials.flags & User::CredentialConfined) == 0)
    {
        return PeerVerdict::NoView;
    }
    return PeerVerdict::Accepted;
}

} // namespace FeatherOS::Desktop::Portal
