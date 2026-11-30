#ifndef FEATHEROS_USER_UI_CONTROLS_BUTTON_H
#define FEATHEROS_USER_UI_CONTROLS_BUTTON_H

#include "../glyph_ids.h"
#include "../text_cache.h"
#include "../widget.h"

#include <stdint.h>

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace FeatherOS::UI
{

enum class ButtonKind : uint8_t
{
    Default,
    Primary,
    Quiet,
    Destructive,
};

// A push button (design 1.6), ControlHeight tall, in one of four kinds; a disabled one is drawn
// faded for every kind. `Button` is the pointer button's name, so the class is PushButton.
//
// It activates on a left press and release both inside it (the pointer may leave and come back),
// on Enter's press, and on Space's release; a repeat activates nothing. Focus loss, Escape or a
// disable cancels a Space press. The callback runs last in the handler that caused it and may
// remove the button.
class PushButton : public Widget
{
public:
    static constexpr int32_t PaddingX = 12;
    static constexpr int32_t GlyphSize = 12;
    static constexpr int32_t GlyphGap = 6;

    explicit PushButton(std::string_view text = {}, ButtonKind kind = ButtonKind::Default);

    const std::string& Text() const;
    // Also the widget's accessibility label.
    void SetText(std::string_view text);
    ButtonKind Kind() const;
    void SetKind(ButtonKind kind);
    // A glyph before the text, in the text's colour.
    std::optional<GlyphId> Glyph() const;
    void SetGlyph(GlyphId glyph);
    void ClearGlyph();
    void SetOnActivated(std::function<void()> callback);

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

private:
    void PaintButton(Graphics::Canvas& canvas, const Theme& theme);
    void SetDown(bool pointer, bool key);
    void Activate();

    mutable TextCache m_cache;
    std::string m_text;
    ButtonKind m_kind;
    std::optional<GlyphId> m_glyph;
    bool m_pointer_down;
    bool m_key_down;
    std::function<void()> m_on_activated;
};

} // namespace FeatherOS::UI

#endif
