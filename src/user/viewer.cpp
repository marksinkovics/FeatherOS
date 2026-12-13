#include "user/apps/viewer/app.h"
#include "user/apps/viewer/host_source.h"
#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/window.h"
#include "user/ui/document.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;
namespace V = FeatherOS::ViewerApp;

constexpr char Usage[] = "usage: viewer FILE\n";
constexpr char Help[] =
    "usage: viewer FILE\n"
    "Shows one PNG or BMP picture in a window of the compositor. A program that starts it with a\n"
    "document (the desktop's launcher, Files) hands it over; FILE does the same from a shell.\n"
    "The picture fits the window; + and - zoom, 0 is actual size, F fits again, the wheel zooms\n"
    "about the pointer and a drag moves the picture. The arrow keys and Page Up and Page Down\n"
    "show the next or previous picture of the folder; Escape closes. A file larger than 16 MiB,\n"
    "or a picture too large to show, is named in one line instead. One process is one window.\n";

constexpr int ConnectTimeoutMs = 2000;

std::string Absolute(const std::string& path)
{
    char folder[4096];
    if (!path.empty() && path[0] != '/' && getcwd(folder, sizeof(folder)) != nullptr)
    {
        return std::string(folder) + "/" + path;
    }
    return path;
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    if (argc > 2)
    {
        fputs(Usage, stderr);
        return 1;
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "viewer: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("viewer"))
    {
        fprintf(stderr, "viewer: the compositor did not answer\n");
        return 1;
    }
    std::vector<std::unique_ptr<UI::Document>> launched =
        UI::LaunchDocuments(FeatherOS::Image::Limits{}.max_input_bytes);
    std::string path;
    V::HostSource source;
    // The bytes are read, decoded and freed here, before the window's buffers are made.
    V::Loaded loaded;
    if (!launched.empty())
    {
        loaded = V::LoadDocument(*launched.front());
        UI::RawPath::Of(*launched.front(), &path);
        if (path.empty())
        {
            path = std::string(launched.front()->Name().Bytes());
        }
    }
    else if (argc == 2)
    {
        path = Absolute(argv[1]);
        loaded = source.Load(path);
    }
    else
    {
        fputs(Usage, stderr);
        return 1;
    }
    launched.clear();

    UI::Application application(connection);
    struct Sheet
    {
        UI::Window* window;
        std::unique_ptr<V::View> view;
    };
    std::vector<Sheet> sheets;
    const auto open = [&application, &source, &sheets](const std::string& file, V::Loaded content)
    {
        std::unique_ptr<V::View> view = V::Open(application, source, file, std::move(content));
        if (view == nullptr)
        {
            return false;
        }
        UI::Window* const window = application.WindowAt(application.WindowCount() - 1);
        V::View* const shown = view.get();
        window->SetOnKeyboardGained([&application, shown]
                                    { application.SetMenus(shown->Menus()); });
        sheets.push_back({window, std::move(view)});
        return true;
    };
    application.SetWindowClosedHandler(
        [&application, &sheets](UI::Window* closed)
        {
            std::erase_if(sheets, [closed](const Sheet& sheet) { return sheet.window == closed; });
            if (!sheets.empty())
            {
                application.SetMenus(sheets.back().view->Menus());
            }
        });
    // Viewer is not confined, so a delivery is a path.
    application.SetDocumentHandler(
        [&source, &open](std::string_view file, std::unique_ptr<UI::Document>)
        {
            if (!file.empty())
            {
                const std::string name(file);
                open(name, source.Load(name));
            }
        });
    if (!open(path, std::move(loaded)))
    {
        fprintf(stderr, "viewer: cannot open a window\n");
        return 1;
    }
    return application.Run();
}
