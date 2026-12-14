#include "user/apps/files/operations.h"

#include "user/ui/error_text.h"

#include "user/apps/files/copy.h"
#include "user/apps/files/places.h"
#include "user/apps/files/properties.h"

namespace FeatherOS::FilesApp
{

namespace Trash = Desktop::Trash;

namespace
{

constexpr size_t MaxDeleteSteps = size_t{1} << 20;

std::string Join(const std::string& folder, std::string_view name)
{
    std::string path = folder;
    if (path.empty() || path.back() != '/')
    {
        path += '/';
    }
    path += name;
    return path;
}

std::string Parent(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == 0 || slash == std::string::npos ? "/" : path.substr(0, slash);
}

bool SameOrUnder(const std::string& path, std::string_view place)
{
    return path == place ||
           (path.size() > place.size() && path.compare(0, place.size(), place) == 0 &&
            path[place.size()] == '/');
}

constexpr std::string_view StagePrefix = ".replacing-";
constexpr std::string_view AsidePrefix = ".replaced-";

Failure ValidName(std::string_view name)
{
    if (name.empty() || name == "." || name == ".." ||
        name.find_first_of(std::string_view("/\0", 2)) != std::string_view::npos)
    {
        return Failure::BadName;
    }
    return name.size() > Trash::MaxNameBytes ? Failure::NameTooLong : Failure::None;
}

Failure FromError(Trash::Error error)
{
    switch (error)
    {
    case Trash::Error::None:
        return Failure::None;
    case Trash::Error::NotFound:
        return Failure::Changed;
    case Trash::Error::Exists:
        return Failure::Exists;
    case Trash::Error::CrossDevice:
        return Failure::OtherVolume;
    case Trash::Error::NotSupported:
        return Failure::NotSupported;
    case Trash::Error::Busy:
        return Failure::Busy;
    default:
        return Failure::Failed;
    }
}

Failure FromResult(const Trash::Result& result)
{
    switch (result.status)
    {
    case Trash::Status::Done:
        return Failure::None;
    case Trash::Status::BadHome:
    case Trash::Status::BadLayout:
        return Failure::TrashBroken;
    case Trash::Status::BadPath:
    case Trash::Status::Refused:
        return Failure::Protected;
    case Trash::Status::BadName:
        return Failure::BadName;
    case Trash::Status::NotFound:
    case Trash::Status::NoItem:
        return Failure::NotFound;
    case Trash::Status::NameTooLong:
        return Failure::NameTooLong;
    case Trash::Status::CrossDevice:
        return Failure::OtherVolume;
    case Trash::Status::Busy:
        return Failure::Busy;
    case Trash::Status::NoInfo:
    case Trash::Status::BadInfo:
    case Trash::Status::BadOrigin:
        return Failure::NoOrigin;
    case Trash::Status::TooMany:
        return Failure::TooMany;
    case Trash::Status::Failed:
        return result.error == Trash::Error::NotSupported ? Failure::NotSupported : Failure::Failed;
    default:
        return Failure::Failed;
    }
}

Failure FromRemoval(Trash::Error error)
{
    switch (error)
    {
    case Trash::Error::Denied:
        return Failure::Denied;
    case Trash::Error::ReadOnly:
        return Failure::ReadOnly;
    case Trash::Error::Io:
        return Failure::DriveGone;
    default:
        return FromError(error);
    }
}

OpResult Fail(Failure failure)
{
    return OpResult{failure, {}};
}

} // namespace

const char* Describe(Failure failure)
{
    switch (failure)
    {
    case Failure::None:
        return "";
    case Failure::BadName:
        return "That name cannot be used";
    case Failure::NameTooLong:
        return UI::DescribeError(UI::ErrorKind::NameTooLong).sentence;
    case Failure::Exists:
        return "An item with that name already exists";
    case Failure::Changed:
        return "The folder has changed. Look again";
    case Failure::NotFound:
        return UI::DescribeError(UI::ErrorKind::NotFound).sentence;
    case Failure::Protected:
        return "This place cannot be changed from here";
    case Failure::OtherVolume:
        return "This file cannot be moved to the Trash from here";
    case Failure::Busy:
        return UI::DescribeError(UI::ErrorKind::Busy).sentence;
    case Failure::NotSupported:
        return "This disk cannot do that";
    case Failure::TooMany:
        return "There are too many items with that name";
    case Failure::TrashBroken:
        return "The Trash is damaged";
    case Failure::NoOrigin:
        return "The place this item came from is not known";
    case Failure::Failed:
        return UI::DescribeError(UI::ErrorKind::Failed).sentence;
    case Failure::NoSpace:
        return UI::DescribeError(UI::ErrorKind::NoSpace).sentence;
    case Failure::ReadOnly:
        return UI::DescribeError(UI::ErrorKind::ReadOnly).sentence;
    case Failure::DriveGone:
        return UI::DescribeError(UI::ErrorKind::InputOutput).sentence;
    case Failure::Denied:
        return UI::DescribeError(UI::ErrorKind::NotPermitted).sentence;
    case Failure::IntoItself:
        return "A folder cannot be copied into itself";
    case Failure::TooDeep:
        return "The folders are nested too deeply";
    case Failure::TooLarge:
        return "The file is too large for this disk";
    case Failure::NameNotAllowed:
        return "This disk cannot hold that name";
    case Failure::NoLinksHere:
        return "This disk cannot hold links";
    case Failure::Special:
        return "Only files, folders and links can be copied";
    case Failure::OtherDisk:
        return "Left out: it is on another volume";
    case Failure::NoMode:
        return "The mode of this item cannot be changed";
    case Failure::Cancelled:
        return "Cancelled";
    case Failure::Renamed:
        return "Copied under a new name";
    case Failure::KindMismatch:
        return "A folder and a file cannot replace each other";
    case Failure::LeftBehind:
        return "Replaced, but the old folder is still there, hidden";
    }
    return UI::DescribeError(UI::ErrorKind::Failed).sentence;
}

bool OpResult::Ok() const
{
    return failure == Failure::None;
}

Operations::Operations(OperationFiles& files, std::string home)
    : m_files(files), m_items(TrashFolder(home)), m_trash(files, std::move(home))
{
}

Failure Operations::Identity(const Subject& subject, const std::string& path)
{
    FileInfo now;
    const Trash::Error error = m_files.Lstat(path, &now);
    if (error == Trash::Error::NotFound)
    {
        return Failure::Changed;
    }
    if (error != Trash::Error::None)
    {
        return Failure::Failed;
    }
    if (now.node != subject.shown.node || now.volume != subject.shown.volume ||
        now.kind != subject.shown.kind)
    {
        return Failure::Changed;
    }
    return Failure::None;
}

Failure Operations::Folder(const std::string& folder, std::string* real)
{
    if (folder.empty() || folder.front() != '/')
    {
        return Failure::Protected;
    }
    const Trash::Error error = m_files.Resolve(folder, real);
    if (error == Trash::Error::None)
    {
        return Failure::None;
    }
    return error == Trash::Error::NotFound ? Failure::Changed : Failure::Failed;
}

Failure Operations::CheckSubject(const Subject& subject, std::string* path)
{
    Failure failure = ValidName(subject.name);
    if (failure != Failure::None)
    {
        return failure;
    }
    std::string real;
    failure = Folder(subject.folder, &real);
    if (failure != Failure::None)
    {
        return failure;
    }
    *path = Join(real, subject.name);
    const Trash::Result place = m_trash.CheckPlace(*path, true);
    if (!place.Ok())
    {
        return FromResult(place);
    }
    return Identity(subject, *path);
}

OpResult Operations::NewFolder(const std::string& shown)
{
    std::string folder;
    const Failure resolved = Folder(shown, &folder);
    if (resolved != Failure::None)
    {
        return Fail(resolved);
    }
    for (int number = 1; number <= MaxNewFolderTries; ++number)
    {
        std::string name(NewFolderName);
        if (number > 1)
        {
            name += " " + std::to_string(number);
        }
        const std::string path = Join(folder, name);
        const Trash::Result place = m_trash.CheckPlace(path, false);
        if (!place.Ok())
        {
            return Fail(FromResult(place));
        }
        const Trash::Error error = m_files.MakeDirectory(path);
        if (error == Trash::Error::None)
        {
            return OpResult{Failure::None, name};
        }
        if (error != Trash::Error::Exists)
        {
            return Fail(error == Trash::Error::NotFound ? Failure::Changed : FromError(error));
        }
    }
    return Fail(Failure::TooMany);
}

OpResult Operations::Rename(const Subject& subject, std::string_view new_name)
{
    Failure failure = ValidName(new_name);
    if (failure != Failure::None)
    {
        return Fail(failure);
    }
    std::string path;
    failure = CheckSubject(subject, &path);
    if (failure != Failure::None)
    {
        return Fail(failure);
    }
    if (new_name == subject.name)
    {
        return OpResult{Failure::None, subject.name};
    }
    const std::string target = Join(Parent(path), new_name);
    const Trash::Result place = m_trash.CheckPlace(target, false);
    if (!place.Ok())
    {
        return Fail(FromResult(place));
    }
    FileInfo taken;
    const Trash::Error looked = m_files.Lstat(target, &taken);
    if (looked == Trash::Error::None)
    {
        return Fail(Failure::Exists);
    }
    if (looked != Trash::Error::NotFound)
    {
        return Fail(Failure::Failed);
    }
    const Trash::Error error = m_files.Rename(path, target);
    if (error != Trash::Error::None)
    {
        return Fail(FromError(error));
    }
    return OpResult{Failure::None, std::string(new_name)};
}

OpResult Operations::DeleteNow(const Subject& subject)
{
    std::string path;
    const Failure checked = CheckSubject(subject, &path);
    if (checked != Failure::None)
    {
        return Fail(checked);
    }
    if (subject.shown.kind != Trash::NodeKind::Directory)
    {
        const Trash::Error error = m_files.Unlink(path);
        return error == Trash::Error::None ? OpResult{} : Fail(FromRemoval(error));
    }
    // Depth first, one entry at a time. Only what lstat calls a folder is listed, so a link is
    // removed and never followed, and a folder on another volume (a mount) is never entered.
    std::vector<std::string> stack{path};
    for (size_t step = 0; step < MaxDeleteSteps; ++step)
    {
        const std::string folder = stack.back();
        std::string child;
        bool found = false;
        Trash::Error error = m_files.ListDirectory(folder,
                                                   [&](const std::string& name)
                                                   {
                                                       if (name == "." || name == "..")
                                                       {
                                                           return true;
                                                       }
                                                       child = name;
                                                       found = true;
                                                       return false;
                                                   });
        if (error != Trash::Error::None)
        {
            return Fail(FromRemoval(error));
        }
        if (!found)
        {
            error = m_files.RemoveDirectory(folder);
            if (error != Trash::Error::None && error != Trash::Error::NotFound)
            {
                return Fail(error == Trash::Error::NotEmpty ? Failure::Busy : FromRemoval(error));
            }
            stack.pop_back();
            if (stack.empty())
            {
                return OpResult{};
            }
            continue;
        }
        if (ValidName(child) != Failure::None)
        {
            return Fail(Failure::Failed);
        }
        const std::string child_path = Join(folder, child);
        FileInfo info;
        error = m_files.Lstat(child_path, &info);
        if (error == Trash::Error::NotFound)
        {
            continue;
        }
        if (error != Trash::Error::None)
        {
            return Fail(FromRemoval(error));
        }
        if (info.kind == Trash::NodeKind::Directory)
        {
            if (stack.size() >= Trash::MaxDepth)
            {
                return Fail(Failure::TooDeep);
            }
            if (info.volume != subject.shown.volume)
            {
                return Fail(Failure::Protected);
            }
            stack.push_back(child_path);
            continue;
        }
        error = m_files.Unlink(child_path);
        if (error != Trash::Error::None && error != Trash::Error::NotFound)
        {
            return Fail(FromRemoval(error));
        }
    }
    return Fail(Failure::Failed);
}

OpResult Operations::SetMode(const Subject& subject, uint32_t permissions)
{
    if (subject.shown.kind != Trash::NodeKind::File &&
        subject.shown.kind != Trash::NodeKind::Directory)
    {
        return Fail(Failure::NoMode);
    }
    std::string path;
    const Failure checked = CheckSubject(subject, &path);
    if (checked != Failure::None)
    {
        return Fail(checked);
    }
    FileInfo now;
    const Trash::Error looked = m_files.Lstat(path, &now);
    if (looked != Trash::Error::None)
    {
        return Fail(looked == Trash::Error::NotFound ? Failure::Changed : Failure::Failed);
    }
    const uint32_t mode = (now.mode & 07777 & ~PermissionBits) | (permissions & PermissionBits);
    const Trash::Error error = m_files.SetMode(path, mode);
    return error == Trash::Error::None ? OpResult{} : Fail(FromRemoval(error));
}

OpResult Operations::MoveToTrash(const Subject& subject, std::string_view date)
{
    std::string path;
    const Failure failure = CheckSubject(subject, &path);
    if (failure != Failure::None)
    {
        return Fail(failure);
    }
    std::string item;
    const Trash::Result result = m_trash.Put(path, date, &item);
    if (!result.Ok())
    {
        return Fail(FromResult(result));
    }
    return OpResult{Failure::None, item};
}

OpResult Operations::PutBack(const Subject& subject)
{
    std::string folder;
    Failure failure = Folder(subject.folder, &folder);
    if (failure != Failure::None)
    {
        return Fail(failure);
    }
    if (folder != m_items)
    {
        return Fail(Failure::Protected);
    }
    failure = ValidName(subject.name);
    if (failure != Failure::None)
    {
        return Fail(failure);
    }
    failure = Identity(subject, Join(m_items, subject.name));
    if (failure != Failure::None)
    {
        return Fail(failure);
    }
    std::string restored;
    const Trash::Result result = m_trash.Restore(subject.name, &restored);
    if (!result.Ok())
    {
        return Fail(FromResult(result));
    }
    return OpResult{Failure::None, restored};
}

Failure Operations::Destination(const std::string& destination, std::string* real, FileInfo* info,
                                VolumeInfo* volume)
{
    const Failure resolved = Folder(destination, real);
    if (resolved != Failure::None)
    {
        return resolved;
    }
    Trash::Error error = m_files.Lstat(*real, info);
    if (error != Trash::Error::None)
    {
        return error == Trash::Error::NotFound ? Failure::Changed : Failure::Failed;
    }
    if (info->kind != Trash::NodeKind::Directory)
    {
        return Failure::Changed;
    }
    error = m_files.Volume(*real, volume);
    if (error != Trash::Error::None)
    {
        return error == Trash::Error::Io ? Failure::DriveGone : Failure::Failed;
    }
    return volume->read_only ? Failure::ReadOnly : Failure::None;
}

bool Operations::Inside(const std::string& folder, const std::string& source, const FileInfo& info)
{
    if (SameOrUnder(folder, source))
    {
        return true;
    }
    // The same folder reached by another path (a second mount of its volume).
    for (std::string prefix = folder;; prefix = Parent(prefix))
    {
        FileInfo above;
        if (m_files.Lstat(prefix, &above) != Trash::Error::None ||
            (above.node == info.node && above.volume == info.volume))
        {
            return true;
        }
        if (prefix == "/")
        {
            return false;
        }
    }
}

// Putting such a link in the target's place would destroy what it points at.
bool Operations::LinksTo(const std::string& link, const std::string& target)
{
    std::string from;
    std::string to;
    FileInfo source;
    FileInfo pointed;
    return m_files.Resolve(link, &from) == Trash::Error::None &&
           m_files.Resolve(target, &to) == Trash::Error::None &&
           m_files.Lstat(from, &source) == Trash::Error::None &&
           m_files.Lstat(to, &pointed) == Trash::Error::None && source.node == pointed.node &&
           source.volume == pointed.volume;
}

DropPlan Operations::PlanDrop(const Subject& subject, const std::string& destination, bool copy)
{
    DropPlan plan;
    std::string real;
    FileInfo folder;
    VolumeInfo volume;
    plan.failure = Destination(destination, &real, &folder, &volume);
    if (plan.failure != Failure::None)
    {
        return plan;
    }
    plan.copy = copy || folder.volume != subject.shown.volume;
    std::string path;
    if (!plan.copy)
    {
        plan.failure = CheckSubject(subject, &path);
    }
    else
    {
        // Reading from the trash or /system is fine; only a move takes the item out.
        std::string parent;
        plan.failure = ValidName(subject.name);
        if (plan.failure == Failure::None)
        {
            plan.failure = Folder(subject.folder, &parent);
        }
        if (plan.failure == Failure::None)
        {
            path = Join(parent, subject.name);
            plan.failure = SameOrUnder(path, "/proc") || SameOrUnder(path, "/dev")
                               ? Failure::Protected
                               : Identity(subject, path);
        }
    }
    if (plan.failure != Failure::None)
    {
        return plan;
    }
    const std::string target = Join(real, subject.name);
    const Trash::Result place = m_trash.CheckPlace(target, false);
    if (!place.Ok())
    {
        plan.failure = FromResult(place);
        return plan;
    }
    const bool directory = subject.shown.kind == Trash::NodeKind::Directory;
    if (directory && Inside(real, path, subject.shown))
    {
        plan.failure = Failure::IntoItself;
        return plan;
    }
    plan.same_folder = Parent(path) == real;
    if (plan.same_folder)
    {
        return plan;
    }
    const Trash::Error error = m_files.Lstat(target, &plan.present);
    if (error == Trash::Error::NotFound)
    {
        return plan;
    }
    if (error != Trash::Error::None)
    {
        plan.failure = Failure::Failed;
        return plan;
    }
    plan.taken = true;
    const bool present_directory = plan.present.kind == Trash::NodeKind::Directory;
    plan.replaceable =
        present_directory == directory &&
        !(plan.present.node == subject.shown.node && plan.present.volume == subject.shown.volume) &&
        !(present_directory && SameOrUnder(path, target)) &&
        !(subject.shown.kind == Trash::NodeKind::Link && LinksTo(path, target)) &&
        m_trash.CheckPlace(target, true).Ok();
    return plan;
}

OpResult Operations::Move(const Subject& subject, const std::string& destination, OnClash clash,
                          const FileInfo& seen)
{
    const DropPlan plan = PlanDrop(subject, destination, false);
    if (plan.failure != Failure::None)
    {
        return Fail(plan.failure);
    }
    if (plan.copy)
    {
        return Fail(Failure::OtherVolume);
    }
    if (plan.same_folder)
    {
        return OpResult{Failure::None, subject.name};
    }
    std::string path;
    std::string real;
    const Failure checked = CheckSubject(subject, &path);
    if (checked != Failure::None || Folder(destination, &real) != Failure::None)
    {
        return Fail(Failure::Changed);
    }
    if (clash == OnClash::Replace && plan.taken)
    {
        if (plan.present.node != seen.node || plan.present.volume != seen.volume ||
            plan.present.kind != seen.kind)
        {
            return Fail(Failure::Changed);
        }
        if (!plan.replaceable)
        {
            const bool mismatch = (seen.kind == Trash::NodeKind::Directory) !=
                                  (subject.shown.kind == Trash::NodeKind::Directory);
            return Fail(mismatch ? Failure::KindMismatch : Failure::Protected);
        }
        return Swap(path, real, subject.name, subject.shown.kind == Trash::NodeKind::Directory);
    }
    // Every rename below refuses a taken name, so a race can only fail.
    std::string name = subject.name;
    const bool file = subject.shown.kind != Trash::NodeKind::Directory;
    for (int number = 1; number <= MaxCopyNumber; ++number)
    {
        if (name.empty())
        {
            break;
        }
        const Trash::Error error = m_files.Rename(path, Join(real, name));
        if (error == Trash::Error::None)
        {
            return OpResult{Failure::None, name};
        }
        if (error != Trash::Error::Exists || clash != OnClash::KeepBoth)
        {
            return Fail(FromRemoval(error));
        }
        name = CopyName(subject.name, number, file, Trash::MaxNameBytes);
    }
    return Fail(Failure::TooMany);
}

OpResult Operations::Swap(const std::string& from, const std::string& destination,
                          const std::string& name, bool directory)
{
    const std::string target = Join(destination, name);
    if (!directory)
    {
        const Trash::Error error = m_files.Replace(from, target);
        return error == Trash::Error::None ? OpResult{Failure::None, name}
                                           : Fail(FromRemoval(error));
    }
    // A folder that is not empty cannot be renamed over: the old one steps aside, and goes only
    // once the new one has its name.
    std::string aside;
    Trash::Error error = Trash::Error::Exists;
    for (int number = 1; number <= MaxCopyNumber && error == Trash::Error::Exists; ++number)
    {
        aside = std::string(AsidePrefix) + std::to_string(number);
        error = m_files.Rename(target, Join(destination, aside));
    }
    if (error != Trash::Error::None)
    {
        return Fail(FromRemoval(error));
    }
    error = m_files.Rename(from, target);
    if (error != Trash::Error::None)
    {
        if (m_files.Rename(Join(destination, aside), target) != Trash::Error::None)
        {
            return OpResult{Failure::LeftBehind, aside};
        }
        return Fail(FromRemoval(error));
    }
    Subject old{destination, aside, {}};
    if (m_files.Lstat(Join(destination, aside), &old.shown) != Trash::Error::None ||
        !DeleteNow(old).Ok())
    {
        return OpResult{Failure::LeftBehind, aside};
    }
    return OpResult{Failure::None, name};
}

OpResult Operations::Stage(const std::string& destination)
{
    std::string real;
    FileInfo info;
    VolumeInfo volume;
    const Failure failure = Destination(destination, &real, &info, &volume);
    if (failure != Failure::None)
    {
        return Fail(failure);
    }
    for (int number = 1; number <= MaxCopyNumber; ++number)
    {
        const std::string path = Join(real, std::string(StagePrefix) + std::to_string(number));
        const Trash::Result place = m_trash.CheckPlace(path, false);
        if (!place.Ok())
        {
            return Fail(FromResult(place));
        }
        const Trash::Error error = m_files.MakeDirectory(path);
        if (error == Trash::Error::None)
        {
            return OpResult{Failure::None, path};
        }
        if (error != Trash::Error::Exists)
        {
            return Fail(FromRemoval(error));
        }
    }
    return Fail(Failure::TooMany);
}

OpResult Operations::CommitStaged(const std::string& stage, const std::string& name,
                                  const std::string& destination, const FileInfo& seen)
{
    std::string real;
    FileInfo folder;
    VolumeInfo volume;
    const Failure failure = Destination(destination, &real, &folder, &volume);
    if (failure != Failure::None)
    {
        return Fail(failure);
    }
    if (ValidName(name) != Failure::None)
    {
        return Fail(Failure::BadName);
    }
    const std::string from = Join(stage, name);
    const std::string target = Join(real, name);
    FileInfo staged;
    FileInfo present;
    if (m_files.Lstat(from, &staged) != Trash::Error::None ||
        m_files.Lstat(target, &present) != Trash::Error::None || present.node != seen.node ||
        present.volume != seen.volume || present.kind != seen.kind)
    {
        return Fail(Failure::Changed);
    }
    const bool directory = staged.kind == Trash::NodeKind::Directory;
    if (directory != (present.kind == Trash::NodeKind::Directory))
    {
        return Fail(Failure::KindMismatch);
    }
    if (staged.kind == Trash::NodeKind::Link && LinksTo(from, target))
    {
        return Fail(Failure::Protected);
    }
    const Trash::Result place = m_trash.CheckPlace(target, true);
    if (!place.Ok())
    {
        return Fail(FromResult(place));
    }
    const OpResult result = Swap(from, real, name, directory);
    if (result.failure == Failure::None || result.failure == Failure::LeftBehind)
    {
        // Fails, and the folder stays, only if something else was put in it.
        m_files.RemoveDirectory(stage);
        m_files.Sync();
    }
    return result;
}

OpResult Operations::DiscardStage(const std::string& stage)
{
    const size_t slash = stage.rfind('/');
    if (slash == std::string::npos ||
        stage.compare(slash + 1, StagePrefix.size(), StagePrefix) != 0)
    {
        return Fail(Failure::Protected);
    }
    Subject subject{Parent(stage), stage.substr(slash + 1), {}};
    if (m_files.Lstat(stage, &subject.shown) != Trash::Error::None)
    {
        return Fail(Failure::Changed);
    }
    return DeleteNow(subject);
}

Failure Operations::Copy(const std::vector<Subject>& items, const std::string& destination,
                         DirectorySource& lists, CopyAsk ask, CopyJob* job)
{
    if (items.empty())
    {
        return Failure::NotFound;
    }
    if (items.size() > MaxCopyItems)
    {
        return Failure::TooMany;
    }
    CopyRequest request;
    Failure failure = Folder(destination, &request.destination);
    if (failure != Failure::None)
    {
        return failure;
    }
    Trash::Error error = m_files.Lstat(request.destination, &request.destination_info);
    if (error != Trash::Error::None)
    {
        return error == Trash::Error::NotFound ? Failure::Changed : Failure::Failed;
    }
    if (request.destination_info.kind != Trash::NodeKind::Directory)
    {
        return Failure::Changed;
    }
    error = m_files.Volume(request.destination, &request.volume);
    if (error != Trash::Error::None)
    {
        return error == Trash::Error::Io ? Failure::DriveGone : Failure::Failed;
    }
    if (request.volume.read_only)
    {
        return Failure::ReadOnly;
    }

    std::vector<FileInfo> chain;
    for (const Subject& subject : items)
    {
        failure = ValidName(subject.name);
        if (failure != Failure::None)
        {
            return failure;
        }
        std::string folder;
        failure = Folder(subject.folder, &folder);
        if (failure != Failure::None)
        {
            return failure;
        }
        CopySource source;
        source.name = subject.name;
        source.path = Join(folder, subject.name);
        source.info = subject.shown;
        if (SameOrUnder(source.path, "/proc") || SameOrUnder(source.path, "/dev"))
        {
            return Failure::Protected;
        }
        failure = Identity(subject, source.path);
        if (failure != Failure::None)
        {
            return failure;
        }
        const Trash::Result place =
            m_trash.CheckPlace(Join(request.destination, subject.name), false);
        if (!place.Ok())
        {
            return FromResult(place);
        }
        if (subject.shown.kind == Trash::NodeKind::Directory)
        {
            if (SameOrUnder(request.destination, source.path))
            {
                return Failure::IntoItself;
            }
            if (chain.empty())
            {
                for (std::string prefix = request.destination;; prefix = Parent(prefix))
                {
                    FileInfo above;
                    error = m_files.Lstat(prefix, &above);
                    if (error != Trash::Error::None)
                    {
                        return Failure::Failed;
                    }
                    chain.push_back(above);
                    if (prefix == "/")
                    {
                        break;
                    }
                }
            }
            for (const FileInfo& above : chain)
            {
                if (above.node == subject.shown.node && above.volume == subject.shown.volume)
                {
                    return Failure::IntoItself;
                }
            }
        }
        bool repeated = false;
        for (const CopySource& known : request.items)
        {
            repeated = repeated || known.path == source.path;
        }
        if (!repeated)
        {
            request.items.push_back(std::move(source));
        }
    }
    job->Start(m_files, lists, std::move(request), std::move(ask));
    return Failure::None;
}

} // namespace FeatherOS::FilesApp
