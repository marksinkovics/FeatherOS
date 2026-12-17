#ifndef FEATHEROS_USER_UI_CONTROLS_NAVIGATION_STACK_H
#define FEATHEROS_USER_UI_CONTROLS_NAVIGATION_STACK_H

#include "../animation.h"
#include "../menu.h"
#include "../widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::UI
{

class Label;
class PushButton;

// A stack of screens under a bar: a centred title and, past the root, a back button named after
// the screen below. A push slides the new screen in from the right while the one below moves left
// by 30% of the width and fades; a pop is the reverse. The slide is instant when animations are
// off (SetAnimated), under reduce-motion, or when the stack is not in a window yet.
//
// Only the top screen is visible, laid out and in the focus order, except during a slide, when the
// screen it covers stays (its pointer events are blocked, Tab is not). The stack owns a popped
// screen until its slide ends. The fade is a veil of the theme's `surface` over the covered
// screen, so screens are meant to sit on that colour.
//
// A push focuses the first focusable widget of the new screen, or the back button when it has
// none. A pop focuses the widget that was focused in the screen below when it pushed, if that is
// still there, else the first focusable one. Escape and Super+[ pop while the depth is above 1 and
// are not taken at the root, and so does a press of the mouse's back button that reaches the stack
// (over it, and not taken by a widget in it). A new push or pop ends a slide that is running.
class NavigationStack : public Widget
{
public:
    static constexpr uint32_t DurationMs = 240;
    // How far the covered screen moves, in thousandths of the width.
    static constexpr int32_t UnderShiftMilli = 300;
    static constexpr int32_t BarPadding = 6;

    explicit NavigationStack(Window& window);

    // Replaces every screen with one at the root. Never calls the callback or moves the focus.
    void SetRoot(std::string_view title, std::unique_ptr<Widget> screen);
    // Pushes a screen; on an empty stack it is the root. `animate` false is a jump.
    void Push(std::string_view title, std::unique_ptr<Widget> screen, bool animate = true);
    // False at the root.
    bool Pop(bool animate = true);
    bool PopToRoot(bool animate = true);

    size_t Depth() const;
    // Empty without a root.
    const std::string& TopTitle() const;
    Widget* TopScreen() const;
    // The title of the screen at `index` (0 is the root), empty past the top.
    std::string TitleAt(size_t index) const;
    PushButton& BackButton() const;
    UI::Label& TitleLabel() const;

    // Adds a "Back" row to `menu` with the shortcut text Super+[: enabled while Depth() is above 1,
    // and it pops. The row is a snapshot: the application sets its menus again from SetOnChanged.
    // The stack must outlive the model.
    MenuItem& AddBackMenuItem(MenuModel& menu, std::string_view text = "Back");

    bool Animated() const;
    void SetAnimated(bool animated);
    bool Sliding() const;
    // Called with the new depth after a push or a pop, by code or by a key or the back button.
    void SetOnChanged(std::function<void(size_t)> callback);

    Size Measure(int32_t available_width) override;
    void Arrange(const Rectangle& bounds) override;
    bool StateAffectsPaint() const override;
    bool OnKey(const KeyEvent& event) override;
    bool OnPointer(const PointerEvent& event) override;
    bool OnAnimate(uint64_t now_ms) override;

private:
    enum class Phase : uint8_t
    {
        Idle,
        Waiting,
        Running,
    };

    bool InstantNow(bool animate) const;
    void Begin(Widget* over, Widget* under, bool pushing);
    void Finish();
    void Place();
    Rectangle ScreenRectangle(const Widget& screen) const;
    void UpdateBar();
    void FocusScreen(Widget& screen, bool restore);
    void Changed();

    Window& m_window;
    Widget* m_bar;
    PushButton* m_back;
    UI::Label* m_title;
    std::vector<Widget*> m_screens;
    Widget* m_leaving;
    Widget* m_over;
    Widget* m_under;
    Phase m_phase;
    bool m_pushing;
    bool m_animated;
    int32_t m_progress;
    Animation m_motion;
    std::string m_empty;
    std::function<void(size_t)> m_on_changed;
};

} // namespace FeatherOS::UI

#endif
