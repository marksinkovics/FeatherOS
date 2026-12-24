#ifndef FEATHEROS_USER_EDITOR_PROJECT_SEARCH_H
#define FEATHEROS_USER_EDITOR_PROJECT_SEARCH_H

#include "builder.h"
#include "search.h"

#include <stddef.h>
#include <stdint.h>

#include <deque>
#include <functional>
#include <string>
#include <vector>

namespace FeatherOS::Editor
{

struct DirEntry
{
    std::string name;
    bool directory = false;
};

using ListDirFn = std::function<bool(const std::string& path, std::vector<DirEntry>* entries)>;

struct SearchHit
{
    std::string path;
    // 1-based; the column counts bytes.
    size_t line = 0;
    size_t column = 0;
    // The line, trimmed and cut.
    std::string text;
};

// A text search over a folder tree, done in slices so the caller can run it from a timer and keep
// its window responsive. `.git` and `build` folders, binary files (a NUL byte in the first 8 KiB)
// and files over 1 MiB are skipped.
class ProjectSearch
{
public:
    static constexpr size_t HitLimit = 1000;
    static constexpr size_t FileLimit = 1 << 20;
    static constexpr size_t HitsPerFile = 100;

    ProjectSearch(ListDirFn list, ReadFn read_all);

    void Start(const std::string& folder, const std::string& needle, const SearchOptions& options);
    void Cancel();
    // Scans files until about `budget` bytes were read; true while more is left.
    bool Step(size_t budget);

    bool Active() const;
    const std::vector<SearchHit>& Hits() const;
    size_t FilesScanned() const;
    bool Truncated() const;
    const std::string& Folder() const;
    const std::string& Needle() const;

private:
    void Scan(const std::string& path, const std::string& text);

    ListDirFn m_list;
    ReadFn m_read;
    std::string m_folder;
    std::string m_needle;
    SearchOptions m_options;
    std::deque<std::string> m_folders;
    std::deque<std::string> m_files;
    std::vector<SearchHit> m_hits;
    size_t m_scanned = 0;
    bool m_active = false;
    bool m_truncated = false;
};

} // namespace FeatherOS::Editor

#endif
