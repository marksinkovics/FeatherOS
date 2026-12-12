#include "user/desktop/trash/trash.h"

#include <algorithm>
#include <set>
#include <utility>

namespace FeatherOS::Desktop::Trash
{

namespace
{

constexpr std::string_view InfoSuffix = ".info";
constexpr std::string_view RestoredSuffix = " (restored)";
constexpr size_t MaxSteps = size_t{1} << 20;
constexpr const char HexDigits[] = "0123456789ABCDEF";

bool Unreserved(unsigned char byte)
{
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') ||
           (byte >= '0' && byte <= '9') || byte == '-' || byte == '.' || byte == '_' ||
           byte == '~' || byte == '/';
}

int HexValue(char digit)
{
    if (digit >= '0' && digit <= '9')
    {
        return digit - '0';
    }
    if (digit >= 'a' && digit <= 'f')
    {
        return digit - 'a' + 10;
    }
    if (digit >= 'A' && digit <= 'F')
    {
        return digit - 'A' + 10;
    }
    return -1;
}

std::string Join(const std::string& directory, std::string_view name)
{
    std::string path = directory;
    if (path.empty() || path.back() != '/')
    {
        path += '/';
    }
    path += name;
    return path;
}

std::string BaseName(const std::string& path)
{
    return path.substr(path.rfind('/') + 1);
}

std::string DirectoryName(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == 0 ? "/" : path.substr(0, slash);
}

bool SameOrUnder(std::string_view path, std::string_view place)
{
    if (place == "/")
    {
        return true;
    }
    return path == place || (path.size() > place.size() && path.substr(0, place.size()) == place &&
                             path[place.size()] == '/');
}

bool SafeComponent(std::string_view name)
{
    return !name.empty() && name != "." && name != ".." && name.size() <= MaxNameBytes &&
           name.find('/') == std::string_view::npos && name.find('\0') == std::string_view::npos;
}

std::string SafeDate(std::string_view date)
{
    std::string result;
    for (const char c : date)
    {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 0x20 && byte < 0x7F && result.size() < MaxDate)
        {
            result += c;
        }
    }
    return result;
}

Result Fail(Status status, Error error = Error::None)
{
    return Result{status, error};
}

Result FromError(Error error)
{
    switch (error)
    {
    case Error::CrossDevice:
        return Fail(Status::CrossDevice, error);
    case Error::Busy:
        return Fail(Status::Busy, error);
    case Error::NotFound:
        return Fail(Status::NotFound, error);
    default:
        return Fail(Status::Failed, error);
    }
}

std::string CandidateName(const std::string& base, int number)
{
    return number == 1 ? base : base + " " + std::to_string(number);
}

std::string RestoredName(const std::string& target, int tries)
{
    if (tries == 0)
    {
        return target;
    }
    std::string name = target;
    name += RestoredSuffix;
    if (tries >= 2)
    {
        name += " " + std::to_string(tries);
    }
    return name;
}

} // namespace

bool Result::Ok() const
{
    return status == Status::Done;
}

const char* Describe(Status status)
{
    switch (status)
    {
    case Status::Done:
        return "done";
    case Status::BadHome:
        return "HOME is not an absolute path";
    case Status::BadPath:
        return "not an absolute, normal path";
    case Status::Refused:
        return "cannot be moved to the trash";
    case Status::NotFound:
        return "no such file or folder";
    case Status::NameTooLong:
        return "name too long";
    case Status::CrossDevice:
        return "on another file system than the trash";
    case Status::Busy:
        return "in use";
    case Status::BadLayout:
        return "the trash's folders are damaged";
    case Status::BadName:
        return "not a name in the trash";
    case Status::NoInfo:
        return "no info file; it cannot be put back";
    case Status::BadInfo:
        return "the info file is damaged";
    case Status::BadOrigin:
        return "its old place is not one it may go back to";
    case Status::NoItem:
        return "the item is missing";
    case Status::TooMany:
        return "too many names in use";
    case Status::TooDeep:
        return "folders nested too deep";
    case Status::Failed:
        return "the file system failed";
    case Status::Cancelled:
        return "cancelled";
    }
    return "failed";
}

std::string EncodePath(std::string_view path)
{
    std::string text;
    for (const char c : path)
    {
        const auto byte = static_cast<unsigned char>(c);
        if (Unreserved(byte))
        {
            text += c;
        }
        else
        {
            text += '%';
            text += HexDigits[byte >> 4];
            text += HexDigits[byte & 15];
        }
    }
    return text;
}

