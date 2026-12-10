#include <catch2/catch_test_macros.hpp>

#include "render_support.h"
#include "user/ui/art.h"
#include "user/ui/clipboard.h"
#include "user/desktop/wire/decoder.h"
#include "user/desktop/wire/encoder.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/icon_grid.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/controls/progress.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/controls/segmented.h"
#include "user/ui/controls/simple.h"
#include "user/ui/controls/slider.h"
#include "user/ui/controls/table_view.h"
#include "user/ui/controls/tabs.h"
#include "user/ui/controls/text_area.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/controls/toggle.h"
#include "user/ui/layout.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/semantic.h"
#include "user/ui/window.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace Graphics = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

using UITest::Driver;

namespace
{

constexpr uint16_t KeyTab = 15;
constexpr uint16_t KeyLeft = 105;
constexpr uint16_t KeyRight = 106;
constexpr uint16_t KeyUp = 103;
constexpr uint16_t KeyDown = 108;
constexpr uint16_t KeyEnter = 28;
constexpr uint16_t KeySpace = 57;
constexpr uint16_t KeyF10 = 68;
constexpr uint16_t KeyMenu = 127;
constexpr uint16_t KeyC = 46;
constexpr uint16_t KeyX = 45;
constexpr uint8_t Shift = 1;
constexpr uint8_t Control = 2;

bool Has(const UI::SemanticNode& node, UI::State state)
{
    return (node.states & UI::Mask(state)) != 0;
}

bool Can(const UI::SemanticNode& node, UI::Action action)
{
    return (node.actions & UI::Mask(action)) != 0;
}

// Every control of the toolkit in one window, each labelled, the way an app's window is.
class Gallery
{
public:
    explicit Gallery(UI::Size size = {420, 1300})
        : host(size), window(host), driver(host, window), theme(UI::BaseTheme(UI::ThemeId::Dusk))
    {
        UITest::UseSystemFonts();
        REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
        window.SetTextSource(&UI::KeyToCodePoint);
        window.SetTheme(theme);
        auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        column->SetRole(UI::Role::Window);
        column->SetLabel("Gallery");
        column->SetSpacing(6);
        column->SetPadding({10, 10, 10, 10});
        root = column.get();

        label = &column->Add(std::make_unique<UI::Label>("Heading"));
        button = Add<UI::PushButton>("OK");
        check = Add<UI::CheckBox>("Remember");
        auto radios = std::make_unique<UI::RadioGroup>(window);
        radios->SetLabel("Speed");
        group = radios.get();
        fast = &group->AddRadio(std::make_unique<UI::RadioButton>("Fast"));
        slow = &group->AddRadio(std::make_unique<UI::RadioButton>("Slow"));
        column->Add(std::move(radios));
        toggle = Add<UI::Switch>("Wi-Fi");
        slider = Add<UI::Slider>();
        slider->SetLabel("Volume");
        slider->SetRange(0, 100);
        slider->SetStep(5);
        slider->SetValue(40);
        progress = Add<UI::ProgressBar>();
        progress->SetLabel("Progress");
        progress->SetValue(250);
        field = Add<UI::TextField>(window);
        field->SetLabel("Name");
        field->SetText("Ada");
        search = Add<UI::TextField>(window);
        search->SetPlaceholder("Search");
        secret = Add<UI::TextField>(window);
        secret->SetLabel("Password");
        secret->SetProtected(true);
        area = Add<UI::TextArea>(window);
        area->SetLabel("Notes");
        area->SetRows(2);
        list = Add<UI::ListView>(window);
        list->SetLabel("Files");
        for (const char* name : {"home", "system", "notes.txt"})
        {
            list->AddItem(name);
        }
        table = Add<UI::TableView>();
        table->SetLabel("Tasks");
        table->SetVisibleRows(3);
        table->AddColumn("Name");
        table->AddColumn("Size", UI::TableView::ColumnKind::Number);
        table->AddRow({"beta", "20"});
        table->AddRow({"alpha", "100"});
        table->AddRow({"gamma", "3"});
        tabs = Add<UI::TabBar>();
        tabs->SetLabel("Views");
        tabs->AddTab("One");
        tabs->AddTab("Two");
        segments = Add<UI::SegmentedControl>();
        segments->SetLabel("Mode");
        segments->AddItem("A");
        segments->AddItem("B");
        grid = Add<UI::IconGrid>();
        grid->SetLabel("Apps");
        grid->AddItem("Files", UI::GlyphId::Folder);
        grid->AddItem("Notes", UI::GlyphId::Note);
        auto scroller = std::make_unique<UI::ScrollView>();
        scroller->SetLabel("Scroller");
        scroller->SetPreferredSize({200, 40});
        scroller->SetContent(std::make_unique<UI::Label>("Inside"));
        scroll = scroller.get();
        column->Add(std::move(scroller));
        window.GetRoot().SetContent(std::move(column));
        driver.Settle();
    }

    template <typename T, typename... Arguments>
    T* Add(Arguments&&... arguments)
    {
        return static_cast<T*>(
            &root->Add(std::make_unique<T>(std::forward<Arguments>(arguments)...)));
    }

    UI::NodeId IdOf(const UI::Widget* widget, uint32_t sub = 0) const
    {
        return {widget->Id(), sub};
    }

    UI::SemanticNode Node(const UI::Widget* widget, uint32_t sub = 0) const
    {
        UI::SemanticNode node;
        REQUIRE(UI::DescribeNode(window, IdOf(widget, sub), &node) == UI::AccessStatus::Ok);
        return node;
    }

    UI::OffscreenHost host;
    UI::Window window;
    Driver driver;
    UI::Theme theme;
    UI::Box* root = nullptr;
    UI::Widget* label = nullptr;
    UI::PushButton* button = nullptr;
    UI::CheckBox* check = nullptr;
    UI::RadioGroup* group = nullptr;
    UI::RadioButton* fast = nullptr;
    UI::RadioButton* slow = nullptr;
    UI::Switch* toggle = nullptr;
    UI::Slider* slider = nullptr;
    UI::ProgressBar* progress = nullptr;
    UI::TextField* field = nullptr;
    UI::TextField* search = nullptr;
    UI::TextField* secret = nullptr;
    UI::TextArea* area = nullptr;
    UI::ListView* list = nullptr;
    UI::TableView* table = nullptr;
    UI::TabBar* tabs = nullptr;
    UI::SegmentedControl* segments = nullptr;
    UI::IconGrid* grid = nullptr;
    UI::ScrollView* scroll = nullptr;
};

std::vector<UI::NodeId> ChildrenOf(const UI::Window& window, UI::NodeId id)
{
    std::vector<UI::NodeId> all;
    UI::NodeId buffer[8];
    for (;;)
    {
        size_t count = 0;
        size_t total = 0;
        REQUIRE(UI::ListChildren(window, id, all.size(), buffer, 8, &count, &total) ==
                UI::AccessStatus::Ok);
        all.insert(all.end(), buffer, buffer + count);
        if (count == 0 || all.size() >= total)
        {
            return all;
        }
    }
}

// One node as a line without its place in the tree: what a change of the node changes.
std::string Line(const UI::SemanticNode& node, bool with_bounds)
{
    std::ostringstream line;
    line << UI::RoleName(node.role) << '|' << node.name << '|' << node.value << '|' << node.number
         << '|' << node.description << '|' << node.states << '|' << node.actions << '|'
         << node.set_size << '|' << node.set_index << '|' << node.text_length << '|' << node.caret
         << '|' << node.anchor;
    if (with_bounds)
    {
        line << '|' << node.bounds.x << ',' << node.bounds.y << ',' << node.bounds.width << ','
             << node.bounds.height;
    }
    return line.str();
}

} // namespace

// ---- T19: describe ----

TEST_CASE("ui semantic: every widget is a node with its role, label and flags", "[ui][semantic]")
{
    Gallery gallery;
    const UI::SemanticNode node = gallery.Node(gallery.button);
    CHECK(node.role == UI::Role::Button);
    CHECK(node.name == "OK");
    CHECK(node.id == UI::NodeId{gallery.button->Id(), 0});
    CHECK(node.parent == UI::NodeId{gallery.root->Id(), 0});
    CHECK(Has(node, UI::State::Enabled));
    CHECK(Has(node, UI::State::Visible));
    CHECK(Has(node, UI::State::Focusable));
    CHECK_FALSE(Has(node, UI::State::Focused));
    CHECK(Can(node, UI::Action::Press));
    CHECK(Can(node, UI::Action::Focus));
    const UI::Rectangle bounds = gallery.button->Bounds();
    CHECK(node.bounds.x == gallery.root->Bounds().x + bounds.x);
    CHECK(node.bounds.y == gallery.root->Bounds().y + bounds.y);
    CHECK(node.bounds.width == bounds.width);
    CHECK(node.bounds.height == bounds.height);

    gallery.button->SetEnabled(false);
    const UI::SemanticNode disabled = gallery.Node(gallery.button);
    CHECK_FALSE(Has(disabled, UI::State::Enabled));
    CHECK_FALSE(Has(disabled, UI::State::Focusable));
    CHECK(disabled.actions == 0);
    gallery.button->SetEnabled(true);

    gallery.button->SetVisible(false);
    CHECK_FALSE(Has(gallery.Node(gallery.button), UI::State::Visible));
    gallery.button->SetVisible(true);

    CHECK(gallery.window.SetFocus(gallery.button));
    CHECK(Has(gallery.Node(gallery.button), UI::State::Focused));
}

TEST_CASE("ui semantic: a widget with no control of its own is a named box", "[ui][semantic]")
{
    Gallery gallery;
    const UI::SemanticNode node = gallery.Node(gallery.root);
    CHECK(node.role == UI::Role::Window);
    CHECK(node.name == "Gallery");
    CHECK_FALSE(Has(node, UI::State::Focusable));
    CHECK(node.parent == UI::NodeId{0, 0});
    UI::SemanticNode none;
    CHECK(UI::DescribeNode(gallery.window, {gallery.root->Id(), 7}, &none) ==
          UI::AccessStatus::NoSuchNode);
    CHECK(UI::DescribeNode(gallery.window, {0, 0}, &none) == UI::AccessStatus::NoSuchNode);
}

