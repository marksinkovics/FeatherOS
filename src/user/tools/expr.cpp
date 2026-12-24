#include "text_ops.h"

#include <stdio.h>

using namespace FeatherOS::User::Tools;

int main(int argc, char** argv)
{
    std::vector<std::string> words(argv + 1, argv + argc);
    std::string result;
    std::string error;
    const int status = Expr(words, &result, &error);
    if (status >= 2)
    {
        fprintf(stderr, "expr: %s\n", error.c_str());
        return status;
    }
    printf("%s\n", result.c_str());
    return status;
}
