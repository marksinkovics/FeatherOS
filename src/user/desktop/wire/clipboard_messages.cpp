#include "user/desktop/wire/messages.h"

#include <utility>

namespace FeatherOS::Desktop::Wire
{

bool ValidClipboardChunk(const ClipboardSet& chunk)
{
    if ((chunk.flags & ~(ClipboardFirst | ClipboardLast | ClipboardKindMask)) != 0 ||
        chunk.length > ClipboardChunkLength)
    {
        return false;
    }
    const uint32_t kind = (chunk.flags & ClipboardKindMask) >> ClipboardKindShift;
    if (kind != static_cast<uint32_t>(ClipboardKind::Text) &&
        kind != static_cast<uint32_t>(ClipboardKind::Files))
    {
        return false;
    }
    for (size_t index = chunk.length; index < ClipboardChunkLength; ++index)
    {
        if (chunk.text[index] != 0)
        {
            return false;
        }
    }
    return true;
}

ClipboardKind KindOf(const ClipboardSet& chunk)
{
    return static_cast<ClipboardKind>((chunk.flags & ClipboardKindMask) >> ClipboardKindShift);
}

ClipboardAssembly::Result ClipboardAssembly::Add(const ClipboardSet& chunk, int64_t now)
{
    if ((chunk.flags & ClipboardFirst) != 0)
    {
        Reset();
        m_active = true;
        m_serial = chunk.serial;
        m_kind = KindOf(chunk);
        m_deadline = now + ClipboardSetMs;
    }
    if (!m_active || chunk.serial != m_serial || KindOf(chunk) != m_kind || now >= m_deadline ||
        m_text.size() + chunk.length > MaxClipboardBytes)
    {
        Reset();
        return Result::Dropped;
    }
    m_text.append(chunk.text, chunk.length);
    if ((chunk.flags & ClipboardLast) == 0)
    {
        return Result::Pending;
    }
    m_active = false;
    for (const char byte : m_text)
    {
        if (byte == 0)
        {
            Reset();
            return Result::Dropped;
        }
    }
    if (m_kind == ClipboardKind::Text && !ValidUtf8(m_text.data(), m_text.size()))
    {
        Reset();
        return Result::Dropped;
    }
    return Result::Complete;
}

void ClipboardAssembly::Expire(int64_t now)
{
    if (m_active && now >= m_deadline)
    {
        Reset();
    }
}

void ClipboardAssembly::Reset()
{
    m_text.clear();
    m_active = false;
}

std::string ClipboardAssembly::Take()
{
    m_active = false;
    return std::exchange(m_text, std::string());
}

} // namespace FeatherOS::Desktop::Wire