TEST_CASE("ui semantic: toggles, radios, sliders and progress bars", "[ui][semantic]")
{
    Gallery gallery;
    const UI::SemanticNode check = gallery.Node(gallery.check);
    CHECK(check.role == UI::Role::CheckBox);
    CHECK_FALSE(Has(check, UI::State::Checked));
    CHECK(Can(check, UI::Action::Toggle));
    gallery.check->SetChecked(true);
    CHECK(Has(gallery.Node(gallery.check), UI::State::Checked));

    CHECK_FALSE(Has(gallery.Node(gallery.toggle), UI::State::Checked));
    gallery.toggle->SetChecked(true);
    CHECK(gallery.Node(gallery.toggle).role == UI::Role::Switch);
    CHECK(Has(gallery.Node(gallery.toggle), UI::State::Checked));

    const UI::SemanticNode radios = gallery.Node(gallery.group);
    CHECK(radios.role == UI::Role::RadioGroup);
    CHECK(radios.set_size == 2);
    CHECK(radios.value.empty());
    gallery.slow->SetChecked(true);
    CHECK(gallery.Node(gallery.group).value == "Slow");
    const UI::SemanticNode slow = gallery.Node(gallery.slow);
    CHECK(slow.role == UI::Role::RadioButton);
    CHECK(slow.set_size == 2);
    CHECK(slow.set_index == 2);
    CHECK(Has(slow, UI::State::Checked));
    CHECK_FALSE(Has(gallery.Node(gallery.fast), UI::State::Checked));

    const UI::SemanticNode slider = gallery.Node(gallery.slider);
    CHECK(slider.role == UI::Role::Slider);
    CHECK(slider.has_range);
    CHECK(slider.number == 40);
    CHECK(slider.minimum == 0);
    CHECK(slider.maximum == 100);
    CHECK(slider.step == 5);
    CHECK(Can(slider, UI::Action::Increment));
    CHECK(Can(slider, UI::Action::Decrement));
    CHECK(Can(slider, UI::Action::SetValue));

    const UI::SemanticNode progress = gallery.Node(gallery.progress);
    CHECK(progress.has_range);
    CHECK(progress.number == 250);
    CHECK(progress.maximum == 1000);
    CHECK_FALSE(Has(progress, UI::State::Busy));
    gallery.progress->SetIndeterminate(true);
    const UI::SemanticNode busy = gallery.Node(gallery.progress);
    CHECK_FALSE(busy.has_range);
    CHECK(Has(busy, UI::State::Busy));
}

TEST_CASE("ui semantic: text fields and areas", "[ui][semantic]")
{
    Gallery gallery;
    gallery.field->SetCaret(1);
    UI::SemanticNode node = gallery.Node(gallery.field);
    CHECK(node.role == UI::Role::TextField);
    CHECK(node.name == "Name");
    CHECK(node.value == "Ada");
    CHECK(node.text_length == 3);
    CHECK(node.caret == 1);
    CHECK(node.anchor == 1);
    CHECK(Can(node, UI::Action::SetText));
    CHECK(Can(node, UI::Action::SetSelection));
    CHECK(Can(node, UI::Action::ShowMenu));
    CHECK_FALSE(Has(node, UI::State::ReadOnly));

    gallery.field->SetReadOnly(true);
    gallery.field->SetError("Too short");
    node = gallery.Node(gallery.field);
    CHECK(Has(node, UI::State::ReadOnly));
    CHECK(Has(node, UI::State::Invalid));
    CHECK(node.description == "Too short");
    CHECK_FALSE(Can(node, UI::Action::SetText));

    // The placeholder names a field that has no label of its own.
    node = gallery.Node(gallery.search);
    CHECK(node.name == "Search");
    CHECK(node.value.empty());
    CHECK(node.text_length == 0);

    gallery.window.SetFocus(gallery.area);
    gallery.driver.Settle();
    node = gallery.Node(gallery.area);
    CHECK(node.role == UI::Role::TextArea);
    CHECK(Has(node, UI::State::Multiline));
    gallery.driver.Type("hi");
    gallery.driver.Preedit("ab", 2, 2);
    node = gallery.Node(gallery.area);
    CHECK(node.value == "hi");
    CHECK(node.text_length == 2);
    CHECK(Has(node, UI::State::Composing));
    gallery.driver.PreeditEnd();
    node = gallery.Node(gallery.area);
    CHECK(node.value == "hiab");
    CHECK_FALSE(Has(node, UI::State::Composing));
}

TEST_CASE("ui semantic: a protected field has no value and counts characters", "[ui][semantic]")
{
    Gallery gallery;
    gallery.secret->SetText("h\xC3\xA9llo");
    gallery.secret->SetCaret(3);
    const UI::SemanticNode node = gallery.Node(gallery.secret);
    CHECK(Has(node, UI::State::Protected));
    CHECK(node.value.empty());
    CHECK(node.text_length == 5);
    CHECK(node.caret == 2);
    CHECK(node.anchor == 2);
    UI::TextInputInfo info;
    CHECK_FALSE(gallery.secret->TextInput(&info));
    gallery.secret->SetProtected(false);
    CHECK(gallery.secret->TextInput(&info));
    CHECK(gallery.Node(gallery.secret).value == "h\xC3\xA9llo");
}

TEST_CASE("ui semantic: lists show the rows that show and the selected one", "[ui][semantic]")
{
    Gallery gallery;
    gallery.list->SetSelected(1);
    const UI::SemanticNode list = gallery.Node(gallery.list);
    CHECK(list.role == UI::Role::List);
    CHECK(list.set_size == 3);
    CHECK(list.value == "system");
    const std::vector<UI::NodeId> rows = ChildrenOf(gallery.window, {gallery.list->Id(), 0});
    REQUIRE(rows.size() == 3);
    for (size_t index = 0; index < rows.size(); ++index)
    {
        CHECK(rows[index].sub == gallery.list->KeyAt(index));
        const UI::SemanticNode row = gallery.Node(gallery.list, rows[index].sub);
        CHECK(row.role == UI::Role::ListItem);
        CHECK(row.name == gallery.list->ItemText(index));
        CHECK(row.set_size == 3);
        CHECK(row.set_index == index + 1);
        CHECK(Has(row, UI::State::Selected) == (index == 1));
        CHECK(row.parent == UI::NodeId{gallery.list->Id(), 0});
        CHECK(Can(row, UI::Action::Press));
        CHECK(Can(row, UI::Action::Select));
        CHECK_FALSE(Has(row, UI::State::Clipped));
        const UI::Rectangle expected = gallery.list->RowRectangle(index);
        CHECK(row.bounds.height == expected.height);
        CHECK(row.bounds.y == UI::ToSurface(*gallery.list, expected).y);
    }
}

TEST_CASE("ui semantic: a list in a short scroll view lists only what shows", "[ui][semantic]")
{
    UITest::UseSystemFonts();
    REQUIRE(UI::LoadArt(FEATHEROS_OUTLINES_FILE) == Graphics::OutlineStatus::Ok);
    UI::OffscreenHost host({200, 100});
    UI::Window window(host);
    Driver driver(host, window);
    window.SetTheme(UI::BaseTheme(UI::ThemeId::Dusk));
    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetScrollAxes(false, true);
    UI::ScrollView* scroller = scroll.get();
    auto list = std::make_unique<UI::ListView>(window);
    UI::ListView* view = list.get();
    for (int index = 0; index < 50; ++index)
    {
        view->AddItem("row " + std::to_string(index));
    }
    scroll->SetContent(std::move(list));
    window.GetRoot().SetContent(std::move(scroll));
    driver.Settle();
    view->SetSelected(40);
    scroller->ScrollTo(0, 0);
    driver.Settle();
    const std::vector<UI::NodeId> rows = ChildrenOf(window, {view->Id(), 0});
    CHECK(rows.size() < 12);
    CHECK(rows.size() >= 4);
    // The selected row is there though it is out of view, and it is Clipped; the first row is
    // not, and a row far below is not listed.
    bool selected_listed = false;
    for (const UI::NodeId& id : rows)
    {
        UI::SemanticNode row;
        REQUIRE(UI::DescribeNode(window, id, &row) == UI::AccessStatus::Ok);
        if (Has(row, UI::State::Selected))
        {
            selected_listed = true;
            CHECK(Has(row, UI::State::Clipped));
        }
        else
        {
            CHECK_FALSE(Has(row, UI::State::Clipped));
        }
    }
    CHECK(selected_listed);
    CHECK(std::find(rows.begin(), rows.end(), UI::NodeId{view->Id(), view->KeyAt(0)}) !=
          rows.end());
    CHECK(std::find(rows.begin(), rows.end(), UI::NodeId{view->Id(), view->KeyAt(30)}) ==
          rows.end());
    // A row that does not show can still be described, and is Clipped.
    UI::SemanticNode far;
    REQUIRE(UI::DescribeNode(window, {view->Id(), view->KeyAt(30)}, &far) ==
            UI::AccessStatus::Ok);
    CHECK(Has(far, UI::State::Clipped));
    // After scrolling to it the first rows are gone.
    scroller->ScrollTo(0, 30 * UI::ListView::RowHeight);
    const std::vector<UI::NodeId> scrolled = ChildrenOf(window, {view->Id(), 0});
    CHECK(std::find(scrolled.begin(), scrolled.end(), UI::NodeId{view->Id(), view->KeyAt(0)}) ==
          scrolled.end());
    CHECK(std::find(scrolled.begin(), scrolled.end(), UI::NodeId{view->Id(), view->KeyAt(31)}) !=
          scrolled.end());
}

TEST_CASE("ui semantic: a table has headers, rows and cells", "[ui][semantic]")
{
    Gallery gallery;
    gallery.table->SortBy(1, false);
    gallery.table->SetSelected(1);
    gallery.driver.Settle();
    const UI::SemanticNode table = gallery.Node(gallery.table);
    CHECK(table.role == UI::Role::Table);
    CHECK(table.set_size == 3);
    const std::vector<UI::NodeId> children = ChildrenOf(gallery.window, {gallery.table->Id(), 0});
    // Two headers, then the rows in the order they show: sorted by size, descending.
    REQUIRE(children.size() == 5);
    const UI::SemanticNode name = gallery.Node(gallery.table, children[0].sub);
    CHECK(name.role == UI::Role::ColumnHeader);
    CHECK(name.name == "Name");
    CHECK(Can(name, UI::Action::Sort));
    CHECK_FALSE(Has(name, UI::State::SortedUp));
    const UI::SemanticNode size = gallery.Node(gallery.table, children[1].sub);
    CHECK(size.name == "Size");
    CHECK(Has(size, UI::State::SortedDown));
    CHECK_FALSE(Has(size, UI::State::SortedUp));
    const char* expected[] = {"alpha", "beta", "gamma"};
    for (size_t position = 0; position < 3; ++position)
    {
        const UI::NodeId id = children[2 + position];
        CHECK((id.sub & 0xFF) == 0);
        const UI::SemanticNode row = gallery.Node(gallery.table, id.sub);
        CHECK(row.role == UI::Role::Row);
        CHECK(row.name == expected[position]);
        CHECK(row.set_index == position + 1);
        CHECK(row.set_size == 3);
        CHECK(Has(row, UI::State::Selected) == (row.name == "alpha"));
        const std::vector<UI::NodeId> cells = ChildrenOf(gallery.window, id);
        REQUIRE(cells.size() == 2);
        CHECK(cells[0].sub == (id.sub | 1));
        CHECK(cells[1].sub == (id.sub | 2));
        const UI::SemanticNode first = gallery.Node(gallery.table, cells[0].sub);
        CHECK(first.role == UI::Role::Cell);
        CHECK(first.name == expected[position]);
        CHECK(first.parent == id);
    }
    CHECK(gallery.table->KeyAt(1) == (children[2].sub >> 8));
}

