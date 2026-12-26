#include "user/apps/code/view.h"
#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/editor/system_debug_backend.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/document.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;
namespace Code = FeatherOS::CodeApp;

constexpr char Usage[] = "usage: code [FILE|FOLDER]...\n";
constexpr char Help[] =
    "usage: code [FILE|FOLDER]...\n"
    "A code editor in a window of the compositor: tabs, line numbers, syntax colours, find and\n"
    "replace (Super+F), go to line (Super+L), a folder list at the left and the last session\n"
    "back from ~/.config/code/session. A folder argument sets the folder list; files open as "
    "tabs.\n"
    "Files that are not UTF-8, have NUL bytes or are larger than 4 MiB are not opened.\n";

constexpr int ConnectTimeoutMs = 2000;

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    std::vector<std::string> paths;
    for (int index = 1; index < argc; ++index)
    {
        if (argv[index][0] == '-')
        {
            fputs(Usage, stderr);
            return 1;
        }
        paths.emplace_back(argv[index]);
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "code: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("code"))
    {
        fprintf(stderr, "code: the compositor did not answer\n");
        return 1;
    }
    std::vector<std::unique_ptr<UI::Document>> launched = UI::LaunchDocuments();

    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("Code", Code::WindowSize);
    if (window == nullptr)
    {
        fprintf(stderr, "code: cannot open a window\n");
        return 1;
    }
    auto view = std::make_unique<Code::View>(
        *window, [&application, window] { application.Close(window); },
        [&application, window](const std::string& title)
        {
            if (UI::WindowHost* host = application.HostOf(window))
            {
                host->SetTitle(title.c_str());
            }
        });
    view->SetDebugBackend(
        [](const std::vector<std::string>& argv, const std::string& folder)
        { return std::make_unique<FeatherOS::Editor::SystemDebugBackend>(argv, folder); });
    window->SetCloseHandler([&view] { view->RequestClose(); });
    application.SetMenus(view->Menus());
    window->SetOnKeyboardGained([&application, &view] { application.SetMenus(view->Menus()); });
    application.SetQuitRequestedHandler([&view] { return view->OnQuitRequested(); });
    application.SetDocumentHandler(
        [&view](std::string_view, std::unique_ptr<UI::Document> from)
        {
            if (from != nullptr)
            {
                view->Adopt(std::move(from));
            }
        });
    view->Start(paths, paths.empty() && launched.empty() ? Code::DefaultSessionFile() : "");
    for (std::unique_ptr<UI::Document>& document : launched)
    {
        view->Adopt(std::move(document));
    }
    launched.clear();
    return application.Run();
}
