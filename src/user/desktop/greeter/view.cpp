#include "user/desktop/greeter/view.h"

#include "user/desktop/placement.h"
#include "user/graphics/nine_slice.h"
#include "user/ui/art.h"
#include "user/ui/event.h"
#include "user/ui/window.h"

#include <string.h>

#include <algorithm>
#include <memory>
#include <utility>

namespace FeatherOS::Desktop::Greeter
{

namespace
{

constexpr int32_t PaddingTop = 22;
constexpr int32_t PaddingSide = 24;
constexpr int32_t PaddingBottom = 18;
constexpr int32_t Gap = 6;
constexpr int32_t AvatarSize = 76;
constexpr int32_t AvatarGap = 4;
constexpr int32_t RowGap = 8;
constexpr int32_t FeatherSize = 44;
constexpr int32_t UserSize = 36;
constexpr Graphics::Color EndingColor = 0xFF9AA6B6U;

Graphics::Rectangle ShadowArea(int32_t scale)
{
    const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Overlay, scale);
    return Graphics::ShadowBounds({0, 0, 0, 0}, spec.offset_y, spec.blur);
}

// Centred in the width, at y; returns the label's height.
int32_t PlaceCentred(UI::Label* label, int32_t left, int32_t width, int32_t y)
{
    const UI::Size size = label->Measure(width);
    label->Arrange({left + (width - size.width) / 2, y, size.width, size.height});
    return size.height;
}

} // namespace

ClockView::ClockView()
{
    m_time = static_cast<UI::Label*>(&Add(std::make_unique<UI::Label>("", UI::TypeRole::Clock)));
    m_date = static_cast<UI::Label*>(
        &Add(std::make_unique<UI::Label>("", UI::TypeRole::Body, UI::Tone::Muted)));
}

void ClockView::SetTexts(const std::string& time, const std::string& date)
{
    m_time->SetText(time);
    m_date->SetText(date);
}

int32_t ClockView::BoxHeight()
{
    return m_time->Measure(Px(ClockWidth)).height + m_date->Measure(Px(ClockWidth)).height;
}

void ClockView::Arrange(const UI::Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const int32_t top = PlaceCentred(m_time, 0, bounds.width, 0);
    PlaceCentred(m_date, 0, bounds.width, top);
}

void SpinnerView::Paint(Graphics::Canvas& canvas, const UI::PaintContext& context)
{
    const UI::Rectangle bounds = Bounds();
    const uint32_t frame = ReduceMotion() ? 0 : static_cast<uint32_t>(context.now_ms / FrameMs);
    UI::DrawPointer(canvas, UI::PointerId::Working, bounds.width / 2, bounds.height / 2,
                    std::min(bounds.width, bounds.height), context.theme.on_accent, frame);
    if (!ReduceMotion())
    {
        Animate();
    }
}

bool SpinnerView::OnAnimate(uint64_t)
{
    if (ReduceMotion() || !Visible())
    {
        return false;
    }
    Invalidate();
    return true;
}

bool SpinnerView::StateAffectsPaint() const
{
    return false;
}

CardView::CardView(UI::Window& window, const Model& model, int32_t box_width, Callbacks callbacks)
    : m_window(window), m_model(model), m_box_width(box_width), m_callbacks(std::move(callbacks))
{
    SetRole(UI::Role::Group);
    m_name = static_cast<UI::Label*>(&Add(std::make_unique<UI::Label>("", UI::TypeRole::Heading)));
    m_role = static_cast<UI::Label*>(
        &Add(std::make_unique<UI::Label>("", UI::TypeRole::Body, UI::Tone::Muted)));
    auto field = std::make_unique<UI::TextField>(m_window);
    m_field = field.get();
    m_field->SetProtected(true);
    m_field->SetPlaceholder("Password");
    m_field->SetLabel("Password");
    m_field->SetOnActivated(
        [this]
        {
            if (m_callbacks.submit)
            {
                m_callbacks.submit();
            }
        });
    Add(std::move(field));
    auto button = std::make_unique<UI::PushButton>("", UI::ButtonKind::Primary);
    m_button = button.get();
    m_button->SetGlyph(UI::GlyphId::Arrow);
    m_button->SetOnActivated(
        [this]
        {
            if (m_callbacks.submit)
            {
                m_callbacks.submit();
            }
        });
    Add(std::move(button));
    auto spinner = std::make_unique<SpinnerView>();
    m_spinner = spinner.get();
    m_spinner->SetVisible(false);
    Add(std::move(spinner));
    m_message = static_cast<UI::Label*>(
        &Add(std::make_unique<UI::Label>("", UI::TypeRole::Body, UI::Tone::Muted)));
    m_message->SetWrapping(true);
    Sync(0);
}

