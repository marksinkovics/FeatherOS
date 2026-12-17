#include "document.h"
#include "error_text.h"

#include <algorithm>
#include <utility>

namespace FeatherOS::UI
{

namespace
{

constexpr uint32_t NewFileMode = 0644;
constexpr uint32_t PermissionMask = 0777;
constexpr size_t ReadChunk = 8192;
constexpr size_t DocumentClaimBytes = 255;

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
    : m_files(files), m_path(std::move(path)), m_name(BaseName(m_path), 255), m_new(is_new),
      m_held(false)
{
}

Document::Document(DocumentFiles& files, const std::string& name, std::string content, Error error)
    : m_files(files), m_name(name, 255), m_new(false), m_held(true), m_content(std::move(content)),
      m_content_error(error)
{
}

Document::Document(DocumentFiles& files, const std::string& name, std::string content, Error error,
                   bool is_new, std::shared_ptr<DocumentGrant> grant)
    : m_files(files), m_name(name, 255), m_new(is_new), m_held(true), m_content(std::move(content)),
      m_content_error(error), m_grant(std::move(grant))
{
}

bool Document::ReadOnly() const
{
    return m_held && m_grant == nullptr;
}

const Text::Foreign& Document::Name() const
{
    return m_name;
}

bool Document::SameFile(const Document& other) const
{
    if (m_held || other.m_held)
    {
        return false;
    }
    FileStatus mine;
    FileStatus theirs;
    if (m_files.Stat(m_path, true, &mine) == FileError::None &&
        other.m_files.Stat(other.m_path, true, &theirs) == FileError::None && mine.node != 0)
    {
        return mine.volume == theirs.volume && mine.node == theirs.node;
    }
    return m_path == other.m_path;
}

bool Document::IsNew() const
{
    return m_new;
}

namespace
{

Document::Error ReadHandle(DocumentFiles& files, DocumentFiles::Handle handle, size_t limit,
                           std::string* bytes)
{
    Document::Error result = Document::Error::None;
    char buffer[ReadChunk];
    for (;;)
    {
        // One byte past the limit shows that the file is longer, whatever its size said.
        const size_t room = limit - bytes->size();
        const size_t want = room >= ReadChunk ? ReadChunk : room + 1;
        size_t got = 0;
        const FileError error = files.Read(handle, buffer, want, &got);
        if (error != FileError::None)
        {
            result = ToDocumentError(error);
            break;
        }
        if (got > want)
        {
            result = Document::Error::Damaged;
            break;
        }
        if (got == 0)
        {
            break;
        }
        bytes->append(buffer, got);
        if (bytes->size() > limit)
        {
            result = Document::Error::TooLarge;
            break;
        }
    }
    if (result != Document::Error::None)
    {
        bytes->clear();
    }
    return result;
}

} // namespace

Document::Error Document::Read(std::string* bytes, size_t limit) const
{
    bytes->clear();
    if (m_held)
    {
        if (m_content_error != Error::None || m_content.size() > limit)
        {
            return m_content_error != Error::None ? m_content_error : Error::TooLarge;
        }
        *bytes = m_content;
        return Error::None;
    }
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
    const Error result = ReadHandle(m_files, handle, limit, bytes);
    m_files.Close(handle);
    return result;
}

std::unique_ptr<Document> DocumentFactory::FromDescriptor(DocumentFiles& files, int descriptor,
                                                          std::string path, size_t limit)
{
    DocumentFiles::Handle handle = 0;
    FileStatus held;
    if (files.Adopt(descriptor, &handle, &held) != FileError::None)
    {
        return nullptr;
    }
    if (held.kind != FileKind::File)
    {
        files.Close(handle);
        return nullptr;
    }
    FileStatus named;
    const bool agrees = held.node != 0 && path.size() <= DocumentClaimBytes &&
                        files.Stat(path, true, &named) == FileError::None &&
                        named.kind == FileKind::File && named.node == held.node &&
                        named.volume == held.volume;
    if (agrees)
    {
        files.Close(handle);
        return FromPath(files, std::move(path), false);
    }
    const std::string_view base = path.size() <= DocumentClaimBytes ? BaseName(path) : "";
    return FromHandle(files, handle, std::string(base), limit);
}

std::unique_ptr<Document> DocumentFactory::FromHeld(DocumentFiles& files, int descriptor,
                                                    const std::string& name, size_t limit)
{
    DocumentFiles::Handle handle = 0;
    FileStatus held;
    if (files.Adopt(descriptor, &handle, &held) != FileError::None)
    {
        return nullptr;
    }
    if (held.kind != FileKind::File)
    {
        files.Close(handle);
        return nullptr;
    }
    return FromHandle(files, handle, name, limit);
}

std::unique_ptr<Document> DocumentFactory::FromHandle(DocumentFiles& files,
                                                      DocumentFiles::Handle handle,
                                                      const std::string& name, size_t limit)
{
    std::string content;
    const Document::Error error = ReadHandle(files, handle, limit, &content);
    files.Close(handle);
    return std::unique_ptr<Document>(new Document(
        files, name.empty() ? std::string("Untitled") : name, std::move(content), error));
}

std::unique_ptr<Document> DocumentFactory::FromGrant(const std::string& name, std::string content,
                                                     Document::Error error, bool is_new,
                                                     std::shared_ptr<DocumentGrant> grant)
{
    return std::unique_ptr<Document>(new Document(SystemDocumentFiles(), name, std::move(content),
                                                  error, is_new, std::move(grant)));
}

Document::Error Document::Save(std::string_view bytes)
{
    if (m_grant != nullptr)
    {
        const Error result = m_grant->Save(bytes);
        if (result == Error::None)
        {
            m_new = false;
            m_content_error = Error::None;
            m_content.assign(bytes);
        }
        return result;
    }
    if (m_held)
    {
        return Error::ReadOnly;
    }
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
    return error == Document::Error::None ? "Done"
                                          : DescribeError(KindOfDocumentError(error)).sentence;
}

} // namespace FeatherOS::UI
