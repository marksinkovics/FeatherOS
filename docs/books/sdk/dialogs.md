title: File dialogs and alerts
lede: A window opens file dialogs, alerts and confirmations as layers over itself; the callbacks run later, on the window's thread.
chips: ShowOpenDialog, ShowSaveDialog, Document, ShowAlert, ShowDialog

Every dialog call on `UI::Window` returns at once. The dialog is a layer over the window that takes the pointer and traps the focus; its callback runs when the user chooses. One dialog is open at a time and the others wait in order. These classes are C++ only ([Swift on FeatherOS](topic:swift)).

## Open, save and confirm

```cpp file=dialogs/main.cpp
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/document.h"
#include "user/ui/file_dialog.h"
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
        fprintf(stderr, "dialogs: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("dialogs"))
        return 1;
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("Dialogs", UI::Size{360, 160});
    if (window == nullptr)
        return 1;

    auto content = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    content->SetRole(UI::Role::Window);
    content->SetLabel("Dialogs");
    content->SetSpacing(8);
    content->SetPadding({12, 12, 12, 12});
    auto status = std::make_unique<UI::Label>("Nothing chosen yet");
    UI::Label* shown = status.get();
    content->Add(std::move(status));

    auto open = std::make_unique<UI::PushButton>("Open...", UI::ButtonKind::Primary);
    open->SetOnActivated(
        [window, shown]
        {
            UI::FileDialogOptions options;
            options.title = "Open a text file";
            options.extensions = {".txt", ".md"};
            window->ShowOpenDialog(
                options,
                [window, shown](std::unique_ptr<UI::Document> document)
                {
                    if (document == nullptr)
                        return;
                    std::string bytes;
                    if (document->Read(&bytes) != UI::Document::Error::None)
                    {
                        window->ShowAlert("Cannot read the file", "It may be too large or busy.",
                                          {{"OK", UI::ButtonKind::Primary, {}}},
                                          UI::AlertType::Error);
                        return;
                    }
                    shown->SetText(std::string(document->Name().Bytes()) + ": " +
                                   std::to_string(bytes.size()) + " bytes");
                });
        });
    content->Add(std::move(open));

    auto save = std::make_unique<UI::PushButton>("Save as...");
    save->SetOnActivated(
        [window, shown]
        {
            UI::FileDialogOptions options;
            options.title = "Save the greeting";
            options.name = "greeting.txt";
            window->ShowSaveDialog(
                options,
                [shown](std::unique_ptr<UI::Document> document)
                {
                    if (document == nullptr)
                        return;
                    const bool saved = document->Save("hello\n") == UI::Document::Error::None;
                    shown->SetText(saved ? "Saved " + std::string(document->Name().Bytes())
                                         : "The save failed");
                });
        });
    content->Add(std::move(save));

    auto quit = std::make_unique<UI::PushButton>("Quit", UI::ButtonKind::Destructive);
    quit->SetOnActivated(
        [window]
        {
            window->ShowDialog("Quit?", "Nothing is saved.",
                               {{"Cancel", UI::ButtonKind::Default, {}},
                                {"Quit", UI::ButtonKind::Destructive, [window] { window->Quit(); }}});
        });
    content->Add(std::move(quit));

    window->GetRoot().SetContent(std::move(content));
    return application.Run();
}
```

> **Note** No Swift version exists: the callbacks are `std::function` objects and the dialogs return `std::unique_ptr<Document>`, which Swift cannot create or receive. See [Your first window](topic:first-window) for the factory-header route.

## The calls

- **`ShowOpenDialog(options, done)`** and **`ShowSaveDialog(options, done)`**: `done` gets a `std::unique_ptr<UI::Document>`, null when the user cancels. `FileDialogOptions` has `title`, `name` (a save's starting file name), `extensions` (a display filter such as `".txt"`, not a security check), `folder` (the start folder; empty means the last place used by this process, else the home folder) and `home`.
- **`ShowFolderDialog(options, done)`**: `done` gets the folder's path, empty for Cancel. It lists folders only and never goes through the portal, so a confined app always gets an empty answer.
- **`ShowAlert(title, body, buttons, type)`**: for a message the user must acknowledge. The first button is primary, Escape does nothing. `AlertType` is `None`, `Ok`, `Warning`, `Error` or `Info` and picks the icon.
- **`ShowDialog(title, body, buttons, on_cancel)`**: a question. Escape closes it and runs `on_cancel`. A `DialogButton` is `{text, ButtonKind, action}`; the action runs after the dialog has gone, and may open another dialog. `ButtonKind` is `Default`, `Primary`, `Quiet` or `Destructive`.
- **`ShowToast(glyph, title, body)`**: a short message in the top right corner that fades by itself, at most four at once.
- **`DialogOpen()`** says whether one is showing. An empty button list becomes a single OK.

## The Document

A `Document` is the file the user chose. It has no path: `Name()` is the display name, `Read(&bytes)` returns the contents (up to 4 MiB; `TooLarge` above), and `Save(bytes)` writes them. A save writes a temporary file next to the target and renames it over the old one, so a failure leaves the old file whole, and keeps its permission bits (a new file gets 0644). `Read` and `Save` return `Document::Error` (`None`, `NotFound`, `NotPermitted`, `NotAFile`, `TooLarge`, `NoSpace`, `ReadOnly`, `Busy`, `Damaged`, `Failed`); `Busy` means another program has the file open, so try again later. `IsNew()` is true for a file that a save dialog named and nothing has written yet, and `ReadOnly()` for one that can only be read, after which an app offers Save As.

## Unconfined and confined apps

An ordinary app's dialogs list the real file system inside its own window. An app whose entry has a view (a confined app, see [Rights and sandboxing](topic:rights)) cannot name most of the tree; its open and save dialogs are drawn by the system's portal in a separate window, and the app receives only the file the user chose, without a path. Write the app the same way for both: use the `Document`, never build a path from its name.

## Typical errors

- A crash in the callback: Cancel gives a null `Document`. Check for `nullptr` first.
- `Document::Error::TooLarge`: a file over 4 MiB cannot be read whole. Open it with `fopen` only if the app is unconfined and has a path of its own.
- `Document::Error::Busy`: another program writes the file; retry after a moment.
- The extension filter hides files: it is only a filter. Offer "All files" by leaving `extensions` empty.
- A confined app gets an empty folder answer: use an open or a save dialog instead.
