#include <catch2/catch_test_macros.hpp>

#include "kernel/arch/aarch64/device_tree.h"
#include "support/device_tree_builder.h"

#include <algorithm>
#include <cstdint>
#include <memory>
#include <random>
#include <string>
#include <vector>

namespace
{

using namespace FeatherOS::Arch::AArch64::DeviceTree;
using FeatherOS::Testing::TreeBuilder;

constexpr const char* Compatible = "qemu,fw-cfg-mmio";

std::vector<uint8_t> StringList(const std::vector<std::string>& strings)
{
    std::vector<uint8_t> bytes;
    for (const std::string& text : strings)
    {
        bytes.insert(bytes.end(), text.begin(), text.end());
        bytes.push_back(0);
    }
    return bytes;
}

struct Options
{
    // 0 leaves the property out, as the devicetree defaults then apply.
    uint32_t address_cells = 2;
    uint32_t size_cells = 2;
    std::vector<uint32_t> reg = {0, 0x9020000, 0, 0x18};
    std::vector<uint8_t> compatible = StringList({Compatible});
    const char* status = nullptr;
    bool node_first = false;
};

void AddNode(TreeBuilder& tree, const Options& options)
{
    tree.Begin("fw-cfg@9020000");
    tree.Bytes("compatible", options.compatible);
    if (!options.reg.empty())
    {
        tree.Cells("reg", options.reg);
    }
    if (options.status != nullptr)
    {
        tree.String("status", options.status);
    }
    tree.Flag("dma-coherent");
    tree.End();
}

void AddNeighbours(TreeBuilder& tree)
{
    tree.Begin("memory@40000000");
    tree.String("device_type", "memory");
    tree.Cells("reg", {0, 0x40000000, 0, 0x10000000});
    tree.End();
    tree.Begin("intc@8000000");
    tree.String("compatible", "arm,cortex-a15-gic");
    tree.Cells("reg", {0, 0x8000000, 0, 0x10000});
    tree.End();
}

std::vector<uint8_t> Tree(const Options& options = {})
{
    TreeBuilder tree;
    tree.Begin("");
    if (options.address_cells != 0)
    {
        tree.Cells("#address-cells", {options.address_cells});
    }
    if (options.size_cells != 0)
    {
        tree.Cells("#size-cells", {options.size_cells});
    }
    if (options.node_first)
    {
        AddNode(tree, options);
        AddNeighbours(tree);
    }
    else
    {
        AddNeighbours(tree);
        AddNode(tree, options);
    }
    tree.End();
    return tree.Finish();
}

// The blob in an allocation of exactly its size, so ASan sees a read past either end.
bool Find(const std::vector<uint8_t>& tree, Range* range)
{
    const std::unique_ptr<uint8_t[]> exact(new uint8_t[tree.size()]);
    std::copy(tree.begin(), tree.end(), exact.get());
    return FindRange(exact.get(), Compatible, range);
}

} // namespace

TEST_CASE("T5 device tree: QEMU's node is found by its compatible string", "[device_tree]")
{
    Range range = {1, 2};
    REQUIRE(Find(Tree(), &range));
    CHECK(range.base == 0x9020000);
    CHECK(range.size == 0x18);

    Options first;
    first.node_first = true;
    range = {1, 2};
    REQUIRE(Find(Tree(first), &range));
    CHECK(range.base == 0x9020000);

    // The range is the first tuple of reg; the address has high bits.
    Options high;
    high.reg = {0x1, 0x80000000, 0, 0x18, 0, 0x1000, 0, 0x20};
    REQUIRE(Find(Tree(high), &range));
    CHECK(range.base == 0x180000000ULL);
    CHECK(range.size == 0x18);
}

