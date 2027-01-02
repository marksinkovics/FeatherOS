#include "user/apps/code/view.h"
#include "user/apps/code/windows.h"
#include "user/apps/terminal/system_pty.h"
#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/editor/system_debug_backend.h"
#include "user/editor/workspace.h"
#include "user/ui/application.h"
#include "user/ui/document.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;
namespace Code = FeatherOS::CodeApp;
namespace Editor = FeatherOS::Editor;
namespace Terminal = FeatherOS::Apps::Terminal;

constexpr char Usage[] = "usage: code [--home DIR] [FILE|FOLDER]...\n";
constexpr char Help[] =
    "usage: code [--home DIR] [FILE|FOLDER]...\n"
    "A code editor in a window of the compositor: tabs, line numbers, syntax colours, find and\n"
    "replace (Super+F), go to line (Super+L), a folder list at the left and the last projects\n"
    "back from ~/.config/code. Folder arguments set the folder list of one window; files open\n"
    "as tabs. File > New Window (Super+N) and Open Folder in New Window make a window of the\n"
    "same process for another project, up to 8; the process ends with its last window. The\n"
    "open projects are listed in ~/.config/code/windows, each with its own state in projects/.\n"
    "--home DIR uses DIR as the home folder, for a session started without one.\n"
    "Files that are not UTF-8, have NUL bytes or are larger than 4 MiB are not opened.\n";

constexpr int ConnectTimeoutMs = 2000;

bool IsFolder(const std::string& path)
{
    struct stat status;
    return stat(path.c_str(), &status) == 0 && S_ISDIR(status.st_mode);
}

bool Exists(const std::string& path)
{
    struct stat status;
    return stat(path.c_str(), &status) == 0;
}

std::string ReadText(const std::string& path)
{
    std::string text;
    const int file = open(path.c_str(), O_RDONLY);
    if (file >= 0)
    {
        char buffer[512];
        ssize_t got;
        while ((got = read(file, buffer, sizeof(buffer))) > 0 && text.size() < (1U << 20))
        {
            text.append(buffer, static_cast<size_t>(got));
        }
        close(file);
    }
    return text;
}

// One Code process, one window per project: each window is a View with its own build, debugger
// and state file.
class Windows
{
public:
    explicit Windows(UI::Application& application) : m_application(application)
    {
        m_legacy = Code::DefaultSessionFile();
        if (!m_legacy.empty())
        {
            m_folder = m_legacy.substr(0, m_legacy.rfind('/'));
            m_list_file = m_folder + "/windows";
            m_projects = m_folder + "/projects";
            m_set = Code::WindowSet::Parse(ReadText(m_list_file));
        }
    }

    bool Open(const std::vector<std::string>& paths, const std::string& read_file, bool restore)
    {
        UI::Window* window = m_application.OpenWindow("Code", Code::WindowSize);
        if (window == nullptr)
        {
            return false;
        }
        auto view = std::make_unique<Code::View>(
            *window,
            [this, window]
            {
                if (!m_quitting)
                {
                    m_user_closed = window;
                }
                m_application.Close(window);
            },
            [this, window](const std::string& title)
            {
                if (UI::WindowHost* host = m_application.HostOf(window))
                {
                    host->SetTitle(title.c_str());
                }
            });
        Code::View* raw = view.get();
        raw->SetDebugBackend(
            [](const std::vector<std::string>& argv, const std::string& folder)
            { return std::make_unique<Editor::SystemDebugBackend>(argv, folder); });
        raw->SetTerminalFactory(
            [](const std::string& folder) -> std::unique_ptr<Terminal::Pty>
            {
                auto pty = std::make_unique<Terminal::SystemPty>();
                if (!pty->Start(Terminal::Pane::InitialRows, Terminal::Pane::InitialColumns,
                                folder.empty() ? nullptr : folder.c_str()))
                {
                    return nullptr;
                }
                return pty;
            });
        raw->SetSessionDir(m_projects);
        raw->SetReopenLast(m_set.Reopen());
        raw->SetRestoreAlways(restore);
        raw->SetReopenChanged(
            [this](bool reopen)
            {
                m_set.SetReopen(reopen);
                for (Sheet& sheet : m_sheets)
                {
                    sheet.view->SetReopenLast(reopen);
                }
                Save();
            });
        raw->SetWindowOpener([this](const std::string& folder) { return OpenFolder(folder); });
        raw->SetProjectGate([this](const std::string& path) { return m_set.Contains(path); });
        raw->SetProjectChanged([this, window](const std::string& key) { Changed(window, key); });
        window->SetCloseHandler([raw] { raw->RequestClose(); });
        window->SetOnKeyboardGained(
            [this, raw]
            {
                m_current = raw;
                RefreshWindowMenus();
                m_application.SetMenus(raw->Menus());
            });
        m_sheets.push_back({window, std::move(view), ""});
        m_current = raw;
        raw->Start(paths, read_file);
        Changed(window, raw->ProjectKey());
        ShowProjects();
        RefreshWindowMenus();
        m_application.SetMenus(raw->Menus());
        return true;
    }

