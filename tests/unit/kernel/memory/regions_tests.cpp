#include <catch2/catch_test_macros.hpp>

#include "kernel/memory/regions.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <random>
#include <vector>

namespace
{

using FeatherOS::Memory::NoAddress;
using FeatherOS::Memory::PageFlags;
using FeatherOS::Memory::MappedRegion;
using FeatherOS::Memory::RegionKind;
using FeatherOS::Memory::RegionList;
using FeatherOS::Memory::RemoveRefused;

constexpr std::uint64_t PageSize = 4096;
constexpr std::uint64_t Base = 0x200000000000;
constexpr std::uint64_t ModelPages = 400;
constexpr PageFlags ReadWrite = PageFlags::Read | PageFlags::Write | PageFlags::User;

std::uint64_t Address(std::uint64_t page)
{
    return Base + page * PageSize;
}

MappedRegion Make(std::uint64_t page, std::uint64_t pages, std::uint64_t object_page = 0,
            RegionKind kind = RegionKind::Anonymous, std::uint64_t object = 0)
{
    return {Address(page), pages, ReadWrite, kind, reinterpret_cast<FeatherOS::Memory::Object*>(object),
            object_page};
}

RegionList MakeList(std::uint32_t capacity)
{
    RegionList list{};
    REQUIRE(list.Reserve(capacity));
    return list;
}

void Release(RegionList& list)
{
    RegionList::FreeArray(list.Detach());
}

struct ModelPage
{
    bool mapped = false;
    std::uint64_t region_id = 0;
    std::uint64_t object_page = 0;
    std::uint64_t object = 0;
    RegionKind kind = RegionKind::Anonymous;
};

class Model
{
public:
    bool Free(std::uint64_t page, std::uint64_t pages) const
    {
        for (std::uint64_t index = page; index < page + pages; ++index)
        {
            if (cells[index].mapped)
            {
                return false;
            }
        }
        return true;
    }
    void Add(std::uint64_t page, std::uint64_t pages, std::uint64_t object_page, RegionKind kind,
             std::uint64_t object)
    {
        ++next_id;
        for (std::uint64_t index = 0; index < pages; ++index)
        {
            cells[page + index] = {true, next_id, object_page + index, object, kind};
        }
    }
    ModelPage& At(std::uint64_t page)
    {
        return cells[page];
    }
    // The lowest gap of `pages` pages at or above base_page and ending at or below limit_page.
    std::uint64_t FindFree(std::uint64_t base_page, std::uint64_t limit_page,
                           std::uint64_t pages) const
    {
        for (std::uint64_t page = base_page; page + pages <= limit_page; ++page)
        {
            if (page >= ModelPages || Free(page, std::min(pages, ModelPages - page)))
            {
                return Address(page);
            }
        }
        return NoAddress;
    }

private:
    std::array<ModelPage, ModelPages> cells{};
    std::uint64_t next_id = 0;
};

// Every page of the model is covered by exactly the region the list says, and the list is sorted.
void CheckAgainst(const RegionList& list, Model& model)
{
    std::uint64_t end = 0;
    for (std::uint32_t index = 0; index < list.Count(); ++index)
    {
        const MappedRegion& region = list.At(index);
        REQUIRE(region.pages > 0);
        REQUIRE(region.start >= end);
        end = region.start + region.pages * PageSize;
    }
    for (std::uint64_t page = 0; page < ModelPages; ++page)
    {
        const MappedRegion* found = list.Find(Address(page));
        const ModelPage& cell = model.At(page);
        REQUIRE((found != nullptr) == cell.mapped);
        if (found != nullptr)
        {
            const std::uint64_t offset = (Address(page) - found->start) / PageSize;
            REQUIRE(found->object_page + offset == cell.object_page);
            REQUIRE(reinterpret_cast<std::uint64_t>(found->object) == cell.object);
            REQUIRE(found->kind == cell.kind);
        }
    }
}

} // namespace

