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
class OffscreenHost : public Host
{
public:
    // The pixels start as a colour no theme uses, so a missing repaint shows.
    static constexpr uint32_t Unpainted = 0x00FF00FF;

    explicit OffscreenHost(Size size);

    Size GetSize() const override;
    Graphics::Surface* BeginFrame() override;
    void EndFrame(const Graphics::Region& damage) override;
    void RequestFrame() override;
    bool Wait(uint64_t deadline_ms, HostEvent* event) override;
    uint64_t NowMs() override;
    void SetPointerShape(PointerId shape) override;
    void SetTitle(const char* title) override;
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
    // The picture: the window's pixels.
    const Graphics::Surface& Compose() const;

private:
    Graphics::Surface m_surface;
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
