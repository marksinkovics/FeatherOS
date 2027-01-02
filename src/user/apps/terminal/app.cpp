#include "user/apps/terminal/app.h"

#include <algorithm>
#include <utility>
#include <vector>

#include "user/desktop/client/peer.h"
#include "user/text/foreign.h"
#include "user/ui/clipboard.h"
#include "user/ui/dialog.h"
#include "user/ui/glyph_ids.h"
#include "user/vt/keys.h"
#include "user/vt/paste.h"
#include "user/vt/scrollback.h"

namespace FeatherOS::Apps::Terminal
{

namespace
{

constexpr uint16_t KeyA = 30;
constexpr uint16_t KeyC = 46;
constexpr uint16_t KeyK = 37;
constexpr uint16_t KeyN = 49;
constexpr uint16_t KeyV = 47;
constexpr uint16_t KeyW = 17;
constexpr uint16_t KeyPageUp = 104;
constexpr uint16_t KeyPageDown = 109;
constexpr uint32_t MinimumRows = 4;
constexpr uint32_t MinimumColumns = 20;
constexpr size_t TitleBytes = 127;
constexpr size_t NameBytes = 40;

constexpr uint8_t Super = UI::Mask(UI::Modifier::Super);
constexpr uint8_t ControlShift = UI::Mask(UI::Modifier::Control) | UI::Mask(UI::Modifier::Shift);

uint8_t Significant(uint8_t modifiers)
{
    return modifiers & ~UI::Mask(UI::Modifier::CapsLock);
}

void AppendUtf8(std::string* out, char32_t code_point)
{
    if (code_point < 0x80)
    {
        out->push_back(static_cast<char>(code_point));
    }
    else if (code_point < 0x800)
    {
        out->push_back(static_cast<char>(0xC0 | (code_point >> 6)));
        out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    }
    else if (code_point < 0x10000)
    {
        out->push_back(static_cast<char>(0xE0 | (code_point >> 12)));
        out->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    }
    else
    {
        out->push_back(static_cast<char>(0xF0 | (code_point >> 18)));
        out->push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
        out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
    }
}

bool IsModifierKey(uint16_t code)
{
    // Control, Shift, Alt and Super of both sides, and the three locks.
    constexpr uint16_t Codes[] = {29, 97, 42, 54, 56, 100, 125, 126, 58, 69, 70};
    return std::find(std::begin(Codes), std::end(Codes), code) != std::end(Codes);
}

} // namespace

TerminalView::TerminalView(Emulator& emulator, App& app)
    : GridView(emulator), m_emulator(emulator), m_app(app)
{
}

void TerminalView::Paint(Graphics::Canvas& canvas, const UI::PaintContext& context)
{
    GridView::Paint(canvas, context);
    if (m_drop_over)
    {
        canvas.StrokeRoundedRectangle({0, 0, Bounds().width, Bounds().height}, 0, Px(3),
                                      context.theme.accent);
    }
}

uint32_t TerminalView::OnDragOver(const UI::DragInfo&, UI::Point)
{
    if (m_app.Ended())
    {
        return 0;
    }
    if (!m_drop_over)
    {
        m_drop_over = true;
        Invalidate();
    }
    return Desktop::Wire::DragCopy;
}

void TerminalView::OnDragLeave()
{
    m_drop_over = false;
    Invalidate();
}

bool TerminalView::OnDrop(const UI::DropData& data, UI::Point, uint32_t)
{
    return data.kind == Desktop::Wire::ClipboardKind::Files
               ? m_app.DropFiles(data.files)
               : m_app.DropText(data.text, data.restricted);
}

bool TerminalView::OnKey(const UI::KeyEvent& event)
{
    if (event.action == UI::KeyAction::Release)
    {
        return true;
    }
    const uint8_t modifiers = Significant(event.modifiers);
    if ((modifiers & Super) != 0)
    {
        return false;
    }
    if (modifiers == ControlShift && event.code == KeyC)
    {
        m_app.Copy();
        return true;
    }
    if (modifiers == ControlShift && event.code == KeyV)
    {
        m_app.Paste();
        return true;
    }
    if (modifiers == UI::Mask(UI::Modifier::Shift) &&
        (event.code == KeyPageUp || event.code == KeyPageDown))
    {
        const auto page = static_cast<int32_t>(std::max<uint32_t>(m_emulator.Rows(), 2) - 1);
        ScrollBy(event.code == KeyPageUp ? page : -page);
        return true;
    }
    if (m_app.Ended())
    {
        // A modifier alone may be the start of a copy or a scroll.
        if (!IsModifierKey(event.code))
        {
            m_app.RequestClose();
        }
        return true;
    }
    char bytes[Vt::MaximumKeyBytes];
    const size_t length = Vt::EncodeKey(event.code, event.modifiers, bytes);
    if (length == 0)
    {
        return false;
    }
    m_app.Type(bytes, length);
    return true;
}

bool TerminalView::OnText(char32_t code_point)
{
    if (m_app.Ended())
    {
        m_app.RequestClose();
        return true;
    }
    std::string bytes;
    AppendUtf8(&bytes, code_point);
    m_app.Type(bytes.data(), bytes.size());
    return true;
}

bool TerminalView::OnCommit(std::string_view text)
{
    if (m_app.Ended())
    {
        return true;
    }
    m_app.Type(text.data(), text.size());
    return true;
}

void TerminalView::ScrollTo(int32_t y)
{
    const int32_t height = std::max(Bounds().height, 1);
    const int64_t history = m_emulator.History().Rows();
    const int64_t fraction = std::clamp<int64_t>(y, 0, height);
    const int64_t wanted = history - (fraction * history + height / 2) / height;
    ScrollBy(static_cast<int32_t>(wanted - Offset()));
}

bool TerminalView::OnPointer(const UI::PointerEvent& event)
{
    switch (event.kind)
    {
    case UI::PointerKind::Scroll:
        ScrollBy(-event.scroll_y * static_cast<int32_t>(App::WheelLines));
        return true;
    case UI::PointerKind::Press:
    {
        if (event.button != UI::Button::Left)
        {
            return false;
        }
        if (event.position.x >= Bounds().width - ScrollbarWidth)
        {
            m_scrolling = true;
            ScrollTo(event.position.y);
            return true;
        }
        Vt::Position at;
        PositionAt(event.position, &at);
        const Vt::Unit unit = event.click_count >= 3   ? Vt::Unit::Row
                              : event.click_count == 2 ? Vt::Unit::Word
                                                       : Vt::Unit::Cell;
        const Vt::Transcript transcript(m_emulator.History(), m_emulator.Screen(),
                                        m_emulator.Rows(), m_emulator.Columns());
        m_app.GetSelection().Start(at, unit, transcript);
        m_dragging = true;
        SelectionChanged();
        return true;
    }
    case UI::PointerKind::Move:
        if (m_scrolling)
        {
            ScrollTo(event.position.y);
        }
        else if (m_dragging)
        {
            Vt::Position at;
            PositionAt(event.position, &at);
            const Vt::Transcript transcript(m_emulator.History(), m_emulator.Screen(),
                                            m_emulator.Rows(), m_emulator.Columns());
            m_app.GetSelection().Extend(at, transcript);
            SelectionChanged();
        }
        return m_scrolling || m_dragging;
    case UI::PointerKind::Release:
        m_dragging = false;
        m_scrolling = false;
        return true;
    case UI::PointerKind::Cancel:
        m_dragging = false;
        m_scrolling = false;
        return false;
    default:
        return false;
    }
}

void TerminalView::Arrange(const UI::Rectangle& bounds)
{
    GridView::Arrange(bounds);
    m_app.CellsChanged();
}

App::App(UI::Window& window, Session& session, Emulator& emulator, Services& services,
         std::function<void()> finish, Mode mode)
    : m_window(window), m_session(session), m_emulator(emulator), m_services(services),
      m_finish(std::move(finish)), m_mode(mode)
{
    auto view = std::make_unique<TerminalView>(emulator, *this);
    m_view = view.get();
    m_view->SetSelection(&m_selection);
    if (m_mode == Mode::Window)
    {
        m_window.GetRoot().SetContent(std::move(view));
        BuildMenus();
        m_window.AddShortcut(KeyC, Super, [this] { Copy(); });
        m_window.AddShortcut(KeyV, Super, [this] { Paste(); });
        m_window.AddShortcut(KeyA, Super, [this] { SelectAll(); });
        m_window.AddShortcut(KeyK, Super, [this] { ClearScrollback(); });
        m_window.AddShortcut(KeyN, Super, [this] { NewWindow(); });
        m_window.AddShortcut(KeyW, Super, [this] { RequestClose(); });
    }
    else
    {
        m_owned_view = std::move(view);
    }
    m_timer = m_window.AddRepeating(TickMs, [this] { Tick(); });
}

App::~App()
{
    m_window.CancelTimer(m_timer);
    if (m_resize_timer != 0)
    {
        m_window.CancelTimer(m_resize_timer);
    }
    UI::Clipboard::Cancel(this);
}

std::unique_ptr<TerminalView> App::TakeView()
{
    return std::move(m_owned_view);
}

void App::BuildMenus()
{
    UI::MenuModel* terminal = m_menus.AddMenu("Terminal");
    terminal->AddItem("About Terminal", [this] { About(); });
    terminal->AddSeparator();
    terminal->AddItem("Quit", [this] { RequestClose(); });
    UI::MenuModel* shell = m_menus.AddMenu("Shell");
    shell->AddItem("New Window", [this] { NewWindow(); }).shortcut = "Super+N";
    shell->AddItem("Close", [this] { RequestClose(); }).shortcut = "Super+W";
    UI::MenuModel* edit = m_menus.AddMenu("Edit");
    edit->AddItem("Copy", [this] { Copy(); }).shortcut = "Super+C";
    edit->AddItem("Paste", [this] { Paste(); }).shortcut = "Super+V";
    edit->AddItem("Select All", [this] { SelectAll(); }).shortcut = "Super+A";
    edit->AddItem("Clear Scrollback", [this] { ClearScrollback(); }).shortcut = "Super+K";
}

void App::About()
{
    m_window.ShowAlert("About Terminal", "A terminal for the shell, in a window of the desktop.",
                       {UI::DialogButton{"OK", UI::ButtonKind::Primary, {}}}, UI::AlertType::Info);
}

void App::Start(std::string_view note)
{
    m_started = true;
    m_session.Start();
    m_session.TypeNote(note);
    m_focused = m_mode == Mode::Embedded || m_window.SetFocus(m_view);
    Changed();
}

const UI::MenuBarModel& App::Menus() const
{
    return m_menus;
}

TerminalView& App::View()
{
    return *m_view;
}

Vt::Selection& App::GetSelection()
{
    return m_selection;
}

const Vt::Selection& App::GetSelection() const
{
    return m_selection;
}

bool App::Ended() const
{
    return m_session.GetState() != Session::State::Running;
}

void App::SetOnInterest(std::function<void(uint32_t interest)> callback)
{
    m_on_interest = std::move(callback);
}

uint32_t App::Interest() const
{
    return (m_session.HungUp() ? 0 : Desktop::Peer::Readable) |
           (m_session.WantsWrite() && !m_session.HungUp() ? Desktop::Peer::Writable : 0);
}

void App::Changed()
{
    if (m_on_interest)
    {
        m_on_interest(Interest());
    }
}

void App::Serve()
{
    const size_t fed = m_session.Pump();
    m_session.Flush();
    if (fed > 0)
    {
        m_dirty = true;
        m_busy = true;
        const Vt::Transcript transcript(m_emulator.History(), m_emulator.Screen(),
                                        m_emulator.Rows(), m_emulator.Columns());
        m_selection.Dropped(transcript.FirstLine());
        m_view->Update();
        UpdateTitle();
    }
    Changed();
}

void App::UpdateTitle()
{
    const std::string& title = m_emulator.Title();
    if (title == m_title)
    {
        return;
    }
    m_title = title;
    m_services.SetTitle(title.empty() ? std::string("Terminal")
                                      : std::string(Text::Foreign(title, TitleBytes).Bytes()));
}

void App::Type(const char* bytes, size_t length)
{
    if (!m_selection.Empty())
    {
        m_selection.Clear();
        m_view->SelectionChanged();
    }
    m_view->ScrollToEnd();
    m_session.Type(bytes, length);
    m_view->Update();
    Changed();
}

void App::Copy()
{
    if (m_selection.Empty())
    {
        return;
    }
    const Vt::Transcript transcript(m_emulator.History(), m_emulator.Screen(), m_emulator.Rows(),
                                    m_emulator.Columns());
    const std::string text = m_selection.Text(transcript);
    if (!text.empty())
    {
        UI::Clipboard::Set(text);
    }
}

void App::Paste()
{
    if (Ended())
    {
        return;
    }
    const std::optional<std::string> now =
        UI::Clipboard::Ask(this, [this](const std::string& text) { PasteText(text); });
    if (now)
    {
        PasteText(*now);
    }
}

void App::PasteText(const std::string& text)
{
    if (m_session.Paste(text))
    {
        m_view->ScrollToEnd();
        Changed();
    }
}

bool App::DropText(std::string_view text, bool restricted)
{
    const std::string typed = DroppedText(text, m_emulator.Screen().BracketedPaste());
    if (Ended() || typed.empty())
    {
        return false;
    }
    if (restricted && typed.find_first_of("\r\n") != std::string::npos)
    {
        m_window.ShowToast(UI::GlyphId::Term, "Drop refused",
                           "That app may not drop several lines here");
        return false;
    }
    if (!m_session.Paste(typed))
    {
        return false;
    }
    m_view->ScrollToEnd();
    Changed();
    return true;
}

bool App::DropFiles(const std::vector<UI::FileListEntry>& files)
{
    std::string line;
    for (const UI::FileListEntry& entry : files)
    {
        // The shell knows only double quotes and has no escape, and the paste filter would
        // rewrite bytes that are not text into the name of another file.
        std::vector<char> filtered(Vt::PasteCapacity(entry.path.size()));
        const size_t length = Vt::FilterPaste(entry.path.data(), entry.path.size(), false,
                                              filtered.data(), filtered.size());
        if (!UI::FileStillThere(entry) || entry.path.find_first_of("\"\r\n") != std::string::npos ||
            std::string_view(filtered.data(), length) != entry.path)
        {
            m_window.ShowToast(UI::GlyphId::Term, "Drop refused",
                               "A file changed or its name cannot be typed");
            return false;
        }
        line += '"' + entry.path + "\" ";
    }
    return DropText(line, false);
}

void App::SelectAll()
{
    const Vt::Transcript transcript(m_emulator.History(), m_emulator.Screen(), m_emulator.Rows(),
                                    m_emulator.Columns());
    m_selection.SelectAll(transcript);
    m_view->SelectionChanged();
}

void App::ClearScrollback()
{
    m_emulator.History().Clear();
    m_selection.Clear();
    m_view->ScrollToEnd();
    m_view->Invalidate();
}

void App::NewWindow()
{
    if (!m_services.NewWindow())
    {
        m_window.ShowToast(UI::GlyphId::Term, "No new window",
                           "The desktop did not start another Terminal");
    }
}

void App::RequestClose()
{
    if (m_closing || m_window.DialogOpen())
    {
        return;
    }
    if (m_session.GetState() != Session::State::Running || m_session.ShellInForeground())
    {
        m_closing = true;
        m_finish();
        return;
    }
    const std::string name(Text::Foreign(m_session.ForegroundName(), NameBytes).Bytes());
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Close", UI::ButtonKind::Destructive, [this]
                       {
                           m_closing = true;
                           m_finish();
                       }});
    buttons.push_back({"Cancel", UI::ButtonKind::Default, {}});
    m_window.ShowDialog("Close and end " + (name.empty() ? std::string("the program") : name) + "?",
                        "The program running in this window will end.", std::move(buttons), {});
}

