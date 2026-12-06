// SPDX-License-Identifier: MIT OR Apache-2.0
// The set-ID bits of a regular file: kept by Rename and Link, and, once ClearSetIdBits returns or
// reports an error, off on the medium, or the call did not succeed. Read back by debugfs, after
// every write a crash may stop at and after losing any part of the writes not yet flushed.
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
#include <functional>
#include <memory>
#include <optional>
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

constexpr std::array<std::string_view, 5> Variants = {"1k", "ext4-csum", "ext4-nojournal", "ext3",
                                                      "ext4"};
constexpr std::array<std::string_view, 2> Journalled = {"ext3", "ext4"};

constexpr std::uint32_t SetUserAndGroup = 06755;
constexpr std::uint32_t Plain = 0755;
constexpr std::uint32_t Owner = 1000;
constexpr std::uint32_t Group = 1001;

bool HasJournal(MemoryDevice& device)
{
    return (device.Bytes()[1024 + 0x5C] & 0x04) != 0;
}

std::optional<std::uint32_t> ModeOf(MemoryDevice& device, std::string_view path)
{
    const std::string output =
        InspectWithDebugfs(device, "setid-stat", "stat " + std::string(path)).output;
    if (output.compare(0, 7, "Inode: ") != 0)
    {
        return std::nullopt;
    }
    const std::size_t at = output.find("Mode:");
    REQUIRE(at != std::string::npos);
    return static_cast<std::uint32_t>(std::strtoul(output.c_str() + at + 5, nullptr, 8));
}

Scenario Setup()
{
    return {
        Make("/f", PatternAt(0, 3000)),
        Chattr("/f", SetUserAndGroup, Owner, Group),
        Mkdir("/d"),
        Chattr("/d", 02755, std::nullopt, std::nullopt),
        Symlink("/l", "f"),
    };
}

void RequireMode(MemoryDevice& image, std::string_view path, std::uint32_t mode)
{
    INFO(path);
    const std::optional<std::uint32_t> stored = ModeOf(image, path);
    REQUIRE(stored.has_value());
    INFO("mode " << std::oct << *stored << ", wanted " << mode);
    REQUIRE(*stored == mode);
}

// The recovered state of every image a crash may leave of the volume: no set-ID bit together with
// a byte of the file that the clear was to precede.
void RequireNoBitsWithNewByte(MemoryDevice& image)
{
    const std::optional<std::uint32_t> mode = ModeOf(image, "/f");
    REQUIRE(mode.has_value());
    const Tree tree = TreeOf(image);
    const std::string& contents = tree.at("/f").contents;
    const bool overwritten = contents.compare(10, 4, "ZZZZ") == 0;
    INFO("mode " << std::oct << *mode << ", overwritten " << overwritten);
    REQUIRE(((*mode & 06000) == 0 || !overwritten));
}

void RequireSafe(MemoryDevice& crashed, bool journalled, std::string_view name,
                 const std::function<void(MemoryDevice&)>& check)
{
    if (!journalled)
    {
        const ToolRun report = RunE2fsck(crashed, name);
        INFO(report.output);
        REQUIRE(OnlyRoutineRepairs(report.output));
        check(crashed);
        return;
    }
    const Replayed replayed = ReplayBothWays(crashed, name);
    check(*replayed.ours);
    if (replayed.theirs)
    {
        check(*replayed.theirs);
    }
}

// Each combination of the writes of device that had not been flushed reaching the medium.
void ForEachLoss(MemoryDevice& device, const std::function<void(MemoryDevice&)>& use)
{
    const std::size_t count = device.UnflushedCount();
    REQUIRE(count <= 10);
    for (std::uint32_t kept = 0; kept < (1U << count); ++kept)
    {
        INFO("unflushed writes kept: " << kept << " of " << count);
        const std::unique_ptr<MemoryDevice> lossy =
            device.CopyKeeping([&](std::size_t index) { return ((kept >> index) & 1U) != 0; });
        use(*lossy);
    }
}