bool DecodePath(std::string_view text, std::string* path)
{
    std::string decoded;
    for (size_t i = 0; i < text.size(); ++i)
    {
        const auto byte = static_cast<unsigned char>(text[i]);
        if (byte < 0x20 || byte == 0x7F)
        {
            return false;
        }
        if (byte != '%')
        {
            decoded += text[i];
            continue;
        }
        if (i + 2 >= text.size())
        {
            return false;
        }
        const int high = HexValue(text[i + 1]);
        const int low = HexValue(text[i + 2]);
        if (high < 0 || low < 0)
        {
            return false;
        }
        decoded += static_cast<char>(high * 16 + low);
        i += 2;
    }
    *path = std::move(decoded);
    return true;
}

std::string FormatInfo(std::string_view origin, std::string_view date)
{
    std::string text = "path=";
    text += EncodePath(origin);
    text += "\ndate=";
    text += SafeDate(date);
    text += '\n';
    return text;
}

Info ParseInfo(std::string_view text)
{
    Info info;
    bool seen_path = false;
    bool seen_date = false;
    while (!text.empty())
    {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (!seen_path && line.substr(0, 5) == "path=")
        {
            seen_path = true;
            info.has_path = DecodePath(line.substr(5), &info.origin);
            if (!info.has_path)
            {
                info.origin.clear();
            }
        }
        else if (!seen_date && line.substr(0, 5) == "date=")
        {
            seen_date = true;
            line.remove_prefix(5);
            const std::string date = SafeDate(line);
            if (date.size() == line.size())
            {
                info.date = date;
            }
        }
    }
    return info;
}

bool NormalAbsolutePath(std::string_view path)
{
    if (path.empty() || path[0] != '/' || path.size() > MaxPathBytes ||
        path.find('\0') != std::string_view::npos)
    {
        return false;
    }
    if (path == "/")
    {
        return true;
    }
    size_t start = 1;
    while (start <= path.size())
    {
        size_t end = path.find('/', start);
        if (end == std::string_view::npos)
        {
            end = path.size();
        }
        const std::string_view component = path.substr(start, end - start);
        if (!SafeComponent(component))
        {
            return false;
        }
        start = end + 1;
    }
    return true;
}

bool ValidItemName(std::string_view name)
{
    return SafeComponent(name) && name.size() + InfoSuffix.size() <= MaxNameBytes;
}

Trash::Trash(Files& files, std::string home) : m_files(files)
{
    if (!NormalAbsolutePath(home))
    {
        return;
    }
    m_home = std::move(home);
    m_trash = Join(m_home, ".trash");
    m_items = Join(m_trash, "files");
    m_infos = Join(m_trash, "info");
}

Result Trash::CheckPlace(const std::string& path, bool with_mounts)
{
    if (!NormalAbsolutePath(path))
    {
        return Fail(Status::BadPath);
    }
    if (SameOrUnder(m_trash, path) || SameOrUnder(path, m_trash) || SameOrUnder(path, "/system") ||
        SameOrUnder(path, "/proc") || SameOrUnder(path, "/dev"))
    {
        return Fail(Status::Refused);
    }
    if (!with_mounts)
    {
        return Result{};
    }
    bool mounted = false;
    const Error error = m_files.IsMountPoint(path, &mounted);
    if (error != Error::None)
    {
        return Fail(Status::Failed, error);
    }
    return mounted ? Fail(Status::Refused) : Result{};
}

Result Trash::Layout(bool create, bool* items_present, bool* infos_present)
{
    *items_present = false;
    *infos_present = false;
    const std::string* folders[3] = {&m_trash, &m_items, &m_infos};
    for (const std::string* folder : folders)
    {
        NodeKind kind = NodeKind::Other;
        Error error = m_files.Stat(*folder, false, &kind);
        if (error == Error::NotFound && create)
        {
            error = m_files.MakeDirectory(*folder);
            if (error == Error::None || error == Error::Exists)
            {
                error = m_files.Stat(*folder, false, &kind);
            }
        }
        if (error == Error::NotFound)
        {
            continue;
        }
        if (error != Error::None)
        {
            return Fail(Status::Failed, error);
        }
        if (kind != NodeKind::Directory)
        {
            return Fail(Status::BadLayout);
        }
        if (folder == &m_items)
        {
            *items_present = true;
        }
        else if (folder == &m_infos)
        {
            *infos_present = true;
        }
    }
    return Result{};
}

