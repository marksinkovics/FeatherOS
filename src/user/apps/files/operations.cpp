#include "user/apps/files/operations.h"

#include "user/apps/files/places.h"

namespace FeatherOS::FilesApp
{

namespace Trash = Desktop::Trash;

namespace
{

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
        return "That name is too long";
    case Failure::Exists:
        return "An item with that name already exists";
    case Failure::Changed:
        return "The folder has changed. Look again";
    case Failure::NotFound:
        return "That item is gone";
    case Failure::Protected:
        return "This place cannot be changed from here";
    case Failure::OtherVolume:
        return "This file cannot be moved to the Trash from here";
    case Failure::Busy:
        return "The item is in use";
    case Failure::NotSupported:
        return "This disk cannot do that";
    case Failure::TooMany:
        return "There are too many items with that name";
    case Failure::TrashBroken:
        return "The Trash is damaged";
    case Failure::NoOrigin:
        return "The place this item came from is not known";
    case Failure::Failed:
        return "That did not work";
    }
    return "That did not work";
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

} // namespace FeatherOS::FilesApp
