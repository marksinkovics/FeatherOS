#ifndef FEATHEROS_USER_UI_DOCUMENT_H
#define FEATHEROS_USER_UI_DOCUMENT_H

#include "../text/foreign.h"

#include <stddef.h>
#include <stdint.h>

#include <memory>
#include <string>
#include <string_view>

namespace FeatherOS::UI
{

// A file the user chose (design 1.11, invariant I20). Nothing in the interface is a path:
// `RawPath` is the one way out, for Files and Terminal, and `document_path.cpp` the one file that
// knows what a document is made of (S8 replaces it with a descriptor).

constexpr size_t DocumentReadLimit = 4U << 20;
// A temporary is ".NAME.PID.tmp": a longer name is cut to this in it, so the longest file name
// (255) can be saved.
constexpr size_t DocumentTempNameBytes = 200;
constexpr int DocumentTempTries = 16;

enum class FileError : uint8_t
{
    None,
    NotFound,
    Exists,
    Denied,
    IsDirectory,
    NotDirectory,
    TooBig,
    NoSpace,
    ReadOnly,
    Busy,
    NotSupported,
    Loop,
    Failed,
};

enum class FileKind : uint8_t
{
    File,
    Directory,
    Link,
    Other,
};

struct FileStatus
{
    FileKind kind = FileKind::File;
    // The permission bits only (0777).
    uint32_t mode = 0;
    uint32_t owner = 0;
    uint64_t size = 0;
    // What names a node: equal on both for one node of one volume. 0 when the file system gives
    // none.
    uint64_t volume = 0;
    uint64_t node = 0;
};

// What a document and the directory lister need of the file system, one call each, so that a test
// can fail every one in turn. A handle is valid from the call that returns it to its Close.
class DocumentFiles
{
public:
    using Handle = int64_t;

    virtual ~DocumentFiles() = default;

    // Every link on the way followed; a name that does not exist is NotFound.
    virtual FileError Resolve(const std::string& path, std::string* real) = 0;
    // follow = false describes a link itself.
    virtual FileError Stat(const std::string& path, bool follow, FileStatus* status) = 0;

    virtual FileError OpenRead(const std::string& path, Handle* handle) = 0;
    // Takes a descriptor another process passed: it is closed whatever the result. The handle reads
    // from the start of the file.
    virtual FileError Adopt(int descriptor, Handle* handle, FileStatus* status) = 0;
    // At most count bytes; *got may be less (a short read), and 0 is the end.
    virtual FileError Read(Handle handle, char* buffer, size_t count, size_t* got) = 0;
    // A new file that no link or earlier file is at (Exists); mode is a request, which a file
    // system may ignore.
    virtual FileError CreateTemp(const std::string& path, uint32_t mode, Handle* handle) = 0;
    virtual FileError Write(Handle handle, const char* data, size_t count, size_t* written) = 0;
    // NotSupported where the file system keeps no modes (FAT16).
    virtual FileError SetMode(Handle handle, uint32_t mode) = 0;
    virtual FileError Sync(Handle handle) = 0;
    // A file that is open cannot be renamed or removed: close it first.
    virtual FileError Close(Handle handle) = 0;
    // The target of a rename that is a file is replaced, and is Busy while it is open.
    virtual FileError Rename(const std::string& from, const std::string& to) = 0;
    virtual FileError Unlink(const std::string& path) = 0;
    // One folder whose parent exists; Exists when something is there already.
    virtual FileError MakeDirectory(const std::string& path, uint32_t mode) = 0;

    virtual FileError OpenDirectory(const std::string& path, Handle* handle) = 0;
    // The next name, never "." or ".."; *end is true, and no name given, past the last one.
    virtual FileError ReadName(Handle handle, std::string* name, bool* end) = 0;
    virtual FileError CloseDirectory(Handle handle) = 0;

