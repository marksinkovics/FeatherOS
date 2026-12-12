#include "user/command_line.h"
#include "user/desktop/client/connection.h"
#include "user/desktop/client/socket_peer.h"
#include "user/ui/application.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/document.h"
#include "user/ui/layout.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <memory>
#include <string>
#include <utility>

namespace
{

namespace D = FeatherOS::Desktop;
namespace UI = FeatherOS::UI;

constexpr char Usage[] = "usage: portaltest\n";
constexpr char Help[] =
    "usage: portaltest\n"
    "A confined test app (docs/design/security-S8.md, T32): its window has the buttons Open,\n"
    "Save As (suggesting the name ../escape.txt) and Save, and a line of what the portal "
    "answered.\n"
    "Meant to be driven by uitest through the portal's dialog.\n";

constexpr int ConnectTimeoutMs = 2000;
constexpr UI::Size WindowSize = {420, 260};
constexpr int32_t Margin = 12;
constexpr char Saved[] = "portal-saved";

class Test
{
public:
    explicit Test(UI::Window& window) : m_window(window)
    {
        auto content = std::make_unique<UI::Box>(UI::Box::Direction::Column);
        content->SetRole(UI::Role::Window);
        content->SetLabel("Portal Test");
        content->SetSpacing(Margin);
        content->SetPadding({Margin, Margin, Margin, Margin});
        auto result = std::make_unique<UI::Label>("ready", UI::TypeRole::Body);
        m_result = result.get();
        content->Add(std::move(result));
        Add(*content, "Choose Open", [this] { Open(); });
        Add(*content, "Choose Save", [this] { SaveAs(); });
        Add(*content, "Write Back", [this] { Save(); });
        m_window.GetRoot().SetContent(std::move(content));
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

    UI::Window& m_window;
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
    if (argc > 1)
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
    Test test(*window);
    return application.Run();
}
