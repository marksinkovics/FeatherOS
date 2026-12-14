#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/document.h"
#include "user/ui/layout.h"
#include "user/ui/portal_client.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <memory>
#include <string>
#include <utility>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;

constexpr char Usage[] = "usage: portaltest [--drop LOG]\n";
constexpr char Help[] =
    "usage: portaltest [--drop LOG]\n"
    "A confined test app (docs/design/security-S8.md, T32): its window has the buttons Open,\n"
    "Save As (suggesting the name ../escape.txt), Save and Ask Full Access, and a line of what "
    "the portal answered.\n"
    "With --drop, which appends each line it shows to LOG, its window has instead a \"Drop here\" "
    "area that takes one dropped .txt file "
    "through the portal and shows its first\n"
    "bytes, then asks the portal for the same drop again and for one never made.\n"
    "Meant to be driven by uitest through the portal's dialog.\n";

constexpr int ConnectTimeoutMs = 2000;
constexpr UI::Size WindowSize = {420, 260};
constexpr int32_t Margin = 12;
constexpr char Saved[] = "portal-saved";
constexpr uint32_t FullAccessPollMs = 100;

// What the drop area saw, and the drag number it asks the portal with again.
struct DropState
{
    uint32_t last_drag = 0;
    std::function<void(const std::string&)> show;
    std::function<void()> after_drop;
};

class DropZone final : public UI::Widget
{
public:
    explicit DropZone(DropState& state) : m_state(state)
    {
        SetRole(UI::Role::Group);
        SetLabel("Drop here");
    }

    UI::Size Measure(int32_t available_width) override
    {
        return {available_width, Px(200)};
    }

    void Paint(FeatherOS::Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        canvas.FillRectangle({0, 0, Bounds().width, Bounds().height},
                             m_over ? context.theme.accent : context.theme.line);
    }

    uint32_t OnDragOver(const UI::DragInfo& info, UI::Point) override
    {
        // All a confined app is told before the drop: the kind and the count.
        if (info.kind != D::Wire::ClipboardKind::Files || info.count != 1)
        {
            return 0;
        }
        if (!m_over)
        {
            m_over = true;
            Invalidate();
            m_state.show("over: files " + std::to_string(info.count));
        }
        m_state.last_drag = info.drag;
        return D::Wire::DragCopy;
    }

    void OnDragLeave() override
    {
        m_over = false;
        Invalidate();
    }

    bool OnDrop(const UI::DropData& data, UI::Point, uint32_t) override
    {
        m_over = false;
        Invalidate();
        if (data.granted == nullptr)
        {
            m_state.show("drop: none, " + std::to_string(data.files.size()) + " paths");
            return true;
        }
        char bytes[32] = {};
        const ssize_t got = read(data.granted->Descriptor(), bytes, sizeof(bytes) - 1);
        const bool writable = write(data.granted->Descriptor(), "x", 1) >= 0;
        std::string text(bytes, got > 0 ? static_cast<size_t>(got) : 0);
        while (!text.empty() && text.back() == '\n')
        {
            text.pop_back();
        }
        m_state.show("drop: " + text + (writable ? " writable" : " read-only") + ", " +
                     std::to_string(data.files.size()) + " paths");
        m_state.after_drop();
        return true;
    }

private:
    DropState& m_state;
    bool m_over = false;
};

class Test
{
public:
    Test(UI::Window& window, std::string log) : m_window(window), m_log(std::move(log))
    {
        auto content = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        content->SetRole(UI::Role::Window);
        content->SetLabel("Portal Test");
        content->SetSpacing(Margin);
        content->SetPadding({Margin, Margin, Margin, Margin});
        auto result = std::make_unique<UI::Label>("ready", UI::TypeRole::Body);
        m_result = result.get();
        content->Add(std::move(result));
        if (m_log.empty())
        {
            Add(*content, "Choose Open", [this] { Open(); });
            Add(*content, "Choose Save", [this] { SaveAs(); });
            Add(*content, "Write Back", [this] { Save(); });
            Add(*content, "Ask Full Access", [this] { AskFullAccess(); });
            m_window.GetRoot().SetContent(std::move(content));
            return;
        }
        m_drops.show = [this](const std::string& text) { Show(text); };
        // A replay of the drop just taken, then a drop number never given (G2).
        m_drops.after_drop = [this]
        {
            TakeAgain(false);
            TakeAgain(true);
        };
        content->Add(std::make_unique<DropZone>(m_drops));
        m_window.SetDropTypes({"txt"});
        m_window.GetRoot().SetContent(std::move(content));
    }

