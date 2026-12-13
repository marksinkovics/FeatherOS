#ifndef FEATHEROS_USER_DESKTOP_WIRE_DRAG_MESSAGES_H
#define FEATHEROS_USER_DESKTOP_WIRE_DRAG_MESSAGES_H

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

// Drag and drop (docs/design/drag-and-drop.md section 1, since wire version 12). The content
// travels in ClipboardSet and ClipboardData with ClipboardDrag set; `serial` is the source's id
// going in and the compositor's drag number going out. Included by messages.h after
// clipboard_messages.h, and by nothing else.

namespace FeatherOS::Desktop::Wire
{

constexpr uint32_t DragCopy = 1;
constexpr uint32_t DragMove = 2;
constexpr uint32_t DragActions = DragCopy | DragMove;
// DragDrop::flags: the source is not a trusted program.
constexpr uint32_t DragSourceRestricted = 1;
// DragDrop::flags: a confined target's drop of one file; no content follows, and the target asks
// the portal for the file by the drag number (docs/design/drag-and-drop.md 9).
constexpr uint32_t DragGrantDrop = 2;

constexpr uint32_t DragTypesLength = 128;

// The file types a surface takes, as PortalOpen's extensions: names without the dot, separated by
// spaces or commas. Only a confined client needs it; the last one sent counts.
struct DragTypes // object: the surface
{
    static constexpr Opcode Op = Opcode::DragTypes;
    char extensions[DragTypesLength];
};
static_assert(sizeof(DragTypes) == 128);

struct DragStart // object 0
{
    static constexpr Opcode Op = Opcode::DragStart;
    uint32_t id;      // the client's, not 0
    uint32_t kind;    // ClipboardKind
    uint32_t actions; // DragCopy, DragMove
    uint32_t button;  // as in PointerButton
};
static_assert(sizeof(DragStart) == 16 && offsetof(DragStart, id) == 0 &&
              offsetof(DragStart, kind) == 4 && offsetof(DragStart, actions) == 8 &&
              offsetof(DragStart, button) == 12);

struct DragAccept // object: the surface
{
    static constexpr Opcode Op = Opcode::DragAccept;
    uint32_t drag;
    uint32_t action; // 0 refuses, else one of the offered actions
};
static_assert(sizeof(DragAccept) == 8 && offsetof(DragAccept, drag) == 0 &&
              offsetof(DragAccept, action) == 4);

struct DragCancel // object 0
{
    static constexpr Opcode Op = Opcode::DragCancel;
    uint32_t id;
};
static_assert(sizeof(DragCancel) == 4 && offsetof(DragCancel, id) == 0);

struct DragEnter // object: the surface
{
    static constexpr Opcode Op = Opcode::DragEnter;
    uint32_t drag;
    uint32_t kind;
    uint32_t actions;
    uint32_t count; // items
    int32_t x;
    int32_t y;
};
static_assert(sizeof(DragEnter) == 24 && offsetof(DragEnter, drag) == 0 &&
              offsetof(DragEnter, kind) == 4 && offsetof(DragEnter, actions) == 8 &&
              offsetof(DragEnter, count) == 12 && offsetof(DragEnter, x) == 16 &&
              offsetof(DragEnter, y) == 20);

struct DragMotion // object: the surface
{
    static constexpr Opcode Op = Opcode::DragMotion;
    uint32_t drag;
    int32_t x;
    int32_t y;
    uint32_t modifiers;
};
static_assert(sizeof(DragMotion) == 16 && offsetof(DragMotion, drag) == 0 &&
              offsetof(DragMotion, x) == 4 && offsetof(DragMotion, y) == 8 &&
              offsetof(DragMotion, modifiers) == 12);

struct DragLeave // object: the surface
{
    static constexpr Opcode Op = Opcode::DragLeave;
    uint32_t drag;
};
static_assert(sizeof(DragLeave) == 4 && offsetof(DragLeave, drag) == 0);

struct DragDrop // object: the surface
{
    static constexpr Opcode Op = Opcode::DragDrop;
    uint32_t drag;
    uint32_t kind;
    uint32_t action;
    int32_t x;
    int32_t y;
    uint32_t modifiers;
    uint32_t flags; // DragSourceRestricted
};
static_assert(sizeof(DragDrop) == 28 && offsetof(DragDrop, drag) == 0 &&
              offsetof(DragDrop, kind) == 4 && offsetof(DragDrop, action) == 8 &&
              offsetof(DragDrop, x) == 12 && offsetof(DragDrop, y) == 16 &&
              offsetof(DragDrop, modifiers) == 20 && offsetof(DragDrop, flags) == 24);

struct DragEnd // object 0, to the source
{
    static constexpr Opcode Op = Opcode::DragEnd;
    uint32_t id;
    uint32_t action; // 0: nothing was dropped
};
static_assert(sizeof(DragEnd) == 8 && offsetof(DragEnd, id) == 0 && offsetof(DragEnd, action) == 4);

// An id, a known kind and at least one of the known actions. The button is the seat's to check.
bool ValidDragStart(const DragStart& start);
// At most one known action.
bool ValidDragAccept(const DragAccept& accept);
// ClipboardDrag set, and everything else as ValidClipboardChunk asks.
bool ValidDragChunk(const ClipboardSet& chunk);

// The declared extensions, lower case; at most MaxDragTypes, each 1 to 15 letters or digits.
// False for anything else, so a surface either declares a clean list or none.
constexpr size_t MaxDragTypes = 16;
bool ParseDragTypes(const DragTypes& types, std::vector<std::string>* extensions);
// Whether `path`'s last component ends in `.<one of extensions>`, case aside. A name that is only
// the extension (".txt") has none.
bool PathHasType(std::string_view path, const std::vector<std::string>& extensions);

} // namespace FeatherOS::Desktop::Wire

#endif