TEST_CASE("ui semantic: tabs, segments and icons", "[ui][semantic]")
{
    Gallery gallery;
    gallery.tabs->SetSelected(1);
    UI::SemanticNode node = gallery.Node(gallery.tabs);
    CHECK(node.role == UI::Role::TabList);
    CHECK(node.value == "Two");
    const std::vector<UI::NodeId> tabs = ChildrenOf(gallery.window, {gallery.tabs->Id(), 0});
    REQUIRE(tabs.size() == 2);
    node = gallery.Node(gallery.tabs, tabs[1].sub);
    CHECK(node.role == UI::Role::Tab);
    CHECK(node.name == "Two");
    CHECK(Has(node, UI::State::Selected));
    CHECK(node.set_index == 2);
    CHECK_FALSE(Has(gallery.Node(gallery.tabs, tabs[0].sub), UI::State::Selected));

    gallery.segments->SetSelected(0);
    const std::vector<UI::NodeId> items = ChildrenOf(gallery.window, {gallery.segments->Id(), 0});
    REQUIRE(items.size() == 2);
    CHECK(Has(gallery.Node(gallery.segments, items[0].sub), UI::State::Selected));
    CHECK(gallery.Node(gallery.segments).value == "A");

    gallery.grid->SetSelected(1);
    const std::vector<UI::NodeId> cells = ChildrenOf(gallery.window, {gallery.grid->Id(), 0});
    REQUIRE(cells.size() == 2);
    node = gallery.Node(gallery.grid, cells[1].sub);
    CHECK(node.name == "Notes");
    CHECK(Has(node, UI::State::Selected));
}

TEST_CASE("ui semantic: every focusable node has a role and a name, in tab order (I14, I25)",
          "[ui][semantic]")
{
    Gallery gallery;
    std::vector<uint32_t> order;
    for (const UI::WalkedNode& entry : UI::WalkTree(gallery.window))
    {
        if (entry.node.id.sub == 0)
        {
            order.push_back(entry.node.id.widget);
        }
        if (Has(entry.node, UI::State::Focusable))
        {
            CHECK(entry.node.role != UI::Role::Generic);
            CHECK_FALSE(entry.node.name.empty());
        }
    }
    // Focus walks the Tab stops once round; each is a node and they come in the tree's order.
    std::vector<uint32_t> stops;
    gallery.driver.Tap(KeyTab);
    const UI::Widget* first = gallery.window.Focus();
    REQUIRE(first != nullptr);
    stops.push_back(first->Id());
    for (int guard = 0; guard < 64; ++guard)
    {
        gallery.driver.Tap(KeyTab);
        if (gallery.window.Focus() == first)
        {
            break;
        }
        stops.push_back(gallery.window.Focus()->Id());
    }
    CHECK(stops.size() >= 14);
    size_t at = 0;
    for (const uint32_t stop : stops)
    {
        while (at < order.size() && order[at] != stop)
        {
            ++at;
        }
        REQUIRE(at < order.size());
        ++at;
    }
    // Exactly one node is Focused and it is the window's focus (I16).
    size_t focused = 0;
    for (const UI::WalkedNode& entry : UI::WalkTree(gallery.window))
    {
        if (Has(entry.node, UI::State::Focused))
        {
            ++focused;
            CHECK(entry.node.id.widget == gallery.window.Focus()->Id());
        }
    }
    CHECK(focused == 1);
}

TEST_CASE("ui semantic: the tree dumps as lines", "[ui][semantic]")
{
    Gallery gallery;
    const std::string dump = UI::DumpTree(gallery.window);
    const std::string quiet = UI::DumpTree(gallery.window, false);
    CHECK(dump.find("Window \"Gallery\" {Enabled,Visible} ") == 0);
    CHECK(quiet.find("Window \"Gallery\" {Enabled,Visible}\n") == 0);
    CHECK(quiet.find("  Button \"OK\" {Enabled,Visible,Focusable}\n") != std::string::npos);
    CHECK(quiet.find("  Slider \"Volume\" =40 {Enabled,Visible,Focusable}\n") != std::string::npos);
    CHECK(quiet.find("  TextField \"Name\" =\"Ada\" {Enabled,Visible,Focusable}\n") !=
          std::string::npos);
    CHECK(quiet.find("  TextField \"Password\" {Enabled,Visible,Focusable,Protected}\n") !=
          std::string::npos);
    CHECK(quiet.find("    ColumnHeader \"Name\"") != std::string::npos);
    CHECK(quiet.find("      Cell \"beta\"") != std::string::npos);
    // The scroll view's own widgets are not nodes: its content is its child.
    CHECK(quiet.find("  ScrollView \"Scroller\"") != std::string::npos);
    CHECK(quiet.find("    Label \"Inside\"") != std::string::npos);
    size_t lines = 0;
    for (const char character : dump)
    {
        lines += character == '\n' ? 1 : 0;
    }
    CHECK(lines == UI::WalkTree(gallery.window).size());
}

TEST_CASE("ui semantic: a dump escapes and cuts what it prints", "[ui][semantic]")
{
    Gallery gallery;
    gallery.label->SetLabel("a\"b\\c\nd\x01");
    gallery.field->SetText(std::string(300, 'x'));
    const std::string dump = UI::DumpTree(gallery.window, false);
    CHECK(dump.find("Label \"a\\\"b\\\\c\\x0ad\\x01\"") != std::string::npos);
    CHECK(dump.find(std::string(255, 'x') + "...\"") != std::string::npos);
    CHECK(dump.find(std::string(256, 'x')) == std::string::npos);
    // One line per node whatever the strings hold.
    for (const char character : dump)
    {
        const unsigned char byte = static_cast<unsigned char>(character);
        CHECK((byte >= 0x20 || byte == '\n'));
    }
}

TEST_CASE("ui semantic: an identifier is cut at 255 bytes", "[ui][semantic]")
{
    Gallery gallery;
    CHECK(gallery.button->Identifier().empty());
    gallery.button->SetIdentifier(std::string(255, 'a'));
    CHECK(gallery.button->Identifier() == std::string(255, 'a'));
    gallery.button->SetIdentifier(std::string(256, 'b'));
    CHECK(gallery.button->Identifier() == std::string(255, 'b'));
    gallery.button->SetIdentifier(std::string(100000, 'c'));
    CHECK(gallery.button->Identifier().size() == 255);
    gallery.button->SetIdentifier("ok");
    CHECK(gallery.button->Identifier() == "ok");
    gallery.button->SetIdentifier("");
    CHECK(gallery.button->Identifier().empty());
}

TEST_CASE("ui semantic: a dump shows an identifier only when one is set", "[ui][semantic]")
{
    Gallery gallery;
    const std::string before = UI::DumpTree(gallery.window, false);
    CHECK(before.find('#') == std::string::npos);
    gallery.button->SetIdentifier("ok");
    const std::string after = UI::DumpTree(gallery.window, false);
    CHECK(after.find("  Button \"OK\" #\"ok\" {Enabled,Visible,Focusable}\n") !=
          std::string::npos);
    std::string stripped = after;
    stripped.erase(stripped.find(" #\"ok\""), 6);
    CHECK(stripped == before);
    gallery.button->SetIdentifier("a\"b\n");
    CHECK(UI::DumpTree(gallery.window, false).find(" #\"a\\\"b\\x0a\" {") != std::string::npos);
    gallery.button->SetIdentifier("");
    CHECK(UI::DumpTree(gallery.window, false) == before);
}

TEST_CASE("ui semantic: a widget's node tells its identifier and nothing else changes",
          "[ui][semantic]")
{
    Gallery gallery;
    const UI::SemanticNode plain = gallery.Node(gallery.button);
    CHECK(plain.identifier.empty());
    gallery.button->SetIdentifier("ok");
    const UI::SemanticNode named = gallery.Node(gallery.button);
    CHECK(named.identifier == "ok");
    CHECK(std::string(named.identifier) == gallery.button->Identifier());
    CHECK(Line(named, true) == Line(plain, true));
    CHECK(named.name == "OK");
    CHECK(named.description == plain.description);
    CHECK(named.shortcut == plain.shortcut);
    CHECK(named.parent == plain.parent);
    CHECK(named.id == plain.id);
}

TEST_CASE("ui semantic: the identifier of a node is the same text through the access protocol",
          "[ui][semantic][access]")
{
    namespace W = FeatherOS::Desktop::Wire;
    Gallery gallery;
    const auto through_the_wire = [](const UI::SemanticNode& node)
    {
        W::AccessNode body = {};
        body.caret = W::AccessNone;
        body.anchor = W::AccessNone;
        W::CopyString(body.identifier, W::AccessTextLength, std::string(node.identifier).c_str());
        REQUIRE(W::ValidAccessNode(body));
        uint8_t bytes[W::MaxMessageSize];
        const size_t size = W::Encode(1, body, bytes, sizeof(bytes));
        REQUIRE(size != 0);
        W::Decoder decoder(W::Direction::Requests);
        REQUIRE(decoder.Feed(bytes, size) == size);
        W::Message message;
        REQUIRE(decoder.Next(&message) == W::DecodeStatus::Ready);
        REQUIRE(message.opcode == W::Opcode::AccessNode);
        return std::string(message.body.access_node.identifier);
    };
    for (const std::string& identifier :
         {std::string(), std::string("ok"), std::string(255, 'a'), std::string("h\xC3\xA9llo")})
    {
        gallery.button->SetIdentifier(identifier);
        const UI::SemanticNode node = gallery.Node(gallery.button);
        CHECK(std::string(node.identifier) == gallery.button->Identifier());
        CHECK(through_the_wire(node) == gallery.button->Identifier());
    }
    gallery.list->SetIdentifier("list");
    CHECK(through_the_wire(gallery.Node(gallery.list)) == "list");
    CHECK(through_the_wire(gallery.Node(gallery.list, gallery.list->KeyAt(0))).empty());
    // A longer one is cut by the widget before it is told.
    gallery.button->SetIdentifier(std::string(1000, 'z'));
    CHECK(through_the_wire(gallery.Node(gallery.button)) == std::string(255, 'z'));
}

TEST_CASE("ui semantic: the items of a collection have no identifier", "[ui][semantic]")
{
    Gallery gallery;
    gallery.list->SetIdentifier("list");
    gallery.table->SetIdentifier("table");
    gallery.tabs->SetIdentifier("tabs");
    gallery.segments->SetIdentifier("segments");
    size_t named = 0;
    size_t items = 0;
    for (const UI::WalkedNode& walked : UI::WalkTree(gallery.window))
    {
        CHECK(walked.identifier == walked.node.identifier);
        if (walked.node.id.sub != 0)
        {
            ++items;
            CHECK(walked.identifier.empty());
        }
        named += walked.identifier.empty() ? 0 : 1;
    }
    CHECK(named == 4);
    CHECK(items > 4);
    const std::string dump = UI::DumpTree(gallery.window, false);
    CHECK(dump.find("ListItem \"") != std::string::npos);
    CHECK(dump.find("ListItem \"system\" #") == std::string::npos);
    for (size_t at = dump.find("ListItem"); at != std::string::npos;
         at = dump.find("ListItem", at + 1))
    {
        CHECK(dump.substr(at, dump.find('\n', at) - at).find('#') == std::string::npos);
    }
}