TEST_CASE("regions: random inserts, finds, removals and free searches match a per-page model")
{
    std::mt19937_64 random(0x5EED);
    RegionList list = MakeList(FeatherOS::Memory::MaximumRegions);
    Model model;
    std::uint64_t next_object = 0x1000;
    auto below = [&](std::uint64_t limit) { return random() % limit; };

    for (int step = 0; step < 30000; ++step)
    {
        switch (below(4))
        {
        case 0:
        {
            const std::uint64_t pages = 1 + below(12);
            const std::uint64_t page = below(ModelPages - pages + 1);
            const bool object = below(2) == 0;
            const std::uint64_t object_page = object ? below(1000) : 0;
            const std::uint64_t id = object ? next_object++ : 0;
            const bool free = model.Free(page, pages);
            REQUIRE(list.Insert(Make(page, pages, object_page,
                                     object ? RegionKind::Object : RegionKind::Anonymous, id)) ==
                    free);
            if (free)
            {
                model.Add(page, pages, object_page,
                          object ? RegionKind::Object : RegionKind::Anonymous, id);
            }
            break;
        }
        case 1:
        {
            const std::uint64_t page = below(ModelPages + 4);
            const MappedRegion* found = list.Find(Address(page));
            REQUIRE((found != nullptr) == (page < ModelPages && model.At(page).mapped));
            break;
        }
        case 2:
        {
            const std::uint64_t pages = 1 + below(40);
            const std::uint64_t page = below(ModelPages - pages + 1);
            std::array<MappedRegion, FeatherOS::Memory::MaximumRegions> pieces{};
            const std::uint32_t count =
                list.Remove(Address(page), pages, pieces.data(), pieces.size());
            REQUIRE(count != RemoveRefused);
            std::uint64_t covered = 0;
            std::uint64_t previous_end = 0;
            for (std::uint32_t index = 0; index < count; ++index)
            {
                const MappedRegion& piece = pieces[index];
                REQUIRE(piece.start >= Address(page));
                REQUIRE(piece.start >= previous_end);
                previous_end = piece.start + piece.pages * PageSize;
                REQUIRE(previous_end <= Address(page + pages));
                const std::uint64_t first = (piece.start - Address(0)) / PageSize;
                REQUIRE(piece.object_page == model.At(first).object_page);
                for (std::uint64_t offset = 0; offset < piece.pages; ++offset)
                {
                    REQUIRE(model.At(first + offset).mapped);
                    ++covered;
                }
            }
            std::uint64_t expected = 0;
            for (std::uint64_t index = page; index < page + pages; ++index)
            {
                expected += model.At(index).mapped ? 1 : 0;
                model.At(index) = {};
            }
            REQUIRE(covered == expected);
            break;
        }
        default:
        {
            const std::uint64_t pages = 1 + below(20);
            const std::uint64_t base_page = below(ModelPages);
            const std::uint64_t limit_page = base_page + pages + below(ModelPages + 40);
            REQUIRE(list.FindFree(Address(base_page), Address(limit_page), pages) ==
                    model.FindFree(base_page, limit_page, pages));
            break;
        }
        }
        if (step % 500 == 0)
        {
            CheckAgainst(list, model);
        }
    }
    CheckAgainst(list, model);
    Release(list);
}

TEST_CASE("regions: a removal cuts at the start, the end and the middle of a region")
{
    RegionList list = MakeList(8);
    std::array<MappedRegion, 8> removed{};
    constexpr std::uint64_t Object = 0x77;

    REQUIRE(list.Insert(Make(10, 20, 100, RegionKind::Object, Object)));
    REQUIRE(list.Remove(Address(10), 5, removed.data(), 8) == 1);
    REQUIRE(removed[0].start == Address(10));
    REQUIRE(removed[0].pages == 5);
    REQUIRE(removed[0].object_page == 100);
    REQUIRE(list.Count() == 1);
    REQUIRE(list.At(0).start == Address(15));
    REQUIRE(list.At(0).pages == 15);
    REQUIRE(list.At(0).object_page == 105);

    REQUIRE(list.Remove(Address(25), 5, removed.data(), 8) == 1);
    REQUIRE(removed[0].object_page == 115);
    REQUIRE(list.At(0).start == Address(15));
    REQUIRE(list.At(0).pages == 10);
    REQUIRE(list.At(0).object_page == 105);

    REQUIRE(list.Remove(Address(18), 4, removed.data(), 8) == 1);
    REQUIRE(removed[0].start == Address(18));
    REQUIRE(removed[0].pages == 4);
    REQUIRE(removed[0].object_page == 108);
    REQUIRE(list.Count() == 2);
    REQUIRE(list.At(0).start == Address(15));
    REQUIRE(list.At(0).pages == 3);
    REQUIRE(list.At(0).object_page == 105);
    REQUIRE(list.At(1).start == Address(22));
    REQUIRE(list.At(1).pages == 3);
    REQUIRE(list.At(1).object_page == 112);
    REQUIRE(list.At(1).object == reinterpret_cast<FeatherOS::Memory::Object*>(Object));
    Release(list);
}