Result Trash::Put(const std::string& path, std::string_view date, std::string* name)
{
    if (m_trash.empty())
    {
        return Fail(Status::BadHome);
    }
    Result result = CheckPlace(path, true);
    if (!result.Ok())
    {
        return result;
    }
    const std::string base = BaseName(path);
    if (base.size() > MaxItemNameBytes)
    {
        return Fail(Status::NameTooLong);
    }
    NodeKind kind = NodeKind::Other;
    Error error = m_files.Stat(path, false, &kind);
    if (error != Error::None)
    {
        return error == Error::NotFound ? Fail(Status::NotFound, error) : FromError(error);
    }
    bool items = false;
    bool infos = false;
    result = Layout(true, &items, &infos);
    if (!result.Ok())
    {
        return result;
    }
    if (!items || !infos)
    {
        return Fail(Status::Failed);
    }
    const std::string contents = FormatInfo(path, date);
    std::string chosen;
    for (int number = 1; number <= MaxNameTries && chosen.empty(); ++number)
    {
        const std::string candidate = CandidateName(base, number);
        const std::string item = Join(m_items, candidate);
        const std::string info = Join(m_infos, candidate + std::string(InfoSuffix));
        bool taken = false;
        for (const std::string* place : {&item, &info})
        {
            error = m_files.Stat(*place, false, &kind);
            if (error == Error::None)
            {
                taken = true;
            }
            else if (error != Error::NotFound)
            {
                return Fail(Status::Failed, error);
            }
        }
        if (taken)
        {
            continue;
        }
        error = m_files.CreateFile(info, contents);
        if (error == Error::Exists)
        {
            continue;
        }
        if (error != Error::None)
        {
            return Fail(Status::Failed, error);
        }
        error = m_files.Rename(path, item);
        if (error == Error::None)
        {
            chosen = candidate;
        }
        else
        {
            m_files.Unlink(info);
            if (error != Error::Exists)
            {
                return FromError(error);
            }
        }
    }
    if (chosen.empty())
    {
        return Fail(Status::TooMany);
    }
    *name = chosen;
    return Result{};
}

Trash::Parents Trash::MakeParents(const std::string& directory)
{
    size_t start = 1;
    while (start < directory.size())
    {
        size_t end = directory.find('/', start);
        if (end == std::string::npos)
        {
            end = directory.size();
        }
        const std::string prefix = directory.substr(0, end);
        start = end + 1;
        NodeKind kind = NodeKind::Other;
        Error error = m_files.Stat(prefix, true, &kind);
        if (error == Error::NotFound)
        {
            // A folder that cannot be made is a reason to use home; a failed look is not.
            error = m_files.MakeDirectory(prefix);
            if (error != Error::None && error != Error::Exists)
            {
                return Parents::Impossible;
            }
            error = m_files.Stat(prefix, true, &kind);
        }
        if (error != Error::None)
        {
            return Parents::Failed;
        }
        if (kind != NodeKind::Directory)
        {
            return Parents::Impossible;
        }
    }
    return Parents::Ready;
}

Result Trash::Move(const std::string& item, NodeKind kind, const std::string& target,
                   std::string* placed)
{
    for (int tries = 0; tries <= MaxRestoreTries; ++tries)
    {
        const std::string candidate = RestoredName(target, tries);
        NodeKind found = NodeKind::Other;
        Error error = m_files.Stat(candidate, false, &found);
        if (error == Error::None)
        {
            continue;
        }
        if (error != Error::NotFound)
        {
            return Fail(Status::Failed, error);
        }
        if (kind != NodeKind::Directory)
        {
            error = m_files.Link(item, candidate);
            if (error == Error::Exists)
            {
                continue;
            }
            if (error == Error::None)
            {
                if (m_files.Unlink(item) != Error::None)
                {
                    m_files.Unlink(candidate);
                    return Fail(Status::Failed);
                }
                *placed = candidate;
                return Result{};
            }
            if (error != Error::NotSupported)
            {
                return FromError(error);
            }
        }
        // No hard links, or a folder: the move never replaces, so a name that came in since the
        // first look is Exists and the next candidate follows.
        error = m_files.Stat(candidate, false, &found);
        if (error == Error::None)
        {
            continue;
        }
        if (error != Error::NotFound)
        {
            return Fail(Status::Failed, error);
        }
        error = m_files.Rename(item, candidate);
        if (error == Error::Exists)
        {
            continue;
        }
        if (error != Error::None)
        {
            return FromError(error);
        }
        *placed = candidate;
        return Result{};
    }
    return Fail(Status::TooMany);
}

