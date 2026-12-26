#include "stats.h"

#include <iostream>

int main()
{
    const auto shapes = SampleShapes();
    std::cout << "hello from FeatherOS CMake" << std::endl;
    for (const Shape& shape : shapes)
        std::cout << shape.name << " area " << Area(shape) << std::endl;
    std::cout << "total area " << TotalArea(shapes) << std::endl;
    std::cout << "largest " << Largest(shapes).name << std::endl;
    return 0;
}
