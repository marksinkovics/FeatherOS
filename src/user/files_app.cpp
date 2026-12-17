#include "user/desktop/session/session_client.h"
#include "user/apps/files/host_files.h"
#include "user/apps/files/model.h"
#include "user/apps/files/open_with.h"
#include "user/apps/files/operations.h"
#include "user/apps/files/preferences.h"
#include "user/apps/files/view.h"
#include "user/account_names.h"
#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/desktop/session/gate.h"
#include "user/desktop/session/session_client.h"
#include "user/syscall_abi.h"
#include "user/ui/application.h"

#include <errno.h>
#include <featheros/disk.h>
#include <featheros/security.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;
namespace Files = FeatherOS::FilesApp;
namespace Session = FeatherOS::Desktop::Session;

constexpr char Usage[] = "usage: files [--log FILE] [FOLDER]\n";
constexpr char Help[] =
    "usage: files [--log FILE] [FOLDER]\n"
    "Browses folders in a window of the compositor: places on the left (Home, Root, System,\n"
    "Programs, Temporary, the Trash and each mounted volume), the folder's items on the right.\n"
    "Enter or a double click opens a folder, or a text file in Notes; F2 renames, Delete moves\n"
    "to the Trash, Shift+Delete deletes for good after a question (so does Delete for an item\n"
    "that cannot go to the Trash), Super+I shows Info with the nine mode switches,\n"
    "Super+Shift+N makes a folder, Super+R lists the folder again; the folder is also listed\n"
    "again every 2 seconds when its change time moved. In the Trash, Put Back returns an item\n"
    "and Empty Trash runs `trash empty`. Files deletes only after its question and through\n"
    "`trash empty`. FOLDER, or the note of the launch, is the folder to start in. New Window\n"
    "and Open in New Window make a window of the same process, up to 8; the process ends with\n"
    "its last window. --log FILE appends 'listed FOLDER COUNT' and one 'name' line for\n"
    "each item to FILE whenever a listing ends, and 'mounts TEXT' (the lines of /proc/mounts\n"
    "joined by ';') after each eject.\n";

constexpr int ConnectTimeoutMs = 2000;
constexpr size_t MountsLimit = 16384;

class SystemServices final : public Files::Services
{
public:
    ~SystemServices() override
    {
        if (m_child > 0)
        {
            int status = 0;
            waitpid(m_child, &status, WNOHANG);
        }
    }

    std::string Mounts() override
    {
        return ReadProc("/proc/mounts");
    }

    std::string Partitions() override
    {
        return ReadProc("/proc/partitions");
    }

    // Without Mount, a session's person with Power asks `desktop` (docs/design/removable-mount.md).
    bool MayEject() override
    {
        struct feather_credentials credentials;
        return feather_credentials(&credentials) == 0 &&
               (credentials.rights & (FeatherOS::User::RightMount | FeatherOS::User::RightPower)) !=
                   0;
    }

    int Mount(const std::string& volume) override
    {
        return FeatherOS::Desktop::Session::RemovableError(
            FeatherOS::Desktop::Session::RemovableMount, volume);
    }

    int Eject(const std::string& disk) override
    {
        struct feather_credentials credentials;
        if (feather_credentials(&credentials) == 0 &&
            (credentials.rights & FeatherOS::User::RightMount) == 0)
        {
            return FeatherOS::Desktop::Session::RemovableError(
                FeatherOS::Desktop::Session::RemovableEject, disk);
        }
        return eject(disk.c_str()) == 0 ? 0 : errno;
    }

    uint64_t NowMs() override
    {
        struct timespec now;
        clock_gettime(CLOCK_MONOTONIC, &now);
        return static_cast<uint64_t>(now.tv_sec) * 1000 +
               static_cast<uint64_t>(now.tv_nsec) / 1000000;
    }

    bool FreeSpace(const std::string& path, uint64_t* free_bytes) override
    {
        struct statvfs space;
        if (statvfs(path.c_str(), &space) != 0 || space.f_blocks == 0)
        {
            return false;
        }
        *free_bytes = static_cast<uint64_t>(space.f_bfree) * space.f_frsize;
        return true;
    }

    bool ReadHead(const std::string& path, std::string* head) override
    {
        const int descriptor = open(path.c_str(), O_RDONLY | O_NOFOLLOW);
        if (descriptor < 0)
        {
            return false;
        }
        char buffer[Files::HeadBytes];
        size_t used = 0;
        while (used < sizeof(buffer))
        {
            const ssize_t count = read(descriptor, buffer + used, sizeof(buffer) - used);
            if (count < 0)
            {
                close(descriptor);
                return false;
            }
            if (count == 0)
            {
                break;
            }
            used += static_cast<size_t>(count);
        }
        close(descriptor);
        head->assign(buffer, used);
        return true;
    }

