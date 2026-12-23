#include "parse.h"

#include <cstddef>
#include <stdexcept>

namespace parse
{
std::vector<geom::Point> Polygon(const std::string& text)
{
    std::vector<geom::Point> points;
    size_t position = 0;
    while (position < text.size())
    {
        size_t comma = text.find(',', position);
        size_t stop = text.find(';', position);
        if (comma == std::string::npos || stop == std::string::npos || comma > stop)
            throw std::runtime_error("bad point list: " + text);
        points.push_back({std::stoi(text.substr(position, comma - position)),
                          std::stoi(text.substr(comma + 1, stop - comma - 1))});
        position = stop + 1;
    }
    if (points.size() < 3)
        throw std::logic_error("fewer than three points");
    return points;
}
} // namespace parse
