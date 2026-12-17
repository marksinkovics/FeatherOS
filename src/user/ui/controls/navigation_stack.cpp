#include "navigation_stack.h"

#include "../event.h"
#include "../glyph_ids.h"
#include "../window.h"
#include "button.h"
#include "label.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

constexpr uint16_t KeyLeftBracket = 26;
constexpr int32_t Thousand = 1000;

class Veil final : public Widget
{
public:
    void SetAlpha(uint32_t alpha)
    {
        if (alpha != m_alpha)
        {
            m_alpha = alpha;
            Invalidate();
        }
    }

    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override
    {
        const Rectangle bounds = Bounds();
        canvas.FillRectangle({0, 0, bounds.width, bounds.height},
                             Graphics::WithAlpha(context.theme.surface, m_alpha));
    }

    bool StateAffectsPaint() const override
    {
        return false;
    }

    bool SemanticTransparent() const override
    {
        return true;
    }

private:
    uint32_t m_alpha = 0;
};

class Screen final : public Widget
{
public:
    Screen(std::string_view title, std::unique_ptr<Widget> page) : m_title(title)
    {
        m_page = &Add(std::move(page));
        auto veil = std::make_unique<Veil>();
        m_veil = veil.get();
        m_veil->SetVisible(false);
        Add(std::move(veil));
    }

    const std::string& Title() const
    {
        return m_title;
    }

    Widget& Page() const
    {
        return *m_page;
    }

    // The id of what was focused in the page when the next screen was pushed, 0 for none.
    uint32_t Returns() const
    {
        return m_returns;
    }

    void SetReturns(uint32_t id)
    {
        m_returns = id;
    }

    // While it slides over another screen it is opaque, with an edge.
    void SetCovering(bool covering)
    {
        if (covering != m_covering)
        {
            m_covering = covering;
            Invalidate();
        }
    }

    void SetFade(uint32_t alpha)
    {
        m_veil->SetVisible(alpha > 0);
        m_veil->SetAlpha(alpha);
    }

    Size Measure(int32_t available_width) override
    {
        return m_page->Measure(available_width);
    }

    void Arrange(const Rectangle& bounds) override
    {
        Widget::Arrange(bounds);
        const Rectangle inside{0, 0, bounds.width, bounds.height};
        m_page->Arrange(inside);
        m_veil->Arrange(inside);
    }

    // Moves the screen without laying its page out again.
    void Place(const Rectangle& bounds)
    {
        Widget::Arrange(bounds);
    }

    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override
    {
        if (!m_covering)
        {
            return;
        }
        const Rectangle bounds = Bounds();
        canvas.FillRectangle({0, 0, bounds.width, bounds.height}, context.theme.surface);
        canvas.FillRectangle({0, 0, BorderWidth(context.theme), bounds.height}, context.theme.line);
    }

    bool StateAffectsPaint() const override
    {
        return false;
    }

    bool SemanticTransparent() const override
    {
        return true;
    }

private:
    std::string m_title;
    Widget* m_page;
    Veil* m_veil;
    uint32_t m_returns = 0;
    bool m_covering = false;
};

class Bar final : public Widget
{
public:
    Bar()
    {
        auto back = std::make_unique<PushButton>(std::string_view{}, ButtonKind::Quiet);
        back->SetGlyph(GlyphId::Back);
        back->SetVisible(false);
        m_back = back.get();
        Add(std::move(back));
        auto title = std::make_unique<UI::Label>(std::string_view{}, TypeRole::Heading);
        title->SetRole(Role::Heading);
        m_title = title.get();
        Add(std::move(title));
    }

    PushButton& Back() const
    {
        return *m_back;
    }

    UI::Label& Title() const
    {
        return *m_title;
    }

    Size Measure(int32_t available_width) override
    {
        const int32_t height = Px(ControlHeight) + 2 * Px(NavigationStack::BarPadding);
        const int64_t back = m_back->Visible() ? m_back->Measure(Unbounded).width : 0;
        const int64_t title = m_title->Measure(Unbounded).width;
        const int32_t wanted =
            Saturate(2 * back + title + 4 * int64_t{Px(NavigationStack::BarPadding)});
        return {available_width == Unbounded ? wanted : std::min(wanted, available_width), height};
    }

