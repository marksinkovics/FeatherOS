#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/graphics/canvas.h"
#include "user/ui/application.h"
#include "user/ui/file_list.h"
#include "user/ui/widget.h"
#include "user/ui/window_host.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace
{

namespace D = FeatherOS::Desktop;
namespace G = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

constexpr char Usage[] = "usage: dragtest [FILE...] | dragtest --file PATH\n";
constexpr char Help[] =
    "usage: dragtest [FILE...] | dragtest --file PATH\n"
    "Opens a window whose left half is a drag source of the text 'dragged words' and whose\n"
    "right half takes dropped text and files. Prints one line per event.\n"
    "With files, the source offers the first of them that still exists. With --file the whole\n"
    "window, named \"Drag file\", is a source of the file PATH and takes nothing.\n";

constexpr UI::Size WindowSize{400, 200};
constexpr int ConnectTimeoutMs = 5000;

void Say(const std::string& line)
{
    printf("dragtest: %s\n", line.c_str());
    fflush(stdout);
}

// Under `desktop` the output is discarded, so what a test waits for is in the title as well.
std::function<void(const std::string&)> g_show;

void Show(const std::string& line)
{
    Say(line);
    if (g_show)
    {
        g_show("Drag test: " + line);
    }
}

std::optional<UI::DragData> FirstFile(const std::vector<std::string>& paths)
{
    for (const std::string& path : paths)
    {
        struct stat status = {};
        if (lstat(path.c_str(), &status) != 0)
        {
            continue;
        }
        UI::DragData data;
        data.kind = D::Wire::ClipboardKind::Files;
        data.actions = D::Wire::DragCopy | D::Wire::DragMove;
        data.bytes = UI::EncodeFileList(
            {{static_cast<uint64_t>(status.st_dev), static_cast<uint64_t>(status.st_ino), path}});
        Show("drag started " + path);
        return data;
    }
    return std::nullopt;
}

class Board final : public UI::Widget
{
public:
    explicit Board(std::vector<std::string> files) : m_files(std::move(files)) {}

    explicit Board(std::string file) : m_file(std::move(file))
    {
        SetRole(UI::Role::Group);
        SetLabel("Drag file");
    }

    void Paint(G::Canvas& canvas, const UI::PaintContext& context) override
    {
        const UI::Theme& theme = context.theme;
        const int32_t half = Bounds().width / 2;
        const int32_t inset = Px(20);
        canvas.FillRectangle({0, 0, Bounds().width, Bounds().height}, theme.raised);
        canvas.FillRectangle({inset, inset, half - 2 * inset, Bounds().height - 2 * inset},
                             theme.line);
        canvas.StrokeRoundedRectangle(
            {half + inset, inset, half - 2 * inset, Bounds().height - 2 * inset}, 0, Px(3),
            m_over ? theme.accent : theme.line);
    }

    bool OnPointer(const UI::PointerEvent& event) override
    {
        return event.kind == UI::PointerKind::Press &&
               (!m_file.empty() || event.position.x < Bounds().width / 2);
    }

    std::optional<UI::DragData> DragContent(UI::Point position) override
    {
        if (!m_file.empty())
        {
            struct stat status = {};
            if (lstat(m_file.c_str(), &status) != 0)
            {
                Say("cannot drag " + m_file);
                return std::nullopt;
            }
            UI::DragData data;
            data.kind = D::Wire::ClipboardKind::Files;
            data.bytes = UI::EncodeFileList({{static_cast<uint64_t>(status.st_dev),
                                              static_cast<uint64_t>(status.st_ino), m_file}});
            Say("file drag started");
            return data;
        }
        if (position.x >= Bounds().width / 2)
        {
            return std::nullopt;
        }
        if (!m_files.empty())
        {
            return FirstFile(m_files);
        }
        Say("drag started");
        UI::DragData data;
        data.bytes = "dragged words";
        return data;
    }

    uint32_t OnDragOver(const UI::DragInfo&, UI::Point position) override
    {
        if (!m_file.empty() || position.x < Bounds().width / 2)
        {
            return 0;
        }
        if (!m_over)
        {
            m_over = true;
            Invalidate();
            Say("over");
        }
        return D::Wire::DragCopy;
    }

    void OnDragLeave() override
    {
        m_over = false;
        Invalidate();
        Say("left");
    }

    bool OnDrop(const UI::DropData& data, UI::Point, uint32_t) override
    {
        if (data.kind == D::Wire::ClipboardKind::Text)
        {
            Say("dropped text " + data.text);
            return true;
        }
        size_t there = 0;
        for (const UI::FileListEntry& entry : data.files)
        {
            there += UI::FileStillThere(entry) ? 1U : 0U;
        }
        Show("dropped " + std::to_string(data.files.size()) + " files, " + std::to_string(there) +
             " still there");
        return true;
    }

private:
    std::vector<std::string> m_files;
    std::string m_file;
    bool m_over = false;
};

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    const bool single = argc == 3 && strcmp(argv[1], "--file") == 0 && argv[2][0] == '/';
    std::vector<std::string> files;
    if (!single)
    {
        files.assign(argv + 1, argv + argc);
    }
    for (const std::string& file : files)
    {
        if (file.empty() || file[0] != '/')
        {
            fputs(Usage, stderr);
            return 1;
        }
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "dragtest: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("dragtest"))
    {
        fprintf(stderr, "dragtest: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    application.SetStill(true);
    UI::Window* window = application.OpenWindow("Drag test", WindowSize);
    if (window == nullptr)
    {
        fprintf(stderr, "dragtest: cannot open a window\n");
        return 1;
    }
    g_show = [&application, window](const std::string& title)
    {
        if (UI::WindowHost* host = application.HostOf(window); host != nullptr)
        {
            host->SetTitle(title.c_str());
        }
    };
    if (single)
    {
        window->GetRoot().SetContent(std::make_unique<Board>(std::string(argv[2])));
    }
    else
    {
        window->GetRoot().SetContent(std::make_unique<Board>(std::move(files)));
    }
    return application.Run();
}
