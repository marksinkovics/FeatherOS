#ifndef FEATHEROS_USER_UI_OFFSCREEN_HOST_H
#define FEATHEROS_USER_UI_OFFSCREEN_HOST_H

#include "host.h"

#include <stddef.h>

#include <deque>
#include <string>
#include <vector>

namespace FeatherOS::UI
{

// A host over one surface of its own, for tests and the host renderer. A frame request and a null
// BeginFrame that is later allowed again both make TakeFrameReady true, which stands for the
// host's frame event; Wait gives it as a FrameReady event once the posted events are done. The
// clock is the test's: it moves with SetNow, and Wait with nothing to give moves it to the
// deadline.
//
// The window sits at the output's origin. A popup gets a premultiplied surface of its own, placed
// by Desktop::PlacePopup against the output; it is not drawn into the window's surface until
// Compose, which lays the popups over the window in the order they opened.
class OffscreenHost : public Host
{
private:
    class Popup;

public:
    // What a test sees of an open popup.
    class PopupView
    {
    public:
        virtual ~PopupView() = default;
        // The surface's top-left in the output's pixels.
        virtual Point Position() const = 0;
        virtual PopupKind Kind() const = 0;
        virtual const PopupPlacement& Placement() const = 0;
        virtual const Graphics::Surface& Pixels() const = 0;
        // The damage of every ended frame.
        virtual const std::vector<Graphics::Region>& Frames() const = 0;
        // The host that events for the popup name.
        virtual const SurfaceHost& Handle() const = 0;
    };

public:
    // The pixels start as a colour no theme uses, so a missing repaint shows.
    static constexpr uint32_t Unpainted = 0x00FF00FF;

    // Before the Window that takes it is made.
    void SetScale(int32_t scale);
    int32_t Scale() const override;

    explicit OffscreenHost(Size size);
    // The window's own surface in `format` (premultiplied ARGB for a layer with a transparent
    // root).
    OffscreenHost(Size size, Graphics::PixelFormat format);
    // The output the popups are placed in is `output`.
    OffscreenHost(Size size, Size output,
                  Graphics::PixelFormat format = Graphics::PixelFormat::Xrgb);
    ~OffscreenHost() override;
    OffscreenHost(const OffscreenHost&) = delete;
    OffscreenHost& operator=(const OffscreenHost&) = delete;

    Size GetSize() const override;
    Graphics::Surface* BeginFrame() override;
    void EndFrame(const Graphics::Region& damage) override;
    void RequestFrame() override;
    bool Wait(uint64_t deadline_ms, HostEvent* event) override;
    uint64_t NowMs() override;
    void SetPointerShape(PointerId shape) override;
    void SetTitle(const char* title) override;
    std::unique_ptr<SurfaceHost> OpenPopup(const PopupPlacement& placement, Size size,
                                           PopupKind kind) override;
    Size OutputSize() const override;

    // Without a call the output is the window's size, also after a Resize.
    void SetOutputSize(Size output);
    // The popups that are open, in the order they opened.
    std::vector<const PopupView*> Popups() const;
    // How many popups were ever opened.
    size_t PopupsOpened() const;
    // While true, OpenPopup returns null.
    void SetPopupsRefused(bool refused);
    void SetTextInput(const TextInputInfo* info) override;

    void Post(const HostEvent& event);
    size_t PendingEvents() const;
    void SetNow(uint64_t now_ms);
    PointerId Shape() const;
    // How often the toolkit asked for a pointer shape.
    size_t ShapeCalls() const;
    const std::string& Title() const;
    // What the window last told the host about text input: null when none, and how often it did.
    const TextInputInfo* TextInputState() const;
    size_t TextInputCalls() const;

    // A new surface of the new size, filled with Unpainted.
    void Resize(Size size);
    // While true, BeginFrame gives null; setting it false signals the frame owed.
    void SetBeginFrameFails(bool fails);
    bool TakeFrameReady();

    size_t RequestCount() const;
    size_t BeginFrameCount() const;
    // The damage of every ended frame.
    const std::vector<Graphics::Region>& Frames() const;
    // The picture: the window's pixels with the popups over them.
    const Graphics::Surface& Compose() const;
    // The window's pixels alone.
    const Graphics::Surface& WindowPixels() const;

private:
    int32_t m_scale = 1000;
    Graphics::Surface m_surface;
    mutable Graphics::Surface m_composed;
    Size m_output;
    bool m_output_set;
    bool m_popups_refused;
    size_t m_popups_opened;
    std::vector<Popup*> m_popups;
    bool m_fails;
    bool m_owed;
    bool m_ready;
    size_t m_requests;
    size_t m_begun;
    std::vector<Graphics::Region> m_frames;
    std::deque<HostEvent> m_events;
    uint64_t m_now;
    PointerId m_shape;
    size_t m_shape_calls;
    std::string m_title;
    bool m_text_input_set;
    TextInputInfo m_text_input;
    size_t m_text_input_calls;
};

} // namespace FeatherOS::UI

#endif