namespace
{

std::string ReadTree(const std::string& name)
{
    std::ifstream file(std::string(FEATHEROS_TREE_DIRECTORY) + "/" + name + ".tree",
                       std::ios::binary);
    std::ostringstream text;
    text << file.rdbuf();
    return text.str();
}

} // namespace

// The gallery's tree without the bounds, which follow the fonts and are pinned by the sheets.
// FEATHEROS_UI_UPDATE_TREE=1 writes the file again.
TEST_CASE("ui semantic: the gallery's tree equals the pinned one", "[ui][semantic]")
{
    Gallery gallery;
    const std::string dump = UI::DumpTree(gallery.window, false);
    if (std::getenv("FEATHEROS_UI_UPDATE_TREE") != nullptr)
    {
        std::ofstream(std::string(FEATHEROS_TREE_DIRECTORY) + "/semantic_gallery.tree",
                      std::ios::binary)
            << dump;
    }
    CHECK(dump == ReadTree("semantic_gallery"));
}

// ---- T20: identity ----

namespace
{

uint64_t Key(UI::NodeId id)
{
    return (uint64_t{id.widget} << 32) | id.sub;
}

struct Event
{
    UI::NodeId id;
    UI::SemanticEvent kind;
};

// What a reader would hold of the tree: each node's line and each node's children.
struct Snapshot
{
    std::map<uint64_t, std::string> lines;
    std::map<uint64_t, std::vector<uint64_t>> children;
};

Snapshot Take(const UI::Window& window)
{
    Snapshot snapshot;
    std::vector<uint64_t> stack;
    for (const UI::WalkedNode& entry : UI::WalkTree(window))
    {
        const uint64_t key = Key(entry.node.id);
        stack.resize(entry.depth);
        snapshot.lines[key] = Line(entry.node, false);
        snapshot.children[key];
        if (!stack.empty())
        {
            snapshot.children[stack.back()].push_back(key);
        }
        stack.push_back(key);
    }
    return snapshot;
}

// What changed between two snapshots must have been told, and when `exact`, only that was told.
void CompareWithEvents(const Snapshot& before, const Snapshot& after,
                       const std::vector<Event>& events, bool exact)
{
    std::set<uint32_t> told;
    std::set<uint32_t> strict;
    std::set<uint64_t> children_told;
    std::string heard;
    for (const Event& event : events)
    {
        heard += " " + std::to_string(event.id.widget) + "/" + std::to_string(event.id.sub) + ":" +
                 std::to_string(static_cast<int>(event.kind));
        // An item no reader sees (a row that does not show) is told about for nobody.
        if (event.id.sub != 0 && before.lines.count(Key(event.id)) == 0 &&
            after.lines.count(Key(event.id)) == 0)
        {
            continue;
        }
        // Children is said of a whole collection, and may say it of rows nobody sees.
        if (event.kind != UI::SemanticEvent::Children)
        {
            strict.insert(event.id.widget);
        }
        told.insert(event.id.widget);
        // The selected item is listed whether it shows or not, so a change of selection may change
        // the list; its own event says so.
        if (event.kind == UI::SemanticEvent::Children ||
            event.kind == UI::SemanticEvent::Selection)
        {
            children_told.insert(Key(event.id));
        }
    }
    std::set<uint32_t> changed;
    for (const auto& [key, line] : after.lines)
    {
        const auto old = before.lines.find(key);
        if (old != before.lines.end() && old->second != line)
        {
            changed.insert(static_cast<uint32_t>(key >> 32));
        }
    }
    for (const auto& [key, list] : after.children)
    {
        const auto old = before.children.find(key);
        if (old != before.children.end() && old->second != list)
        {
            changed.insert(static_cast<uint32_t>(key >> 32));
            std::string was;
            std::string now;
            for (const uint64_t child : old->second)
            {
                was += " " + std::to_string(child & 0xFFFFFFFF);
            }
            for (const uint64_t child : list)
            {
                now += " " + std::to_string(child & 0xFFFFFFFF);
            }
            INFO("children of " << (key >> 32) << "/" << (key & 0xFFFFFFFF) << " "
                                << after.lines.at(key) << "\nbefore" << was << "\nafter" << now);
            REQUIRE(children_told.count(key) == 1);
        }
    }
    for (const uint32_t widget : changed)
    {
        INFO("widget " << widget << " changed and nothing was told");
        REQUIRE(told.count(widget) == 1);
    }
    if (exact)
    {
        // A widget that is in neither tree (hidden, or removed), or in only one, may be told
        // about all the same: its last words.
        std::set<uint32_t> present;
        for (const auto& entry : before.lines)
        {
            const bool stays = after.lines.count(entry.first) == 1;
            if (stays)
            {
                present.insert(static_cast<uint32_t>(entry.first >> 32));
            }
            else
            {
                changed.insert(static_cast<uint32_t>(entry.first >> 32));
            }
        }
        for (const auto& entry : after.lines)
        {
            if (before.lines.count(entry.first) == 0)
            {
                changed.insert(static_cast<uint32_t>(entry.first >> 32));
            }
            present.insert(static_cast<uint32_t>(entry.first >> 32));
        }
        for (const uint32_t widget : strict)
        {
            if (present.count(widget) == 0 && changed.count(widget) == 0)
            {
                continue;
            }
            std::string lines;
            for (const auto* snapshot : {&before, &after})
            {
                lines += "\n--";
                for (const auto& entry : snapshot->lines)
                {
                    if (static_cast<uint32_t>(entry.first >> 32) == widget)
                    {
                        lines += "\n" + std::to_string(entry.first & 0xFFFFFFFF) + " " + entry.second;
                    }
                }
            }
            INFO("widget " << widget << " was told about and did not change; events" << heard
                           << lines);
            REQUIRE(changed.count(widget) == 1);
        }
    }
}

} // namespace

TEST_CASE("ui semantic: ids are never 0 and never reused", "[ui][semantic]")
{
    std::set<uint32_t> seen;
    for (int count = 0; count < 100000; ++count)
    {
        UI::Widget widget;
        CHECK(widget.Id() != 0);
        CHECK(seen.insert(widget.Id()).second);
    }
}

TEST_CASE("ui semantic: a removed widget's id names nothing for ever", "[ui][semantic]")
{
    Gallery gallery;
    const uint32_t id = gallery.button->Id();
    const uint32_t list_id = gallery.list->Id();
    UI::SemanticNode node;
    REQUIRE(UI::DescribeNode(gallery.window, {id, 0}, &node) == UI::AccessStatus::Ok);
    std::unique_ptr<UI::Widget> removed = gallery.root->Remove(*gallery.button);
    REQUIRE(removed != nullptr);
    CHECK(UI::DescribeNode(gallery.window, {id, 0}, &node) == UI::AccessStatus::NoSuchNode);
    CHECK(UI::PerformAction(gallery.window, {id, 0}, UI::Action::Press) ==
          UI::AccessStatus::NoSuchNode);
    // A removed subtree takes its widgets' items with it.
    const uint32_t row = gallery.list->KeyAt(0);
    removed.reset();
    gallery.root->Remove(*gallery.list);
    CHECK(UI::DescribeNode(gallery.window, {list_id, row}, &node) ==
          UI::AccessStatus::NoSuchNode);
    CHECK(UI::DescribeNode(gallery.window, {id, 0}, &node) == UI::AccessStatus::NoSuchNode);
    // New widgets get new ids.
    UI::Widget& added = gallery.root->Add(std::make_unique<UI::Label>("new"));
    CHECK(added.Id() != id);
    CHECK(added.Id() != list_id);
}

TEST_CASE("ui semantic: item keys follow their items and are never given again",
          "[ui][semantic]")
{
    Gallery gallery;
    std::mt19937 random(7);
    std::set<uint32_t> ever;
    std::vector<uint32_t> model;
    UI::ListView& list = *gallery.list;
    list.Clear();
    for (int step = 0; step < 4000; ++step)
    {
        const uint32_t pick = random() % 10;
        if (pick < 5 && model.size() < 30)
        {
            const size_t index = list.AddItem("item");
            REQUIRE(index == model.size());
            const uint32_t key = list.KeyAt(index);
            CHECK(key != 0);
            CHECK(ever.insert(key).second);
            model.push_back(key);
        }
        else if (pick < 9 && !model.empty())
        {
            const size_t index = random() % model.size();
            const uint32_t gone = model[index];
            list.RemoveItem(index);
            model.erase(model.begin() + static_cast<std::ptrdiff_t>(index));
            CHECK(list.IndexOf(gone) == UI::ListView::None);
        }
        else if (pick == 9 && random() % 8 == 0)
        {
            list.Clear();
            model.clear();
        }
        REQUIRE(list.ItemCount() == model.size());
        for (size_t index = 0; index < model.size(); ++index)
        {
            REQUIRE(list.KeyAt(index) == model[index]);
            REQUIRE(list.IndexOf(model[index]) == index);
        }
        CHECK(list.KeyAt(model.size()) == 0);
    }
}

TEST_CASE("ui semantic: a table's rows keep their keys through sorts and removals",
          "[ui][semantic]")
{
    Gallery gallery;
    std::mt19937 random(11);
    UI::TableView& table = *gallery.table;
    table.Clear();
    std::set<uint32_t> ever;
    std::map<uint32_t, std::string> names;
    for (int step = 0; step < 300; ++step)
    {
        if (random() % 3 != 0 && table.RowCount() < 12)
        {
            const std::string name = "row" + std::to_string(step);
            const size_t index = table.AddRow({name, std::to_string(random() % 100)});
            const uint32_t key = table.KeyAt(index);
            CHECK(ever.insert(key).second);
            names[key] = name;
        }
        else if (table.RowCount() > 0)
        {
            const size_t index = random() % table.RowCount();
            const uint32_t gone = table.KeyAt(index);
            table.RemoveRow(index);
            names.erase(gone);
            UI::SemanticNode node;
            CHECK(UI::DescribeNode(gallery.window, {table.Id(), gone << 8}, &node) ==
                  UI::AccessStatus::NoSuchNode);
        }
        table.SortBy(random() % 3, random() % 2 == 0);
        gallery.driver.Settle();
        REQUIRE(table.RowCount() == names.size());
        for (size_t index = 0; index < table.RowCount(); ++index)
        {
            const uint32_t key = table.KeyAt(index);
            REQUIRE(names.count(key) == 1);
            REQUIRE(table.IndexOf(key) == index);
            UI::SemanticNode row;
            REQUIRE(UI::DescribeNode(gallery.window, {table.Id(), key << 8}, &row) ==
                    UI::AccessStatus::Ok);
            CHECK(row.name == names[key]);
            CHECK(row.set_index == table.PositionOf(index) + 1);
        }
    }
}

