#include "stats.h"

double TotalArea(const std::vector<Shape>& shapes)
{
    double total = 0;
    for (const Shape& shape : shapes)
        total += Area(shape);
    return total;
}

const Shape& Largest(const std::vector<Shape>& shapes)
{
    const Shape* best = &shapes.front();
    for (const Shape& shape : shapes)
        if (Area(shape) > Area(*best))
            best = &shape;
    return *best;
}