TEST_CASE("regions: a removal across regions and holes reports the pieces in address order")
{
    RegionList list = MakeList(8);
    std::array<MappedRegion, 8> removed{};
    REQUIRE(list.Insert(Make(0, 4, 0, RegionKind::Object, 1)));
    REQUIRE(list.Insert(Make(10, 4, 50, RegionKind::Object, 2)));
    REQUIRE(list.Insert(Make(20, 4)));
    REQUIRE(list.Remove(Address(2), 19, removed.data(), 8) == 3);
    REQUIRE(removed[0].start == Address(2));
    REQUIRE(removed[0].pages == 2);
    REQUIRE(removed[0].object_page == 2);
    REQUIRE(removed[1].start == Address(10));
    REQUIRE(removed[1].pages == 4);
    REQUIRE(removed[1].object_page == 50);
    REQUIRE(removed[2].start == Address(20));
    REQUIRE(removed[2].pages == 1);
    REQUIRE(list.Count() == 2);
    REQUIRE(list.At(0).start == Address(0));
    REQUIRE(list.At(0).pages == 2);
    REQUIRE(list.At(1).start == Address(21));
    REQUIRE(list.At(1).pages == 3);

    REQUIRE(list.Remove(Address(5), 3, removed.data(), 8) == 0);
    REQUIRE(list.Count() == 2);
    REQUIRE(list.Remove(Address(0), 100, removed.data(), 8) == 2);
    REQUIRE(list.Count() == 0);
    Release(list);
}

TEST_CASE("regions: a full list refuses an insert, a splitting removal and a short piece array")
{
    RegionList list = MakeList(3);
    std::array<MappedRegion, 4> removed{};
    REQUIRE(list.Insert(Make(0, 10)));
    REQUIRE(list.Insert(Make(20, 10)));
    REQUIRE(list.Insert(Make(40, 10)));
    REQUIRE_FALSE(list.Insert(Make(60, 1)));
    REQUIRE(list.Count() == 3);

    REQUIRE(list.Remove(Address(24), 2, removed.data(), 4) == RemoveRefused);
    REQUIRE(list.Count() == 3);
    REQUIRE(list.At(1).pages == 10);
    REQUIRE(list.Remove(Address(0), 100, removed.data(), 2) == RemoveRefused);
    REQUIRE(list.Count() == 3);
    // A cut at an end needs no extra slot.
    REQUIRE(list.Remove(Address(20), 2, removed.data(), 4) == 1);
    REQUIRE(list.At(1).start == Address(22));
    Release(list);

    RegionList empty{};
    REQUIRE_FALSE(empty.Insert(Make(0, 1)));
    REQUIRE(empty.Find(Address(0)) == nullptr);
}

TEST_CASE("regions: overlaps and empty or wrapping ranges are refused")
{
    RegionList list = MakeList(8);
    REQUIRE(list.Insert(Make(10, 10)));
    REQUIRE_FALSE(list.Insert(Make(5, 6)));
    REQUIRE_FALSE(list.Insert(Make(19, 3)));
    REQUIRE_FALSE(list.Insert(Make(12, 2)));
    REQUIRE_FALSE(list.Insert(Make(0, 100)));
    REQUIRE_FALSE(list.Insert(Make(30, 0)));
    REQUIRE_FALSE(list.Insert({UINT64_MAX - PageSize + 1, 2, ReadWrite, RegionKind::Anonymous,
                               nullptr, 0}));
    REQUIRE(list.Insert(Make(5, 5)));
    REQUIRE(list.Insert(Make(20, 5)));
    REQUIRE(list.Count() == 3);
    REQUIRE(list.Find(Address(9) + PageSize - 1)->start == Address(5));
    REQUIRE(list.Find(Address(10))->start == Address(10));
    REQUIRE(list.Find(Address(25)) == nullptr);
    Release(list);
}

