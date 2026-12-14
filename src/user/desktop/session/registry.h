#ifndef FEATHEROS_USER_DESKTOP_SESSION_REGISTRY_H
#define FEATHEROS_USER_DESKTOP_SESSION_REGISTRY_H

#include "user/syscall_abi.h"

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::Desktop::Session
{

// The app registry (design 1.1): /system/apps/<id>.app, one app per file, `key=value` lines,
// UTF-8, `#` starts a comment line. The files are input from outside the program, so every size
// is checked before it is used and a file that breaks a rule is skipped whole.
constexpr size_t MaxRegistryEntries = 128;
constexpr size_t MaxEntryBytes = 4096;
constexpr size_t MaxEntryLineBytes = 512;
constexpr size_t MaxEntryLines = 64;
// The names read from the folder, of which the first 128 that parse are kept.
constexpr size_t MaxListedNames = 1024;

constexpr size_t MaxIdLength = 31;
constexpr size_t MaxNameBytes = 47;
constexpr size_t MaxShortBytes = 23;
constexpr size_t MaxDescriptionBytes = 95;
constexpr size_t MaxKeywordsBytes = 95;
constexpr size_t MaxCommandBytes = 255;
constexpr size_t MaxCommandWords = 16;
constexpr size_t MaxViewBytes = 255;
// An entry's `view=` adds to libc's four devices, `/system`, the app's own folder and the hide of
// `~/Library`, which leave room for 9 of the 16 entries a view may have (S4 1.10, folder-grants.md
// 4); grants take from the same room.
constexpr size_t MaxViewEntries = User::MaximumViewEntries - 4 - 3;

constexpr uint32_t DefaultColor = 0x555D68;

enum class Category : uint8_t
{
    System,
    Accessories,
    Games,
    Settings,
};

// AppEntry::flags
constexpr uint32_t AppSingle = 1;
constexpr uint32_t AppHidden = 2;
// Needs the console's screen; not started under the desktop before M44 F1.
constexpr uint32_t AppFullScreen = 4;
// It opens files: a confined one holds ~/Downloads read-only by default (folder-grants.md D4).
constexpr uint32_t AppOpensFiles = 8;
// Takes a running app's documents and notes (docs/design/open-running.md).
constexpr uint32_t AppDeliver = 16;

struct AppEntry
{
    std::string id;
    std::string name;
    std::string short_name;
    std::string description;
    std::string keywords;
    std::string command;           // an absolute path and arguments
    std::string view;              // security.md 4.6's grammar, added to the confined defaults
    uint32_t glyph = 0;            // a wire glyph number (Wire::GlyphByName)
    uint32_t color = DefaultColor; // 0xRRGGBB
    Category category = Category::Accessories;
    uint32_t flags = 0;
    uint32_t role = 0; // 0, RoleSettings, RoleTasks or RoleCapture
    uint64_t rights = User::RightsAll;
    // `confined=yes`, or any `view=`: the app gets a view even when its own part is empty (S8).
    bool confined = false;
};

// An id is a file name with no path in it.
bool ValidAppId(std::string_view id);

// A command's program path: absolute, no empty, `.` or `..` component, no trailing slash. Shared
// with the launch plan, which checks an entry again.
bool NormalAbsolutePath(std::string_view path);

// The reason in *error is the program's own words, never a byte of the file.
bool ParseAppEntry(std::string_view id, std::string_view text, AppEntry* entry, std::string* error);

// The folder's files, from outside: a directory on the system, a map in a test.
class FileSource
{
public:
    virtual ~FileSource() = default;

    // At most `limit` names.
    virtual bool List(std::vector<std::string>* names, size_t limit) = 0;
    // One byte past the limit is read so that a file that is too long can be told.
    virtual bool Read(const std::string& name, std::string* bytes, size_t limit) = 0;
};

class Registry
{
public:
    // The first 128 files by name that parse count, not the first 128 names: broken files cannot
    // push good ones out.
    void Load(FileSource& source);

    const std::vector<AppEntry>& Entries() const;
    const AppEntry* Find(std::string_view id) const;
    const std::vector<std::string>& Problems() const;

private:
    std::vector<AppEntry> m_entries;
    std::vector<std::string> m_problems;
};

// A launched app that no list of running apps names while it has no window.
bool ListedOnlyWithWindows(const Registry& registry, std::string_view id);

} // namespace FeatherOS::Desktop::Session

#endif
