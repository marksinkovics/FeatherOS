#include "admin_dialog.h"

#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/dialog.h"
#include "user/ui/layout.h"

#include <utility>
#include <vector>

namespace FeatherOS::SettingsApp
{

namespace
{

constexpr size_t CancelButton = 0;
constexpr size_t OkButton = 1;
constexpr UI::Size ContentSize{340, 124};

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
    AdminAction action = AdminAction::StopService;
    std::string value;
    Done done;
    UI::TextField* field = nullptr;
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
    const AdminResult result = AdminConclude(status, output);
    if (result.ok)
    {
        Finish(state, result);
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
    if (!BuildAdminCommand(state->action, state->value, &argv))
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
    UI::TextField* field = state->field;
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

void Prompt(const StatePtr& state, std::string_view error)
{
    struct Held
    {
        UI::PushButton* ok = nullptr;
    };
    auto held = std::make_shared<Held>();
    auto field = std::make_unique<SecretField>(*state->window);
    field->SetLabel("Password");
    field->SetProtected(true);
    field->SetError(error);
    field->SetOnActivated(
        [held]
        {
            if (held->ok != nullptr)
            {
                held->ok->Perform(0, UI::Action::Press, 0, {});
            }
        });
    state->field = field.get();

    auto column = std::make_unique<UI::Box>(UI::Box::Direction::Column);
    column->SetSpacing(10);
    auto words = std::make_unique<UI::Label>(AdminMeaning(state->action, state->value) +
                                             ". Enter your password to allow it.");
    words->SetWrapping(true);
    column->Add(std::move(words));
    UI::TextField* raw = field.get();
    column->Add(std::move(field));

    UI::DialogContent content;
    content.widget = std::move(column);
    content.size = ContentSize;
    content.focus = raw;
    content.allowed = [state](size_t index) { return index != OkButton || TakePassword(state); };
    content.opened = [held](UI::DialogBox& box) { held->ok = &box.ButtonAt(OkButton); };

    auto cancelled = [state]
    {
        state->field = nullptr;
        state->feed.Forget();
        state->asking = false;
        state->done = {};
    };
    std::vector<UI::DialogButton> buttons;
    buttons.push_back({"Cancel", UI::ButtonKind::Default, cancelled});
    buttons.push_back({"OK", UI::ButtonKind::Primary, [state]
                       {
                           state->field = nullptr;
                           Run(state);
                       }});
    state->window->ShowContentDialog("Administrator", std::move(content), std::move(buttons),
                                     cancelled);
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
    m_state->feed.Forget();
}

bool AdminDialog::Busy() const
{
    return m_state->asking || m_state->running;
}

bool AdminDialog::Ask(AdminAction action, std::string_view value, Done done)
{
    std::vector<std::string> argv;
    if (Busy() || m_state->window->DialogOpen() || !BuildAdminCommand(action, value, &argv))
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

} // namespace FeatherOS::SettingsApp
