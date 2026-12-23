#include "check.h"
#include <memory>
#include <string>
#include <vector>

struct Shape
{
    virtual ~Shape() = default;
    virtual double Area() const = 0;
};
struct Rect : Shape
{
    double w, h;
    Rect(double a, double b) : w(a), h(b) {}
    double Area() const override { return w * h; }
};
struct Circle : Shape
{
    double r;
    explicit Circle(double a) : r(a) {}
    double Area() const override { return 3 * r * r; }
};

template <typename T>
struct Box
{
    T value;
    T Get() const { return value; }
};

template <typename... Ts>
auto Sum(Ts... xs)
{
    return (xs + ... + 0);
}

constexpr int Fact(int n) { return n < 2 ? 1 : n * Fact(n - 1); }

TEST_MAIN("class_features")
{
    std::vector<std::unique_ptr<Shape>> shapes;
    shapes.push_back(std::make_unique<Rect>(2, 3));
    shapes.push_back(std::make_unique<Circle>(1));
    double total = 0;
    for (auto &s : shapes)
        total += s->Area();
    CHECK(total == 9.0);
    CHECK(Box<std::string>{"s"}.Get() == "s");
    CHECK(Sum(1, 2, 3) == 6);
    static_assert(Fact(5) == 120);
    static thread_local int tl = 3;
    CHECK(tl == 3);
    struct Local { int a = 4; } loc;
    CHECK(loc.a == 4);
}
