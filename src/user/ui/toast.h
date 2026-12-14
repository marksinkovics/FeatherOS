#ifndef FEATHEROS_USER_UI_TOAST_H
#define FEATHEROS_USER_UI_TOAST_H

#include "animation.h"
#include "controls/label.h"
#include "controls/simple.h"
#include "glyph_ids.h"
#include "widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

class Window;

// One toast (design 1.6): a layer as large as the window with a box 290 wide (the window's width
// less 16 at most), `raised` with a 1 px `line` border (`ContrastBorderWidth` in a high-contrast
// theme), radius 6, the `Notification` shadow, padding 9, gap 9: a 20 px glyph in `accent`, the
// title in `text` over the body in `muted`, and a 26x24 button with a 12 px close glyph. The box
// sits 8 px in from the window's top and right edges, or 6 px below the toast before it. Only the
// box takes the pointer; a press on it goes no further.
//
// It comes in over InMs, fading while it moves InShift px left, and goes over OutMs, fading while
// it moves OutShift px right; with reduce motion both are at once.
class ToastView final : public Widget
{
public:
    static constexpr int32_t Width = 290;
    static constexpr int32_t EdgeMargin = 8;
    static constexpr int32_t Padding = 9;
    static constexpr int32_t Gap = 9;
    static constexpr int32_t GlyphSize = 20;
    static constexpr int32_t CloseWidth = 26;
    static constexpr int32_t CloseHeight = 24;
    static constexpr int32_t CloseGlyphSize = 12;
    static constexpr int32_t Spacing = 6;
    static constexpr uint32_t InMs = 140;
    static constexpr uint32_t OutMs = 120;
    static constexpr int32_t InShift = 10;
    static constexpr int32_t OutShift = 8;

    ToastView(GlyphId glyph, std::string_view title, std::string_view body);

    const std::string& Title() const;
    const std::string& Body() const;
    Widget& CloseButton() const;
    // A button under the body. Once per toast, before it is arranged.
    void SetAction(std::string_view text, std::function<void()> callback);
    // That button, or null.
    Widget* ActionButton() const;
    // A second button on the first one's row. After SetAction.
    void SetSecondAction(std::string_view text, std::function<void()> callback);
    Widget* SecondActionButton() const;

    // The toast this one sits below.
    void SetAbove(const ToastView* above);
    const ToastView* Above() const;
    // The box in the layer's coordinates, as of the last layout.
    Rectangle Box() const;
    // Called when the close button is used.
    void SetOnClose(std::function<void()> callback);
    // Called when the box is pressed and released, away from the close button.
    void SetOnPress(std::function<void()> callback);
    // Called once the leaving motion is over.
    void SetOnGone(std::function<void()> callback);

    // Starts the coming-in motion at the next frame; none under reduce motion.
    void Enter();
    // Starts the leaving motion at the next frame and returns false; true when there is none
    // (reduce motion), so the toast can go at once.
    bool Leave();
    bool Leaving() const;

    void Arrange(const Rectangle& bounds) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    bool StateAffectsPaint() const override;
    Rectangle HitBounds() const override;
    bool OnAnimate(uint64_t now_ms) override;
    bool LayerTransition(uint64_t now_ms, uint8_t* opacity, Point* offset) const override;

private:
    enum class Phase : uint8_t
    {
        Shown,
        EnterWaiting,
        Entering,
        LeaveWaiting,
        Leaving,
    };

    Rectangle DamageArea(const Rectangle& box) const;

    Widget* m_catcher;
    GlyphView* m_glyph;
    UI::Label* m_title;
    UI::Label* m_body;
    Widget* m_close;
    Widget* m_action = nullptr;
    Widget* m_second = nullptr;
    const ToastView* m_above;
    Rectangle m_box;
    Phase m_phase;
    Animation m_animation;
    std::function<void()> m_on_close;
    std::function<void()> m_on_press;
    std::function<void()> m_on_gone;
};

// What a window keeps of its toasts (design 1.8.2): at most MaximumToasts show at once, and a
// newer one sends the oldest away; each leaves by itself LifetimeMs after it came, or at its
// close button.
class ToastStack
{
public:
    static constexpr size_t MaximumToasts = 4;
    static constexpr uint32_t LifetimeMs = 4500;

    explicit ToastStack(Window& window);
    ToastStack(const ToastStack&) = delete;
    ToastStack& operator=(const ToastStack&) = delete;

    void Show(GlyphId glyph, const std::string& title, const std::string& body);
    // The toasts in the window, those on their way out included.
    size_t Count() const;
    // Oldest first.
    ToastView* At(size_t index) const;

private:
    void Dismiss(ToastView* toast);
    void Remove(ToastView* toast);

    Window& m_window;
    std::vector<ToastView*> m_toasts;
};

} // namespace FeatherOS::UI

#endif