TEST_CASE("T5 device tree: an absent node, or another compatible string, gives false",
          "[device_tree]")
{
    Range range = {1, 2};
    CHECK_FALSE(FindRange(Tree().data(), "qemu,fw-cfg", &range));
    CHECK_FALSE(FindRange(Tree().data(), "qemu,fw-cfg-mmio-x", &range));
    CHECK_FALSE(FindRange(Tree().data(), "virtio,mmio", &range));
    CHECK_FALSE(FindRange(Tree().data(), "", &range));
    CHECK(range.base == 1);
    CHECK(range.size == 2);

    TreeBuilder tree;
    tree.Begin("");
    tree.Cells("#address-cells", {2});
    tree.Cells("#size-cells", {2});
    AddNeighbours(tree);
    tree.End();
    CHECK_FALSE(Find(tree.Finish(), &range));
}

TEST_CASE("T5 device tree: a disabled node is skipped", "[device_tree]")
{
    Range range = {};
    Options disabled;
    disabled.status = "disabled";
    CHECK_FALSE(Find(Tree(disabled), &range));
    disabled.status = "fail";
    CHECK_FALSE(Find(Tree(disabled), &range));
    disabled.status = "";
    CHECK_FALSE(Find(Tree(disabled), &range));

    Options okay;
    okay.status = "okay";
    CHECK(Find(Tree(okay), &range));

    // The first enabled node wins.
    TreeBuilder tree;
    tree.Begin("");
    tree.Cells("#address-cells", {2});
    tree.Cells("#size-cells", {2});
    Options first;
    first.status = "disabled";
    AddNode(tree, first);
    Options second;
    second.reg = {0, 0x7000000, 0, 0x18};
    AddNode(tree, second);
    tree.End();
    REQUIRE(Find(tree.Finish(), &range));
    CHECK(range.base == 0x7000000);
}

TEST_CASE("T5 device tree: a node under a bus is skipped", "[device_tree]")
{
    Range range = {};
    {
        TreeBuilder tree;
        tree.Begin("");
        tree.Cells("#address-cells", {2});
        tree.Cells("#size-cells", {2});
        tree.Begin("soc");
        tree.String("compatible", "simple-bus");
        tree.Cells("#address-cells", {2});
        tree.Cells("#size-cells", {2});
        tree.Cells("ranges", {});
        AddNode(tree, {});
        tree.End();
        tree.End();
        CHECK_FALSE(Find(tree.Finish(), &range));
    }
    {
        // A node at the top after the bus is still found, and is the one reported.
        TreeBuilder tree;
        tree.Begin("");
        tree.Cells("#address-cells", {2});
        tree.Cells("#size-cells", {2});
        tree.Begin("soc");
        tree.String("compatible", "simple-bus");
        Options inner;
        inner.reg = {0, 0x1000, 0, 0x18};
        AddNode(tree, inner);
        tree.End();
        Options outer;
        outer.reg = {0, 0x2000, 0, 0x18};
        AddNode(tree, outer);
        tree.End();
        REQUIRE(Find(tree.Finish(), &range));
        CHECK(range.base == 0x2000);
    }
    {
        // The root's own compatible is not a node of the root.
        TreeBuilder tree;
        tree.Begin("");
        tree.Cells("#address-cells", {2});
        tree.Cells("#size-cells", {2});
        tree.String("compatible", Compatible);
        tree.Cells("reg", {0, 0x1000, 0, 0x18});
        tree.End();
        CHECK_FALSE(Find(tree.Finish(), &range));
    }
}

TEST_CASE("T5 device tree: reg follows the root's cell counts", "[device_tree]")
{
    Range range = {};

    Options one;
    one.address_cells = 1;
    one.size_cells = 1;
    one.reg = {0x9020000, 0x18};
    REQUIRE(Find(Tree(one), &range));
    CHECK(range.base == 0x9020000);
    CHECK(range.size == 0x18);

    Options mixed;
    mixed.address_cells = 2;
    mixed.size_cells = 1;
    mixed.reg = {0, 0x9020000, 0x18};
    REQUIRE(Find(Tree(mixed), &range));
    CHECK(range.base == 0x9020000);
    CHECK(range.size == 0x18);

    Options other;
    other.address_cells = 1;
    other.size_cells = 2;
    other.reg = {0x9020000, 0, 0x18};
    REQUIRE(Find(Tree(other), &range));
    CHECK(range.base == 0x9020000);
    CHECK(range.size == 0x18);

    // Without the properties the defaults are 2 and 1.
    Options defaults;
    defaults.address_cells = 0;
    defaults.size_cells = 0;
    defaults.reg = {0, 0x9020000, 0x18};
    REQUIRE(Find(Tree(defaults), &range));
    CHECK(range.base == 0x9020000);
    CHECK(range.size == 0x18);

    for (const uint32_t cells : {3U, 0x80000000U, 0xFFFFFFFFU})
    {
        INFO("cells " << cells);
        Options bad_address;
        bad_address.address_cells = cells;
        CHECK_FALSE(Find(Tree(bad_address), &range));
        Options bad_size;
        bad_size.size_cells = cells;
        CHECK_FALSE(Find(Tree(bad_size), &range));
    }
}

