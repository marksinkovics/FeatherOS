#ifndef FEATHEROS_USER_GRAPHICS_DISPLAY_H
#define FEATHEROS_USER_GRAPHICS_DISPLAY_H

#include "dirty_region.h"
#include "surface.h"

#include <stddef.h>
#include <stdint.h>

// The screen surface lives as long as the Display; Swift needs to be told a pointer into it is
// safe.
#ifdef __clang__
#define FEATHEROS_SWIFT_INTERIOR_POINTER __attribute__((swift_attr("import_unsafe")))
#else
#define FEATHEROS_SWIFT_INTERIOR_POINTER
#endif

namespace FeatherOS::Graphics
{

class Region;
class DisplayBackend;

enum class Status : int32_t
{
    Ok = 0,
    Timeout,
    Interrupted,
    NotOpen,
    OpenFailed,
    InfoFailed,
    AcquireFailed,
    PresentFailed,
    ReadFailed,
    OutOfMemory,
    ModeFailed,
};

enum class EventKind : uint8_t
{
    Release = 0,
    Press = 1,
    Repeat = 2,
    Shown = 3,
    Hidden = 4,
    Resized = 5,
    Unknown = 255,
};

constexpr uint32_t MaximumModes = 16;

struct Mode
{
    int32_t width;
    int32_t height;
};

struct Modes
{
    uint32_t count;
    bool changeable;
    Mode modes[MaximumModes];
};

struct Event
{
    EventKind kind;
    uint8_t modifiers;
    uint16_t code;
    uint32_t time_ms;
};

// The calls Display makes to the kernel, so that a test can replace them. Poll returns a positive
// number when the descriptor has something to read, 0 at the timeout and -1 with errno set.
struct System
{
    int (*Open)(const char* path);
    int (*Control)(int descriptor, unsigned long request, void* argument);
    long (*Read)(int descriptor, void* buffer, size_t length);
    int (*Poll)(int descriptor, int timeout_ms);
    int (*Close)(int descriptor);
};

const System* DefaultSystem();

class Display
{
public:
    Display();
    explicit Display(const System* system);
    Display(const Display&) = delete;
    Display(Display&& other) noexcept;
    Display& operator=(const Display&) = delete;
    ~Display();

    // On a console the framebuffer; elsewhere, when a program registered a window backend, a window
    // of the compositor, with the framebuffer as the fallback.
    Status Open();
    // acquire_flags are the FB_ACQUIRE_* flags of a first open; an open display keeps its own. A
    // window ignores them.
    Status Open(uint32_t acquire_flags);
    void Close();
    bool IsOpen() const;

    int32_t Width() const;
    int32_t Height() const;
    uint32_t Console() const;
    int Descriptor() const;
    int Error() const;
    FEATHEROS_SWIFT_INTERIOR_POINTER Surface* Screen();

    void Invalidate(int32_t x, int32_t y, int32_t width, int32_t height);
    void InvalidateAll();
    Status Present();
    // One FB_PRESENT per rectangle, clipped to the screen; the bounding box instead when there are
    // more than MaxPresentRectangles. Independent of Invalidate. Stops at the first failure and
    // returns it; a console that is not shown presents without error and without effect.
    Status Present(const Region& region);

    // A Resized event is delivered after Width, Height and Screen already have the new size; the
    // new surface is blank and wholly damaged, and the screen shows nothing until the next
    // present. The caller redraws.
    Status WaitEvent(int32_t timeout_ms, Event* event);
    // The sizes the display takes, best first; changeable is false when there is only the one.
    Status ListModes(Modes* modes);
    // Only the owner can; the size changes when the Resized event arrives.
    Status SetMode(int32_t width, int32_t height);
    Status DroppedEvents(uint32_t* count);

private:
    static constexpr size_t MaxPresentRectangles = 16;

    Status Note(Status status);
    Status Follow();
    bool OnConsole() const;

    const System* m_system;
    DisplayBackend* m_backend;
    bool m_open;
    int m_error;
    uint32_t m_console;
    Surface m_screen;
    DirtyRegion m_dirty;
};

} // namespace FeatherOS::Graphics

#endif
