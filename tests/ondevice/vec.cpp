#include "geom.h"

namespace geom
{
long Cross(Point a, Point b, Point c)
{
    return static_cast<long>(b.x - a.x) * (c.y - a.y) - static_cast<long>(b.y - a.y) * (c.x - a.x);
}
} // namespace geom
