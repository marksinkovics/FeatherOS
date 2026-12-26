#pragma once

#include <string>
#include <vector>

struct Shape
{
    std::string name;
    double width;
    double height;
};

double Area(const Shape& shape);
std::vector<Shape> SampleShapes();
