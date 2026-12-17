#ifndef FEATHEROS_USER_UI_CONTROLS_BOTTOMBAR_H
#define FEATHEROS_USER_UI_CONTROLS_BOTTOMBAR_H

#include "bar.h"

namespace FeatherOS::UI
{

// A bar under a view, with its hairline on the top edge: a status or breadcrumb area that fills
// the width, with controls on either side.
class Bottombar final : public ControlBar
{
public:
    Bottombar();
};

} // namespace FeatherOS::UI

#endif