void OverwriteAfterClear(std::string_view variant, const std::vector<Change>& prelude,
                         std::optional<JournalLimits> limits)
{
    INFO(variant);
    const std::unique_ptr<MemoryDevice> base = Fixture(variant, Setup());
    const bool journalled = HasJournal(*base);
    std::vector<Change> parts = prelude;
    parts.push_back(ClearBits("/f"));
    parts.push_back(Put("/f", 10, "ZZZZ"));
    const Scenario scenario = {Together(parts)};
    const Reference reference = RunReference(*base, scenario, limits, false);
    for (std::uint64_t cut = reference.mounted; cut <= reference.total; ++cut)
    {
        INFO("stopped after write " << cut << " of " << reference.total);
        const Crashed crashed = RunCrashed(*base, scenario, cut, limits);
        RequireSafe(*crashed.device, journalled, "setid-cut", RequireNoBitsWithNewByte);
    }
    const std::unique_ptr<MemoryDevice> device = CopyOf(*base);
    device->TrackUnflushed();
    MountedFilesystem mounted(Ext2Type(), *device);
    if (limits)
    {
        Core(*mounted).LimitJournal(*limits);
    }
    Succeeds(Together(parts)(*mounted));
    ForEachLoss(*device, [&](MemoryDevice& lossy)
                { RequireSafe(lossy, journalled, "setid-lossy", RequireNoBitsWithNewByte); });
}

struct Cost
{
    std::uint64_t writes;
    std::uint32_t flushes;
};

Cost CostOfClear(MemoryDevice& base)
{
    const std::unique_ptr<MemoryDevice> device = CopyOf(base);
    MountedFilesystem mounted(Ext2Type(), *device);
    const std::uint64_t writes = device->write_count;
    const std::uint32_t flushes = device->flush_count;
    Succeeds(ClearBits("/f")(*mounted));
    return {device->write_count - writes, device->flush_count - flushes};
}

const std::vector<Change> DropByChown = {Chattr("/f", 0755, 1234, 4321)};
const std::vector<Change> DropByChmod = {Chattr("/f", 0777, std::nullopt, std::nullopt)};

} // namespace

TEST_CASE("the set-ID bits are stored, and Rename and Link keep them, after a remount too")
{
    for (const std::string_view variant : Variants)
    {
        INFO(variant);
        const std::unique_ptr<MemoryDevice> device = Prepared(variant);
        {
            MountedFilesystem mounted(Ext2Type(), *device);
            Filesystem& fs = *mounted;
            const NodeId user = Value(fs.Create(
                fs.Root(), "user",
                NewNode{.mode = 04755, .owner = Owner, .group = Group, .reserve = Reserve::Keep}));
            const NodeId both = Value(fs.Create(
                fs.Root(), "both",
                NewNode{.mode = 06755, .owner = Owner, .group = Group, .reserve = Reserve::Keep}));
            REQUIRE(Value(fs.GetAttributes(user)).mode == 04755);
            REQUIRE(Value(fs.GetAttributes(both)).mode == 06755);
            Succeeds(fs.Rename(fs.Root(), "user", fs.Root(), "moved", Reserve::Keep));
            Succeeds(fs.Link(both, fs.Root(), "linked", Reserve::Keep));
        }
        CheckClean(*device, "setid-kept");
        RequireMode(*device, "/moved", 04755);
        RequireMode(*device, "/both", 06755);
        RequireMode(*device, "/linked", 06755);
        {
            MountedFilesystem mounted(Ext2Type(), *device);
            Filesystem& fs = *mounted;
            REQUIRE(Value(fs.GetAttributes(Value(Walk(fs, "moved")))).mode == 04755);
            REQUIRE(Value(fs.GetAttributes(Value(Walk(fs, "linked")))).mode == 06755);
        }
    }
}

TEST_CASE("ClearSetIdBits is durable at once: losing every unflushed write keeps it")
{
    for (const std::string_view variant : Variants)
    {
        INFO(variant);
        const std::unique_ptr<MemoryDevice> base = Fixture(variant, Setup());
        const bool journalled = HasJournal(*base);
        const std::unique_ptr<MemoryDevice> device = CopyOf(*base);
        device->TrackUnflushed();
        MountedFilesystem mounted(Ext2Type(), *device);
        Filesystem& fs = *mounted;
        const NodeId file = Value(Walk(fs, "f"));
        Succeeds(fs.ClearSetIdBits(file));
        const Attributes attributes = Value(fs.GetAttributes(file));
        REQUIRE(attributes.mode == Plain);
        REQUIRE(attributes.owner == Owner);
        REQUIRE(attributes.group == Group);
        const std::unique_ptr<MemoryDevice> lost =
            device->CopyKeeping([](std::size_t) { return false; });
        RequireSafe(*lost, journalled, "setid-lost",
                    [](MemoryDevice& image) { RequireMode(image, "/f", Plain); });
        // With nothing to clear a second call writes nothing.
        const std::uint64_t writes = device->write_count;
        const std::uint32_t flushes = device->flush_count;
        Succeeds(fs.ClearSetIdBits(file));
        REQUIRE(device->write_count == writes);
        REQUIRE(device->flush_count == flushes);
    }
}