Result Trash::Restore(const std::string& name, std::string* restored)
{
    if (m_trash.empty())
    {
        return Fail(Status::BadHome);
    }
    if (!ValidItemName(name))
    {
        return Fail(Status::BadName);
    }
    bool items = false;
    bool infos = false;
    Result result = Layout(false, &items, &infos);
    if (!result.Ok())
    {
        return result;
    }
    if (!infos)
    {
        return Fail(Status::NoInfo);
    }
    std::string text;
    Error error =
        m_files.ReadFile(Join(m_infos, name + std::string(InfoSuffix)), MaxInfoBytes, &text);
    if (error == Error::NotFound)
    {
        return Fail(Status::NoInfo, error);
    }
    if (error == Error::TooBig)
    {
        return Fail(Status::BadInfo, error);
    }
    if (error != Error::None)
    {
        return Fail(Status::Failed, error);
    }
    const Info info = ParseInfo(text);
    if (!info.has_path)
    {
        return Fail(Status::BadInfo);
    }
    result = CheckPlace(info.origin, true);
    if (result.status == Status::BadPath || result.status == Status::Refused)
    {
        return Fail(Status::BadOrigin);
    }
    if (!result.Ok())
    {
        return result;
    }
    const std::string item = Join(m_items, name);
    NodeKind kind = NodeKind::Other;
    error = items ? m_files.Stat(item, false, &kind) : Error::NotFound;
    if (error == Error::NotFound)
    {
        return Fail(Status::NoItem, error);
    }
    if (error != Error::None)
    {
        return Fail(Status::Failed, error);
    }
    std::string target = info.origin;
    const Parents parents = MakeParents(DirectoryName(info.origin));
    if (parents == Parents::Failed)
    {
        return Fail(Status::Failed);
    }
    if (parents == Parents::Impossible)
    {
        target = Join(m_home, BaseName(info.origin));
    }
    std::string placed;
    result = Move(item, kind, target, &placed);
    if (!result.Ok())
    {
        return result;
    }
    // A stale info without its item is listed and emptied, nothing worse.
    m_files.Unlink(Join(m_infos, name + std::string(InfoSuffix)));
    *restored = placed;
    return Result{};
}

Result Trash::List(size_t limit, std::vector<Entry>* entries)
{
    entries->clear();
    if (m_trash.empty())
    {
        return Fail(Status::BadHome);
    }
    if (limit > MaxListEntries)
    {
        limit = MaxListEntries;
    }
    bool items = false;
    bool infos = false;
    Result result = Layout(false, &items, &infos);
    if (!result.Ok())
    {
        return result;
    }
    Result failure;
    std::set<std::string> seen;
    auto add = [&](const std::string& name, bool has_item)
    {
        Entry entry;
        entry.name = name;
        entry.has_item = has_item;
        if (has_item)
        {
            m_files.Stat(Join(m_items, name), false, &entry.kind);
        }
        std::string text;
        if (infos && m_files.ReadFile(Join(m_infos, name + std::string(InfoSuffix)), MaxInfoBytes,
                                      &text) == Error::None)
        {
            const Info info = ParseInfo(text);
            entry.has_info = true;
            entry.date = info.date;
            if (info.has_path && CheckPlace(info.origin, false).Ok())
            {
                entry.origin = info.origin;
            }
        }
        entries->push_back(std::move(entry));
    };
    size_t visited = 0;
    if (items && entries->size() < limit)
    {
        const Error error =
            m_files.ListDirectory(m_items,
                                  [&](const std::string& name)
                                  {
                                      if (++visited > MaxListedNames || entries->size() >= limit)
                                      {
                                          return false;
                                      }
                                      if (SafeComponent(name) && seen.insert(name).second)
                                      {
                                          add(name, true);
                                      }
                                      return entries->size() < limit;
                                  });
        if (error != Error::None && error != Error::NotFound)
        {
            failure = Fail(Status::Failed, error);
        }
    }
    visited = 0;
    if (infos && failure.Ok() && entries->size() < limit)
    {
        const Error error = m_files.ListDirectory(
            m_infos,
            [&](const std::string& file)
            {
                if (++visited > MaxListedNames || entries->size() >= limit)
                {
                    return false;
                }
                if (file.size() > InfoSuffix.size() &&
                    file.compare(file.size() - InfoSuffix.size(), InfoSuffix.size(), InfoSuffix) ==
                        0)
                {
                    const std::string name = file.substr(0, file.size() - InfoSuffix.size());
                    if (SafeComponent(name) && seen.insert(name).second)
                    {
                        add(name, false);
                    }
                }
                return entries->size() < limit;
            });
        if (error != Error::None && error != Error::NotFound)
        {
            failure = Fail(Status::Failed, error);
        }
    }
    std::sort(entries->begin(), entries->end(),
              [](const Entry& a, const Entry& b) { return a.name < b.name; });
    return failure;
}

