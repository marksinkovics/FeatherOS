#include "user/desktop/greeter/model.h"

#include "user/desktop/greeter/shake.h"

#include <string.h>

namespace FeatherOS::Desktop::Greeter
{

namespace
{

constexpr uint32_t SessionEndRestart = 2;
constexpr uint32_t SessionEndShutDown = 3;

std::string Bounded(const char* text, size_t capacity)
{
    return std::string(text, strnlen(text, capacity));
}

} // namespace

PowerDialog PowerDialogFor(uint32_t kind, bool session_exists)
{
    const bool restart = kind == SessionEndRestart;
    PowerDialog dialog;
    if (session_exists)
    {
        dialog.body = "feather is logged in. Programs that are open will be closed.";
    }
    else
    {
        dialog.body = restart ? "Disks are synced, then the computer restarts."
                              : "Disks are synced, then the computer turns off.";
    }
    dialog.title = restart ? "Restart FeatherOS?" : "Shut down?";
    dialog.action = restart ? "Restart" : "Shut Down";
    return dialog;
}

void Model::AddPerson(const Session::GreeterPerson& person)
{
    if (m_people.size() >= MaxPeople)
    {
        return;
    }
    Person entry;
    entry.uid = person.uid;
    entry.flags = person.flags;
    entry.name = Bounded(person.name, sizeof(person.name));
    entry.full_name = Bounded(person.full_name, sizeof(person.full_name));
    m_people.push_back(std::move(entry));
}

void Model::Show(const Session::GreeterShow& show, uint64_t now_ms)
{
    switch (show.mode)
    {
    case Session::GreeterModeLogin:
        m_screen = Screen::Login;
        break;
    case Session::GreeterModeLock:
        m_screen = Screen::Lock;
        break;
    case Session::GreeterModeEnding:
        m_screen = Screen::Ending;
        break;
    default:
        return;
    }
    m_now = now_ms;
    m_kind = show.kind;
    m_flags = show.flags;
    ++m_shows;
    m_checking = false;
    m_opened = false;
    m_shaking = false;
    m_clear_field = false;
    m_notice = Notice::None;
    if ((m_flags & Session::ShowAccountsUnreadable) != 0)
    {
        m_notice = Notice::Unavailable;
    }
    else if (show.wait_ms > 0)
    {
        m_notice = Notice::Wait;
        m_wait_until = now_ms + show.wait_ms;
        m_shown_seconds = WaitSeconds(now_ms);
    }
}

Screen Model::CurrentScreen() const
{
    return m_screen;
}

bool Model::AnimationsOff() const
{
    return (m_flags & Session::ShowNoAnimations) != 0;
}

uint32_t Model::ShowCount() const
{
    return m_shows;
}

const Person* Model::Selected() const
{
    if (m_people.empty())
    {
        return nullptr;
    }
    if (m_screen == Screen::Lock)
    {
        for (const Person& person : m_people)
        {
            if ((person.flags & Session::PersonOfSession) != 0)
            {
                return &person;
            }
        }
        return nullptr;
    }
    return &m_people.front();
}

bool Model::SelectedIsFirst() const
{
    const Person* person = Selected();
    return person == nullptr || person == &m_people.front();
}

bool Model::Administrator() const
{
    const Person* person = Selected();
    return person != nullptr && (person->flags & Session::PersonAdministrator) != 0;
}

std::string Model::DisplayName() const
{
    const Person* person = Selected();
    if (person == nullptr)
    {
        return std::string();
    }
    return person->full_name.empty() ? person->name : person->full_name;
}

const char* Model::RoleText() const
{
    return Administrator() ? "Administrator" : "Standard";
}

const char* Model::ButtonLabel() const
{
    return m_screen == Screen::Lock ? "Unlock" : "Sign in";
}

const char* Model::EndingText() const
{
    switch (m_kind)
    {
    case 2:
        return "Restarting";
    case 3:
        return "Shutting down";
    default:
        return "Logging out";
    }
}

bool Model::SessionExists() const
{
    return (m_flags & Session::ShowSessionExists) != 0;
}

uint32_t Model::WaitSeconds(uint64_t now_ms) const
{
    if (now_ms >= m_wait_until)
    {
        return 0;
    }
    return static_cast<uint32_t>((m_wait_until - now_ms + 999) / 1000);
}

Submit Model::Press(size_t length, uint64_t now_ms)
{
    m_now = now_ms;
    const Person* person = Selected();
    if (person == nullptr || m_checking || m_opened || m_notice == Notice::Unavailable ||
        m_screen == Screen::Ending || m_screen == Screen::Waiting)
    {
        return Submit::None;
    }
    if (m_notice == Notice::Wait)
    {
        if (WaitSeconds(now_ms) > 0)
        {
            return Submit::None;
        }
        m_notice = Notice::None;
    }
    const bool has_password = (person->flags & Session::PersonHasPassword) != 0;
    if (has_password && (length == 0 || length > Session::MaxGreeterPasswordLength))
    {
        m_notice = length == 0 ? Notice::Empty : Notice::TooLong;
        m_shaking = !AnimationsOff();
        m_shake_start = now_ms;
        return Submit::Rejected;
    }
    m_notice = Notice::None;
    m_checking = true;
    ++m_serial;
    return Submit::Send;
}

uint32_t Model::Serial() const
{
    return m_serial;
}

void Model::Verdict(const Session::GreeterVerdict& verdict, uint64_t now_ms)
{
    m_now = now_ms;
    if (!m_checking || verdict.serial != m_serial)
    {
        return;
    }
    m_checking = false;
    switch (verdict.result)
    {
    case Session::VerdictRight:
        m_opened = true;
        m_notice = Notice::None;
        break;
    case Session::VerdictWrong:
        m_notice = Notice::Wrong;
        m_clear_field = true;
        m_shaking = !AnimationsOff();
        m_shake_start = now_ms;
        break;
    case Session::VerdictWait:
        m_notice = Notice::Wait;
        m_wait_until = now_ms + verdict.wait_ms;
        m_shown_seconds = WaitSeconds(now_ms);
        m_clear_field = true;
        break;
    case Session::VerdictUnavailable:
        m_notice = Notice::Unavailable;
        break;
    default:
        m_notice = Notice::None;
        break;
    }
}

bool Model::Tick(uint64_t now_ms)
{
    m_now = now_ms;
    if (m_notice != Notice::Wait)
    {
        return false;
    }
    const uint32_t seconds = WaitSeconds(now_ms);
    if (seconds == 0)
    {
        m_notice = Notice::None;
        m_shown_seconds = 0;
        return true;
    }
    if (seconds == m_shown_seconds)
    {
        return false;
    }
    m_shown_seconds = seconds;
    return true;
}

int64_t Model::NextTickMs(uint64_t now_ms) const
{
    if (m_notice != Notice::Wait || now_ms >= m_wait_until)
    {
        return m_notice == Notice::Wait ? 0 : -1;
    }
    const uint64_t left = m_wait_until - now_ms;
    const uint64_t into = left % 1000;
    return static_cast<int64_t>(into == 0 ? 1000 : into);
}

void Model::SetCaps(bool caps)
{
    m_caps = caps;
}

bool Model::Caps() const
{
    return m_caps;
}

const char* Model::CapsText() const
{
    return m_caps ? "Caps Lock is on" : "";
}

std::string Model::Message() const
{
    switch (m_notice)
    {
    case Notice::Empty:
        return "Type your password";
    case Notice::TooLong:
    case Notice::Wrong:
        return "Wrong password";
    case Notice::Wait:
        return "Try again in " + std::to_string(WaitSeconds(m_now)) + " s";
    case Notice::Unavailable:
        return "The accounts cannot be read. Restart with recovery.";
    case Notice::None:
        break;
    }
    const Person* person = Selected();
    const bool unlock = m_screen == Screen::Lock;
    if (person != nullptr && (person->flags & Session::PersonHasPassword) == 0)
    {
        return unlock ? "Press Enter to unlock" : "Press Enter to sign in";
    }
    return unlock ? "Locked" : "Type your password to sign in";
}

bool Model::MessageBad() const
{
    return m_notice != Notice::None;
}

bool Model::FieldEnabled() const
{
    const Person* person = Selected();
    return person != nullptr && (person->flags & Session::PersonHasPassword) != 0 &&
           m_notice != Notice::Unavailable;
}

bool Model::FieldReadOnly() const
{
    return m_checking || m_opened;
}

bool Model::ButtonEnabled() const
{
    return Selected() != nullptr && !m_checking && !m_opened && m_notice != Notice::Unavailable &&
           !(m_notice == Notice::Wait && WaitSeconds(m_now) > 0);
}

bool Model::Checking() const
{
    return m_checking;
}

bool Model::TakeClearField()
{
    const bool clear = m_clear_field;
    m_clear_field = false;
    return clear;
}

int32_t Model::ShakeAt(uint64_t now_ms) const
{
    if (!m_shaking || now_ms < m_shake_start)
    {
        return 0;
    }
    const uint64_t elapsed = now_ms - m_shake_start;
    return elapsed >= ShakeMs ? 0 : ShakeOffset(static_cast<uint32_t>(elapsed));
}

bool Model::Shaking(uint64_t now_ms) const
{
    return m_shaking && now_ms >= m_shake_start && now_ms - m_shake_start < ShakeMs;
}

} // namespace FeatherOS::Desktop::Greeter