    void Arrange(const Rectangle& bounds) override
    {
        Widget::Arrange(bounds);
        const int32_t pad = Px(NavigationStack::BarPadding);
        const int32_t control = Px(ControlHeight);
        int32_t reserved = pad;
        if (m_back->Visible())
        {
            const int32_t width =
                std::min(m_back->Measure(Unbounded).width, std::max(0, bounds.width / 3));
            m_back->Arrange({pad, (bounds.height - control) / 2, width, control});
            reserved = pad + width + pad;
        }
        const Size title = m_title->Measure(Unbounded);
        const int32_t width = std::min(title.width, std::max(0, bounds.width - 2 * reserved));
        m_title->Arrange(
            {(bounds.width - width) / 2, (bounds.height - title.height) / 2, width, title.height});
    }

    void Paint(Graphics::Canvas& canvas, const PaintContext& context) override
    {
        const Rectangle bounds = Bounds();
        const int32_t line = Px(1);
        canvas.FillRectangle({0, bounds.height - line, bounds.width, line}, context.theme.line);
    }

    bool StateAffectsPaint() const override
    {
        return false;
    }

    bool SemanticTransparent() const override
    {
        return true;
    }

private:
    PushButton* m_back;
    UI::Label* m_title;
};

Screen& AsScreen(Widget* widget)
{
    return *static_cast<Screen*>(widget);
}

Widget* FindById(Widget& widget, uint32_t id)
{
    if (widget.Id() == id)
    {
        return &widget;
    }
    for (size_t index = 0; index < widget.ChildCount(); ++index)
    {
        if (Widget* found = FindById(*widget.ChildAt(index), id))
        {
            return found;
        }
    }
    return nullptr;
}

Widget* FirstFocusable(Widget& widget)
{
    if (!widget.Visible() || !widget.Enabled())
    {
        return nullptr;
    }
    if (widget.Focusable())
    {
        return &widget;
    }
    for (size_t index = 0; index < widget.ChildCount(); ++index)
    {
        if (Widget* found = FirstFocusable(*widget.ChildAt(index)))
        {
            return found;
        }
    }
    return nullptr;
}

} // namespace

NavigationStack::NavigationStack(Window& window)
    : m_window(window), m_bar(nullptr), m_back(nullptr), m_title(nullptr), m_leaving(nullptr),
      m_over(nullptr), m_under(nullptr), m_phase(Phase::Idle), m_pushing(false), m_animated(true),
      m_progress(0)
{
    SetRole(Role::Pane);
    auto bar = std::make_unique<Bar>();
    m_bar = bar.get();
    m_back = &bar->Back();
    m_title = &bar->Title();
    m_back->SetOnActivated([this] { Pop(); });
    Add(std::move(bar));
}

void NavigationStack::SetRoot(std::string_view title, std::unique_ptr<Widget> screen)
{
    Finish();
    while (!m_screens.empty())
    {
        Widget* old = m_screens.back();
        m_screens.pop_back();
        Remove(*old);
    }
    auto box = std::make_unique<Screen>(title, std::move(screen));
    m_screens.push_back(box.get());
    Add(std::move(box));
    UpdateBar();
    InvalidateLayout();
}

void NavigationStack::Push(std::string_view title, std::unique_ptr<Widget> screen, bool animate)
{
    if (m_screens.empty())
    {
        SetRoot(title, std::move(screen));
        return;
    }
    Finish();
    Widget* lower = m_screens.back();
    const Widget* focus = m_window.Focus();
    AsScreen(lower).SetReturns(
        focus != nullptr && focus->Within(AsScreen(lower).Page()) ? focus->Id() : 0);
    auto box = std::make_unique<Screen>(title, std::move(screen));
    Widget* upper = box.get();
    Add(std::move(box));
    m_screens.push_back(upper);
    UpdateBar();
    if (InstantNow(animate))
    {
        lower->SetVisible(false);
    }
    else
    {
        Begin(upper, lower, true);
    }
    FocusScreen(*upper, false);
    InvalidateLayout();
    Changed();
}