TEST_CASE("ClearSetIdBits refuses directories and links and changes nothing")
{
    for (const std::string_view variant : Variants)
    {
        INFO(variant);
        const std::unique_ptr<MemoryDevice> device = Fixture(variant, Setup());
        {
            MountedFilesystem mounted(Ext2Type(), *device);
            Filesystem& fs = *mounted;
            const std::uint64_t writes = device->write_count;
            REQUIRE(ErrorOf(fs.ClearSetIdBits(Value(Walk(fs, "d")))) == Error::InvalidArgument);
            REQUIRE(ErrorOf(fs.ClearSetIdBits(Value(Walk(fs, "l")))) == Error::InvalidArgument);
            REQUIRE(device->write_count == writes);
        }
        RequireMode(*device, "/d", 02755);
        RequireMode(*device, "/l", 0777);
        RequireMode(*device, "/f", SetUserAndGroup);
    }
}

TEST_CASE("clearing then overwriting never leaves bits with a new byte: ext2 and ext4 without a "
          "journal")
{
    for (const std::string_view variant : {"1k", "ext4-csum", "ext4-nojournal"})
    {
        OverwriteAfterClear(variant, {}, std::nullopt);
    }
}

TEST_CASE("clearing then overwriting never leaves bits with a new byte: ext3")
{
    OverwriteAfterClear("ext3", {}, std::nullopt);
}

TEST_CASE("clearing then overwriting never leaves bits with a new byte: ext4")
{
    OverwriteAfterClear("ext4", {}, std::nullopt);
}

TEST_CASE("clearing then overwriting never leaves bits with a new byte: a commit every step")
{
    for (const std::string_view variant : Journalled)
    {
        OverwriteAfterClear(variant, {}, JournalLimits{.soft = 3, .hard = 24, .committed = 32});
    }
}

TEST_CASE("a chown that drops the bits is settled by the next ClearSetIdBits: without a journal")
{
    for (const std::string_view variant : {"1k", "ext4-csum", "ext4-nojournal"})
    {
        OverwriteAfterClear(variant, DropByChown, std::nullopt);
        OverwriteAfterClear(variant, DropByChmod, std::nullopt);
    }
}

TEST_CASE("a chown that drops the bits is settled by the next ClearSetIdBits: with a journal")
{
    for (const std::string_view variant : Journalled)
    {
        OverwriteAfterClear(variant, DropByChown, std::nullopt);
        OverwriteAfterClear(variant, DropByChmod, std::nullopt);
    }
}

TEST_CASE("without a journal a failed flush fails every ClearSetIdBits until one succeeds")
{
    for (const std::string_view variant : {"1k", "ext4-nojournal"})
    {
        {
            INFO(variant);
            const std::unique_ptr<MemoryDevice> base = Fixture(variant, Setup());
            const std::unique_ptr<MemoryDevice> device = CopyOf(*base);
            device->TrackUnflushed();
            {
                MountedFilesystem mounted(Ext2Type(), *device);
                Filesystem& fs = *mounted;
                const NodeId file = Value(Walk(fs, "f"));
                device->FailFlushesAfter(device->flush_count);
                for (int attempt = 0; attempt < 3; ++attempt)
                {
                    REQUIRE(ErrorOf(fs.ClearSetIdBits(file)) == Error::Io);
                }
                // Still writable, as ext2 is after any I/O error.
                Succeeds(fs.Create(fs.Root(), "after", 0644).transform([](NodeId) {}));
                device->FailFlushesAfter(UINT64_MAX);
                Succeeds(fs.ClearSetIdBits(file));
                REQUIRE(Value(fs.GetAttributes(file)).mode == Plain);
                const std::uint32_t flushes = device->flush_count;
                Succeeds(fs.ClearSetIdBits(file));
                REQUIRE(device->flush_count == flushes);
                const std::unique_ptr<MemoryDevice> lost =
                    device->CopyKeeping([](std::size_t) { return false; });
                const ToolRun report = RunE2fsck(*lost, "setid-flush");
                REQUIRE(OnlyRoutineRepairs(report.output));
                RequireMode(*lost, "/f", Plain);
            }
        }
    }
}

