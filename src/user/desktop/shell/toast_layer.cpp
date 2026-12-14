#include "user/desktop/shell/toast_layer.h"

#include "user/desktop/shell/bar_view.h"
#include "user/desktop/wire/glyphs.h"
#include "user/graphics/nine_slice.h"
#include "user/ui/controls/label.h"
#include "user/ui/tokens.h"

#include <algorithm>
#include <memory>
#include <utility>

namespace FeatherOS::Desktop::Shell
{

namespace
{

// The toast's box is 8 px under the layer's top; the compositor puts the box of the layer, the
// buffer less its inset, 36 px from the output's top and 8 from its right.
constexpr int32_t BoxTop = 36;
constexpr int32_t BodyLines = 2;
constexpr int32_t StickyBodyLines = 4;
constexpr const char* DetailsText = "Details";
int32_t TextWidth(int32_t scale)
{
    const auto px = [scale](int32_t design) { return UI::ScalePx(design, scale); };
    return px(UI::ToastView::Width) - 2 * (px(1) + px(UI::ToastView::Padding)) -
           px(UI::ToastView::GlyphSize) - px(UI::ToastView::CloseWidth) -
           2 * px(UI::ToastView::Gap);
}

int32_t ShadowSpread(int32_t scale)
{
    const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Notification, scale);
    return -Graphics::ShadowBounds({0, 0, 0, 0}, spec.offset_y, spec.blur).x;
}

int32_t ShadowBelow(int32_t scale)
{
    const UI::ShadowSpec spec = UI::ShadowSpecAt(UI::ShadowRole::Notification, scale);
    const Graphics::Rectangle area = Graphics::ShadowBounds({0, 0, 0, 0}, spec.offset_y, spec.blur);
    return area.y + area.height;
}

int32_t BoxHeight(UI::GlyphId glyph, const std::string& title, const std::string& body,
                  const char* action, int32_t scale)
{
    UI::ToastView probe(glyph, title, body);
    probe.SetDetachedScale(scale);
    if (*action != '\0')
    {
        probe.SetAction(action, {});
    }
    probe.Arrange({0, 0,
                   UI::ScalePx(UI::ToastView::Width, scale) +
                       2 * UI::ScalePx(UI::ToastView::EdgeMargin, scale),
                   0});
    return probe.Box().height;
}

} // namespace

UI::GlyphId NoticeGlyph(uint32_t glyph)
{
    return glyph != 0 && Wire::ValidGlyph(glyph) ? static_cast<UI::GlyphId>(glyph - 1)
                                                 : UI::GlyphId::Bell;
}

std::string ClampLines(const std::string& text, int32_t width, size_t lines, int32_t scale)
{
    UI::Label label(text);
    label.SetDetachedScale(scale);
    label.SetWrapping(true);
    const std::vector<UI::Label::Line> broken = label.Lines(width);
    if (broken.size() <= lines || lines == 0)
    {
        return text;
    }
    size_t end = broken[lines - 1].end;
    // Room for the dots: drop the last three characters of the line, never half of one.
    for (int dropped = 0; dropped < 3 && end > 0; ++dropped)
    {
        --end;
        while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
        {
            --end;
        }
    }
    return text.substr(0, end) + "...";
}

ToastLayer::ToastLayer(Hooks hooks) : m_hooks(std::move(hooks)) {}

ToastLayer::~ToastLayer() = default;

void ToastLayer::SetScale(int32_t scale)
{
    m_scale = scale;
}

UI::Window* ToastLayer::Surface() const
{
    return m_window;
}

size_t ToastLayer::Count() const
{
    return m_entries.size();
}

UI::ToastView* ToastLayer::At(size_t index) const
{
    return index < m_entries.size() ? m_entries[index].view : nullptr;
}

uint64_t ToastLayer::SerialAt(size_t index) const
{
    return index < m_entries.size() ? m_entries[index].serial : 0;
}

const Wire::SetLayer& ToastLayer::Placement() const
{
    return m_placement;
}

UI::Size ToastLayer::BufferSize() const
{
    return m_size;
}

Wire::SetLayer ToastLayer::PlacementFor(int32_t* width, int32_t* height) const
{
    const int32_t spread = ShadowSpread(m_scale);
    const int32_t edge = UI::ScalePx(UI::ToastView::EdgeMargin, m_scale);
    const int32_t spacing = UI::ScalePx(UI::ToastView::Spacing, m_scale);
    int32_t bottom = edge;
    bool any = false;
    for (const Entry& entry : m_entries)
    {
        bottom += (any ? spacing : 0) + entry.height;
        any = true;
    }
    const int32_t below = ShadowBelow(m_scale);
    *width = edge + UI::ScalePx(UI::ToastView::Width, m_scale) + spread;
    *height = bottom + below;
    Wire::SetLayer placement = {};
    placement.layer = Wire::LayerNotice;
    placement.edges = Wire::EdgeTop | Wire::EdgeRight;
    placement.margin[1] = UI::ScalePx(BoxTop, m_scale);
    placement.margin[2] = edge;
    placement.inset[0] = spread;
    placement.inset[1] = edge;
    placement.inset[2] = edge;
    placement.inset[3] = below;
    return placement;
}

