#ifndef FEATHEROS_TESTS_SCREENSHOT_FAKE_FILES_H
#define FEATHEROS_TESTS_SCREENSHOT_FAKE_FILES_H

#include "user/screenshot/saver.h"

#include <algorithm>
#include <cerrno>
#include <fcntl.h>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace FakeScreenshot
{

// A flat tree with POSIX's open and rename. After `die_after` calls the machine is gone: nothing
// more takes effect.
class FakeFiles final : public FeatherOS::Screenshot::Files
{
public:
    struct Node
    {
        bool directory = false;
        std::string data;
    };

    std::map<std::string, Node> nodes = {{"/home/u", {true, ""}}};
    std::set<pid_t> alive;
    std::vector<std::string> calls;
    int die_after = -1;
    std::map<std::string, int> fail; // by call name
    size_t write_limit = 0;

    int MakeDirectory(const char* path, mode_t) override
    {
        if (int error = Enter("mkdir"))
        {
            return error;
        }
        if (nodes.count(path) != 0)
        {
            return EEXIST;
        }
        nodes[path] = {true, ""};
        return 0;
    }

    int List(const char* path, std::vector<std::string>* names) override
    {
        if (int error = Enter("list"))
        {
            return error;
        }
        const std::string prefix = std::string(path) + "/";
        for (const auto& [name, node] : nodes)
        {
            if (name.starts_with(prefix) && name.find('/', prefix.size()) == std::string::npos)
            {
                names->push_back(name.substr(prefix.size()));
            }
        }
        return 0;
    }

    int Probe(pid_t pid) override
    {
        if (int error = Enter("probe"))
        {
            return error;
        }
        return alive.count(pid) != 0 ? 0 : ESRCH;
    }

    int Open(const char* path, int flags, mode_t, int* descriptor) override
    {
        if (int error = Enter("open"))
        {
            return error;
        }
        const std::string name = path;
        const auto parent = nodes.find(name.substr(0, name.rfind('/')));
        if (parent == nodes.end())
        {
            return ENOENT;
        }
        if (!parent->second.directory)
        {
            return ENOTDIR;
        }
        if (nodes.count(name) != 0 && (flags & O_CREAT) != 0 && (flags & O_EXCL) != 0)
        {
            return EEXIST;
        }
        if (nodes.count(name) == 0 && (flags & O_CREAT) == 0)
        {
            return ENOENT;
        }
        nodes[name] = {false, ""};
        *descriptor = ++m_next;
        m_open[*descriptor] = name;
        return 0;
    }

    int Write(int descriptor, const uint8_t* bytes, size_t count, size_t* written) override
    {
        *written = 0;
        if (int error = Enter("write"))
        {
            return error;
        }
        *written = write_limit != 0 ? std::min(write_limit, count) : count;
        nodes[m_open.at(descriptor)].data.append(reinterpret_cast<const char*>(bytes), *written);
        return 0;
    }

    int Close(int descriptor) override
    {
        const int error = Enter("close");
        m_open.erase(descriptor);
        return error;
    }

    int Unlink(const char* path) override
    {
        if (int error = Enter("unlink"))
        {
            return error;
        }
        return nodes.erase(path) != 0 ? 0 : ENOENT;
    }

    int Rename(const char* from, const char* to) override
    {
        if (int error = Enter("rename"))
        {
            return error;
        }
        const auto source = nodes.find(from);
        if (source == nodes.end())
        {
            return ENOENT;
        }
        nodes[to] = source->second;
        nodes.erase(from);
        return 0;
    }

    size_t OpenCount() const
    {
        return m_open.size();
    }

private:
    int Enter(const std::string& call)
    {
        if (die_after >= 0 && static_cast<int>(calls.size()) >= die_after)
        {
            return EIO;
        }
        calls.push_back(call);
        const auto found = fail.find(call);
        return found != fail.end() ? found->second : 0;
    }

    std::map<int, std::string> m_open;
    int m_next = 2;
};

} // namespace FakeScreenshot

#endif
