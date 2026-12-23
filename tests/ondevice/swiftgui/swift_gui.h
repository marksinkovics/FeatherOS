#ifndef FEATHEROS_ONDEVICE_SWIFT_GUI_H
#define FEATHEROS_ONDEVICE_SWIFT_GUI_H

#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/layout.h"
#include "user/ui/window.h"

#include <memory>
#include <string>

// The toolkit's window, label and button behind plain functions, so that the Swift program is the
// application logic and the C++ toolkit does the drawing.
namespace GuiShim
{

using Callback = const char* (*)(int clicks);

inline int Run(const char* name, const char* first, Callback callback)
{
    namespace D = FeatherOS::Desktop;
    namespace UI = FeatherOS::UI;
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, 2000))
    {
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open(name))
    {
        return 1;
    }
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow(name, UI::Size{240, 120});
    if (window == nullptr)
    {
        return 1;
    }
    auto content = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    content->SetRole(UI::Role::Window);
    content->SetLabel(name);
    content->SetSpacing(8);
    content->SetPadding({12, 12, 12, 12});
    auto label = std::make_unique<UI::Label>(first);
    UI::Label* shown = label.get();
    content->Add(std::move(label));
    auto button = std::make_unique<UI::PushButton>("Click", UI::ButtonKind::Primary);
    int clicks = 0;
    button->SetOnActivated([shown, &clicks, callback] { shown->SetText(callback(++clicks)); });
    content->Add(std::move(button));
    window->GetRoot().SetContent(std::move(content));
    return application.Run();
}

} // namespace GuiShim

#endif
