title: Events, keys and menus
lede: Keys reach the focused widget first, then the window's shortcuts. Menus go to the compositor's menu bar.
chips: AddShortcut, KeyEvent, MenuBarModel, ShowAlert

## Example

A counter. Space adds one, Super+R resets, Super+Q asks before it quits. The same two actions are in the menu bar.

```cpp file=counter/main.cpp
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/controls/label.h"
#include "user/ui/event.h"
#include "user/ui/layout.h"
#include "user/ui/menu_bar_model.h"
#include "user/ui/window.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <string>

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;

namespace
{
// Key codes are Linux's; the toolkit names only Escape, Tab, Enter and Space.
constexpr uint16_t KeyR = 19;
constexpr uint16_t KeyQ = 16;
}

int main()
{
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, 2000))
    {
        fprintf(stderr, "counter: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("counter"))
        return 1;
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("Counter", UI::Size{260, 120});
    if (window == nullptr)
        return 1;

    auto content = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    content->SetRole(UI::Role::Window);
    content->SetLabel("Counter");
    content->SetPadding({12, 12, 12, 12});
    auto label = std::make_unique<UI::Label>("0", UI::TypeRole::Display);
    UI::Label* shown = label.get();
    content->Add(std::move(label));
    window->GetRoot().SetContent(std::move(content));

    int count = 0;
    auto show = [shown, &count] { shown->SetText(std::to_string(count)); };
    auto reset = [&count, show] { count = 0; show(); };
    auto ask_quit = [window]
    {
        window->ShowAlert("Quit?", "The count is lost.",
                          {{"Cancel", UI::ButtonKind::Default, {}},
                           {"Quit", UI::ButtonKind::Destructive, [window] { window->Quit(); }}},
                          UI::AlertType::Warning);
    };

    window->AddShortcut(UI::KeySpace, 0, [&count, show] { ++count; show(); });
    window->AddShortcut(KeyR, UI::Mask(UI::Modifier::Super), reset);
    window->AddShortcut(KeyQ, UI::Mask(UI::Modifier::Super), ask_quit);

    UI::MenuBarModel menus;
    UI::MenuModel* file = menus.AddMenu("Counter");
    file->AddItem("Reset", reset).shortcut = "Super+R";
    file->AddSeparator();
    file->AddItem("Quit", ask_quit).shortcut = "Super+Q";
    application.SetMenus(menus);

    return application.Run();
}
```

> **Note** There is no Swift version: shortcuts and menu actions are `std::function` handlers. A Swift program would need factory functions for them in the C++ header, see [Your first window](topic:first-window).

## How a key travels

1. The compositor sends a key event to the window with the focus.
2. The focused widget's `OnKey(const KeyEvent&)` runs; a `TextField` takes printable keys. It returns true when it took the key.
3. When no widget took the key, the window's shortcuts run. `AddShortcut(code, modifiers, fn)` fires on the press (repeats are swallowed) when the modifiers are exactly the given ones, Caps Lock aside. Pass an `owner` widget to remove the shortcut when the widget leaves the tree.

A `KeyEvent` has `code`, `action` (`Press`, `Repeat`, `Release`) and `modifiers`. The codes are Linux's: the toolkit names `KeyEscape` (1), `KeyTab` (15), `KeyEnter` (28) and `KeySpace` (57) and nothing else, so an app defines the others itself (Q is 16, R is 19, S is 31). `Modifier` has `Shift` 1, `Control` 2, `Alt` 4, `CapsLock` 8, `Super` 16 and `AltGr` 32; `UI::Mask(Modifier)` makes a mask bit, and `|` combines them. Super is the Command key: shortcuts of a desktop app use Super, as the Code editor does (with Control as an alternative).

> **Warning** The text of a menu item's `shortcut` ("Super+R") is only a label. It does not register anything; add the `AddShortcut` that does the work, as the example does.

## Menus

`MenuBarModel::AddMenu(title)` returns a `MenuModel`; `AddItem(text, action)` returns the item (set `.shortcut`, `.enabled`, `.check` and `.checked` on it), `AddSeparator()` adds a line. Call `application.SetMenus(menus)` once the model is built; it replaces the earlier list and the compositor shows it in the menu bar. There are at most `MenuBarModel::MaxMenus` menus. To change the menus later, build a new model and call `SetMenus` again. `Window::OpenMenu` opens a popup menu in the window.

## Alerts

`window->ShowAlert(title, body, buttons, type)` shows a dialog; each `DialogButton` has a `text`, a `ButtonKind` and an `action` that runs once the dialog is gone. `AlertType` is `None`, `Ok`, `Warning`, `Error` or `Info`. Escape cancels the dialog. `ShowToast` shows a short notice.

## Quit and close

Closing the last window ends `Run` when `SetQuitsWithLastWindow(true)`. `SetQuitRequestedHandler` is asked when the compositor wants the app to quit (Quit in the menu or the Dock, or the session ending): return `false` to keep it running and show a question of your own. Without a handler the app quits.

## Typical errors

- A shortcut that does nothing: the focused widget took the key, or the modifiers are not exactly equal (Shift+Super+R is not Super+R).
- A shortcut fires after its widget is gone: pass the widget as `owner`.
