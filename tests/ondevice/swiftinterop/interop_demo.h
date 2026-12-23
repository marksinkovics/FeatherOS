#ifndef FEATHEROS_ONDEVICE_INTEROP_DEMO_H
#define FEATHEROS_ONDEVICE_INTEROP_DEMO_H

#include <string>
#include <string_view>
#include <vector>

namespace Demo
{

constexpr int Answer = 42;

enum class Color
{
    Red,
    Green,
    Blue,
};

inline Color NextColor(Color color)
{
    return static_cast<Color>((static_cast<int>(color) + 1) % 3);
}

struct Point
{
    int x;
    int y;

    Point operator+(const Point& other) const
    {
        return {x + other.x, y + other.y};
    }
    bool operator==(const Point& other) const
    {
        return x == other.x && y == other.y;
    }
};

template <typename T> struct Box
{
    T value;
    T Get() const
    {
        return value;
    }
};

using IntBox = Box<int>;

inline std::vector<int> Squares(int count)
{
    std::vector<int> result;
    for (int i = 1; i <= count; ++i)
    {
        result.push_back(i * i);
    }
    return result;
}

inline std::string Greeting(std::string_view name)
{
    return std::string("hello, ") + std::string(name);
}

} // namespace Demo

#endif