TEST_CASE("T5 device tree: a reg that is too short or missing gives false", "[device_tree]")
{
    Range range = {1, 2};
    Options shorter;
    shorter.reg = {0, 0x9020000, 0};
    CHECK_FALSE(Find(Tree(shorter), &range));
    shorter.reg = {0};
    CHECK_FALSE(Find(Tree(shorter), &range));
    Options none;
    none.reg = {};
    CHECK_FALSE(Find(Tree(none), &range));
    CHECK(range.base == 1);
    CHECK(range.size == 2);

    // A range that wraps the address space is not one.
    Options wrap;
    wrap.reg = {0xFFFFFFFF, 0xFFFFFFF0, 0, 0x20};
    CHECK_FALSE(Find(Tree(wrap), &range));
    wrap.reg = {0xFFFFFFFF, 0xFFFFFFF0, 0, 0x11};
    CHECK_FALSE(Find(Tree(wrap), &range));
    // One ending exactly at the top of the address space is.
    wrap.reg = {0xFFFFFFFF, 0xFFFFFFF0, 0, 0x10};
    CHECK(Find(Tree(wrap), &range));
}

TEST_CASE("T5 device tree: compatible is a list of NUL-terminated strings", "[device_tree]")
{
    Range range = {};
    Options list;
    list.compatible = StringList({"vendor,other", Compatible, "last"});
    CHECK(Find(Tree(list), &range));
    list.compatible = StringList({Compatible, "vendor,other"});
    CHECK(Find(Tree(list), &range));
    list.compatible = StringList({"qemu,fw-cfg-mmio-x", "qemu,fw-cfg", "x"});
    CHECK_FALSE(Find(Tree(list), &range));
    list.compatible = {};
    CHECK_FALSE(Find(Tree(list), &range));

    // The last string has no terminator inside the property.
    list.compatible = {'x', 0};
    for (const char* cursor = Compatible; *cursor != '\0'; ++cursor)
    {
        list.compatible.push_back(static_cast<uint8_t>(*cursor));
    }
    CHECK_FALSE(Find(Tree(list), &range));
}

namespace
{

void PutWord(std::vector<uint8_t>& bytes, uint32_t value)
{
    for (int shift = 24; shift >= 0; shift -= 8)
    {
        bytes.push_back(static_cast<uint8_t>(value >> shift));
    }
}

// Whatever the tree says, FindRange must not read outside the blob: the tests run under ASan,
// with each block in turn last in an exact-size allocation.
bool FindIn(const std::vector<uint8_t>& structure, const std::string& strings, Range* range)
{
    const bool structure_last = Find(TreeBuilder::Assemble(structure, strings, true), range);
    const bool strings_last = Find(TreeBuilder::Assemble(structure, strings, false), range);
    CHECK(structure_last == strings_last);
    return structure_last;
}

} // namespace

