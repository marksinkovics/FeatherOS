#ifndef FEATHEROS_USER_DESKTOP_TRASH_TRASH_H
#define FEATHEROS_USER_DESKTOP_TRASH_TRASH_H

#include <stddef.h>
#include <stdint.h>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Trash
{

// The trash of design 1.13: $HOME/.trash/files holds the items and $HOME/.trash/info one NAME.info
// per item, "path=<percent-encoded origin>" and "date=<text>". The library is pure over Files,
// whose every call can fail; I21 holds whichever call does: an item is at its old place or in
// the trash with its origin, Empty works only below the trash's two folders and follows no link,
// and Put Back overwrites nothing.

constexpr size_t MaxListEntries = 512;
// Directory entries read from one folder in one call; Empty reads the first entry again and again,
// so a longer folder is no obstacle to it.
constexpr size_t MaxListedNames = 4096;
constexpr size_t MaxInfoBytes = 4096;
constexpr size_t MaxPathBytes = 1023;
constexpr size_t MaxNameBytes = 255;
// The longest trashed name: ".info" and a number are added to it.
constexpr size_t MaxItemNameBytes = 240;
constexpr size_t MaxDepth = 64;
constexpr size_t MaxDate = 32;
constexpr size_t MaxFailures = 64;
constexpr int MaxNameTries = 999;
constexpr int MaxRestoreTries = 99;

enum class Error : uint8_t
{
    None,
    NotFound,
    Exists,
    CrossDevice,
    // EPERM and its like: the file system holds no such thing (hard links on FAT16 and tmpfs).
    NotSupported,
    Busy,
    NotEmpty,
    // EFBIG, or a read that passed its limit.
    TooBig,
    Other,
    // EACCES from the kernel's access check: SystemFiles says so for a listing only, HostFiles for
    // any call.
    Denied,
    NoSpace,
    ReadOnly,
    // EIO, ENXIO and ENODEV: the drive failed or is gone.
    Io,
    // ENAMETOOLONG, EILSEQ and EINVAL: the volume cannot hold this name.
    NameRefused,
};

enum class NodeKind : uint8_t
{
    File,
    Directory,
    Link,
    Other,
};

class Files
{
public:
    virtual ~Files() = default;

    // follow = false describes a link itself (lstat).
    virtual Error Stat(const std::string& path, bool follow, NodeKind* kind) = 0;
    // Exists says the name is taken, whatever it is.
    virtual Error MakeDirectory(const std::string& path) = 0;
    // Makes a new file and writes all of contents; a name taken is Exists. A failure leaves
    // nothing of the call's own behind.
    virtual Error CreateFile(const std::string& path, const std::string& contents) = 0;
    // TooBig when the file is longer than limit.
    virtual Error ReadFile(const std::string& path, size_t limit, std::string* contents) = 0;
    // Neither name is followed. Never replaces: a name taken, whatever it is, is Exists.
    virtual Error Rename(const std::string& from, const std::string& to) = 0;
    // Cannot overwrite: a taken name is Exists.
    virtual Error Link(const std::string& from, const std::string& to) = 0;
    // A link is removed itself.
    virtual Error Unlink(const std::string& path) = 0;
    virtual Error RemoveDirectory(const std::string& path) = 0;
    // Calls visit with each name until it returns false; a link to a folder is followed.
    virtual Error ListDirectory(const std::string& path,
                                const std::function<bool(const std::string&)>& visit) = 0;
    virtual Error IsMountPoint(const std::string& path, bool* mounted) = 0;
};

enum class Status : uint8_t
{
    Done,
    BadHome,
    // Not absolute and normal, or with a NUL.
    BadPath,
    // The root, a place above or inside the trash, /system, /proc, /dev or a mount point.
    Refused,
    NotFound,
    NameTooLong,
    CrossDevice,
    Busy,
    // A folder of the trash is missing, a link or not a folder.
    BadLayout,
    BadName,
    // Restore: no info file, an unreadable one, an origin that is not allowed, no item.
    NoInfo,
    BadInfo,
    BadOrigin,
    NoItem,
    TooMany,
    TooDeep,
    Failed,
    Cancelled,
};

struct Result
{
    Status status = Status::Done;
    Error error = Error::None;

    bool Ok() const;
};

// A sentence for the program's message, no path in it.
const char* Describe(Status status);

// Every byte but letters, digits and "-._~/" becomes %XX with capital hex digits, so a newline in
// a name cannot add a line to an info file.
std::string EncodePath(std::string_view path);
// False for a % not followed by two hex digits, a raw control byte or a NUL.
bool DecodePath(std::string_view text, std::string* path);

std::string FormatInfo(std::string_view origin, std::string_view date);
struct Info
{
    bool has_path = false;
    // Decoded and not checked; has_path is false when it did not decode.
    std::string origin;
    std::string date;
};
Info ParseInfo(std::string_view text);

// Absolute, no empty, "." or ".." component, no trailing slash, no NUL, at most 1023 bytes and
// 255 a component.
bool NormalAbsolutePath(std::string_view path);
bool ValidItemName(std::string_view name);

struct Entry
{
    std::string name;
    // Decoded; empty when the info is missing or damaged, or the place is not normal or refused
    // by name (a mount point is found out by Restore).
    std::string origin;
    std::string date;
    bool has_item = false;
    bool has_info = false;
    NodeKind kind = NodeKind::File;
};

struct EmptyReport
{
    size_t removed = 0;
    size_t failed = 0;
};

class Trash
{
public:
    Trash(Files& files, std::string home);

    // path is absolute and normal; date is the text kept in the info file. *name is the item's
    // name in the trash.
    Result Put(const std::string& path, std::string_view date, std::string* name);
    // *restored is the place the item went to.
    Result Restore(const std::string& name, std::string* restored);
    // At most limit entries (and 512), by name; the folders are read only as far as that needs.
    Result List(size_t limit, std::vector<Entry>* entries);
    // cancel is asked after each entry.
    Result Empty(const std::function<bool()>& cancel, EmptyReport* report);
    // Done for a path that may be changed: normal and not the root, above or inside the trash,
    // /system, /proc, /dev and, with_mounts, not a mount point.
    Result CheckPlace(const std::string& path, bool with_mounts);

private:
    // create makes the three folders; otherwise a missing one is reported as absent.
    Result Layout(bool create, bool* items_present, bool* infos_present);
    Result RemoveTree(const std::string& path);
    Result Move(const std::string& item, NodeKind kind, const std::string& target,
                std::string* placed);
    enum class Parents : uint8_t
    {
        Ready,
        Impossible,
        Failed,
    };
    Parents MakeParents(const std::string& directory);

    Files& m_files;
    std::string m_home;
    std::string m_trash;
    std::string m_items;
    std::string m_infos;
};

} // namespace FeatherOS::Desktop::Trash

#endif
