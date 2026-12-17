#ifndef FEATHEROS_USER_UI_CONTROLS_TOOLBAR_H
#define FEATHEROS_USER_UI_CONTROLS_TOOLBAR_H

#include "bar.h"

namespace FeatherOS::UI
{

// A bar over a view, with its hairline on the bottom edge: buttons on the left, a field that
// fills the width, and buttons on the right.
class Toolbar final : public ControlBar
{
public:
    Toolbar();
};

} // namespace FeatherOS::UI

#endif
