#ifndef FEATHEROS_USER_DESKTOP_CLIENT_WINDOW_H
#define FEATHEROS_USER_DESKTOP_CLIENT_WINDOW_H

#include "user/desktop/client/connection.h"
#include "user/desktop/wire/messages.h"
#include "user/graphics/dirty_region.h"
#include "user/graphics/region.h"
#include "user/graphics/surface.h"

#include <stddef.h>
#include <stdint.h>

namespace FeatherOS::Desktop
{

// One surface of a Connection (design 4). The program draws into a buffer the server has
// released, commits it, and gets another from BeginDraw.
//
// - Buffers: one memory object each, made when BeginDraw finds none released. At most
//   MaxBuffers per window, so a third exists only while two are held by the server; when all are
//   held BeginDraw returns null and the program Dispatches (which delivers the Release) and tries
//   again. A buffer the server has not released is never drawn into. The Release is read by
//   Dispatch, not by BeginDraw, so a program that draws twice between two Dispatch calls uses
//   more buffers.
// - Stale region: a buffer is as old as the commit it was last drawn for. BeginDraw copies from
//   the newest committed buffer everything that changed since (the damage of the commits after
//   it, kept for the last HistoryDepth commits, or the whole buffer when older or never drawn),
//   so the program draws only what changed and the returned surface shows the complete picture.
//   stale gets that region, in buffer pixels. For the first buffer, and after a resize, it is
//   the whole buffer and nothing was copied: the program draws everything.
// - Resize: takes effect at the next BeginDraw (a draw in progress keeps its size). The old
//   buffers are destroyed then; the one the server shows stays mapped there until the commit of
//   the new size replaces it.
// - Commit: EndDraw sends Attach, Damage, Commit; the serial is that of the newest Configure
//   received before BeginDraw (a commit that attaches nothing, from RequestFrame alone or an empty
//   draw, repeats the last commit's: it acknowledges no new size). A BeginDraw without EndDraw
//   keeps its buffer, and a second BeginDraw returns the same surface and stale region. An EndDraw
//   with empty damage (after clipping to the buffer) commits nothing: the buffer is released again
//   and holds the newest picture, the program having changed nothing.
// - The surface BeginDraw returns is valid until EndDraw, Resize's next BeginDraw, Destroy or the
//   window's destruction; the pixels are read-write memory shared with the server.
class Window
{
public:
    static constexpr uint32_t MaxBuffers = 3;
    static constexpr uint32_t HistoryDepth = 4;

    Window() = default;
    ~Window();
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    // The first buffers will be width x height; false for a size outside the server's limits, a
    // connection that is not open, or too many windows.
    bool Create(Connection* connection, uint32_t width, uint32_t height,
                Graphics::PixelFormat format = Graphics::PixelFormat::Xrgb);
    bool Valid() const;
    uint32_t Number() const;

    bool SetTitle(const char* title);
    bool SetSizeLimits(uint32_t min_width, uint32_t min_height, uint32_t max_width,
                       uint32_t max_height);
    bool SetPointer(Wire::PointerShape shape);
    // Pending until the next commit; counts only for ARGB buffers.
    bool SetOpaque(const Graphics::Rectangle& area);

    bool Resize(uint32_t width, uint32_t height);
    // The size the next BeginDraw gives.
    uint32_t Width() const;
    uint32_t Height() const;

    Graphics::Surface* BeginDraw(Graphics::Region* stale);
    bool EndDraw(const Graphics::Region& damage);
    // A Frame event after the next commit, or after this call's own when no draw is in progress.
    bool RequestFrame();
    // DestroySurface and DestroyBuffer; the window can be Created again.
    void Destroy();

    // The newest Configure received; 0 before the first.
    bool Configured() const;
    uint32_t ConfigureSerial() const;
    uint32_t ConfiguredWidth() const;
    uint32_t ConfiguredHeight() const;
    uint32_t ConfiguredState() const;

    // The number of the buffer between BeginDraw and EndDraw, else 0; for the robustness modes.
    uint32_t DrawingBuffer() const;
    // Buffers made and not given up, for the tests.
    uint32_t BufferCount() const;

private:
    friend class Connection;

    enum class State : uint8_t
    {
        Free, // never attached, or released
        Drawing,
        Held, // committed; the server has it until it says Release
    };

    struct Slot
    {
        bool used = false;
        State state = State::Free;
        uint32_t number = 0;
        uint32_t* pixels = nullptr;
        uint64_t bytes = 0;
        // The commit whose picture the buffer holds; 0 never.
        uint64_t content = 0;
        Graphics::Surface view = Graphics::Surface::View(nullptr, 0, 0);
    };

    bool Usable() const;
    // One write attempt, then whether the request went into a live connection.
    bool Finish(bool sent);
    void NoteConfigure(uint32_t serial, uint32_t width, uint32_t height, uint32_t state);
    bool NoteRelease(uint32_t buffer);
    void Detach();

    Slot* ChooseFree();
    Slot* MakeSlot();
    void DropSlot(Slot* slot, bool server_knows);
    void ReturnZombie();
    void ApplyResize();
    void ComputeStale(const Slot* slot, Graphics::Region* stale, bool* copy) const;
    Graphics::Rectangle Whole() const;

    Connection* m_connection = nullptr;
    uint32_t m_number = 0;
    Graphics::PixelFormat m_format = Graphics::PixelFormat::Xrgb;
    // The size of the buffers that exist, and of the next ones.
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    uint32_t m_next_width = 0;
    uint32_t m_next_height = 0;
    Slot m_slots[MaxBuffers];
    Slot* m_newest = nullptr;
    Slot* m_drawing = nullptr;
    Graphics::Region m_draw_stale;
    uint32_t m_draw_serial = 0;
    // The serial of the last commit that attached a buffer, 0 before the first: what a commit
    // that attaches nothing sends, since it acknowledges no new size.
    uint32_t m_committed_serial = 0;
    bool m_frame_requested = false;
    uint64_t m_commits = 0;
    Graphics::Region m_history[HistoryDepth];
    // A buffer destroyed while the server showed it (at most one: a resize leaves no newest
    // buffer): the server's mapping stays until the next commit, and the limits count it till then.
    bool m_zombie = false;
    uint64_t m_zombie_bytes = 0;
    bool m_configured = false;
    uint32_t m_serial = 0;
    uint32_t m_configured_width = 0;
    uint32_t m_configured_height = 0;
    uint32_t m_configured_state = 0;
};

} // namespace FeatherOS::Desktop

#endif