bool NavigationStack::Pop(bool animate)
{
    if (m_screens.size() < 2)
    {
        return false;
    }
    Finish();
    Widget* over = m_screens.back();
    m_screens.pop_back();
    Widget* under = m_screens.back();
    under->SetVisible(true);
    UpdateBar();
    if (InstantNow(animate))
    {
        Remove(*over);
    }
    else
    {
        m_leaving = over;
        Begin(over, under, false);
    }
    FocusScreen(*under, true);
    InvalidateLayout();
    Changed();
    return true;
}

bool NavigationStack::PopToRoot(bool animate)
{
    if (m_screens.size() < 2)
    {
        return false;
    }
    Finish();
    while (m_screens.size() > 2)
    {
        Widget* middle = m_screens[m_screens.size() - 2];
        m_screens.erase(m_screens.end() - 2);
        Remove(*middle);
    }
    return Pop(animate);
}

size_t NavigationStack::Depth() const
{
    return m_screens.size();
}

const std::string& NavigationStack::TopTitle() const
{
    return m_screens.empty() ? m_empty : AsScreen(m_screens.back()).Title();
}

Widget* NavigationStack::TopScreen() const
{
    return m_screens.empty() ? nullptr : &AsScreen(m_screens.back()).Page();
}

std::string NavigationStack::TitleAt(size_t index) const
{
    return index < m_screens.size() ? AsScreen(m_screens[index]).Title() : std::string();
}

PushButton& NavigationStack::BackButton() const
{
    return *m_back;
}

UI::Label& NavigationStack::TitleLabel() const
{
    return *m_title;
}

bool NavigationStack::Animated() const
{
    return m_animated;
}

void NavigationStack::SetAnimated(bool animated)
{
    m_animated = animated;
}

bool NavigationStack::Sliding() const
{
    return m_phase != Phase::Idle;
}

void NavigationStack::SetOnChanged(std::function<void(size_t)> callback)
{
    m_on_changed = std::move(callback);
}

bool NavigationStack::InstantNow(bool animate) const
{
    return !animate || !m_animated || GetRoot() == nullptr || ReduceMotion();
}

void NavigationStack::Begin(Widget* over, Widget* under, bool pushing)
{
    m_over = over;
    m_under = under;
    m_pushing = pushing;
    m_phase = Phase::Waiting;
    m_progress = pushing ? 0 : Thousand;
    AsScreen(over).SetCovering(true);
    Place();
    Animate();
}

// Ends a slide where it was going; also the way back to the resting state.
void NavigationStack::Finish()
{
    if (m_phase == Phase::Idle)
    {
        return;
    }
    m_phase = Phase::Idle;
    m_progress = 0;
    if (m_leaving != nullptr)
    {
        Widget* leaving = m_leaving;
        m_leaving = nullptr;
        Remove(*leaving);
    }
    for (Widget* screen : m_screens)
    {
        AsScreen(screen).SetCovering(false);
        AsScreen(screen).SetFade(0);
        screen->SetVisible(screen == m_screens.back());
    }
    m_over = nullptr;
    m_under = nullptr;
    InvalidateLayout();
}

bool NavigationStack::OnAnimate(uint64_t now_ms)
{
    if (m_phase == Phase::Idle)
    {
        return false;
    }
    if (m_phase == Phase::Waiting)
    {
        m_motion = m_pushing ? Animation(0, Thousand, DurationMs, now_ms, ReduceMotion())
                             : Animation(Thousand, 0, DurationMs, now_ms, ReduceMotion());
        m_phase = Phase::Running;
    }
    m_progress = std::clamp(m_motion.Value(now_ms), 0, Thousand);
    if (!m_motion.Running(now_ms))
    {
        Finish();
        return false;
    }
    Place();
    return true;
}

Rectangle NavigationStack::ScreenRectangle(const Widget& screen) const
{
    const Rectangle bounds = Bounds();
    const int32_t top = m_bar->Measure(Unbounded).height;
    Rectangle area{0, top, bounds.width, std::max(0, bounds.height - top)};
    if (m_phase == Phase::Idle)
    {
        return area;
    }
    if (&screen == m_over)
    {
        area.x =
            Saturate((int64_t{area.width} * (Thousand - m_progress) + Thousand / 2) / Thousand);
    }
    else if (&screen == m_under)
    {
        area.x = -Saturate((int64_t{area.width} * UnderShiftMilli * m_progress + 500000) / 1000000);
    }
    return area;
}

