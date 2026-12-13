#include <catch2/catch_test_macros.hpp>

#include "user/desktop/shell/dock_model.h"
#include "user/desktop/wire/glyphs.h"

#include <map>
#include <string>
#include <vector>

using namespace FeatherOS::Desktop;
using namespace FeatherOS::Desktop::Shell;

namespace
{

class MemorySource final : public Session::FileSource
{
public:
    std::map<std::string, std::string> files;

    bool List(std::vector<std::string>* names, size_t limit) override
    {
        names->clear();
        for (const auto& file : files)
        {
            if (names->size() < limit)
            {
                names->push_back(file.first);
            }
        }
        return true;
    }

    bool Read(const std::string& name, std::string* bytes, size_t limit) override
    {
        const auto found = files.find(name);
        if (found == files.end())
        {
            return false;
        }
        *bytes = found->second.substr(0, limit + 1);
        return true;
    }
};

Session::Registry MakeRegistry(const std::vector<std::string>& ids)
{
    MemorySource source;
    for (const std::string& id : ids)
    {
        source.files[id + ".app"] = "name=App " + id + "\ncommand=/system/" + id + "\n";
    }
    Session::Registry registry;
    registry.Load(source);
    return registry;
}

struct Recorder final : DockActions
{
    std::vector<std::string> calls;
    std::vector<std::string> last_pinned;

    static std::string Num(const char* name, uint32_t value)
    {
        return std::string(name) + " " + std::to_string(value);
    }
    void Launch(std::string_view id) override { calls.push_back("launch " + std::string(id)); }
    void Activate(uint32_t window) override { calls.push_back(Num("activate", window)); }
    void Minimize(uint32_t window) override { calls.push_back(Num("minimize", window)); }
    void OpenWindow(uint32_t app) override { calls.push_back(Num("open", app)); }
    void Quit(uint32_t app) override { calls.push_back(Num("quit", app)); }
    void ForceQuit(uint32_t app) override { calls.push_back(Num("forcequit", app)); }
    void HideApp(uint32_t app) override { calls.push_back(Num("hide", app)); }
    void PinsChanged(const std::vector<std::string>& pinned) override
    {
        last_pinned = pinned;
        calls.push_back("pins " + std::to_string(pinned.size()));
    }
    void Notify(const std::string& text) override { calls.push_back("notify " + text); }
    void OpenTrash() override { calls.push_back("open trash"); }
    void EmptyTrash() override { calls.push_back("empty trash"); }
};

void AddApp(ShellMirror& mirror, uint32_t number, const char* id, uint32_t flags)
{
    Wire::ShellApp app = {};
    snprintf(app.app_id, sizeof(app.app_id), "%s", id);
    app.flags = flags;
    mirror.apps[number] = app;
}

void AddWindow(ShellMirror& mirror, uint32_t id, uint32_t app, uint32_t flags, uint32_t order,
               uint32_t workspace = 1, const char* title = "w")
{
    Wire::ShellWindow window = {};
    window.app = app;
    window.flags = flags | Wire::ShellWindowVisible;
    window.workspace = workspace;
    window.order = order;
    snprintf(window.title, sizeof(window.title), "%s", title);
    mirror.windows[id] = window;
}

void SetState(ShellMirror& mirror, uint32_t workspace, uint32_t focused_app)
{
    mirror.has_state = true;
    mirror.state.workspace = workspace;
    mirror.state.focused_app = focused_app;
}

constexpr uint32_t Launched = Wire::ShellAppLaunched;
constexpr uint32_t Focus = Wire::ShellWindowFocused;
constexpr uint32_t Mini = Wire::ShellWindowMinimized;

size_t Find(const DockModel& dock, const std::string& id, bool launched = true)
{
    for (size_t i = 0; i < dock.Items().size(); ++i)
    {
        const DockItem& item = dock.Items()[i];
        if (item.kind == DockKind::App && item.id == id && item.launched == launched)
        {
            return i;
        }
    }
    return NoItem;
}

} // namespace

