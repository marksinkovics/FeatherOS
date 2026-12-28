#include "debug_panel.h"

#include <algorithm>
#include <stdio.h>

namespace FeatherOS::CodeApp
{

namespace
{

constexpr int32_t Margin = 6;
constexpr uint32_t PollMs = 50;
constexpr int IdleTicks = 4;

std::string BaseName(const std::string& path)
{
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string Hex(uint64_t value)
{
    char text[24];
    snprintf(text, sizeof(text), "0x%llx", static_cast<unsigned long long>(value));
    return text;
}

} // namespace

DebugPanel::DebugPanel(UI::Window& window, Hooks hooks)
    : m_window(window), m_hooks(std::move(hooks)),
      m_session([this]() -> std::unique_ptr<Editor::DebugBackend>
                { return m_backend_factory ? m_backend_factory(m_argv, m_folder) : nullptr; })
{
    const Editor::ValueTree::Source source =
        [this](const std::string& expression, size_t first, size_t limit,
               std::vector<Editor::DebugValue>* rows, size_t* total)
    { return m_session.Children(expression, first, limit, rows, total); };
    m_locals_tree.SetSource(source);
    m_watch_tree.SetSource(source);
}

std::unique_ptr<UI::Box> DebugPanel::BuildBody()
{
    using Direction = UI::Box::Direction;
    UI::LayoutParams grows;
    grows.stretch = 1;
    UI::LayoutParams centered;
    centered.align = UI::Align::Center;

    auto body = std::make_unique<UI::Box>(Direction::Column);
    body->SetLayout(grows);
    body->SetSpacing(Margin / 2);
    body->SetLabel("Debug");

    auto toolbar = std::make_unique<UI::Box>(Direction::Row);
    toolbar->SetSpacing(Margin);
    auto button =
        [&](UI::PushButton*& slot, const char* text, const char* tip, std::function<void()> action)
    {
        auto made = std::make_unique<UI::PushButton>(text);
        made->SetTip(tip);
        made->SetOnActivated(std::move(action));
        made->SetLayout(centered);
        slot = made.get();
        toolbar->Add(std::move(made));
    };
    button(m_continue, "Continue", "Continue (F5)", [this] { Continue(); });
    button(m_over, "Step Over", "Step Over (F10)", [this] { StepOver(); });
    button(m_into, "Step Into", "Step Into (F11)", [this] { StepInto(); });
    button(m_finish, "Finish", "Step Out (Shift+F11)", [this] { Finish(); });
    button(m_stop, "Stop", "Stop (Shift+F5)", [this] { Stop(); });
    button(m_restart, "Restart", "Restart (Super+Shift+F5)",
           [this]
           {
               std::string error;
               Restart(&error);
           });
    auto registers = std::make_unique<UI::CheckBox>("Registers");
    registers->SetOnToggled([this](bool on) { ShowRegisters(on); });
    registers->SetLayout(centered);
    m_registers_toggle = registers.get();
    toolbar->Add(std::move(registers));
    auto status = std::make_unique<UI::Label>("Not running", UI::TypeRole::Body);
    status->SetTone(UI::Tone::Muted);
    status->SetLayout(centered);
    m_status = status.get();
    toolbar->Add(std::move(status));
    body->Add(std::move(toolbar));
    auto detail = std::make_unique<UI::Label>("", UI::TypeRole::Body);
    detail->SetTone(UI::Tone::Muted);
    m_detail = detail.get();
    body->Add(std::move(detail));

    auto columns = std::make_unique<UI::Box>(Direction::Row);
    columns->SetLayout(grows);
    columns->SetSpacing(Margin);

    auto column = [&](const char* title, UI::Label** title_slot)
    {
        auto box = std::make_unique<UI::Box>(Direction::Column);
        box->SetLayout(grows);
        auto label = std::make_unique<UI::Label>(title, UI::TypeRole::Body);
        label->SetTone(UI::Tone::Muted);
        if (title_slot != nullptr)
        {
            *title_slot = label.get();
        }
        box->Add(std::move(label));
        return box;
    };
    auto list = [&](UI::ListView*& slot, UI::ScrollView*& scroll_slot, const char* label)
    {
        auto scroll = std::make_unique<UI::ScrollView>();
        scroll->SetLabel(label);
        scroll->SetLayout(grows);
        auto view = std::make_unique<UI::ListView>(m_window);
        view->SetLabel(label);
        slot = view.get();
        scroll->SetContent(std::move(view));
        scroll_slot = scroll.get();
        return scroll;
    };

    UI::ScrollView* stack_scroll = nullptr;
    auto stack_column = column("Call Stack", nullptr);
    stack_column->Add(list(m_stack, stack_scroll, "Call Stack"));
    m_stack->SetOnChanged(
        [this](size_t row)
        {
            if (!m_filling)
            {
                m_session.SelectFrame(row);
                Poll();
            }
        });
    columns->Add(std::move(stack_column));

    auto variables_column = column("Variables", &m_variables_title);
    variables_column->Add(list(m_variables, m_variables_scroll, "Variables"));
    variables_column->Add(list(m_registers, m_registers_scroll, "Registers"));
    m_registers_scroll->SetVisible(false);
    m_variables->SetOnActivated([this](size_t row) { Activate(m_locals_tree, *m_variables, row); });
    columns->Add(std::move(variables_column));

    UI::ScrollView* watch_scroll = nullptr;
    auto watch_column = column("Watch", nullptr);
    watch_column->Add(list(m_watches, watch_scroll, "Watch"));
    m_watches->SetOnActivated([this](size_t row) { Activate(m_watch_tree, *m_watches, row); });
    auto watch_row = std::make_unique<UI::Box>(Direction::Row);
    watch_row->SetSpacing(Margin / 2);
    auto watch_input = std::make_unique<UI::TextField>(m_window);
    watch_input->SetLabel("Watch expression");
    watch_input->SetPlaceholder("Add a watch expression");
    watch_input->SetLayout(grows);
    watch_input->SetOnActivated(
        [this]
        {
            if (AddWatch(m_watch_input->Text()))
            {
                m_watch_input->SetText("");
            }
        });
    m_watch_input = watch_input.get();
    watch_row->Add(std::move(watch_input));
    auto remove = std::make_unique<UI::PushButton>("Remove");
    remove->SetTip("Remove the selected watch");
    remove->SetOnActivated([this] { RemoveSelectedWatch(); });
    m_watch_remove = remove.get();
    watch_row->Add(std::move(remove));
    watch_column->Add(std::move(watch_row));
    columns->Add(std::move(watch_column));

    auto output_column = column("Output", nullptr);
    auto output_scroll = std::make_unique<UI::ScrollView>();
    output_scroll->SetLabel("Program output");
    output_scroll->SetLayout(grows);
    auto output = std::make_unique<UI::CodeView>(m_window);
    output->SetLabel("Program output");
    output->SetReadOnly(true);
    output->SetShowGutter(false);
    output->SetDocument(&m_output_doc);
    m_output = output.get();
    output_scroll->SetContent(std::move(output));
    m_output_scroll = output_scroll.get();
    output_column->Add(std::move(output_scroll));
    auto input = std::make_unique<UI::TextField>(m_window);
    input->SetLabel("Program input");
    input->SetPlaceholder("Send a line to the program");
    input->SetOnActivated([this] { SendInput(); });
    m_input = input.get();
    output_column->Add(std::move(input));
    columns->Add(std::move(output_column));
    body->Add(std::move(columns));
    UpdateButtons();
    return body;
}

void DebugPanel::SetBackendFactory(BackendFactory factory)
{
    m_backend_factory = std::move(factory);
}

void DebugPanel::SetLaunchNote(const std::string& text)
{
    m_detail_prefix = text;
    m_detail->SetText(text);
}

bool DebugPanel::Begin(std::vector<std::string> argv, const std::string& folder, std::string* error)
{
    m_argv = std::move(argv);
    m_folder = folder;
    if (!(m_session.Active() ? m_session.Restart(error) : m_session.Start(error)))
    {
        return false;
    }
    m_shown_output = SIZE_MAX;
    m_shown_generation = 0;
    m_was_stopped = false;
    m_locals_tree.ResetBaseline();
    m_watch_tree.ResetBaseline();
    StartTimer();
    if (m_hooks.reveal)
    {
        m_hooks.reveal();
    }
    Refresh();
    return true;
}

bool DebugPanel::Restart(std::string* error)
{
    if (m_argv.empty())
    {
        *error = "nothing was run yet";
        return false;
    }
    const bool started = m_session.Restart(error);
    m_shown_output = SIZE_MAX;
    m_shown_generation = 0;
    m_was_stopped = false;
    m_locals_tree.ResetBaseline();
    m_watch_tree.ResetBaseline();
    StartTimer();
    Refresh();
    return started;
}

void DebugPanel::Stop()
{
    m_session.Stop();
    StartTimer();
    Poll();
}

bool DebugPanel::Continue()
{
    const bool done = m_session.Continue();
    Refresh();
    return done;
}

bool DebugPanel::StepOver()
{
    const bool done = m_session.StepOver();
    Refresh();
    return done;
}

bool DebugPanel::StepInto()
{
    const bool done = m_session.StepInto();
    Refresh();
    return done;
}

bool DebugPanel::Finish()
{
    const bool done = m_session.Finish();
    Refresh();
    return done;
}

bool DebugPanel::RunToCursor(const std::string& file, size_t line)
{
    const bool done = m_session.RunToCursor(file, line);
    Refresh();
    return done;
}

void DebugPanel::SetBreakpoints(std::vector<Editor::DebugLocation> breakpoints)
{
    m_session.SetBreakpoints(std::move(breakpoints));
}

bool DebugPanel::Active() const
{
    return m_session.Active();
}

bool DebugPanel::CanStart() const
{
    return !m_session.Active();
}

Editor::DebugSession& DebugPanel::Session()
{
    return m_session;
}

void DebugPanel::StartTimer()
{
    m_idle_ticks = 0;
    if (m_timer == 0)
    {
        m_timer = m_window.AddRepeating(PollMs, [this] { Poll(); });
    }
}

void DebugPanel::Poll()
{
    const bool changed = m_session.Tick();
    if (changed)
    {
        Refresh();
    }
    if (m_session.Active() || changed)
    {
        m_idle_ticks = 0;
    }
    else if (++m_idle_ticks >= IdleTicks && m_timer != 0)
    {
        m_window.CancelTimer(m_timer);
        m_timer = 0;
    }
}

void DebugPanel::Refresh()
{
    const bool stopped = m_session.GetState() == Editor::DebugSession::State::Stopped;
    if (m_session.Generation() != m_shown_generation)
    {
        m_shown_generation = m_session.Generation();
        FillStack();
        FillVariables();
        FillRegisters();
        FillWatches();
        if (stopped && !m_session.CurrentFile().empty())
        {
            if (!m_was_stopped && m_hooks.reveal)
            {
                m_hooks.reveal();
            }
            if (m_hooks.show)
            {
                m_hooks.show(m_session.CurrentFile(), m_session.CurrentLine());
            }
        }
        else if (m_hooks.cleared)
        {
            m_hooks.cleared();
        }
    }
    m_was_stopped = stopped;
    FillOutput();
    UpdateButtons();
    std::string status = m_session.GetState() == Editor::DebugSession::State::Idle
                             ? std::string("Not running")
                             : m_session.Summary();
    const size_t unset = m_session.Unverified().size();
    if (unset != 0)
    {
        status += "  -  " + std::to_string(unset) + (unset == 1 ? " breakpoint" : " breakpoints") +
                  " not set (see Output)";
    }
    std::string detail = m_detail_prefix;
    const size_t wanted = m_session.Breakpoints().size();
    if (m_session.GetState() != Editor::DebugSession::State::Idle)
    {
        detail += (detail.empty() ? "" : "  -  ") +
                  std::to_string(wanted - std::min(wanted, unset)) + " of " +
                  std::to_string(wanted) + (wanted == 1 ? " breakpoint" : " breakpoints") + " set";
    }
    if (!m_session.Problem().empty())
    {
        detail += (detail.empty() ? "" : "  -  ") + m_session.Problem();
    }
    const size_t pending = m_session.Pending().size();
    if (pending != 0)
    {
        detail += (detail.empty() ? "" : "  -  ") + std::to_string(pending) +
                  (pending == 1 ? " breakpoint change" : " breakpoint changes") +
                  " pending until the next stop";
    }
    m_detail->SetText(detail);
    m_status->SetText(status);
    if (m_hooks.refreshed)
    {
        m_hooks.refreshed();
    }
}

void DebugPanel::FillStack()
{
    m_filling = true;
    m_stack->Clear();
    for (size_t index = 0; index < m_session.Frames().size(); ++index)
    {
        const Editor::DebugFrame& frame = m_session.Frames()[index];
        std::string row = "#" + std::to_string(index) + " " +
                          (frame.function.empty() ? Hex(frame.pc) : frame.function);
        if (!frame.file.empty())
        {
            row += "  " + BaseName(frame.file) + ":" + std::to_string(frame.line);
        }
        m_stack->AddItem(row);
    }
    if (!m_session.Frames().empty())
    {
        m_stack->SetSelected(m_session.SelectedFrame());
    }
    m_filling = false;
}

void DebugPanel::ShowTree(UI::ListView& list, const Editor::ValueTree& tree)
{
    const size_t selected = list.Selected();
    list.Clear();
    for (size_t index = 0; index < tree.RowCount(); ++index)
    {
        list.AddItem(tree.Text(index));
        if (tree.At(index).changed)
        {
            list.SetItemTone(index, UI::Tone::Warn);
        }
    }
    if (selected < tree.RowCount())
    {
        list.SetSelected(selected);
    }
}

void DebugPanel::Activate(Editor::ValueTree& tree, UI::ListView& list, size_t row)
{
    if (tree.Activate(row))
    {
        ShowTree(list, tree);
    }
}

void DebugPanel::FillVariables()
{
    std::vector<Editor::DebugValue> roots;
    for (const Editor::DebugVariable& variable : m_session.Variables())
    {
        roots.push_back({variable.name, variable.name, variable.type, variable.value, true,
                         variable.expandable});
    }
    m_locals_tree.SetRoots(roots, m_session.StopSerial(), m_session.SelectedFrame() == 0);
    ShowTree(*m_variables, m_locals_tree);
    if (m_session.Variables().empty() &&
        m_session.GetState() == Editor::DebugSession::State::Stopped)
    {
        m_variables->AddItem("No variables here");
    }
}

void DebugPanel::FillWatches()
{
    const bool stopped = m_session.GetState() == Editor::DebugSession::State::Stopped;
    std::vector<Editor::DebugValue> roots;
    if (stopped)
    {
        for (const std::string& expression : m_session.WatchExpressions())
        {
            Editor::DebugValue root = {expression, expression, "", "", true, false};
            for (const Editor::DebugWatch& watch : m_session.WatchValues())
            {
                if (watch.expression == expression)
                {
                    root = {expression,  expression, watch.type,
                            watch.value, watch.ok,   watch.expandable};
                    break;
                }
            }
            roots.push_back(std::move(root));
        }
    }
    m_watch_tree.SetRoots(roots, m_session.StopSerial(), m_session.SelectedFrame() == 0);
    ShowTree(*m_watches, m_watch_tree);
    m_watch_rows.clear();
    if (stopped)
    {
        for (size_t index = 0; index < m_watch_tree.RowCount(); ++index)
        {
            const Editor::ValueTree::Row& row = m_watch_tree.At(index);
            m_watch_rows.push_back(row.depth == 0 && !row.more ? row.expression : std::string());
        }
        return;
    }
    const size_t selected = m_watches->Selected();
    for (const std::string& expression : m_session.WatchExpressions())
    {
        m_watches->AddItem(expression + " = <not available>");
        m_watch_rows.push_back(expression);
    }
    if (selected < m_watch_rows.size())
    {
        m_watches->SetSelected(selected);
    }
}

void DebugPanel::SetWatches(std::vector<std::string> watches)
{
    m_session.SetWatches(std::move(watches));
    FillWatches();
}

bool DebugPanel::AddWatch(const std::string& expression)
{
    std::string text = expression;
    while (!text.empty() && text.back() == ' ')
    {
        text.pop_back();
    }
    text.erase(0, text.find_first_not_of(' '));
    if (!m_session.AddWatch(text))
    {
        return false;
    }
    FillWatches();
    if (m_hooks.watches_changed)
    {
        m_hooks.watches_changed(m_session.WatchExpressions());
    }
    return true;
}

void DebugPanel::RemoveSelectedWatch()
{
    const size_t row = m_watches->Selected();
    if (row >= m_watch_rows.size() || m_watch_rows[row].empty())
    {
        return;
    }
    const auto& all = m_session.WatchExpressions();
    for (size_t index = 0; index < all.size(); ++index)
    {
        if (all[index] == m_watch_rows[row])
        {
            m_session.RemoveWatch(index);
            break;
        }
    }
    m_watches->SetSelected(UI::ListView::None);
    FillWatches();
    if (m_hooks.watches_changed)
    {
        m_hooks.watches_changed(m_session.WatchExpressions());
    }
}

void DebugPanel::FillRegisters()
{
    m_registers->Clear();
    for (const Editor::DebugRegister& entry : m_session.Registers())
    {
        m_registers->AddItem(entry.name + " = " + Hex(entry.value));
    }
}

void DebugPanel::FillOutput()
{
    const std::string& text = m_session.Output();
    if (text.size() == m_shown_output)
    {
        return;
    }
    m_shown_output = text.size();
    m_output_doc.Load(text);
    m_output->DocumentChanged();
    m_output_scroll->ScrollTo(0, 1 << 28);
}

void DebugPanel::UpdateButtons()
{
    const bool stopped = m_session.GetState() == Editor::DebugSession::State::Stopped;
    for (UI::PushButton* button : {m_continue, m_over, m_into, m_finish})
    {
        button->SetEnabled(stopped);
    }
    m_stop->SetEnabled(m_session.Active());
    m_restart->SetEnabled(!m_argv.empty());
}

void DebugPanel::ShowRegisters(bool on)
{
    m_registers_scroll->SetVisible(on);
    m_variables_scroll->SetVisible(!on);
    m_variables_title->SetText(on ? "Registers" : "Variables");
}

void DebugPanel::SendInput()
{
    if (m_input->Text().empty())
    {
        return;
    }
    m_session.SendInput(m_input->Text() + "\n");
    m_input->SetText("");
}

UI::ListView& DebugPanel::CallStack()
{
    return *m_stack;
}

UI::ListView& DebugPanel::Variables()
{
    return *m_variables;
}

UI::ListView& DebugPanel::Watches()
{
    return *m_watches;
}

UI::TextField& DebugPanel::WatchInput()
{
    return *m_watch_input;
}

Editor::ValueTree& DebugPanel::LocalsTree()
{
    return m_locals_tree;
}

Editor::ValueTree& DebugPanel::WatchTree()
{
    return m_watch_tree;
}

UI::ListView& DebugPanel::Registers()
{
    return *m_registers;
}

UI::CodeView& DebugPanel::Output()
{
    return *m_output;
}

UI::TextField& DebugPanel::Input()
{
    return *m_input;
}

UI::PushButton& DebugPanel::ContinueButton()
{
    return *m_continue;
}

UI::PushButton& DebugPanel::StopButton()
{
    return *m_stop;
}

UI::Label& DebugPanel::Status()
{
    return *m_status;
}

} // namespace FeatherOS::CodeApp
