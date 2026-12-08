#include "directory_lister.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::UI
{

namespace
{

constexpr size_t MaxNameBytes = 255;

EntryKind KindOf(FileKind kind)
{
    switch (kind)
    {
    case FileKind::File:
        return EntryKind::File;
    case FileKind::Directory:
        return EntryKind::Directory;
    case FileKind::Link:
    case FileKind::Other:
        break;
    }
    return EntryKind::Other;
}

bool UsableName(const std::string& name)
{
    return !name.empty() && name.size() <= MaxNameBytes &&
           name.find_first_of(std::string("/\0", 2)) == std::string::npos;
}

} // namespace

DirectoryLister::DirectoryLister(DocumentFiles& files, std::string path)
    : m_files(files), m_path(std::move(path))
{
}

DirectoryLister::~DirectoryLister()
{
    Finish(m_state);
}

DirectoryLister::State DirectoryLister::GetState() const
{
    return m_state;
}

Document::Error DirectoryLister::Error() const
{
    return m_error;
}

bool DirectoryLister::More() const
{
    return m_more;
}

const std::vector<DirectoryEntry>& DirectoryLister::Entries() const
{
    return m_entries;
}

void DirectoryLister::Finish(State state)
{
    if (m_open)
    {
        m_files.CloseDirectory(m_handle);
        m_open = false;
    }
    m_state = state;
}

void DirectoryLister::Cancel()
{
    if (m_state == State::Reading)
    {
        Finish(State::Cancelled);
    }
}

void DirectoryLister::Add(const std::string& name)
{
    std::string path = m_path;
    if (path.empty() || path.back() != '/')
    {
        path += '/';
    }
    path += name;

    FileStatus status;
    FileError error = m_files.Stat(path, false, &status);
    if (error == FileError::NotFound)
    {
        return;
    }
    DirectoryEntry entry;
    entry.name = name;
    entry.display = Text::Foreign(name, MaxNameBytes);
    entry.hidden = name[0] == '.';
    if (error != FileError::None)
    {
        entry.kind = EntryKind::Other;
    }
    else if (status.kind == FileKind::Link)
    {
        entry.link = true;
        FileStatus target;
        error = m_files.Stat(path, true, &target);
        if (error == FileError::None)
        {
            entry.kind = KindOf(target.kind);
            entry.size = target.size;
        }
        else if (error == FileError::NotFound || error == FileError::NotDirectory ||
                 error == FileError::Loop)
        {
            entry.kind = EntryKind::BrokenLink;
        }
        else
        {
            entry.kind = EntryKind::Other;
        }
    }
    else
    {
        entry.kind = KindOf(status.kind);
        entry.size = status.size;
    }
    m_entries.push_back(std::move(entry));
}

DirectoryLister::State DirectoryLister::Step(size_t names)
{
    if (m_state != State::Reading)
    {
        return m_state;
    }
    names = std::clamp<size_t>(names, 1, DirectoryNamesPerStep);
    const size_t listed = m_entries.size();
    if (!m_open)
    {
        const FileError error = m_files.OpenDirectory(m_path, &m_handle);
        if (error != FileError::None)
        {
            m_error = error == FileError::NotDirectory ? Document::Error::NotAFile
                                                       : ToDocumentError(error);
            Finish(State::Failed);
            return m_state;
        }
        m_open = true;
    }
    for (size_t index = 0; index < names && m_state == State::Reading; ++index)
    {
        std::string name;
        bool end = false;
        const FileError error = m_files.ReadName(m_handle, &name, &end);
        if (error != FileError::None)
        {
            m_error = ToDocumentError(error);
            Finish(State::Failed);
            break;
        }
        if (end)
        {
            Finish(State::Done);
            break;
        }
        ++m_read;
        if (m_read > DirectoryNamesRead)
        {
            m_more = true;
            Finish(State::Done);
            break;
        }
        if (!UsableName(name))
        {
            continue;
        }
        if (m_entries.size() >= DirectoryListLimit)
        {
            m_more = true;
            Finish(State::Done);
            break;
        }
        Add(name);
    }
    // Only this step's entries are out of order: sorting all of them each step costs too much
    // for a long folder.
    const auto before = [](const DirectoryEntry& left, const DirectoryEntry& right)
    {
        const bool left_folder = left.kind == EntryKind::Directory;
        const bool right_folder = right.kind == EntryKind::Directory;
        if (left_folder != right_folder)
        {
            return left_folder;
        }
        return left.name.compare(right.name) < 0;
    };
    const auto added = m_entries.begin() + static_cast<std::ptrdiff_t>(listed);
    std::sort(added, m_entries.end(), before);
    std::inplace_merge(m_entries.begin(), added, m_entries.end(), before);
    return m_state;
}

} // namespace FeatherOS::UI
