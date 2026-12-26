#ifndef FEATHEROS_ONDEVICE_SWIFT_TOOLKIT_H
#define FEATHEROS_ONDEVICE_SWIFT_TOOLKIT_H

#include "user/ui/popup_surface.h"

#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/layout.h"
#include "user/ui/window.h"

#include <memory>

// Swift cannot construct a C++ class it imports as a reference, move a unique_ptr or pass a
// std::function, so these inline functions are the whole bridge: everything else is the toolkit's
// own classes, called from Swift.
namespace SwiftToolkit
{

using Activated = void (*)(void* context);

inline FeatherOS::Desktop::SocketPeer* NewPeer()
{
    return new FeatherOS::Desktop::SocketPeer;
}

inline FeatherOS::Desktop::Connection* NewConnection(FeatherOS::Desktop::SocketPeer* peer)
{
    return new FeatherOS::Desktop::Connection(peer);
}

inline FeatherOS::UI::Application* NewApplication(FeatherOS::Desktop::Connection* connection)
{
    return new FeatherOS::UI::Application(*connection);
}

inline FeatherOS::UI::Widget* NewColumn(FeatherOS::UI::Window* window, const char* title)
{
    auto content = std::make_unique<FeatherOS::UI::Box>(FeatherOS::UI::Box::Direction::Column);
    content->SetRole(FeatherOS::UI::Role::Window);
    content->SetLabel(title);
    content->SetSpacing(8);
    content->SetPadding({12, 12, 12, 12});
    FeatherOS::UI::Widget* raw = content.get();
    window->GetRoot().SetContent(std::move(content));
    return raw;
}

inline FeatherOS::UI::Label* AddLabel(FeatherOS::UI::Widget* column, const char* text)
{
    auto label = std::make_unique<FeatherOS::UI::Label>(text);
    FeatherOS::UI::Label* raw = label.get();
    static_cast<FeatherOS::UI::Box*>(column)->Add(std::move(label));
    return raw;
}

inline FeatherOS::UI::PushButton* AddButton(FeatherOS::UI::Widget* column, const char* text,
                                            Activated activated, void* context)
{
    auto button =
        std::make_unique<FeatherOS::UI::PushButton>(text, FeatherOS::UI::ButtonKind::Primary);
    FeatherOS::UI::PushButton* raw = button.get();
    button->SetOnActivated([activated, context] { activated(context); });
    static_cast<FeatherOS::UI::Box*>(column)->Add(std::move(button));
    return raw;
}

inline void SetText(FeatherOS::UI::Label* label, const char* text)
{
    label->SetText(text);
}

} // namespace SwiftToolkit

#endif
