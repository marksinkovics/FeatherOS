// SPDX-License-Identifier: MIT OR Apache-2.0
// The blocks a volume keeps for its superuser (s_r_blocks_count): a change made with
// Reserve::Keep stops at them, one with Reserve::Use goes on to zero, and what only frees, or runs
// at mount, needs none.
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
#include <string>
#include <string_view>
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

bool HasJournal(MemoryDevice& device)
{
    return (device.Bytes()[1024 + 0x5C] & 0x04) != 0;
}

bool HasExtents(MemoryDevice& device)
{
    // s_feature_incompat's extents bit.
    return (device.Bytes()[1024 + 0x60] & 0x40) != 0;
}

std::uint64_t ReservedBlocks(MemoryDevice& device)
{
    const std::span<std::uint8_t> bytes = device.Bytes();
    return bytes[1024 + 8] | (std::uint64_t{bytes[1024 + 9]} << 8) |
           (std::uint64_t{bytes[1024 + 10]} << 16) | (std::uint64_t{bytes[1024 + 11]} << 24);
}

// What debugfs's stats says after the label, as a number.
std::uint64_t StatsNumber(MemoryDevice& device, std::string_view label)
{
    const std::string output = RunDebugfs(device, "reserve-stats", "stats").output;
    const std::size_t at = output.find(label);
    REQUIRE(at != std::string::npos);
    return std::strtoull(output.c_str() + at + label.size(), nullptr, 10);
}

constexpr NewNode Kept = {.mode = 0644, .owner = 1000, .group = 1000, .reserve = Reserve::Keep};
constexpr NewNode Reserved = {.mode = 0644, .owner = 0, .group = 0, .reserve = Reserve::Use};

std::uint64_t Fill(Filesystem& fs, NodeId file, Reserve reserve)
{
    std::uint64_t written = 0;
    const std::string chunk = Pattern(64 * 1024);
    while (true)
    {
        const Result<std::size_t> count = fs.Write(file, written, BytesOfText(chunk), reserve);
        if (!count)
        {
            REQUIRE(count.error() == Error::NoSpace);
            break;
        }
        written += *count;
        if (*count < chunk.size())
        {
            REQUIRE(ErrorOf(fs.Write(file, written, BytesOfText("x"), reserve)) == Error::NoSpace);
            break;
        }
    }
    return written;
}

const std::string SlowTarget(100, 't');

// The volume filled by a user down to its reserve: a file to grow (four extents, when the volume
// has them), a one-block file to free, and the filler.
std::unique_ptr<MemoryDevice> FilledByUser(std::string_view variant)
{
    std::unique_ptr<MemoryDevice> device = Prepared(variant);
    const bool extents = HasExtents(*device);
    const std::uint32_t block = BlockSizeOf(*device);
    {
        MountedFilesystem mounted(Ext2Type(), *device);
        Filesystem& fs = *mounted;
        const NodeId grown = Value(fs.Create(fs.Root(), "grown", Kept));
        if (extents)
        {
            for (std::uint32_t index = 0; index < 4; ++index)
            {
                REQUIRE(Value(fs.Write(grown, std::uint64_t{index} * 2 * block, BytesOfText("x"),
                                       Reserve::Keep)) == 1);
            }
        }
        const NodeId tiny = Value(fs.Create(fs.Root(), "tiny", Kept));
        REQUIRE(Value(fs.Write(tiny, 0, BytesOfText("y"), Reserve::Keep)) == 1);
        const NodeId filler = Value(fs.Create(fs.Root(), "filler", Kept));
        REQUIRE(Fill(fs, filler, Reserve::Keep) > 0);
        REQUIRE(FreeBlocks(fs) == ReservedBlocks(*device));
    }
    CheckClean(*device, "reserve-filled");
    return device;
}

void RequireUnchanged(Filesystem& fs, const std::vector<std::string>& names, std::uint32_t free)
{
    REQUIRE(Sorted(List(fs, fs.Root())) == Sorted(names));
    REQUIRE(FreeBlocks(fs) == free);
}

} // namespace

