#include <cstddef>

#include "geom.h"

namespace geom
{
long TwiceArea(const std::vector<Point>& polygon)
{
    long total = 0;
    for (size_t index = 1; index + 1 < polygon.size(); index++)
        total += Cross(polygon[0], polygon[index], polygon[index + 1]);
    return total < 0 ? -total : total;
}

std::string Describe(const std::vector<Point>& polygon)
{
    return std::to_string(polygon.size()) + "-gon, twice the area " +
           std::to_string(TwiceArea(polygon));
}
} // namespace geom