void ToastLayer::Sync(const NoticeModel& model)
{
    std::vector<uint64_t> instant;
    for (Entry& entry : m_entries)
    {
        const auto& toasts = model.Toasts();
        const bool kept = std::any_of(toasts.begin(), toasts.end(), [&](const Toast& toast)
                                      { return toast.serial == entry.serial; });
        if (!kept && !entry.leaving)
        {
            entry.leaving = true;
            if (entry.view->Leave())
            {
                instant.push_back(entry.serial);
            }
        }
    }
    for (const uint64_t serial : instant)
    {
        Remove(serial);
    }
    for (const Toast& toast : model.Toasts())
    {
        const bool shown = std::any_of(m_entries.begin(), m_entries.end(), [&](const Entry& entry)
                                       { return entry.serial == toast.serial; });
        const Notice* notice = model.Find(toast.serial);
        if (shown || notice == nullptr)
        {
            continue;
        }
        const UI::GlyphId glyph = NoticeGlyph(notice->glyph);
        const std::string title(notice->title.Bytes());
        const std::string body = ClampLines(std::string(notice->body.Bytes()), TextWidth(m_scale),
                                            notice->sticky ? StickyBodyLines : BodyLines, m_scale);
        Entry entry;
        entry.serial = toast.serial;
        const char* action = NoticeActionText(notice->action);
        const bool details = !notice->details.empty();
        // "Keeps quitting" has no action of its own: Details is then the only button.
        const bool alone = details && *action == '\0';
        entry.height = BoxHeight(glyph, title, body, alone ? DetailsText : action, m_scale);
        m_entries.push_back(entry);
        const uint64_t serial = toast.serial;
        if (m_window == nullptr)
        {
            int32_t width = 0;
            int32_t height = 0;
            m_placement = PlacementFor(&width, &height);
            m_size = {width, height};
            m_window = m_hooks.open ? m_hooks.open(m_placement, m_size) : nullptr;
            if (m_window == nullptr)
            {
                m_entries.pop_back();
                return;
            }
        }
        auto view = std::make_unique<UI::ToastView>(glyph, title, body);
        UI::ToastView* raw = view.get();
        raw->SetAbove(m_entries.size() > 1 ? m_entries[m_entries.size() - 2].view : nullptr);
        raw->SetOnClose(
            [this, serial]
            {
                if (m_hooks.dismiss)
                {
                    m_hooks.dismiss(serial);
                }
            });
        raw->SetOnPress(
            [this, serial]
            {
                if (m_hooks.press)
                {
                    m_hooks.press(serial);
                }
            });
        raw->SetOnGone([this, serial] { Remove(serial); });
        if (*action != '\0')
        {
            raw->SetAction(action,
                           [this, serial]
                           {
                               if (m_hooks.act)
                               {
                                   m_hooks.act(serial);
                               }
                           });
        }
        if (details)
        {
            auto show = [this, serial]
            {
                if (m_hooks.details)
                {
                    m_hooks.details(serial);
                }
            };
            if (alone)
            {
                raw->SetAction(DetailsText, show);
            }
            else
            {
                raw->SetSecondAction(DetailsText, show);
            }
        }
        m_entries.back().view = raw;
        m_window->AddLayer(std::move(view), {});
        raw->Enter();
    }
    Fit();
}

void ToastLayer::Remove(uint64_t serial)
{
    const auto found = std::find_if(m_entries.begin(), m_entries.end(),
                                    [&](const Entry& entry) { return entry.serial == serial; });
    if (found == m_entries.end())
    {
        return;
    }
    UI::ToastView* view = found->view;
    const auto next = m_entries.erase(found);
    if (next != m_entries.end() && view != nullptr)
    {
        next->view->SetAbove(view->Above());
    }
    if (m_window != nullptr && view != nullptr)
    {
        m_window->RemoveLayer(*view);
    }
    Fit();
}

void ToastLayer::Fit()
{
    if (m_window == nullptr)
    {
        return;
    }
    if (m_entries.empty())
    {
        UI::Window* window = m_window;
        m_window = nullptr;
        m_size = {0, 0};
        if (m_hooks.close)
        {
            m_hooks.close(window);
        }
        return;
    }
    int32_t width = 0;
    int32_t height = 0;
    const Wire::SetLayer placement = PlacementFor(&width, &height);
    const UI::Size size{width, height};
    if (!(size == m_size) && m_hooks.resize && m_hooks.resize(m_window, placement, size))
    {
        m_placement = placement;
        m_size = size;
        m_window->Resized();
    }
}

} // namespace FeatherOS::Desktop::Shell
