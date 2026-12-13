#include "user/apps/notes/view.h"
#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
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
namespace Notes = FeatherOS::NotesApp;

constexpr char Usage[] = "usage: notes [FILE]\n";
constexpr char Help[] =
    "usage: notes [FILE]\n"
    "Edits one plain-text file in a window of the compositor. A program that starts it with a\n"
    "document (the desktop's launcher, Files) hands it over; FILE does the same from a shell.\n"
    "Open, Save, Save As and New are in the File menu and the head; closing a window with\n"
    "changes asks Save, Don't Save or Cancel. Files that are not UTF-8 without tabs and\n"
    "control characters, or whose line ends are mixed, open read-only; a file larger than\n"
    "256 KiB or with NUL bytes is not opened. A document launched while Notes runs opens in a\n"
    "new window of it.\n";

constexpr int ConnectTimeoutMs = 2000;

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
        fprintf(stderr, "notes: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("notes"))
    {
        fprintf(stderr, "notes: the compositor did not answer\n");
        return 1;
    }
    // After Connect, which passes the gate that carries the documents.
    std::vector<std::unique_ptr<UI::Document>> launched = UI::LaunchDocuments();
    std::unique_ptr<UI::Document> document;
    if (!launched.empty())
    {
        document = std::move(launched.front());
    }
    else if (argc == 2)
    {
        std::string path = argv[1];
        char folder[4096];
        if (path[0] != '/' && getcwd(folder, sizeof(folder)) != nullptr)
        {
            path = std::string(folder) + "/" + path;
        }
        document = UI::DocumentFactory::FromPath(path, false);
    }
    launched.clear();

    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    struct Sheet
    {
        UI::Window* window;
        std::unique_ptr<Notes::View> view;
    };
    std::vector<Sheet> sheets;
    const auto open = [&application, &sheets](std::unique_ptr<UI::Document> from)
    {
        UI::Window* window = application.OpenWindow("Notes", Notes::WindowSize);
        if (window == nullptr)
        {
            return false;
        }
        auto made = std::make_unique<Notes::View>(*window, [&application, window]
                                                  { application.Close(window); });
        Notes::View* view = made.get();
        window->SetCloseHandler([view] { view->RequestClose(); });
        window->SetOnKeyboardGained([&application, view] { application.SetMenus(view->Menus()); });
        application.SetMenus(view->Menus());
        sheets.push_back({window, std::move(made)});
        view->Start(std::move(from));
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
    application.SetQuitRequestedHandler(
        [&sheets]
        {
            for (const Sheet& sheet : sheets)
            {
                if (!sheet.view->OnQuitRequested())
                {
                    return false;
                }
            }
            return true;
        });
    application.SetDocumentHandler(
        [&open](std::string_view, std::unique_ptr<UI::Document> from)
        {
            if (from != nullptr)
            {
                open(std::move(from));
            }
        });
    if (!open(std::move(document)))
    {
        fprintf(stderr, "notes: cannot open a window\n");
        return 1;
    }
    return application.Run();
}