UI::Insets CardView::ShadowInsets(int32_t scale)
{
    const Graphics::Rectangle area = ShadowArea(scale);
    return {-area.x, -area.y, area.x + area.width, area.y + area.height};
}

int32_t CardView::BoxHeight()
{
    const int32_t content = m_box_width - 2 * Px(PaddingSide);
    const int32_t field_height = std::max(Px(UI::ControlHeight), m_field->Measure(content).height);
    return Px(1) + Px(PaddingTop) + Px(AvatarSize) + Px(AvatarGap) + Px(Gap) +
           m_name->Measure(content).height + Px(Gap) + m_role->Measure(content).height + Px(Gap) +
           Px(RowGap) + field_height + Px(Gap) + m_message->Measure(content).height +
           Px(PaddingBottom) + Px(1);
}

UI::Size CardView::BufferSize()
{
    const UI::Insets insets = ShadowInsets(Scale());
    return {m_box_width + insets.left + insets.right, BoxHeight() + insets.top + insets.bottom};
}

UI::Rectangle CardView::Box()
{
    const UI::Insets insets = ShadowInsets(Scale());
    return {insets.left, insets.top, m_box_width, BoxHeight()};
}

UI::TextField& CardView::Field()
{
    return *m_field;
}

UI::PushButton& CardView::Button()
{
    return *m_button;
}

size_t CardView::FieldLength() const
{
    return m_field->Text().size();
}

bool CardView::Sync(uint64_t now_ms)
{
    (void)now_ms;
    m_first_person = m_model.SelectedIsFirst();
    m_name->SetText(m_model.DisplayName());
    m_role->SetText(m_model.RoleText());
    m_button->SetLabel(m_model.ButtonLabel());
    m_message->SetText(m_model.Message());
    m_message->SetTone(m_model.MessageBad() ? UI::Tone::Bad : UI::Tone::Muted);
    m_field->SetEnabled(m_model.FieldEnabled());
    m_field->SetReadOnly(m_model.FieldReadOnly());
    m_button->SetEnabled(m_model.ButtonEnabled());
    const bool checking = m_model.Checking();
    if (checking)
    {
        m_button->ClearGlyph();
    }
    else
    {
        m_button->SetGlyph(UI::GlyphId::Arrow);
    }
    m_spinner->SetVisible(checking);
    Invalidate();
    const UI::Size size = BufferSize();
    const bool changed = size != m_size;
    m_size = size;
    return changed;
}

void CardView::Arrange(const UI::Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const UI::Rectangle box = Box();
    const int32_t left = box.x + Px(PaddingSide);
    const int32_t content = box.width - 2 * Px(PaddingSide);
    int32_t y = box.y + Px(1) + Px(PaddingTop) + Px(AvatarSize) + Px(AvatarGap) + Px(Gap);
    y += PlaceCentred(m_name, left, content, y) + Px(Gap);
    y += PlaceCentred(m_role, left, content, y) + Px(Gap) + Px(RowGap);
    const int32_t button_width = Px(FootButtonWidth);
    const int32_t field_height = std::max(Px(UI::ControlHeight), m_field->Measure(content).height);
    m_field->Arrange({left, y, content - Px(Gap) - button_width, field_height});
    const UI::Rectangle button{left + content - button_width, y, button_width, field_height};
    m_button->Arrange(button);
    m_spinner->Arrange({button.x + (button.width - Px(SpinnerView::Size)) / 2,
                        button.y + (button.height - Px(SpinnerView::Size)) / 2,
                        Px(SpinnerView::Size), Px(SpinnerView::Size)});
    y += field_height + Px(Gap);
    PlaceCentred(m_message, left, content, y);
}

void CardView::Paint(Graphics::Canvas& canvas, const UI::PaintContext& context)
{
    const UI::Theme& theme = context.theme;
    const UI::Rectangle box = Box();
    const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Overlay, Scale());
    canvas.DrawNineSlice(UI::ShadowFor(UI::ShadowRole::Overlay, Scale()),
                         Graphics::ShadowBounds(box, spec.offset_y, spec.blur), theme.shadow,
                         false);
    canvas.FillRoundedRectangle(box, Px(UI::RadiusLarge), theme.raised);
    canvas.StrokeRoundedRectangle(box, Px(UI::RadiusLarge), BorderWidth(theme), theme.line);
    const UI::Rectangle avatar{box.x + (box.width - Px(AvatarSize)) / 2,
                               box.y + Px(1) + Px(PaddingTop), Px(AvatarSize), Px(AvatarSize)};
    canvas.FillRoundedRectangle(avatar, Px(AvatarSize) / 2, theme.accent);
    if (m_first_person)
    {
        UI::DrawFeather(canvas,
                        {avatar.x + (Px(AvatarSize) - Px(FeatherSize)) / 2,
                         avatar.y + (Px(AvatarSize) - Px(FeatherSize)) / 2, Px(FeatherSize),
                         Px(FeatherSize)},
                        theme.on_accent, theme.accent);
    }
    else
    {
        UI::DrawGlyph(canvas, UI::GlyphId::User,
                      {avatar.x + (Px(AvatarSize) - Px(UserSize)) / 2,
                       avatar.y + (Px(AvatarSize) - Px(UserSize)) / 2, Px(UserSize), Px(UserSize)},
                      theme.on_accent);
    }
}

