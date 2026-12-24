#include "highlight.h"

#include <algorithm>

namespace FeatherOS::Editor
{

void Highlighter::SetLanguage(Language language)
{
    if (language != m_language)
    {
        m_language = language;
        Reset();
    }
}

Language Highlighter::GetLanguage() const
{
    return m_language;
}

void Highlighter::Reset()
{
    m_states.assign(1, LexState{});
    m_clean = 0;
    m_known = 0;
    m_candidate = 0;
}

void Highlighter::Edited(size_t first, size_t removed, size_t inserted)
{
    if (first >= m_known)
    {
        // Only entries up to the edited line are known; those do not depend on it.
        if (first < m_clean)
        {
            m_clean = first;
        }
        return;
    }
    if (m_clean < m_known)
    {
        // An earlier edit is not settled yet: forget what follows it.
        m_known = m_clean;
        m_states.resize(m_clean + 1);
        if (first >= m_known)
        {
            return;
        }
    }
    const size_t begin = first + 1;
    const size_t end = std::min(m_states.size(), begin + removed);
    m_states.erase(m_states.begin() + static_cast<ptrdiff_t>(begin),
                   m_states.begin() + static_cast<ptrdiff_t>(end));
    m_states.insert(m_states.begin() + static_cast<ptrdiff_t>(begin), inserted, LexState{});
    m_known = m_states.size() - 1;
    m_clean = std::min(m_clean, first);
    m_candidate = first + inserted + 1;
}

void Highlighter::Advance(const Document& document, size_t line)
{
    while (m_clean < line)
    {
        const size_t at = m_clean;
        const LexState next = Lex(m_language, document.LineText(at), m_states[at], m_scratch);
        ++m_lexed;
        if (m_states.size() < at + 2)
        {
            m_states.resize(at + 2);
        }
        const bool settled = at + 1 >= m_candidate && at + 1 <= m_known && next == m_states[at + 1];
        m_states[at + 1] = next;
        if (settled && m_known > at + 1)
        {
            m_clean = m_known;
            return;
        }
        m_clean = at + 1;
        m_known = std::max(m_known, m_clean);
    }
}

void Highlighter::Spans(const Document& document, size_t line, std::vector<Span>& spans)
{
    spans.clear();
    if (line >= document.LineCount())
    {
        return;
    }
    Advance(document, line);
    const LexState next = Lex(m_language, document.LineText(line), m_states[line], spans);
    ++m_lexed;
    if (m_clean == line)
    {
        if (m_states.size() < line + 2)
        {
            m_states.resize(line + 2);
        }
        const bool settled =
            line + 1 >= m_candidate && line + 1 <= m_known && next == m_states[line + 1];
        m_states[line + 1] = next;
        if (settled && m_known > line + 1)
        {
            m_clean = m_known;
        }
        else
        {
            m_clean = line + 1;
            m_known = std::max(m_known, m_clean);
        }
    }
}

uint64_t Highlighter::LexedLines() const
{
    return m_lexed;
}

} // namespace FeatherOS::Editor
