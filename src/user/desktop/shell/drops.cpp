#include "user/desktop/shell/drops.h"

#include "user/apps/files/open_with.h"
#include "user/apps/files/operations.h"
#include "user/desktop/portal/grants.h"

#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

std::string LastName(const std::string& path)
{
    return path.substr(path.rfind('/') + 1);
}

std::string_view DocumentApp(FilesApp::OpenKind kind)
{
    switch (kind)
    {
    case FilesApp::OpenKind::Text:
        return "notes";
    case FilesApp::OpenKind::Image:
        return "viewer";
    case FilesApp::OpenKind::None:
        break;
    }
    return {};
}

// As the portal does for a grant: the path as named and with its folder resolved.
bool InHomeLibrary(std::string_view home, const std::string& path)
{
    const std::string folder = path.substr(0, path.rfind('/'));
    char* real = realpath(folder.empty() ? "/" : folder.c_str(), nullptr);
    if (real == nullptr)
    {
        return true;
    }
    const std::string resolved = std::string(real) + "/" + LastName(path);
    free(real);
    return Portal::InLibrary(home, path) || Portal::InLibrary(home, resolved);
}

DocumentDrop OpenDocument(const UI::FileListEntry& entry, std::string_view app,
                          std::string_view confined_home, int* opened)
{
    if (!confined_home.empty() && InHomeLibrary(confined_home, entry.path))
    {
        return DocumentDrop::Unreadable;
    }
    // Non-blocking: the path may have become a FIFO since the drag started.
    const int descriptor = open(entry.path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (descriptor < 0)
    {
        return UI::FileStillThere(entry) ? DocumentDrop::Unreadable : DocumentDrop::Changed;
    }
    struct stat status = {};
    DocumentDrop result = DocumentDrop::Ready;
    if (fstat(descriptor, &status) != 0 || static_cast<uint64_t>(status.st_dev) != entry.volume ||
        static_cast<uint64_t>(status.st_ino) != entry.node)
    {
        result = DocumentDrop::Changed;
    }
    else if (!S_ISREG(status.st_mode))
    {
        result = DocumentDrop::NotTaken;
    }
    else
    {
        char head[FilesApp::HeadBytes];
        // The app gets this descriptor, so it is left at the start.
        const ssize_t got = read(descriptor, head, sizeof(head));
        if (got < 0 || lseek(descriptor, 0, SEEK_SET) != 0)
        {
            result = DocumentDrop::Unreadable;
        }
        else if (DocumentApp(FilesApp::Classify(LastName(entry.path),
                                                {head, static_cast<size_t>(got)})) != app)
        {
            result = DocumentDrop::NotTaken;
        }
    }
    if (result != DocumentDrop::Ready)
    {
        close(descriptor);
        return result;
    }
    *opened = descriptor;
    return result;
}

} // namespace

DocumentDrop OpenDocuments(const std::vector<UI::FileListEntry>& entries, std::string_view app,
                           Session::LaunchWith* with, std::string* failed,
                           std::string_view confined_home)
{
    for (const UI::FileListEntry& entry : entries)
    {
        int descriptor = -1;
        const DocumentDrop result = OpenDocument(entry, app, confined_home, &descriptor);
        if (result != DocumentDrop::Ready)
        {
            CloseDocuments(*with);
            *failed = LastName(entry.path);
            return result;
        }
        with->documents.push_back({entry.path, descriptor});
    }
    return DocumentDrop::Ready;
}

void CloseDocuments(Session::LaunchWith& with)
{
    for (const Session::LaunchWithDocument& document : with.documents)
    {
        close(document.descriptor);
    }
    with.documents.clear();
}

FileDrop TrashDropped(Trash::Files& files, std::string_view home,
                      const std::vector<UI::FileListEntry>& entries, std::string_view date)
{
    Trash::Trash trash(files, std::string(home));
    FileDrop done;
    for (const UI::FileListEntry& entry : entries)
    {
        const char* reason = "It changed since the drag started";
        if (UI::FileStillThere(entry))
        {
            std::string name;
            const Trash::Result result = trash.Put(entry.path, date, &name);
            if (result.Ok())
            {
                ++done.moved;
                continue;
            }
            reason = Trash::Describe(result.status);
        }
        if (done.reason.empty())
        {
            done.failed = LastName(entry.path);
            done.reason = reason;
        }
    }
    return done;
}

FileDrop MoveDropped(FilesApp::OperationFiles& files, std::string_view home,
                     const std::vector<UI::FileListEntry>& entries)
{
    FilesApp::Operations operations(files, std::string(home));
    FileDrop done;
    for (const UI::FileListEntry& entry : entries)
    {
        const char* reason = "It changed since the drag started";
        const size_t slash = entry.path.rfind('/');
        FilesApp::Subject subject;
        if (slash != std::string::npos && UI::FileStillThere(entry) &&
            files.Lstat(entry.path, &subject.shown) == Trash::Error::None)
        {
            subject.folder = slash == 0 ? "/" : entry.path.substr(0, slash);
            subject.name = entry.path.substr(slash + 1);
            const FilesApp::OpResult result =
                operations.Move(subject, std::string(home), FilesApp::OnClash::KeepBoth);
            if (result.Ok())
            {
                ++done.moved;
                continue;
            }
            reason = FilesApp::Describe(result.failure);
        }
        if (done.reason.empty())
        {
            done.failed = LastName(entry.path);
            done.reason = reason;
        }
    }
    return done;
}

std::string HomeDropFailedText(std::string_view name, std::string_view reason)
{
    return "Could not move " + std::string(name) + " to Home\n" + std::string(reason);
}

std::optional<UI::DragData> FolderDrag(const std::string& path)
{
    struct stat status = {};
    if (lstat(path.c_str(), &status) != 0 || !S_ISDIR(status.st_mode))
    {
        return std::nullopt;
    }
    UI::DragData data;
    data.kind = Wire::ClipboardKind::Files;
    data.actions = Wire::DragCopy;
    data.bytes = UI::EncodeFileList(
        {{static_cast<uint64_t>(status.st_dev), static_cast<uint64_t>(status.st_ino), path}});
    if (data.bytes.empty())
    {
        return std::nullopt;
    }
    return data;
}

} // namespace FeatherOS::Desktop::Shell