TEST_CASE("dock: items are pinned, separator, running unpinned, separator, trash", "[dock]")
{
    const Session::Registry registry = MakeRegistry({"calc", "notes", "clock", "paint"});
    ShellMirror mirror;
    SetState(mirror, 1, 0);
    AddApp(mirror, 7, "clock", Launched);
    AddApp(mirror, 5, "notes", Launched);
    AddApp(mirror, 9, "paint", Launched);
    AddApp(mirror, 11, "ghost", Launched);
    DockModel dock;
    dock.SetTrash(true);
    dock.SetPinned({"calc", "notes", "nothing", "calc", "../x"});
    dock.Update(mirror, registry, 0);

    REQUIRE(dock.Pinned() == std::vector<std::string>{"calc", "notes", "nothing"});
    std::vector<std::string> shape;
    for (const DockItem& item : dock.Items())
    {
        shape.push_back(item.kind == DockKind::Separator
                            ? "|"
                            : (item.kind == DockKind::Trash ? "trash" : item.id));
    }
    // "nothing" is not registered, so it is not there; unpinned ones come in the order they
    // connected.
    REQUIRE(shape ==
            std::vector<std::string>{"calc", "notes", "|", "clock", "paint", "ghost", "|", "trash"});
    CHECK_FALSE(dock.Items()[0].running);
    CHECK(dock.Items()[1].running);
    CHECK(dock.Items()[1].dot == DockDot::Running);
    CHECK(dock.Items()[0].dot == DockDot::None);
    CHECK(dock.Items()[0].name == "App calc");
    CHECK(dock.Items()[5].name == "ghost");
    CHECK_FALSE(dock.Items()[5].registered);
    CHECK(dock.Items()[5].glyph == Wire::GlyphByName("shapes", 6));
}

TEST_CASE("dock: a session service has no item until it has a window", "[dock]")
{
    const Session::Registry registry = MakeRegistry({});
    ShellMirror mirror;
    SetState(mirror, 1, 0);
    AddApp(mirror, 1, "portal", Launched);
    AddApp(mirror, 2, "reader", Launched);
    DockModel dock;
    dock.Update(mirror, registry, 0);
    CHECK(Find(dock, "portal") == NoItem);
    CHECK(Find(dock, "reader") == NoItem);

    AddWindow(mirror, 1, 1, 0, 1);
    dock.Update(mirror, registry, 0);
    CHECK(Find(dock, "portal") != NoItem);
}

TEST_CASE("dock: a program that was not launched never joins a registered item", "[dock]")
{
    const Session::Registry registry = MakeRegistry({"calc"});
    ShellMirror mirror;
    SetState(mirror, 1, 0);
    AddApp(mirror, 3, "calc", 0);
    AddWindow(mirror, 20, 3, Focus, 0);
    DockModel dock;
    dock.SetPinned({"calc"});
    dock.Update(mirror, registry, 0);

    const size_t registered = Find(dock, "calc", true);
    const size_t foreign = Find(dock, "calc", false);
    REQUIRE(registered != NoItem);
    REQUIRE(foreign != NoItem);
    CHECK_FALSE(dock.Items()[registered].running);
    CHECK(dock.Items()[registered].apps.empty());
    CHECK(dock.Items()[registered].windows.empty());
    CHECK(dock.Items()[registered].dot == DockDot::None);
    CHECK(dock.Items()[foreign].apps == std::vector<uint32_t>{3});
    CHECK_FALSE(dock.Items()[foreign].registered);
    CHECK_FALSE(dock.Items()[foreign].pinned);
    CHECK(dock.Items()[foreign].glyph == Wire::GlyphByName("shapes", 6));
    CHECK(dock.Items()[foreign].name == "calc");

    Recorder actions;
    dock.Click(registered, actions);
    CHECK(actions.calls == std::vector<std::string>{"launch calc"});
    actions.calls.clear();
    // Two programs that were not launched are two items, and neither can be kept in the dock.
    AddApp(mirror, 4, "calc", 0);
    dock.Update(mirror, registry, 0);
    size_t foreign_items = 0;
    for (const DockItem& item : dock.Items())
    {
        foreign_items += item.kind == DockKind::App && !item.launched ? 1 : 0;
    }
    CHECK(foreign_items == 2);
    for (const DockMenuItem& row : dock.Menu(Find(dock, "calc", false)))
    {
        CHECK(row.kind != DockMenuKind::KeepInDock);
    }
}

TEST_CASE("dock: indicators", "[dock]")
{
    const Session::Registry registry = MakeRegistry({"a", "b", "c", "d"});
    ShellMirror mirror;
    SetState(mirror, 1, 0);
    AddApp(mirror, 1, "a", Launched);
    AddApp(mirror, 2, "b", Launched);
    AddApp(mirror, 3, "c", Launched);
    AddApp(mirror, 4, "d", Launched);
    AddWindow(mirror, 11, 2, Focus, 0);
    AddWindow(mirror, 12, 3, Mini, 1);
    AddWindow(mirror, 13, 4, Mini, 2);
    AddWindow(mirror, 14, 4, 0, 3);
    DockModel dock;
    dock.Update(mirror, registry, 0);
    CHECK(dock.Items()[Find(dock, "a")].dot == DockDot::Running); // no window at all
    CHECK(dock.Items()[Find(dock, "b")].dot == DockDot::Focused);
    CHECK(dock.Items()[Find(dock, "c")].dot == DockDot::Minimized);
    CHECK(dock.Items()[Find(dock, "d")].dot == DockDot::Running); // one is not minimized
}

