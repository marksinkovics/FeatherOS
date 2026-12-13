#ifndef FEATHEROS_TESTS_UNIT_SCENE_PICTURE_H
#define FEATHEROS_TESTS_UNIT_SCENE_PICTURE_H

#include "scene/scene.h"

#include "user/graphics/surface.h"
#include "user/ui/geometry.h"

#include <stdint.h>

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace FeatherOS::Testing
{

struct PictureDifference
{
    bool same = true;
    bool size_differs = false;
    // Pixels that differ, over the larger of the two sizes; what one picture lacks counts.
    int64_t differing = 0;
    UI::Rectangle box{0, 0, 0, 0};
    // The expected picture dimmed, the differing pixels red.
    Graphics::Surface image{1, 1};
};

PictureDifference ComparePictures(const Graphics::Surface& expected,
                                  const Graphics::Surface& actual);

struct PictureResult
{
    bool ok = false;
    // On a difference: the count, the box and the three paths; empty when equal.
    std::string message;
    std::string expected_path;
    std::string actual_path;
    std::string difference_path;
};

// `<directory>/<name>.expected.png`, `.actual.png` and `.difference.png` are written only on a
// difference.
PictureResult CompareToFiles(const Graphics::Surface& expected, const Graphics::Surface& actual,
                             const std::string& directory, const std::string& name);

// The folder of the harness's pictures, under the unit tests' build folder.
std::string PictureDirectory();

// A failed check, not an abort.
void ExpectPicture(const Graphics::Surface& actual, const Graphics::Surface& expected,
                   const std::string& name);

// Against `golden/<name>.ppm`, which UpdateGoldensVariable rewrites.
void ExpectGoldenPicture(const Graphics::Surface& actual, const std::string& name);

bool WritePicture(const std::string& path, const Graphics::Surface& picture);
// A binary PPM, as guirender writes it.
std::optional<Graphics::Surface> ReadPpm(const std::string& path);

// The part of the picture inside `area`, clipped to the picture.
Graphics::Surface CropPicture(const Graphics::Surface& picture, const UI::Rectangle& area);

// Frames in rows of at most `columns`, one cell as large as the largest frame.
Graphics::Surface FrameSheet(const std::vector<Graphics::Surface>& frames, int32_t columns = 4);
// How many frames differ from every one before them.
size_t DistinctPictures(const std::vector<Graphics::Surface>& frames);

// What a capture takes, asked at each frame so that a moved window or an opened popup is found.
using Area = std::function<UI::Rectangle()>;
Area ScreenArea(const Scene& scene);
// The window's content rectangle, of whichever of its elements is given.
Area WindowArea(Scene& scene, const Scene::Element& element);
// The newest open popup or tooltip, shadow margins included.
Area PopupArea(const Scene& scene);

Graphics::Surface Capture(const Scene& scene, const UI::Rectangle& area);
bool Screenshot(const Scene& scene, const std::string& path);
bool Screenshot(Scene& scene, const Scene::Element& element, const std::string& path);

constexpr size_t MaxFilmFrames = 12;

struct Film
{
    std::vector<Graphics::Surface> frames;
    std::string path;
};

// The area at the start, then after each `step_ms` of virtual time up to `duration_ms`, with
// motion on; the frames side by side in one PNG. `start` runs once motion is on and is the only
// thing that begins the animation. Motion is restored after. More than MaxFilmFrames frames, a
// step that is not a multiple of the scene's 20 ms round, or an empty area fails the test.
Film FilmStrip(Scene& scene, const std::string& path, int64_t duration_ms, int64_t step_ms,
               const Area& area, const std::function<void()>& start = {});

} // namespace FeatherOS::Testing

#endif