    virtual uint32_t ProcessId() = 0;
    // Until users exist (S6) every file and process is owner 0.
    virtual uint32_t CurrentUser() = 0;
};

DocumentFiles& SystemDocumentFiles();

class DocumentGrant;

class Document
{
public:
    enum class Error : uint8_t
    {
        None,
        NotFound,
        NotPermitted,
        NotAFile,
        TooLarge,
        NoSpace,
        ReadOnly,
        Busy,
        Damaged,
        Failed,
    };

    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;

    const Text::Foreign& Name() const;
    // Chosen by a save dialog and not saved yet.
    bool IsNew() const;
    // By node identity where the file system gives one, else by path. False for a held document.
    bool SameFile(const Document& other) const;
    // Made from a descriptor whose path does not name its file: it can be read, never saved (the
    // app offers Save As). A document the portal granted is saved through the grant (S8).
    bool ReadOnly() const;
    // *bytes is empty after a failure.
    Error Read(std::string* bytes, size_t limit = DocumentReadLimit) const;
    // I20: the whole old file or the whole new one is under the name, whichever step fails, with
    // the old file's permission bits (a new file's are 0644). Busy says a program holds the file
    // open; the caller tries again later.
    Error Save(std::string_view bytes);

private:
    friend class DocumentFactory;
    friend class RawPath;

    Document(DocumentFiles& files, std::string path, bool is_new);
    Document(DocumentFiles& files, const std::string& name, std::string content, Error error);
    Document(DocumentFiles& files, const std::string& name, std::string content, Error error,
             bool is_new, std::shared_ptr<DocumentGrant> grant);

    DocumentFiles& m_files;
    std::string m_path;
    Text::Foreign m_name;
    bool m_new;
    bool m_held;
    std::string m_content;
    Error m_content_error = Error::None;
    std::shared_ptr<DocumentGrant> m_grant;
};

// What a confined app saves through: the portal writes where the user chose (security-S8.md 1).
class DocumentGrant
{
public:
    virtual ~DocumentGrant() = default;
    virtual Document::Error Save(std::string_view bytes) = 0;
};

Document::Error ToDocumentError(FileError error);

// The dialogs' way to make a document; the path is what they chose.
class DocumentFactory
{
public:
    static std::unique_ptr<Document> FromPath(std::string path, bool is_new);
    static std::unique_ptr<Document> FromPath(DocumentFiles& files, std::string path, bool is_new);
    // A document another program handed over (M44 D3, I2): `path` is its claim. Path-backed, and
    // so saved in place, only when `path` and the descriptor name one node of one volume; else
    // the file's bytes (up to `limit`) are read now, the descriptor is closed, and the
    // document is read-only, named by the claim's last component. Null when the descriptor is not
    // a regular file.
    static std::unique_ptr<Document> FromDescriptor(int descriptor, std::string path,
                                                    size_t limit = DocumentReadLimit);
    static std::unique_ptr<Document> FromDescriptor(DocumentFiles& files, int descriptor,
                                                    std::string path,
                                                    size_t limit = DocumentReadLimit);
    // A descriptor with a name the sender gave and no path: always read now and read-only. Null
    // when the descriptor is not a regular file.
    static std::unique_ptr<Document> FromHeld(DocumentFiles& files, int descriptor,
                                              const std::string& name,
                                              size_t limit = DocumentReadLimit);
    static std::unique_ptr<Document> FromHeld(int descriptor, const std::string& name,
                                              size_t limit = DocumentReadLimit);
    // The bytes the portal's descriptor held (empty for a new file), saved through `grant`.
    static std::unique_ptr<Document> FromGrant(const std::string& name, std::string content,
                                               Document::Error error, bool is_new,
                                               std::shared_ptr<DocumentGrant> grant);

private:
    static std::unique_ptr<Document> FromHandle(DocumentFiles& files, DocumentFiles::Handle handle,
                                                const std::string& name, size_t limit);
};

class RawPath
{
public:
    static bool Of(const Document& document, std::string* path);
};

const char* DescribeDocumentError(Document::Error error);

} // namespace FeatherOS::UI

#endif
