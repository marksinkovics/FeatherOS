title: Layout: Box, spacing, padding
lede: A window is a tree of widgets. Box lays out children in a row or a column and shares the spare space by weight.
chips: Box, Flow, GridLayout, stretch, Align

Widgets have no absolute positions. A parent measures its children, then arranges them. Sizes are in design pixels; at the 200% interface scale the toolkit multiplies them, so use the same numbers at both scales.

## Example

A form: a row with a label and a text field that takes the width left over, and a row of buttons pushed to the right by a stretching spacer.

```cpp file=form/main.cpp
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/layout.h"
#include "user/ui/window.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <memory>

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;

int main()
{
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, 2000))
    {
        fprintf(stderr, "form: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("form"))
        return 1;
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("Form", UI::Size{360, 140});
    if (window == nullptr)
        return 1;

    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->SetRole(UI::Role::Window);
    column->SetLabel("Form");
    column->SetSpacing(8);
    column->SetPadding({12, 12, 12, 12});

    auto name_row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    name_row->SetSpacing(8);
    name_row->Add(std::make_unique<UI::Label>("Name"));
    auto field = std::make_unique<UI::TextField>(*window);
    field->SetLayout({.stretch = 1});
    name_row->Add(std::move(field));
    column->Add(std::move(name_row));

    auto button_row = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    button_row->SetSpacing(8);
    auto spacer = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    spacer->SetLayout({.stretch = 1});
    button_row->Add(std::move(spacer));
    button_row->Add(std::make_unique<UI::PushButton>("Cancel"));
    button_row->Add(std::make_unique<UI::PushButton>("Save", UI::ButtonKind::Primary));
    column->Add(std::move(button_row));

    window->GetRoot().SetContent(std::move(column));
    return application.Run();
}
```

> **Note** The toolkit's C++ layout API has no Swift equivalent today: widgets are C++ classes and the `Toolkit` module only exposes a few factory functions (see [Your first window](topic:first-window)). The layout rules below apply the same way to a Swift window that adds children through a factory.

{{sample hello-ui-cpp}}

## The model

- **`Box(Direction::Row | Column)`** lays children one after the other. `SetSpacing(n)` is the gap between children, `SetPadding({left, top, right, bottom})` the margin inside the box.
- **`Add`** takes ownership of a child and returns a reference to it, so a chain of `Add` calls is possible; keep a raw pointer (`field.get()`) before the move if you need the widget later.
- **`SetLayout({.stretch, .align, .span})`** tells the parent how to place a child:
  - `stretch`: weight of the space left along the box's main axis. 0 (the default) takes none; two children with 1 and 2 share it one to two. Pixels that do not divide go to the first stretching children.
  - `align`: position across the main axis: `Start`, `Center`, `End` or `Fill` (the default).
  - `span`: a child of a `GridLayout` that takes a row to itself.
- **Minimum size:** a layout never makes a child smaller than its `Measure`. Choose the window size from the content.
- **Hidden children:** `SetVisible(false)` removes a child from the layout; its space is not kept.
- **`Flow`**: children in a row that wraps at the width, centred on the cross axis. `SetSpacing(horizontal, vertical)`.
- **`GridLayout`**: a grid with columns of at least `SetMinimumColumnWidth(w)`, `SetGaps(column, row)`; the number of columns follows the width.

## Roles

Every sample sets `SetRole(UI::Role::Window)` and `SetLabel(title)` on the content widget of a window, which names the window's tree for the accessibility layer and the UI tests. Do the same.

## Typical errors

- A control that does not grow: it has `stretch` 0 and the parent has more room than the content. Set `{.stretch = 1}` on it, or put a stretching spacer `Box` next to it.
- A control that does not compile with `std::make_unique<UI::TextField>()`: `TextField`, `ListView` and `RadioGroup` take the `Window&`, as in `std::make_unique<UI::TextField>(*window)`.
- A pointer to a widget that you kept after `Add(std::move(...))` stays valid as long as the widget has a parent; take it before the move.
