#include "user/desktop/compositor/clipboard.h"

#include "user/ui/file_list.h"

#include <utility>
#include <vector>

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
    {
        const Wire::ClipboardKind kind = m_assembly.Kind();
        std::string bytes = m_assembly.Take();
        std::vector<UI::FileListEntry> entries;
        if (kind == Wire::ClipboardKind::Files && !UI::DecodeFileList(bytes, &entries))
        {
            return Outcome::Dropped;
        }
        m_bytes = std::move(bytes);
        m_kind = kind;
        ++m_generation;
        return Outcome::Stored;
    }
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
    m_bytes.clear();
    m_kind = Wire::ClipboardKind::Text;
    ++m_generation;
}

} // namespace FeatherOS::Desktop
