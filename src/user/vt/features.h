#ifndef FEATHEROS_VT_FEATURES_H
#define FEATHEROS_VT_FEATURES_H

#include <stdint.h>

namespace FeatherOS::Vt
{

// What a screen understands beyond text, one bit each. The kernel's console passes Console, so
// its cells never change with what is added for a window.
enum class Features : uint32_t
{
    Console = 0,
    // SGR foreground and background.
    Colours = 1U << 0,
    // The scroll region, SU, SD, IND, RI and NEL.
    Regions = 1U << 1,
    // IL, DL, ICH, DCH and ECH.
    Editing = 1U << 2,
    // How a terminal emulator differs from the console: the wrap waits for the next character and
    // ?7 turns it off, HT goes to the next stop, other controls take no cell, the saved cursor
    // and the alternate screen keep the rendition.
    Terminal = 1U << 3,
    // DSR and DA.
    Reports = 1U << 4,
    // OSC 0 and 2.
    Title = 1U << 5,
    // ?2004.
    BracketedPaste = 1U << 6,
    Window = 0xFFFFFFFF,
};

} // namespace FeatherOS::Vt

#endif