TEST_CASE("a change with Reserve::Keep stops at the reserved blocks and changes nothing")
{
    for (const std::string_view variant : Variants)
    {
        INFO(variant);
        const std::unique_ptr<MemoryDevice> filled = FilledByUser(variant);
        const std::uint64_t reserved = ReservedBlocks(*filled);
        REQUIRE(reserved > 0);
        REQUIRE(StatsNumber(*filled, "Free blocks:") == reserved);
        REQUIRE(StatsNumber(*filled, "Reserved block count:") == reserved);

        const std::unique_ptr<MemoryDevice> device = CopyOf(*filled);
        {
            MountedFilesystem mounted(Ext2Type(), *device);
            Filesystem& fs = *mounted;
            const NodeId root = fs.Root();
            const std::vector<std::string> names = List(fs, root);
            const NodeId file = Value(Walk(fs, "tiny"));
            const auto free = static_cast<std::uint32_t>(reserved);

            REQUIRE(ErrorOf(fs.MakeDirectory(root, "folder", Kept)) == Error::NoSpace);
            RequireUnchanged(fs, names, free);
            REQUIRE(ErrorOf(fs.SymbolicLink(root, "slow", SlowTarget, Kept)) == Error::NoSpace);
            RequireUnchanged(fs, names, free);
            // A target that fits the inode takes no block.
            Succeeds(fs.SymbolicLink(root, "fast", "tiny", Kept).transform([](NodeId) {}));
            Succeeds(fs.Remove(root, "fast"));

            // Names of 200 bytes: the root's last block fills and its growth is refused.
            int created = 0;
            std::vector<std::string> after = names;
            while (true)
            {
                const std::string name = NumberedName("grow", created, 200);
                const Result<NodeId> node = fs.Create(root, name, Kept);
                if (!node)
                {
                    REQUIRE(node.error() == Error::NoSpace);
                    break;
                }
                after.push_back(name);
                ++created;
                REQUIRE(created < 100);
            }
            REQUIRE(created > 0);
            const std::string refused = NumberedName("grow", created, 200);
            RequireUnchanged(fs, after, free);
            REQUIRE(ErrorOf(fs.Link(file, root, refused, Reserve::Keep)) == Error::NoSpace);
            REQUIRE(ErrorOf(fs.MakeDirectory(root, refused, Kept)) == Error::NoSpace);
            Succeeds(fs.Rename(root, "tiny", root, "t", Reserve::Keep));
            REQUIRE(ErrorOf(fs.Rename(root, "t", root, refused, Reserve::Keep)) == Error::NoSpace);
            Succeeds(fs.Rename(root, "t", root, "tiny", Reserve::Keep));
            RequireUnchanged(fs, after, free);
            // A write that needs a new map or tree block first.
            const NodeId grown = Value(Walk(fs, "grown"));
            const std::uint64_t size = Value(fs.GetAttributes(grown)).size;
            const std::uint64_t far =
                HasExtents(*device) ? 8ULL * BlockSizeOf(*device) : 12ULL * BlockSizeOf(*device);
            REQUIRE(ErrorOf(fs.Write(grown, far, BytesOfText("z"), Reserve::Keep)) ==
                    Error::NoSpace);
            // Without a journal the gap before the write may already be zeroed and counted.
            const std::uint64_t now = Value(fs.GetAttributes(grown)).size;
            REQUIRE((now == size || now == far));
            RequireUnchanged(fs, after, free);

            // The superuser's changes take the reserve.
            Succeeds(fs.Link(file, root, refused, Reserve::Use));
            REQUIRE(FreeBlocks(fs) < free);
            Succeeds(fs.MakeDirectory(root, "folder", Reserved).transform([](NodeId) {}));
        }
        CheckClean(*device, "reserve-used");
    }
}

