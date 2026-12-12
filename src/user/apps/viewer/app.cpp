#include "app.h"

#include "user/ui/file_dialog.h"
#include "user/ui/window_host.h"

#include <utility>

namespace FeatherOS::ViewerApp
{

std::unique_ptr<View> Open(UI::Application& application, Source& source, const std::string& path,
                           Loaded loaded)
{
    application.SetQuitsWithLastWindow(true);
    const size_t slash = path.rfind('/');
    const std::string name =
        UI::DisplayFileName(slash == std::string::npos ? path : path.substr(slash + 1));
    const std::string title = loaded.problem == Problem::None
                                  ? TitleFor(name, loaded.surface.Width(), loaded.surface.Height())
                                  : TitleFor(name, loaded.width, loaded.height);
    UI::Window* window = application.OpenWindow(title.c_str(), WindowSize);
    if (window == nullptr)
    {
        return nullptr;
    }
    UI::Window* const opened = window;
    auto view = std::make_unique<View>(
        *window, source,
        [&application, opened](const std::string& text)
        {
            UI::WindowHost* host = application.HostOf(opened);
            if (host != nullptr)
            {
                host->SetTitle(text.c_str());
            }
        },
        [&application, opened] { application.Close(opened); });
    application.SetMenus(view->Menus());
    view->Show(path, std::move(loaded));
    return view;
}

} // namespace FeatherOS::ViewerApp
