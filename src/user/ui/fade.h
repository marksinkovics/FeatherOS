#ifndef FEATHEROS_USER_UI_FADE_H
#define FEATHEROS_USER_UI_FADE_H

#include "../graphics/canvas.h"
#include "geometry.h"
#include "widget.h"

#include <stdint.h>

#include <functional>

namespace FeatherOS::UI
{

// Design D10: a disabled control is drawn at 45%, a disabled menu row at 60%.
constexpr uint8_t DisabledOpacity = 115;
constexpr uint8_t DisabledRowOpacity = 153;

// True when the widget or any ancestor is disabled.
bool Faded(const Widget& widget);

// Runs `paint` on a canvas over a premultiplied scratch surface that is transparent, with the same
// origin as `canvas`, then draws the scratch onto `canvas` at `opacity` (Canvas::DrawSurfaceFaded).
// `extent` is the picture's rectangle in `canvas`'s coordinates; only the part inside the canvas's
// clip is made, so the scratch is never larger than the clip. An opacity of 255 paints straight
// onto `canvas`, clipped to `extent`; 0 paints nothing.
void PaintFaded(Graphics::Canvas& canvas, const Rectangle& extent, uint8_t opacity,
                const std::function<void(Graphics::Canvas&)>& paint);

} // namespace FeatherOS::UI

#endif
