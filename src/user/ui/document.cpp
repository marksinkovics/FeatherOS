#include "document.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::UI
{

namespace
{

constexpr uint32_t NewFileMode = 0644;
constexpr uint32_t PermissionMask = 0777;
constexpr size_t ReadChunk = 8192;

std::string_view BaseName(std::string_view path)
{
    const size_t slash = path.rfind('/');
    return slash == std::string_view::npos ? path : path.substr(slash + 1);
}

std::string JoinPath(const std::string& directory, std::string_view name)
{
    std::string path = directory;
    if (path.empty() || path.back() != '/')
    {
        path += '/';
    }
    path += name;
    return path;
}

struct Place
{
    // Every link resolved, so the temporary and the file share one folder.
    std::string directory;
    std::string name;
    bool exists = false;
    FileStatus status;
};

Document::Error Locate(DocumentFiles& files, const std::string& path, Place* place)
{
    const std::string_view base = BaseName(path);
    if (base.empty())
    {
        return Document::Error::NotAFile;
    }
    std::string real;
    FileError error = files.Resolve(path, &real);
    if (error == FileError::None)
    {
        error = files.Stat(real, false, &place->status);
        if (error != FileError::None)
        {
            return ToDocumentError(error);
        }
        if (place->status.kind != FileKind::File)
        {
            return Document::Error::NotAFile;
        }
        const size_t slash = real.rfind('/');
        if (slash == std::string::npos)
        {
            return Document::Error::Failed;
        }
        place->directory = slash == 0 ? "/" : real.substr(0, slash);
        place->name = real.substr(slash + 1);
        place->exists = true;
        return Document::Error::None;
    }
    if (error != FileError::NotFound && error != FileError::NotDirectory)
    {
        return ToDocumentError(error);
    }
    // Resolve fails for a dangling link too; saving would replace the link instead of making what
    // it names.
    FileStatus itself;
    const FileError link = files.Stat(path, false, &itself);
    if (link == FileError::None)
    {
        return Document::Error::NotAFile;
    }
    if (link != FileError::NotFound && link != FileError::NotDirectory)
    {
        return ToDocumentError(link);
    }
    const size_t slash = path.size() - base.size();
    const std::string folder = slash == 0 ? "." : path.substr(0, slash == 1 ? 1 : slash - 1);
    error = files.Resolve(folder, &place->directory);
    if (error != FileError::None)
    {
        return ToDocumentError(error);
    }
    FileStatus parent;
    error = files.Stat(place->directory, false, &parent);
    if (error != FileError::None)
    {
        return ToDocumentError(error);
    }
    if (parent.kind != FileKind::Directory)
    {
        return Document::Error::NotFound;
    }
    place->name = std::string(base);
    return Document::Error::None;
}

// ".NAME.PID.tmp"; a name another saver or a power cut left is never touched, so the next try
// adds a number.
std::string TempName(const std::string& name, uint32_t pid, int attempt)
{
    std::string temp = ".";
    temp += name.substr(0, DocumentTempNameBytes);
    temp += '.';
    temp += std::to_string(pid);
    if (attempt > 0)
    {
        temp += '.';
        temp += std::to_string(attempt);
    }
    temp += ".tmp";
    return temp;
}

FileError Fill(DocumentFiles& files, DocumentFiles::Handle handle, std::string_view bytes,
               uint32_t mode)
{
    size_t done = 0;
    while (done < bytes.size())
    {
        size_t written = 0;
        const FileError error =
            files.Write(handle, bytes.data() + done, bytes.size() - done, &written);
        if (error != FileError::None)
        {
            return error;
        }
        if (written == 0 || written > bytes.size() - done)
        {
            return FileError::Failed;
        }
        done += written;
    }
    FileError error = files.SetMode(handle, mode);
    if (error == FileError::NotSupported)
    {
        error = FileError::None;
    }
    if (error != FileError::None)
    {
        return error;
    }
    return files.Sync(handle);
}

} // namespace

Document::Error ToDocumentError(FileError error)
{
    switch (error)
    {
    case FileError::None:
        return Document::Error::None;
    case FileError::NotFound:
    case FileError::NotDirectory:
        return Document::Error::NotFound;
    case FileError::Denied:
        return Document::Error::NotPermitted;
    case FileError::IsDirectory:
        return Document::Error::NotAFile;
    case FileError::TooBig:
        return Document::Error::TooLarge;
    case FileError::NoSpace:
        return Document::Error::NoSpace;
    case FileError::ReadOnly:
        return Document::Error::ReadOnly;
    case FileError::Busy:
        return Document::Error::Busy;
    case FileError::Exists:
    case FileError::NotSupported:
    case FileError::Loop:
    case FileError::Failed:
        break;
    }
    return Document::Error::Failed;
}

Document::Document(DocumentFiles& files, std::string path, bool is_new)
    : m_files(files), m_path(std::move(path)), m_name(BaseName(m_path), 255), m_new(is_new)
{
}

const Text::Foreign& Document::Name() const
{
    return m_name;
}

bool Document::IsNew() const
{
    return m_new;
}

Document::Error Document::Read(std::string* bytes, size_t limit) const
{
    bytes->clear();
    FileStatus status;
    FileError error = m_files.Stat(m_path, true, &status);
    if (error != FileError::None)
    {
        return ToDocumentError(error);
    }
    if (status.kind != FileKind::File)
    {
        return Error::NotAFile;
    }
    if (status.size > limit)
    {
        return Error::TooLarge;
    }
    DocumentFiles::Handle handle = 0;
    error = m_files.OpenRead(m_path, &handle);
    if (error != FileError::None)
    {
        return ToDocumentError(error);
    }
    Error result = Error::None;
    char buffer[ReadChunk];
    for (;;)
    {
        // One byte past the limit shows that the file is longer, whatever its size said.
        const size_t room = limit - bytes->size();
        const size_t want = room >= ReadChunk ? ReadChunk : room + 1;
        size_t got = 0;
        error = m_files.Read(handle, buffer, want, &got);
        if (error != FileError::None)
        {
            result = ToDocumentError(error);
            break;
        }
        if (got > want)
        {
            result = Error::Damaged;
            break;
        }
        if (got == 0)
        {
            break;
        }
        bytes->append(buffer, got);
        if (bytes->size() > limit)
        {
            result = Error::TooLarge;
            break;
        }
    }
    m_files.Close(handle);
    if (result != Error::None)
    {
        bytes->clear();
    }
    return result;
}

Document::Error Document::Save(std::string_view bytes)
{
    Place place;
    Error error = Locate(m_files, m_path, &place);
    if (error != Error::None)
    {
        return error;
    }
    // The new file would belong to the saver.
    if (place.exists && place.status.owner != m_files.CurrentUser())
    {
        return Error::NotPermitted;
    }
    const uint32_t mode = place.exists ? place.status.mode & PermissionMask : NewFileMode;

    const std::string target = JoinPath(place.directory, place.name);
    std::string temp;
    DocumentFiles::Handle handle = 0;
    FileError made = FileError::Exists;
    for (int attempt = 0; attempt < DocumentTempTries && made == FileError::Exists; ++attempt)
    {
        temp = JoinPath(place.directory, TempName(place.name, m_files.ProcessId(), attempt));
        made = m_files.CreateTemp(temp, mode, &handle);
    }
    if (made != FileError::None)
    {
        return ToDocumentError(made);
    }

    FileError step = Fill(m_files, handle, bytes, mode);
    // Closing comes before anything else touches the file: a rename or unlink of an open file is
    // Busy.
    const FileError closed = m_files.Close(handle);
    error = ToDocumentError(step != FileError::None ? step : closed);
    if (error == Error::None)
    {
        FileStatus written;
        step = m_files.Stat(temp, false, &written);
        error = ToDocumentError(step);
        if (error == Error::None &&
            (written.kind != FileKind::File || written.size != bytes.size()))
        {
            error = Error::Damaged;
        }
    }
    if (error == Error::None)
    {
        error = ToDocumentError(m_files.Rename(temp, target));
    }
    if (error != Error::None)
    {
        m_files.Unlink(temp);
        return error;
    }
    m_new = false;
    return Error::None;
}

const char* DescribeDocumentError(Document::Error error)
{
    switch (error)
    {
    case Document::Error::None:
        return "Done.";
    case Document::Error::NotFound:
        return "The file or its folder is not there.";
    case Document::Error::NotPermitted:
        return "You are not allowed to do that to this file.";
    case Document::Error::NotAFile:
        return "This is not a file that can be replaced.";
    case Document::Error::TooLarge:
        return "The file is too large.";
    case Document::Error::NoSpace:
        return "The disk is full.";
    case Document::Error::ReadOnly:
        return "The disk is read-only.";
    case Document::Error::Busy:
        return "Another program has the file open. Try again later.";
    case Document::Error::Damaged:
        return "What was written does not match; the old file is unchanged.";
    case Document::Error::Failed:
        break;
    }
    return "The file could not be saved.";
}

} // namespace FeatherOS::UI