TEST_CASE("dock: click table", "[dock]")
{
    const Session::Registry registry =
        MakeRegistry({"focus", "behind", "away", "mini", "bare", "opens", "idle", "slow"});
    ShellMirror mirror;
    SetState(mirror, 2, 0);
    AddApp(mirror, 1, "focus", Launched);
    AddWindow(mirror, 10, 1, Focus, 0, 2);
    AddApp(mirror, 2, "behind", Launched);
    AddWindow(mirror, 20, 2, Mini, 1, 2);
    AddWindow(mirror, 21, 2, 0, 2, 2);
    AddApp(mirror, 3, "away", Launched);
    AddWindow(mirror, 30, 3, Focus, 0, 1); // focused but on another workspace
    AddApp(mirror, 4, "mini", Launched);
    AddWindow(mirror, 40, 4, Mini, 5, 2);
    AddApp(mirror, 5, "bare", Launched);
    AddApp(mirror, 6, "opens", Launched | Wire::ShellAppOpensWindows);
    DockModel dock;
    dock.SetPinned({"idle"});
    dock.Update(mirror, registry, 200);

    auto click = [&](const char* id)
    {
        Recorder actions;
        dock.Click(Find(dock, id), actions);
        return actions.calls;
    };
    using Calls = std::vector<std::string>;
    CHECK(click("focus") == Calls{"minimize 10"});
    CHECK(click("behind") == Calls{"activate 21"});
    CHECK(click("away") == Calls{"activate 30"});
    CHECK(click("mini") == Calls{"activate 40"});
    CHECK(click("bare") == Calls{"notify App bare has no window to open"});
    CHECK(click("opens") == Calls{"open 6"});
    CHECK(click("idle") == Calls{"launch idle"});
    // Not asked for twice while it starts.
    dock.SetPinned({"idle", "slow"});
    dock.NoteLaunch("slow", 300);
    dock.Update(mirror, registry, 400);
    REQUIRE(Find(dock, "slow") != NoItem);
    CHECK(dock.Items()[Find(dock, "slow")].starting);
    CHECK(click("slow").empty());

    Recorder actions;
    dock.Click(NoItem, actions);
    dock.Click(dock.Items().size(), actions);
    CHECK(actions.calls.empty());
}

TEST_CASE("dock: a launch counts as starting for 10 s or until its app connects", "[dock]")
{
    const Session::Registry registry = MakeRegistry({"calc"});
    ShellMirror mirror;
    DockModel dock;
    dock.SetPinned({"calc"});
    dock.NoteLaunch("calc", 1000);
    dock.Update(mirror, registry, 1000);
    CHECK(dock.Items()[0].starting);
    dock.Update(mirror, registry, 10999);
    CHECK(dock.Items()[0].starting);
    dock.Update(mirror, registry, 11000);
    CHECK_FALSE(dock.Items()[0].starting);

    dock.NoteLaunch("calc", 20000);
    dock.Update(mirror, registry, 20001);
    CHECK(dock.Items()[0].starting);
    AddApp(mirror, 2, "calc", Launched);
    dock.Update(mirror, registry, 20002);
    CHECK_FALSE(dock.Items()[0].starting);
    CHECK(dock.Items()[0].running);
    mirror.apps.clear();
    dock.Update(mirror, registry, 20003);
    CHECK_FALSE(dock.Items()[0].starting);
}

