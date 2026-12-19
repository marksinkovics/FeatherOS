#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_OUTPUT_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_OUTPUT_H

#include "user/graphics/display.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"

#include <stdint.h>

namespace FeatherOS::Desktop
{

// The one screen the compositor draws on: the console's /dev/fb0 taken with raw keys (Ctrl+C is
// an ordinary key) and the console's pixels kept until the first present. Nothing else holds the
// screen's size (D14); ask Width and Height.
//
// The screen starts as not shown. The first event after the acquire says which it is, and the
// loop must not draw before it. While it is not shown, Present is never called.
class Output
{
public:
    enum class Read : uint8_t
    {
        Event,
        Empty,
        Failed,
    };

    Graphics::Status Open();
    void Close();
    bool IsOpen() const;

    // Valid while open; poll it for POLLIN, and treat POLLERR, POLLHUP and POLLNVAL as lost.
    int Descriptor() const;
    // errno of the last failure.
    int Error() const;
    int32_t Width() const;
    int32_t Height() const;
    // The back buffer.
    Graphics::Surface* Screen();

    // The next queued event, without waiting.
    Read Next(Graphics::Event* event);
    // True when the kernel dropped events since the last call.
    bool LostEvents();

    bool Shown() const;
    // Set from the events as they are applied, not as they are read. Either way the pixels that a
    // failed present left behind are forgotten: the caller damages the whole output on Shown.
    void SetShown(bool shown);

    // Applied from a Resized event: the pixels an earlier failed present left are of another size.
    void Resized();
    Graphics::Status ListModes(Graphics::Modes* modes);
    // The compositor owns the screen, so it alone changes the mode; the Resized event follows.
    Graphics::Status SetMode(int32_t width, int32_t height);

    // Presents the region, together with whatever an earlier present failed to. On failure the
    // region is kept for the next call, so no damage is lost.
    Graphics::Status Present(const Graphics::Region& region);
    // True while an earlier present failed and its pixels are not on the screen.
    bool Behind() const;

private:
    Graphics::Display m_display;
    Graphics::Region m_unpresented;
    uint32_t m_dropped = 0;
    bool m_shown = false;
};

} // namespace FeatherOS::Desktop

#endif
