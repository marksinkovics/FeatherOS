#include "user/profile_report.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>

namespace FeatherOS::Profile
{

namespace
{

std::string Hex(uint64_t value)
{
    char text[24];
    snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(value));
    return text;
}

uint64_t FileAddress(const Profile& profile, const User::ProfileRecord& record, uint32_t index)
{
    const uint64_t address = record.frames[index] - profile.header.image_base;
    return index == 0 ? address : address - 1;
}

std::string Percent(uint64_t part, uint64_t total)
{
    char text[16];
    snprintf(text, sizeof(text), "%5.1f%%",
             total == 0 ? 0.0 : 100.0 * static_cast<double>(part) / static_cast<double>(total));
    return text;
}

struct Node
{
    uint64_t count = 0;
    std::map<std::string, Node> children;
};

void PrintNode(const std::string& name, const Node& node, uint64_t total, uint64_t minimum,
               size_t depth, size_t maximum_depth, std::string* output)
{
    *output += std::string(depth * 2, ' ') + Percent(node.count, total) + " " + name + "\n";
    if (depth + 1 >= maximum_depth)
    {
        return;
    }
    std::vector<std::pair<uint64_t, const std::map<std::string, Node>::value_type*>> order;
    for (const auto& child : node.children)
    {
        if (child.second.count >= minimum)
        {
            order.emplace_back(child.second.count, &child);
        }
    }
    std::sort(order.begin(), order.end(),
              [](const auto& left, const auto& right) { return left.first > right.first; });
    for (const auto& item : order)
    {
        PrintNode(item.second->first, item.second->second, total, minimum, depth + 1, maximum_depth,
                  output);
    }
}

} // namespace

void TableSymbolizer::Add(uint64_t address, const std::string& name)
{
    entries_.emplace_back(address, name);
}

void TableSymbolizer::Finish()
{
    std::stable_sort(entries_.begin(), entries_.end(),
                     [](const auto& left, const auto& right) { return left.first < right.first; });
}

std::string TableSymbolizer::Name(uint64_t file_address) const
{
    const auto above =
        std::upper_bound(entries_.begin(), entries_.end(), file_address,
                         [](uint64_t value, const auto& entry) { return value < entry.first; });
    return above == entries_.begin() ? Hex(file_address) : std::prev(above)->second;
}

std::vector<uint8_t> Serialize(const Profile& profile)
{
    std::vector<uint8_t> bytes(sizeof(User::ProfileFileHeader) +
                               profile.records.size() * sizeof(User::ProfileRecord));
    User::ProfileFileHeader header = profile.header;
    memcpy(header.magic, User::ProfileMagic, sizeof(header.magic));
    header.record_count = profile.records.size();
    memcpy(bytes.data(), &header, sizeof(header));
    if (!profile.records.empty())
    {
        memcpy(bytes.data() + sizeof(header), profile.records.data(),
               profile.records.size() * sizeof(User::ProfileRecord));
    }
    return bytes;
}

bool Parse(const uint8_t* bytes, size_t size, Profile* profile)
{
    if (size < sizeof(User::ProfileFileHeader))
    {
        return false;
    }
    memcpy(&profile->header, bytes, sizeof(profile->header));
    if (memcmp(profile->header.magic, User::ProfileMagic, sizeof(User::ProfileMagic)) != 0 ||
        profile->header.record_count >
            (size - sizeof(User::ProfileFileHeader)) / sizeof(User::ProfileRecord))
    {
        return false;
    }
    profile->records.resize(profile->header.record_count);
    if (!profile->records.empty())
    {
        memcpy(profile->records.data(), bytes + sizeof(User::ProfileFileHeader),
               profile->records.size() * sizeof(User::ProfileRecord));
    }
    for (const User::ProfileRecord& record : profile->records)
    {
        if (record.depth == 0 || record.depth > User::ProfileMaximumFrames)
        {
            return false;
        }
    }
    return true;
}

std::vector<Entry> Aggregate(const Profile& profile, const Symbolizer& symbols)
{
    std::map<std::string, Entry> table;
    for (const User::ProfileRecord& record : profile.records)
    {
        std::set<std::string> seen;
        for (uint32_t index = 0; index < record.depth; ++index)
        {
            const std::string name = symbols.Name(FileAddress(profile, record, index));
            Entry& entry = table[name];
            entry.name = name;
            if (index == 0)
            {
                ++entry.self;
            }
            if (seen.insert(name).second)
            {
                ++entry.inclusive;
            }
        }
    }
    std::vector<Entry> entries;
    entries.reserve(table.size());
    for (auto& item : table)
    {
        entries.push_back(std::move(item.second));
    }
    std::sort(
        entries.begin(), entries.end(), [](const Entry& left, const Entry& right)
        { return left.self != right.self ? left.self > right.self : left.name < right.name; });
    return entries;
}

std::string FormatTop(const std::vector<Entry>& entries, uint64_t total, size_t count)
{
    std::string output = "samples " + std::to_string(total) + "\n\nself\n";
    for (size_t index = 0; index < entries.size() && index < count; ++index)
    {
        if (entries[index].self == 0)
        {
            break;
        }
        output += Percent(entries[index].self, total) + " " + std::to_string(entries[index].self) +
                  " " + entries[index].name + "\n";
    }
    std::vector<Entry> inclusive = entries;
    std::stable_sort(inclusive.begin(), inclusive.end(), [](const Entry& left, const Entry& right)
                     { return left.inclusive > right.inclusive; });
    output += "\ninclusive\n";
    for (size_t index = 0; index < inclusive.size() && index < count; ++index)
    {
        output += Percent(inclusive[index].inclusive, total) + " " +
                  std::to_string(inclusive[index].inclusive) + " " + inclusive[index].name + "\n";
    }
    return output;
}

std::string FormatTree(const Profile& profile, const Symbolizer& symbols, double minimum_percent,
                       size_t maximum_depth)
{
    Node root;
    for (const User::ProfileRecord& record : profile.records)
    {
        Node* node = &root;
        ++node->count;
        for (uint32_t index = record.depth; index-- > 0;)
        {
            node = &node->children[symbols.Name(FileAddress(profile, record, index))];
            ++node->count;
        }
    }
    const uint64_t total = profile.records.size();
    const auto minimum =
        static_cast<uint64_t>(static_cast<double>(total) * minimum_percent / 100.0);
    std::string output;
    PrintNode("(all samples)", root, total, minimum, 0, maximum_depth + 1, &output);
    return output;
}

std::string FormatStacks(const Profile& profile)
{
    std::map<std::vector<uint64_t>, uint64_t> stacks;
    for (const User::ProfileRecord& record : profile.records)
    {
        ++stacks[std::vector<uint64_t>(record.frames, record.frames + record.depth)];
    }
    char text[24];
    snprintf(text, sizeof(text), "%llx",
             static_cast<unsigned long long>(profile.header.image_base));
    std::string output = std::string("fprof-base ") + text + "\n";
    for (const auto& stack : stacks)
    {
        output += "fprof-stack " + std::to_string(stack.second);
        for (const uint64_t address : stack.first)
        {
            snprintf(text, sizeof(text), " %llx", static_cast<unsigned long long>(address));
            output += text;
        }
        output += '\n';
    }
    return output;
}

} // namespace FeatherOS::Profile
