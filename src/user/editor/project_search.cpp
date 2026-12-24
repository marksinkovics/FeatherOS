#include "project_search.h"

#include <algorithm>
#include <string_view>

namespace FeatherOS::Editor
{

namespace
{

constexpr size_t BinaryProbe = 8192;
constexpr size_t LineTextLimit = 160;

bool Skipped(const std::string& name)
{
    return name == ".git" || name == "build";
}

} // namespace

ProjectSearch::ProjectSearch(ListDirFn list, ReadFn read_all)
    : m_list(std::move(list)), m_read(std::move(read_all))
{
}

void ProjectSearch::Start(const std::string& folder, const std::string& needle,
                          const SearchOptions& options)
{
    Cancel();
    m_hits.clear();
    m_scanned = 0;
    m_truncated = false;
    m_folder = folder;
    m_needle = needle;
    m_options = options;
    if (needle.empty() || folder.empty())
    {
        return;
    }
    m_folders.push_back(folder);
    m_active = true;
}

void ProjectSearch::Cancel()
{
    m_folders.clear();
    m_files.clear();
    m_active = false;
}

bool ProjectSearch::Step(size_t budget)
{
    while (m_active && budget > 0)
    {
        if (m_hits.size() >= HitLimit)
        {
            m_truncated = true;
            Cancel();
            break;
        }
        if (!m_files.empty())
        {
            const std::string path = m_files.front();
            m_files.pop_front();
            std::string text;
            ++m_scanned;
            if (m_read(path, &text) && text.size() <= FileLimit)
            {
                budget -= std::min(budget, text.size() + 1);
                Scan(path, text);
            }
            else
            {
                budget -= std::min<size_t>(budget, 1);
            }
        }
        else if (!m_folders.empty())
        {
            const std::string folder = m_folders.front();
            m_folders.pop_front();
            std::vector<DirEntry> entries;
            budget -= std::min<size_t>(budget, 1);
            if (!m_list(folder, &entries))
            {
                continue;
            }
            std::sort(entries.begin(), entries.end(),
                      [](const DirEntry& a, const DirEntry& b) { return a.name < b.name; });
            for (const DirEntry& entry : entries)
            {
                const std::string path = folder + (folder == "/" ? "" : "/") + entry.name;
                if (entry.directory)
                {
                    if (!Skipped(entry.name))
                    {
                        m_folders.push_back(path);
                    }
                }
                else
                {
                    m_files.push_back(path);
                }
            }
        }
        else
        {
            m_active = false;
        }
    }
    return m_active;
}

void ProjectSearch::Scan(const std::string& path, const std::string& text)
{
    const std::string_view head(text.data(), std::min(text.size(), BinaryProbe));
    if (head.find('\0') != std::string_view::npos)
    {
        return;
    }
    const std::vector<Match> found = FindAll(text, m_needle, m_options, HitsPerFile);
    size_t line = 1;
    size_t counted = 0;
    for (const Match& match : found)
    {
        for (; counted < match.offset; ++counted)
        {
            line += text[counted] == '\n' ? 1 : 0;
        }
        const size_t previous =
            match.offset == 0 ? std::string::npos : text.rfind('\n', match.offset - 1);
        const size_t begin = previous == std::string::npos ? 0 : previous + 1;
        size_t end = text.find('\n', match.offset);
        if (end == std::string::npos)
        {
            end = text.size();
        }
        std::string_view shown(text.data() + begin, end - begin);
        const size_t first = shown.find_first_not_of(" \t");
        if (first != std::string_view::npos)
        {
            shown.remove_prefix(first);
        }
        while (!shown.empty() && shown.back() == '\r')
        {
            shown.remove_suffix(1);
        }
        SearchHit hit;
        hit.path = path;
        hit.line = line;
        hit.column = match.offset - begin + 1;
        hit.text = std::string(shown.substr(0, LineTextLimit));
        m_hits.push_back(std::move(hit));
        if (m_hits.size() >= HitLimit)
        {
            return;
        }
    }
}

bool ProjectSearch::Active() const
{
    return m_active;
}

const std::vector<SearchHit>& ProjectSearch::Hits() const
{
    return m_hits;
}

size_t ProjectSearch::FilesScanned() const
{
    return m_scanned;
}

bool ProjectSearch::Truncated() const
{
    return m_truncated;
}

const std::string& ProjectSearch::Folder() const
{
    return m_folder;
}

const std::string& ProjectSearch::Needle() const
{
    return m_needle;
}

} // namespace FeatherOS::Editor
