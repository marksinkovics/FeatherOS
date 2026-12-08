// SPDX-License-Identifier: MIT OR Apache-2.0
// Owner, group and mode a node is created with, and what SetAttributes changes of them, read back
// by debugfs after every write a crash may stop at: a name is never seen with another owner.
#include <catch2/catch_test_macros.hpp>

#include "ext/ext2_filesystem.h"
#include "fs/ext2.h"
#include "fs/filesystem.h"
#include "tests/crash_helpers.h"
#include "tests/crash_scenarios.h"
#include "tests/ext2_image.h"
#include "tests/filesystem_helpers.h"
#include "tests/memory_device.h"
#include "tests/page_cache_support.h"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <optional>
#include <ostream>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef FEATHERDISK_EXT_IMAGES
namespace
{

using namespace FeatherDisk;
using namespace FeatherDisk::Tests;
using namespace FeatherDisk::Tests::Crash;
using Ext::Ext2Type;

// Both ids need their high halves.
constexpr std::uint32_t Owner = 70000;
constexpr std::uint32_t Group = 70001;
constexpr NewNode Wanted = {.mode = 0640, .owner = Owner, .group = Group, .reserve = Reserve::Keep};

constexpr std::array<std::string_view, 5> Variants = {"1k", "ext4-csum", "ext4-nojournal", "ext3",
                                                      "ext4"};

struct Stored
{
    std::uint32_t mode;
    std::uint32_t owner;
    std::uint32_t group;
    bool operator==(const Stored&) const = default;
};

std::ostream& operator<<(std::ostream& out, const Stored& stored)
{
    return out << std::oct << stored.mode << std::dec << ' ' << stored.owner << ':' << stored.group;
}

std::optional<Stored> ParseStat(const std::string& output)
{
    if (output.compare(0, 7, "Inode: ") != 0)
    {
        return std::nullopt;
    }
    const auto number = [&](std::string_view label, int base)
    {
        const std::size_t at = output.find(label);
        REQUIRE(at != std::string::npos);
        return static_cast<std::uint32_t>(
            std::strtoul(output.c_str() + at + label.size(), nullptr, base));
    };
    return Stored{number("Mode:", 8), number("User:", 10), number("Group:", 10)};
}

std::optional<Stored> StoredOf(MemoryDevice& device, std::string_view path)
{
    return ParseStat(
        InspectWithDebugfs(device, "ownership-stat", "stat " + std::string(path)).output);
}

bool HasJournal(MemoryDevice& device)
{
    return (device.Bytes()[1024 + 0x5C] & 0x04) != 0;
}

const std::string SlowTarget(80, 't');

struct Created
{
    std::string name;
    Stored stored;
};

const std::vector<Created>& Names()
{
    static const std::vector<Created> names = {
        {"file", {0640, Owner, Group}},
        {"directory", {0640, Owner, Group}},
        {"fast", {0777, Owner, Group}},
        {"slow", {0777, Owner, Group}},
    };
    return names;
}

Scenario CreationScenario()
{
    Scenario scenario;
    scenario.push_back([](Filesystem& fs) -> Status
                       { return fs.Create(fs.Root(), "file", Wanted).transform([](NodeId) {}); });
    scenario.push_back(
        [](Filesystem& fs) -> Status
        { return fs.MakeDirectory(fs.Root(), "directory", Wanted).transform([](NodeId) {}); });
    scenario.push_back(
        [](Filesystem& fs) -> Status
        { return fs.SymbolicLink(fs.Root(), "fast", "file", Wanted).transform([](NodeId) {}); });
    scenario.push_back(
        [](Filesystem& fs) -> Status
        {
            return fs.SymbolicLink(fs.Root(), "slow", SlowTarget, Wanted).transform([](NodeId) {});
        });
    return scenario;
}

// One debugfs process for all the names; which of them exist.
std::array<bool, 4> RequireNamesOwned(MemoryDevice& image)
{
    std::vector<std::string> commands;
    for (const Created& created : Names())
    {
        commands.push_back("stat /" + created.name);
    }
    const std::vector<std::string> outputs =
        InspectEachWithDebugfs(image, "ownership-stat", commands);
    std::array<bool, 4> present{};
    for (std::size_t index = 0; index < present.size(); ++index)
    {
        const std::optional<Stored> stored = ParseStat(outputs[index]);
        if (!stored)
        {
            continue;
        }
        INFO(Names()[index].name);
        REQUIRE(*stored == Names()[index].stored);
        present[index] = true;
    }
    return present;
}

void CreationStoppedAtEveryWrite(std::string_view variant, std::optional<JournalLimits> limits)
{
    INFO(variant);
    const std::unique_ptr<MemoryDevice> base = Prepared(variant);
    const bool journalled = HasJournal(*base);
    const Scenario scenario = CreationScenario();
    const Reference reference = RunReference(*base, scenario, limits);
    const std::size_t block_size = BlockSizeOf(*base);
    std::array<bool, 4> seen{};
    const auto note = [&](const std::array<bool, 4>& present)
    {
        for (std::size_t index = 0; index < seen.size(); ++index)
        {
            seen[index] = seen[index] || present[index];
        }
    };
    for (std::uint64_t cut = reference.mounted; cut <= reference.total; ++cut)
    {
        INFO("stopped after write " << cut << " of " << reference.total);
        const Crashed crashed = RunCrashed(*base, scenario, cut, limits);
        if (!journalled)
        {
            const ToolRun report = RunE2fsck(*crashed.device, "ownership-crash");
            INFO(report.output);
            REQUIRE(OnlyRoutineRepairs(report.output));
            note(RequireNamesOwned(*crashed.device));
            continue;
        }
        const Replayed replayed = ReplayBothWays(*crashed.device, "ownership-crash");
        RequireCommittedState(replayed.tree, reference.trees, crashed.synced, block_size);
        note(RequireNamesOwned(*replayed.ours));
        if (replayed.theirs)
        {
            RequireNamesOwned(*replayed.theirs);
        }
        if (crashed.device->UnflushedCount() >= 2)
        {
            // As RequireLossyRecovery, with the owners read too.
            std::mt19937 random(static_cast<std::uint32_t>(cut) * 2654435761U);
            const std::unique_ptr<MemoryDevice> lossy =
                crashed.device->CopyKeeping([&](std::size_t) { return random() % 2 == 0; });
            ReplayByMounting(*lossy);
            CheckClean(*lossy, "ownership-lossy");
            const Tree tree = TreeOf(*lossy);
            RequireCommittedState(tree, reference.trees, crashed.synced, block_size);
            RequireNoStaleFill(tree);
            RequireNamesOwned(*lossy);
        }
    }
    for (const bool each : seen)
    {
        REQUIRE(each);
    }
}

struct Change3
{
    std::string_view label;
    AttributeChanges changes;
};

AttributeChanges Changes(std::optional<std::uint32_t> mode, std::optional<std::uint32_t> owner,
                         std::optional<std::uint32_t> group)
{
    AttributeChanges changes{};
    changes.mode = mode;
    changes.owner = owner;
    changes.group = group;
    return changes;
}

const std::array<Change3, 5>& AttributeCases()
{
    static const std::array<Change3, 5> cases = {{
        {"all three", Changes(0600, 70002, 70003)},
        {"mode", Changes(0600, std::nullopt, std::nullopt)},
        {"owner", Changes(std::nullopt, 70002, std::nullopt)},
        {"group", Changes(std::nullopt, std::nullopt, 70003)},
        {"none", Changes(std::nullopt, std::nullopt, std::nullopt)},
    }};
    return cases;
}

void AttributesStoppedAtEveryWrite(std::string_view variant, const Change3& change)
{
    INFO(variant << ", " << change.label);
    const Scenario setup = {Make("/f", "data")};
    const std::unique_ptr<MemoryDevice> base = Fixture(variant, setup);
    const bool journalled = HasJournal(*base);
    const std::optional<Stored> old_state = StoredOf(*base, "/f");
    REQUIRE(old_state.has_value());
    const Stored new_state = {
        .mode = change.changes.mode.value_or(old_state->mode),
        .owner = change.changes.owner.value_or(old_state->owner),
        .group = change.changes.group.value_or(old_state->group),
    };
    const Scenario scenario = {[&](Filesystem& fs) -> Status
                               {
                                   const Result<NodeId> node = Walk(fs, "/f");
                                   return node ? fs.SetAttributes(*node, change.changes)
                                               : std::unexpected(node.error());
                               }};
    const Reference reference = RunReference(*base, scenario, std::nullopt, false);
    bool saw_old = false;
    bool saw_new = false;
    for (std::uint64_t cut = reference.mounted; cut <= reference.total; ++cut)
    {
        INFO("stopped after write " << cut << " of " << reference.total);
        const Crashed crashed = RunCrashed(*base, scenario, cut, std::nullopt);
        Replayed replayed;
        MemoryDevice* image = crashed.device.get();
        if (journalled)
        {
            replayed = ReplayBothWays(*crashed.device, "ownership-attributes");
            image = replayed.ours.get();
            if (replayed.theirs)
            {
                const std::optional<Stored> theirs = StoredOf(*replayed.theirs, "/f");
                REQUIRE(theirs.has_value());
                INFO("e2fsck's: " << *theirs);
                REQUIRE((*theirs == *old_state || *theirs == new_state));
            }
        }
        else
        {
            const ToolRun report = RunE2fsck(*crashed.device, "ownership-attributes");
            INFO(report.output);
            REQUIRE(OnlyRoutineRepairs(report.output));
        }
        const std::optional<Stored> stored = StoredOf(*image, "/f");
        REQUIRE(stored.has_value());
        INFO("old " << *old_state << ", new " << new_state << ", got " << *stored);
        REQUIRE((*stored == *old_state || *stored == new_state));
        saw_old = saw_old || *stored == *old_state;
        saw_new = saw_new || *stored == new_state;
    }
    REQUIRE(saw_old);
    REQUIRE(saw_new);
}

} // namespace