Result Trash::RemoveTree(const std::string& path)
{
    NodeKind kind = NodeKind::Other;
    Error error = m_files.Stat(path, false, &kind);
    if (error == Error::NotFound)
    {
        return Result{};
    }
    if (error != Error::None)
    {
        return Fail(Status::Failed, error);
    }
    if (kind != NodeKind::Directory)
    {
        error = m_files.Unlink(path);
        return error == Error::None || error == Error::NotFound ? Result{} : FromError(error);
    }
    std::vector<std::string> stack{path};
    for (size_t step = 0; step < MaxSteps; ++step)
    {
        const std::string directory = stack.back();
        std::string child;
        bool found = false;
        error = m_files.ListDirectory(directory,
                                      [&](const std::string& name)
                                      {
                                          child = name;
                                          found = true;
                                          return false;
                                      });
        if (error != Error::None)
        {
            return Fail(Status::Failed, error);
        }
        if (!found)
        {
            error = m_files.RemoveDirectory(directory);
            if (error != Error::None && error != Error::NotFound)
            {
                return FromError(error);
            }
            stack.pop_back();
            if (stack.empty())
            {
                return Result{};
            }
            continue;
        }
        if (!SafeComponent(child))
        {
            return Fail(Status::Failed);
        }
        const std::string child_path = Join(directory, child);
        error = m_files.Stat(child_path, false, &kind);
        if (error == Error::NotFound)
        {
            continue;
        }
        if (error != Error::None)
        {
            return Fail(Status::Failed, error);
        }
        if (kind == NodeKind::Directory)
        {
            if (stack.size() >= MaxDepth)
            {
                return Fail(Status::TooDeep);
            }
            stack.push_back(child_path);
            continue;
        }
        error = m_files.Unlink(child_path);
        if (error != Error::None && error != Error::NotFound)
        {
            return FromError(error);
        }
    }
    return Fail(Status::Failed);
}

Result Trash::Empty(const std::function<bool()>& cancel, EmptyReport* report)
{
    *report = EmptyReport{};
    if (m_trash.empty())
    {
        return Fail(Status::BadHome);
    }
    bool items = false;
    bool infos = false;
    Result result = Layout(false, &items, &infos);
    if (!result.Ok())
    {
        return result;
    }
    // Entries that could not be removed are passed over, so that the first entry is always one
    // that has not been tried.
    std::set<std::string> kept_items;
    std::set<std::string> kept_infos;
    auto first_unkept = [&](const std::string& folder, const std::set<std::string>& kept,
                            const std::set<std::string>* kept_names, std::string* name,
                            bool* found) -> Error
    {
        size_t visited = 0;
        *found = false;
        return m_files.ListDirectory(
            folder,
            [&](const std::string& entry)
            {
                if (++visited > MaxListedNames)
                {
                    return false;
                }
                if (kept.count(entry) != 0 ||
                    (kept_names != nullptr && entry.size() > InfoSuffix.size() &&
                     kept_names->count(entry.substr(0, entry.size() - InfoSuffix.size())) != 0))
                {
                    return true;
                }
                *name = entry;
                *found = true;
                return false;
            });
    };
    Result failure;
    for (size_t step = 0; step < MaxSteps; ++step)
    {
        if (report->failed >= MaxFailures)
        {
            return Fail(Status::Failed);
        }
        std::string name;
        bool found = false;
        bool is_item = true;
        Error error =
            items ? first_unkept(m_items, kept_items, nullptr, &name, &found) : Error::None;
        if (error == Error::None && !found && infos)
        {
            is_item = false;
            error = first_unkept(m_infos, kept_infos, &kept_items, &name, &found);
        }
        if (error != Error::None && error != Error::NotFound)
        {
            return Fail(Status::Failed, error);
        }
        if (!found)
        {
            break;
        }
        const std::string& folder = is_item ? m_items : m_infos;
        std::set<std::string>& kept = is_item ? kept_items : kept_infos;
        Result removed =
            SafeComponent(name) ? RemoveTree(Join(folder, name)) : Fail(Status::Failed);
        if (removed.Ok() && is_item && infos)
        {
            const std::string info_name = name + std::string(InfoSuffix);
            const Error unlinked = m_files.Unlink(Join(m_infos, info_name));
            if (unlinked != Error::None && unlinked != Error::NotFound)
            {
                kept_infos.insert(info_name);
                ++report->failed;
                failure = Fail(Status::Failed, unlinked);
            }
        }
        if (removed.Ok())
        {
            ++report->removed;
        }
        else
        {
            kept.insert(name);
            ++report->failed;
            failure = removed;
        }
        if (cancel && cancel())
        {
            return Fail(Status::Cancelled);
        }
    }
    return failure;
}

} // namespace FeatherOS::Desktop::Trash
