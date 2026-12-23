#include <stdio.h>

#include <stdexcept>

#include "parse.h"

int main()
{
    int failures = 0;
    const auto triangle = parse::Polygon("0,0;6,0;0,4;");
    printf("parse-main: %s\n", geom::Describe(triangle).c_str());
    failures += geom::TwiceArea(triangle) != 24;
    try
    {
        parse::Polygon("0,0;6;");
        failures++;
    }
    catch (const std::runtime_error& error)
    {
        printf("parse-main: caught runtime_error: %s\n", error.what());
    }
    try
    {
        parse::Polygon("1,1;2,2;");
        failures++;
    }
    catch (const std::logic_error& error)
    {
        printf("parse-main: caught logic_error: %s\n", error.what());
    }
    printf("parse-main: %d failed\n", failures);
    return failures;
}
