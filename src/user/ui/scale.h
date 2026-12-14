#ifndef FEATHEROS_USER_UI_SCALE_H
#define FEATHEROS_USER_UI_SCALE_H

#include <stdint.h>

namespace FeatherOS::UI
{

// The interface scales there are font files for, in thousandths.
constexpr int32_t InterfaceScales[] = {1000, 1250, 1500, 2000};

constexpr int32_t SupportedScale(int32_t scale)
{
    for (const int32_t known : InterfaceScales)
    {
        if (scale == known)
        {
            return known;
        }
    }
    return 1000;
}

} // namespace FeatherOS::UI

#endif