TEST_CASE("created nodes carry their owner, group and mode, high halves included: every variant")
{
    for (const std::string_view variant : Variants)
    {
        INFO(variant);
        const std::unique_ptr<MemoryDevice> device = Prepared(variant);
        {
            MountedFilesystem mounted(Ext2Type(), Mountable(*device));
            Filesystem& fs = *mounted;
            for (const Change& change : CreationScenario())
            {
                Succeeds(change(fs));
            }
            for (const Created& created : Names())
            {
                INFO(created.name);
                const Attributes attributes =
                    Value(fs.GetAttributes(Value(Walk(fs, created.name))));
                REQUIRE(attributes.mode == created.stored.mode);
                REQUIRE(attributes.owner == created.stored.owner);
                REQUIRE(attributes.group == created.stored.group);
            }
            // The wrappers give 0:0 and a link its 0777.
            const NodeId plain = Value(fs.Create(fs.Root(), "plain", 0644));
            const NodeId folder = Value(fs.MakeDirectory(fs.Root(), "folder", 0755));
            const NodeId link = Value(fs.SymbolicLink(fs.Root(), "plain-link", "plain"));
            const std::array<std::pair<NodeId, std::uint32_t>, 3> wrapped = {
                {{plain, 0644}, {folder, 0755}, {link, 0777}}};
            for (const auto& [node, mode] : wrapped)
            {
                const Attributes attributes = Value(fs.GetAttributes(node));
                REQUIRE(attributes.mode == mode);
                REQUIRE(attributes.owner == 0);
                REQUIRE(attributes.group == 0);
            }
        }
        CheckClean(*device, "ownership-created");
        for (const bool present : RequireNamesOwned(*device))
        {
            REQUIRE(present);
        }
        REQUIRE(StoredOf(*device, "/plain") == Stored{0644, 0, 0});
        REQUIRE(StoredOf(*device, "/folder") == Stored{0755, 0, 0});
        REQUIRE(StoredOf(*device, "/plain-link") == Stored{0777, 0, 0});
    }
}

