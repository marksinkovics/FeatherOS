#ifndef FEATHEROS_USER_DESKTOP_GREETER_SHAKE_H
#define FEATHEROS_USER_DESKTOP_GREETER_SHAKE_H

#include <stdint.h>

namespace FeatherOS::Desktop::Greeter
{

// The prototype's `@keyframes shake` (120 ms, twice, -6 px at 25% and +6 px at 75%) as linear
// pieces: the card's horizontal offset `ms` after the shake began, 0 once it is over.
constexpr uint32_t ShakeMs = 240;

int32_t ShakeOffset(uint32_t ms);

} // namespace FeatherOS::Desktop::Greeter

#endif
