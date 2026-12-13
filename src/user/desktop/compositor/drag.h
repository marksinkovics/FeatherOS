#ifndef FEATHEROS_USER_DESKTOP_COMPOSITOR_DRAG_H
#define FEATHEROS_USER_DESKTOP_COMPOSITOR_DRAG_H

#include "user/desktop/compositor/clipboard.h"
#include "user/desktop/compositor/seat.h"
#include "user/desktop/wire/messages.h"

#include <stdint.h>
#include <string>

namespace FeatherOS::Desktop
{

constexpr int64_t DragRaiseMs = 700;

enum class DragState : uint8_t
{
    Idle,
    Collecting, // the content is arriving; the pointer is still the source's
    Dragging,
    Dropped,
    Cancelled,
};

// Why a drag ended. Only Dropped carries an action.
enum class DragReason : uint8_t
{
    Dropped,
    Refused, // the start was not allowed
    ReleasedEarly,
    BadContent,
    Timeout,
    NotGrabbed, // the seat no longer had the press
    NotAccepted,
    Escape,
    SourceCancel,
    Closed, // lock or idle
    Hidden, // console switch
    LostInput,
    SourceGone,
    TargetGone,
};

// What the server found out about a DragStart. `surface` is the sender's surface that holds the
// press of the named button (Seat::PressSurface), 0 for none or another client's.
struct DragGate
{
    SurfaceId surface;
    bool desk_open;
    bool grab_active; // a compositor grab or a popup grab
    bool restricted;  // the sender is not a trusted program
};

// All a surface learns before a drop.
struct DragOffer
{
    uint32_t drag;
    uint32_t kind;
    uint32_t actions;
    uint32_t count;
};

// It may not call the Drag from a callback. Coordinates are the surface's.
class DragHost
{
public:
    DragHost() = default;
    DragHost(const DragHost&) = delete;
    DragHost& operator=(const DragHost&) = delete;
    virtual ~DragHost() = default;

    // Seat::TakeGrab.
    virtual bool DragGrab(SurfaceId surface, uint32_t button) = 0;
    virtual void DragEnter(SurfaceId surface, const DragOffer& offer, int32_t x, int32_t y) = 0;
    virtual void DragMotion(SurfaceId surface, uint32_t drag, int32_t x, int32_t y,
                            uint32_t modifiers) = 0;
    virtual void DragLeave(SurfaceId surface, uint32_t drag) = 0;
    virtual void DragDrop(SurfaceId surface, const DragOffer& offer, uint32_t action, int32_t x,
                          int32_t y, uint32_t modifiers, bool source_restricted,
                          const std::string& content) = 0;
    // The pointer stayed over the surface for DragRaiseMs.
    virtual void DragRaise(SurfaceId surface) = 0;
    virtual void DragEnd(uint32_t client, uint32_t id, uint32_t action, DragReason reason) = 0;
};

// The one drag of the session (docs/design/drag-and-drop.md section 2). Pure; time is the loop's
// milliseconds. Every Start gets exactly one DragEnd. A drag is Dragging only between a DragGrab
// that succeeded and the release of its button or a cancel, and the content leaves only in a
// DragDrop to the surface that accepted and is under the pointer at that release.
class Drag
{
public:
    explicit Drag(DragHost* host);

    // `start` has passed Wire::ValidDragStart.
    void Start(uint32_t client, const Wire::DragStart& start, const DragGate& gate, int64_t now);
    // `chunk` has passed Wire::ValidDragChunk. Ignored unless it is from the source, for the drag
    // still being collected.
    void Content(uint32_t client, const Wire::ClipboardSet& chunk, int64_t now);
    // The surface under the pointer, 0 for none; on every motion and every change of the scene.
    void Over(SurfaceId surface, uint32_t client, int32_t x, int32_t y, uint32_t modifiers,
              int64_t now);
    // `accept` has passed Wire::ValidDragAccept. Ignored unless it comes from the surface under
    // the pointer and names this drag. An action that was not offered refuses.
    void Accept(uint32_t client, SurfaceId surface, const Wire::DragAccept& accept);
    // A button went up with `surface` under the pointer at (x, y) of it.
    void Release(uint32_t button, SurfaceId surface, int32_t x, int32_t y, uint32_t modifiers,
                 int64_t now);
    // DragCancel.
    void CancelBySource(uint32_t client, uint32_t id);
    void Cancel(DragReason reason);
    void SurfaceRemoved(SurfaceId surface);
    void ClientGone(uint32_t client);
    void Tick(int64_t now);
    // When Tick has something to do, -1 for never.
    int64_t Deadline() const;

    DragState State() const
    {
        return m_state;
    }
    bool Active() const
    {
        return m_state == DragState::Collecting || m_state == DragState::Dragging;
    }
    // The action the surface under the pointer accepted, 0 for none.
    uint32_t Accepted() const
    {
        return m_accepted;
    }
    uint32_t Button() const
    {
        return m_button;
    }
    // For the drag image; only while Dragging.
    const DragOffer& Offer() const
    {
        return m_offer;
    }
    const std::string& Label() const
    {
        return m_store.Bytes();
    }

private:
    void Leave();
    void End(DragReason reason);

    DragHost* m_host;
    DragState m_state = DragState::Idle;
    ClipboardStore m_store;
    DragOffer m_offer = {};
    uint32_t m_next = 0;
    uint32_t m_client = 0;
    uint32_t m_id = 0;
    uint32_t m_button = 0;
    SurfaceId m_source = 0;
    bool m_restricted = false;
    int64_t m_deadline = 0;

    SurfaceId m_over = 0;
    uint32_t m_over_client = 0;
    uint32_t m_accepted = 0;
    int32_t m_x = 0;
    int32_t m_y = 0;
    uint32_t m_modifiers = 0;
    int64_t m_raise = -1;
};

} // namespace FeatherOS::Desktop

#endif