TEST_CASE("dock: the menu and what its rows do", "[dock]")
{
    const Session::Registry registry = MakeRegistry({"calc", "notes", "idle"});
    ShellMirror mirror;
    SetState(mirror, 1, 0);
    AddApp(mirror, 1, "calc", Launched);
    AddWindow(mirror, 10, 1, Focus, 0, 1, "First");
    AddWindow(mirror, 11, 1, 0, 1, 1, "Second");
    AddApp(mirror, 2, "notes", Launched | Wire::ShellAppUnresponsive);
    AddApp(mirror, 3, "notes", Launched | Wire::ShellAppUnresponsive);
    AddApp(mirror, 4, "notes", Launched);
    DockModel dock;
    dock.SetPinned({"idle", "calc"});
    dock.Update(mirror, registry, 0);

    auto labels = [&](size_t item)
    {
        std::vector<std::string> names;
        for (const DockMenuItem& row : dock.Menu(item))
        {
            names.push_back(row.kind == DockMenuKind::Separator ? "-" : row.label);
        }
        return names;
    };
    using Names = std::vector<std::string>;
    CHECK(labels(Find(dock, "idle")) ==
          Names{"Open", "-", "Remove from Dock", "-", "Dock Settings"});
    CHECK(labels(Find(dock, "calc")) == Names{"Show", "-", "First", "Second", "-",
                                              "Remove from Dock", "-", "Quit", "-",
                                              "Dock Settings"});
    CHECK(labels(Find(dock, "notes")) == Names{"Open", "-", "Keep in Dock", "-", "Quit",
                                               "Force Quit", "-", "Dock Settings"});
    const std::vector<DockMenuItem> settings = dock.Menu(Find(dock, "idle"));
    CHECK_FALSE(settings.back().enabled);
    CHECK_FALSE(settings.back().reason.empty());
    CHECK(dock.Menu(NoItem).empty());

    Recorder actions;
    auto choose = [&](const char* id, DockMenuKind kind)
    {
        actions.calls.clear();
        const size_t item = Find(dock, id);
        const std::vector<DockMenuItem> rows = dock.Menu(item);
        for (size_t row = 0; row < rows.size(); ++row)
        {
            if (rows[row].kind == kind)
            {
                dock.Choose(item, row, actions);
                return actions.calls;
            }
        }
        return std::vector<std::string>{"no such row"};
    };
    using Calls = std::vector<std::string>;
    CHECK(choose("calc", DockMenuKind::Show) == Calls{"activate 10"});
    CHECK(choose("calc", DockMenuKind::Window) == Calls{"activate 10"});
    CHECK(choose("idle", DockMenuKind::Open) == Calls{"launch idle"});
    CHECK(choose("notes", DockMenuKind::Open) == Calls{"notify App notes has no window to open"});
    CHECK(choose("notes", DockMenuKind::Quit) == Calls{"quit 2", "quit 3", "quit 4"});
    CHECK(choose("notes", DockMenuKind::ForceQuit) == Calls{"forcequit 2", "forcequit 3"});
    CHECK(choose("calc", DockMenuKind::DockSettings).empty());
    CHECK(choose("calc", DockMenuKind::Separator).empty());

    CHECK(choose("notes", DockMenuKind::KeepInDock) == Calls{"pins 3"});
    CHECK(dock.Pinned() == std::vector<std::string>{"idle", "calc", "notes"});
    CHECK(choose("idle", DockMenuKind::RemoveFromDock) == Calls{"pins 2"});
    CHECK(dock.Pinned() == std::vector<std::string>{"calc", "notes"});
    dock.Choose(Find(dock, "calc"), 999, actions);

    // Force Quit is not offered once the app answers.
    mirror.apps[2].flags = Launched;
    mirror.apps[3].flags = Launched;
    dock.Update(mirror, registry, 0);
    for (const DockMenuItem& row : dock.Menu(Find(dock, "notes")))
    {
        CHECK(row.kind != DockMenuKind::ForceQuit);
    }
}

TEST_CASE("dock: Keep in Dock is refused at 16 pinned", "[dock]")
{
    std::vector<std::string> ids;
    for (int i = 0; i < 17; ++i)
    {
        ids.push_back("app" + std::to_string(i));
    }
    const Session::Registry registry = MakeRegistry(ids);
    ShellMirror mirror;
    AddApp(mirror, 1, "app16", Launched);
    DockModel dock;
    dock.SetPinned(ids);
    CHECK(dock.Pinned().size() == MaxPinned);
    dock.Update(mirror, registry, 0);
    const size_t item = Find(dock, "app16");
    REQUIRE(item != NoItem);
    const std::vector<DockMenuItem> rows = dock.Menu(item);
    bool found = false;
    for (size_t row = 0; row < rows.size(); ++row)
    {
        if (rows[row].kind == DockMenuKind::KeepInDock)
        {
            found = true;
            CHECK_FALSE(rows[row].enabled);
            Recorder actions;
            dock.Choose(item, row, actions);
            CHECK(actions.calls.empty());
        }
    }
    CHECK(found);
}

TEST_CASE("dock: Super+Q and Super+H act on the focused app", "[dock]")
{
    const Session::Registry registry = MakeRegistry({"calc"});
    ShellMirror mirror;
    DockModel dock;
    Recorder actions;
    dock.QuitFocused(actions);
    dock.HideFocused(actions);
    CHECK(actions.calls.empty());
    SetState(mirror, 1, 6);
    dock.Update(mirror, registry, 0);
    dock.QuitFocused(actions);
    dock.HideFocused(actions);
    CHECK(actions.calls == std::vector<std::string>{"quit 6", "hide 6"});
}

