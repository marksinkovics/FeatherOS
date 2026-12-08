#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_CLIPBOARD_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_CLIPBOARD_H

#include "user/desktop/wire/messages.h"

#include <stdint.h>
#include <string>

namespace FeatherOS::Desktop
{

// The one text of the session (M44 design 1.1, D4). Who may set or get is the server's decision;
// this keeps the text, takes a set in chunks from one sender at a time, and drops what is
// unfinished after Wire::ClipboardSetMs. Pure; time is the loop's milliseconds.
class ClipboardStore
{
public:
    enum class Outcome : uint8_t
    {
        Pending,
        Stored,
        Dropped,
    };

    // `chunk` has passed Wire::ValidClipboardChunk. A chunk from another sender that is not a
    // first one ends the set in progress. The text stands until a set finishes; one that is
    // dropped leaves it as it was.
    Outcome Set(uint32_t sender, const Wire::ClipboardSet& chunk, int64_t now);
    // `sender` stopped being the keyboard's owner: its unfinished set is dropped.
    void Abandon(uint32_t sender);
    void Expire(int64_t now);
    int64_t Deadline() const
    {
        return m_assembly.Deadline();
    }
    void Clear();
    const std::string& Text() const
    {
        return m_text;
    }
    // Changes at every stored set and at Clear, so a send in progress knows its text moved.
    uint64_t Generation() const
    {
        return m_generation;
    }

private:
    std::string m_text;
    uint64_t m_generation = 0;
    uint32_t m_sender = 0;
    Wire::ClipboardAssembly m_assembly;
};

} // namespace FeatherOS::Desktop

#endif