TEST_CASE("ui semantic: keys of tabs, segments and cells", "[ui][semantic]")
{
    Gallery gallery;
    const uint32_t first = gallery.tabs->KeyAt(0);
    const uint32_t second = gallery.tabs->KeyAt(1);
    CHECK(first != 0);
    CHECK(second != first);
    CHECK(gallery.tabs->IndexOf(second) == 1);
    CHECK(gallery.tabs->IndexOf(99999) == gallery.tabs->TabCount());
    CHECK(gallery.segments->IndexOf(gallery.segments->KeyAt(1)) == 1);
    CHECK(gallery.grid->IndexOf(gallery.grid->KeyAt(1)) == 1);
    CHECK(gallery.grid->IndexOf(0) == UI::IconGrid::None);
}

TEST_CASE("ui semantic: keys are numbered again when the counter runs out", "[ui][semantic]")
{
    UI::ItemKeys keys(5);
    bool renumbered = false;
    for (uint32_t expected = 1; expected <= 5; ++expected)
    {
        CHECK(keys.Add(&renumbered) == expected);
        CHECK_FALSE(renumbered);
    }
    keys.Remove(1);
    keys.Remove(1);
    CHECK(keys.Size() == 3);
    // The counter is spent: the three left are 1, 4 and 5, numbered 1, 2, 3 and the new one is 4.
    CHECK(keys.Add(&renumbered) == 4);
    CHECK(renumbered);
    CHECK(keys.KeyAt(0) == 1);
    CHECK(keys.KeyAt(1) == 2);
    CHECK(keys.KeyAt(2) == 3);
    CHECK(keys.IndexOf(3) == 2);
    CHECK(keys.IndexOf(5) == SIZE_MAX);
}

namespace
{

// The random changes of a tree, each of one control or one item.
class Changes
{
public:
    explicit Changes(Gallery& gallery) : m_gallery(gallery)
    {
        m_movable = {gallery.label,   gallery.button, gallery.check,    gallery.group,
                     gallery.toggle,  gallery.slider, gallery.progress, gallery.field,
                     gallery.search,  gallery.secret, gallery.area,     gallery.list,
                     gallery.table,   gallery.tabs,   gallery.segments, gallery.grid,
                     gallery.scroll};
    }

    // Returns which change it made.
    uint32_t Apply(std::mt19937& random)
    {
        Gallery& g = m_gallery;
        const uint32_t which = random() % 24;
        switch (which)
        {
        case 0:
            g.check->SetChecked(!g.check->Checked());
            break;
        case 1:
            g.slider->SetValue(static_cast<int32_t>(random() % 101));
            break;
        case 2:
            if (g.list->ItemCount() < 8)
            {
                g.list->AddItem("file" + std::to_string(m_counter++));
            }
            break;
        case 3:
            if (g.list->ItemCount() > 0)
            {
                g.list->RemoveItem(random() % g.list->ItemCount());
            }
            break;
        case 4:
            g.list->SetSelected(random() % (g.list->ItemCount() + 1));
            break;
        case 5:
            if (g.table->RowCount() < 8)
            {
                g.table->AddRow({"t" + std::to_string(m_counter++), std::to_string(random() % 50)});
            }
            break;
        case 6:
            if (g.table->RowCount() > 0)
            {
                g.table->RemoveRow(random() % g.table->RowCount());
            }
            break;
        case 7:
            g.table->SortBy(random() % 3, random() % 2 == 0);
            break;
        case 8:
            g.table->SetSelected(random() % (g.table->RowCount() + 1));
            break;
        case 9:
            if (g.table->RowCount() > 0)
            {
                g.table->SetCell(random() % g.table->RowCount(), random() % 2,
                                 "c" + std::to_string(m_counter++));
            }
            break;
        case 10:
            g.field->SetText("text" + std::to_string(m_counter++));
            break;
        case 11:
            g.field->SetCaret(random() % 6, random() % 2 == 0);
            break;
        case 12:
        {
            UI::Widget* widget = m_movable[random() % m_movable.size()];
            widget->SetEnabled(!widget->Enabled());
            break;
        }
        case 13:
        {
            UI::Widget* widget = m_movable[random() % m_movable.size()];
            widget->SetVisible(!widget->Visible());
            break;
        }
        case 14:
            g.label->SetLabel("label" + std::to_string(m_counter++));
            break;
        case 15:
            if (random() % 2 == 0 && m_added.size() < 4)
            {
                m_added.push_back(
                    &g.root->Add(std::make_unique<UI::Label>("n" + std::to_string(m_counter++))));
            }
            else if (!m_added.empty())
            {
                UI::Widget* widget = m_added.back();
                m_added.pop_back();
                g.root->Remove(*widget);
            }
            break;
        case 16:
        {
            if (random() % 5 == 0)
            {
                g.window.SetFocus(nullptr);
            }
            else
            {
                g.window.SetFocus(m_movable[random() % m_movable.size()]);
            }
            break;
        }
        case 17:
            g.tabs->SetSelected(random() % 3);
            break;
        case 18:
            g.segments->SetSelected(random() % 3);
            break;
        case 19:
            g.grid->SetSelected(random() % 3);
            break;
        case 20:
            if (random() % 2 == 0)
            {
                g.progress->SetValue(static_cast<int32_t>(random() % 1001));
            }
            else
            {
                g.progress->SetIndeterminate(!g.progress->Indeterminate());
            }
            break;
        case 21:
            g.field->SetError(random() % 2 == 0 ? "" : "bad " + std::to_string(m_counter++));
            break;
        case 22:
            g.field->SetReadOnly(!g.field->ReadOnly());
            break;
        case 23:
            if (g.tabs->TabCount() < 6)
            {
                g.tabs->AddTab("tab" + std::to_string(m_counter++));
            }
            break;
        }
        return which;
    }

private:
    Gallery& m_gallery;
    std::vector<UI::Widget*> m_movable;
    std::vector<UI::Widget*> m_added;
    int m_counter = 0;
};

void RunChanges(int operations, int batch, bool exact, uint32_t seed)
{
    Gallery gallery({420, 3000});
    std::vector<Event> events;
    gallery.window.SetAccessListener([&events](UI::NodeId id, UI::SemanticEvent kind)
                                     { events.push_back({id, kind}); });
    Changes changes(gallery);
    std::mt19937 random(seed);
    Snapshot before = Take(gallery.window);
    for (int done = 0; done < operations; done += batch)
    {
        events.clear();
        std::string made;
        for (int step = 0; step < batch; ++step)
        {
            made += " " + std::to_string(changes.Apply(random));
            gallery.driver.Settle();
        }
        INFO("changes" << made);
        const Snapshot after = Take(gallery.window);
        CompareWithEvents(before, after, events, exact);
        before = after;
    }
}

} // namespace

TEST_CASE("ui semantic: what changed between two dumps was told, change by change",
          "[ui][semantic]")
{
    RunChanges(3000, 1, true, 1);
}

TEST_CASE("ui semantic: 100000 random changes in batches, nothing changed unheard",
          "[ui][semantic]")
{
    RunChanges(100000, 25, false, 2);
}

TEST_CASE("ui semantic: no listener, no events; one listener, events", "[ui][semantic]")
{
    Gallery gallery;
    std::vector<Event> events;
    gallery.check->SetChecked(true);
    gallery.window.SetAccessListener([&events](UI::NodeId id, UI::SemanticEvent kind)
                                     { events.push_back({id, kind}); });
    gallery.check->SetChecked(false);
    REQUIRE(events.size() == 1);
    CHECK(events[0].id == UI::NodeId{gallery.check->Id(), 0});
    CHECK(events[0].kind == UI::SemanticEvent::State);
    events.clear();
    gallery.slider->SetValue(80);
    REQUIRE(events.size() == 1);
    CHECK(events[0].kind == UI::SemanticEvent::Value);
    events.clear();
    gallery.window.SetFocus(gallery.button);
    // The old focus (none yet) is silent; the new one is told its state and its focus.
    REQUIRE(events.size() == 2);
    CHECK(events[0].kind == UI::SemanticEvent::State);
    CHECK(events[1].kind == UI::SemanticEvent::Focus);
    events.clear();
    gallery.window.SetFocus(gallery.check);
    CHECK(events.size() == 3);
    gallery.window.SetAccessListener({});
    events.clear();
    gallery.window.SetFocus(gallery.button);
    gallery.check->SetChecked(true);
    CHECK(events.empty());
}

// ---- T25: nothing is built when nobody listens ----

TEST_CASE("ui semantic: with no reader the toolkit builds no event and no node", "[ui][semantic]")
{
    UI::ResetSemanticStats();
    {
        Gallery gallery;
        Driver& driver = gallery.driver;
        driver.Tap(KeyTab);
        driver.Tap(KeyTab);
        driver.Type("abc");
        gallery.window.SetFocus(gallery.list);
        driver.Tap(KeyDown);
        driver.Tap(KeyDown);
        driver.Tap(KeyEnter);
        gallery.window.SetFocus(gallery.table);
        driver.Tap(KeyDown);
        driver.Tap(KeyRight);
        driver.Tap(KeySpace);
        driver.Click(30, 30);
        driver.Click(100, 200);
        gallery.slider->SetValue(10);
        gallery.check->SetChecked(true);
        gallery.field->SetText("x");
        gallery.button->SetEnabled(false);
        gallery.label->SetVisible(false);
        gallery.root->Add(std::make_unique<UI::Label>("late"));
        gallery.list->AddItem("more");
        gallery.table->SortBy(0, false);
        gallery.driver.Settle();
        driver.Advance(2000);
        gallery.window.Quit();
    }
    CHECK(UI::SemanticStats().events == 0);
    CHECK(UI::SemanticStats().nodes == 0);

    Gallery gallery;
    gallery.check->SetChecked(true);
    CHECK(UI::SemanticStats().events == 0);
    gallery.window.SetAccessListener([](UI::NodeId, UI::SemanticEvent) {});
    gallery.check->SetChecked(false);
    CHECK(UI::SemanticStats().events == 1);
    UI::SemanticNode node;
    UI::DescribeNode(gallery.window, {gallery.check->Id(), 0}, &node);
    CHECK(UI::SemanticStats().nodes == 1);
    UI::DumpTree(gallery.window);
    CHECK(UI::SemanticStats().nodes > 20);
}

// ---- T21: actions ----

