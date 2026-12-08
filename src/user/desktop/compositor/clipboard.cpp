#include "user/desktop/compositor/clipboard.h"

namespace FeatherOS::Desktop
{

ClipboardStore::Outcome ClipboardStore::Set(uint32_t sender, const Wire::ClipboardSet& chunk,
                                            int64_t now)
{
    const bool first = (chunk.flags & Wire::ClipboardFirst) != 0;
    if (!first && sender != m_sender)
    {
        m_assembly.Reset();
        return Outcome::Dropped;
    }
    m_sender = sender;
    switch (m_assembly.Add(chunk, now))
    {
    case Wire::ClipboardAssembly::Result::Pending:
        return Outcome::Pending;
    case Wire::ClipboardAssembly::Result::Complete:
        m_text = m_assembly.Take();
        ++m_generation;
        return Outcome::Stored;
    case Wire::ClipboardAssembly::Result::Dropped:
        break;
    }
    return Outcome::Dropped;
}

void ClipboardStore::Abandon(uint32_t sender)
{
    if (sender == m_sender)
    {
        m_assembly.Reset();
    }
}

void ClipboardStore::Expire(int64_t now)
{
    m_assembly.Expire(now);
}

void ClipboardStore::Clear()
{
    m_assembly.Reset();
    m_text.clear();
    ++m_generation;
}

} // namespace FeatherOS::Desktop
