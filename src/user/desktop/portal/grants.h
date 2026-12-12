#ifndef FEATHEROS_USER_DESKTOP_PORTAL_GRANTS_H
#define FEATHEROS_USER_DESKTOP_PORTAL_GRANTS_H

#include "user/syscall_abi.h"
#include "user/ui/document.h"

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Portal
{

// The decisions of the portal (docs/design/security-S8.md), apart from the sockets and the dialog
// so that a host test can run each one. Nothing here takes a path from an app (P4): the paths are
// the ones the portal's own dialog listed.

constexpr size_t MaxGrantsPerConnection = 64;

// A save name is field text: no `/`, no NUL, not `.` or `..`, and no longer than the dialog's.
bool ValidSaveName(std::string_view name);
// The suggested name of a request; empty, so that the field starts empty, when it is not valid or
// the field has no NUL.
std::string SuggestedName(const char* field, size_t size);
bool SaveSizeAllowed(uint64_t bytes);

// The same volume and node, both given. A file system that gives none (0 and 0) proves nothing.
bool SameNode(const UI::FileStatus& listed, const UI::FileStatus& now);

// `<home>/Library` and everything below it, compared without regard to case. Give a resolved path.
bool InLibrary(std::string_view home, std::string_view path);
bool PlaceAllowed(std::string_view home, std::string_view place);
// Whether the dialog lists the entry `name` of `folder`.
bool ListedName(std::string_view home, std::string_view folder, std::string_view name);

// What the portal needs of the file system, one call each, so that a test can swap a node at
// any step.
class PickFiles
{
public:
    virtual ~PickFiles() = default;

    virtual UI::FileError Resolve(const std::string& path, std::string* real) = 0;
    // follow = false describes a link itself.
    virtual UI::FileError Stat(const std::string& path, bool follow, UI::FileStatus* status) = 0;
    // O_RDONLY | O_NOFOLLOW: a link at the last component is Loop.
    virtual UI::FileError OpenNoFollow(const std::string& path, int* descriptor) = 0;
    virtual UI::FileError StatDescriptor(int descriptor, UI::FileStatus* status) = 0;
    virtual void CloseDescriptor(int descriptor) = 0;
};

enum class PickVerdict : uint8_t
{
    Opened,
    Link,
    NotAFile,
    Changed,
    Failed,
};

// `listed` is what the dialog's listing said of `path`. The descriptor is returned only for
// Opened, and then it is the node listed (P2): the identity is taken from the descriptor after
// the open, not from the path before it. A link is never followed (P4, T32).
PickVerdict OpenPicked(PickFiles& files, const std::string& path, const UI::FileStatus& listed,
                       int* descriptor, UI::FileError* error);

struct Grant
{
    uint32_t number = 0;
    std::string folder; // physical, resolved when the user chose it
    std::string name;
    UI::FileStatus folder_identity;
    UI::FileStatus file_identity; // a save of an existing file; kind Other when new
};

// Where a save of a grant may go now: the folder is still the one the user chose, by name and by
// node, and not in `Library` (P1).
enum class FolderVerdict : uint8_t
{
    Same,
    Changed,
    Failed,
};
FolderVerdict CheckFolder(PickFiles& files, std::string_view home, const Grant& grant,
                          UI::FileError* error);

// The grants of every connection. A grant belongs to the connection that got it and ends with it
// (P5); numbers are never reused, so a number of an earlier connection finds nothing.
class GrantBook
{
public:
    using Connection = uint32_t;

    Connection Open();
    void Close(Connection connection);

    // 0 when the connection is not open or has MaxGrantsPerConnection already.
    uint32_t Add(Connection connection, std::string folder, std::string name,
                 const UI::FileStatus& folder_identity, const UI::FileStatus& file_identity);
    const Grant* Find(Connection connection, uint32_t number) const;
    size_t Count(Connection connection) const;

private:
    struct Entry
    {
        Connection connection;
        Grant grant;
    };

    bool IsOpen(Connection connection) const;

    std::vector<Connection> m_open;
    std::vector<Entry> m_grants;
    Connection m_next_connection = 1;
    uint32_t m_next_grant = 1;
};

enum class PeerVerdict : uint8_t
{
    Accepted,
    Unreadable,
    Untrusted,
    WrongUser,
    NoService,
    NoView,
    HasView,
};

// The app's check of the listener behind `feather-user-portal-<uid>`: it holds `Service`, has the
// app's uid and no view.
PeerVerdict CheckListener(int result, const User::PeerCredentials& credentials, size_t size,
                          uint32_t uid);
// The portal's check of an app: the same real uid and a view (an unconfined peer has no reason to
// ask).
PeerVerdict CheckApp(int result, const User::PeerCredentials& credentials, size_t size,
                     uint32_t uid);

} // namespace FeatherOS::Desktop::Portal

#endif
