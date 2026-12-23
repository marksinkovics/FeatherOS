#include <stdio.h>

#include "geom.h"

int main()
{
    const std::vector<geom::Point> square = {{0, 0}, {4, 0}, {4, 4}, {0, 4}};
    printf("area-main: %s\n", geom::Describe(square).c_str());
    return geom::TwiceArea(square) == 32 ? 0 : 1;
}
