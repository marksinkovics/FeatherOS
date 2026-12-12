#include "scene/shell_fixture.h"

#include "libc/tz.h"
#include "user/desktop/shell/status.h"

#include <catch2/catch_test_macros.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{

namespace Shell = FeatherOS::Desktop::Shell;
namespace Tz = FeatherOS::LibC::Tz;
using FeatherOS::Testing::ShellScene;

constexpr int32_t Width = 1024;
constexpr int32_t Height = 768;

Tz::Zone zone;

int64_t InZone(int64_t epoch_seconds)
{
    return epoch_seconds + zone.At(epoch_seconds).offset;
}

struct ZoneGuard
{
    explicit ZoneGuard(const std::string& name)
    {
        std::ifstream stream(std::string(FEATHEROS_ZONEINFO_DIRECTORY) + "/" + name,
                             std::ios::binary);
        const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(stream),
                                         std::istreambuf_iterator<char>()};
        REQUIRE(zone.ParseFile(bytes.data(), bytes.size()));
        Shell::SetHostZone(InZone);
    }

    ~ZoneGuard() { Shell::SetHostZone(nullptr); }
    ZoneGuard(const ZoneGuard&) = delete;
    ZoneGuard& operator=(const ZoneGuard&) = delete;
};

// A pixel of the bar under a theme setting, at the fixture's 09:41 UTC.
uint32_t BarPixel(const std::string& theme)
{
    const std::string path =
        (std::filesystem::temp_directory_path() / "featheros_zone_tests.conf").string();
    std::ofstream(path) << "theme.mode=" << theme << "\n";
    ShellScene desk(Width, Height, {}, Shell::DockPosition::Bottom, false, path);
    const uint32_t pixel = desk.scene.Screen().PixelAt(Width / 2, 4);
    std::filesystem::remove(path);
    return pixel;
}

} // namespace

TEST_CASE("harness: the bar and the calendar show the zone's time and date", "[harness][zone]")
{
    // UTC-11: the fixture's Monday 30 November 09:41 UTC is still Sunday there.
    const ZoneGuard guard("Pacific/Pago_Pago");
    ShellScene desk(Width, Height);
    desk.scene.Click(desk.scene.Find("shell/Button:Sun 29 Nov  22:41"));
    REQUIRE(desk.scene.WaitIdle());
    CHECK(desk.scene.Exists("shell/Group:Calendar/Label:22:41"));
    CHECK(desk.scene.Exists("shell/Group:Calendar/Label:Sunday 29 November"));
    CHECK(desk.scene.Exists("shell/#today/Label:29"));
}

TEST_CASE("harness: auto appearance goes by the zone's time", "[harness][zone]")
{
    const uint32_t light = BarPixel("light");
    const uint32_t dark = BarPixel("dark");
    REQUIRE(light != dark);
    CHECK(BarPixel("auto") == light);
    // 04:41 in New York.
    const ZoneGuard guard("America/New_York");
    CHECK(BarPixel("auto") == dark);
}
