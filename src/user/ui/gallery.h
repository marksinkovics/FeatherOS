#ifndef FEATHEROS_USER_UI_GALLERY_H
#define FEATHEROS_USER_UI_GALLERY_H

#include "geometry.h"
#include "window.h"

#include <functional>
#include <string>

namespace FeatherOS::UI
{

class ScrollView;

// The content area of the gallery's window (design M41 1.9): the 760x540 of the prototype less
// the 32 px title bar the compositor draws.
constexpr Size GalleryWindowSize{760, 508};

struct GalleryOptions
{
    // One line per action ("activated Primary") and per focus change ("focus Button Show dialog");
    // the program prefixes it. Empty: nothing is said, and no listener is set.
    std::function<void(const std::string&)> log;
    // Set to the page's scroll view, which the window owns; for measurements.
    ScrollView** page_scroll = nullptr;
};

// Fills the window's root with the gallery (design 1.9): a window whose one child is the page, a
// scrolling grid of the prototype's twelve sections and more: the table, the icon grid, the
// text area and the history graphs. A right press on the page that no control takes, and Shift+F10
// or the Menu key on a control without a menu, open its context menu.
void BuildGallery(Window& window, const GalleryOptions& options);

} // namespace FeatherOS::UI

#endif
