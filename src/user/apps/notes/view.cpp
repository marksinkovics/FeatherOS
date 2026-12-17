#include "view.h"

#include "user/ui/controls/button.h"
#include "user/ui/controls/scroll_view.h"
#include "user/ui/dialog.h"
#include "user/ui/event.h"
#include "user/ui/file_dialog.h"
#include "user/ui/layout.h"

#include <unistd.h>
#include <utility>
#include <vector>

namespace FeatherOS::NotesApp
{

namespace
{

constexpr uint16_t KeyN = 49;
constexpr uint16_t KeyO = 24;
constexpr uint16_t KeyS = 31;
constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyC = 46;
constexpr uint16_t KeyV = 47;
constexpr uint16_t KeyX = 45;
constexpr int32_t Margin = 10;
constexpr size_t ViewMenu = 2;

} // namespace

namespace
{

class DropBox final : public UI::Box
{
public:
    explicit DropBox(View& view) : UI::Box(Direction::Column), m_view(view) {}

    uint32_t OnDragOver(const UI::DragInfo& info, UI::Point) override
    {
        return info.kind == Desktop::Wire::ClipboardKind::Files ? Desktop::Wire::DragCopy : 0;
    }

    bool OnDrop(const UI::DropData& data, UI::Point, uint32_t) override
    {
        return m_view.OpenDropped(data);
    }

private:
    View& m_view;
};

} // namespace

View::View(UI::Window& window, std::function<void()> finish)
    : m_window(window), m_finish(std::move(finish))
{
    Build();
    BuildMenus();
    // What a drop on the confined app may carry (drag-and-drop.md 9, G3).
    m_window.SetDropTypes({"txt", "md", "log", "conf"});
}

void View::Build()
{
    auto content = std::make_unique<DropBox>(*this);
    content->SetRole(UI::Role::Window);
    content->SetLabel("Notes");
    content->SetSpacing(Margin);
    content->SetPadding({Margin, Margin, Margin, Margin});

    auto head = std::make_unique<UI::Box>(UI::Box::Direction::Row);
    head->SetSpacing(Margin);
    auto open = std::make_unique<UI::PushButton>("Open");
    open->SetOnActivated([this] { OpenFile(); });
    head->Add(std::move(open));
    auto save = std::make_unique<UI::PushButton>("Save");
    save->SetOnActivated([this] { SaveNow([] {}); });
    head->Add(std::move(save));
    auto name = std::make_unique<UI::Label>("Untitled");
    name->SetLabel("Document name");
    UI::LayoutParams grows;
    grows.stretch = 1;
    name->SetLayout(grows);
    m_name = name.get();
    head->Add(std::move(name));
    content->Add(std::move(head));

    auto reason = std::make_unique<UI::Label>("", UI::TypeRole::Body);
    reason->SetTone(UI::Tone::Muted);
    reason->SetWrapping(true);
    reason->SetVisible(false);
    m_reason = reason.get();
    content->Add(std::move(reason));

    auto scroll = std::make_unique<UI::ScrollView>();
    scroll->SetLabel("Text");
    scroll->SetLayout(grows);
    auto area = std::make_unique<UI::TextArea>(m_window);
    area->SetLabel("Text");
    area->SetTypeRole(UI::TypeRole::Mono);
    area->SetOnChanged([this] { Edited(); });
    area->SetLineNumbers(true);
    m_area = area.get();
    scroll->SetContent(std::move(area));
    content->Add(std::move(scroll));
    m_window.GetRoot().SetContent(std::move(content));

    for (const uint8_t command : {UI::Mask(UI::Modifier::Super), UI::Mask(UI::Modifier::Control)})
    {
        m_window.AddShortcut(KeyS, command, [this] { SaveNow([] {}); });
        m_window.AddShortcut(KeyS, command | UI::Mask(UI::Modifier::Shift),
                             [this] { ChooseName([] {}); });
        m_window.AddShortcut(KeyO, command, [this] { OpenFile(); });
        m_window.AddShortcut(KeyN, command, [this] { NewDocument(); });
    }
}

void View::BuildMenus()
{
    UI::MenuModel* file = m_menus.AddMenu("File");
    file->AddItem("New", [this] { NewDocument(); }).shortcut = "Super+N";
    file->AddItem("Open...", [this] { OpenFile(); }).shortcut = "Super+O";
    file->AddItem("Save", [this] { SaveNow([] {}); }).shortcut = "Super+S";
    file->AddItem("Save As...", [this] { ChooseName([] {}); }).shortcut = "Super+Shift+S";
    file->AddSeparator();
    file->AddItem("Close", [this] { RequestClose(); }).shortcut = "Super+W";
    UI::MenuModel* edit = m_menus.AddMenu("Edit");
    edit->AddItem("Cut", [this] { EditKey(KeyX); }).shortcut = "Ctrl+X";
    edit->AddItem("Copy", [this] { EditKey(KeyC); }).shortcut = "Ctrl+C";
    edit->AddItem("Paste", [this] { EditKey(KeyV); }).shortcut = "Ctrl+V";
    edit->AddSeparator();
    edit->AddItem("Select All", [this] { EditKey(KeyA); }).shortcut = "Ctrl+A";
    UI::MenuModel* view = m_menus.AddMenu("View");
    view->AddCheckItem("Line Numbers", true, [this] { SetLineNumbers(!m_area->LineNumbers()); });
    view->AddCheckItem("Word Wrap", true, [this] { SetWordWrap(!m_area->Wrapping()); });
}

void View::SetLineNumbers(bool shown)
{
    m_area->SetLineNumbers(shown);
    m_menus.MenuAt(ViewMenu).At(0).checked = shown;
    MenusChanged();
}

void View::SetWordWrap(bool wrap)
{
    m_area->SetWrapping(wrap);
    m_menus.MenuAt(ViewMenu).At(1).checked = wrap;
    MenusChanged();
}

void View::SetOpensWindow(std::function<bool(std::unique_ptr<UI::Document>&)> opener)
{
    m_open_window = std::move(opener);
}

bool View::Pristine() const
{
    return !m_model.HasDocument() && !m_model.Changed();
}

void View::Adopt(std::unique_ptr<UI::Document> document)
{
    Place(std::move(document));
}

void View::SetOnMenusChanged(std::function<void()> callback)
{
    m_on_menus_changed = std::move(callback);
}

void View::MenusChanged()
{
    if (m_on_menus_changed)
    {
        m_on_menus_changed();
    }
}

void View::EditKey(uint16_t code)
{
    UI::KeyEvent event;
    event.code = code;
    event.modifiers = UI::Mask(UI::Modifier::Control);
    m_area->OnKey(event);
}

const UI::MenuBarModel& View::Menus() const
{
    return m_menus;
}

Model& View::GetModel()
{
    return m_model;
}

UI::TextArea& View::Area()
{
    return *m_area;
}

void View::Start(std::unique_ptr<UI::Document> document)
{
    if (document != nullptr)
    {
        Opened(std::move(document));
    }
    else
    {
        Refresh();
    }
    m_window.SetFocus(m_area);
}

void View::Refresh()
{
    std::string label = m_model.Name();
    if (m_model.Changed())
    {
        label += " - edited";
    }
    m_name->SetText(label);
    m_area->SetReadOnly(m_model.ReadOnly());
    m_markdown.Reset();
    const bool markdown = IsMarkdownName(m_model.Name());
    if (markdown != m_highlighting)
    {
        m_highlighting = markdown;
        m_area->SetStyler(markdown ? UI::TextArea::Styler(
                                         [this](const std::string& text, size_t begin, size_t end,
                                                std::vector<UI::TextArea::StyleSpan>& spans)
                                         { m_markdown.Style(text, begin, end, spans); })
                                   : UI::TextArea::Styler());
    }
    const char* reason = Model::DescribeReason(m_model.Reason());
    m_reason->SetText(reason);
    m_reason->SetVisible(m_model.ReadOnly());
}

void View::Edited()
{
    m_model.Edit(m_area->Text());
    Refresh();
}

void View::Failed(const char* title, const char* sentence)
{
    m_window.ShowAlert(title, sentence, {UI::DialogButton{"OK", UI::ButtonKind::Primary, {}}},
                       UI::AlertType::Error);
}

void View::Guard(const std::function<void()>& proceed)
{
    if (!m_model.NeedsCloseQuestion())
    {
        proceed();
        return;
    }
    const auto answer = [this, proceed](CloseAnswer chosen)
    {
        const CloseOutcome outcome = m_model.Answer(chosen);
        if (outcome.next == CloseOutcome::Next::Proceed)
        {
            Refresh();
            proceed();
        }
        else if (outcome.next == CloseOutcome::Next::NeedsName)
        {
            ChooseName(proceed);
        }
        else if (outcome.error != UI::Document::Error::None)
        {
            Refresh();
            Failed("The text was not saved", UI::DescribeDocumentError(outcome.error));
        }
    };
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Save", UI::ButtonKind::Primary, [answer] { answer(CloseAnswer::Save); }});
    buttons.push_back(
        {"Don't Save", UI::ButtonKind::Destructive, [answer] { answer(CloseAnswer::DontSave); }});
    buttons.push_back({"Cancel", UI::ButtonKind::Default, {}});
    m_window.ShowDialog("Save changes to " + m_model.Name() + "?",
                        "Your changes are lost if you do not save them.", std::move(buttons), {});
}

void View::SaveNow(const std::function<void()>& proceed)
{
    const SaveOutcome outcome = m_model.Save();
    if (outcome.step == SaveOutcome::Step::NeedsName)
    {
        ChooseName(proceed);
        return;
    }
    Refresh();
    if (outcome.step == SaveOutcome::Step::Failed)
    {
        Failed("The text was not saved", UI::DescribeDocumentError(outcome.error));
        return;
    }
    proceed();
}

void View::ChooseName(const std::function<void()>& proceed)
{
    UI::FileDialogOptions options;
    options.title = "Save As";
    options.name = m_model.HasDocument() ? m_model.Name() : "untitled.txt";
    m_window.ShowSaveDialog(options,
                            [this, proceed](std::unique_ptr<UI::Document> target)
                            {
                                if (target == nullptr)
                                {
                                    return;
                                }
                                const SaveOutcome outcome = m_model.SaveAs(std::move(target));
                                Refresh();
                                if (outcome.step == SaveOutcome::Step::Failed)
                                {
                                    Failed("The text was not saved",
                                           UI::DescribeDocumentError(outcome.error));
                                    return;
                                }
                                proceed();
                            });
}

void View::NewDocument()
{
    if (m_open_window)
    {
        std::unique_ptr<UI::Document> none;
        if (m_open_window(none))
        {
            return;
        }
    }
    if (!Pristine())
    {
        Guard([this] { Fresh(); });
    }
}

// A window that holds something keeps it: the document goes to a window of its own, and only
// where none can be made does it replace the text, after the question.
void View::Place(std::unique_ptr<UI::Document> document)
{
    if (!Pristine() && m_open_window && m_open_window(document))
    {
        return;
    }
    auto held = std::make_shared<std::unique_ptr<UI::Document>>(std::move(document));
    Guard([this, held] { Opened(std::move(*held)); });
}

void View::OpenFile()
{
    UI::FileDialogOptions options;
    options.title = "Open";
    m_window.ShowOpenDialog(options,
                            [this](std::unique_ptr<UI::Document> document)
                            {
                                if (document != nullptr)
                                {
                                    Place(std::move(document));
                                }
                            });
}

bool View::OpenDropped(const UI::DropData& data)
{
    if (m_window.DialogOpen())
    {
        return false;
    }
    std::unique_ptr<UI::Document> document;
    if (data.granted != nullptr)
    {
        // No claim: held and read-only, so a save asks where (G4).
        document =
            UI::DocumentFactory::FromHeld(dup(data.granted->Descriptor()), data.granted->Name());
    }
    else
    {
        for (const UI::FileListEntry& entry : data.files)
        {
            if (UI::FileStillThere(entry))
            {
                document = UI::DocumentFactory::FromPath(entry.path, false);
                break;
            }
        }
    }
    if (document == nullptr)
    {
        return false;
    }
    Place(std::move(document));
    return true;
}

void View::Opened(std::unique_ptr<UI::Document> document)
{
    const Opening opening = m_model.Open(std::move(document));
    if (opening.result == Opening::Result::TooLarge || opening.result == Opening::Result::HasNul ||
        opening.result == Opening::Result::Unreadable)
    {
        Failed("The file was not opened", Model::Describe(opening));
        return;
    }
    m_area->SetText(m_model.Text());
    m_area->SetCaret(0);
    Refresh();
}

void View::Fresh()
{
    m_model.New();
    m_area->SetText("");
    Refresh();
}

void View::RequestClose()
{
    Guard(m_finish);
}

bool View::OnQuitRequested()
{
    if (!m_model.NeedsCloseQuestion())
    {
        return true;
    }
    // A question or a file dialog already up is the answer's way.
    if (!m_window.DialogOpen())
    {
        RequestClose();
    }
    return false;
}

} // namespace FeatherOS::NotesApp
