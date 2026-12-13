#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/graphics/canvas.h"
#include "user/ui/application.h"
#include "user/ui/widget.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <optional>
#include <string>

namespace
{

namespace D = FeatherOS::Desktop;
namespace G = FeatherOS::Graphics;
namespace UI = FeatherOS::UI;

constexpr char Usage[] = "usage: dragtest\n";
constexpr char Help[] =
    "usage: dragtest\n"
    "Opens a window whose left half is a drag source of the text 'dragged words' and whose\n"
    "right half takes dropped text and files. Prints one line per event.\n";

constexpr UI::Size WindowSize{400, 200};
constexpr int ConnectTimeoutMs = 5000;

void Say(const std::string& line)
{
    printf("dragtest: %s\n", line.c_str());
    fflush(stdout);
}

class Board final : public UI::Widget
{
public:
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
        return event.kind == UI::PointerKind::Press && event.position.x < Bounds().width / 2;
    }

    std::optional<UI::DragData> DragContent(UI::Point position) override
    {
        if (position.x >= Bounds().width / 2)
        {
            return std::nullopt;
        }
        Say("drag started");
        UI::DragData data;
        data.bytes = "dragged words";
        return data;
    }

    uint32_t OnDragOver(const UI::DragInfo&, UI::Point position) override
    {
        if (position.x < Bounds().width / 2)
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
        Say("dropped " + std::to_string(data.files.size()) + " files, " + std::to_string(there) +
            " still there");
        return true;
    }

private:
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
    if (argc != 1)
    {
        fputs(Usage, stderr);
        return 1;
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
    window->GetRoot().SetContent(std::make_unique<Board>());
    return application.Run();
}
