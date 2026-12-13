#include "scene/picture.h"

#include "scene/golden.h"

#include "user/ui/render_support.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string_view>

namespace FeatherOS::Testing
{

namespace
{

constexpr uint32_t Differing = 0xFF0000;
constexpr uint32_t SheetBackground = 0x202020;
constexpr int32_t SheetGap = 8;
constexpr int64_t RoundMs = 20;

uint32_t Dimmed(uint32_t pixel)
{
    return ((pixel >> 1) & 0x7F7F7F) & Graphics::ColorMask;
}

} // namespace

PictureDifference ComparePictures(const Graphics::Surface& expected,
                                  const Graphics::Surface& actual)
{
    PictureDifference result;
    const int32_t width = std::max(expected.Width(), actual.Width());
    const int32_t height = std::max(expected.Height(), actual.Height());
    result.size_differs = expected.Width() != actual.Width() || expected.Height() != actual.Height();
    result.image = Graphics::Surface(width, height);
    int32_t left = width;
    int32_t top = height;
    int32_t right = -1;
    int32_t bottom = -1;
    for (int32_t y = 0; y < height; ++y)
    {
        for (int32_t x = 0; x < width; ++x)
        {
            const bool in_expected = x < expected.Width() && y < expected.Height();
            const bool in_actual = x < actual.Width() && y < actual.Height();
            const uint32_t want = in_expected ? expected.PixelAt(x, y) & Graphics::ColorMask : 0;
            const uint32_t got = in_actual ? actual.PixelAt(x, y) & Graphics::ColorMask : 0;
            if (in_expected && in_actual && want == got)
            {
                result.image.Pixels()[y * width + x] = Dimmed(want);
                continue;
            }
            result.image.Pixels()[y * width + x] = Differing;
            ++result.differing;
            left = std::min(left, x);
            top = std::min(top, y);
            right = std::max(right, x);
            bottom = std::max(bottom, y);
        }
    }
    result.same = result.differing == 0;
    if (!result.same)
    {
        result.box = {left, top, right - left + 1, bottom - top + 1};
    }
    return result;
}

std::string PictureDirectory()
{
    return FEATHEROS_SCENE_ACTUAL_DIRECTORY;
}

bool WritePicture(const std::string& path, const Graphics::Surface& picture)
{
    return UITest::WritePng(path, picture);
}

PictureResult CompareToFiles(const Graphics::Surface& expected, const Graphics::Surface& actual,
                             const std::string& directory, const std::string& name)
{
    PictureResult result;
    const PictureDifference difference = ComparePictures(expected, actual);
    result.ok = difference.same;
    if (difference.same)
    {
        return result;
    }
    result.expected_path = directory + "/" + name + ".expected.png";
    result.actual_path = directory + "/" + name + ".actual.png";
    result.difference_path = directory + "/" + name + ".difference.png";
    const bool written = WritePicture(result.expected_path, expected) &&
                         WritePicture(result.actual_path, actual) &&
                         WritePicture(result.difference_path, difference.image);
    std::ostringstream text;
    text << "picture \"" << name << "\" differs: differing pixels " << difference.differing << ", box "
         << difference.box.x << "," << difference.box.y << " " << difference.box.width << "x"
         << difference.box.height;
    if (difference.size_differs)
    {
        text << "; expected " << expected.Width() << "x" << expected.Height() << ", actual "
             << actual.Width() << "x" << actual.Height();
    }
    text << "\n  expected: " << result.expected_path << "\n  actual: " << result.actual_path
         << "\n  difference: " << result.difference_path;
    if (!written)
    {
        text << "\n  (a picture could not be written)";
    }
    result.message = text.str();
    return result;
}

void ExpectPicture(const Graphics::Surface& actual, const Graphics::Surface& expected,
                   const std::string& name)
{
    const PictureResult result =
        CompareToFiles(expected, actual, PictureDirectory(), name);
    if (!result.ok)
    {
        FAIL_CHECK(result.message);
    }
}

void ExpectGoldenPicture(const Graphics::Surface& actual, const std::string& name)
{
    const std::string path = std::string(FEATHEROS_SCENE_GOLDEN_DIRECTORY) + "/" + name + ".ppm";
    const char* update = std::getenv(UpdateGoldensVariable);
    if (update != nullptr && std::string_view(update) == "1")
    {
        std::ofstream file(path, std::ios::binary);
        file << "P6\n" << actual.Width() << " " << actual.Height() << "\n255\n";
        for (int32_t y = 0; y < actual.Height(); ++y)
        {
            for (int32_t x = 0; x < actual.Width(); ++x)
            {
                const uint32_t pixel = actual.PixelAt(x, y);
                file.put(static_cast<char>(pixel >> 16));
                file.put(static_cast<char>(pixel >> 8));
                file.put(static_cast<char>(pixel));
            }
        }
        CHECK(file.good());
        WARN("golden written: " << path);
        return;
    }
    const std::optional<Graphics::Surface> expected = ReadPpm(path);
    if (!expected)
    {
        FAIL_CHECK("no golden " << path << "; set " << UpdateGoldensVariable << "=1 to write it");
        return;
    }
    ExpectPicture(actual, *expected, name);
}

std::optional<Graphics::Surface> ReadPpm(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    std::string magic;
    int32_t width = 0;
    int32_t height = 0;
    int32_t maximum = 0;
    if (!(file >> magic >> width >> height >> maximum) || magic != "P6" || maximum != 255 ||
        width < 1 || height < 1 || width > 8192 || height > 8192)
    {
        return std::nullopt;
    }
    file.get();
    std::vector<char> bytes(static_cast<size_t>(width) * static_cast<size_t>(height) * 3);
    if (!file.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
    {
        return std::nullopt;
    }
    Graphics::Surface picture(width, height);
    for (size_t index = 0; index < bytes.size() / 3; ++index)
    {
        picture.Pixels()[index] = static_cast<uint32_t>(static_cast<uint8_t>(bytes[index * 3])) << 16 |
                                  static_cast<uint32_t>(static_cast<uint8_t>(bytes[index * 3 + 1])) << 8 |
                                  static_cast<uint32_t>(static_cast<uint8_t>(bytes[index * 3 + 2]));
    }
    return picture;
}

Graphics::Surface CropPicture(const Graphics::Surface& picture, const UI::Rectangle& area)
{
    const int32_t left = std::clamp(area.x, 0, picture.Width());
    const int32_t top = std::clamp(area.y, 0, picture.Height());
    const int32_t right = std::clamp(area.x + area.width, left, picture.Width());
    const int32_t bottom = std::clamp(area.y + area.height, top, picture.Height());
    Graphics::Surface cut(std::max(1, right - left), std::max(1, bottom - top));
    cut.Fill(0);
    for (int32_t y = top; y < bottom; ++y)
    {
        for (int32_t x = left; x < right; ++x)
        {
            cut.Pixels()[(y - top) * cut.Width() + (x - left)] = picture.PixelAt(x, y);
        }
    }
    return cut;
}

Graphics::Surface FrameSheet(const std::vector<Graphics::Surface>& frames, int32_t columns)
{
    int32_t cell_width = 1;
    int32_t cell_height = 1;
    for (const Graphics::Surface& frame : frames)
    {
        cell_width = std::max(cell_width, frame.Width());
        cell_height = std::max(cell_height, frame.Height());
    }
    const int32_t count = static_cast<int32_t>(frames.size());
    const int32_t across = std::max(1, std::min(columns, count));
    const int32_t down = std::max(1, (count + across - 1) / across);
    Graphics::Surface sheet(across * cell_width + (across + 1) * SheetGap,
                            down * cell_height + (down + 1) * SheetGap);
    sheet.Fill(SheetBackground);
    for (int32_t index = 0; index < count; ++index)
    {
        sheet.Blit(&frames[static_cast<size_t>(index)],
                   SheetGap + (index % across) * (cell_width + SheetGap),
                   SheetGap + (index / across) * (cell_height + SheetGap));
    }
    return sheet;
}

size_t DistinctPictures(const std::vector<Graphics::Surface>& frames)
{
    size_t distinct = 0;
    for (size_t at = 0; at < frames.size(); ++at)
    {
        bool seen = false;
        for (size_t before = 0; before < at && !seen; ++before)
        {
            seen = ComparePictures(frames[before], frames[at]).same;
        }
        distinct += seen ? 0 : 1;
    }
    return distinct;
}

Area ScreenArea(const Scene& scene)
{
    return [&scene] { return UI::Rectangle{0, 0, scene.Screen().Width(), scene.Screen().Height()}; };
}

Area WindowArea(Scene& scene, const Scene::Element& element)
{
    Scene::Element window = element;
    window.whole = true;
    return [&scene, window] { return scene.ScreenOf(window); };
}

Area PopupArea(const Scene& scene)
{
    return [&scene]
    {
        const std::vector<Scene::Popup> popups = scene.OpenPopups();
        if (popups.empty())
        {
            return UI::Rectangle{0, 0, 0, 0};
        }
        const Scene::Popup& popup = popups.back();
        return UI::Rectangle{popup.x, popup.y, popup.width, popup.height};
    };
}

Graphics::Surface Capture(const Scene& scene, const UI::Rectangle& area)
{
    return CropPicture(scene.Screen(), area);
}

bool Screenshot(const Scene& scene, const std::string& path)
{
    return WritePicture(path, scene.Screen());
}

bool Screenshot(Scene& scene, const Scene::Element& element, const std::string& path)
{
    return WritePicture(path, Capture(scene, WindowArea(scene, element)()));
}

Film FilmStrip(Scene& scene, const std::string& path, int64_t duration_ms, int64_t step_ms,
               const Area& area, const std::function<void()>& start)
{
    REQUIRE(step_ms >= RoundMs);
    REQUIRE(step_ms % RoundMs == 0);
    REQUIRE(duration_ms >= 0);
    const int64_t count = duration_ms / step_ms + 1;
    REQUIRE(count <= static_cast<int64_t>(MaxFilmFrames));
    const bool reduced = scene.ReduceMotion();
    scene.SetReduceMotion(false);
    // Not WaitIdle: a page with a running spinner is never idle with motion on.
    const int64_t reach = scene.Now() + 3 * RoundMs;
    REQUIRE(scene.WaitFor([&] { return scene.Now() >= reach; }, 5 * RoundMs));
    if (start)
    {
        start();
    }
    Film film;
    film.path = path;
    const int64_t begin = scene.Now();
    for (int64_t index = 0; index < count; ++index)
    {
        const UI::Rectangle rectangle = area();
        REQUIRE((rectangle.width > 0 && rectangle.height > 0));
        film.frames.push_back(Capture(scene, rectangle));
        if (index + 1 < count)
        {
            const int64_t until = begin + (index + 1) * step_ms;
            std::string why;
            REQUIRE(scene.WaitFor([&] { return scene.Now() >= until; }, step_ms + RoundMs, &why));
        }
    }
    scene.SetReduceMotion(reduced);
    REQUIRE(WritePicture(path, FrameSheet(film.frames)));
    return film;
}

} // namespace FeatherOS::Testing