    bool IsFolder(const std::string& path) override
    {
        struct stat status;
        return stat(path.c_str(), &status) == 0 && S_ISDIR(status.st_mode);
    }

    bool OpenIn(const std::string& app, const std::string& path) override
    {
        const int descriptor = open(path.c_str(), O_RDONLY | O_NOFOLLOW);
        if (descriptor < 0)
        {
            return false;
        }
        Session::LaunchWith with;
        with.documents.push_back({path, descriptor});
        Session::Answer answer;
        const Session::AskError error = Session::AskLaunchWith(app.c_str(), true, with, &answer);
        close(descriptor);
        return error == Session::AskError::None && answer.status == Session::LaunchStatus::Started;
    }

    void SetOpensWindow(std::function<bool(const std::string&)> opener)
    {
        m_opens_window = std::move(opener);
    }

    // A window of this process; past the window limit the launcher is asked, which activates
    // the running Files.
    bool NewWindow(const std::string& folder) override
    {
        if (m_opens_window && m_opens_window(folder))
        {
            return true;
        }
        Session::Answer answer;
        return Session::AskLaunch("files", true, &answer) == Session::AskError::None &&
               answer.status == Session::LaunchStatus::Started;
    }

    std::string TrashDate() override
    {
        const time_t now = time(nullptr);
        struct tm parts;
        gmtime_r(&now, &parts);
        char text[32];
        snprintf(text, sizeof(text), "%04d-%02d-%02dT%02d:%02d:%02d", parts.tm_year + 1900,
                 parts.tm_mon + 1, parts.tm_mday, parts.tm_hour, parts.tm_min, parts.tm_sec);
        return text;
    }

    bool StartEmptyTrash() override
    {
        if (m_child > 0)
        {
            return false;
        }
        char program[] = "trash";
        char verb[] = "empty";
        char* arguments[] = {program, verb, nullptr};
        const char* home = getenv("HOME");
        std::string entry = std::string("HOME=") + (home != nullptr ? home : "");
        char* environment[] = {entry.data(), nullptr};
        pid_t child = 0;
        if (posix_spawn(&child, "/system/trash", nullptr, nullptr, arguments, environment) != 0)
        {
            return false;
        }
        m_child = child;
        return true;
    }

    uint32_t UserId() override
    {
        return static_cast<uint32_t>(geteuid());
    }

    std::string OwnerName(uint32_t user) override
    {
        char name[64];
        FeatherOS::User::UserLabel(static_cast<uid_t>(user), name, sizeof(name));
        return name;
    }

    std::string GroupName(uint32_t group) override
    {
        char name[64];
        FeatherOS::User::GroupLabel(static_cast<gid_t>(group), name, sizeof(name));
        return name;
    }

    Files::EmptyState PollEmptyTrash() override
    {
        if (m_child <= 0)
        {
            return Files::EmptyState::Failed;
        }
        int status = 0;
        const pid_t done = waitpid(m_child, &status, WNOHANG);
        if (done == 0)
        {
            return Files::EmptyState::Running;
        }
        m_child = 0;
        return done > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0
                   ? Files::EmptyState::Done
                   : Files::EmptyState::Failed;
    }

private:
    static std::string ReadProc(const char* path)
    {
        const int descriptor = open(path, O_RDONLY);
        if (descriptor < 0)
        {
            return {};
        }
        std::string text;
        char buffer[512];
        while (text.size() < MountsLimit)
        {
            const ssize_t count = read(descriptor, buffer, sizeof(buffer));
            if (count <= 0)
            {
                break;
            }
            text.append(buffer, static_cast<size_t>(count));
        }
        close(descriptor);
        return text;
    }

    pid_t m_child = 0;
    std::function<bool(const std::string&)> m_opens_window;
};

std::string PreferencesFolder(const std::string& home)
{
    return (home == "/" ? std::string() : home) + "/Library/files";
}

std::string ReadPreferencesFile(const std::string& home)
{
    FILE* file = fopen((PreferencesFolder(home) + "/preferences").c_str(), "r");
    if (file == nullptr)
    {
        return {};
    }
    std::string text(Files::PreferencesLimit + 1, '\0');
    const size_t got = fread(text.data(), 1, text.size(), file);
    fclose(file);
    if (got > Files::PreferencesLimit)
    {
        return {};
    }
    text.resize(got);
    return text;
}

// The file is replaced by a rename, so a window that dies mid-write leaves the old one whole.
void WritePreference(const std::string& home, const std::string& key, const std::string& value)
{
    const std::string text = Files::WithSetting(ReadPreferencesFile(home), key, value);
    if (text.empty())
    {
        return;
    }
    const std::string folder = PreferencesFolder(home);
    mkdir(folder.substr(0, folder.rfind('/')).c_str(), 0700);
    mkdir(folder.c_str(), 0700);
    const std::string temporary = folder + "/preferences.tmp";
    FILE* file = fopen(temporary.c_str(), "w");
    if (file == nullptr)
    {
        return;
    }
    const bool wrote = fwrite(text.data(), 1, text.size(), file) == text.size();
    const bool closed = fclose(file) == 0;
    if (!wrote || !closed || rename(temporary.c_str(), (folder + "/preferences").c_str()) != 0)
    {
        remove(temporary.c_str());
    }
}

