#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/portal/server.h"
#include "user/desktop/session/directory_source.h"
#include "user/desktop/session/registry.h"
#include "user/desktop/session/session_client.h"
#include "user/ui/application.h"
#include "user/ui/file_dialog.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace
{

namespace D = FeatherOS::Desktop;
namespace P = FeatherOS::Desktop::Portal;
namespace UI = FeatherOS::UI;

constexpr char Usage[] = "usage: portal [--apps DIR]\n";
constexpr char Help[] =
    "usage: portal [--apps DIR]\n"
    "The file portal of a session (docs/design/security-S8.md): started by desktop as the\n"
    "session's user, it binds feather-user-portal-<uid> and shows the Open and Save dialogs for\n"
    "the confined apps of that user, which never name a path. What the user picks is handed over\n"
    "as a descriptor, opened without following a link; a save goes where the user chose.\n"
    "It also asks the user whether an app may have Full Disk Access (folder-grants.md D8), naming\n"
    "the app from the .app files in DIR (default /system/apps).\n";

constexpr int ConnectTimeoutMs = 2000;
constexpr uint32_t TickMs = 20;
constexpr UI::Size DialogWindow = {660, 560};
constexpr UI::Size NoticeWindow = {440, 240};
constexpr UI::Size AccessWindow = {460, 260};

std::string AppName(const std::string& apps, const std::string& app_id)
{
    D::Session::DirectorySource source(apps);
    D::Session::Registry registry;
    registry.Load(source);
    const D::Session::AppEntry* entry = registry.Find(app_id);
    return entry != nullptr && !entry->name.empty() ? entry->name : app_id;
}

// `desktop` matches the asking process to the app and stores the grant (folder-grants.md 6).
class SessionDesk final : public P::FullAccessDesk
{
public:
    bool Asked(const std::string& app_id, uint64_t process) override
    {
        return Ask(D::Session::GrantChangeKind::FullAccessAsked, app_id, process);
    }

    bool Grant(const std::string& app_id, uint64_t process) override
    {
        return Ask(D::Session::GrantChangeKind::SetFullAccess, app_id, process);
    }

private:
    static bool Ask(D::Session::GrantChangeKind kind, const std::string& app_id, uint64_t process)
    {
        D::Session::GrantChange change = {};
        if (app_id.size() >= sizeof(change.app_id))
        {
            return false;
        }
        change.kind = static_cast<uint32_t>(kind);
        change.changes = 0;
        change.process_low = static_cast<uint32_t>(process);
        change.process_high = static_cast<uint32_t>(process >> 32);
        memcpy(change.app_id, app_id.data(), app_id.size());
        D::Session::Answer answer;
        return D::Session::AskGrantChange(change, &answer) == D::Session::AskError::None &&
               answer.status == D::Session::LaunchStatus::Started;
    }
};

class Dialogs final : public P::PortalUi
{
public:
    Dialogs(UI::Application& application, P::DialogFiles& files, std::string home, std::string apps)
        : m_application(application), m_files(files), m_home(std::move(home)),
          m_apps(std::move(apps))
    {
    }

    bool Busy() const override
    {
        return m_busy;
    }

    void Pick(bool save, std::string title, std::vector<std::string> extensions, std::string name,
              std::function<void(P::PickedFile)> done) override
    {
        UI::Window* window = m_application.OpenWindow(save ? "Save" : "Open", DialogWindow);
        if (window == nullptr)
        {
            done(P::PickedFile());
            return;
        }
        m_busy = true;
        auto finished = std::make_shared<bool>(false);
        auto finish =
            [this, window, done = std::move(done), finished](std::unique_ptr<UI::Document> document)
        {
            if (*finished)
            {
                return;
            }
            *finished = true;
            P::PickedFile picked;
            if (document != nullptr && UI::RawPath::Of(*document, &picked.path))
            {
                picked.chosen = true;
                m_files.Listed(picked.path, &picked.listed);
            }
            m_busy = false;
            m_application.Close(window);
            done(picked);
        };
        window->SetCloseHandler([finish] { finish(nullptr); });
        UI::FileDialogOptions options;
        options.title = std::move(title);
        options.name = std::move(name);
        options.extensions = std::move(extensions);
        options.home = m_home;
        options.files = &m_files;
        if (save)
        {
            window->ShowSaveDialog(options, finish);
        }
        else
        {
            window->ShowOpenDialog(options, finish);
        }
    }

    void Notice(std::string text, std::function<void()> done) override
    {
        UI::Window* window = m_application.OpenWindow("File", NoticeWindow);
        if (window == nullptr)
        {
            done();
            return;
        }
        auto finished = std::make_shared<bool>(false);
        auto finish = [this, window, done = std::move(done), finished]
        {
            if (*finished)
            {
                return;
            }
            *finished = true;
            m_application.Close(window);
            done();
        };
        window->SetCloseHandler(finish);
        window->ShowAlert("The file was not used", std::move(text),
                          {{"OK", UI::ButtonKind::Primary, finish}});
    }

    void AskFullAccess(std::string app_id, std::function<void(bool)> done) override
    {
        UI::Window* window = m_application.OpenGuardedWindow("Full Disk Access", AccessWindow);
        if (window == nullptr)
        {
            done(false);
            return;
        }
        m_busy = true;
        auto finished = std::make_shared<bool>(false);
        auto finish = [this, window, done = std::move(done), finished](bool allowed)
        {
            if (*finished)
            {
                return;
            }
            *finished = true;
            m_busy = false;
            m_application.Close(window);
            done(allowed);
        };
        window->SetCloseHandler([finish] { finish(false); });
        const std::string name = AppName(m_apps, app_id);
        // Deny is the default button, so a stray Enter or a click that lands late refuses.
        window->ShowDialog(
            "\u201c" + name + "\u201d wants Full Disk Access",
            "It could read every file in your home folder and on removable volumes, but not "
            "change them, from the next time it starts. Changes can be allowed in Settings, "
            "Privacy.",
            {{"Allow", UI::ButtonKind::Default, [finish] { finish(true); }},
             {"Deny", UI::ButtonKind::Primary, [finish] { finish(false); }}},
            [finish] { finish(false); });
    }

private:
    UI::Application& m_application;
    P::DialogFiles& m_files;
    std::string m_home;
    std::string m_apps;
    bool m_busy = false;
};

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    std::string apps = "/system/apps";
    if (argc == 3 && strcmp(argv[1], "--apps") == 0 && argv[2][0] == '/')
    {
        apps = argv[2];
    }
    else if (argc > 1)
    {
        fputs(Usage, stderr);
        return 1;
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "portal: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("portal"))
    {
        fprintf(stderr, "portal: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    // `desktop` starts a new one with each compositor and waits for this one to end.
    connection.SetReconnect(false);
    application.SetQuitsWithLastWindow(false);

    const char* environment = getenv("HOME");
    const std::string home = environment != nullptr && environment[0] == '/' ? environment : "/";
    P::DialogFiles files(UI::SystemDocumentFiles(), home);
    P::SystemPick pick;
    Dialogs dialogs(application, files, home, apps);
    SessionDesk desk;
    P::PortalServer server(dialogs, pick, UI::SystemDocumentFiles(), desk, home,
                           static_cast<uint32_t>(getuid()));
    if (!server.Listen())
    {
        fprintf(stderr, "portal: cannot bind its name yet: %s\n", strerror(errno));
    }
    // Compositor time is held while a test drives it, so a request must wake the loop itself.
    std::function<void()> serve;
    serve = [&]
    {
        server.Poll();
        application.WatchReaders(server.Descriptors(), serve);
    };
    application.WatchReaders(server.Descriptors(), serve);
    application.SetTick(TickMs, serve);
    return application.Run();
}
