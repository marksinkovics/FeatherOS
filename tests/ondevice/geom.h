#pragma once

#include <string>
#include <vector>

namespace geom
{
struct Point
{
    int x;
    int y;
};

long Cross(Point a, Point b, Point c);
long TwiceArea(const std::vector<Point>& polygon);
std::string Describe(const std::vector<Point>& polygon);
} // namespace geom
