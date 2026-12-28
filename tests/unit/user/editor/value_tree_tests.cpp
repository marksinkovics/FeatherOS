#include <catch2/catch_test_macros.hpp>

#include "user/editor/value_tree.h"

#include <algorithm>
#include <map>

using namespace FeatherOS::Editor;

namespace
{

struct Model
{
    // expression -> number of children
    std::map<std::string, size_t> counts;
    int calls = 0;
    bool fail = false;

    ValueTree::Source Source()
    {
        return [this](const std::string& expression, size_t first, size_t limit,
                      std::vector<DebugValue>* rows, size_t* total)
        {
            ++calls;
            if (fail)
            {
                return false;
            }
            const auto found = counts.find(expression);
            *total = found == counts.end() ? 0 : found->second;
            for (size_t index = first; index < std::min(*total, first + limit); ++index)
            {
                const std::string child = expression + "." + std::to_string(index);
                rows->push_back({"c" + std::to_string(index), child, "int", "v" + child, true,
                                 counts.count(child) != 0});
            }
            return true;
        };
    }
};

DebugValue Root(const std::string& name, const std::string& value, bool expandable)
{
    return {name, name, "T", value, true, expandable};
}

} // namespace

TEST_CASE("a value tree lists roots and expands lazily", "[value-tree]")
{
    Model model;
    model.counts = {{"a", 2}, {"a.1", 1}};
    ValueTree tree;
    tree.SetSource(model.Source());
    tree.SetRoots({Root("a", "{...}", true), Root("n", "1", false)}, 1, true);
    REQUIRE(tree.RowCount() == 2);
    CHECK(model.calls == 0);
    CHECK(tree.Text(0) == "+ a = {...}   (T)");
    CHECK_FALSE(tree.Activate(1));
    REQUIRE(tree.Activate(0));
    REQUIRE(tree.RowCount() == 4);
    CHECK(tree.Text(0).substr(0, 2) == "- ");
    CHECK(tree.Text(1) == "    c0 = va.0   (int)");
    REQUIRE(tree.Activate(2));
    REQUIRE(tree.RowCount() == 5);
    CHECK(tree.At(3).depth == 2);
    CHECK(tree.Activate(0));
    CHECK(tree.RowCount() == 2);
}

TEST_CASE("a value tree pages large values", "[value-tree]")
{
    Model model;
    model.counts = {{"big", 100}};
    ValueTree tree;
    tree.SetSource(model.Source());
    tree.SetRoots({Root("big", "[100]", true)}, 1, true);
    REQUIRE(tree.Activate(0));
    CHECK(tree.RowCount() == 1 + ValueTree::PageSize + 1);
    const size_t more = tree.RowCount() - 1;
    CHECK(tree.At(more).more);
    CHECK(tree.Text(more) == "    ... 68 more (activate to show)");
    REQUIRE(tree.Activate(more));
    CHECK(tree.RowCount() == 1 + 2 * ValueTree::PageSize + 1);
    REQUIRE(tree.Activate(tree.RowCount() - 1));
    REQUIRE(tree.Activate(tree.RowCount() - 1));
    CHECK(tree.RowCount() == 101);
    CHECK_FALSE(tree.At(tree.RowCount() - 1).more);
}

TEST_CASE("a value tree caps depth and rows", "[value-tree]")
{
    Model model;
    ValueTree tree;
    std::string expression = "r";
    for (size_t level = 0; level < 10; ++level)
    {
        model.counts[expression] = 1;
        expression += ".0";
    }
    tree.SetSource(model.Source());
    tree.SetRoots({Root("r", "p", true)}, 1, true);
    size_t index = 0;
    while (tree.Activate(index))
    {
        ++index;
    }
    CHECK(index == ValueTree::MaximumDepth);
    CHECK_FALSE(tree.At(index).expandable);

    Model wide;
    wide.counts = {{"w", 100000}};
    ValueTree capped;
    capped.SetSource(wide.Source());
    capped.SetRoots({Root("w", "[n]", true)}, 1, true);
    REQUIRE(capped.Activate(0));
    for (int round = 0; round < 40; ++round)
    {
        capped.Activate(capped.RowCount() - 1);
    }
    CHECK(capped.RowCount() <= ValueTree::MaximumRows);
}

TEST_CASE("a value tree keeps expansion and marks changes between stops", "[value-tree]")
{
    Model model;
    model.counts = {{"a", 2}};
    ValueTree tree;
    tree.SetSource(model.Source());
    tree.SetRoots({Root("a", "{1}", true), Root("n", "1", false)}, 1, true);
    REQUIRE(tree.Activate(0));
    tree.SetRoots({}, 1, true);
    CHECK(tree.RowCount() == 0);
    tree.SetRoots({Root("a", "{2}", true), Root("n", "1", false)}, 2, true);
    REQUIRE(tree.RowCount() == 4);
    CHECK(tree.At(0).expanded);
    CHECK(tree.At(0).changed);
    CHECK_FALSE(tree.At(3).changed);
    // The same stop again (a note, another frame selected) keeps the marks.
    tree.SetRoots({Root("a", "{2}", true), Root("n", "1", false)}, 2, true);
    CHECK(tree.At(0).changed);
    tree.SetRoots({Root("a", "{2}", true), Root("n", "5", false)}, 2, false);
    CHECK_FALSE(tree.At(0).changed);
    tree.SetRoots({Root("a", "{2}", true), Root("n", "6", false)}, 3, true);
    CHECK_FALSE(tree.At(0).changed);
    CHECK(tree.At(3).changed);
}

TEST_CASE("a value tree stays collapsed when the debugger cannot answer", "[value-tree]")
{
    Model model;
    model.fail = true;
    ValueTree tree;
    tree.SetSource(model.Source());
    tree.SetRoots({Root("a", "{}", true)}, 1, true);
    CHECK_FALSE(tree.Activate(0));
    CHECK_FALSE(tree.At(0).expanded);
    CHECK_FALSE(tree.Activate(7));
}

TEST_CASE("a value tree marks a string whose content changed under the same pointer",
          "[value-tree]")
{
    ValueTree tree;
    tree.SetRoots({Root("s", "0x1000 \"abc\"", false)}, 1, true);
    tree.SetRoots({Root("s", "0x1000 \"abd\"", false)}, 2, true);
    CHECK(tree.At(0).changed);
    tree.SetRoots({Root("s", "0x1000 \"abd\"", false)}, 3, true);
    CHECK_FALSE(tree.At(0).changed);
}

TEST_CASE("a value tree forgets expansion and baselines on Clear", "[value-tree]")
{
    Model model;
    model.counts["a"] = 2;
    ValueTree tree;
    tree.SetSource(model.Source());
    tree.SetRoots({Root("a", "{2}", true)}, 1, true);
    REQUIRE(tree.Activate(0));
    tree.Clear();
    CHECK(tree.RowCount() == 0);
    tree.SetRoots({Root("a", "{3}", true)}, 1, true);
    CHECK(tree.RowCount() == 1);
    CHECK_FALSE(tree.At(0).changed);
}
