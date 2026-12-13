#ifndef FEATHEROS_USER_DESKTOP_SESSION_GRANT_STORE_H
#define FEATHEROS_USER_DESKTOP_SESSION_GRANT_STORE_H

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>

// Folder grants and Full Disk Access of confined apps (docs/design/folder-grants.md).
namespace FeatherOS::Desktop::Session
{

// Counted with the default Downloads (D3).
constexpr size_t MaxFolderGrants = 6;
constexpr size_t MaxGrantPathBytes = 223;
// docs/design/folder-grants.md D6.
constexpr char GrantDirectory[] = "/etc/grants";
constexpr char FullAccessRoots[2][7] = {"/home", "/media"};

enum class GrantKind : uint8_t
{
    Folder,
    FullAccess,
    NoDefault, // the app's default Downloads was removed
};

struct GrantRecord
{
    std::string app_id;
    GrantKind kind = GrantKind::Folder;
    bool changes = false; // "allow changes": rw, else r
    std::string path;     // Folder only
};

// What Settings (or, for FullAccessAsked and SetFullAccess read-only, the portal) asks.
enum class GrantChangeKind : uint32_t
{
    AddFolder = 1,
    RemoveFolder = 2,
    SetChanges = 3,
    SetFullAccess = 4,
    ClearFullAccess = 5,
    RemoveDefault = 6,
    FullAccessAsked = 7, // the portal's check before its dialog; changes nothing
};

struct GrantChangeResult
{
    bool done = false;
    // Something the app held was taken away: running instances must end (D9).
    bool narrows = false;
};

// A grant's folder: normal and absolute, at most MaxGrantPathBytes, strictly inside home or
// /media, never <home>/Library or inside it. home must be normal, absolute and not "/".
bool ValidGrantFolder(std::string_view path, std::string_view home);
bool ValidGrantAppId(std::string_view app_id);
// <home>/Downloads, or empty for a home that ValidGrantFolder refuses.
std::string DownloadsOf(std::string_view home);

struct GrantEntry
{
    std::string path;
    bool changes = false;
};

class GrantStore
{
public:
    // Lines "<id> folder r|rw <path>", "<id> full r|rw", "<id> nodefault". Returns how many lines
    // were malformed and skipped (also those over the per-app limit and repeats).
    size_t Parse(std::string_view text);
    std::string Format() const;
    const std::vector<GrantRecord>& Records() const;

    GrantChangeResult Change(GrantChangeKind kind, std::string_view app_id, std::string_view path,
                             bool changes, bool opens_files, std::string_view home);

    // The folders the app holds, the default Downloads first when it applies.
    std::vector<GrantEntry> FoldersOf(std::string_view app_id, bool opens_files,
                                      std::string_view home) const;
    // False when it has none; *changes says the level.
    bool FullAccessOf(std::string_view app_id, bool* changes) const;
    bool DefaultApplies(std::string_view app_id, bool opens_files) const;

private:
    GrantRecord* FindFolder(std::string_view app_id, std::string_view path);
    GrantRecord* FindKind(std::string_view app_id, GrantKind kind);
    const GrantRecord* FindKind(std::string_view app_id, GrantKind kind) const;
    size_t FolderCount(std::string_view app_id) const;

    std::vector<GrantRecord> m_records;
};

} // namespace FeatherOS::Desktop::Session

#endif
