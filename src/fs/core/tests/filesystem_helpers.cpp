// SPDX-License-Identifier: MIT OR Apache-2.0
#include "tests/filesystem_helpers.h"

#include "tests/page_cache_support.h"

#include <set>
#include <random>
#include <map>
#include <iterator>
#include <algorithm>
#include <span>

namespace FeatherDisk::Tests
{

MountedFilesystem::MountedFilesystem(FilesystemType& filesystem_type, BlockDevice& volume,
                                     bool read_only)
    : type(filesystem_type), filesystem(nullptr)
{
    filesystem = Value(type.Mount(Mountable(volume), {.read_only = read_only}));
}

MountedFilesystem::~MountedFilesystem()
{
    if (filesystem != nullptr)
    {
        static_cast<void>(type.Unmount(*filesystem));
    }
}

Filesystem& MountedFilesystem::operator*()
{
    return *filesystem;
}

Filesystem* MountedFilesystem::operator->()
{
    return filesystem;
}

Result<NodeId> Walk(Filesystem& filesystem, std::string_view path)
{
    NodeId node = filesystem.Root();
    while (!path.empty())
    {
        const std::size_t separator = path.find('/');
        const std::string_view component = path.substr(0, separator);
        path =
            separator == std::string_view::npos ? std::string_view{} : path.substr(separator + 1);
        if (component.empty())
        {
            continue;
        }
        const Result<NodeId> next = filesystem.Lookup(node, component);
        if (!next)
        {
            return next;
        }
        node = *next;
    }
    return node;
}

std::pair<NodeId, std::string> Parent(Filesystem& filesystem, std::string_view path)
{
    const std::size_t separator = path.rfind('/');
    if (separator == std::string_view::npos)
    {
        return {filesystem.Root(), std::string(path)};
    }
    return {Value(Walk(filesystem, path.substr(0, separator))),
            std::string(path.substr(separator + 1))};
}

std::string ReadAll(Filesystem& filesystem, NodeId file)
{
    const Attributes attributes = Value(filesystem.GetAttributes(file));
    std::string contents(attributes.size, '\0');
    std::span<std::uint8_t> buffer(reinterpret_cast<std::uint8_t*>(contents.data()),
                                   contents.size());
    REQUIRE(Value(filesystem.Read(file, 0, buffer)) == contents.size());
    return contents;
}

NodeId WriteNewFile(Filesystem& filesystem, std::string_view path, const std::string& contents)
{
    const auto [directory, name] = Parent(filesystem, path);
    const NodeId file = Value(filesystem.Create(directory, name, 0644));
    const std::span<const std::uint8_t> data(reinterpret_cast<const std::uint8_t*>(contents.data()),
                                             contents.size());
    REQUIRE(Value(filesystem.Write(file, 0, data)) == contents.size());
    return file;
}

std::vector<std::string> List(Filesystem& filesystem, NodeId directory)
{
    std::vector<std::string> names;
    std::uint64_t cookie = 0;
    DirectoryEntry entry{};
    while (Value(filesystem.ReadDirectory(directory, cookie, entry)))
    {
        names.emplace_back(entry.name.data(), entry.name_length);
        if (entry.type == NodeType::Directory)
        {
            names.back() += '/';
        }
    }
    return names;
}

std::vector<std::string> Sorted(std::vector<std::string> names)
{
    std::sort(names.begin(), names.end());
    return names;
}

std::string Pattern(std::size_t length)
{
    std::string text(length, '\0');
    for (std::size_t index = 0; index < length; ++index)
    {
        text[index] = static_cast<char>('a' + index % 23);
    }
    return text;
}

std::string NumberedName(std::string_view stem, int number, std::size_t length)
{
    std::string name = std::string(stem) + "-" + std::to_string(number) + "-";
    while (name.size() < length)
    {
        name += static_cast<char>('a' + name.size() % 26);
    }
    return name;
}

std::span<const std::uint8_t> BytesOfText(const std::string& text)
{
    return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

std::size_t WriteAt(Filesystem& filesystem, NodeId file, std::uint64_t offset,
                    const std::string& text)
{
    return Value(filesystem.Write(file, offset, BytesOfText(text)));
}

std::string ReadAt(Filesystem& filesystem, NodeId file, std::uint64_t offset, std::size_t length)
{
    std::string text(length, '\0');
    const std::size_t count = Value(filesystem.Read(
        file, offset, std::span(reinterpret_cast<std::uint8_t*>(text.data()), text.size())));
    text.resize(count);
    return text;
}

std::uint32_t FreeBlocks(Filesystem& filesystem)
{
    return static_cast<std::uint32_t>(Value(filesystem.Statistics()).free_blocks);
}

void CheckCursorAcrossChanges(Filesystem& filesystem, NodeId directory, std::uint32_t seed,
                              std::uint32_t schedules)
{
    std::mt19937 random(seed);
    std::set<std::string> present;
    std::uint32_t made = 0;
    const auto below = [&](std::uint32_t bound)
    { return static_cast<std::uint32_t>(random()) % bound; };
    const auto add = [&]
    {
        // Short and long names, so that a freed run of slots is taken by a longer one.
        std::string name = "n" + std::to_string(made++);
        name += std::string(below(3) == 0 ? 20 + below(30) : 0, 'x');
        Value(filesystem.Create(directory, name, 0644));
        present.insert(name);
        return name;
    };
    const auto remove = [&]
    {
        const auto victim =
            std::next(present.begin(), below(static_cast<std::uint32_t>(present.size())));
        const std::string name = *victim;
        Succeeds(filesystem.Remove(directory, name));
        present.erase(victim);
        return name;
    };
    for (std::uint32_t schedule = 0; schedule < schedules; ++schedule)
    {
        while (present.size() < 12)
        {
            add();
        }
        std::set<std::string> stable = present;
        std::set<std::string> existed = present;
        std::map<std::string, int> seen;
        std::uint64_t cookie = 0;
        DirectoryEntry entry{};
        bool more = true;
        // The directory stays below 24 names, so a walk that goes on this long loops.
        for (int calls = 0; more; ++calls)
        {
            REQUIRE(calls < 2000);
            for (std::uint32_t batch = 1 + below(4); batch > 0 && more; --batch)
            {
                more = Value(filesystem.ReadDirectory(directory, cookie, entry));
                if (more)
                {
                    ++seen[std::string(entry.name.data(), entry.name_length)];
                }
            }
            for (std::uint32_t changes = calls < 40 ? below(5) : 0; changes > 0; --changes)
            {
                if (present.size() < 24 && (present.empty() || below(2) == 0))
                {
                    existed.insert(add());
                }
                else
                {
                    stable.erase(remove());
                }
            }
        }
        INFO("seed " << seed << " schedule " << schedule);
        for (const auto& [name, count] : seen)
        {
            INFO("name " << name << " given " << count << " times");
            REQUIRE(existed.contains(name));
        }
        for (const std::string& name : stable)
        {
            INFO("name " << name);
            REQUIRE(seen[name] == 1);
        }
        while (present.size() > 12)
        {
            remove();
        }
    }
}

} // namespace FeatherDisk::Tests
