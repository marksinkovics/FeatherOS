#include <catch2/catch_test_macros.hpp>

#include "user/desktop/shell/trash_state.h"
#include "user/desktop/trash/trash.h"

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop::Trash;

namespace
{

struct Node
{
    NodeKind kind = NodeKind::File;
    std::string data;
    std::string target;
};

// A file system in memory whose every call can fail: call number fail_at fails alone, and from
// crash_from on every call fails, which is a power cut after the call before it.
class FakeFiles : public Files
{
public:
    std::map<std::string, std::shared_ptr<Node>> nodes;
    std::set<std::string> mounts;
    std::vector<std::string> volumes;
    bool links = true;
    size_t calls = 0;
    size_t fail_at = 0;
    size_t crash_from = 0;
    bool partial_info = false;
    size_t listed = 0;
    std::vector<std::string> mutated;
    std::function<void(const std::string&, Error)> on_stat;
    std::function<void(const std::string&, const std::string&)> on_rename;
    std::function<void(const std::string&, const std::string&)> on_link;
    std::set<std::string> busy;

    FakeFiles()
    {
        nodes["/"] = std::make_shared<Node>(Node{NodeKind::Directory, "", ""});
        AddDir("/home");
    }

    void AddDir(const std::string& path)
    {
        if (nodes.count(path) != 0)
        {
            return;
        }
        AddDir(Parent(path));
        nodes[path] = std::make_shared<Node>(Node{NodeKind::Directory, "", ""});
    }
    void AddFile(const std::string& path, const std::string& data)
    {
        AddDir(Parent(path));
        nodes[path] = std::make_shared<Node>(Node{NodeKind::File, data, ""});
    }
    void AddLink(const std::string& path, const std::string& target)
    {
        AddDir(Parent(path));
        nodes[path] = std::make_shared<Node>(Node{NodeKind::Link, "", target});
    }
    bool Has(const std::string& path) const
    {
        return nodes.count(path) != 0;
    }
    std::string Data(const std::string& path) const
    {
        const auto it = nodes.find(path);
        return it == nodes.end() ? "<none>" : it->second->data;
    }

    std::map<std::string, std::string> Snapshot(const std::function<bool(const std::string&)>& skip)
        const
    {
        std::map<std::string, std::string> shot;
        for (const auto& [path, node] : nodes)
        {
            if (!skip(path))
            {
                shot[path] = std::to_string(static_cast<int>(node->kind)) + node->data + "|" +
                             node->target;
            }
        }
        return shot;
    }