TEST_CASE("T5 device tree: a header that does not fit its own blob gives false", "[device_tree]")
{
    Range range = {};
    const std::vector<uint8_t> good = Tree();
    REQUIRE(Find(good, &range));

    auto with_word = [&](size_t offset, uint32_t value)
    {
        std::vector<uint8_t> tree = good;
        for (int index = 0; index < 4; ++index)
        {
            tree[offset + index] = static_cast<uint8_t>(value >> (24 - 8 * index));
        }
        return tree;
    };
    const auto total = static_cast<uint32_t>(good.size());
    // Magic, total size, structure and strings offsets and sizes.
    CHECK_FALSE(Find(with_word(0, 0xD00DFEEE), &range));
    CHECK_FALSE(Find(with_word(4, 39), &range));
    CHECK_FALSE(Find(with_word(4, 0), &range));
    CHECK_FALSE(Find(with_word(8, total + 4), &range));
    CHECK_FALSE(Find(with_word(8, 0xFFFFFFFC), &range));
    CHECK_FALSE(Find(with_word(8, 57), &range));
    CHECK_FALSE(Find(with_word(36, total), &range));
    CHECK_FALSE(Find(with_word(36, 0xFFFFFFFF), &range));
    CHECK_FALSE(Find(with_word(12, total + 1), &range));
    CHECK_FALSE(Find(with_word(12, 0xFFFFFFFF), &range));
    CHECK_FALSE(Find(with_word(32, total), &range));
    CHECK_FALSE(Find(with_word(32, 0xFFFFFFFF), &range));

    CHECK_FALSE(FindRange(nullptr, Compatible, &range));
    CHECK_FALSE(FindRange(good.data(), nullptr, &range));
    CHECK_FALSE(FindRange(good.data(), Compatible, nullptr));
}

TEST_CASE("T5 device tree: a structure block cut at any byte never reads outside it",
          "[device_tree]")
{
    TreeBuilder tree;
    tree.Begin("");
    tree.Cells("#address-cells", {2});
    tree.Cells("#size-cells", {2});
    AddNeighbours(tree);
    AddNode(tree, {});
    // The answer is known once the node's end token is in.
    const size_t complete = tree.Structure().size();
    tree.End();
    tree.Finish();
    const std::vector<uint8_t> structure = tree.Structure();

    Range range = {};
    for (size_t length = 0; length <= structure.size(); ++length)
    {
        const std::vector<uint8_t> cut(structure.begin(), structure.begin() + length);
        INFO("cut at " << length);
        CHECK(FindIn(cut, tree.Strings(), &range) == (length >= complete));
    }
}

TEST_CASE("T5 device tree: a strings block cut at any byte never reads outside it",
          "[device_tree]")
{
    TreeBuilder tree;
    tree.Begin("");
    tree.Cells("#address-cells", {2});
    tree.Cells("#size-cells", {2});
    AddNode(tree, {});
    tree.End();
    tree.Finish();

    // "#address-cells", "#size-cells", "compatible" and "reg" take the first 42 bytes.
    Range range = {};
    for (size_t length = 0; length <= tree.Strings().size(); ++length)
    {
        INFO("cut at " << length);
        const bool found = FindIn(tree.Structure(), tree.Strings().substr(0, length), &range);
        if (length < 42)
        {
            CHECK_FALSE(found);
        }
        if (length == tree.Strings().size())
        {
            CHECK(found);
        }
    }
}

TEST_CASE("T5 device tree: lengths and offsets that overflow give false", "[device_tree]")
{
    Range range = {};
    const std::string strings = std::string("compatible\0reg\0", 15);

    for (const uint32_t length : {0xFFFFFFFFU, 0xFFFFFFFDU, 0x80000000U, 0x40U})
    {
        std::vector<uint8_t> structure;
        PutWord(structure, 1);
        PutWord(structure, 0);
        PutWord(structure, 3);
        PutWord(structure, length);
        PutWord(structure, 0);
        PutWord(structure, 2);
        PutWord(structure, 9);
        INFO("length " << length);
        CHECK_FALSE(FindIn(structure, strings, &range));
    }

    for (const uint32_t name_offset : {15U, 16U, 0x7FFFFFFFU, 0xFFFFFFFFU})
    {
        std::vector<uint8_t> structure;
        PutWord(structure, 1);
        PutWord(structure, 0);
        PutWord(structure, 3);
        PutWord(structure, 0);
        PutWord(structure, name_offset);
        PutWord(structure, 2);
        PutWord(structure, 9);
        INFO("name offset " << name_offset);
        CHECK_FALSE(FindIn(structure, strings, &range));
    }

    // A node name with no terminator, an unknown token, and a second root.
    CHECK_FALSE(FindIn({0, 0, 0, 1, 'a', 'b', 'c', 'd'}, strings, &range));
    CHECK_FALSE(FindIn({0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 7}, strings, &range));
    CHECK_FALSE(FindIn({0, 0, 0, 2}, strings, &range));
    CHECK_FALSE(FindIn({0, 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0}, strings, &range));

    TreeBuilder tree;
    tree.Begin("");
    tree.Cells("#address-cells", {2});
    tree.Cells("#size-cells", {2});
    tree.End();
    tree.Begin("");
    AddNode(tree, {});
    tree.End();
    CHECK_FALSE(Find(tree.Finish(), &range));
}

