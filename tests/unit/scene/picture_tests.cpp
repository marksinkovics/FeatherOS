#include "scene/picture.h"

#include "user/graphics/surface.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{

using FeatherOS::Graphics::Surface;
using namespace FeatherOS::Testing;

Surface Plain(int32_t width, int32_t height, uint32_t color)
{
    Surface picture(width, height);
    picture.Fill(color);
    return picture;
}

std::string Scratch(const char* name)
{
    return PictureDirectory() + "/selftest/" + name;
}

bool Exists(const std::string& path)
{
    return std::filesystem::exists(path);
}

} // namespace

TEST_CASE("picture: equal pictures are the same and write nothing", "[harness][picture]")
{
    const Surface a = Plain(8, 6, 0x336699);
    const PictureDifference difference = ComparePictures(a, Plain(8, 6, 0x336699));
    CHECK(difference.same);
    CHECK(difference.differing == 0);
    CHECK_FALSE(difference.size_differs);
    const std::string folder = Scratch("equal");
    std::filesystem::remove_all(folder);
    const PictureResult result = CompareToFiles(a, a, folder, "same");
    CHECK(result.ok);
    CHECK(result.message.empty());
    CHECK_FALSE(Exists(folder + "/same.actual.png"));
}

TEST_CASE("picture: one pixel is counted and boxed", "[harness][picture]")
{
    const Surface expected = Plain(8, 6, 0x336699);
    Surface actual = expected;
    actual.Pixels()[2 * 8 + 5] = 0x336698;
    const PictureDifference difference = ComparePictures(expected, actual);
    CHECK_FALSE(difference.same);
    CHECK(difference.differing == 1);
    CHECK(difference.box.x == 5);
    CHECK(difference.box.y == 2);
    CHECK(difference.box.width == 1);
    CHECK(difference.box.height == 1);
    CHECK(difference.image.PixelAt(5, 2) == 0xFF0000);
    CHECK(difference.image.PixelAt(4, 2) != 0xFF0000);
}

TEST_CASE("picture: the alpha byte is not compared", "[harness][picture]")
{
    CHECK(ComparePictures(Plain(2, 2, 0x336699), Plain(2, 2, 0xFF336699)).same);
}

TEST_CASE("picture: a box spans the corners of every difference", "[harness][picture]")
{
    const Surface expected = Plain(10, 10, 0);
    Surface actual = expected;
    actual.Pixels()[1 * 10 + 2] = 1;
    actual.Pixels()[7 * 10 + 8] = 1;
    const PictureDifference difference = ComparePictures(expected, actual);
    CHECK(difference.differing == 2);
    CHECK(difference.box.x == 2);
    CHECK(difference.box.y == 1);
    CHECK(difference.box.width == 7);
    CHECK(difference.box.height == 7);
}

TEST_CASE("picture: a size mismatch counts what one picture lacks", "[harness][picture]")
{
    const PictureDifference difference = ComparePictures(Plain(4, 3, 0x111111), Plain(6, 3, 0x111111));
    CHECK_FALSE(difference.same);
    CHECK(difference.size_differs);
    CHECK(difference.differing == 6);
    CHECK(difference.box.x == 4);
    CHECK(difference.box.width == 2);
    CHECK(difference.image.Width() == 6);
}

TEST_CASE("picture: a mismatch writes three PNGs and names them with the count", "[harness][picture]")
{
    const Surface expected = Plain(16, 12, 0x224466);
    Surface actual = expected;
    actual.Pixels()[3 * 16 + 4] = 0xFFFFFF;
    const std::string folder = Scratch("mismatch");
    std::filesystem::remove_all(folder);
    const PictureResult result = CompareToFiles(expected, actual, folder, "one pixel");
    REQUIRE_FALSE(result.ok);
    CHECK(result.expected_path == folder + "/one pixel.expected.png");
    CHECK(result.actual_path == folder + "/one pixel.actual.png");
    CHECK(result.difference_path == folder + "/one pixel.difference.png");
    for (const std::string& path :
         {result.expected_path, result.actual_path, result.difference_path})
    {
        CHECK(Exists(path));
        CHECK(std::filesystem::file_size(path) > 60);
        CHECK_THAT(result.message, Catch::Matchers::ContainsSubstring(path));
        std::ifstream file(path, std::ios::binary);
        char signature[4] = {};
        file.read(signature, 4);
        CHECK(std::string(signature + 1, 3) == "PNG");
    }
    CHECK_THAT(result.message, Catch::Matchers::ContainsSubstring("differing pixels 1,"));
    CHECK_THAT(result.message, Catch::Matchers::ContainsSubstring("box 4,3 1x1"));
}

TEST_CASE("picture: a crop is clipped to the picture", "[harness][picture]")
{
    Surface picture = Plain(10, 10, 0x000000);
    picture.Pixels()[4 * 10 + 4] = 0xABCDEF;
    const Surface cut = CropPicture(picture, {3, 3, 4, 4});
    CHECK(cut.Width() == 4);
    CHECK(cut.PixelAt(1, 1) == 0xABCDEF);
    const Surface edge = CropPicture(picture, {8, 8, 5, 5});
    CHECK(edge.Width() == 2);
    CHECK(edge.Height() == 2);
}

TEST_CASE("picture: a sheet holds the frames side by side and the distinct ones are counted",
          "[harness][picture]")
{
    std::vector<Surface> frames;
    frames.push_back(Plain(10, 5, 1));
    frames.push_back(Plain(10, 5, 2));
    frames.push_back(Plain(10, 5, 1));
    frames.push_back(Plain(10, 5, 3));
    frames.push_back(Plain(10, 5, 2));
    CHECK(DistinctPictures(frames) == 3);
    const Surface sheet = FrameSheet(frames, 4);
    CHECK(sheet.Width() == 4 * 10 + 5 * 8);
    CHECK(sheet.Height() == 2 * 5 + 3 * 8);
    CHECK(sheet.PixelAt(8 + 10 + 8 + 1, 9) == 2);
}
