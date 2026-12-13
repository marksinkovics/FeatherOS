#include "user/ui/admin_dialog.h"

#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/dialog.h"
#include "user/ui/layout.h"

#include <array>
#include <utility>
#include <vector>

namespace FeatherOS::UI
{

namespace
{

constexpr size_t CancelButton = 0;
constexpr size_t OkButton = 1;
constexpr UI::Size ContentSize{340, 124};
constexpr UI::Size FormSize{340, 220};
// Index of each field in State::fields; the one-field dialog uses the first.
constexpr size_t CurrentField = 0;
constexpr size_t NewField = 1;
constexpr size_t AgainField = 2;
// What `passwd` says once /etc/shadow is written, whatever it exits with after that.
constexpr std::string_view PasswordUpdated = "passwd: password updated";
// After five wrong guesses in a row the programs wait longer than the runner does. Only a right
// password in a place that waits clears the count; `sudo` refuses a standard person, so theirs
// is `passwd`.
constexpr const char* HintSudo = " Too many wrong passwords? Use sudo in Terminal once.";
constexpr const char* HintPasswd = " Too many wrong passwords? Use passwd in Terminal once.";

// Every way the field goes away, Escape and a closing window too, ends here.
class SecretField final : public UI::TextField
{
public:
    using UI::TextField::TextField;

    ~SecretField() override
    {
        Wipe();
    }
};

} // namespace

struct AdminDialog::State
{
    UI::Window* window = nullptr;
    AdminRunner* runner = nullptr;
    Desktop::Session::PasswordFeed feed;
    User::Admin::Action action = User::Admin::Action::StopService;
    std::string value;
    Done done;
    std::array<UI::TextField*, 3> fields{};
    uint32_t timer = 0;
    bool asking = false;
    bool running = false;
    bool dead = false;
};

namespace
{

using StatePtr = std::shared_ptr<AdminDialog::State>;

void Prompt(const StatePtr& state, std::string_view error);

void Finish(const StatePtr& state, const AdminResult& result)
{
    state->asking = false;
    state->running = false;
    AdminDialog::Done done = std::move(state->done);
    state->done = {};
    if (done)
    {
        done(result);
    }
}

void Failed(const StatePtr& state, const AdminResult& result)
{
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Try Again", UI::ButtonKind::Primary, [state]
                       {
                           if (!state->dead)
                           {
                               Prompt(state, {});
                           }
                       }});
    buttons.push_back({"OK", UI::ButtonKind::Default, [state, result]
                       {
                           if (!state->dead)
                           {
                               Finish(state, result);
                           }
                       }});
    state->window->ShowAlert("Not changed", result.line, std::move(buttons), UI::AlertType::Error);
}

void Poll(const StatePtr& state)
{
    int status = 0;
    std::string output;
    if (state->dead || !state->running || !state->runner->Finished(&status, &output))
    {
        return;
    }
    state->window->CancelTimer(state->timer);
    state->timer = 0;
    state->running = false;
    AdminResult result = AdminConclude(status, output);
    if (status == -1)
    {
        result.line += state->action == User::Admin::Action::ChangePassword ? HintPasswd : HintSudo;
    }
    if (result.ok)
    {
        Finish(state, result);
    }
    else if (state->action == User::Admin::Action::ChangePassword &&
             std::string_view(output).substr(0, output.find('\n')) == PasswordUpdated)
    {
        state->window->ShowAlert(
            "Changed", "Your password was changed, but old sudo approvals could not be removed.",
            {{"OK", UI::ButtonKind::Primary, {}}}, UI::AlertType::Warning);
        Finish(state, {true, {}});
    }
    else
    {
        Failed(state, result);
    }
}

void Run(const StatePtr& state)
{
    std::vector<std::string> argv;
    if (state->dead)
    {
        return;
    }
    if (!User::Admin::BuildCommand(state->action, state->value, &argv))
    {
        state->feed.Forget();
        Failed(state, {false, "The value was refused."});
        return;
    }
    const bool started = state->runner->Start(argv, state->feed);
    state->feed.Forget();
    if (!started)
    {
        Failed(state, {false, "The command could not be started."});
        return;
    }
    state->running = true;
    state->timer = state->window->AddRepeating(AdminDialog::PollMs, [state] { Poll(state); });
}

bool TakePassword(const StatePtr& state)
{
    UI::TextField* field = state->fields[CurrentField];
    if (field == nullptr)
    {
        return false;
    }
    if (!state->feed.Add(field->Text()))
    {
        field->SetError("The password is too long.");
        return false;
    }
    field->Wipe();
    return true;
}

const char* Refusal(std::string_view password)
{
    if (password.size() > Desktop::Session::PasswordFeed::MaxLineLength)
    {
        return "The password is too long.";
    }
    if (password.find_first_of(std::string_view("\n\0", 2)) != std::string_view::npos)
    {
        return "The password cannot be used.";
    }
    return "";
}

