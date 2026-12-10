#include "app.h"

#include "user/ui/window_host.h"

#include <stdint.h>

namespace FeatherOS::CalcApp
{

std::unique_ptr<View> Open(UI::Application& application)
{
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("Calculator", WindowSize);
    if (window == nullptr)
    {
        return nullptr;
    }
    UI::WindowHost* host = application.HostOf(window);
    if (host != nullptr)
    {
        const auto width = static_cast<uint32_t>(UI::ScalePx(WindowSize.width, host->Scale()));
        const auto height = static_cast<uint32_t>(UI::ScalePx(WindowSize.height, host->Scale()));
        host->GetWindow().SetSizeLimits(width, height, width, height);
    }
    auto view =
        std::make_unique<View>(*window, [&application, window] { application.Close(window); });
    application.SetMenus(view->Menus());
    return view;
}

} // namespace FeatherOS::CalcApp
