title: Controls: Label, Button, List, Table
lede: The toolkit's standard controls, and how a handler reaches the widgets it changes.
chips: Label, PushButton, ListView, TableView, TextField

Each control is a C++ class derived from `Widget`, in `src/user/ui/controls/`. You create it with `std::make_unique`, keep a raw pointer if a handler needs it, and give ownership to a parent with `Add`.

## Example

A label that follows a list, a table with a numeric column, and a button that closes the window.

```cpp file=controls/main.cpp
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/list_view.h"
#include "user/ui/controls/table_view.h"
#include "user/ui/layout.h"
#include "user/ui/window.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <string>

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;

int main()
{
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, 2000))
    {
        fprintf(stderr, "controls: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("controls"))
        return 1;
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("Controls", UI::Size{420, 320});
    if (window == nullptr)
        return 1;

    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->SetRole(UI::Role::Window);
    column->SetLabel("Controls");
    column->SetSpacing(8);
    column->SetPadding({12, 12, 12, 12});

    auto status = std::make_unique<UI::Label>("Nothing selected", UI::TypeRole::Heading);
    UI::Label* status_label = status.get();
    column->Add(std::move(status));

    auto list = std::make_unique<UI::ListView>(*window);
    list->AddItem("Apple");
    list->AddItem("Banana");
    list->AddItem("Cherry");
    UI::ListView* list_view = list.get();
    list->SetOnChanged([list_view, status_label](size_t row)
                       { status_label->SetText("Selected " + list_view->ItemText(row)); });
    column->Add(std::move(list));

    auto table = std::make_unique<UI::TableView>();
    table->AddColumn("Name");
    table->AddColumn("Size", UI::TableView::ColumnKind::Number);
    table->AddRow({"main.cpp", "1204"});
    table->AddRow({"Makefile", "211"});
    table->SetLayout({.stretch = 1});
    column->Add(std::move(table));

    auto button = std::make_unique<UI::PushButton>("Quit", UI::ButtonKind::Destructive);
    button->SetOnActivated([window] { window->Quit(); });
    column->Add(std::move(button));

    window->GetRoot().SetContent(std::move(column));
    return application.Run();
}
```

> **Note** No Swift version of this example exists: the controls are C++ classes with `std::function` handlers, which Swift cannot create. The Swift window sample reaches `Label`, `PushButton` and the layout through the small factory header described in [Your first window](topic:first-window); anything else needs a new factory function in C++.

## The controls

- **`Label(text, TypeRole, Tone)`** (`label.h`): `SetText`, `SetTypeRole` (`Body`, `Heading`, `Title`, `Display`, `Clock`, `Mono`, `Large`), `SetTone`, `SetWrapping`.
- **`PushButton(text, ButtonKind)`** (`button.h`): kinds `Default`, `Primary`, `Quiet`, `Destructive`; `SetOnActivated(std::function<void()>)`.
- **`ListView(Window&)`** (`list_view.h`): `AddItem(text)` returns the row; `Selected()` returns the selected row or `ListView::None`; `SetOnChanged(fn(size_t))` on selection and `SetOnActivated(fn(size_t))` when a row is activated; typing a letter jumps to a matching row.
- **`TableView()`** (`table_view.h`): `AddColumn(title, ColumnKind::Text | Number)`, `AddRow({...})`, `SetCell`, `RemoveRow`, `SetOnChanged`, `SetOnActivated`, `SetOnSorted`, `SetMultipleSelection(true)`, `SortBy`. A click on a header sorts.
- **`TextField(Window&)`** (`text_field.h`): `Text`, `SetText`, `SetPlaceholder`, `SetOnChanged`, `SetOnActivated`. `TextArea` for several lines.
- **`CheckBox(text)`, `RadioButton`, `RadioGroup(Window&)`, `Switch`** (`toggle.h`): `SetChecked`, `SetOnToggled(fn(bool))`.
- **Also:** `ComboBox`, `Slider`, `ProgressBar`, `ScrollView`, `TabView`, `SegmentedControl`, `Toolbar`, `Panel`. [UI toolkit classes](topic:ui-ref) says where each is declared.

## Handlers and lifetime

A handler is a `std::function`, called on the application's thread from `Application::Run`. Do not block in it: a long loop freezes the window. A handler may remove widgets, including its own, and the toolkit copes. Capture raw pointers to widgets that stay in the tree, or the window pointer; a handler that captures a pointer to a local variable of `main` is fine only because `Run` does not return until the window closes.

> **Warning** The toolkit takes no locks: change widgets only on the thread that calls `Run`. A worker thread hands its result over through a pipe watched with `Application::Watch`, or a timer ([Open a window](topic:window)).

## Typical errors

- A selection handler fires with an index you did not expect: `ListView::None` is `SIZE_MAX`; check it before calling `ItemText`.
- Text that does not fit: set a layout `stretch` or `SetWrapping(true)` on the label ([Layout: Box, spacing, padding](topic:layout)).
- A button does nothing: `SetOnActivated` was not called.
