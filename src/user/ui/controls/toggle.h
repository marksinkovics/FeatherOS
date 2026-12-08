#ifndef FEATHEROS_USER_UI_CONTROLS_TOGGLE_H
#define FEATHEROS_USER_UI_CONTROLS_TOGGLE_H

#include "../animation.h"
#include "../layout.h"
#include "../text_cache.h"
#include "../widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>
#include <string_view>

namespace FeatherOS::UI
{

class Window;

// What a check box, a radio button and a switch share (design 1.6): an indicator at the left, a
// label 7 px after it, the row as tall as the larger of the two. The label belongs to the control,
// so a click on it counts. `HitBounds` grows to 24 px high around the row (design 1.3) and the
// picture stays as it is.
//
// It activates on a left press and release both inside the hit area, and on Space's release; a
// repeat activates nothing. Focus loss, Escape or a disable cancels a Space press. Enter does
// nothing. The callbacks run last in the handler that caused them and may remove the control.
class ToggleRow : public Widget
{
public:
    static constexpr int32_t LabelGap = 7;
    static constexpr int32_t HitHeight = 24;

    const std::string& Text() const;
    // Also the widget's accessibility label.
    void SetText(std::string_view text);
    bool Checked() const;

    Size Measure(int32_t available_width) override;
    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override;
    Rectangle HitBounds() const override;
    bool Focusable() const override;
    bool ShowsFocusRing() const override;
    int32_t FocusRadius() const override;
    bool StateAffectsPaint() const override;
    bool OnPointer(const PointerEvent& event) override;
    bool OnKey(const KeyEvent& event) override;
    void OnFocus(bool focused) override;
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    bool Perform(uint32_t sub, Action action, int32_t value, std::string_view text) override;

protected:
    ToggleRow(Role role, int32_t indicator_width, int32_t indicator_height, int32_t radius);

    // The indicator's pixels inside `box`, which is already in the canvas's coordinates.
    virtual void PaintIndicator(Graphics::Canvas& canvas, const Theme& theme, const Rectangle& box,
                                uint64_t now_ms) = 0;
    // A user activation: what a click or Space does.
    virtual void Activate() = 0;
    void SetCheckedState(bool checked);

private:
    void PaintRow(Graphics::Canvas& canvas, const PaintContext& context);
    int32_t RowHeight() const;
    bool InsideHit(Point position) const;
    void SetDown(bool pointer, bool key);

    mutable TextCache m_cache;
    std::string m_text;
    int32_t m_indicator_width;
    int32_t m_indicator_height;
    int32_t m_radius;
    bool m_checked;
    bool m_pointer_down;
    bool m_key_down;
};

class CheckBox : public ToggleRow
{
public:
    static constexpr int32_t Side = 16;
    static constexpr int32_t GlyphSize = 12;

    explicit CheckBox(std::string_view text = {});

    void SetChecked(bool checked);
    // Called with the new state after a click or Space, never after SetChecked.
    void SetOnToggled(std::function<void(bool)> callback);

protected:
    void PaintIndicator(Graphics::Canvas& canvas, const Theme& theme, const Rectangle& box,
                        uint64_t now_ms) override;
    void Activate() override;

private:
    std::function<void(bool)> m_on_toggled;
};

class RadioGroup;

// A radio button selects itself and never clears itself. In a RadioGroup it is the group's Tab
// stop when it is the selected one (or the first enabled one while none is), and arrow keys move
// the selection and the focus round the group.
class RadioButton : public ToggleRow
{
public:
    static constexpr int32_t Side = 16;
    static constexpr int32_t DotSize = 6;

    explicit RadioButton(std::string_view text = {});

    // Selecting one in a group clears the others; clearing one by hand is allowed (nothing is
    // selected then). Never calls a callback.
    void SetChecked(bool checked);
    // Called after a click, Space or an arrow key selected it.
    void SetOnSelected(std::function<void()> callback);

    bool Focusable() const override;
    bool OnKey(const KeyEvent& event) override;

protected:
    void PaintIndicator(Graphics::Canvas& canvas, const Theme& theme, const Rectangle& box,
                        uint64_t now_ms) override;
    void Activate() override;

private:
    friend class RadioGroup;

    RadioGroup* Group() const;
    void Select(bool by_user);

    std::function<void()> m_on_selected;
};

// A column or a row of radio buttons added with AddRadio, at most one of them checked. It is not
// a focus stop itself. Its padding of 3 px leaves room for the ring of an end radio, which the
// root clips to the group's bounds.
class RadioGroup : public Box
{
public:
    static constexpr int32_t FocusMargin = 3;

    explicit RadioGroup(Window& window, Direction direction = Direction::Column);

    // Takes the radio as a child; if it is checked and another already is, it is cleared.
    RadioButton& AddRadio(std::unique_ptr<RadioButton> radio);
    bool Describe(uint32_t sub, SemanticNode* node) const override;
    size_t RadioCount() const;
    RadioButton* RadioAt(size_t index) const;
    // The index of the checked radio; the count when none is.
    size_t Selected() const;
    // Out of range clears the selection. Never calls a callback.
    void SetSelected(size_t index);
    // Called with the index after a user selected a radio.
    void SetOnChanged(std::function<void(size_t)> callback);

private:
    friend class RadioButton;

    // The one radio that takes Tab; null when none is enabled.
    RadioButton* TabStop() const;
    void TabStopMoved(RadioButton* focus_to = nullptr);
    void Choose(RadioButton& radio, bool by_user);
    void Step(RadioButton& from, int32_t direction);

    Window& m_window;
    std::function<void(size_t)> m_on_changed;
};

// A 32x18 pill with a knob that slides in 120 ms, the track's colour with it; the knob's colour
// follows the target state at once. Under reduced motion both jump. The animation starts at the
// next frame, from wherever the knob is, so a reversal never jumps.
class Switch : public ToggleRow
{
public:
    static constexpr int32_t Width = 32;
    static constexpr int32_t Height = 18;
    static constexpr int32_t KnobSize = 14;
    static constexpr int32_t KnobTravel = 14;

    explicit Switch(std::string_view text = {});

    void SetChecked(bool checked);
    void SetOnToggled(std::function<void(bool)> callback);

    bool OnAnimate(uint64_t now_ms) override;

protected:
    void PaintIndicator(Graphics::Canvas& canvas, const Theme& theme, const Rectangle& box,
                        uint64_t now_ms) override;
    void Activate() override;

private:
    void Retarget();

    Animation m_motion;
    bool m_retarget;
    std::function<void(bool)> m_on_toggled;
};

} // namespace FeatherOS::UI

#endif
