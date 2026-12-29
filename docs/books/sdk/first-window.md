title: Your first window
lede: A window with a label and a button, written against the C++ toolkit and, with a small bridge header, from Swift.
chips: C++, Swift, window, toolkit

A window app is an ordinary program that connects to the compositor, opens a window and runs an event loop. The toolkit that does the drawing, layout and input is C++ (`src/user/ui/`); there is no native Swift toolkit. The Swift version calls the C++ classes through Swift's C++ interoperability.

## What you need

- The development stick of [Your first console app](topic:first-console), with `hello-ui-cpp` and `hello-ui-swift` in `/opt/work`.
- The toolkit headers in `/opt/include/user` and the library `/opt/lib/libfeatheros_user.a`. The stick carries both.
- A desktop session to run the result. From a text console the program exits with a message (`cannot connect to the compositor`).

## The program

The window holds a label and a button; each click changes the label to `Clicked N times`. The same program in both languages:

```swift file=hello-ui-swift/main.swift
import Cxx
import CxxStdlib
import Toolkit

final class Counter {
    var clicks = 0
    let label: FeatherOS.UI.Label

    init(label: FeatherOS.UI.Label) { self.label = label }

    func clicked() {
        clicks += 1
        SwiftToolkit.SetText(label, "Clicked \(clicks) times")
    }
}

let name = "hello-ui-swift"
let peer = SwiftToolkit.NewPeer()!
guard peer.Connect(nil, 2000) else {
    print("hello-ui-swift: no compositor")
    exit(1)
}
let connection = SwiftToolkit.NewConnection(peer)!
guard connection.Open(name) else {
    print("hello-ui-swift: the connection did not open")
    exit(1)
}
let application = SwiftToolkit.NewApplication(connection)!
application.SetQuitsWithLastWindow(true)
guard let window = application.OpenWindow(name, FeatherOS.UI.Size(width: 260, height: 120)) else {
    print("hello-ui-swift: the window did not open")
    exit(1)
}
let column = SwiftToolkit.NewColumn(window, name)!
let counter = Counter(label: SwiftToolkit.AddLabel(column, "Hello from FeatherOS Swift")!)
_ = SwiftToolkit.AddButton(column, "Click", { context in
    Unmanaged<Counter>.fromOpaque(context!).takeUnretainedValue().clicked()
}, Unmanaged.passUnretained(counter).toOpaque())
exit(application.Run())
```

```cpp file=hello-ui-cpp/main.cpp
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/controls/button.h"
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
        fprintf(stderr, "hello-ui-cpp: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("hello-ui-cpp"))
    {
        fprintf(stderr, "hello-ui-cpp: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("hello-ui-cpp", UI::Size{260, 120});
    if (window == nullptr)
    {
        fprintf(stderr, "hello-ui-cpp: cannot open a window\n");
        return 1;
    }

    auto content = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    content->SetRole(UI::Role::Window);
    content->SetLabel("hello-ui-cpp");
    content->SetSpacing(8);
    content->SetPadding({12, 12, 12, 12});
    auto label = std::make_unique<UI::Label>("Hello from FeatherOS C++");
    UI::Label* shown = label.get();
    content->Add(std::move(label));
    auto button = std::make_unique<UI::PushButton>("Click", UI::ButtonKind::Primary);
    int clicks = 0;
    button->SetOnActivated(
        [shown, &clicks] { shown->SetText("Clicked " + std::to_string(++clicks) + " times"); });
    content->Add(std::move(button));
    window->GetRoot().SetContent(std::move(content));
    return application.Run();
}
```

{{sample hello-ui-cpp}}
{{sample hello-ui-swift}}

The steps are the same in both:

1. Connect a `SocketPeer` to the compositor (`Connect(nullptr, 2000)`: the default socket, 2000 ms).
2. Open a `Connection` on it and give the program a name.
3. Make an `Application` over the connection. `SetQuitsWithLastWindow(true)` ends the program when its last window closes.
4. `OpenWindow(title, size)` returns a `Window*` (null when the compositor refuses it).
5. Build a tree of widgets and hand it to the window with `GetRoot().SetContent(...)`.
6. `Run()` handles events until the application quits.

See [Open a window](topic:window) for each step in detail.

## Build and run

```shell
cd /opt/work/hello-ui-cpp
make
./build/hello
```

The sample's Makefile runs `c++ -g -O0 -DARCH_x86_64 -fno-exceptions -fno-rtti main.cpp /opt/lib/libfeatheros_user.a -o build/hello`. The compile takes minutes under QEMU; at `-O1` a 57-line toolkit app peaks at about 30,400 pages compiling and 27,900 linking (`docs/limits.md`).

In Code, open `/opt/work/hello-ui-cpp/main.cpp` and press Run (Super+R). The window opens on the desktop.

## From Swift

```shell
cd /opt/work/hello-ui-swift
make
./build/hello
```

> **Warning** The Swift window app compiles in several minutes and peaks at about 67,300 pages (263 MiB) compiling and 70,900 pages (277 MiB) linking on x86-64. `swiftc` cannot do C++ interoperability yet, so the sample's Makefile calls `swift-frontend @compile.rsp` and `ld.lld @link.rsp` itself; both response files name the x86-64 target and every library path.

Swift cannot construct the toolkit's C++ classes as references, move a `std::unique_ptr` or pass a `std::function`. The sample therefore carries a small C++ header, `toolkit.h`, with inline factory functions in the namespace `SwiftToolkit` (`NewPeer`, `NewConnection`, `NewApplication`, `NewColumn`, `AddLabel`, `AddButton`, `SetText`), and a module map that makes it the Swift module `Toolkit`:

```text file=hello-ui-swift/module.modulemap
module Toolkit {
    header "toolkit.h"
    requires cplusplus
    export *
}
```

`Toolkit.apinotes` marks `Application`, `Window`, `Widget`, `Peer`, `SocketPeer` and `Connection` as reference types that Swift never retains or releases (`SwiftImportAs: reference`, immortal), since the sample creates them with `new` and never frees them. Copy `toolkit.h`, `module.modulemap`, `Toolkit.apinotes`, `compile.rsp` and `link.rsp` from the sample into a new project and extend `toolkit.h` for the widgets you need.

> **Note** There is no native Swift wrapper for the toolkit. A button's action is a C function pointer plus a context pointer (`Unmanaged` in the sample), not a Swift closure that captures. See [Swift on FeatherOS: what works](topic:swift).

## Typical errors

- `cannot connect to the compositor`: the program was started outside the desktop session, for example from a text console.
- `the compositor did not answer`: the connection opened but the handshake failed; check that the desktop is running.
- `cannot open ... Out of memory` from `ld.lld`: the link ran under too small a page limit. The `/opt/dev` launcher gives `ld.lld` 98,304 pages; a hand-run command needs `withpages` (see [Memory, page limits, files](topic:limits)).
