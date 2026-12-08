#ifndef FEATHEROS_TESTS_USER_APPS_FILES_FAKE_H
#define FEATHEROS_TESTS_USER_APPS_FILES_FAKE_H

#include "user/apps/files/file_info.h"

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
        fail_at = 0;
        Lstat(path, &info);
        --calls;
        fail_at = saved;
        return info;
    }

    Error Stat(const std::string& raw, bool follow, NodeKind* kind) override
    {
        const std::string path = Real(raw);
        const Error error = Begin();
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
        const Error error = Begin();
        if (error != Error::None)
        {
            return error;
        }
        const auto it = nodes.find(path);
        if (it == nodes.end())
        {
            return Error::NotFound;
        }
        info->kind = it->second.kind;
        info->node = it->second.node;
        info->volume = it->second.volume;
        info->size = it->second.data.size();
        if (after_lstat)
        {
            after_lstat(path);
        }
        return Error::None;
    }
    Error Resolve(const std::string& path, std::string* real) override
    {
        const Error error = Begin();
        if (error != Error::None)
        {
            return error;
        }
        const std::string found = Walk(path, true, 0);
        if (nodes.count(found) == 0)
        {
            return Error::NotFound;
        }
        *real = found;
        return Error::None;
    }
    Error MakeDirectory(const std::string& path) override
    {
        return Create(path, NodeKind::Directory, "");
    }
    Error CreateFile(const std::string& path, const std::string& contents) override
    {
        return Create(path, NodeKind::File, contents);
    }
    Error ReadFile(const std::string& raw, size_t limit, std::string* contents) override
    {
        const std::string path = Real(raw);
        const Error error = Begin();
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
        Error error = Begin();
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
        if (target != nodes.end() && (target->second.kind == NodeKind::Directory ||
                                      source->second.kind == NodeKind::Directory))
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
    Error Link(const std::string& raw_from, const std::string& to) override
    {
        const std::string from = Real(raw_from);
        return Create(to, NodeKind::File, nodes.count(from) != 0 ? nodes[from].data : "");
    }
    Error Unlink(const std::string& raw) override
    {
        const std::string path = Real(raw);
        const Error error = Begin();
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
        unlinked.push_back(path);
        nodes.erase(it);
        return Error::None;
    }
    Error RemoveDirectory(const std::string& raw) override
    {
        const std::string path = Real(raw);
        const Error error = Begin();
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
        const Error error = Begin();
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
        const Error error = Begin();
        *mounted = mounts.count(path) != 0;
        return error;
    }

    Error Open(const std::string& raw, int64_t* handle) override
    {
        const std::string path = Real(raw);
        const Error error = Begin();
        if (error != Error::None)
        {
            return error;
        }
        const auto it = nodes.find(path);
        if (it == nodes.end() || it->second.kind != NodeKind::Directory)
        {
            return Error::NotFound;
        }
        listings.push_back({Children(path), 0});
        *handle = static_cast<int64_t>(listings.size());
        return Error::None;
    }
    Error ReadNames(int64_t handle, size_t max, std::vector<std::string>* names) override
    {
        const Error error = Begin();
        if (error != Error::None)
        {
            return error;
        }
        Listing& listing = listings[static_cast<size_t>(handle) - 1];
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

    struct Listing
    {
        std::vector<std::string> names;
        size_t next = 0;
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
            const auto it = nodes.find(next);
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
    Error Begin()
    {
        ++calls;
        return fail_at != 0 && calls == fail_at ? fail_error : Error::None;
    }
    Error Create(const std::string& raw, NodeKind kind, const std::string& data)
    {
        const std::string path = Real(raw);
        const Error error = Begin();
        if (error != Error::None)
        {
            return error;
        }
        const auto parent = nodes.find(Parent(path));
        if (parent == nodes.end() || parent->second.kind != NodeKind::Directory)
        {
            return Error::NotFound;
        }
        if (nodes.count(path) != 0)
        {
            return Error::Exists;
        }
        Make(path, kind, data);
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