// Everything is checked before the feed gets a byte: `passwd -S` must never see half of a change.
bool TakeNewPassword(const StatePtr& state)
{
    const auto [current, fresh, again] = state->fields;
    if (current == nullptr || fresh == nullptr || again == nullptr)
    {
        return false;
    }
    state->feed.Forget();
    bool usable = true;
    for (UI::TextField* field : state->fields)
    {
        const std::string_view refusal = Refusal(field->Text());
        field->SetError(refusal);
        usable = usable && refusal.empty();
    }
    if (!usable)
    {
        return false;
    }
    if (fresh->Text().empty())
    {
        fresh->SetError("The new password is empty.");
        return false;
    }
    if (again->Text() != fresh->Text())
    {
        again->SetError("The new passwords differ.");
        return false;
    }
    if (!state->feed.Add(current->Text()) || !state->feed.AddNew(fresh->Text()))
    {
        state->feed.Forget();
        return false;
    }
    for (UI::TextField* field : state->fields)
    {
        field->Wipe();
    }
    return true;
}

struct Held
{
    UI::PushButton* ok = nullptr;
};

std::unique_ptr<SecretField> NewSecret(const StatePtr& state, const char* label)
{
    auto field = std::make_unique<SecretField>(*state->window);
    field->SetLabel(label);
    field->SetProtected(true);
    return field;
}

void PressOk(const std::shared_ptr<Held>& held)
{
    if (held->ok != nullptr)
    {
        held->ok->Perform(0, UI::Action::Press, 0, {});
    }
}

void Show(const StatePtr& state, const char* title, UI::DialogContent content,
          const std::shared_ptr<Held>& held, bool (*take)(const StatePtr&))
{
    content.allowed = [state, take](size_t index) { return index != OkButton || take(state); };
    content.opened = [held](UI::DialogBox& box) { held->ok = &box.ButtonAt(OkButton); };

    // The box, and the fields with it, is gone before a button's action runs.
    auto cancelled = [state]
    {
        state->fields = {};
        state->feed.Forget();
        state->asking = false;
        state->done = {};
    };
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Cancel", UI::ButtonKind::Default, cancelled});
    buttons.push_back({"OK", UI::ButtonKind::Primary, [state]
                       {
                           state->fields = {};
                           Run(state);
                       }});
    state->window->ShowContentDialog(title, std::move(content), std::move(buttons), cancelled);
}

void PromptChange(const StatePtr& state)
{
    constexpr const char* Captions[] = {"Current password", "New password", "New password again"};
    auto held = std::make_shared<Held>();
    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->SetSpacing(4);
    for (size_t index = 0; index < state->fields.size(); ++index)
    {
        column->Add(std::make_unique<UI::Label>(Captions[index]));
        auto field = NewSecret(state, Captions[index]);
        state->fields[index] = field.get();
        column->Add(std::move(field));
    }
    UI::Window* window = state->window;
    for (const size_t index : {CurrentField, NewField})
    {
        state->fields[index]->SetOnActivated([window, next = state->fields[index + 1]]
                                             { window->SetFocus(next); });
    }
    state->fields[AgainField]->SetOnActivated([held] { PressOk(held); });

    UI::DialogContent content;
    content.size = FormSize;
    content.focus = state->fields[CurrentField];
    content.widget = std::move(column);
    Show(state, "Change Password", std::move(content), held, TakeNewPassword);
}

void Prompt(const StatePtr& state, std::string_view error)
{
    if (state->action == User::Admin::Action::ChangePassword)
    {
        PromptChange(state);
        return;
    }
    auto held = std::make_shared<Held>();
    auto field = NewSecret(state, "Password");
    field->SetError(error);
    field->SetOnActivated([held] { PressOk(held); });
    state->fields[CurrentField] = field.get();

    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->SetSpacing(10);
    auto words = std::make_unique<UI::Label>(User::Admin::Meaning(state->action, state->value) +
                                             ". Enter your password to allow it.");
    words->SetWrapping(true);
    column->Add(std::move(words));
    UI::TextField* raw = field.get();
    column->Add(std::move(field));

    UI::DialogContent content;
    content.widget = std::move(column);
    content.size = ContentSize;
    content.focus = raw;
    Show(state, "Administrator", std::move(content), held, TakePassword);
}

} // namespace

AdminDialog::AdminDialog(UI::Window& window, AdminRunner& runner)
    : m_state(std::make_shared<State>())
{
    m_state->window = &window;
    m_state->runner = &runner;
}

AdminDialog::~AdminDialog()
{
    m_state->dead = true;
    if (m_state->timer != 0)
    {
        m_state->window->CancelTimer(m_state->timer);
    }
    if (m_state->running)
    {
        m_state->runner->Cancel();
    }
    // Non-null only while the form is up, which then stays in the window.
    for (UI::TextField* field : m_state->fields)
    {
        if (field != nullptr)
        {
            field->Wipe();
        }
    }
    m_state->feed.Forget();
}

bool AdminDialog::Busy() const
{
    return m_state->asking || m_state->running;
}

bool AdminDialog::Ask(User::Admin::Action action, std::string_view value, Done done)
{
    std::vector<std::string> argv;
    if (Busy() || m_state->window->DialogOpen() || !User::Admin::BuildCommand(action, value, &argv))
    {
        return false;
    }
    m_state->action = action;
    m_state->value = std::string(value);
    m_state->done = std::move(done);
    m_state->asking = true;
    Prompt(m_state, {});
    return true;
}

} // namespace FeatherOS::UI
