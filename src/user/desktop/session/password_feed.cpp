#include "user/desktop/session/password_feed.h"

#include "user/auth/sha256.h"

namespace FeatherOS::Desktop::Session
{

PasswordFeed::~PasswordFeed()
{
    Forget();
}

bool PasswordFeed::Add(std::string_view password)
{
    if (m_lines == MaxLines || password.size() > MaxLineLength)
    {
        return false;
    }
    for (const char c : password)
    {
        if (c == '\n' || c == '\0')
        {
            return false;
        }
    }
    for (const char c : password)
    {
        m_text[m_length++] = c;
    }
    m_text[m_length++] = '\n';
    ++m_lines;
    return true;
}

bool PasswordFeed::AddNew(std::string_view password)
{
    return !password.empty() && Add(password);
}

size_t PasswordFeed::Lines() const
{
    return m_lines;
}

bool PasswordFeed::Send(Sink sink, void* context)
{
    bool sent = m_lines != 0;
    size_t done = 0;
    while (sent && done < m_length)
    {
        const ssize_t count = sink(context, m_text + done, m_length - done);
        if (count <= 0 || static_cast<size_t>(count) > m_length - done)
        {
            sent = false;
        }
        else
        {
            done += static_cast<size_t>(count);
        }
    }
    Forget();
    return sent;
}

void PasswordFeed::Forget()
{
    User::Auth::SecureZero(m_text, sizeof(m_text));
    m_length = 0;
    m_lines = 0;
}

} // namespace FeatherOS::Desktop::Session