TEST_CASE("regions: the lowest free range at or above a base, below a limit")
{
    RegionList list = MakeList(8);
    REQUIRE(list.Insert(Make(2, 3)));
    REQUIRE(list.Insert(Make(7, 1)));
    REQUIRE(list.Insert(Make(9, 5)));
    REQUIRE(list.FindFree(Address(0), Address(100), 2) == Address(0));
    REQUIRE(list.FindFree(Address(0), Address(100), 3) == Address(14));
    REQUIRE(list.FindFree(Address(3), Address(100), 1) == Address(5));
    REQUIRE(list.FindFree(Address(3), Address(100), 2) == Address(5));
    REQUIRE(list.FindFree(Address(3), Address(100), 3) == Address(14));
    REQUIRE(list.FindFree(Address(8), Address(100), 1) == Address(8));
    REQUIRE(list.FindFree(Address(0), Address(16), 3) == NoAddress);
    REQUIRE(list.FindFree(Address(0), Address(17), 3) == Address(14));
    REQUIRE(list.FindFree(Address(5), Address(5), 1) == NoAddress);
    REQUIRE(list.FindFree(Address(0), Address(100), 0) == NoAddress);
    Release(list);

    RegionList empty{};
    REQUIRE(empty.FindFree(Address(3), Address(10), 7) == Address(3));
    REQUIRE(empty.FindFree(Address(3), Address(10), 8) == NoAddress);
}

TEST_CASE("regions: the array grows by replacing it, and detaching empties the list")
{
    RegionList list{};
    REQUIRE(list.Capacity() == 0);
    REQUIRE(RegionList::NewArray(0) == nullptr);
    REQUIRE(RegionList::NewArray(FeatherOS::Memory::MaximumRegions + 1) == nullptr);
    REQUIRE(list.Reserve(2));
    REQUIRE(list.Insert(Make(0, 1)));
    REQUIRE(list.Insert(Make(5, 1)));
    REQUIRE_FALSE(list.Insert(Make(9, 1)));

    MappedRegion* bigger = RegionList::NewArray(4);
    REQUIRE(bigger != nullptr);
    RegionList::FreeArray(list.Replace(bigger, 4));
    REQUIRE(list.Capacity() == 4);
    REQUIRE(list.Count() == 2);
    REQUIRE(list.At(1).start == Address(5));
    REQUIRE(list.Insert(Make(9, 1)));
    REQUIRE(list.Reserve(3));
    REQUIRE(list.Capacity() == 4);

    MappedRegion* array = list.Detach();
    REQUIRE(array != nullptr);
    RegionList::FreeArray(array);
    REQUIRE(list.Count() == 0);
    REQUIRE(list.Capacity() == 0);
    REQUIRE(list.Detach() == nullptr);
    RegionList::FreeArray(nullptr);
}

TEST_CASE("regions: TableFrames counts the distinct 2 MiB, 1 GiB and 512 GiB windows")
{
    RegionList list = MakeList(16);
    std::array<MappedRegion, 8> removed{};
    REQUIRE(list.TableFrames() == 0);

    REQUIRE(list.Insert(Make(0, 1)));
    REQUIRE(list.TableFrames() == 3);
    // Same 2 MiB window: nothing new.
    REQUIRE(list.Insert(Make(2, 1)));
    REQUIRE(list.TableFrames() == 3);
    // The next 2 MiB window, same 1 GiB window.
    REQUIRE(list.Insert(Make(512, 1)));
    REQUIRE(list.TableFrames() == 4);
    // A region that spans a window boundary touches both.
    REQUIRE(list.Insert(Make(1023, 2)));
    REQUIRE(list.TableFrames() == 5);
    // The next 1 GiB window.
    REQUIRE(list.Insert(Make(512 * 512, 1)));
    REQUIRE(list.TableFrames() == 7);

    // Removals never raise the bound, a split included.
    std::uint64_t before = list.TableFrames();
    REQUIRE(list.Remove(Address(2), 1, removed.data(), 8) == 1);
    REQUIRE(list.TableFrames() <= before);
    before = list.TableFrames();
    REQUIRE(list.Remove(Address(512 * 512), 1, removed.data(), 8) == 1);
    REQUIRE(list.TableFrames() == before - 2);
    Release(list);
}

TEST_CASE("regions: TableFrames for 1, 2 and 256 regions")
{
    for (const std::uint32_t regions : {1U, 2U, 256U})
    {
        RegionList list = MakeList(regions);
        for (std::uint32_t index = 0; index < regions; ++index)
        {
            REQUIRE(list.Insert(Make(index * 2, 1)));
        }
        REQUIRE(list.TableFrames() == 3);
        Release(list);
    }
    RegionList spread = MakeList(256);
    for (std::uint32_t index = 0; index < 256; ++index)
    {
        REQUIRE(spread.Insert(Make(static_cast<std::uint64_t>(index) * 512, 1)));
    }
    // 256 windows of 2 MiB = 512 MiB: one 1 GiB window, one 512 GiB window.
    REQUIRE(spread.TableFrames() == 256 + 1 + 1);
    Release(spread);
}
