#ifndef FEATHEROS_USER_DESKTOP_WIRE_CLIPBOARD_MESSAGES_H
#define FEATHEROS_USER_DESKTOP_WIRE_CLIPBOARD_MESSAGES_H

#include <stddef.h>
#include <stdint.h>
#include <string>

// The clipboard (M44 design 1.1, D4): a request in chunks, a get, and the answer in chunks. What it
// holds is text or, since wire version 11, a list of files (docs/design/files-usb-ui.md P1).

namespace FeatherOS::Desktop::Wire
{

constexpr uint32_t ClipboardChunkLength = 480;
constexpr uint32_t MaxClipboardBytes = 64U * 1024;
constexpr uint32_t ClipboardFirst = 1;
constexpr uint32_t ClipboardLast = 2;
constexpr int64_t ClipboardSetMs = 2000;
// A chunk of a drag's content (drag_messages.h): refused as a clipboard chunk, required as a
// drag one, so a drag never reaches the clipboard.
constexpr uint32_t ClipboardDrag = 0x10;
// Bits 8 to 15 of the flags.
constexpr uint32_t ClipboardKindShift = 8;
constexpr uint32_t ClipboardKindMask = 0xFFU << ClipboardKindShift;

enum class ClipboardKind : uint8_t
{
    Text = 0,
    Files = 2,
};

// From the keyboard's owner (object 0); ClipboardData is the same body from the compositor. A
// chunk's bytes need not end on a character: only the whole text is checked.
struct ClipboardSet
{
    static constexpr Opcode Op = Opcode::ClipboardSet;
    static constexpr Opcode EventOp = Opcode::ClipboardData;
    uint32_t serial;
    uint32_t flags; // ClipboardFirst, ClipboardLast, the kind in ClipboardKindMask
    uint32_t length;
    char text[ClipboardChunkLength];
};
static_assert(sizeof(ClipboardSet) == 492 && offsetof(ClipboardSet, serial) == 0 &&
              offsetof(ClipboardSet, flags) == 4 && offsetof(ClipboardSet, length) == 8 &&
              offsetof(ClipboardSet, text) == 12);

struct ClipboardGet // object 0
{
    static constexpr Opcode Op = Opcode::ClipboardGet;
    uint32_t serial;
};
static_assert(sizeof(ClipboardGet) == 4 && offsetof(ClipboardGet, serial) == 0);

// Only the two flag bits and a known kind, at most a chunk of bytes, and every byte after them
// zero.
bool ValidClipboardChunk(const ClipboardSet& chunk);
// For a chunk that has passed ValidClipboardChunk.
ClipboardKind KindOf(const ClipboardSet& chunk);

// The chunks of one text in order, all of one kind. Nothing is allocated from a length the peer
// gave: the text grows by at most a chunk at a time and never past MaxClipboardBytes.
class ClipboardAssembly
{
public:
    enum class Result : uint8_t
    {
        Pending,
        Complete,
        Dropped,
    };

    // `chunk` has passed ValidClipboardChunk. A first chunk starts over and fixes the kind; any
    // other must continue the serial in progress with the same kind; after 2 s, past the bound, or
    // in the wrong order the text is dropped whole. A finished text has no NUL, and a Text one is
    // UTF-8. A Files one is checked by whoever takes it: this library does not know the list.
    Result Add(const ClipboardSet& chunk, int64_t now);
    // Drops a text that was not finished in time.
    void Expire(int64_t now);
    void Reset();
    bool Active() const
    {
        return m_active;
    }
    // When an unfinished text is dropped, -1 for none.
    int64_t Deadline() const
    {
        return m_active ? m_deadline : -1;
    }
    // The kind of the set in progress or just finished.
    ClipboardKind Kind() const
    {
        return m_kind;
    }
    std::string Take();

private:
    std::string m_text;
    bool m_active = false;
    ClipboardKind m_kind = ClipboardKind::Text;
    uint32_t m_serial = 0;
    int64_t m_deadline = 0;
};

} // namespace FeatherOS::Desktop::Wire

#endif
