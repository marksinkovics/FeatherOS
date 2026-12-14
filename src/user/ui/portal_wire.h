#ifndef FEATHEROS_USER_UI_PORTAL_WIRE_H
#define FEATHEROS_USER_UI_PORTAL_WIRE_H

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::UI
{

// `feather-user-portal-<uid>` (docs/design/security-S8.md 2): fixed-size records. No request
// carries a path; the portal opens only what the user chose in its own dialog.
constexpr size_t PortalTitleBytes = 128;
constexpr size_t PortalExtensionBytes = 128;
constexpr size_t PortalNameBytes = 256;

// One chunk of a save; a request or answer fits in one frame too.
constexpr size_t PortalChunkBytes = 4096;

enum class PortalOp : uint32_t
{
    Open = 1,
    SaveAs = 2,
    SaveBegin = 3,
    SaveChunk = 4,
    SaveEnd = 5,
    Answer = 6,
    // From `desktop` only (security-S8.md 8): a file dropped on an app's surface.
    DropGrant = 7,
    // From an app: the file of its drop number `drag`, answered by an Answer with one descriptor.
    TakeDrop = 8,
    // From an app: Full Disk Access for itself (docs/design/folder-grants.md D8). The Answer has
    // no grant: None when the user allowed it (read-only, from the next launch), Cancelled when
    // they did not, NotPermitted when `desktop` refused or another dialog was up.
    AskFullAccess = 9,
};

enum class PortalError : uint32_t
{
    None = 0,
    Cancelled = 1,
    NotPermitted = 2,
    NotFound = 3,
    TooLarge = 4,
    Changed = 5,
    Link = 6,
    Failed = 7,
};

// Every message is a header and `length` bytes of the op's record; a SaveChunk holds raw bytes and
// SaveEnd none. SaveBegin names the grant, and the bytes follow in chunks that add up to `bytes`.
struct PortalFrame
{
    uint32_t op; // a PortalOp
    uint32_t length;
};
static_assert(sizeof(PortalFrame) == 8);

struct PortalOpen
{
    char title[PortalTitleBytes];
    char extensions[PortalExtensionBytes];
};
static_assert(sizeof(PortalOpen) == 256 && offsetof(PortalOpen, title) == 0 &&
              offsetof(PortalOpen, extensions) == 128);

struct PortalSaveAs
{
    char title[PortalTitleBytes];
    char extensions[PortalExtensionBytes];
    char name[PortalNameBytes];
};
static_assert(sizeof(PortalSaveAs) == 512 && offsetof(PortalSaveAs, name) == 256);

struct PortalSaveBegin
{
    uint32_t grant;
    uint32_t bytes;
};
static_assert(sizeof(PortalSaveBegin) == 8);

// For an Open, one descriptor comes with it.
struct PortalAnswer
{
    uint32_t grant;
    uint32_t error; // a PortalError
    char name[PortalNameBytes];
};
static_assert(sizeof(PortalAnswer) == 264 && offsetof(PortalAnswer, name) == 8);

// The path fits a control frame of `desktop` (session/frame.h), NUL included.
constexpr size_t PortalDropPathBytes = 240;
// Set in the number of a grant for a delivery to a running app (docs/design/open-running.md), which
// never meets a compositor drag number.
constexpr uint32_t PortalDeliveryGrant = 0x80000000U;

struct PortalDropGrant
{
    uint64_t process;
    uint64_t volume;
    uint64_t node;
    uint32_t drag;
    uint32_t reserved; // 0
    char path[PortalDropPathBytes];
};
static_assert(sizeof(PortalDropGrant) == 272 && offsetof(PortalDropGrant, drag) == 24 &&
              offsetof(PortalDropGrant, path) == 32);

struct PortalTakeDrop
{
    uint32_t drag;
};
static_assert(sizeof(PortalTakeDrop) == 4);

// An app id of the registry, NUL-terminated (Desktop::Session::MaxIdLength).
constexpr size_t PortalAppIdBytes = 32;

struct PortalAskFullAccess
{
    char app_id[PortalAppIdBytes];
};
static_assert(sizeof(PortalAskFullAccess) == 32);

} // namespace FeatherOS::UI

#endif
