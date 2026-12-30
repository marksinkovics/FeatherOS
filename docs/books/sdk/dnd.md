title: Clipboard and drag and drop
lede: Text fields already copy, paste and take dropped text; a widget of your own overrides four methods to be a source or a target.
chips: Clipboard, DragContent, OnDragOver, OnDrop

The desktop has one clipboard and one drag at a time, both brokered by the compositor. The toolkit's `TextField` and `TextArea` use them with no code from you: Super+C, Super+X and Super+V (Control works too) and dragging selected text. This page is for the rest. These classes are C++ only ([Swift on FeatherOS](topic:swift)).

## The clipboard

```cpp file=clip/main.cpp
#include "user/ui/clipboard.h"

#include <functional>
#include <string>

void CopyText(const std::string& text)
{
    FeatherOS::UI::Clipboard::Set(text);
}

void PasteInto(const void* owner, std::function<void(const std::string&)> use)
{
    if (auto now = FeatherOS::UI::Clipboard::Ask(owner, use))
        use(*now);
}
```

> **Note** No Swift version exists: `Clipboard::Ask` takes a `std::function`, which Swift cannot create.

- **`Clipboard::Set(text)`** stores UTF-8 text and sends it to the compositor. Text over 64 KiB (`RemoteLimit`) stays in your process and other apps do not see it.
- **`Clipboard::Ask(owner, done)`** returns the text at once when it has it; otherwise it asks the compositor, returns an empty optional and calls `done` later, on the application's thread. Pass `this` or the window as `owner`, and call `Clipboard::Cancel(owner)` before the owner goes away. One ask is open at a time.
- **`Clipboard::Get()`**, `Empty()` and `Clear()` read this process's own copy. A program that is not a desktop app (a test) has one clipboard of its own per process.
- **Files:** `SetFiles(entries)` puts a file list on the clipboard; a consumer of text sees its paths. Only a trusted, unconfined program may send or receive a file list.

## A drag source and a drop target

A widget starts a drag by returning content from `DragContent`, and takes a drop by overriding `OnDragOver` and `OnDrop`. The toolkit starts the drag after the pointer moves 4 design pixels with the button held, if the widget took the press (`OnPointer` returned true).

```cpp file=dragdrop/main.cpp
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/wire/messages.h"
#include "user/ui/application.h"
#include "user/ui/controls/label.h"
#include "user/ui/drag.h"
#include "user/ui/event.h"
#include "user/ui/layout.h"
#include "user/ui/window.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <optional>
#include <string>

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;

namespace
{

class Source final : public UI::Label
{
public:
    Source() : UI::Label("Drag these words")
    {
    }

    bool OnPointer(const UI::PointerEvent& event) override
    {
        return event.kind == UI::PointerKind::Press;
    }

    std::optional<UI::DragData> DragContent(UI::Point) override
    {
        UI::DragData data;
        data.kind = D::Wire::ClipboardKind::Text;
        data.actions = D::Wire::DragCopy;
        data.bytes = "dragged words";
        return data;
    }
};

class Target final : public UI::Label
{
public:
    Target() : UI::Label("Drop here")
    {
    }

    uint32_t OnDragOver(const UI::DragInfo& info, UI::Point) override
    {
        return info.kind == D::Wire::ClipboardKind::Text ? D::Wire::DragCopy : 0;
    }

    bool OnDrop(const UI::DropData& data, UI::Point, uint32_t) override
    {
        if (data.kind != D::Wire::ClipboardKind::Text)
            return false;
        SetText("Dropped: " + data.text);
        return true;
    }
};

} // namespace

int main()
{
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, 2000))
    {
        fprintf(stderr, "dragdrop: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("dragdrop"))
        return 1;
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("Drag and drop", UI::Size{320, 140});
    if (window == nullptr)
        return 1;

    auto content = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    content->SetRole(UI::Role::Window);
    content->SetLabel("Drag and drop");
    content->SetSpacing(24);
    content->SetPadding({16, 16, 16, 16});
    content->Add(std::make_unique<Source>());
    content->Add(std::make_unique<Target>());
    window->GetRoot().SetContent(std::move(content));
    return application.Run();
}
```

> **Note** No Swift version exists: a drag source or target is a C++ subclass of `Widget` with virtual methods, which Swift cannot override.

- **`DragContent(position)`** is asked once per press. Return `std::nullopt` for no drag. `DragData` has a `kind` (`Text` or `Files`), `actions` (`DragCopy`, `DragMove`) and the `bytes`: UTF-8 text, or a file list from `UI::EncodeFileList`.
- **`OnDragOver(info, position)`** is asked on every motion over the widget. It returns the action it would take (`DragCopy` or `DragMove`) or 0 to refuse; the answer shapes the cursor. When the drag leaves, ends, or drops, `OnDragLeave()` runs.
- **`OnDrop(data, position, action)`** gets a `DropData`: `text` for a text drop, `files` for a file list, `granted` for a confined app. Return true when you took it.
- A drag lasts only while the user holds the button; Escape cancels it. The source learns nothing of the outcome beyond the end of the drag, so the target does the copy or the move itself.
- Drags start from the left button, in your own window's widgets; popups are neither source nor target. A program has one drag of its own at a time.

## Files and trust

A drop of files names paths, so the toolkit applies rules from the security design:

- **Check each file before acting:** call `UI::FileStillThere(entry)` for every `FileListEntry` in `DropData::files`. It compares the volume and node of the path with what the source meant, and does not follow links. Act on none that fail.
- **Confined apps** (an entry with a view, see [Rights and sandboxing](topic:rights)) get no paths. Call `window->SetDropTypes({"txt", "md"})` with the extensions you accept; a drop of one file of those types arrives in `DropData::granted` as a read-only descriptor and the file's last name.
- **Restricted sources:** a drag from a confined or untrusted program carries text only. `DropData::restricted` is set; treat the text as untrusted, as you would a paste.
- **A restricted app** cannot start a file drag or put files on the clipboard.

## Typical errors

- Nothing happens when you drag: the widget did not take the press. Return true from `OnPointer` for a press on a source.
- The target never lights up: `OnDragOver` returned 0. Compare `info.kind` with the kind you accept.
- A dropped path cannot be opened: the file moved after the drag began. `FileStillThere` reports it; tell the user.
- Pasted text arrives late: `Clipboard::Ask` answers through its callback when the compositor is asked; do not wait for it in a loop.
- A confined app got no file: it did not call `SetDropTypes`, or the file's extension is not in the list, or more than one file was dropped.