TEST_CASE("dock: box and item places at sizes 32, 44 and 64", "[dock]")
{
    const Session::Registry registry = MakeRegistry({"a", "b", "c", "d", "e"});
    ShellMirror mirror;
    SetState(mirror, 1, 0);
    AddApp(mirror, 1, "d", Launched);
    AddApp(mirror, 2, "e", Launched);
    DockModel dock;
    dock.SetPinned({"a", "b", "c"});
    dock.Update(mirror, registry, 0);

    dock.SetGeometry(44, DockAvailable(1024));
    const DockLayout& layout = dock.Layout();
    CHECK(layout.width == 257);
    CHECK(layout.height == 56);
    CHECK(layout.left_out == 0);
    REQUIRE(layout.slots.size() == 6);
    const int32_t xs[] = {6, 54, 102, 152, 159, 207};
    for (size_t i = 0; i < 6; ++i)
    {
        CHECK(layout.slots[i].rect.x == xs[i]);
    }
    CHECK(layout.slots[0].rect.y == 6);
    CHECK(layout.slots[3].rect.y == 10);
    CHECK(layout.slots[3].rect.width == 1);
    CHECK(layout.slots[3].rect.height == 36);

    dock.SetGeometry(32, DockAvailable(1024));
    CHECK(layout.width == 37 + 5 * 32);
    CHECK(layout.height == 44);
    dock.SetGeometry(64, DockAvailable(1920));
    CHECK(layout.width == 37 + 5 * 64);
    CHECK(layout.height == 76);
    dock.SetGeometry(10, DockAvailable(1920));
    CHECK(dock.Size() == 32);
    dock.SetGeometry(900, DockAvailable(1920));
    CHECK(dock.Size() == 64);

    dock.SetGeometry(44, DockAvailable(1920));
    CHECK(dock.ItemAt(6, 6) == 0);
    CHECK(dock.ItemAt(49, 49) == 0);
    CHECK(dock.ItemAt(50, 20) == NoItem); // in the gap
    CHECK(dock.ItemAt(152, 20) == NoItem); // the separator
    CHECK(dock.ItemAt(159, 20) == 4);
    CHECK(dock.ItemAt(0, 0) == NoItem);
    const std::vector<DockIconRect> rects = dock.IconRects(1920, 1080);
    REQUIRE(rects.size() == 2);
    CHECK(rects[0].app == 1);
    CHECK(rects[0].rect.x == 831 + 159);
    CHECK(rects[0].rect.y == 1080 - 6 - 56 + 6);
    CHECK(rects[0].rect.width == 44);
    CHECK(rects[1].rect.x == 831 + 207);
}

TEST_CASE("dock: items that do not fit are left out from the unpinned end", "[dock]")
{
    std::vector<std::string> ids;
    for (int i = 0; i < 26; ++i)
    {
        ids.push_back("app" + std::to_string(i));
    }
    const Session::Registry registry = MakeRegistry(ids);
    ShellMirror mirror;
    for (uint32_t i = 16; i < 26; ++i)
    {
        AddApp(mirror, i, ids[i].c_str(), Launched);
    }
    DockModel dock;
    dock.SetPinned(std::vector<std::string>(ids.begin(), ids.begin() + 16));
    dock.Update(mirror, registry, 0);

    struct Case
    {
        int32_t size;
        int32_t screen;
        bool trash;
        size_t pinned_shown;
        size_t running_shown;
    };
    const Case cases[] = {
        {32, 1024, false, 16, 10}, {44, 1024, false, 16, 10}, {64, 1024, false, 16, 10},
        {32, 1920, false, 16, 10}, {44, 1920, false, 16, 10}, {64, 1920, false, 16, 10},
        {44, 1024, true, 16, 10},  {64, 1024, true, 16, 10},  {44, 800, false, 16, 5},
        {64, 640, true, 15, 0},
    };
    for (const Case& test : cases)
    {
        INFO("size " << test.size << " screen " << test.screen << " trash " << test.trash);
        dock.SetTrash(test.trash);
        dock.Update(mirror, registry, 0);
        dock.SetGeometry(test.size, DockAvailable(test.screen));
        size_t pinned = 0;
        size_t running = 0;
        bool trash = false;
        std::vector<size_t> shown_running;
        for (const DockSlot& slot : dock.Layout().slots)
        {
            const DockItem& item = dock.Items()[slot.item];
            if (item.kind == DockKind::Trash)
            {
                trash = true;
            }
            else if (item.kind == DockKind::App)
            {
                (item.pinned ? pinned : running) += 1;
                if (!item.pinned)
                {
                    shown_running.push_back(item.apps.at(0));
                }
            }
        }
        CHECK(pinned == test.pinned_shown);
        CHECK(running == test.running_shown);
        CHECK(trash == test.trash);
        CHECK(dock.Layout().left_out == 26 - pinned - running);
        // Nothing is left out before the items are at their smallest.
        CHECK(dock.Size() <= test.size);
        CHECK((dock.Layout().left_out == 0 || dock.Size() == DockSizeMin));
        CHECK(dock.Layout().width <= DockAvailable(test.screen));
        for (size_t i = 0; i < shown_running.size(); ++i)
        {
            CHECK(shown_running[i] == 16 + i); // a prefix of the running ones
        }
        // No separator at an end or next to another.
        const auto& slots = dock.Layout().slots;
        for (size_t i = 0; i < slots.size(); ++i)
        {
            if (dock.Items()[slots[i].item].kind == DockKind::Separator)
            {
                REQUIRE(i > 0);
                REQUIRE(i + 1 < slots.size());
                CHECK(dock.Items()[slots[i - 1].item].kind != DockKind::Separator);
                CHECK(dock.Items()[slots[i + 1].item].kind != DockKind::Separator);
            }
        }
    }
}

