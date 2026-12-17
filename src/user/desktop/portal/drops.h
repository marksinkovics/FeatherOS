#ifndef FEATHEROS_USER_DESKTOP_PORTAL_DROPS_H
#define FEATHEROS_USER_DESKTOP_PORTAL_DROPS_H

#include "user/desktop/portal/grants.h"
#include "user/syscall_abi.h"
#include "user/ui/portal_wire.h"

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Portal
{

// Files dropped on confined apps (docs/design/drag-and-drop.md 9, security-S8.md 8).
constexpr int64_t DropRecordMs = 5000;
// Longer than the compositor holds a delivery for an app that is still starting (60 s).
constexpr int64_t DeliveryRecordMs = 65000;
constexpr int64_t DropWaitMs = 2000;
constexpr size_t MaxDropRecords = 16;

struct DropRecord
{
    uint64_t process = 0;
    uint32_t drag = 0;
    uint64_t volume = 0;
    uint64_t node = 0;
    std::string path;
    int64_t at = 0;
};

// Normal and absolute: no empty, "." or ".." component, no trailing slash, no control character.
bool DropPathValid(std::string_view path);
// False for a grant `desktop` could not have sent: no process or drag, a reserved bit, a path
// without its NUL or not normal.
bool ReadDropGrant(const UI::PortalDropGrant& grant, int64_t now, DropRecord* record);

// The last component of the record's path, which names the file to the app that takes it.
std::string DropName(const DropRecord& record);

// The records from `desktop`. Each is taken once, by its own process, within DropRecordMs.
class DropBook
{
public:
    // A record of the same process and drag replaces the older one; past MaxDropRecords the oldest
    // goes.
    void Add(DropRecord record);
    bool Take(uint64_t process, uint32_t drag, int64_t now, DropRecord* record);
    void Expire(int64_t now);
    size_t Count() const;

private:
    std::vector<DropRecord> m_records;
};

enum class PeerRole : uint8_t
{
    None,
    App,
    Desktop,
};

// The connection's peer: `desktop` is the portal's parent with `Service` and no view (P7); an app
// as CheckApp says; anything else is closed.
PeerRole ClassifyPeer(int result, const User::PeerCredentials& credentials, size_t size,
                      uint32_t uid, uint64_t parent);
// What each peer may send; anything else closes its connection.
bool PeerMaySend(PeerRole role, UI::PortalOp op);

// Drag 0 is no drag, and marks a connection that waits for none: it must never start a wait.
bool ValidTakeDrop(const UI::PortalTakeDrop& take);

enum class DropVerdict : uint8_t
{
    Opened,
    Link,
    NotAFile,
    Changed,
    InLibrary,
    Failed,
};

// Opens the record's file read-only, never through a link at the last component, and hands it
// over only when the descriptor's node is the one the source listed and its real folder is not in
// `<home>/Library`.
DropVerdict OpenDropped(PickFiles& files, std::string_view home, const DropRecord& record,
                        int* descriptor, UI::FileError* error);

} // namespace FeatherOS::Desktop::Portal

#endif
