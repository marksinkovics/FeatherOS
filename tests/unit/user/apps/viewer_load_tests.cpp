#include "user/apps/viewer/load.h"
#include "user/apps/viewer/view.h"
#include "user/apps/viewer_pictures.h"
#include "user/ui/offscreen_host.h"
#include "user/ui/render_support.h"

#include <catch2/catch_test_macros.hpp>

#include <sys/stat.h>

#include <filesystem>
#include <fstream>

namespace V = FeatherOS::ViewerApp;
namespace T = FeatherOS::TestSupport;
namespace UI = FeatherOS::UI;

TEST_CASE("viewer V2: a PNG is decoded with its size", "[viewer]")
{
    const V::Loaded loaded = V::Interpret(T::QuadrantPng(8, 6));
    CHECK(loaded.problem == V::Problem::None);
    CHECK(loaded.width == 8);
    CHECK(loaded.height == 6);
    CHECK(loaded.surface.Width() == 8);
    CHECK(loaded.surface.Height() == 6);
    CHECK(V::Sentence(loaded).empty());
}

TEST_CASE("viewer V2: a BMP is decoded", "[viewer]")
{
    T::BmpSpec spec;
    spec.width = 2;
    spec.height = 1;
    spec.pixels = {0, 0, 255, 0, 255, 0, 0, 0};
    const T::ImageBytes file = T::BmpFile(spec);
    const V::Loaded loaded = V::Interpret(std::string(file.begin(), file.end()));
    CHECK(loaded.problem == V::Problem::None);
    CHECK(loaded.surface.Width() == 2);
}

TEST_CASE("viewer V2: each failure is one line and none crashes", "[viewer]")
{
    const std::string good = T::QuadrantPng(8, 6);
    const V::Loaded text = V::Interpret("just some words");
    CHECK(text.problem == V::Problem::Unsupported);
    CHECK(V::Sentence(text) == "This kind of picture is not supported");

    std::string cut = good.substr(0, good.size() - 20);
    const V::Loaded truncated = V::Interpret(cut);
    CHECK(truncated.problem == V::Problem::Damaged);
    CHECK(V::Sentence(truncated) == "This file is damaged");

    std::string flipped = good;
    flipped[flipped.size() / 2] ^= 0x55;
    CHECK(V::Interpret(flipped).problem == V::Problem::Damaged);

    CHECK(V::Interpret("").problem != V::Problem::None);

    const V::Loaded progressive = V::Interpret(std::string("\xff\xd8\xff\xc2\0\2", 6));
    CHECK(V::Sentence(progressive) == "Progressive JPEG pictures are not supported");
    const V::Loaded arithmetic = V::Interpret(std::string("\xff\xd8\xff\xc9\0\2", 6));
    CHECK(V::Sentence(arithmetic) == "Arithmetic coded JPEG pictures are not supported");
}

TEST_CASE("viewer V2: a picture past the output cap names its size", "[viewer]")
{
    // 16384 x 16384 is within the side limit and far past the 16 MiB output cap.
    const T::ImageBytes file =
        T::PngFile(T::PngHeaderData(16384, 16384, 8, 2), {}, T::StoredZlib({0}));
    const V::Loaded loaded = V::Interpret(std::string(file.begin(), file.end()));
    CHECK(loaded.problem == V::Problem::TooLarge);
    CHECK(V::Sentence(loaded) == "This picture is too large to show (16384 x 16384)");
}

TEST_CASE("viewer V2: a file past the input cap is too large without a size", "[viewer]")
{
    std::string big(16U * 1024 * 1024 + 1, 'x');
    big.replace(0, 2, "BM");
    const V::Loaded loaded = V::Interpret(big);
    CHECK(loaded.problem == V::Problem::TooLarge);
    CHECK(V::Sentence(loaded) == "This picture is too large to show");
}

namespace
{

class OneSource final : public V::Source
{
public:
    bool List(const std::string&, std::vector<std::string>*) override
    {
        return false;
    }

    V::Loaded Load(const std::string&) override
    {
        return V::Interpret(T::QuadrantPng(8, 6));
    }
};

UI::FileListEntry Entry(const std::filesystem::path& path)
{
    struct stat status = {};
    REQUIRE(lstat(path.c_str(), &status) == 0);
    return {static_cast<uint64_t>(status.st_dev), static_cast<uint64_t>(status.st_ino),
            path.string()};
}

} // namespace

TEST_CASE("viewer drop: the window opens the first dropped picture", "[viewer][drag]")
{
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / "featheros_viewer_drop";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directory(folder);
    std::ofstream(folder / "notes.txt") << "x";
    std::ofstream(folder / "cat.png") << "x";

    OneSource source;
    UITest::UseSystemFonts();
    UI::OffscreenHost host(V::WindowSize);
    UI::Window window(host);
    std::string title;
    V::View view(window, source, [&title](const std::string& text) { title = text; }, [] {});
    UITest::Driver driver(host, window);
    driver.Settle();

    UI::DropData data;
    data.kind = FeatherOS::Desktop::Wire::ClipboardKind::Files;
    UI::DragInfo info;
    info.kind = data.kind;
    info.actions = FeatherOS::Desktop::Wire::DragCopy;
    info.count = 1;
    const auto drop = [&]
    { return window.GetRoot().Drop(data, info, {20, 20}, FeatherOS::Desktop::Wire::DragCopy); };
    data.files = {Entry(folder / "notes.txt")};
    CHECK_FALSE(drop());
    data.files = {Entry(folder / "cat.png")};
    data.files[0].node += 1;
    CHECK_FALSE(drop());
    CHECK(view.Path().empty());

    data.files = {Entry(folder / "notes.txt"), Entry(folder / "cat.png")};
    CHECK(drop());
    CHECK(view.Path() == (folder / "cat.png").string());
    CHECK(title == "cat.png - 8 x 6");

    info.kind = FeatherOS::Desktop::Wire::ClipboardKind::Text;
    data.kind = info.kind;
    CHECK_FALSE(drop());
    std::filesystem::remove_all(folder);
}