    Error Stat(const std::string& path, bool follow, NodeKind* kind) override
    {
        Error error = Begin();
        if (error == Error::None)
        {
            std::string canonical;
            if (!Resolve(path, follow, &canonical) || nodes.count(canonical) == 0)
            {
                error = Error::NotFound;
            }
            else
            {
                *kind = nodes[canonical]->kind;
            }
        }
        if (on_stat)
        {
            on_stat(path, error);
        }
        return error;
    }
    Error MakeDirectory(const std::string& path) override
    {
        std::string place;
        Error error = Prepare(path, true, &place);
        if (error == Error::None)
        {
            nodes[place] = std::make_shared<Node>(Node{NodeKind::Directory, "", ""});
        }
        return error;
    }
    Error CreateFile(const std::string& path, const std::string& contents) override
    {
        std::string place;
        const bool crashing = crash_from != 0 && calls + 1 >= crash_from;
        Error error = Prepare(path, true, &place);
        if (error == Error::None)
        {
            nodes[place] = std::make_shared<Node>(Node{NodeKind::File, contents, ""});
        }
        else if (crashing && partial_info && Parent(path) != "" && nodes.count(Parent(path)) != 0 &&
                 nodes.count(path) == 0)
        {
            nodes[path] = std::make_shared<Node>(Node{NodeKind::File, contents.substr(0, 7), ""});
        }
        return error;
    }
    Error ReadFile(const std::string& path, size_t limit, std::string* contents) override
    {
        Error error = Begin();
        if (error != Error::None)
        {
            return error;
        }
        std::string canonical;
        if (!Resolve(path, true, &canonical) || nodes.count(canonical) == 0 ||
            nodes[canonical]->kind != NodeKind::File)
        {
            return Error::NotFound;
        }
        if (nodes[canonical]->data.size() > limit)
        {
            return Error::TooBig;
        }
        *contents = nodes[canonical]->data;
        return Error::None;
    }
    Error Rename(const std::string& from, const std::string& to) override
    {
        std::string source;
        std::string place;
        Error error = Begin();
        if (error != Error::None)
        {
            return error;
        }
        if (on_rename)
        {
            on_rename(from, to);
        }
        if (!SplitPath(from, &source) || nodes.count(source) == 0)
        {
            return Error::NotFound;
        }
        if (busy.count(source) != 0)
        {
            return Error::Busy;
        }
        if (!SplitPath(to, &place))
        {
            return Error::NotFound;
        }
        if (Device(source) != Device(place))
        {
            return Error::CrossDevice;
        }
        const auto target = nodes.find(place);
        if (target != nodes.end())
        {
            return Error::Exists;
        }
        mutated.push_back(source);
        mutated.push_back(place);
        std::map<std::string, std::shared_ptr<Node>> moved;
        for (const auto& [path, node] : nodes)
        {
            if (path == source || path.compare(0, source.size() + 1, source + "/") == 0)
            {
                moved[place + path.substr(source.size())] = node;
            }
        }
        for (const auto& entry : moved)
        {
            nodes.erase(source + entry.first.substr(place.size()));
        }
        for (const auto& entry : moved)
        {
            nodes[entry.first] = entry.second;
        }
        return Error::None;
    }
    Error Link(const std::string& from, const std::string& to) override
    {
        std::string source;
        std::string place;
        Error error = Begin();
        if (error != Error::None)
        {
            return error;
        }
        if (on_link)
        {
            on_link(from, to);
        }
        if (!links)
        {
            return Error::NotSupported;
        }
        if (!SplitPath(from, &source) || nodes.count(source) == 0)
        {
            return Error::NotFound;
        }
        if (nodes[source]->kind == NodeKind::Directory)
        {
            return Error::NotSupported;
        }
        if (!SplitPath(to, &place))
        {
            return Error::NotFound;
        }
        if (nodes.count(place) != 0)
        {
            return Error::Exists;
        }
        if (Device(source) != Device(place))
        {
            return Error::CrossDevice;
        }
        mutated.push_back(place);
        nodes[place] = nodes[source];
        return Error::None;
    }
    Error Unlink(const std::string& path) override
    {
        Error error = Begin();
        std::string place;
        if (error != Error::None)
        {
            return error;
        }
        if (!SplitPath(path, &place) || nodes.count(place) == 0)
        {
            return Error::NotFound;
        }
        if (nodes[place]->kind == NodeKind::Directory)
        {
            return Error::Other;
        }
        mutated.push_back(place);
        nodes.erase(place);
        return Error::None;
    }
    Error RemoveDirectory(const std::string& path) override
    {
        Error error = Begin();
        std::string place;
        if (error != Error::None)
        {
            return error;
        }
        if (!SplitPath(path, &place) || nodes.count(place) == 0)
        {
            return Error::NotFound;
        }
        if (nodes[place]->kind != NodeKind::Directory)
        {
            return Error::Other;
        }
        if (!Children(place).empty())
        {
            return Error::NotEmpty;
        }
        mutated.push_back(place);
        nodes.erase(place);
        return Error::None;
    }
    Error ListDirectory(const std::string& path,
                        const std::function<bool(const std::string&)>& visit) override
    {
        Error error = Begin();
        if (error != Error::None)
        {
            return error;
        }
        std::string canonical;
        if (!Resolve(path, true, &canonical) || nodes.count(canonical) == 0 ||
            nodes[canonical]->kind != NodeKind::Directory)
        {
            return Error::NotFound;
        }
        for (const std::string& name : Children(canonical))
        {
            ++listed;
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

private:
    static std::string Parent(const std::string& path)
    {
        const size_t slash = path.rfind('/');
        return slash == 0 ? (path == "/" ? "" : "/") : path.substr(0, slash);
    }

    Error Begin()
    {
        ++calls;
        if ((fail_at != 0 && calls == fail_at) || (crash_from != 0 && calls >= crash_from))
        {
            return Error::Other;
        }
        return Error::None;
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

    int Device(const std::string& path) const
    {
        int device = 0;
        size_t best = 0;
        for (size_t i = 0; i < volumes.size(); ++i)
        {
            const std::string& root = volumes[i];
            if ((path == root || path.compare(0, root.size() + 1, root + "/") == 0) &&
                root.size() >= best)
            {
                best = root.size();
                device = static_cast<int>(i) + 1;
            }
        }
        return device;
    }

    bool Resolve(std::string path, bool follow_last, std::string* out) const
    {
        for (int hops = 0; hops < 40; ++hops)
        {
            std::vector<std::string> parts;
            size_t start = 1;
            while (start <= path.size())
            {
                size_t end = path.find('/', start);
                if (end == std::string::npos)
                {
                    end = path.size();
                }
                if (end > start)
                {
                    parts.push_back(path.substr(start, end - start));
                }
                start = end + 1;
            }
            std::string current;
            bool restarted = false;
            for (size_t i = 0; i < parts.size() && !restarted; ++i)
            {
                const std::string next = current + "/" + parts[i];
                const auto it = nodes.find(next);
                const bool last = i + 1 == parts.size();
                if (it != nodes.end() && it->second->kind == NodeKind::Link &&
                    (!last || follow_last))
                {
                    std::string rest;
                    for (size_t j = i + 1; j < parts.size(); ++j)
                    {
                        rest += "/" + parts[j];
                    }
                    path = it->second->target + rest;
                    restarted = true;
                }
                else
                {
                    if (!last && (it == nodes.end() || it->second->kind != NodeKind::Directory))
                    {
                        return false;
                    }
                    current = next;
                }
            }
            if (!restarted)
            {
                *out = current.empty() ? "/" : current;
                return true;
            }
        }
        return false;
    }

    // The canonical path a new name would have, its folder resolved through links.
    bool SplitPath(const std::string& path, std::string* canonical) const
    {
        const size_t slash = path.rfind('/');
        const std::string folder = slash == 0 ? "/" : path.substr(0, slash);
        std::string resolved;
        if (!Resolve(folder, true, &resolved) || nodes.count(resolved) == 0 ||
            nodes.at(resolved)->kind != NodeKind::Directory)
        {
            return false;
        }
        *canonical = (resolved == "/" ? "" : resolved) + path.substr(slash);
        return true;
    }

    Error Prepare(const std::string& path, bool must_be_new, std::string* place)
    {
        Error error = Begin();
        if (error != Error::None)
        {
            return error;
        }
        if (!SplitPath(path, place))
        {
            return Error::NotFound;
        }
        if (must_be_new && nodes.count(*place) != 0)
        {
            return Error::Exists;
        }
        mutated.push_back(*place);
        return Error::None;
    }
};

const std::string Home = "/home";
const std::string Items = "/home/.trash/files/";
const std::string Infos = "/home/.trash/info/";

std::string InfoText(const std::string& origin)
{
    return FormatInfo(origin, "2026-11-30T12:00:00");
}

void AddTrashed(FakeFiles& fake, const std::string& name, const std::string& origin,
                const std::string& data)
{
    fake.AddFile(Items + name, data);
    fake.AddFile(Infos + name + ".info", InfoText(origin));
}

bool InsideTrash(const std::string& path)
{
    return path.compare(0, Items.size(), Items) == 0 || path.compare(0, Infos.size(), Infos) == 0;
}

Result NoCancel(Trash& trash, EmptyReport* report)
{
    return trash.Empty([] { return false; }, report);
}

} // namespace

TEST_CASE("percent-encoding keeps a newline in a name from adding a line", "[trash]")
{
    const std::string path = std::string("/home/x\npath=/etc/init.d/evil");
    const std::string encoded = EncodePath(path);
    CHECK(encoded.find('\n') == std::string::npos);
    CHECK(encoded == "/home/x%0Apath%3D/etc/init.d/evil");
    std::string back;
    REQUIRE(DecodePath(encoded, &back));
    CHECK(back == path);

    const std::string odd = std::string("/h/%41 \xFF\xC3(\x01", 11);
    REQUIRE(DecodePath(EncodePath(odd), &back));
    CHECK(back == odd);

    const Info info = ParseInfo(FormatInfo(path, "2026-11-30T12:00:00"));
    CHECK(info.has_path);
    CHECK(info.origin == path);
    CHECK(info.date == "2026-11-30T12:00:00");
}

TEST_CASE("decoding refuses a bad escape and a raw control byte", "[trash]")
{
    std::string out = "kept";
    CHECK_FALSE(DecodePath("/a%", &out));
    CHECK_FALSE(DecodePath("/a%4", &out));
    CHECK_FALSE(DecodePath("/a%zz", &out));
    CHECK_FALSE(DecodePath("/a\nb", &out));
    CHECK_FALSE(DecodePath(std::string_view("/a\0b", 4), &out));
    CHECK(out == "kept");
    CHECK(DecodePath("/a%2fb%2F", &out));
    CHECK(out == "/a/b/");
    CHECK(DecodePath("/a%00b", &out));
    CHECK(out.size() == 4);
}

TEST_CASE("the info file of a hostile name has two lines and its true origin", "[trash]")
{
    FakeFiles fake;
    // A folder named "d", newline, "path=" makes the origin read as a second path= line.
    const std::string origin = "/home/d\npath=/etc/init.d/evil";
    fake.AddFile(origin, "DATA");
    fake.AddDir("/etc/init.d");
    Trash trash(fake, Home);
    std::string put;
    REQUIRE(trash.Put(origin, "2026-11-30T12:00:00", &put).Ok());
    CHECK(put == "evil");
    const std::string text = fake.Data(Infos + "evil.info");
    CHECK(std::count(text.begin(), text.end(), '\n') == 2);
    CHECK(text.rfind("path=/home/d%0Apath%3D/etc/init.d/evil\n", 0) == 0);
    CHECK(ParseInfo(text).origin == origin);

    std::string restored;
    REQUIRE(trash.Restore(put, &restored).Ok());
    CHECK(restored == origin);
    CHECK(fake.Data(origin) == "DATA");
    CHECK_FALSE(fake.Has("/etc/init.d/evil"));
    CHECK_FALSE(fake.Has("/home/d"));
    CHECK_FALSE(fake.Has(Items + "evil"));
    CHECK_FALSE(fake.Has(Infos + "evil.info"));

    // A name with a newline of its own, with nothing after it that looks like a field.
    fake.AddFile("/home/x\ndate=1\n", "DATA");
    REQUIRE(trash.Put("/home/x\ndate=1\n", "2026-11-30T12:00:00", &put).Ok());
    const Info info = ParseInfo(fake.Data(Infos + put + ".info"));
    CHECK(info.origin == "/home/x\ndate=1\n");
    CHECK(info.date == "2026-11-30T12:00:00");
}

TEST_CASE("put writes the info file first, then moves the item", "[trash]")
{
    FakeFiles fake;
    fake.AddFile("/home/doc.txt", "DATA");
    bool info_there = false;
    fake.on_rename = [&](const std::string& from, const std::string&)
    {
        if (from == "/home/doc.txt")
        {
            info_there = fake.Has(Infos + "doc.txt.info");
        }
    };
    Trash trash(fake, Home);
    std::string name;
    REQUIRE(trash.Put("/home/doc.txt", "2026-11-30T12:00:00", &name).Ok());
    CHECK(info_there);
    CHECK(name == "doc.txt");
    CHECK(fake.Data(Items + "doc.txt") == "DATA");
    CHECK(fake.Data(Infos + "doc.txt.info") ==
          "path=/home/doc.txt\ndate=2026-11-30T12:00:00\n");
    CHECK_FALSE(fake.Has("/home/doc.txt"));
}

TEST_CASE("a name in use gets a number", "[trash]")
{
    FakeFiles fake;
    Trash trash(fake, Home);
    std::vector<std::string> names;
    for (int i = 0; i < 3; ++i)
    {
        fake.AddFile("/home/a.txt", "DATA" + std::to_string(i));
        std::string name;
        REQUIRE(trash.Put("/home/a.txt", "", &name).Ok());
        names.push_back(name);
    }
    CHECK(names == std::vector<std::string>{"a.txt", "a.txt 2", "a.txt 3"});
    CHECK(fake.Data(Items + "a.txt 3") == "DATA2");
    // An item left without its info, or an info without its item, holds its name too.
    fake.AddFile(Items + "b", "orphan");
    fake.AddFile("/home/b", "NEW");
    std::string name;
    REQUIRE(trash.Put("/home/b", "", &name).Ok());
    CHECK(name == "b 2");
    CHECK(fake.Data(Items + "b") == "orphan");
}

TEST_CASE("put refuses the places it must", "[trash]")
{
    FakeFiles fake;
    fake.AddDir("/home/.trash/files");
    fake.AddDir("/home/.trash/info");
    fake.AddFile("/home/.trash/files/x", "DATA");
    fake.AddFile("/system/hello", "S");
    fake.AddFile("/proc/mounts", "S");
    fake.AddFile("/dev/null", "S");
    fake.AddDir("/mnt/usb");
    fake.AddDir("/data");
    fake.mounts.insert("/mnt/usb");
    Trash trash(fake, Home);
    std::string name;
    for (const char* path : {"/", "/home", "/home/.trash", "/home/.trash/files",
                             "/home/.trash/files/x", "/system", "/system/hello", "/proc",
                             "/proc/mounts", "/dev", "/dev/null", "/mnt/usb"})
    {
        INFO(path);
        CHECK(trash.Put(path, "", &name).status == Status::Refused);
    }
    for (const char* path : {"home/x", "", "/a/../b", "/a//b", "/a/./b", "/a/b/", "/home/doc/.."})
    {
        INFO(path);
        CHECK(trash.Put(path, "", &name).status == Status::BadPath);
    }
    CHECK(trash.Put(std::string("/home/a\0b", 9), "", &name).status == Status::BadPath);
    CHECK(trash.Put("/home/missing", "", &name).status == Status::NotFound);
    CHECK(trash.Put("/data", "", &name).Ok());
    CHECK(Trash(fake, "home").Put("/data", "", &name).status == Status::BadHome);
    fake.AddFile("/home/" + std::string(241, 'n'), "L");
    CHECK(trash.Put("/home/" + std::string(241, 'n'), "", &name).status == Status::NameTooLong);
}

TEST_CASE("put onto another file system is refused and leaves nothing behind", "[trash]")
{
    FakeFiles fake;
    fake.volumes = {"/mnt"};
    fake.AddFile("/mnt/doc.txt", "DATA");
    Trash trash(fake, Home);
    std::string name;
    const Result result = trash.Put("/mnt/doc.txt", "", &name);
    CHECK(result.status == Status::CrossDevice);
    CHECK(fake.Data("/mnt/doc.txt") == "DATA");
    CHECK_FALSE(fake.Has(Infos + "doc.txt.info"));
    fake.busy.insert("/mnt/doc.txt");
    fake.volumes.clear();
    CHECK(trash.Put("/mnt/doc.txt", "", &name).status == Status::Busy);
    CHECK_FALSE(fake.Has(Infos + "doc.txt.info"));
}

TEST_CASE("put refuses a trash whose folder is a link", "[trash]")
{
    FakeFiles fake;
    fake.AddDir("/elsewhere");
    fake.AddDir("/home/.trash");
    fake.AddLink("/home/.trash/files", "/elsewhere");
    fake.AddFile("/home/doc.txt", "DATA");
    Trash trash(fake, Home);
    std::string name;
    CHECK(trash.Put("/home/doc.txt", "", &name).status == Status::BadLayout);
    EmptyReport report;
    CHECK(NoCancel(trash, &report).status == Status::BadLayout);
    CHECK(fake.Data("/home/doc.txt") == "DATA");
}

TEST_CASE("restore refuses a forged, relative or non-normal origin", "[trash]")
{
    const std::vector<std::string> forged = {
        "path=etc/passwd\n",
        "path=\n",
        "path=/a/../etc/passwd\n",
        "path=/a/./b\n",
        "path=/a//b\n",
        "path=/a/b/\n",
        "path=/\n",
        "path=/home\n",
        "path=/home/.trash\n",
        "path=/home/.trash/files/other\n",
        "path=/system/x\n",
        "path=/proc/x\n",
        "path=/dev/x\n",
        "path=/mnt/usb\n",
        "path=/a%00b\n",
        "path=/a%zz\n",
        "path=/a\x01" "b\n",
        "date=2026-11-30\n",
        "",
    };
    for (const std::string& text : forged)
    {
        FakeFiles fake;
        fake.AddDir("/mnt/usb");
        fake.mounts.insert("/mnt/usb");
        fake.AddFile(Items + "item", "DATA");
        fake.AddFile(Infos + "item.info", text);
        const auto before = fake.Snapshot([](const std::string&) { return false; });
        Trash trash(fake, Home);
        std::string restored;
        INFO(text);
        const Result result = trash.Restore("item", &restored);
        CHECK_FALSE(result.Ok());
        CHECK(before == fake.Snapshot([](const std::string&) { return false; }));
    }
}

TEST_CASE("restore refuses names that are not names", "[trash]")
{
    FakeFiles fake;
    Trash trash(fake, Home);
    std::string restored;
    for (const char* name : {"", ".", "..", "a/b", "../x", "/etc/passwd"})
    {
        INFO(name);
        CHECK(trash.Restore(name, &restored).status == Status::BadName);
    }
    CHECK(trash.Restore("nothing", &restored).status == Status::NoInfo);
    fake.AddFile(Infos + "x.info", InfoText("/home/x"));
    CHECK(trash.Restore("x", &restored).status == Status::NoItem);
    fake.AddFile(Infos + "big.info", "path=/home/big\n" + std::string(5000, 'a'));
    CHECK(trash.Restore("big", &restored).status == Status::BadInfo);
}

TEST_CASE("restore puts the item back and removes its info", "[trash]")
{
    FakeFiles fake;
    fake.AddDir("/home/work");
    AddTrashed(fake, "doc.txt", "/home/work/doc.txt", "DATA");
    Trash trash(fake, Home);
    std::string restored;
    REQUIRE(trash.Restore("doc.txt", &restored).Ok());
    CHECK(restored == "/home/work/doc.txt");
    CHECK(fake.Data("/home/work/doc.txt") == "DATA");
    CHECK_FALSE(fake.Has(Items + "doc.txt"));
    CHECK_FALSE(fake.Has(Infos + "doc.txt.info"));
}

TEST_CASE("restore onto an existing place adds a suffix and overwrites nothing", "[trash]")
{
    for (const bool links : {true, false})
    {
        FakeFiles fake;
        fake.links = links;
        fake.AddFile("/home/work/doc.txt", "OLD");
        fake.AddFile("/home/work/doc.txt (restored)", "OLD2");
        fake.AddLink("/home/work/dangling", "/nowhere");
        AddTrashed(fake, "doc.txt", "/home/work/doc.txt", "DATA");
        AddTrashed(fake, "dangling", "/home/work/dangling", "LINKDATA");
        Trash trash(fake, Home);
        std::string restored;
        REQUIRE(trash.Restore("doc.txt", &restored).Ok());
        CHECK(restored == "/home/work/doc.txt (restored) 2");
        CHECK(fake.Data("/home/work/doc.txt") == "OLD");
        CHECK(fake.Data("/home/work/doc.txt (restored)") == "OLD2");
        CHECK(fake.Data(restored) == "DATA");
        REQUIRE(trash.Restore("dangling", &restored).Ok());
        CHECK(restored == "/home/work/dangling (restored)");
        CHECK(fake.nodes["/home/work/dangling"]->target == "/nowhere");
    }
}

TEST_CASE("a file that appears between the check and the move is not overwritten", "[trash]")
{
    for (const bool links : {true, false})
    {
        for (const bool directory : {false, true})
        {
            FakeFiles fake;
            fake.links = links;
            fake.AddDir("/home/work");
            const std::string origin = "/home/work/doc.txt";
            if (directory)
            {
                fake.AddDir(Items + "doc.txt");
                fake.AddFile(Items + "doc.txt/in", "DATA");
                fake.AddFile(Infos + "doc.txt.info", InfoText(origin));
            }
            else
            {
                AddTrashed(fake, "doc.txt", origin, "DATA");
            }
            int looks = 0;
            fake.on_stat = [&](const std::string& path, Error error)
            {
                // After the first look that finds the place free: someone makes the file.
                if (path == origin && error == Error::NotFound && ++looks == 1)
                {
                    fake.AddFile(origin, "RACE");
                }
            };
            Trash trash(fake, Home);
            std::string restored;
            INFO("links " << links << " directory " << directory);
            REQUIRE(trash.Restore("doc.txt", &restored).Ok());
            CHECK(fake.Data(origin) == "RACE");
            CHECK(restored == origin + " (restored)");
            CHECK(fake.Has(directory ? restored + "/in" : restored));
        }
    }
}

TEST_CASE("a file made in the instant before the move is not overwritten where links exist",
          "[trash]")
{
    FakeFiles fake;
    fake.AddDir("/home/work");
    const std::string origin = "/home/work/doc.txt";
    AddTrashed(fake, "doc.txt", origin, "DATA");
    bool made = false;
    const auto race = [&](const std::string&, const std::string& to)
    {
        if (!made && to == origin)
        {
            made = true;
            fake.AddFile(origin, "RACE");
        }
    };
    fake.on_link = race;
    fake.on_rename = race;
    Trash trash(fake, Home);
    std::string restored;
    REQUIRE(trash.Restore("doc.txt", &restored).Ok());
    CHECK(made);
    CHECK(fake.Data(origin) == "RACE");
    CHECK(restored == origin + " (restored)");
    CHECK(fake.Data(restored) == "DATA");
}

TEST_CASE("a folder made in the instant before the restore's move is not replaced", "[trash]")
{
    FakeFiles fake;
    fake.AddDir("/home/work");
    const std::string origin = "/home/work/dir";
    fake.AddDir(Items + "dir");
    fake.AddFile(Infos + "dir.info", InfoText(origin));
    bool made = false;
    fake.on_rename = [&](const std::string&, const std::string& to)
    {
        if (!made && to == origin)
        {
            made = true;
            fake.AddFile(origin, "RACE");
        }
    };
    Trash trash(fake, Home);
    std::string restored;
    REQUIRE(trash.Restore("dir", &restored).Ok());
    CHECK(made);
    CHECK(fake.Data(origin) == "RACE");
    CHECK(restored == origin + " (restored)");
}

TEST_CASE("an item name taken in the instant before the move gives the next number", "[trash]")
{
    FakeFiles fake;
    fake.AddFile("/home/doc.txt", "DATA");
    bool made = false;
    fake.on_rename = [&](const std::string&, const std::string& to)
    {
        if (!made && to == Items + "doc.txt")
        {
            made = true;
            fake.AddFile(Items + "doc.txt", "RACE");
        }
    };
    Trash trash(fake, Home);
    std::string name;
    REQUIRE(trash.Put("/home/doc.txt", "2026-11-30T12:00:00", &name).Ok());
    CHECK(made);
    CHECK(name == "doc.txt 2");
    CHECK(fake.Data(Items + "doc.txt") == "RACE");
    CHECK(fake.Data(Items + "doc.txt 2") == "DATA");
    CHECK_FALSE(fake.Has(Infos + "doc.txt.info"));
    CHECK(fake.Has(Infos + "doc.txt 2.info"));
    CHECK_FALSE(fake.Has("/home/doc.txt"));
}

TEST_CASE("restore makes a missing folder again, or falls back to home", "[trash]")
{
    {
        FakeFiles fake;
        AddTrashed(fake, "doc.txt", "/data/a/b/doc.txt", "DATA");
        Trash trash(fake, Home);
        std::string restored;
        REQUIRE(trash.Restore("doc.txt", &restored).Ok());
        CHECK(restored == "/data/a/b/doc.txt");
        CHECK(fake.Data(restored) == "DATA");
    }
    {
        FakeFiles fake;
        fake.AddFile("/data/a", "a file in the way");
        AddTrashed(fake, "doc.txt", "/data/a/b/doc.txt", "DATA");
        Trash trash(fake, Home);
        std::string restored;
        REQUIRE(trash.Restore("doc.txt", &restored).Ok());
        CHECK(restored == "/home/doc.txt");
        CHECK(fake.Data("/data/a") == "a file in the way");
    }
}

TEST_CASE("restore through a link in the folder's path", "[trash]")
{
    FakeFiles fake;
    fake.AddDir("/real");
    fake.AddLink("/home/work", "/real");
    AddTrashed(fake, "doc.txt", "/home/work/doc.txt", "DATA");
    Trash trash(fake, Home);
    std::string restored;
    REQUIRE(trash.Restore("doc.txt", &restored).Ok());
    CHECK(fake.Data("/real/doc.txt") == "DATA");
}

TEST_CASE("restore reports a missing item and keeps the info", "[trash]")
{
    FakeFiles fake;
    fake.AddFile(Infos + "ghost.info", InfoText("/home/ghost"));
    Trash trash(fake, Home);
    std::string restored;
    CHECK(trash.Restore("ghost", &restored).status == Status::NoItem);
    CHECK(fake.Has(Infos + "ghost.info"));
}

TEST_CASE("list reads one entry for a limit of one", "[trash]")
{
    FakeFiles fake;
    for (int i = 0; i < 50; ++i)
    {
        AddTrashed(fake, "f" + std::to_string(i), "/home/f" + std::to_string(i), "D");
    }
    Trash trash(fake, Home);
    std::vector<Entry> entries;
    fake.listed = 0;
    REQUIRE(trash.List(1, &entries).Ok());
    CHECK(entries.size() == 1);
    CHECK(fake.listed == 1);
    CHECK(entries[0].has_item);
    CHECK(entries[0].has_info);
    CHECK(entries[0].origin == "/home/" + entries[0].name);
    CHECK(entries[0].date == "2026-11-30T12:00:00");
}

TEST_CASE("list shows an item without info and an info without item", "[trash]")
{
    FakeFiles fake;
    AddTrashed(fake, "a", "/home/a", "D");
    fake.AddFile(Items + "b", "D");
    fake.AddFile(Infos + "c.info", InfoText("/home/c"));
    fake.AddFile(Infos + "d.info", "path=/a/../b\n");
    fake.AddFile(Infos + "stray", "x");
    fake.AddDir(Items + "e");
    Trash trash(fake, Home);
    std::vector<Entry> entries;
    REQUIRE(trash.List(512, &entries).Ok());
    REQUIRE(entries.size() == 5);
    CHECK(entries[0].name == "a");
    CHECK(entries[1].name == "b");
    CHECK(entries[1].has_item);
    CHECK_FALSE(entries[1].has_info);
    CHECK(entries[1].origin.empty());
    CHECK(entries[2].name == "c");
    CHECK_FALSE(entries[2].has_item);
    CHECK(entries[2].has_info);
    CHECK(entries[2].origin == "/home/c");
    CHECK(entries[3].name == "d");
    CHECK(entries[3].origin.empty());
    CHECK(entries[4].name == "e");
    CHECK(entries[4].kind == NodeKind::Directory);
}

TEST_CASE("a listing is bounded at 512 entries and reads at most 4096 names", "[trash]")
{
    FakeFiles fake;
    for (int i = 0; i < 5000; ++i)
    {
        fake.AddFile(Infos + "n" + std::to_string(i) + ".info", InfoText("/home/n"));
    }
    fake.AddDir(Items);
    Trash trash(fake, Home);
    std::vector<Entry> entries;
    REQUIRE(trash.List(100000, &entries).Ok());
    CHECK(entries.size() == MaxListEntries);
    CHECK(fake.listed <= MaxListedNames);
}

TEST_CASE("empty removes everything below the two folders", "[trash]")
{
    FakeFiles fake;
    AddTrashed(fake, "a", "/home/a", "D");
    fake.AddDir(Items + "tree/sub/deeper");
    fake.AddFile(Items + "tree/sub/deeper/f", "D");
    fake.AddFile(Items + "tree/g", "D");
    fake.AddFile(Infos + "tree.info", InfoText("/home/tree"));
    fake.AddFile(Items + "orphan", "D");
    fake.AddFile(Infos + "gone.info", InfoText("/home/gone"));
    fake.AddFile(Infos + "stray", "x");
    fake.AddFile("/home/keep.txt", "KEEP");
    Trash trash(fake, Home);
    EmptyReport report;
    REQUIRE(NoCancel(trash, &report).Ok());
    CHECK(report.removed == 5);
    CHECK(report.failed == 0);
    CHECK(fake.Has("/home/.trash/files"));
    CHECK(fake.Has("/home/.trash/info"));
    for (const auto& entry : fake.nodes)
    {
        CHECK_FALSE((InsideTrash(entry.first)));
    }
    CHECK(fake.Data("/home/keep.txt") == "KEEP");
    for (const std::string& path : fake.mutated)
    {
        CHECK(InsideTrash(path));
    }
}

TEST_CASE("empty removes a link and does not follow it", "[trash]")
{
    FakeFiles fake;
    fake.AddFile("/outside/keep.txt", "KEEP");
    fake.AddFile("/outside/sub/deep.txt", "KEEP");
    fake.AddLink(Items + "linkitem", "/outside");
    fake.AddFile(Infos + "linkitem.info", InfoText("/home/linkitem"));
    fake.AddDir(Items + "tree");
    fake.AddLink(Items + "tree/inner", "/outside/sub");
    fake.AddLink(Items + "tree/self", Items + "tree");
    fake.AddFile(Infos + "tree.info", InfoText("/home/tree"));
    Trash trash(fake, Home);
    EmptyReport report;
    REQUIRE(NoCancel(trash, &report).Ok());
    CHECK(fake.Data("/outside/keep.txt") == "KEEP");
    CHECK(fake.Data("/outside/sub/deep.txt") == "KEEP");
    CHECK_FALSE(fake.Has(Items + "linkitem"));
    CHECK_FALSE(fake.Has(Items + "tree"));
    CHECK(report.removed == 2);
    for (const std::string& path : fake.mutated)
    {
        CHECK(InsideTrash(path));
    }
}

TEST_CASE("empty keeps what it cannot remove and goes on", "[trash]")
{
    FakeFiles fake;
    AddTrashed(fake, "a", "/home/a", "D");
    AddTrashed(fake, "b", "/home/b", "D");
    AddTrashed(fake, "c", "/home/c", "D");
    // A folder deeper than the bound is kept whole of its deepest part; the rest goes.
    std::string deep = Items + "deep";
    fake.AddDir(deep);
    for (size_t i = 1; i < MaxDepth + 1; ++i)
    {
        deep += "/d";
        fake.AddDir(deep);
    }
    fake.AddFile(Infos + "deep.info", InfoText("/home/deep"));
    Trash trash(fake, Home);
    EmptyReport report;
    const Result result = NoCancel(trash, &report);
    CHECK(result.status == Status::TooDeep);
    CHECK(report.removed == 3);
    CHECK(report.failed == 1);
    CHECK_FALSE(fake.Has(Items + "a"));
    CHECK(fake.Has(Items + "deep"));
    CHECK(fake.Has(Infos + "deep.info"));
}

TEST_CASE("empty removes a tree as deep as the bound", "[trash]")
{
    FakeFiles fake;
    std::string deep = Items + "deep";
    fake.AddDir(deep);
    for (size_t i = 1; i < MaxDepth; ++i)
    {
        deep += "/d";
        fake.AddDir(deep);
    }
    fake.AddFile(deep + "/f", "D");
    Trash trash(fake, Home);
    EmptyReport report;
    REQUIRE(NoCancel(trash, &report).Ok());
    CHECK_FALSE(fake.Has(Items + "deep"));
}

TEST_CASE("empty asks to stop after each entry", "[trash]")
{
    FakeFiles fake;
    for (int i = 0; i < 5; ++i)
    {
        AddTrashed(fake, "f" + std::to_string(i), "/home/f", "D");
    }
    Trash trash(fake, Home);
    EmptyReport report;
    int asked = 0;
    const Result result = trash.Empty([&] { return ++asked == 2; }, &report);
    CHECK(result.status == Status::Cancelled);
    CHECK(asked == 2);
    CHECK(report.removed == 2);
    std::vector<Entry> entries;
    REQUIRE(trash.List(10, &entries).Ok());
    CHECK(entries.size() == 3);
}

TEST_CASE("empty works on thousands of entries without reading them all at once", "[trash]")
{
    FakeFiles fake;
    for (int i = 0; i < 5000; ++i)
    {
        fake.AddFile(Infos + "n" + std::to_string(i) + ".info", InfoText("/home/n"));
    }
    fake.AddDir(Items);
    Trash trash(fake, Home);
    EmptyReport report;
    REQUIRE(NoCancel(trash, &report).Ok());
    CHECK(report.removed == 5000);
    CHECK(fake.listed <= 5000 + 2);
}

TEST_CASE("empty of a trash that is not there is done", "[trash]")
{
    FakeFiles fake;
    Trash trash(fake, Home);
    EmptyReport report;
    CHECK(NoCancel(trash, &report).Ok());
    CHECK(report.removed == 0);
    CHECK(Trash(fake, "x").Empty({}, &report).status == Status::BadHome);
}

namespace
{

// Runs op against a fresh fake with call k failing alone, and again with a power cut at call k,
// for every k until op no longer reaches it.
void Sweep(const std::function<void(FakeFiles&)>& setup,
           const std::function<void(FakeFiles&, Trash&, const Result*&)>& operation,
           const std::function<void(FakeFiles&, bool completed)>& check)
{
    for (const bool crash : {false, true})
    {
        for (size_t k = 1;; ++k)
        {
            REQUIRE(k < 4000);
            FakeFiles fake;
            fake.partial_info = true;
            setup(fake);
            fake.calls = 0;
            fake.mutated.clear();
            (crash ? fake.crash_from : fake.fail_at) = k;
            Trash trash(fake, Home);
            const Result* result = nullptr;
            operation(fake, trash, result);
            const bool reached = fake.calls >= k;
            INFO("call " << k << (crash ? " crash" : " fails"));
            check(fake, result != nullptr && result->Ok());
            if (!reached)
            {
                break;
            }
        }
    }
}

// A file with DATA is at its origin, or in the trash with an info that names the origin.
void CheckNotLost(FakeFiles& fake, const std::string& origin_prefix)
{
    size_t copies = 0;
    for (const auto& [path, node] : fake.nodes)
    {
        if (node->kind != NodeKind::File || node->data != "DATA")
        {
            continue;
        }
        ++copies;
        if (path.compare(0, Items.size(), Items) == 0)
        {
            const std::string name = path.substr(Items.size(), path.find('/', Items.size()) -
                                                                   Items.size());
            INFO(path);
            REQUIRE(fake.Has(Infos + name + ".info"));
            CHECK(ParseInfo(fake.Data(Infos + name + ".info")).origin.compare(
                      0, origin_prefix.size(), origin_prefix) == 0);
        }
        else
        {
            CHECK(path.compare(0, origin_prefix.size(), origin_prefix) == 0);
        }
    }
    CHECK(copies >= 1);
}

} // namespace

TEST_CASE("put loses nothing whichever call fails or whenever the power goes", "[trash]")
{
    for (const bool links : {true, false})
    {
        std::map<std::string, std::string> before;
        Sweep(
            [&](FakeFiles& fake)
            {
                fake.links = links;
                fake.AddFile("/home/doc.txt", "DATA");
                fake.AddFile("/home/other.txt", "OTHER");
                fake.AddFile(Items + "doc.txt", "TAKEN");
                before = fake.Snapshot([](const std::string& p) { return InsideTrash(p); });
            },
            [&](FakeFiles&, Trash& trash, const Result*& result)
            {
                static Result stored;
                std::string name;
                stored = trash.Put("/home/doc.txt", "2026-11-30T12:00:00", &name);
                result = &stored;
            },
            [&](FakeFiles& fake, bool completed)
            {
                CheckNotLost(fake, "/home/doc.txt");
                CHECK(fake.Data(Items + "doc.txt") == "TAKEN");
                const auto after = fake.Snapshot(
                    [](const std::string& p) { return InsideTrash(p) || p == "/home/doc.txt" ||
                                                      p == "/home/.trash" ||
                                                      p == "/home/.trash/files" ||
                                                      p == "/home/.trash/info"; });
                auto expected = before;
                for (auto it = expected.begin(); it != expected.end();)
                {
                    it = (InsideTrash(it->first) || it->first == "/home/doc.txt" ||
                          it->first == "/home/.trash" || it->first == "/home/.trash/files" ||
                          it->first == "/home/.trash/info")
                             ? expected.erase(it)
                             : std::next(it);
                }
                CHECK(after == expected);
                if (completed)
                {
                    CHECK(fake.Data(Items + "doc.txt 2") == "DATA");
                    CHECK_FALSE(fake.Has("/home/doc.txt"));
                }
            });
    }
}

TEST_CASE("restore loses nothing and overwrites nothing whichever call fails", "[trash]")
{
    for (const int variant : {0, 1, 2})
    {
        Sweep(
            [&](FakeFiles& fake)
            {
                fake.links = variant != 1;
                fake.AddFile("/home/work/doc.txt", "OLD");
                if (variant == 2)
                {
                    fake.AddDir(Items + "doc.txt");
                    fake.AddFile(Items + "doc.txt/in", "DATA");
                    fake.AddFile(Infos + "doc.txt.info", InfoText("/home/work/doc.txt"));
                }
                else
                {
                    AddTrashed(fake, "doc.txt", "/home/work/doc.txt", "DATA");
                }
            },
            [&](FakeFiles&, Trash& trash, const Result*& result)
            {
                static Result stored;
                std::string restored;
                stored = trash.Restore("doc.txt", &restored);
                result = &stored;
            },
            [&](FakeFiles& fake, bool completed)
            {
                CHECK(fake.Data("/home/work/doc.txt") == "OLD");
                CheckNotLost(fake, "/home/work/doc.txt");
                if (completed)
                {
                    // An info that could not be removed stays as one without its item.
                    CHECK_FALSE(fake.Has(Items + "doc.txt"));
                }
                for (const std::string& path : fake.mutated)
                {
                    const bool in_work = path.compare(0, 11, "/home/work/") == 0;
                    CHECK((InsideTrash(path) || in_work));
                }
            });
    }
}

TEST_CASE("empty touches nothing outside the two folders whichever call fails", "[trash]")
{
    std::map<std::string, std::string> outside;
    const auto skip = [](const std::string& path) { return InsideTrash(path); };
    Sweep(
        [&](FakeFiles& fake)
        {
            fake.AddFile("/outside/keep.txt", "KEEP");
            fake.AddFile("/outside/sub/deep.txt", "KEEP");
            fake.AddFile("/home/doc.txt", "DOC");
            AddTrashed(fake, "a", "/home/a", "D");
            fake.AddDir(Items + "tree/sub");
            fake.AddFile(Items + "tree/sub/f", "D");
            fake.AddLink(Items + "tree/out", "/outside");
            fake.AddFile(Infos + "tree.info", InfoText("/home/tree"));
            fake.AddLink(Items + "l", "/outside/sub");
            fake.AddFile(Infos + "l.info", InfoText("/home/l"));
            fake.AddFile(Items + "orphan", "D");
            fake.AddFile(Infos + "gone.info", InfoText("/home/gone"));
            outside = fake.Snapshot(skip);
        },
        [&](FakeFiles&, Trash& trash, const Result*& result)
        {
            static Result stored;
            EmptyReport report;
            stored = NoCancel(trash, &report);
            result = &stored;
        },
        [&](FakeFiles& fake, bool completed)
        {
            CHECK(fake.Snapshot(skip) == outside);
            for (const std::string& path : fake.mutated)
            {
                CHECK(InsideTrash(path));
            }
            if (completed)
            {
                for (const auto& entry : fake.nodes)
                {
                    CHECK_FALSE(InsideTrash(entry.first));
                }
            }
        });
}

TEST_CASE("a trash left by a power cut lists, restores what it can and empties", "[trash]")
{
    // The info is written, the item not yet moved: the item is still where it was.
    FakeFiles fake;
    fake.AddFile("/home/doc.txt", "DATA");
    fake.AddFile(Infos + "doc.txt.info", InfoText("/home/doc.txt"));
    fake.AddDir(Items);
    Trash trash(fake, Home);
    std::vector<Entry> entries;
    REQUIRE(trash.List(10, &entries).Ok());
    REQUIRE(entries.size() == 1);
    CHECK_FALSE(entries[0].has_item);
    std::string restored;
    CHECK(trash.Restore("doc.txt", &restored).status == Status::NoItem);
    std::string name;
    REQUIRE(trash.Put("/home/doc.txt", "", &name).Ok());
    CHECK(name == "doc.txt 2");
    EmptyReport report;
    REQUIRE(NoCancel(trash, &report).Ok());
    CHECK(report.removed == 2);
    CHECK_FALSE(fake.Has("/home/doc.txt"));
}

TEST_CASE("every status has a sentence", "[trash]")
{
    for (int status = 0; status <= static_cast<int>(Status::Cancelled); ++status)
    {
        CHECK(std::string(Describe(static_cast<Status>(status))).size() > 3);
    }
}

TEST_CASE("the dock's trash state reads one entry", "[trash]")
{
    using FeatherOS::Desktop::Shell::ReadTrashContents;
    using FeatherOS::Desktop::Shell::TrashContents;
    {
        FakeFiles fake;
        CHECK(ReadTrashContents(fake, "") == TrashContents::Unknown);
        CHECK(ReadTrashContents(fake, Home) == TrashContents::Empty);
    }
    {
        FakeFiles fake;
        fake.AddFile("/home/doc.txt", "DATA");
        Trash trash(fake, Home);
        std::string name;
        REQUIRE(trash.Put("/home/doc.txt", "", &name).Ok());
        CHECK(ReadTrashContents(fake, Home) == TrashContents::Full);
        EmptyReport report;
        REQUIRE(NoCancel(trash, &report).Ok());
        CHECK(ReadTrashContents(fake, Home) == TrashContents::Empty);
    }
}
