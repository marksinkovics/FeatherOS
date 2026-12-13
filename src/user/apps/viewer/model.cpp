#include "model.h"

#include <algorithm>
#include <iterator>

namespace FeatherOS::ViewerApp
{

namespace
{

constexpr int32_t Steps[] = {250, 500, 750, 1000, 1500, 2000, 3000, 4000, 6000, 8000};

int64_t Scaled(int32_t size, int32_t zoom)
{
    return std::max<int64_t>(1, (static_cast<int64_t>(size) * zoom + 500) / 1000);
}

bool EndsWithAnyCase(std::string_view name, std::string_view ending)
{
    if (name.size() <= ending.size())
    {
        return false;
    }
    const std::string_view tail = name.substr(name.size() - ending.size());
    for (size_t index = 0; index < ending.size(); ++index)
    {
        const char letter = tail[index] >= 'A' && tail[index] <= 'Z'
                                ? static_cast<char>(tail[index] + 32)
                                : tail[index];
        if (letter != ending[index])
        {
            return false;
        }
    }
    return true;
}

} // namespace

void Model::SetPicture(int32_t width, int32_t height)
{
    m_width = std::max(width, 0);
    m_height = std::max(height, 0);
    Fit();
}

void Model::SetViewport(int32_t width, int32_t height)
{
    m_viewport_width = std::max(width, 0);
    m_viewport_height = std::max(height, 0);
}

bool Model::HasPicture() const
{
    return m_width > 0 && m_height > 0;
}

Mode Model::GetMode() const
{
    return m_mode;
}

int32_t Model::FitZoom() const
{
    if (!HasPicture() || m_viewport_width <= 0 || m_viewport_height <= 0)
    {
        return 1000;
    }
    const int64_t across = static_cast<int64_t>(m_viewport_width) * 1000 / m_width;
    const int64_t down = static_cast<int64_t>(m_viewport_height) * 1000 / m_height;
    return static_cast<int32_t>(std::clamp<int64_t>(std::min(across, down), 1, 1000));
}

int32_t Model::Zoom() const
{
    return m_mode == Mode::Fit ? FitZoom() : m_zoom;
}

int32_t Model::Percent() const
{
    return (Zoom() + 5) / 10;
}

void Model::Fit()
{
    m_mode = Mode::Fit;
    m_zoom = 1000;
    m_origin_x = 0;
    m_origin_y = 0;
}

void Model::ActualSize()
{
    ZoomTo(1000, {m_viewport_width / 2, m_viewport_height / 2});
}

void Model::ZoomIn(UI::Point about)
{
    const int32_t current = Zoom();
    for (const int32_t step : Steps)
    {
        if (step > current)
        {
            ZoomTo(step, about);
            return;
        }
    }
    ZoomTo(MaximumZoom, about);
}

void Model::ZoomOut(UI::Point about)
{
    const int32_t current = Zoom();
    for (size_t index = std::size(Steps); index > 0; --index)
    {
        if (Steps[index - 1] < current)
        {
            ZoomTo(Steps[index - 1], about);
            return;
        }
    }
    ZoomTo(MinimumZoom, about);
}

void Model::ZoomInCentered()
{
    ZoomIn({m_viewport_width / 2, m_viewport_height / 2});
}

void Model::ZoomOutCentered()
{
    ZoomOut({m_viewport_width / 2, m_viewport_height / 2});
}

void Model::ZoomTo(int32_t zoom, UI::Point about)
{
    if (!HasPicture())
    {
        return;
    }
    const int32_t old_zoom = Zoom();
    const UI::Point old_origin = Origin();
    // The picture point under `about`, in thousandths of a source pixel, stays under it.
    const int64_t at_x = (static_cast<int64_t>(about.x) - old_origin.x) * 1000000 / old_zoom;
    const int64_t at_y = (static_cast<int64_t>(about.y) - old_origin.y) * 1000000 / old_zoom;
    m_mode = Mode::Zoomed;
    m_zoom = std::clamp(zoom, MinimumZoom, MaximumZoom);
    m_origin_x = UI::Saturate(static_cast<int64_t>(about.x) - at_x * m_zoom / 1000000);
    m_origin_y = UI::Saturate(static_cast<int64_t>(about.y) - at_y * m_zoom / 1000000);
}

void Model::Pan(int32_t dx, int32_t dy)
{
    if (!HasPicture() || m_mode == Mode::Fit)
    {
        return;
    }
    const UI::Point origin = Origin();
    m_origin_x = UI::Saturate(static_cast<int64_t>(origin.x) + dx);
    m_origin_y = UI::Saturate(static_cast<int64_t>(origin.y) + dy);
}

UI::Size Model::Displayed() const
{
    if (!HasPicture())
    {
        return {0, 0};
    }
    const int32_t zoom = Zoom();
    return {static_cast<int32_t>(Scaled(m_width, zoom)),
            static_cast<int32_t>(Scaled(m_height, zoom))};
}

int32_t Model::Clamped(int32_t desired, int32_t displayed, int32_t viewport) const
{
    if (displayed <= viewport)
    {
        return (viewport - displayed) / 2;
    }
    return std::clamp(desired, viewport - displayed, 0);
}

UI::Point Model::Origin() const
{
    const UI::Size size = Displayed();
    return {Clamped(m_origin_x, size.width, m_viewport_width),
            Clamped(m_origin_y, size.height, m_viewport_height)};
}

std::vector<std::string> PictureNames(const std::vector<std::string>& names,
                                      std::string_view current)
{
    std::vector<std::string> kept;
    for (const std::string& name : names)
    {
        const bool picture = EndsWithAnyCase(name, ".png") || EndsWithAnyCase(name, ".bmp") ||
                             EndsWithAnyCase(name, ".jpg") || EndsWithAnyCase(name, ".jpeg");
        if (name == current || (picture && name[0] != '.' && name.find('/') == std::string::npos))
        {
            kept.push_back(name);
        }
    }
    std::sort(kept.begin(), kept.end());
    kept.erase(std::unique(kept.begin(), kept.end()), kept.end());
    return kept;
}

size_t Neighbour(const std::vector<std::string>& names, std::string_view current, int step)
{
    if (names.empty())
    {
        return 0;
    }
    const auto found = std::find(names.begin(), names.end(), current);
    if (found == names.end())
    {
        return step > 0 ? 0 : names.size() - 1;
    }
    const size_t index = static_cast<size_t>(found - names.begin());
    return step > 0 ? (index + 1) % names.size() : (index + names.size() - 1) % names.size();
}

std::string TitleFor(std::string_view name, int32_t width, int32_t height)
{
    std::string title(name);
    if (width > 0 && height > 0)
    {
        title += " - " + std::to_string(width) + " x " + std::to_string(height);
    }
    return title;
}

} // namespace FeatherOS::ViewerApp
