#ifndef FEATHEROS_USER_UI_DIRECTORY_LISTER_H
#define FEATHEROS_USER_UI_DIRECTORY_LISTER_H

#include "document.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::UI
{

// The file dialogs' folder listing (design 1.11). The kernel counts a directory from entry 0 at
// every read, so a long folder costs the square of its length: at most 512 names are kept and the
// rest is "and more". One Step reads at most 64 names, so a timer can run it between frames.
constexpr size_t DirectoryListLimit = 512;
constexpr size_t DirectoryNamesPerStep = 64;
// Names read, kept or not, before the listing stops; a file system that lists the same
// unusable names forever ends here.
constexpr size_t DirectoryNamesRead = 1024;

enum class EntryKind : uint8_t
{
    File,
    Directory,
    Other,
    BrokenLink,
};

struct DirectoryEntry
{
    // The bytes the file system gave, for opening; display is what may be drawn.
    std::string name;
    Text::Foreign display;
    EntryKind kind = EntryKind::File;
    bool link = false;
    bool hidden = false;
    // Of the file, or of a link's target.
    uint64_t size = 0;
};

class DirectoryLister
{
public:
    enum class State : uint8_t
    {
        Reading,
        Done,
        Failed,
        Cancelled,
    };

    DirectoryLister(DocumentFiles& files, std::string path);
    ~DirectoryLister();
    DirectoryLister(const DirectoryLister&) = delete;
    DirectoryLister& operator=(const DirectoryLister&) = delete;

    State Step(size_t names = DirectoryNamesPerStep);
    // The next Step does nothing; what was read stays in Entries.
    void Cancel();

    State GetState() const;
    Document::Error Error() const;
    // Names were left out: the folder has more than DirectoryListLimit.
    bool More() const;
    // Folders first, then by bytes; hidden names (a leading dot) are in, marked.
    const std::vector<DirectoryEntry>& Entries() const;

private:
    void Add(const std::string& name);
    void Finish(State state);

    DocumentFiles& m_files;
    std::string m_path;
    DocumentFiles::Handle m_handle = 0;
    bool m_open = false;
    State m_state = State::Reading;
    Document::Error m_error = Document::Error::None;
    bool m_more = false;
    size_t m_read = 0;
    std::vector<DirectoryEntry> m_entries;
};

} // namespace FeatherOS::UI

#endif
