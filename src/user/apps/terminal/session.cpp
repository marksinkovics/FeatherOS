#include "user/apps/terminal/session.h"

#include <algorithm>
#include <vector>

#include "user/vt/paste.h"

namespace FeatherOS::Apps::Terminal
{

namespace
{

constexpr size_t ReadChunk = 4096;
constexpr int DrainRounds = 16;

} // namespace

Session::Session(Pty& pty, Emulator& emulator) : m_pty(pty), m_emulator(emulator) {}

void Session::Start()
{
    m_pty.SetSize(m_emulator.Rows(), m_emulator.Columns());
}

size_t Session::Pump()
{
    size_t total = 0;
    char buffer[ReadChunk];
    while (total < ReadPerRound && !m_hung_up)
    {
        size_t count = 0;
        const Pty::Io result =
            m_pty.Read(buffer, std::min(sizeof(buffer), ReadPerRound - total), &count);
        if (result == Pty::Io::WouldBlock)
        {
            break;
        }
        if (result == Pty::Io::Closed || count == 0)
        {
            m_hung_up = true;
            break;
        }
        m_emulator.Feed(buffer, count);
        total += count;
        QueueReplies();
    }
    return total;
}

void Session::QueueReplies()
{
    const std::string replies = m_emulator.TakeReplies();
    if (!replies.empty() && m_output.size() + replies.size() <= QueueBytes / 2)
    {
        m_output += replies;
    }
}

bool Session::Flush()
{
    // A started paste goes out whole, so typed bytes and replies never land inside it.
    if (m_paste_sent > 0 && !FlushPaste())
    {
        return true;
    }
    while (!m_output.empty())
    {
        size_t count = 0;
        if (m_pty.Write(m_output.data(), m_output.size(), &count) != Pty::Io::Done)
        {
            return true;
        }
        m_output.erase(0, count);
    }
    return !FlushPaste();
}

bool Session::FlushPaste()
{
    while (m_paste_sent < m_paste.size())
    {
        size_t count = 0;
        if (m_pty.Write(m_paste.data() + m_paste_sent, m_paste.size() - m_paste_sent, &count) !=
            Pty::Io::Done)
        {
            return false;
        }
        m_paste_sent += count;
    }
    m_paste.clear();
    m_paste_sent = 0;
    return true;
}

bool Session::WantsWrite() const
{
    return !m_output.empty() || m_paste_sent < m_paste.size();
}

bool Session::HungUp() const
{
    return m_hung_up;
}

void Session::Type(const char* bytes, size_t length)
{
    if (m_state != State::Running || length == 0)
    {
        return;
    }
    if (m_output.size() + length > QueueBytes)
    {
        if (!m_lost_said)
        {
            m_lost_said = true;
            m_emulator.Feed("\r\n[input lost]\r\n", 16);
        }
        return;
    }
    m_output.append(bytes, length);
    Flush();
}

void Session::TypeNote(std::string_view note)
{
    std::string text;
    for (const char letter : note)
    {
        const auto byte = static_cast<unsigned char>(letter);
        if (byte >= 0x20 && byte != 0x7F)
        {
            text.push_back(letter);
        }
    }
    if (text.size() > NoteBytes)
    {
        text.resize(NoteBytes);
        while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80)
        {
            text.pop_back();
        }
    }
    if (text.empty())
    {
        return;
    }
    text.push_back('\r');
    Type(text.data(), text.size());
}

std::string DroppedText(std::string_view text, bool bracketed)
{
    text = text.substr(0, Session::PasteBytes);
    if (bracketed)
    {
        return std::string(text);
    }
    std::vector<char> filtered(Vt::PasteCapacity(text.size()));
    const size_t length =
        Vt::FilterPaste(text.data(), text.size(), false, filtered.data(), filtered.size());
    std::string typed(filtered.data(), std::min(length, Session::PasteBytes));
    typed.erase(typed.find_last_not_of('\r') + 1);
    return typed;
}

bool Session::Paste(std::string_view text)
{
    if (m_state != State::Running || text.empty() || m_paste_sent < m_paste.size())
    {
        return false;
    }
    text = text.substr(0, PasteBytes);
    std::vector<char> filtered(Vt::PasteCapacity(text.size()));
    const size_t length =
        Vt::FilterPaste(text.data(), text.size(), m_emulator.Screen().BracketedPaste(),
                        filtered.data(), filtered.size());
    m_paste.assign(filtered.data(), length);
    m_paste_sent = 0;
    Flush();
    return true;
}

void Session::Resize(uint32_t rows, uint32_t columns)
{
    m_emulator.Resize(rows, columns);
    m_pty.SetSize(m_emulator.Rows(), m_emulator.Columns());
}

void Session::CheckExit()
{
    if (m_state != State::Running)
    {
        return;
    }
    int status = 0;
    if (!m_pty.Poll(&status))
    {
        return;
    }
    for (int round = 0; round < DrainRounds && !m_hung_up; ++round)
    {
        if (Pump() == 0)
        {
            break;
        }
    }
    m_status = status;
    m_output.clear();
    m_paste.clear();
    m_paste_sent = 0;
    if (status == 0)
    {
        m_state = State::Closed;
        return;
    }
    m_state = State::Ended;
    const std::string line = "\r\n[ended: " + std::to_string(status) + "]\r\n";
    m_emulator.Feed(line.data(), line.size());
}

Session::State Session::GetState() const
{
    return m_state;
}

int Session::Status() const
{
    return m_status;
}

bool Session::ShellInForeground()
{
    const int64_t group = m_pty.ForegroundGroup();
    return group <= 0 || group == m_pty.ShellGroup();
}

std::string Session::ForegroundName()
{
    return m_pty.ForegroundName();
}

} // namespace FeatherOS::Apps::Terminal