TEST_CASE("a node is never seen with another owner after any write: 1k")
{
    CreationStoppedAtEveryWrite("1k", std::nullopt);
}

TEST_CASE("a node is never seen with another owner after any write: ext4-nojournal")
{
    CreationStoppedAtEveryWrite("ext4-nojournal", std::nullopt);
}

TEST_CASE("a node is never seen with another owner after any write: ext4-csum")
{
    CreationStoppedAtEveryWrite("ext4-csum", std::nullopt);
}

TEST_CASE("a node is never seen with another owner after any write: ext3")
{
    CreationStoppedAtEveryWrite("ext3", std::nullopt);
}

TEST_CASE("a node is never seen with another owner after any write: ext4")
{
    CreationStoppedAtEveryWrite("ext4", std::nullopt);
}

TEST_CASE("a node is never seen with another owner after any write: ext3, a commit every step")
{
    CreationStoppedAtEveryWrite("ext3", JournalLimits{.soft = 3, .hard = 24, .committed = 32});
}

TEST_CASE("a node is never seen with another owner after any write: ext4, a commit every step")
{
    CreationStoppedAtEveryWrite("ext4", JournalLimits{.soft = 3, .hard = 24, .committed = 32});
}

TEST_CASE("SetAttributes leaves the old or the new owner, group and mode after any write")
{
    for (const std::string_view variant : Variants)
    {
        for (const Change3& change : AttributeCases())
        {
            AttributesStoppedAtEveryWrite(variant, change);
        }
    }
}
#endif