TEST_CASE("dock: keyboard focus, arrows, Enter and the menu", "[dock]")
{
    const Session::Registry registry = MakeRegistry({"a", "b", "c"});
    ShellMirror mirror;
    SetState(mirror, 1, 0);
    AddApp(mirror, 1, "b", Launched);
    AddWindow(mirror, 10, 1, Focus, 0);
    AddApp(mirror, 2, "c", Launched);
    DockModel dock;
    Recorder actions;
    CHECK_FALSE(dock.FocusDock());
    dock.SetPinned({"a", "b"});
    dock.Update(mirror, registry, 0);
    dock.SetGeometry(44, DockAvailable(1024));

    CHECK_FALSE(dock.KeyboardFocused());
    dock.Enter(actions);
    CHECK(actions.calls.empty());
    REQUIRE(dock.FocusDock());
    CHECK(dock.KeyboardItem() == Find(dock, "b")); // the focused one
    dock.Move(1);                                  // over the separator to c
    CHECK(dock.KeyboardItem() == Find(dock, "c"));
    dock.Move(1);
    CHECK(dock.KeyboardItem() == Find(dock, "c")); // no wrap
    dock.Move(-1);
    dock.Move(-1);
    CHECK(dock.KeyboardItem() == Find(dock, "a"));
    dock.Move(-1);
    CHECK(dock.KeyboardItem() == Find(dock, "a"));
    dock.Enter(actions);
    CHECK(actions.calls == std::vector<std::string>{"launch a"});
    CHECK(dock.KeyboardMenu().front().label == "Open");

    // The item under the keyboard goes: it moves to a shown one.
    dock.SetGeometry(44, DockAvailable(1024));
    mirror.apps.erase(2);
    dock.Update(mirror, registry, 0);
    dock.Move(1);
    dock.Move(1);
    CHECK(dock.KeyboardItem() == Find(dock, "b"));
    dock.LeaveDock();
    CHECK_FALSE(dock.KeyboardFocused());
    CHECK(dock.KeyboardItem() == NoItem);
    CHECK(dock.KeyboardMenu().empty());
}

