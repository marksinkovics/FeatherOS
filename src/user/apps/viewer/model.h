#ifndef FEATHEROS_USER_APPS_VIEWER_MODEL_H
#define FEATHEROS_USER_APPS_VIEWER_MODEL_H

#include "user/ui/geometry.h"

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <string_view>
#include <vector>

namespace FeatherOS::ViewerApp
{

// Zoom is in permille of a picture pixel per window pixel. The steps are 25 % to 800 %.
constexpr int32_t MinimumZoom = 250;
constexpr int32_t MaximumZoom = 8000;

enum class Mode : uint8_t
{
    Fit,
    Zoomed,
};

// Where a picture sits in the window: fit (never enlarged past actual size) or a zoom, and the
// pan. All of it is integer arithmetic, so a test sees exact pixels.
class Model
{
public:
    void SetPicture(int32_t width, int32_t height);
    void SetViewport(int32_t width, int32_t height);

    bool HasPicture() const;
    Mode GetMode() const;
    int32_t Zoom() const;
    // The zoom in whole percent, rounded.
    int32_t Percent() const;

    void Fit();
    void ActualSize();
    // The next step above or below the current zoom, keeping the picture point under `about`
    // (window pixels) where it is.
    void ZoomIn(UI::Point about);
    void ZoomOut(UI::Point about);
    void ZoomInCentered();
    void ZoomOutCentered();
    void Pan(int32_t dx, int32_t dy);

    UI::Size Displayed() const;
    // The picture's top-left in window pixels: centred on an axis where it is smaller than the
    // window, else within the range that leaves no gap.
    UI::Point Origin() const;

private:
    void ZoomTo(int32_t zoom, UI::Point about);
    int32_t Clamped(int32_t desired, int32_t displayed, int32_t viewport) const;
    int32_t FitZoom() const;

    int32_t m_width = 0;
    int32_t m_height = 0;
    int32_t m_viewport_width = 0;
    int32_t m_viewport_height = 0;
    Mode m_mode = Mode::Fit;
    int32_t m_zoom = 1000;
    // Where the picture's top-left wants to be while zoomed; Origin() corrects it.
    int32_t m_origin_x = 0;
    int32_t m_origin_y = 0;
};

// The names of the pictures in a folder, for next and previous: `.png`, `.bmp`, `.jpg` and `.jpeg`
// in any case, hidden names left out, sorted as Files sorts (byte order). `current` is always kept.
std::vector<std::string> PictureNames(const std::vector<std::string>& names,
                                      std::string_view current);

// The index of the picture after (step 1) or before (step -1) `current`, wrapping; `current`
// itself when it is the only one or is not in the list (then the first or last one).
size_t Neighbour(const std::vector<std::string>& names, std::string_view current, int step);

std::string TitleFor(std::string_view name, int32_t width, int32_t height);

} // namespace FeatherOS::ViewerApp

#endif
