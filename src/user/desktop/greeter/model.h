#ifndef FEATHEROS_USER_DESKTOP_GREETER_MODEL_H
#define FEATHEROS_USER_DESKTOP_GREETER_MODEL_H

#include "user/desktop/session/greeter_wire.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace FeatherOS::Desktop::Greeter
{

constexpr size_t MaxPeople = 8;

enum class Screen : uint8_t
{
    Waiting, // before the first Show: nothing is drawn
    Login,
    Lock,
    Ending,
};

enum class Submit : uint8_t
{
    None,     // nothing to do: a check runs, a wait, no person
    Rejected, // an empty or too long password: the shake and a message, no Attempt
    Send,     // an Attempt of the field's text (of length 0 for a person with no password)
};

struct Person
{
    uint32_t uid = 0;
    uint32_t flags = 0;
    std::string name;
    std::string full_name;
};

struct PowerDialog
{
    std::string title;
    std::string body;
    std::string action;
};

// 1.6's dialog texts; kind is Session::EndRestart or EndShutDown as the wire's GreeterPower.
PowerDialog PowerDialogFor(uint32_t kind, bool session_exists);

// The greeter's state for one person (M43 1.6): what the card says, which controls work and when
// the shake began. Pure: time is an argument, and the password never comes in; the view hands
// over only the length of the field.
class Model
{
public:
    void AddPerson(const Session::GreeterPerson& person);
    void Show(const Session::GreeterShow& show, uint64_t now_ms);

    Screen CurrentScreen() const;
    bool AnimationsOff() const;
    // Counts the Shows, so that the view puts the focus on the field at each.
    uint32_t ShowCount() const;
    const Person* Selected() const;
    bool SelectedIsFirst() const;
    bool Administrator() const;
    std::string DisplayName() const;
    const char* RoleText() const;
    const char* ButtonLabel() const;
    const char* EndingText() const;
    bool SessionExists() const;

    // Enter or the button, with the field's length in bytes.
    Submit Press(size_t length, uint64_t now_ms);
    uint32_t Serial() const;
    void Verdict(const Session::GreeterVerdict& verdict, uint64_t now_ms);
    // False when nothing the view shows changed.
    bool Tick(uint64_t now_ms);
    // Milliseconds to the next Tick that can change the text, or -1.
    int64_t NextTickMs(uint64_t now_ms) const;

    void SetCaps(bool caps);
    bool Caps() const;
    const char* CapsText() const;

    std::string Message() const;
    bool MessageBad() const;
    bool FieldEnabled() const;
    bool FieldReadOnly() const;
    bool ButtonEnabled() const;
    bool Checking() const;
    // Set at Wrong: the view wipes the field and clears the flag by taking it.
    bool TakeClearField();
    int32_t ShakeAt(uint64_t now_ms) const;
    bool Shaking(uint64_t now_ms) const;

private:
    enum class Notice : uint8_t
    {
        None,
        Empty,
        TooLong,
        Wrong,
        Wait,
        Unavailable,
    };

    uint32_t WaitSeconds(uint64_t now_ms) const;

    std::vector<Person> m_people;
    Screen m_screen = Screen::Waiting;
    uint32_t m_kind = 0;
    uint32_t m_flags = 0;
    uint32_t m_shows = 0;
    Notice m_notice = Notice::None;
    uint64_t m_wait_until = 0;
    uint64_t m_now = 0;
    bool m_checking = false;
    bool m_opened = false;
    bool m_caps = false;
    bool m_clear_field = false;
    bool m_shaking = false;
    uint64_t m_shake_start = 0;
    uint32_t m_serial = 0;
    uint32_t m_shown_seconds = 0;
};

} // namespace FeatherOS::Desktop::Greeter

#endif
