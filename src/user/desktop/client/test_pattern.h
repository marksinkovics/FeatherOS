#ifndef FEATHEROS_USER_DESKTOP_CLIENT_TEST_PATTERN_H
#define FEATHEROS_USER_DESKTOP_CLIENT_TEST_PATTERN_H

#include "user/graphics/surface.h"

#include <stdint.h>

namespace FeatherOS::Desktop
{

// What `wintest` draws and `guirender desktop --pattern` expects: a function of the title and the
// surface's size and format alone, so the compositor's picture of a window is checked byte for
// byte against the host's. Integers only.
uint32_t TestPatternSeed(const char* title);

// A 3-pixel frame in the seed's colour around a horizontal and vertical ramp over 16-pixel
// checks. In an ARGB surface the ramp is at alpha 0xB0 and the frame opaque, premultiplied.
void DrawTestPattern(Graphics::Surface* surface, uint32_t seed);

} // namespace FeatherOS::Desktop

#endif