TEST_CASE("with a journal a failed commit fails ClearSetIdBits, and a second call is read-only")
{
    for (const std::string_view variant : Journalled)
    {
        INFO(variant);
        const std::unique_ptr<MemoryDevice> base = Fixture(variant, Setup());
        const Cost cost = CostOfClear(*base);
        REQUIRE(cost.writes > 0);
        REQUIRE(cost.flushes > 0);
        for (std::uint64_t failing = 0; failing < cost.writes + cost.flushes; ++failing)
        {
            const bool by_write = failing < cost.writes;
            INFO((by_write ? "write " : "flush ") << (by_write ? failing : failing - cost.writes));
            const std::unique_ptr<MemoryDevice> device = CopyOf(*base);
            MountedFilesystem mounted(Ext2Type(), *device);
            Filesystem& fs = *mounted;
            const NodeId file = Value(Walk(fs, "f"));
            if (by_write)
            {
                device->FailWritesAfter(device->write_count + failing);
            }
            else
            {
                device->FailFlushesAfter(device->flush_count +
                                         (failing - cost.writes) % cost.flushes);
            }
            const Status first = fs.ClearSetIdBits(file);
            if (first)
            {
                // The failing write was past the commit: nothing to check.
                REQUIRE(!by_write);
                continue;
            }
            REQUIRE(first.error() == Error::Io);
            device->FailWritesAfter(UINT64_MAX);
            device->FailFlushesAfter(UINT64_MAX);
            REQUIRE(ErrorOf(fs.ClearSetIdBits(file)) == Error::ReadOnly);
            REQUIRE(ErrorOf(fs.ClearSetIdBits(file)) == Error::ReadOnly);
        }
    }
}

TEST_CASE("with a journal too small for the change ClearSetIdBits never succeeds")
{
    for (const std::string_view variant : Journalled)
    {
        INFO(variant);
        const std::unique_ptr<MemoryDevice> base = Fixture(variant, Setup());
        bool failed = false;
        for (std::uint32_t blocks = 1; blocks <= 8; ++blocks)
        {
            INFO("journal memory " << blocks << " blocks");
            const std::unique_ptr<MemoryDevice> device = CopyOf(*base);
            MountedFilesystem mounted(Ext2Type(), *device);
            Filesystem& fs = *mounted;
            const NodeId file = Value(Walk(fs, "f"));
            Succeeds(fs.Create(fs.Root(), "other", 0644).transform([](NodeId) {}));
            Core(fs).LimitJournalMemory(blocks);
            if (fs.ClearSetIdBits(file))
            {
                continue;
            }
            failed = true;
            for (int attempt = 0; attempt < 3; ++attempt)
            {
                REQUIRE_FALSE(fs.ClearSetIdBits(file).has_value());
            }
        }
        REQUIRE(failed);
    }
}

TEST_CASE("a commit that was not checkpointed hides the bits from a mount that cannot replay it")
{
    for (const std::string_view variant : Journalled)
    {
        INFO(variant);
        const std::unique_ptr<MemoryDevice> base = Fixture(variant, Setup());
        const std::unique_ptr<MemoryDevice> device = CopyOf(*base);
        MountedFilesystem mounted(Ext2Type(), *device);
        Filesystem& fs = *mounted;
        Succeeds(ClearBits("/f")(fs));
        Succeeds(Put("/f", 10, "ZZZZ")(fs));
        Succeeds(fs.Sync());
        REQUIRE(ActivityOf(fs).checkpoints == 0);
        const std::unique_ptr<MemoryDevice> crashed = CopyOf(*device);
        // The homes still hold the bits.
        RequireMode(*crashed, "/f", SetUserAndGroup);
        {
            MountedFilesystem readonly(Ext2Type(), *crashed, true);
            const Attributes attributes =
                Value(readonly->GetAttributes(Value(Walk(*readonly, "f"))));
            REQUIRE((attributes.mode & 06000) == 0);
            REQUIRE(attributes.mode == Plain);
            REQUIRE(Value(readonly->GetAttributes(Value(Walk(*readonly, "d")))).mode == 0755);
        }
        const std::unique_ptr<MemoryDevice> replayed = CopyOf(*crashed);
        {
            MountedFilesystem writable(Ext2Type(), *replayed);
            const Attributes attributes =
                Value(writable->GetAttributes(Value(Walk(*writable, "f"))));
            REQUIRE(attributes.mode == Plain);
            REQUIRE(Value(writable->GetAttributes(Value(Walk(*writable, "d")))).mode == 02755);
        }
        CheckClean(*replayed, "setid-replayed");
        RequireMode(*replayed, "/f", Plain);
    }
}
#endif