TEST_CASE("a refused change leaves a volume e2fsck passes, and the reserve is exact")
{
    for (const std::string_view variant : Variants)
    {
        INFO(variant);
        const std::unique_ptr<MemoryDevice> device = FilledByUser(variant);
        const std::uint64_t reserved = ReservedBlocks(*device);
        {
            MountedFilesystem mounted(Ext2Type(), *device);
            Filesystem& fs = *mounted;
            REQUIRE(ErrorOf(fs.MakeDirectory(fs.Root(), "folder", Kept)) == Error::NoSpace);
            REQUIRE(ErrorOf(fs.SymbolicLink(fs.Root(), "slow", SlowTarget, Kept)) ==
                    Error::NoSpace);
        }
        CheckClean(*device, "reserve-refused");
        REQUIRE(StatsNumber(*device, "Free blocks:") == reserved);
    }
}

TEST_CASE("a refused tree or indirect block takes the data block of the write back")
{
    for (const std::string_view variant : Variants)
    {
        INFO(variant);
        const std::unique_ptr<MemoryDevice> filled = FilledByUser(variant);
        const bool extents = HasExtents(*filled);
        const bool journalled = HasJournal(*filled);
        const std::uint32_t block = BlockSizeOf(*filled);
        const std::uint64_t reserved = ReservedBlocks(*filled);
        // One block above the reserve: the data block fits, the map or tree block does not.
        const std::uint64_t at = extents ? 8ULL * block : 12ULL * block;
        std::uint64_t kept = 0;
        {
            const std::unique_ptr<MemoryDevice> device = CopyOf(*filled);
            {
                MountedFilesystem mounted(Ext2Type(), *device);
                Filesystem& fs = *mounted;
                REQUIRE(FreeBlocks(fs) == reserved);
                Succeeds(fs.Remove(fs.Root(), "tiny"));
                REQUIRE(FreeBlocks(fs) == reserved + 1);
                const NodeId grown = Value(Walk(fs, "grown"));
                const std::uint64_t size = Value(fs.GetAttributes(grown)).size;
                const Result<std::size_t> refused =
                    fs.Write(grown, at, BytesOfText("z"), Reserve::Keep);
                REQUIRE(ErrorOf(refused) == Error::NoSpace);
                const std::uint64_t now = Value(fs.GetAttributes(grown)).size;
                REQUIRE((now == size || now == at));
                // Without a journal a block map's new indirect block stays linked, empty, once its
                // data block is refused; the extent tree's block never gets that far.
                kept = FreeBlocks(fs);
                REQUIRE(kept == (extents || journalled ? reserved + 1 : reserved));
            }
            CheckClean(*device, "reserve-tree-refused");
            REQUIRE(StatsNumber(*device, "Free blocks:") == kept);
        }
        const std::unique_ptr<MemoryDevice> device = CopyOf(*filled);
        {
            MountedFilesystem mounted(Ext2Type(), *device);
            Filesystem& fs = *mounted;
            Succeeds(fs.Remove(fs.Root(), "tiny"));
            const NodeId grown = Value(Walk(fs, "grown"));
            REQUIRE(Value(fs.Write(grown, at, BytesOfText("z"), Reserve::Use)) == 1);
            REQUIRE(ReadAt(fs, grown, at, 1) == "z");
        }
        CheckClean(*device, "reserve-tree-used");
    }
}