// One window: its own folder, operations and menus.
struct Sheet
{
    Sheet(UI::Application& application, UI::Window& opened, const std::string& home, FILE* log,
          std::function<bool(const std::string&)> opens)
        : window(&opened), model(host, home), operations(host, home),
          view(std::make_unique<Files::View>(opened, model, operations, host, services, home,
                                             [&application, this] { application.Close(window); }))
    {
        services.SetOpensWindow(std::move(opens));
        view->SetPreferences(Files::ParsePreferences(ReadPreferencesFile(home)),
                             [home](const std::string& key, const std::string& value)
                             { WritePreference(home, key, value); });
        if (log != nullptr)
        {
            view->SetOnListed(
                [log](const Files::Model& listed)
                {
                    fprintf(log, "listed %s %zu\n", listed.Path().c_str(), listed.Count());
                    for (size_t index = 0; index < listed.Count(); ++index)
                    {
                        fprintf(log, "name %s\n", listed.At(index).name.c_str());
                    }
                    fflush(log);
                });
            view->SetOnEjected(
                [this, log]
                {
                    std::string mounts = services.Mounts();
                    for (char& letter : mounts)
                    {
                        letter = letter == '\n' ? ';' : letter;
                    }
                    fprintf(log, "mounts %s\n", mounts.c_str());
                    fflush(log);
                });
        }
        const auto log_places = [this, log]
        {
            if (log == nullptr)
            {
                return;
            }
            fputs("places", log);
            for (const Files::Place& place : view->Places())
            {
                if (place.kind == Files::PlaceKind::Volume)
                {
                    fprintf(log, " %s %s %s", place.path.c_str(), place.type.c_str(),
                            place.read_only ? "ro" : "rw");
                }
            }
            fputs("\n", log);
            fflush(log);
        };
        view->SetOnMenusChanged(
            [&application, this, log_places]
            {
                if (window->HasKeyboard())
                {
                    application.SetMenus(view->Menus());
                }
                log_places();
            });
        window->SetOnKeyboardGained([&application, this] { application.SetMenus(view->Menus()); });
        log_places();
        application.SetMenus(view->Menus());
    }

    UI::Window* window;
    Files::HostFiles host;
    SystemServices services;
    Files::Model model;
    Files::Operations operations;
    std::unique_ptr<Files::View> view;
};

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    const char* log_path = nullptr;
    std::string folder;
    for (int index = 1; index < argc; ++index)
    {
        if (strcmp(argv[index], "--log") == 0 && index + 1 < argc && log_path == nullptr)
        {
            log_path = argv[++index];
        }
        else if (argv[index][0] != '-' && folder.empty())
        {
            folder = argv[index];
        }
        else
        {
            fputs(Usage, stderr);
            return 1;
        }
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "files: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("files"))
    {
        fprintf(stderr, "files: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    const char* home_variable = getenv("HOME");
    const std::string home =
        home_variable != nullptr && home_variable[0] == '/' ? home_variable : "/";
    FILE* log = log_path != nullptr ? fopen(log_path, "a") : nullptr;
    std::vector<std::unique_ptr<Sheet>> sheets;
    std::function<bool(const std::string&)> open;
    open = [&application, &sheets, &home, log, &open](const std::string& at)
    {
        UI::Window* window = application.OpenWindow("Files", Files::WindowSize);
        if (window == nullptr)
        {
            return false;
        }
        sheets.push_back(std::make_unique<Sheet>(application, *window, home, log, open));
        sheets.back()->view->Start(at);
        return true;
    };
    application.SetWindowClosedHandler(
        [&application, &sheets](UI::Window* closed)
        {
            std::erase_if(sheets, [closed](const std::unique_ptr<Sheet>& sheet)
                          { return sheet->window == closed; });
            if (!sheets.empty())
            {
                application.SetMenus(sheets.back()->view->Menus());
            }
        });
    application.SetDocumentHandler(
        [&open](std::string_view folder_path, std::unique_ptr<UI::Document>)
        {
            if (!folder_path.empty())
            {
                open(std::string(folder_path));
            }
        });
    const std::string& note = Session::LaunchedWith().note;
    if (!open(folder.empty() ? note : folder))
    {
        fprintf(stderr, "files: cannot open a window\n");
        return 1;
    }
    const int status = application.Run();
    if (log != nullptr)
    {
        fclose(log);
    }
    return status;
}
