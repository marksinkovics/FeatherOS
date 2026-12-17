#include "dialog.h"

#include "art.h"
#include "window.h"

#include "../graphics/nine_slice.h"

#include <algorithm>

namespace FeatherOS::UI
{

namespace
{

// `#05080E` at 115 of 255 (design 1.6).
constexpr Graphics::Color ScrimColor = 0x7305080EU;
constexpr int32_t Thousand = 1000;

GlyphId GlyphOf(AlertType type)
{
    switch (type)
    {
    case AlertType::Warning:
        return GlyphId::Warning;
    case AlertType::Error:
        return GlyphId::Error;
    case AlertType::Info:
        return GlyphId::Info;
    default:
        return GlyphId::Check;
    }
}

Tone ToneOf(AlertType type)
{
    switch (type)
    {
    case AlertType::Warning:
        return Tone::Warn;
    case AlertType::Error:
        return Tone::Bad;
    case AlertType::Info:
        return Tone::Info;
    default:
        return Tone::Ok;
    }
}

} // namespace

DialogScrim::DialogScrim() = default;

void DialogScrim::Paint(Graphics::Canvas& canvas, const PaintContext&)
{
    const Rectangle bounds = Bounds();
    canvas.FillRectangle({0, 0, bounds.width, bounds.height}, ScrimColor);
}

bool DialogScrim::StateAffectsPaint() const
{
    return false;
}

DialogBox::DialogBox(std::string_view title, std::string_view body,
                     std::vector<DialogButton> buttons, bool alert,
                     const std::function<void(size_t)>& activated, AlertType type,
                     std::unique_ptr<Widget> content, Size content_box)
    : m_title(nullptr), m_body(nullptr), m_icon(nullptr), m_content(nullptr),
      m_content_box(content_box), m_alert(alert), m_type(alert ? type : AlertType::None),
      m_box{0, 0, 0, 0}, m_motion(Motion::Whole)
{
    SetRole(alert ? Role::Alert : Role::Dialog);
    SetLabel(std::string(title));
    auto heading = std::make_unique<UI::Label>(title, TypeRole::Heading);
    heading->SetWrapping(true);
    m_title = heading.get();
    Add(std::move(heading));
    auto text = std::make_unique<UI::Label>(body, TypeRole::Body, Tone::Muted);
    text->SetWrapping(true);
    text->SetVisible(!body.empty());
    m_body = text.get();
    Add(std::move(text));
    if (content != nullptr)
    {
        m_content = content.get();
        Add(std::move(content));
    }
    if (buttons.empty())
    {
        buttons.push_back({"OK", ButtonKind::Primary, {}});
    }
    if (alert)
    {
        buttons.front().kind = ButtonKind::Primary;
    }
    for (size_t index = 0; index < buttons.size(); ++index)
    {
        auto button = std::make_unique<PushButton>(buttons[index].text, buttons[index].kind);
        button->SetOnActivated([activated, index] { activated(index); });
        m_buttons.push_back(button.get());
        m_actions.push_back(std::move(buttons[index].action));
        Add(std::move(button));
    }
    if (m_type != AlertType::None)
    {
        auto icon = std::make_unique<GlyphView>(GlyphOf(m_type), IconSize, ToneOf(m_type));
        m_icon = icon.get();
        Add(std::move(icon));
    }
}

const std::string& DialogBox::Title() const
{
    return m_title->Text();
}

size_t DialogBox::ButtonCount() const
{
    return m_buttons.size();
}

PushButton& DialogBox::ButtonAt(size_t index) const
{
    return *m_buttons[index];
}

std::function<void()> DialogBox::ActionOf(size_t index) const
{
    return index < m_actions.size() ? m_actions[index] : std::function<void()>();
}

bool DialogBox::Allowed(size_t index) const
{
    return !m_guard || m_guard(index);
}

void DialogBox::SetGuard(std::function<bool(size_t)> allowed)
{
    m_guard = std::move(allowed);
}

PushButton& DialogBox::DefaultButton() const
{
    for (PushButton* button : m_buttons)
    {
        if (button->Kind() == ButtonKind::Primary)
        {
            return *button;
        }
    }
    return *m_buttons.front();
}

bool DialogBox::IsAlert() const
{
    return m_alert;
}

AlertType DialogBox::Type() const
{
    return m_type;
}

GlyphView* DialogBox::Icon() const
{
    return m_icon;
}

void DialogBox::SetOnCancel(std::function<void()> callback)
{
    m_on_cancel = std::move(callback);
}

Rectangle DialogBox::Box() const
{
    return m_box;
}

void DialogBox::Open()
{
    if (ReduceMotion())
    {
        m_motion = Motion::Whole;
        return;
    }
    m_motion = Motion::Waiting;
    Animate();
}

void DialogBox::Arrange(const Rectangle& bounds)
{
    Widget::Arrange(bounds);
    const int32_t inset = Px(1) + Px(Padding);
    const int32_t box_width = std::min(m_content != nullptr ? Px(m_content_box.width) : Px(Width),
                                       std::max(0, bounds.width - 2 * Px(EdgeMargin)));
    const int32_t content = std::max(0, box_width - 2 * inset);
    const int32_t indent = m_icon != nullptr ? Px(IconSize) + Px(Gap) : 0;
    const int32_t text_width = std::max(0, content - indent);

    const Size title = m_title->Measure(text_width);
    const Size body = m_body->Visible() ? m_body->Measure(text_width) : Size{0, 0};

    struct Row
    {
        size_t first;
        size_t count;
        int64_t width;
    };
    std::vector<Row> rows;
    std::vector<int32_t> widths;
    widths.reserve(m_buttons.size());
    for (PushButton* button : m_buttons)
    {
        widths.push_back(button->Measure(Unbounded).width);
    }
    for (size_t index = 0; index < m_buttons.size(); ++index)
    {
        const bool fits =
            !rows.empty() && rows.back().width + Px(ButtonGap) + widths[index] <= content;
        if (fits)
        {
            rows.back().width += Px(ButtonGap) + widths[index];
            ++rows.back().count;
        }
        else
        {
            rows.push_back({index, 1, widths[index]});
        }
    }
    const int64_t row_count = static_cast<int64_t>(rows.size());
    const int64_t actions_height =
        rows.empty() ? 0 : row_count * Px(ControlHeight) + (row_count - 1) * Px(ButtonGap);

    int64_t height = 2 * int64_t{inset} + title.height;
    if (m_body->Visible())
    {
        height += Px(Gap) + body.height;
    }
    height += Px(Gap) + Px(ActionsExtra) + actions_height;
    int32_t content_height = 0;
    if (m_content != nullptr)
    {
        const int64_t fixed = height + Px(Gap);
        const int64_t natural = fixed + m_content->Measure(content).height;
        const int64_t wanted =
            std::min<int64_t>(std::max<int64_t>(Px(m_content_box.height), natural),
                              std::max(0, bounds.height - 2 * Px(EdgeMargin)));
        height = std::max(fixed, wanted);
        content_height = Saturate(height - fixed);
    }
    const int32_t box_height = Saturate(height);
    m_box = {(bounds.width - box_width) / 2, std::max(0, (bounds.height - box_height) / 2),
             box_width, box_height};

    const int32_t left = m_box.x + inset;
    int32_t y = m_box.y + inset;
    if (m_icon != nullptr)
    {
        m_icon->Arrange({left, y, Px(IconSize), Px(IconSize)});
    }
    m_title->Arrange({left + indent, y, text_width, title.height});
    y += title.height;
    if (m_body->Visible())
    {
        y += Px(Gap);
        m_body->Arrange({left + indent, y, text_width, body.height});
        y += body.height;
    }
    if (m_content != nullptr)
    {
        y += Px(Gap);
        m_content->Arrange({left, y, content, content_height});
        y += content_height;
    }
    y += Px(Gap) + Px(ActionsExtra);
    for (const Row& row : rows)
    {
        int32_t x = left + content - Saturate(row.width);
        for (size_t index = row.first; index < row.first + row.count; ++index)
        {
            m_buttons[index]->Arrange({x, y, widths[index], Px(ControlHeight)});
            x += widths[index] + Px(ButtonGap);
        }
        y += Px(ControlHeight) + Px(ButtonGap);
    }
}

void DialogBox::Paint(Graphics::Canvas& canvas, const PaintContext& context)
{
    const Theme& theme = context.theme;
    const ShadowSpec& spec = ShadowSpecAt(ShadowRole::Dialog, Scale());
    canvas.DrawNineSlice(ShadowFor(ShadowRole::Dialog, Scale()),
                         Graphics::ShadowBounds(m_box, spec.offset_y, spec.blur), theme.shadow,
                         false);
    canvas.FillRoundedRectangle(m_box, Px(RadiusLarge), theme.raised);
    canvas.StrokeRoundedRectangle(m_box, Px(RadiusLarge), BorderWidth(theme), theme.line);
}

bool DialogBox::StateAffectsPaint() const
{
    return false;
}

bool DialogBox::OnKey(const KeyEvent& event)
{
    if (event.code != KeyEscape || !m_on_cancel)
    {
        return false;
    }
    if (event.action == KeyAction::Press)
    {
        const std::function<void()> callback = m_on_cancel;
        callback();
    }
    return true;
}

bool DialogBox::OnAnimate(uint64_t now_ms)
{
    if (m_motion == Motion::Whole)
    {
        return false;
    }
    if (m_motion == Motion::Waiting)
    {
        m_animation = Animation(0, Thousand, OpenMs, now_ms, ReduceMotion());
        m_motion = Motion::Running;
    }
    const bool running = m_animation.Running(now_ms);
    if (!running)
    {
        m_motion = Motion::Whole;
    }
    // The box moves down by at most Px(RisePixels), so its old pictures lie inside this.
    const ShadowSpec& spec = ShadowSpecAt(ShadowRole::Dialog, Scale());
    Rectangle area = Graphics::ShadowBounds(m_box, spec.offset_y, spec.blur);
    area.height = Saturate(int64_t{area.height} + Px(RisePixels));
    Invalidate(area);
    return running;
}

bool DialogBox::LayerTransition(uint64_t now_ms, uint8_t* opacity, Point* offset) const
{
    int32_t progress = 0;
    if (m_motion == Motion::Whole)
    {
        return false;
    }
    if (m_motion == Motion::Running)
    {
        progress = m_animation.Value(now_ms);
        if (progress >= Thousand)
        {
            return false;
        }
    }
    *opacity = static_cast<uint8_t>((progress * 255 + 500) / Thousand);
    *offset = {0, Px(RisePixels) - (Px(RisePixels) * progress + 500) / Thousand};
    return true;
}

DialogQueue::DialogQueue(Window& window)
    : m_window(window), m_box(nullptr), m_scrim(nullptr), m_closing(false), m_timer(false)
{
}

void DialogQueue::Show(std::string title, std::string body, std::vector<DialogButton> buttons,
                       bool alert, std::function<void()> on_cancel, AlertType type)
{
    Enqueue(Request{std::move(title),
                    std::move(body),
                    std::move(buttons),
                    alert,
                    std::move(on_cancel),
                    type,
                    {}});
}

void DialogQueue::ShowContent(std::string title, DialogContent content,
                              std::vector<DialogButton> buttons, std::function<void()> on_cancel)
{
    Enqueue(Request{std::move(title),
                    {},
                    std::move(buttons),
                    false,
                    std::move(on_cancel),
                    AlertType::None,
                    std::move(content)});
}

void DialogQueue::Enqueue(Request request)
{
    if (m_box != nullptr || m_closing || m_timer || !m_waiting.empty())
    {
        m_waiting.push_back(std::move(request));
        return;
    }
    OpenNow(std::move(request));
}

bool DialogQueue::Open() const
{
    return m_box != nullptr;
}

size_t DialogQueue::Waiting() const
{
    return m_waiting.size();
}

void DialogQueue::SetScrim(bool shown)
{
    m_scrimmed = shown;
}

DialogBox* DialogQueue::Current() const
{
    return m_box;
}

void DialogQueue::OpenNow(Request request)
{
    m_window.CloseMenu();
    if (m_scrimmed)
    {
        m_scrim =
            static_cast<DialogScrim*>(&m_window.AddLayer(std::make_unique<DialogScrim>(), {}));
    }
    auto box = std::make_unique<DialogBox>(
        request.title, request.body, std::move(request.buttons), request.alert, [this](size_t index)
        { Chosen(index); }, request.type, std::move(request.content.widget), request.content.size);
    if (!request.alert)
    {
        box->SetOnCancel([this, cancelled = std::move(request.on_cancel)] { Finish(cancelled); });
    }
    LayerOptions options;
    options.trap_focus = true;
    options.modal = true;
    options.takes_keys = true;
    m_box = static_cast<DialogBox*>(&m_window.AddLayer(std::move(box), options));
    m_box->SetGuard(std::move(request.content.allowed));
    m_box->Open();
    m_window.SetFocus(request.content.focus != nullptr ? request.content.focus
                                                       : &m_box->DefaultButton());
    if (request.content.opened)
    {
        request.content.opened(*m_box);
    }
}

void DialogQueue::Chosen(size_t index)
{
    if (m_box != nullptr && m_box->Allowed(index))
    {
        Finish(m_box->ActionOf(index));
    }
}

void DialogQueue::Finish(const std::function<void()>& action)
{
    DialogBox* box = m_box;
    DialogScrim* scrim = m_scrim;
    if (box == nullptr)
    {
        return;
    }
    m_box = nullptr;
    m_scrim = nullptr;
    m_closing = true;
    m_window.RemoveLayer(*box);
    if (scrim != nullptr)
    {
        m_window.RemoveLayer(*scrim);
    }
    if (action)
    {
        action();
    }
    m_closing = false;
    if (!m_waiting.empty() && m_box == nullptr && !m_timer)
    {
        m_timer = true;
        m_window.AddTimer(0, [this] { OpenNext(); });
    }
}

void DialogQueue::OpenNext()
{
    m_timer = false;
    if (m_box != nullptr || m_waiting.empty())
    {
        return;
    }
    Request next = std::move(m_waiting.front());
    m_waiting.pop_front();
    OpenNow(std::move(next));
}

} // namespace FeatherOS::UI
