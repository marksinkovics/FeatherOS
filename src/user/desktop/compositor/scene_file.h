#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_SCENE_FILE_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_SCENE_FILE_H

#include "user/desktop/wm/geometry.h"
#include "user/desktop/wm/overview.h"
#include "user/ui/pointer_ids.h"
#include "user/ui/tokens.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

// The text `guirender desktop --scene` reads and the compositor's `--log` prints before an `idle`
// whose state changed (design M40 1.9): the policy's state in a form a test can pin and a render
// can draw. One line each, fields separated by single spaces; blank lines and lines that start
// with `#` are ignored.
//
//   theme ID [ACCENT]             a UI::ThemeId name, an optional UI::AccentId name
//   buttons left|right
//   reserve TOP,RIGHT,BOTTOM,LEFT the work area's reserved sides
//   workspace N                   the current one, 1 to 9; windows elsewhere are not drawn
//   pointer X,Y[,NAME]            the pointer's hotspot and shape (a name of guirender's)
//   frame N X,Y,W,H ZONE WS FLAGS APP TITLE
//   menu N X,Y SELECTED SCROLL COUNT FLAGS
//   switcher SELECTED SCROLL N,N,...
//   overview SCROLL STRIPSCROLL COUNT N,N,...|- [hover=T] [focus=T] [drag=N,X,Y]
//   preview X,Y,W,H
//   layer N KIND X,Y,W,H BX,BY,BW,BH FLAGS
//
// `frame` is one window, listed from the bottom of the stack to the top. N is its number; X,Y,W,H
// its FRAME rectangle (the content less nothing: the policy keeps frames, D5; the design's
// "content-rect" would need the theme to be read); ZONE is none, max, left, right, tl, tr, bl or
// br; WS its workspace. FLAGS is `-` or comma-separated: `focused`, `minimized`, `hover=PART`,
// `press=PART`, `fill=RRGGBB` (the client's buffer is that flat colour; with `argb` it is
// premultiplied, so `fill=000000,argb` is transparent), `buffer=WxH` (the buffer's size, else the
// content rectangle's), `argb` (the buffer has an alpha channel). PART is none, content, title,
// close, min, max, menu, n, s, e, w, ne, nw, se or sw. APP is the app_id or
// `-`; TITLE is the rest of the line.
// `menu` is the window menu of window N (a `frame` above it), its box's top-left at X,Y; SELECTED
// is the row's index or -1, SCROLL the rows' offset in pixels (0 unless the menu is taller than
// the output less 34), COUNT the number of workspaces (1 to 9) and FLAGS `-` or `forcequit`
// (the unresponsive client's extra row). The rows follow from the window's zone and workspace.
// `switcher` is the window switcher (design 1.8): the windows it lists, top first, each a `frame`
// above (minimized ones too, whatever the workspace), the index of the selected one and the
// box's scroll in pixels; the box is centred in the output and the thumbnails are drawn from the
// frames and their buffers, so there is nothing else to say.
// `overview` is the workspace overview (design 1.8): the windows of the current workspace it
// lists in grid order (`-` for none), each a `frame` above, the grid's scroll and the strip's in
// pixels and the number of workspaces (1 to 9). It lies over the output from the reserved top
// down, so it excludes a menu and a switcher. `hover` and `focus` are what the pointer and the
// keyboard are on: T is `s` and a workspace's number, `a` for Add, `w` and a listed window's number
// (`x` and a number for that window's ×, for `hover` only); `drag` is the window whose thumbnail is
// being dragged and the pointer's place in the output.
// `preview` is the snap preview (design 1.6), drawn over the windows: the zone's rectangle in the
// output, which a title drag shows while the pointer is in a zone.
// `layer` is a mapped layer surface of the shell (M42 1.3), in surface order: N its number, KIND
// desktop, dock, bar, popover, notice or modal, X,Y,W,H its buffer's place in the output and
// BX,BY,BW,BH its box (the buffer less the shadow, what takes input). FLAGS is `-` or
// comma-separated: `dismissable`, `noinput`, `hides`, `scrim=AARRGGBB`, `keyboard=N`,
// `exclusive=N`. The scene file does not say what the layer shows.
// In APP and TITLE a backslash starts an escape: `\\` is a backslash and `\xHH` a byte; the
// printer writes every control byte, 0x7F, a backslash and, in APP, a space that way.
namespace FeatherOS::Desktop
{

struct SceneWindow
{
    uint32_t id = 0;
    Wm::Rectangle frame{0, 0, 0, 0};
    Wm::Zone zone = Wm::Zone::None;
    uint32_t workspace = 1;
    bool focused = false;
    bool minimized = false;
    Wm::Part hovered = Wm::Part::None;
    Wm::Part pressed = Wm::Part::None;
    bool has_fill = false;
    uint32_t fill = 0;
    bool has_buffer = false;
    Wm::Size buffer{0, 0};
    // The buffer is premultiplied ARGB, else XRGB.
    bool argb = false;
    std::string app;
    std::string title;
};

struct SceneMenu
{
    uint32_t window = 0;
    int32_t x = 0;
    int32_t y = 0;
    int32_t selected = -1;
    int32_t scroll = 0;
    uint32_t workspaces = 4;
    bool force_quit = false;
};

struct SceneLayer
{
    uint32_t id = 0;
    uint32_t kind = 0;
    Wm::Rectangle buffer{0, 0, 0, 0};
    Wm::Rectangle box{0, 0, 0, 0};
    uint32_t flags = 0;
    uint32_t scrim = 0;
    uint32_t keyboard = 0;
    uint32_t exclusive = 0;
};

struct SceneSwitcher
{
    int32_t selected = 0;
    int32_t scroll = 0;
    std::vector<uint32_t> windows;
};

struct SceneOverview
{
    int32_t scroll = 0;
    int32_t strip_scroll = 0;
    uint32_t workspaces = 1;
    std::vector<uint32_t> windows;
    Wm::OverviewTarget hover;
    Wm::OverviewTarget focus;
    uint32_t drag_window = 0;
    int32_t drag_x = 0;
    int32_t drag_y = 0;
};

struct SceneFile
{
    static constexpr size_t MaximumWindows = 256;
    static constexpr size_t MaximumLayers = 16;
    static constexpr size_t MaximumTextBytes = 1U << 20;

