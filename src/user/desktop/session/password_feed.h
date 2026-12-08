#ifndef FEATHEROS_USER_DESKTOP_SESSION_PASSWORD_FEED_H
#define FEATHEROS_USER_DESKTOP_SESSION_PASSWORD_FEED_H

#include "user/auth/shadow.h"

#include <stddef.h>
#include <string_view>
#include <sys/types.h>

namespace FeatherOS::Desktop::Session
{

// Security 5.10, Q12: what Settings (M44) hands to `/system/sudo -S` or `/system/passwd -S` on a
// pipe, one line per password (`passwd -S`: the old one, then the new one), and then forgets. A
// password that holds a newline would split into two lines and put the rest in the next field,
// so it is refused here, as is one that `ReadInputLine` would cut. The caller's `Sink` retries
// EINTR itself, since a -1 ends the send and wipes the password.
class PasswordFeed
{
public:
    static constexpr size_t MaxLines = 2;
    static constexpr size_t MaxLineLength = User::Auth::MaximumPasswordLength;

    // Writes some of `length` bytes and returns how many, or -1 (the descriptor's `write`).
    using Sink = ssize_t (*)(void* context, const void* bytes, size_t length);

    PasswordFeed() = default;
    PasswordFeed(const PasswordFeed&) = delete;
    PasswordFeed& operator=(const PasswordFeed&) = delete;
    ~PasswordFeed();

    // An empty line is allowed: a person with no password is asked for one (`sudo -S`, the old
    // password of `passwd -S`), and the line must still be sent.
    bool Add(std::string_view password);
    // The new password of `passwd -S`, which refuses an empty one.
    bool AddNew(std::string_view password);
    size_t Lines() const;

    // Writes every line, then forgets them, whether the write worked or not. False for no line
    // or a sink that failed or took nothing.
    bool Send(Sink sink, void* context);

    void Forget();

private:
    char m_text[MaxLines * (MaxLineLength + 1)] = {};
    size_t m_length = 0;
    size_t m_lines = 0;
};

} // namespace FeatherOS::Desktop::Session

#endif