namespace
{

using Log = std::vector<std::string>;

struct Case
{
    std::string name;
    // Puts the control in its starting state and makes its callbacks write to the log.
    std::function<void(Gallery&, Log&)> setup;
    std::function<void(Gallery&)> by_action;
    std::function<void(Gallery&)> by_keys;
    // The callbacks of the case say nothing, only the tree does.
    bool silent = false;
};

void Focus(Gallery& gallery, UI::Widget* widget)
{
    REQUIRE(gallery.window.SetFocus(widget));
}

void Do(Gallery& gallery, const UI::Widget* widget, UI::Action action, uint32_t sub = 0,
        int32_t value = 0, std::string_view text = {})
{
    REQUIRE(UI::PerformAction(gallery.window, {widget->Id(), sub}, action, value, text) ==
            UI::AccessStatus::Ok);
}

std::vector<Case> Cases()
{
    std::vector<Case> cases;
    cases.push_back({"button",
                     [](Gallery& g, Log& log)
                     { g.button->SetOnActivated([&log] { log.push_back("activated"); }); },
                     [](Gallery& g)
                     {
                         Focus(g, g.button);
                         Do(g, g.button, UI::Action::Press);
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.button);
                         g.driver.Tap(KeyEnter);
                     }});
    cases.push_back({"check box",
                     [](Gallery& g, Log& log)
                     {
                         g.check->SetOnToggled([&log](bool on)
                                               { log.push_back(on ? "on" : "off"); });
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.check);
                         Do(g, g.check, UI::Action::Toggle);
                         Do(g, g.check, UI::Action::Toggle);
                         Do(g, g.check, UI::Action::Toggle);
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.check);
                         g.driver.Tap(KeySpace);
                         g.driver.Tap(KeySpace);
                         g.driver.Tap(KeySpace);
                     }});
    cases.push_back({"switch",
                     [](Gallery& g, Log& log)
                     {
                         g.toggle->SetOnToggled([&log](bool on)
                                                { log.push_back(on ? "on" : "off"); });
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.toggle);
                         Do(g, g.toggle, UI::Action::Toggle);
                         Do(g, g.toggle, UI::Action::Toggle);
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.toggle);
                         g.driver.Tap(KeySpace);
                         g.driver.Tap(KeySpace);
                     }});
    cases.push_back({"radio",
                     [](Gallery& g, Log& log)
                     {
                         g.group->SetOnChanged([&log](size_t index)
                                               { log.push_back("group " + std::to_string(index)); });
                         g.fast->SetOnSelected([&log] { log.push_back("fast"); });
                         g.slow->SetOnSelected([&log] { log.push_back("slow"); });
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.fast);
                         Do(g, g.fast, UI::Action::Toggle);
                         Do(g, g.slow, UI::Action::Toggle);
                         Do(g, g.slow, UI::Action::Toggle);
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.fast);
                         g.driver.Tap(KeySpace);
                         g.driver.Tap(KeyDown);
                         g.driver.Tap(KeySpace);
                     }});
    cases.push_back({"slider",
                     [](Gallery& g, Log& log)
                     {
                         g.slider->SetOnChanged([&log](int32_t value)
                                                { log.push_back(std::to_string(value)); });
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.slider);
                         Do(g, g.slider, UI::Action::Increment);
                         Do(g, g.slider, UI::Action::Increment);
                         Do(g, g.slider, UI::Action::Decrement);
                         Do(g, g.slider, UI::Action::SetValue, 0, 52);
                         Do(g, g.slider, UI::Action::SetValue, 0, 1000);
                         Do(g, g.slider, UI::Action::Decrement);
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.slider);
                         g.driver.Tap(KeyRight);
                         g.driver.Tap(KeyRight);
                         g.driver.Tap(KeyLeft);
                         // 52 snaps to 50 and 1000 to the end, as Right and End reach them.
                         g.driver.Tap(KeyRight);
                         g.driver.Tap(107);
                         g.driver.Tap(KeyLeft);
                     }});
    cases.push_back({"list select",
                     [](Gallery& g, Log& log)
                     {
                         g.list->SetOnChanged([&log](size_t index)
                                              { log.push_back("changed " + std::to_string(index)); });
                         g.list->SetOnActivated([&log](size_t index)
                                                { log.push_back("activated " + std::to_string(index)); });
                         g.list->SetSelected(0);
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.list);
                         Do(g, g.list, UI::Action::Select, g.list->KeyAt(1));
                         Do(g, g.list, UI::Action::Select, g.list->KeyAt(2));
                         Do(g, g.list, UI::Action::Select, g.list->KeyAt(2));
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.list);
                         g.driver.Tap(KeyDown);
                         g.driver.Tap(KeyDown);
                         g.driver.Tap(KeyDown);
                     }});
    cases.push_back({"list press",
                     [](Gallery& g, Log& log)
                     {
                         g.list->SetOnChanged([&log](size_t index)
                                              { log.push_back("changed " + std::to_string(index)); });
                         g.list->SetOnActivated([&log](size_t index)
                                                { log.push_back("activated " + std::to_string(index)); });
                         g.list->SetSelected(1);
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.list);
                         Do(g, g.list, UI::Action::Press, g.list->KeyAt(2));
                         Do(g, g.list, UI::Action::Press, g.list->KeyAt(2));
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.list);
                         g.driver.Tap(KeyDown);
                         g.driver.Tap(KeyEnter);
                         g.driver.Tap(KeyEnter);
                     }});
    cases.push_back({"table rows",
                     [](Gallery& g, Log& log)
                     {
                         g.table->SetOnChanged([&log](size_t row)
                                               { log.push_back("changed " + std::to_string(row)); });
                         g.table->SetOnActivated([&log](size_t row)
                                                 { log.push_back("activated " + std::to_string(row)); });
                         g.table->SetSelected(0);
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.table);
                         Do(g, g.table, UI::Action::Select, g.table->KeyAt(1) << 8);
                         Do(g, g.table, UI::Action::Press, g.table->KeyAt(2) << 8);
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.table);
                         g.driver.Tap(KeyDown);
                         g.driver.Tap(KeyDown);
                         g.driver.Tap(KeyEnter);
                     }});
    cases.push_back({"table sort",
                     [](Gallery& g, Log& log)
                     {
                         g.table->SetOnSorted(
                             [&log](size_t column, bool up)
                             { log.push_back("sorted " + std::to_string(column) + (up ? " up" : " down")); });
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.table);
                         Do(g, g.table, UI::Action::Sort, 2);
                         Do(g, g.table, UI::Action::Sort, 2);
                         Do(g, g.table, UI::Action::Sort, 1);
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.table);
                         g.driver.Tap(KeyRight);
                         g.driver.Tap(KeyRight);
                         g.driver.Tap(KeySpace);
                         g.driver.Tap(KeySpace);
                         g.driver.Tap(KeyLeft);
                         g.driver.Tap(KeySpace);
                     }});
    cases.push_back({"tabs",
                     [](Gallery& g, Log& log)
                     {
                         g.tabs->SetOnChanged([&log](size_t index)
                                              { log.push_back("tab " + std::to_string(index)); });
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.tabs);
                         Do(g, g.tabs, UI::Action::Select, g.tabs->KeyAt(1));
                         Do(g, g.tabs, UI::Action::Press, g.tabs->KeyAt(0));
                         Do(g, g.tabs, UI::Action::Press, g.tabs->KeyAt(0));
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.tabs);
                         g.driver.Tap(KeyRight);
                         g.driver.Tap(KeyLeft);
                     }});
    cases.push_back({"segments",
                     [](Gallery& g, Log& log)
                     {
                         g.segments->SetSelected(0);
                         g.segments->SetOnChanged([&log](size_t index)
                                                  { log.push_back("segment " + std::to_string(index)); });
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.segments);
                         Do(g, g.segments, UI::Action::Select, g.segments->KeyAt(1));
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.segments);
                         g.driver.Tap(KeyRight);
                     }});
    cases.push_back({"icon grid",
                     [](Gallery& g, Log& log)
                     {
                         g.grid->SetSelected(0);
                         g.grid->SetOnChanged([&log](size_t index)
                                              { log.push_back("changed " + std::to_string(index)); });
                         g.grid->SetOnActivated([&log](size_t index)
                                                { log.push_back("activated " + std::to_string(index)); });
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.grid);
                         Do(g, g.grid, UI::Action::Press, g.grid->KeyAt(1));
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.grid);
                         g.driver.Tap(KeyRight);
                         g.driver.Tap(KeyEnter);
                     }});
    cases.push_back({"text selection",
                     [](Gallery& g, Log& log)
                     {
                         g.field->SetOnChanged([&log] { log.push_back("changed"); });
                         g.area->SetText("one two");
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.field);
                         Do(g, g.field, UI::Action::SetSelection, 0, 2, "0");
                         Focus(g, g.area);
                         Do(g, g.area, UI::Action::SetSelection, 0, 7, "4");
                     },
                     [](Gallery& g)
                     {
                         Focus(g, g.field);
                         g.driver.Tap(102);
                         g.driver.Tap(KeyRight, Shift);
                         g.driver.Tap(KeyRight, Shift);
                         Focus(g, g.area);
                         g.driver.Tap(102);
                         for (int step = 0; step < 4; ++step)
                         {
                             g.driver.Tap(KeyRight);
                         }
                         for (int step = 0; step < 3; ++step)
                         {
                             g.driver.Tap(KeyRight, Shift);
                         }
                     },
                     true});
    return cases;
}

} // namespace

TEST_CASE("ui semantic: an action has the effect of its keyboard path", "[ui][semantic]")
{
    for (const Case& test : Cases())
    {
        INFO(test.name);
        Gallery by_action;
        Gallery by_keys;
        Log action_log;
        Log key_log;
        test.setup(by_action, action_log);
        test.setup(by_keys, key_log);
        test.by_action(by_action);
        test.by_keys(by_keys);
        CHECK(action_log == key_log);
        CHECK(action_log.empty() == test.silent);
        CHECK(UI::DumpTree(by_action.window, false) == UI::DumpTree(by_keys.window, false));
    }
}

TEST_CASE("ui semantic: SetText replaces the text and says so once", "[ui][semantic]")
{
    Gallery gallery;
    int changed = 0;
    gallery.field->SetOnChanged([&changed] { ++changed; });
    Focus(gallery, gallery.field);
    Do(gallery, gallery.field, UI::Action::SetText, 0, 0, "Grace");
    CHECK(gallery.field->Text() == "Grace");
    CHECK(changed == 1);
    // The same text again is no change; text with a newline is cut as a paste is.
    Do(gallery, gallery.field, UI::Action::SetText, 0, 0, "Grace");
    CHECK(changed == 1);
    Do(gallery, gallery.field, UI::Action::SetText, 0, 0, "Grace\nHopper");
    CHECK(gallery.field->Text() == "Grace");
    CHECK(changed == 1);
    const std::string too_long(UI::TextBuffer::FieldLimit + 1, 'a');
    CHECK(UI::PerformAction(gallery.window, {gallery.field->Id(), 0}, UI::Action::SetText, 0,
                            too_long) == UI::AccessStatus::Refused);
    CHECK(gallery.field->Text() == "Grace");
    gallery.field->SetReadOnly(true);
    CHECK(UI::PerformAction(gallery.window, {gallery.field->Id(), 0}, UI::Action::SetText, 0,
                            "x") == UI::AccessStatus::Refused);
    CHECK(gallery.field->Text() == "Grace");
    // A selection takes digits for its anchor and refuses anything else.
    CHECK(UI::PerformAction(gallery.window, {gallery.field->Id(), 0}, UI::Action::SetSelection, 3,
                            "x") == UI::AccessStatus::Refused);
    CHECK(UI::PerformAction(gallery.window, {gallery.field->Id(), 0}, UI::Action::SetSelection,
                            -1) == UI::AccessStatus::Refused);
    Do(gallery, gallery.field, UI::Action::SetSelection, 0, 4);
    CHECK(gallery.field->Buffer().Caret() == 4);
    CHECK(gallery.field->Buffer().Anchor() == 4);

    // An area takes the same two.
    int area_changed = 0;
    gallery.area->SetOnChanged([&area_changed] { ++area_changed; });
    Do(gallery, gallery.area, UI::Action::SetText, 0, 0, "one\ntwo");
    CHECK(gallery.area->Text() == "one\ntwo");
    CHECK(area_changed == 1);
    Do(gallery, gallery.area, UI::Action::SetText, 0, 0, "one\ntwo");
    CHECK(area_changed == 1);
    Do(gallery, gallery.area, UI::Action::SetSelection, 0, 6, "2");
    CHECK(gallery.area->Buffer().Anchor() == 2);
    CHECK(gallery.area->Buffer().Caret() == 6);
    gallery.area->SetReadOnly(true);
    CHECK(UI::PerformAction(gallery.window, {gallery.area->Id(), 0}, UI::Action::SetText, 0,
                            "x") == UI::AccessStatus::Refused);
}