void App::CellsChanged()
{
    if (m_resize_timer == 0)
    {
        m_resize_timer = m_window.AddTimer(0,
                                           [this]
                                           {
                                               m_resize_timer = 0;
                                               Resized();
                                           });
    }
}

void App::Resized()
{
    const UI::Rectangle bounds = m_view->Bounds();
    const UI::Size cells = GridView::CellsFor({bounds.width, bounds.height}, m_view->Scale());
    const uint32_t rows = std::clamp<uint32_t>(static_cast<uint32_t>(cells.height), MinimumRows,
                                               Emulator::MaximumRows);
    const uint32_t columns = std::clamp<uint32_t>(static_cast<uint32_t>(cells.width),
                                                  MinimumColumns, Emulator::MaximumColumns);
    if (rows == m_emulator.Rows() && columns == m_emulator.Columns())
    {
        return;
    }
    m_selection.Clear();
    m_session.Resize(rows, columns);
    m_view->ScrollToEnd();
    m_view->Invalidate();
    m_dirty = true;
}

std::string App::ScreenText() const
{
    const Vt::Transcript transcript(m_emulator.History(), m_emulator.Screen(), m_emulator.Rows(),
                                    m_emulator.Columns());
    const uint64_t top = transcript.ScreenLine();
    Vt::Selection whole;
    whole.Start({top, 0}, Vt::Unit::Row, transcript);
    whole.Extend({top + m_emulator.Rows() - 1, 0}, transcript);
    std::string text = whole.Text(transcript);
    while (!text.empty() && text.back() == '\n')
    {
        text.pop_back();
    }
    return text;
}

void App::Tick()
{
    if (!m_focused)
    {
        m_focused = m_window.SetFocus(m_view);
    }
    const Session::State before = m_session.GetState();
    m_session.CheckExit();
    if (m_session.GetState() != before)
    {
        m_dirty = true;
    }
    if (m_session.GetState() == Session::State::Closed && !m_closing)
    {
        m_closing = true;
        m_finish();
        return;
    }
    if (m_session.GetState() != Session::State::Running)
    {
        m_view->Update();
    }
    if (m_busy)
    {
        m_busy = false;
    }
    else if (m_dirty)
    {
        m_dirty = false;
        m_services.LogScreen(ScreenText());
    }
    Changed();
}

} // namespace FeatherOS::Apps::Terminal