bool CardView::OnKey(const UI::KeyEvent& event)
{
    if (event.action == UI::KeyAction::Press && event.code == UI::KeyEscape)
    {
        m_field->Wipe();
        if (m_callbacks.escape)
        {
            m_callbacks.escape();
        }
        return true;
    }
    return false;
}

bool CardView::OnText(char32_t code_point)
{
    if (!m_model.FieldEnabled() || m_model.FieldReadOnly())
    {
        return false;
    }
    if (m_window.Focus() != m_field)
    {
        m_window.SetFocus(m_field);
    }
    return m_field->OnText(code_point);
}

bool CardView::StateAffectsPaint() const
{
    return false;
}

FootView::FootView(Callbacks callbacks)
{
    SetRole(UI::Role::Group);
    m_name = static_cast<UI::Label*>(
        &Add(std::make_unique<UI::Label>("FeatherOS", UI::TypeRole::Body, UI::Tone::Muted)));
    const auto add = [this](UI::GlyphId glyph, const char* label, std::function<void()> action)
    {
        auto button = std::make_unique<UI::PushButton>("");
        UI::PushButton* raw = button.get();
        raw->SetGlyph(glyph);
        raw->SetLabel(label);
        raw->SetTip(label);
        if (action)
        {
            raw->SetOnActivated(std::move(action));
        }
        Add(std::move(button));
        return raw;
    };
    m_sleep = add(UI::GlyphId::Moon, "Sleep", {});
    m_sleep->SetEnabled(false);
    m_sleep->SetTip("Sleep needs power management that FeatherOS does not have yet");
    m_restart = add(UI::GlyphId::Restart, "Restart", std::move(callbacks.restart));
    m_shutdown = add(UI::GlyphId::Power, "Shut Down", std::move(callbacks.shutdown));
}

void FootView::Arrange(const UI::Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const UI::Size name = m_name->Measure(UI::Unbounded);
    m_name->Arrange({0, (bounds.height - name.height) / 2, name.width, name.height});
    const int32_t width = Px(FootButtonWidth);
    const int32_t height = Px(FootButtonHeight);
    const int32_t top = (bounds.height - height) / 2;
    int32_t x = bounds.width - 3 * width - 2 * Px(4);
    for (UI::PushButton* button : {m_sleep, m_restart, m_shutdown})
    {
        button->Arrange({x, top, width, height});
        x += width + Px(4);
    }
}

UI::PushButton& FootView::Sleep()
{
    return *m_sleep;
}

UI::PushButton& FootView::Restart()
{
    return *m_restart;
}

UI::PushButton& FootView::ShutDown()
{
    return *m_shutdown;
}

namespace
{

class EndingLabel final : public UI::Label
{
public:
    EndingLabel() : UI::Label("", UI::TypeRole::Body) {}

    void Paint(Graphics::Canvas& canvas, const UI::PaintContext& context) override
    {
        UI::Theme theme = context.theme;
        theme.text = EndingColor;
        UI::Label::Paint(canvas, UI::PaintContext{theme, context.now_ms});
    }
};

} // namespace

EndingView::EndingView()
{
    m_label = static_cast<UI::Label*>(&Add(std::make_unique<EndingLabel>()));
}

void EndingView::SetText(const std::string& text)
{
    m_label->SetText(text);
}

int32_t EndingView::LineHeight()
{
    return m_label->Measure(UI::Unbounded).height;
}

void EndingView::Arrange(const UI::Rectangle& bounds)
{
    Widget::Arrange(bounds);
    PlaceCentred(m_label, 0, bounds.width, 0);
}

int32_t CardBoxWidth(int32_t output_width, int32_t scale)
{
    return std::max(1, std::min(UI::ScalePx(CardWidth, scale),
                                output_width - 2 * UI::ScalePx(ScreenMargin, scale)));
}

namespace
{

int32_t GroupTop(int32_t output_height, int32_t clock_height, int32_t card_box_height,
                 int32_t scale)
{
    const int32_t group = clock_height + UI::ScalePx(ClockGap, scale) + card_box_height;
    return std::max(UI::ScalePx(ScreenMargin, scale), (output_height - group) / 2);
}

} // namespace

