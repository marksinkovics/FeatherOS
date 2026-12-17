#ifndef FEATHEROS_TESTS_USER_APPS_FILES_FAKE_H
#define FEATHEROS_TESTS_USER_APPS_FILES_FAKE_H

#include "user/apps/files/file_info.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace FeatherOS::FilesApp::Testing
{

using Desktop::Trash::Error;
using Desktop::Trash::NodeKind;

struct FakeNode
{
    NodeKind kind = NodeKind::File;
    uint64_t node = 0;
    uint64_t volume = 1;
    std::string data;
    std::string target;
    uint32_t mode = 0;
    uint32_t owner = 0;
    uint32_t group = 0;
    int64_t changed = 0;
    int64_t modified = 0;
};

struct FakeVolume
{
    VolumeKind kind = VolumeKind::Ext;
    bool read_only = false;
    // A limited volume holds free_bytes more; a write past it gives NoSpace.
    bool limited = false;
    uint64_t free_bytes = 0;
    uint32_t block_bytes = 4096;
};

// A file system in memory whose every call can fail: call number fail_at fails alone. A path is
// its own key; links on the way (not the last name) are followed by every call, as the kernel does.
class FakeFiles : public OperationFiles, public DirectorySource
{
public:
    std::map<std::string, FakeNode> nodes;
    std::set<std::string> mounts;
    std::vector<std::string> unlinked;
    size_t calls = 0;
    size_t fail_at = 0;
    Error fail_error = Error::Other;
    size_t names_per_read = 0;
    std::function<void(const std::string&)> after_lstat;
    // After every call, failed or not, with the call's name and the path it was given.
    std::function<void(const std::string&, const std::string&)> after_call;
    // From call number pull_volume_at, every call on pull_volume gives Io.
    uint64_t pull_volume = 0;
    size_t pull_volume_at = 0;
    std::map<uint64_t, FakeVolume> volumes;
    std::set<std::string> denied;
    std::vector<std::string> opened;
    std::vector<std::string> made;
    size_t syncs = 0;

    FakeFiles()
    {
        Make("/", NodeKind::Directory, "");
        AddDir("/home");
    }

    static std::string Parent(const std::string& path)
    {
        const size_t slash = path.rfind('/');
        return slash == 0 ? "/" : path.substr(0, slash);
    }

    void AddDir(const std::string& path)
    {
        if (nodes.count(path) == 0)
        {
            AddDir(Parent(path));
            Make(path, NodeKind::Directory, "");
        }
    }
    void AddFile(const std::string& path, const std::string& data)
    {
        AddDir(Parent(path));
        Make(path, NodeKind::File, data);
    }
    void AddLink(const std::string& path, const std::string& target)
    {
        AddDir(Parent(path));
        Make(path, NodeKind::Link, "");
        nodes[path].target = target;
    }
    void AddOther(const std::string& path)
    {
        AddDir(Parent(path));
        Make(path, NodeKind::Other, "");
    }
    void SetVolume(const std::string& path, uint64_t volume)
    {
        nodes[path].volume = volume;
    }
    // A new node under the same name, as another program replacing the file does.
    void Swap(const std::string& path)
    {
        const std::string data = nodes[path].data;
        nodes.erase(path);
        Make(path, NodeKind::File, data);
    }
    bool Has(const std::string& path) const
    {
        return nodes.count(path) != 0;
    }
    std::string Data(const std::string& path) const
    {
        const auto it = nodes.find(path);
        return it == nodes.end() ? "<none>" : it->second.data;
    }
    size_t CountData(const std::string& data) const
    {
        size_t count = 0;
        for (const auto& [path, node] : nodes)
        {
            count += node.kind == NodeKind::File && node.data == data ? 1 : 0;
        }
        return count;
    }
    FileInfo InfoOf(const std::string& path)
    {
        FileInfo info;
        const size_t saved = fail_at;
        const size_t pulled = pull_volume_at;
        const auto hook = std::move(after_call);
        fail_at = 0;
        pull_volume_at = 0;
        after_call = nullptr;
        Lstat(path, &info);
        --calls;
        fail_at = saved;
        pull_volume_at = pulled;
        after_call = hook;
        return info;
    }

    Error Stat(const std::string& raw, bool follow, NodeKind* kind) override
    {
        const std::string path = Real(raw);
        const Ended ended(*this, "stat", path);
        const Error error = Begin(path);
        if (error != Error::None)
        {
            return error;
        }
        auto it = nodes.find(path);
        if (it != nodes.end() && follow && it->second.kind == NodeKind::Link)
        {
            it = nodes.find(it->second.target);
        }
        if (it == nodes.end())
        {
            return Error::NotFound;
        }
        *kind = it->second.kind;
        return Error::None;
    }
    Error Lstat(const std::string& raw, FileInfo* info) override
    {
        const std::string path = Real(raw);
        const Ended ended(*this, "lstat", path);
        const Error error = Begin(path);
        if (error != Error::None)
        {
            return error;
        }
        const auto it = nodes.find(path);
        if (it == nodes.end())
        {
            return Error::NotFound;
        }
        *info = InfoFrom(it->second);
        if (after_lstat)
        {
            after_lstat(path);
        }
        return Error::None;
    }
    Error Resolve(const std::string& path, std::string* real) override
    {
        const Ended ended(*this, "resolve", path);
        const std::string found = Walk(path, true, 0);
        const Error error = Begin(found);
        if (error != Error::None)
        {
            return error;
        }
        if (nodes.count(found) == 0)
        {
            return Error::NotFound;
        }
        *real = found;
        return Error::None;
    }
    Error MakeDirectory(const std::string& path) override
    {
        return Create("mkdir", path, NodeKind::Directory, "", 0700);
    }
    Error CreateFile(const std::string& path, const std::string& contents) override
    {
        return Create("create", path, NodeKind::File, contents, 0600);
    }
    Error ReadFile(const std::string& raw, size_t limit, std::string* contents) override
    {
        const std::string path = Real(raw);
        const Ended ended(*this, "read_file", path);
        const Error error = Begin(path);
        if (error != Error::None)
        {
            return error;
        }
        const auto it = nodes.find(path);
        if (it == nodes.end() || it->second.kind != NodeKind::File)
        {
            return Error::NotFound;
        }
        if (it->second.data.size() > limit)
        {
            return Error::TooBig;
        }
        *contents = it->second.data;
        return Error::None;
    }
    Error Rename(const std::string& raw_from, const std::string& raw_to) override
    {
        const std::string from = Real(raw_from);
        const std::string to = Real(raw_to);
        const Ended ended(*this, "rename", from);
        Error error = Begin(from);
        if (error != Error::None)
        {
            return error;
        }
        const auto source = nodes.find(from);
        const auto parent = nodes.find(Parent(to));
        if (source == nodes.end() || parent == nodes.end() ||
            parent->second.kind != NodeKind::Directory)
        {
            return Error::NotFound;
        }
        if (source->second.volume != parent->second.volume)
        {
            return Error::CrossDevice;
        }
        const auto target = nodes.find(to);
        if (target != nodes.end())
        {
            return Error::Exists;
        }
        std::map<std::string, FakeNode> moved;
        for (auto it = nodes.begin(); it != nodes.end();)
        {
            if (it->first == from || it->first.compare(0, from.size() + 1, from + "/") == 0)
            {
                moved[to + it->first.substr(from.size())] = it->second;
                it = nodes.erase(it);
            }
            else
            {
                ++it;
            }
        }
        for (auto& [path, node] : moved)
        {
            nodes[path] = node;
        }
        return Error::None;
    }
    Error Replace(const std::string& raw_from, const std::string& raw_to) override
    {
        const std::string from = Real(raw_from);
        const std::string to = Real(raw_to);
        const Ended ended(*this, "replace", from);
        const Error error = Begin(from);
        if (error != Error::None)
        {
            return error;
        }
        const auto source = nodes.find(from);
        if (source == nodes.end())
        {
            return Error::NotFound;
        }
        const auto target = nodes.find(to);
        if (target != nodes.end() && (target->second.kind == NodeKind::Directory ||
                                      source->second.kind == NodeKind::Directory))
        {
            return Error::Other;
        }
        if (target != nodes.end() && target->second.node == source->second.node)
        {
            return Error::None;
        }
        nodes[to] = source->second;
        nodes.erase(from);
        return Error::None;
    }
    Error Link(const std::string& raw_from, const std::string& to) override
    {
        const std::string from = Real(raw_from);
        return Create("link", to, NodeKind::File, nodes.count(from) != 0 ? nodes[from].data : "",
                      0600);
    }
    Error Unlink(const std::string& raw) override
    {
        const std::string path = Real(raw);
        const Ended ended(*this, "unlink", path);
        const Error error = Begin(path);
        if (error != Error::None)
        {
            return error;
        }
        const auto it = nodes.find(path);
        if (it == nodes.end())
        {
            return Error::NotFound;
        }
        if (it->second.kind == NodeKind::Directory)
        {
            return Error::Other;
        }
        if (VolumeOf(path).read_only)
        {
            return Error::ReadOnly;
        }
        unlinked.push_back(path);
        Give(it->second.volume, it->second.data.size());
        nodes.erase(it);
        return Error::None;
    }
    Error RemoveDirectory(const std::string& raw) override
    {
        const std::string path = Real(raw);
        const Ended ended(*this, "rmdir", path);
        const Error error = Begin(path);
        if (error != Error::None)
        {
            return error;
        }
        const auto it = nodes.find(path);
        if (it == nodes.end() || it->second.kind != NodeKind::Directory)
        {
            return Error::NotFound;
        }
        if (!Children(path).empty())
        {
            return Error::NotEmpty;
        }
        nodes.erase(it);
        return Error::None;
    }
    Error ListDirectory(const std::string& raw,
                        const std::function<bool(const std::string&)>& visit) override
    {
        const std::string path = Real(raw);
        const Ended ended(*this, "list", path);
        const Error error = Begin(path);
        if (error != Error::None)
        {
            return error;
        }
        const auto it = nodes.find(path);
        if (it == nodes.end() || it->second.kind != NodeKind::Directory)
        {
            return Error::NotFound;
        }
        for (const std::string& name : Children(path))
        {
            if (!visit(name))
            {
                break;
            }
        }
        return Error::None;
    }
    Error IsMountPoint(const std::string& path, bool* mounted) override
    {
        const Ended ended(*this, "mount_point", path);
        const Error error = Begin(path);
        *mounted = mounts.count(path) != 0;
        return error;
    }

    Error OpenRead(const std::string& raw, int64_t* handle, FileInfo* info) override
    {
        opened.push_back(raw);
        const std::string path = Real(raw);
        const Ended ended(*this, "open_read", path);
        const Error error = Begin(path);
        if (error != Error::None)
        {
            return error;
        }
        const auto it = nodes.find(path);
        if (it == nodes.end() || it->second.kind == NodeKind::Link)
        {
            return Error::NotFound;
        }
        if (denied.count(path) != 0)
        {
            return Error::Denied;
        }
        *handle = NewHandle(path, it->second, false);
        *info = InfoFrom(it->second);
        return Error::None;
    }
    Error CreateExclusive(const std::string& raw, uint32_t mode, int64_t* handle,
                          FileInfo* info) override
    {
        opened.push_back(raw);
        std::string path;
        const Error error = Create("create_exclusive", raw, NodeKind::File, "", mode, nullptr, &path);
        if (error != Error::None)
        {
            return error;
        }
        *handle = NewHandle(path, nodes[path], true);
        *info = InfoFrom(nodes[path]);
        return Error::None;
    }
    Error ReadChunk(int64_t handle, char* buffer, size_t capacity, size_t* got) override
    {
        Handle* file = Find(handle);
        const Ended ended(*this, "read_chunk", file == nullptr ? "" : file->path);
        if (file == nullptr || file->write)
        {
            return Error::Other;
        }
        const Error error = BeginOn(file->volume);
        if (error != Error::None)
        {
            return error;
        }
        const auto it = nodes.find(file->path);
        if (it != nodes.end() && it->second.kind == NodeKind::Directory)
        {
            return Error::Other;
        }
        const bool live = it != nodes.end() && it->second.node == file->node;
        const std::string& data = live ? it->second.data : file->snapshot;
        const size_t count =
            file->position < data.size() ? std::min(capacity, data.size() - file->position) : 0;
        if (count != 0)
        {
            data.copy(buffer, count, file->position);
        }
        file->position += count;
        *got = count;
        return Error::None;
    }
    Error WriteChunk(int64_t handle, const char* data, size_t size) override
    {
        Handle* file = Find(handle);
        const Ended ended(*this, "write_chunk", file == nullptr ? "" : file->path);
        if (file == nullptr || !file->write)
        {
            return Error::Other;
        }
        const Error error = BeginOn(file->volume);
        if (error != Error::None)
        {
            return error;
        }
        if (VolumeOf(file->path).read_only)
        {
            return Error::ReadOnly;
        }
        auto volume = volumes.find(file->volume);
        if (volume != volumes.end() && volume->second.limited)
        {
            if (size > volume->second.free_bytes)
            {
                return Error::NoSpace;
            }
            volume->second.free_bytes -= size;
        }
        const auto it = nodes.find(file->path);
        if (it != nodes.end() && it->second.node == file->node)
        {
            it->second.data.append(data, size);
        }
        return Error::None;
    }
    Error CloseFile(int64_t handle) override
    {
        Handle* file = Find(handle);
        const Ended ended(*this, "close_file", file == nullptr ? "" : file->path);
        if (file == nullptr)
        {
            return Error::Other;
        }
        file->open = false;
        return BeginOn(file->volume);
    }
    Error ReadLink(const std::string& raw, std::string* target) override
    {
        const std::string path = Real(raw);
        const Ended ended(*this, "readlink", path);
        const Error error = Begin(path);
        if (error != Error::None)
        {
            return error;
        }
        const auto it = nodes.find(path);
        if (it == nodes.end())
        {
            return Error::NotFound;
        }
        if (denied.count(path) != 0)
        {
            return Error::Denied;
        }
        if (it->second.kind != NodeKind::Link)
        {
            return Error::NameRefused;
        }
        *target = it->second.target;
        return Error::None;
    }
    Error MakeLink(const std::string& target, const std::string& raw) override
    {
        return Create("symlink", raw, NodeKind::Link, "", 0777, &target);
    }
    Error SetMode(const std::string& raw, uint32_t mode) override
    {
        const std::string path = Walk(raw, true, 0);
        const Ended ended(*this, "chmod", path);
        const Error error = Begin(path);
        if (error != Error::None)
        {
            return error;
        }
        const auto it = nodes.find(path);
        if (it == nodes.end())
        {
            return Error::NotFound;
        }
        const FakeVolume& volume = VolumeOf(path);
        if (volume.read_only)
        {
            return Error::ReadOnly;
        }
        if (volume.kind == VolumeKind::Fat16)
        {
            return Error::NotSupported;
        }
        it->second.mode = mode & 07777;
        return Error::None;
    }
    Error Volume(const std::string& raw, VolumeInfo* info) override
    {
        const std::string path = Walk(raw, true, 0);
        const Ended ended(*this, "volume", path);
        const Error error = Begin(path);
        if (error != Error::None)
        {
            return error;
        }
        if (nodes.count(path) == 0)
        {
            return Error::NotFound;
        }
        const FakeVolume& volume = VolumeOf(path);
        info->free_bytes = volume.limited ? volume.free_bytes : uint64_t{1} << 40;
        info->block_bytes = volume.block_bytes;
        info->read_only = volume.read_only;
        info->kind = volume.kind;
        return Error::None;
    }
    void Sync() override
    {
        const Ended ended(*this, "sync", "");
        ++syncs;
    }

    size_t OpenHandles() const
    {
        size_t count = 0;
        for (const Handle& file : handles)
        {
            count += file.open ? 1 : 0;
        }
        return count;
    }

    Error Open(const std::string& raw, int64_t* handle) override
    {
        const std::string path = Real(raw);
        const Ended ended(*this, "opendir", path);
        const Error error = Begin(path);
        if (error != Error::None)
        {
            return error;
        }
        const auto it = nodes.find(path);
        if (it == nodes.end() || it->second.kind != NodeKind::Directory)
        {
            return Error::NotFound;
        }
        if (denied.count(path) != 0)
        {
            return Error::Denied;
        }
        listings.push_back({Children(path), 0, path, it->second.volume});
        *handle = static_cast<int64_t>(listings.size());
        return Error::None;
    }
    Error ReadNames(int64_t handle, size_t max, std::vector<std::string>* names) override
    {
        Listing& listing = listings[static_cast<size_t>(handle) - 1];
        const Ended ended(*this, "read_names", listing.path);
        const Error error = BeginOn(listing.volume);
        if (error != Error::None)
        {
            return error;
        }
        const size_t limit = names_per_read != 0 && names_per_read < max ? names_per_read : max;
        for (size_t count = 0; count < limit && listing.next < listing.names.size(); ++count)
        {
            names->push_back(listing.names[listing.next++]);
        }
        return Error::None;
    }
    void Close(int64_t handle) override
    {
        closed.insert(handle);
    }

    struct Handle
    {
        std::string path;
        uint64_t node = 0;
        uint64_t volume = 0;
        bool write = false;
        bool open = true;
        size_t position = 0;
        // What the file held when it was opened, read after the name was given to another file.
        std::string snapshot;
    };
    std::vector<Handle> handles;

    struct Listing
    {
        std::vector<std::string> names;
        size_t next = 0;
        std::string path;
        uint64_t volume = 0;
    };
    std::vector<Listing> listings;
    std::set<int64_t> closed;

private:
    uint64_t m_next_node = 100;

    std::string Real(const std::string& path) const
    {
        return Walk(path, false, 0);
    }
    std::string Walk(const std::string& path, bool follow_last, int depth) const
    {
        if (depth > 8)
        {
            return path;
        }
        std::string current;
        size_t pos = 0;
        while (pos < path.size())
        {
            const size_t slash = path.find('/', pos + 1);
            const bool last = slash == std::string::npos;
            const std::string name = path.substr(pos + 1, last ? std::string::npos : slash - pos - 1);
            pos = last ? path.size() : slash;
            if (name.empty())
            {
                continue;
            }
            std::string next = current + "/" + name;
            auto it = nodes.find(next);
            if (it == nodes.end() && KindOfDir(current) == VolumeKind::Fat16)
            {
                const std::string folded = FoldedMatch(current, name);
                if (!folded.empty())
                {
                    next = current + "/" + folded;
                    it = nodes.find(next);
                }
            }
            if (it != nodes.end() && it->second.kind == NodeKind::Link && (!last || follow_last))
            {
                next = Walk(it->second.target, true, depth + 1);
            }
            current = next;
        }
        return current.empty() ? "/" : current;
    }

    void Make(const std::string& path, NodeKind kind, const std::string& data)
    {
        FakeNode node;
        node.kind = kind;
        node.node = m_next_node++;
        node.data = data;
        const auto parent = nodes.find(Parent(path));
        node.volume = parent == nodes.end() || path == "/" ? 1 : parent->second.volume;
        nodes[path] = node;
    }
    class Ended
    {
    public:
        Ended(FakeFiles& files, const char* call, std::string path)
            : m_files(files), m_call(call), m_path(std::move(path))
        {
        }
        ~Ended()
        {
            if (m_files.after_call && !m_files.m_in_hook)
            {
                m_files.m_in_hook = true;
                m_files.after_call(m_call, m_path);
                m_files.m_in_hook = false;
            }
        }
        Ended(const Ended&) = delete;
        Ended& operator=(const Ended&) = delete;

    private:
        FakeFiles& m_files;
        std::string m_call;
        std::string m_path;
    };

    bool m_in_hook = false;

    uint64_t VolumeIdOf(std::string path) const
    {
        for (;;)
        {
            const auto it = nodes.find(path);
            if (it != nodes.end())
            {
                return it->second.volume;
            }
            if (path == "/" || path.empty())
            {
                return 1;
            }
            path = Parent(path);
        }
    }
    const FakeVolume& VolumeOf(const std::string& path) const
    {
        static const FakeVolume plain;
        const auto it = volumes.find(VolumeIdOf(path));
        return it == volumes.end() ? plain : it->second;
    }
    VolumeKind KindOfDir(const std::string& directory) const
    {
        return VolumeOf(directory.empty() ? "/" : directory).kind;
    }
    std::string FoldedMatch(const std::string& directory, const std::string& name) const
    {
        const auto fold = [](std::string text)
        {
            for (char& letter : text)
            {
                letter = static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
            }
            return text;
        };
        for (const std::string& child : Children(directory.empty() ? "/" : directory))
        {
            if (fold(child) == fold(name))
            {
                return child;
            }
        }
        return {};
    }
    void Give(uint64_t volume, size_t bytes)
    {
        const auto it = volumes.find(volume);
        if (it != volumes.end() && it->second.limited)
        {
            it->second.free_bytes += bytes;
        }
    }
    FileInfo InfoFrom(const FakeNode& node) const
    {
        FileInfo info;
        info.kind = node.kind;
        info.node = node.node;
        info.volume = node.volume;
        info.size = node.data.size();
        info.mode = node.mode;
        info.owner = node.owner;
        info.group = node.group;
        info.changed = node.changed;
        info.modified = node.modified;
        return info;
    }
    int64_t NewHandle(const std::string& path, const FakeNode& node, bool write)
    {
        Handle file;
        file.path = path;
        file.node = node.node;
        file.volume = node.volume;
        file.write = write;
        file.snapshot = node.data;
        handles.push_back(file);
        return static_cast<int64_t>(handles.size());
    }
    Handle* Find(int64_t handle)
    {
        if (handle < 1 || static_cast<size_t>(handle) > handles.size() ||
            !handles[static_cast<size_t>(handle) - 1].open)
        {
            return nullptr;
        }
        return &handles[static_cast<size_t>(handle) - 1];
    }
    Error Begin(const std::string& path)
    {
        return BeginOn(VolumeIdOf(path));
    }
    Error BeginOn(uint64_t volume)
    {
        ++calls;
        if (fail_at != 0 && calls == fail_at)
        {
            return fail_error;
        }
        return pull_volume_at != 0 && calls >= pull_volume_at && volume == pull_volume
                   ? Error::Io
                   : Error::None;
    }
    // Every create takes the volume's rules: read-only, a limit on free bytes, case-blind names
    // and no links on a Fat16 volume.
    Error Create(const char* call, const std::string& raw, NodeKind kind, const std::string& data,
                 uint32_t mode, const std::string* target = nullptr, std::string* made_path = nullptr)
    {
        const std::string path = Real(raw);
        const Ended ended(*this, call, path);
        const Error error = Begin(path);
        if (error != Error::None)
        {
            return error;
        }
        const auto parent = nodes.find(Parent(path));
        if (parent == nodes.end() || parent->second.kind != NodeKind::Directory)
        {
            return Error::NotFound;
        }
        if (denied.count(Parent(path)) != 0)
        {
            return Error::Denied;
        }
        const FakeVolume& volume = VolumeOf(Parent(path));
        if (nodes.count(path) != 0)
        {
            return Error::Exists;
        }
        if (volume.read_only)
        {
            return Error::ReadOnly;
        }
        if (kind == NodeKind::Link && volume.kind == VolumeKind::Fat16)
        {
            return Error::NotSupported;
        }
        if (volume.limited && data.size() > volume.free_bytes)
        {
            return Error::NoSpace;
        }
        Make(path, kind, data);
        FakeNode& created = nodes[path];
        created.mode = mode;
        if (target != nullptr)
        {
            created.target = *target;
        }
        const auto limit = volumes.find(created.volume);
        if (limit != volumes.end() && limit->second.limited)
        {
            limit->second.free_bytes -= data.size();
        }
        made.push_back(path);
        if (made_path != nullptr)
        {
            *made_path = path;
        }
        return Error::None;
    }
    std::vector<std::string> Children(const std::string& path) const
    {
        std::vector<std::string> names;
        const std::string prefix = path == "/" ? "/" : path + "/";
        for (auto it = nodes.upper_bound(path == "/" ? "/" : prefix); it != nodes.end(); ++it)
        {
            if (it->first.compare(0, prefix.size(), prefix) != 0)
            {
                if (path == "/" && it->first.compare(0, 1, "/") == 0)
                {
                    continue;
                }
                break;
            }
            if (it->first.find('/', prefix.size()) == std::string::npos)
            {
                names.push_back(it->first.substr(prefix.size()));
            }
        }
        return names;
    }
};

} // namespace FeatherOS::FilesApp::Testing

#endif
