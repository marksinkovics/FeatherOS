#pragma once

#include <string>
#include <vector>

#include "geom.h"

namespace parse
{
std::vector<geom::Point> Polygon(const std::string& text);
} // namespace parse