    // A project that is open is not opened twice: its window is raised instead.
    bool OpenFolder(const std::string& given)
    {
        m_quitting = false;
        if (given.empty())
        {
            return Open({}, "", false);
        }
        const std::string folder = Editor::NormalizeRoot(given);
        if (m_set.Contains(folder))
        {
            for (size_t index = 0; index < m_sheets.size(); ++index)
            {
                if (m_sheets[index].key == folder)
                {
                    Raise(index);
                }
            }
            return true;
        }
        const std::string state = Code::ProjectSessionFile(m_projects, folder);
        if (Exists(state))
        {
            return Open({}, state, true);
        }
        return Open({folder}, state, false);
    }

    bool OpenPath(const std::string& path)
    {
        if (IsFolder(path))
        {
            return OpenFolder(path);
        }
        Code::View* view = Current();
        return view != nullptr && view->OpenPath(path);
    }

    void Adopt(std::unique_ptr<UI::Document> document)
    {
        if (Code::View* view = Current())
        {
            view->Adopt(std::move(document));
        }
    }

    void Closed(UI::Window* window)
    {
        const auto at = std::find_if(m_sheets.begin(), m_sheets.end(), [window](const Sheet& sheet)
                                     { return sheet.window == window; });
        if (at == m_sheets.end())
        {
            return;
        }
        if (m_user_closed == window)
        {
            m_user_closed = nullptr;
            if (m_set.Remove(at->key))
            {
                Save();
            }
        }
        if (m_current == at->view.get())
        {
            m_current = nullptr;
        }
        m_sheets.erase(at);
        ShowProjects();
        RefreshWindowMenus();
        if (Code::View* view = Current())
        {
            m_application.SetMenus(view->Menus());
        }
    }

    // Every window with unsaved changes asks; the process quits once none is left asking. A window
    // that closes while a quit is under way keeps its place in the list.
    bool QuitRequested()
    {
        m_quitting = true;
        bool all = true;
        for (Sheet& sheet : m_sheets)
        {
            all = sheet.view->OnQuitRequested() && all;
        }
        return all;
    }

    // The windows of the last run, else the one project of the old single session file.
    bool Reopen()
    {
        if (m_set.Reopen())
        {
            const std::vector<std::string> projects = m_set.Projects();
            Code::WindowSet fresh;
            fresh.SetReopen(true);
            m_set = fresh;
            bool any = false;
            for (const std::string& project : projects)
            {
                if (!IsFolder(project))
                {
                    continue;
                }
                const std::string state = Code::ProjectSessionFile(m_projects, project);
                if (Exists(state) ? Open({}, state, true) : Open({project}, "", false))
                {
                    any = true;
                }
            }
            if (any)
            {
                return true;
            }
        }
        return Exists(m_list_file) ? Open({}, "", false) : Open({}, m_legacy, false);
    }

    Code::View* Current() const
    {
        if (m_current != nullptr)
        {
            return m_current;
        }
        return m_sheets.empty() ? nullptr : m_sheets.front().view.get();
    }

private:
    struct Sheet
    {
        UI::Window* window;
        std::unique_ptr<Code::View> view;
        std::string key;
    };

    void Raise(size_t index)
    {
        if (index >= m_sheets.size() || m_sheets[index].view.get() == Current())
        {
            return;
        }
        UI::WindowHost* from = Current() == nullptr ? nullptr : HostOfView(Current());
        UI::WindowHost* to = m_application.HostOf(m_sheets[index].window);
        if (from != nullptr && to != nullptr)
        {
            from->RaiseWindow(*to);
        }
    }

