#include <catch2/catch_test_macros.hpp>

#include "kernel/display/presenter.h"

#include <vector>

namespace
{

using namespace FeatherOS::Display;

class RecordingBackend final : public Backend
{
public:
    const char* Name() const override
    {
        return "recording";
    }
    uint64_t BackBufferBytes(Size) const override
    {
        return 0;
    }
    Refusal SetMode(Size, Screen*) override
    {
        return Refusal::Device;
    }
    void Present(const Rect& rect) override
    {
        presented.push_back(rect);
    }
    uint32_t FramePeriodMicros() const override
    {
        return period_us;
    }

    uint32_t period_us = 0;
    std::vector<Rect> presented;
};

bool Same(const Rect& a, const Rect& b)
{
    return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

} // namespace

TEST_CASE("Join takes the union and ignores empty rectangles", "[display]")
{
    CHECK(Same(Join({10, 10, 5, 5}, {20, 30, 4, 4}), {10, 10, 14, 24}));
    CHECK(Same(Join({0, 0, 0, 7}, {3, 4, 5, 6}), {3, 4, 5, 6}));
    CHECK(Same(Join({3, 4, 5, 6}, {1, 1, 0, 0}), {3, 4, 5, 6}));
    CHECK(Same(Join({0, 0, 0, 0}, {0, 0, 0, 0}), {0, 0, 0, 0}));
    CHECK(Same(Join({UINT32_MAX - 4, 0, 4, 1}, {0, 0, 1, 1}), {0, 0, UINT32_MAX, 1}));
}

TEST_CASE("The base backend has one fixed mode and no present work", "[display]")
{
    RecordingBackend backend;
    Size size{};
    CHECK(backend.ModeCount() == 0);
    CHECK_FALSE(backend.ModeAt(0, &size));
    CHECK_FALSE(backend.CanChangeMode());
}

TEST_CASE("Without a period every rectangle is presented at once", "[display]")
{
    RecordingBackend backend;
    Presenter presenter;
    presenter.Attach(&backend);
    presenter.Submit({1, 2, 3, 4}, 0);
    presenter.Submit({5, 6, 7, 8}, 0);
    REQUIRE(backend.presented.size() == 2);
    CHECK(Same(backend.presented[0], {1, 2, 3, 4}));
    CHECK(Same(backend.presented[1], {5, 6, 7, 8}));
    CHECK_FALSE(presenter.Pending());
}

TEST_CASE("Empty rectangles and a missing backend present nothing", "[display]")
{
    RecordingBackend backend;
    Presenter presenter;
    presenter.Submit({0, 0, 10, 10}, 0);
    presenter.Attach(&backend);
    presenter.Submit({0, 0, 0, 10}, 0);
    presenter.Submit({0, 0, 10, 0}, 0);
    CHECK(backend.presented.empty());
}

TEST_CASE("A frame period joins damage until it has passed", "[display]")
{
    RecordingBackend backend;
    backend.period_us = 16667;
    Presenter presenter;
    presenter.Attach(&backend);

    presenter.Submit({0, 0, 10, 10}, 100);
    REQUIRE(backend.presented.size() == 1);
    presenter.Submit({20, 20, 10, 10}, 105);
    presenter.Submit({40, 0, 10, 10}, 110);
    CHECK(backend.presented.size() == 1);
    CHECK(presenter.Pending());
    CHECK_FALSE(presenter.FlushIfDue(110));
    CHECK(presenter.FlushIfDue(117));
    REQUIRE(backend.presented.size() == 2);
    CHECK(Same(backend.presented[1], {20, 0, 30, 30}));
    CHECK(presenter.FlushIfDue(200));
}

TEST_CASE("Flush presents what a period holds back, whatever the time", "[display]")
{
    RecordingBackend backend;
    backend.period_us = 50000;
    Presenter presenter;
    presenter.Attach(&backend);
    presenter.Submit({0, 0, 4, 4}, 0);
    presenter.Submit({8, 8, 4, 4}, 1);
    REQUIRE(backend.presented.size() == 1);
    presenter.Flush();
    REQUIRE(backend.presented.size() == 2);
    CHECK(Same(backend.presented[1], {8, 8, 4, 4}));
    presenter.Flush();
    CHECK(backend.presented.size() == 2);
}
