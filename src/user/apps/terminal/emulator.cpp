#include "user/apps/terminal/emulator.h"

#include <algorithm>

namespace FeatherOS::Apps::Terminal
{

Emulator::Emulator(uint32_t rows, uint32_t columns)
    : m_main(size_t{MaximumRows} * MaximumColumns, Vt::BlankCell),
      m_alternate(size_t{MaximumRows} * MaximumColumns, Vt::BlankCell),
      m_screen(m_main.data(), m_alternate.data(), MaximumColumns, Vt::Features::Window, this)
{
    Resize(rows, columns);
}

void Emulator::Resize(uint32_t rows, uint32_t columns)
{
    m_rows = std::clamp<uint32_t>(rows, 1, MaximumRows);
    m_columns = std::clamp<uint32_t>(columns, 1, MaximumColumns);
    m_screen.Resize(m_rows, m_columns);
}

void Emulator::Feed(const char* bytes, size_t length)
{
    m_screen.Feed(bytes, length);
}

Vt::Screen& Emulator::Screen()
{
    return m_screen;
}

const Vt::Screen& Emulator::Screen() const
{
    return m_screen;
}

Vt::Scrollback& Emulator::History()
{
    return m_history;
}

const Vt::Scrollback& Emulator::History() const
{
    return m_history;
}

uint32_t Emulator::Rows() const
{
    return m_rows;
}

uint32_t Emulator::Columns() const
{
    return m_columns;
}

const std::string& Emulator::Title() const
{
    return m_title;
}

std::string Emulator::TakeReplies()
{
    std::string replies;
    replies.swap(m_replies);
    return replies;
}

void Emulator::ScrolledOut(const Vt::Cell* row, uint32_t columns)
{
    m_history.Push(row, columns);
}

void Emulator::Reply(const char* bytes, uint32_t length)
{
    m_replies.append(bytes, length);
}

void Emulator::TitleChanged(const char* utf8, uint32_t length)
{
    m_title.assign(utf8, length);
}

} // namespace FeatherOS::Apps::Terminal