TEST_CASE("dock: the Trash item opens Files and empties after a question", "[dock][trash]")
{
    ShellMirror mirror;
    SetState(mirror, 1, 0);
    auto trash_index = [](const DockModel& dock)
    {
        for (size_t index = 0; index < dock.Items().size(); ++index)
        {
            if (dock.Items()[index].kind == DockKind::Trash)
            {
                return index;
            }
        }
        return dock.Items().size();
    };

    {
        const Session::Registry registry = MakeRegistry({"files"});
        DockModel dock;
        dock.SetTrash(true);
        dock.Update(mirror, registry, 0);
        const size_t trash = trash_index(dock);
        REQUIRE(trash < dock.Items().size());
        CHECK_FALSE(dock.TrashFull());

        Recorder actions;
        dock.Click(trash, actions);
        CHECK(actions.calls == std::vector<std::string>{"open trash"});

        const std::vector<DockMenuItem> menu = dock.Menu(trash);
        REQUIRE(menu.size() == 2);
        CHECK(menu[0].kind == DockMenuKind::OpenTrash);
        CHECK(menu[0].enabled);
        CHECK(menu[1].kind == DockMenuKind::EmptyTrash);
        CHECK_FALSE(menu[1].enabled);
        actions.calls.clear();
        dock.Choose(trash, 1, actions);
        CHECK(actions.calls.empty());

        dock.SetTrashFull(true);
        dock.Update(mirror, registry, 0);
        CHECK(dock.TrashFull());
        CHECK(dock.Menu(trash)[1].enabled);
        dock.Choose(trash, 1, actions);
        CHECK(actions.calls == std::vector<std::string>{"empty trash"});
    }
    {
        const Session::Registry registry = MakeRegistry({"calc"});
        DockModel dock;
        dock.SetTrash(true);
        dock.Update(mirror, registry, 0);
        const size_t trash = trash_index(dock);
        const std::vector<DockMenuItem> menu = dock.Menu(trash);
        REQUIRE(menu.size() == 2);
        CHECK_FALSE(menu[0].enabled);
        CHECK(menu[0].reason == "Needs Files");
        Recorder actions;
        dock.Click(trash, actions);
        CHECK(actions.calls == std::vector<std::string>{"notify Files is not installed"});
    }
}

TEST_CASE("dock: a hidden app is listed only while it has a window", "[dock]")
{
    MemorySource source;
    source.files["shot.app"] = "name=Shot\ncommand=/system/shot\nflags=hidden\n";
    Session::Registry registry;
    registry.Load(source);
    ShellMirror mirror;
    SetState(mirror, 1, 0);
    AddApp(mirror, 7, "shot", Launched);
    DockModel dock;
    dock.Update(mirror, registry, 0);
    CHECK(Find(dock, "shot") == NoItem);
    AddWindow(mirror, 3, 7, 0, 0);
    dock.Update(mirror, registry, 0);
    CHECK(Find(dock, "shot") != NoItem);
}

TEST_CASE("dock: at a side the items run down a column and the box is centred", "[dock]")
{
    const Session::Registry registry = MakeRegistry({"a", "b", "c", "d", "e"});
    ShellMirror mirror;
    SetState(mirror, 1, 0);
    AddApp(mirror, 1, "d", Launched);
    AddApp(mirror, 2, "e", Launched);
    DockModel dock;
    dock.SetPinned({"a", "b", "c"});
    dock.Update(mirror, registry, 0);
    CHECK(dock.Position() == DockPosition::Bottom);

    dock.SetPosition(DockPosition::Left);
    dock.SetGeometry(44, DockAvailableVertical(1024, 28));
    const DockLayout& layout = dock.Layout();
    // The bottom's layout turned: the thickness is across, the length down.
    CHECK(layout.width == 56);
    CHECK(layout.height == 257);
    REQUIRE(layout.slots.size() == 6);
    const int32_t ys[] = {6, 54, 102, 152, 159, 207};
    for (size_t i = 0; i < 6; ++i)
    {
        CHECK(layout.slots[i].rect.y == ys[i]);
    }
    CHECK(layout.slots[0].rect.x == 6);
    CHECK(layout.slots[3].rect.x == 10);
    CHECK(layout.slots[3].rect.width == 36);
    CHECK(layout.slots[3].rect.height == 1);

    CHECK(dock.ItemAt(20, 6) == 0);
    CHECK(dock.ItemAt(20, 50) == NoItem);  // in the gap
    CHECK(dock.ItemAt(20, 152) == NoItem); // the separator
    CHECK(dock.ItemAt(20, 159) == 4);
    CHECK(dock.ItemAt(2, 20) == NoItem);

    const DockRect at_left = dock.BoxOn(1920, 1080);
    CHECK(at_left.x == DockMargin);
    CHECK(at_left.y == (1080 - 257) / 2);
    const std::vector<DockIconRect> rects = dock.IconRects(1920, 1080);
    REQUIRE(rects.size() == 2);
    CHECK(rects[0].rect.x == DockMargin + 6);
    CHECK(rects[0].rect.y == at_left.y + 159);
    CHECK(rects[1].rect.y == at_left.y + 207);

    dock.SetPosition(DockPosition::Right);
    dock.SetGeometry(44, DockAvailableVertical(1024, 28));
    CHECK(dock.Layout().width == 56);
    const DockRect at_right = dock.BoxOn(1920, 1080);
    CHECK(at_right.x == 1920 - DockMargin - 56);
    CHECK(at_right.y == at_left.y);
    CHECK(dock.IconRects(1920, 1080)[0].rect.x == at_right.x + 6);

    dock.SetPosition(DockPosition::Bottom);
    dock.SetGeometry(44, DockAvailable(1024));
    CHECK(dock.Layout().width == 257);
    CHECK(dock.Layout().height == 56);
    const DockRect at_bottom = dock.BoxOn(1920, 1080);
    CHECK(at_bottom.x == 831);
    CHECK(at_bottom.y == 1080 - DockMargin - 56);
}

