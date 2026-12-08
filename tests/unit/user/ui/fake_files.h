#ifndef FEATHEROS_TESTS_USER_UI_FAKE_FILES_H
#define FEATHEROS_TESTS_USER_UI_FAKE_FILES_H

#include "user/ui/document.h"

#include <stdlib.h>

#include <algorithm>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace FeatherOS::UI::TestFiles
{

using Handle = DocumentFiles::Handle;
using Error = Document::Error;

struct Node
{
    FileKind kind = FileKind::File;
    std::string data;
    std::string target;
    uint32_t mode = 0644;
    uint32_t owner = 0;
    // 0 stands for a file system that names no nodes.
    uint64_t id = 0;
    uint64_t volume = 1;
};

// A file system in memory whose every call can fail: call number fail_at fails alone (with
// fail_error), and from crash_from on every call fails, which is a power cut after the call
// before it. before_call runs first in each call, so a test can look at the state between any two.
class FakeFiles : public DocumentFiles
{
public:
    std::map<std::string, Node> nodes;
    size_t calls = 0;
    size_t fail_at = 0;
    FileError fail_error = FileError::Failed;
    size_t crash_from = 0;
    std::function<void(size_t)> before_call;
    std::vector<std::string> mutations;

    bool keeps_modes = true;
    bool read_only = false;
    size_t capacity = SIZE_MAX;
    size_t read_chunk = SIZE_MAX;
    size_t write_chunk = SIZE_MAX;
    bool zero_writes = false;
    bool read_overrun = false;
    bool unlink_fails = false;
    uint32_t pid = 7;
    uint32_t user = 0;
    std::set<std::string> held;
    std::vector<std::string> listing_extra;
    size_t names_read = 0;
    size_t stats = 0;

    FakeFiles()
    {
        nodes["/"] = Node{FileKind::Directory, "", "", 0755, 0};
        AddDir("/home");
    }

    void AddDir(const std::string& path)
    {
        if (nodes.count(path) != 0)
        {
            return;
        }
        AddDir(path.substr(0, std::max<size_t>(path.rfind('/'), 1)));
        nodes[path] = Node{FileKind::Directory, "", "", 0755, 0};
    }
    void AddFile(const std::string& path, const std::string& data, uint32_t mode = 0644)
    {
        AddDir(path.substr(0, std::max<size_t>(path.rfind('/'), 1)));
        nodes[path] = Node{FileKind::File, data, "", mode, 0};
    }
    void AddLink(const std::string& path, const std::string& target)
    {
        AddDir(path.substr(0, std::max<size_t>(path.rfind('/'), 1)));
        nodes[path] = Node{FileKind::Link, "", target, 0777, 0};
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
    std::vector<std::string> Children(const std::string& directory) const
    {
        std::vector<std::string> names;
        const std::string prefix = directory == "/" ? "/" : directory + "/";
        for (const auto& [path, node] : nodes)
        {
            if (path.size() > prefix.size() && path.compare(0, prefix.size(), prefix) == 0 &&
                path.find('/', prefix.size()) == std::string::npos)
            {
                names.push_back(path.substr(prefix.size()));
            }
        }
        return names;
    }
    // Stray temporaries are the dot files with ".tmp" at their end.
    std::vector<std::string> Temporaries(const std::string& directory) const
    {
        std::vector<std::string> found;
        for (const std::string& name : Children(directory))
        {
            if (name.size() > 5 && name[0] == '.' && name.compare(name.size() - 4, 4, ".tmp") == 0)
            {
                found.push_back(name);
            }
        }
        return found;
    }
    size_t OpenHandles() const
    {
        return open_files.size() + open_dirs.size();
    }

    FileError Resolve(const std::string& path, std::string* real) override
    {
        FileError error = Begin();
        std::string canonical;
        if (error == FileError::None)
        {
            error = Walk(path, true, &canonical);
        }
        if (error == FileError::None)
        {
            *real = canonical;
        }
        return error;
    }
    FileError Stat(const std::string& path, bool follow, FileStatus* status) override
    {
        FileError error = Begin();
        ++stats;
        std::string canonical;
        if (error == FileError::None)
        {
            error = Walk(path, follow, &canonical);
        }
        if (error == FileError::None)
        {
            const Node& node = nodes[canonical];
            status->kind = node.kind;
            status->mode = keeps_modes ? node.mode : 0644;
            status->owner = node.owner;
            status->size = node.kind == FileKind::Link ? node.target.size() : node.data.size();
            status->node = node.id;
            status->volume = node.volume;
        }
        return error;
    }

    // Descriptor numbers a test hands over, each naming the node at its path.
    std::map<int, std::string> descriptors;
    std::vector<int> adopted;
    FileError Adopt(int descriptor, Handle* handle, FileStatus* status) override
    {
        adopted.push_back(descriptor);
        FileError error = Begin();
        const auto found = descriptors.find(descriptor);
        if (error == FileError::None && (found == descriptors.end() || !nodes.count(found->second)))
        {
            error = FileError::Failed;
        }
        if (error == FileError::None)
        {
            const Node& node = nodes[found->second];
            status->kind = node.kind;
            status->size = node.data.size();
            status->node = node.id;
            status->volume = node.volume;
            *handle = next++;
            open_files[*handle] = OpenFile{found->second, 0};
        }
        return error;
    }

    FileError OpenRead(const std::string& path, Handle* handle) override
    {
        FileError error = Begin();
        std::string canonical;
        if (error == FileError::None)
        {
            error = Walk(path, true, &canonical);
        }
        if (error == FileError::None && nodes[canonical].kind != FileKind::File)
        {
            error = FileError::IsDirectory;
        }
        if (error == FileError::None)
        {
            *handle = next++;
            open_files[*handle] = OpenFile{canonical, 0};
        }
        return error;
    }
    FileError Read(Handle handle, char* buffer, size_t count, size_t* got) override
    {
        FileError error = Begin();
        if (error != FileError::None)
        {
            return error;
        }
        OpenFile& file = open_files.at(handle);
        const std::string& data = nodes[file.path].data;
        const size_t left = file.position < data.size() ? data.size() - file.position : 0;
        const size_t take = std::min({count, left, read_chunk});
        for (size_t index = 0; index < take; ++index)
        {
            buffer[index] = data[file.position + index];
        }
        file.position += take;
        *got = read_overrun ? count + 1 : take;
        return FileError::None;
    }
    FileError CreateTemp(const std::string& path, uint32_t mode, Handle* handle) override
    {
        FileError error = Begin();
        std::string canonical;
        if (error == FileError::None)
        {
            const size_t slash = path.rfind('/');
            std::string directory;
            error = Walk(path.substr(0, std::max<size_t>(slash, 1)), true, &directory);
            const std::string name = path.substr(slash + 1);
            if (error == FileError::None && nodes[directory].kind != FileKind::Directory)
            {
                error = FileError::NotDirectory;
            }
            if (error == FileError::None && read_only)
            {
                error = FileError::ReadOnly;
            }
            if (error == FileError::None && name.size() > 255)
            {
                error = FileError::Failed;
            }
            canonical = directory == "/" ? "/" + name : directory + "/" + name;
            if (error == FileError::None && nodes.count(canonical) != 0)
            {
                error = FileError::Exists;
            }
        }
        if (error == FileError::None)
        {
            Node node;
            node.mode = keeps_modes ? mode : 0644;
            nodes[canonical] = node;
            *handle = next++;
            open_files[*handle] = OpenFile{canonical, 0};
            mutations.push_back("create " + canonical);
        }
        return error;
    }
    FileError Write(Handle handle, const char* data, size_t count, size_t* written) override
    {
        FileError error = Begin();
        if (error != FileError::None)
        {
            return error;
        }
        OpenFile& file = open_files.at(handle);
        size_t take = std::min(count, write_chunk);
        if (zero_writes)
        {
            *written = 0;
            return FileError::None;
        }
        size_t used = 0;
        for (const auto& [path, node] : nodes)
        {
            used += node.data.size();
        }
        if (used + take > capacity)
        {
            return FileError::NoSpace;
        }
        nodes[file.path].data.append(data, take);
        *written = take;
        return FileError::None;
    }
    FileError SetMode(Handle handle, uint32_t mode) override
    {
        FileError error = Begin();
        if (error == FileError::None)
        {
            error = keeps_modes ? FileError::None : FileError::NotSupported;
        }
        if (error == FileError::None)
        {
            nodes[open_files.at(handle).path].mode = mode;
        }
        return error;
    }
    FileError Sync(Handle) override
    {
        return Begin();
    }
    FileError Close(Handle handle) override
    {
        // A failed close still releases the descriptor.
        const FileError error = Begin();
        open_files.erase(handle);
        return error;
    }
    FileError Rename(const std::string& from, const std::string& to) override
    {
        FileError error = Begin();
        std::string source;
        std::string target;
        if (error == FileError::None)
        {
            error = Walk(from, false, &source);
        }
        if (error == FileError::None)
        {
            const size_t slash = to.rfind('/');
            std::string directory;
            error = Walk(to.substr(0, std::max<size_t>(slash, 1)), true, &directory);
            target = (directory == "/" ? "/" : directory + "/") + to.substr(slash + 1);
        }
        if (error == FileError::None && read_only)
        {
            error = FileError::ReadOnly;
        }
        if (error == FileError::None && target.size() - target.rfind('/') - 1 > 255)
        {
            error = FileError::Failed;
        }
        if (error == FileError::None && (IsOpen(source) || IsOpen(target) || held.count(target)))
        {
            error = FileError::Busy;
        }
        if (error == FileError::None && nodes.count(target) != 0 &&
            nodes[target].kind == FileKind::Directory)
        {
            error = FileError::IsDirectory;
        }
        if (error == FileError::None && source != target)
        {
            nodes[target] = nodes[source];
            nodes.erase(source);
            mutations.push_back("rename " + source + " " + target);
        }
        return error;
    }
    FileError Unlink(const std::string& path) override
    {
        FileError error = Begin();
        std::string canonical;
        if (error == FileError::None && unlink_fails)
        {
            error = FileError::Failed;
        }
        if (error == FileError::None)
        {
            error = Walk(path, false, &canonical);
        }
        if (error == FileError::None && IsOpen(canonical))
        {
            error = FileError::Busy;
        }
        if (error == FileError::None)
        {
            nodes.erase(canonical);
            mutations.push_back("unlink " + canonical);
        }
        return error;
    }

    FileError MakeDirectory(const std::string& path, uint32_t mode) override
    {
        FileError error = Begin();
        std::string canonical;
        if (error == FileError::None)
        {
            const size_t slash = path.rfind('/');
            error = Walk(path.substr(0, std::max<size_t>(slash, 1)), true, &canonical);
            canonical = (canonical == "/" ? "/" : canonical + "/") + path.substr(slash + 1);
        }
        if (error == FileError::None && read_only)
        {
            error = FileError::ReadOnly;
        }
        if (error == FileError::None && nodes.count(canonical) != 0)
        {
            error = FileError::Exists;
        }
        if (error == FileError::None)
        {
            nodes[canonical] = Node{FileKind::Directory, "", "", mode, 0};
            mutations.push_back("mkdir " + canonical);
        }
        return error;
    }

    FileError OpenDirectory(const std::string& path, Handle* handle) override
    {
        FileError error = Begin();
        std::string canonical;
        if (error == FileError::None)
        {
            error = Walk(path, true, &canonical);
        }
        if (error == FileError::None && nodes[canonical].kind != FileKind::Directory)
        {
            error = FileError::NotDirectory;
        }
        if (error == FileError::None)
        {
            OpenDir directory;
            directory.names = Children(canonical);
            std::reverse(directory.names.begin(), directory.names.end());
            for (const std::string& name : listing_extra)
            {
                directory.names.push_back(name);
            }
            *handle = next++;
            open_dirs[*handle] = directory;
        }
        return error;
    }
    FileError ReadName(Handle handle, std::string* name, bool* end) override
    {
        const FileError error = Begin();
        if (error != FileError::None)
        {
            return error;
        }
        ++names_read;
        OpenDir& directory = open_dirs.at(handle);
        *end = directory.position >= directory.names.size();
        if (!*end)
        {
            *name = directory.names[directory.position++];
        }
        return FileError::None;
    }
    FileError CloseDirectory(Handle handle) override
    {
        open_dirs.erase(handle);
        return FileError::None;
    }

    uint32_t ProcessId() override
    {
        return pid;
    }
    uint32_t CurrentUser() override
    {
        return user;
    }

private:
    struct OpenFile
    {
        std::string path;
        size_t position = 0;
    };
    struct OpenDir
    {
        std::vector<std::string> names;
        size_t position = 0;
    };

    std::map<Handle, OpenFile> open_files;
    std::map<Handle, OpenDir> open_dirs;
    Handle next = 1;

    FileError Begin()
    {
        ++calls;
        if (before_call)
        {
            before_call(calls);
        }
        if (crash_from != 0 && calls >= crash_from)
        {
            return FileError::Failed;
        }
        return fail_at == calls ? fail_error : FileError::None;
    }
    bool IsOpen(const std::string& path) const
    {
        for (const auto& [handle, file] : open_files)
        {
            if (file.path == path)
            {
                return true;
            }
        }
        return false;
    }

    static std::deque<std::string> Split(const std::string& path)
    {
        std::deque<std::string> parts;
        size_t start = 0;
        while (start <= path.size())
        {
            size_t end = path.find('/', start);
            end = end == std::string::npos ? path.size() : end;
            if (end > start)
            {
                parts.push_back(path.substr(start, end - start));
            }
            start = end + 1;
        }
        return parts;
    }

    // The place a name comes to with every folder resolved and the last name resolved when
    // follow_last: *canonical is set when the name exists, or when only its last part is missing
    // (then NotFound).
    FileError Walk(const std::string& path, bool follow_last, std::string* canonical)
    {
        std::deque<std::string> parts = Split(path);
        std::vector<std::string> stack;
        int links = 0;
        const auto join = [&stack]
        {
            std::string joined;
            for (const std::string& part : stack)
            {
                joined += "/" + part;
            }
            return joined.empty() ? std::string("/") : joined;
        };
        while (!parts.empty())
        {
            const std::string part = parts.front();
            parts.pop_front();
            if (part == ".")
            {
                continue;
            }
            if (part == "..")
            {
                if (!stack.empty())
                {
                    stack.pop_back();
                }
                continue;
            }
            const std::string folder = join();
            if (nodes[folder].kind != FileKind::Directory)
            {
                return FileError::NotDirectory;
            }
            const std::string current = (folder == "/" ? "" : folder) + "/" + part;
            const bool last = parts.empty();
            const auto found = nodes.find(current);
            if (found == nodes.end())
            {
                if (last)
                {
                    *canonical = current;
                }
                return FileError::NotFound;
            }
            if (found->second.kind == FileKind::Link && (!last || follow_last))
            {
                if (++links > 8)
                {
                    return FileError::Loop;
                }
                const std::string target = found->second.target;
                if (!target.empty() && target[0] == '/')
                {
                    stack.clear();
                }
                const std::deque<std::string> more = Split(target);
                for (auto it = more.rbegin(); it != more.rend(); ++it)
                {
                    parts.push_front(*it);
                }
                continue;
            }
            stack.push_back(part);
        }
        *canonical = join();
        return FileError::None;
    }
};

} // namespace FeatherOS::UI::TestFiles

#endif