TEST_CASE("T5 device tree: nodes nested too deep give false", "[device_tree]")
{
    auto with_chain = [](int chain, bool close)
    {
        TreeBuilder tree;
        tree.Begin("");
        tree.Cells("#address-cells", {2});
        tree.Cells("#size-cells", {2});
        for (int index = 0; index < chain; ++index)
        {
            tree.Begin("n");
        }
        if (close)
        {
            for (int index = 0; index < chain; ++index)
            {
                tree.End();
            }
            AddNode(tree, {});
            tree.End();
        }
        return tree.Finish();
    };

    Range range = {};
    // The root is depth 1 and 24 is the limit.
    CHECK(Find(with_chain(1, true), &range));
    CHECK(Find(with_chain(22, true), &range));
    CHECK(Find(with_chain(23, true), &range));
    CHECK_FALSE(Find(with_chain(24, true), &range));
    CHECK_FALSE(Find(with_chain(5000, true), &range));
    CHECK_FALSE(Find(with_chain(5000, false), &range));
}

TEST_CASE("T5 device tree: damaged and random trees never read outside the blob", "[device_tree]")
{
    TreeBuilder tree;
    tree.Begin("");
    tree.Cells("#address-cells", {2});
    tree.Cells("#size-cells", {2});
    AddNeighbours(tree);
    AddNode(tree, {});
    tree.End();
    tree.Finish();
    const std::vector<uint8_t> structure = tree.Structure();
    const std::string strings = tree.Strings();

    std::mt19937 random(0x5EED);
    Range range = {};
    for (int round = 0; round < 20000; ++round)
    {
        std::vector<uint8_t> damaged = structure;
        std::string damaged_strings = strings;
        const int flips = 1 + static_cast<int>(random() % 8);
        for (int flip = 0; flip < flips; ++flip)
        {
            if (random() % 4 == 0)
            {
                damaged_strings[random() % damaged_strings.size()] =
                    static_cast<char>(random());
            }
            else
            {
                damaged[random() % damaged.size()] = static_cast<uint8_t>(random());
            }
        }
        if (random() % 3 == 0)
        {
            damaged.resize(random() % (damaged.size() + 1));
        }
        FindIn(damaged, damaged_strings, &range);
    }

    for (int round = 0; round < 5000; ++round)
    {
        std::vector<uint8_t> noise(random() % 300);
        for (uint8_t& byte : noise)
        {
            byte = static_cast<uint8_t>(random());
        }
        std::string noise_strings(random() % 40, '\0');
        for (char& byte : noise_strings)
        {
            byte = static_cast<char>(random());
        }
        FindIn(noise, noise_strings, &range);
    }

    // Tokens at the right places with random values, which gets past the first checks.
    for (int round = 0; round < 5000; ++round)
    {
        std::vector<uint8_t> words;
        const int count = static_cast<int>(random() % 40);
        for (int index = 0; index < count; ++index)
        {
            const uint32_t pick = random() % 6;
            PutWord(words, pick < 5 ? pick + 1 : static_cast<uint32_t>(random()));
        }
        FindIn(words, strings, &range);
    }
}