TEST_CASE("dock: a column too long for the screen leaves items out, bar and margins kept clear",
          "[dock]")
{
    CHECK(DockAvailableVertical(768, 28) == 768 - 2 * (28 + DockMargin));
    CHECK(DockAvailableVertical(1536, 28, 2000) == 1536 - 4 * (28 + DockMargin));

    std::vector<std::string> ids;
    for (int i = 0; i < 12; ++i)
    {
        ids.push_back("app" + std::to_string(i));
    }
    const Session::Registry registry = MakeRegistry(ids);
    ShellMirror mirror;
    DockModel dock;
    dock.SetPinned(ids);
    dock.SetPosition(DockPosition::Left);
    dock.Update(mirror, registry, 0);
    dock.SetGeometry(64, DockAvailableVertical(480, 28));
    CHECK(dock.Layout().height <= DockAvailableVertical(480, 28));
    CHECK(dock.Layout().left_out > 0);
}

TEST_CASE("dock customize: unpin, move by a drop and pin", "[dock]")
{
    const Session::Registry registry = MakeRegistry({"a", "b", "c", "d"});
    ShellMirror mirror;
    SetState(mirror, 1, 0);
    DockModel dock;
    dock.SetTrash(true);
    dock.SetPinned({"a", "b", "c"});
    dock.SetGeometry(44, DockAvailable(1024));
    dock.Update(mirror, registry, 0);
    Recorder actions;
    const auto along = [&](size_t item, bool end)
    {
        for (const DockSlot& slot : dock.Layout().slots)
        {
            if (slot.item == item)
            {
                return end ? slot.rect.x + slot.rect.width : slot.rect.x;
            }
        }
        return 0;
    };

    CHECK(dock.Unpinned(registry) == std::vector<std::string>{"d"});
    // Dropped past the last item, then before the first, then on the spot.
    REQUIRE(dock.MovePin(0, along(2, true) + 5, actions));
    CHECK(dock.Pinned() == std::vector<std::string>{"b", "c", "a"});
    dock.Update(mirror, registry, 0);
    REQUIRE(dock.MovePin(2, 0, actions));
    CHECK(dock.Pinned() == std::vector<std::string>{"a", "b", "c"});
    actions.calls.clear();
    dock.Update(mirror, registry, 0);
    REQUIRE(dock.MovePin(1, along(1, false), actions));
    CHECK(actions.calls.empty());

    REQUIRE(dock.Unpin(1, actions));
    CHECK(actions.last_pinned == std::vector<std::string>{"a", "c"});
    dock.Update(mirror, registry, 0);
    CHECK(dock.Unpinned(registry) == std::vector<std::string>{"b", "d"});
    CHECK(dock.Pin("d", actions));
    CHECK(actions.last_pinned == std::vector<std::string>{"a", "c", "d"});
    CHECK_FALSE(dock.Pin("d", actions));
    dock.Update(mirror, registry, 0);
    // The separator and the trash are not pinned.
    CHECK_FALSE(dock.Unpin(dock.Items().size() - 1, actions));
    CHECK_FALSE(dock.MovePin(99, 0, actions));
}

TEST_CASE("dock model: a box longer than the screen shrinks before anything is left out", "[dock]")
{
    std::vector<std::string> ids;
    for (int i = 0; i < 16; ++i)
    {
        ids.push_back("app" + std::to_string(i));
    }
    const Session::Registry registry = MakeRegistry(ids);
    ShellMirror mirror;
    DockModel dock;
    dock.SetPinned(ids);
    dock.Update(mirror, registry, 0);
    dock.SetGeometry(64, DockAvailable(1024));
    CHECK(dock.Layout().left_out == 0);
    CHECK(dock.Size() < 64);
    CHECK(dock.Size() >= DockSizeMin);
    CHECK(dock.Layout().width <= DockAvailable(1024));
    CHECK(dock.Layout().width + 16 > DockAvailable(1024));
    CHECK(dock.Layout().height == dock.Size() + 12);
    dock.SetGeometry(64, DockAvailable(1920));
    CHECK(dock.Size() == 64);
}
