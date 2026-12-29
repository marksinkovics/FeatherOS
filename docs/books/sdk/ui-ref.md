title: UI toolkit classes
lede: The toolkit is C++ in src/user/ui/. This page says which header declares what.
chips: Application, Window, Widget, controls, headers

All headers are under `src/user/ui/`; include them as `"user/ui/<name>.h"`. The comments in the headers are the reference; `docs/design/desktop-map.md` says what each source file is, and `docs/development/gui.md` covers the toolkit's design and the host UI tests.

## Application and windows

- `application.h`: `Application` (connection, `OpenWindow`, `Run`, `SetMenus`, `Watch`, `SetQuitRequestedHandler`, `SetDocumentHandler`).
- `window.h`: `Window` (`GetRoot().SetContent`, timers, `AddShortcut`, dialogs, alerts, toasts, `OpenMenu`, `SetDropTypes`, `Quit`).
- `root.h`: the root of a window's tree.
- The connection is in `src/user/desktop/client/`: `socket_peer.h` (`SocketPeer::Connect`) and `connection.h` (`Connection::Open`).

## Widgets and layout

- `widget.h`: `Widget` (`Add`, `SetLayout`, `SetVisible`, `SetRole`, `SetLabel`, `OnKey`, drag virtuals), `LayoutParams`, `Align`.
- `layout.h`: `Box`, `Flow`, `GridLayout`.
- `geometry.h`: `Point`, `Size`, `Rectangle`, `Insets`.
- `tokens.h`, `scale.h`, `fonts.h`: colors, `TypeRole`, `Tone`, scale and fonts.

## Controls (`controls/`)

- `label.h`, `button.h`, `list_view.h`, `table_view.h`, `text_field.h`, `text_area.h`, `toggle.h` (`CheckBox`, `RadioButton`, `RadioGroup`, `Switch`), `combo_box.h`, `slider.h`, `progress.h`, `scroll_view.h`, `tab_view.h`, `segmented.h`, `toolbar.h`, `panel.h`, `code_view.h`.

## Events, menus, dialogs, data

- `event.h`: `KeyEvent`, `PointerEvent`, `Modifier`.
- `menu.h`, `menu_bar_model.h`: `MenuModel`, `MenuBarModel`.
- `dialog.h`: `DialogButton`, `AlertType`.
- `file_dialog.h`, `document.h`: open and save dialogs and `Document`.
- `clipboard.h`, `drag.h`: the clipboard and drag and drop.
- `timer.h`, `animation.h`, `toast.h`, `tooltip.h`.

> **Note** There is no generated API reference and no Swift wrapper: Swift reaches a small part of the toolkit through the factory header of the window sample ([Your first window](topic:first-window)).
