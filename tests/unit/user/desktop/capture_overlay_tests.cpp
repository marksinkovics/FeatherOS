#include "user/desktop/shell/capture_overlay.h"
#include "user/screenshot/note.h"

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace FeatherOS;
using Desktop::Shell::CaptureSelection;
namespace W = FeatherOS::Desktop::Wire;

namespace
{

W::ShellWindow At(int32_t x, int32_t y, int32_t width, int32_t height, uint32_t order,
                  uint32_t flags = W::ShellWindowVisible)
{
    W::ShellWindow window = {};
    window.x = x;
    window.y = y;
    window.width = width;
    window.height = height;
    window.order = order;
    window.flags = flags;
    return window;
}

bool Parses(const std::string& selection)
{
    Screenshot::Note note;
    return Screenshot::ParseNote(selection + " to=pictures", &note) &&
           note.folder == Screenshot::Folder::Pictures;
}

} // namespace

TEST_CASE("capture overlay: a drag in any direction is a rectangle", "[capture-overlay]")
{
    const CaptureSelection::Windows windows;
    CaptureSelection selection(windows, {800, 600});

    selection.Move({10, 10});
    CHECK(selection.Area().width == 0);
    selection.Press({300, 250});
    selection.Move({100, 100});
    CHECK(selection.Area().x == 100);
    CHECK(selection.Area().y == 100);
    CHECK(selection.Area().width == 200);
    CHECK(selection.Area().height == 150);
    const std::string chosen = selection.Release({100, 100}, false);
    CHECK(chosen == "rect 100 100 200 150");
    CHECK(Parses(chosen));
    CHECK(selection.Area().width == 0);

    // Beyond the screen is cut to it.
    selection.Press({700, 500});
    CHECK(selection.Release({900, -20}, false) == "rect 700 0 100 500");
}

TEST_CASE("capture overlay: a click, a stray release and a cancelled drag choose nothing",
          "[capture-overlay]")
{
    const CaptureSelection::Windows windows;
    CaptureSelection selection(windows, {800, 600});

    CHECK(selection.Release({50, 50}, false).empty());
    selection.Press({50, 50});
    CHECK(selection.Release({50, 50}, false).empty());
    selection.Press({50, 50});
    CHECK(selection.Release({50, 90}, false).empty());
    selection.Press({50, 50});
    selection.Cancel();
    CHECK(selection.Release({90, 90}, false).empty());
    selection.Press({50, 50});
    selection.ToggleMode();
    selection.ToggleMode();
    CHECK(selection.Release({90, 90}, false).empty());
}

TEST_CASE("capture overlay: a drag is no wider than a buffer", "[capture-overlay]")
{
    const CaptureSelection::Windows windows;
    CaptureSelection selection(windows, {5120, 600});

    selection.Press({5000, 0});
    const std::string chosen = selection.Release({0, 10}, false);
    CHECK(chosen == "rect 904 0 4096 10");
    CHECK(Parses(chosen));
}

TEST_CASE("capture overlay: window mode picks the topmost shown window under the pointer",
          "[capture-overlay]")
{
    CaptureSelection::Windows windows;
    windows[3] = At(100, 100, 200, 200, 2);
    windows[4] = At(200, 200, 200, 200, 1);
    windows[5] = At(0, 0, 800, 600, 0, W::ShellWindowMinimized);
    windows[6] = At(0, 0, 800, 600, 3, 0);
    CaptureSelection selection(windows, {800, 600});
    selection.ToggleMode();
    CHECK(selection.PickingWindow());
    CHECK(selection.Area().width == 0);

    selection.Move({250, 250});
    CHECK(selection.Area().x == 200);
    selection.Move({150, 150});
    CHECK(selection.Area().x == 100);
    selection.Move({50, 50});
    CHECK(selection.Area().width == 0);
    selection.Press({50, 50});
    CHECK(selection.Release({50, 50}, false).empty());

    selection.Press({250, 250});
    const std::string with_shadow = selection.Release({250, 250}, false);
    CHECK(with_shadow == "window 4");
    CHECK(Parses(with_shadow));
    selection.Press({150, 150});
    const std::string without = selection.Release({150, 150}, true);
    CHECK(without == "window 3 noshadow");
    CHECK(Parses(without));

    // A window partly off the screen is tinted only where it shows.
    windows[4] = At(700, -10, 200, 100, 1);
    selection.Move({750, 20});
    CHECK(selection.Area().y == 0);
    CHECK(selection.Area().width == 100);
    CHECK(selection.Area().height == 90);
}