    UI::ThemeId theme = UI::ThemeId::Dusk;
    UI::AccentId accent = UI::AccentId::Default;
    bool has_theme = false;
    Wm::ButtonLayout buttons = Wm::ButtonLayout::Left;
    Wm::Reserved reserve;
    uint32_t workspace = 1;
    bool has_pointer = false;
    int32_t pointer_x = 0;
    int32_t pointer_y = 0;
    std::string pointer_name;
    std::vector<SceneWindow> windows;
    bool has_menu = false;
    SceneMenu menu;
    bool has_switcher = false;
    SceneSwitcher switcher;
    bool has_overview = false;
    SceneOverview overview;
    bool has_preview = false;
    Wm::Rectangle preview{0, 0, 0, 0};
    std::vector<SceneLayer> layers;
};

// False with a message that names the line, for text past MaximumTextBytes, a line that is not
// one of the above, a number outside its range (coordinates +-100000, sizes 0 to 16384, window
// numbers 1 and up), a window number used twice or more than MaximumWindows windows, a layer number
// used twice or more than MaximumLayers layers. `file` is
// left as it was on failure.
bool ParseSceneFile(const std::string& text, SceneFile* file, std::string* error);
// The same text again: ParseSceneFile(FormatSceneFile(f)) gives f. Lines for what is not set are
// left out (the pointer; `theme` unless has_theme).
std::string FormatSceneFile(const SceneFile& file);

std::string EscapeTitle(const std::string& text);
std::string EscapeApp(const std::string& text);

// The name of docs/design/gui/cursors/cursors.json that `guirender` draws a pointer by; empty for
// the arrow, which a `pointer` line leaves out.
const char* PointerNameOf(UI::PointerId pointer);

const char* ZoneName(Wm::Zone zone);
bool ParseZone(const std::string& text, Wm::Zone* zone);
const char* PartName(Wm::Part part);
bool ParsePart(const std::string& text, Wm::Part* part);

} // namespace FeatherOS::Desktop

#endif
