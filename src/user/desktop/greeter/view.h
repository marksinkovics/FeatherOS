#ifndef FEATHEROS_USER_DESKTOP_GREETER_VIEW_H
#define FEATHEROS_USER_DESKTOP_GREETER_VIEW_H

#include "user/desktop/greeter/model.h"
#include "user/desktop/session/greeter_wire.h"
#include "user/desktop/wire/shell_messages.h"
#include "user/ui/controls/button.h"
#include "user/ui/controls/label.h"
#include "user/ui/controls/text_field.h"
#include "user/ui/geometry.h"
#include "user/ui/widget.h"

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <string>

namespace FeatherOS::Desktop::Greeter
{

constexpr int32_t CardWidth = 300;
constexpr int32_t ScreenMargin = 16;
constexpr int32_t ClockGap = 24;
constexpr int32_t ClockWidth = 360;
constexpr int32_t FootMarginX = 12;
constexpr int32_t FootMarginBottom = 10;
constexpr int32_t FootButtonWidth = 32;
constexpr int32_t FootButtonHeight = 28;
constexpr int32_t EndingWidth = 480;
// The dialog's box and the room its shadow takes around it.
constexpr int32_t DialogLayerWidth = 500;
constexpr int32_t DialogLayerHeight = 300;

// The lock screen's time and date (M43 1.6), centred in a box of ClockWidth.
class ClockView final : public UI::Widget
{
public:
    ClockView();

    void SetTexts(const std::string& time, const std::string& date);
    // The box's height; the width is ClockWidth.
    int32_t BoxHeight();

    void Arrange(const UI::Rectangle& bounds) override;

private:
    UI::Label* m_time;
    UI::Label* m_date;
};

// A spinner for the button while a check runs: the toolkit's busy pointer, in the button's place.
class SpinnerView final : public UI::Widget
{
public:
    static constexpr int32_t Size = 16;
    static constexpr uint32_t FrameMs = 100;

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override;
    bool OnAnimate(uint64_t now_ms) override;
    bool StateAffectsPaint() const override;
};

// The card (M43 1.6): the avatar, the name and role, the protected field with its button and the
// message line, in a raised box with a shadow. The view's bounds are the box and the shadow's
// margins; Box() is the box in them.
class CardView final : public UI::Widget
{
public:
    struct Callbacks
    {
        // Enter in the field, or the button.
        std::function<void()> submit;
        // Escape: the view has already cleared the field.
        std::function<void()> escape;
    };

    CardView(UI::Window& window, const Model& model, int32_t box_width, Callbacks callbacks);

    static UI::Insets ShadowInsets(int32_t scale = 1000);

    // Takes the texts and states from the model; true when the buffer's size changed.
    bool Sync(uint64_t now_ms);
    UI::Size BufferSize();
    UI::Rectangle Box();
    UI::TextField& Field();
    UI::PushButton& Button();
    size_t FieldLength() const;

    void Arrange(const UI::Rectangle& bounds) override;
    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override;
    bool OnKey(const UI::KeyEvent& event) override;
    bool OnText(char32_t code_point) override;
    bool StateAffectsPaint() const override;

private:
    int32_t BoxHeight();
    UI::Window& m_window;
    const Model& m_model;
    int32_t m_box_width;
    Callbacks m_callbacks;
    UI::Label* m_name;
    UI::Label* m_role;
    UI::TextField* m_field;
    UI::PushButton* m_button;
    SpinnerView* m_spinner;
    UI::Label* m_message;
    UI::Size m_size{0, 0};
    bool m_first_person = true;
};

// "FeatherOS" at the left and Sleep, Restart and Shut Down at the right.
class FootView final : public UI::Widget
{
public:
    struct Callbacks
    {
        std::function<void()> restart;
        std::function<void()> shutdown;
    };

    explicit FootView(Callbacks callbacks);

    void Arrange(const UI::Rectangle& bounds) override;

    UI::PushButton& Sleep();
    UI::PushButton& Restart();
    UI::PushButton& ShutDown();

private:
    UI::Label* m_name;
    UI::PushButton* m_sleep;
    UI::PushButton* m_restart;
    UI::PushButton* m_shutdown;
};

// Enter in the field. The field is wiped whenever the model takes the press, so on Send the
// caller's attempt is the only copy left, and the caller wipes it.
Submit SubmitField(Model& model, UI::TextField& field, uint64_t now_ms,
                   Session::GreeterAttempt* attempt);

// The ending line, in the colour the boot picture's stage line has.
class EndingView final : public UI::Widget
{
public:
    EndingView();

    void SetText(const std::string& text);
    int32_t LineHeight();

    void Arrange(const UI::Rectangle& bounds) override;

private:
    UI::Label* m_label;
};

struct LayerPlan
{
    Wire::SetLayer placement;
    UI::Size size;
};

// Where each layer goes on an output (1.6): the clock above the card with a gap of 24, the two
// centred as one group. `shake` moves the card sideways and nothing else. A card's buffer is
// BufferSize() of its view.
int32_t CardBoxWidth(int32_t output_width, int32_t scale = 1000);
LayerPlan ClockPlan(int32_t output_width, int32_t output_height, int32_t clock_height,
                    UI::Size card_buffer, int32_t scale = 1000);
LayerPlan CardPlan(int32_t output_width, int32_t output_height, int32_t clock_height,
                   UI::Size card_buffer, int32_t shake, int32_t scale = 1000);
LayerPlan FootPlan(int32_t output_width, int32_t scale = 1000);
LayerPlan EndingPlan(int32_t output_width, int32_t line_height, int32_t scale = 1000);
// The whole output when two of its buffers and two of each of the card's, the clock's and the
// foot's fit in Wire::MaxLockMappedBytes, else a centred surface of DialogLayerWidth x
// DialogLayerHeight design pixels, which has no room for a scrim (edges is then 0).
LayerPlan DialogPlan(int32_t output_width, int32_t output_height, UI::Size card_buffer,
                     int32_t clock_height, int32_t scale = 1000);

} // namespace FeatherOS::Desktop::Greeter

#endif