TEST_CASE("with no free block truncating, removing, replay and orphan processing still work")
{
    for (const std::string_view variant : Variants)
    {
        INFO(variant);
        std::unique_ptr<MemoryDevice> full = Prepared(variant);
        std::uint64_t written = 0;
        {
            MountedFilesystem mounted(Ext2Type(), *full);
            Filesystem& fs = *mounted;
            const NodeId filler = Value(fs.Create(fs.Root(), "filler", Reserved));
            written = Fill(fs, filler, Reserve::Use);
            REQUIRE(FreeBlocks(fs) == 0);
        }
        CheckClean(*full, "reserve-zero");
        const bool journalled = HasJournal(*full);
        {
            const std::unique_ptr<MemoryDevice> device = CopyOf(*full);
            {
                MountedFilesystem mounted(Ext2Type(), *device);
                Filesystem& fs = *mounted;
                const NodeId filler = Value(Walk(fs, "filler"));
                // A user's refused change first, so that nothing it set may outlive it.
                const NodeId other = Value(fs.Create(fs.Root(), "other", Kept));
                REQUIRE(ErrorOf(fs.Write(other, 0, BytesOfText("x"), Reserve::Keep)) ==
                        Error::NoSpace);
                Succeeds(fs.Truncate(filler, written / 2));
                REQUIRE(FreeBlocks(fs) > 0);
                Succeeds(fs.Truncate(filler, 0));
                Succeeds(fs.Remove(fs.Root(), "filler"));
            }
            CheckClean(*device, "reserve-zero-freed");
        }
        // Truncation split into pieces, which leaves the file on the orphan list, stopped at
        // sampled writes; every recovery runs on a volume with nothing free.
        const std::optional<JournalLimits> limits =
            journalled ? std::optional<JournalLimits>(
                             JournalLimits{.soft = 3, .hard = 24, .committed = 32})
                       : std::nullopt;
        const Scenario scenario = {Cut("/filler", 1000)};
        const Reference reference = RunReference(*full, scenario, limits, false);
        for (const std::uint64_t cut :
             CutsAroundFlushes(reference, reference.mounted, reference.total + 1, 12))
        {
            INFO("stopped after write " << cut << " of " << reference.total);
            const Crashed crashed = RunCrashed(*full, scenario, cut, limits);
            if (journalled)
            {
                ReplayBothWays(*crashed.device, "reserve-zero-crash");
            }
            else
            {
                const ToolRun report = RunE2fsck(*crashed.device, "reserve-zero-crash");
                REQUIRE(OnlyRoutineRepairs(report.output));
            }
        }
    }
}

TEST_CASE("an orphan finished at mount needs no free block")
{
    std::unique_ptr<MemoryDevice> device = Prepared("ext3");
    {
        MountedFilesystem mounted(Ext2Type(), *device);
        Filesystem& fs = *mounted;
        const NodeId filler = Value(fs.Create(fs.Root(), "filler", Reserved));
        Fill(fs, filler, Reserve::Use);
        REQUIRE(FreeBlocks(fs) == 0);
    }
    const std::optional<std::uint32_t> inode = InodeOfPath(*device, "reserve-orphan", "/filler");
    REQUIRE(inode.has_value());
    const std::string number = std::to_string(*inode);
    const std::string script =
        "unlink filler\nsif <" + number + "> links_count 0\nssv last_orphan " + number + "\n";
    REQUIRE(ScriptWithDebugfs(*device, "reserve-orphan", script, {}).status == 0);
    {
        MountedFilesystem mounted(Ext2Type(), *device);
        REQUIRE(mounted->GetCapabilities().writable);
        REQUIRE(ActivityOf(*mounted).orphans_processed == 1);
        REQUIRE(ErrorOf(mounted->Lookup(mounted->Root(), "filler")) == Error::NotFound);
        REQUIRE(FreeBlocks(*mounted) > 0);
    }
    CheckClean(*device, "reserve-orphan");
}

TEST_CASE("the volume's statistics are the counts debugfs reads from the superblock")
{
    for (const std::string_view variant : Variants)
    {
        INFO(variant);
        const std::unique_ptr<MemoryDevice> device = Prepared(variant);
        for (int round = 0; round < 2; ++round)
        {
            VolumeStatistics statistics{};
            {
                MountedFilesystem mounted(Ext2Type(), *device);
                Filesystem& fs = *mounted;
                if (round == 1)
                {
                    const NodeId file = Value(fs.Create(fs.Root(), "counted", Reserved));
                    REQUIRE(Value(fs.Write(file, 0, BytesOfText(Pattern(20000)), Reserve::Use)) ==
                            20000);
                }
                Succeeds(fs.Sync());
                statistics = Value(fs.Statistics());
            }
            CheckClean(*device, "statistics");
            REQUIRE(statistics.total_blocks == StatsNumber(*device, "Block count:"));
            REQUIRE(statistics.free_blocks == StatsNumber(*device, "Free blocks:"));
            REQUIRE(statistics.total_nodes == StatsNumber(*device, "Inode count:"));
            REQUIRE(statistics.free_nodes == StatsNumber(*device, "Free inodes:"));
            REQUIRE(statistics.block_size == BlockSizeOf(*device));
        }
    }
}

#endif