TEST_CASE("ui semantic: a disabled, hidden, removed or unlisted node takes no action",
          "[ui][semantic]")
{
    Gallery gallery;
    int activated = 0;
    gallery.button->SetOnActivated([&activated] { ++activated; });
    const UI::NodeId id{gallery.button->Id(), 0};
    CHECK(UI::PerformAction(gallery.window, id, UI::Action::Press) == UI::AccessStatus::Ok);
    CHECK(activated == 1);
    // An action the node does not list.
    CHECK(UI::PerformAction(gallery.window, id, UI::Action::Increment) == UI::AccessStatus::Refused);
    CHECK(UI::PerformAction(gallery.window, id, UI::Action::SetText, 0, "x") ==
          UI::AccessStatus::Refused);
    gallery.button->SetEnabled(false);
    CHECK(UI::PerformAction(gallery.window, id, UI::Action::Press) == UI::AccessStatus::Refused);
    gallery.button->SetEnabled(true);
    gallery.root->SetEnabled(false);
    CHECK(UI::PerformAction(gallery.window, id, UI::Action::Press) == UI::AccessStatus::Refused);
    gallery.root->SetEnabled(true);
    gallery.button->SetVisible(false);
    CHECK(UI::PerformAction(gallery.window, id, UI::Action::Press) == UI::AccessStatus::Refused);
    gallery.button->SetVisible(true);
    CHECK(activated == 1);
    CHECK(UI::PerformAction(gallery.window, id, UI::Action::Press) == UI::AccessStatus::Ok);
    CHECK(activated == 2);
    std::unique_ptr<UI::Widget> removed = gallery.root->Remove(*gallery.button);
    CHECK(UI::PerformAction(gallery.window, id, UI::Action::Press) ==
          UI::AccessStatus::NoSuchNode);
    CHECK(activated == 2);

    // A disabled list takes none of its rows' actions; a removed row is gone.
    int selected = 0;
    gallery.list->SetOnChanged([&selected](size_t) { ++selected; });
    const UI::NodeId row{gallery.list->Id(), gallery.list->KeyAt(1)};
    gallery.list->SetEnabled(false);
    CHECK(UI::PerformAction(gallery.window, row, UI::Action::Select) == UI::AccessStatus::Refused);
    gallery.list->SetEnabled(true);
    CHECK(UI::PerformAction(gallery.window, row, UI::Action::Select) == UI::AccessStatus::Ok);
    CHECK(selected == 1);
    gallery.list->RemoveItem(1);
    CHECK(UI::PerformAction(gallery.window, row, UI::Action::Select) ==
          UI::AccessStatus::NoSuchNode);
    CHECK(selected == 1);
}

TEST_CASE("ui semantic: a trapping layer keeps actions inside it", "[ui][semantic]")
{
    Gallery gallery;
    auto layer = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    UI::PushButton& inside = static_cast<UI::PushButton&>(
        layer->Add(std::make_unique<UI::PushButton>("Close")));
    UI::LayerOptions options;
    options.trap_focus = true;
    options.modal = true;
    options.takes_keys = true;
    gallery.window.AddLayer(std::move(layer), options);
    gallery.driver.Settle();
    CHECK(UI::PerformAction(gallery.window, {gallery.button->Id(), 0}, UI::Action::Press) ==
          UI::AccessStatus::Refused);
    CHECK(UI::PerformAction(gallery.window, {inside.Id(), 0}, UI::Action::Press) ==
          UI::AccessStatus::Ok);
    // The reader can still read what is behind it.
    UI::SemanticNode node;
    CHECK(UI::DescribeNode(gallery.window, {gallery.button->Id(), 0}, &node) ==
          UI::AccessStatus::Ok);
}

TEST_CASE("ui semantic: focus and reveal are actions", "[ui][semantic]")
{
    Gallery gallery;
    Do(gallery, gallery.field, UI::Action::Focus);
    CHECK(gallery.window.Focus() == gallery.field);
    CHECK(gallery.window.FocusRingShown());
    Do(gallery, gallery.field, UI::Action::Reveal);
    // A row is revealed by its own action.
    Do(gallery, gallery.list, UI::Action::Reveal, gallery.list->KeyAt(2));
    // A node that is not focusable lists no Focus.
    CHECK(UI::PerformAction(gallery.window, {gallery.label->Id(), 0}, UI::Action::Focus) ==
          UI::AccessStatus::Refused);
}

// ---- Keyboard access: context menus and the table's sort key ----

namespace
{

class MenuProbe : public UI::Widget
{
public:
    UI::Size Measure(int32_t) override
    {
        return {80, 30};
    }

    bool Focusable() const override
    {
        return true;
    }

    void OnContextMenu(UI::Point point, bool from_keyboard) override
    {
        calls.push_back({point.x, point.y, from_keyboard});
    }

    bool Describe(uint32_t sub, UI::SemanticNode* node) const override
    {
        if (!UI::Widget::Describe(sub, node))
        {
            return false;
        }
        node->actions |= AllowedActions(UI::Mask(UI::Action::ShowMenu));
        return true;
    }

    struct Call
    {
        int32_t x;
        int32_t y;
        bool from_keyboard;
    };
    std::vector<Call> calls;
};

} // namespace

TEST_CASE("ui semantic: Shift+F10, the Menu key, a right click and ShowMenu ask for a menu",
          "[ui][semantic]")
{
    Gallery gallery;
    MenuProbe& probe = *static_cast<MenuProbe*>(&gallery.root->Add(std::make_unique<MenuProbe>()));
    probe.SetLabel("Probe");
    gallery.driver.Settle();
    Focus(gallery, &probe);
    gallery.driver.Tap(KeyF10, Shift);
    REQUIRE(probe.calls.size() == 1);
    CHECK(probe.calls[0].from_keyboard);
    CHECK(probe.calls[0].x == probe.Bounds().width / 2);
    CHECK(probe.calls[0].y == probe.Bounds().height / 2);
    gallery.driver.Tap(KeyMenu);
    CHECK(probe.calls.size() == 2);
    // F10 alone, Shift+Menu and Control+Shift+F10 are not it.
    gallery.driver.Tap(KeyF10);
    gallery.driver.Tap(KeyF10, Shift | Control);
    CHECK(probe.calls.size() == 2);
    Do(gallery, &probe, UI::Action::ShowMenu);
    CHECK(probe.calls.size() == 3);
    CHECK(probe.calls[2].from_keyboard);

    const UI::Rectangle bounds = UI::ToSurface(probe, {0, 0, 80, 30});
    UI::HostEvent press =
        Driver::Pointer(UI::HostEventKind::PointerButton, bounds.x + 10, bounds.y + 5);
    press.button = UI::Button::Right;
    press.pressed = true;
    gallery.driver.Send(press);
    REQUIRE(probe.calls.size() == 4);
    CHECK_FALSE(probe.calls[3].from_keyboard);
    CHECK(probe.calls[3].x == 10);
    CHECK(probe.calls[3].y == 5);
    // A left click is not a request.
    gallery.driver.Click(bounds.x + 10, bounds.y + 5);
    CHECK(probe.calls.size() == 4);

    // What no widget answers goes up to the parent, in the parent's coordinates.
    MenuProbe& outer = *static_cast<MenuProbe*>(&gallery.root->Add(std::make_unique<MenuProbe>()));
    auto inner = std::make_unique<UI::Label>("inner");
    UI::Widget& inner_label = outer.Add(std::move(inner));
    (void)inner_label;
    gallery.driver.Settle();
    outer.OnContextMenu({3, 4}, false);
    CHECK(outer.calls.size() == 1);
    inner_label.OnContextMenu({3, 4}, false);
    REQUIRE(outer.calls.size() == 2);
    CHECK(outer.calls[1].x == 3 + inner_label.Bounds().x);
    CHECK(outer.calls[1].y == 4 + inner_label.Bounds().y);
}

TEST_CASE("ui semantic: a text field's menu opens at its caret", "[ui][semantic]")
{
    Gallery gallery;
    gallery.field->SetCaret(2);
    const UI::Rectangle caret = gallery.field->CaretRectangle();
    const UI::Point point = gallery.field->ContextPoint();
    CHECK(point.x == caret.x);
    CHECK(point.y == caret.y + caret.height / 2);
    // No menu is shown yet, and the key does not type or move anything.
    Focus(gallery, gallery.field);
    gallery.driver.Tap(KeyF10, Shift);
    CHECK(gallery.field->Text() == "Ada");
    CHECK(gallery.field->Buffer().Caret() == 2);
}