LayerPlan CardPlan(int32_t output_width, int32_t output_height, int32_t clock_height,
                   UI::Size card_buffer, int32_t shake, int32_t scale)
{
    const UI::Insets insets = CardView::ShadowInsets(scale);
    const int32_t box_width = card_buffer.width - insets.left - insets.right;
    const int32_t box_height = card_buffer.height - insets.top - insets.bottom;
    LayerPlan plan = {};
    plan.size = card_buffer;
    Wire::SetLayer& placement = plan.placement;
    placement.layer = Wire::LayerLock;
    placement.edges = Wire::EdgeLeft | Wire::EdgeTop;
    placement.margin[0] = (output_width - box_width) / 2 + UI::ScalePx(shake, scale);
    placement.margin[1] = GroupTop(output_height, clock_height, box_height, scale) + clock_height +
                          UI::ScalePx(ClockGap, scale);
    placement.inset[0] = insets.left;
    placement.inset[1] = insets.top;
    placement.inset[2] = insets.right;
    placement.inset[3] = insets.bottom;
    placement.keyboard = Wire::KeyboardWhileMapped;
    return plan;
}

LayerPlan ClockPlan(int32_t output_width, int32_t output_height, int32_t clock_height,
                    UI::Size card_buffer, int32_t scale)
{
    const UI::Insets insets = CardView::ShadowInsets(scale);
    LayerPlan plan = {};
    plan.size = {std::min(UI::ScalePx(ClockWidth, scale), output_width), clock_height};
    plan.placement.layer = Wire::LayerLock;
    plan.placement.edges = Wire::EdgeTop;
    plan.placement.margin[1] = GroupTop(output_height, clock_height,
                                        card_buffer.height - insets.top - insets.bottom, scale);
    plan.placement.flags = Wire::LayerNoInput;
    return plan;
}

LayerPlan FootPlan(int32_t output_width, int32_t scale)
{
    LayerPlan plan = {};
    plan.placement.layer = Wire::LayerLock;
    plan.placement.edges = Wire::EdgeLeft | Wire::EdgeRight | Wire::EdgeBottom;
    const int32_t margin = UI::ScalePx(FootMarginX, scale);
    plan.placement.margin[0] = margin;
    plan.placement.margin[2] = margin;
    plan.placement.margin[3] = UI::ScalePx(FootMarginBottom, scale);
    plan.size = {std::max(1, output_width - 2 * margin), UI::ScalePx(FootButtonHeight, scale)};
    return plan;
}

LayerPlan EndingPlan(int32_t output_width, int32_t line_height, int32_t scale)
{
    LayerPlan plan = {};
    plan.size = {std::min(UI::ScalePx(EndingWidth, scale), output_width), line_height};
    plan.placement.layer = Wire::LayerLock;
    plan.placement.flags = Wire::LayerNoInput;
    return plan;
}

LayerPlan DialogPlan(int32_t output_width, int32_t output_height, UI::Size card_buffer,
                     int32_t clock_height, int32_t scale)
{
    const auto bytes = [](UI::Size size) { return int64_t{4} * size.width * size.height; };
    const int64_t others =
        bytes(card_buffer) +
        bytes(ClockPlan(output_width, output_height, clock_height, card_buffer, scale).size) +
        bytes(FootPlan(output_width, scale).size);
    LayerPlan plan = {};
    plan.size = {output_width, output_height};
    plan.placement.layer = Wire::LayerLock;
    plan.placement.keyboard = Wire::KeyboardWhileMapped;
    if (2 * (bytes(plan.size) + others) <= int64_t{Wire::MaxLockMappedBytes})
    {
        plan.placement.edges = 15;
    }
    else
    {
        plan.size = {std::min(UI::ScalePx(DialogLayerWidth, scale), output_width),
                     std::min(UI::ScalePx(DialogLayerHeight, scale), output_height)};
    }
    return plan;
}

Submit SubmitField(Model& model, UI::TextField& field, uint64_t now_ms,
                   Session::GreeterAttempt* attempt)
{
    const Submit result = model.Press(field.Text().size(), now_ms);
    if (result == Submit::Send)
    {
        const Person* person = model.Selected();
        attempt->serial = model.Serial();
        attempt->uid = person != nullptr ? person->uid : 0;
        attempt->length = static_cast<uint32_t>(field.Text().size());
        memcpy(attempt->password, field.Text().data(), field.Text().size());
    }
    if (result != Submit::None)
    {
        field.Wipe();
    }
    return result;
}

} // namespace FeatherOS::Desktop::Greeter