    void PollFullAccess()
    {
        UI::PortalError error = UI::PortalError::None;
        if (!UI::FullAccessAnswered(&error))
        {
            return;
        }
        const char* said = "failed";
        switch (error)
        {
        case UI::PortalError::None:
            said = "allowed";
            break;
        case UI::PortalError::Cancelled:
            said = "denied";
            break;
        case UI::PortalError::NotPermitted:
            said = "refused";
            break;
        default:
            break;
        }
        Show(std::string("full access: ") + said);
    }

private:
    void Add(UI::Box& content, const char* text, std::function<void()> action)
    {
        auto button = std::make_unique<UI::PushButton>(text, UI::ButtonKind::Default);
        button->SetOnActivated(std::move(action));
        content.Add(std::move(button));
    }

    void Show(const std::string& text)
    {
        if (FILE* log = m_log.empty() ? nullptr : fopen(m_log.c_str(), "a"))
        {
            fprintf(log, "portaltest: %s\n", text.c_str());
            fclose(log);
        }
        m_result->SetText(text);
    }

    void Open()
    {
        UI::FileDialogOptions options;
        options.title = "Open for the test";
        m_window.ShowOpenDialog(options,
                                [this](std::unique_ptr<UI::Document> document)
                                {
                                    if (document == nullptr)
                                    {
                                        Show("open: none");
                                        return;
                                    }
                                    std::string bytes;
                                    const UI::Document::Error error = document->Read(&bytes);
                                    Show("open: " + std::string(document->Name().Bytes()) + " " +
                                         (error == UI::Document::Error::None
                                              ? std::to_string(bytes.size())
                                              : UI::DescribeDocumentError(error)));
                                    m_document = std::move(document);
                                });
    }

    void SaveAs()
    {
        UI::FileDialogOptions options;
        options.title = "Save for the test";
        options.name = "../escape.txt";
        m_window.ShowSaveDialog(options,
                                [this](std::unique_ptr<UI::Document> document)
                                {
                                    if (document == nullptr)
                                    {
                                        Show("save as: none");
                                        return;
                                    }
                                    Show("save as: " + std::string(document->Name().Bytes()));
                                    m_document = std::move(document);
                                });
    }

    void Save()
    {
        if (m_document == nullptr)
        {
            Show("save: no document");
            return;
        }
        const UI::Document::Error error = m_document->Save(Saved);
        Show(std::string("save: ") + std::string(m_document->Name().Bytes()) + " " +
             (error == UI::Document::Error::None ? "done" : UI::DescribeDocumentError(error)));
    }

    // The answer comes when the dialog closes; only the person at a device may close it.
    void AskFullAccess()
    {
        Show(UI::AskFullAccess("portaltest") ? "full access: asking" : "full access: refused");
    }

    // A replay of the last drop, or a drop number the compositor never gave this app.
    void TakeAgain(bool forged)
    {
        const uint32_t drag = forged ? m_drops.last_drag + 100 : m_drops.last_drag;
        const int descriptor = UI::TakeDroppedFile(drag);
        Show(std::string(forged ? "forge: " : "again: ") +
             (descriptor >= 0 ? "granted" : "refused"));
        if (descriptor >= 0)
        {
            close(descriptor);
        }
    }

    UI::Window& m_window;
    std::string m_log;
    DropState m_drops;
    UI::Label* m_result = nullptr;
    std::unique_ptr<UI::Document> m_document;
};

} // namespace

int main(int argc, char** argv)
{
    if (FeatherOS::User::HelpRequested(argc, argv))
    {
        fputs(Help, stdout);
        return 0;
    }
    const bool drop = argc == 3 && strcmp(argv[1], "--drop") == 0 && argv[2][0] == '/';
    if (argc != 1 && !drop)
    {
        fputs(Usage, stderr);
        return 1;
    }
    D::SocketPeer peer;
    if (!peer.Connect(nullptr, ConnectTimeoutMs))
    {
        fprintf(stderr, "portaltest: cannot connect to the compositor: %s\n", strerror(errno));
        return 1;
    }
    D::Connection connection(&peer);
    if (!connection.Open("portaltest"))
    {
        fprintf(stderr, "portaltest: the compositor did not answer\n");
        return 1;
    }
    UI::Application application(connection);
    application.SetQuitsWithLastWindow(true);
    UI::Window* window = application.OpenWindow("Portal Test", WindowSize);
    if (window == nullptr)
    {
        fprintf(stderr, "portaltest: cannot open a window\n");
        return 1;
    }
    Test test(*window, drop ? argv[2] : "");
    application.SetTick(FullAccessPollMs, [&test] { test.PollFullAccess(); });
    return application.Run();
}