TEST_CASE("ui semantic: the table sorts from the keyboard", "[ui][semantic]")
{
    Gallery gallery;
    UI::TableView& table = *gallery.table;
    std::vector<std::string> sorted;
    table.SetOnSorted([&sorted](size_t column, bool up)
                      { sorted.push_back(std::to_string(column) + (up ? "u" : "d")); });
    Focus(gallery, &table);
    gallery.driver.Settle();
    const UI::Rectangle header = table.HeaderRectangle(0);
    const UI::Rectangle on_surface = UI::ToSurface(table, header);
    const int32_t underline_y = on_surface.y + header.height - 3;
    auto underlined = [&](int32_t column)
    {
        const UI::Rectangle cell = UI::ToSurface(table, table.HeaderRectangle(column));
        return (gallery.host.Compose().PixelAt(cell.x + UI::TableView::CellPaddingX + 1,
                                               underline_y) &
                Graphics::ColorMask) == (gallery.theme.accent & Graphics::ColorMask);
    };
    gallery.driver.Settle();
    CHECK_FALSE(underlined(0));
    gallery.driver.Tap(KeyRight);
    gallery.driver.Settle();
    CHECK(underlined(0));
    gallery.driver.Tap(KeyRight);
    gallery.driver.Settle();
    CHECK_FALSE(underlined(0));
    CHECK(underlined(1));
    // The last column is the end.
    gallery.driver.Tap(KeyRight);
    gallery.driver.Settle();
    CHECK(underlined(1));
    gallery.driver.Tap(KeyLeft);
    gallery.driver.Tap(KeyLeft);
    gallery.driver.Tap(KeyLeft);
    gallery.driver.Settle();
    CHECK(underlined(0));
    CHECK(table.SortColumn() == UI::TableView::None);

    gallery.driver.Tap(KeySpace);
    CHECK(table.SortColumn() == 0);
    CHECK(table.SortAscending());
    gallery.driver.Tap(KeySpace);
    CHECK_FALSE(table.SortAscending());
    gallery.driver.Tap(KeyRight);
    gallery.driver.Tap(KeySpace);
    CHECK(table.SortColumn() == 1);
    CHECK(table.SortAscending());
    CHECK(sorted == std::vector<std::string>{"0u", "0d", "1u"});
    // The selection keys still work, and a click puts the underline away.
    gallery.driver.Tap(KeyDown);
    CHECK(table.Selected() != UI::TableView::None);
    gallery.driver.Click(on_surface.x + 4, on_surface.y + header.height + 4);
    gallery.driver.Settle();
    CHECK_FALSE(underlined(1));
    CHECK_FALSE(underlined(0));
    // A table without the focus shows no underline.
    gallery.driver.Tap(KeyRight);
    gallery.window.SetFocus(gallery.button);
    gallery.driver.Settle();
    CHECK_FALSE(underlined(0));
    CHECK_FALSE(underlined(1));
}

// ---- T22: protected text ----

namespace
{

constexpr const char* Secret = "hunter2-SECRET-\xC3\xA9";

bool Leaks(std::string_view text)
{
    return text.find("hunter2") != std::string_view::npos ||
           text.find("SECRET") != std::string_view::npos;
}

bool NodeLeaks(const UI::SemanticNode& node)
{
    return Leaks(node.name) || Leaks(node.value) || Leaks(node.description) || Leaks(node.shortcut);
}

} // namespace

TEST_CASE("ui semantic: a protected field's text is in no node, dump or clipboard (I18)",
          "[ui][semantic]")
{
    Gallery gallery;
    gallery.secret->SetText(Secret);
    gallery.field->SetText(Secret);
    UI::Clipboard::Clear();
    // The check can see a secret: an ordinary field gives itself away.
    CHECK(NodeLeaks(gallery.Node(gallery.field)));
    CHECK(Leaks(UI::DumpTree(gallery.window)));
    Focus(gallery, gallery.field);
    gallery.driver.Tap(30, Control);
    gallery.driver.Tap(KeyC, Control);
    CHECK(Leaks(UI::Clipboard::Get()));
    UI::Clipboard::Clear();
    gallery.field->SetText("plain");

    std::vector<Event> events;
    gallery.window.SetAccessListener([&events](UI::NodeId id, UI::SemanticEvent kind)
                                     { events.push_back({id, kind}); });
    const UI::NodeId id{gallery.secret->Id(), 0};
    const UI::Rectangle on_surface = UI::ToSurface(*gallery.secret, {0, 0, 100, 20});
    const uint16_t keys[] = {KeyC, KeyX, 30, KeyLeft, KeyRight, 102, 107, KeyUp, KeyDown};
    const UI::Action actions[] = {UI::Action::Press,      UI::Action::Toggle,
                                  UI::Action::Increment,  UI::Action::Decrement,
                                  UI::Action::SetValue,   UI::Action::SetText,
                                  UI::Action::SetSelection, UI::Action::Select,
                                  UI::Action::Sort,       UI::Action::ShowMenu,
                                  UI::Action::Dismiss,    UI::Action::Focus,
                                  UI::Action::Reveal};
    std::mt19937 random(5);
    Focus(gallery, gallery.secret);
    for (int step = 0; step < 100000; ++step)
    {
        switch (random() % 8)
        {
        case 0:
        case 1:
        {
            // SetText says what the field says already, so that the text stays to be searched
            // for.
            const UI::Action action = actions[random() % 13];
            UI::PerformAction(gallery.window, id, action, static_cast<int32_t>(random() % 40) - 3,
                              action == UI::Action::SetText
                                  ? std::string_view(Secret)
                                  : (random() % 2 == 0 ? "5" : "x"));
            break;
        }
        case 2:
        {
            // Letters only with Control, so that nothing is typed.
            const size_t pick = random() % 9;
            gallery.driver.Tap(keys[pick], pick < 3 ? Control
                                                    : static_cast<uint8_t>(random() % 4) & (Shift | Control));
            break;
        }
        case 3:
            gallery.driver.Click(on_surface.x + static_cast<int32_t>(random() % 120),
                                 on_surface.y + 8);
            break;
        case 4:
            gallery.secret->SetCaret(random() % 20, random() % 2 == 0);
            break;
        case 5:
        {
            UI::SemanticNode node;
            REQUIRE(UI::DescribeNode(gallery.window, id, &node) == UI::AccessStatus::Ok);
            REQUIRE_FALSE(NodeLeaks(node));
            REQUIRE(node.value.empty());
            REQUIRE(node.text_length == 16);
            break;
        }
        case 6:
        {
            UI::NodeId children[4];
            size_t count = 0;
            size_t total = 0;
            UI::ListChildren(gallery.window, id, 0, children, 4, &count, &total);
            REQUIRE(total == 0);
            break;
        }
        case 7:
            if (step % 64 == 7)
            {
                for (const UI::WalkedNode& entry : UI::WalkTree(gallery.window))
                {
                    REQUIRE_FALSE(NodeLeaks(entry.node));
                }
                REQUIRE_FALSE(Leaks(UI::DumpTree(gallery.window)));
            }
            break;
        }
        REQUIRE(gallery.secret->Text() == Secret);
        REQUIRE(UI::Clipboard::Empty());
    }
    CHECK_FALSE(events.empty());
}

TEST_CASE("ui semantic: a protected field draws bullets and edits like a field", "[ui][semantic]")
{
    Gallery gallery;
    UI::TextField& secret = *gallery.secret;
    secret.SetText("h\xC3\xA9llo");
    // The picture is the bullets of an ordinary field's text, pixel for pixel.
    gallery.search->SetText("\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2");
    gallery.driver.Settle();
    const UI::Rectangle one = UI::ToSurface(secret, {0, 0, secret.Bounds().width, 30});
    const UI::Rectangle other = UI::ToSurface(*gallery.search, {0, 0, secret.Bounds().width, 30});
    REQUIRE(one.height == other.height);
    size_t differing = 0;
    size_t inked = 0;
    const Graphics::Surface& picture = gallery.host.Compose();
    for (int32_t y = 0; y < one.height; ++y)
    {
        for (int32_t x = 0; x < one.width; ++x)
        {
            const uint32_t a = picture.PixelAt(one.x + x, one.y + y);
            const uint32_t b = picture.PixelAt(other.x + x, other.y + y);
            differing += a != b ? 1 : 0;
            inked += (a & Graphics::ColorMask) == (gallery.theme.text & Graphics::ColorMask) ? 1 : 0;
        }
    }
    CHECK(differing == 0);
    CHECK(inked > 10);

    // The caret and the click agree on the bullets.
    Focus(gallery, &secret);
    for (const size_t offset : {size_t{0}, size_t{1}, size_t{3}, size_t{4}, size_t{5}, size_t{6}})
    {
        secret.SetCaret(offset);
        const UI::Rectangle caret = UI::ToSurface(secret, secret.CaretRectangle());
        secret.SetCaret(0);
        gallery.driver.Click(caret.x, caret.y + 3);
        CHECK(secret.Buffer().Caret() == offset);
        CHECK(secret.Buffer().Anchor() == offset);
    }
    // Five bullets: the caret after the third is 3/5 of the way.
    secret.SetCaret(4);
    const int32_t third = secret.CaretRectangle().x;
    secret.SetCaret(6);
    const int32_t fifth = secret.CaretRectangle().x;
    secret.SetCaret(0);
    const int32_t first = secret.CaretRectangle().x;
    CHECK((third - first) * 5 == (fifth - first) * 3);

    // Copy and cut leave the clipboard and the text alone; a double click selects it all; a
    // word move goes to an end.
    UI::Clipboard::Set("before");
    secret.SelectAll();
    gallery.driver.Tap(KeyC, Control);
    CHECK(UI::Clipboard::Get() == "before");
    gallery.driver.Tap(KeyX, Control);
    CHECK(UI::Clipboard::Get() == "before");
    CHECK(secret.Text() == "h\xC3\xA9llo");
    secret.SetCaret(3);
    gallery.driver.Tap(KeyLeft, Control);
    CHECK(secret.Buffer().Caret() == 0);
    gallery.driver.Tap(KeyRight, Control);
    CHECK(secret.Buffer().Caret() == 6);
    gallery.driver.Tap(KeyLeft, Control | Shift);
    CHECK(secret.Buffer().Caret() == 0);
    CHECK(secret.Buffer().Anchor() == 6);
    const UI::Rectangle inside = UI::ToSurface(secret, secret.CaretRectangle());
    gallery.driver.Click(inside.x + 20, inside.y + 3);
    gallery.driver.Click(inside.x + 20, inside.y + 3);
    CHECK(secret.Buffer().SelectionBegin() == 0);
    CHECK(secret.Buffer().SelectionEnd() == 6);

    // Typing and editing work, and the host is not offered the field.
    gallery.driver.Settle();
    CHECK(gallery.host.TextInputState() == nullptr);
    secret.SetCaret(6);
    gallery.driver.Type("!");
    CHECK(secret.Text() == "h\xC3\xA9llo!");
    gallery.driver.Tap(14);
    gallery.driver.Tap(14, Control);
    // Control+Backspace takes one character: a word would show where the words are.
    CHECK(secret.Text() == "h\xC3\xA9ll");
    CHECK_FALSE(gallery.window.Focus() == nullptr);
    gallery.driver.Preedit("ab", 2, 2);
    CHECK_FALSE(secret.Buffer().Composing());
    gallery.driver.Commit("zz");
    CHECK(secret.Text() == "h\xC3\xA9ll");
    Focus(gallery, gallery.field);
    gallery.driver.Settle();
    CHECK(gallery.host.TextInputState() != nullptr);

    // A reader counts characters, and an anchor in the text of SetSelection is one too.
    secret.SetText("h\xC3\xA9llo");
    Do(gallery, &secret, UI::Action::SetSelection, 0, 3, "1");
    CHECK(secret.Buffer().Caret() == 4);
    CHECK(secret.Buffer().Anchor() == 1);
    const UI::SemanticNode node = gallery.Node(&secret);
    CHECK(node.caret == 3);
    CHECK(node.anchor == 1);
    // Unprotecting shows the text again and takes the bullets away.
    secret.SetProtected(false);
    gallery.driver.Settle();
    CHECK(gallery.Node(&secret).value == "h\xC3\xA9llo");
    CHECK_FALSE(Has(gallery.Node(&secret), UI::State::Protected));
}
