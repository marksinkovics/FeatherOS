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
