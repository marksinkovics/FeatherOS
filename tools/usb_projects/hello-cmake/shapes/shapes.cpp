#include "shapes.h"

double Area(const Shape& shape)
{
    return shape.width * shape.height;
}

std::vector<Shape> SampleShapes()
{
    return {{"square", 3, 3}, {"strip", 10, 1}, {"door", 2, 4}};
}
