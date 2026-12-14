#include "user/desktop/wire/messages.h"
#include "user/graphics/region.h"

namespace FeatherOS::Desktop::Wire
{

namespace
{

bool WithinLimit(int32_t value, int32_t limit)
{
    return value >= -limit && value <= limit;
}

} // namespace

bool ValidInjectKey(const InjectKey& key)
{
    return key.code >= 1 && key.code <= MaxKeyCode && key.pressed <= 1;
}

bool ValidInjectPointer(const InjectPointer& pointer)
{
    return WithinLimit(pointer.x, Graphics::Region::Limit) &&
           WithinLimit(pointer.y, Graphics::Region::Limit) &&
           pointer.buttons < (1U << InjectButtons) &&
           WithinLimit(pointer.wheel_vertical, MaxInjectNotches) &&
           WithinLimit(pointer.wheel_horizontal, MaxInjectNotches);
}

bool ValidInjected(const Injected& injected)
{
    return injected.status >= InjectDone && injected.status <= InjectRefused;
}

} // namespace FeatherOS::Desktop::Wire
