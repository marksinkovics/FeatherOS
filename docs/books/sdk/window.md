title: Open a window
lede: Connect to the compositor, open a window, fill it with widgets and run the event loop.
chips: C++, Application, Window, event loop

Every window app has the same skeleton. This guide takes it apart; the example is a window whose label counts seconds.

## The skeleton

```cpp file=ticker/main.cpp
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/controls/label.h"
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
        fprintf(stderr, "ticker: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("ticker"))
    {
        fprintf(stderr, "ticker: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("Ticker", UI::Size{240, 100});
    if (window == nullptr)
    {
        fprintf(stderr, "ticker: cannot open a window\n");
        return 1;
    }

    auto content = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    content->SetRole(UI::Role::Window);
    content->SetLabel("Ticker");
    content->SetPadding({12, 12, 12, 12});
    auto label = std::make_unique<UI::Label>("0 s", UI::TypeRole::Title);
    UI::Label* shown = label.get();
    content->Add(std::move(label));
    window->GetRoot().SetContent(std::move(content));

    int seconds = 0;
    window->AddRepeating(1000, [shown, &seconds] { shown->SetText(std::to_string(++seconds) + " s"); });
    return application.Run();
}
```

> **Note** There is no Swift version of this example. A timer takes a `std::function`, which Swift cannot pass; the bridge header of [Your first window](topic:first-window) would need a `SwiftToolkit::AddTimer` function with a C function pointer, which does not exist. Write the glue in C++ and keep the logic you want in Swift behind a function pointer.

## Step by step

### Connect

`SocketPeer::Connect(name, timeout_ms)` connects to the compositor's socket. A null name means `FEATHER_DISPLAY` or the default one. It retries every 100 ms until `timeout_ms`, so a program started while the compositor is still starting waits for it. On failure `errno` holds the reason.

`Connection::Open(app_id)` sends the handshake and waits for the answer (5000 ms by default). The `app_id` names the program to the desktop.

### Application and window

`Application` is the event loop over a connection. `OpenWindow(title, size)` returns a `Window*`, or null when the window cannot be made or eight windows (`Application::MaxWindows`) are open. The compositor may answer with another size than the one you ask for.

- `SetQuitsWithLastWindow(true)` makes `Run` return when the last window closes. Without it the application waits for a new window, as a document app does after its last document closes.
- Closing a window destroys it. Do not keep a `Window*` past its close; `SetWindowClosedHandler` is called for each closed window just before it is destroyed.
- `SetQuitRequestedHandler(fn)` runs when the desktop asks the app to quit (Quit in the menu or Dock, or the session ending). Return `true` to quit. Return `false` and the app tells the compositor it will not, which also cancels an ending session; ask the user first.
- `Run()` returns 0 when the app quit or the last window closed, and 1 when the connection ended.

### The widget tree

A window has a `Root`; `GetRoot().SetContent(std::unique_ptr<Widget>)` sets its single content widget, usually a `Box` (see [Layout: Box, spacing, padding](topic:layout)). The parent owns its children: `Add` takes a `unique_ptr` and the tree frees everything with the window. Keep a raw pointer if you need to change a widget later, as `shown` does above.

Give the content `SetRole(UI::Role::Window)` and a label, as every sample does.

### Timers, ticks and other descriptors

- `Window::AddTimer(delay_ms, fn)` runs once; `Window::AddRepeating(interval_ms, fn)` repeats until `CancelTimer(id)` or until the owner widget (an optional third argument) leaves the tree.
- `Application::SetTick(interval_ms, fn)` runs between events at least that often, also while no window is open.
- `Application::Watch(fd, interest, handler)` serves one more descriptor, for example a pipe to a child process, in the same loop. One at a time. The handler must take what it can and stop watching what it cannot use.

All callbacks run on the one thread of the loop. Do not block in one: the window does not redraw until it returns.

## Running a program you built

A program you build runs by its path from a terminal or from Code's Run button. It opens a window but has no `.app` file in `/system/apps`, which is where the desktop reads its apps from. Installing a built app without rebuilding the system image is designed (`docs/plans/h1-installable-apps.md`) but not built.

## Typical errors

- `Run` returns at once and the program exits: no window was opened or `OpenWindow` returned null; the sample checks for it.
- The window is blank: `SetContent` was never called.
- The window does not close the program: the application waits for new windows unless `SetQuitsWithLastWindow(true)`.
- A crash on a stale `Window*`: it was used after the window closed.