    UI::WindowHost* HostOfView(const Code::View* view) const
    {
        for (const Sheet& sheet : m_sheets)
        {
            if (sheet.view.get() == view)
            {
                return m_application.HostOf(sheet.window);
            }
        }
        return nullptr;
    }

    void RefreshWindowMenus()
    {
        const Code::View* current = Current();
        std::vector<Code::View::WindowRow> rows;
        for (const Sheet& sheet : m_sheets)
        {
            const size_t slash = sheet.key.rfind('/');
            std::string name = slash == std::string::npos ? sheet.key : sheet.key.substr(slash + 1);
            rows.push_back({name.empty() ? "Code" : name, sheet.view.get() == current});
        }
        for (Sheet& sheet : m_sheets)
        {
            sheet.view->SetWindowList(rows, [this](size_t index) { Raise(index); });
        }
    }

    void ShowProjects()
    {
        for (Sheet& sheet : m_sheets)
        {
            sheet.view->SetShowProject(m_sheets.size() > 1);
        }
    }

    void Changed(UI::Window* window, const std::string& key)
    {
        for (Sheet& sheet : m_sheets)
        {
            if (sheet.window != window || sheet.key == key || key.empty())
            {
                continue;
            }
            // A reopened project is in the list already.
            const bool held = sheet.key.empty() ? m_set.Add(key) || m_set.Contains(key)
                                                : m_set.Rename(sheet.key, key);
            if (held)
            {
                sheet.key = key;
                RefreshWindowMenus();
                if (m_current != nullptr)
                {
                    m_application.SetMenus(m_current->Menus());
                }
                Save();
            }
        }
    }

    void Save() const
    {
        if (m_list_file.empty())
        {
            return;
        }
        for (size_t slash = m_list_file.find('/', 1); slash != std::string::npos;
             slash = m_list_file.find('/', slash + 1))
        {
            mkdir(m_list_file.substr(0, slash).c_str(), 0755);
        }
        // A rename keeps the old list whole if the process dies in the write.
        const std::string temporary = m_list_file + ".tmp";
        if (FILE* file = fopen(temporary.c_str(), "w"))
        {
            const std::string text = m_set.Serialize();
            const bool whole = fwrite(text.data(), 1, text.size(), file) == text.size();
            fclose(file);
            if (!whole || rename(temporary.c_str(), m_list_file.c_str()) != 0)
            {
                unlink(temporary.c_str());
            }
        }
    }

    UI::Application& m_application;
    std::vector<Sheet> m_sheets;
    Code::View* m_current = nullptr;
    Code::WindowSet m_set;
    UI::Window* m_user_closed = nullptr;
    bool m_quitting = false;
    std::string m_legacy;
    std::string m_folder;
    std::string m_list_file;
    std::string m_projects;
};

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
        if (strcmp(argv[index], "--home") == 0 && index + 1 < argc)
        {
            setenv("HOME", argv[++index], 1);
            continue;
        }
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
    Windows windows(application);
    application.SetWindowClosedHandler([&windows](UI::Window* closed) { windows.Closed(closed); });
    application.SetQuitRequestedHandler([&windows] { return windows.QuitRequested(); });
    application.SetDocumentHandler(
        [&windows](std::string_view note, std::unique_ptr<UI::Document> from)
        {
            if (from != nullptr)
            {
                windows.Adopt(std::move(from));
            }
            else if (!note.empty() && note[0] == '/')
            {
                windows.OpenPath(std::string(note));
            }
        });
    bool opened = false;
    if (paths.empty() && launched.empty())
    {
        opened = windows.Reopen();
    }
    else
    {
        std::string read_file;
        if (paths.size() == 1 && IsFolder(paths[0]))
        {
            read_file = Code::ProjectSessionFile(
                Code::DefaultSessionFile().substr(0, Code::DefaultSessionFile().rfind('/')) +
                    "/projects",
                Editor::NormalizeRoot(paths[0]));
        }
        opened = windows.Open(paths, read_file, false);
    }
    if (!opened)
    {
        fprintf(stderr, "code: cannot open a window\n");
        return 1;
    }
    for (std::unique_ptr<UI::Document>& document : launched)
    {
        windows.Adopt(std::move(document));
    }
    launched.clear();
    return application.Run();
}
