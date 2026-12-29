#include "user/apps/docs/library.h"
#include "user/apps/docs/samples.h"
#include "user/apps/docs/view.h"
#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"

#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <vector>

extern char** environ;

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;
namespace Docs = FeatherOS::DocsApp;

constexpr char Usage[] = "usage: docs [--book NAME] [--topic ID]\n";
constexpr char Help[] =
    "usage: docs [--book NAME] [--topic ID]\n"
    "Browses a book of documentation in a window of the compositor: the topics at the left, the\n"
    "article at the right, a search box, and a Swift or C++ switch for the code samples. A book "
    "is\n"
    "the folder /system/share/doc/NAME (default sdk) with an index.txt and one ID.md per topic.\n"
    "--topic opens that topic. The language and the last topic are kept in\n"
    "~/.config/docs/settings.\n";

constexpr int ConnectTimeoutMs = 2000;
constexpr size_t MaxFileBytes = size_t{1} << 20;

bool ReadFile(const std::string& path, std::string* bytes)
{
    const int descriptor = open(path.c_str(), O_RDONLY);
    if (descriptor < 0)
    {
        return false;
    }
    bytes->clear();
    char buffer[4096];
    for (;;)
    {
        const ssize_t count = read(descriptor, buffer, sizeof(buffer));
        if (count < 0)
        {
            close(descriptor);
            return false;
        }
        if (count == 0 || bytes->size() >= MaxFileBytes)
        {
            break;
        }
        bytes->append(buffer, static_cast<size_t>(count));
    }
    close(descriptor);
    return true;
}

std::string SettingsPath(bool make_folder)
{
    const char* home = getenv("HOME");
    if (home == nullptr || home[0] != '/')
    {
        return {};
    }
    const std::string config = std::string(home) + "/.config";
    const std::string folder = config + "/docs";
    if (make_folder)
    {
        mkdir(config.c_str(), 0755);
        mkdir(folder.c_str(), 0755);
    }
    return folder + "/settings";
}

void WriteSettings(const Docs::Settings& settings)
{
    const std::string path = SettingsPath(true);
    if (path.empty())
    {
        return;
    }
    const std::string text = Docs::FormatSettings(settings);
    const int descriptor = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (descriptor < 0)
    {
        return;
    }
    if (write(descriptor, text.data(), text.size()) < 0)
    {
        // The next run starts from the defaults.
    }
    close(descriptor);
}

std::string OpenSample(const std::string& name)
{
    std::string error;
    if (!Docs::EnsureSample(name, Docs::SamplesRoot, Docs::WorkRoot, &error))
    {
        return error;
    }
    const std::string folder = std::string(Docs::WorkRoot) + "/" + name;
    char program[] = "code";
    std::vector<char*> arguments{program, const_cast<char*>(folder.c_str()), nullptr};
    pid_t child = 0;
    if (posix_spawn(&child, "/system/code", nullptr, nullptr, arguments.data(), environ) != 0)
    {
        return std::string("cannot start code: ") + strerror(errno);
    }
    return {};
}

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    std::string book = "sdk";
    std::string topic;
    for (int index = 1; index < argc; ++index)
    {
        const std::string argument = argv[index];
        if ((argument == "--book" || argument == "--topic") && index + 1 < argc)
        {
            (argument == "--book" ? book : topic) = argv[++index];
        }
        else
        {
            fputs(Usage, stderr);
            return 1;
        }
    }
    Docs::Library library(ReadFile, Docs::BookRoot);
    if (!library.Open(book))
    {
        fprintf(stderr, "docs: no book %s in %s\n", book.c_str(), Docs::BookRoot);
        return 1;
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "docs: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("docs"))
    {
        fprintf(stderr, "docs: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("Documentation", Docs::WindowSize);
    if (window == nullptr)
    {
        fprintf(stderr, "docs: cannot open a window\n");
        return 1;
    }
    Docs::Settings settings;
    std::string stored;
    const std::string path = SettingsPath(false);
    if (!path.empty() && ReadFile(path, &stored))
    {
        settings = Docs::ParseSettings(stored);
    }
    Docs::Hooks hooks;
    hooks.close = [&application, window] { application.Close(window); };
    hooks.open_sample = OpenSample;
    hooks.save = WriteSettings;
    auto view = std::make_unique<Docs::View>(*window, library, std::move(hooks), settings);
    application.SetMenus(view->Menus());
    window->SetOnKeyboardGained([&application, &view] { application.SetMenus(view->Menus()); });
    view->Start(topic);
    return application.Run();
}