void NavigationStack::Place()
{
    if (m_under != nullptr)
    {
        AsScreen(m_under).Place(ScreenRectangle(*m_under));
        AsScreen(m_under).SetFade(static_cast<uint32_t>((255 * m_progress + 500) / Thousand));
    }
    if (m_over != nullptr)
    {
        AsScreen(m_over).Place(ScreenRectangle(*m_over));
    }
}

void NavigationStack::UpdateBar()
{
    m_title->SetText(TopTitle());
    SetLabel(TopTitle());
    const bool back = m_screens.size() > 1;
    m_back->SetVisible(back);
    if (back)
    {
        const std::string& previous = AsScreen(m_screens[m_screens.size() - 2]).Title();
        m_back->SetText(previous);
        m_back->SetLabel("Back to " + previous);
    }
    m_bar->InvalidateLayout();
}

void NavigationStack::FocusScreen(Widget& screen, bool restore)
{
    if (GetRoot() == nullptr)
    {
        return;
    }
    Widget& page = AsScreen(&screen).Page();
    Widget* target = nullptr;
    if (restore && AsScreen(&screen).Returns() != 0)
    {
        target = FindById(page, AsScreen(&screen).Returns());
        if (target != nullptr && !(target->Focusable() && target->Active()))
        {
            target = nullptr;
        }
    }
    if (target == nullptr)
    {
        target = FirstFocusable(page);
    }
    if (target == nullptr && m_back->Visible())
    {
        target = m_back;
    }
    if (target != nullptr)
    {
        m_window.SetFocus(target);
    }
}

void NavigationStack::Changed()
{
    if (m_on_changed)
    {
        const std::function<void(size_t)> callback = m_on_changed;
        callback(m_screens.size());
    }
}

Size NavigationStack::Measure(int32_t available_width)
{
    const Size bar = m_bar->Measure(available_width);
    Size pages{0, 0};
    for (Widget* screen : m_screens)
    {
        const Size size = screen->Measure(available_width);
        pages.width = std::max(pages.width, size.width);
        pages.height = std::max(pages.height, size.height);
    }
    return {std::max(bar.width, pages.width), Saturate(int64_t{bar.height} + pages.height)};
}

void NavigationStack::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    m_bar->Arrange({0, 0, bounds.width, m_bar->Measure(Unbounded).height});
    for (size_t index = 1; index < ChildCount(); ++index)
    {
        Widget* screen = ChildAt(index);
        if (screen->Visible())
        {
            screen->Arrange(ScreenRectangle(*screen));
        }
    }
}

bool NavigationStack::StateAffectsPaint() const
{
    return false;
}

bool NavigationStack::OnKey(const KeyEvent& event)
{
    if (m_screens.size() < 2)
    {
        return false;
    }
    const uint8_t modifiers = event.modifiers & static_cast<uint8_t>(~Mask(Modifier::CapsLock));
    const bool back = (event.code == KeyEscape && modifiers == 0) ||
                      (event.code == KeyLeftBracket && modifiers == Mask(Modifier::Super));
    if (!back)
    {
        return false;
    }
    if (event.action == KeyAction::Press)
    {
        Pop();
    }
    return true;
}

bool NavigationStack::OnPointer(const PointerEvent& event)
{
    if (event.button != Button::Back ||
        (event.kind != PointerKind::Press && event.kind != PointerKind::Release))
    {
        return false;
    }
    // The release of a press that popped still belongs to the stack, which holds the pointer.
    if (event.kind == PointerKind::Press)
    {
        if (m_screens.size() < 2)
        {
            return false;
        }
        Pop();
    }
    return true;
}

MenuItem& NavigationStack::AddBackMenuItem(MenuModel& menu, std::string_view text)
{
    MenuItem& item = menu.AddItem(text, [this] { Pop(); });
    item.shortcut = "Super+[";
    item.enabled = Depth() > 1;
    return item;
}

} // namespace FeatherOS::UI
